#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "amaran_telink.h"
#include "nanlite.h"

#define NANLITE_GATT_MAX_LINKS 3

typedef void (*nanlite_gatt_status_cb_t)(uint8_t slot, const uint8_t mac[6], bool connected,
                                         const amaran_status_t *st, uint8_t param);

esp_err_t nanlite_gatt_init(nanlite_gatt_status_cb_t cb);
void nanlite_gatt_set_paused(bool paused);
void nanlite_gatt_sync_slots(void);
bool nanlite_gatt_is_connected(uint8_t slot);

// Direct BLE UART (0003cdd0) commands
esp_err_t nanlite_gatt_send_power(uint8_t slot, bool on, uint8_t restore_pct);
esp_err_t nanlite_gatt_send_brightness(uint8_t slot, uint8_t pct);
esp_err_t nanlite_gatt_send_cct(uint8_t slot, uint8_t pct, uint16_t kelvin, int gm);
esp_err_t nanlite_gatt_send_hsi(uint8_t slot, uint8_t pct, uint16_t hue_deg, uint8_t sat_pct);
esp_err_t nanlite_gatt_poll_slot(uint8_t slot);
void nanlite_gatt_poll_all(void);
