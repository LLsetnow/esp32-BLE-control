#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "amaran_telink.h"
#include "fixture_identity.h"
#include "nanlite.h"

#define AMARAN_SLOT_COUNT     10
#define AMARAN_SCAN_MAX_DEVS  12
#define AMARAN_SCAN_UUID_LEN  16

typedef struct {
    bool configured;
    bool local_prov;                        // true = auto-generated standalone Provisioner keys
    uint8_t net_key[16];
    uint8_t app_key[16];
    uint32_t iv_index;
    uint32_t seq_base;                      // Persisted BLE Mesh sequence base
    uint16_t node_addr;                     // ESP32 own unicast addr (default 0x0001)
    bool slot_paired[AMARAN_SLOT_COUNT];    // Whether slot has a real paired/configured device
    uint16_t slot_addr[AMARAN_SLOT_COUNT];  // Unicast addrs (0 = unpaired)
    uint8_t slot_kind[AMARAN_SLOT_COUNT];   // amaran_light_kind_t or godox_slot_kind()
    uint8_t slot_mac[AMARAN_SLOT_COUNT][6]; // Device MAC for dedup/re-pair
    char slot_name[AMARAN_SLOT_COUNT][32];  // Auto-detected or custom name
} amaran_mesh_cfg_t;

typedef struct {
    bool bt_ready;
    bool configured;
    bool provisioned;
    bool local_prov;
    bool scanning;
    uint16_t node_addr;
    uint32_t iv_index;
    uint32_t tx_count;
    uint32_t tx_err_count;
    uint32_t rx_snoop_count;
} amaran_mesh_stats_t;

typedef struct {
    bool     used;
    uint8_t  uuid[AMARAN_SCAN_UUID_LEN];
    uint8_t  addr[6];
    uint8_t  addr_type;
    uint16_t oob_info;
    bool sidus_report;
    amaran_model_t uuid_model;
    uint16_t radio;
    uint8_t manual_radio;
    uint8_t manual_nanlite;
    bool nanlite_uart_svc;
    bool feasy_svc;
    uint16_t proxy_addr;
    bool same_network;
    bool other_network;
    bool can_restore;
    amaran_version_t live_ver;
    fixture_identity_t identity;
    bool paired;
    uint8_t  bearer;        // 0=discovery only, 1=PB-ADV, 2=PB-GATT, 3=BLE UART
    int8_t   rssi;
    uint32_t last_seen_ms;
    char     name[32];      // BLE local name if seen, otherwise empty
} amaran_scan_dev_t;

typedef enum {
    AMARAN_PAIR_IDLE = 0,
    AMARAN_PAIR_PROVISIONING,
    AMARAN_PAIR_COMP_DATA,
    AMARAN_PAIR_APP_KEY,
    AMARAN_PAIR_BIND_MODEL,
    AMARAN_PAIR_SUB_GROUP,
    AMARAN_PAIR_DONE,
    AMARAN_PAIR_FAILED,
    AMARAN_PAIR_RESTORING,
} amaran_pair_state_t;

static inline bool amaran_pair_is_active(amaran_pair_state_t state) {
    return (state >= AMARAN_PAIR_PROVISIONING && state <= AMARAN_PAIR_SUB_GROUP) ||
           state == AMARAN_PAIR_RESTORING;
}

typedef struct {
    amaran_pair_state_t state;
    uint8_t  target_slot;
    uint16_t assigned_addr;
    uint8_t  detected_kind; // amaran_light_kind_t or godox_slot_kind()
    char     device_label[40];
    char     status_msg[80];
} amaran_pair_status_t;

typedef void (*amaran_status_cb_t)(uint16_t src_addr, int8_t rssi, const amaran_status_t *st);

esp_err_t amaran_mesh_init(amaran_status_cb_t status_cb);
bool amaran_mesh_is_ready(void);
void amaran_mesh_get_stats(amaran_mesh_stats_t *out);
const amaran_mesh_cfg_t *amaran_mesh_get_cfg(void);

// Runtime NVS key management
esp_err_t amaran_mesh_set_keys(const uint8_t net_key[16], const uint8_t app_key[16],
                               uint32_t iv_index, uint16_t node_addr);
esp_err_t amaran_mesh_set_slot(uint8_t slot, uint16_t unicast_addr, const char *opt_name);
amaran_model_t amaran_mesh_model_override(uint8_t slot);
amaran_model_t amaran_mesh_model(uint8_t slot);
bool amaran_mesh_get_slot_version(uint8_t slot, amaran_version_t *out);
esp_err_t amaran_mesh_set_model(uint8_t slot, amaran_model_t model);
bool amaran_mesh_update_names(void);
bool amaran_mesh_confirm_color(uint8_t slot, uint16_t addr);
esp_err_t amaran_mesh_unpair_slot(uint8_t slot);
esp_err_t amaran_mesh_unpair_all(void);
esp_err_t amaran_mesh_clear_keys(void);

// Standalone BLE Mesh Provisioner: scan & one-tap auto-slot pair
esp_err_t amaran_mesh_scan_start(void);
esp_err_t amaran_mesh_scan_stop(void);
bool amaran_mesh_is_scanning(void);
bool mesh_last_godox_power(uint8_t slot, bool *on);
esp_err_t mesh_remember_godox_power(uint8_t slot, uint16_t addr, bool on);
esp_err_t mesh_restore_godox(const uint8_t mac[6], uint16_t addr);
esp_err_t mesh_restore_fixture(const uint8_t mac[6], uint16_t addr);
esp_err_t mesh_choose_godox(const uint8_t addr[6], uint8_t radio);
esp_err_t mesh_choose_nanlite(const uint8_t addr[6], uint8_t model_id);
nanlite_transport_t amaran_mesh_nanlite_transport(uint8_t slot);
uint8_t amaran_mesh_nanlite_model(uint8_t slot);
bool amaran_mesh_nanlite_manual(uint8_t slot);
bool amaran_mesh_nanlite_full_state(uint8_t slot);
uint8_t amaran_mesh_nanlite_addr_type(uint8_t slot);
esp_err_t amaran_mesh_set_nanlite_model(uint8_t slot, uint8_t model_id);
esp_err_t amaran_mesh_set_nanlite_slot(uint8_t slot, nanlite_transport_t transport,
                                       uint8_t model_id, uint16_t unicast_addr,
                                       const uint8_t mac[6], uint8_t addr_type,
                                       const char *opt_name);
esp_err_t amaran_mesh_pair_nanlite_uart(const uint8_t mac[6]);
int amaran_mesh_get_scan_list(amaran_scan_dev_t *out, int max_count);
esp_err_t amaran_mesh_pair_auto_by_uuid(const uint8_t uuid[AMARAN_SCAN_UUID_LEN]);
esp_err_t amaran_mesh_pair_auto(int scan_idx);
esp_err_t amaran_mesh_pair_start(uint8_t slot, int scan_idx);
void amaran_mesh_pair_cancel(void);
void amaran_mesh_get_pair_status(amaran_pair_status_t *out);

// Real Telink 1-byte 0x26 BLE Mesh TX commands
esp_err_t amaran_mesh_send_onoff(uint16_t dst, bool on);
esp_err_t amaran_mesh_send_brightness(uint16_t dst, uint8_t pct);
esp_err_t amaran_mesh_send_cct(uint16_t dst, uint16_t kelvin, uint8_t pct, int gm_neg100_pos100);
esp_err_t amaran_mesh_send_hsi(uint16_t dst, uint16_t hue_deg, uint8_t sat_pct, uint8_t pct);
esp_err_t amaran_mesh_send_version_req(uint16_t dst);
esp_err_t amaran_mesh_send_fx_frame(uint8_t slot, uint16_t dst, uint8_t frame[10]);
esp_err_t amaran_mesh_send_status_req(uint16_t dst);
void amaran_mesh_poll_all(void);
void amaran_mesh_schedule_refresh(void);
