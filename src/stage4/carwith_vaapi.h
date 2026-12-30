#ifndef CARWITH_VAAPI_H
#define CARWITH_VAAPI_H

#include "iccoa_nvdec.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Set live link state banner published by carwith-vaapi onto RootWindow (_CARWITH_LINK_STATUS_V1) */
void carwith_vaapi_publish_status(iccoa_nvdec_t *ctx, int link_state, int fps, const char *peer_desc);

/* Notify VAAPI presenter to immediately re-read _CARWITH_SURFACE_V1 (e.g. after window resize/remap) */
void carwith_vaapi_refresh_surface(iccoa_nvdec_t *ctx);

/* Signal transport packet loss so decoder holds last clean frame until next IDR (zero macroblocking) */
void carwith_vaapi_notify_loss(iccoa_nvdec_t *ctx);

/* Atomically consume pending IDR recovery request from decoder (returns 1 if IDR needed, else 0) */
int carwith_vaapi_take_idr_request(iccoa_nvdec_t *ctx);

/* Direct single-shot self-test against DISPLAY=:0 (decode H.264 Annex-B -> vaPutSurface onto Pixmap).
 * Returns 0 on verified VAAPI hardware decode + X11 Pixmap blit pass. */
int carwith_vaapi_self_test(const uint8_t *h264_annexb, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* CARWITH_VAAPI_H */
