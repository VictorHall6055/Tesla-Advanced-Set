#define _POSIX_C_SOURCE 200809L
#include "iccoa_audio.h"
#include "iccoa_common.h"
#include "iccoa_crypto.h"
#include "iccoa_nvdec.h"
#include "iccoa_session.h"
#include "linux_aoa_usb.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define TAG "AOA_PROBE"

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

static void print_stats_summary(iccoa_session_t *sess, iccoa_nvdec_t *nvdec, iccoa_audio_t *audio) {
    iccoa_session_stats_t sst;
    iccoa_nvdec_stats_t nst;
    iccoa_audio_silence_telemetry_t atel;
    iccoa_session_get_stats(sess, &sst);
    iccoa_nvdec_get_stats(nvdec, &nst);
    iccoa_audio_get_silence_telemetry(audio, &atel);

    ICCOA_LOGI(TAG,
        "STATS: state=%d auth=%d quick=%d modes=%d rtsp_play=%d m6_ok=%d m6_403=%d vid_active=%d | "
        "MUX rx=%llu tx=%llu err=%llu | RTP chunks=%llu loss=%llu idr_tx=%llu | "
        "NVDEC dec=%ux%u sps=%uB pps=%uB bytes=%llu frames=%llu | AUDIO aac=%llu media=%llu",
        (int)sst.state, sst.auth_confirmed ? 1 : 0, sst.was_quick_reconnect ? 1 : 0,
        sst.negotiated_work_modes, sst.rtsp_playing ? 1 : 0, sst.rtsp_m6_ok ? 1 : 0,
        sst.rtsp_m6_403 ? 1 : 0, sst.video_active ? 1 : 0,
        (unsigned long long)sst.mux.frames_rx, (unsigned long long)sst.mux.frames_tx,
        (unsigned long long)sst.media_decrypt_errors,
        (unsigned long long)sst.rtp_chunks_rx, (unsigned long long)sst.video_loss_events,
        (unsigned long long)sst.idr_reqs_tx,
        (unsigned)nst.dec_w, (unsigned)nst.dec_h,
        (unsigned)nst.cached_sps_len, (unsigned)nst.cached_pps_len,
        (unsigned long long)nst.bytes_fed, (unsigned long long)nst.frames_decoded,
        (unsigned long long)atel.music_aac_rx_count, (unsigned long long)atel.music_frames_in);
}

int main(int argc, char **argv) {
    int duration_s = 25;
    int width = 1180;
    int height = 1020;
    int fps = 60;
    int dpi = 240;
    uint16_t target_vid = 0x2717u; /* Xiaomi default; pass --vid 0 for all ICCOA VIDs */
    bool reset_aoa = false;
    const char *pin_override = NULL;
    const char *log_path = "/tmp/carwith-0.1.0/logs/aoa_probe.log";
    const char *state_dir = "/tmp/carwith-0.1.0/state";

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--duration") == 0 && i + 1 < argc) {
            duration_s = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--reset-aoa") == 0) {
            reset_aoa = true;
        } else if (strcmp(argv[i], "--w") == 0 && i + 1 < argc) {
            width = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--h") == 0 && i + 1 < argc) {
            height = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--fps") == 0 && i + 1 < argc) {
            fps = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--dpi") == 0 && i + 1 < argc) {
            dpi = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--vid") == 0 && i + 1 < argc) {
            target_vid = (uint16_t)strtoul(argv[++i], NULL, 0);
        } else if (strcmp(argv[i], "--pin") == 0 && i + 1 < argc) {
            pin_override = argv[++i];
        } else if (strcmp(argv[i], "--log") == 0 && i + 1 < argc) {
            log_path = argv[++i];
        }
    }

    mkdir_p("/tmp/carwith-0.1.0/logs");
    mkdir_p(state_dir);

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);

    iccoa_log_init(log_path, ICCOA_LOG_INFO, true);

    iccoa_config_t cfg;
    iccoa_config_init_defaults(&cfg);
    static const uint8_t tesla_id[6] = { 'T', 'S', 'L', 'A', '0', '1' };
    iccoa_config_set_car_id(&cfg, tesla_id);
    snprintf(cfg.short_name, sizeof(cfg.short_name), "Tesla");
    snprintf(cfg.model_id, sizeof(cfg.model_id), "00000000");
    snprintf(cfg.persist_dir, sizeof(cfg.persist_dir), "%s", state_dir);
    snprintf(cfg.log_path, sizeof(cfg.log_path), "%s", log_path);
    cfg.video_w  = (uint16_t)width;
    cfg.video_h  = (uint16_t)height;
    cfg.screen_w = (uint16_t)width;
    cfg.screen_h = (uint16_t)height;
    cfg.dpi      = (uint16_t)dpi;
    cfg.real_dpi = (uint16_t)dpi;
    cfg.fps      = (uint8_t)fps;
    cfg.work_modes = ICCOA_WORK_MODE_NORMAL_CAST | ICCOA_WORK_MODE_APP_FULLSCREEN;
    cfg.support_hevc = false;

    iccoa_crypto_ctx_t crypto;
    if (iccoa_crypto_init(&crypto, state_dir) != ICCOA_OK) {
        ICCOA_LOGE(TAG, "iccoa_crypto_init failed");
        return 1;
    }
    if (iccoa_crypto_load_or_create_identity(&crypto, &cfg) != ICCOA_OK) {
        ICCOA_LOGW(TAG, "load_or_create_identity returned non-OK (continuing)");
    }

    char computed_pin[16] = {0};
    iccoa_crypto_calc_usb_pin(cfg.car_id_bytes, computed_pin);
    ICCOA_LOGI(TAG, "CarWith AOA Probe start: dur=%ds %dx%d@%dfps dpi=%d work_modes=0x%x car_id=%.12s usb_pin=%s target_vid=0x%04x",
               duration_s, width, height, fps, dpi, (unsigned)cfg.work_modes,
               cfg.car_id, pin_override ? pin_override : computed_pin, (unsigned)target_vid);

    linux_aoa_usb_cfg_t ucfg;
    memset(&ucfg, 0, sizeof(ucfg));
    ucfg.cfg         = &cfg;
    ucfg.target_vid  = target_vid;
    ucfg.aoa_wait_ms = 10000u;

    linux_aoa_usb_t *usb = linux_aoa_usb_create(&ucfg);
    if (!usb) {
        ICCOA_LOGE(TAG, "linux_aoa_usb_create failed");
        iccoa_crypto_free(&crypto);
        return 1;
    }

    if (reset_aoa) {
        (void)linux_aoa_usb_reset_existing_aoa(usb);
    }

    uint64_t wait_end = iccoa_monotonic_ms() + 12000u;
    int crc = ICCOA_ERR_NOT_FOUND;
    while (!g_stop) {
        crc = linux_aoa_usb_connect(usb);
        if (crc == ICCOA_OK || iccoa_monotonic_ms() >= wait_end) {
            break;
        }
        iccoa_sleep_ms(300u);
    }
    if (crc != ICCOA_OK) {
        ICCOA_LOGE(TAG, "Failed to attach AOA device (rc=%d). Check USB data cable / unlock phone / allow USB prompt.", crc);
        linux_aoa_usb_destroy(usb);
        iccoa_crypto_free(&crypto);
        iccoa_log_close();
        return 2;
    }

    iccoa_nvdec_config_t nvcfg;
    memset(&nvcfg, 0, sizeof(nvcfg));
    nvcfg.win_w = width;
    nvcfg.win_h = height;
    iccoa_nvdec_t *nvdec = iccoa_nvdec_create(&nvcfg);

    iccoa_audio_config_t aucfg;
    memset(&aucfg, 0, sizeof(aucfg));
    iccoa_audio_t *audio = iccoa_audio_create(&aucfg);

    iccoa_session_options_t sopts;
    memset(&sopts, 0, sizeof(sopts));
    sopts.cfg                         = &cfg;
    sopts.crypto                      = &crypto;
    sopts.nvdec                       = nvdec;
    sopts.audio                       = audio;
    sopts.probed_vid                  = linux_aoa_usb_get_probed_vid(usb);
    sopts.usb_idle_timeout_ms         = 45000u;
    sopts.heartbeat_ms                = ICCOA_HEARTBEAT_INTERVAL_MS;
    sopts.rtsp_activate_delay_ms      = ICCOA_DEFAULT_RTSP_DELAY_MS;
    sopts.pin_override                = pin_override;
    sopts.disable_bridge_flags        = true;
    sopts.flag_native59_path          = "/tmp/carwith-0.1.0/state/native59_enable";
    sopts.flag_video_active_path      = "/tmp/carwith-0.1.0/state/video_active";
    sopts.flag_intercept_path         = "/tmp/carwith-0.1.0/state/probe_intercept";
    sopts.flag_require_hb_path        = "/tmp/carwith-0.1.0/state/require_hb";
    sopts.flag_quiet_path             = "/tmp/carwith-0.1.0/state/probe_quiet";
    sopts.flag_no_audio_watchdog_path = "/tmp/carwith-0.1.0/state/no_audio_wd";
    sopts.idr_req_path                = "/tmp/carwith-0.1.0/state/idr_req";

    iccoa_session_t *sess = iccoa_session_create(linux_aoa_usb_as_transport(usb), &sopts);
    if (!sess) {
        ICCOA_LOGE(TAG, "iccoa_session_create failed");
        iccoa_audio_destroy(audio);
        iccoa_nvdec_destroy(nvdec);
        linux_aoa_usb_destroy(usb);
        iccoa_crypto_free(&crypto);
        iccoa_log_close();
        return 3;
    }

    iccoa_vehicle_status_t init_st;
    memset(&init_st, 0, sizeof(init_st));
    init_st.valid = 1;
    init_st.iccoa_gear = 0; /* P */
    snprintf(init_st.gear_str, sizeof(init_st.gear_str), "P");
    init_st.standstill = 1;
    iccoa_session_on_vehicle_status(sess, &init_st);

    uint64_t end_ms = iccoa_monotonic_ms() + (uint64_t)duration_s * 1000u;
    uint64_t last_print = iccoa_monotonic_ms();
    bool idr_kicked = false;

    while (!g_stop && iccoa_session_is_alive(sess) && iccoa_monotonic_ms() < end_ms) {
        int prc = iccoa_session_poll_once(sess, 5u);
        if (prc < 0) break;
        for (int b = 0; prc > 0 && b < 64 && !g_stop && iccoa_session_is_alive(sess); b++) {
            prc = iccoa_session_poll_once(sess, 0u);
        }
        uint64_t now = iccoa_monotonic_ms();
        if (iccoa_session_tick(sess, now) != ICCOA_OK) break;

        iccoa_session_stats_t sst;
        iccoa_session_get_stats(sess, &sst);
        if (!idr_kicked && sst.rtsp_playing && (now + ((uint64_t)duration_s * 1000u - 3000u)) < end_ms) {
            idr_kicked = true;
            (void)iccoa_session_request_idr(sess, "probe_initial_idr");
        }
        if (now - last_print >= 2000u) {
            last_print = now;
            print_stats_summary(sess, nvdec, audio);
        }
    }

    print_stats_summary(sess, nvdec, audio);
    iccoa_session_stats_t final_sst;
    iccoa_session_get_stats(sess, &final_sst);

    iccoa_session_disconnect(sess);
    iccoa_session_destroy(sess);
    iccoa_audio_destroy(audio);
    iccoa_nvdec_destroy(nvdec);
    linux_aoa_usb_destroy(usb);
    iccoa_crypto_free(&crypto);

    ICCOA_LOGI(TAG, "Probe finished cleanly.");
    iccoa_log_close();
    return final_sst.auth_confirmed ? 0 : 4;
}
