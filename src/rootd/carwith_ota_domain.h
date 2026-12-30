#ifndef CARWITH_OTA_DOMAIN_H
#define CARWITH_OTA_DOMAIN_H

#include <stdbool.h>

/* 1 = our /etc/hosts overlay is mounted, 0 = absent, -1 = unexpected state. */
int carwith_ota_domain_status(void);

/* Bind-mount a private hosts copy that blackholes va.tesla.cn, or remove it.
 * The factory /etc/hosts in squashfs is never written. */
bool carwith_ota_domain_set(bool enabled);

#endif /* CARWITH_OTA_DOMAIN_H */
