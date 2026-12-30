#ifndef CARWITH_ALSA_H
#define CARWITH_ALSA_H

#include "iccoa_audio.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Self-test opening the Atom ALSA dmix PCM (default "app_out_chromium",
 * fallback "app_out_media1"), configuring 48kHz S16_LE stereo, running
 * a synthetic FAAD2/mixer pull, and writing 100ms of clean digital silence.
 * Returns 0 on success.
 */
int carwith_alsa_self_test(const char *dev_override);

#ifdef __cplusplus
}
#endif

#endif /* CARWITH_ALSA_H */
