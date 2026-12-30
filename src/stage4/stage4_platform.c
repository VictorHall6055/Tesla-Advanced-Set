#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "iccoa_cluster_shm.h"
#include "iccoa_common.h"
#include "iccoa_session.h"
#include "iccoa_vehicle.h"
#include "iccoa_wifi_ap.h"

#include <stdio.h>
#include <string.h>

#define TAG "PLATFORM"

static char g_peer_label[128] = "";

void stage4_platform_get_peer_label(char *out, size_t cap) {
    if (!out || cap == 0u) return;
    snprintf(out, cap, "%s", g_peer_label);
}

void stage4_platform_clear_peer_label(void) {
    g_peer_label[0] = '\0';
}

bool iccoa_vehicle_is_carplay_active(iccoa_vehicle_t *ctx) {
    (void)ctx;
    return false;
}

void iccoa_vehicle_reset_raw2_track(void) {}

/* Stage 4 carwith-view4 resolves both fingers into exact canvas pixels (x0,y0) and (p1,p2) */
void iccoa_vehicle_expand_raw2(int rx, int ry, int16_t p1, int16_t p2,
                               int cw, int ch, float ds,
                               int *x0, int *y0, int *x1, int *y1) {
    (void)cw;
    (void)ch;
    (void)ds;
    if (x0) *x0 = rx;
    if (y0) *y0 = ry;
    if (x1) *x1 = (int)p1;
    if (y1) *y1 = (int)p2;
}

int iccoa_hud_update_nav(iccoa_vehicle_t *ctx, const iccoa_hud_nav_t *nav) {
    (void)ctx;
    if (nav && nav->is_navigating) {
        ICCOA_LOGD(TAG, "NAV: op=%s dist=%s%s where=%s",
                   nav->operation ? nav->operation : "",
                   nav->distance ? nav->distance : "",
                   nav->distance_unit ? nav->distance_unit : "",
                   nav->where ? nav->where : "");
    }
    return ICCOA_HUD_WRITTEN;
}

int iccoa_hud_clear(iccoa_vehicle_t *ctx) {
    (void)ctx;
    return 0;
}

bool iccoa_cluster_shm_activate(iccoa_cluster_shm_t *ctx, uint64_t now_ms, bool cp) {
    (void)ctx; (void)now_ms; (void)cp;
    return false;
}
void iccoa_cluster_shm_release(iccoa_cluster_shm_t *ctx) { (void)ctx; }
void iccoa_cluster_shm_begin_reconnect(iccoa_cluster_shm_t *ctx, uint64_t now_ms, uint32_t g) {
    (void)ctx; (void)now_ms; (void)g;
}
void iccoa_cluster_shm_mark_idr_requested(iccoa_cluster_shm_t *ctx) { (void)ctx; }
void iccoa_cluster_shm_seed_sps_pps(iccoa_cluster_shm_t *ctx, const uint8_t *s, size_t sl,
                                    const uint8_t *p, size_t pl) {
    (void)ctx; (void)s; (void)sl; (void)p; (void)pl;
}
void iccoa_cluster_shm_set_peer_info(iccoa_cluster_shm_t *ctx, uint8_t b,
                                     const char *model, const char *product, uint16_t v) {
    (void)ctx;
    (void)v;
    const char *m = (model && model[0]) ? model : ((product && product[0]) ? product : iccoa_brand_name(b));
    snprintf(g_peer_label, sizeof(g_peer_label), "%s", m ? m : "Xiaomi Phone");
}
void iccoa_cluster_shm_set_video_info(iccoa_cluster_shm_t *ctx, uint32_t w, uint32_t h, uint32_t fps) {
    (void)ctx; (void)w; (void)h; (void)fps;
}
void iccoa_cluster_shm_tick(iccoa_cluster_shm_t *ctx, uint64_t now_ms, bool cp) {
    (void)ctx; (void)now_ms; (void)cp;
}
int iccoa_cluster_shm_feed_bytes(iccoa_cluster_shm_t *ctx, const uint8_t *d, size_t l) {
    (void)ctx; (void)d; (void)l;
    return 0;
}
int iccoa_cluster_shm_flush_au(iccoa_cluster_shm_t *ctx) { (void)ctx; return 0; }
bool iccoa_cluster_shm_is_active(const iccoa_cluster_shm_t *ctx) { (void)ctx; return false; }
bool iccoa_cluster_shm_keep_video_in_bg_active(const iccoa_cluster_shm_t *ctx) { (void)ctx; return false; }
void iccoa_cluster_shm_get_stats(const iccoa_cluster_shm_t *ctx, iccoa_cluster_shm_stats_t *out) {
    (void)ctx;
    if (out) memset(out, 0, sizeof(*out));
}

bool iccoa_wifi_ap_should_yield(iccoa_wifi_ap_t *ap, uint32_t *out_mask) {
    (void)ap;
    if (out_mask) *out_mask = 0u;
    return false;
}
