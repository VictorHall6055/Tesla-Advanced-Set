#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "carwith_alsa.h"
#include "iccoa_common.h"
#include "neaacdec.h"

#include <alsa/asoundlib.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>

#define TAG "ALSA"

#define CW_ALSA_RATE          48000u
#define CW_ALSA_CHANNELS      2u
#define CW_ALSA_PERIOD_FRAMES 960u   /* 20ms @ 48kHz */
#define CW_ALSA_BUFFER_FRAMES 7680u  /* 160ms @ 48kHz */
#define CW_ALSA_PREBUF_MUSIC  2400u  /* 50ms low-latency smooth startup prefill */
#define CW_ALSA_PREBUF_MAX_MS 70u
#define CW_ALSA_IDLE_DROP_MS  800u   /* Ride through brief 5GHz RF hiccups without hard-dropping dmix */

typedef struct {
    int16_t samples[ICCOA_AUDIO_RING_CAP_FRAMES * 2u];
    size_t  head;
    size_t  tail;
    size_t  used;
} cw_pcm_bus_t;

typedef struct {
    int      last_rate;
    int      has_prev;
    int16_t  prev_l;
    int16_t  prev_r;
    uint32_t phase_num;
} cw_resamp_t;

typedef struct {
    NeAACDecHandle dec;
    int            inited;
    int            sample_rate;
    int            channels;
    int            err_streak;
} cw_aac_dec_t;

struct iccoa_audio {
    pthread_mutex_t dec_mx; /* Strict lock order: dec_mx -> mx */
    pthread_mutex_t mx;
    pthread_cond_t  cv;

    char            dev_name[64];
    int             start_worker;
    int             stop_worker;
    int             worker_started;
    pthread_t       worker;

    cw_aac_dec_t    wfd_aac;
    cw_aac_dec_t    media_aac;

    cw_resamp_t     music_rs;
    cw_resamp_t     voice_rs;
    cw_resamp_t     ring_rs;
    cw_resamp_t     prompt_rs;

    cw_pcm_bus_t    music_bus;
    cw_pcm_bus_t    voice_bus;
    cw_pcm_bus_t    ring_bus;
    cw_pcm_bus_t    prompt_bus;

    int             wireless_mode;
    volatile int    volume_0_100;
    volatile int    mute;
    int             mic_duck_q8;

    int             focus_want;
    int             phone_call_active;
    int             call_session_active;
    int             user_muted;
    int             overlay_hint_mask;
    int             call_stream_active_mask;
    int             overlay_hold_frames;
    int             overlay_ducking_active;
    uint64_t        last_call_pcm_ms;
    int             has_call_pcm;
    int             flush_req;

    int             alsa_ready;
    int             last_peak_abs;
    int             window_peak_abs;
    int             recent_music_peak;

    iccoa_audio_stats_t             st;
    iccoa_audio_silence_telemetry_t tel;
};

static inline int16_t clamp_s16(int32_t v, uint64_t *clips) {
    if (v > 32767) { if (clips) (*clips)++; return 32767; }
    if (v < -32768) { if (clips) (*clips)++; return -32768; }
    return (int16_t)v;
}

static int compute_peak(const int16_t *pcm, size_t n_samples) {
    int32_t pk = 0;
    for (size_t i = 0; i < n_samples; i++) {
        int32_t a = pcm[i] < 0 ? -(int32_t)pcm[i] : (int32_t)pcm[i];
        if (a > pk) pk = a;
    }
    return (int)pk;
}

static int is_overlay_stream(iccoa_audio_stream_type_t st) {
    return (st != ICCOA_AUDIO_STREAM_CAST_MUSIC);
}

static int is_call_duplex_stream(iccoa_audio_stream_type_t st) {
    return (st == ICCOA_AUDIO_STREAM_IP_CALL ||
            st == ICCOA_AUDIO_STREAM_MODEM_CALL ||
            st == ICCOA_AUDIO_STREAM_RING);
}

static void aac_close(cw_aac_dec_t *d) {
    if (d->dec) {
        NeAACDecClose(d->dec);
        d->dec = NULL;
    }
    d->inited = 0;
    d->sample_rate = 0;
    d->channels = 0;
    d->err_streak = 0;
}

static int aac_ensure_open(cw_aac_dec_t *d) {
    if (d->dec) return 0;
    d->dec = NeAACDecOpen();
    if (!d->dec) return -1;
    NeAACDecConfigurationPtr cfg = NeAACDecGetCurrentConfiguration(d->dec);
    if (cfg) {
        cfg->outputFormat = FAAD_FMT_16BIT;
        cfg->downMatrix = 1;
        cfg->dontUpSampleImplicitSBR = 0;
        NeAACDecSetConfiguration(d->dec, cfg);
    }
    return 0;
}

static int aac_decode_adts(cw_aac_dec_t *d, const uint8_t *adts, size_t len,
                           int16_t *out_pcm, size_t max_samples,
                           int *out_rate, int *out_ch) {
    if (!d || !adts || len < 7u || !out_pcm) return -1;
    if (aac_ensure_open(d) != 0) return -1;

    if (!d->inited) {
        unsigned long sr = 0;
        unsigned char ch = 0;
        long consumed = NeAACDecInit(d->dec, (unsigned char *)adts, (unsigned long)len, &sr, &ch);
        if (consumed < 0 || sr == 0 || ch == 0) {
            d->err_streak++;
            if (d->err_streak >= 3) aac_close(d);
            return -1;
        }
        d->inited = 1;
        d->sample_rate = (int)sr;
        d->channels = (int)ch;
        d->err_streak = 0;
        if ((size_t)consumed >= len) {
            if (out_rate) *out_rate = d->sample_rate;
            if (out_ch)   *out_ch   = d->channels;
            return 0;
        }
        adts += (size_t)consumed;
        len -= (size_t)consumed;
    }

    NeAACDecFrameInfo fi;
    memset(&fi, 0, sizeof(fi));
    int16_t *pcm = (int16_t *)NeAACDecDecode(d->dec, &fi, (unsigned char *)adts, (unsigned long)len);
    if (fi.error != 0) {
        d->err_streak++;
        if (d->err_streak >= 3) aac_close(d);
        return -1;
    }
    d->err_streak = 0;
    if (!pcm || fi.samples == 0) {
        if (fi.samplerate) d->sample_rate = (int)fi.samplerate;
        if (fi.channels)   d->channels = (int)fi.channels;
        if (out_rate) *out_rate = d->sample_rate;
        if (out_ch)   *out_ch   = d->channels;
        return 0;
    }

    int ch = fi.channels ? (int)fi.channels : (d->channels ? d->channels : 2);
    int sr = fi.samplerate ? (int)fi.samplerate : (d->sample_rate ? d->sample_rate : 48000);
    d->sample_rate = sr;
    d->channels = ch;

    size_t n_samp = (size_t)fi.samples;
    if (n_samp > max_samples) n_samp = max_samples;
    memcpy(out_pcm, pcm, n_samp * sizeof(int16_t));
    if (out_rate) *out_rate = sr;
    if (out_ch)   *out_ch   = ch;
    return (int)(n_samp / (size_t)ch);
}

static size_t resamp_to_48k_stereo(cw_resamp_t *rs, int src_rate, int src_ch,
                                   const int16_t *in_pcm, size_t in_frames,
                                   int16_t *out_lr, size_t out_cap_frames) {
    if (!rs || !in_pcm || !out_lr || in_frames == 0 || out_cap_frames == 0) return 0;
    if (src_rate < 8000 || src_rate > 96000) src_rate = (int)CW_ALSA_RATE;
    if (src_ch != 1 && src_ch != 2) src_ch = 2;

    if (src_rate == (int)CW_ALSA_RATE && src_ch == 2) {
        size_t copy_n = (in_frames <= out_cap_frames) ? in_frames : out_cap_frames;
        memcpy(out_lr, in_pcm, copy_n * 2u * sizeof(int16_t));
        rs->last_rate = src_rate;
        rs->prev_l = in_pcm[(in_frames - 1u) * 2u];
        rs->prev_r = in_pcm[(in_frames - 1u) * 2u + 1u];
        rs->has_prev = 1;
        rs->phase_num = 0u;
        return copy_n;
    }
    if (rs->last_rate != src_rate) {
        rs->last_rate = src_rate;
        rs->has_prev = 0;
        rs->phase_num = 0u;
    }
    if (src_rate == (int)CW_ALSA_RATE && src_ch == 1) {
        size_t copy_n = (in_frames <= out_cap_frames) ? in_frames : out_cap_frames;
        for (size_t i = 0; i < copy_n; i++) {
            out_lr[i * 2u] = in_pcm[i];
            out_lr[i * 2u + 1u] = in_pcm[i];
        }
        rs->prev_l = rs->prev_r = in_pcm[in_frames - 1u];
        rs->has_prev = 1;
        return copy_n;
    }

    const uint32_t out_rate = CW_ALSA_RATE;
    const uint32_t step_num = (uint32_t)src_rate;
    uint32_t phase = rs->phase_num;
    size_t idx = 0, out_n = 0;
    while (idx < in_frames && out_n < out_cap_frames) {
        size_t i1 = (idx + 1u < in_frames) ? (idx + 1u) : idx;
        int16_t l0 = (src_ch == 1) ? in_pcm[idx] : in_pcm[idx * 2u];
        int16_t r0 = (src_ch == 1) ? in_pcm[idx] : in_pcm[idx * 2u + 1u];
        int16_t l1 = (src_ch == 1) ? in_pcm[i1]  : in_pcm[i1 * 2u];
        int16_t r1 = (src_ch == 1) ? in_pcm[i1]  : in_pcm[i1 * 2u + 1u];

        out_lr[out_n * 2u]      = (int16_t)((int32_t)l0 + (int32_t)(((int64_t)(l1 - l0) * (int64_t)phase) / (int64_t)out_rate));
        out_lr[out_n * 2u + 1u] = (int16_t)((int32_t)r0 + (int32_t)(((int64_t)(r1 - r0) * (int64_t)phase) / (int64_t)out_rate));
        out_n++;

        phase += step_num;
        while (phase >= out_rate) {
            phase -= out_rate;
            idx++;
        }
    }
    rs->phase_num = phase;
    rs->prev_l = (src_ch == 1) ? in_pcm[in_frames - 1u] : in_pcm[(in_frames - 1u) * 2u];
    rs->prev_r = (src_ch == 1) ? in_pcm[in_frames - 1u] : in_pcm[(in_frames - 1u) * 2u + 1u];
    rs->has_prev = 1;
    return out_n;
}

static void bus_reset(cw_pcm_bus_t *b) { b->head = 0; b->tail = 0; b->used = 0; }
static void resamp_reset(cw_resamp_t *r) { memset(r, 0, sizeof(*r)); }

static void bus_push(cw_pcm_bus_t *b, const int16_t *lr, size_t frames,
                     size_t target_wm, size_t hard_max, uint64_t *ring_drops) {
    if (!b || !lr || frames == 0u) return;
    if (frames >= ICCOA_AUDIO_RING_CAP_FRAMES) {
        lr += (frames - target_wm) * 2u;
        frames = target_wm;
        bus_reset(b);
        if (ring_drops) (*ring_drops)++;
    } else if (b->used + frames > hard_max) {
        size_t keep = (target_wm > frames) ? (target_wm - frames) : 0u;
        if (b->used > keep) {
            size_t drop = b->used - keep;
            b->head = (b->head + drop) % ICCOA_AUDIO_RING_CAP_FRAMES;
            b->used -= drop;
            if (ring_drops) (*ring_drops)++;
        }
    }
    size_t first = ICCOA_AUDIO_RING_CAP_FRAMES - b->tail;
    if (first >= frames) {
        memcpy(b->samples + b->tail * 2u, lr, frames * 2u * sizeof(int16_t));
    } else {
        memcpy(b->samples + b->tail * 2u, lr, first * 2u * sizeof(int16_t));
        memcpy(b->samples, lr + first * 2u, (frames - first) * 2u * sizeof(int16_t));
    }
    b->tail = (b->tail + frames) % ICCOA_AUDIO_RING_CAP_FRAMES;
    b->used += frames;
}

static inline int bus_pop_one(cw_pcm_bus_t *b, int16_t *l, int16_t *r) {
    if (b->used == 0) { *l = 0; *r = 0; return 0; }
    size_t idx = b->head * 2u;
    *l = b->samples[idx];
    *r = b->samples[idx + 1u];
    b->head = (b->head + 1u) % ICCOA_AUDIO_RING_CAP_FRAMES;
    b->used--;
    return 1;
}

static inline void bus_drift_trim(cw_pcm_bus_t *b, size_t high_wm, uint64_t *trims) {
    if (b->used > high_wm) {
        b->head = (b->head + 1u) % ICCOA_AUDIO_RING_CAP_FRAMES;
        b->used--;
        if (trims) (*trims)++;
    }
}

static cw_pcm_bus_t *select_bus(iccoa_audio_t *ctx, iccoa_audio_stream_type_t st) {
    if (st == ICCOA_AUDIO_STREAM_CAST_MUSIC) return &ctx->music_bus;
    if (st == ICCOA_AUDIO_STREAM_IP_CALL || st == ICCOA_AUDIO_STREAM_MODEM_CALL) return &ctx->voice_bus;
    if (st == ICCOA_AUDIO_STREAM_RING) return &ctx->ring_bus;
    return &ctx->prompt_bus;
}

static cw_resamp_t *select_resamp(iccoa_audio_t *ctx, iccoa_audio_stream_type_t st) {
    if (st == ICCOA_AUDIO_STREAM_CAST_MUSIC) return &ctx->music_rs;
    if (st == ICCOA_AUDIO_STREAM_IP_CALL || st == ICCOA_AUDIO_STREAM_MODEM_CALL) return &ctx->voice_rs;
    if (st == ICCOA_AUDIO_STREAM_RING) return &ctx->ring_rs;
    return &ctx->prompt_rs;
}

static void push_pcm_resampled_unlocked(iccoa_audio_t *ctx, iccoa_audio_stream_type_t st,
                                        int sr, int ch, const int16_t *pcm, size_t frames,
                                        bool from_aac, int dec_sr, int dec_ch, int peak, uint64_t now_m) {
    int16_t lr_buf[16384 * 2];
    cw_resamp_t *rs = select_resamp(ctx, st);
    size_t out_frames = 0;

    pthread_mutex_lock(&ctx->dec_mx);
    out_frames = resamp_to_48k_stereo(rs, sr, ch, pcm, frames, lr_buf, 16384u);
    pthread_mutex_unlock(&ctx->dec_mx);
    if (out_frames == 0) return;

    pthread_mutex_lock(&ctx->mx);
    cw_pcm_bus_t *bus = select_bus(ctx, st);
    size_t target_wm = ctx->wireless_mode ? ICCOA_AUDIO_WL_TARGET_WM_FRAMES : ICCOA_AUDIO_TARGET_WM_FRAMES;
    size_t hard_max  = ctx->wireless_mode ? ICCOA_AUDIO_WL_HARD_MAX_FRAMES  : ICCOA_AUDIO_HARD_MAX_FRAMES;
    if (st != ICCOA_AUDIO_STREAM_CAST_MUSIC) {
        target_wm = ICCOA_AUDIO_TARGET_WM_FRAMES;
        hard_max  = ICCOA_AUDIO_HARD_MAX_FRAMES;
    }
    bus_push(bus, lr_buf, out_frames, target_wm, hard_max, &ctx->st.ring_drops);

    if (from_aac) {
        ctx->st.aac_frames_decoded++;
        ctx->tel.music_aac_rx_count++;
        ctx->st.aac_sample_rate = dec_sr;
        ctx->st.aac_channels = dec_ch;
    }
    if (st == ICCOA_AUDIO_STREAM_CAST_MUSIC) {
        ctx->st.music_frames_in += out_frames;
        ctx->tel.music_frames_in += out_frames;
        ctx->tel.last_music_rx_ms = now_m;
        if (peak > 0) {
            ctx->tel.music_non_zero_frames += out_frames;
            ctx->tel.music_non_zero_ms = now_m;
            if (peak > ctx->recent_music_peak) ctx->recent_music_peak = peak;
            ctx->tel.recent_peak = ctx->recent_music_peak;
        }
    } else {
        ctx->st.overlay_frames_in += out_frames;
    }
    pthread_cond_signal(&ctx->cv);
    pthread_mutex_unlock(&ctx->mx);
}

static size_t mixer_pull_locked(iccoa_audio_t *ctx, int16_t *out_stereo, size_t num_frames) {
    if (ctx->phone_call_active || ctx->mute || ctx->user_muted) {
        memset(out_stereo, 0, num_frames * 2u * sizeof(int16_t));
        ctx->overlay_ducking_active = 0;
        return num_frames;
    }

    size_t high_wm = ctx->wireless_mode ? ICCOA_AUDIO_WL_HIGH_WM_FRAMES : ICCOA_AUDIO_HIGH_WM_FRAMES;
    bus_drift_trim(&ctx->music_bus, high_wm, &ctx->st.drift_trims);
    bus_drift_trim(&ctx->voice_bus, ICCOA_AUDIO_HIGH_WM_FRAMES, &ctx->st.drift_trims);
    bus_drift_trim(&ctx->ring_bus, ICCOA_AUDIO_HIGH_WM_FRAMES, &ctx->st.drift_trims);
    bus_drift_trim(&ctx->prompt_bus, ICCOA_AUDIO_HIGH_WM_FRAMES, &ctx->st.drift_trims);

    int vol = ctx->volume_0_100;
    if (vol < 0) vol = 0;
    if (vol > 100) vol = 100;

    uint64_t now_m = iccoa_monotonic_ms();
    int call_duplex = (ctx->call_session_active || ctx->call_stream_active_mask != 0 ||
                       (ctx->has_call_pcm && now_m - ctx->last_call_pcm_ms <= ICCOA_AUDIO_CALL_DUPLEX_HOLD_MS));

    int duck_any = 0;
    int32_t peak_abs = 0;
    for (size_t i = 0; i < num_frames; i++) {
        int16_t ml = 0, mr = 0, vl = 0, vr = 0, rl = 0, rr = 0, pl = 0, pr = 0;
        (void)bus_pop_one(&ctx->music_bus, &ml, &mr);
        int hv = bus_pop_one(&ctx->voice_bus, &vl, &vr);
        int hr = bus_pop_one(&ctx->ring_bus, &rl, &rr);
        int hp = bus_pop_one(&ctx->prompt_bus, &pl, &pr);
        int hov = (hv || hr || hp);

        int duck = 0;
        if (hov || ctx->overlay_hint_mask != 0) {
            duck = 1;
            if (hov) ctx->overlay_hold_frames = 3840;
        } else if (ctx->overlay_hold_frames > 0) {
            ctx->overlay_hold_frames--;
            duck = 1;
        }

        int mg, vg, rg, pg;
        if (call_duplex) {
            mg = 0;
            vg = ICCOA_AUDIO_GAIN_CALL_OV_Q8;
            rg = ICCOA_AUDIO_GAIN_CALL_RING_Q8;
            pg = ICCOA_AUDIO_GAIN_CALL_PROMPT_Q8;
        } else {
            mg = duck ? ICCOA_AUDIO_GAIN_DUCK_Q8 : ICCOA_AUDIO_GAIN_FULL_Q8;
            vg = rg = pg = ICCOA_AUDIO_GAIN_FULL_Q8;
        }
        if (duck) { duck_any = 1; ctx->st.ducked_frames++; }

        int32_t l = (((int32_t)ml * mg) >> 8) + (((int32_t)vl * vg) >> 8)
                  + (((int32_t)rl * rg) >> 8) + (((int32_t)pl * pg) >> 8);
        int32_t r = (((int32_t)mr * mg) >> 8) + (((int32_t)vr * vg) >> 8)
                  + (((int32_t)rr * rg) >> 8) + (((int32_t)pr * pg) >> 8);
        if (vol < 100) { l = (l * vol) / 100; r = (r * vol) / 100; }

        int16_t sl = clamp_s16(l, &ctx->st.clipped_samples);
        int16_t sr = clamp_s16(r, &ctx->st.clipped_samples);
        out_stereo[i * 2u]      = sl;
        out_stereo[i * 2u + 1u] = sr;
        int32_t al = sl < 0 ? -(int32_t)sl : (int32_t)sl;
        int32_t ar = sr < 0 ? -(int32_t)sr : (int32_t)sr;
        if (al > peak_abs) peak_abs = al;
        if (ar > peak_abs) peak_abs = ar;
    }
    ctx->last_peak_abs = (int)peak_abs;
    if ((int)peak_abs > ctx->window_peak_abs) ctx->window_peak_abs = (int)peak_abs;
    ctx->overlay_ducking_active = duck_any;
    ctx->st.mixed_frames_out += num_frames;
    return num_frames;
}

static bool g_audioctl_owned = false;
static char g_audioctl_stream[32] = {0};

static const char *audioctl_stream_for_dev(const char *dev) {
    if (!dev || !dev[0]) return "chromium-app";
    if (strcmp(dev, "app_out_chromium") == 0) return "chromium-app";
    if (strcmp(dev, "app_out_media") == 0) return "mediaserver";
    if (strcmp(dev, "app_out_media1") == 0) return "browser";
    return NULL;
}

static bool audioctl_stream_is_enabled(const char *stream_name) {
    if (!stream_name || !stream_name[0]) return false;
    FILE *fp = popen("/usr/bin/audioctl stream-dump 2>/dev/null", "r");
    if (!fp) return false;
    char line[256];
    bool in_target = false;
    bool enabled = false;
    char needle[64];
    snprintf(needle, sizeof(needle), "stream: %s", stream_name);
    while (fgets(line, sizeof(line), fp)) {
        if (strncmp(line, "stream:", 7) == 0) {
            in_target = (strncmp(line, needle, strlen(needle)) == 0 &&
                         (line[strlen(needle)] == '\n' || line[strlen(needle)] == '\r' ||
                          line[strlen(needle)] == ' ' || line[strlen(needle)] == '\0'));
        } else if (in_target && strstr(line, "enabled: 1")) {
            enabled = true;
            break;
        }
    }
    pclose(fp);
    return enabled;
}

static void audioctl_ensure_cabin_async(const char *dev_name, bool force_media_source) {
    const char *sname = audioctl_stream_for_dev(dev_name);
    if (!sname) return;
    /* Run asynchronously via a single background sh so the real-time ALSA worker thread
     * NEVER blocks waiting on audioctl IPC (previously caused 200ms audio drops every 4s!). */
    char cmd[384];
    if (force_media_source) {
        snprintf(cmd, sizeof(cmd),
                 "sh -c '/usr/bin/audioctl stream-dump 2>/dev/null | grep -A 3 \"stream: %s\" | grep -q \"enabled: 1\" || "
                 "/usr/bin/audioctl stream carwith enable %s cabin >/dev/null 2>&1; "
                 "/usr/bin/audioctl status 2>/dev/null | grep \"source-select\" | grep -q \"media\" || "
                 "{ /usr/bin/audioctl source-select 0 >/dev/null 2>&1; /usr/bin/audioctl media-mute 0 >/dev/null 2>&1; }' >/dev/null 2>&1 &",
                 sname, sname);
    } else {
        snprintf(cmd, sizeof(cmd),
                 "sh -c '/usr/bin/audioctl stream-dump 2>/dev/null | grep -A 3 \"stream: %s\" | grep -q \"enabled: 1\" || "
                 "/usr/bin/audioctl stream carwith enable %s cabin >/dev/null 2>&1' >/dev/null 2>&1 &",
                 sname, sname);
    }
    (void)system(cmd);
    g_audioctl_owned = true;
    snprintf(g_audioctl_stream, sizeof(g_audioctl_stream), "%s", sname);
}

static void audioctl_release_if_owned(void) {
    if (!g_audioctl_owned || !g_audioctl_stream[0]) return;
    char cmd[160];
    snprintf(cmd, sizeof(cmd), "/usr/bin/audioctl stream carwith disable %s >/dev/null 2>&1", g_audioctl_stream);
    (void)system(cmd);
    ICCOA_LOGI(TAG, "audioctl released cabin route for '%s'", g_audioctl_stream);
    g_audioctl_owned = false;
    g_audioctl_stream[0] = '\0';
}

static snd_pcm_t *open_alsa_pcm(const char *preferred_dev, char *opened_name, size_t cap) {
    const char *candidates[3];
    int nc = 0;
    if (preferred_dev && preferred_dev[0] && strcmp(preferred_dev, "auto") != 0) {
        candidates[nc++] = preferred_dev;
    }
    candidates[nc++] = "app_out_chromium";
    candidates[nc++] = "app_out_media1";

    for (int i = 0; i < nc; i++) {
        if (i > 0 && strcmp(candidates[i], candidates[0]) == 0) continue;
        snd_pcm_t *pcm = NULL;
        int err = snd_pcm_open(&pcm, candidates[i], SND_PCM_STREAM_PLAYBACK, 0);
        if (err < 0 || !pcm) {
            ICCOA_LOGW(TAG, "snd_pcm_open(%s) failed: %s", candidates[i], snd_strerror(err));
            continue;
        }
        snd_pcm_hw_params_t *hw = NULL;
        snd_pcm_hw_params_alloca(&hw);
        snd_pcm_hw_params_any(pcm, hw);
        if (snd_pcm_hw_params_set_access(pcm, hw, SND_PCM_ACCESS_RW_INTERLEAVED) < 0 ||
            snd_pcm_hw_params_set_format(pcm, hw, SND_PCM_FORMAT_S16_LE) < 0 ||
            snd_pcm_hw_params_set_channels(pcm, hw, CW_ALSA_CHANNELS) < 0) {
            ICCOA_LOGW(TAG, "ALSA params access/fmt/ch failed on %s", candidates[i]);
            snd_pcm_close(pcm);
            continue;
        }
        unsigned int rate = CW_ALSA_RATE;
        if (snd_pcm_hw_params_set_rate_near(pcm, hw, &rate, NULL) < 0) {
            snd_pcm_close(pcm);
            continue;
        }
        snd_pcm_uframes_t period = CW_ALSA_PERIOD_FRAMES;
        snd_pcm_uframes_t buf_sz = CW_ALSA_BUFFER_FRAMES;
        (void)snd_pcm_hw_params_set_period_size_near(pcm, hw, &period, NULL);
        (void)snd_pcm_hw_params_set_buffer_size_near(pcm, hw, &buf_sz);
        err = snd_pcm_hw_params(pcm, hw);
        if (err < 0) {
            ICCOA_LOGW(TAG, "snd_pcm_hw_params(%s) failed: %s", candidates[i], snd_strerror(err));
            snd_pcm_close(pcm);
            continue;
        }
        snd_pcm_sw_params_t *sw = NULL;
        snd_pcm_sw_params_alloca(&sw);
        if (snd_pcm_sw_params_current(pcm, sw) == 0) {
            snd_pcm_uframes_t start_th = (buf_sz >= 1920u) ? 1920u : period;
            (void)snd_pcm_sw_params_set_start_threshold(pcm, sw, start_th);
            (void)snd_pcm_sw_params(pcm, sw);
        }
        (void)snd_pcm_prepare(pcm);
        audioctl_ensure_cabin_async(candidates[i], false);
        if (opened_name && cap > 0) snprintf(opened_name, cap, "%s", candidates[i]);
        ICCOA_LOGI(TAG, "Opened ALSA PCM '%s' rate=%u period=%lu buf=%lu",
                   candidates[i], rate, (unsigned long)period, (unsigned long)buf_sz);
        return pcm;
    }
    return NULL;
}

static size_t any_audio_queued_locked(const iccoa_audio_t *ctx) {
    return ctx->music_bus.used + ctx->voice_bus.used + ctx->ring_bus.used + ctx->prompt_bus.used;
}

static void *alsa_worker_fn(void *arg) {
    iccoa_audio_t *ctx = (iccoa_audio_t *)arg;
    (void)setpriority(PRIO_PROCESS, 0, -5);
    char dev_used[64] = {0};
    snd_pcm_t *pcm = open_alsa_pcm(ctx->dev_name, dev_used, sizeof(dev_used));

    pthread_mutex_lock(&ctx->mx);
    ctx->alsa_ready = (pcm != NULL) ? 1 : 0;
    ctx->st.alsa_ready = ctx->alsa_ready;
    pthread_mutex_unlock(&ctx->mx);

    int16_t period_buf[CW_ALSA_PERIOD_FRAMES * CW_ALSA_CHANNELS];
    bool streaming_active = false;
    bool route_checked_for_stream = false;
    uint64_t last_data_ms = 0;
    uint64_t wait_start_ms = 0;
    uint64_t last_route_check_ms = 0;

    for (;;) {
        bool need_route_ensure = false;
        pthread_mutex_lock(&ctx->mx);
        for (;;) {
            if (ctx->stop_worker) break;
            if (ctx->flush_req) {
                ctx->flush_req = 0;
                streaming_active = false;
                route_checked_for_stream = false;
                wait_start_ms = 0;
                if (pcm) (void)snd_pcm_drop(pcm);
            }

            size_t total_q = any_audio_queued_locked(ctx);
            size_t ov_q = ctx->voice_bus.used + ctx->ring_bus.used + ctx->prompt_bus.used;
            if (total_q > 0u) {
                uint64_t now_m = iccoa_monotonic_ms();
                if (!streaming_active && ov_q == 0u && ctx->music_bus.used < CW_ALSA_PREBUF_MUSIC) {
                    if (wait_start_ms == 0u) wait_start_ms = now_m;
                    if (now_m - wait_start_ms < CW_ALSA_PREBUF_MAX_MS) {
                        struct timespec ts;
                        clock_gettime(CLOCK_REALTIME, &ts);
                        ts.tv_nsec += 15000000L;
                        if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
                        (void)pthread_cond_timedwait(&ctx->cv, &ctx->mx, &ts);
                        continue;
                    }
                }
                /* Only ensure audioctl source-select ONCE when real audio starts (never poll every 4s
                 * during steady playback — avoids periodic fork() / popen() stalls!). */
                if (!route_checked_for_stream && (ov_q > 0u || ctx->recent_music_peak > 32)) {
                    if (last_route_check_ms == 0u || (now_m - last_route_check_ms) >= 10000u) {
                        need_route_ensure = true;
                        last_route_check_ms = now_m;
                    }
                    route_checked_for_stream = true;
                }
                streaming_active = true;
                wait_start_ms = 0;
                last_data_ms = now_m;
                break;
            }
            if (streaming_active) {
                uint64_t now_m = iccoa_monotonic_ms();
                if (now_m - last_data_ms < CW_ALSA_IDLE_DROP_MS) {
                    break; /* Write smooth silence tail before pausing dmix */
                }
                streaming_active = false;
                route_checked_for_stream = false;
                wait_start_ms = 0;
                if (pcm) (void)snd_pcm_drop(pcm);
            }
            pthread_cond_wait(&ctx->cv, &ctx->mx);
        }

        if (ctx->stop_worker) {
            pthread_mutex_unlock(&ctx->mx);
            break;
        }
        (void)mixer_pull_locked(ctx, period_buf, CW_ALSA_PERIOD_FRAMES);
        pthread_mutex_unlock(&ctx->mx);

        if (need_route_ensure && dev_used[0]) {
            audioctl_ensure_cabin_async(dev_used, true);
        }

        if (!pcm) {
            struct timespec ts = {0, 20000000L};
            nanosleep(&ts, NULL);
            continue;
        }

        if (snd_pcm_state(pcm) == SND_PCM_STATE_SETUP) {
            (void)snd_pcm_prepare(pcm);
        }
        const uint8_t *ptr = (const uint8_t *)period_buf;
        size_t rem = CW_ALSA_PERIOD_FRAMES;
        while (rem > 0) {
            snd_pcm_sframes_t n = snd_pcm_writei(pcm, ptr, rem);
            if (n < 0) {
                if ((int)n == -EAGAIN) {
                    snd_pcm_wait(pcm, 20);
                    continue;
                }
                if ((int)n == -EPIPE || (int)n == -ESTRPIPE) {
                    pthread_mutex_lock(&ctx->mx);
                    ctx->st.underruns++;
                    pthread_mutex_unlock(&ctx->mx);
                    if (snd_pcm_recover(pcm, (int)n, 1) < 0) {
                        (void)snd_pcm_prepare(pcm);
                        break;
                    }
                    continue;
                }
                pthread_mutex_lock(&ctx->mx);
                ctx->st.write_errors++;
                pthread_mutex_unlock(&ctx->mx);
                break;
            }
            ptr += (size_t)n * CW_ALSA_CHANNELS * sizeof(int16_t);
            rem -= (size_t)n;
            pthread_mutex_lock(&ctx->mx);
            ctx->st.pcm_bytes_written += (uint64_t)n * CW_ALSA_CHANNELS * sizeof(int16_t);
            pthread_mutex_unlock(&ctx->mx);
        }
    }

    if (pcm) {
        (void)snd_pcm_drop(pcm);
        (void)snd_pcm_close(pcm);
    }
    audioctl_release_if_owned();
    return NULL;
}

iccoa_audio_t *iccoa_audio_create(const iccoa_audio_config_t *cfg) {
    iccoa_audio_t *ctx = (iccoa_audio_t *)calloc(1, sizeof(*ctx));
    if (!ctx) return NULL;
    pthread_mutex_init(&ctx->dec_mx, NULL);
    pthread_mutex_init(&ctx->mx, NULL);
    pthread_cond_init(&ctx->cv, NULL);

    ctx->volume_0_100 = 100;
    ctx->focus_want = 1;
    ctx->st.focus_held = 1;
    ctx->st.active_conn = 167;
    ctx->tel.focus_want = 1;
    ctx->tel.focus_held = 1;
    ctx->tel.active_conn = 167;

    const char *env_dev = getenv("CARWITH_ALSA_DEV");
    if (env_dev && env_dev[0]) {
        snprintf(ctx->dev_name, sizeof(ctx->dev_name), "%s", env_dev);
    } else if (cfg && cfg->playback_dev && cfg->playback_dev[0]) {
        snprintf(ctx->dev_name, sizeof(ctx->dev_name), "%s", cfg->playback_dev);
    } else {
        snprintf(ctx->dev_name, sizeof(ctx->dev_name), "app_out_chromium");
    }

    ctx->start_worker = (cfg == NULL || cfg->start_worker != 0) ? 1 : 0;
    if (ctx->start_worker) {
        if (pthread_create(&ctx->worker, NULL, alsa_worker_fn, ctx) == 0) {
            ctx->worker_started = 1;
        }
    }
    return ctx;
}

void iccoa_audio_destroy(iccoa_audio_t *ctx) {
    if (!ctx) return;
    pthread_mutex_lock(&ctx->mx);
    ctx->stop_worker = 1;
    pthread_cond_broadcast(&ctx->cv);
    pthread_mutex_unlock(&ctx->mx);
    if (ctx->worker_started) {
        (void)pthread_join(ctx->worker, NULL);
    }
    aac_close(&ctx->wfd_aac);
    aac_close(&ctx->media_aac);
    pthread_cond_destroy(&ctx->cv);
    pthread_mutex_destroy(&ctx->mx);
    pthread_mutex_destroy(&ctx->dec_mx);
    free(ctx);
}

int iccoa_audio_feed_wfd_adts(iccoa_audio_t *ctx, const uint8_t *adts_frame, size_t len) {
    if (!ctx || !adts_frame || len < 7u) return -1;
    int16_t pcm_buf[8192];
    int sr = 0, ch = 0;
    uint64_t now_m = iccoa_monotonic_ms();

    pthread_mutex_lock(&ctx->mx);
    bool gated = (!ctx->focus_want || ctx->phone_call_active);
    if (gated) ctx->st.gated_drops++;
    pthread_mutex_unlock(&ctx->mx);
    if (gated) return 0;

    pthread_mutex_lock(&ctx->dec_mx);
    int frames = aac_decode_adts(&ctx->wfd_aac, adts_frame, len, pcm_buf, 8192u, &sr, &ch);
    int dec_sr = ctx->wfd_aac.sample_rate;
    int dec_ch = ctx->wfd_aac.channels;
    pthread_mutex_unlock(&ctx->dec_mx);
    if (frames > 0 && ctx->st.aac_frames_decoded == 0u) {
        ICCOA_LOGI(TAG, "First WFD AAC frame decoded: sr=%d ch=%d frames=%d (routing to %s)",
                   sr > 0 ? sr : dec_sr, ch > 0 ? ch : dec_ch, frames, ctx->dev_name);
    }
    if (frames < 0) {
        pthread_mutex_lock(&ctx->mx);
        ctx->st.aac_decode_errors++;
        pthread_mutex_unlock(&ctx->mx);
        return -1;
    }
    if (frames > 0) {
        int peak = compute_peak(pcm_buf, (size_t)frames * (size_t)(ch > 0 ? ch : 2));
        push_pcm_resampled_unlocked(ctx, ICCOA_AUDIO_STREAM_CAST_MUSIC,
                                    sr, ch, pcm_buf, (size_t)frames, true, dec_sr, dec_ch, peak, now_m);
    }
    return frames;
}

int iccoa_audio_push_media_pcm(iccoa_audio_t *ctx, iccoa_audio_stream_type_t stream_type,
                               int sample_rate, int channels, const int16_t *pcm, size_t num_frames) {
    if (!ctx || !pcm || num_frames == 0u) return 0;
    uint64_t now_m = iccoa_monotonic_ms();
    int ch_eff = (channels == 1) ? 1 : 2;
    int peak = compute_peak(pcm, num_frames * (size_t)ch_eff);

    pthread_mutex_lock(&ctx->mx);
    if (is_call_duplex_stream(stream_type)) {
        ctx->has_call_pcm = 1;
        ctx->last_call_pcm_ms = now_m;
    }
    bool gated = (!ctx->focus_want && !(is_call_duplex_stream(stream_type) && ctx->call_session_active));
    if (gated) ctx->st.gated_drops++;
    pthread_mutex_unlock(&ctx->mx);
    if (gated) return 0;

    push_pcm_resampled_unlocked(ctx, stream_type, sample_rate, ch_eff, pcm, num_frames,
                                false, 0, 0, peak, now_m);
    return (int)num_frames;
}

int iccoa_audio_push_media_adts(iccoa_audio_t *ctx, iccoa_audio_stream_type_t stream_type,
                                const uint8_t *adts_frame, size_t len) {
    if (!ctx || !adts_frame || len < 7u) return -1;
    int16_t pcm_buf[8192];
    int sr = 0, ch = 0;
    uint64_t now_m = iccoa_monotonic_ms();

    cw_aac_dec_t *dec = is_overlay_stream(stream_type) ? &ctx->media_aac : &ctx->wfd_aac;
    pthread_mutex_lock(&ctx->dec_mx);
    int frames = aac_decode_adts(dec, adts_frame, len, pcm_buf, 8192u, &sr, &ch);
    int dec_sr = dec->sample_rate;
    int dec_ch = dec->channels;
    pthread_mutex_unlock(&ctx->dec_mx);
    if (frames < 0) {
        pthread_mutex_lock(&ctx->mx);
        ctx->st.aac_decode_errors++;
        pthread_mutex_unlock(&ctx->mx);
        return -1;
    }
    if (frames > 0) {
        int peak = compute_peak(pcm_buf, (size_t)frames * (size_t)(ch > 0 ? ch : 2));
        pthread_mutex_lock(&ctx->mx);
        if (is_call_duplex_stream(stream_type)) {
            ctx->has_call_pcm = 1;
            ctx->last_call_pcm_ms = now_m;
        }
        pthread_mutex_unlock(&ctx->mx);
        push_pcm_resampled_unlocked(ctx, stream_type, sr, ch, pcm_buf, (size_t)frames,
                                    true, dec_sr, dec_ch, peak, now_m);
    }
    return frames;
}

void iccoa_audio_set_stream_state(iccoa_audio_t *ctx, iccoa_audio_stream_type_t stream_type, bool playing) {
    if (!ctx) return;
    int bit = 1 << ((int)stream_type & 31);
    uint64_t now_m = iccoa_monotonic_ms();
    pthread_mutex_lock(&ctx->mx);
    if (is_overlay_stream(stream_type) && stream_type != ICCOA_AUDIO_STREAM_MICROPHONE) {
        if (playing) ctx->overlay_hint_mask |= bit;
        else         ctx->overlay_hint_mask &= ~bit;
    }
    if (is_call_duplex_stream(stream_type)) {
        if (playing) {
            ctx->call_stream_active_mask |= bit;
            ctx->has_call_pcm = 1;
            ctx->last_call_pcm_ms = now_m;
        } else {
            ctx->call_stream_active_mask &= ~bit;
        }
    }
    pthread_mutex_unlock(&ctx->mx);
}

void iccoa_audio_flush(iccoa_audio_t *ctx) {
    if (!ctx) return;
    pthread_mutex_lock(&ctx->dec_mx);
    aac_close(&ctx->wfd_aac);
    aac_close(&ctx->media_aac);
    resamp_reset(&ctx->music_rs);
    resamp_reset(&ctx->voice_rs);
    resamp_reset(&ctx->ring_rs);
    resamp_reset(&ctx->prompt_rs);

    pthread_mutex_lock(&ctx->mx);
    bus_reset(&ctx->music_bus);
    bus_reset(&ctx->voice_bus);
    bus_reset(&ctx->ring_bus);
    bus_reset(&ctx->prompt_bus);
    ctx->overlay_hold_frames = 0;
    ctx->overlay_hint_mask = 0;
    ctx->call_stream_active_mask = 0;
    ctx->has_call_pcm = 0;
    ctx->recent_music_peak = 0;
    ctx->flush_req = 1;
    pthread_cond_signal(&ctx->cv);
    pthread_mutex_unlock(&ctx->mx);
    pthread_mutex_unlock(&ctx->dec_mx);
}

size_t iccoa_audio_mixer_pull(iccoa_audio_t *ctx, int16_t *out_stereo, size_t num_frames) {
    if (!ctx || !out_stereo || num_frames == 0u) return 0u;
    pthread_mutex_lock(&ctx->mx);
    size_t n = mixer_pull_locked(ctx, out_stereo, num_frames);
    pthread_mutex_unlock(&ctx->mx);
    return n;
}

void iccoa_audio_focus_begin(iccoa_audio_t *ctx) {
    if (!ctx) return;
    pthread_mutex_lock(&ctx->mx);
    ctx->focus_want = 1;
    ctx->st.focus_held = 1;
    ctx->tel.focus_want = 1;
    ctx->tel.focus_held = 1;
    pthread_cond_signal(&ctx->cv);
    pthread_mutex_unlock(&ctx->mx);
}

void iccoa_audio_focus_end(iccoa_audio_t *ctx) {
    /* On Tesla Atom, keep focus_want=1 so CarWith music continues smoothly across
     * settings/background view transitions instead of getting permanently gated (gated_drops). */
    (void)ctx;
}

void iccoa_audio_focus_reacquire(iccoa_audio_t *ctx, int cur) { (void)cur; iccoa_audio_focus_begin(ctx); }
void iccoa_audio_reset_primary_route(iccoa_audio_t *ctx) { (void)ctx; }
void iccoa_audio_release_sync(iccoa_audio_t *ctx) { iccoa_audio_focus_end(ctx); }

void iccoa_audio_set_user_muted(iccoa_audio_t *ctx, bool muted) {
    if (!ctx) return;
    pthread_mutex_lock(&ctx->mx);
    ctx->user_muted = muted ? 1 : 0;
    ctx->tel.muted = ctx->user_muted;
    pthread_mutex_unlock(&ctx->mx);
}

void iccoa_audio_on_vehicle_audio_state(iccoa_audio_t *ctx, int ac, int aec) {
    (void)ctx; (void)ac; (void)aec;
}

void iccoa_audio_set_call_session_active(iccoa_audio_t *ctx, bool active) {
    if (!ctx) return;
    pthread_mutex_lock(&ctx->mx);
    ctx->call_session_active = active ? 1 : 0;
    pthread_mutex_unlock(&ctx->mx);
}

void iccoa_audio_on_call_connected(iccoa_audio_t *ctx) { (void)ctx; }
void iccoa_audio_on_call_ended(iccoa_audio_t *ctx) {
    if (!ctx) return;
    pthread_mutex_lock(&ctx->mx);
    ctx->call_session_active = 0;
    ctx->call_stream_active_mask = 0;
    pthread_mutex_unlock(&ctx->mx);
}
/* On Tesla Atom, iccoa_session calls hfp_yield() when CarWith video starts (originally
 * to ask VW MIB3 BT HFP to yield audio). It does NOT mean a phone call is active! */
void iccoa_audio_session_hfp_yield(iccoa_audio_t *ctx) { (void)ctx; }
void iccoa_audio_session_hfp_restore(iccoa_audio_t *ctx) { (void)ctx; }
void iccoa_audio_tick(iccoa_audio_t *ctx, uint64_t now_ms) { (void)ctx; (void)now_ms; }

void iccoa_audio_set_phone_call_active(iccoa_audio_t *ctx, bool active) {
    if (!ctx) return;
    pthread_mutex_lock(&ctx->mx);
    ctx->phone_call_active = active ? 1 : 0;
    ctx->tel.phone_call_active = ctx->phone_call_active;
    if (active) ctx->flush_req = 1;
    pthread_cond_signal(&ctx->cv);
    pthread_mutex_unlock(&ctx->mx);
}

bool iccoa_audio_is_phone_call_active(const iccoa_audio_t *ctx) {
    return ctx ? (ctx->phone_call_active != 0) : false;
}

void iccoa_audio_set_wireless_mode(iccoa_audio_t *ctx, bool wireless) {
    if (!ctx) return;
    pthread_mutex_lock(&ctx->mx);
    ctx->wireless_mode = wireless ? 1 : 0;
    pthread_mutex_unlock(&ctx->mx);
}

void iccoa_audio_set_volume(iccoa_audio_t *ctx, int vol_0_100) {
    if (!ctx) return;
    if (vol_0_100 < 0) vol_0_100 = 0;
    if (vol_0_100 > 100) vol_0_100 = 100;
    ctx->volume_0_100 = vol_0_100;
}

void iccoa_audio_set_mute(iccoa_audio_t *ctx, bool mute) {
    if (ctx) ctx->mute = mute ? 1 : 0;
}

int iccoa_audio_mic_start(iccoa_audio_t *ctx, int sr, int ch, iccoa_audio_mic_cb_t cb, void *u) {
    (void)ctx; (void)sr; (void)ch; (void)cb; (void)u;
    /* Wait for verified non-exclusive capture verification on MCU2; do not block app_in_voice */
    return 0;
}
void iccoa_audio_mic_stop(iccoa_audio_t *ctx) { (void)ctx; }

void iccoa_audio_get_stats(iccoa_audio_t *ctx, iccoa_audio_stats_t *out) {
    if (!out) return;
    if (!ctx) { memset(out, 0, sizeof(*out)); return; }
    pthread_mutex_lock(&ctx->mx);
    *out = ctx->st;
    pthread_mutex_unlock(&ctx->mx);
}

void iccoa_audio_get_silence_telemetry(iccoa_audio_t *ctx, iccoa_audio_silence_telemetry_t *out) {
    if (!out) return;
    if (!ctx) { memset(out, 0, sizeof(*out)); return; }
    pthread_mutex_lock(&ctx->mx);
    *out = ctx->tel;
    pthread_mutex_unlock(&ctx->mx);
}

void iccoa_audio_clear_recent_peak(iccoa_audio_t *ctx) {
    if (!ctx) return;
    pthread_mutex_lock(&ctx->mx);
    ctx->recent_music_peak = 0;
    ctx->tel.recent_peak = 0;
    pthread_mutex_unlock(&ctx->mx);
}

void iccoa_audio_wd_record_l2(iccoa_audio_t *ctx, uint64_t now_ms) {
    if (!ctx) return;
    pthread_mutex_lock(&ctx->mx);
    ctx->tel.wd_l2_consecutive++;
    ctx->tel.wd_last_l2_ms = now_ms;
    pthread_mutex_unlock(&ctx->mx);
}

void iccoa_audio_wd_reset_l2_failures(iccoa_audio_t *ctx) {
    if (!ctx) return;
    pthread_mutex_lock(&ctx->mx);
    ctx->tel.wd_l2_consecutive = 0u;
    pthread_mutex_unlock(&ctx->mx);
}

int carwith_alsa_self_test(const char *dev_override) {
    iccoa_audio_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.playback_dev = (dev_override && dev_override[0]) ? dev_override : "app_out_chromium";
    cfg.start_worker = 1;

    iccoa_audio_t *au = iccoa_audio_create(&cfg);
    if (!au) return 1;

    /* Feed 100ms of clean digital silence across 16kHz mono prompt + 48kHz stereo music */
    int16_t mono16[320] = {0};
    int16_t st48[1920]  = {0};
    for (int i = 0; i < 5; i++) {
        iccoa_audio_push_media_pcm(au, ICCOA_AUDIO_STREAM_TTS, 16000, 1, mono16, 320);
        iccoa_audio_push_media_pcm(au, ICCOA_AUDIO_STREAM_CAST_MUSIC, 48000, 2, st48, 960);
    }

    struct timespec ts = {0, 180000000L};
    nanosleep(&ts, NULL);

    iccoa_audio_stats_t st;
    iccoa_audio_get_stats(au, &st);
    printf("ALSA_SELF_TEST alsa_ready=%d mixed_frames=%llu pcm_bytes=%llu urun=%llu werr=%llu ducked=%llu\n",
           st.alsa_ready,
           (unsigned long long)st.mixed_frames_out,
           (unsigned long long)st.pcm_bytes_written,
           (unsigned long long)st.underruns,
           (unsigned long long)st.write_errors,
           (unsigned long long)st.ducked_frames);

    int rc = (st.alsa_ready == 1 && st.pcm_bytes_written > 0u && st.write_errors == 0u) ? 0 : 2;
    iccoa_audio_destroy(au);
    return rc;
}
