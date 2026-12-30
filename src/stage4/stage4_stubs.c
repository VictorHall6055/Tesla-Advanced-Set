#include "iccoa_audio.h"
#include "iccoa_cluster_shm.h"
#include "iccoa_common.h"
#include "iccoa_nvdec.h"
#include "iccoa_vehicle.h"
#include "iccoa_wifi_ap.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TAG "STAGE4_STUB"

/* ---- Stage 4A NVDEC Probe Stub (logs SPS/PPS/IDR NAL units without GL/VAAPI yet) ---- */
struct iccoa_nvdec {
    iccoa_nvdec_stats_t st;
    uint8_t             sps[ICCOA_NVDEC_MAX_SPS_LEN];
    size_t              sps_len;
    uint8_t             pps[ICCOA_NVDEC_MAX_PPS_LEN];
    size_t              pps_len;
    uint64_t            idr_count;
    uint64_t            slice_count;
};

iccoa_nvdec_t *iccoa_nvdec_create(const iccoa_nvdec_config_t *cfg) {
    iccoa_nvdec_t *ctx = (iccoa_nvdec_t *)calloc(1, sizeof(*ctx));
    if (!ctx) return NULL;
    ctx->st.win_w = cfg && cfg->win_w > 0 ? cfg->win_w : 1180;
    ctx->st.win_h = cfg && cfg->win_h > 0 ? cfg->win_h : 1020;
    return ctx;
}

void iccoa_nvdec_destroy(iccoa_nvdec_t *ctx) { free(ctx); }
int  iccoa_nvdec_claim(iccoa_nvdec_t *ctx)   { if (ctx) ctx->st.claimed = 1; return 0; }
void iccoa_nvdec_release(iccoa_nvdec_t *ctx) { if (ctx) ctx->st.claimed = 0; }
void iccoa_nvdec_set_hidden(iccoa_nvdec_t *ctx, int hidden) { if (ctx) ctx->st.hidden = hidden; }

static void scan_annexb_nals(iccoa_nvdec_t *ctx, const uint8_t *data, size_t len) {
    for (size_t i = 0; i + 3u < len; i++) {
        size_t sc = 0;
        if (i + 4u < len && data[i] == 0 && data[i+1] == 0 && data[i+2] == 0 && data[i+3] == 1) {
            sc = 4;
        } else if (data[i] == 0 && data[i+1] == 0 && data[i+2] == 1) {
            sc = 3;
        }
        if (!sc) continue;

        size_t nal_start = i + sc;
        size_t nal_end = len;
        for (size_t j = nal_start; j + 2u < len; j++) {
            if (data[j] == 0 && data[j+1] == 0 && (data[j+2] == 1 || (j + 3u < len && data[j+2] == 0 && data[j+3] == 1))) {
                nal_end = j;
                break;
            }
        }
        if (nal_start < nal_end) {
            uint8_t ntype = data[nal_start] & 0x1Fu;
            size_t nlen = nal_end - nal_start;
            if (ntype == 7u && nlen <= sizeof(ctx->sps)) {
                memcpy(ctx->sps, data + nal_start, nlen);
                ctx->sps_len = nlen;
                ctx->st.cached_sps_len = nlen;
                ctx->st.sps_updates++;
                uint32_t w = 0, h = 0;
                (void)iccoa_cluster_parse_sps_dimensions(data + nal_start, nlen, &w, &h);
                ctx->st.dec_w = (int)w;
                ctx->st.dec_h = (int)h;
                ICCOA_LOGI(TAG, "VIDEO SPS(7): %u B updates=%llu parsed=%ux%u",
                           (unsigned)nlen, (unsigned long long)ctx->st.sps_updates,
                           (unsigned)w, (unsigned)h);
            } else if (ntype == 8u && nlen <= sizeof(ctx->pps)) {
                memcpy(ctx->pps, data + nal_start, nlen);
                ctx->pps_len = nlen;
                ctx->st.cached_pps_len = nlen;
                ctx->st.pps_updates++;
                ICCOA_LOGI(TAG, "VIDEO PPS(8): %u B updates=%llu",
                           (unsigned)nlen, (unsigned long long)ctx->st.pps_updates);
            } else if (ntype == 5u) {
                ctx->idr_count++;
                ctx->st.frames_decoded++;
                ctx->st.frames_displayed++;
                if (ctx->idr_count <= 3u || (ctx->idr_count % 10u) == 0u) {
                    ICCOA_LOGI(TAG, "VIDEO IDR(5) #%llu: %u B (total=%llu B)",
                               (unsigned long long)ctx->idr_count, (unsigned)nlen,
                               (unsigned long long)ctx->st.bytes_fed);
                }
            } else if (ntype == 1u) {
                ctx->slice_count++;
                ctx->st.frames_decoded++;
                ctx->st.frames_displayed++;
            }
        }
        i = nal_end - 1u;
    }
}

int iccoa_nvdec_feed_stream(iccoa_nvdec_t *ctx, const uint8_t *data, size_t len) {
    if (!ctx || !data || len == 0u) return 0;
    ctx->st.stream_calls++;
    ctx->st.bytes_fed += len;
    scan_annexb_nals(ctx, data, len);
    return 0;
}

int iccoa_nvdec_flush_aud(iccoa_nvdec_t *ctx) {
    if (ctx) ctx->st.aud_flushes++;
    return 0;
}

void iccoa_nvdec_tick(iccoa_nvdec_t *ctx) { (void)ctx; }

size_t iccoa_nvdec_get_cached_sps(const iccoa_nvdec_t *ctx, uint8_t *out, size_t cap) {
    if (!ctx || ctx->sps_len == 0u || !out || cap < ctx->sps_len) return 0u;
    memcpy(out, ctx->sps, ctx->sps_len);
    return ctx->sps_len;
}

size_t iccoa_nvdec_get_cached_pps(const iccoa_nvdec_t *ctx, uint8_t *out, size_t cap) {
    if (!ctx || ctx->pps_len == 0u || !out || cap < ctx->pps_len) return 0u;
    memcpy(out, ctx->pps, ctx->pps_len);
    return ctx->pps_len;
}

bool iccoa_nvdec_get_dst_rect(const iccoa_nvdec_t *ctx, int *x, int *y, int *w, int *h) {
    if (!ctx) return false;
    if (x) *x = 0;
    if (y) *y = 0;
    if (w) *w = ctx->st.win_w;
    if (h) *h = ctx->st.win_h;
    return true;
}

void iccoa_nvdec_get_stats(const iccoa_nvdec_t *ctx, iccoa_nvdec_stats_t *out) {
    if (!out) return;
    if (!ctx) { memset(out, 0, sizeof(*out)); return; }
    *out = ctx->st;
}

/* Minimal Exp-Golomb SPS width/height parser (Annex-B NAL starting at 0x67) */
static uint32_t bs_read_bit(const uint8_t *b, size_t bits, size_t *pos) {
    if (*pos >= bits) return 0u;
    uint32_t v = (b[*pos >> 3] >> (7u - (*pos & 7u))) & 1u;
    (*pos)++;
    return v;
}
static uint32_t bs_read_bits(const uint8_t *b, size_t bits, size_t *pos, int n) {
    uint32_t v = 0u;
    for (int i = 0; i < n; i++) v = (v << 1) | bs_read_bit(b, bits, pos);
    return v;
}
static uint32_t bs_read_ue(const uint8_t *b, size_t bits, size_t *pos) {
    int lz = 0;
    while (*pos < bits && bs_read_bit(b, bits, pos) == 0u && lz < 31) lz++;
    return (lz == 0) ? 0u : ((1u << lz) - 1u + bs_read_bits(b, bits, pos, lz));
}
static int32_t bs_read_se(const uint8_t *b, size_t bits, size_t *pos) {
    uint32_t u = bs_read_ue(b, bits, pos);
    return (u & 1u) ? (int32_t)((u + 1u) >> 1) : -(int32_t)(u >> 1);
}

bool iccoa_cluster_parse_sps_dimensions(const uint8_t *sps_nal, size_t len,
                                        uint32_t *out_w, uint32_t *out_h) {
    if (!sps_nal || len < 5u || (sps_nal[0] & 0x1Fu) != 7u) return false;
    uint8_t rbsp[256];
    size_t rlen = 0;
    for (size_t i = 1; i < len && rlen < sizeof(rbsp); i++) {
        if (i >= 3u && sps_nal[i] == 3u && sps_nal[i-1] == 0u && sps_nal[i-2] == 0u) {
            continue;
        }
        rbsp[rlen++] = sps_nal[i];
    }
    size_t bits = rlen * 8u, pos = 0;
    uint32_t profile_idc = bs_read_bits(rbsp, bits, &pos, 8);
    (void)bs_read_bits(rbsp, bits, &pos, 8); /* constraint flags */
    (void)bs_read_bits(rbsp, bits, &pos, 8); /* level_idc */
    (void)bs_read_ue(rbsp, bits, &pos);      /* seq_parameter_set_id */
    uint32_t chroma = 1u;
    if (profile_idc == 100u || profile_idc == 110u || profile_idc == 122u ||
        profile_idc == 244u || profile_idc == 44u || profile_idc == 83u ||
        profile_idc == 86u || profile_idc == 118u || profile_idc == 128u ||
        profile_idc == 138u || profile_idc == 139u || profile_idc == 134u) {
        chroma = bs_read_ue(rbsp, bits, &pos);
        if (chroma == 3u) (void)bs_read_bit(rbsp, bits, &pos);
        (void)bs_read_ue(rbsp, bits, &pos);
        (void)bs_read_ue(rbsp, bits, &pos);
        (void)bs_read_bit(rbsp, bits, &pos);
        if (bs_read_bit(rbsp, bits, &pos)) {
            int cnt = (chroma != 3u) ? 8 : 12;
            for (int k = 0; k < cnt; k++) {
                if (bs_read_bit(rbsp, bits, &pos)) {
                    int sz = (k < 6) ? 16 : 64;
                    int last = 8, next = 8;
                    for (int s = 0; s < sz; s++) {
                        if (next != 0) next = (last + bs_read_se(rbsp, bits, &pos) + 256) % 256;
                        last = (next == 0) ? last : next;
                    }
                }
            }
        }
    }
    (void)bs_read_ue(rbsp, bits, &pos); /* log2_max_frame_num_minus4 */
    uint32_t poc = bs_read_ue(rbsp, bits, &pos);
    if (poc == 0u) {
        (void)bs_read_ue(rbsp, bits, &pos);
    } else if (poc == 1u) {
        (void)bs_read_bit(rbsp, bits, &pos);
        (void)bs_read_se(rbsp, bits, &pos);
        (void)bs_read_se(rbsp, bits, &pos);
        uint32_t nref = bs_read_ue(rbsp, bits, &pos);
        for (uint32_t k = 0; k < nref && k < 256u; k++) (void)bs_read_se(rbsp, bits, &pos);
    }
    (void)bs_read_ue(rbsp, bits, &pos); /* max_num_ref_frames */
    (void)bs_read_bit(rbsp, bits, &pos);
    uint32_t mb_w = bs_read_ue(rbsp, bits, &pos) + 1u;
    uint32_t mb_h = bs_read_ue(rbsp, bits, &pos) + 1u;
    uint32_t mbs_only = bs_read_bit(rbsp, bits, &pos);
    if (!mbs_only) (void)bs_read_bit(rbsp, bits, &pos);
    (void)bs_read_bit(rbsp, bits, &pos);
    uint32_t cw_l = 0, cw_r = 0, cw_t = 0, cw_b = 0;
    if (bs_read_bit(rbsp, bits, &pos)) {
        cw_l = bs_read_ue(rbsp, bits, &pos);
        cw_r = bs_read_ue(rbsp, bits, &pos);
        cw_t = bs_read_ue(rbsp, bits, &pos);
        cw_b = bs_read_ue(rbsp, bits, &pos);
    }
    uint32_t crop_ux = (chroma == 0u) ? 1u : ((chroma == 3u) ? 1u : 2u);
    uint32_t crop_uy = (chroma == 1u) ? (2u * (2u - mbs_only)) : (2u - mbs_only);
    uint32_t w = mb_w * 16u - (cw_l + cw_r) * crop_ux;
    uint32_t h = (2u - mbs_only) * mb_h * 16u - (cw_t + cw_b) * crop_uy;
    if (pos > bits || w == 0u || h == 0u || w > 8192u || h > 8192u) return false;
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    return true;
}

/* ---- Stage 4A Audio Probe Stub ---- */
struct iccoa_audio {
    iccoa_audio_stats_t             st;
    iccoa_audio_silence_telemetry_t tel;
    uint64_t                        media_pushes;
};

iccoa_audio_t *iccoa_audio_create(const iccoa_audio_config_t *cfg) {
    (void)cfg;
    iccoa_audio_t *ctx = (iccoa_audio_t *)calloc(1, sizeof(*ctx));
    if (!ctx) return NULL;
    ctx->st.alsa_ready = 1;
    ctx->st.focus_held = 1;
    ctx->st.active_conn = 167;
    ctx->tel.focus_want = 1;
    ctx->tel.focus_held = 1;
    ctx->tel.active_conn = 167;
    return ctx;
}

void iccoa_audio_destroy(iccoa_audio_t *ctx) { free(ctx); }

int iccoa_audio_feed_wfd_adts(iccoa_audio_t *ctx, const uint8_t *adts_frame, size_t len) {
    if (!ctx || !adts_frame || len == 0u) return 0;
    ctx->tel.music_aac_rx_count++;
    ctx->tel.music_frames_in++;
    ctx->tel.music_non_zero_frames++;
    ctx->tel.music_non_zero_ms = iccoa_monotonic_ms();
    ctx->tel.last_music_rx_ms = ctx->tel.music_non_zero_ms;
    ctx->tel.recent_peak = 2048;
    if (ctx->tel.music_aac_rx_count <= 3u || (ctx->tel.music_aac_rx_count % 100u) == 0u) {
        ICCOA_LOGI(TAG, "AUDIO WFD ADTS #%llu: %u B",
                   (unsigned long long)ctx->tel.music_aac_rx_count, (unsigned)len);
    }
    return 1024;
}

int iccoa_audio_push_media_pcm(iccoa_audio_t *ctx, iccoa_audio_stream_type_t stream_type,
                               int sample_rate, int channels,
                               const int16_t *pcm, size_t num_frames) {
    if (!ctx || !pcm) return 0;
    ctx->media_pushes++;
    ctx->tel.music_frames_in++;
    ctx->tel.music_non_zero_frames++;
    ctx->tel.music_non_zero_ms = iccoa_monotonic_ms();
    ctx->tel.last_music_rx_ms = ctx->tel.music_non_zero_ms;
    ctx->tel.recent_peak = 2048;
    if (ctx->media_pushes <= 5u || (ctx->media_pushes % 50u) == 0u) {
        ICCOA_LOGI(TAG, "AUDIO MEDIA PCM #%llu: type=%d rate=%d ch=%d frames=%u",
                   (unsigned long long)ctx->media_pushes, (int)stream_type,
                   sample_rate, channels, (unsigned)num_frames);
    }
    return (int)num_frames;
}

int iccoa_audio_push_media_adts(iccoa_audio_t *ctx, iccoa_audio_stream_type_t stream_type,
                                const uint8_t *adts_frame, size_t len) {
    (void)adts_frame;
    if (!ctx) return 0;
    ctx->media_pushes++;
    ctx->tel.music_aac_rx_count++;
    ctx->tel.music_frames_in++;
    ctx->tel.music_non_zero_frames++;
    ctx->tel.music_non_zero_ms = iccoa_monotonic_ms();
    ctx->tel.last_music_rx_ms = ctx->tel.music_non_zero_ms;
    ctx->tel.recent_peak = 2048;
    if (ctx->media_pushes <= 5u || (ctx->media_pushes % 50u) == 0u) {
        ICCOA_LOGI(TAG, "AUDIO MEDIA ADTS #%llu: type=%d %u B",
                   (unsigned long long)ctx->media_pushes, (int)stream_type, (unsigned)len);
    }
    return 1024;
}

void iccoa_audio_set_stream_state(iccoa_audio_t *ctx, iccoa_audio_stream_type_t st, bool playing) {
    ICCOA_LOGI(TAG, "AUDIO stream_state type=%d playing=%d", (int)st, playing ? 1 : 0);
    (void)ctx;
}
void iccoa_audio_flush(iccoa_audio_t *ctx) { (void)ctx; }
void iccoa_audio_focus_begin(iccoa_audio_t *ctx) { (void)ctx; }
void iccoa_audio_focus_end(iccoa_audio_t *ctx) { (void)ctx; }
void iccoa_audio_focus_reacquire(iccoa_audio_t *ctx, int cur) { (void)ctx; (void)cur; }
void iccoa_audio_reset_primary_route(iccoa_audio_t *ctx) { (void)ctx; }
void iccoa_audio_release_sync(iccoa_audio_t *ctx) { (void)ctx; }
void iccoa_audio_set_user_muted(iccoa_audio_t *ctx, bool muted) { if (ctx) ctx->tel.muted = muted ? 1 : 0; }
void iccoa_audio_on_vehicle_audio_state(iccoa_audio_t *ctx, int ac, int aec) { (void)ctx; (void)ac; (void)aec; }
void iccoa_audio_set_call_session_active(iccoa_audio_t *ctx, bool a) { (void)ctx; (void)a; }
void iccoa_audio_on_call_connected(iccoa_audio_t *ctx) { (void)ctx; }
void iccoa_audio_on_call_ended(iccoa_audio_t *ctx) { (void)ctx; }
void iccoa_audio_session_hfp_yield(iccoa_audio_t *ctx) { (void)ctx; }
void iccoa_audio_session_hfp_restore(iccoa_audio_t *ctx) { (void)ctx; }
void iccoa_audio_tick(iccoa_audio_t *ctx, uint64_t now_ms) { (void)ctx; (void)now_ms; }
void iccoa_audio_set_phone_call_active(iccoa_audio_t *ctx, bool a) { if (ctx) ctx->tel.phone_call_active = a ? 1 : 0; }
bool iccoa_audio_is_phone_call_active(const iccoa_audio_t *ctx) { return ctx ? (ctx->tel.phone_call_active != 0) : false; }
int  iccoa_audio_mic_start(iccoa_audio_t *ctx, int sr, int ch, iccoa_audio_mic_cb_t cb, void *u) {
    ICCOA_LOGI(TAG, "AUDIO mic_start(sr=%d ch=%d) [probe no-op]", sr, ch);
    (void)ctx; (void)cb; (void)u;
    return 0;
}
void iccoa_audio_mic_stop(iccoa_audio_t *ctx) { (void)ctx; }
void iccoa_audio_get_stats(iccoa_audio_t *ctx, iccoa_audio_stats_t *out) {
    if (!out) return;
    if (!ctx) { memset(out, 0, sizeof(*out)); return; }
    *out = ctx->st;
}
void iccoa_audio_get_silence_telemetry(iccoa_audio_t *ctx, iccoa_audio_silence_telemetry_t *out) {
    if (!out) return;
    if (!ctx) { memset(out, 0, sizeof(*out)); return; }
    *out = ctx->tel;
}
void iccoa_audio_clear_recent_peak(iccoa_audio_t *ctx) { (void)ctx; }
void iccoa_audio_wd_record_l2(iccoa_audio_t *ctx, uint64_t now_ms) {
    if (ctx) { ctx->tel.wd_l2_consecutive++; ctx->tel.wd_last_l2_ms = now_ms; }
}
void iccoa_audio_wd_reset_l2_failures(iccoa_audio_t *ctx) {
    if (ctx) ctx->tel.wd_l2_consecutive = 0u;
}

/* ---- Stage 4A Vehicle / HUD / Cluster / WiFi Stubs ---- */
bool iccoa_vehicle_is_carplay_active(iccoa_vehicle_t *ctx) { (void)ctx; return false; }
void iccoa_vehicle_reset_raw2_track(void) {}
void iccoa_vehicle_expand_raw2(int rx, int ry, int16_t p1, int16_t p2,
                               int cw, int ch, float ds,
                               int *x0, int *y0, int *x1, int *y1) {
    (void)p1; (void)p2; (void)cw; (void)ch; (void)ds;
    if (x0) *x0 = rx;
    if (y0) *y0 = ry;
    if (x1) *x1 = rx;
    if (y1) *y1 = ry;
}
int iccoa_hud_update_nav(iccoa_vehicle_t *ctx, const iccoa_hud_nav_t *nav) {
    (void)ctx;
    if (nav) {
        ICCOA_LOGI(TAG, "NAV HUD: active=%d op=%s dist=%s%s where=%s",
                   nav->is_navigating ? 1 : 0,
                   nav->operation ? nav->operation : "",
                   nav->distance ? nav->distance : "",
                   nav->distance_unit ? nav->distance_unit : "",
                   nav->where ? nav->where : "");
    }
    return ICCOA_HUD_WRITTEN;
}
int iccoa_hud_clear(iccoa_vehicle_t *ctx) { (void)ctx; return 0; }

bool iccoa_cluster_shm_activate(iccoa_cluster_shm_t *ctx, uint64_t now_ms, bool cp) {
    (void)ctx; (void)now_ms; (void)cp; return false;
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
                                     const char *m, const char *pn, uint16_t v) {
    (void)ctx; (void)b; (void)m; (void)pn; (void)v;
}
void iccoa_cluster_shm_set_video_info(iccoa_cluster_shm_t *ctx, uint32_t w, uint32_t h, uint32_t fps) {
    (void)ctx; (void)w; (void)h; (void)fps;
}
void iccoa_cluster_shm_tick(iccoa_cluster_shm_t *ctx, uint64_t now_ms, bool cp) {
    (void)ctx; (void)now_ms; (void)cp;
}
int  iccoa_cluster_shm_feed_bytes(iccoa_cluster_shm_t *ctx, const uint8_t *d, size_t l) {
    (void)ctx; (void)d; (void)l; return 0;
}
int  iccoa_cluster_shm_flush_au(iccoa_cluster_shm_t *ctx) { (void)ctx; return 0; }
bool iccoa_cluster_shm_is_active(const iccoa_cluster_shm_t *ctx) { (void)ctx; return false; }
bool iccoa_cluster_shm_keep_video_in_bg_active(const iccoa_cluster_shm_t *ctx) { (void)ctx; return false; }
void iccoa_cluster_shm_get_stats(const iccoa_cluster_shm_t *ctx, iccoa_cluster_shm_stats_t *out) {
    (void)ctx; if (out) memset(out, 0, sizeof(*out));
}

bool iccoa_wifi_ap_should_yield(iccoa_wifi_ap_t *ap, uint32_t *out_mask) {
    (void)ap;
    if (out_mask) *out_mask = 0u;
    return false;
}
