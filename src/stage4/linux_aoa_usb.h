#ifndef CARWITH_LINUX_AOA_USB_H
#define CARWITH_LINUX_AOA_USB_H

#include <stdbool.h>
#include <stdint.h>

#include "iccoa_usb_aoa.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct linux_aoa_usb linux_aoa_usb_t;

typedef struct {
    const iccoa_config_t *cfg;
    uint16_t              target_vid;      /* 0 = any ICCOA supported phone VID */
    uint32_t              aoa_wait_ms;     /* wait after AOA_START (default 10000ms) */
} linux_aoa_usb_cfg_t;

linux_aoa_usb_t *linux_aoa_usb_create(const linux_aoa_usb_cfg_t *cfg);
void             linux_aoa_usb_destroy(linux_aoa_usb_t *u);

/* Scan USB bus: attach existing 18D1:2D0x AOA device, OR switch phone to AOA and wait for re-enum.
 * Returns ICCOA_OK if attached and ready, ICCOA_ERR_NOT_FOUND if no candidate device present. */
int              linux_aoa_usb_connect(linux_aoa_usb_t *u);
int              linux_aoa_usb_reset_existing_aoa(linux_aoa_usb_t *u);
void             linux_aoa_usb_disconnect(linux_aoa_usb_t *u);

bool             linux_aoa_usb_is_connected(const linux_aoa_usb_t *u);
uint16_t         linux_aoa_usb_get_vid(const linux_aoa_usb_t *u);
uint16_t         linux_aoa_usb_get_pid(const linux_aoa_usb_t *u);
uint16_t         linux_aoa_usb_get_probed_vid(const linux_aoa_usb_t *u);
uint32_t         linux_aoa_usb_cooldown_left_ms(const linux_aoa_usb_t *u);

iccoa_transport_t linux_aoa_usb_as_transport(linux_aoa_usb_t *u);

#ifdef __cplusplus
}
#endif

#endif /* CARWITH_LINUX_AOA_USB_H */
