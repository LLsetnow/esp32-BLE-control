#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "fixture_model.h"
#include "amaran_telink.h"
#include "esp_err.h"

typedef enum {
    BLE_CMD_FIXTURE_UPDATE = 0,
    BLE_CMD_POWER,
    BLE_CMD_MASTER_SYNC,
    BLE_CMD_BLACKOUT,
    BLE_CMD_SCENE_APPLY,
    BLE_CMD_SCENE_SAVE,
    BLE_CMD_FLASH_TEST,
    BLE_CMD_RECONNECT_ALL,
    BLE_CMD_SYS_INFO,
} ble_cmd_type_t;

void ble_mock_driver_start(void);
uint32_t ble_driver_fx_frames(uint8_t slot);

// Continuous edits share a 60 ms window per fixture, regardless of the control.
typedef enum { BLE_UPDATE_IMMEDIATE, BLE_UPDATE_COALESCED } ble_update_policy_t;
void ble_mock_emit_fixture(const fixture_t *f, const char *action_desc, ble_update_policy_t policy);
void ble_emit_power(const fixture_t *f);
void ble_mock_emit_master(uint8_t master_dimmer, bool immediate);
void ble_mock_emit_blackout(bool active);
void ble_emit_scene_frame(const fixture_t *f, bool power);
void ble_mock_emit_scene_apply(const scene_t *sc);
void ble_mock_emit_scene_save(const scene_t *sc);
void ble_mock_emit_flash_test(const fixture_t *f);
void ble_mock_emit_reconnect(bool finished);
void ble_mock_emit_sys(const char *msg);
void ble_driver_on_amaran_status(uint16_t src_addr, int8_t rssi, const amaran_status_t *st);
void ble_driver_on_nanlite_uart_status(uint8_t slot, const uint8_t mac[6], bool connected,
                                       const amaran_status_t *st, uint8_t param);


// Explicit diagnostic only; no pairing/state persistence, dim once and restore.
typedef struct {
    const char *status;
    uint8_t original;
    uint8_t reduced;
    bool restore_sent;
} ble_test_pulse_result_t;
bool ble_driver_can_test_pulse(uint8_t slot);
ble_test_pulse_result_t ble_driver_test_pulse(uint8_t slot);
