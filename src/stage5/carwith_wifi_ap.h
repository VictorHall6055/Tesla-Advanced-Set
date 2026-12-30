#ifndef CARWITH_WIFI_AP_H
#define CARWITH_WIFI_AP_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char     ifname[32];
    char     ssid[64];
    char     psk[64];
    char     bssid[32];
    char     ip[32];
    uint16_t freq_mhz;
    bool     using_dedicated_ap;
} carwith_wifi_ap_info_t;

typedef struct carwith_wifi_ap carwith_wifi_ap_t;

carwith_wifi_ap_t *carwith_wifi_ap_start(const char *ssid, const char *psk, uint16_t freq_mhz);
bool               carwith_wifi_ap_reconfigure(carwith_wifi_ap_t *ap, bool enabled, const char *psk, bool share_net);
bool               carwith_wifi_ap_get_info(const carwith_wifi_ap_t *ap, carwith_wifi_ap_info_t *out);
void               carwith_wifi_ap_stop(carwith_wifi_ap_t *ap);

#ifdef __cplusplus
}
#endif

#endif /* CARWITH_WIFI_AP_H */
