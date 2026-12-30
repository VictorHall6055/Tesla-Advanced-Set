#ifndef CARWITH_BSA_BLE_H
#define CARWITH_BSA_BLE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char     car_name[32];
    char     ssid[64];
    char     psk[64];
    char     bssid[32];
    char     ip[32];
    uint16_t freq_mhz;
    uint16_t auth_port;
    int32_t  wifi_type; /* 1002 = SoftAP, 1001 = P2P */
} carwith_ble_wifi_info_t;

typedef struct carwith_bsa_ble carwith_bsa_ble_t;

carwith_bsa_ble_t *carwith_bsa_ble_create(const carwith_ble_wifi_info_t *info);
void               carwith_bsa_ble_update_wifi(carwith_bsa_ble_t *ctx, const carwith_ble_wifi_info_t *info);
void               carwith_bsa_ble_set_advertising(carwith_bsa_ble_t *ctx, bool enable);
void               carwith_bsa_ble_poll_reconnect(carwith_bsa_ble_t *ctx);
bool               carwith_bsa_ble_get_bd_addr(const carwith_bsa_ble_t *ctx, uint8_t out_6b[6]);
bool               carwith_bsa_ble_is_ready(const carwith_bsa_ble_t *ctx);
void               carwith_bsa_ble_destroy(carwith_bsa_ble_t *ctx);

#ifdef __cplusplus
}
#endif

#endif /* CARWITH_BSA_BLE_H */
