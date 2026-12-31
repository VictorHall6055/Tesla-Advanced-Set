#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "../common/carwith_build.h"
#include "../common/carwith_protocol.h"
#include "carwith_hero_argb.h"
#include "carwith_ipc.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xrender.h>
#include <cairo/cairo-xlib.h>
#include <cairo/cairo.h>

#include <errno.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define HERO_ICON_PATH       "/tmp/carwith-0.1.0/plugin/carwith_160.png"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef struct {
    int x, y, w, h;
} cw_rect_t;

static volatile sig_atomic_t g_stop = 0;
static volatile sig_atomic_t g_qtcar_reinjected = 0;

static void on_sig(int sig) {
    (void)sig;
    g_stop = 1;
}

static void on_sigusr1(int sig) {
    (void)sig;
    g_qtcar_reinjected = 1;
}

static uint64_t mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static int x11_err_ignore(Display *d, XErrorEvent *e) {
    (void)d;
    (void)e;
    return 0;
}

static bool pt_in_rect(int x, int y, cw_rect_t r) {
    return (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h);
}

static int clamp_int(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

typedef struct {
    Display  *dpy;
    int       scr;
    Window    root;
    Window    win;
    Visual   *vis;
    int       depth;

    Atom      atom_layout;
    Atom      atom_req;
    Atom      atom_restore;
    Atom      atom_tweaks;
    Atom      atom_diag;
    Atom      atom_touch;
    Atom      atom_drag;
    Atom      atom_surface;
    Atom      atom_frame;
    Atom      atom_link_stat;
    Atom      atom_link_peer;
    Atom      atom_set_touch;
    Atom      atom_set_layout;

    /* Standalone '高级设置' X11 window */
    Window          set_win;
    Pixmap          set_buf_pix;
    cairo_surface_t *set_buf_surf;
    GC              set_copy_gc;
    int             set_win_w;
    int             set_win_h;
    bool            set_day_mode;
    bool            set_dirty;

    /* Backbuffer (fixed 1920x1100 X11 surface so QtCar SystemWindowManager never
     * destroys/re-redirects the XComposite Pixmap on Split<->Fullscreen transitions = 0ms black flash!) */
    Pixmap          buf_pix;
    Picture         buf_pic;
    Picture         win_pic;
    cairo_surface_t *buf_surf;
    GC              copy_gc;
    bool            set_active;
    int             win_w;
    int             win_h;
    int             logical_w;
    int             logical_h;

    /* Pre-cached 36x36 ARGB32 anti-aliased rounded-corner masks so Split video's 4 outer
 * corners match Tesla's Day (#F4F4F4 white) or Night (#151516 dark) background cleanly! */
    Pixmap          corner_pix[4];
    Picture         corner_pic[4];
    bool            corner_is_day;
    bool            corner_ready;

    /* Video Pixmap target filled by carwith-link VAAPI */
    Pixmap          video_pix;
    Picture         video_pic;
    int             pix_w;
    int             pix_h;
    Pixmap          deferred_free_pix;
    Picture         deferred_free_pic;
    uint64_t        deferred_free_at_ms;

    /* Phone & Stream state */
    int             link_state;
    int             dec_w;
    int             dec_h;
    int             link_fps;
    char            peer_name[128];
    bool            has_frame;
    bool            vaapi_zero_copy;
    uint32_t        frame_seq;
    uint64_t        last_frame_ms;

    /* Layout & Preferences synced with QtCar */
    uint32_t        layout_flags;
    int             gear;
    bool            day_mode;
    uint32_t        rev_yields;
    uint32_t        rev_restores;
    int             rev_countdown;

    bool            auto_restore;
    bool            auto_open_on_connect;
    bool            auto_opened_this_session;
    int             restore_delay_s;
    bool            remember_layout;
    bool            compact_dock;
    int             wide_canvas;     /* 1=全屏优先, 0=分屏优先, 2=自适应铺满(切换自动重连) */
    bool            full_fill;
    bool            split_fill;
    bool            audio_use_media;
    bool            ble_enabled;
    bool            ap_enabled;
    bool            ap_share_net;
    int             nav_volume;      /* 10..100 */
    char            ap_psk[32];
    /* Opt-in vehicle tweaks; off by default and individually reversible. */
    bool            theater_drive;
    bool            horn_drive;
    bool            seat_adjust;
    bool            block_ota;
    bool            atom_fullscreen;
    bool            sentry_live_cam;
    int             browser_mem_tier;    /* 0=1G, 1=1.5G(原厂), 2=2G(推荐) */
    bool            browser_boost;       /* 1.22x scaling + session restore */
    bool            browser_cache_boost; /* 512MB disk cache + 256MB media cache */
    bool            browser_adblock;     /* Chromium URLBlocklist ad/tracker blocker */
    bool            qtcar_anti_reboot;
    bool            ota_patch_can_update;
    bool            ota_patch_sched_bar;
    bool            ota_patch_status_icon;
    bool            ota_patch_gear_mgr;
    int             set_tab; /* 0=状态, 1=画面与音频, 2=全屏与哨兵, 3=OTA屏蔽, 4=车机增强, 5=系统与维护 */
    uint64_t        soft_reboot_confirm_until_ms;
    uint64_t        optimize_until_ms;
    uint64_t        service_mode_until_ms;
    /* Live car hardware telemetry (2s refresh) */
    uint64_t        sys_last_poll_ms;
    uint64_t        cpu_prev_total;
    uint64_t        cpu_prev_idle;
    int             cpu_pct;
    int             cpu_cores;
    int             cpu_temp_c;
    int             mem_pct;
    double          mem_used_gb;
    double          mem_total_gb;
    int             mem_temp_c;
    int             disk_pct;
    double          disk_used_gb;
    double          disk_total_gb;
    int             disk_temp_c;
    bool            psk_modal_open;
    char            psk_draft[32];
    int             set_scroll_y;
    int             set_scroll_max;
    bool            set_dragging;
    int             set_drag_start_y;
    int             set_drag_start_scroll;
    int             set_down_x;
    int             set_down_y;
    bool            set_moved;
    bool            dock_collapsed;
    bool            settings_open;

    /* Edge-swipe gesture state (Split <-> Fullscreen with live follow) */
    int             edge_mode;       /* 0=none, 1=split_left_expand, 2=full_left_shrink, 3=full_right_shrink */
    bool            edge_claimed;
    int             edge_start_x;
    int             edge_start_y;
    int             edge_last_permille;

    /* Hit boxes computed at render time */
    cw_rect_t       video_src_rect;
    cw_rect_t       video_fit_rect;
    cw_rect_t       dock_rect;
    cw_rect_t       dock_hit_rect;
    cw_rect_t       btn_settings;
    cw_rect_t       btn_expand;
    cw_rect_t       btn_close;
    cw_rect_t       btn_dock_fold;
    cw_rect_t       btn_reprobe;
    cw_rect_t       modal_rect;
    cw_rect_t       set_close_rect;
    cw_rect_t       set_auto_rect;
    cw_rect_t       set_delay_minus;
    cw_rect_t       set_delay_plus;
    cw_rect_t       set_remem_rect;
    cw_rect_t       set_dock_mode_rect;
    cw_rect_t       set_ble_toggle_rect;
    cw_rect_t       set_ap_toggle_rect;
    cw_rect_t       set_ap_psk_rect;
    cw_rect_t       set_repair_rect;
    cw_rect_t       set_pair_new_rect;
    cw_rect_t       set_unpair_rect;
    cw_rect_t       set_canvas_full_rect;
    cw_rect_t       set_canvas_split_rect;
    cw_rect_t       set_canvas_auto_rect;
    cw_rect_t       set_vol_minus;
    cw_rect_t       set_vol_plus;
    cw_rect_t       set_share_net_rect;
    cw_rect_t       set_auto_open_rect;
    cw_rect_t       psk_key_rect[12]; /* 0..9, 10=back, 11=clear */
    cw_rect_t       psk_cancel_rect;
    cw_rect_t       psk_save_rect;
    cw_rect_t       set_audio_rect;
    cw_rect_t       set_reprobe_rect;
    cw_rect_t       set_theater_rect;
    cw_rect_t       set_horn_rect;
    cw_rect_t       set_seat_rect;
    cw_rect_t       set_ota_rect;
    cw_rect_t       set_undo_all_rect;
    cw_rect_t       set_tab_rect[6];
    cw_rect_t       set_hdr_refresh_rect;
    cw_rect_t       set_fullscreen_rect;
    cw_rect_t       set_sentry_rect;
    cw_rect_t       set_soft_reboot_rect;
    cw_rect_t       set_bmem_rect[3];
    cw_rect_t       set_browser_boost_rect;
    cw_rect_t       set_browser_cache_rect;
    cw_rect_t       set_browser_adblock_rect;
    cw_rect_t       set_optimize_rect;
    cw_rect_t       set_qtcar_anti_reboot_rect;
    cw_rect_t       set_quick_reboot_rect;
    cw_rect_t       set_service_mode_rect;
    cw_rect_t       set_ota_can_update_rect;
    cw_rect_t       set_ota_sched_bar_rect;
    cw_rect_t       set_ota_status_icon_rect;
    cw_rect_t       set_ota_gear_mgr_rect;

    /* Hero PNG */
    cairo_surface_t *hero_png;

    /* Non-blocking DGRAM socket to carwith-link */
    int             cmd_fd;

    /* Touch tracking: slot 0/1 UI vs phone target */
    bool            slot_down[2];
    bool            slot_phone_own[2];
    int             slot_px[2];
    int             slot_py[2];
    bool            touch_move_pending;
    uint64_t        reprobe_until_ms;
    uint64_t        post_resize_until_ms;
    uint64_t        res_switch_hold_until_ms;
    bool            dirty;
} view4_t;

static void send_link_cmd(view4_t *v, uint16_t kind, int32_t arg0, int32_t arg1,
                          int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    if (v->cmd_fd < 0) return;
    CwLinkCmdPkt pkt;
    memset(&pkt, 0, sizeof(pkt));
    pkt.magic = CW_LINK_CMD_MAGIC;
    pkt.kind  = kind;
    pkt.arg0  = arg0;
    pkt.arg1  = arg1;
    pkt.x0    = x0;
    pkt.y0    = y0;
    pkt.x1    = x1;
    pkt.y1    = y1;

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", CARWITH_LINK_SOCK_PATH);
    (void)sendto(v->cmd_fd, &pkt, sizeof(pkt), MSG_DONTWAIT,
                 (const struct sockaddr *)&addr, sizeof(addr));
}

static void view_logf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "[carwith-view] ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    fflush(stderr);
}

static void send_rootd_cmd(const char *cmd) {
    if (!cmd || !cmd[0]) return;
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return;
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", CARWITH_SOCKET_PATH);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
        (void)write(fd, cmd, strlen(cmd));
    }
    close(fd);
}

static void send_browser_cfg(const view4_t *v) {
    char cmd[64];
    snprintf(cmd, sizeof(cmd), "BROWSER_CFG %d %d %d %d\n",
             clamp_int(v->browser_mem_tier, 0, 2),
             v->browser_boost ? 1 : 0,
             v->browser_cache_boost ? 1 : 0,
             v->browser_adblock ? 1 : 0);
    send_rootd_cmd(cmd);
}

static void save_prefs(view4_t *v) {
    FILE *fp = fopen(STAGE4_SETTINGS_FILE, "w");
    if (fp) {
        fprintf(fp,
                "auto_restore=%d\nauto_open=%d\nrestore_delay=%d\nremember_layout=%d\n"
                "compact_dock=%d\nwide_canvas=%d\nfull_fill=%d\nsplit_fill=%d\n"
                "audio_dev=%s\nble_enabled=%d\nap_enabled=%d\nap_share_net=%d\n"
                "nav_volume=%d\nap_psk=%s\n"
                "theater_drive=%d\nhorn_drive=%d\nseat_adjust=%d\nblock_ota=%d\n"
                "atom_fullscreen=%d\nsentry_live_cam=%d\n"
                "browser_mem_tier=%d\nbrowser_boost=%d\nbrowser_cache_boost=%d\nbrowser_adblock=%d\n"
                "qtcar_anti_reboot=%d\n"
                "ota_can_update=%d\nota_sched_bar=%d\nota_status_icon=%d\nota_gear_mgr=%d\n",
                v->auto_restore ? 1 : 0, v->auto_open_on_connect ? 1 : 0, v->restore_delay_s,
                v->remember_layout ? 1 : 0, v->compact_dock ? 1 : 0,
                clamp_int(v->wide_canvas, 0, 2), 0, 0,
                v->audio_use_media ? "app_out_media" : "app_out_chromium",
                v->ble_enabled ? 1 : 0,
                v->ap_enabled ? 1 : 0,
                v->ap_share_net ? 1 : 0,
                clamp_int(v->nav_volume, 10, 100),
                v->ap_psk[0] ? v->ap_psk : "246813579",
                v->theater_drive ? 1 : 0, v->horn_drive ? 1 : 0,
                v->seat_adjust ? 1 : 0, v->block_ota ? 1 : 0,
                v->atom_fullscreen ? 1 : 0, v->sentry_live_cam ? 1 : 0,
                clamp_int(v->browser_mem_tier, 0, 2),
                v->browser_boost ? 1 : 0,
                v->browser_cache_boost ? 1 : 0,
                v->browser_adblock ? 1 : 0,
                v->qtcar_anti_reboot ? 1 : 0,
                v->ota_patch_can_update ? 1 : 0, v->ota_patch_sched_bar ? 1 : 0,
                v->ota_patch_status_icon ? 1 : 0, v->ota_patch_gear_mgr ? 1 : 0);
        fclose(fp);
    }
    if (v->dpy && v->atom_restore != None) {
        unsigned long vals[3] = {
            v->auto_restore ? 1ul : 0ul,
            (unsigned long)clamp_int(v->restore_delay_s, 0, 10),
            v->remember_layout ? 1ul : 0ul
        };
        XChangeProperty(v->dpy, v->root, v->atom_restore, XA_CARDINAL, 32,
                        PropModeReplace, (const unsigned char *)vals, 3);
        XFlush(v->dpy);
    }
    if (v->dpy && v->atom_tweaks != None) {
        unsigned long vals[11] = {
            v->theater_drive ? 1ul : 0ul, v->horn_drive ? 1ul : 0ul,
            v->seat_adjust ? 1ul : 0ul, v->block_ota ? 1ul : 0ul,
            v->atom_fullscreen ? 1ul : 0ul, v->sentry_live_cam ? 1ul : 0ul,
            v->qtcar_anti_reboot ? 1ul : 0ul,
            v->ota_patch_can_update ? 1ul : 0ul, v->ota_patch_sched_bar ? 1ul : 0ul,
            v->ota_patch_status_icon ? 1ul : 0ul, v->ota_patch_gear_mgr ? 1ul : 0ul
        };
        XChangeProperty(v->dpy, v->root, v->atom_tweaks, XA_CARDINAL, 32,
                        PropModeReplace, (const unsigned char *)vals, 11);
        XFlush(v->dpy);
    }
}

static int read_temp_mc(const char *path) {
    FILE *fp = fopen(path, "r");
    if (!fp) return -1;
    long v = 0;
    int ok = (fscanf(fp, "%ld", &v) == 1);
    fclose(fp);
    if (!ok || v <= 0) return -1;
    return (v > 1000) ? (int)((v + 500) / 1000) : (int)v;
}

static void poll_sys_stats(view4_t *v, bool force) {
    uint64_t now = mono_ms();
    if (!force && v->sys_last_poll_ms != 0u && (now - v->sys_last_poll_ms) < 2000u) return;
    v->sys_last_poll_ms = now;

    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    v->cpu_cores = (ncpu > 0) ? (int)ncpu : 4;

    /* CPU % from /proc/stat delta */
    FILE *fp = fopen("/proc/stat", "r");
    if (fp) {
        unsigned long long u = 0, ni = 0, sy = 0, id = 0, io = 0, irq = 0, sirq = 0, st = 0;
        if (fscanf(fp, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
                   &u, &ni, &sy, &id, &io, &irq, &sirq, &st) >= 4) {
            uint64_t idle = (uint64_t)(id + io);
            uint64_t total = (uint64_t)(u + ni + sy + id + io + irq + sirq + st);
            if (v->cpu_prev_total > 0u && total > v->cpu_prev_total) {
                uint64_t dt = total - v->cpu_prev_total;
                uint64_t di = (idle >= v->cpu_prev_idle) ? (idle - v->cpu_prev_idle) : 0u;
                int pct = (int)(((dt - di) * 100ULL + dt / 2ULL) / dt);
                v->cpu_pct = clamp_int(pct, 0, 100);
            }
            v->cpu_prev_total = total;
            v->cpu_prev_idle  = idle;
        }
        fclose(fp);
    }

    /* RAM from /proc/meminfo */
    fp = fopen("/proc/meminfo", "r");
    if (fp) {
        unsigned long long mt = 0, ma = 0, mf = 0, mb = 0, mc = 0;
        char line[128];
        while (fgets(line, sizeof(line), fp)) {
            if (sscanf(line, "MemTotal: %llu kB", &mt) == 1) continue;
            if (sscanf(line, "MemAvailable: %llu kB", &ma) == 1) continue;
            if (sscanf(line, "MemFree: %llu kB", &mf) == 1) continue;
            if (sscanf(line, "Buffers: %llu kB", &mb) == 1) continue;
            if (sscanf(line, "Cached: %llu kB", &mc) == 1) continue;
        }
        fclose(fp);
        if (mt > 0u) {
            unsigned long long avail = (ma > 0u) ? ma : (mf + mb + mc);
            unsigned long long used = (mt > avail) ? (mt - avail) : 0u;
            v->mem_total_gb = (double)mt / (1024.0 * 1024.0);
            v->mem_used_gb  = (double)used / (1024.0 * 1024.0);
            v->mem_pct      = clamp_int((int)((used * 100ULL + mt / 2ULL) / mt), 0, 100);
        }
    }

    /* Disk from /home (main writable user partition on Atom MCU2) */
    struct statvfs stv;
    if (statvfs("/home", &stv) == 0 && stv.f_blocks > 0u) {
        double tot = (double)stv.f_blocks * (double)stv.f_frsize;
        double fre = (double)stv.f_bfree * (double)stv.f_frsize;
        double usd = (tot > fre) ? (tot - fre) : 0.0;
        v->disk_total_gb = tot / (1024.0 * 1024.0 * 1024.0);
        v->disk_used_gb  = usd / (1024.0 * 1024.0 * 1024.0);
        v->disk_pct      = clamp_int((int)((usd * 100.0) / tot + 0.5), 0, 100);
    }

    /* Real car thermal sensors (verified on 2026.2.11 Atom) */
    int tc = read_temp_mc("/sys/class/thermal/thermal_zone1/temp");
    if (tc < 0) tc = read_temp_mc("/sys/class/thermal/thermal_zone0/temp");
    v->cpu_temp_c = tc;
    v->mem_temp_c = read_temp_mc("/sys/class/hwmon/hwmon0/temp1_input");
    v->disk_temp_c = read_temp_mc("/sys/class/hwmon/hwmon2/temp1_input");
}

static void load_prefs(view4_t *v) {
    v->auto_restore = true;
    v->auto_open_on_connect = true;
    v->restore_delay_s = 0;
    v->remember_layout = true;
    v->compact_dock = false;
    v->wide_canvas = 1; /* 1=全屏优先(1920x1100), 0=分屏优先(1180x1020) */
    v->full_fill = false;
    v->split_fill = false;
    v->audio_use_media = false;
    v->ble_enabled = true;
    v->ap_enabled = true;
    v->ap_share_net = true;
    v->nav_volume = 100;
    v->theater_drive = false;
    v->horn_drive = false;
    v->seat_adjust = false;
    v->block_ota = false;
    v->atom_fullscreen = false;
    v->sentry_live_cam = false;
    v->browser_mem_tier = 1; /* 1.5G factory default */
    v->browser_boost = false;
    v->browser_cache_boost = false;
    v->browser_adblock = false;
    v->qtcar_anti_reboot = false;
    v->ota_patch_can_update = false;
    v->ota_patch_sched_bar = false;
    v->ota_patch_status_icon = false;
    v->ota_patch_gear_mgr = false;
    snprintf(v->ap_psk, sizeof(v->ap_psk), "246813579");
    FILE *fp = fopen(STAGE4_SETTINGS_FILE, "r");
    if (fp) {
        char line[128];
        while (fgets(line, sizeof(line), fp)) {
            int val = 0;
            char sval[64] = {0};
            if (sscanf(line, "auto_restore=%d", &val) == 1) v->auto_restore = (val != 0);
            else if (sscanf(line, "auto_open=%d", &val) == 1) v->auto_open_on_connect = (val != 0);
            else if (sscanf(line, "restore_delay=%d", &val) == 1) v->restore_delay_s = clamp_int(val, 0, 10);
            else if (sscanf(line, "remember_layout=%d", &val) == 1) v->remember_layout = (val != 0);
            else if (sscanf(line, "compact_dock=%d", &val) == 1) v->compact_dock = (val != 0);
            else if (sscanf(line, "wide_canvas=%d", &val) == 1) v->wide_canvas = clamp_int(val, 0, 2);
            else if (sscanf(line, "audio_dev=%63s", sval) == 1) {
                v->audio_use_media = (strcmp(sval, "app_out_media") == 0);
            } else if (sscanf(line, "ble_enabled=%d", &val) == 1) {
                v->ble_enabled = (val != 0);
            } else if (sscanf(line, "ap_enabled=%d", &val) == 1) {
                v->ap_enabled = (val != 0);
            } else if (sscanf(line, "ap_share_net=%d", &val) == 1) {
                v->ap_share_net = (val != 0);
            } else if (sscanf(line, "nav_volume=%d", &val) == 1) {
                v->nav_volume = clamp_int(val, 10, 100);
            } else if (sscanf(line, "ap_psk=%31s", sval) == 1 && strlen(sval) >= 8u) {
                snprintf(v->ap_psk, sizeof(v->ap_psk), "%s", sval);
            } else if (sscanf(line, "theater_drive=%d", &val) == 1) {
                v->theater_drive = (val != 0);
            } else if (sscanf(line, "horn_drive=%d", &val) == 1) {
                v->horn_drive = (val != 0);
            } else if (sscanf(line, "seat_adjust=%d", &val) == 1) {
                v->seat_adjust = (val != 0);
            } else if (sscanf(line, "block_ota=%d", &val) == 1) {
                v->block_ota = (val != 0);
            } else if (sscanf(line, "atom_fullscreen=%d", &val) == 1) {
                v->atom_fullscreen = (val != 0);
            } else if (sscanf(line, "sentry_live_cam=%d", &val) == 1) {
                v->sentry_live_cam = (val != 0);
            } else if (sscanf(line, "browser_mem_tier=%d", &val) == 1) {
                v->browser_mem_tier = clamp_int(val, 0, 2);
            } else if (sscanf(line, "browser_boost=%d", &val) == 1) {
                v->browser_boost = (val != 0);
            } else if (sscanf(line, "browser_cache_boost=%d", &val) == 1) {
                v->browser_cache_boost = (val != 0);
            } else if (sscanf(line, "browser_adblock=%d", &val) == 1) {
                v->browser_adblock = (val != 0);
            } else if (sscanf(line, "qtcar_anti_reboot=%d", &val) == 1) {
                v->qtcar_anti_reboot = (val != 0);
            } else if (sscanf(line, "ota_can_update=%d", &val) == 1) {
                v->ota_patch_can_update = (val != 0);
            } else if (sscanf(line, "ota_sched_bar=%d", &val) == 1) {
                v->ota_patch_sched_bar = (val != 0);
            } else if (sscanf(line, "ota_status_icon=%d", &val) == 1) {
                v->ota_patch_status_icon = (val != 0);
            } else if (sscanf(line, "ota_gear_mgr=%d", &val) == 1) {
                v->ota_patch_gear_mgr = (val != 0);
            }
        }
        fclose(fp);
    }
    v->full_fill  = false;
    v->split_fill = false;
    save_prefs(v);
    if (v->sentry_live_cam) {
        send_rootd_cmd("SENTRY_CAM 1\n");
    }
    if (v->browser_mem_tier != 1 || v->browser_boost || v->browser_cache_boost || v->browser_adblock) {
        send_browser_cfg(v);
    }
}

static void publish_drag_progress(view4_t *v, bool active, int permille) {
    if (!v->dpy || v->atom_drag == None) return;
    unsigned long vals[2] = {
        active ? 1ul : 0ul,
        (unsigned long)clamp_int(permille, 0, 1000)
    };
    XChangeProperty(v->dpy, v->root, v->atom_drag, XA_CARDINAL, 32,
                    PropModeReplace, (const unsigned char *)vals, 2);
    XFlush(v->dpy);
}

static void send_layout_request(view4_t *v, unsigned long code) {
    if (!v->dpy || v->atom_req == None) return;
    XChangeProperty(v->dpy, v->root, v->atom_req, XA_CARDINAL, 32,
                    PropModeReplace, (const unsigned char *)&code, 1);
    XFlush(v->dpy);
}

static void publish_surface_atom(view4_t *v) {
    if (!v->dpy || v->atom_surface == None) return;
    unsigned long vals[6] = {
        (unsigned long)v->win,
        (unsigned long)v->video_pix,
        (unsigned long)(v->pix_w > 0 ? v->pix_w : 0),
        (unsigned long)(v->pix_h > 0 ? v->pix_h : 0),
        (unsigned long)(v->win_w > 0 ? v->win_w : 0),
        (unsigned long)(v->win_h > 0 ? v->win_h : 0)
    };
    XChangeProperty(v->dpy, v->root, v->atom_surface, XA_CARDINAL, 32,
                    PropModeReplace, (const unsigned char *)vals, 6);
    XFlush(v->dpy);
}

static void ensure_video_pixmap(view4_t *v, int pw, int ph) {
    if (pw < 16 || ph < 16) return;
    if (v->video_pix != None && v->pix_w == pw && v->pix_h == ph) return;

    /* Schedule old pixmap cleanup cleanly after 600ms so any in-flight VAAPI PutSurface never faults */
    if (v->deferred_free_pix != None) {
        if (v->deferred_free_pic != None) XRenderFreePicture(v->dpy, v->deferred_free_pic);
        XFreePixmap(v->dpy, v->deferred_free_pix);
        v->deferred_free_pic = None;
        v->deferred_free_pix = None;
    }
    if (v->video_pix != None) {
        v->deferred_free_pix = v->video_pix;
        v->deferred_free_pic = v->video_pic;
        v->deferred_free_at_ms = mono_ms() + 600u;
    }

    v->video_pix = XCreatePixmap(v->dpy, v->root, (unsigned)pw, (unsigned)ph, (unsigned)v->depth);
    GC gc = XCreateGC(v->dpy, v->video_pix, 0, NULL);
    XSetForeground(v->dpy, gc, 0);
    XFillRectangle(v->dpy, v->video_pix, gc, 0, 0, (unsigned)pw, (unsigned)ph);
    XFreeGC(v->dpy, gc);

    XRenderPictFormat *fmt = XRenderFindVisualFormat(v->dpy, v->vis);
    XRenderPictureAttributes pa;
    memset(&pa, 0, sizeof(pa));
    v->video_pic = XRenderCreatePicture(v->dpy, v->video_pix, fmt, 0, &pa);
    v->pix_w = pw;
    v->pix_h = ph;
    publish_surface_atom(v);
}

static void ensure_backbuffer(view4_t *v, int w, int h) {
    if (w < 16 || h < 16) return;
    if (v->buf_pix != None && v->win_w == w && v->win_h == h) return;

    if (v->buf_surf) { cairo_surface_destroy(v->buf_surf); v->buf_surf = NULL; }
    if (v->buf_pic != None) { XRenderFreePicture(v->dpy, v->buf_pic); v->buf_pic = None; }
    if (v->buf_pix != None) { XFreePixmap(v->dpy, v->buf_pix); v->buf_pix = None; }

    v->win_w = w;
    v->win_h = h;
    v->buf_pix = XCreatePixmap(v->dpy, v->root, (unsigned)w, (unsigned)h, (unsigned)v->depth);
    XRenderPictFormat *fmt = XRenderFindVisualFormat(v->dpy, v->vis);
    XRenderPictureAttributes pa;
    memset(&pa, 0, sizeof(pa));
    v->buf_pic = XRenderCreatePicture(v->dpy, v->buf_pix, fmt, 0, &pa);
    v->buf_surf = cairo_xlib_surface_create(v->dpy, v->buf_pix, v->vis, w, h);
    if (!v->copy_gc) v->copy_gc = XCreateGC(v->dpy, v->buf_pix, 0, NULL);
    XRenderColor matte = {0x1500, 0x1500, 0x1600, 0xffff};
    XRenderFillRectangle(v->dpy, PictOpSrc, v->buf_pic, &matte, 0, 0, (unsigned)w, (unsigned)h);
    XCopyArea(v->dpy, v->buf_pix, v->win, v->copy_gc, 0, 0, (unsigned)w, (unsigned)h, 0, 0);
    publish_surface_atom(v);
}

static void compute_single_video_geom(int dw, int dh, int W, int H,
                                      bool is_full, bool use_cover,
                                      cw_rect_t *src_out, cw_rect_t *dst_out) {
    (void)is_full;
    double src_ar = (double)dw / (double)dh;
    double dst_ar = (double)W / (double)H;
    if (fabs(src_ar - dst_ar) <= 0.03) {
        /* Xiaomi CarWith H.264 16px-macroblock alignment can leave 2-3px pillarbox + ringing
         * vertical white lines on left/right edges when upscaled to 1920x1100 fullscreen.
         * Trim 4px (0.5%) on left & right edges when scaled so fullscreen edges are 100% clean. */
        if (is_full && dw != W && dw >= 1024) {
            *src_out = (cw_rect_t){4, 0, dw - 8, dh};
        } else {
            *src_out = (cw_rect_t){0, 0, dw, dh};
        }
        *dst_out = (cw_rect_t){0, 0, W, H};
        return;
    }
    if (use_cover) {
        /* Full-viewport fit WITHOUT chopping off CarWith's left dock or right map/cards!
         * At most trim 2% outer padding on the wider axis so 100% of CarWith UI remains visible. */
        if (src_ar > dst_ar * 1.25) {
            int trim_x = dw / 50; /* 2% outer bezel trim only */
            *src_out = (cw_rect_t){trim_x, 0, clamp_int(dw - trim_x * 2, 16, dw), dh};
        } else if (dst_ar > src_ar * 1.25) {
            int trim_y = dh / 50; /* 2% top/bottom bezel trim only */
            *src_out = (cw_rect_t){0, trim_y, dw, clamp_int(dh - trim_y * 2, 16, dh)};
        } else {
            *src_out = (cw_rect_t){0, 0, dw, dh};
        }
        *dst_out = (cw_rect_t){0, 0, W, H};
        return;
    }
    *src_out = (cw_rect_t){0, 0, dw, dh};
    double sx = (double)W / (double)dw;
    double sy = (double)H / (double)dh;
    double s = (sx < sy) ? sx : sy;
    int fw = clamp_int((int)lround((double)dw * s), 1, W);
    int fh = clamp_int((int)lround((double)dh * s), 1, H);
    dst_out->w = fw;
    dst_out->h = fh;
    dst_out->x = (W - fw) / 2;
    dst_out->y = (H - fh) / 2;
}

static cw_rect_t lerp_cw_rect(cw_rect_t a, cw_rect_t b, double t) {
    if (t <= 0.0) return a;
    if (t >= 1.0) return b;
    cw_rect_t r;
    r.x = (int)lround((double)a.x + ((double)b.x - (double)a.x) * t);
    r.y = (int)lround((double)a.y + ((double)b.y - (double)a.y) * t);
    r.w = (int)lround((double)a.w + ((double)b.w - (double)a.w) * t);
    r.h = (int)lround((double)a.h + ((double)b.h - (double)a.h) * t);
    return r;
}

static void compute_video_geometry(const view4_t *v, cw_rect_t *src_out, cw_rect_t *dst_out) {
    int W = v->logical_w > 0 ? v->logical_w : 1180;
    int H = v->logical_h > 0 ? v->logical_h : 1020;
    int dw = v->pix_w > 0 ? v->pix_w : (v->dec_w > 0 ? v->dec_w : 1180);
    int dh = v->pix_h > 0 ? v->pix_h : (v->dec_h > 0 ? v->dec_h : 1020);
    if (W <= 1184) {
        compute_single_video_geom(dw, dh, W, H, false, v->split_fill, src_out, dst_out);
        return;
    }
    if (W >= 1912) {
        compute_single_video_geom(dw, dh, W, H, true, v->full_fill, src_out, dst_out);
        return;
    }
    /* Smooth continuous blend across Split (1180) <-> Fullscreen (1920): 0px crop snap! */
    cw_rect_t s0, d0, s1, d1;
    compute_single_video_geom(dw, dh, W, H, false, v->split_fill, &s0, &d0);
    compute_single_video_geom(dw, dh, W, H, true,  v->full_fill,  &s1, &d1);
    double t = ((double)W - 1180.0) / (1920.0 - 1180.0);
    *src_out = lerp_cw_rect(s0, s1, t);
    *dst_out = lerp_cw_rect(d0, d1, t);
}

static bool read_root_cardinals(Display *d, Window root, Atom atom, unsigned long *out, unsigned long want) {
    if (!d || atom == None) return false;
    Atom type = None;
    int fmt = 0;
    unsigned long n = 0, extra = 0;
    unsigned char *data = NULL;
    bool ok = false;
    if (XGetWindowProperty(d, root, atom, 0, (long)want, False, XA_CARDINAL,
                           &type, &fmt, &n, &extra, &data) == Success &&
        data && type == XA_CARDINAL && fmt == 32 && n >= want) {
        const unsigned long *v = (const unsigned long *)data;
        for (unsigned long i = 0; i < want; i++) out[i] = v[i];
        ok = true;
    }
    if (data) XFree(data);
    return ok;
}

static void cancel_phone_touches(view4_t *v);
static void paint_frame(view4_t *v);

static void sync_root_properties(view4_t *v) {
    unsigned long lv[6] = {0};
    if (read_root_cardinals(v->dpy, v->root, v->atom_layout, lv, 6)) {
        int lw      = (int)lv[0];
        int lh      = (int)lv[1];
        uint32_t nf = (uint32_t)lv[2];
        int ng      = (int)lv[3];
        bool nday   = (lv[4] != 0ul);
        bool need_resize = (lw >= 320 && lw <= 1920 && lh >= 240 && lh <= 1200 &&
                            (lw != v->win_w || lh != v->win_h));
        if (nf != v->layout_flags || ng != v->gear || nday != v->day_mode) {
            if ((nf & (CW_FLAG_REVERSE_YIELD | CW_FLAG_HMI_BLOCKED)) != 0u ||
                (nf & CW_FLAG_ACTIVE) == 0u) {
                cancel_phone_touches(v);
            }
            if ((nf & CW_FLAG_ACTIVE) == 0u && v->settings_open) {
                v->settings_open = false;
            }
            v->layout_flags = nf;
            v->gear         = ng;
            v->day_mode     = nday;
            v->dirty        = true;
        }
        if (need_resize) {
            view_logf("layout_resize %dx%d -> %dx%d flags=0x%x",
                      v->win_w, v->win_h, lw, lh, nf);
            v->logical_w = lw;
            v->logical_h = lh;
    XSetWindowBackground(v->dpy, v->win, (nday && lw <= 1220) ? 0xf4f4f4UL : 0x151516UL);
            XResizeWindow(v->dpy, v->win, (unsigned int)lw, (unsigned int)lh);
            ensure_backbuffer(v, lw, lh);
            paint_frame(v);
            XFlush(v->dpy);
            v->post_resize_until_ms = 0u;
            v->dirty = false;
        }
    }

    unsigned long dg[4] = {0};
    if (read_root_cardinals(v->dpy, v->root, v->atom_diag, dg, 4)) {
        if (dg[1] != v->rev_yields || dg[2] != v->rev_restores || (int)dg[3] != v->rev_countdown) {
            v->rev_yields    = (uint32_t)dg[1];
            v->rev_restores  = (uint32_t)dg[2];
            v->rev_countdown = (int)dg[3];
            v->dirty         = true;
        }
    }

    unsigned long ls[4] = {0};
    if (read_root_cardinals(v->dpy, v->root, v->atom_link_stat, ls, 4)) {
        int nst = (int)ls[0];
        int ndw = (int)ls[1];
        int ndh = (int)ls[2];
        int nfp = (int)ls[3];
        bool holding_res_switch = (v->res_switch_hold_until_ms != 0u && mono_ms() < v->res_switch_hold_until_ms);
        if (nst != CW_LINK_STREAMING && nst != CW_LINK_AUTH && !holding_res_switch) {
            if (v->has_frame) { v->has_frame = false; v->dirty = true; }
            v->auto_opened_this_session = false;
        }
        if (nst == CW_LINK_STREAMING && !v->auto_opened_this_session) {
            v->auto_opened_this_session = true;
            if (v->auto_open_on_connect &&
                v->gear != CW_GEAR_R &&
                (v->layout_flags & (CW_FLAG_ACTIVE | CW_FLAG_REVERSE_YIELD | CW_FLAG_HMI_BLOCKED)) == 0u) {
                view_logf("phone connected (STREAMING) -> auto-opening CarWith app view");
                send_layout_request(v, CW_REQ_OPEN);
            }
        }
        if (nst != v->link_state || ndw != v->dec_w || ndh != v->dec_h || nfp != v->link_fps) {
            v->link_state = nst;
            if (ndw > 16 && ndh > 16) {
                v->dec_w = ndw;
                v->dec_h = ndh;
                if (!holding_res_switch) ensure_video_pixmap(v, v->dec_w, v->dec_h);
            }
            v->link_fps   = nfp;
            v->dirty = true;
        }
    }

    Atom type = None;
    int fmt = 0;
    unsigned long n = 0, extra = 0;
    unsigned char *pdata = NULL;
    if (v->atom_link_peer != None &&
        XGetWindowProperty(v->dpy, v->root, v->atom_link_peer, 0, 64, False, AnyPropertyType,
                           &type, &fmt, &n, &extra, &pdata) == Success && pdata) {
        char buf[128];
        size_t cp = n < sizeof(buf) - 1u ? (size_t)n : sizeof(buf) - 1u;
        memcpy(buf, pdata, cp);
        buf[cp] = '\0';
        if (strcmp(buf, v->peer_name) != 0) {
            snprintf(v->peer_name, sizeof(v->peer_name), "%s", buf);
            if (strcmp(buf, "RES_SWITCH") == 0) {
                v->res_switch_hold_until_ms = mono_ms() + 4500u;
            }
            v->dirty = true;
        }
    }
    if (pdata) XFree(pdata);

    unsigned long sv[4] = {0};
    if (v->atom_set_layout != None &&
        read_root_cardinals(v->dpy, v->root, v->atom_set_layout, sv, 4)) {
        int sw = (int)sv[0], sh = (int)sv[1];
        bool sact = (sv[2] != 0ul);
        bool sday = (sv[3] != 0ul);
        if (sact != v->set_active) {
            v->set_active = sact;
            if (sact) v->set_dirty = true;
        }
        if (sw >= 320 && sw <= 1920 && sh >= 240 && sh <= 1200 &&
            (sw != v->set_win_w || sh != v->set_win_h)) {
            XResizeWindow(v->dpy, v->set_win, (unsigned int)sw, (unsigned int)sh);
            if (v->set_buf_surf) { cairo_surface_destroy(v->set_buf_surf); v->set_buf_surf = NULL; }
            if (v->set_buf_pix != None) { XFreePixmap(v->dpy, v->set_buf_pix); v->set_buf_pix = None; }
            v->set_win_w = sw;
            v->set_win_h = sh;
            v->set_buf_pix = XCreatePixmap(v->dpy, v->root, (unsigned)sw, (unsigned)sh, (unsigned)v->depth);
            v->set_buf_surf = cairo_xlib_surface_create(v->dpy, v->set_buf_pix, v->vis, sw, sh);
            if (!v->set_copy_gc) v->set_copy_gc = XCreateGC(v->dpy, v->set_buf_pix, 0, NULL);
            v->set_dirty = true;
        }
        if (sday != v->set_day_mode) {
            v->set_day_mode = sday;
            v->set_dirty = true;
        }
    }
}

static void round_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
    if (r > w * 0.5) r = w * 0.5;
    if (r > h * 0.5) r = h * 0.5;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2.0, 0.0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0.0, M_PI / 2.0);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2.0, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 1.5 * M_PI);
    cairo_close_path(cr);
}

static void draw_text(cairo_t *cr, const char *txt, double x, double y, double sz,
                      bool bold, double r, double g, double b, double a) {
    if (!txt || !txt[0]) return;
    cairo_select_font_face(cr, "Noto Sans CJK SC", CAIRO_FONT_SLANT_NORMAL,
                           bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, sz);
    cairo_set_source_rgba(cr, r, g, b, a);
    cairo_move_to(cr, x, y);
    cairo_show_text(cr, txt);
}

static void draw_text_centered(cairo_t *cr, const char *txt, double cx, double y, double sz,
                               bool bold, double r, double g, double b, double a) {
    if (!txt || !txt[0]) return;
    cairo_select_font_face(cr, "Noto Sans CJK SC", CAIRO_FONT_SLANT_NORMAL,
                           bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, sz);
    cairo_text_extents_t ext;
    cairo_text_extents(cr, txt, &ext);
    cairo_set_source_rgba(cr, r, g, b, a);
    cairo_move_to(cr, cx - (ext.width * 0.5 + ext.x_bearing), y);
    cairo_show_text(cr, txt);
}

static void draw_pill_btn(cairo_t *cr, cw_rect_t rc, const char *label, bool active,
                          double bg_r, double bg_g, double bg_b, double bg_a,
                          double fg_r, double fg_g, double fg_b) {
    round_rect(cr, rc.x, rc.y, rc.w, rc.h, rc.h * 0.5);
    if (active) {
        cairo_set_source_rgba(cr, 0.235, 0.510, 0.957, 0.92);
    } else {
        cairo_set_source_rgba(cr, bg_r, bg_g, bg_b, bg_a);
    }
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, fg_r, fg_g, fg_b, active ? 0.45 : 0.16);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    cairo_select_font_face(cr, "Noto Sans CJK SC", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 17.0);
    cairo_text_extents_t ext;
    cairo_text_extents(cr, label, &ext);
    if (active) cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 1.0);
    else        cairo_set_source_rgba(cr, fg_r, fg_g, fg_b, 0.96);
    double tx = rc.x + rc.w * 0.5 - (ext.width * 0.5 + ext.x_bearing);
    double ty = rc.y + rc.h * 0.5 - (ext.height * 0.5 + ext.y_bearing);
    cairo_move_to(cr, tx, ty);
    cairo_show_text(cr, label);
}

static void draw_hero_icon(cairo_t *cr, view4_t *v, double cx, double cy, double sz) {
    if (v->hero_png && cairo_surface_status(v->hero_png) == CAIRO_STATUS_SUCCESS) {
        int iw = cairo_image_surface_get_width(v->hero_png);
        int ih = cairo_image_surface_get_height(v->hero_png);
        if (iw > 0 && ih > 0) {
            cairo_save(cr);
            round_rect(cr, cx - sz * 0.5, cy - sz * 0.5, sz, sz, sz * 0.22);
            cairo_clip(cr);
            cairo_translate(cr, cx - sz * 0.5, cy - sz * 0.5);
            cairo_scale(cr, sz / (double)iw, sz / (double)ih);
            cairo_set_source_surface(cr, v->hero_png, 0.0, 0.0);
            cairo_paint(cr);
            cairo_restore(cr);
            return;
        }
    }
    round_rect(cr, cx - sz * 0.5, cy - sz * 0.5, sz, sz, sz * 0.22);
    cairo_set_source_rgb(cr, 0.235, 0.510, 0.957);
    cairo_fill(cr);
    draw_text_centered(cr, "CarWith", cx, cy + 7.0, 22.0, true, 1.0, 1.0, 1.0, 1.0);
}

#define CW_CORNER_SZ  48
#define CW_CORNER_RAD 36.0

static uint64_t g_corner_sample_ms = 0;
static unsigned char g_corner_rgb[4][3] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
static bool g_corner_rgb_valid = false;

static unsigned char pixel_channel(unsigned long p, unsigned long mask) {
    if (!mask) return 0;
    int shift = 0;
    unsigned long m = mask;
    while ((m & 1UL) == 0UL && shift < 31) { m >>= 1; ++shift; }
    unsigned long v = (p & mask) >> shift;
    return (unsigned char)((v * 255UL) / m);
}

/* Sample the phone's own background just inside each rounded corner. In
 * Tesla Night mode the phone CarWith UI may have its own dark gradient
 * (e.g. #1e3745), so a fixed Tesla-chrome colour leaves a visible patch.
 * Sampling removes that patch in both phone themes while Day mode keeps the
 * already-validated light matte. */
static bool sample_corner_rgb(view4_t *v, unsigned char out[4][3]) {
    if (!v || !v->buf_pix || v->win_w < 200 || v->win_h < 200) return false;
    int rx = v->video_fit_rect.x, ry = v->video_fit_rect.y;
    int rw = v->video_fit_rect.w, rh = v->video_fit_rect.h;
    if (rw < 160 || rh < 160) return false;
    for (int k = 0; k < 4; ++k) {
        int sx = (k == 0 || k == 2) ? rx + 40 : rx + rw - 48;
        int sy = (k < 2) ? ry + 10 : ry + rh - 18;
        XImage *im = XGetImage(v->dpy, v->buf_pix, sx, sy, 8, 8, AllPlanes, ZPixmap);
        if (!im) return false;
        unsigned long sr = 0, sg = 0, sb = 0;
        for (int y = 0; y < 8; ++y) {
            for (int x = 0; x < 8; ++x) {
                unsigned long p = XGetPixel(im, x, y);
                sr += pixel_channel(p, v->vis->red_mask);
                sg += pixel_channel(p, v->vis->green_mask);
                sb += pixel_channel(p, v->vis->blue_mask);
            }
        }
        XDestroyImage(im);
        out[k][0] = (unsigned char)(sr / 64UL);
        out[k][1] = (unsigned char)(sg / 64UL);
        out[k][2] = (unsigned char)(sb / 64UL);
    }
    return true;
}

static void ensure_corner_masks(view4_t *v, bool day) {
    uint64_t now = mono_ms();
    bool need_rebuild = (!v->corner_ready || v->corner_is_day != day);
    if (!need_rebuild) {
        /* Do not poll XGetImage every frame/second: that stalls the compositor
         * and was felt as recurring map hitches. After a theme switch take just
         * one follow-up sample ~1.5s later to let the phone finish repainting. */
        if (g_corner_sample_ms == 0 || now < g_corner_sample_ms) return;
        g_corner_sample_ms = 0;
        unsigned char fresh[4][3];
        if (!sample_corner_rgb(v, fresh)) return;
        if (g_corner_rgb_valid && memcmp(fresh, g_corner_rgb, sizeof(g_corner_rgb)) == 0) return;
        memcpy(g_corner_rgb, fresh, sizeof(g_corner_rgb));
        g_corner_rgb_valid = true;
        need_rebuild = true;
    } else {
        unsigned char fresh[4][3];
        if (sample_corner_rgb(v, fresh)) {
            memcpy(g_corner_rgb, fresh, sizeof(g_corner_rgb));
            g_corner_rgb_valid = true;
        }
        g_corner_sample_ms = now + 1500u;
    }
    XRenderPictFormat *fmt32 = XRenderFindStandardFormat(v->dpy, PictStandardARGB32);
    if (!fmt32) return;

    for (int k = 0; k < 4; k++) {
        if (v->corner_pic[k] != None) { XRenderFreePicture(v->dpy, v->corner_pic[k]); v->corner_pic[k] = None; }
        if (v->corner_pix[k] != None) { XFreePixmap(v->dpy, v->corner_pix[k]); v->corner_pix[k] = None; }

        cairo_surface_t *img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, CW_CORNER_SZ, CW_CORNER_SZ);
        cairo_t *cr = cairo_create(img);
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        /* Both themes: use the phone's sampled local background just inside the
         * corner (fall back to Tesla Day #F4F4F4 / Night #151516 only if sampling failed). */
        double cr_r = g_corner_rgb_valid ? g_corner_rgb[k][0] / 255.0 : (day ? 244.0 / 255.0 : 21.0 / 255.0);
        double cr_g = g_corner_rgb_valid ? g_corner_rgb[k][1] / 255.0 : (day ? 244.0 / 255.0 : 21.0 / 255.0);
        double cr_b = g_corner_rgb_valid ? g_corner_rgb[k][2] / 255.0 : (day ? 244.0 / 255.0 : 22.0 / 255.0);
        cairo_set_source_rgba(cr, cr_r, cr_g, cr_b, 1.0);
        cairo_paint(cr);

        /* Punch out the inner rounded corner with smooth anti-aliasing */
        cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
        double rx = (k == 1 || k == 3) ? (double)(-CW_CORNER_SZ) : 0.0;
        double ry = (k == 2 || k == 3) ? (double)(-CW_CORNER_SZ) : 0.0;
        round_rect(cr, rx, ry, (double)(CW_CORNER_SZ * 2), (double)(CW_CORNER_SZ * 2), CW_CORNER_RAD);
        cairo_fill(cr);
        cairo_destroy(cr);
        cairo_surface_flush(img);

        v->corner_pix[k] = XCreatePixmap(v->dpy, v->root, CW_CORNER_SZ, CW_CORNER_SZ, 32);
        GC gc32 = XCreateGC(v->dpy, v->corner_pix[k], 0, NULL);
        XImage xim;
        memset(&xim, 0, sizeof(xim));
        xim.width = CW_CORNER_SZ;
        xim.height = CW_CORNER_SZ;
        xim.format = ZPixmap;
        xim.data = (char *)cairo_image_surface_get_data(img);
        xim.byte_order = LSBFirst;
        xim.bitmap_unit = 32;
        xim.bitmap_bit_order = LSBFirst;
        xim.bitmap_pad = 32;
        xim.depth = 32;
        xim.bytes_per_line = cairo_image_surface_get_stride(img);
        xim.bits_per_pixel = 32;
        XInitImage(&xim);
        XPutImage(v->dpy, v->corner_pix[k], gc32, &xim, 0, 0, 0, 0, CW_CORNER_SZ, CW_CORNER_SZ);
        XFreeGC(v->dpy, gc32);
        cairo_surface_destroy(img);

        v->corner_pic[k] = XRenderCreatePicture(v->dpy, v->corner_pix[k], fmt32, 0, NULL);
    }
    v->corner_is_day = day;
    v->corner_ready = true;
}

static void paint_frame(view4_t *v) {
    if (!v->buf_surf || v->win_w < 16 || v->win_h < 16) return;
    int W = v->win_w, H = v->win_h;
    bool streaming = (v->link_state == CW_LINK_STREAMING &&
                      v->has_frame && v->video_pix != None && v->pix_w > 0);
    bool light = v->day_mode;
    bool is_split = (W <= 1220) && ((v->layout_flags & CW_FLAG_FULLSCREEN) == 0u);

    v->logical_w = W;
    v->logical_h = H;
    compute_video_geometry(v, &v->video_src_rect, &v->video_fit_rect);

    if (streaming) {
        int rx = v->video_fit_rect.x;
        int ry = v->video_fit_rect.y;
        int rw = clamp_int(v->video_fit_rect.w, 1, W);
        int rh = clamp_int(v->video_fit_rect.h, 1, H);

        /* 1. Theme-matched surround: only fill letterbox strips when geometry/theme changes
         * (avoids full-window overdraw flicker & saves VRAM bandwidth every frame!) */
        Picture dst_pic = (v->win_pic != None) ? v->win_pic : v->buf_pic;
        static Pixmap    s_last_vpix = None;
        static cw_rect_t s_last_src  = {0, 0, 0, 0};
        static cw_rect_t s_last_fit  = {0, 0, 0, 0};
        static int       s_last_w    = 0, s_last_h = 0;
        static bool      s_last_day  = false, s_last_split = false;
        bool geom_changed = (v->video_pix != s_last_vpix ||
                             W != s_last_w || H != s_last_h ||
                             light != s_last_day || is_split != s_last_split ||
                             memcmp(&v->video_src_rect, &s_last_src, sizeof(s_last_src)) != 0 ||
                             memcmp(&v->video_fit_rect, &s_last_fit, sizeof(s_last_fit)) != 0);
        if (geom_changed && (rx > 0 || ry > 0 || rw < W || rh < H)) {
            XRenderColor surround = (is_split && light)
                ? (XRenderColor){0xf400, 0xf400, 0xf400, 0xffff}
                : (XRenderColor){0x1500, 0x1500, 0x1600, 0xffff};
            if (ry > 0) XRenderFillRectangle(v->dpy, PictOpSrc, dst_pic, &surround, 0, 0, (unsigned)W, (unsigned)ry);
            if (ry + rh < H) XRenderFillRectangle(v->dpy, PictOpSrc, dst_pic, &surround, 0, ry + rh, (unsigned)W, (unsigned)(H - (ry + rh)));
            if (rx > 0) XRenderFillRectangle(v->dpy, PictOpSrc, dst_pic, &surround, 0, ry, (unsigned)rx, (unsigned)rh);
            if (rx + rw < W) XRenderFillRectangle(v->dpy, PictOpSrc, dst_pic, &surround, rx + rw, ry, (unsigned)(W - (rx + rw)), (unsigned)rh);
        }
        /* 2. Composite hardware-decoded VAAPI Pixmap directly into v->win (zero buf_pix copy!) */
        if (rx == 0 && ry == 0 && rw == W && rh == H &&
            rw == v->video_src_rect.w && rh == v->video_src_rect.h &&
            v->video_src_rect.x == 0 && v->video_src_rect.y == 0) {
            s_last_vpix = v->video_pix; s_last_src = v->video_src_rect; s_last_fit = v->video_fit_rect;
            s_last_w = W; s_last_h = H; s_last_day = light; s_last_split = is_split;
            memset(&v->btn_reprobe, 0, sizeof(v->btn_reprobe));
            XCopyArea(v->dpy, v->video_pix, v->win, v->copy_gc, 0, 0, (unsigned)W, (unsigned)H, 0, 0);
            XFlush(v->dpy);
            v->dirty = false;
            return;
        }
        if (geom_changed) {
            if (rw != v->video_src_rect.w ||
                rh != v->video_src_rect.h ||
                v->video_src_rect.x != 0 || v->video_src_rect.y != 0) {
                double sx = (double)v->video_src_rect.w / (double)rw;
                double sy = (double)v->video_src_rect.h / (double)rh;
                XTransform xform = {{
                    {XDoubleToFixed(sx), 0, XDoubleToFixed((double)v->video_src_rect.x)},
                    {0, XDoubleToFixed(sy), XDoubleToFixed((double)v->video_src_rect.y)},
                    {0, 0, XDoubleToFixed(1.0)}
                }};
                XRenderSetPictureTransform(v->dpy, v->video_pic, &xform);
                XRenderSetPictureFilter(v->dpy, v->video_pic, FilterGood, NULL, 0);
            } else {
                XTransform ident = {{
                    {XDoubleToFixed(1.0), 0, 0},
                    {0, XDoubleToFixed(1.0), 0},
                    {0, 0, XDoubleToFixed(1.0)}
                }};
                XRenderSetPictureTransform(v->dpy, v->video_pic, &ident);
                XRenderSetPictureFilter(v->dpy, v->video_pic, FilterNearest, NULL, 0);
            }
            s_last_vpix = v->video_pix; s_last_src = v->video_src_rect; s_last_fit = v->video_fit_rect;
            s_last_w = W; s_last_h = H; s_last_day = light; s_last_split = is_split;
        }
        XRenderComposite(v->dpy, PictOpSrc, v->video_pic, None, dst_pic,
                         0, 0, 0, 0,
                         rx, ry,
                         (unsigned)rw, (unsigned)rh);

        /* Fast zero-Cairo streaming path (direct to v->win when win_pic available) */
        memset(&v->btn_reprobe, 0, sizeof(v->btn_reprobe));
        if (dst_pic != v->win_pic) {
            XCopyArea(v->dpy, v->buf_pix, v->win, v->copy_gc, 0, 0, (unsigned)W, (unsigned)H, 0, 0);
        }
        XFlush(v->dpy);
        v->dirty = false;
        return;
    }

    cairo_t *cr = cairo_create(v->buf_surf);
    memset(&v->btn_reprobe, 0, sizeof(v->btn_reprobe));

    if (!streaming) {
        double bg_r = light ? 0.957 : 0.067;
        double bg_g = light ? 0.961 : 0.075;
        double bg_b = light ? 0.969 : 0.090;
        double card_r = light ? 1.0 : 0.110;
        double card_g = light ? 1.0 : 0.122;
        double card_b = light ? 1.0 : 0.149;
        double fg_r = light ? 0.078 : 0.949;
        double fg_g = light ? 0.090 : 0.957;
        double fg_b = light ? 0.114 : 0.973;
        double mut_r = light ? 0.36 : 0.62;
        double mut_g = light ? 0.39 : 0.65;
        double mut_b = light ? 0.44 : 0.71;

        cairo_set_source_rgb(cr, bg_r, bg_g, bg_b);
        cairo_paint(cr);

        double cx = W * 0.5;
        double card_w = fmin(760.0, W - 96.0);
        double card_h = 430.0;
        double card_x = cx - card_w * 0.5;
        double card_y = (H - 96.0 - card_h) * 0.5;
        if (card_y < 48.0) card_y = 48.0;

        round_rect(cr, card_x, card_y, card_w, card_h, 24.0);
        cairo_set_source_rgb(cr, card_r, card_g, card_b);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, fg_r, fg_g, fg_b, light ? 0.08 : 0.10);
        cairo_set_line_width(cr, 1.0);
        cairo_stroke(cr);

        draw_hero_icon(cr, v, cx, card_y + 84.0, 96.0);

        const char *title = "等待连接小米 CarWith（有线 / 5G 无线）";
        char sub[192] = "无线：打开手机 CarWith 自动发现（首次配对码 123456） · 有线：直插中控 USB 口";
        if (strncmp(v->peer_name, "USB_COOLDOWN:", 13) == 0) {
            const char *secs = v->peer_name + 13;
            title = "正在进行 USB 端口冷却保护...";
            snprintf(sub, sizeof(sub),
                     "防止车机内核 USB 限流断连，将在 %s 秒后自动重连小米 CarWith",
                     secs[0] ? secs : "...");
        } else if (v->link_state == CW_LINK_AUTH) {
            title = "正在进行 ICCOA CarLink 鉴权握手...";
            snprintf(sub, sizeof(sub), "已发现设备 %s · 正在协商投屏分辨率与加密密钥",
                     v->peer_name[0] ? v->peer_name : "Xiaomi USB AOA");
        } else if (v->link_state == CW_LINK_STREAMING) {
            title = "已连接手机 · 正在等待关键视频帧...";
            snprintf(sub, sizeof(sub), "%s · VAAPI 硬解管线已就绪 (%dx%d)",
                     v->peer_name[0] ? v->peer_name : "Xiaomi Phone", v->dec_w, v->dec_h);
        }

        draw_text_centered(cr, title, cx, card_y + 174.0, 28.0, true, fg_r, fg_g, fg_b, 1.0);
        draw_text_centered(cr, sub, cx, card_y + 212.0, 17.0, false, mut_r, mut_g, mut_b, 1.0);

        v->btn_reprobe = (cw_rect_t){(int)(cx - 125.0), (int)(card_y + 242.0), 250, 44};
        bool reprobing = (v->reprobe_until_ms != 0u && mono_ms() < v->reprobe_until_ms);
        draw_pill_btn(cr, v->btn_reprobe, reprobing ? "正在重新探测 USB..." : "重新探测 USB 手机", true,
                      reprobing ? 0.16 : 0.235, reprobing ? 0.39 : 0.510, reprobing ? 0.78 : 0.957,
                      1.0, fg_r, fg_g, fg_b);
        if (reprobing) {
            draw_text_centered(cr, "已触发重连扫描；如内核已限流请重新插拔手机 USB 线",
                               cx, card_y + 302.0, 14.0, false, 0.35, 0.65, 1.0, 0.98);
        }

        /* Status telemetry & gesture guide */
        double gy = card_y + 324.0;
        char row1[160], row2[160];
        snprintf(row1, sizeof(row1), "硬解引擎: Intel VAAPI iHD   |   音频输出: %s (48kHz)",
                 v->audio_use_media ? "app_out_media" : "app_out_chromium");
        snprintf(row2, sizeof(row2), "倒车恢复: %s (%s)   |   手势: 左缘左滑全屏 · 顶部下拉收起",
                 v->auto_restore ? "已启用" : "手动",
                 v->restore_delay_s == 0 ? "立即恢复" : "延时恢复");
        draw_text_centered(cr, row1, cx, gy, 15.0, false, mut_r, mut_g, mut_b, 0.95);
        draw_text_centered(cr, row2, cx, gy + 30.0, 15.0, false, mut_r, mut_g, mut_b, 0.95);
        draw_text_centered(cr, "画布比例、填充模式与音频设置请打开应用栏「高级设置」",
                           cx, gy + 64.0, 14.0, false, 0.235, 0.510, 0.957, 0.92);
    }

    /* Bottom floating capsule completely removed per native UX design:
     * fullscreen/split uses smooth edge-swipe gestures; dismiss uses native top drag-down;
     * settings live in standalone native app '高级设置'. */
    memset(&v->dock_rect, 0, sizeof(v->dock_rect));
    memset(&v->dock_hit_rect, 0, sizeof(v->dock_hit_rect));
    memset(&v->btn_settings, 0, sizeof(v->btn_settings));
    memset(&v->btn_expand, 0, sizeof(v->btn_expand));
    memset(&v->btn_close, 0, sizeof(v->btn_close));
    memset(&v->btn_dock_fold, 0, sizeof(v->btn_dock_fold));

    cairo_destroy(cr);
    XCopyArea(v->dpy, v->buf_pix, v->win, v->copy_gc, 0, 0, (unsigned)W, (unsigned)H, 0, 0);
    XFlush(v->dpy);
    v->dirty = false;
}

static void draw_mono_switch(cairo_t *cr, cw_rect_t rc, bool on, bool light) {
    double r = rc.h * 0.5;
    round_rect(cr, rc.x, rc.y, rc.w, rc.h, r);
    if (on) {
        if (light) cairo_set_source_rgb(cr, 0.095, 0.098, 0.110); /* Obsidian black track */
        else       cairo_set_source_rgb(cr, 0.945, 0.949, 0.961); /* Crisp white track */
    } else {
        if (light) cairo_set_source_rgb(cr, 0.820, 0.824, 0.843);
        else       cairo_set_source_rgb(cr, 0.180, 0.192, 0.224);
    }
    cairo_fill(cr);

    double pad = 3.5;
    double kr = (rc.h - pad * 2.0) * 0.5;
    double kx = on ? (rc.x + rc.w - pad - kr) : (rc.x + pad + kr);
    double ky = rc.y + rc.h * 0.5;
    cairo_arc(cr, kx, ky, kr, 0.0, 2.0 * M_PI);
    if (on && !light) cairo_set_source_rgb(cr, 0.067, 0.071, 0.086);
    else              cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
    cairo_fill(cr);
}

static void draw_mono_chip(cairo_t *cr, cw_rect_t rc, const char *label, bool active, bool light, bool dot_blue) {
    round_rect(cr, rc.x, rc.y, rc.w, rc.h, rc.h * 0.5);
    if (active) {
        if (light) cairo_set_source_rgb(cr, 0.095, 0.098, 0.110);
        else       cairo_set_source_rgb(cr, 0.945, 0.949, 0.961);
        cairo_fill(cr);
    } else {
        if (light) cairo_set_source_rgb(cr, 0.933, 0.937, 0.949);
        else       cairo_set_source_rgb(cr, 0.145, 0.157, 0.184);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, light ? 0.0 : 1.0, light ? 0.0 : 1.0, light ? 0.0 : 1.0, light ? 0.06 : 0.08);
        cairo_set_line_width(cr, 1.0);
        cairo_stroke(cr);
    }

    double tr = active ? (light ? 1.0 : 0.067) : (light ? 0.12 : 0.92);
    double tg = active ? (light ? 1.0 : 0.071) : (light ? 0.13 : 0.93);
    double tb = active ? (light ? 1.0 : 0.086) : (light ? 0.15 : 0.95);

    cairo_select_font_face(cr, "Noto Sans CJK SC", CAIRO_FONT_SLANT_NORMAL,
                           active ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 16.5);
    cairo_text_extents_t ext;
    cairo_text_extents(cr, label, &ext);
    double dot_off = dot_blue ? 10.0 : 0.0;
    double tx = rc.x + rc.w * 0.5 - (ext.width * 0.5 + ext.x_bearing) + dot_off * 0.5;
    double ty = rc.y + rc.h * 0.5 - (ext.height * 0.5 + ext.y_bearing);
    if (dot_blue) {
        cairo_arc(cr, tx - 11.0, rc.y + rc.h * 0.5, 4.0, 0.0, 2.0 * M_PI);
        cairo_set_source_rgb(cr, 0.235, 0.510, 0.957);
        cairo_fill(cr);
    }
    cairo_set_source_rgb(cr, tr, tg, tb);
    cairo_move_to(cr, tx, ty);
    cairo_show_text(cr, label);
}

static void draw_circle_step(cairo_t *cr, cw_rect_t rc, const char *sym, bool light) {
    double cx = rc.x + rc.w * 0.5, cy = rc.y + rc.h * 0.5, r = rc.h * 0.5;
    cairo_arc(cr, cx, cy, r, 0.0, 2.0 * M_PI);
    if (light) cairo_set_source_rgb(cr, 0.933, 0.937, 0.949);
    else       cairo_set_source_rgb(cr, 0.165, 0.176, 0.208);
    cairo_fill(cr);
    draw_text_centered(cr, sym, cx, cy + 7.5, 22.0, true,
                       light ? 0.10 : 0.94, light ? 0.11 : 0.95, light ? 0.13 : 0.97, 1.0);
}

static void draw_set_icon(cairo_t *cr, int kind, double cx, double cy, bool light) {
    /* Subtle monochrome icon badge */
    round_rect(cr, cx - 21, cy - 21, 42, 42, 12.0);
    if (light) cairo_set_source_rgb(cr, 0.945, 0.949, 0.961);
    else       cairo_set_source_rgb(cr, 0.145, 0.157, 0.184);
    cairo_fill(cr);

    double ir = light ? 0.11 : 0.92;
    double ig = light ? 0.12 : 0.93;
    double ib = light ? 0.14 : 0.95;
    cairo_set_source_rgb(cr, ir, ig, ib);
    cairo_set_line_width(cr, 1.9);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);

    switch (kind) {
    case 0: /* Bluetooth */
        cairo_move_to(cr, cx - 5, cy - 5); cairo_line_to(cr, cx + 6, cy + 5);
        cairo_line_to(cr, cx, cy + 10);    cairo_line_to(cr, cx, cy - 10);
        cairo_line_to(cr, cx + 6, cy - 5); cairo_line_to(cr, cx - 5, cy + 5);
        cairo_stroke(cr);
        break;
    case 1: /* Wi-Fi */
        cairo_arc(cr, cx, cy + 7, 12, -2.35, -0.79); cairo_stroke(cr);
        cairo_arc(cr, cx, cy + 7, 7.5, -2.35, -0.79); cairo_stroke(cr);
        cairo_arc(cr, cx, cy + 7, 2.2, 0, 2 * M_PI); cairo_fill(cr);
        break;
    case 2: /* Repair Bolt */
        cairo_move_to(cr, cx + 2, cy - 10); cairo_line_to(cr, cx - 6, cy + 1);
        cairo_line_to(cr, cx, cy + 1);      cairo_line_to(cr, cx - 2, cy + 10);
        cairo_line_to(cr, cx + 6, cy - 1);  cairo_line_to(cr, cx, cy - 1);
        cairo_close_path(cr); cairo_fill(cr);
        break;
    case 3: /* Phone */
        round_rect(cr, cx - 7, cy - 11, 14, 22, 3.0); cairo_stroke(cr);
        cairo_move_to(cr, cx - 2.5, cy + 7.5); cairo_line_to(cr, cx + 2.5, cy + 7.5); cairo_stroke(cr);
        break;
    case 4: /* Display */
        round_rect(cr, cx - 11, cy - 8, 22, 15, 2.5); cairo_stroke(cr);
        cairo_move_to(cr, cx - 5, cy + 10); cairo_line_to(cr, cx + 5, cy + 10); cairo_stroke(cr);
        break;
    case 5: /* Volume */
        cairo_move_to(cr, cx - 9, cy - 4); cairo_line_to(cr, cx - 4, cy - 4);
        cairo_line_to(cr, cx + 2, cy - 9); cairo_line_to(cr, cx + 2, cy + 9);
        cairo_line_to(cr, cx - 4, cy + 4); cairo_line_to(cr, cx - 9, cy + 4);
        cairo_close_path(cr); cairo_stroke(cr);
        cairo_arc(cr, cx + 4, cy, 5.5, -0.75, 0.75); cairo_stroke(cr);
        break;
    case 6: /* SIM / Net Share */
        round_rect(cr, cx - 8, cy - 10, 16, 20, 3.0); cairo_stroke(cr);
        round_rect(cr, cx - 4, cy - 2, 8, 7, 1.5); cairo_stroke(cr);
        break;
    case 7: /* Layout / Restore */
        round_rect(cr, cx - 10, cy - 8, 20, 16, 3.0); cairo_stroke(cr);
        cairo_move_to(cr, cx - 2, cy - 8); cairo_line_to(cr, cx - 2, cy + 8); cairo_stroke(cr);
        break;
    case 8: /* Clock / Delay */
        cairo_arc(cr, cx, cy, 9.5, 0, 2 * M_PI); cairo_stroke(cr);
        cairo_move_to(cr, cx, cy - 5); cairo_line_to(cr, cx, cy); cairo_line_to(cr, cx + 4.5, cy + 2.5);
        cairo_stroke(cr);
        break;
    case 9: /* Audio channel */
        cairo_arc(cr, cx - 3, cy + 4, 3.5, 0, 2 * M_PI); cairo_stroke(cr);
        cairo_move_to(cr, cx + 0.5, cy + 4); cairo_line_to(cr, cx + 0.5, cy - 8);
        cairo_line_to(cr, cx + 8, cy - 6); cairo_stroke(cr);
        break;
    case 10: /* Theater / video */
        round_rect(cr, cx - 13, cy - 10, 26, 18, 3.0); cairo_stroke(cr);
        cairo_move_to(cr, cx - 3, cy - 5); cairo_line_to(cr, cx + 5, cy - 1);
        cairo_line_to(cr, cx - 3, cy + 3); cairo_close_path(cr); cairo_fill(cr);
        break;
    case 11: /* Custom horn */
        cairo_move_to(cr, cx - 11, cy - 3); cairo_line_to(cr, cx + 2, cy - 11);
        cairo_line_to(cr, cx + 2, cy + 11); cairo_line_to(cr, cx - 11, cy + 3);
        cairo_close_path(cr); cairo_stroke(cr);
        cairo_move_to(cr, cx - 8, cy + 3); cairo_line_to(cr, cx - 4, cy + 11); cairo_stroke(cr);
        cairo_arc(cr, cx + 6, cy, 7, -0.8, 0.8); cairo_stroke(cr);
        break;
    case 12: /* Seat adjustment */
        cairo_move_to(cr, cx - 7, cy + 8); cairo_line_to(cr, cx - 7, cy - 11);
        cairo_line_to(cr, cx + 2, cy - 11); cairo_line_to(cr, cx + 2, cy + 3);
        cairo_line_to(cr, cx + 11, cy + 3); cairo_line_to(cr, cx + 11, cy + 8);
        cairo_close_path(cr); cairo_stroke(cr);
        cairo_move_to(cr, cx - 3, cy - 6); cairo_line_to(cr, cx - 1, cy - 6); cairo_stroke(cr);
        cairo_move_to(cr, cx - 10, cy + 11); cairo_line_to(cr, cx + 10, cy + 11); cairo_stroke(cr);
        break;
    case 13: /* Shield / OTA block */
        cairo_move_to(cr, cx, cy - 12); cairo_line_to(cr, cx + 10, cy - 8);
        cairo_line_to(cr, cx + 10, cy + 2);
        cairo_curve_to(cr, cx + 10, cy + 8, cx + 4, cy + 12, cx, cy + 14);
        cairo_curve_to(cr, cx - 4, cy + 12, cx - 10, cy + 8, cx - 10, cy + 2);
        cairo_line_to(cr, cx - 10, cy - 8); cairo_close_path(cr); cairo_stroke(cr);
        cairo_move_to(cr, cx - 5, cy); cairo_line_to(cr, cx + 5, cy); cairo_stroke(cr);
        break;
    default:
        break;
    }
}

static void draw_row_divider(cairo_t *cr, int x, int y, int w, bool light) {
    cairo_set_source_rgba(cr, light ? 0.0 : 1.0, light ? 0.0 : 1.0, light ? 0.0 : 1.0, light ? 0.06 : 0.07);
    cairo_set_line_width(cr, 1.0);
    cairo_move_to(cr, x + 76, y);
    cairo_line_to(cr, x + w - 24, y);
    cairo_stroke(cr);
}

static void draw_tesla_btn(cairo_t *cr, cw_rect_t r, const char *label, bool primary, bool danger, bool light) {
    round_rect(cr, r.x, r.y, r.w, r.h, 8.0);
    if (danger) {
        cairo_set_source_rgb(cr, 0.78, 0.22, 0.24);
        cairo_fill(cr);
        draw_text_centered(cr, label, r.x + r.w * 0.5, r.y + r.h * 0.5 + 6.5, 17.5, true, 1.0, 1.0, 1.0, 1.0);
    } else if (primary) {
        cairo_set_source_rgb(cr, 0.243, 0.416, 0.882); /* Tesla Blue #3E6AE1 */
        cairo_fill(cr);
        draw_text_centered(cr, label, r.x + r.w * 0.5, r.y + r.h * 0.5 + 6.5, 17.5, true, 1.0, 1.0, 1.0, 1.0);
    } else {
        cairo_set_source_rgb(cr, light ? 0.91 : 0.165, light ? 0.915 : 0.173, light ? 0.93 : 0.196);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, light ? 0.0 : 1.0, light ? 0.0 : 1.0, light ? 0.0 : 1.0, light ? 0.10 : 0.12);
        cairo_set_line_width(cr, 1.0);
        cairo_stroke(cr);
        draw_text_centered(cr, label, r.x + r.w * 0.5, r.y + r.h * 0.5 + 6.5, 17.0, true,
                           light ? 0.12 : 0.92, light ? 0.12 : 0.93, light ? 0.14 : 0.95, 1.0);
    }
}

static void draw_tesla_switch(cairo_t *cr, cw_rect_t r, bool on, bool light) {
    double rad = r.h * 0.5;
    round_rect(cr, r.x, r.y, r.w, r.h, rad);
    if (on) {
        cairo_set_source_rgb(cr, 0.243, 0.416, 0.882); /* Tesla Blue #3E6AE1 */
    } else {
        cairo_set_source_rgb(cr, light ? 0.82 : 0.22, light ? 0.83 : 0.23, light ? 0.85 : 0.26);
    }
    cairo_fill(cr);
    double kr = rad - 3.5;
    double kx = on ? (r.x + r.w - rad) : (r.x + rad);
    double ky = r.y + rad;
    cairo_arc(cr, kx, ky, kr, 0, 2.0 * M_PI);
    cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
    cairo_fill(cr);
}

static void draw_tesla_row(cairo_t *cr, int x, int y, int w, int h,
                           int icon_id, const char *title, const char *sub,
                           bool light, double fg_r, double fg_g, double fg_b,
                           double mut_r, double mut_g, double mut_b, bool draw_div) {
    if (icon_id >= 0) {
        draw_set_icon(cr, icon_id, x + 30, y + h / 2, light);
    }
    int tx = (icon_id >= 0) ? (x + 66) : (x + 20);
    if (sub && sub[0]) {
        draw_text(cr, title, tx, y + 34, 20.5, true, fg_r, fg_g, fg_b, 1.0);
        draw_text(cr, sub,   tx, y + 60, 15.0, false, mut_r, mut_g, mut_b, 1.0);
    } else {
        draw_text(cr, title, tx, y + h / 2 + 7, 20.5, true, fg_r, fg_g, fg_b, 1.0);
    }
    if (draw_div) {
        cairo_set_source_rgba(cr, light ? 0.0 : 1.0, light ? 0.0 : 1.0, light ? 0.0 : 1.0, light ? 0.07 : 0.07);
        cairo_set_line_width(cr, 1.0);
        cairo_move_to(cr, x + 20, y + h);
        cairo_line_to(cr, x + w - 20, y + h);
        cairo_stroke(cr);
    }
}

static void paint_settings_window(view4_t *v) {
    if (!v->set_buf_surf || v->set_win_w < 16 || v->set_win_h < 16) return;
    int W = v->set_win_w, H = v->set_win_h;
    bool light = v->set_day_mode;
    cairo_t *cr = cairo_create(v->set_buf_surf);

    /* Clear all dynamic hit boxes so hidden tabs never catch stray taps */
    memset(&v->set_ble_toggle_rect, 0, sizeof(v->set_ble_toggle_rect));
    memset(&v->set_ap_toggle_rect, 0, sizeof(v->set_ap_toggle_rect));
    memset(&v->set_ap_psk_rect, 0, sizeof(v->set_ap_psk_rect));
    memset(&v->set_repair_rect, 0, sizeof(v->set_repair_rect));
    memset(&v->set_pair_new_rect, 0, sizeof(v->set_pair_new_rect));
    memset(&v->set_unpair_rect, 0, sizeof(v->set_unpair_rect));
    memset(&v->set_canvas_full_rect, 0, sizeof(v->set_canvas_full_rect));
    memset(&v->set_canvas_split_rect, 0, sizeof(v->set_canvas_split_rect));
    memset(&v->set_canvas_auto_rect, 0, sizeof(v->set_canvas_auto_rect));
    memset(&v->set_vol_minus, 0, sizeof(v->set_vol_minus));
    memset(&v->set_vol_plus, 0, sizeof(v->set_vol_plus));
    memset(&v->set_share_net_rect, 0, sizeof(v->set_share_net_rect));
    memset(&v->set_auto_open_rect, 0, sizeof(v->set_auto_open_rect));
    memset(&v->set_remem_rect, 0, sizeof(v->set_remem_rect));
    memset(&v->set_auto_rect, 0, sizeof(v->set_auto_rect));
    memset(&v->set_delay_minus, 0, sizeof(v->set_delay_minus));
    memset(&v->set_delay_plus, 0, sizeof(v->set_delay_plus));
    memset(&v->set_audio_rect, 0, sizeof(v->set_audio_rect));
    memset(&v->set_theater_rect, 0, sizeof(v->set_theater_rect));
    memset(&v->set_horn_rect, 0, sizeof(v->set_horn_rect));
    memset(&v->set_seat_rect, 0, sizeof(v->set_seat_rect));
    memset(&v->set_ota_rect, 0, sizeof(v->set_ota_rect));
    memset(&v->set_undo_all_rect, 0, sizeof(v->set_undo_all_rect));
    memset(&v->set_fullscreen_rect, 0, sizeof(v->set_fullscreen_rect));
    memset(&v->set_sentry_rect, 0, sizeof(v->set_sentry_rect));
    memset(&v->set_soft_reboot_rect, 0, sizeof(v->set_soft_reboot_rect));
    memset(v->set_bmem_rect, 0, sizeof(v->set_bmem_rect));
    memset(&v->set_browser_boost_rect, 0, sizeof(v->set_browser_boost_rect));
    memset(&v->set_browser_cache_rect, 0, sizeof(v->set_browser_cache_rect));
    memset(&v->set_browser_adblock_rect, 0, sizeof(v->set_browser_adblock_rect));
    memset(&v->set_reprobe_rect, 0, sizeof(v->set_reprobe_rect));
    memset(&v->set_optimize_rect, 0, sizeof(v->set_optimize_rect));
    memset(&v->set_qtcar_anti_reboot_rect, 0, sizeof(v->set_qtcar_anti_reboot_rect));
    memset(&v->set_quick_reboot_rect, 0, sizeof(v->set_quick_reboot_rect));
    memset(&v->set_service_mode_rect, 0, sizeof(v->set_service_mode_rect));
    memset(&v->set_ota_can_update_rect, 0, sizeof(v->set_ota_can_update_rect));
    memset(&v->set_ota_sched_bar_rect, 0, sizeof(v->set_ota_sched_bar_rect));
    memset(&v->set_ota_status_icon_rect, 0, sizeof(v->set_ota_status_icon_rect));
    memset(&v->set_ota_gear_mgr_rect, 0, sizeof(v->set_ota_gear_mgr_rect));

    poll_sys_stats(v, false);

    /* Strict Tesla Native V12 Controls Palette */
    double side_r = light ? 0.945 : 0.071; /* #121316 */
    double side_g = light ? 0.949 : 0.075;
    double side_b = light ? 0.961 : 0.086;
    double main_r = light ? 0.988 : 0.094; /* #181A1E */
    double main_g = light ? 0.988 : 0.102;
    double main_b = light ? 0.992 : 0.118;
    double card_r = light ? 0.965 : 0.129; /* #21242A */
    double card_g = light ? 0.969 : 0.141;
    double card_b = light ? 0.976 : 0.165;
    double fg_r   = light ? 0.090 : 0.955;
    double fg_g   = light ? 0.094 : 0.960;
    double fg_b   = light ? 0.110 : 0.975;
    double mut_r  = light ? 0.430 : 0.580;
    double mut_g  = light ? 0.445 : 0.600;
    double mut_b  = light ? 0.480 : 0.640;

    int side_w = (W >= 1000) ? 268 : 220;

    /* Background fill: left sidebar + right content area */
    cairo_set_source_rgb(cr, side_r, side_g, side_b);
    cairo_rectangle(cr, 0, 0, side_w, H);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, main_r, main_g, main_b);
    cairo_rectangle(cr, side_w, 0, W - side_w, H);
    cairo_fill(cr);

    /* Subtle vertical divider between sidebar and content */
    cairo_set_source_rgba(cr, light ? 0.0 : 1.0, light ? 0.0 : 1.0, light ? 0.0 : 1.0, light ? 0.08 : 0.07);
    cairo_set_line_width(cr, 1.0);
    cairo_move_to(cr, side_w + 0.5, 0);
    cairo_line_to(cr, side_w + 0.5, H);
    cairo_stroke(cr);

    /* Left Sidebar Navigation Tabs (6 Tesla-native tabs) */
    draw_text(cr, "TSU", 24, 50, 26.0, true, fg_r, fg_g, fg_b, 1.0);
    draw_text(cr, "MCU2 · 2026.2.11", 24, 74, 14.5, false, mut_r, mut_g, mut_b, 1.0);

    static const char *tab_names[6] = {
        "状态",
        "Carwith",
        "全屏与哨兵",
        "OTA 屏蔽",
        "车机增强",
        "系统与维护"
    };
    static const int tab_icons[6] = { 1, 4, 10, 13, 2, 7 };
    int tab_y = 100;
    for (int t = 0; t < 6; t++) {
        cw_rect_t tr = { 14, tab_y + t * 64, side_w - 28, 54 };
        v->set_tab_rect[t] = tr;
        bool active = (v->set_tab == t);
        if (active) {
            round_rect(cr, tr.x, tr.y, tr.w, tr.h, 11.0);
            cairo_set_source_rgb(cr, light ? 0.87 : 0.165, light ? 0.885 : 0.180, light ? 0.92 : 0.215);
            cairo_fill(cr);
            /* Tesla Blue left accent bar */
            round_rect(cr, tr.x + 2, tr.y + 12, 4, tr.h - 24, 2.0);
            cairo_set_source_rgb(cr, 0.243, 0.416, 0.882);
            cairo_fill(cr);
        }
        draw_set_icon(cr, tab_icons[t], tr.x + 28, tr.y + tr.h / 2, light);
        draw_text(cr, tab_names[t], tr.x + 58, tr.y + 34, 19.0, active,
                  active ? fg_r : mut_r, active ? fg_g : mut_g, active ? fg_b : mut_b, 1.0);
    }

    bool streaming = (v->link_state == CW_LINK_STREAMING && v->has_frame);
    /* Bottom status pill in sidebar */
    cw_rect_t side_st = { 16, H - 62, side_w - 32, 42 };
    draw_mono_chip(cr, side_st, streaming ? "CarWith 已连接" : "等待手机连接", false, light, streaming);

    /* Right Content Header (fixed 86px) */
    int hdr_h = 86;
    int px0 = side_w + 30;
    int pw  = W - side_w - 60;
    if (pw > 960) pw = 960;

    draw_text(cr, tab_names[clamp_int(v->set_tab, 0, 5)], px0, 54, 29.0, true, fg_r, fg_g, fg_b, 1.0);
    v->set_hdr_refresh_rect = (cw_rect_t){ px0 + pw - 138, 22, 138, 42 };
    draw_tesla_btn(cr, v->set_hdr_refresh_rect, "刷新状态", false, false, light);

    cairo_set_source_rgba(cr, light ? 0.0 : 1.0, light ? 0.0 : 1.0, light ? 0.0 : 1.0, light ? 0.07 : 0.07);
    cairo_set_line_width(cr, 1.0);
    cairo_move_to(cr, px0, hdr_h - 0.5);
    cairo_line_to(cr, px0 + pw, hdr_h - 0.5);
    cairo_stroke(cr);

    /* Scrollable Right Pane Body */
    int content_h = 680;
    if (v->set_tab == 0) content_h = 990;
    else if (v->set_tab == 1) content_h = 650;
    else if (v->set_tab == 2) content_h = 460;
    else if (v->set_tab == 3) content_h = 540;
    else if (v->set_tab == 4) content_h = 480;
    else content_h = 800;
    v->set_scroll_max = (content_h > (H - hdr_h - 24)) ? (content_h - (H - hdr_h - 24)) : 0;
    v->set_scroll_y = clamp_int(v->set_scroll_y, 0, v->set_scroll_max);

    cairo_save(cr);
    cairo_rectangle(cr, side_w, hdr_h, W - side_w, H - hdr_h);
    cairo_clip(cr);

    int y = hdr_h + 18 - v->set_scroll_y;
    int row_h = 84;

    if (v->set_tab == 0) {
        /* ===== Tab 0: 状态 (纵向硬件监控 + 无线与热点) ===== */
        int sth = 386;
        round_rect(cr, px0, y, pw, sth, 14.0);
        cairo_set_source_rgb(cr, card_r, card_g, card_b);
        cairo_fill(cr);

        draw_text(cr, "车机状态", px0 + 22, y + 32, 17.5, true, mut_r, mut_g, mut_b, 1.0);
        draw_text(cr, "实时监测 · 2 秒刷新", px0 + pw - 178, y + 32, 14.5, false, mut_r, mut_g, mut_b, 1.0);

        /* 3 stacked vertical full-width hardware metric rows: CPU / 内存 / 磁盘 */
        const char *m_lbl[3] = { "CPU", "内存", "磁盘 (/home)" };
        int m_pct[3] = { v->cpu_pct, v->mem_pct, v->disk_pct };
        int m_tmp[3] = { v->cpu_temp_c, v->mem_temp_c, v->disk_temp_c };
        char m_sub[3][48];
        snprintf(m_sub[0], sizeof(m_sub[0]), "%d 核 · Intel Atom", v->cpu_cores > 0 ? v->cpu_cores : 4);
        snprintf(m_sub[1], sizeof(m_sub[1]), "%.1f / %.1f GB", v->mem_used_gb, v->mem_total_gb);
        snprintf(m_sub[2], sizeof(m_sub[2]), "%.1f / %.1f GB", v->disk_used_gb, v->disk_total_gb);

        int tile_x = px0 + 20;
        int tile_w = pw - 40;
        int tile_h = 78;
        int tile_gap = 12;
        for (int m = 0; m < 3; m++) {
            int ty = y + 46 + m * (tile_h + tile_gap);
            round_rect(cr, tile_x, ty, tile_w, tile_h, 11.0);
            cairo_set_source_rgb(cr, light ? 1.0 : 0.165, light ? 1.0 : 0.178, light ? 1.0 : 0.210);
            cairo_fill(cr);

            draw_text(cr, m_lbl[m], tile_x + 18, ty + 35, 19.5, true, fg_r, fg_g, fg_b, 1.0);
            draw_text(cr, m_sub[m], tile_x + 178, ty + 35, 16.0, false, mut_r, mut_g, mut_b, 1.0);
            if (m_tmp[m] > 0) {
                char tbuf[16];
                snprintf(tbuf, sizeof(tbuf), "%d°C", m_tmp[m]);
                draw_text(cr, tbuf, tile_x + tile_w - 172, ty + 35, 17.0, true,
                          m_tmp[m] >= 75 ? 0.92 : 0.24, m_tmp[m] >= 75 ? 0.35 : 0.72, m_tmp[m] >= 75 ? 0.30 : 0.52, 1.0);
            }
            char pbuf[16];
            snprintf(pbuf, sizeof(pbuf), "%d%%", clamp_int(m_pct[m], 0, 100));
            draw_text(cr, pbuf, tile_x + tile_w - 86, ty + 37, 25.0, true, fg_r, fg_g, fg_b, 1.0);

            /* Full-width sleek progress bar */
            int bx = tile_x + 18, bw_bar = tile_w - 36, by = ty + 54;
            round_rect(cr, bx, by, bw_bar, 8, 4.0);
            cairo_set_source_rgba(cr, light ? 0.0 : 1.0, light ? 0.0 : 1.0, light ? 0.0 : 1.0, 0.10);
            cairo_fill(cr);
            int fill_w = (bw_bar * clamp_int(m_pct[m], 2, 100)) / 100;
            round_rect(cr, bx, by, fill_w, 8, 4.0);
            if (m_pct[m] >= 85) cairo_set_source_rgb(cr, 0.90, 0.30, 0.26);
            else if (m_pct[m] >= 65) cairo_set_source_rgb(cr, 0.92, 0.65, 0.20);
            else cairo_set_source_rgb(cr, 0.243, 0.416, 0.882);
            cairo_fill(cr);
        }

        /* Optimization action strip inside the status card */
        cairo_set_source_rgba(cr, light ? 0.0 : 1.0, light ? 0.0 : 1.0, light ? 0.0 : 1.0, 0.07);
        cairo_set_line_width(cr, 1.0);
        cairo_move_to(cr, px0 + 20, y + 318);
        cairo_line_to(cr, px0 + pw - 20, y + 318);
        cairo_stroke(cr);
        draw_text(cr, "优化加速 · 清理过长日志与系统页缓存，安全释放内存", px0 + 22, y + 357, 16.0, false, mut_r, mut_g, mut_b, 1.0);
        bool opt_busy = (v->optimize_until_ms != 0u && mono_ms() < v->optimize_until_ms);
        v->set_optimize_rect = (cw_rect_t){ px0 + pw - 154, y + 331, 134, 42 };
        draw_tesla_btn(cr, v->set_optimize_rect, opt_busy ? "已优化 ✓" : "立即优化", !opt_busy, false, light);

        y += sth + 18;

        int ch = row_h * 4;
        round_rect(cr, px0, y, pw, ch, 14.0);
        cairo_set_source_rgb(cr, card_r, card_g, card_b);
        cairo_fill(cr);

        int ry = y;
        draw_tesla_row(cr, px0, ry, pw, row_h, 0, "CarWith 蓝牙广播 (BSA · 0xFCFB)",
                       "开启后手机靠近自动无线连接 CarWith（不影响特斯拉手机蓝牙钥匙）", light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, true);
        v->set_ble_toggle_rect = (cw_rect_t){ px0 + pw - 88, ry + 23, 68, 38 };
        draw_tesla_switch(cr, v->set_ble_toggle_rect, v->ble_enabled, light);

        ry += row_h;
        draw_tesla_row(cr, px0, ry, pw, row_h, 1, "5GHz 车机热点 (TeslaCW-5G)",
                       "5GHz UDP 低延迟投屏通道 · 重开 Wi-Fi 自动自愈 (192.168.77.1)", light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, true);
        v->set_ap_toggle_rect = (cw_rect_t){ px0 + pw - 88, ry + 23, 68, 38 };
        draw_tesla_switch(cr, v->set_ap_toggle_rect, v->ap_enabled, light);

        ry += row_h;
        draw_tesla_row(cr, px0, ry, pw, row_h, 6, "热点共享车载 4G 流量",
                       "连入热点的设备可共享车机 4G 网络，严格隔离车辆内网", light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, true);
        v->set_share_net_rect = (cw_rect_t){ px0 + pw - 88, ry + 23, 68, 38 };
        draw_tesla_switch(cr, v->set_share_net_rect, v->ap_share_net, light);

        ry += row_h;
        char psk_title[96];
        snprintf(psk_title, sizeof(psk_title), "热点密码 · %s", v->ap_psk[0] ? v->ap_psk : "246813579");
        draw_tesla_row(cr, px0, ry, pw, row_h, 6, psk_title,
                       "修改后立即生效 · 至少 8 位数字", light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, false);
        v->set_ap_psk_rect = (cw_rect_t){ px0 + pw - 146, ry + 21, 126, 42 };
        draw_tesla_btn(cr, v->set_ap_psk_rect, "修改密码", false, false, light);

        y += ch + 18;

        /* Device & Quick Actions Card */
        int c2h = 166;
        round_rect(cr, px0, y, pw, c2h, 14.0);
        cairo_set_source_rgb(cr, card_r, card_g, card_b);
        cairo_fill(cr);
        const char *dev_name = (v->peer_name[0] && strncmp(v->peer_name, "USB_COOLDOWN:", 13) != 0)
                               ? v->peer_name : "Xiaomi Phone";
        char dev_sub[128];
        if (streaming) snprintf(dev_sub, sizeof(dev_sub), "已连接 · %dx%d @ %dfps · VAAPI 硬解 + UDP 低延迟",
                                v->dec_w, v->dec_h, v->link_fps > 0 ? v->link_fps : 30);
        else snprintf(dev_sub, sizeof(dev_sub), "支持 5GHz 无线自动回连与有线 USB 协同（首次 PIN 123456）");
        draw_tesla_row(cr, px0, y, pw, row_h, 3, dev_name, dev_sub, light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, true);

        bool repairing = (v->reprobe_until_ms != 0u && mono_ms() < v->reprobe_until_ms);
        int bw = (pw - 64) / 3;
        v->set_repair_rect   = (cw_rect_t){ px0 + 20,                 y + 100, bw, 46 };
        v->set_pair_new_rect = (cw_rect_t){ px0 + 20 + bw + 12,       y + 100, bw, 46 };
        v->set_unpair_rect   = (cw_rect_t){ px0 + 20 + (bw + 12) * 2, y + 100, bw, 46 };
        draw_tesla_btn(cr, v->set_repair_rect,   repairing ? "修复中..." : "一键修复连接", true, false, light);
        draw_tesla_btn(cr, v->set_pair_new_rect, "配对新手机", false, false, light);
        draw_tesla_btn(cr, v->set_unpair_rect,   "取消配对",   false, false, light);
    } else if (v->set_tab == 1) {
        /* ===== Tab 1: 画面与音频 ===== */
        int ch = row_h * 7;
        round_rect(cr, px0, y, pw, ch, 14.0);
        cairo_set_source_rgb(cr, card_r, card_g, card_b);
        cairo_fill(cr);

        int ry = y;
        draw_tesla_row(cr, px0, ry, pw, row_h, 4, "画面显示模式",
                       "原生比例铺满无拉伸 · 自适应自动重连", light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, true);
        v->set_canvas_full_rect  = (cw_rect_t){ px0 + pw - 358, ry + 21, 108, 42 };
        v->set_canvas_split_rect = (cw_rect_t){ px0 + pw - 242, ry + 21, 108, 42 };
        v->set_canvas_auto_rect  = (cw_rect_t){ px0 + pw - 126, ry + 21, 108, 42 };
        draw_tesla_btn(cr, v->set_canvas_full_rect,  "全屏优先",   v->wide_canvas == 1, false, light);
        draw_tesla_btn(cr, v->set_canvas_split_rect, "分屏优先",   v->wide_canvas == 0, false, light);
        draw_tesla_btn(cr, v->set_canvas_auto_rect,  "自适应铺满", v->wide_canvas == 2, false, light);

        ry += row_h;
        draw_tesla_row(cr, px0, ry, pw, row_h, 5, "导航 / 媒体音量",
                       "实时调节 CarWith 音频输出增益", light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, true);
        v->set_vol_minus = (cw_rect_t){ px0 + pw - 196, ry + 21, 42, 42 };
        v->set_vol_plus  = (cw_rect_t){ px0 + pw - 62,  ry + 21, 42, 42 };
        draw_circle_step(cr, v->set_vol_minus, "-", light);
        char vol_lbl[24];
        snprintf(vol_lbl, sizeof(vol_lbl), "%d%%", clamp_int(v->nav_volume, 10, 100));
        draw_text_centered(cr, vol_lbl, px0 + pw - 108, ry + 49, 20.0, true, fg_r, fg_g, fg_b, 1.0);
        draw_circle_step(cr, v->set_vol_plus, "+", light);

        ry += row_h;
        draw_tesla_row(cr, px0, ry, pw, row_h, 9, "音频输出通道",
                       "默认 app_out_chromium · 重连生效", light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, true);
        v->set_audio_rect = (cw_rect_t){ px0 + pw - 210, ry + 21, 190, 42 };
        draw_tesla_btn(cr, v->set_audio_rect, v->audio_use_media ? "app_out_media" : "app_out_chromium", false, false, light);

        ry += row_h;
        draw_tesla_row(cr, px0, ry, pw, row_h, 3, "连接成功自动打开 CarWith",
                       "上车连上后自动弹出窗口（倒车等安全状态除外）", light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, true);
        v->set_auto_open_rect = (cw_rect_t){ px0 + pw - 88, ry + 23, 68, 38 };
        draw_tesla_switch(cr, v->set_auto_open_rect, v->auto_open_on_connect, light);

        ry += row_h;
        draw_tesla_row(cr, px0, ry, pw, row_h, 7, "记住上次分屏 / 全屏布局",
                       NULL, light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, true);
        v->set_remem_rect = (cw_rect_t){ px0 + pw - 88, ry + 23, 68, 38 };
        draw_tesla_switch(cr, v->set_remem_rect, v->remember_layout, light);

        ry += row_h;
        draw_tesla_row(cr, px0, ry, pw, row_h, 7, "退出 R 挡自动恢复窗口",
                       NULL, light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, true);
        v->set_auto_rect = (cw_rect_t){ px0 + pw - 88, ry + 23, 68, 38 };
        draw_tesla_switch(cr, v->set_auto_rect, v->auto_restore, light);

        ry += row_h;
        draw_tesla_row(cr, px0, ry, pw, row_h, 8, "倒车恢复延时",
                       "推荐 0 秒（立即恢复）", light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, false);
        v->set_delay_minus = (cw_rect_t){ px0 + pw - 196, ry + 21, 42, 42 };
        v->set_delay_plus  = (cw_rect_t){ px0 + pw - 62,  ry + 21, 42, 42 };
        draw_circle_step(cr, v->set_delay_minus, "-", light);
        char dlab[32];
        if (v->restore_delay_s == 0) snprintf(dlab, sizeof(dlab), "立即");
        else snprintf(dlab, sizeof(dlab), "%d 秒", v->restore_delay_s);
        draw_text_centered(cr, dlab, px0 + pw - 108, ry + 49, 20.0, true, fg_r, fg_g, fg_b, 1.0);
        draw_circle_step(cr, v->set_delay_plus, "+", light);
    } else if (v->set_tab == 2) {
        /* ===== Tab 2: 全屏与哨兵 ===== */
        int c1h = 166;
        round_rect(cr, px0, y, pw, c1h, 14.0);
        cairo_set_source_rgb(cr, card_r, card_g, card_b);
        cairo_fill(cr);
        draw_tesla_row(cr, px0, y, pw, row_h, 4, "Atom 车机原生全屏 UI（免重启）",
                       "解锁左侧车模栏全屏拖动展开 · 不改动原厂 3D 车模",
                       light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, true);
        v->set_fullscreen_rect = (cw_rect_t){ px0 + pw - 88, y + 23, 68, 38 };
        draw_tesla_switch(cr, v->set_fullscreen_rect, v->atom_fullscreen, light);
        draw_text(cr, "提示：开启后左侧可视化栏边缘出现拖动条，向右拖动即可展开全屏界面；关闭即刻还原。",
                  px0 + 22, y + 126, 15.5, false, mut_r, mut_g, mut_b, 1.0);

        y += c1h + 20;

        int c2h = 200;
        round_rect(cr, px0, y, pw, c2h, 14.0);
        cairo_set_source_rgb(cr, card_r, card_g, card_b);
        cairo_fill(cr);
        draw_tesla_row(cr, px0, y, pw, row_h, 10, "哨兵模式远程查看摄像头（CN 解锁）",
                       "仅 P 挡切换 · 内存挂载 QtCarServer 与 hermes-livestream",
                       light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, true);
        v->set_sentry_rect = (cw_rect_t){ px0 + pw - 88, y + 23, 68, 38 };
        draw_tesla_switch(cr, v->set_sentry_rect, v->sentry_live_cam, light);
        draw_text(cr, "1. 车机侧：启用远程摄像头与录像回放（需同时打开车机 控制 → 安全 → 哨兵模式）。",
                  px0 + 22, y + 122, 15.5, false, mut_r, mut_g, mut_b, 1.0);
        draw_text(cr, "2. 手机侧：在已装 LSPosed 的安卓手机启用配套模块并强停重开 Tesla App。",
                  px0 + 22, y + 156, 15.5, false, mut_r, mut_g, mut_b, 1.0);
    } else if (v->set_tab == 3) {
        /* ===== Tab 3: OTA 屏蔽与弹窗 (Atom 2026.2.11 纯内存实时补丁) ===== */
        int ota_on = (v->block_ota ? 1 : 0) + (v->ota_patch_can_update ? 1 : 0) +
                     (v->ota_patch_sched_bar ? 1 : 0) + (v->ota_patch_status_icon ? 1 : 0) +
                     (v->ota_patch_gear_mgr ? 1 : 0);
        char obadge[64];
        snprintf(obadge, sizeof(obadge), "纯内存实时生效 · 零写盘免重启 · 已开启 %d/5", ota_on);
        draw_text(cr, obadge, px0 + 4, y + 20, 15.5, false, mut_r, mut_g, mut_b, 1.0);
        y += 34;

        int ota_rh = 90;
        int ch = ota_rh * 5;
        round_rect(cr, px0, y, pw, ch, 14.0);
        cairo_set_source_rgb(cr, card_r, card_g, card_b);
        cairo_fill(cr);

        int ry = y;
        draw_tesla_row(cr, px0, ry, pw, ota_rh, 13, "屏蔽 OTA 域名与弹窗 (va.tesla.cn)",
                       "抑制原厂更新弹窗并通过私有 /etc/hosts 挂载阻断更新域名", light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, true);
        v->set_ota_rect = (cw_rect_t){ px0 + pw - 88, ry + 26, 68, 38 };
        draw_tesla_switch(cr, v->set_ota_rect, v->block_ota, light);

        ry += ota_rh;
        draw_tesla_row(cr, px0, ry, pw, ota_rh, 13, "关闭 OTA 更新检查",
                       "SoftwareInstallPopup::canUpdate() · 41545553 → 31c0c390", light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, true);
        v->set_ota_can_update_rect = (cw_rect_t){ px0 + pw - 88, ry + 26, 68, 38 };
        draw_tesla_switch(cr, v->set_ota_can_update_rect, v->ota_patch_can_update, light);

        ry += ota_rh;
        draw_tesla_row(cr, px0, ry, pw, ota_rh, 13, "屏蔽状态栏更新项",
                       "ScheduleStatusBarItem::updateAvailableChanged() · 31f69090", light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, true);
        v->set_ota_sched_bar_rect = (cw_rect_t){ px0 + pw - 88, ry + 26, 68, 38 };
        draw_tesla_switch(cr, v->set_ota_sched_bar_rect, v->ota_patch_sched_bar, light);

        ry += ota_rh;
        draw_tesla_row(cr, px0, ry, pw, ota_rh, 13, "屏蔽更新弹窗图标",
                       "SoftwareUpdateStatusItem::updateIcon() · 400f9fc6 → 31f69090", light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, true);
        v->set_ota_status_icon_rect = (cw_rect_t){ px0 + pw - 88, ry + 26, 68, 38 };
        draw_tesla_switch(cr, v->set_ota_status_icon_rect, v->ota_patch_status_icon, light);

        ry += ota_rh;
        draw_tesla_row(cr, px0, ry, pw, ota_rh, 13, "屏蔽软件更新管理",
                       "SoftwareUpdateManager::gearChanged() · 屏蔽挂 P 挡自动弹窗", light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, false);
        v->set_ota_gear_mgr_rect = (cw_rect_t){ px0 + pw - 88, ry + 26, 68, 38 };
        draw_tesla_switch(cr, v->set_ota_gear_mgr_rect, v->ota_patch_gear_mgr, light);
    } else if (v->set_tab == 4) {
        /* ===== Tab 4: 车机增强 ===== */
        int ch = row_h * 5;
        round_rect(cr, px0, y, pw, ch, 14.0);
        cairo_set_source_rgb(cr, card_r, card_g, card_b);
        cairo_fill(cr);

        int ry = y;
        draw_tesla_row(cr, px0, ry, pw, row_h, 10, "行驶中观看剧场",
                       "允许副驾行车时使用剧院/浏览器视频 · 请勿让驾驶员观看", light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, true);
        v->set_theater_rect = (cw_rect_t){ px0 + pw - 88, ry + 23, 68, 38 };
        draw_tesla_switch(cr, v->set_theater_rect, v->theater_drive, light);

        ry += row_h;
        draw_tesla_row(cr, px0, ry, pw, row_h, 11, "行驶中个性喇叭",
                       "保持 Boombox 音效可用 · 不影响原厂喇叭", light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, true);
        v->set_horn_rect = (cw_rect_t){ px0 + pw - 88, ry + 23, 68, 38 };
        draw_tesla_switch(cr, v->set_horn_rect, v->horn_drive, light);

        ry += row_h;
        draw_tesla_row(cr, px0, ry, pw, row_h, 12, "座椅调节功能",
                       "开放屏幕座椅调节入口（建议同时开启下方防重启补丁）", light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, true);
        v->set_seat_rect = (cw_rect_t){ px0 + pw - 88, ry + 23, 68, 38 };
        draw_tesla_switch(cr, v->set_seat_rect, v->seat_adjust, light);

        ry += row_h;
        draw_tesla_row(cr, px0, ry, pw, row_h, 2, "QtCar 防重启补丁",
                       "拦截模块上电或配置变更触发的 QtCar 重启", light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, true);
        v->set_qtcar_anti_reboot_rect = (cw_rect_t){ px0 + pw - 88, ry + 23, 68, 38 };
        draw_tesla_switch(cr, v->set_qtcar_anti_reboot_rect, v->qtcar_anti_reboot, light);

        ry += row_h;
        draw_tesla_row(cr, px0, ry, pw, row_h, 2, "一键撤销全部车机增强",
                       "关闭全部增强、OTA 补丁、浏览器优化与哨兵并还原原厂", light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, false);
        v->set_undo_all_rect = (cw_rect_t){ px0 + pw - 154, ry + 21, 134, 42 };
        draw_tesla_btn(cr, v->set_undo_all_rect, "一键撤销", true, false, light);
    } else {
        /* ===== Tab 5: 系统与维护 (顶部：浏览器优化；中部：运行状态；底部：维护模式与软重启) ===== */
        bool in_p = (v->gear != CW_GEAR_R && v->gear != CW_GEAR_D && v->gear != CW_GEAR_N);
        bool confirm_armed = (v->soft_reboot_confirm_until_ms != 0u && mono_ms() < v->soft_reboot_confirm_until_ms);
        bool svc_sent = (v->service_mode_until_ms != 0u && mono_ms() < v->service_mode_until_ms);

        draw_text(cr, "Atom 浏览器深度优化（参考 2026.44 方案 · 零写盘可随时还原）", px0 + 4, y + 20, 15.5, false, mut_r, mut_g, mut_b, 1.0);
        y += 34;

        /* Card 1 (TOP): Browser Optimizations */
        int c1h = row_h * 4;
        round_rect(cr, px0, y, pw, c1h, 14.0);
        cairo_set_source_rgb(cr, card_r, card_g, card_b);
        cairo_fill(cr);

        int ry = y;
        draw_tesla_row(cr, px0, ry, pw, row_h, 4, "浏览器内存上限",
                       "调节 Chromium 内存配额（1.5G 为原厂，推荐 2G）",
                       light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, true);
        v->set_bmem_rect[0] = (cw_rect_t){ px0 + pw - 314, ry + 21, 90, 42 };
        v->set_bmem_rect[1] = (cw_rect_t){ px0 + pw - 214, ry + 21, 94, 42 };
        v->set_bmem_rect[2] = (cw_rect_t){ px0 + pw - 110, ry + 21, 90, 42 };
        draw_tesla_btn(cr, v->set_bmem_rect[0], "1G",   v->browser_mem_tier == 0, false, light);
        draw_tesla_btn(cr, v->set_bmem_rect[1], "1.5G", v->browser_mem_tier == 1, false, light);
        draw_tesla_btn(cr, v->set_bmem_rect[2], "2G",   v->browser_mem_tier == 2, false, light);

        ry += row_h;
        draw_tesla_row(cr, px0, ry, pw, row_h, 7, "1.22× 缩放与会话恢复",
                       "优化网页视口比例，最小化与重启浏览器自动保留标签页",
                       light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, true);
        v->set_browser_boost_rect = (cw_rect_t){ px0 + pw - 88, ry + 23, 68, 38 };
        draw_tesla_switch(cr, v->set_browser_boost_rect, v->browser_boost, light);

        ry += row_h;
        draw_tesla_row(cr, px0, ry, pw, row_h, 6, "浏览器缓存扩容 (512MB)",
                       "磁盘缓存扩至 512MB + 媒体缓存 256MB，加快页面重载",
                       light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, true);
        v->set_browser_cache_rect = (cw_rect_t){ px0 + pw - 88, ry + 23, 68, 38 };
        draw_tesla_switch(cr, v->set_browser_cache_rect, v->browser_cache_boost, light);

        ry += row_h;
        draw_tesla_row(cr, px0, ry, pw, row_h, 13, "浏览器广告与追踪拦截",
                       "启用 Chromium 原生策略拦截常见网页广告与追踪脚本",
                       light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, false);
        v->set_browser_adblock_rect = (cw_rect_t){ px0 + pw - 88, ry + 23, 68, 38 };
        draw_tesla_switch(cr, v->set_browser_adblock_rect, v->browser_adblock, light);

        y += c1h + 18;

        /* Card 2 (MIDDLE): Environment & Safety Status */
        int c2h = 156;
        round_rect(cr, px0, y, pw, c2h, 14.0);
        cairo_set_source_rgb(cr, card_r, card_g, card_b);
        cairo_fill(cr);
        draw_text(cr, "运行环境与安全状态", px0 + 22, y + 38, 20.0, true, fg_r, fg_g, fg_b, 1.0);
        draw_text(cr, "适配平台：2021 Model 3 · Intel Atom (MCU2) · 固件 2026.2.11", px0 + 22, y + 72, 15.5, false, mut_r, mut_g, mut_b, 1.0);
        draw_text(cr, "部署模式：零只读根分区写入 · 全部补丁纯内存/tmp 挂载 · 随时一键还原原厂", px0 + 22, y + 102, 15.5, false, mut_r, mut_g, mut_b, 1.0);
        char stat_ln[128];
        snprintf(stat_ln, sizeof(stat_ln), "硬件状态：CPU %d%% (%d°C) · 内存 %d%% (%.1f/%.1fG) · 磁盘 %d%%",
                 v->cpu_pct, v->cpu_temp_c > 0 ? v->cpu_temp_c : 0,
                 v->mem_pct, v->mem_used_gb, v->mem_total_gb, v->disk_pct);
        draw_text(cr, stat_ln, px0 + 22, y + 132, 15.5, false, mut_r, mut_g, mut_b, 1.0);

        y += c2h + 18;

        /* Card 3 (BOTTOM): Service Mode & Soft Reboot */
        int c3h = row_h * 2;
        round_rect(cr, px0, y, pw, c3h, 14.0);
        cairo_set_source_rgb(cr, card_r, card_g, card_b);
        cairo_fill(cr);

        draw_tesla_row(cr, px0, y, pw, row_h, 7, "维护模式 (Service Mode)",
                       in_p ? "一键进入原厂维护诊断界面（底部可随时退出维护模式）"
                            : "安全联锁：请先挂入 P 挡并停稳车辆后再进入维护模式",
                       light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, true);
        v->set_service_mode_rect = (cw_rect_t){ px0 + pw - 150, y + 21, 130, 42 };
        draw_tesla_btn(cr, v->set_service_mode_rect, !in_p ? "仅 P 挡" : (svc_sent ? "已触发 ✓" : "进入 >"), in_p && !svc_sent, false, light);

        draw_tesla_row(cr, px0, y + row_h, pw, row_h, 2, "软重启中控界面 (QtCar)",
                       in_p ? "仅重启中控 UI（约 10 秒），不影响热点与后台，自动恢复图标"
                            : "安全联锁：请先挂入 P 挡并停稳车辆后再执行软重启",
                       light, fg_r, fg_g, fg_b, mut_r, mut_g, mut_b, false);
        v->set_soft_reboot_rect = (cw_rect_t){ px0 + pw - 210, y + row_h + 21, 190, 42 };
        draw_tesla_btn(cr, v->set_soft_reboot_rect,
                       !in_p ? "仅 P 挡可用" : (confirm_armed ? "再次点击确认重启" : "软重启中控界面"),
                       in_p && !confirm_armed, in_p && confirm_armed, light);
    }

    cairo_restore(cr);

    /* Subtle scroll indicator bar when scrollable */
    if (v->set_scroll_max > 0) {
        double track_h = (double)(H - hdr_h - 40);
        double thumb_h = fmax(48.0, track_h * ((double)(H - hdr_h) / (double)content_h));
        double thumb_y = (double)(hdr_h + 20) + (track_h - thumb_h) * ((double)v->set_scroll_y / (double)v->set_scroll_max);
        round_rect(cr, W - 12, thumb_y, 4.0, thumb_h, 2.0);
        cairo_set_source_rgba(cr, fg_r, fg_g, fg_b, 0.22);
        cairo_fill(cr);
    }

    /* Inline Numeric Keypad Modal for Editing Hotspot Password (>= 8 digits) */
    if (v->psk_modal_open) {
        cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.62);
        cairo_rectangle(cr, 0, 0, W, H);
        cairo_fill(cr);

        int mw = 460, mh = 560;
        int mx = (W - mw) / 2, my = (H - mh) / 2;
        round_rect(cr, mx, my, mw, mh, 18.0);
        cairo_set_source_rgb(cr, card_r, card_g, card_b);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, fg_r, fg_g, fg_b, 0.12);
        cairo_stroke(cr);

        draw_text_centered(cr, "修改热点密码 (至少 8 位数字)", mx + mw * 0.5, my + 46, 20.0, true, fg_r, fg_g, fg_b, 1.0);

        round_rect(cr, mx + 36, my + 68, mw - 72, 62, 10.0);
        cairo_set_source_rgb(cr, main_r, main_g, main_b);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, fg_r, fg_g, fg_b, 0.22);
        cairo_set_line_width(cr, 1.2);
        cairo_stroke(cr);
        draw_text_centered(cr, v->psk_draft[0] ? v->psk_draft : "请输入至少8位密码",
                           mx + mw * 0.5, my + 109, 25.0, true,
                           v->psk_draft[0] ? fg_r : mut_r,
                           v->psk_draft[0] ? fg_g : mut_g,
                           v->psk_draft[0] ? fg_b : mut_b, 1.0);

        static const char *k_labels[12] = {"1","2","3","4","5","6","7","8","9","清空","0","退格"};
        static const int   k_idx_map[12] = {1,2,3,4,5,6,7,8,9,11,0,10};
        int kw = 118, kh = 66, gx = 16, gy = 14;
        int kx0 = mx + (mw - (kw * 3 + gx * 2)) / 2;
        int ky0 = my + 150;
        for (int i = 0; i < 12; i++) {
            int col = i % 3, row = i / 3;
            cw_rect_t r = {kx0 + col * (kw + gx), ky0 + row * (kh + gy), kw, kh};
            v->psk_key_rect[k_idx_map[i]] = r;
            draw_tesla_btn(cr, r, k_labels[i], false, false, light);
        }

        size_t dlen = strlen(v->psk_draft);
        v->psk_cancel_rect = (cw_rect_t){mx + 36, my + mh - 74, 180, 48};
        v->psk_save_rect   = (cw_rect_t){mx + mw - 216, my + mh - 74, 180, 48};
        draw_tesla_btn(cr, v->psk_cancel_rect, "取消", false, false, light);
        draw_tesla_btn(cr, v->psk_save_rect, dlen >= 8u ? "保存并生效" : "需满8位", dlen >= 8u, false, light);
    }

    cairo_destroy(cr);
    XCopyArea(v->dpy, v->set_buf_pix, v->set_win, v->set_copy_gc, 0, 0, (unsigned)W, (unsigned)H, 0, 0);
    XFlush(v->dpy);
    v->set_dirty = false;
}

static bool map_to_phone_canvas(const view4_t *v, int wx, int wy, bool clamp_inside, int *ox, int *oy) {
    cw_rect_t s = {0, 0, 0, 0}, f = {0, 0, 0, 0};
    compute_video_geometry(v, &s, &f);
    if (f.w <= 0 || f.h <= 0) return false;
    if (!pt_in_rect(wx, wy, f)) {
        if (!clamp_inside) return false;
        wx = clamp_int(wx, f.x, f.x + f.w - 1);
        wy = clamp_int(wy, f.y, f.y + f.h - 1);
    }
    int cw = (v->dec_w > 0) ? v->dec_w : 1180;
    int ch = (v->dec_h > 0) ? v->dec_h : 1020;
    if (s.w <= 0 || s.h <= 0) {
        s = (cw_rect_t){0, 0, cw, ch};
    }
    int px = (int)lround((double)s.x + ((double)(wx - f.x) * (double)s.w) / (double)f.w);
    int py = (int)lround((double)s.y + ((double)(wy - f.y) * (double)s.h) / (double)f.h);
    *ox = clamp_int(px, 0, cw - 1);
    *oy = clamp_int(py, 0, ch - 1);
    return true;
}

static void cancel_phone_touches(view4_t *v) {
    v->touch_move_pending = false;
    if (v->slot_phone_own[0] || v->slot_phone_own[1]) {
        send_link_cmd(v, CW_CMD_TOUCH, 3 /* CANCEL */, 0, 0, 0, 0, 0);
    }
    memset(v->slot_down, 0, sizeof(v->slot_down));
    memset(v->slot_phone_own, 0, sizeof(v->slot_phone_own));
}

static void flush_pending_touch_move(view4_t *v) {
    if (!v->touch_move_pending) return;
    v->touch_move_pending = false;
    int mask = (v->slot_phone_own[0] ? 1 : 0) | (v->slot_phone_own[1] ? 2 : 0);
    if (mask == 0) return;
    send_link_cmd(v, CW_CMD_TOUCH, 1 /* MOVE */, mask,
                  v->slot_px[0], v->slot_py[0], v->slot_px[1], v->slot_py[1]);
}

static void handle_settings_tap(view4_t *v, int x, int y) {
    if (v->psk_modal_open) {
        if (pt_in_rect(x, y, v->psk_cancel_rect)) {
            v->psk_modal_open = false;
            v->set_dirty = true;
            return;
        }
        if (pt_in_rect(x, y, v->psk_save_rect)) {
            if (strlen(v->psk_draft) >= 8u) {
                snprintf(v->ap_psk, sizeof(v->ap_psk), "%s", v->psk_draft);
                v->psk_modal_open = false;
                view_logf("settings_app ap_psk updated (len=%u)", (unsigned)strlen(v->ap_psk));
                save_prefs(v);
                send_link_cmd(v, CW_CMD_AP_APPLY, v->ap_enabled ? 1 : 0, 0, 0, 0, 0, 0);
                v->set_dirty = true;
            }
            return;
        }
        for (int k = 0; k < 12; k++) {
            if (pt_in_rect(x, y, v->psk_key_rect[k])) {
                size_t len = strlen(v->psk_draft);
                if (k <= 9 && len < 16u) {
                    v->psk_draft[len] = (char)('0' + k);
                    v->psk_draft[len + 1u] = '\0';
                } else if (k == 10 && len > 0u) {
                    v->psk_draft[len - 1u] = '\0';
                } else if (k == 11) {
                    v->psk_draft[0] = '\0';
                }
                v->set_dirty = true;
                return;
            }
        }
        return;
    }

    /* Sidebar tab switching */
    for (int t = 0; t < 6; t++) {
        if (pt_in_rect(x, y, v->set_tab_rect[t])) {
            v->set_tab = t;
            v->set_scroll_y = 0;
            v->soft_reboot_confirm_until_ms = 0u;
            poll_sys_stats(v, true);
            v->set_dirty = true;
            return;
        }
    }
    if (pt_in_rect(x, y, v->set_hdr_refresh_rect)) {
        poll_sys_stats(v, true);
        v->set_dirty = true;
        return;
    }
    if (y < 86) return; /* fixed header */
    if (pt_in_rect(x, y, v->set_optimize_rect)) {
        view_logf("settings_app OPTIMIZE_MEM");
        send_rootd_cmd("OPTIMIZE_MEM\n");
        v->optimize_until_ms = mono_ms() + 2500u;
        v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_ble_toggle_rect)) {
        v->ble_enabled = !v->ble_enabled;
        view_logf("settings_app ble_enabled=%d", v->ble_enabled ? 1 : 0);
        save_prefs(v);
        send_link_cmd(v, CW_CMD_AP_APPLY, 0, 0, 0, 0, 0, 0);
        v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_ap_toggle_rect)) {
        v->ap_enabled = !v->ap_enabled;
        view_logf("settings_app ap_enabled=%d", v->ap_enabled ? 1 : 0);
        save_prefs(v);
        send_link_cmd(v, CW_CMD_AP_APPLY, 0, 0, 0, 0, 0, 0);
        v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_ap_psk_rect)) {
        snprintf(v->psk_draft, sizeof(v->psk_draft), "%s", v->ap_psk);
        v->psk_modal_open = true;
        v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_repair_rect)) {
        view_logf("settings_app one_click_repair");
        v->ble_enabled = true;
        v->ap_enabled = true;
        save_prefs(v);
        send_link_cmd(v, CW_CMD_REPAIR, 0, 0, 0, 0, 0, 0);
        v->reprobe_until_ms = mono_ms() + 3500u;
        v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_pair_new_rect) || pt_in_rect(x, y, v->set_unpair_rect)) {
        view_logf("settings_app unpair_or_pair_new");
        send_link_cmd(v, CW_CMD_UNPAIR, 0, 0, 0, 0, 0, 0);
        v->reprobe_until_ms = mono_ms() + 3000u;
        v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_canvas_full_rect)) {
        if (v->wide_canvas != 1) {
            v->wide_canvas = 1;
            v->full_fill = false;
            v->split_fill = false;
            view_logf("settings_app mode=fullscreen_priority (1536x880@200dpi) -> auto reconnect");
            save_prefs(v);
            send_layout_request(v, CW_REQ_FULLSCREEN);
            send_link_cmd(v, CW_CMD_RECONNECT, 0, 0, 0, 0, 0, 0);
            v->reprobe_until_ms = mono_ms() + 3000u;
            v->dirty = v->set_dirty = true;
        }
    } else if (pt_in_rect(x, y, v->set_canvas_split_rect)) {
        if (v->wide_canvas != 0) {
            v->wide_canvas = 0;
            v->full_fill = false;
            v->split_fill = false;
            view_logf("settings_app mode=split_priority (1024x888) -> auto reconnect");
            save_prefs(v);
            send_link_cmd(v, CW_CMD_RECONNECT, 0, 0, 0, 0, 0, 0);
            v->reprobe_until_ms = mono_ms() + 3000u;
            v->dirty = v->set_dirty = true;
        }
    } else if (pt_in_rect(x, y, v->set_canvas_auto_rect)) {
        if (v->wide_canvas != 2) {
            v->wide_canvas = 2;
            v->full_fill = false;
            v->split_fill = false;
            view_logf("settings_app mode=adaptive_fill (auto renegotiate split<->full) -> auto reconnect");
            save_prefs(v);
            send_link_cmd(v, CW_CMD_RECONNECT, 0, 0, 0, 0, 0, 0);
            v->reprobe_until_ms = mono_ms() + 3000u;
            v->dirty = v->set_dirty = true;
        }
    } else if (pt_in_rect(x, y, v->set_vol_minus)) {
        v->nav_volume = clamp_int(v->nav_volume - 10, 10, 100);
        view_logf("settings_app nav_volume=%d", v->nav_volume);
        save_prefs(v);
        send_link_cmd(v, CW_CMD_AP_APPLY, 0, 0, 0, 0, 0, 0);
        v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_vol_plus)) {
        v->nav_volume = clamp_int(v->nav_volume + 10, 10, 100);
        view_logf("settings_app nav_volume=%d", v->nav_volume);
        save_prefs(v);
        send_link_cmd(v, CW_CMD_AP_APPLY, 0, 0, 0, 0, 0, 0);
        v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_share_net_rect)) {
        v->ap_share_net = !v->ap_share_net;
        view_logf("settings_app ap_share_net=%d", v->ap_share_net ? 1 : 0);
        save_prefs(v);
        send_link_cmd(v, CW_CMD_AP_APPLY, 0, 0, 0, 0, 0, 0);
        v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_auto_open_rect)) {
        v->auto_open_on_connect = !v->auto_open_on_connect;
        view_logf("settings_app auto_open_on_connect=%d", v->auto_open_on_connect ? 1 : 0);
        save_prefs(v);
        v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_remem_rect)) {
        v->remember_layout = !v->remember_layout;
        view_logf("settings_app remember_layout=%d", v->remember_layout ? 1 : 0);
        save_prefs(v);
        v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_auto_rect)) {
        v->auto_restore = !v->auto_restore;
        view_logf("settings_app auto_restore=%d", v->auto_restore ? 1 : 0);
        save_prefs(v);
        v->dirty = v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_delay_minus)) {
        if (v->restore_delay_s > 0) v->restore_delay_s--;
        view_logf("settings_app restore_delay=%d", v->restore_delay_s);
        save_prefs(v);
        v->dirty = v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_delay_plus)) {
        if (v->restore_delay_s < 10) v->restore_delay_s++;
        view_logf("settings_app restore_delay=%d", v->restore_delay_s);
        save_prefs(v);
        v->dirty = v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_audio_rect)) {
        v->audio_use_media = !v->audio_use_media;
        view_logf("settings_app audio_use_media=%d", v->audio_use_media ? 1 : 0);
        save_prefs(v);
        v->dirty = v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_theater_rect)) {
        v->theater_drive = !v->theater_drive;
        view_logf("settings_app theater_drive=%d", v->theater_drive ? 1 : 0);
        save_prefs(v);
        v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_horn_rect)) {
        v->horn_drive = !v->horn_drive;
        view_logf("settings_app horn_drive=%d", v->horn_drive ? 1 : 0);
        save_prefs(v);
        v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_seat_rect)) {
        v->seat_adjust = !v->seat_adjust;
        view_logf("settings_app seat_adjust=%d", v->seat_adjust ? 1 : 0);
        save_prefs(v);
        v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_ota_rect)) {
        v->block_ota = !v->block_ota;
        /* Master OTA toggle links all 4 popup/icon/gear sub-patches so shifting D->P never leaks popups */
        v->ota_patch_can_update  = v->block_ota;
        v->ota_patch_sched_bar   = v->block_ota;
        v->ota_patch_status_icon = v->block_ota;
        v->ota_patch_gear_mgr    = v->block_ota;
        view_logf("settings_app block_ota=%d (all 5 OTA patches synced)", v->block_ota ? 1 : 0);
        save_prefs(v);
        v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_ota_can_update_rect)) {
        v->ota_patch_can_update = !v->ota_patch_can_update;
        view_logf("settings_app ota_patch_can_update=%d", v->ota_patch_can_update ? 1 : 0);
        save_prefs(v);
        v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_ota_sched_bar_rect)) {
        v->ota_patch_sched_bar = !v->ota_patch_sched_bar;
        view_logf("settings_app ota_patch_sched_bar=%d", v->ota_patch_sched_bar ? 1 : 0);
        save_prefs(v);
        v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_ota_status_icon_rect)) {
        v->ota_patch_status_icon = !v->ota_patch_status_icon;
        view_logf("settings_app ota_patch_status_icon=%d", v->ota_patch_status_icon ? 1 : 0);
        save_prefs(v);
        v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_ota_gear_mgr_rect)) {
        v->ota_patch_gear_mgr = !v->ota_patch_gear_mgr;
        view_logf("settings_app ota_patch_gear_mgr=%d", v->ota_patch_gear_mgr ? 1 : 0);
        save_prefs(v);
        v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_qtcar_anti_reboot_rect)) {
        v->qtcar_anti_reboot = !v->qtcar_anti_reboot;
        view_logf("settings_app qtcar_anti_reboot=%d", v->qtcar_anti_reboot ? 1 : 0);
        save_prefs(v);
        v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_service_mode_rect)) {
        if (v->gear != CW_GEAR_R && v->gear != CW_GEAR_D && v->gear != CW_GEAR_N) {
            view_logf("settings_app SERVICE_MODE requested (gear=%d)", v->gear);
            send_rootd_cmd("SERVICE_MODE\n");
            v->service_mode_until_ms = mono_ms() + 3000u;
            v->set_dirty = true;
        }
    } else if (pt_in_rect(x, y, v->set_bmem_rect[0]) ||
               pt_in_rect(x, y, v->set_bmem_rect[1]) ||
               pt_in_rect(x, y, v->set_bmem_rect[2])) {
        int nt = pt_in_rect(x, y, v->set_bmem_rect[0]) ? 0
               : (pt_in_rect(x, y, v->set_bmem_rect[1]) ? 1 : 2);
        if (v->browser_mem_tier != nt) {
            v->browser_mem_tier = nt;
            view_logf("settings_app browser_mem_tier=%d", v->browser_mem_tier);
            save_prefs(v);
            send_browser_cfg(v);
            v->set_dirty = true;
        }
    } else if (pt_in_rect(x, y, v->set_browser_boost_rect)) {
        v->browser_boost = !v->browser_boost;
        view_logf("settings_app browser_boost=%d", v->browser_boost ? 1 : 0);
        save_prefs(v);
        send_browser_cfg(v);
        v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_browser_cache_rect)) {
        v->browser_cache_boost = !v->browser_cache_boost;
        view_logf("settings_app browser_cache_boost=%d", v->browser_cache_boost ? 1 : 0);
        save_prefs(v);
        send_browser_cfg(v);
        v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_browser_adblock_rect)) {
        v->browser_adblock = !v->browser_adblock;
        view_logf("settings_app browser_adblock=%d", v->browser_adblock ? 1 : 0);
        save_prefs(v);
        send_browser_cfg(v);
        v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_fullscreen_rect)) {
        v->atom_fullscreen = !v->atom_fullscreen;
        view_logf("settings_app atom_fullscreen=%d", v->atom_fullscreen ? 1 : 0);
        save_prefs(v);
        v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_sentry_rect)) {
        if (v->gear != CW_GEAR_R && v->gear != CW_GEAR_D && v->gear != CW_GEAR_N) {
            v->sentry_live_cam = !v->sentry_live_cam;
            view_logf("settings_app sentry_live_cam=%d (gear=%d)", v->sentry_live_cam ? 1 : 0, v->gear);
            save_prefs(v);
            send_rootd_cmd(v->sentry_live_cam ? "SENTRY_CAM 1\n" : "SENTRY_CAM 0\n");
            v->set_dirty = true;
        } else {
            view_logf("settings_app sentry_live_cam blocked (gear=%d not in P)", v->gear);
        }
    } else if (pt_in_rect(x, y, v->set_soft_reboot_rect) || pt_in_rect(x, y, v->set_quick_reboot_rect)) {
        if (v->gear != CW_GEAR_R && v->gear != CW_GEAR_D && v->gear != CW_GEAR_N) {
            uint64_t now_ms = mono_ms();
            if (v->soft_reboot_confirm_until_ms != 0u && now_ms < v->soft_reboot_confirm_until_ms) {
                v->soft_reboot_confirm_until_ms = 0u;
                view_logf("settings_app SOFT_REBOOT confirmed (gear=%d)", v->gear);
                send_rootd_cmd("SOFT_REBOOT\n");
            } else {
                v->soft_reboot_confirm_until_ms = now_ms + 5000u;
            }
            v->set_dirty = true;
        } else {
            view_logf("settings_app SOFT_REBOOT blocked (gear=%d not in P)", v->gear);
        }
    } else if (pt_in_rect(x, y, v->set_undo_all_rect)) {
        v->theater_drive = false;
        v->horn_drive = false;
        v->seat_adjust = false;
        v->block_ota = false;
        v->atom_fullscreen = false;
        v->qtcar_anti_reboot = false;
        v->ota_patch_can_update = false;
        v->ota_patch_sched_bar = false;
        v->ota_patch_status_icon = false;
        v->ota_patch_gear_mgr = false;
        if (v->sentry_live_cam) {
            v->sentry_live_cam = false;
            send_rootd_cmd("SENTRY_CAM 0\n");
        }
        if (v->browser_mem_tier != 1 || v->browser_boost || v->browser_cache_boost || v->browser_adblock) {
            v->browser_mem_tier = 1;
            v->browser_boost = false;
            v->browser_cache_boost = false;
            v->browser_adblock = false;
            send_browser_cfg(v);
        }
        view_logf("settings_app undo_all_tweaks (restore native values)");
        save_prefs(v);
        v->set_dirty = true;
    } else if (pt_in_rect(x, y, v->set_reprobe_rect)) {
        view_logf("settings_app apply_reconnect");
        send_link_cmd(v, CW_CMD_RECONNECT, 0, 0, 0, 0, 0, 0);
        v->reprobe_until_ms = mono_ms() + 3000u;
        v->dirty = v->set_dirty = true;
    }
}

static void handle_ui_tap(view4_t *v, int x, int y) {
    if (v->btn_reprobe.w > 0 && pt_in_rect(x, y, v->btn_reprobe)) {
        view_logf("ui_tap center_reprobe (%d,%d)", x, y);
        send_link_cmd(v, CW_CMD_RECONNECT, 0, 0, 0, 0, 0, 0);
        v->reprobe_until_ms = mono_ms() + 3000u;
        v->dirty = v->set_dirty = true;
    }
}

/* Live finger-glued edge-swipe gesture (Android-tablet style):
 * - Split (W <= 1220): left edge x=0..180, drag left (dx < 0) -> window left edge follows finger 1:1 across 740px!
 * - Fullscreen (W > 1220): left edge x=0..220 drag right (dx > 0) OR right edge x=W-140..W drag left -> shrinks 1:1!
 * QtCarTouch stabilizes coordinates in screen space and suppresses self-cancel during live drag,
 * while CarWithLayoutController holds X11 window resize until the post-release 180ms settle finishes.
 */
static bool edge_swipe_touch(view4_t *v, int slot, int phase, int wx, int wy) {
    if (slot != 0) {
        if (v->edge_claimed) {
            publish_drag_progress(v, false, (v->edge_mode == 1) ? 0 : 1000);
            v->edge_claimed = false;
        }
        v->edge_mode = 0;
        return false;
    }

    int W = v->logical_w > 0 ? v->logical_w : 1180;
    bool is_full = ((v->layout_flags & CW_FLAG_FULLSCREEN) != 0u) || (W > 1220);

    if (phase == CW_TOUCH_DOWN) {
        v->edge_mode = 0;
        v->edge_claimed = false;
        v->edge_start_x = wx;
        v->edge_start_y = wy;
        v->edge_last_permille = -1;
        if (!v->slot_down[1]) {
            if (!is_full && wx >= 0 && wx <= 56) {
                v->edge_mode = 1; /* split left bezel -> drag left to fullscreen */
            } else if (is_full && wx >= 0 && wx <= 64) {
                v->edge_mode = 2; /* full left bezel -> drag right to split */
            } else if (is_full && wx >= W - 56 && wx <= W) {
                v->edge_mode = 3; /* full right bezel -> drag left to split */
            }
        }
        return false; /* never swallow DOWN so edge icons remain tappable */
    }

    if (v->edge_mode == 0) return false;

    if (phase == CW_TOUCH_CANCEL) {
        bool was_claimed = v->edge_claimed;
        int mode = v->edge_mode;
        int last_pm = v->edge_last_permille;
        v->edge_claimed = false;
        v->edge_mode = 0;
        if (was_claimed) {
            bool commit = (mode == 1) ? (last_pm >= 25) : (last_pm >= 0 && last_pm <= 920);
            if (commit) {
                unsigned long req = (mode == 1) ? CW_REQ_FULLSCREEN : CW_REQ_SPLIT;
                send_layout_request(v, req);
                publish_drag_progress(v, false, (mode == 1) ? 1000 : 0);
            } else {
                publish_drag_progress(v, false, (mode == 1) ? 0 : 1000);
            }
            return true;
        }
        return false;
    }

    int dx = wx - v->edge_start_x;
    int dy = wy - v->edge_start_y;
    int adx = dx < 0 ? -dx : dx;
    int ady = dy < 0 ? -dy : dy;
    bool dir_ok = (v->edge_mode == 1 && dx < 0) ||
                  (v->edge_mode == 2 && dx > 0) ||
                  (v->edge_mode == 3 && dx < 0);

    if (phase == CW_TOUCH_MOVE) {
        /* Live 1:1 finger-glued drag across 740px in BOTH Split->Full (mode 1) and Full->Split (mode 2/3)! */
        if (!v->edge_claimed) {
            if (adx + ady > 140 && !(dir_ok && adx * 2 > ady * 3)) {
                v->edge_mode = 0;
                return false;
            }
            if (dir_ok && adx >= 18 && adx * 2 > ady * 3) {
                v->edge_claimed = true;
                cancel_phone_touches(v);
                view_logf("edge_drag start mode=%d dx=%d dy=%d", v->edge_mode, dx, dy);
            } else {
                return false;
            }
        }
        int permille = 0;
        if (v->edge_mode == 1) {
            permille = clamp_int(((-dx) * 1000) / 740, 0, 1000);
        } else if (v->edge_mode == 2) {
            permille = clamp_int(1000 - (dx * 1000) / 740, 0, 1000);
        } else {
            permille = clamp_int(1000 - ((-dx) * 1000) / 740, 0, 1000);
        }
        if (permille != v->edge_last_permille) {
            v->edge_last_permille = permille;
            publish_drag_progress(v, true, permille);
        }
        return true;
    }

    if (phase == CW_TOUCH_UP) {
        bool was_claimed = v->edge_claimed;
        int mode = v->edge_mode;
        v->edge_claimed = false;
        v->edge_mode = 0;
        if (!was_claimed && dir_ok && adx >= 40 && adx * 2 > ady * 3) {
            was_claimed = true;
            cancel_phone_touches(v);
        }
        if (was_claimed) {
            bool commit = (dir_ok && adx >= 60);
            unsigned long req = (mode == 1) ? CW_REQ_FULLSCREEN : CW_REQ_SPLIT;
            if (commit) {
                view_logf("edge_drag COMMIT mode=%d dx=%d -> req=%lu", mode, dx, req);
                publish_drag_progress(v, false, (mode == 1) ? 1000 : 0);
                send_layout_request(v, req);
            } else {
                view_logf("edge_drag SNAP-BACK mode=%d dx=%d", mode, dx);
                publish_drag_progress(v, false, (mode == 1) ? 0 : 1000);
            }
            return true;
        }
        return false;
    }
    return false;
}

static void handle_touch_msg(view4_t *v, int slot, int phase, int wx, int wy) {
    if (slot < 0 || slot > 1) return;
    if (phase == CW_TOUCH_CANCEL) {
        (void)edge_swipe_touch(v, slot, phase, wx, wy);
        cancel_phone_touches(v);
        return;
    }

    if (edge_swipe_touch(v, slot, phase, wx, wy)) {
        return;
    }

    bool streaming = (v->link_state == CW_LINK_STREAMING && v->has_frame);

    if (phase == CW_TOUCH_DOWN) {
        flush_pending_touch_move(v);
        v->slot_down[slot] = true;
        if (!streaming) {
            v->slot_phone_own[slot] = false;
            if (slot == 0) handle_ui_tap(v, wx, wy);
            return;
        }
        int px = 0, py = 0;
        if (!map_to_phone_canvas(v, wx, wy, false, &px, &py)) {
            v->slot_phone_own[slot] = false;
            return;
        }
        v->slot_phone_own[slot] = true;
        v->slot_px[slot] = px;
        v->slot_py[slot] = py;
        int mask = (v->slot_phone_own[0] ? 1 : 0) | (v->slot_phone_own[1] ? 2 : 0);
        send_link_cmd(v, CW_CMD_TOUCH, 0 /* DOWN */, mask,
                      v->slot_px[0], v->slot_py[0], v->slot_px[1], v->slot_py[1]);
    } else if (phase == CW_TOUCH_MOVE) {
        if (!v->slot_down[slot] || !v->slot_phone_own[slot] || !streaming) return;
        int px = 0, py = 0;
        if (!map_to_phone_canvas(v, wx, wy, true, &px, &py)) return;
        v->slot_px[slot] = px;
        v->slot_py[slot] = py;
        /* Coalesce slot 0 & slot 1 moves within the same 60Hz X11 event batch so 2-finger
         * map rotation/pinch receives one simultaneous 2-finger MotionEvent without zig-zag! */
        v->touch_move_pending = true;
    } else if (phase == CW_TOUCH_UP) {
        flush_pending_touch_move(v);
        bool owned = v->slot_phone_own[slot];
        int px = v->slot_px[slot], py = v->slot_py[slot];
        if (owned) (void)map_to_phone_canvas(v, wx, wy, true, &px, &py);
        v->slot_px[slot] = px;
        v->slot_py[slot] = py;
        v->slot_down[slot] = false;
        v->slot_phone_own[slot] = false;
        if (owned && streaming) {
            int rem_mask = (v->slot_phone_own[0] ? 1 : 0) | (v->slot_phone_own[1] ? 2 : 0);
            send_link_cmd(v, CW_CMD_TOUCH, 2 /* UP */, rem_mask,
                          rem_mask ? v->slot_px[0] : px,
                          rem_mask ? v->slot_py[0] : py,
                          v->slot_px[1], v->slot_py[1]);
        }
    }
}

int main(void) {
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);

    view4_t v;
    memset(&v, 0, sizeof(v));
    v.gear = CW_GEAR_P;
    v.day_mode = true;
    v.dec_w = 1180;
    v.dec_h = 1020;
    v.cmd_fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    signal(SIGUSR1, on_sigusr1);

    const char *disp = getenv("DISPLAY");
    v.dpy = XOpenDisplay((disp && disp[0]) ? disp : ":0.0");
    if (!v.dpy) {
        fprintf(stderr, "carwith-view4: XOpenDisplay failed\n");
        return 1;
    }
    XSetErrorHandler(x11_err_ignore);
    v.scr   = DefaultScreen(v.dpy);
    v.root  = DefaultRootWindow(v.dpy);
    v.vis   = DefaultVisual(v.dpy, v.scr);
    v.depth = DefaultDepth(v.dpy, v.scr);

    v.atom_layout    = XInternAtom(v.dpy, CARWITH_LAYOUT_ATOM, False);
    v.atom_req       = XInternAtom(v.dpy, CARWITH_REQUEST_ATOM, False);
    v.atom_restore   = XInternAtom(v.dpy, CARWITH_RESTORE_ATOM, False);
    v.atom_tweaks    = XInternAtom(v.dpy, CARWITH_TWEAKS_ATOM, False);
    v.atom_diag      = XInternAtom(v.dpy, CARWITH_DIAG_ATOM, False);
    v.atom_touch     = XInternAtom(v.dpy, CARWITH_TOUCH_ATOM, False);
    v.atom_drag      = XInternAtom(v.dpy, CARWITH_DRAG_ATOM, False);
    v.atom_surface   = XInternAtom(v.dpy, CARWITH_SURFACE_ATOM, False);
    v.atom_frame     = XInternAtom(v.dpy, CARWITH_FRAME_ATOM, False);
    v.atom_link_stat = XInternAtom(v.dpy, CARWITH_LINK_STAT_ATOM, False);
    v.atom_link_peer = XInternAtom(v.dpy, CARWITH_LINK_PEER_ATOM, False);
    v.atom_set_touch = XInternAtom(v.dpy, CARWITH_SETTINGS_TOUCH_ATOM, False);
    v.atom_set_layout= XInternAtom(v.dpy, CARWITH_SETTINGS_LAYOUT_ATOM, False);

    Atom net_wm_name = XInternAtom(v.dpy, "_NET_WM_NAME", False);
    Atom utf8_str    = XInternAtom(v.dpy, "UTF8_STRING", False);

    v.hero_png = cairo_image_surface_create_for_data(
        (unsigned char *)(uintptr_t)CW_HERO_ARGB, CAIRO_FORMAT_ARGB32,
        CW_HERO_W, CW_HERO_H, CW_HERO_W * 4);

    XSetWindowAttributes swa;
    memset(&swa, 0, sizeof(swa));
    swa.background_pixel = BlackPixel(v.dpy, v.scr);
    swa.bit_gravity = StaticGravity;
    swa.event_mask = ExposureMask | StructureNotifyMask | ButtonPressMask |
                     ButtonReleaseMask | PointerMotionMask;

    v.win = XCreateWindow(v.dpy, v.root, 0, 0, 1180, 1020, 0, v.depth, InputOutput, v.vis,
                          CWBackPixel | CWBitGravity | CWEventMask, &swa);
    XStoreName(v.dpy, v.win, CARWITH_VIEW_NAME);
    XClassHint cls = {.res_name = (char *)CARWITH_VIEW_NAME, .res_class = (char *)CARWITH_VIEW_NAME};
    XSetClassHint(v.dpy, v.win, &cls);
    XChangeProperty(v.dpy, v.win, net_wm_name, utf8_str, 8, PropModeReplace,
                    (const unsigned char *)CARWITH_VIEW_NAME, (int)strlen(CARWITH_VIEW_NAME));
    XSetSelectionOwner(v.dpy, v.atom_touch, v.win, CurrentTime);
    XSelectInput(v.dpy, v.root, PropertyChangeMask);
    XMapWindow(v.dpy, v.win);
    {
        XRenderPictFormat *wfmt = XRenderFindVisualFormat(v.dpy, v.vis);
        if (wfmt) {
            XRenderPictureAttributes wpa;
            memset(&wpa, 0, sizeof(wpa));
            v.win_pic = XRenderCreatePicture(v.dpy, v.win, wfmt, 0, &wpa);
        }
    }

    /* Standalone '高级设置' native X11 window (CarWithSettingsView) */
    v.set_win_w = 1180;
    v.set_win_h = 1020;
    v.set_day_mode = true;
    v.set_win = XCreateWindow(v.dpy, v.root, 0, 0, 1180, 1020, 0, v.depth, InputOutput, v.vis,
                              CWBackPixel | CWBitGravity | CWEventMask, &swa);
    XStoreName(v.dpy, v.set_win, CARWITH_SETTINGS_VIEW_NAME);
    XClassHint scls = {.res_name = (char *)CARWITH_SETTINGS_VIEW_NAME, .res_class = (char *)CARWITH_SETTINGS_VIEW_NAME};
    XSetClassHint(v.dpy, v.set_win, &scls);
    XChangeProperty(v.dpy, v.set_win, net_wm_name, utf8_str, 8, PropModeReplace,
                    (const unsigned char *)CARWITH_SETTINGS_VIEW_NAME, (int)strlen(CARWITH_SETTINGS_VIEW_NAME));
    XSetSelectionOwner(v.dpy, v.atom_set_touch, v.set_win, CurrentTime);
    XMapWindow(v.dpy, v.set_win);
    v.set_buf_pix = XCreatePixmap(v.dpy, v.root, 1180, 1020, (unsigned)v.depth);
    v.set_buf_surf = cairo_xlib_surface_create(v.dpy, v.set_buf_pix, v.vis, 1180, 1020);
    v.set_copy_gc = XCreateGC(v.dpy, v.set_buf_pix, 0, NULL);

    load_prefs(&v);
    view_logf("carwith-view4 started win=0x%lx set_win=0x%lx wide=%d fill=%d split_fill=%d delay=%d",
              (unsigned long)v.win, (unsigned long)v.set_win,
              v.wide_canvas, v.full_fill ? 1 : 0, v.split_fill ? 1 : 0, v.restore_delay_s);
    v.logical_w = 1180;
    v.logical_h = 1020;
    ensure_backbuffer(&v, 1180, 1020);
    ensure_video_pixmap(&v, 1180, 1020);
    sync_root_properties(&v);
    v.dirty = true;
    v.set_dirty = true;
    paint_frame(&v);
    paint_settings_window(&v);

    int xfd = ConnectionNumber(v.dpy);
    while (!g_stop) {
        if (v.deferred_free_pix != None && mono_ms() >= v.deferred_free_at_ms) {
            if (v.deferred_free_pic != None) XRenderFreePicture(v.dpy, v.deferred_free_pic);
            XFreePixmap(v.dpy, v.deferred_free_pix);
            v.deferred_free_pic = None;
            v.deferred_free_pix = None;
        }

        while (XPending(v.dpy) > 0) {
            XEvent ev;
            XNextEvent(v.dpy, &ev);
            if (ev.type == ConfigureNotify && ev.xconfigure.window == v.win) {
                ensure_backbuffer(&v, ev.xconfigure.width, ev.xconfigure.height);
                v.dirty = true;
            } else if (ev.type == Expose && ev.xexpose.count == 0) {
                if (ev.xexpose.window == v.set_win) v.set_dirty = true;
                else v.dirty = true;
            } else if (ev.type == PropertyNotify && ev.xproperty.window == v.root) {
                sync_root_properties(&v);
            } else if (ev.type == ButtonPress && ev.xbutton.button == Button1) {
                /* When native QtCarTouch multitouch ClientMessage is active, NEVER also
                 * process X11 mouse events on v.win (XTest sets send_event=0, which caused
                 * double-DOWN + offscreen coordinate jumps during map drags!). */
                if (ev.xbutton.window == v.set_win) {
                    if (!ev.xbutton.send_event) handle_settings_tap(&v, ev.xbutton.x, ev.xbutton.y);
                } else if (!(v.layout_flags & CW_FLAG_MULTITOUCH)) {
                    handle_touch_msg(&v, 0, CW_TOUCH_DOWN, ev.xbutton.x, ev.xbutton.y);
                }
            } else if (ev.type == MotionNotify && (ev.xmotion.state & Button1Mask)) {
                if (!(v.layout_flags & CW_FLAG_MULTITOUCH) && ev.xmotion.window == v.win) {
                    handle_touch_msg(&v, 0, CW_TOUCH_MOVE, ev.xmotion.x, ev.xmotion.y);
                }
            } else if (ev.type == ButtonRelease && ev.xbutton.button == Button1) {
                if (!(v.layout_flags & CW_FLAG_MULTITOUCH) && ev.xbutton.window == v.win) {
                    handle_touch_msg(&v, 0, CW_TOUCH_UP, ev.xbutton.x, ev.xbutton.y);
                }
            } else if (ev.type == ClientMessage && ev.xclient.message_type == v.atom_touch) {
                int slot = (ev.xclient.data.l[0] & CW_TOUCH_SECOND) ? 1 : 0;
                int phase = (int)(ev.xclient.data.l[0] & ~CW_TOUCH_SECOND);
                int tx = (int)ev.xclient.data.l[1];
                int ty = (int)ev.xclient.data.l[2];
                int sw = (int)ev.xclient.data.l[3];
                int sh = (int)ev.xclient.data.l[4];
                int lw = v.logical_w > 0 ? v.logical_w : 1180;
                int lh = v.logical_h > 0 ? v.logical_h : 1020;
                /* QtCarTouch already delivers 1:1 screen-pixel coordinates anchored to touch-down;
                 * never rescale during an active edge-drag (prevents feedback oscillation as lw changes!). */
                if (!v.edge_claimed && v.edge_mode == 0 &&
                    sw > 0 && sh > 0 && (sw != lw || sh != lh)) {
                    tx = (int)(((long)tx * (long)lw) / (long)sw);
                    ty = (int)(((long)ty * (long)lh) / (long)sh);
                }
                if (phase == CW_TOUCH_DOWN || phase == CW_TOUCH_CANCEL) {
                    view_logf("qtcar ClientMsg slot=%d phase=%d pt=(%d,%d) sz=(%dx%d)",
                              slot, phase, tx, ty, sw, sh);
                }
                handle_touch_msg(&v, slot, phase, tx, ty);
            } else if (ev.type == ClientMessage && ev.xclient.message_type == v.atom_set_touch) {
                int slot = (ev.xclient.data.l[0] & CW_TOUCH_SECOND) ? 1 : 0;
                int phase = (int)(ev.xclient.data.l[0] & ~CW_TOUCH_SECOND);
                int tx = (int)ev.xclient.data.l[1];
                int ty = (int)ev.xclient.data.l[2];
                int sw = (int)ev.xclient.data.l[3];
                int sh = (int)ev.xclient.data.l[4];
                if (sw > 0 && sh > 0 && (sw != v.set_win_w || sh != v.set_win_h)) {
                    tx = (int)(((long)tx * (long)v.set_win_w) / (long)sw);
                    ty = (int)(((long)ty * (long)v.set_win_h) / (long)sh);
                }
                if (slot == 0) {
                    if (phase == CW_TOUCH_DOWN) {
                        v.set_dragging = true;
                        v.set_drag_start_y = ty;
                        v.set_drag_start_scroll = v.set_scroll_y;
                        v.set_down_x = tx;
                        v.set_down_y = ty;
                        v.set_moved = false;
                    } else if (phase == CW_TOUCH_MOVE && v.set_dragging && !v.psk_modal_open) {
                        int dy = ty - v.set_drag_start_y;
                        if (dy > 14 || dy < -14) v.set_moved = true;
                        if (v.set_moved) {
                            int ns = clamp_int(v.set_drag_start_scroll - dy, 0, v.set_scroll_max);
                            if (ns != v.set_scroll_y) {
                                v.set_scroll_y = ns;
                                v.set_dirty = true;
                            }
                        }
                    } else if (phase == CW_TOUCH_UP) {
                        bool was_tap = v.set_dragging && !v.set_moved;
                        v.set_dragging = false;
                        if (was_tap) {
                            view_logf("settings ClientMsg tap pt=(%d,%d) scroll=%d", tx, ty, v.set_scroll_y);
                            handle_settings_tap(&v, tx, ty);
                        }
                    } else if (phase == CW_TOUCH_CANCEL) {
                        v.set_dragging = false;
                    }
                }
            } else if (ev.type == ClientMessage && ev.xclient.message_type == v.atom_frame) {
                uint32_t seq = (uint32_t)ev.xclient.data.l[0];
                int dw = (int)ev.xclient.data.l[1];
                int dh = (int)ev.xclient.data.l[2];
                int fl = (int)ev.xclient.data.l[3];
                int fp = (int)ev.xclient.data.l[4];
                if (dw > 16 && dh > 16) {
                    v.dec_w = dw;
                    v.dec_h = dh;
                    ensure_video_pixmap(&v, dw, dh);
                }
                v.frame_seq = seq;
                v.link_fps = fp > 0 ? fp : v.link_fps;
                v.vaapi_zero_copy = ((fl & 2) != 0);
                if ((fl & 1) != 0) {
                    v.has_frame = true;
                    v.link_state = CW_LINK_STREAMING;
                    /* Clear Plan A resolution-switch freeze overlay once target-aspect frame arrives */
                    if (v.res_switch_hold_until_ms != 0u && dw > 16 && dh > 16) {
                        double far = (double)dw / (double)dh;
                        double war = (double)(v.win_w > 0 ? v.win_w : 1180) / (double)(v.win_h > 0 ? v.win_h : 1020);
                        if (fabs(far - war) < 0.25) {
                            v.res_switch_hold_until_ms = 0u;
                        }
                    }
                }
                v.last_frame_ms = mono_ms();
                v.dirty = true;
            }
        }

        flush_pending_touch_move(&v);

        uint64_t now_loop_ms = mono_ms();
        if (v.reprobe_until_ms != 0u && now_loop_ms >= v.reprobe_until_ms) {
            v.reprobe_until_ms = 0u;
            v.dirty = true;
            v.set_dirty = true;
        }
        if (v.res_switch_hold_until_ms != 0u && now_loop_ms >= v.res_switch_hold_until_ms) {
            v.res_switch_hold_until_ms = 0u;
            if (v.link_state != CW_LINK_STREAMING) v.has_frame = false;
            v.dirty = true;
        }
        if (v.post_resize_until_ms != 0u) {
            if (now_loop_ms < v.post_resize_until_ms) {
                v.dirty = true;
            } else {
                v.post_resize_until_ms = 0u;
                v.dirty = true;
            }
        }
        if (v.optimize_until_ms != 0u && now_loop_ms >= v.optimize_until_ms) {
            v.optimize_until_ms = 0u;
            poll_sys_stats(&v, true);
            v.set_dirty = true;
        }
        if (v.service_mode_until_ms != 0u && now_loop_ms >= v.service_mode_until_ms) {
            v.service_mode_until_ms = 0u;
            v.set_dirty = true;
        }
        static uint64_t last_sys_ui_ms = 0u;
        if (v.set_active && (v.set_tab == 0 || v.set_tab == 5) && now_loop_ms - last_sys_ui_ms >= 2000u) {
            last_sys_ui_ms = now_loop_ms;
            poll_sys_stats(&v, true);
            v.set_dirty = true;
        }
        if (v.dirty) {
            paint_frame(&v);
        }
        if (v.set_dirty) {
            paint_settings_window(&v);
        }
        static uint64_t last_set_keepalive_ms = 0u;
        if (v.set_active && now_loop_ms - last_set_keepalive_ms >= 600u) {
            last_set_keepalive_ms = now_loop_ms;
            if (v.set_buf_surf && v.set_win != None) {
                XCopyArea(v.dpy, v.set_buf_pix, v.set_win, v.set_copy_gc, 0, 0,
                          (unsigned)v.set_win_w, (unsigned)v.set_win_h, 0, 0);
                XFlush(v.dpy);
            }
        }

        struct pollfd pfd = { .fd = xfd, .events = POLLIN };
        (void)poll(&pfd, 1, (v.post_resize_until_ms != 0u) ? 16 : 50);
    }

    if (v.deferred_free_pic != None) XRenderFreePicture(v.dpy, v.deferred_free_pic);
    if (v.deferred_free_pix != None) XFreePixmap(v.dpy, v.deferred_free_pix);
    if (v.video_pic != None) XRenderFreePicture(v.dpy, v.video_pic);
    if (v.video_pix != None) XFreePixmap(v.dpy, v.video_pix);
    if (v.buf_surf) cairo_surface_destroy(v.buf_surf);
    if (v.win_pic != None) XRenderFreePicture(v.dpy, v.win_pic);
    if (v.buf_pic != None) XRenderFreePicture(v.dpy, v.buf_pic);
    if (v.buf_pix != None) XFreePixmap(v.dpy, v.buf_pix);
    if (v.copy_gc) XFreeGC(v.dpy, v.copy_gc);
    if (v.hero_png) cairo_surface_destroy(v.hero_png);
    if (v.set_buf_surf) cairo_surface_destroy(v.set_buf_surf);
    if (v.set_buf_pix != None) XFreePixmap(v.dpy, v.set_buf_pix);
    if (v.set_copy_gc) XFreeGC(v.dpy, v.set_copy_gc);
    if (v.atom_set_touch != None) XSetSelectionOwner(v.dpy, v.atom_set_touch, None, CurrentTime);
    if (v.set_win != None) XDestroyWindow(v.dpy, v.set_win);
    if (v.atom_surface != None) XDeleteProperty(v.dpy, v.root, v.atom_surface);
    XSetSelectionOwner(v.dpy, v.atom_touch, None, CurrentTime);
    XDestroyWindow(v.dpy, v.win);
    XCloseDisplay(v.dpy);
    if (v.cmd_fd >= 0) close(v.cmd_fd);
    return 0;
}
