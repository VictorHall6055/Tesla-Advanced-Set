#include "linux_aoa_usb.h"

#include <errno.h>
#include <libusb-1.0/libusb.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define TAG "LINUX_AOA"
#define RX_RING_CAP (4u * 1024u * 1024u)

struct linux_aoa_usb {
    iccoa_config_t         cfg;
    uint16_t               target_vid;
    uint32_t               aoa_wait_ms;

    libusb_context        *usb_ctx;
    libusb_device_handle  *dev;
    int                    claimed_iface;
    bool                   iface_claimed;
    uint8_t                ep_in;
    uint8_t                ep_out;
    uint16_t               vid;
    uint16_t               pid;
    uint16_t               probed_vid;

    volatile bool          connected;
    volatile bool          closed;
    uint32_t               rx_trace_cnt;
    uint64_t               cooldown_until_ms;
    uint64_t               cooldown_seen_ms;
    uint64_t               last_cooldown_log_ms;

    pthread_mutex_t        tx_lock;
    pthread_mutex_t        rx_lock;
    pthread_cond_t         rx_cond;
    pthread_t              rx_thread;
    bool                   rx_thread_started;
    bool                   rx_eof;

    uint8_t               *rx_ring;
    size_t                 rx_head;
    size_t                 rx_tail;
    size_t                 rx_used;
};

#define USB_RATE_GUARD_MS    15000u
#define USB_EDGES_STATE_PATH "/tmp/carwith-0.1.0/link_state/usb_edges.bin"
#define USB_EDGES_MAGIC      0x55534245u /* "USBE" */

typedef struct {
    uint32_t magic;
    uint32_t reserved;
    uint64_t last_aoa_start_ms;
    uint64_t last_disconnect_ms;
    uint64_t edges_ms[6];
} usb_edge_state_t;

static pthread_mutex_t g_usb_rate_lock = PTHREAD_MUTEX_INITIALIZER;
static usb_edge_state_t g_usb_edges = {0};
static bool g_usb_edges_loaded = false;

static void usb_edges_load_locked(uint64_t now) {
    if (g_usb_edges_loaded) return;
    g_usb_edges_loaded = true;
    memset(&g_usb_edges, 0, sizeof(g_usb_edges));
    g_usb_edges.magic = USB_EDGES_MAGIC;
    FILE *fp = fopen(USB_EDGES_STATE_PATH, "rb");
    if (!fp) return;
    usb_edge_state_t disk;
    if (fread(&disk, sizeof(disk), 1, fp) == 1 && disk.magic == USB_EDGES_MAGIC) {
        /* Discard timestamps from a previous boot if monotonic clock reset below stored values */
        if (disk.last_aoa_start_ms <= now && disk.last_disconnect_ms <= now) {
            g_usb_edges = disk;
        }
    }
    fclose(fp);
}

static void usb_edges_save_locked(void) {
    FILE *fp = fopen(USB_EDGES_STATE_PATH, "wb");
    if (!fp) return;
    (void)fwrite(&g_usb_edges, sizeof(g_usb_edges), 1, fp);
    fclose(fp);
}

static void usb_record_edge(uint64_t now, bool is_aoa_switch) {
    pthread_mutex_lock(&g_usb_rate_lock);
    usb_edges_load_locked(now);
    for (int i = 5; i > 0; --i) {
        g_usb_edges.edges_ms[i] = g_usb_edges.edges_ms[i - 1];
    }
    g_usb_edges.edges_ms[0] = now;
    if (is_aoa_switch) {
        g_usb_edges.last_aoa_start_ms = now;
    } else {
        g_usb_edges.last_disconnect_ms = now;
    }
    usb_edges_save_locked();
    pthread_mutex_unlock(&g_usb_rate_lock);
}

static uint64_t usb_switch_cooldown_left(uint64_t now) {
    pthread_mutex_lock(&g_usb_rate_lock);
    usb_edges_load_locked(now);
    uint64_t left = 0u;
    if (g_usb_edges.last_aoa_start_ms != 0u &&
        now >= g_usb_edges.last_aoa_start_ms &&
        (now - g_usb_edges.last_aoa_start_ms) < USB_RATE_GUARD_MS) {
        left = USB_RATE_GUARD_MS - (now - g_usb_edges.last_aoa_start_ms);
    }
    /* Extra safety if >= 2 recent USB transitions occurred inside window */
    int recent = 0;
    uint64_t oldest_relevant = 0u;
    for (int i = 0; i < 6; ++i) {
        uint64_t ts = g_usb_edges.edges_ms[i];
        if (ts != 0u && now >= ts && (now - ts) < USB_RATE_GUARD_MS) {
            recent++;
            oldest_relevant = ts;
        }
    }
    if (recent >= 2 && oldest_relevant != 0u) {
        uint64_t alt_left = USB_RATE_GUARD_MS - (now - oldest_relevant);
        if (alt_left > left) left = alt_left;
    }
    pthread_mutex_unlock(&g_usb_rate_lock);
    return left;
}

static void rx_ring_push(linux_aoa_usb_t *u, const uint8_t *data, size_t n) {
    if (!u->rx_ring || n == 0u || n > RX_RING_CAP) return;
    pthread_mutex_lock(&u->rx_lock);
    /* NEVER overwrite unread head bytes of a framed Mux byte stream!
     * Wait for consumer to drain so USB Bulk IN naturally applies lossless NAK backpressure. */
    while ((RX_RING_CAP - u->rx_used) < n && !u->closed && u->connected) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += 50000000L;
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec += 1;
            ts.tv_nsec -= 1000000000L;
        }
        (void)pthread_cond_timedwait(&u->rx_cond, &u->rx_lock, &ts);
    }
    if (u->closed || !u->connected || (RX_RING_CAP - u->rx_used) < n) {
        pthread_mutex_unlock(&u->rx_lock);
        return;
    }
    size_t first = RX_RING_CAP - u->rx_tail;
    if (first >= n) {
        memcpy(u->rx_ring + u->rx_tail, data, n);
    } else {
        memcpy(u->rx_ring + u->rx_tail, data, first);
        memcpy(u->rx_ring, data + first, n - first);
    }
    u->rx_tail = (u->rx_tail + n) % RX_RING_CAP;
    u->rx_used += n;
    pthread_cond_broadcast(&u->rx_cond);
    pthread_mutex_unlock(&u->rx_lock);
}

static void *rx_worker_fn(void *arg) {
    linux_aoa_usb_t *u = (linux_aoa_usb_t *)arg;
    uint8_t *tmp = (uint8_t *)malloc(16384u);
    if (!tmp) return NULL;

    while (!u->closed && u->connected && u->dev) {
        int actual = 0;
        int rc = libusb_bulk_transfer(u->dev, u->ep_in, tmp, 16384, &actual, 250u);
        if (actual > 0) {
            if (u->rx_trace_cnt < 5u) {
                u->rx_trace_cnt++;
                iccoa_log_hexdump(ICCOA_LOG_INFO, TAG, "AOA Bulk IN raw",
                                  tmp, (size_t)(actual < 32 ? actual : 32));
            }
            rx_ring_push(u, tmp, (size_t)actual);
        }
        if (rc == 0 || rc == LIBUSB_ERROR_TIMEOUT) {
            continue;
        }
        if (rc == LIBUSB_ERROR_PIPE) {
            ICCOA_LOGW(TAG, "Bulk IN stall (PIPE) -> clear_halt");
            if (libusb_clear_halt(u->dev, u->ep_in) == 0) {
                continue;
            }
        }
        if (!u->closed) {
            ICCOA_LOGW(TAG, "Bulk IN thread ended: %s (%d)", libusb_error_name(rc), rc);
        }
        u->connected = false;
        break;
    }

    free(tmp);
    pthread_mutex_lock(&u->rx_lock);
    u->rx_eof = true;
    pthread_cond_broadcast(&u->rx_cond);
    pthread_mutex_unlock(&u->rx_lock);
    return NULL;
}

static int ctrl_out_aoa_str(libusb_device_handle *h, uint16_t index, const char *s) {
    uint8_t buf[256];
    uint32_t wlen = 0;
    int rc = iccoa_aoa_encode_string_wire(s ? s : "", buf, sizeof(buf), &wlen);
    if (rc != ICCOA_OK) return rc;

    int n = libusb_control_transfer(
        h,
        (uint8_t)LIBUSB_ENDPOINT_OUT | (uint8_t)LIBUSB_REQUEST_TYPE_VENDOR | (uint8_t)LIBUSB_RECIPIENT_DEVICE,
        ICCOA_AOA_REQ_SEND_STRING,
        0,
        index,
        buf,
        (uint16_t)wlen,
        1500u);
    if (n < 0) {
        ICCOA_LOGE(TAG, "AOA_SEND_STRING(52) idx=%u failed: %s (%d)", (unsigned)index, libusb_error_name(n), n);
        return ICCOA_ERR_IO;
    }
    return ICCOA_OK;
}

static int probe_switch_phone_to_aoa(linux_aoa_usb_t *u, libusb_device *dev, const struct libusb_device_descriptor *dd) {
    struct libusb_config_descriptor *cfg_desc = NULL;
    int rc = libusb_get_active_config_descriptor(dev, &cfg_desc);
    if (rc != 0 || !cfg_desc) {
        rc = libusb_get_config_descriptor(dev, 0, &cfg_desc);
    }
    uint8_t iface_classes[16];
    size_t n_ifaces = 0;
    if (rc == 0 && cfg_desc) {
        for (uint8_t i = 0; i < cfg_desc->bNumInterfaces && n_ifaces < 16u; i++) {
            const struct libusb_interface *iface = &cfg_desc->interface[i];
            if (iface->num_altsetting > 0) {
                iface_classes[n_ifaces++] = iface->altsetting[0].bInterfaceClass;
            }
        }
        libusb_free_config_descriptor(cfg_desc);
        cfg_desc = NULL;
    }

    if (u->target_vid != 0u && dd->idVendor != u->target_vid) {
        return ICCOA_ERR_NOT_FOUND;
    }
    if (!iccoa_usb_should_probe_aoa(dd->idVendor, dd->idProduct, dd->bDeviceClass, iface_classes, n_ifaces)) {
        return ICCOA_ERR_NOT_FOUND;
    }

    uint64_t now_ms = iccoa_monotonic_ms();
    uint64_t left_ms = usb_switch_cooldown_left(now_ms);
    if (left_ms > 0u) {
        u->cooldown_until_ms = now_ms + left_ms;
        u->cooldown_seen_ms = now_ms;
        if (u->last_cooldown_log_ms == 0u || (now_ms - u->last_cooldown_log_ms) >= 5000u) {
            u->last_cooldown_log_ms = now_ms;
            ICCOA_LOGW(TAG, "USB hub rate-limit guard: cooling down %llums before AOA_START(53) on %04x:%04x",
                       (unsigned long long)left_ms, dd->idVendor, dd->idProduct);
        }
        return ICCOA_ERR_AGAIN;
    }
    u->cooldown_until_ms = 0u;
    u->cooldown_seen_ms = 0u;

    libusb_device_handle *h = NULL;
    rc = libusb_open(dev, &h);
    if (rc != 0 || !h) {
        ICCOA_LOGE(TAG, "libusb_open(%04x:%04x) failed: %s (%d)",
                   dd->idVendor, dd->idProduct, libusb_error_name(rc), rc);
        return ICCOA_ERR_IO;
    }

    char serial_buf[64] = {0};
    if (dd->iSerialNumber != 0) {
        (void)libusb_get_string_descriptor_ascii(h, dd->iSerialNumber, (unsigned char *)serial_buf, sizeof(serial_buf));
    }

    uint8_t proto_le[2] = {0, 0};
    int n = libusb_control_transfer(
        h,
        (uint8_t)LIBUSB_ENDPOINT_IN | (uint8_t)LIBUSB_REQUEST_TYPE_VENDOR | (uint8_t)LIBUSB_RECIPIENT_DEVICE,
        ICCOA_AOA_REQ_GET_PROTOCOL,
        0, 0,
        proto_le, sizeof(proto_le),
        1500u);
    if (n < 2) {
        ICCOA_LOGW(TAG, "AOA GET_PROTOCOL(51) on %04x:%04x failed: n=%d (%s)",
                   dd->idVendor, dd->idProduct, n, n < 0 ? libusb_error_name(n) : "short");
        libusb_close(h);
        return ICCOA_ERR_IO;
    }
    uint16_t aoa_ver = (uint16_t)proto_le[0] | ((uint16_t)proto_le[1] << 8);
    ICCOA_LOGI(TAG, "Phone %04x:%04x (serial=%s): AOA GET_PROTOCOL -> v%u",
               dd->idVendor, dd->idProduct, serial_buf[0] ? serial_buf : "-", (unsigned)aoa_ver);
    if (aoa_ver < 1u) {
        libusb_close(h);
        return ICCOA_ERR_PROTO;
    }
    iccoa_sleep_ms(ICCOA_AOA_AFTER_GET_PROTO_MS);

    char idx5[128] = {0};
    int s5_rc = iccoa_config_format_aoa_serial(&u->cfg, idx5, sizeof(idx5));
    if (s5_rc <= 0) {
        ICCOA_LOGE(TAG, "iccoa_config_format_aoa_serial failed rc=%d", s5_rc);
        libusb_close(h);
        return ICCOA_ERR_INVAL;
    }
    const char *aoa_strs[6] = {
        ICCOA_AOA_MANUFACTURER,
        ICCOA_AOA_MODEL,
        ICCOA_AOA_DESCRIPTION,
        ICCOA_AOA_VERSION,
        ICCOA_AOA_URI,
        idx5
    };
    for (uint16_t i = 0; i < 6u; i++) {
        if (ctrl_out_aoa_str(h, i, aoa_strs[i]) != ICCOA_OK) {
            libusb_close(h);
            return ICCOA_ERR_IO;
        }
        if (i + 1u < 6u) {
            iccoa_sleep_ms(ICCOA_AOA_BETWEEN_STRINGS_MS);
        }
    }
    iccoa_sleep_ms(ICCOA_AOA_BEFORE_START_MS);

    n = libusb_control_transfer(
        h,
        (uint8_t)LIBUSB_ENDPOINT_OUT | (uint8_t)LIBUSB_REQUEST_TYPE_VENDOR | (uint8_t)LIBUSB_RECIPIENT_DEVICE,
        ICCOA_AOA_REQ_START,
        0, 0, NULL, 0, 1500u);
    if (n < 0) {
        ICCOA_LOGE(TAG, "AOA_START(53) on %04x:%04x failed: %s (%d)",
                   dd->idVendor, dd->idProduct, libusb_error_name(n), n);
        libusb_close(h);
        return ICCOA_ERR_IO;
    }

    u->probed_vid = dd->idVendor;
    usb_record_edge(iccoa_monotonic_ms(), true);
    ICCOA_LOGI(TAG, "AOA_START(53) sent to %04x:%04x (serial=%s idx5=\"%s\"), holding 300ms...",
               dd->idVendor, dd->idProduct, serial_buf[0] ? serial_buf : "-", idx5);
    iccoa_sleep_ms(ICCOA_AOA_HOLD_AFTER_START_MS);
    libusb_close(h);
    return ICCOA_OK;
}

static int try_attach_aoa_device(linux_aoa_usb_t *u, libusb_device *dev, const struct libusb_device_descriptor *dd) {
    if (!iccoa_usb_is_aoa_device(dd->idVendor, dd->idProduct)) {
        return ICCOA_ERR_NOT_FOUND;
    }

    struct libusb_config_descriptor *cfg_desc = NULL;
    int rc = libusb_get_active_config_descriptor(dev, &cfg_desc);
    if (rc != 0 || !cfg_desc) {
        rc = libusb_get_config_descriptor(dev, 0, &cfg_desc);
    }
    if (rc != 0 || !cfg_desc) {
        return ICCOA_ERR_IO;
    }

    int target_iface = -1;
    uint8_t ep_in = 0, ep_out = 0;

    for (uint8_t i = 0; i < cfg_desc->bNumInterfaces; i++) {
        const struct libusb_interface *iface = &cfg_desc->interface[i];
        for (int a = 0; a < iface->num_altsetting; a++) {
            const struct libusb_interface_descriptor *id = &iface->altsetting[a];
            if (!iccoa_usb_is_aoa_data_interface(id->bInterfaceClass, id->bInterfaceSubClass, id->bInterfaceProtocol)) {
                continue;
            }
            uint8_t found_in = 0, found_out = 0;
            for (uint8_t e = 0; e < id->bNumEndpoints; e++) {
                const struct libusb_endpoint_descriptor *ed = &id->endpoint[e];
                if ((ed->bmAttributes & LIBUSB_TRANSFER_TYPE_MASK) != LIBUSB_TRANSFER_TYPE_BULK) {
                    continue;
                }
                if ((ed->bEndpointAddress & LIBUSB_ENDPOINT_DIR_MASK) == LIBUSB_ENDPOINT_IN && !found_in) {
                    found_in = ed->bEndpointAddress;
                } else if ((ed->bEndpointAddress & LIBUSB_ENDPOINT_DIR_MASK) == LIBUSB_ENDPOINT_OUT && !found_out) {
                    found_out = ed->bEndpointAddress;
                }
            }
            if (found_in && found_out) {
                target_iface = id->bInterfaceNumber;
                ep_in = found_in;
                ep_out = found_out;
                break;
            }
        }
        if (target_iface >= 0) break;
    }
    libusb_free_config_descriptor(cfg_desc);

    if (target_iface < 0) {
        return ICCOA_ERR_NOT_FOUND;
    }

    libusb_device_handle *h = NULL;
    rc = libusb_open(dev, &h);
    if (rc != 0 || !h) {
        ICCOA_LOGE(TAG, "libusb_open(%04x:%04x) failed: %s (%d)",
                   dd->idVendor, dd->idProduct, libusb_error_name(rc), rc);
        return ICCOA_ERR_IO;
    }

    if (libusb_kernel_driver_active(h, target_iface) == 1) {
        int drc = libusb_detach_kernel_driver(h, target_iface);
        ICCOA_LOGI(TAG, "Detached kernel driver from AOA iface %d rc=%d", target_iface, drc);
    }

    rc = libusb_claim_interface(h, target_iface);
    if (rc != 0) {
        ICCOA_LOGE(TAG, "libusb_claim_interface(%04x:%04x iface=%d) failed: %s (%d)",
                   dd->idVendor, dd->idProduct, target_iface, libusb_error_name(rc), rc);
        libusb_close(h);
        return ICCOA_ERR_IO;
    }

    pthread_mutex_lock(&u->rx_lock);
    u->rx_head = 0;
    u->rx_tail = 0;
    u->rx_used = 0;
    u->rx_eof  = false;
    pthread_mutex_unlock(&u->rx_lock);

    u->dev           = h;
    u->claimed_iface = target_iface;
    u->iface_claimed = true;
    u->ep_in         = ep_in;
    u->ep_out        = ep_out;
    u->vid           = dd->idVendor;
    u->pid           = dd->idProduct;
    u->closed        = false;
    u->connected     = true;

    if (pthread_create(&u->rx_thread, NULL, rx_worker_fn, u) == 0) {
        u->rx_thread_started = true;
    } else {
        u->connected = false;
        (void)libusb_release_interface(h, target_iface);
        libusb_close(h);
        u->dev = NULL;
        u->iface_claimed = false;
        return ICCOA_ERR_IO;
    }

    ICCOA_LOGI(TAG, "Attached AOA %04x:%04x iface=%d ep_in=0x%02x ep_out=0x%02x (250ms RX ring active)",
               u->vid, u->pid, u->claimed_iface, u->ep_in, u->ep_out);
    return ICCOA_OK;
}

static int scan_for_aoa(linux_aoa_usb_t *u) {
    libusb_device **list = NULL;
    ssize_t cnt = libusb_get_device_list(u->usb_ctx, &list);
    if (cnt < 0) return ICCOA_ERR_IO;
    int res = ICCOA_ERR_NOT_FOUND;
    for (ssize_t i = 0; i < cnt; i++) {
        struct libusb_device_descriptor dd;
        if (libusb_get_device_descriptor(list[i], &dd) != 0) continue;
        if (iccoa_usb_is_aoa_device(dd.idVendor, dd.idProduct)) {
            res = try_attach_aoa_device(u, list[i], &dd);
            if (res == ICCOA_OK) break;
        }
    }
    libusb_free_device_list(list, 1);
    return res;
}

static uint64_t g_last_aoa_reset_ms = 0u;

uint32_t linux_aoa_usb_cooldown_left_ms(const linux_aoa_usb_t *u) {
    if (!u || u->cooldown_until_ms == 0u || u->cooldown_seen_ms == 0u) return 0u;
    uint64_t now = iccoa_monotonic_ms();
    if (now < u->cooldown_seen_ms || (now - u->cooldown_seen_ms) > 2500u) return 0u;
    if (u->cooldown_until_ms <= now) return 0u;
    uint64_t rem = u->cooldown_until_ms - now;
    if (rem > 600000u) rem = 600000u;
    return (uint32_t)rem;
}

int linux_aoa_usb_reset_existing_aoa(linux_aoa_usb_t *u) {
    if (!u || !u->usb_ctx) return ICCOA_ERR_INVAL;
    uint64_t now = iccoa_monotonic_ms();
    uint64_t sw_rem = usb_switch_cooldown_left(now);
    if (sw_rem > 0u) {
        ICCOA_LOGW(TAG, "Skipping startup/manual AOA reset (hub rate guard %llums left)",
                   (unsigned long long)sw_rem);
        return 0;
    }
    if (g_last_aoa_reset_ms != 0u && (now - g_last_aoa_reset_ms) < 60000u) {
        ICCOA_LOGW(TAG, "Skipping startup AOA reset (cooldown %llums left)",
                   (unsigned long long)(60000u - (now - g_last_aoa_reset_ms)));
        return 0;
    }
    libusb_device **list = NULL;
    ssize_t cnt = libusb_get_device_list(u->usb_ctx, &list);
    if (cnt < 0) return ICCOA_ERR_IO;
    int reset_cnt = 0;
    for (ssize_t i = 0; i < cnt; i++) {
        struct libusb_device_descriptor dd;
        if (libusb_get_device_descriptor(list[i], &dd) != 0) continue;
        if (iccoa_usb_is_aoa_device(dd.idVendor, dd.idProduct)) {
            libusb_device_handle *h = NULL;
            if (libusb_open(list[i], &h) == 0 && h) {
                ICCOA_LOGI(TAG, "Resetting existing AOA device %04x:%04x to re-trigger AOA strings...",
                           dd.idVendor, dd.idProduct);
                g_last_aoa_reset_ms = iccoa_monotonic_ms();
                (void)libusb_reset_device(h);
                libusb_close(h);
                reset_cnt++;
            }
        }
    }
    libusb_free_device_list(list, 1);
    if (reset_cnt > 0) {
        iccoa_sleep_ms(1800u);
    }
    return reset_cnt;
}

static int scan_and_switch_phone(linux_aoa_usb_t *u) {
    libusb_device **list = NULL;
    ssize_t cnt = libusb_get_device_list(u->usb_ctx, &list);
    if (cnt < 0) return ICCOA_ERR_IO;
    int res = ICCOA_ERR_NOT_FOUND;
    for (ssize_t i = 0; i < cnt; i++) {
        struct libusb_device_descriptor dd;
        if (libusb_get_device_descriptor(list[i], &dd) != 0) continue;
        if (probe_switch_phone_to_aoa(u, list[i], &dd) == ICCOA_OK) {
            res = ICCOA_OK;
            break;
        }
    }
    libusb_free_device_list(list, 1);
    return res;
}

linux_aoa_usb_t *linux_aoa_usb_create(const linux_aoa_usb_cfg_t *cfg) {
    linux_aoa_usb_t *u = (linux_aoa_usb_t *)calloc(1, sizeof(*u));
    if (!u) return NULL;
    u->rx_ring = (uint8_t *)malloc(RX_RING_CAP);
    if (!u->rx_ring) {
        free(u);
        return NULL;
    }
    if (cfg && cfg->cfg) {
        u->cfg = *cfg->cfg;
    } else {
        iccoa_config_init_defaults(&u->cfg);
    }
    u->target_vid    = cfg ? cfg->target_vid : 0u;
    u->aoa_wait_ms   = (cfg && cfg->aoa_wait_ms > 0u) ? cfg->aoa_wait_ms : 10000u;
    u->claimed_iface = -1;
    pthread_mutex_init(&u->tx_lock, NULL);
    pthread_mutex_init(&u->rx_lock, NULL);
    pthread_cond_init(&u->rx_cond, NULL);

    int rc = libusb_init(&u->usb_ctx);
    if (rc != 0) {
        ICCOA_LOGE(TAG, "libusb_init failed: %s (%d)", libusb_error_name(rc), rc);
        pthread_cond_destroy(&u->rx_cond);
        pthread_mutex_destroy(&u->rx_lock);
        pthread_mutex_destroy(&u->tx_lock);
        free(u->rx_ring);
        free(u);
        return NULL;
    }
    return u;
}

void linux_aoa_usb_disconnect(linux_aoa_usb_t *u) {
    if (!u) return;
    u->connected = false;
    u->closed    = true;
    pthread_mutex_lock(&u->rx_lock);
    pthread_cond_broadcast(&u->rx_cond);
    pthread_mutex_unlock(&u->rx_lock);

    if (u->rx_thread_started) {
        (void)pthread_join(u->rx_thread, NULL);
        u->rx_thread_started = false;
    }

    pthread_mutex_lock(&u->tx_lock);
    if (u->dev) {
        if (u->iface_claimed && u->claimed_iface >= 0) {
            (void)libusb_release_interface(u->dev, u->claimed_iface);
            u->iface_claimed = false;
        }
        libusb_close(u->dev);
        u->dev = NULL;
    }
    pthread_mutex_unlock(&u->tx_lock);
}

void linux_aoa_usb_destroy(linux_aoa_usb_t *u) {
    if (!u) return;
    linux_aoa_usb_disconnect(u);
    if (u->usb_ctx) {
        libusb_exit(u->usb_ctx);
        u->usb_ctx = NULL;
    }
    pthread_cond_destroy(&u->rx_cond);
    pthread_mutex_destroy(&u->rx_lock);
    pthread_mutex_destroy(&u->tx_lock);
    free(u->rx_ring);
    free(u);
}

int linux_aoa_usb_connect(linux_aoa_usb_t *u) {
    if (!u || !u->usb_ctx) return ICCOA_ERR_INVAL;
    if (u->connected && u->dev) return ICCOA_OK;

    if (scan_for_aoa(u) == ICCOA_OK) {
        return ICCOA_OK;
    }
    int sw = scan_and_switch_phone(u);
    if (sw != ICCOA_OK) {
        return ICCOA_ERR_NOT_FOUND;
    }

    uint64_t deadline = iccoa_monotonic_ms() + u->aoa_wait_ms;
    while (iccoa_monotonic_ms() < deadline) {
        iccoa_sleep_ms(300u);
        if (scan_for_aoa(u) == ICCOA_OK) {
            return ICCOA_OK;
        }
    }
    ICCOA_LOGW(TAG, "Timed out waiting for AOA re-enumeration after %u ms", (unsigned)u->aoa_wait_ms);
    return ICCOA_ERR_TIMEOUT;
}

bool linux_aoa_usb_is_connected(const linux_aoa_usb_t *u) {
    return u && u->connected && !u->closed && u->dev != NULL;
}

uint16_t linux_aoa_usb_get_vid(const linux_aoa_usb_t *u) { return u ? u->vid : 0u; }
uint16_t linux_aoa_usb_get_pid(const linux_aoa_usb_t *u) { return u ? u->pid : 0u; }
uint16_t linux_aoa_usb_get_probed_vid(const linux_aoa_usb_t *u) { return u ? u->probed_vid : 0u; }

static int ops_read_bulk(void *impl, uint8_t *buf, size_t max_len, uint32_t timeout_ms) {
    linux_aoa_usb_t *u = (linux_aoa_usb_t *)impl;
    if (!u || !buf || max_len == 0u) return ICCOA_ERR_INVAL;

    pthread_mutex_lock(&u->rx_lock);
    if (u->rx_used == 0u && timeout_ms > 0u && !u->closed && !u->rx_eof && u->connected) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec  += (time_t)(timeout_ms / 1000u);
        ts.tv_nsec += (long)((timeout_ms % 1000u) * 1000000u);
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec += 1;
            ts.tv_nsec -= 1000000000L;
        }
        (void)pthread_cond_timedwait(&u->rx_cond, &u->rx_lock, &ts);
    }

    if (u->rx_used > 0u) {
        size_t take = (max_len < u->rx_used) ? max_len : u->rx_used;
        size_t first = RX_RING_CAP - u->rx_head;
        if (first >= take) {
            memcpy(buf, u->rx_ring + u->rx_head, take);
        } else {
            memcpy(buf, u->rx_ring + u->rx_head, first);
            memcpy(buf + first, u->rx_ring, take - first);
        }
        u->rx_head = (u->rx_head + take) % RX_RING_CAP;
        u->rx_used -= take;
        pthread_cond_broadcast(&u->rx_cond);
        pthread_mutex_unlock(&u->rx_lock);
        return (int)take;
    }

    bool eof = u->closed || u->rx_eof || !u->connected;
    pthread_mutex_unlock(&u->rx_lock);
    return eof ? ICCOA_ERR_IO : 0;
}

static int ops_write_bulk(void *impl, const uint8_t *data, size_t len, uint32_t timeout_ms) {
    linux_aoa_usb_t *u = (linux_aoa_usb_t *)impl;
    if (!u || (!data && len > 0u)) return ICCOA_ERR_INVAL;
    if (len == 0u) return ICCOA_OK;

    uint32_t to = (timeout_ms == 0u) ? ICCOA_USB_TX_TIMEOUT_MS : timeout_ms;
    if (to < 2500u) to = 2500u;
    pthread_mutex_lock(&u->tx_lock);
    if (!u->connected || u->closed || !u->dev) {
        pthread_mutex_unlock(&u->tx_lock);
        return ICCOA_ERR_IO;
    }

    size_t sent = 0;
    int result = ICCOA_OK;
    int timeout_retries = 0;
    while (sent < len && !u->closed && u->connected && u->dev) {
        size_t chunk = len - sent;
        if (chunk > 65536u) chunk = 65536u;
        int actual = 0;
        int rc = libusb_bulk_transfer(u->dev, u->ep_out, (unsigned char *)(data + sent), (int)chunk, &actual, to);
        if (actual > 0) {
            sent += (size_t)actual;
            timeout_retries = 0;
        }
        if (rc == 0 || (rc == LIBUSB_ERROR_TIMEOUT && actual > 0)) continue;
        if (rc == LIBUSB_ERROR_TIMEOUT && timeout_retries < 2) {
            timeout_retries++;
            ICCOA_LOGW(TAG, "Bulk OUT transient timeout at %u/%u (retry %d/2)",
                       (unsigned)sent, (unsigned)len, timeout_retries);
            continue;
        }
        ICCOA_LOGE(TAG, "Bulk OUT error at %u/%u: %s (%d)",
                   (unsigned)sent, (unsigned)len, libusb_error_name(rc), rc);
        u->connected = false;
        result = ICCOA_ERR_IO;
        break;
    }
    pthread_mutex_unlock(&u->tx_lock);
    return result;
}

static int ops_reset_device(void *impl) {
    linux_aoa_usb_t *u = (linux_aoa_usb_t *)impl;
    if (!u) return ICCOA_ERR_INVAL;
    pthread_mutex_lock(&u->tx_lock);
    uint64_t now = iccoa_monotonic_ms();
    if (u->dev) {
        if (g_last_aoa_reset_ms != 0u && (now - g_last_aoa_reset_ms) < 60000u) {
            ICCOA_LOGW(TAG, "Skipping libusb_reset_device(%04x:%04x) during 60s hub cooldown", u->vid, u->pid);
        } else {
            ICCOA_LOGW(TAG, "Calling libusb_reset_device(%04x:%04x)", u->vid, u->pid);
            g_last_aoa_reset_ms = now;
            (void)libusb_reset_device(u->dev);
        }
    }
    u->connected = false;
    pthread_mutex_unlock(&u->tx_lock);
    return ICCOA_OK;
}

static bool ops_is_connected(void *impl) {
    return linux_aoa_usb_is_connected((const linux_aoa_usb_t *)impl);
}

static void ops_close_session(void *impl) {
    linux_aoa_usb_t *u = (linux_aoa_usb_t *)impl;
    if (!u) return;
    u->closed    = true;
    u->connected = false;
    pthread_mutex_lock(&u->rx_lock);
    pthread_cond_broadcast(&u->rx_cond);
    pthread_mutex_unlock(&u->rx_lock);
}

static const iccoa_transport_ops_t k_linux_aoa_ops = {
    .read_bulk     = ops_read_bulk,
    .write_bulk    = ops_write_bulk,
    .reset_device  = ops_reset_device,
    .is_connected  = ops_is_connected,
    .close_session = ops_close_session,
};

iccoa_transport_t linux_aoa_usb_as_transport(linux_aoa_usb_t *u) {
    iccoa_transport_t t;
    t.ops  = u ? &k_linux_aoa_ops : NULL;
    t.impl = u;
    return t;
}
