#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "../common/carwith_protocol.h"
#include "../stage5/carwith_bsa_ble.h"
#include "../stage5/carwith_wifi_ap.h"
#include "carwith_alsa.h"
#include "carwith_ipc.h"
#include "carwith_vaapi.h"
#include "iccoa_common.h"
#include "iccoa_crypto.h"
#include "iccoa_session.h"
#include "iccoa_vehicle.h"
#include "linux_aoa_usb.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#define TAG "CW_LINK"

void stage4_platform_get_peer_label(char *out, size_t cap);
void stage4_platform_clear_peer_label(void);

static volatile sig_atomic_t g_stop = 0;

static void on_sig(int sig) {
    (void)sig;
    g_stop = 1;
}

static void mkdir_p(const char *path) {
    char tmp[256];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            (void)mkdir(tmp, 0755);
            *p = '/';
        }
    }
    (void)mkdir(tmp, 0755);
}

static int x11_err_ignore(Display *d, XErrorEvent *e) {
    (void)d;
    (void)e;
    return 0;
}

typedef struct {
    Display *dpy;
    Window   root;
    Atom     atom_stat;
    Atom     atom_peer;
    Atom     atom_layout;
    Atom     atom_wheel;

    int      cmd_sock;

    int      pub_state;
    int      pub_w;
    int      pub_h;
    int      pub_fps;
    char     pub_peer[128];

    int      gear;
    bool     reverse_yield;
    bool     view_active;
    bool     day_mode;
    bool     layout_fullscreen;
    bool     has_layout_mode;
    uint64_t layout_mode_changed_ms;
    uint64_t last_layout_poll_ms;
    uint32_t last_wheel_seq;

    bool     want_reconnect;
    bool     want_res_switch;
    bool     want_reset_aoa;
    bool     want_disconnect;
    bool     want_idr;
    bool     want_ap_apply;
    bool     want_repair;
    bool     want_unpair;
} link_ctrl_t;

static void publish_link_status(link_ctrl_t *c, int state, int w, int h, int fps, const char *peer) {
    if (!c->dpy) return;
    if (!peer) peer = "";
    bool chg = (state != c->pub_state || w != c->pub_w || h != c->pub_h ||
                fps != c->pub_fps || strcmp(peer, c->pub_peer) != 0);
    if (!chg) return;

    unsigned long vals[4] = {
        (unsigned long)(state > 0 ? state : 0),
        (unsigned long)(w > 0 ? w : 0),
        (unsigned long)(h > 0 ? h : 0),
        (unsigned long)(fps > 0 ? fps : 0)
    };
    XChangeProperty(c->dpy, c->root, c->atom_stat, XA_CARDINAL, 32,
                    PropModeReplace, (const unsigned char *)vals, 4);
    XChangeProperty(c->dpy, c->root, c->atom_peer, XA_STRING, 8,
                    PropModeReplace, (const unsigned char *)peer, (int)strlen(peer));
    XFlush(c->dpy);

    c->pub_state = state;
    c->pub_w     = w;
    c->pub_h     = h;
    c->pub_fps   = fps;
    snprintf(c->pub_peer, sizeof(c->pub_peer), "%s", peer);
}

static bool read_root_cardinals(Display *dpy, Window root, Atom atom, unsigned long *out, unsigned long want) {
    if (!dpy || atom == None) return false;
    Atom type = None;
    int fmt = 0;
    unsigned long n = 0, extra = 0;
    unsigned char *data = NULL;
    bool ok = false;
    if (XGetWindowProperty(dpy, root, atom, 0, (long)want, False, XA_CARDINAL,
                           &type, &fmt, &n, &extra, &data) == Success &&
        data && type == XA_CARDINAL && fmt == 32 && n >= want) {
        const unsigned long *v = (const unsigned long *)data;
        for (unsigned long i = 0; i < want; i++) out[i] = v[i];
        ok = true;
    }
    if (data) XFree(data);
    return ok;
}

static void sync_layout_and_wheel_from_x11(link_ctrl_t *c, iccoa_session_t *sess,
                                           iccoa_nvdec_t *nvdec, const iccoa_config_t *cfg) {
    if (!c->dpy) return;
    bool layout_dirty = false;
    while (XPending(c->dpy) > 0) {
        XEvent ev;
        XNextEvent(c->dpy, &ev);
        if (ev.type == PropertyNotify && ev.xproperty.window == c->root &&
            ev.xproperty.state == PropertyNewValue) {
            if (ev.xproperty.atom == c->atom_layout) {
                layout_dirty = true;
            } else if (ev.xproperty.atom == c->atom_wheel) {
                unsigned long wv[4] = {0};
                if (read_root_cardinals(c->dpy, c->root, c->atom_wheel, wv, 4)) {
                    uint32_t seq = (uint32_t)wv[0];
                    if (seq != 0u && seq != c->last_wheel_seq) {
                        c->last_wheel_seq = seq;
                        int keycode   = (int)wv[1];
                        int action    = (int)wv[2];
                        int raw_state = (int)wv[3];
                        ICCOA_LOGI(TAG, "Wheel X11 key=%d act=%d seq=%u", keycode, action, (unsigned)seq);
                        if (sess && iccoa_session_is_alive(sess)) {
                            iccoa_session_on_key_event(sess, action, keycode, 1, 0, raw_state);
                        }
                    }
                }
            }
        }
    }

    uint64_t now_ms = iccoa_monotonic_ms();
    if (!layout_dirty && (now_ms - c->last_layout_poll_ms) < 1000u) {
        return;
    }
    c->last_layout_poll_ms = now_ms;

    unsigned long lv[6] = {0};
    if (read_root_cardinals(c->dpy, c->root, c->atom_layout, lv, 6)) {
        int lw         = (int)lv[0];
        uint32_t flags = (uint32_t)lv[2];
        int gear       = (int)lv[3];
        bool day_mode  = (lv[4] != 0ul);
        bool rev_yield = ((flags & CW_FLAG_REVERSE_YIELD) != 0u) || (gear == CW_GEAR_R);
        bool active    = ((flags & CW_FLAG_ACTIVE) != 0u) && !rev_yield;
        bool is_full   = (lw > 1220) || ((flags & CW_FLAG_FULLSCREEN) != 0u);

        bool vis_changed = (active != c->view_active || rev_yield != c->reverse_yield);
        bool gear_changed = (gear != c->gear);
        bool day_changed = (day_mode != c->day_mode);

        c->gear          = gear;
        c->reverse_yield = rev_yield;
        c->view_active   = active;
        c->day_mode      = day_mode;
        if (active && !rev_yield) {
            if (!c->has_layout_mode) {
                c->layout_fullscreen = is_full;
                c->has_layout_mode = true;
                c->layout_mode_changed_ms = now_ms;
            } else if (is_full != c->layout_fullscreen) {
                c->layout_fullscreen = is_full;
                c->layout_mode_changed_ms = now_ms;
            }
        }

        if (nvdec && (vis_changed)) {
            iccoa_nvdec_set_hidden(nvdec, (!active || rev_yield) ? 1 : 0);
        }
        if (sess && iccoa_session_is_alive(sess)) {
            if (gear_changed) {
                iccoa_vehicle_status_t vst;
                memset(&vst, 0, sizeof(vst));
                vst.valid = 1;
                if (gear == CW_GEAR_R) { vst.iccoa_gear = 1; snprintf(vst.gear_str, sizeof(vst.gear_str), "R"); }
                else if (gear == CW_GEAR_N) { vst.iccoa_gear = 2; snprintf(vst.gear_str, sizeof(vst.gear_str), "N"); }
                else if (gear == CW_GEAR_D) { vst.iccoa_gear = 3; snprintf(vst.gear_str, sizeof(vst.gear_str), "D"); }
                else { vst.iccoa_gear = 0; snprintf(vst.gear_str, sizeof(vst.gear_str), "P"); }
                vst.standstill = (gear == CW_GEAR_P) ? 1 : 0;
                iccoa_session_on_vehicle_status(sess, &vst);
            }
            if (vis_changed) {
                if (rev_yield) {
                    iccoa_session_on_view_rect(sess, ICCOA_VIEW_HIDDEN_OCCLUDED, 0, 0, 0, 0);
                } else if (active) {
                    int vw = (cfg && cfg->video_w > 200) ? (int)cfg->video_w : 1920;
                    int vh = (cfg && cfg->video_h > 200) ? (int)cfg->video_h : 1200;
                    iccoa_session_on_view_rect(sess, ICCOA_VIEW_CUSTOM_VISIBLE, 0, 0, vw, vh);
                    (void)iccoa_session_send_foreground(sess, true);
                    (void)iccoa_session_request_idr(sess, "layout_visible_restore");
                }
            }
            if (day_changed) {
                int dn_rc = iccoa_session_send_day_night(sess, !day_mode);
                ICCOA_LOGI(TAG, "day/night layout change -> notify phone is_night=%d rc=%d", !day_mode ? 1 : 0, dn_rc);
            }
        }
    }
}

static void handle_touch_pkt(iccoa_session_t *sess, iccoa_nvdec_t *nvdec,
                             const iccoa_config_t *cfg, const CwLinkCmdPkt *pkt) {
    if (!sess || !iccoa_session_is_alive(sess)) return;
    /* carwith_view4 already maps touch coordinates directly into the decoded H.264
 * VirtualDisplay space (dec_w x dec_h, e.g. the phone's current VirtualDisplay resolution).
     * Send both UIBC width/height and (x0,y0) in that exact VirtualDisplay space so
     * both raw VirtualDisplay injection and normalized injection hit with 0px offset! */
    int uw = (cfg && cfg->video_w > 0) ? (int)cfg->video_w : 1920;
    int uh = (cfg && cfg->video_h > 0) ? (int)cfg->video_h : 1100;
    if (nvdec) {
        iccoa_nvdec_stats_t nst;
        iccoa_nvdec_get_stats(nvdec, &nst);
        if (nst.dec_w > 16 && nst.dec_h > 16) {
            uw = nst.dec_w;
            uh = nst.dec_h;
        }
    }
    static uint32_t s_touch_log = 0u;
    if ((pkt->arg0 == 0 || (pkt->arg0 == 1 && pkt->arg1 == 3)) && s_touch_log < 20u) {
        s_touch_log++;
        ICCOA_LOGI(TAG, "UIBC phase=%d mask=%d wh=%dx%d p0=(%d,%d) p1=(%d,%d)",
                   pkt->arg0, pkt->arg1, uw, uh, pkt->x0, pkt->y0, pkt->x1, pkt->y1);
    }
    iccoa_session_on_touch_direct_wh(sess, pkt->arg0, pkt->arg1, uw, uh,
                                     pkt->x0, pkt->y0, pkt->x1, pkt->y1);
}

static void drain_cmd_socket(link_ctrl_t *c, iccoa_session_t *sess,
                             iccoa_nvdec_t *nvdec, const iccoa_config_t *cfg) {
    if (c->cmd_sock < 0) return;
    CwLinkCmdPkt pkt;
    for (int iter = 0; iter < 64; iter++) {
        ssize_t n = recvfrom(c->cmd_sock, &pkt, sizeof(pkt), MSG_DONTWAIT, NULL, NULL);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            break;
        }
        if ((size_t)n < sizeof(pkt) || pkt.magic != CW_LINK_CMD_MAGIC) continue;
        switch (pkt.kind) {
        case CW_CMD_TOUCH:
            handle_touch_pkt(sess, nvdec, cfg, &pkt);
            break;
        case CW_CMD_KEY:
            if (sess && iccoa_session_is_alive(sess)) {
                iccoa_session_on_key_event(sess, pkt.arg1, pkt.arg0, 1, 0, 0);
            }
            break;
        case CW_CMD_VISIBLE: {
            bool vis = (pkt.arg0 != 0);
            if (nvdec) iccoa_nvdec_set_hidden(nvdec, vis ? 0 : 1);
            if (sess && iccoa_session_is_alive(sess)) {
                if (vis) {
                    int vw = pkt.x0 > 200 ? pkt.x0 : (cfg ? (int)cfg->video_w : 1920);
                    int vh = pkt.y0 > 200 ? pkt.y0 : (cfg ? (int)cfg->video_h : 1200);
                    iccoa_session_on_view_rect(sess, ICCOA_VIEW_CUSTOM_VISIBLE, 0, 0, vw, vh);
                    (void)iccoa_session_send_foreground(sess, true);
                    (void)iccoa_session_request_idr(sess, "view_visible");
                } else {
                    iccoa_session_on_view_rect(sess, ICCOA_VIEW_HIDDEN_OCCLUDED, 0, 0, 0, 0);
                }
            }
            break;
        }
        case CW_CMD_THEME:
            c->day_mode = (pkt.arg0 != 0);
            if (sess && iccoa_session_is_alive(sess)) {
                (void)iccoa_session_send_day_night(sess, !c->day_mode);
            }
            break;
        case CW_CMD_IDR:
            c->want_idr = true;
            if (sess && iccoa_session_is_alive(sess)) {
                (void)iccoa_session_request_idr(sess, "ui_req");
                c->want_idr = false;
            }
            break;
        case CW_CMD_DISCONNECT:
            c->want_disconnect = true;
            break;
        case CW_CMD_RECONNECT:
            c->want_reconnect = true;
            if (pkt.arg0 != 0) c->want_reset_aoa = true;
            break;
        case CW_CMD_AP_APPLY:
            c->want_ap_apply = true;
            break;
        case CW_CMD_REPAIR:
            c->want_repair = true;
            break;
        case CW_CMD_UNPAIR:
            c->want_unpair = true;
            break;
        default:
            break;
        }
    }
}

static int open_cmd_sock(void) {
    mkdir_p(CARWITH_RUN_DIR);
    unlink(CARWITH_LINK_SOCK_PATH);
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", CARWITH_LINK_SOCK_PATH);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    chmod(CARWITH_LINK_SOCK_PATH, 0660);
    return fd;
}

int main(int argc, char **argv) {
    const char *log_path = "/tmp/carwith-0.1.0/logs/carwith-link.log";
    const char *persist_dir = "/tmp/carwith-0.1.0/link_state";
    const char *alsa_dev = "app_out_chromium";
    uint16_t target_vid = 0u; /* Any ICCOA-compatible phone VID (Xiaomi/OPPO/vivo/etc.) */

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--log") == 0 && i + 1 < argc) log_path = argv[++i];
        else if (strcmp(argv[i], "--alsa-dev") == 0 && i + 1 < argc) alsa_dev = argv[++i];
        else if (strcmp(argv[i], "--vid") == 0 && i + 1 < argc) target_vid = (uint16_t)strtoul(argv[++i], NULL, 0);
    }

    mkdir_p("/tmp/carwith-0.1.0/logs");
    mkdir_p(persist_dir);
    mkdir_p(CARWITH_RUN_DIR);

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);
    (void)setpriority(PRIO_PROCESS, 0, -2);

    iccoa_log_init(log_path, ICCOA_LOG_INFO, false);
    ICCOA_LOGI(TAG, "carwith-link Stage 4 starting (persist=%s alsa=%s)", persist_dir, alsa_dev);

    link_ctrl_t ctrl;
    memset(&ctrl, 0, sizeof(ctrl));
    ctrl.pub_state = -1;
    ctrl.view_active = true;
    ctrl.day_mode = true;
    ctrl.gear = CW_GEAR_P;
    ctrl.cmd_sock = open_cmd_sock();
    if (ctrl.cmd_sock < 0) {
        ICCOA_LOGW(TAG, "Failed creating %s: %s", CARWITH_LINK_SOCK_PATH, strerror(errno));
    }

    const char *disp = getenv("DISPLAY");
    ctrl.dpy = XOpenDisplay((disp && disp[0]) ? disp : ":0.0");
    if (ctrl.dpy) {
        XSetErrorHandler(x11_err_ignore);
        ctrl.root        = DefaultRootWindow(ctrl.dpy);
        ctrl.atom_stat   = XInternAtom(ctrl.dpy, CARWITH_LINK_STAT_ATOM, False);
        ctrl.atom_peer   = XInternAtom(ctrl.dpy, CARWITH_LINK_PEER_ATOM, False);
        ctrl.atom_layout = XInternAtom(ctrl.dpy, CARWITH_LAYOUT_ATOM, False);
        ctrl.atom_wheel  = XInternAtom(ctrl.dpy, CARWITH_WHEEL_ATOM, False);
        XSelectInput(ctrl.dpy, ctrl.root, PropertyChangeMask);
    } else {
        ICCOA_LOGW(TAG, "XOpenDisplay failed; X11 IPC degraded");
    }

    iccoa_config_t cfg;
    iccoa_config_init_defaults(&cfg);
    static const uint8_t tesla_id[6] = { 'T', 'S', 'L', 'A', '0', '1' };
    iccoa_config_set_car_id(&cfg, tesla_id);
    snprintf(cfg.short_name, sizeof(cfg.short_name), "Tesla CarWith");
    snprintf(cfg.model_id, sizeof(cfg.model_id), "00000000");
    snprintf(cfg.persist_dir, sizeof(cfg.persist_dir), "%s", persist_dir);
    snprintf(cfg.log_path, sizeof(cfg.log_path), "%s", log_path);
    int init_mode = 1;
    FILE *sfp = fopen(STAGE4_SETTINGS_FILE, "r");
    if (sfp) {
        char line[128];
        while (fgets(line, sizeof(line), sfp)) {
            int val = 0;
            if (sscanf(line, "wide_canvas=%d", &val) == 1) init_mode = val;
        }
        fclose(sfp);
    }
    /* Seed current Split/Fullscreen layout before selecting initial adaptive canvas */
    sync_layout_and_wheel_from_x11(&ctrl, NULL, NULL, NULL);
    /* Xiaomi CarWith scales requested size by ~1.2x (1280x734 -> 1536x880 exact 1920:1100
     * aspect ratio; 1024x888 -> exact 1180:1020 split ratio). Mode 2 adapts automatically. */
    bool init_full = (init_mode == 1) || (init_mode == 2 && ctrl.layout_fullscreen);
    cfg.video_w  = init_full ? 1280u : 1024u;
    cfg.video_h  = init_full ? 734u  : 888u;
    cfg.screen_w = cfg.video_w;
    cfg.screen_h = cfg.video_h;
    cfg.dpi      = 200u;
    cfg.real_dpi = 200u;
    cfg.fps      = 30u;
    cfg.work_modes = ICCOA_WORK_MODE_NORMAL_CAST;
    cfg.support_hevc = false;
    (void)system("sysctl -w net.ipv4.tcp_low_latency=1 >/dev/null 2>&1 || true");

    /* Stage 5: Start SoftAP + Cooperative BSA BLE FIRST so real_bt car_id is unified
     * across BOTH USB AOA and Wireless BLE (single car entry on phone, shared crypto & PIN!) */
    bool ble_enabled  = true;
    bool ap_enabled   = true;
    bool ap_share_net = true;
    int  nav_volume   = 100;
    char ap_psk[32]   = "246813579";
    {
        FILE *sfp_ap = fopen(STAGE4_SETTINGS_FILE, "r");
        if (sfp_ap) {
            char line_ap[128];
            while (fgets(line_ap, sizeof(line_ap), sfp_ap)) {
                int v_int = 0;
                char v_psk[32] = {0};
                if (sscanf(line_ap, "ble_enabled=%d", &v_int) == 1) ble_enabled = (v_int != 0);
                else if (sscanf(line_ap, "ap_enabled=%d", &v_int) == 1) ap_enabled = (v_int != 0);
                else if (sscanf(line_ap, "ap_share_net=%d", &v_int) == 1) ap_share_net = (v_int != 0);
                else if (sscanf(line_ap, "nav_volume=%d", &v_int) == 1) {
                    nav_volume = (v_int < 10) ? 10 : ((v_int > 100) ? 100 : v_int);
                } else if (sscanf(line_ap, "ap_psk=%31s", v_psk) == 1 && strlen(v_psk) >= 8u) {
                    snprintf(ap_psk, sizeof(ap_psk), "%s", v_psk);
                }
            }
            fclose(sfp_ap);
        }
    }
    carwith_wifi_ap_t *wifi_ap = carwith_wifi_ap_start("TeslaCW-5G", ap_psk, 5745u);
    if (wifi_ap && (!ap_enabled || !ap_share_net)) {
        (void)carwith_wifi_ap_reconfigure(wifi_ap, ap_enabled, ap_psk, ap_share_net);
    }
    carwith_wifi_ap_info_t ap_info;
    memset(&ap_info, 0, sizeof(ap_info));
    bool has_wifi = carwith_wifi_ap_get_info(wifi_ap, &ap_info);

    carwith_ble_wifi_info_t ble_info;
    memset(&ble_info, 0, sizeof(ble_info));
    snprintf(ble_info.car_name, sizeof(ble_info.car_name), "Tesla CarWith");
    if (has_wifi) {
        snprintf(ble_info.ssid, sizeof(ble_info.ssid), "%s", ap_info.ssid);
        snprintf(ble_info.psk, sizeof(ble_info.psk), "%s", ap_info.psk);
        snprintf(ble_info.bssid, sizeof(ble_info.bssid), "%s", ap_info.bssid);
        snprintf(ble_info.ip, sizeof(ble_info.ip), "%s", ap_info.ip);
        ble_info.freq_mhz  = ap_info.freq_mhz;
        ble_info.auth_port = ICCOA_PORT_AUTH;
        ble_info.wifi_type = 1002; /* SoftAP */
    }
    carwith_bsa_ble_t *ble = carwith_bsa_ble_create(&ble_info);
    bool has_real_bt_id = false;
    if (ble) {
        uint8_t real_bt[6] = {0};
        if (carwith_bsa_ble_get_bd_addr(ble, real_bt)) {
            iccoa_config_set_car_id(&cfg, real_bt);
            has_real_bt_id = true;
        }
        carwith_bsa_ble_set_advertising(ble, ble_enabled && ap_enabled);
    }

    iccoa_crypto_ctx_t crypto;
    if (iccoa_crypto_init(&crypto, persist_dir) != ICCOA_OK) {
        ICCOA_LOGE(TAG, "iccoa_crypto_init failed");
        return 1;
    }
    (void)iccoa_crypto_load_or_create_identity(&crypto, &cfg);

    linux_aoa_usb_cfg_t ucfg;
    memset(&ucfg, 0, sizeof(ucfg));
    ucfg.cfg         = &cfg;
    ucfg.target_vid  = target_vid;
    ucfg.aoa_wait_ms = 8000u;
    linux_aoa_usb_t *usb = linux_aoa_usb_create(&ucfg);
    if (!usb) {
        ICCOA_LOGE(TAG, "linux_aoa_usb_create failed");
        iccoa_crypto_free(&crypto);
        return 1;
    }

    iccoa_nvdec_config_t nvcfg;
    memset(&nvcfg, 0, sizeof(nvcfg));
    nvcfg.win_w = (int)cfg.video_w;
    nvcfg.win_h = (int)cfg.video_h;
    iccoa_nvdec_t *nvdec = iccoa_nvdec_create(&nvcfg);

    char audio_dev_buf[64] = {0};
    snprintf(audio_dev_buf, sizeof(audio_dev_buf), "%s", alsa_dev);
    {
        FILE *afp = fopen(STAGE4_SETTINGS_FILE, "r");
        if (afp) {
            char line[128];
            while (fgets(line, sizeof(line), afp)) {
                char val[64] = {0};
                if (sscanf(line, "audio_dev=%63s", val) == 1 && val[0]) {
                    snprintf(audio_dev_buf, sizeof(audio_dev_buf), "%s", val);
                }
            }
            fclose(afp);
        }
    }
    iccoa_audio_config_t aucfg;
    memset(&aucfg, 0, sizeof(aucfg));
    aucfg.playback_dev = audio_dev_buf;
    aucfg.start_worker = 1;
    iccoa_audio_t *audio = iccoa_audio_create(&aucfg);
    if (audio) iccoa_audio_set_volume(audio, nav_volume);

    publish_link_status(&ctrl, CW_LINK_AOA_WAIT, 0, 0, 0, "");

    /* Do not blindly reset existing AOA (18d1:2d00) on startup; rapid USB resets trip
     * Linux xhci/hub 'connect rate limit exceeded'. Only reset on pre-auth failure or request. */
    bool reset_next_aoa = false;
    bool fast_res_reconnect = false;
    uint64_t usb_backoff_until_ms = 0u;
    int usb_stale_strikes = 0;
    while (!g_stop) {
        drain_cmd_socket(&ctrl, NULL, nvdec, &cfg);
        sync_layout_and_wheel_from_x11(&ctrl, NULL, nvdec, &cfg);

        int canvas_mode = 1;
        {
            /* 1=全屏优先(1280x734->1536x880), 0=分屏优先(1024x888), 2=自适应铺满(随分屏/全屏切换自动重连) */
            FILE *sfp2 = fopen(STAGE4_SETTINGS_FILE, "r");
            if (sfp2) {
                char line2[128];
                while (fgets(line2, sizeof(line2), sfp2)) {
                    int val2 = 0;
                    if (sscanf(line2, "wide_canvas=%d", &val2) == 1) canvas_mode = val2;
                }
                fclose(sfp2);
            }
            bool want_full_res = (canvas_mode == 1) || (canvas_mode == 2 && ctrl.layout_fullscreen);
            uint16_t nw = want_full_res ? 1280u : 1024u;
            uint16_t nh = want_full_res ? 734u  : 888u;
            uint16_t ndpi = 200u;
            if (cfg.video_w != nw || cfg.video_h != nh || cfg.dpi != ndpi) {
                cfg.video_w  = nw;
                cfg.video_h  = nh;
                cfg.screen_w = nw;
                cfg.screen_h = nh;
                cfg.dpi      = ndpi;
                cfg.real_dpi = ndpi;
                ICCOA_LOGI(TAG, "Updated CarWith canvas config: %ux%u @ %udpi (mode=%d full=%d)",
                           nw, nh, ndpi, canvas_mode, ctrl.layout_fullscreen ? 1 : 0);
            }
        }

        if (ctrl.want_reset_aoa || reset_next_aoa) {
            ctrl.want_reset_aoa = false;
            reset_next_aoa = false;
            (void)linux_aoa_usb_reset_existing_aoa(usb);
        }
        ctrl.want_reconnect = false;
        ctrl.want_res_switch = false;
        ctrl.want_disconnect = false;

        int crc = ICCOA_ERR_NOT_FOUND;
        if (iccoa_monotonic_ms() >= usb_backoff_until_ms) {
            crc = linux_aoa_usb_connect(usb);
        }
        bool use_wifi = false;
        if (crc != ICCOA_OK) {
            if (has_wifi && ble_enabled && ap_enabled) {
                use_wifi = true;
            } else {
                if (ble) carwith_bsa_ble_set_advertising(ble, false);
                uint32_t cd_ms = linux_aoa_usb_cooldown_left_ms(usb);
                char pbuf[64] = "";
                if (cd_ms > 0u) {
                    snprintf(pbuf, sizeof(pbuf), "USB_COOLDOWN:%u", (unsigned)((cd_ms + 999u) / 1000u));
                }
                publish_link_status(&ctrl, CW_LINK_AOA_WAIT, 0, 0, 0, pbuf);
                for (int w = 0; w < 10 && !g_stop && !ctrl.want_reconnect && !ctrl.want_ap_apply; w++) {
                    drain_cmd_socket(&ctrl, NULL, nvdec, &cfg);
                    sync_layout_and_wheel_from_x11(&ctrl, NULL, nvdec, &cfg);
                    iccoa_sleep_ms(50u);
                }
                if (ctrl.want_ap_apply) {
                    ctrl.want_ap_apply = false;
                    bool new_ble = ble_enabled, new_en = ap_enabled, new_share = ap_share_net;
                    int new_vol = nav_volume;
                    char new_psk[32];
                    snprintf(new_psk, sizeof(new_psk), "%s", ap_psk);
                    FILE *sfp_ap0 = fopen(STAGE4_SETTINGS_FILE, "r");
                    if (sfp_ap0) {
                        char line_ap0[128];
                        while (fgets(line_ap0, sizeof(line_ap0), sfp_ap0)) {
                            int v_int = 0;
                            char v_psk[32] = {0};
                            if (sscanf(line_ap0, "ble_enabled=%d", &v_int) == 1) new_ble = (v_int != 0);
                            else if (sscanf(line_ap0, "ap_enabled=%d", &v_int) == 1) new_en = (v_int != 0);
                            else if (sscanf(line_ap0, "ap_share_net=%d", &v_int) == 1) new_share = (v_int != 0);
                            else if (sscanf(line_ap0, "nav_volume=%d", &v_int) == 1) {
                                new_vol = (v_int < 10) ? 10 : ((v_int > 100) ? 100 : v_int);
                            } else if (sscanf(line_ap0, "ap_psk=%31s", v_psk) == 1 && strlen(v_psk) >= 8u) {
                                snprintf(new_psk, sizeof(new_psk), "%s", v_psk);
                            }
                        }
                        fclose(sfp_ap0);
                    }
                    bool ap_changed = (new_en != ap_enabled) || (new_share != ap_share_net) || (strcmp(new_psk, ap_psk) != 0);
                    ble_enabled  = new_ble;
                    ap_enabled   = new_en;
                    ap_share_net = new_share;
                    if (new_vol != nav_volume) {
                        nav_volume = new_vol;
                        if (audio) iccoa_audio_set_volume(audio, nav_volume);
                    }
                    snprintf(ap_psk, sizeof(ap_psk), "%s", new_psk);
                    if (wifi_ap && ap_changed) {
                        (void)carwith_wifi_ap_reconfigure(wifi_ap, ap_enabled, ap_psk, ap_share_net);
                        if (carwith_wifi_ap_get_info(wifi_ap, &ap_info) && ble) {
                            snprintf(ble_info.psk, sizeof(ble_info.psk), "%s", ap_info.psk);
                            carwith_bsa_ble_update_wifi(ble, &ble_info);
                        }
                    }
                    if (ble) carwith_bsa_ble_set_advertising(ble, ble_enabled && ap_enabled);
                }
                continue;
            }
        }

        stage4_platform_clear_peer_label();
        if (!use_wifi) {
            if (ble) carwith_bsa_ble_set_advertising(ble, false);
            publish_link_status(&ctrl, CW_LINK_AUTH, (int)cfg.video_w, (int)cfg.video_h, (int)cfg.fps, "Xiaomi Phone");
        } else {
            if (ble) carwith_bsa_ble_set_advertising(ble, ble_enabled && ap_enabled);
            publish_link_status(&ctrl, CW_LINK_AOA_WAIT, 0, 0, 0, "");
        }

        iccoa_session_options_t sopts;
        memset(&sopts, 0, sizeof(sopts));
        sopts.cfg                         = &cfg;
        sopts.crypto                      = &crypto;
        sopts.nvdec                       = nvdec;
        sopts.audio                       = audio;
        sopts.cluster_shm                 = (iccoa_cluster_shm_t *)&ctrl; /* hook peer label callback safely */
        sopts.probed_vid                  = use_wifi ? 0u : linux_aoa_usb_get_probed_vid(usb);
        sopts.pin_override                = use_wifi ? "123456" : NULL;
        sopts.usb_idle_timeout_ms         = 180000u;
        sopts.heartbeat_ms                = ICCOA_HEARTBEAT_INTERVAL_MS;
        sopts.rtsp_activate_delay_ms      = ICCOA_DEFAULT_RTSP_DELAY_MS;
        sopts.wifi_freq_mhz               = ap_info.freq_mhz ? ap_info.freq_mhz : 5745u;
        /* Xiaomi CarWith 4.0+ wireless requires RTP/AVP/TCP (UDP causes peer close after 1.5s).
         * Low-latency stability is achieved via 256-pkt burst drain, INFO-only logging,
         * 16-frame VAAPI queue cap, and 200ms wireless audio jitter cushion. */
        sopts.wifi_prefer_rtp_tcp         = true;
        sopts.disable_bridge_flags        = true;
        sopts.flag_native59_path          = "/tmp/carwith-0.1.0/link_state/native59_enable";
        sopts.flag_video_active_path      = "/tmp/carwith-0.1.0/link_state/video_active";
        sopts.flag_intercept_path         = "/tmp/carwith-0.1.0/link_state/intercept";
        sopts.flag_require_hb_path        = "/tmp/carwith-0.1.0/link_state/require_hb";
        sopts.flag_quiet_path             = "/tmp/carwith-0.1.0/link_state/quiet";
        sopts.flag_no_audio_watchdog_path = "/tmp/carwith-0.1.0/link_state/no_audio_wd";
        sopts.idr_req_path                = "/tmp/carwith-0.1.0/link_state/idr_req";

        iccoa_session_t *sess = NULL;
        if (use_wifi) {
            iccoa_chan_bus_wifi_cfg_t wcfg;
            iccoa_chan_bus_wifi_cfg_init(&wcfg);
            wcfg.bind_ip = ap_info.ip;
            sess = iccoa_session_create_wifi(&wcfg, &sopts);
            if (!sess) {
                ICCOA_LOGE(TAG, "iccoa_session_create_wifi(%s) failed", ap_info.ip);
                iccoa_sleep_ms(1000u);
                continue;
            }
            ICCOA_LOGI(TAG, "Wireless 5GHz CarWith listening on %s:%u (BLE 0xFCFB %s, PIN=123456)",
                       ap_info.ip, (unsigned)ICCOA_PORT_AUTH,
                       carwith_bsa_ble_is_ready(ble) ? "active" : "waiting-for-bsa");
        } else {
            sess = iccoa_session_create(linux_aoa_usb_as_transport(usb), &sopts);
            if (!sess) {
                ICCOA_LOGE(TAG, "iccoa_session_create failed");
                linux_aoa_usb_disconnect(usb);
                iccoa_sleep_ms(500u);
                continue;
            }
        }

        if (audio) {
            iccoa_audio_set_wireless_mode(audio, use_wifi);
        }
        /* Seed initial P-gear status cleanly */
        iccoa_vehicle_status_t init_st;
        memset(&init_st, 0, sizeof(init_st));
        init_st.valid = 1;
        init_st.iccoa_gear = 0;
        snprintf(init_st.gear_str, sizeof(init_st.gear_str), "P");
        init_st.standstill = 1;
        iccoa_session_on_vehicle_status(sess, &init_st);

        uint64_t sess_start_ms    = iccoa_monotonic_ms();
        uint64_t last_stat_ms     = 0u;
        uint64_t last_diag_log_ms = 0u;
        uint64_t last_recov_idr_ms = 0u;
        uint64_t last_loss_ev     = 0u;
        uint64_t last_usb_probe_ms = fast_res_reconnect ? (sess_start_ms > 1250u ? sess_start_ms - 1250u : 0u) : sess_start_ms;
        fast_res_reconnect = false;
        uint64_t last_wifi_rx_ms   = sess_start_ms;
        uint64_t last_wifi_rx_sum  = 0u;
        bool kicked_stream = false;
        bool kicked_idr    = false;
        bool wifi_had_peer = false;

        while (!g_stop && !ctrl.want_reconnect && !ctrl.want_disconnect && iccoa_session_is_alive(sess)) {
            int prc = iccoa_session_poll_once(sess, kicked_stream ? 2u : 5u);
            if (prc < 0) break;
            uint64_t burst_t0 = iccoa_monotonic_ms();
            for (int b = 0; prc > 0 && b < 48 && !g_stop && iccoa_session_is_alive(sess); b++) {
                prc = iccoa_session_poll_once(sess, 0u);
                if ((b & 7) == 7 && (iccoa_monotonic_ms() - burst_t0) >= 12u) break;
            }

            drain_cmd_socket(&ctrl, sess, nvdec, &cfg);
            if (ctrl.want_ap_apply) {
                ctrl.want_ap_apply = false;
                bool new_ble = ble_enabled, new_en = ap_enabled, new_share = ap_share_net;
                int  new_vol = nav_volume;
                char new_psk[32];
                snprintf(new_psk, sizeof(new_psk), "%s", ap_psk);
                FILE *sfp_ap2 = fopen(STAGE4_SETTINGS_FILE, "r");
                if (sfp_ap2) {
                    char line_ap2[128];
                    while (fgets(line_ap2, sizeof(line_ap2), sfp_ap2)) {
                        int v_int = 0;
                        char v_psk[32] = {0};
                        if (sscanf(line_ap2, "ble_enabled=%d", &v_int) == 1) new_ble = (v_int != 0);
                        else if (sscanf(line_ap2, "ap_enabled=%d", &v_int) == 1) new_en = (v_int != 0);
                        else if (sscanf(line_ap2, "ap_share_net=%d", &v_int) == 1) new_share = (v_int != 0);
                        else if (sscanf(line_ap2, "nav_volume=%d", &v_int) == 1) {
                            new_vol = (v_int < 10) ? 10 : ((v_int > 100) ? 100 : v_int);
                        } else if (sscanf(line_ap2, "ap_psk=%31s", v_psk) == 1 && strlen(v_psk) >= 8u) {
                            snprintf(new_psk, sizeof(new_psk), "%s", v_psk);
                        }
                    }
                    fclose(sfp_ap2);
                }
                bool ap_changed = (new_en != ap_enabled) || (new_share != ap_share_net) || (strcmp(new_psk, ap_psk) != 0);
                ble_enabled  = new_ble;
                ap_enabled   = new_en;
                ap_share_net = new_share;
                if (new_vol != nav_volume) {
                    nav_volume = new_vol;
                    if (audio) iccoa_audio_set_volume(audio, nav_volume);
                    ICCOA_LOGI(TAG, "Audio volume updated -> %d%%", nav_volume);
                }
                snprintf(ap_psk, sizeof(ap_psk), "%s", new_psk);
                if (wifi_ap && ap_changed) {
                    (void)carwith_wifi_ap_reconfigure(wifi_ap, ap_enabled, ap_psk, ap_share_net);
                    if (carwith_wifi_ap_get_info(wifi_ap, &ap_info) && ble) {
                        snprintf(ble_info.psk, sizeof(ble_info.psk), "%s", ap_info.psk);
                        carwith_bsa_ble_update_wifi(ble, &ble_info);
                    }
                }
                if (ble) {
                    carwith_bsa_ble_set_advertising(ble, ble_enabled && ap_enabled && !(use_wifi && wifi_had_peer));
                }
                if (use_wifi && (!ble_enabled || !ap_enabled)) {
                    ICCOA_LOGI(TAG, "CarWith BLE/AP turned OFF -> closing wireless CarWith listener/session");
                    ctrl.want_disconnect = true;
                }
            }
            if (ctrl.want_repair) {
                ctrl.want_repair = false;
                ICCOA_LOGI(TAG, "One-Click Repair requested -> healing cw0 AP + BLE + reconnecting");
                if (wifi_ap) (void)carwith_wifi_ap_reconfigure(wifi_ap, true, ap_psk, ap_share_net);
                if (ble) carwith_bsa_ble_set_advertising(ble, true);
                ctrl.want_reconnect = true;
            }
            if (ctrl.want_unpair) {
                ctrl.want_unpair = false;
                ICCOA_LOGI(TAG, "Unpair requested -> clearing pairing cache & reconnecting");
                (void)system("rm -f /tmp/carwith-0.1.0/link_state/* 2>/dev/null || true");
                ctrl.want_reconnect = true;
            }
            sync_layout_and_wheel_from_x11(&ctrl, sess, nvdec, &cfg);

            uint64_t now = iccoa_monotonic_ms();
            if (iccoa_session_tick(sess, now) != ICCOA_OK) break;

            if (use_wifi) {
                bool has_peer = iccoa_session_has_peer(sess);
                if (has_peer && !wifi_had_peer) {
                    wifi_had_peer = true;
                    if (ble) carwith_bsa_ble_set_advertising(ble, false);
                    /* Silence autonomous wlan0 off-channel scanning while CarWith is streaming
                     * so single-radio bcmdhd stays pinned to 5GHz ch 149 (eliminates 0.8-1s freezes!). */
                    (void)system(
                        "for p in $(gdbus call --system --dest fi.w1.wpa_supplicant1 --object-path /fi/w1/wpa_supplicant1 "
                        "--method org.freedesktop.DBus.Properties.Get fi.w1.wpa_supplicant1 Interfaces 2>/dev/null | "
                        "grep -o '/fi/w1/wpa_supplicant1/Interfaces/[0-9]*'); do "
                        "n=$(gdbus call --system --dest fi.w1.wpa_supplicant1 --object-path \"$p\" "
                        "--method org.freedesktop.DBus.Properties.Get fi.w1.wpa_supplicant1.Interface Ifname 2>/dev/null); "
                        "case \"$n\" in *wlan0*) "
                        "gdbus call --system --dest fi.w1.wpa_supplicant1 --object-path \"$p\" "
                        "--method org.freedesktop.DBus.Properties.Set fi.w1.wpa_supplicant1.Interface ApScan '<uint32 0>' >/dev/null 2>&1 || true; "
                        "gdbus call --system --dest fi.w1.wpa_supplicant1 --object-path \"$p\" "
                        "--method org.freedesktop.DBus.Properties.Set fi.w1.wpa_supplicant1.Interface ScanInterval '<int32 300>' >/dev/null 2>&1 || true; "
                        "break;; esac; done &");
                    ICCOA_LOGI(TAG, "Wireless peer connected over 5GHz Wi-Fi!");
                }
                /* When idle in wireless standby (!has_peer), periodically check BSA reconnect & USB plug-in.
                 * When Wireless CarWith is ALREADY active (has_peer=1), DO NOT disrupt it if the user
                 * plugs in a USB cable to charge — matches native wireless CarWith / CarPlay behavior! */
                if (!has_peer && (now - last_usb_probe_ms) >= 1500u) {
                    last_usb_probe_ms = now;
                    if (ble) {
                        carwith_bsa_ble_poll_reconnect(ble);
                        uint8_t late_bt[6] = {0};
                        if (!has_real_bt_id && carwith_bsa_ble_get_bd_addr(ble, late_bt)) {
                            iccoa_config_set_car_id(&cfg, late_bt);
                            (void)iccoa_crypto_load_or_create_identity(&crypto, &cfg);
                            has_real_bt_id = true;
                            ICCOA_LOGI(TAG, "Late BSA attach -> synced real BT car_id & restarting wireless listener");
                            break;
                        }
                    }
                    if (now >= usb_backoff_until_ms && linux_aoa_usb_connect(usb) == ICCOA_OK) {
                        ICCOA_LOGI(TAG, "USB AOA phone plugged in during wireless standby -> switching to Wired USB");
                        break;
                    }
                }
            }

            iccoa_session_stats_t sst;
            iccoa_session_get_stats(sess, &sst);

            /* Adaptive fill mode (wide_canvas == 2): when user toggles Split <-> Fullscreen
             * while streaming and layout settles for 450ms, trigger fast clean reconnect to
             * renegotiate exact Split (1024x888) or Fullscreen (1280x734) native aspect ratio. */
            if (canvas_mode == 2 && sst.rtsp_playing && ctrl.has_layout_mode &&
                ctrl.view_active && !ctrl.reverse_yield) {
                bool sess_is_full = (cfg.video_w >= 1200u);
                if (ctrl.layout_fullscreen != sess_is_full &&
                    now >= ctrl.layout_mode_changed_ms &&
                    (now - ctrl.layout_mode_changed_ms) >= 450u) {
                    ICCOA_LOGI(TAG, "Adaptive fill mode: layout -> %s, triggering fast reconnect (%s)",
                               ctrl.layout_fullscreen ? "FULLSCREEN" : "SPLIT",
                               ctrl.layout_fullscreen ? "1280x734" : "1024x888");
                    ctrl.want_res_switch = true;
                    ctrl.want_reconnect = true;
                    break;
                }
            }

            /* USB pre-auth watchdog: if stale AOA or stuck pre-auth for 12s, break cleanly */
            if (!use_wifi && !sst.auth_confirmed && (now - sess_start_ms) >= 12000u) {
                ICCOA_LOGW(TAG, "USB AOA pre-auth timeout (12s) -> resetting session cleanly");
                break;
            }

            /* Wireless zombie-session watchdog: if phone toggles Wi-Fi off abruptly without TCP FIN,
             * RTP + heartbeat freeze completely. Break out after 6s so BLE 0xFCFB immediately resumes! */
            if (use_wifi && wifi_had_peer) {
                uint64_t rx_sum = (uint64_t)sst.rtp_chunks_rx + (uint64_t)sst.heartbeats_rx + (uint64_t)sst.media_packets_rx;
                if (rx_sum != last_wifi_rx_sum || !sst.rtsp_playing) {
                    last_wifi_rx_sum = rx_sum;
                    last_wifi_rx_ms  = now;
                } else if ((now - last_wifi_rx_ms) >= 12000u) {
                    ICCOA_LOGW(TAG, "Wireless peer silent for 12s (Wi-Fi toggled/dropped) -> resetting session & re-enabling BLE");
                    break;
                }
            }

            if (sst.rtsp_playing && !kicked_stream) {
                kicked_stream = true;
                if (!ctrl.reverse_yield) {
                    iccoa_session_on_view_rect(sess, ICCOA_VIEW_CUSTOM_VISIBLE, 0, 0,
                                               (int)cfg.video_w, (int)cfg.video_h);
                    (void)iccoa_session_send_foreground(sess, true);
                    int dn_rc = iccoa_session_send_day_night(sess, !ctrl.day_mode);
                    ICCOA_LOGI(TAG, "stream start -> notify phone is_night=%d rc=%d", !ctrl.day_mode ? 1 : 0, dn_rc);
                }
            }
            if (kicked_stream && !kicked_idr && (now - sess_start_ms) >= 1200u) {
                kicked_idr = true;
                (void)iccoa_session_request_idr(sess, "initial_link_idr");
            }
            if (sst.mpegts.video_loss_events != last_loss_ev) {
                last_loss_ev = sst.mpegts.video_loss_events;
                carwith_vaapi_notify_loss(nvdec);
            }
            if (sst.rtsp_playing && carwith_vaapi_take_idr_request(nvdec) &&
                (now - last_recov_idr_ms) >= (use_wifi ? 800u : 300u)) {
                last_recov_idr_ms = now;
                (void)iccoa_session_request_idr(sess, "fast_loss_recovery");
            }

            if (now - last_stat_ms >= 200u) {
                last_stat_ms = now;
                iccoa_nvdec_stats_t nst;
                iccoa_nvdec_get_stats(nvdec, &nst);
                char peer[128] = {0};
                stage4_platform_get_peer_label(peer, sizeof(peer));
                int lst = sst.rtsp_playing ? CW_LINK_STREAMING
                        : ((use_wifi && !iccoa_session_has_peer(sess)) ? CW_LINK_AOA_WAIT : CW_LINK_AUTH);
                int dw  = (nst.dec_w > 0) ? (int)nst.dec_w : (int)cfg.video_w;
                int dh  = (nst.dec_h > 0) ? (int)nst.dec_h : (int)cfg.video_h;
                carwith_vaapi_publish_status(nvdec, lst, (int)cfg.fps, peer);
                publish_link_status(&ctrl, lst, dw, dh, (int)cfg.fps, peer);
            }

            if (now - last_diag_log_ms >= 3000u) {
                last_diag_log_ms = now;
                iccoa_nvdec_stats_t dst;
                iccoa_nvdec_get_stats(nvdec, &dst);
                iccoa_audio_stats_t ast;
                memset(&ast, 0, sizeof(ast));
                if (audio) iccoa_audio_get_stats(audio, &ast);
                ICCOA_LOGI(TAG,
                           "[STAT] st=%d auth=%d rtsp=%d vid=%d fg=%d wm=%d mux_rx=%llu rtp=%llu "
                           "ts=%llu ts_drop=%llu vpes=%llu vbytes=%llu adts=%llu dec=%llu disp=%llu "
                           "uibc=%llu media=%llu hb_rx=%llu pcm=%llu aac=%llu gated=%llu aerr=%llu",
                           (int)sst.state, sst.auth_confirmed ? 1 : 0, sst.rtsp_playing ? 1 : 0,
                           sst.video_active ? 1 : 0, sst.foreground ? 1 : 0,
                           (int)sst.negotiated_work_modes,
                           (unsigned long long)sst.mux.frames_rx,
                           (unsigned long long)sst.rtp_chunks_rx,
                           (unsigned long long)sst.mpegts.ts_packets,
                           (unsigned long long)sst.mpegts.ts_sync_drops,
                           (unsigned long long)sst.mpegts.video_pes_packets,
                           (unsigned long long)sst.mpegts.video_bytes_emitted,
                           (unsigned long long)sst.mpegts.audio_adts_frames,
                           (unsigned long long)dst.frames_decoded,
                           (unsigned long long)dst.frames_displayed,
                           (unsigned long long)sst.uibc_events_tx,
                           (unsigned long long)sst.media_packets_rx,
                           (unsigned long long)sst.heartbeats_rx,
                           (unsigned long long)ast.pcm_bytes_written,
                           (unsigned long long)ast.aac_frames_decoded,
                           (unsigned long long)ast.gated_drops,
                           (unsigned long long)ast.write_errors);
            }
        }

        if (ctrl.want_disconnect) {
            ICCOA_LOGI(TAG, "Manual disconnect requested");
        }
        iccoa_session_stats_t end_sst;
        iccoa_session_get_stats(sess, &end_sst);
        uint64_t dur_ms = iccoa_monotonic_ms() - sess_start_ms;
        if (!use_wifi && end_sst.auth_confirmed) {
            usb_stale_strikes = 0;
            usb_backoff_until_ms = 0u;
        } else if (!use_wifi && !end_sst.auth_confirmed && !g_stop) {
            usb_stale_strikes++;
            if (usb_stale_strikes == 1) {
                ICCOA_LOGW(TAG, "USB AOA pre-auth failed (%llums, strike=1) -> resetting AOA once to wake Android",
                           (unsigned long long)dur_ms);
                reset_next_aoa = true;
            } else {
                ICCOA_LOGW(TAG, "USB AOA pre-auth failed (%llums, strike=%d) -> backing off USB 30s so Wireless BLE stays usable",
                           (unsigned long long)dur_ms, usb_stale_strikes);
                usb_stale_strikes = 0;
                usb_backoff_until_ms = iccoa_monotonic_ms() + 30000u;
            }
        }
        iccoa_audio_flush(audio);
        iccoa_session_disconnect(sess);
        iccoa_session_destroy(sess);
        if (use_wifi && wifi_had_peer) {
            /* Restore normal wlan0 ApScan & ScanInterval when wireless CarWith disconnects */
            (void)system(
                "for p in $(gdbus call --system --dest fi.w1.wpa_supplicant1 --object-path /fi/w1/wpa_supplicant1 "
                "--method org.freedesktop.DBus.Properties.Get fi.w1.wpa_supplicant1 Interfaces 2>/dev/null | "
                "grep -o '/fi/w1/wpa_supplicant1/Interfaces/[0-9]*'); do "
                "n=$(gdbus call --system --dest fi.w1.wpa_supplicant1 --object-path \"$p\" "
                "--method org.freedesktop.DBus.Properties.Get fi.w1.wpa_supplicant1.Interface Ifname 2>/dev/null); "
                "case \"$n\" in *wlan0*) "
                "gdbus call --system --dest fi.w1.wpa_supplicant1 --object-path \"$p\" "
                "--method org.freedesktop.DBus.Properties.Set fi.w1.wpa_supplicant1.Interface ApScan '<uint32 1>' >/dev/null 2>&1 || true; "
                "gdbus call --system --dest fi.w1.wpa_supplicant1 --object-path \"$p\" "
                "--method org.freedesktop.DBus.Properties.Set fi.w1.wpa_supplicant1.Interface ScanInterval '<int32 10>' >/dev/null 2>&1 || true; "
                "break;; esac; done &");
        }
        if (!use_wifi) linux_aoa_usb_disconnect(usb);
        stage4_platform_clear_peer_label();
        if (ctrl.want_res_switch) {
            fast_res_reconnect = true;
            publish_link_status(&ctrl, CW_LINK_AUTH, (int)cfg.video_w, (int)cfg.video_h, 30, "RES_SWITCH");
            iccoa_sleep_ms(180u);
        } else {
            publish_link_status(&ctrl, CW_LINK_AOA_WAIT, 0, 0, 0, "");
            iccoa_sleep_ms(350u);
        }
    }

    publish_link_status(&ctrl, CW_LINK_IDLE, 0, 0, 0, "");
    if (ble) carwith_bsa_ble_destroy(ble);
    if (wifi_ap) carwith_wifi_ap_stop(wifi_ap);
    iccoa_audio_destroy(audio);
    iccoa_nvdec_destroy(nvdec);
    linux_aoa_usb_destroy(usb);
    iccoa_crypto_free(&crypto);

    if (ctrl.cmd_sock >= 0) close(ctrl.cmd_sock);
    /* Only unlink link_cmd.sock if no newer carwith-link instance took over */
    {
        FILE *pf = fopen("/run/carwith-link.pid", "r");
        int owner_pid = 0;
        if (pf) { (void)fscanf(pf, "%d", &owner_pid); fclose(pf); }
        if (owner_pid == 0 || owner_pid == (int)getpid()) {
            unlink(CARWITH_LINK_SOCK_PATH);
        }
    }
    if (ctrl.dpy) XCloseDisplay(ctrl.dpy);
    ICCOA_LOGI(TAG, "carwith-link stopped cleanly");
    iccoa_log_close();
    return 0;
}
