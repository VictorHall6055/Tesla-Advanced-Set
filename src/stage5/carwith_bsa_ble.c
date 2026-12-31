#define _GNU_SOURCE
#include "carwith_bsa_ble.h"
#include "iccoa_common.h"

#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define TAG "BSA_BLE"

/* Verified exact ABI sizes & offsets from Tesla Atom 2026.2.11 /usr/lib/libbsa.so */
typedef struct {
    char uipc_path[100];
    uint8_t pad[4];
    void (*callback)(int event, void *p_data);
} bsa_mgt_open_t;

typedef struct { uint32_t dummy; } bsa_mgt_close_t;
typedef struct { uint8_t raw[0x450]; } bsa_dm_cfg_t;
typedef struct { void (*p_cback)(int event, void *p_data); } bsa_ble_enable_t;

typedef struct {
    uint16_t len;
    uint16_t pad;
    uint8_t  uu[16];
} bsa_bt_uuid_t;

typedef struct {
    bsa_bt_uuid_t uuid;        /* +0x00 (0x14) */
    uint8_t       server_if;   /* +0x14 */
    uint8_t       pad[3];      /* +0x15..0x17 */
    void (*p_cback)(int event, void *p_data); /* +0x18 */
} bsa_ble_se_reg_t;            /* 0x20 */

typedef struct {
    uint8_t       server_if;   /* +0x00 */
    uint8_t       pad0[3];
    bsa_bt_uuid_t service_uuid;/* +0x04 (0x14) */
    uint16_t      pad1;
    uint16_t      num_handle;  /* +0x1a */
    uint8_t       is_primary;  /* +0x1c */
    uint8_t       pad2[3];
} bsa_ble_se_create_t;         /* 0x20 */

typedef struct {
    uint8_t       is_descr;    /* +0x00 */
    uint8_t       pad0;
    uint16_t      service_id;  /* +0x02 */
    bsa_bt_uuid_t char_uuid;   /* +0x04 (0x14) */
    uint16_t      perm;        /* +0x18 */
    uint8_t       property;    /* +0x1a */
    uint8_t       pad1;
} bsa_ble_se_addchar_t;        /* 0x1c */

typedef struct {
    uint16_t service_id;       /* +0x00 */
    uint8_t  sup_transport;    /* +0x02 */
    uint8_t  pad;
} bsa_ble_se_start_t;          /* 0x04 */

typedef struct { uint8_t server_if; } bsa_ble_se_dereg_t;
typedef struct { uint16_t conn_id; } bsa_ble_se_close_t;
typedef struct { uint16_t service_id; } bsa_ble_se_stop_t;

typedef struct {
    uint8_t raw[0x266];
} bsa_ble_se_sendrsp_t;

typedef struct {
    uint16_t conn_id;          /* +0x000 */
    uint16_t attr_id;          /* +0x002 */
    uint16_t data_len;         /* +0x004 */
    uint8_t  value[600];       /* +0x006..0x25d */
    uint8_t  need_confirm;     /* +0x25e */
    uint8_t  pad;              /* +0x25f */
} bsa_ble_se_sendind_t;        /* 0x260 */

struct carwith_bsa_ble {
    pthread_mutex_t lock;
    void           *lib;
    bool            mgt_open;
    bool            registered;
    bool            adv_enabled;
    volatile bool   need_reconnect;
    ino_t           bsa_sock_ino;
    uint8_t         adv_serial;
    uint32_t        poll_ticks;
    uint8_t         bd_addr[6];
    bool            has_bd_addr;

    uint8_t         server_if;
    volatile uint16_t service_id;
    volatile uint16_t last_attr;
    volatile int    service_started;
    uint16_t        rx_attr_id;
    uint16_t        tx_attr_id;
    uint16_t        cccd_attr_id;

    uint16_t        conn_id;
    uint16_t        mtu;
    bool            cccd_enabled;
    char            rx_buf[1024];
    size_t          rx_len;

    carwith_ble_wifi_info_t wifi;

    int (*fn_MgtOpenInit)(bsa_mgt_open_t *);
    int (*fn_MgtOpen)(bsa_mgt_open_t *);
    int (*fn_MgtCloseInit)(bsa_mgt_close_t *);
    int (*fn_MgtClose)(bsa_mgt_close_t *);
    int (*fn_DmGetInit)(bsa_dm_cfg_t *);
    int (*fn_DmGet)(bsa_dm_cfg_t *);
    int (*fn_DmSetInit)(bsa_dm_cfg_t *);
    int (*fn_DmSet)(bsa_dm_cfg_t *);
    int (*fn_BleEnInit)(bsa_ble_enable_t *);
    int (*fn_BleEn)(bsa_ble_enable_t *);
    int (*fn_RegInit)(bsa_ble_se_reg_t *);
    int (*fn_Reg)(bsa_ble_se_reg_t *);
    int (*fn_DeregInit)(bsa_ble_se_dereg_t *);
    int (*fn_Dereg)(bsa_ble_se_dereg_t *);
    int (*fn_CreInit)(bsa_ble_se_create_t *);
    int (*fn_Cre)(bsa_ble_se_create_t *);
    int (*fn_AddInit)(bsa_ble_se_addchar_t *);
    int (*fn_Add)(bsa_ble_se_addchar_t *);
    int (*fn_StartInit)(bsa_ble_se_start_t *);
    int (*fn_Start)(bsa_ble_se_start_t *);
    int (*fn_StopInit)(bsa_ble_se_stop_t *);
    int (*fn_Stop)(bsa_ble_se_stop_t *);
    int (*fn_CloseInit)(bsa_ble_se_close_t *);
    int (*fn_Close)(bsa_ble_se_close_t *);
    int (*fn_SendRspInit)(bsa_ble_se_sendrsp_t *);
    int (*fn_SendRsp)(bsa_ble_se_sendrsp_t *);
    int (*fn_SendIndInit)(bsa_ble_se_sendind_t *);
    int (*fn_SendInd)(bsa_ble_se_sendind_t *);
};

static carwith_bsa_ble_t *g_ble = NULL;

static void fill_union_uuid(bsa_bt_uuid_t *u, uint8_t last_byte) {
    /* 2abcc850-9935-4f8a-ba84-123456789100 in Broadcom LE byte order */
    static const uint8_t base_le[16] = {
        0x00, 0x91, 0x78, 0x56, 0x34, 0x12, 0x84, 0xba,
        0x8a, 0x4f, 0x35, 0x99, 0x50, 0xc8, 0xbc, 0x2a
    };
    u->len = 16;
    u->pad = 0;
    memcpy(u->uu, base_le, 16);
    u->uu[0] = last_byte;
}

static size_t build_server_info_json(const carwith_ble_wifi_info_t *w, char *out, size_t cap) {
    const char *name  = w->car_name[0] ? w->car_name : "Tesla CarWith";
    const char *ssid  = w->ssid[0] ? w->ssid : "TeslaCW-5G";
    const char *psk   = w->psk[0] ? w->psk : "12345678";
    const char *bssid = (w->bssid[0] && strcmp(w->bssid, "00:00:00:00:00:00") != 0)
                        ? w->bssid : "02:00:00:00:00:00";
    uint16_t freq     = w->freq_mhz ? w->freq_mhz : 5745u;
    uint16_t port     = w->auth_port ? w->auth_port : 57209u;
    int32_t  wtype    = w->wifi_type ? w->wifi_type : 1002;
    int n;
    if (w->ip[0]) {
        n = snprintf(out, cap,
                     "{\"name\":\"%s\",\"ssid\":\"%s\",\"psk\":\"%s\",\"mac\":\"%s\","
                     "\"ipAddress\":\"%s\",\"freq\":%u,\"port\":\"%u\",\"type\":%d}",
                     name, ssid, psk, bssid, w->ip,
                     (unsigned)freq, (unsigned)port, (int)wtype);
    } else {
        n = snprintf(out, cap,
                     "{\"name\":\"%s\",\"ssid\":\"%s\",\"psk\":\"%s\",\"mac\":\"%s\","
                     "\"freq\":%u,\"port\":\"%u\",\"type\":%d}",
                     name, ssid, psk, bssid,
                     (unsigned)freq, (unsigned)port, (int)wtype);
    }
    if (n < 0) return 0u;
    return ((size_t)n >= cap) ? (cap - 1u) : (size_t)n;
}

static void send_server_info_notify(carwith_bsa_ble_t *ctx, uint16_t conn_id) {
    if (!ctx || !ctx->fn_SendIndInit || !ctx->fn_SendInd || ctx->tx_attr_id == 0) return;
    char json[512];
    pthread_mutex_lock(&ctx->lock);
    size_t jlen = build_server_info_json(&ctx->wifi, json, sizeof(json));
    uint16_t mtu = ctx->mtu >= 23u ? ctx->mtu : 23u;
    pthread_mutex_unlock(&ctx->lock);
    if (jlen == 0u) return;

    size_t max_chunk = (mtu > 3u) ? (size_t)(mtu - 3u) : 20u;
    if (max_chunk > 512u) max_chunk = 512u;

    ICCOA_LOGI(TAG, "Sending UnionShare Server Info JSON (%uB, mtu=%u) to conn_id=%u: %s",
               (unsigned)jlen, (unsigned)mtu, (unsigned)conn_id, json);

    size_t off = 0u;
    while (off < jlen) {
        size_t chunk = jlen - off;
        if (chunk > max_chunk) chunk = max_chunk;
        bsa_ble_se_sendind_t ind;
        ctx->fn_SendIndInit(&ind);
        ind.conn_id = conn_id;
        ind.attr_id = ctx->tx_attr_id;
        ind.data_len = (uint16_t)chunk;
        memcpy(ind.value, json + off, chunk);
        ind.need_confirm = 0; /* ATT Handle Value Notification */
        int rc = ctx->fn_SendInd(&ind);
        if (rc != 0) {
            ICCOA_LOGW(TAG, "BSA_BleSeSendInd failed rc=%d at off=%u", rc, (unsigned)off);
            break;
        }
        off += chunk;
        if (off < jlen) usleep(15000);
    }
}

static void bsa_mgt_cb(int event, void *p_data) {
    (void)p_data;
    ICCOA_LOGI(TAG, "mgt_cb event=%d", event);
    if (event == 0 && g_ble) { /* BSA_MGT_DISCONNECT_EVT (e.g., user toggled car Bluetooth) */
        g_ble->need_reconnect = true;
    }
}

static void bsa_ble_se_cb(int event, void *p_data) {
    carwith_bsa_ble_t *ctx = g_ble;
    const uint8_t *b = (const uint8_t *)p_data;
    if (!ctx || !b) return;

    switch (event) {
    case 14: { /* BSA_BLE_SE_CREATE_EVT */
        uint16_t sid = (uint16_t)(b[2] | (b[3] << 8));
        uint16_t st  = (uint16_t)(b[4] | (b[5] << 8));
        ICCOA_LOGI(TAG, "BLE_SE_CREATE svc_id=%u st=%u", (unsigned)sid, (unsigned)st);
        if (st == 0) ctx->service_id = sid;
        break;
    }
    case 15: { /* BSA_BLE_SE_ADDCHAR_EVT */
        uint16_t aid = (uint16_t)(b[4] | (b[5] << 8));
        uint16_t st  = (uint16_t)(b[6] | (b[7] << 8));
        ICCOA_LOGI(TAG, "BLE_SE_ADDCHAR attr_id=0x%04x st=%u", (unsigned)aid, (unsigned)st);
        if (st == 0) ctx->last_attr = aid;
        break;
    }
    case 16: { /* BSA_BLE_SE_START_EVT */
        uint16_t st = (uint16_t)(b[4] | (b[5] << 8));
        ICCOA_LOGI(TAG, "BLE_SE_START st=%u", (unsigned)st);
        if (st == 0) ctx->service_started = 1;
        break;
    }
    case 23: { /* BSA_BLE_SE_OPEN_EVT (verified from libbsa.so jump table) */
        uint16_t cid = (uint16_t)(b[0x08] | (b[0x09] << 8));
        uint16_t st  = (uint16_t)(b[0x0a] | (b[0x0b] << 8));
        pthread_mutex_lock(&ctx->lock);
        ctx->conn_id = cid;
        ctx->mtu = 247u;
        ctx->rx_len = 0u;
        pthread_mutex_unlock(&ctx->lock);
        ICCOA_LOGI(TAG, "Phone BLE connected conn_id=%u status=%u", (unsigned)cid, (unsigned)st);
        break;
    }
    case 24: { /* BSA_BLE_SE_CLOSE_EVT (verified from libbsa.so jump table) */
        uint16_t cid = (uint16_t)(b[0x08] | (b[0x09] << 8));
        uint16_t rsn = (uint16_t)(b[0x0a] | (b[0x0b] << 8));
        pthread_mutex_lock(&ctx->lock);
        if (ctx->conn_id == cid) ctx->conn_id = 0u;
        ctx->rx_len = 0u;
        pthread_mutex_unlock(&ctx->lock);
        ICCOA_LOGI(TAG, "Phone BLE disconnected conn_id=%u reason=%u -> re-enabling ADV",
                   (unsigned)cid, (unsigned)rsn);
        if (ctx->adv_enabled) {
            carwith_bsa_ble_set_advertising(ctx, true);
        }
        break;
    }
    case 20: { /* BSA_BLE_SE_MTU_EVT (verified from libbsa.so jump table) */
        uint16_t cid = (uint16_t)(b[0] | (b[1] << 8));
        uint16_t mtu = (uint16_t)(b[2] | (b[3] << 8));
        if (mtu >= 23u && mtu <= 517u) {
            pthread_mutex_lock(&ctx->lock);
            ctx->mtu = mtu;
            pthread_mutex_unlock(&ctx->lock);
            ICCOA_LOGI(TAG, "BLE MTU updated: conn_id=%u mtu=%u", (unsigned)cid, (unsigned)mtu);
        }
        break;
    }
    case 22: { /* BSA_BLE_SE_READ_EVT (verified from libbsa.so jump table) */
        uint32_t tid = (uint32_t)b[0x08] | ((uint32_t)b[0x09] << 8) |
                       ((uint32_t)b[0x0a] << 16) | ((uint32_t)b[0x0b] << 24);
        uint16_t cid = (uint16_t)(b[0x0c] | (b[0x0d] << 8));
        uint16_t hdl = (uint16_t)(b[0x0e] | (b[0x0f] << 8));
        uint16_t off = (uint16_t)(b[0x10] | (b[0x11] << 8));
        ICCOA_LOGI(TAG, "BLE READ conn_id=%u hdl=0x%04x off=%u", (unsigned)cid, (unsigned)hdl, (unsigned)off);
        bsa_ble_se_sendrsp_t rsp;
        ctx->fn_SendRspInit(&rsp);
        *(uint16_t *)(rsp.raw + 0x00) = cid;
        *(uint16_t *)(rsp.raw + 0x02) = (uint16_t)tid;
        rsp.raw[0x04] = 0; /* BSA_SUCCESS */
        *(uint16_t *)(rsp.raw + 0x06) = hdl;
        *(uint16_t *)(rsp.raw + 0x08) = off;
        if (hdl == ctx->tx_attr_id) {
            char json[512];
            pthread_mutex_lock(&ctx->lock);
            size_t jlen = build_server_info_json(&ctx->wifi, json, sizeof(json));
            pthread_mutex_unlock(&ctx->lock);
            if (off < jlen) {
                size_t rem = jlen - off;
                if (rem > 512u) rem = 512u;
                *(uint16_t *)(rsp.raw + 0x0a) = (uint16_t)rem;
                memcpy(rsp.raw + 0x0d, json + off, rem);
            }
        } else if (hdl == ctx->cccd_attr_id) {
            *(uint16_t *)(rsp.raw + 0x0a) = 2u;
            rsp.raw[0x0d] = ctx->cccd_enabled ? 1u : 0u;
            rsp.raw[0x0e] = 0u;
        }
        (void)ctx->fn_SendRsp(&rsp);
        break;
    }
    case 18: { /* BSA_BLE_SE_WRITE_EVT (verified from libbsa.so jump table) */
        uint32_t tid = (uint32_t)b[0x08] | ((uint32_t)b[0x09] << 8) |
                       ((uint32_t)b[0x0a] << 16) | ((uint32_t)b[0x0b] << 24);
        uint16_t cid = (uint16_t)(b[0x0c] | (b[0x0d] << 8));
        uint16_t hdl = (uint16_t)(b[0x0e] | (b[0x0f] << 8));
        uint16_t len = (uint16_t)(b[0x12] | (b[0x13] << 8));
        const uint8_t *val = b + 0x14;
        if (len > 512u) len = 512u;

        /* Always acknowledge ATT Write Request cleanly */
        bsa_ble_se_sendrsp_t rsp;
        ctx->fn_SendRspInit(&rsp);
        *(uint16_t *)(rsp.raw + 0x00) = cid;
        *(uint16_t *)(rsp.raw + 0x02) = (uint16_t)tid;
        rsp.raw[0x04] = 0;
        *(uint16_t *)(rsp.raw + 0x06) = hdl;
        (void)ctx->fn_SendRsp(&rsp);

        if (hdl == ctx->cccd_attr_id && len >= 2u) {
            ctx->cccd_enabled = ((val[0] & 0x03u) != 0u);
            ICCOA_LOGI(TAG, "UnionShare CCCD updated: enabled=%d (conn_id=%u)",
                       ctx->cccd_enabled ? 1 : 0, (unsigned)cid);
        } else if (hdl == ctx->rx_attr_id && len > 0u) {
            bool json_complete = false;
            pthread_mutex_lock(&ctx->lock);
            if (val[0] == '{') ctx->rx_len = 0u;
            size_t cp = len;
            if (ctx->rx_len + cp >= sizeof(ctx->rx_buf)) {
                cp = sizeof(ctx->rx_buf) - 1u - ctx->rx_len;
            }
            if (cp > 0u) {
                memcpy(ctx->rx_buf + ctx->rx_len, val, cp);
                ctx->rx_len += cp;
                ctx->rx_buf[ctx->rx_len] = '\0';
            }
            if (ctx->rx_len >= 2u && ctx->rx_buf[0] == '{' &&
                strchr(ctx->rx_buf, '}') != NULL) {
                json_complete = true;
            }
            pthread_mutex_unlock(&ctx->lock);

            ICCOA_LOGI(TAG, "UnionShare RX write (%uB, total=%uB, complete=%d): %.160s",
                       (unsigned)len, (unsigned)ctx->rx_len, json_complete ? 1 : 0, ctx->rx_buf);
            if (json_complete) {
                send_server_info_notify(ctx, cid);
                pthread_mutex_lock(&ctx->lock);
                ctx->rx_len = 0u;
                pthread_mutex_unlock(&ctx->lock);
                /* Cleanly close BLE GATT link ~150ms after delivering Wi-Fi JSON so
                 * bsa_server never lingers 30s into SMP_ST_SEC_REQ_PENDING / smp_send_pair_fail
                 * (which otherwise disrupts Android BLE Phone Key handshakes on the same phone). */
                if (ctx->fn_CloseInit && ctx->fn_Close) {
                    usleep(150000);
                    bsa_ble_se_close_t cl;
                    ctx->fn_CloseInit(&cl);
                    cl.conn_id = cid;
                    (void)ctx->fn_Close(&cl);
                }
            }
        } else {
            ICCOA_LOGI(TAG, "BLE WRITE hdl=0x%04x len=%u conn_id=%u", (unsigned)hdl, (unsigned)len, (unsigned)cid);
        }
        break;
    }
    default:
        ICCOA_LOGD(TAG, "BLE_SE unhandled event=%d", event);
        break;
    }
}

static void apply_adv_packets(carwith_bsa_ble_t *ctx) {
    if (!ctx || !ctx->fn_DmSetInit || !ctx->fn_DmSet) return;
    bsa_dm_cfg_t scfg;

    /* 1. Primary ADV packet:
     *    Verified from Tesla Atom 2026.2.11 /usr/bin/bsa_server bsa_sv_dm_set_ble_adv_config:
     *      0x0002 = FLAGS (flag byte at +0x221 = 0x06)
     *      0x0040 = 16-bit Service UUIDs (num at +0x24a, uint16[] at +0x24c = 0xFCFB)
     *      0x0100 = Service Data (len at +0x258, uuid.len at +0x25c, uuid16 at +0x260 = 0x0001, data at +0x270)
     *      +0x28f = is_scan_rsp (0 = Primary ADV -> BTA_DmBleSetAdvConfig, 1 = ScanRsp -> BTA_DmBleSetScanRsp)
     *      +0x40d = inst_id (0 = legacy ADV, 1..4 = multi-ADV) */
    ctx->fn_DmSetInit(&scfg);
    *(uint32_t *)(scfg.raw + 0x000) = 0x00008000u; /* BSA_DM_CONFIG_BLE_ADV_DATA_MASK */
    scfg.raw[0x004] = 1;
    *(uint32_t *)(scfg.raw + 0x244) = 0x00000142u; /* FLAGS(0x02) | 16BIT_SVC(0x40) | SVC_DATA(0x100) */
    scfg.raw[0x221] = 0x06;                        /* LE General Discoverable | BR/EDR Not Supported */
    scfg.raw[0x24a] = 1;
    *(uint16_t *)(scfg.raw + 0x24c) = 0xFCFBu;
    scfg.raw[0x258] = 16;
    *(uint16_t *)(scfg.raw + 0x25c) = 2;
    *(uint16_t *)(scfg.raw + 0x260) = 0x0001u;
    uint8_t *sd = scfg.raw + 0x270;
    if (ctx->adv_serial == 0u) ctx->adv_serial = 1u;
    sd[0] = 1; sd[1] = 5; sd[2] = ctx->adv_serial; /* ICCOA 1.5, rolling serial */
    memcpy(sd + 3, ctx->bd_addr, 6);
    sd[15] = (uint8_t)(-80); /* -80 dBm RSSI threshold so phone anywhere in cabin triggers popup */
    scfg.raw[0x28f] = 0; /* is_scan_rsp = 0 (Primary ADV) */
    scfg.raw[0x40d] = 0; /* inst_id = 0 (legacy ADV) */
    int rc1 = ctx->fn_DmSet(&scfg);

    /* 2. Scan Response packet: Service Data 0x0002 (16B NUL-padded car name) + TxPower(0x08) */
    ctx->fn_DmSetInit(&scfg);
    *(uint32_t *)(scfg.raw + 0x000) = 0x00008000u;
    scfg.raw[0x004] = 1;
    *(uint32_t *)(scfg.raw + 0x244) = 0x00000108u; /* TX_POWER(0x08) | SVC_DATA(0x100) */
    scfg.raw[0x290] = 0x04;                        /* +4 dBm */
    scfg.raw[0x258] = 16;
    *(uint16_t *)(scfg.raw + 0x25c) = 2;
    *(uint16_t *)(scfg.raw + 0x260) = 0x0002u;
    const char *cname = ctx->wifi.car_name[0] ? ctx->wifi.car_name : "Tesla CarWith";
    size_t cnlen = strlen(cname);
    if (cnlen > 16u) cnlen = 16u;
    memcpy(scfg.raw + 0x270, cname, cnlen);
    scfg.raw[0x28f] = 1; /* is_scan_rsp = 1 (Scan Response -> BTA_DmBleSetScanRsp) */
    scfg.raw[0x40d] = 0; /* inst_id = 0 (legacy ADV) */
    int rc2 = ctx->fn_DmSet(&scfg);
    ICCOA_LOGI(TAG, "Configured ICCOA 0xFCFB ADV (bd=%02X:%02X:%02X:%02X:%02X:%02X rc=%d) + ScanRsp '%s' (rc=%d)",
               ctx->bd_addr[0], ctx->bd_addr[1], ctx->bd_addr[2],
               ctx->bd_addr[3], ctx->bd_addr[4], ctx->bd_addr[5], rc1, cname, rc2);
}

static bool bsa_open_and_register(carwith_bsa_ble_t *ctx) {
    if (!ctx) return false;
    ctx->mgt_open = false;
    ctx->registered = false;
    ctx->service_id = 0;
    ctx->last_attr = 0;
    ctx->service_started = 0;
    ctx->rx_attr_id = 0;
    ctx->tx_attr_id = 0;
    ctx->cccd_attr_id = 0;
    ctx->conn_id = 0;
    ctx->rx_len = 0;

    struct stat sst;
    if (stat("/var/run/bsa_server/bt-daemon-socket", &sst) != 0) {
        return false;
    }

    bsa_mgt_open_t mo;
    ctx->fn_MgtOpenInit(&mo);
    snprintf(mo.uipc_path, sizeof(mo.uipc_path), "/var/run/bsa_server/");
    mo.callback = bsa_mgt_cb;
    if (ctx->fn_MgtOpen(&mo) != 0) {
        ICCOA_LOGW(TAG, "BSA_MgtOpen(/var/run/bsa_server/) failed");
        return false;
    }
    ctx->mgt_open = true;
    ctx->need_reconnect = false;
    ctx->bsa_sock_ino = sst.st_ino;

    bsa_dm_cfg_t gcfg;
    ctx->fn_DmGetInit(&gcfg);
    if (ctx->fn_DmGet(&gcfg) == 0) {
        memcpy(ctx->bd_addr, gcfg.raw + 7, 6);
        ctx->has_bd_addr = true;
    }

    bsa_ble_enable_t ben;
    ctx->fn_BleEnInit(&ben);
    (void)ctx->fn_BleEn(&ben);

    bsa_ble_se_reg_t reg;
    ctx->fn_RegInit(&reg);
    reg.uuid.len = 2;
    reg.uuid.uu[0] = 0xfb; reg.uuid.uu[1] = 0xfc;
    reg.p_cback = bsa_ble_se_cb;
    if (ctx->fn_Reg(&reg) != 0) {
        ICCOA_LOGW(TAG, "BSA_BleSeAppRegister failed");
        return false;
    }
    ctx->server_if = reg.server_if;
    ctx->registered = true;

    bsa_ble_se_create_t cre;
    ctx->fn_CreInit(&cre);
    cre.server_if = ctx->server_if;
    fill_union_uuid(&cre.service_uuid, 0x00);
    cre.num_handle = 10;
    cre.is_primary = 1;
    if (ctx->fn_Cre(&cre) != 0) return false;
    for (int i = 0; i < 30 && ctx->service_id == 0; i++) usleep(50000);
    if (ctx->service_id == 0) {
        ICCOA_LOGW(TAG, "Timed out waiting for UnionShare CREATE_EVT");
        return false;
    }

    /* RX Write char (...9101) */
    bsa_ble_se_addchar_t ac;
    ctx->fn_AddInit(&ac);
    ac.is_descr = 0;
    ac.service_id = ctx->service_id;
    fill_union_uuid(&ac.char_uuid, 0x01);
    ac.perm = 0x0011;
    ac.property = 0x0c;
    ctx->last_attr = 0;
    (void)ctx->fn_Add(&ac);
    for (int i = 0; i < 30 && ctx->last_attr == 0; i++) usleep(50000);
    ctx->rx_attr_id = ctx->last_attr;

    /* TX Read+Notify char (...9102) */
    ctx->fn_AddInit(&ac);
    ac.is_descr = 0;
    ac.service_id = ctx->service_id;
    fill_union_uuid(&ac.char_uuid, 0x02);
    ac.perm = 0x0011;
    ac.property = 0x12;
    ctx->last_attr = 0;
    (void)ctx->fn_Add(&ac);
    for (int i = 0; i < 30 && ctx->last_attr == 0; i++) usleep(50000);
    ctx->tx_attr_id = ctx->last_attr;

    /* CCCD (0x2902) */
    ctx->fn_AddInit(&ac);
    ac.is_descr = 1;
    ac.service_id = ctx->service_id;
    ac.char_uuid.len = 2;
    ac.char_uuid.uu[0] = 0x02; ac.char_uuid.uu[1] = 0x29;
    ac.perm = 0x0011;
    ctx->last_attr = 0;
    (void)ctx->fn_Add(&ac);
    for (int i = 0; i < 30 && ctx->last_attr == 0; i++) usleep(50000);
    ctx->cccd_attr_id = ctx->last_attr;

    bsa_ble_se_start_t st;
    ctx->fn_StartInit(&st);
    st.service_id = ctx->service_id;
    st.sup_transport = 0;
    (void)ctx->fn_Start(&st);
    for (int i = 0; i < 30 && !ctx->service_started; i++) usleep(50000);

    apply_adv_packets(ctx);
    ICCOA_LOGI(TAG, "Cooperative BSA BLE UnionShare ready (sif=%u svc=%u rx=0x%04x tx=0x%04x cccd=0x%04x)",
               (unsigned)ctx->server_if, (unsigned)ctx->service_id,
               (unsigned)ctx->rx_attr_id, (unsigned)ctx->tx_attr_id, (unsigned)ctx->cccd_attr_id);
    return true;
}

static bool bsa_try_reconnect(carwith_bsa_ble_t *ctx) {
    if (!ctx) return false;
    ICCOA_LOGI(TAG, "Reconnecting to bsa_server after BT toggle/restart...");
    if (ctx->mgt_open && ctx->fn_MgtCloseInit && ctx->fn_MgtClose) {
        bsa_mgt_close_t mc;
        ctx->fn_MgtCloseInit(&mc);
        (void)ctx->fn_MgtClose(&mc);
        ctx->mgt_open = false;
    }
    usleep(500000);
    return bsa_open_and_register(ctx);
}

carwith_bsa_ble_t *carwith_bsa_ble_create(const carwith_ble_wifi_info_t *info) {
    carwith_bsa_ble_t *ctx = (carwith_bsa_ble_t *)calloc(1, sizeof(*ctx));
    if (!ctx) return NULL;
    pthread_mutex_init(&ctx->lock, NULL);
    if (info) ctx->wifi = *info;
    ctx->mtu = 247u;

    (void)dlopen("libasound.so.2", RTLD_LAZY | RTLD_GLOBAL);
    (void)dlopen("libfdk-aac.so.2", RTLD_LAZY | RTLD_GLOBAL);
    ctx->lib = dlopen("/usr/lib/libbsa.so", RTLD_LAZY);
    if (!ctx->lib) {
        ICCOA_LOGW(TAG, "dlopen(/usr/lib/libbsa.so) failed: %s (wireless BLE disabled)", dlerror());
        pthread_mutex_destroy(&ctx->lock);
        free(ctx);
        return NULL;
    }

    ctx->fn_MgtOpenInit  = dlsym(ctx->lib, "BSA_MgtOpenInit");
    ctx->fn_MgtOpen      = dlsym(ctx->lib, "BSA_MgtOpen");
    ctx->fn_MgtCloseInit = dlsym(ctx->lib, "BSA_MgtCloseInit");
    ctx->fn_MgtClose     = dlsym(ctx->lib, "BSA_MgtClose");
    ctx->fn_DmGetInit    = dlsym(ctx->lib, "BSA_DmGetConfigInit");
    ctx->fn_DmGet        = dlsym(ctx->lib, "BSA_DmGetConfig");
    ctx->fn_DmSetInit    = dlsym(ctx->lib, "BSA_DmSetConfigInit");
    ctx->fn_DmSet        = dlsym(ctx->lib, "BSA_DmSetConfig");
    ctx->fn_BleEnInit    = dlsym(ctx->lib, "BSA_BleEnableInit");
    ctx->fn_BleEn        = dlsym(ctx->lib, "BSA_BleEnable");
    ctx->fn_RegInit      = dlsym(ctx->lib, "BSA_BleSeAppRegisterInit");
    ctx->fn_Reg          = dlsym(ctx->lib, "BSA_BleSeAppRegister");
    ctx->fn_DeregInit    = dlsym(ctx->lib, "BSA_BleSeAppDeregisterInit");
    ctx->fn_Dereg        = dlsym(ctx->lib, "BSA_BleSeAppDeregister");
    ctx->fn_CreInit      = dlsym(ctx->lib, "BSA_BleSeCreateServiceInit");
    ctx->fn_Cre          = dlsym(ctx->lib, "BSA_BleSeCreateService");
    ctx->fn_AddInit      = dlsym(ctx->lib, "BSA_BleSeAddCharInit");
    ctx->fn_Add          = dlsym(ctx->lib, "BSA_BleSeAddChar");
    ctx->fn_StartInit    = dlsym(ctx->lib, "BSA_BleSeStartServiceInit");
    ctx->fn_Start        = dlsym(ctx->lib, "BSA_BleSeStartService");
    ctx->fn_StopInit     = dlsym(ctx->lib, "BSA_BleSeStopServiceInit");
    ctx->fn_Stop         = dlsym(ctx->lib, "BSA_BleSeStopService");
    ctx->fn_CloseInit    = dlsym(ctx->lib, "BSA_BleSeCloseInit");
    ctx->fn_Close        = dlsym(ctx->lib, "BSA_BleSeClose");
    ctx->fn_SendRspInit  = dlsym(ctx->lib, "BSA_BleSeSendRspInit");
    ctx->fn_SendRsp      = dlsym(ctx->lib, "BSA_BleSeSendRsp");
    ctx->fn_SendIndInit  = dlsym(ctx->lib, "BSA_BleSeSendIndInit");
    ctx->fn_SendInd      = dlsym(ctx->lib, "BSA_BleSeSendInd");

    if (!ctx->fn_MgtOpen || !ctx->fn_DmSet || !ctx->fn_Reg || !ctx->fn_Cre ||
        !ctx->fn_Add || !ctx->fn_Start || !ctx->fn_SendRsp || !ctx->fn_SendInd) {
        ICCOA_LOGW(TAG, "libbsa.so missing required BLE symbols");
        pthread_mutex_destroy(&ctx->lock);
        free(ctx);
        return NULL;
    }

    g_ble = ctx;
    if (!bsa_open_and_register(ctx)) {
        ICCOA_LOGW(TAG, "bsa_server not ready at startup -> keeping BLE context for auto-attach");
        ctx->need_reconnect = true;
    }
    return ctx;
}

void carwith_bsa_ble_update_wifi(carwith_bsa_ble_t *ctx, const carwith_ble_wifi_info_t *info) {
    if (!ctx || !info) return;
    pthread_mutex_lock(&ctx->lock);
    ctx->wifi = *info;
    pthread_mutex_unlock(&ctx->lock);
    if (ctx->mgt_open && ctx->registered) {
        apply_adv_packets(ctx);
    }
}

void carwith_bsa_ble_set_advertising(carwith_bsa_ble_t *ctx, bool enable) {
    if (!ctx || !ctx->fn_DmSetInit || !ctx->fn_DmSet) return;
    ctx->adv_enabled = enable;
    if (!enable) {
        if (!ctx->mgt_open) {
            ICCOA_LOGI(TAG, "BLE advertising STOPPED (bsa already detached)");
            return;
        }
        /* Close any active CarWith BLE GATT link first so no SMP timeout lingers */
        if (ctx->conn_id != 0u && ctx->fn_CloseInit && ctx->fn_Close) {
            bsa_ble_se_close_t cl;
            ctx->fn_CloseInit(&cl);
            cl.conn_id = ctx->conn_id;
            (void)ctx->fn_Close(&cl);
            ctx->conn_id = 0u;
        }
        /* Clear 0xFCFB ADV payload and set BOTH ble_discoverable=0 AND ble_connectable=0!
         * Leaving ble_connectable=1 previously kept Broadcom transmitting 0xFCFB ADV_IND 24/7! */
        bsa_dm_cfg_t scfg;
        ctx->fn_DmSetInit(&scfg);
        *(uint32_t *)(scfg.raw + 0x000) = 0x00002000u; /* BSA_DM_CONFIG_BLE_VISIBILITY_MASK */
        scfg.raw[0x004] = 1;
        scfg.raw[0x209] = 0u; /* ble_discoverable = 0 */
        scfg.raw[0x20a] = 0u; /* ble_connectable = 0 (actually halts ADV_IND!) */
        int rc = ctx->fn_DmSet(&scfg);
        ICCOA_LOGI(TAG, "BLE advertising PAUSED (ble_disc=0 ble_conn=0 rc=%d)", rc);
        return;
    }

    if (ctx->need_reconnect || !ctx->mgt_open || !ctx->registered) {
        if (!bsa_try_reconnect(ctx)) return;
    }
    ctx->adv_serial = (ctx->adv_serial >= 250u) ? 1u : (uint8_t)(ctx->adv_serial + 1u);
    apply_adv_packets(ctx);
    bsa_dm_cfg_t scfg;
    ctx->fn_DmSetInit(&scfg);
    *(uint32_t *)(scfg.raw + 0x000) = 0x00002000u; /* BSA_DM_CONFIG_BLE_VISIBILITY_MASK */
    scfg.raw[0x004] = 1;
    scfg.raw[0x209] = 1u; /* ble_discoverable */
    scfg.raw[0x20a] = 1u; /* ble_connectable */
    int rc = ctx->fn_DmSet(&scfg);
    if (rc != 0) {
        ICCOA_LOGW(TAG, "BLE advertising ENABLED returned rc=%d -> reconnecting BSA", rc);
        if (bsa_try_reconnect(ctx)) {
            rc = ctx->fn_DmSet(&scfg);
        }
    }
    ICCOA_LOGI(TAG, "BLE advertising ENABLED (serial=%u rc=%d)",
               (unsigned)ctx->adv_serial, rc);
}

void carwith_bsa_ble_poll_reconnect(carwith_bsa_ble_t *ctx) {
    if (!ctx || !ctx->adv_enabled) return;
    struct stat sst;
    if (stat("/var/run/bsa_server/bt-daemon-socket", &sst) != 0) {
        ctx->need_reconnect = true;
        return;
    }
    if (ctx->mgt_open && sst.st_ino != ctx->bsa_sock_ino) {
        ICCOA_LOGI(TAG, "Detected bsa_server socket restart (ino %lu -> %lu) -> reconnecting",
                   (unsigned long)ctx->bsa_sock_ino, (unsigned long)sst.st_ino);
        ctx->need_reconnect = true;
    }
    if (ctx->need_reconnect || !ctx->mgt_open || !ctx->registered) {
        if (bsa_try_reconnect(ctx) && ctx->adv_enabled) {
            carwith_bsa_ble_set_advertising(ctx, true);
        }
        return;
    }
    /* Every ~30s (20 x 1.5s standby poll), silently re-assert BLE discoverability in case
     * factory btd called BTM_SetDiscoverability(mode=0) after classic BT activity. */
    if (ctx->adv_enabled && ctx->mgt_open && ctx->conn_id == 0u) {
        if (++ctx->poll_ticks >= 20u) {
            ctx->poll_ticks = 0u;
            bsa_dm_cfg_t scfg;
            ctx->fn_DmSetInit(&scfg);
            *(uint32_t *)(scfg.raw + 0x000) = 0x00002000u;
            scfg.raw[0x004] = 1;
            scfg.raw[0x209] = 1u;
            scfg.raw[0x20a] = 1u;
            int rc = ctx->fn_DmSet(&scfg);
            if (rc != 0) {
                ctx->need_reconnect = true;
            }
        }
    }
}

bool carwith_bsa_ble_get_bd_addr(const carwith_bsa_ble_t *ctx, uint8_t out_6b[6]) {
    if (!ctx || !ctx->has_bd_addr || !out_6b) return false;
    memcpy(out_6b, ctx->bd_addr, 6);
    return true;
}

bool carwith_bsa_ble_is_ready(const carwith_bsa_ble_t *ctx) {
    return ctx && ctx->mgt_open && ctx->registered && !ctx->need_reconnect;
}

void carwith_bsa_ble_destroy(carwith_bsa_ble_t *ctx) {
    if (!ctx) return;
    if (ctx->mgt_open) {
        carwith_bsa_ble_set_advertising(ctx, false);
        if (ctx->registered && ctx->fn_DeregInit && ctx->fn_Dereg) {
            bsa_ble_se_dereg_t dr;
            ctx->fn_DeregInit(&dr);
            dr.server_if = ctx->server_if;
            (void)ctx->fn_Dereg(&dr);
        }
        if (ctx->fn_MgtCloseInit && ctx->fn_MgtClose) {
            bsa_mgt_close_t mc;
            ctx->fn_MgtCloseInit(&mc);
            (void)ctx->fn_MgtClose(&mc);
        }
    }
    if (g_ble == ctx) g_ble = NULL;
    pthread_mutex_destroy(&ctx->lock);
    /* Intentionally do NOT dlclose(libbsa.so) while BSA internal worker thread exits */
    free(ctx);
}
