#pragma once

#include "amaran_mesh.h"
#include "godox.h"
#include "nanlite.h"
#include "nanlite_gatt.h"
#include "ui_text.h"

#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_ble_mesh_defs.h"
#include "esp_ble_mesh_common_api.h"
#include "esp_ble_mesh_networking_api.h"
#include "esp_ble_mesh_provisioning_api.h"
#include "esp_ble_mesh_config_model_api.h"
#include "esp_ble_mesh_ble_api.h"

#define DEFAULT_NODE_ADDR        0x0001
#define NET_KEY_INDEX            0x0000
#define APP_KEY_INDEX            0x0000
#define NANLITE_APP_KEY_INDEX    0x0001
#define GROUP_ALL_ADDR           0xC000
#define REFRESH_DEBOUNCE_US      (600 * 1000)
#define POLL_INTERVAL_MS         12000
#define PAIR_WATCHDOG_US         (25 * 1000 * 1000)
#define CFG_MAX_RETRIES          3
// Telink Sidus Mesh uses 1-byte opcode 0x26 (+ 10-byte payload = 11 bytes unsegmented!)
#define AMARAN_TELINK_OPCODE     AMARAN_VENDOR_OPCODE_BYTE
#define AMARAN_TELINK_VND_OP3    ESP_BLE_MESH_MODEL_OP_3(AMARAN_VENDOR_OPCODE_BYTE, AMARAN_VENDOR_COMPANY_ID)
#define GODOX_OP ESP_BLE_MESH_MODEL_OP_3(GODOX_REQUEST, GODOX_COMPANY_ID)
#define GODOX_REPLY ESP_BLE_MESH_MODEL_OP_3(GODOX_RESPONSE, GODOX_COMPANY_ID)
#define NANLITE_OP ESP_BLE_MESH_MODEL_OP_3(NANLITE_MESH_OPCODE, NANLITE_MESH_COMPANY_ID)

typedef struct {
    uint16_t addr;
    uint8_t mac[6];
    uint8_t model;
} model_override_t;
// BLE Name cache (populated during active BLE scan from AD 0x08 / 0x09 / 0x16 / 0xFF)
#define NAME_CACHE_MAX 24
typedef struct {
    bool    used;
    bool    complete;
    bool    sidus_report;
    bool    same_network;
    bool    other_network;
    bool    ver_probed;
    bool    nanlite_uart_svc;
    bool    feasy_svc;
    uint8_t addr_type;
    uint8_t manual_nanlite;
    amaran_model_t uuid_model;
    uint16_t radio;
    uint16_t reported_addr;
    uint32_t proxy_seen;
    uint32_t report_seen;
    uint32_t ver_probe_ms;
    amaran_version_t live_ver;
    int8_t  rssi;
    uint32_t seen;
    uint8_t addr[6];
    char    name[32];
} ble_name_entry_t;

// Dynamic model binding queue populated from Composition Data Page 0
#define MAX_BIND_MODELS 8
typedef struct {
    uint16_t elem_addr;
    uint16_t cid;       // 0xFFFF = SIG model, else Vendor CID (e.g. 0x0211)
    uint16_t model_id;
    bool     sub_group; // Also subscribe to 0xC000?
} bind_model_item_t;

typedef struct {
    amaran_pair_state_t state;
    uint8_t  target_slot;
    uint16_t assigned_addr;
    uint8_t  detected_kind;
    amaran_model_t amaran_model;
    const godox_model_t *godox;
    bool     nanlite_mesh;
    uint8_t  nanlite_model;
    bool     nanlite_manual;
    uint8_t  addr_type;
    uint8_t  uuid[16];
    uint8_t  addr[6];
    char     ble_name[32];
    char     device_label[40];
    char     status_msg[80];
    bind_model_item_t models[MAX_BIND_MODELS];
    int      model_count;
    int      bind_idx;
    int      sub_idx;
    int      retries;
    bool restore_reply;
    amaran_version_t restore_ver;
} mesh_pair_context_t;

// Runtime containers are private to the Mesh component. Persist individual
// versioned records only. Callers of *_locked must hold mesh_lock_state().
extern mesh_pair_context_t mesh_pair;
extern bool mesh_restore_running;

typedef struct {
    amaran_mesh_cfg_t cfg;
    nanlite_slot_meta_t nanlite[AMARAN_SLOT_COUNT];
    uint8_t nl_app_key[16];
    bool nl_key_valid, nl_bound;
    uint8_t ml100bi[AMARAN_SCAN_MAX_DEVS][6];
    model_override_t models[AMARAN_SLOT_COUNT];
    amaran_version_t slot_ver[AMARAN_SLOT_COUNT];
} mesh_config_t;
extern mesh_config_t mesh_config;

typedef struct {
    TaskHandle_t poll_task;
    bool godox_query_cct[AMARAN_SLOT_COUNT];
    bool godox_hsi[AMARAN_SLOT_COUNT];
    bool nl_full_state[AMARAN_SLOT_COUNT];
    bool nl_app_key_added;
    bool caps_pending;
    amaran_status_cb_t status_cb;
    bool bt_ready;
    bool provisioned;
    bool app_key_added;
    uint32_t tx_count;
    uint32_t tx_err_count;
    uint32_t rx_snoop_count;
    esp_timer_handle_t refresh_timer;
    esp_timer_handle_t pair_watchdog;
    esp_timer_handle_t post_prov_timer;
} mesh_runtime_t;
extern mesh_runtime_t mesh_runtime;

typedef struct {
    bool name_probe;
    bool names_pending;
    bool scanning;
    ble_name_entry_t name_cache[NAME_CACHE_MAX];
    // Unprovisioned Mesh devices discovered during scan
    amaran_scan_dev_t scan_list[AMARAN_SCAN_MAX_DEVS];
    volatile bool request_names;
} mesh_discovery_t;
extern mesh_discovery_t mesh_discovery;

uint32_t mesh_now_ms(void);
void mesh_lock_state(void);
void mesh_unlock_state(void);
void mesh_ensure_slot_registered_in_pvnr(uint16_t uaddr);
void mesh_register_all_slots_in_pvnr(void);
void mesh_sync_provisioner_keys_now(void);
void mesh_forget_godox_power(uint8_t slot);
esp_err_t mesh_save_cfg_nvs(void);
void mesh_load_nanlite_key(void);
amaran_light_kind_t mesh_kind_from_name(const char *name);
void mesh_load_cfg_nvs(void);
void mesh_maybe_bump_seq_nvs(void);
esp_err_t mesh_save_nanlite_slot(uint8_t slot, nanlite_transport_t transport,
                                       uint8_t model_id, uint16_t unicast_addr,
                                       const uint8_t mac[6], uint8_t addr_type,
                                       const char *opt_name, bool manual);
esp_err_t mesh_start_name_scan(esp_ble_mesh_ble_scan_param_t *params);
void mesh_stop_name_scan(void);
void mesh_ble_scan_cb(esp_ble_mesh_ble_cb_event_t event,
                        esp_ble_mesh_ble_cb_param_t *param);
void mesh_record_unprov_device(const uint8_t uuid[16], const uint8_t addr[6],
                                 uint8_t addr_type, uint16_t oob_info,
                                 esp_ble_mesh_prov_bearer_t bearer, int8_t rssi);
amaran_model_t mesh_retired_amaran_model_locked(const uint8_t addr[6]);
void mesh_identify_scan_locked(amaran_scan_dev_t *dev);
void mesh_probe_sidus_versions_task(void);
void mesh_post_prov_timer_cb(void *arg);
void mesh_pair_watchdog_cb(void *arg);
void mesh_prov_cb(esp_ble_mesh_prov_cb_event_t event,
                    esp_ble_mesh_prov_cb_param_t *param);
void mesh_cfg_cli_cb(esp_ble_mesh_cfg_client_cb_event_t event,
                       esp_ble_mesh_cfg_client_cb_param_t *param);
int mesh_restore_slot_locked(const uint8_t mac[6], uint16_t addr, uint32_t now,
                               const godox_model_t **out_godox,
                               amaran_model_t *out_amaran,
                               amaran_version_t *out_ver);
void mesh_restore_fixture_task(void);
void mesh_custom_model_cb(esp_ble_mesh_model_cb_event_t event,
                            esp_ble_mesh_model_cb_param_t *param);
int mesh_godox_slot(uint16_t addr);
const godox_model_t *mesh_godox_node(uint16_t addr);
int mesh_nanlite_mesh_slot(uint16_t addr);
bool mesh_is_nanlite_slot(uint8_t slot);
esp_err_t mesh_send_godox(uint16_t dst, uint8_t frame[GODOX_FRAME_SIZE]);

esp_ble_mesh_model_t *mesh_config_client(void);
esp_ble_mesh_model_t *mesh_vendor_model(bool nanlite);
