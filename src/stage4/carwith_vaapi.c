#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "carwith_vaapi.h"
#include "carwith_ipc.h"
#include "iccoa_common.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <va/va.h>
#include <va/va_x11.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_vaapi.h>
#include <libavutil/imgutils.h>

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define TAG "VAAPI"
#define AU_QUEUE_CAP 24u
#define AU_BUF_INIT  (384u * 1024u)

typedef struct {
    uint8_t *data;
    size_t   len;
    bool     has_idr;
} va_au_item_t;

struct iccoa_nvdec {
    iccoa_nvdec_stats_t st;
    uint8_t             sps[ICCOA_NVDEC_MAX_SPS_LEN];
    size_t              sps_len;
    uint8_t             pps[ICCOA_NVDEC_MAX_PPS_LEN];
    size_t              pps_len;

    /* Raw MPEG-TS byte staging buffer (prevents missing 00 00 00 01 start codes split across 184B TS packets) */
    uint8_t            *raw_buf;
    size_t              raw_len;
    size_t              raw_cap;

    /* Annex-B accumulation buffer (producer thread only) */
    uint8_t            *cur_au;
    size_t              cur_au_len;
    size_t              cur_au_cap;
    bool                cur_has_vcl;
    bool                cur_has_sps;
    bool                cur_has_pps;
    bool                cur_has_idr;
    volatile int        wait_for_idr;
    volatile int        idr_needed;
    uint64_t            wait_idr_since_ms;

    /* Bounded AU queue (producer -> VAAPI decode thread) */
    pthread_mutex_t     q_lock;
    pthread_cond_t      q_cond;
    va_au_item_t        queue[AU_QUEUE_CAP];
    size_t              q_head;
    size_t              q_tail;
    size_t              q_count;
    bool                stop_worker;
    bool                worker_started;
    pthread_t           worker;

    /* X11 / VAAPI surface state (protected cleanly by stats/ctrl atomics or lock) */
    volatile int        surf_refresh_req;
    volatile int        link_state;
    volatile int        link_fps;
    char                peer_desc[128];
    pthread_mutex_t     meta_lock;

    uint32_t            frame_seq;
};

static volatile int g_x11_va_err_count = 0;

static int va_x11_error_handler(Display *dpy, XErrorEvent *ev) {
    (void)dpy;
    (void)ev;
    __sync_fetch_and_add(&g_x11_va_err_count, 1);
    return 0;
}

static enum AVPixelFormat select_vaapi_format(AVCodecContext *ctx, const enum AVPixelFormat *pix_fmts) {
    (void)ctx;
    for (const enum AVPixelFormat *p = pix_fmts; *p != AV_PIX_FMT_NONE; p++) {
        if (*p == AV_PIX_FMT_VAAPI) return *p;
    }
    return AV_PIX_FMT_NONE;
}

/* Minimal Exp-Golomb SPS dimension parser */
static uint32_t sps_bit(const uint8_t *b, size_t bits, size_t *pos) {
    if (*pos >= bits) return 0u;
    uint32_t v = (b[*pos >> 3] >> (7u - (*pos & 7u))) & 1u;
    (*pos)++;
    return v;
}
static uint32_t sps_bits(const uint8_t *b, size_t bits, size_t *pos, int n) {
    uint32_t v = 0u;
    for (int i = 0; i < n; i++) v = (v << 1) | sps_bit(b, bits, pos);
    return v;
}
static uint32_t sps_ue(const uint8_t *b, size_t bits, size_t *pos) {
    int lz = 0;
    while (*pos < bits && sps_bit(b, bits, pos) == 0u && lz < 31) lz++;
    return (lz == 0) ? 0u : ((1u << lz) - 1u + sps_bits(b, bits, pos, lz));
}
static int32_t sps_se(const uint8_t *b, size_t bits, size_t *pos) {
    uint32_t u = sps_ue(b, bits, pos);
    return (u & 1u) ? (int32_t)((u + 1u) >> 1) : -(int32_t)(u >> 1);
}

bool iccoa_cluster_parse_sps_dimensions(const uint8_t *sps_nal, size_t len,
                                        uint32_t *out_w, uint32_t *out_h) {
    if (!sps_nal || len < 5u || (sps_nal[0] & 0x1Fu) != 7u) return false;
    uint8_t rbsp[256];
    size_t rlen = 0;
    for (size_t i = 1; i < len && rlen < sizeof(rbsp); i++) {
        if (i >= 3u && sps_nal[i] == 3u && sps_nal[i-1] == 0u && sps_nal[i-2] == 0u) continue;
        rbsp[rlen++] = sps_nal[i];
    }
    size_t bits = rlen * 8u, pos = 0;
    uint32_t profile_idc = sps_bits(rbsp, bits, &pos, 8);
    (void)sps_bits(rbsp, bits, &pos, 8);
    (void)sps_bits(rbsp, bits, &pos, 8);
    (void)sps_ue(rbsp, bits, &pos);
    uint32_t chroma = 1u;
    if (profile_idc == 100u || profile_idc == 110u || profile_idc == 122u ||
        profile_idc == 244u || profile_idc == 44u || profile_idc == 83u ||
        profile_idc == 86u || profile_idc == 118u || profile_idc == 128u ||
        profile_idc == 138u || profile_idc == 139u || profile_idc == 134u) {
        chroma = sps_ue(rbsp, bits, &pos);
        if (chroma == 3u) (void)sps_bit(rbsp, bits, &pos);
        (void)sps_ue(rbsp, bits, &pos);
        (void)sps_ue(rbsp, bits, &pos);
        (void)sps_bit(rbsp, bits, &pos);
        if (sps_bit(rbsp, bits, &pos)) {
            int cnt = (chroma != 3u) ? 8 : 12;
            for (int k = 0; k < cnt; k++) {
                if (sps_bit(rbsp, bits, &pos)) {
                    int sz = (k < 6) ? 16 : 64;
                    int last = 8, next = 8;
                    for (int s = 0; s < sz; s++) {
                        if (next != 0) next = (last + sps_se(rbsp, bits, &pos) + 256) % 256;
                        last = (next == 0) ? last : next;
                    }
                }
            }
        }
    }
    (void)sps_ue(rbsp, bits, &pos);
    uint32_t poc = sps_ue(rbsp, bits, &pos);
    if (poc == 0u) {
        (void)sps_ue(rbsp, bits, &pos);
    } else if (poc == 1u) {
        (void)sps_bit(rbsp, bits, &pos);
        (void)sps_se(rbsp, bits, &pos);
        (void)sps_se(rbsp, bits, &pos);
        uint32_t nref = sps_ue(rbsp, bits, &pos);
        for (uint32_t k = 0; k < nref && k < 256u; k++) (void)sps_se(rbsp, bits, &pos);
    }
    (void)sps_ue(rbsp, bits, &pos);
    (void)sps_bit(rbsp, bits, &pos);
    uint32_t mb_w = sps_ue(rbsp, bits, &pos) + 1u;
    uint32_t mb_h = sps_ue(rbsp, bits, &pos) + 1u;
    uint32_t mbs_only = sps_bit(rbsp, bits, &pos);
    if (!mbs_only) (void)sps_bit(rbsp, bits, &pos);
    (void)sps_bit(rbsp, bits, &pos);
    uint32_t cw_l = 0, cw_r = 0, cw_t = 0, cw_b = 0;
    if (sps_bit(rbsp, bits, &pos)) {
        cw_l = sps_ue(rbsp, bits, &pos);
        cw_r = sps_ue(rbsp, bits, &pos);
        cw_t = sps_ue(rbsp, bits, &pos);
        cw_b = sps_ue(rbsp, bits, &pos);
    }
    uint32_t crop_ux = (chroma == 0u || chroma == 3u) ? 1u : 2u;
    uint32_t crop_uy = (chroma == 1u) ? (2u * (2u - mbs_only)) : (2u - mbs_only);
    uint32_t w = mb_w * 16u - (cw_l + cw_r) * crop_ux;
    uint32_t h = (2u - mbs_only) * mb_h * 16u - (cw_t + cw_b) * crop_uy;
    if (pos > bits || w == 0u || h == 0u || w > 8192u || h > 8192u) return false;
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    return true;
}

static bool ensure_cur_au_cap(iccoa_nvdec_t *ctx, size_t need) {
    if (need <= ctx->cur_au_cap) return true;
    size_t ncap = ctx->cur_au_cap ? ctx->cur_au_cap * 2u : AU_BUF_INIT;
    while (ncap < need) ncap *= 2u;
    uint8_t *nb = (uint8_t *)realloc(ctx->cur_au, ncap);
    if (!nb) return false;
    ctx->cur_au = nb;
    ctx->cur_au_cap = ncap;
    return true;
}

static void enqueue_cur_au(iccoa_nvdec_t *ctx, bool append_aud) {
    if (!ctx->cur_has_vcl || ctx->cur_au_len == 0u) {
        ctx->cur_au_len  = 0u;
        ctx->cur_has_vcl = false;
        ctx->cur_has_sps = false;
        ctx->cur_has_pps = false;
        ctx->cur_has_idr = false;
        return;
    }

    if (ctx->wait_for_idr && !ctx->cur_has_idr) {
        uint64_t now_ms = iccoa_monotonic_ms();
        if (ctx->wait_idr_since_ms != 0u && now_ms > ctx->wait_idr_since_ms &&
            (now_ms - ctx->wait_idr_since_ms) >= 600u) {
            /* Safety auto-release after 600ms so stream never stalls if an IDR is delayed */
            ctx->wait_for_idr = 0;
        } else {
            ctx->idr_needed = 1;
            ctx->cur_au_len  = 0u;
            ctx->cur_has_vcl = false;
            ctx->cur_has_sps = false;
            ctx->cur_has_pps = false;
            ctx->cur_has_idr = false;
            return;
        }
    }
    if (ctx->cur_has_idr) {
        ctx->wait_for_idr = 0;
        ctx->wait_idr_since_ms = 0u;
    }

    size_t prepend_len = 0u;
    uint8_t sps_local[ICCOA_NVDEC_MAX_SPS_LEN];
    uint8_t pps_local[ICCOA_NVDEC_MAX_PPS_LEN];
    size_t sps_l = 0u, pps_l = 0u;
    if (ctx->cur_has_idr && !ctx->cur_has_sps && ctx->sps_len > 0u && ctx->pps_len > 0u) {
        sps_l = ctx->sps_len;
        pps_l = ctx->pps_len;
        memcpy(sps_local, ctx->sps, sps_l);
        memcpy(pps_local, ctx->pps, pps_l);
        prepend_len = 4u + sps_l + 4u + pps_l;
    }

    size_t aud_len = append_aud ? 6u : 0u;
    size_t total = prepend_len + ctx->cur_au_len + aud_len;
    uint8_t *pkt = (uint8_t *)malloc(total + AV_INPUT_BUFFER_PADDING_SIZE);
    if (pkt) {
        size_t off = 0;
        if (prepend_len > 0u) {
            static const uint8_t sc4[4] = {0, 0, 0, 1};
            memcpy(pkt + off, sc4, 4u); off += 4u;
            memcpy(pkt + off, sps_local, sps_l); off += sps_l;
            memcpy(pkt + off, sc4, 4u); off += 4u;
            memcpy(pkt + off, pps_local, pps_l); off += pps_l;
        }
        memcpy(pkt + off, ctx->cur_au, ctx->cur_au_len);
        off += ctx->cur_au_len;
        if (append_aud) {
            static const uint8_t aud6[6] = {0x00, 0x00, 0x00, 0x01, 0x09, 0xF0};
            memcpy(pkt + off, aud6, 6u);
            off += 6u;
        }
        memset(pkt + off, 0, AV_INPUT_BUFFER_PADDING_SIZE);

        pthread_mutex_lock(&ctx->q_lock);
        if (ctx->q_count >= AU_QUEUE_CAP) {
            /* Queue overflow on 60fps burst: drop queued frames, latch wait_for_idr & request fresh IDR
             * so missing reference P-frames never cause macroblocking ('花屏')! */
            while (ctx->q_count > 0u) {
                free(ctx->queue[ctx->q_head].data);
                ctx->queue[ctx->q_head].data = NULL;
                ctx->q_head = (ctx->q_head + 1u) % AU_QUEUE_CAP;
                ctx->q_count--;
                ctx->st.frames_dropped++;
            }
            if (!ctx->cur_has_idr) {
                ctx->wait_for_idr = 1;
                ctx->wait_idr_since_ms = iccoa_monotonic_ms();
                ctx->idr_needed = 1;
                pthread_mutex_unlock(&ctx->q_lock);
                free(pkt);
                ctx->cur_au_len  = 0u;
                ctx->cur_has_vcl = false;
                ctx->cur_has_sps = false;
                ctx->cur_has_pps = false;
                ctx->cur_has_idr = false;
                return;
            }
        }
        ctx->queue[ctx->q_tail].data = pkt;
        ctx->queue[ctx->q_tail].len  = off;
        ctx->queue[ctx->q_tail].has_idr = ctx->cur_has_idr;
        ctx->q_tail = (ctx->q_tail + 1u) % AU_QUEUE_CAP;
        ctx->q_count++;
        pthread_cond_signal(&ctx->q_cond);
        pthread_mutex_unlock(&ctx->q_lock);
    }

    ctx->cur_au_len  = 0u;
    ctx->cur_has_vcl = false;
    ctx->cur_has_sps = false;
    ctx->cur_has_pps = false;
    ctx->cur_has_idr = false;
}

typedef struct {
    Display *dpy;
    Window   root;
    Atom     atom_surface;
    Atom     atom_frame;
    Atom     atom_link_stat;
    Atom     atom_link_peer;

    Window   target_win;
    Pixmap   target_pix;
    int      pix_w;
    int      pix_h;
    int      win_w;
    int      win_h;

    VADisplay va_dpy;
    bool      va_ok;
    bool      put_surface_broken;
    bool      need_decoder_flush;
    int       put_err_streak;
    Pixmap    last_target_pix;
    Pixmap    backing_pix;
    int       backing_w;
    int       backing_h;
    GC        copy_gc;

    AVBufferRef    *hw_dev;
    AVCodecContext *dec;
    AVFrame        *frame;
    AVFrame        *sw_frame;
    AVPacket       *pkt;
    GC              fallback_gc;
} va_worker_ctx_t;

static void read_target_surface(va_worker_ctx_t *w) {
    if (!w->dpy || w->atom_surface == None) return;
    Atom type = None;
    int fmt = 0;
    unsigned long n = 0, extra = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(w->dpy, w->root, w->atom_surface, 0, 6, False, XA_CARDINAL,
                           &type, &fmt, &n, &extra, &data) == Success &&
        data && type == XA_CARDINAL && fmt == 32 && n >= 4) {
        const unsigned long *v = (const unsigned long *)data;
        w->target_win = (Window)v[0];
        w->target_pix = (Pixmap)v[1];
        w->pix_w      = (int)v[2];
        w->pix_h      = (int)v[3];
        if (n >= 6) {
            w->win_w = (int)v[4];
            w->win_h = (int)v[5];
        }
    } else {
        w->target_win = None;
        w->target_pix = None;
        w->pix_w = 0;
        w->pix_h = 0;
    }
    if (data) XFree(data);
}

static void publish_x11_status(iccoa_nvdec_t *ctx, va_worker_ctx_t *w) {
    (void)ctx;
    (void)w;
    /* Link status/peer X11 properties are published exclusively by carwith-link's main loop */
}

static void notify_view_frame(va_worker_ctx_t *w, uint32_t seq, int dec_w, int dec_h, int flags, int fps) {
    if (!w->dpy || w->target_win == None || w->atom_frame == None) return;
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xclient.type = ClientMessage;
    ev.xclient.window = w->target_win;
    ev.xclient.message_type = w->atom_frame;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = (long)seq;
    ev.xclient.data.l[1] = (long)dec_w;
    ev.xclient.data.l[2] = (long)dec_h;
    ev.xclient.data.l[3] = (long)flags;
    ev.xclient.data.l[4] = (long)fps;
    g_x11_va_err_count = 0;
    XSendEvent(w->dpy, w->target_win, False, NoEventMask, &ev);
    XFlush(w->dpy);
}

static void nv12_to_bgrx_fallback(const AVFrame *sw, uint8_t *dst_bgrx, int w, int h) {
    const uint8_t *y_plane = sw->data[0];
    const uint8_t *uv_plane = sw->data[1];
    int y_str = sw->linesize[0];
    int uv_str = sw->linesize[1];
    for (int j = 0; j < h; j++) {
        const uint8_t *yp = y_plane + j * y_str;
        const uint8_t *uvp = uv_plane + (j >> 1) * uv_str;
        uint32_t *dp = (uint32_t *)(dst_bgrx + (size_t)j * (size_t)w * 4u);
        for (int i = 0; i < w; i++) {
            int Y = yp[i];
            int U = uvp[(i & ~1)] - 128;
            int V = uvp[(i & ~1) + 1] - 128;
            int C = Y - 16;
            int R = (298 * C + 409 * V + 128) >> 8;
            int G = (298 * C - 100 * U - 208 * V + 128) >> 8;
            int B = (298 * C + 516 * U + 128) >> 8;
            if (R < 0) R = 0; else if (R > 255) R = 255;
            if (G < 0) G = 0; else if (G > 255) G = 255;
            if (B < 0) B = 0; else if (B > 255) B = 255;
            dp[i] = (uint32_t)((R << 16) | (G << 8) | B);
        }
    }
}

static bool init_va_worker(va_worker_ctx_t *w) {
    memset(w, 0, sizeof(*w));
    const char *disp = getenv("DISPLAY");
    w->dpy = XOpenDisplay((disp && disp[0]) ? disp : ":0");
    if (!w->dpy) {
        ICCOA_LOGE(TAG, "XOpenDisplay failed");
        return false;
    }
    XSetErrorHandler(va_x11_error_handler);
    w->root = DefaultRootWindow(w->dpy);
    w->atom_surface   = XInternAtom(w->dpy, CARWITH_SURFACE_ATOM, False);
    w->atom_frame     = XInternAtom(w->dpy, CARWITH_FRAME_ATOM, False);
    w->atom_link_stat = XInternAtom(w->dpy, CARWITH_LINK_STAT_ATOM, False);
    w->atom_link_peer = XInternAtom(w->dpy, CARWITH_LINK_PEER_ATOM, False);

    /* Tesla modesetting + iHD returns VA_STATUS_ERROR_INVALID_PARAMETER on DRI3 vaPutSurface; DRI2 succeeds */
    setenv("LIBVA_DRI3_DISABLE", "1", 1);
    w->va_dpy = vaGetDisplay(w->dpy);
    int maj = 0, min = 0;
    if (!w->va_dpy || vaInitialize(w->va_dpy, &maj, &min) != VA_STATUS_SUCCESS) {
        ICCOA_LOGW(TAG, "vaGetDisplay/vaInitialize(x11) failed; will try software H264 fallback");
        w->va_ok = false;
    } else {
        w->va_ok = true;
        const char *vendor = vaQueryVendorString(w->va_dpy);
        ICCOA_LOGI(TAG, "VAAPI X11 initialized %d.%d (%s)", maj, min, vendor ? vendor : "?");

        w->hw_dev = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_VAAPI);
        if (w->hw_dev) {
            AVHWDeviceContext *hwctx = (AVHWDeviceContext *)w->hw_dev->data;
            AVVAAPIDeviceContext *vactx = (AVVAAPIDeviceContext *)hwctx->hwctx;
            vactx->display = w->va_dpy;
            if (av_hwdevice_ctx_init(w->hw_dev) < 0) {
                av_buffer_unref(&w->hw_dev);
                w->va_ok = false;
            }
        }
    }

    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_H264);
    if (!codec) {
        ICCOA_LOGE(TAG, "FFmpeg H264 decoder not found");
        return false;
    }
    w->dec = avcodec_alloc_context3(codec);
    if (!w->dec) return false;
    if (w->va_ok && w->hw_dev) {
        w->dec->hw_device_ctx = av_buffer_ref(w->hw_dev);
        w->dec->get_format = select_vaapi_format;
    }
    w->dec->flags |= AV_CODEC_FLAG_LOW_DELAY;
    w->dec->flags2 |= AV_CODEC_FLAG2_FAST;
    w->dec->thread_count = 1;

    if (avcodec_open2(w->dec, codec, NULL) < 0) {
        ICCOA_LOGE(TAG, "avcodec_open2(H264) failed");
        return false;
    }
    w->frame = av_frame_alloc();
    w->sw_frame = av_frame_alloc();
    w->pkt = av_packet_alloc();
    if (!w->frame || !w->sw_frame || !w->pkt) return false;

    read_target_surface(w);
    return true;
}

static void destroy_va_worker(va_worker_ctx_t *w) {
    if (w->copy_gc && w->dpy) XFreeGC(w->dpy, w->copy_gc);
    if (w->backing_pix != None && w->dpy) XFreePixmap(w->dpy, w->backing_pix);
    if (w->fallback_gc && w->dpy) XFreeGC(w->dpy, w->fallback_gc);
    av_packet_free(&w->pkt);
    av_frame_free(&w->sw_frame);
    av_frame_free(&w->frame);
    avcodec_free_context(&w->dec);
    av_buffer_unref(&w->hw_dev);
    if (w->va_dpy) vaTerminate(w->va_dpy);
    if (w->dpy) XCloseDisplay(w->dpy);
}

static void blit_decoded_frame(iccoa_nvdec_t *ctx, va_worker_ctx_t *w, const AVFrame *f) {
    if (!w->dpy || f->width <= 0 || f->height <= 0) return;

    int prev_w = ctx->st.dec_w;
    int prev_h = ctx->st.dec_h;
    ctx->st.dec_w = f->width;
    ctx->st.dec_h = f->height;

    if (ctx->surf_refresh_req || w->target_pix == None || prev_w != f->width || prev_h != f->height ||
        w->pix_w != f->width || w->pix_h != f->height) {
        ctx->surf_refresh_req = 0;
        read_target_surface(w);
    }

    if (prev_w != f->width || prev_h != f->height || w->target_pix == None ||
        w->pix_w != f->width || w->pix_h != f->height) {
        publish_x11_status(ctx, w);
        /* Ask carwith-view to prepare a Pixmap matching dec_w x dec_h, then re-read */
        notify_view_frame(w, ctx->frame_seq, f->width, f->height, 1, ctx->link_fps);
        read_target_surface(w);
        if (w->target_pix == None || w->pix_w != f->width || w->pix_h != f->height) {
            /* Never call vaPutSurface on a stale or mismatched Pixmap */
            return;
        }
    }

    if (w->target_pix != w->last_target_pix) {
        w->last_target_pix = w->target_pix;
        w->put_surface_broken = false;
        w->put_err_streak = 0;
    }

    bool blitted = false;
    if (f->format == AV_PIX_FMT_VAAPI && w->va_ok && !w->put_surface_broken) {
        VASurfaceID surf = (VASurfaceID)(uintptr_t)f->data[3];
        if (surf != VA_INVALID_ID) {
            /* Skip blocking vaSyncSurface on steady-state Intel iHD frames (vaPutSurface syncs on GPU);
             * fall back to explicit vaSyncSurface if any DRI2 error occurs. */
            VAStatus sr = (ctx->st.frames_displayed < 2u || w->put_err_streak > 0)
                          ? vaSyncSurface(w->va_dpy, surf) : VA_STATUS_SUCCESS;
            if (sr == VA_STATUS_SUCCESS) {
                /* Ensure local GPU backing Pixmap (same X11 connection) for reliable Intel iHD DRI2 vaPutSurface */
                if (w->backing_pix == None || w->backing_w != w->pix_w || w->backing_h != w->pix_h) {
                    if (w->copy_gc) { XFreeGC(w->dpy, w->copy_gc); w->copy_gc = NULL; }
                    if (w->backing_pix != None) { XFreePixmap(w->dpy, w->backing_pix); w->backing_pix = None; }
                    w->backing_pix = XCreatePixmap(w->dpy, w->root, (unsigned)w->pix_w, (unsigned)w->pix_h,
                                                   (unsigned)DefaultDepth(w->dpy, DefaultScreen(w->dpy)));
                    if (w->backing_pix != None) {
                        XGCValues gcv;
                        memset(&gcv, 0, sizeof(gcv));
                        gcv.graphics_exposures = False;
                        w->copy_gc = XCreateGC(w->dpy, w->backing_pix, GCGraphicsExposures, &gcv);
                        w->backing_w = w->pix_w;
                        w->backing_h = w->pix_h;
                    }
                }
                Drawable dst_draw = (w->backing_pix != None) ? (Drawable)w->backing_pix : (Drawable)w->target_pix;
                g_x11_va_err_count = 0;
                sr = vaPutSurface(w->va_dpy, surf, dst_draw,
                                  0, 0, (unsigned short)f->width, (unsigned short)f->height,
                                  0, 0, (unsigned short)w->pix_w, (unsigned short)w->pix_h,
                                  NULL, 0, VA_FRAME_PICTURE);
                if (sr == VA_STATUS_SUCCESS && w->backing_pix != None && w->copy_gc) {
                    XCopyArea(w->dpy, w->backing_pix, w->target_pix, w->copy_gc,
                              0, 0, (unsigned)w->pix_w, (unsigned)w->pix_h, 0, 0);
                }
                /* Only perform blocking XSync on first 2 frames of a surface to catch DRI2 errors;
                 * pipeline asynchronously with XFlush on steady-state 60fps streaming! */
                if (ctx->st.frames_displayed < 2u || w->put_err_streak > 0) {
                    XSync(w->dpy, False);
                } else {
                    XFlush(w->dpy);
                }
                if (sr == VA_STATUS_SUCCESS && g_x11_va_err_count == 0) {
                    blitted = true;
                    w->put_err_streak = 0;
                } else {
                    w->put_err_streak++;
                    ctx->st.blit_errors++;
                    read_target_surface(w);
                    if (w->put_err_streak >= 5) {
                        ICCOA_LOGW(TAG, "vaPutSurface failed %d times (va=%d xerr=%d) -> XPutImage fallback",
                                   w->put_err_streak, (int)sr, (int)g_x11_va_err_count);
                        w->put_surface_broken = true;
                    }
                }
            }
        }
    }

    if (!blitted && f->width == w->pix_w && f->height == w->pix_h) {
        const AVFrame *src = f;
        if (f->format == AV_PIX_FMT_VAAPI) {
            av_frame_unref(w->sw_frame);
            if (av_hwframe_transfer_data(w->sw_frame, (AVFrame *)f, 0) == 0) {
                src = w->sw_frame;
            } else {
                src = NULL;
            }
        }
        if (src && src->format == AV_PIX_FMT_NV12) {
            int scr = DefaultScreen(w->dpy);
            Visual *vis = DefaultVisual(w->dpy, scr);
            uint8_t *rgb = (uint8_t *)malloc((size_t)w->pix_w * (size_t)w->pix_h * 4u);
            if (rgb) {
                nv12_to_bgrx_fallback(src, rgb, w->pix_w, w->pix_h);
                if (!w->fallback_gc) w->fallback_gc = XCreateGC(w->dpy, w->target_pix, 0, NULL);
                XImage *img = XCreateImage(w->dpy, vis, (unsigned)DefaultDepth(w->dpy, scr),
                                           ZPixmap, 0, (char *)rgb,
                                           (unsigned)w->pix_w, (unsigned)w->pix_h, 32, 0);
                if (img) {
                    g_x11_va_err_count = 0;
                    XPutImage(w->dpy, w->target_pix, w->fallback_gc, img, 0, 0, 0, 0,
                              (unsigned)w->pix_w, (unsigned)w->pix_h);
                    XSync(w->dpy, False);
                    img->data = NULL;
                    XDestroyImage(img);
                    if (g_x11_va_err_count == 0) blitted = true;
                }
                free(rgb);
            }
        }
    }

    if (blitted) {
        ctx->st.frames_displayed++;
        ctx->frame_seq++;
        int flags = 1 | (w->put_surface_broken ? 0 : 2);
        notify_view_frame(w, ctx->frame_seq, f->width, f->height, flags, ctx->link_fps);
        if (ctx->st.frames_displayed <= 3u || (ctx->st.frames_displayed % 300u) == 0u) {
            ICCOA_LOGI(TAG, "Presented frame #%llu %dx%d -> pix=0x%lx (%s)",
                       (unsigned long long)ctx->st.frames_displayed,
                       f->width, f->height, (unsigned long)w->target_pix,
                       w->put_surface_broken ? "VAAPI+XPutImage" : "VAAPI-ZeroCopy");
        }
    }
}

static void *va_worker_fn(void *arg) {
    iccoa_nvdec_t *ctx = (iccoa_nvdec_t *)arg;
    va_worker_ctx_t w;
    if (!init_va_worker(&w)) {
        destroy_va_worker(&w);
        return NULL;
    }

    uint64_t last_stat_ms = 0u;
    for (;;) {
        va_au_item_t item = {NULL, 0, false};
        size_t remaining_in_q = 0u;
        pthread_mutex_lock(&ctx->q_lock);
        while (ctx->q_count == 0u && !ctx->stop_worker) {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += 150000000L;
            if (ts.tv_nsec >= 1000000000L) {
                ts.tv_sec += 1;
                ts.tv_nsec -= 1000000000L;
            }
            (void)pthread_cond_timedwait(&ctx->q_cond, &ctx->q_lock, &ts);
            break;
        }
        if (ctx->stop_worker && ctx->q_count == 0u) {
            pthread_mutex_unlock(&ctx->q_lock);
            break;
        }
        if (ctx->q_count > 0u) {
            item = ctx->queue[ctx->q_head];
            ctx->queue[ctx->q_head].data = NULL;
            ctx->queue[ctx->q_head].len = 0;
            ctx->q_head = (ctx->q_head + 1u) % AU_QUEUE_CAP;
            ctx->q_count--;
            remaining_in_q = ctx->q_count;
        }
        pthread_mutex_unlock(&ctx->q_lock);

        uint64_t now = iccoa_monotonic_ms();
        if (ctx->surf_refresh_req || now - last_stat_ms >= 200u) {
            last_stat_ms = now;
            if (ctx->surf_refresh_req) {
                ctx->surf_refresh_req = 0;
                read_target_surface(&w);
            }
            publish_x11_status(ctx, &w);
        }

        if (!item.data) continue;

        if (ctx->wait_for_idr && !item.has_idr) {
            /* Purge already-queued non-IDR P-frames immediately on loss/corruption so
             * broken inter-frame references never get decoded or blitted! */
            free(item.data);
            w.need_decoder_flush = true;
            ctx->idr_needed = 1;
            continue;
        }
        if (item.has_idr && w.need_decoder_flush) {
            avcodec_flush_buffers(w.dec);
            w.need_decoder_flush = false;
        }

        w.pkt->data = item.data;
        w.pkt->size = (int)item.len;
        int rc = avcodec_send_packet(w.dec, w.pkt);
        w.pkt->data = NULL;
        w.pkt->size = 0;
        free(item.data);

        if (rc < 0) {
            static uint32_t s_send_err = 0u;
            if (rc != AVERROR(EAGAIN)) {
                ctx->idr_needed = 1;
                if (s_send_err < 20u) {
                    char errbuf[128] = {0};
                    av_strerror(rc, errbuf, sizeof(errbuf));
                    ICCOA_LOGW(TAG, "avcodec_send_packet failed rc=%d (%s) -> requesting IDR", rc, errbuf);
                    s_send_err++;
                }
            }
            continue;
        }
        while (avcodec_receive_frame(w.dec, w.frame) == 0) {
            if ((w.frame->flags & AV_FRAME_FLAG_CORRUPT) != 0 || w.frame->decode_error_flags != 0) {
                /* Skip blitting this single damaged frame & request IDR, without locking out clean P-frames! */
                static uint32_t s_dec_err = 0u;
                if (s_dec_err < 10u) {
                    s_dec_err++;
                    ICCOA_LOGW(TAG, "frame corrupt/err flags=0x%x dec_err=0x%x -> idr",
                               (unsigned)w.frame->flags, (unsigned)w.frame->decode_error_flags);
                }
                ctx->idr_needed = 1;
                av_frame_unref(w.frame);
                continue;
            }
            ctx->st.frames_decoded++;
            if (ctx->st.frames_decoded <= 5u) {
                ICCOA_LOGI(TAG, "Decoded frame #%llu %dx%d fmt=%d kf=%d",
                           (unsigned long long)ctx->st.frames_decoded,
                           w.frame->width, w.frame->height, w.frame->format, w.frame->key_frame);
            }
            /* Blit every decoded frame at steady 30fps; drop stale X11 blits if queue >= 3 frames deep
             * so map panning never accumulates multi-second display lag on Atom! */
            static uint32_t s_consec_skip = 0u;
            if (remaining_in_q < 4u || w.frame->key_frame || s_consec_skip >= 2u) {
                s_consec_skip = 0u;
                blit_decoded_frame(ctx, &w, w.frame);
            } else {
                s_consec_skip++;
            }
            av_frame_unref(w.frame);
        }
    }

    destroy_va_worker(&w);
    return NULL;
}

iccoa_nvdec_t *iccoa_nvdec_create(const iccoa_nvdec_config_t *cfg) {
    iccoa_nvdec_t *ctx = (iccoa_nvdec_t *)calloc(1, sizeof(*ctx));
    if (!ctx) return NULL;
    ctx->st.win_w = (cfg && cfg->win_w > 0) ? cfg->win_w : 1180;
    ctx->st.win_h = (cfg && cfg->win_h > 0) ? cfg->win_h : 1020;
    ctx->cur_au_cap = AU_BUF_INIT;
    ctx->cur_au = (uint8_t *)malloc(ctx->cur_au_cap);
    ctx->raw_cap = AU_BUF_INIT;
    ctx->raw_buf = (uint8_t *)malloc(ctx->raw_cap);
    ctx->wait_for_idr = 1;
    if (!ctx->cur_au || !ctx->raw_buf) {
        free(ctx->cur_au);
        free(ctx->raw_buf);
        free(ctx);
        return NULL;
    }
    pthread_mutex_init(&ctx->q_lock, NULL);
    pthread_cond_init(&ctx->q_cond, NULL);
    pthread_mutex_init(&ctx->meta_lock, NULL);
    if (pthread_create(&ctx->worker, NULL, va_worker_fn, ctx) == 0) {
        ctx->worker_started = true;
    }
    return ctx;
}

void iccoa_nvdec_destroy(iccoa_nvdec_t *ctx) {
    if (!ctx) return;
    pthread_mutex_lock(&ctx->q_lock);
    ctx->stop_worker = true;
    pthread_cond_broadcast(&ctx->q_cond);
    pthread_mutex_unlock(&ctx->q_lock);
    if (ctx->worker_started) {
        (void)pthread_join(ctx->worker, NULL);
    }
    for (size_t i = 0; i < AU_QUEUE_CAP; i++) {
        free(ctx->queue[i].data);
    }
    free(ctx->raw_buf);
    free(ctx->cur_au);
    pthread_mutex_destroy(&ctx->meta_lock);
    pthread_cond_destroy(&ctx->q_cond);
    pthread_mutex_destroy(&ctx->q_lock);
    free(ctx);
}

int iccoa_nvdec_claim(iccoa_nvdec_t *ctx) {
    if (ctx) {
        ctx->st.claimed = 1;
        ctx->surf_refresh_req = 1;
    }
    return 0;
}

void iccoa_nvdec_release(iccoa_nvdec_t *ctx) {
    if (ctx) ctx->st.claimed = 0;
}

void iccoa_nvdec_set_hidden(iccoa_nvdec_t *ctx, int hidden) {
    if (ctx) ctx->st.hidden = hidden;
}

static bool ensure_raw_buf_cap(iccoa_nvdec_t *ctx, size_t need) {
    if (need <= ctx->raw_cap) return true;
    size_t ncap = ctx->raw_cap ? ctx->raw_cap * 2u : AU_BUF_INIT;
    while (ncap < need) ncap *= 2u;
    uint8_t *nb = (uint8_t *)realloc(ctx->raw_buf, ncap);
    if (!nb) return false;
    ctx->raw_buf = nb;
    ctx->raw_cap = ncap;
    return true;
}

static void consume_complete_nal(iccoa_nvdec_t *ctx, const uint8_t *nal_sc, size_t total_len, size_t sc_len) {
    if (total_len <= sc_len) return;
    const uint8_t *nal = nal_sc + sc_len;
    size_t nlen = total_len - sc_len;
    uint8_t ntype = nal[0] & 0x1Fu;

    /* Detect start of a new Access Unit:
     * - Non-VCL delimiter/header (AUD=9, SPS=7, PPS=8, SEI=6) after a VCL slice
     * - Or a VCL slice (1..5) with first_mb_in_slice == 0 (Exp-Golomb leading '1' bit -> MSB 0x80)
     *   when cur_au already holds a VCL slice! */
    bool first_mb_zero = (nlen >= 2u) && ((nal[1] & 0x80u) != 0u);
    if (ctx->cur_has_vcl &&
        (ntype == 9u || ntype == 7u || ntype == 8u || ntype == 6u ||
         ((ntype >= 1u && ntype <= 5u) && first_mb_zero))) {
        enqueue_cur_au(ctx, true);
    }

    if (ntype == 7u) {
        if (nlen <= sizeof(ctx->sps)) {
            memcpy(ctx->sps, nal, nlen);
            ctx->sps_len = nlen;
            ctx->st.cached_sps_len = nlen;
            ctx->st.sps_updates++;
            ctx->cur_has_sps = true;
            uint32_t w = 0, h = 0;
            if (iccoa_cluster_parse_sps_dimensions(ctx->sps, ctx->sps_len, &w, &h)) {
                ctx->st.dec_w = (int)w;
                ctx->st.dec_h = (int)h;
                ICCOA_LOGI(TAG, "Parsed SPS %ux%u (%u B)", (unsigned)w, (unsigned)h, (unsigned)nlen);
            }
        }
    } else if (ntype == 8u) {
        if (nlen <= sizeof(ctx->pps)) {
            memcpy(ctx->pps, nal, nlen);
            ctx->pps_len = nlen;
            ctx->st.cached_pps_len = nlen;
            ctx->st.pps_updates++;
            ctx->cur_has_pps = true;
        }
    } else if (ntype == 5u) {
        ctx->cur_has_vcl = true;
        ctx->cur_has_idr = true;
    } else if (ntype >= 1u && ntype <= 4u) {
        ctx->cur_has_vcl = true;
    }

    if (ensure_cur_au_cap(ctx, ctx->cur_au_len + total_len)) {
        memcpy(ctx->cur_au + ctx->cur_au_len, nal_sc, total_len);
        ctx->cur_au_len += total_len;
    }
}

static void drain_raw_nals(iccoa_nvdec_t *ctx, bool flush_tail) {
    const uint8_t *b = ctx->raw_buf;
    size_t n = ctx->raw_len;
    if (n < 3u) {
        if (flush_tail) ctx->raw_len = 0u;
        return;
    }

    /* Locate first start code */
    size_t sc_pos = n, sc_len = 0u;
    for (size_t i = 0; i + 2u < n; i++) {
        if (b[i] == 0u && b[i + 1u] == 0u) {
            if (i + 3u < n && b[i + 2u] == 0u && b[i + 3u] == 1u) { sc_pos = i; sc_len = 4u; break; }
            if (b[i + 2u] == 1u) { sc_pos = i; sc_len = 3u; break; }
        }
    }
    if (sc_pos >= n) {
        /* No start code yet: keep at most last 3 bytes in case 00 00 00 straddles TS boundary */
        if (flush_tail) {
            ctx->raw_len = 0u;
        } else if (n > 3u) {
            memmove(ctx->raw_buf, ctx->raw_buf + (n - 3u), 3u);
            ctx->raw_len = 3u;
        }
        return;
    }

    while (sc_pos < n) {
        size_t search_from = sc_pos + sc_len;
        /* Keep at least 3 trailing bytes unconsumed unless flush_tail so 00 00 00 | 01 is never split */
        size_t limit = flush_tail ? n : ((n > 3u) ? (n - 3u) : 0u);
        size_t next_pos = n, next_len = 0u;
        for (size_t j = search_from; j + 2u < limit; j++) {
            if (b[j] == 0u && b[j + 1u] == 0u) {
                if (j + 3u < n && b[j + 2u] == 0u && b[j + 3u] == 1u) { next_pos = j; next_len = 4u; break; }
                if (b[j + 2u] == 1u) { next_pos = j; next_len = 3u; break; }
            }
        }
        if (next_pos < n) {
            consume_complete_nal(ctx, b + sc_pos, next_pos - sc_pos, sc_len);
            sc_pos = next_pos;
            sc_len = next_len;
        } else {
            if (flush_tail) {
                consume_complete_nal(ctx, b + sc_pos, n - sc_pos, sc_len);
                sc_pos = n;
            }
            break;
        }
    }

    if (sc_pos >= n) {
        ctx->raw_len = 0u;
    } else if (sc_pos > 0u) {
        size_t rem = n - sc_pos;
        memmove(ctx->raw_buf, ctx->raw_buf + sc_pos, rem);
        ctx->raw_len = rem;
    }
}

int iccoa_nvdec_feed_stream(iccoa_nvdec_t *ctx, const uint8_t *data, size_t len) {
    if (!ctx || !data || len == 0u) return 0;
    ctx->st.stream_calls++;
    ctx->st.bytes_fed += len;
    if (!ensure_raw_buf_cap(ctx, ctx->raw_len + len)) {
        ctx->raw_len = 0u;
        ctx->wait_for_idr = 1;
        ctx->idr_needed = 1;
        return -1;
    }
    memcpy(ctx->raw_buf + ctx->raw_len, data, len);
    ctx->raw_len += len;
    drain_raw_nals(ctx, false);
    return 0;
}

int iccoa_nvdec_flush_aud(iccoa_nvdec_t *ctx) {
    if (!ctx) return 0;
    ctx->st.aud_flushes++;
    drain_raw_nals(ctx, true);
    enqueue_cur_au(ctx, true);
    return 0;
}

void carwith_vaapi_notify_loss(iccoa_nvdec_t *ctx) {
    if (!ctx) return;
    /* Request IDR gently without freezing video for 600ms on single 5GHz UDP packet hiccups */
    ctx->idr_needed = 1;
}

int carwith_vaapi_take_idr_request(iccoa_nvdec_t *ctx) {
    if (!ctx) return 0;
    return __sync_lock_test_and_set(&ctx->idr_needed, 0);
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
    if (w) *w = ctx->st.dec_w > 0 ? ctx->st.dec_w : ctx->st.win_w;
    if (h) *h = ctx->st.dec_h > 0 ? ctx->st.dec_h : ctx->st.win_h;
    return true;
}

void iccoa_nvdec_get_stats(const iccoa_nvdec_t *ctx, iccoa_nvdec_stats_t *out) {
    if (!out) return;
    if (!ctx) { memset(out, 0, sizeof(*out)); return; }
    *out = ctx->st;
}

void carwith_vaapi_publish_status(iccoa_nvdec_t *ctx, int link_state, int fps, const char *peer_desc) {
    if (!ctx) return;
    pthread_mutex_lock(&ctx->meta_lock);
    bool changed = (ctx->link_state != link_state || ctx->link_fps != fps ||
                    (peer_desc && strcmp(ctx->peer_desc, peer_desc) != 0));
    ctx->link_state = link_state;
    ctx->link_fps   = fps;
    if (peer_desc) snprintf(ctx->peer_desc, sizeof(ctx->peer_desc), "%s", peer_desc);
    pthread_mutex_unlock(&ctx->meta_lock);
    if (changed) ctx->surf_refresh_req = 1;
}

void carwith_vaapi_refresh_surface(iccoa_nvdec_t *ctx) {
    if (ctx) ctx->surf_refresh_req = 1;
}

int carwith_vaapi_self_test(const uint8_t *h264_annexb, size_t len) {
    va_worker_ctx_t w;
    if (!init_va_worker(&w)) {
        destroy_va_worker(&w);
        return 1;
    }
    if (!w.va_ok) {
        fprintf(stderr, "VAAPI X11 init failed\n");
        destroy_va_worker(&w);
        return 2;
    }
    int scr = DefaultScreen(w.dpy);
    Pixmap test_pix = None;
    Visual *vis = DefaultVisual(w.dpy, scr);
    int depth = DefaultDepth(w.dpy, scr);

    w.pkt->data = (uint8_t *)h264_annexb;
    w.pkt->size = (int)len;
    int rc = avcodec_send_packet(w.dec, w.pkt);
    w.pkt->data = NULL;
    w.pkt->size = 0;
    if (rc < 0) {
        fprintf(stderr, "avcodec_send_packet failed rc=%d\n", rc);
        destroy_va_worker(&w);
        return 3;
    }
    (void)avcodec_send_packet(w.dec, NULL); /* flush single frame */

    int decoded = 0;
    bool ok = false;
    while (avcodec_receive_frame(w.dec, w.frame) == 0) {
        decoded++;
        int fw = w.frame->width, fh = w.frame->height;
        if (test_pix == None && fw > 0 && fh > 0) {
            test_pix = XCreatePixmap(w.dpy, w.root, (unsigned)fw, (unsigned)fh, (unsigned)depth);
            GC gc = XCreateGC(w.dpy, test_pix, 0, NULL);
            XSetForeground(w.dpy, gc, 0);
            XFillRectangle(w.dpy, test_pix, gc, 0, 0, (unsigned)fw, (unsigned)fh);
            XFreeGC(w.dpy, gc);
        }
        VAStatus sync_sr = VA_STATUS_ERROR_UNKNOWN;
        VAStatus put_pix_sr = VA_STATUS_ERROR_UNKNOWN;
        int put_pix_xerr = 0;
        unsigned long va_pix_sample = 0;
        long sync_us = 0, put_pix_us = 0;
        if (w.frame->format == AV_PIX_FMT_VAAPI) {
            VASurfaceID surf = (VASurfaceID)(uintptr_t)w.frame->data[3];
            struct timespec tv0, tv1, tv2;
            clock_gettime(CLOCK_MONOTONIC, &tv0);
            sync_sr = vaSyncSurface(w.va_dpy, surf);
            clock_gettime(CLOCK_MONOTONIC, &tv1);
            sync_us = (tv1.tv_sec - tv0.tv_sec) * 1000000L + (tv1.tv_nsec - tv0.tv_nsec) / 1000L;
            if (sync_sr == VA_STATUS_SUCCESS && test_pix != None) {
                g_x11_va_err_count = 0;
                put_pix_sr = vaPutSurface(w.va_dpy, surf, (Drawable)test_pix,
                                          0, 0, (unsigned short)fw, (unsigned short)fh,
                                          0, 0, (unsigned short)fw, (unsigned short)fh,
                                          NULL, 0, VA_FRAME_PICTURE);
                XSync(w.dpy, False);
                clock_gettime(CLOCK_MONOTONIC, &tv2);
                put_pix_us = (tv2.tv_sec - tv1.tv_sec) * 1000000L + (tv2.tv_nsec - tv1.tv_nsec) / 1000L;
                put_pix_xerr = g_x11_va_err_count;
                if (put_pix_sr == VA_STATUS_SUCCESS && put_pix_xerr == 0) {
                    XImage *rd0 = XGetImage(w.dpy, test_pix, 32, 32, 1, 1, AllPlanes, ZPixmap);
                    if (rd0) { va_pix_sample = XGetPixel(rd0, 0, 0); XDestroyImage(rd0); }
                    if (va_pix_sample != 0u) ok = true;
                }
            }
        }
        printf("SELF_TEST frame=%d %dx%d sync=%d(%ldus) put_pix=%d(xe=%d %ldus px=0x%06lx)\n",
               decoded, fw, fh, (int)sync_sr, sync_us,
               (int)put_pix_sr, put_pix_xerr, put_pix_us, va_pix_sample);
        if (!ok) {
            struct timespec t0, t1, t2, t3;
            clock_gettime(CLOCK_MONOTONIC, &t0);
            const AVFrame *src = w.frame;
            if (w.frame->format == AV_PIX_FMT_VAAPI) {
                av_frame_unref(w.sw_frame);
                if (av_hwframe_transfer_data(w.sw_frame, w.frame, 0) == 0) {
                    src = w.sw_frame;
                } else {
                    src = NULL;
                }
            }
            clock_gettime(CLOCK_MONOTONIC, &t1);
            unsigned long sample = 0;
            if (src && src->format == AV_PIX_FMT_NV12 && test_pix != None) {
                uint8_t *rgb = (uint8_t *)malloc((size_t)fw * (size_t)fh * 4u);
                if (rgb) {
                    nv12_to_bgrx_fallback(src, rgb, fw, fh);
                    clock_gettime(CLOCK_MONOTONIC, &t2);
                    GC gc = XCreateGC(w.dpy, test_pix, 0, NULL);
                    XImage *img = XCreateImage(w.dpy, vis, (unsigned)depth, ZPixmap, 0,
                                               (char *)rgb, (unsigned)fw, (unsigned)fh, 32, 0);
                    if (img) {
                        g_x11_va_err_count = 0;
                        XPutImage(w.dpy, test_pix, gc, img, 0, 0, 0, 0, (unsigned)fw, (unsigned)fh);
                        XSync(w.dpy, False);
                        img->data = NULL;
                        XDestroyImage(img);
                        clock_gettime(CLOCK_MONOTONIC, &t3);
                        XImage *rd = XGetImage(w.dpy, test_pix, 32, 32, 1, 1, AllPlanes, ZPixmap);
                        if (rd) { sample = XGetPixel(rd, 0, 0); XDestroyImage(rd); }
                        if (g_x11_va_err_count == 0 && sample != 0u) ok = true;
                        long xfer_us = (t1.tv_sec - t0.tv_sec) * 1000000L + (t1.tv_nsec - t0.tv_nsec) / 1000L;
                        long conv_us = (t2.tv_sec - t1.tv_sec) * 1000000L + (t2.tv_nsec - t1.tv_nsec) / 1000L;
                        long xput_us = (t3.tv_sec - t2.tv_sec) * 1000000L + (t3.tv_nsec - t2.tv_nsec) / 1000L;
                        printf("SELF_TEST FB xfer=%ldus conv=%ldus xput=%ldus pixmap(32,32)=0x%06lx\n",
                               xfer_us, conv_us, xput_us, sample);
                    }
                    XFreeGC(w.dpy, gc);
                    free(rgb);
                }
            }
        }
        av_frame_unref(w.frame);
    }

    if (test_pix != None) XFreePixmap(w.dpy, test_pix);
    destroy_va_worker(&w);
    return (decoded > 0 && ok) ? 0 : 4;
}
