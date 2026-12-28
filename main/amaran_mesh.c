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
#include "esp_random.h"
#include "esp_timer.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_bt_device.h"

#include "esp_ble_mesh_defs.h"
#include "esp_ble_mesh_common_api.h"
#include "esp_ble_mesh_networking_api.h"
#include "esp_ble_mesh_provisioning_api.h"
#include "esp_ble_mesh_config_model_api.h"
#include "esp_ble_mesh_ble_api.h"

// ESP-IDF v6.1.1 internal headers for zero-IDF-patch status snooping & Provisioner node registration
#include "mesh/adapter.h"
#include "net.h"
#include "crypto.h"
#include "access.h"
#include "pvnr_mgmt.h"

static const char *TAG = "AMARAN_MESH";

#define NVS_NAMESPACE            "amaran_mesh"
#define NVS_KEY_CFG              "cfg_v6"
#define NVS_KEY_CFG_V5           "cfg_v5"
#define NVS_KEY_CFG_V4           "cfg_v4"
#define NVS_KEY_CFG_V3           "cfg_v3"
#define DEFAULT_NODE_ADDR        0x0001
#define NET_KEY_INDEX            0x0000
#define APP_KEY_INDEX            0x0000
#define NANLITE_APP_KEY_INDEX    0x0001
#define GROUP_ALL_ADDR           0xC000
#define SEQ_STORE_STEP           1024
#define REFRESH_DEBOUNCE_US      (600 * 1000)
#define POLL_INTERVAL_MS         12000
#define PAIR_WATCHDOG_US         (25 * 1000 * 1000)
#define CFG_MAX_RETRIES          3
// Telink Sidus Mesh uses 1-byte opcode 0x26 (+ 10-byte payload = 11 bytes unsegmented!)
#define AMARAN_TELINK_OPCODE     AMARAN_VENDOR_OPCODE_BYTE
#define AMARAN_TELINK_VND_OP3    ESP_BLE_MESH_MODEL_OP_3(AMARAN_VENDOR_OPCODE_BYTE, AMARAN_VENDOR_COMPANY_ID)

// Internal state
static amaran_mesh_cfg_t s_cfg;

static bool s_godox_hsi[AMARAN_SLOT_COUNT];
static bool s_godox_query_cct[AMARAN_SLOT_COUNT];

static int godox_slot(uint16_t addr) {
    for (int i = 0; i < AMARAN_SLOT_COUNT; ++i)
        if (s_cfg.slot_paired[i] && s_cfg.slot_addr[i] == addr && godox_saved(s_cfg.slot_kind[i]))
            return i;
    return -1;
}

static const godox_model_t *godox_node(uint16_t addr) {
    int slot = godox_slot(addr);
    return slot < 0 ? NULL : godox_saved(s_cfg.slot_kind[slot]);
}

#define GODOX_OP ESP_BLE_MESH_MODEL_OP_3(GODOX_REQUEST, GODOX_COMPANY_ID)
#define GODOX_REPLY ESP_BLE_MESH_MODEL_OP_3(GODOX_RESPONSE, GODOX_COMPANY_ID)
#define NANLITE_OP ESP_BLE_MESH_MODEL_OP_3(NANLITE_MESH_OPCODE, NANLITE_MESH_COMPANY_ID)

// Separate NVS metadata for Nanlite / Nanlux slots (keeps cfg_v6 untouched for Amaran/Godox)
#define NVS_KEY_NANLITE     "nanlite_v1"
#define NVS_KEY_NL_APP "nl_app_v1"
static nanlite_slot_meta_t s_nanlite[AMARAN_SLOT_COUNT];
static uint8_t s_nl_app_key[16];
static bool s_nl_key_valid, s_nl_bound;
static bool s_nl_full_state[AMARAN_SLOT_COUNT];
static uint8_t s_nl_query_index[AMARAN_SLOT_COUNT];

bool amaran_mesh_nanlite_full_state(uint8_t slot) {
    return slot < AMARAN_SLOT_COUNT && s_nl_full_state[slot];
}

static uint8_t s_nanlite_roll = 1;
static bool s_nl_app_key_added = false;

static int nanlite_mesh_slot(uint16_t addr) {
    if (addr < 0x0002) return -1;
    for (int i = 0; i < AMARAN_SLOT_COUNT; ++i) {
        if (s_cfg.slot_paired[i] && s_cfg.slot_addr[i] == addr &&
            s_nanlite[i].transport == NANLITE_TRANSPORT_MESH &&
            s_nanlite[i].mesh_addr == addr) {
            return i;
        }
    }
    return -1;
}

static bool is_nanlite_slot(uint8_t slot) {
    return amaran_mesh_nanlite_transport(slot) != NANLITE_TRANSPORT_NONE;
}

// Keep cfg_v6 and scene blobs compatible with older 5-slot NVS records via migration.
// Bind each override to the paired node; local model confirmations stay independent of Mesh keys.
#define NVS_KEY_ML100BI "ml100bi_v1"
static uint8_t s_ml100bi[AMARAN_SCAN_MAX_DEVS][6];
#define NVS_KEY_MODELS    "models_v2"
#define NVS_KEY_MODELS_V1 "models_v1"
typedef struct {
    uint16_t addr;
    uint8_t mac[6];
    uint8_t model;
} model_override_t;
static model_override_t s_models[AMARAN_SLOT_COUNT];
static amaran_version_t s_slot_ver[AMARAN_SLOT_COUNT];
static bool s_name_probe;
static bool s_names_pending;
static bool s_caps_pending;
static amaran_status_cb_t s_status_cb = NULL;
static bool s_bt_ready = false;
static bool s_provisioned = false;
static bool s_app_key_added = false;
static bool s_scanning = false;
static uint32_t s_tx_count = 0;
static uint32_t s_tx_err_count = 0;
static uint32_t s_rx_snoop_count = 0;
static esp_timer_handle_t s_refresh_timer = NULL;
static TaskHandle_t s_poll_task;
static esp_timer_handle_t s_pair_watchdog = NULL;
static esp_timer_handle_t s_post_prov_timer = NULL;
static SemaphoreHandle_t s_lock = NULL;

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

static ble_name_entry_t s_name_cache[NAME_CACHE_MAX];
static int s_name_cache_next = 0;

// Unprovisioned Mesh devices discovered during scan
static amaran_scan_dev_t s_scan_list[AMARAN_SCAN_MAX_DEVS];

// Dynamic model binding queue populated from Composition Data Page 0
#define MAX_BIND_MODELS 8
typedef struct {
    uint16_t elem_addr;
    uint16_t cid;       // 0xFFFF = SIG model, else Vendor CID (e.g. 0x0211)
    uint16_t model_id;
    bool     sub_group; // Also subscribe to 0xC000?
} bind_model_item_t;

static struct {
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
} s_pair;
// Guard the short interval between cancellation and release of a probe node.
static bool s_restore_running;

// BLE Mesh stack composition (Provisioner + Config Server + Config Client + Telink Vendor Model)
static uint8_t s_dev_uuid[16] = { 0xA4, 0xC1, 0x38, 0xE5, 0x32, 0x53 };

static esp_ble_mesh_cfg_srv_t s_cfg_srv = {
    .net_transmit     = ESP_BLE_MESH_TRANSMIT(2, 20),
    .relay            = ESP_BLE_MESH_RELAY_DISABLED,
    .relay_retransmit = ESP_BLE_MESH_TRANSMIT(2, 20),
    .beacon           = ESP_BLE_MESH_BEACON_ENABLED,
    .gatt_proxy       = ESP_BLE_MESH_GATT_PROXY_NOT_SUPPORTED,
    .friend_state     = ESP_BLE_MESH_FRIEND_NOT_SUPPORTED,
    .default_ttl      = 7,
};

static esp_ble_mesh_client_t s_cfg_cli;

static const esp_ble_mesh_client_op_pair_t s_vnd_op_pair[] = {
    { AMARAN_TELINK_OPCODE, AMARAN_TELINK_OPCODE },
    { GODOX_OP, GODOX_REPLY },
};

static esp_ble_mesh_client_t s_vnd_cli = {
    .op_pair_size = ARRAY_SIZE(s_vnd_op_pair),
    .op_pair      = s_vnd_op_pair,
};

static esp_ble_mesh_model_op_t s_vnd_ops[] = {
    ESP_BLE_MESH_MODEL_OP(AMARAN_TELINK_VND_OP3, 1),
    ESP_BLE_MESH_MODEL_OP(AMARAN_TELINK_OPCODE, 1),
    ESP_BLE_MESH_MODEL_OP(GODOX_REPLY, GODOX_FRAME_SIZE),
    ESP_BLE_MESH_MODEL_OP_END,
};

static const esp_ble_mesh_client_op_pair_t s_nanlite_op_pair[] = {
    { NANLITE_OP, NANLITE_OP },
};

static esp_ble_mesh_client_t s_nanlite_cli = {
    .op_pair_size = ARRAY_SIZE(s_nanlite_op_pair),
    .op_pair      = s_nanlite_op_pair,
};

static esp_ble_mesh_model_op_t s_nanlite_ops[] = {
    ESP_BLE_MESH_MODEL_OP(NANLITE_OP, NANLITE_MESH_FRAME_SIZE),
    ESP_BLE_MESH_MODEL_OP_END,
};

static esp_ble_mesh_model_t s_root_models[] = {
    ESP_BLE_MESH_MODEL_CFG_SRV(&s_cfg_srv),
    ESP_BLE_MESH_MODEL_CFG_CLI(&s_cfg_cli),
};

static esp_ble_mesh_model_t s_vnd_models[] = {
    ESP_BLE_MESH_VENDOR_MODEL(AMARAN_VENDOR_COMPANY_ID, 0x0000, s_vnd_ops, NULL, &s_vnd_cli),
    ESP_BLE_MESH_VENDOR_MODEL(NANLITE_MESH_COMPANY_ID, NANLITE_MESH_MODEL_ID, s_nanlite_ops, NULL, &s_nanlite_cli),
};

static esp_ble_mesh_elem_t s_elements[] = {
    ESP_BLE_MESH_ELEMENT(0, s_root_models, s_vnd_models),
};

static esp_ble_mesh_comp_t s_composition = {
    .cid           = AMARAN_VENDOR_COMPANY_ID,
    .element_count = ARRAY_SIZE(s_elements),
    .elements      = s_elements,
};

static esp_ble_mesh_prov_t s_provision = {
    .prov_uuid           = s_dev_uuid,
    .prov_unicast_addr   = DEFAULT_NODE_ADDR,
    .prov_start_address  = 0x0002,
    .prov_attention      = 0x00,
    .prov_algorithm      = 0x00,
    .prov_pub_key_oob    = 0x00,
    .prov_static_oob_val = NULL,
    .prov_static_oob_len = 0x00,
    .flags               = 0x00,
    .iv_index            = 0x00,
};

/* ---- Helpers ------------------------------------------------------------ */
static uint32_t now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void lock_state(void) {
    if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void unlock_state(void) {
    if (s_lock) xSemaphoreGive(s_lock);
}

// Godox FE is unacknowledged. Save only a local hint, never replay it at boot.
#define GODOX_POWER_KEY "gd_pwr1_%u"

static void forget_godox_power(uint8_t slot) {
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return;
    char key[16];
    snprintf(key, sizeof(key), GODOX_POWER_KEY, slot);
    esp_err_t err = nvs_erase_key(h, key);
    if (err == ESP_OK) err = nvs_commit(h);
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND)
        ESP_LOGW(TAG, "Clear power hint: %s", esp_err_to_name(err));
    nvs_close(h);
}

bool mesh_last_godox_power(uint8_t slot, bool *on) {
    if (!on || slot >= AMARAN_SLOT_COUNT || !s_cfg.slot_paired[slot]) return false;
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) return false;
    char key[16];
    snprintf(key, sizeof(key), GODOX_POWER_KEY, slot);
    godox_power_record_t record;
    size_t len = sizeof(record);
    esp_err_t err = nvs_get_blob(h, key, &record, &len);
    nvs_close(h);
    if (err != ESP_OK || len != sizeof(record) ||
        !godox_power_matches(&record, s_cfg.slot_mac[slot], s_cfg.slot_addr[slot],
                             s_cfg.slot_kind[slot])) return false;
    *on = record.state == 2;
    return true;
}

esp_err_t mesh_remember_godox_power(uint8_t slot, uint16_t addr, bool on) {
    if (slot >= AMARAN_SLOT_COUNT) return ESP_ERR_INVALID_ARG;
    lock_state();
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (godox_slot(addr) == slot) {
        bool last;
        if (mesh_last_godox_power(slot, &last) && last == on) {
            unlock_state();
            return ESP_OK;
        }
        godox_power_record_t record = {.addr = addr, .kind = s_cfg.slot_kind[slot],
                                       .state = on ? 2 : 1};
        memcpy(record.mac, s_cfg.slot_mac[slot], sizeof(record.mac));
        nvs_handle_t h;
        err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
        if (err == ESP_OK) {
            char key[16];
            snprintf(key, sizeof(key), GODOX_POWER_KEY, slot);
            err = nvs_set_blob(h, key, &record, sizeof(record));
            if (err == ESP_OK) err = nvs_commit(h);
            nvs_close(h);
        }
    }
    unlock_state();
    return err;
}

static esp_err_t save_models(nvs_handle_t h) {
    return nvs_set_blob(h, NVS_KEY_MODELS, s_models, sizeof(s_models));
}

static esp_err_t save_nanlite_meta(nvs_handle_t h) {
    return nvs_set_blob(h, NVS_KEY_NANLITE, s_nanlite, sizeof(s_nanlite));
}

static esp_err_t save_cfg_nvs(void) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    // Write identity metadata first. A partial write must not publish a new
    // Nanlite address in cfg_v6 without its matching transport record.
    err = save_nanlite_meta(h);
    if (err == ESP_OK) err = save_models(h);
    if (err == ESP_OK) err = nvs_set_blob(h, NVS_KEY_CFG, &s_cfg, sizeof(s_cfg));
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

nanlite_transport_t amaran_mesh_nanlite_transport(uint8_t slot) {
    if (slot >= AMARAN_SLOT_COUNT || !s_cfg.slot_paired[slot]) return NANLITE_TRANSPORT_NONE;
    if (godox_saved(s_cfg.slot_kind[slot])) return NANLITE_TRANSPORT_NONE;
    return nanlite_bound_transport(&s_nanlite[slot], s_cfg.slot_mac[slot], s_cfg.slot_addr[slot]);
}

bool amaran_mesh_nanlite_manual(uint8_t slot) {
    return is_nanlite_slot(slot) && s_nanlite[slot].manual;
}

uint8_t amaran_mesh_nanlite_model(uint8_t slot) {
    if (amaran_mesh_nanlite_transport(slot) == NANLITE_TRANSPORT_NONE) return NANLITE_MODEL_UNKNOWN;
    return nanlite_model_by_id(s_nanlite[slot].model_id)->id;
}

uint8_t amaran_mesh_nanlite_addr_type(uint8_t slot) {
    if (slot >= AMARAN_SLOT_COUNT) return 0;
    return s_nanlite[slot].addr_type;
}

esp_err_t amaran_mesh_set_nanlite_model(uint8_t slot, uint8_t model_id) {
    if (slot >= AMARAN_SLOT_COUNT || !s_cfg.slot_paired[slot] ||
        amaran_mesh_nanlite_transport(slot) == NANLITE_TRANSPORT_NONE ||
        model_id >= NANLITE_MODEL_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    nanlite_slot_meta_t old = s_nanlite[slot];
    s_nanlite[slot].model_id = model_id;
    s_nanlite[slot].manual = model_id != 0;
    err = save_nanlite_meta(h);
    if (err == ESP_OK) err = nvs_commit(h);
    if (err != ESP_OK) s_nanlite[slot] = old;
    nvs_close(h);
    return err;
}

// Keep the controller's own Nanlite AppKey separate from Sidus/Godox and
// from the fixed example material used in public protocol captures.
static void load_nanlite_key(void) {
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return;
    size_t len = sizeof(s_nl_app_key);
    esp_err_t err = nvs_get_blob(h, NVS_KEY_NL_APP, s_nl_app_key, &len);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        len = sizeof(s_nl_app_key);
        esp_fill_random(s_nl_app_key, sizeof(s_nl_app_key));
        err = nvs_set_blob(h, NVS_KEY_NL_APP, s_nl_app_key, sizeof(s_nl_app_key));
        if (err == ESP_OK) err = nvs_commit(h);
    }
    nvs_close(h);
    s_nl_key_valid = err == ESP_OK && len == sizeof(s_nl_app_key);
    if (!s_nl_key_valid) ESP_LOGW(TAG, "Nanlite Mesh key unavailable");
}

amaran_model_t amaran_mesh_model_override(uint8_t slot) {
    if (slot >= AMARAN_SLOT_COUNT || !s_cfg.slot_paired[slot] || is_nanlite_slot(slot)) return AMARAN_UNKNOWN;
    const model_override_t *m = &s_models[slot];
    if (m->addr != s_cfg.slot_addr[slot] || memcmp(m->mac, s_cfg.slot_mac[slot], 6) ||
        m->model >= AMARAN_MODEL_COUNT) return AMARAN_UNKNOWN;
    return m->model;
}

amaran_model_t amaran_mesh_model(uint8_t slot) {
    if (slot >= AMARAN_SLOT_COUNT || !s_cfg.slot_paired[slot] || is_nanlite_slot(slot)) return AMARAN_UNKNOWN;
    amaran_model_t model = amaran_mesh_model_override(slot);
    return model ? model : amaran_identify(s_cfg.slot_name[slot]);
}

bool amaran_mesh_get_slot_version(uint8_t slot, amaran_version_t *out) {
    if (!out || slot >= AMARAN_SLOT_COUNT) return false;
    lock_state();
    bool ok = s_cfg.slot_paired[slot] && !godox_saved(s_cfg.slot_kind[slot]) && s_slot_ver[slot].valid;
    if (ok) *out = s_slot_ver[slot];
    unlock_state();
    return ok;
}

esp_err_t amaran_mesh_set_model(uint8_t slot, amaran_model_t model) {
    if (slot >= AMARAN_SLOT_COUNT || !s_cfg.slot_paired[slot] ||
        is_nanlite_slot(slot) || godox_saved(s_cfg.slot_kind[slot]) || (unsigned)model >= AMARAN_MODEL_COUNT) return ESP_ERR_INVALID_ARG;
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    model_override_t old = s_models[slot];
    s_models[slot] = (model_override_t){.addr = s_cfg.slot_addr[slot], .model = model};
    memcpy(s_models[slot].mac, s_cfg.slot_mac[slot], 6);
    err = save_models(h);
    if (err == ESP_OK) err = nvs_commit(h);
    if (err != ESP_OK) s_models[slot] = old;
    nvs_close(h);
    return err;
}

static amaran_light_kind_t kind_from_name(const char *name) {
    return amaran_profile(amaran_identify(name))->kind;
}

static void migrate_fixture_identity(void) {
    static const char *const prefixes[] = {"艾蒙拉 RGB灯 (", "艾蒙拉 双色灯 ("};
    for (int i = 0; i < AMARAN_SLOT_COUNT; i++) {
        if (!s_cfg.slot_paired[i]) continue;
        char *name = s_cfg.slot_name[i];
        name[sizeof(s_cfg.slot_name[i]) - 1] = '\0';
        for (size_t j = 0; j < sizeof(prefixes) / sizeof(prefixes[0]); j++) {
            size_t len = strlen(prefixes[j]);
            if (strncmp(name, prefixes[j], len) != 0) continue;
            const char *suffix = name + len;
            if (strncmp(suffix, "0x", 2) == 0) suffix += 2;
            if (strspn(suffix, "0123456789ABCDEFabcdef") == 4 && strcmp(suffix + 4, ")") == 0) {
                name[0] = '\0';
            }
        }
        // Earlier versions also stored the default RGB guess as if it were identified.
        s_cfg.slot_kind[i] = kind_from_name(name);
    }
}

static void init_default_standalone_cfg(void) {
    memset(s_models, 0, sizeof(s_models));
    memset(s_nanlite, 0, sizeof(s_nanlite));
    memset(s_nl_full_state, 0, sizeof(s_nl_full_state));
    memset(&s_cfg, 0, sizeof(s_cfg));
    esp_fill_random(s_cfg.net_key, 16);
    esp_fill_random(s_cfg.app_key, 16);
    s_cfg.configured = true;
    s_cfg.local_prov = true;
    s_cfg.iv_index = 0;
    s_cfg.seq_base = SEQ_STORE_STEP;
    s_cfg.node_addr = DEFAULT_NODE_ADDR;
    save_cfg_nvs();
    ESP_LOGI(TAG, "Generated standalone Provisioner keys in NVS (node=0x%04X, empty node list)", s_cfg.node_addr);
}

typedef struct {
    bool configured;
    bool local_prov;
    uint8_t net_key[16];
    uint8_t app_key[16];
    uint32_t iv_index;
    uint32_t seq_base;
    uint16_t node_addr;
    bool slot_paired[5];
    uint16_t slot_addr[5];
    uint8_t slot_kind[5];
    uint8_t slot_mac[5][6];
    char slot_name[5][32];
} amaran_mesh_cfg_v5_t;

typedef struct {
    bool configured;
    bool local_prov;
    uint8_t net_key[16];
    uint8_t app_key[16];
    uint32_t iv_index;
    uint32_t seq_base;
    uint16_t node_addr;
    bool slot_paired[3];
    uint16_t slot_addr[3];
    char slot_name[3][32];
} amaran_mesh_cfg_v3_t;

static void copy_cfg_v5(const amaran_mesh_cfg_v5_t *v5) {
    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.configured = true;
    s_cfg.local_prov = v5->local_prov;
    memcpy(s_cfg.net_key, v5->net_key, 16);
    memcpy(s_cfg.app_key, v5->app_key, 16);
    s_cfg.iv_index  = v5->iv_index;
    s_cfg.seq_base  = v5->seq_base;
    s_cfg.node_addr = v5->node_addr;
    for (int i = 0; i < 5; i++) {
        s_cfg.slot_paired[i] = v5->slot_paired[i];
        s_cfg.slot_addr[i]   = v5->slot_addr[i];
        s_cfg.slot_kind[i]   = v5->slot_kind[i];
        memcpy(s_cfg.slot_mac[i], v5->slot_mac[i], 6);
        memcpy(s_cfg.slot_name[i], v5->slot_name[i], sizeof(s_cfg.slot_name[i]));
    }
}

static void load_cfg_nvs(void) {
    memset(&s_cfg, 0, sizeof(s_cfg));
    memset(s_models, 0, sizeof(s_models));
    memset(s_nanlite, 0, sizeof(s_nanlite));
    nvs_handle_t h;
    bool loaded = false;
    bool migrated_identity = false;
    bool migrated_slots = false;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) == ESP_OK) {
        size_t saved = sizeof(s_ml100bi);
        if (nvs_get_blob(h, NVS_KEY_ML100BI, s_ml100bi, &saved) != ESP_OK || saved != sizeof(s_ml100bi))
            memset(s_ml100bi, 0, sizeof(s_ml100bi));
        size_t len = sizeof(s_cfg);
        if (nvs_get_blob(h, NVS_KEY_CFG, &s_cfg, &len) == ESP_OK && len == sizeof(s_cfg) && s_cfg.configured) {
            loaded = true;
        } else {
            amaran_mesh_cfg_v5_t v5 = {0};
            size_t len5 = sizeof(v5);
            if (nvs_get_blob(h, NVS_KEY_CFG_V5, &v5, &len5) == ESP_OK && len5 == sizeof(v5) && v5.configured) {
                copy_cfg_v5(&v5);
                loaded = migrated_slots = true;
            } else {
                len5 = sizeof(v5);
                if (nvs_get_blob(h, NVS_KEY_CFG_V4, &v5, &len5) == ESP_OK && len5 == sizeof(v5) && v5.configured) {
                    copy_cfg_v5(&v5);
                    loaded = migrated_identity = migrated_slots = true;
                }
            }
        }
        if (!loaded) {
            amaran_mesh_cfg_v3_t v3 = {0};
            size_t len3 = sizeof(v3);
            if (nvs_get_blob(h, NVS_KEY_CFG_V3, &v3, &len3) == ESP_OK && len3 == sizeof(v3) && v3.configured) {
                memset(&s_cfg, 0, sizeof(s_cfg));
                s_cfg.configured = true;
                s_cfg.local_prov = v3.local_prov;
                memcpy(s_cfg.net_key, v3.net_key, 16);
                memcpy(s_cfg.app_key, v3.app_key, 16);
                s_cfg.iv_index  = v3.iv_index;
                s_cfg.seq_base  = v3.seq_base;
                s_cfg.node_addr = v3.node_addr;
                int dst = 0;
                for (int i = 0; i < 3; i++) {
                    if (v3.slot_paired[i] && v3.slot_addr[i] >= 0x0002) {
                        s_cfg.slot_paired[dst] = true;
                        s_cfg.slot_addr[dst] = v3.slot_addr[i];
                        memcpy(s_cfg.slot_name[dst], v3.slot_name[i], sizeof(s_cfg.slot_name[dst]));
                        dst++;
                    }
                }
                loaded = migrated_identity = migrated_slots = true;
            }
        }
        if (loaded) {
            size_t size = sizeof(s_models);
            if (nvs_get_blob(h, NVS_KEY_MODELS, s_models, &size) != ESP_OK || size != sizeof(s_models)) {
                memset(s_models, 0, sizeof(s_models));
                size_t size1 = 5 * sizeof(model_override_t);
                if (nvs_get_blob(h, NVS_KEY_MODELS_V1, s_models, &size1) == ESP_OK &&
                    size1 == 5 * sizeof(model_override_t)) {
                    ESP_LOGI(TAG, "Migrated 5-slot model overrides from models_v1 to models_v2");
                } else {
                    memset(s_models, 0, sizeof(s_models));
                }
            }
            size_t nl_sz = sizeof(s_nanlite);
            if (nvs_get_blob(h, NVS_KEY_NANLITE, s_nanlite, &nl_sz) != ESP_OK || nl_sz != sizeof(s_nanlite)) {
                memset(s_nanlite, 0, sizeof(s_nanlite));
            }
            for (int i = 0; i < AMARAN_SLOT_COUNT; ++i) {
                if (amaran_mesh_nanlite_transport(i) == NANLITE_TRANSPORT_NONE) {
                    s_nanlite[i] = (nanlite_slot_meta_t){0};
                    if (s_cfg.slot_addr[i] == 0) s_cfg.slot_paired[i] = false;
                }
            }
        }
        nvs_close(h);
    }
    if (!loaded) {
        init_default_standalone_cfg();
        return;
    }
    if (migrated_identity) {
        migrate_fixture_identity();
    }
    if (migrated_slots) {
        ESP_LOGI(TAG, "Migrated paired fixture configuration to cfg_v6 (%d slots)", AMARAN_SLOT_COUNT);
    }
    if (s_cfg.node_addr == 0 || s_cfg.node_addr >= 0x8000) {
        s_cfg.node_addr = DEFAULT_NODE_ADDR;
    }
    // Advance seq_base on every boot so lights never reject packets due to replay protection
    s_cfg.seq_base += SEQ_STORE_STEP;
    save_cfg_nvs();
}

static void maybe_bump_seq_nvs(void) {
    if (bt_mesh.seq >= s_cfg.seq_base) {
        s_cfg.seq_base = ((bt_mesh.seq / SEQ_STORE_STEP) + 1) * SEQ_STORE_STEP;
        save_cfg_nvs();
    }
}

/* ---- Zero-IDF-Patch Bidirectional Status Snoop via --wrap --------------- */
#define SNOOP_DEDUP_SIZE 32
static struct {
    uint16_t src;
    uint32_t seq;
} s_dedup[SNOOP_DEDUP_SIZE];
static int s_dedup_next = 0;

static bool snoop_seen_before(uint16_t src, uint32_t seq) {
    for (int i = 0; i < SNOOP_DEDUP_SIZE; i++) {
        if (s_dedup[i].src == src && s_dedup[i].seq == seq) return true;
    }
    s_dedup[s_dedup_next].src = src;
    s_dedup[s_dedup_next].seq = seq;
    s_dedup_next = (s_dedup_next + 1) % SNOOP_DEDUP_SIZE;
    return false;
}

static void snoop_net_pdu(const uint8_t *raw, size_t raw_len, int8_t rssi) {
    if (!s_provisioned || !s_status_cb || !raw) return;
    if (raw_len < BLE_MESH_NET_HDR_LEN + 5 || raw_len > 29) return;

    struct bt_mesh_subnet *sub = bt_mesh.p_sub[0];
    if (!sub || sub->net_idx == BLE_MESH_KEY_UNUSED) return;

    struct bt_mesh_app_key *akey = bt_mesh.p_app_keys[0];
    if (!akey || akey->net_idx == BLE_MESH_KEY_UNUSED) return;

    uint8_t nid = raw[0] & 0x7F;
    if (nid != sub->keys[0].nid) return;

    uint8_t ivi = (raw[0] >> 7) & 0x01;
    uint32_t iv_index = bt_mesh.iv_index;
    if (ivi != (iv_index & 0x01)) {
        if (iv_index == 0) return;
        iv_index--;
    }

    uint8_t copy[29];
    memcpy(copy, raw, raw_len);

    if (bt_mesh_net_obfuscate(copy, iv_index, sub->keys[0].privacy) != 0) return;
    if ((copy[1] & 0x80) != 0) return; // CTL=1 is control PDU

    struct net_buf_simple buf = {
        .data   = copy,
        .len    = (uint16_t)raw_len,
        .size   = sizeof(copy),
        .__buf  = copy,
    };

    if (bt_mesh_net_decrypt(sub->keys[0].enc, &buf, iv_index, false, false) != 0) return;
    if (buf.len < BLE_MESH_NET_HDR_LEN + 1 + 4) return;

    uint32_t seq = ((uint32_t)copy[2] << 16) | ((uint32_t)copy[3] << 8) | copy[4];
    uint16_t src = ((uint16_t)copy[5] << 8) | copy[6];
    uint16_t dst = ((uint16_t)copy[7] << 8) | copy[8];

    if (src == s_cfg.node_addr || !ESP_BLE_MESH_ADDR_IS_UNICAST(src) || nanlite_mesh_slot(src) >= 0) return;

    const uint8_t *lt_pdu = &copy[BLE_MESH_NET_HDR_LEN];
    size_t lt_len = buf.len - BLE_MESH_NET_HDR_LEN;
    if ((lt_pdu[0] & 0x80) != 0) {
        ESP_LOGD(TAG, "[SNOOP] seg pkt src=0x%04X dst=0x%04X lt0=0x%02X len=%u",
                 src, dst, lt_pdu[0], (unsigned)lt_len);
        return; // Segmented
    }
    if ((lt_pdu[0] & 0x40) == 0) return; // AKF=0 (DevKey)

    uint8_t aid = lt_pdu[0] & 0x3F;
    if (aid != akey->keys[0].id) {
        ESP_LOGW(TAG, "[SNOOP] aid mismatch src=0x%04X got=0x%02X want=0x%02X",
                 src, aid, akey->keys[0].id);
        return;
    }

    size_t enc_app_len = lt_len - 1;
    if (enc_app_len <= 4 || enc_app_len > 15) return;

    // bt_mesh_app_decrypt expects buf->len to be the payload length EXCLUDING the 4-byte TransMIC
    // (the 4-byte TransMIC sits immediately after buf->data[buf->len]).
    uint8_t out_mem[20];
    struct net_buf_simple enc_buf = {
        .data  = (uint8_t *)(lt_pdu + 1),
        .len   = (uint16_t)(enc_app_len - 4),
        .size  = (uint16_t)enc_app_len,
        .__buf = (uint8_t *)(lt_pdu + 1),
    };
    struct net_buf_simple dec_buf = {
        .data  = out_mem,
        .len   = 0,
        .size  = sizeof(out_mem),
        .__buf = out_mem,
    };

    if (bt_mesh_app_decrypt(akey->keys[0].val, false, 0, &enc_buf, &dec_buf,
                            NULL, src, dst, seq, iv_index) != 0) {
        ESP_LOGW(TAG, "[SNOOP] app_decrypt failed src=0x%04X dst=0x%04X seq=%lu aid=0x%02X len=%u",
                 src, dst, (unsigned long)seq, aid, (unsigned)enc_app_len);
        return;
    }

    if (snoop_seen_before(src, seq)) return;

    if (dec_buf.len >= 1) {
        ESP_LOGI(TAG, "[SNOOP DEC] src=0x%04X dst=0x%04X rssi=%d len=%u op=0x%02X b1=0x%02X b2=0x%02X",
                 src, dst, rssi, (unsigned)dec_buf.len, dec_buf.data[0],
                 dec_buf.len > 1 ? dec_buf.data[1] : 0,
                 dec_buf.len > 2 ? dec_buf.data[2] : 0);
    }

    const godox_model_t *gd = godox_node(src);
    if (dst == s_cfg.node_addr && dec_buf.len == 3 + GODOX_FRAME_SIZE &&
        dec_buf.data[0] == GODOX_RESPONSE && dec_buf.data[1] == (GODOX_COMPANY_ID & 0xff) &&
        dec_buf.data[2] == (GODOX_COMPANY_ID >> 8)) {
        const uint8_t *frame = dec_buf.data + 3;
        amaran_status_t report;
        if (!gd) {
            // Removed slots are outside the normal RX path. Only accept the
            // requested CCT report, validated against the retired model.
            lock_state();
            if (s_restore_running && s_pair.state == AMARAN_PAIR_RESTORING &&
                s_pair.assigned_addr == src && frame[0] == 0xa0 &&
                godox_decode(&s_pair.godox->profile, frame, GODOX_FRAME_SIZE, &report))
                s_pair.restore_reply = true;
            unlock_state();
            return;
        }
        ESP_LOGI(TAG, "[GODOX RX] src=0x%04X %02x %02x %02x %02x %02x %02x %02x %02x", src,
                 frame[0], frame[1], frame[2], frame[3], frame[4], frame[5], frame[6], frame[7]);
        int slot = godox_slot(src);
        if (slot < 0 || !godox_status_valid(frame, GODOX_FRAME_SIZE)) return;
        // A0 and A1 are independent caches. A stale mode is evidence of
        // presence only and must never flip an HSI control back to CCT.
        if (!godox_decode(&gd->profile, frame, GODOX_FRAME_SIZE, &report) ||
            report.is_hs != s_godox_hsi[slot])
            report = (amaran_status_t){.valid = true, .presence_only = true};
        s_rx_snoop_count++;
        s_status_cb(src, rssi, &report);
        return;
    }
    if (gd || dec_buf.len < 11 || dec_buf.data[0] != AMARAN_TELINK_OPCODE) return;

    amaran_version_t ver;
    if (amaran_telink_decode_version(&dec_buf.data[1], &ver)) {
        ESP_LOGI(TAG, "[TELINK VER] src=0x%04X fn=%u led=%u %uK-%uK pv=%u",
                 src, ver.function, ver.led_type, ver.min_k, ver.max_k, ver.protocol_version);
        lock_state();
        for (int i = 0; i < NAME_CACHE_MAX; ++i) {
            if (s_name_cache[i].used && s_name_cache[i].sidus_report &&
                s_name_cache[i].reported_addr == src) {
                s_name_cache[i].live_ver = ver;
            }
        }
        for (int i = 0; i < AMARAN_SLOT_COUNT; ++i) {
            if (s_cfg.slot_paired[i] && s_cfg.slot_addr[i] == src && !godox_saved(s_cfg.slot_kind[i])) {
                bool changed = !s_slot_ver[i].valid ||
                               s_slot_ver[i].kind != ver.kind ||
                               s_slot_ver[i].min_k != ver.min_k ||
                               s_slot_ver[i].max_k != ver.max_k;
                s_slot_ver[i] = ver;
                if (changed) s_caps_pending = true;
            }
        }
        if (s_restore_running && s_pair.state == AMARAN_PAIR_RESTORING &&
            !s_pair.godox && s_pair.assigned_addr == src) {
            s_pair.restore_reply = true;
            s_pair.restore_ver = ver;
        }
        unlock_state();
        return;
    }

    amaran_status_t st;
    if (amaran_telink_decode_status(&dec_buf.data[1], &st)) {
        lock_state();
        if (s_restore_running && s_pair.state == AMARAN_PAIR_RESTORING &&
            !s_pair.godox && s_pair.assigned_addr == src) {
            s_pair.restore_reply = true;
        }
        unlock_state();
        s_rx_snoop_count++;
        ESP_LOGI(TAG, "[SNOOP RX] src=0x%04X rssi=%d on=%d %s bri=%u%% cct=%uK gm=%d h=%u s=%u",
                 src, rssi, st.on ? 1 : 0, st.is_hs ? "HSI" : "CCT",
                 st.intensity / 10, st.cct_kelvin, st.gm, st.hue, st.sat);
        s_status_cb(src, rssi, &st);
    }
}

extern void __real_bt_mesh_generic_net_recv(struct net_buf_simple *data,
                                            struct bt_mesh_net_rx *rx,
                                            enum bt_mesh_net_if net_if);

void __wrap_bt_mesh_generic_net_recv(struct net_buf_simple *data,
                                     struct bt_mesh_net_rx *rx,
                                     enum bt_mesh_net_if net_if) {
    if (data && data->len >= BLE_MESH_NET_HDR_LEN + 5) {
        int8_t rssi = rx ? rx->ctx.recv_rssi : 0;
        snoop_net_pdu(data->data, data->len, rssi);
    }
    __real_bt_mesh_generic_net_recv(data, rx, net_if);
}

/* ---- BLE Name Cache & Unprovisioned Scanner ----------------------------- */
// Many lights only include their local name in the scan response. Request
// active scanning during discovery only, keeping the normal mesh path passive.
static volatile bool s_request_names;
extern int __real_bt_le_scan_start(const struct bt_mesh_scan_param *param, bt_mesh_scan_cb_t cb);
int __wrap_bt_le_scan_start(const struct bt_mesh_scan_param *param, bt_mesh_scan_cb_t cb) {
    if (!param || !s_request_names) return __real_bt_le_scan_start(param, cb);
    struct bt_mesh_scan_param active = *param;
    active.type = BLE_MESH_SCAN_ACTIVE;
    // Let repeat responses refresh the 20 s TTL and repopulate a cleared
    // list on Rescan. Restore IDF duplicate filtering on passive scans.
    active.filter_dup = BLE_MESH_SCAN_FILTER_DUP_DISABLE;
    return __real_bt_le_scan_start(&active, cb);
}

static void set_name_scan_mode(bool active) {
    if (s_request_names == active) return;
    s_request_names = active;
    // Reapply the IDF defaults so the new type takes effect on an active scanner.
    esp_ble_mesh_scan_param_t params = {.scan_interval = 0x20, .uncoded_scan_window = 0x20};
    esp_err_t err = esp_ble_mesh_scan_params_update(&params);
    if (err != ESP_OK) {
        s_request_names = !active;
        ESP_LOGW(TAG, "Scan parameter update: %s", esp_err_to_name(err));
    }
}

static esp_err_t start_name_scan(esp_ble_mesh_ble_scan_param_t *params) {
    esp_err_t err = esp_ble_mesh_start_ble_scanning(params);
    if (err == ESP_OK) set_name_scan_mode(true);
    return err;
}

static void stop_name_scan(void) {
    esp_ble_mesh_stop_ble_scanning();
    set_name_scan_mode(false);
}

static void apply_scan_info(amaran_scan_dev_t *dev, const ble_name_entry_t *entry) {
    if (entry->name[0]) memcpy(dev->name, entry->name, sizeof(dev->name));
    dev->sidus_report |= entry->sidus_report;
    dev->nanlite_uart_svc |= entry->nanlite_uart_svc;
    dev->feasy_svc |= entry->feasy_svc;
    if (entry->manual_nanlite && !dev->manual_nanlite) dev->manual_nanlite = entry->manual_nanlite;
    if (entry->uuid_model && !dev->uuid_model) dev->uuid_model = entry->uuid_model;
    if (entry->radio) dev->radio = entry->radio;
    if (entry->same_network) dev->same_network = true;
    if (entry->other_network && !dev->same_network) dev->other_network = true;
    if (entry->live_ver.valid) dev->live_ver = entry->live_ver;
}

static ble_name_entry_t *find_or_alloc_cache_locked(const uint8_t addr[6], int8_t rssi) {
    ble_name_entry_t *entry = NULL;
    for (int i = 0; i < NAME_CACHE_MAX; ++i) {
        if (s_name_cache[i].used && !memcmp(s_name_cache[i].addr, addr, 6)) {
            entry = &s_name_cache[i];
            break;
        }
    }
    if (!entry) {
        entry = &s_name_cache[s_name_cache_next];
        s_name_cache_next = (s_name_cache_next + 1) % NAME_CACHE_MAX;
        *entry = (ble_name_entry_t){.used = true};
        memcpy(entry->addr, addr, 6);
    }
    entry->seen = now_ms();
    entry->rssi = rssi;
    return entry;
}

static void sync_scan_list_locked(const uint8_t addr[6], const ble_name_entry_t *entry) {
    for (int j = 0; j < AMARAN_SCAN_MAX_DEVS; ++j) {
        if (s_scan_list[j].used && !memcmp(s_scan_list[j].addr, addr, 6))
            apply_scan_info(&s_scan_list[j], entry);
    }
}

// Names, manufacturer data, provisioning UUIDs and proxy services can arrive in separate reports.
static void cache_ble_info(const uint8_t addr[6], const char *name, bool complete, int8_t rssi,
                           uint16_t radio, uint16_t node, bool proxy, int8_t net_match,
                           amaran_model_t uuid_model, bool sidus_hint) {
    if (name && !name[0]) return;
    bool wake_probe = false;
    lock_state();
    ble_name_entry_t *entry = find_or_alloc_cache_locked(addr, rssi);
    if (proxy) {
        entry->proxy_seen = entry->seen;
        if (net_match > 0) {
            entry->same_network = true;
            entry->other_network = false;
        } else if (net_match < 0) {
            entry->same_network = false;
            entry->other_network = true;
        }
    } else if (uuid_model || sidus_hint) {
        if (uuid_model) entry->uuid_model = uuid_model;
        if (sidus_hint) entry->sidus_report = true;
    } else if (radio) {
        entry->radio = radio;
        entry->reported_addr = node;
        entry->report_seen = entry->seen;
    } else if (!name) {
        entry->sidus_report = true;
        if (node) {
            if (entry->reported_addr != node) {
                entry->reported_addr = node;
                entry->live_ver = (amaran_version_t){0};
                entry->ver_probed = false;
            }
            entry->report_seen = entry->seen;
        }
    } else if (complete || !entry->complete) {
        entry->complete = complete;
        if (complete) s_names_pending = true;
        snprintf(entry->name, sizeof(entry->name), "%s", name);
    }
    if (s_scanning && entry->sidus_report && entry->same_network &&
        entry->reported_addr >= 2 && !entry->live_ver.valid && !entry->ver_probed) {
        wake_probe = true;
    }
    sync_scan_list_locked(addr, entry);
    unlock_state();
    if (wake_probe && s_poll_task) xTaskNotifyGive(s_poll_task);
}

// Commit discoveries from the UI task, outside the BLE callback.
bool amaran_mesh_update_names(void) {
    lock_state();
    bool changed = false;
    bool save_nvs = false;
    if (s_names_pending) {
        s_names_pending = false;
        for (int i = 0; i < AMARAN_SLOT_COUNT; ++i) {
            if (!s_cfg.slot_paired[i] || s_cfg.slot_name[i][0]) continue;
            for (int j = 0; j < NAME_CACHE_MAX; ++j) {
                if (!s_name_cache[j].used || !s_name_cache[j].complete ||
                    memcmp(s_name_cache[j].addr, s_cfg.slot_mac[i], 6)) continue;
                const char *name = s_name_cache[j].name;
                fixture_brand_t brand = fixture_identify(name, false, AMARAN_UNKNOWN).brand;
                if (brand == BRAND_GODOX || brand == BRAND_NANLITE || brand == BRAND_CONFLICT) break;
                amaran_light_kind_t kind = kind_from_name(name);
                if (kind == AMARAN_KIND_UNKNOWN) break;
                snprintf(s_cfg.slot_name[i], sizeof(s_cfg.slot_name[i]), "%s", name);
                s_cfg.slot_kind[i] = kind;
                changed = save_nvs = true;
                break;
            }
        }
    }
    if (s_caps_pending) {
        s_caps_pending = false;
        changed = true;
        for (int i = 0; i < AMARAN_SLOT_COUNT; ++i) {
            if (!s_cfg.slot_paired[i] || godox_saved(s_cfg.slot_kind[i]) || is_nanlite_slot((uint8_t)i) || !s_slot_ver[i].valid)
                continue;
            if (s_cfg.slot_kind[i] != s_slot_ver[i].kind && !amaran_mesh_model(i)) {
                s_cfg.slot_kind[i] = s_slot_ver[i].kind;
                save_nvs = true;
            }
        }
    }
    unlock_state();
    if (save_nvs && save_cfg_nvs() != ESP_OK) ESP_LOGW(TAG, "Could not persist BLE fixture info");
    return changed;
}

static void lookup_ble_info_locked(amaran_scan_dev_t *dev) {
    for (int i = 0; i < NAME_CACHE_MAX; i++) {
        if (s_name_cache[i].used && !memcmp(s_name_cache[i].addr, dev->addr, 6) &&
            now_ms() - s_name_cache[i].seen <= 20000) {
            apply_scan_info(dev, &s_name_cache[i]);
            return;
        }
    }
}

static bool local_net_id_matches(const uint8_t net_id[8]) {
    if (!s_provisioned || !net_id) return false;
    struct bt_mesh_subnet *sub = bt_mesh.p_sub[0];
    if (!sub || sub->net_idx == BLE_MESH_KEY_UNUSED) return false;
    return memcmp(sub->keys[0].net_id, net_id, 8) == 0;
}

static void cache_nanlite_ad(const uint8_t addr[6], uint8_t addr_type, int8_t rssi,
                             bool uart_svc, bool feasy_svc) {
    lock_state();
    ble_name_entry_t *entry = find_or_alloc_cache_locked(addr, rssi);
    entry->addr_type = addr_type;
    if (uart_svc) entry->nanlite_uart_svc = true;
    if (feasy_svc) entry->feasy_svc = true;
    sync_scan_list_locked(addr, entry);
    unlock_state();
}

static void ble_scan_cb(esp_ble_mesh_ble_cb_event_t event,
                        esp_ble_mesh_ble_cb_param_t *param) {
    if (event != ESP_BLE_MESH_SCAN_BLE_ADVERTISING_PKT_EVT || (!s_scanning && !s_name_probe)) return;

    const esp_ble_mesh_ble_adv_rpt_t *rpt = &param->scan_ble_adv_pkt;
    if (!rpt->data || rpt->length < 2) return;

    // Parse standard BLE AD structures for Complete (0x09) or Shortened (0x08) Local Name,
    // Manufacturer Specific Data (0xFF), Mesh Provisioning/Proxy Service Data (0x16),
    // and Nanlite UART (0003cdd0) / Feasycom (0xFFF0) service UUIDs.
    uint16_t pos = 0;
    while (pos + 1 < rpt->length) {
        uint8_t field_len = rpt->data[pos];
        if (field_len == 0 || pos + 1 + field_len > rpt->length) break;
        uint8_t ad_type = rpt->data[pos + 1];
        const uint8_t *data = rpt->data + pos + 2;
        size_t dlen = field_len - 1;
        if ((ad_type == 0x09 || ad_type == 0x08) && dlen > 0) {
            char name[32];
            size_t nlen = dlen >= sizeof(name) ? sizeof(name) - 1 : dlen;
            memcpy(name, data, nlen);
            name[nlen] = '\0';
            cache_ble_info(rpt->addr, name, ad_type == 0x09, rpt->rssi, 0, 0, false, 0, AMARAN_UNKNOWN, false);
            if (nanlite_is_brand_name(name) || nanlite_identify(name)) {
                cache_nanlite_ad(rpt->addr, rpt->addr_type, rpt->rssi, false, false);
            }
        } else if (ad_type == 0xff) {
            uint16_t radio = godox_report_id(rpt->addr, data, dlen);
            if (radio) {
                cache_ble_info(rpt->addr, NULL, false, rpt->rssi, radio,
                               godox_report_node(rpt->addr, data, dlen), false, 0, AMARAN_UNKNOWN, false);
            } else if (fixture_sidus_report(rpt->addr, data, dlen)) {
                cache_ble_info(rpt->addr, NULL, false, rpt->rssi, 0,
                               fixture_sidus_node(rpt->addr, data, dlen), false, 0, AMARAN_UNKNOWN, false);
            }
        } else if (nanlite_ad_has_uart_service(ad_type, data, dlen)) {
            cache_nanlite_ad(rpt->addr, rpt->addr_type, rpt->rssi, true, false);
        } else if (nanlite_ad_has_feasy_service(ad_type, data, dlen)) {
            cache_nanlite_ad(rpt->addr, rpt->addr_type, rpt->rssi, false, true);
        } else {
            uint8_t net_id[8];
            bool is_sidus_uuid = false;
            amaran_model_t prov_model = fixture_prov_service_model(ad_type, data, dlen, rpt->addr, &is_sidus_uuid);
            if (prov_model != AMARAN_UNKNOWN || is_sidus_uuid) {
                cache_ble_info(rpt->addr, NULL, false, rpt->rssi, 0, 0, false, 0, prov_model, is_sidus_uuid);
            } else if (fixture_proxy_net_id(ad_type, data, dlen, net_id)) {
                int8_t match = s_provisioned ? (local_net_id_matches(net_id) ? 1 : -1) : 0;
                cache_ble_info(rpt->addr, NULL, false, rpt->rssi, 0, 0, true, match, AMARAN_UNKNOWN, false);
            } else if (godox_proxy_service(ad_type, data, dlen)) {
                cache_ble_info(rpt->addr, NULL, false, rpt->rssi, 0, 0, true, 0, AMARAN_UNKNOWN, false);
            }
        }
        pos += 1 + field_len;
    }
}

static void record_unprov_device(const uint8_t uuid[16], const uint8_t addr[6],
                                 uint8_t addr_type, uint16_t oob_info,
                                 esp_ble_mesh_prov_bearer_t bearer, int8_t rssi) {
    if (!s_scanning) return;

    amaran_model_t uuid_model = amaran_identify_uuid(uuid, addr);
    bool uuid_sidus = amaran_uuid_is_sidus(uuid, addr);

    lock_state();
    int match = -1;
    int empty = -1;
    int oldest = 0;
    uint32_t oldest_ts = UINT32_MAX;

    for (int i = 0; i < AMARAN_SCAN_MAX_DEVS; i++) {
        if (s_scan_list[i].used) {
            if (!memcmp(s_scan_list[i].addr, addr, 6)) {
                match = i;
                break;
            }
            if (s_scan_list[i].last_seen_ms < oldest_ts) {
                oldest_ts = s_scan_list[i].last_seen_ms;
                oldest = i;
            }
        } else if (empty < 0) {
            empty = i;
        }
    }

    int idx = (match >= 0) ? match : (empty >= 0 ? empty : oldest);
    bool is_new = match < 0 || memcmp(s_scan_list[idx].uuid, uuid, 16);
    amaran_scan_dev_t *d = &s_scan_list[idx];

    if (is_new) {
        memset(d, 0, sizeof(*d));
        d->used = true;
        memcpy(d->uuid, uuid, 16);
        memcpy(d->addr, addr, 6);
        d->addr_type = addr_type;
        d->oob_info = oob_info;
        d->bearer = (uint8_t)bearer;
        d->uuid_model = uuid_model;
        if (uuid_sidus) d->sidus_report = true;
        lookup_ble_info_locked(d);
        ESP_LOGI(TAG, "[SCAN] Found unprov Mesh dev #%d MAC=%02X:%02X:%02X:%02X:%02X:%02X bearer=%s rssi=%d name='%s' uuid_model='%s'",
                 idx, addr[0], addr[1], addr[2], addr[3], addr[4], addr[5],
                 (bearer == ESP_BLE_MESH_PROV_ADV) ? "PB-ADV" : "PB-GATT",
                 rssi, d->name, amaran_profile(d->uuid_model)->name);
    } else {
        // Prefer PB-ADV if observed (faster, no GATT connection needed)
        if (bearer == ESP_BLE_MESH_PROV_ADV) {
            d->bearer = (uint8_t)bearer;
            d->oob_info = oob_info;
            d->addr_type = addr_type;
            memcpy(d->addr, addr, 6);
        }
        if (uuid_model && !d->uuid_model) d->uuid_model = uuid_model;
        if (uuid_sidus) d->sidus_report = true;
        if (d->name[0] == '\0') {
            lookup_ble_info_locked(d);
        }
    }
    d->rssi = rssi;
    d->last_seen_ms = now_ms();
    unlock_state();
}

/* ---- Provisioner Key Sync & Auto-Config Client State Machine ------------ */
static void set_pair_state(amaran_pair_state_t st, const char *msg) {
    lock_state();
    s_pair.state = st;
    if (msg) {
        snprintf(s_pair.status_msg, sizeof(s_pair.status_msg), "%s", msg);
    }
    bool resume_scan = s_scanning && !s_request_names && (st == AMARAN_PAIR_DONE || st == AMARAN_PAIR_FAILED || st == AMARAN_PAIR_IDLE);
    unlock_state();
    if (st == AMARAN_PAIR_DONE || st == AMARAN_PAIR_FAILED || st == AMARAN_PAIR_IDLE) {
        if (s_pair_watchdog) esp_timer_stop(s_pair_watchdog);
        if (s_post_prov_timer) esp_timer_stop(s_post_prov_timer);
        if (resume_scan && s_bt_ready) {
            esp_ble_mesh_ble_scan_param_t sp = { .duration = 0 };
            start_name_scan(&sp);
        }
    }
}

static void cfg_set_common(esp_ble_mesh_client_common_param_t *common, uint16_t addr, uint32_t opcode);

static void post_prov_timer_cb(void *arg) {
    (void)arg;
    lock_state();
    bool active = (s_pair.state == AMARAN_PAIR_COMP_DATA);
    uint16_t uaddr = s_pair.assigned_addr;
    unlock_state();
    if (!active || uaddr < 0x0002) return;

    ESP_LOGI(TAG, "Sending Composition Data Get to 0x%04X", uaddr);
    esp_ble_mesh_client_common_param_t common;
    esp_ble_mesh_cfg_client_get_state_t get_state = {0};
    cfg_set_common(&common, uaddr, ESP_BLE_MESH_MODEL_OP_COMPOSITION_DATA_GET);
    get_state.comp_data_get.page = 0x00;
    esp_err_t err = esp_ble_mesh_config_client_get_state(&common, &get_state);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "comp_data_get err=%d", err);
        set_pair_state(AMARAN_PAIR_FAILED, "读取灯具信息失败");
    }
}

static void pair_watchdog_cb(void *arg) {
    (void)arg;
    lock_state();
    bool active = amaran_pair_is_active(s_pair.state) && s_pair.state != AMARAN_PAIR_RESTORING;
    unlock_state();
    if (active) {
        ESP_LOGW(TAG, "Pairing watchdog timeout");
        esp_ble_mesh_device_delete_t del = {0};
        memcpy(del.uuid, s_pair.uuid, 16);
        del.flag = BIT(1); // BIT(1) = delete by UUID
        esp_ble_mesh_provisioner_delete_dev(&del);
        set_pair_state(AMARAN_PAIR_FAILED, "配网超时，请确认灯具已蓝牙重置且在附近");
    }
}

static void cfg_set_common(esp_ble_mesh_client_common_param_t *common, uint16_t addr, uint32_t opcode) {
    memset(common, 0, sizeof(*common));
    common->opcode       = opcode;
    common->model        = s_cfg_cli.model;
    common->ctx.net_idx  = NET_KEY_INDEX;
    common->ctx.app_idx  = 0xFFFF; // Config Client uses DevKey
    common->ctx.addr     = addr;
    common->ctx.send_ttl = 5;
    common->msg_timeout  = 4000;
}

static void send_next_model_bind(void);
static void send_next_model_sub(void);

static void finish_pairing_success(void) {
    uint8_t slot = s_pair.target_slot;
    uint16_t addr = s_pair.assigned_addr;

    if (slot < AMARAN_SLOT_COUNT) {
        if (s_pair.nanlite_mesh && s_cfg.slot_paired[slot]) {
            set_pair_state(AMARAN_PAIR_FAILED, UI_SCAN_CHANGED);
            return;
        }
        bool same_device = s_cfg.slot_paired[slot] && !memcmp(s_cfg.slot_mac[slot], s_pair.addr, 6);
        if (!same_device || s_pair.godox || s_pair.nanlite_mesh || s_pair.amaran_model != AMARAN_UNKNOWN) {
            s_models[slot] = (model_override_t){0};
        } else {
            s_models[slot].addr = addr;
        }
        s_slot_ver[slot] = (amaran_version_t){0};
        forget_godox_power(slot);
        s_cfg.slot_paired[slot] = true;
        s_cfg.slot_addr[slot]   = addr;
        memset(&s_nanlite[slot], 0, sizeof(s_nanlite[slot]));
        if (s_pair.nanlite_mesh) {
            const nanlite_model_t *nlm = nanlite_model_by_id(s_pair.nanlite_model);
            s_nanlite[slot].transport = NANLITE_TRANSPORT_MESH;
            s_nanlite[slot].model_id  = s_pair.nanlite_model;
            s_nanlite[slot].manual = s_pair.nanlite_manual;
            s_nanlite[slot].addr_type = s_pair.addr_type;
            s_nanlite[slot].mesh_addr = addr;
            memcpy(s_nanlite[slot].mac, s_pair.addr, 6);
            s_cfg.slot_kind[slot] = nlm->profile.kind;
        } else if (s_pair.godox) {
            s_cfg.slot_kind[slot] = godox_slot_kind(s_pair.godox);
        } else if (s_pair.amaran_model != AMARAN_UNKNOWN) {
            s_cfg.slot_kind[slot] = amaran_profile(s_pair.amaran_model)->kind;
        } else {
            s_cfg.slot_kind[slot] = s_pair.detected_kind;
        }
        s_godox_hsi[slot] = s_godox_query_cct[slot] = false;
        memcpy(s_cfg.slot_mac[slot], s_pair.addr, 6);

        if (s_pair.nanlite_mesh) {
            const nanlite_model_t *nlm = nanlite_model_by_id(s_pair.nanlite_model);
            if (nlm->id != NANLITE_MODEL_UNKNOWN) {
                snprintf(s_cfg.slot_name[slot], sizeof(s_cfg.slot_name[slot]), "Nanlite %s", nlm->profile.name);
            } else if (s_pair.ble_name[0]) {
                snprintf(s_cfg.slot_name[slot], sizeof(s_cfg.slot_name[slot]), "%s", s_pair.ble_name);
            } else {
                snprintf(s_cfg.slot_name[slot], sizeof(s_cfg.slot_name[slot]), "Nanlite Mesh");
            }
        } else if (s_pair.godox) {
            snprintf(s_cfg.slot_name[slot], sizeof(s_cfg.slot_name[slot]), "Godox %s", s_pair.godox->profile.name);
        } else if (s_pair.amaran_model != AMARAN_UNKNOWN) {
            if (s_pair.ble_name[0] && amaran_identify(s_pair.ble_name) == s_pair.amaran_model) {
                snprintf(s_cfg.slot_name[slot], sizeof(s_cfg.slot_name[slot]), "%s", s_pair.ble_name);
            } else {
                snprintf(s_cfg.slot_name[slot], sizeof(s_cfg.slot_name[slot]), "amaran %s",
                         amaran_profile(s_pair.amaran_model)->name);
            }
        } else if (!same_device || s_pair.ble_name[0]) {
            snprintf(s_cfg.slot_name[slot], sizeof(s_cfg.slot_name[slot]), "%s", s_pair.ble_name);
        }
        s_nl_full_state[slot] = false;
        if (save_cfg_nvs() != ESP_OK) {
            set_pair_state(AMARAN_PAIR_FAILED, UI_SCAN_SAVE_ERROR);
            return;
        }
        lock_state();
        s_caps_pending = true;
        unlock_state();
    }

    // Remove paired device from scan list so user doesn't tap it again
    lock_state();
    for (int i = 0; i < AMARAN_SCAN_MAX_DEVS; i++) {
        if (s_scan_list[i].used && memcmp(s_scan_list[i].uuid, s_pair.uuid, 16) == 0) {
            s_scan_list[i].used = false;
        }
    }
    unlock_state();

    const amaran_profile_t *profile = amaran_profile(amaran_mesh_model(slot));
    const char *kind_label = s_pair.nanlite_mesh
                                 ? (s_pair.nanlite_model ? nanlite_model_by_id(s_pair.nanlite_model)->profile.name : "Nanlite Mesh")
                                 : s_pair.godox ? s_pair.godox->profile.name
                                 : profile->name[0] ? profile->name
                                 : s_pair.detected_kind == AMARAN_KIND_RGB_CCT ? "全彩 RGB"
                                 : s_pair.detected_kind == AMARAN_KIND_BI_COLOR ? "双色温" : "类型待确认";
    char msg[80];
    snprintf(msg, sizeof(msg), "配对成功！%s (0x%04X)", kind_label, addr);
    set_pair_state(AMARAN_PAIR_DONE, msg);
    ESP_LOGI(TAG, "Pairing complete! slot=%d addr=0x%04X kind=%s name='%s'",
             slot, addr, kind_label, s_cfg.slot_name[slot]);

    // Trigger immediate capability + status poll so the newly paired light shows online + live state
    if (!s_pair.godox && !s_pair.nanlite_mesh) amaran_mesh_send_version_req(addr);
    amaran_mesh_send_status_req(addr);
    amaran_mesh_schedule_refresh();
}

static void send_next_model_sub(void) {
    while (s_pair.sub_idx < s_pair.model_count && !s_pair.models[s_pair.sub_idx].sub_group) {
        s_pair.sub_idx++;
    }
    if (s_pair.sub_idx >= s_pair.model_count) {
        finish_pairing_success();
        return;
    }

    bind_model_item_t *m = &s_pair.models[s_pair.sub_idx];
    esp_ble_mesh_client_common_param_t common;
    esp_ble_mesh_cfg_client_set_state_t set_state = {0};
    cfg_set_common(&common, s_pair.assigned_addr, ESP_BLE_MESH_MODEL_OP_MODEL_SUB_ADD);
    set_state.model_sub_add.element_addr = m->elem_addr;
    set_state.model_sub_add.sub_addr     = GROUP_ALL_ADDR;
    set_state.model_sub_add.model_id     = m->model_id;
    set_state.model_sub_add.company_id   = m->cid;

    set_pair_state(AMARAN_PAIR_SUB_GROUP, "正在订阅群组广播 0xC000...");
    esp_err_t err = esp_ble_mesh_config_client_set_state(&common, &set_state);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "model_sub_add err=%d, skipping to done", err);
        finish_pairing_success();
    }
}

static void send_next_model_bind(void) {
    if (s_pair.bind_idx >= s_pair.model_count) {
        s_pair.sub_idx = 0;
        s_pair.retries = 0;
        send_next_model_sub();
        return;
    }

    bind_model_item_t *m = &s_pair.models[s_pair.bind_idx];
    esp_ble_mesh_client_common_param_t common;
    esp_ble_mesh_cfg_client_set_state_t set_state = {0};
    cfg_set_common(&common, s_pair.assigned_addr, ESP_BLE_MESH_MODEL_OP_MODEL_APP_BIND);
    set_state.model_app_bind.element_addr  = m->elem_addr;
    set_state.model_app_bind.model_app_idx = APP_KEY_INDEX;
    set_state.model_app_bind.model_id      = m->model_id;
    set_state.model_app_bind.company_id    = m->cid;

    char msg[80];
    snprintf(msg, sizeof(msg), "正在绑定控制模型 (%d/%d)...", s_pair.bind_idx + 1, s_pair.model_count);
    set_pair_state(AMARAN_PAIR_BIND_MODEL, msg);

    ESP_LOGI(TAG, "Bind model[%d/%d]: elem=0x%04X cid=0x%04X mid=0x%04X",
             s_pair.bind_idx + 1, s_pair.model_count, m->elem_addr, m->cid, m->model_id);
    esp_err_t err = esp_ble_mesh_config_client_set_state(&common, &set_state);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "model_app_bind err=%d", err);
        set_pair_state(AMARAN_PAIR_FAILED, "绑定模型失败");
    }
}

// Parse SIG Bluetooth Mesh Composition Data Page 0 dynamically & auto-detect light kind
static void parse_comp_data_page0(const uint8_t *data, size_t len, uint16_t primary_addr) {
    s_pair.model_count = 0;
    bool has_hsl = false;
    bool has_ctl = false;
    bool has_vendor = false;

    if (data && len >= 10) {
        uint16_t cid = (uint16_t)data[0] | ((uint16_t)data[1] << 8);
        uint16_t pid = (uint16_t)data[2] | ((uint16_t)data[3] << 8);
        uint16_t vid = (uint16_t)data[4] | ((uint16_t)data[5] << 8);
        ESP_LOGI(TAG, "CompData Page0: CID=0x%04X PID=0x%04X VID=0x%04X len=%u", cid, pid, vid, (unsigned)len);

        size_t pos = 10;
        uint16_t elem_addr = primary_addr;
        while (pos + 4 <= len) {
            uint8_t num_s = data[pos + 2];
            uint8_t num_v = data[pos + 3];
            pos += 4;
            if (pos + 2 * num_s + 4 * num_v > len) break;
            // SIG models
            for (int i = 0; i < num_s && pos + 2 <= len; i++, pos += 2) {
                uint16_t mid = (uint16_t)data[pos] | ((uint16_t)data[pos + 1] << 8);
                ESP_LOGI(TAG, "  SIG Model elem=0x%04X mid=0x%04X", elem_addr, mid);
                if (mid == ESP_BLE_MESH_MODEL_ID_LIGHT_HSL_SRV ||
                    mid == ESP_BLE_MESH_MODEL_ID_LIGHT_XYL_SRV) has_hsl = true;
                if (mid == ESP_BLE_MESH_MODEL_ID_LIGHT_CTL_SRV) has_ctl = true;
                // Bind Generic OnOff Server (0x1000) if present on primary element
                if (elem_addr == primary_addr && mid == 0x1000 && s_pair.model_count < MAX_BIND_MODELS) {
                    s_pair.models[s_pair.model_count++] = (bind_model_item_t){
                        .elem_addr = elem_addr,
                        .cid = ESP_BLE_MESH_CID_NVAL,
                        .model_id = mid,
                        .sub_group = true,
                    };
                }
            }
            // Record vendor models from the advertised composition.
            for (int i = 0; i < num_v && pos + 4 <= len; i++, pos += 4) {
                has_vendor = true;
                uint16_t vcid = (uint16_t)data[pos] | ((uint16_t)data[pos + 1] << 8);
                uint16_t vmid = (uint16_t)data[pos + 2] | ((uint16_t)data[pos + 3] << 8);
                ESP_LOGI(TAG, "  Vendor Model elem=0x%04X cid=0x%04X mid=0x%04X", elem_addr, vcid, vmid);
                if (s_pair.model_count < MAX_BIND_MODELS) {
                    s_pair.models[s_pair.model_count++] = (bind_model_item_t){
                        .elem_addr = elem_addr,
                        .cid = vcid,
                        .model_id = vmid,
                        .sub_group = (elem_addr == primary_addr),
                    };
                }
            }
            elem_addr++;
        }
    }

    if (s_pair.godox) {
        // Only bind the Godox vendor server on the primary element. Do not
        // subscribe this fixture to the Sidus group or issue SIG light sets.
        s_pair.detected_kind = s_pair.godox->profile.kind;
        s_pair.model_count = 0;
        s_pair.models[s_pair.model_count++] = (bind_model_item_t){
            .elem_addr = primary_addr, .cid = GODOX_COMPANY_ID, .model_id = 0,
        };
        return;
    }

    if (s_pair.nanlite_mesh) {
        if (!nanlite_mesh_primary_model(data, len)) {
            s_pair.model_count = 0;
            return;
        }
        // Bind Feasycom vendor server 0x1111:0x1111 on primary element; skip Sidus group sub.
        s_pair.detected_kind = nanlite_model_by_id(s_pair.nanlite_model)->profile.kind;
        s_pair.model_count = 0;
        s_pair.models[s_pair.model_count++] = (bind_model_item_t){
            .elem_addr = primary_addr,
            .cid = NANLITE_MESH_COMPANY_ID,
            .model_id = NANLITE_MESH_MODEL_ID,
            .sub_group = false,
        };
        return;
    }

    // A vendor model can provide color controls even when SIG only lists CTL.
    s_pair.detected_kind = kind_from_name(s_pair.ble_name);
    if (has_hsl) {
        s_pair.detected_kind = AMARAN_KIND_RGB_CCT;
    } else if (s_pair.detected_kind == AMARAN_KIND_UNKNOWN && has_ctl && !has_vendor) {
        s_pair.detected_kind = AMARAN_KIND_BI_COLOR;
    }
    ESP_LOGI(TAG, "Fixture kind=%u (color_model=%d ctl_model=%d vendor_model=%d name='%s')",
             s_pair.detected_kind, has_hsl, has_ctl, has_vendor, s_pair.ble_name);

    // Fallback if CompData had no parsed vendor models: bind standard Telink Vendor Server 0x0211:0x0000
    if (s_pair.model_count == 0) {
        s_pair.models[s_pair.model_count++] = (bind_model_item_t){
            .elem_addr = primary_addr,
            .cid = AMARAN_VENDOR_COMPANY_ID,
            .model_id = 0x0000,
            .sub_group = true,
        };
    }
}

static void ensure_slot_registered_in_pvnr(uint16_t uaddr) {
    if (!ESP_BLE_MESH_ADDR_IS_UNICAST(uaddr) || uaddr == s_cfg.node_addr) return;
    if (bt_mesh_provisioner_get_node_with_addr(uaddr) != NULL) return;

    bt_mesh_addr_t fake_addr = {
        .type = 0,
        .val  = { 0xA4, 0xC1, 0x38, 0x00, (uint8_t)(uaddr >> 8), (uint8_t)(uaddr & 0xFF) },
    };
    uint8_t fake_uuid[16] = {
        0x53, 0x49, 0x44, 0x55, 0x53, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, (uint8_t)(uaddr >> 8), (uint8_t)(uaddr & 0xFF),
    };
    uint8_t fake_dev_key[16] = {0};
    uint16_t node_idx = 0;
    int rc = bt_mesh_provisioner_provision(&fake_addr, fake_uuid, 0, uaddr, 1,
                                           NET_KEY_INDEX, 0, s_cfg.iv_index,
                                           fake_dev_key, &node_idx, false);
    if (rc != 0) {
        ESP_LOGW(TAG, "register slot 0x%04X in pvnr table rc=%d", uaddr, rc);
    }
}

static void register_all_slots_in_pvnr(void) {
    for (int i = 0; i < AMARAN_SLOT_COUNT; i++) {
        if (s_cfg.slot_paired[i] && s_cfg.slot_addr[i] >= 0x0002) {
            ensure_slot_registered_in_pvnr(s_cfg.slot_addr[i]);
        }
    }
}

static void sync_provisioner_keys_now(void) {
    // 1. Update primary NetKey in Provisioner subnet 0
    esp_err_t err = esp_ble_mesh_provisioner_update_local_net_key(s_cfg.net_key, NET_KEY_INDEX);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "update_local_net_key err=%d", err);
    }
    // 2. Set IV Index & Provisioning Data Info
    bt_mesh.iv_index = s_cfg.iv_index;
    bt_mesh.seq = s_cfg.seq_base;
    esp_ble_mesh_prov_data_info_t info = {
        .net_idx  = NET_KEY_INDEX,
        .flag     = BIT(0), // BIT0: net_idx
    };
    esp_ble_mesh_provisioner_set_prov_data_info(&info);

    // 3. Add or update local AppKey 0 (Amaran/Godox) and AppKey 1 (Nanlite Feasycom)
    if (!s_app_key_added) {
        err = esp_ble_mesh_provisioner_add_local_app_key(s_cfg.app_key, NET_KEY_INDEX, APP_KEY_INDEX);
        if (err != ESP_OK) ESP_LOGE(TAG, "add_local_app_key err=%d", err);
    } else {
        err = esp_ble_mesh_provisioner_update_local_app_key(s_cfg.app_key, NET_KEY_INDEX, APP_KEY_INDEX);
        if (err != ESP_OK) ESP_LOGE(TAG, "update_local_app_key err=%d", err);
    }
    s_nl_bound = false;
    if (!s_nl_key_valid) return;
    if (!s_nl_app_key_added) {
        err = esp_ble_mesh_provisioner_add_local_app_key(s_nl_app_key, NET_KEY_INDEX, NANLITE_APP_KEY_INDEX);
        if (err != ESP_OK) ESP_LOGW(TAG, "add_local_app_key(nanlite) err=%d", err);
    } else {
        err = esp_ble_mesh_provisioner_update_local_app_key(s_nl_app_key, NET_KEY_INDEX, NANLITE_APP_KEY_INDEX);
        if (err != ESP_OK) ESP_LOGW(TAG, "update_local_app_key(nanlite) err=%d", err);
    }
}

/* ---- BLE Mesh Callbacks ------------------------------------------------- */
static void prov_cb(esp_ble_mesh_prov_cb_event_t event,
                    esp_ble_mesh_prov_cb_param_t *param) {
    switch (event) {
    case ESP_BLE_MESH_PROVISIONER_PROV_ENABLE_COMP_EVT:
        ESP_LOGI(TAG, "Provisioner enabled err=%d", param->provisioner_prov_enable_comp.err_code);
        if (param->provisioner_prov_enable_comp.err_code == ESP_OK) {
            // Wildcard match (len=0) so ALL unprovisioned Mesh lights are reported, without auto-prov
            esp_ble_mesh_provisioner_set_dev_uuid_match(NULL, 0, 0, false);
            sync_provisioner_keys_now();
        }
        break;

    case ESP_BLE_MESH_PROVISIONER_ADD_LOCAL_APP_KEY_COMP_EVT:
        if (param->provisioner_add_app_key_comp.err_code == ESP_OK) {
            if (param->provisioner_add_app_key_comp.app_idx == NANLITE_APP_KEY_INDEX) {
                s_nl_app_key_added = true;
                esp_ble_mesh_provisioner_bind_app_key_to_local_model(
                    s_cfg.node_addr, NANLITE_APP_KEY_INDEX, NANLITE_MESH_MODEL_ID, NANLITE_MESH_COMPANY_ID);
            } else {
                s_app_key_added = true;
                esp_ble_mesh_provisioner_bind_app_key_to_local_model(
                    s_cfg.node_addr, APP_KEY_INDEX, 0x0000, AMARAN_VENDOR_COMPANY_ID);
            }
        }
        break;

    case ESP_BLE_MESH_PROVISIONER_UPDATE_LOCAL_APP_KEY_COMP_EVT:
        if (param->provisioner_update_app_key_comp.err_code == ESP_OK) {
            if (param->provisioner_update_app_key_comp.app_idx == NANLITE_APP_KEY_INDEX) {
                esp_ble_mesh_provisioner_bind_app_key_to_local_model(
                    s_cfg.node_addr, NANLITE_APP_KEY_INDEX, NANLITE_MESH_MODEL_ID, NANLITE_MESH_COMPANY_ID);
            } else {
                esp_ble_mesh_provisioner_bind_app_key_to_local_model(
                    s_cfg.node_addr, APP_KEY_INDEX, 0x0000, AMARAN_VENDOR_COMPANY_ID);
            }
        }
        break;

    case ESP_BLE_MESH_PROVISIONER_BIND_APP_KEY_TO_MODEL_COMP_EVT:
        if (param->provisioner_bind_app_key_to_model_comp.err_code == ESP_OK) {
            if (param->provisioner_bind_app_key_to_model_comp.company_id == NANLITE_MESH_COMPANY_ID) {
                s_nl_bound = true;
                ESP_LOGI(TAG, "Nanlite Feasycom Mesh model 0x1111:0x1111 bound to AppKey %u", NANLITE_APP_KEY_INDEX);
                break;
            }
            register_all_slots_in_pvnr();
            s_provisioned = true;
            ESP_LOGI(TAG, "Sidus Provisioner READY (%s): node=0x%04X iv=0x%08lX seq=%lu slots=[0x%04X, 0x%04X, 0x%04X]",
                     s_cfg.local_prov ? "STANDALONE" : "IMPORTED",
                     s_cfg.node_addr, (unsigned long)bt_mesh.iv_index,
                     (unsigned long)bt_mesh.seq,
                     s_cfg.slot_addr[0], s_cfg.slot_addr[1], s_cfg.slot_addr[2]);
        } else {
            ESP_LOGE(TAG, "Bind local vendor model err=%d",
                     param->provisioner_bind_app_key_to_model_comp.err_code);
        }
        break;

    case ESP_BLE_MESH_PROVISIONER_RECV_UNPROV_ADV_PKT_EVT:
        record_unprov_device(param->provisioner_recv_unprov_adv_pkt.dev_uuid,
                             param->provisioner_recv_unprov_adv_pkt.addr,
                             param->provisioner_recv_unprov_adv_pkt.addr_type,
                             param->provisioner_recv_unprov_adv_pkt.oob_info,
                             param->provisioner_recv_unprov_adv_pkt.bearer,
                             param->provisioner_recv_unprov_adv_pkt.rssi);
        break;

    case ESP_BLE_MESH_PROVISIONER_PROV_LINK_OPEN_EVT:
        ESP_LOGI(TAG, "Provisioning link opened (%s)",
                 param->provisioner_prov_link_open.bearer == ESP_BLE_MESH_PROV_ADV ? "PB-ADV" : "PB-GATT");
        if (s_pair.state == AMARAN_PAIR_PROVISIONING) {
            set_pair_state(AMARAN_PAIR_PROVISIONING, "已建立配网链路，正在交换密钥...");
        }
        break;

    case ESP_BLE_MESH_PROVISIONER_PROV_LINK_CLOSE_EVT:
        ESP_LOGI(TAG, "Provisioning link closed reason=0x%02X",
                 param->provisioner_prov_link_close.reason);
        if (s_pair.state == AMARAN_PAIR_PROVISIONING &&
            param->provisioner_prov_link_close.reason != 0x00) {
            set_pair_state(AMARAN_PAIR_FAILED, "蓝牙配网中断，请重试");
        }
        break;

    case ESP_BLE_MESH_PROVISIONER_PROV_COMPLETE_EVT: {
        uint16_t uaddr = param->provisioner_prov_complete.unicast_addr;
        if (s_pair.state != AMARAN_PAIR_PROVISIONING || uaddr != s_pair.assigned_addr ||
            memcmp(param->provisioner_prov_complete.device_uuid, s_pair.uuid, sizeof(s_pair.uuid)) != 0) {
            ESP_LOGW(TAG, "Ignoring unexpected provisioning completion from 0x%04X", uaddr);
            break;
        }
        ESP_LOGI(TAG, "PROV_COMPLETE node_idx=%d addr=0x%04X elems=%d",
                 param->provisioner_prov_complete.node_idx, uaddr,
                 param->provisioner_prov_complete.element_num);
        s_pair.retries = 0;

        // Give Telink lamp 800ms to save keys to flash & enter provisioned ADV RX mode
        set_pair_state(AMARAN_PAIR_COMP_DATA, "正在读取灯具模型信息...");
        if (s_post_prov_timer) {
            esp_timer_stop(s_post_prov_timer);
            esp_timer_start_once(s_post_prov_timer, 800 * 1000);
        } else {
            post_prov_timer_cb(NULL);
        }
        break;
    }

    case ESP_BLE_MESH_PROVISIONER_PROV_INPUT_EVT:
        ESP_LOGW(TAG, "PROV_INPUT requested: method=%d action=%d size=%d",
                 param->provisioner_prov_input.method,
                 param->provisioner_prov_input.action,
                 param->provisioner_prov_input.size);
        break;

    case ESP_BLE_MESH_PROVISIONER_PROV_OUTPUT_EVT:
        ESP_LOGW(TAG, "PROV_OUTPUT requested: method=%d action=%d size=%d",
                 param->provisioner_prov_output.method,
                 param->provisioner_prov_output.action,
                 param->provisioner_prov_output.size);
        break;

    case ESP_BLE_MESH_PROVISIONER_PROV_READ_OOB_PUB_KEY_EVT:
        ESP_LOGW(TAG, "PROV_READ_OOB_PUB_KEY requested link=%d",
                 param->provisioner_prov_read_oob_pub_key.link_idx);
        break;

    case ESP_BLE_MESH_PROVISIONER_PROV_DEV_WITH_ADDR_COMP_EVT:
        if (param->provisioner_prov_dev_with_addr_comp.err_code != ESP_OK) {
            ESP_LOGE(TAG, "prov_dev_with_addr err=%d",
                     param->provisioner_prov_dev_with_addr_comp.err_code);
            set_pair_state(AMARAN_PAIR_FAILED, "启动蓝牙配网失败");
        }
        break;

    default:
        break;
    }
}

static uint32_t pair_config_opcode(amaran_pair_state_t state) {
    switch (state) {
    case AMARAN_PAIR_COMP_DATA:  return ESP_BLE_MESH_MODEL_OP_COMPOSITION_DATA_GET;
    case AMARAN_PAIR_APP_KEY:    return ESP_BLE_MESH_MODEL_OP_APP_KEY_ADD;
    case AMARAN_PAIR_BIND_MODEL: return ESP_BLE_MESH_MODEL_OP_MODEL_APP_BIND;
    case AMARAN_PAIR_SUB_GROUP:  return ESP_BLE_MESH_MODEL_OP_MODEL_SUB_ADD;
    default: return UINT32_MAX;
    }
}

static void cfg_cli_cb(esp_ble_mesh_cfg_client_cb_event_t event,
                       esp_ble_mesh_cfg_client_cb_param_t *param) {
    if (!param || !param->params) return;
    uint32_t opcode = param->params->opcode;
    uint16_t addr   = param->params->ctx.addr;

    lock_state();
    uint32_t expected_opcode = pair_config_opcode(s_pair.state);
    uint16_t target_addr = s_pair.assigned_addr;
    unlock_state();
    if (expected_opcode == UINT32_MAX || opcode != expected_opcode || addr != target_addr) return;

    if (event == ESP_BLE_MESH_CFG_CLIENT_TIMEOUT_EVT) {
        ESP_LOGW(TAG, "Config Client timeout op=0x%04lX addr=0x%04X retry=%d",
                 (unsigned long)opcode, addr, s_pair.retries);
        if (s_pair.retries < CFG_MAX_RETRIES) {
            s_pair.retries++;
            esp_ble_mesh_client_common_param_t common;
            if (opcode == ESP_BLE_MESH_MODEL_OP_COMPOSITION_DATA_GET) {
                esp_ble_mesh_cfg_client_get_state_t gs = {0};
                cfg_set_common(&common, addr, opcode);
                gs.comp_data_get.page = 0x00;
                esp_ble_mesh_config_client_get_state(&common, &gs);
                return;
            } else if (opcode == ESP_BLE_MESH_MODEL_OP_APP_KEY_ADD) {
                esp_ble_mesh_cfg_client_set_state_t ss = {0};
                cfg_set_common(&common, addr, opcode);
                ss.app_key_add.net_idx = NET_KEY_INDEX;
                ss.app_key_add.app_idx = APP_KEY_INDEX;
                memcpy(ss.app_key_add.app_key,
                       s_pair.nanlite_mesh ? s_nl_app_key : s_cfg.app_key, 16);
                esp_ble_mesh_config_client_set_state(&common, &ss);
                return;
            } else if (opcode == ESP_BLE_MESH_MODEL_OP_MODEL_APP_BIND) {
                send_next_model_bind();
                return;
            } else if (opcode == ESP_BLE_MESH_MODEL_OP_MODEL_SUB_ADD) {
                send_next_model_sub();
                return;
            }
        }
        if (opcode == ESP_BLE_MESH_MODEL_OP_MODEL_SUB_ADD) {
            // Group subscription is optional; finish cleanly if lamp doesn't ack sub
            finish_pairing_success();
        } else {
            set_pair_state(AMARAN_PAIR_FAILED, "配置灯具超时，请重试");
        }
        return;
    }

    if (param->error_code != 0) {
        ESP_LOGW(TAG, "Config Client err=%d op=0x%04lX", param->error_code, (unsigned long)opcode);
        return;
    }

    if (event == ESP_BLE_MESH_CFG_CLIENT_GET_STATE_EVT &&
        opcode == ESP_BLE_MESH_MODEL_OP_COMPOSITION_DATA_GET) {
        s_pair.retries = 0;
        struct net_buf_simple *cd = param->status_cb.comp_data_status.composition_data;
        parse_comp_data_page0(cd ? cd->data : NULL, cd ? cd->len : 0, addr);

        if (s_pair.nanlite_mesh && (param->status_cb.comp_data_status.page != 0 || !s_pair.model_count)) {
            set_pair_state(AMARAN_PAIR_FAILED, "未发现南光控制模型");
            return;
        }
        // Remote index 0 is local to the lamp. Our provisioner uses slot 1
        // for the same key to preserve the original Sidus binding at slot 0.
        set_pair_state(AMARAN_PAIR_APP_KEY, "正在写入应用密钥 (AppKey)...");
        esp_ble_mesh_client_common_param_t common;
        esp_ble_mesh_cfg_client_set_state_t set_state = {0};
        cfg_set_common(&common, addr, ESP_BLE_MESH_MODEL_OP_APP_KEY_ADD);
        set_state.app_key_add.net_idx = NET_KEY_INDEX;
        set_state.app_key_add.app_idx = APP_KEY_INDEX;
        memcpy(set_state.app_key_add.app_key,
               s_pair.nanlite_mesh ? s_nl_app_key : s_cfg.app_key, 16);
        esp_ble_mesh_config_client_set_state(&common, &set_state);
    } else if (event == ESP_BLE_MESH_CFG_CLIENT_SET_STATE_EVT) {
        if (opcode == ESP_BLE_MESH_MODEL_OP_APP_KEY_ADD) {
            const esp_ble_mesh_cfg_app_key_status_cb_t *status = &param->status_cb.appkey_status;
            if (status->net_idx != NET_KEY_INDEX || status->app_idx != APP_KEY_INDEX) return;
            if (status->status != 0) {
                ESP_LOGW(TAG, "AppKey Add rejected by 0x%04X: status=0x%02X", addr, status->status);
                set_pair_state(AMARAN_PAIR_FAILED, "写入应用密钥失败");
                return;
            }
            s_pair.retries = 0;
            s_pair.bind_idx = 0;
            send_next_model_bind();
        } else if (opcode == ESP_BLE_MESH_MODEL_OP_MODEL_APP_BIND) {
            if (s_pair.bind_idx >= s_pair.model_count) return;
            const bind_model_item_t *model = &s_pair.models[s_pair.bind_idx];
            const esp_ble_mesh_cfg_mod_app_status_cb_t *status = &param->status_cb.model_app_status;
            if (status->app_idx != APP_KEY_INDEX || status->element_addr != model->elem_addr ||
                status->company_id != model->cid || status->model_id != model->model_id) return;
            if (status->status != 0) {
                ESP_LOGW(TAG, "Model App Bind rejected by 0x%04X: status=0x%02X", addr, status->status);
                set_pair_state(AMARAN_PAIR_FAILED, "绑定模型失败");
                return;
            }
            s_pair.retries = 0;
            s_pair.bind_idx++;
            send_next_model_bind();
        } else if (opcode == ESP_BLE_MESH_MODEL_OP_MODEL_SUB_ADD) {
            s_pair.retries = 0;
            s_pair.sub_idx++;
            send_next_model_sub();
        }
    }
}

static void cfg_srv_cb(esp_ble_mesh_cfg_server_cb_event_t event,
                       esp_ble_mesh_cfg_server_cb_param_t *param) {
    (void)event;
    (void)param;
}

static void receive_nanlite(const esp_ble_mesh_msg_ctx_t *ctx, const uint8_t *msg, size_t len) {
    if (!ctx || !msg || !s_status_cb || ctx->app_idx != NANLITE_APP_KEY_INDEX ||
        ctx->net_idx != NET_KEY_INDEX || ctx->recv_dst != s_cfg.node_addr) return;
    int slot = nanlite_mesh_slot(ctx->addr);
    if (slot < 0) return;
    const amaran_profile_t *p = &nanlite_model_by_id(amaran_mesh_nanlite_model(slot))->profile;
    amaran_status_t report = {0};
    if (nanlite_mesh_decode_state(p, msg, len, &report)) {
        s_nl_full_state[slot] = true;
    } else if (s_nl_full_state[slot] || len != NANLITE_MESH_FRAME_SIZE ||
               !nanlite_mesh_decode_reply(p, msg, &report, NULL)) {
        return;
    }
    ++s_rx_snoop_count;
    s_status_cb(ctx->addr, ctx->recv_rssi, &report);
}

static void custom_model_cb(esp_ble_mesh_model_cb_event_t event,
                            esp_ble_mesh_model_cb_param_t *param) {
    if (event == ESP_BLE_MESH_CLIENT_MODEL_RECV_PUBLISH_MSG_EVT &&
        param->client_recv_publish_msg.opcode == NANLITE_OP) {
        receive_nanlite(param->client_recv_publish_msg.ctx, param->client_recv_publish_msg.msg,
                        param->client_recv_publish_msg.length);
    } else if (event == ESP_BLE_MESH_MODEL_OPERATION_EVT && param->model_operation.ctx) {
        if (param->model_operation.opcode == NANLITE_OP)
            receive_nanlite(param->model_operation.ctx, param->model_operation.msg, param->model_operation.length);
        ESP_LOGI(TAG, "[MODEL RX] src=0x%04X dst=0x%04X op=0x%06lX len=%u rssi=%d",
                 param->model_operation.ctx->addr,
                 param->model_operation.ctx->recv_dst,
                 (unsigned long)param->model_operation.opcode,
                 param->model_operation.length,
                 param->model_operation.ctx->recv_rssi);
    } else if (event == ESP_BLE_MESH_MODEL_SEND_COMP_EVT && param->model_send_comp.err_code != 0) {
        s_tx_err_count++;
        ESP_LOGW(TAG, "Mesh TX err=%d op=0x%06lX",
                 param->model_send_comp.err_code,
                 (unsigned long)param->model_send_comp.opcode);
    }
}

/* ---- Debounced Refresh & Periodic Poll Task ----------------------------- */
static void refresh_timer_cb(void *arg) {
    (void)arg;
    // Polling waits 45 ms per node. Blocking esp_timer here also stops the
    // LVGL tick, losing short taps during the post-adjustment refresh.
    if (s_poll_task) xTaskNotifyGive(s_poll_task);
}

static void restore_fixture_task(void);
static void probe_sidus_versions_task(void);

static void mesh_poll_task(void *arg) {
    (void)arg;
    // Give already-paired, unnamed lights a chance to advertise a complete name.
    lock_state();
    for (int i = 0; i < AMARAN_SLOT_COUNT && !s_scanning; ++i) {
        if (s_cfg.slot_paired[i] && !s_cfg.slot_name[i][0]) {
            esp_ble_mesh_ble_scan_param_t sp = {0};
            s_name_probe = start_name_scan(&sp) == ESP_OK;
            break;
        }
    }
    unlock_state();
    vTaskDelay(pdMS_TO_TICKS(5000));
    lock_state();
    if (s_name_probe && !s_scanning) stop_name_scan();
    s_name_probe = false;
    unlock_state();
    for (;;) {
        lock_state();
        amaran_pair_state_t state = s_pair.state;
        bool scanning = s_scanning;
        unlock_state();
        if (state == AMARAN_PAIR_RESTORING) {
            restore_fixture_task();
        } else if (s_provisioned && !amaran_pair_is_active(state)) {
            if (scanning) probe_sidus_versions_task();
            amaran_mesh_poll_all();
        }
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(scanning ? 2500 : POLL_INTERVAL_MS));
    }
}

/* ---- Public API --------------------------------------------------------- */
esp_err_t amaran_mesh_init(amaran_status_cb_t status_cb) {
    s_status_cb = status_cb;
    s_lock = xSemaphoreCreateMutex();
    load_cfg_nvs();
    load_nanlite_key();

    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT));
    esp_err_t err = esp_bt_controller_init(&bt_cfg);
    if (err != ESP_OK) return err;
    err = esp_bt_controller_enable(ESP_BT_MODE_BLE);
    if (err != ESP_OK) return err;
    err = esp_bluedroid_init();
    if (err != ESP_OK) return err;
    err = esp_bluedroid_enable();
    if (err != ESP_OK) return err;

    const uint8_t *mac = esp_bt_dev_get_address();
    if (mac) {
        memcpy(&s_dev_uuid[10], mac, 6);
    }

    s_bt_ready = true;

    esp_ble_mesh_register_prov_callback(prov_cb);
    esp_ble_mesh_register_config_server_callback(cfg_srv_cb);
    esp_ble_mesh_register_config_client_callback(cfg_cli_cb);
    esp_ble_mesh_register_custom_model_callback(custom_model_cb);
    esp_ble_mesh_register_ble_callback(ble_scan_cb);

    err = esp_ble_mesh_init(&s_provision, &s_composition);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ble_mesh_init failed: %s", esp_err_to_name(err));
        return err;
    }

    err = esp_ble_mesh_client_model_init(&s_vnd_models[0]);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "client_model_init failed: %s", esp_err_to_name(err));
        return err;
    }

    err = esp_ble_mesh_client_model_init(&s_vnd_models[1]);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "nanlite client_model_init failed: %s", esp_err_to_name(err));
    }

    err = esp_ble_mesh_provisioner_prov_enable(
        (esp_ble_mesh_prov_bearer_t)(ESP_BLE_MESH_PROV_ADV | ESP_BLE_MESH_PROV_GATT));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "provisioner_prov_enable failed: %s", esp_err_to_name(err));
        return err;
    }

    const esp_timer_create_args_t refresh_args = {
        .callback = refresh_timer_cb,
        .name = "amaran_refresh",
    };
    esp_timer_create(&refresh_args, &s_refresh_timer);

    const esp_timer_create_args_t wd_args = {
        .callback = pair_watchdog_cb,
        .name = "amaran_pair_wd",
    };
    esp_timer_create(&wd_args, &s_pair_watchdog);

    const esp_timer_create_args_t pp_args = {
        .callback = post_prov_timer_cb,
        .name = "amaran_post_prov",
    };
    esp_timer_create(&pp_args, &s_post_prov_timer);

    if (xTaskCreatePinnedToCore(mesh_poll_task, "amaran_poll", 4096, NULL, 3, &s_poll_task, 0) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

bool amaran_mesh_is_ready(void) {
    return s_bt_ready && s_cfg.configured && s_provisioned;
}

void amaran_mesh_get_stats(amaran_mesh_stats_t *out) {
    if (!out) return;
    out->bt_ready       = s_bt_ready;
    out->configured     = s_cfg.configured;
    out->provisioned    = s_provisioned;
    out->local_prov     = s_cfg.local_prov;
    out->scanning       = s_scanning;
    out->node_addr      = s_cfg.node_addr;
    out->iv_index       = s_provisioned ? bt_mesh.iv_index : s_cfg.iv_index;
    out->tx_count       = s_tx_count;
    out->tx_err_count   = s_tx_err_count;
    out->rx_snoop_count = s_rx_snoop_count;
}

const amaran_mesh_cfg_t *amaran_mesh_get_cfg(void) {
    return &s_cfg;
}

esp_err_t amaran_mesh_set_keys(const uint8_t net_key[16], const uint8_t app_key[16],
                               uint32_t iv_index, uint16_t node_addr) {
    if (!net_key || !app_key) return ESP_ERR_INVALID_ARG;

    memcpy(s_cfg.net_key, net_key, 16);
    memcpy(s_cfg.app_key, app_key, 16);
    s_cfg.iv_index   = iv_index;
    s_cfg.node_addr  = (node_addr >= 0x0001 && node_addr < 0x8000) ? node_addr : DEFAULT_NODE_ADDR;
    s_cfg.configured = true;
    s_cfg.local_prov = false;
    s_cfg.seq_base  += SEQ_STORE_STEP;

    esp_err_t err = save_cfg_nvs();
    if (err != ESP_OK) return err;

    if (s_bt_ready) {
        esp_ble_mesh_provisioner_set_primary_elem_addr(s_cfg.node_addr);
        sync_provisioner_keys_now();
    }
    return ESP_OK;
}

esp_err_t amaran_mesh_set_slot(uint8_t slot, uint16_t unicast_addr, const char *opt_name) {
    if (slot >= AMARAN_SLOT_COUNT) return ESP_ERR_INVALID_ARG;
    if (amaran_pair_is_active(s_pair.state)) return ESP_ERR_INVALID_STATE;
    if (godox_node(unicast_addr) || nanlite_mesh_slot(unicast_addr) >= 0 || is_nanlite_slot(slot)) return ESP_ERR_NOT_SUPPORTED;
    if (s_cfg.slot_addr[slot] != unicast_addr || !s_cfg.slot_paired[slot]) {
        s_models[slot] = (model_override_t){0};
        memset(&s_nanlite[slot], 0, sizeof(s_nanlite[slot]));
        s_cfg.slot_kind[slot] = AMARAN_KIND_UNKNOWN;
        s_cfg.slot_name[slot][0] = '\0';
        memset(s_cfg.slot_mac[slot], 0, sizeof(s_cfg.slot_mac[slot]));
    }
    s_cfg.slot_paired[slot] = (unicast_addr >= 0x0002 && unicast_addr < 0x8000);
    s_cfg.slot_addr[slot] = s_cfg.slot_paired[slot] ? unicast_addr : 0;
    if (opt_name && opt_name[0]) {
        snprintf(s_cfg.slot_name[slot], sizeof(s_cfg.slot_name[slot]), "%s", opt_name);
        amaran_light_kind_t kind = kind_from_name(opt_name);
        if (kind != AMARAN_KIND_UNKNOWN) s_cfg.slot_kind[slot] = kind;
    }
    if (s_provisioned && s_cfg.slot_paired[slot]) {
        ensure_slot_registered_in_pvnr(unicast_addr);
    }
    return save_cfg_nvs();
}

static esp_err_t save_nanlite_slot(uint8_t slot, nanlite_transport_t transport,
                                       uint8_t model_id, uint16_t unicast_addr,
                                       const uint8_t mac[6], uint8_t addr_type,
                                       const char *opt_name, bool manual) {
    if (slot >= AMARAN_SLOT_COUNT || model_id >= NANLITE_MODEL_COUNT) return ESP_ERR_INVALID_ARG;
    if (transport != NANLITE_TRANSPORT_UART && transport != NANLITE_TRANSPORT_MESH) return ESP_ERR_INVALID_ARG;
    if (transport == NANLITE_TRANSPORT_MESH && (unicast_addr < 0x0002 || unicast_addr >= 0x8000)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!mac || (transport == NANLITE_TRANSPORT_UART &&
        (addr_type > 1 || !memcmp(mac, (uint8_t[6]){0}, 6) ||
         !memcmp(mac, (uint8_t[6]){255,255,255,255,255,255}, 6)))) return ESP_ERR_INVALID_ARG;
    lock_state();
    if (s_cfg.slot_paired[slot] || s_restore_running || amaran_pair_is_active(s_pair.state) ||
        (transport == NANLITE_TRANSPORT_MESH && unicast_addr == s_cfg.node_addr)) {
        unlock_state();
        return ESP_ERR_INVALID_STATE;
    }
    int uart_slots = 0;
    for (int i = 0; i < AMARAN_SLOT_COUNT; ++i) {
        if (!s_cfg.slot_paired[i]) continue;
        if (nanlite_endpoint_conflicts(transport, mac, unicast_addr, s_cfg.slot_mac[i], s_cfg.slot_addr[i])) {
            unlock_state();
            return ESP_ERR_INVALID_STATE;
        }
        if (amaran_mesh_nanlite_transport(i) == NANLITE_TRANSPORT_UART) ++uart_slots;
    }
    if (transport == NANLITE_TRANSPORT_UART && uart_slots >= NANLITE_GATT_MAX_LINKS) {
        unlock_state();
        return ESP_ERR_NO_MEM;
    }
    const nanlite_model_t *m = nanlite_model_by_id(model_id);
    model_override_t old_model = s_models[slot];
    uint8_t old_kind = s_cfg.slot_kind[slot], old_mac[6];
    char old_name[sizeof(s_cfg.slot_name[slot])];
    memcpy(old_mac, s_cfg.slot_mac[slot], 6);
    memcpy(old_name, s_cfg.slot_name[slot], sizeof(old_name));
    s_models[slot] = (model_override_t){0};
    s_slot_ver[slot] = (amaran_version_t){0};
    s_nl_full_state[slot] = false;
    s_cfg.slot_addr[slot] = (transport == NANLITE_TRANSPORT_MESH) ? unicast_addr : 0;
    s_cfg.slot_kind[slot] = m->profile.kind;
    memcpy(s_cfg.slot_mac[slot], mac, 6);

    memset(&s_nanlite[slot], 0, sizeof(s_nanlite[slot]));
    s_nanlite[slot].transport = (uint8_t)transport;
    s_nanlite[slot].model_id = model_id;
    s_nanlite[slot].manual = manual;
    s_nanlite[slot].addr_type = addr_type;
    s_nanlite[slot].mesh_addr = s_cfg.slot_addr[slot];
    memcpy(s_nanlite[slot].mac, s_cfg.slot_mac[slot], 6);

    if (opt_name && opt_name[0]) {
        snprintf(s_cfg.slot_name[slot], sizeof(s_cfg.slot_name[slot]), "%s", opt_name);
    } else if (m->id != NANLITE_MODEL_UNKNOWN) {
        snprintf(s_cfg.slot_name[slot], sizeof(s_cfg.slot_name[slot]), "Nanlite %s", m->profile.name);
    } else {
        snprintf(s_cfg.slot_name[slot], sizeof(s_cfg.slot_name[slot]), "南光蓝牙灯");
    }

    s_cfg.slot_paired[slot] = true;
    esp_err_t err = save_cfg_nvs();
    if (err != ESP_OK) {
        s_cfg.slot_paired[slot] = false;
        s_cfg.slot_addr[slot] = 0;
        s_cfg.slot_kind[slot] = old_kind;
        memcpy(s_cfg.slot_mac[slot], old_mac, 6);
        memcpy(s_cfg.slot_name[slot], old_name, sizeof(old_name));
        s_models[slot] = old_model;
        s_nanlite[slot] = (nanlite_slot_meta_t){0};
    }
    unlock_state();
    if (err != ESP_OK) return err;
    forget_godox_power(slot);
    if (s_provisioned && transport == NANLITE_TRANSPORT_MESH)
        ensure_slot_registered_in_pvnr(unicast_addr);
    if (transport == NANLITE_TRANSPORT_UART) nanlite_gatt_sync_slots();
    return ESP_OK;
}

esp_err_t amaran_mesh_set_nanlite_slot(uint8_t slot, nanlite_transport_t transport,
                                       uint8_t model_id, uint16_t unicast_addr,
                                       const uint8_t mac[6], uint8_t addr_type, const char *name) {
    return save_nanlite_slot(slot, transport, model_id, unicast_addr, mac, addr_type, name, model_id != 0);
}

bool amaran_mesh_confirm_color(uint8_t slot, uint16_t addr) {
    if (slot >= AMARAN_SLOT_COUNT) return false;
    lock_state();
    bool changed = !is_nanlite_slot(slot) && !godox_saved(s_cfg.slot_kind[slot]) &&
                   s_cfg.slot_paired[slot] && s_cfg.slot_addr[slot] == addr &&
                   s_cfg.slot_kind[slot] != AMARAN_KIND_RGB_CCT;
    if (changed) s_cfg.slot_kind[slot] = AMARAN_KIND_RGB_CCT;
    unlock_state();
    if (changed) {
        esp_err_t err = save_cfg_nvs();
        ESP_LOGI(TAG, "Fixture 0x%04X confirmed RGB by HSI status (save=%s)", addr, esp_err_to_name(err));
    }
    return changed;
}

static void remember_retired_model(uint8_t slot) {
    if (slot >= AMARAN_SLOT_COUNT || godox_saved(s_cfg.slot_kind[slot])) return;
    amaran_model_t model = amaran_mesh_model(slot);
    if (model != AMARAN_UNKNOWN && memcmp(s_cfg.slot_mac[slot], (uint8_t[6]){0}, 6)) {
        s_models[slot].addr = 0;
        s_models[slot].model = (uint8_t)model;
        memcpy(s_models[slot].mac, s_cfg.slot_mac[slot], 6);
    } else {
        s_models[slot].addr = 0;
    }
}

esp_err_t amaran_mesh_unpair_slot(uint8_t slot) {
    if (slot >= AMARAN_SLOT_COUNT) return ESP_ERR_INVALID_ARG;
    // Keep slot_mac, slot_kind, and MAC-bound model as identity hints only, not a live pairing.
    uint16_t old_addr = s_cfg.slot_addr[slot];
    bool was_nl_uart = (amaran_mesh_nanlite_transport(slot) == NANLITE_TRANSPORT_UART);
    remember_retired_model(slot);
    s_slot_ver[slot] = (amaran_version_t){0};
    memset(&s_nanlite[slot], 0, sizeof(s_nanlite[slot]));
    s_nl_full_state[slot] = false;
    s_cfg.slot_paired[slot] = false;
    forget_godox_power(slot);
    s_cfg.slot_addr[slot] = 0;
    s_cfg.slot_name[slot][0] = '\0';
    if (s_bt_ready && old_addr >= 0x0002) {
        esp_ble_mesh_provisioner_delete_node_with_addr(old_addr);
    }
    esp_err_t err = save_cfg_nvs();
    if (was_nl_uart) nanlite_gatt_sync_slots();
    return err;
}

esp_err_t amaran_mesh_unpair_all(void) {
    for (int i = 0; i < AMARAN_SLOT_COUNT; i++) {
        uint16_t old_addr = s_cfg.slot_addr[i];
        remember_retired_model(i);
        s_slot_ver[i] = (amaran_version_t){0};
        memset(&s_nanlite[i], 0, sizeof(s_nanlite[i]));
        s_nl_full_state[i] = false;
        s_cfg.slot_paired[i] = false;
        forget_godox_power(i);
        s_cfg.slot_addr[i] = 0;
        s_cfg.slot_name[i][0] = '\0';
        if (s_bt_ready && old_addr >= 0x0002) {
            esp_ble_mesh_provisioner_delete_node_with_addr(old_addr);
        }
    }
    esp_err_t err = save_cfg_nvs();
    nanlite_gatt_sync_slots();
    return err;
}

esp_err_t amaran_mesh_clear_keys(void) {
    init_default_standalone_cfg();
    nanlite_gatt_sync_slots();
    if (s_bt_ready) {
        esp_ble_mesh_provisioner_set_primary_elem_addr(s_cfg.node_addr);
        sync_provisioner_keys_now();
    }
    return ESP_OK;
}

/* ---- Scan & One-Tap Pair API -------------------------------------------- */
esp_err_t amaran_mesh_scan_start(void) {
    if (!s_bt_ready) return ESP_ERR_INVALID_STATE;

    lock_state();
    if (s_pair.state == AMARAN_PAIR_RESTORING) {
        unlock_state();
        return ESP_ERR_INVALID_STATE;
    }
    memset(s_scan_list, 0, sizeof(s_scan_list));
    memset(s_name_cache, 0, sizeof(s_name_cache));
    bool already_scanning = s_request_names && (s_name_probe || s_scanning);
    s_name_probe = false;
    s_scanning = true;
    if (s_pair.state == AMARAN_PAIR_DONE || s_pair.state == AMARAN_PAIR_FAILED) {
        s_pair.state = AMARAN_PAIR_IDLE;
        s_pair.status_msg[0] = '\0';
    }
    unlock_state();

    // Also start normal BLE scan callback so we pick up human-readable BLE Local Names
    nanlite_gatt_set_paused(true);
    esp_ble_mesh_ble_scan_param_t sp = { .duration = 0 }; // 0 = continuous until stop
    esp_err_t err = already_scanning ? ESP_OK : start_name_scan(&sp);
    ESP_LOGI(TAG, "BLE Mesh unprovisioned scan STARTED (ble_name_scan=%s)", esp_err_to_name(err));
    return ESP_OK;
}

esp_err_t amaran_mesh_scan_stop(void) {
    lock_state();
    s_scanning = false;
    if (s_pair.state == AMARAN_PAIR_RESTORING) s_pair.state = AMARAN_PAIR_IDLE;
    unlock_state();
    if (s_bt_ready) {
        stop_name_scan();
    }
    nanlite_gatt_set_paused(false);
    ESP_LOGI(TAG, "BLE Mesh unprovisioned scan STOPPED");
    return ESP_OK;
}

bool amaran_mesh_is_scanning(void) {
    return s_scanning;
}

static int ml100bi_index(const uint8_t addr[6]) {
    for (int i = 0; i < AMARAN_SCAN_MAX_DEVS; ++i)
        if (!memcmp(s_ml100bi[i], addr, 6)) return i;
    return -1;
}

static amaran_model_t retired_amaran_model_locked(const uint8_t addr[6]) {
    if (!memcmp(addr, (uint8_t[6]){0}, 6)) return AMARAN_UNKNOWN;
    for (int i = 0; i < AMARAN_SLOT_COUNT; ++i) {
        if (!s_cfg.slot_paired[i] && !godox_saved(s_cfg.slot_kind[i]) &&
            !memcmp(s_models[i].mac, addr, 6) &&
            s_models[i].model > AMARAN_UNKNOWN && s_models[i].model < AMARAN_MODEL_COUNT) {
            return (amaran_model_t)s_models[i].model;
        }
    }
    return AMARAN_UNKNOWN;
}

static void identify_scan_locked(amaran_scan_dev_t *dev) {
    amaran_model_t model = AMARAN_UNKNOWN;
    const godox_model_t *paired_godox = NULL;
    const nanlite_model_t *paired_nanlite = NULL;
    bool paired_is_nl = false;
    bool valid = memcmp(dev->addr, (uint8_t[6]){0}, 6) != 0;
    for (int i = 0; valid && i < AMARAN_SLOT_COUNT; ++i) {
        if (s_cfg.slot_paired[i] && !memcmp(s_cfg.slot_mac[i], dev->addr, 6)) {
            if (is_nanlite_slot((uint8_t)i)) {
                paired_is_nl = true;
                paired_nanlite = nanlite_model_by_id(amaran_mesh_nanlite_model((uint8_t)i));
                dev->paired = true;
            } else {
                model = amaran_mesh_model(i);
                paired_godox = godox_saved(s_cfg.slot_kind[i]);
                dev->paired = !dev->bearer;
            }
            break;
        }
    }
    if (dev->uuid_model != AMARAN_UNKNOWN) {
        model = dev->uuid_model;
    } else if (model == AMARAN_UNKNOWN && valid && !paired_is_nl) {
        model = retired_amaran_model_locked(dev->addr);
    }
    const godox_model_t *saved = paired_godox ? paired_godox : godox_lookup(dev->manual_radio);
    if (!saved && valid && !paired_is_nl && ml100bi_index(dev->addr) >= 0)
        saved = godox_lookup(GODOX_ML100BI); // honour existing ML100Bi confirmations
    const nanlite_model_t *saved_nl = paired_nanlite ? paired_nanlite :
                                      (dev->manual_nanlite ? nanlite_model_by_id(dev->manual_nanlite) : NULL);
    dev->identity = fixture_identify_ble(dev->name, dev->radio, saved, model,
                                         dev->nanlite_uart_svc, dev->feasy_svc, saved_nl);
    if (dev->identity.brand == BRAND_NANLITE &&
        (dev->bearer == FIXTURE_BEARER_PB_ADV || dev->bearer == FIXTURE_BEARER_PB_GATT)) {
        dev->identity.nanlite_transport = NANLITE_TRANSPORT_MESH;
    }
    if (dev->sidus_report && dev->identity.brand == BRAND_UNKNOWN)
        dev->identity.brand = BRAND_SIDUS;
    if (dev->sidus_report && (dev->identity.brand == BRAND_GODOX || dev->identity.brand == BRAND_NANLITE))
        dev->identity = (fixture_identity_t){.brand = BRAND_CONFLICT};
    if ((!paired_godox && dev->identity.brand == BRAND_GODOX) || dev->identity.brand == BRAND_CONFLICT)
        dev->paired = false;
}

// Selection is scoped to the current scan. Persist it only on successful binding.
esp_err_t mesh_choose_godox(const uint8_t addr[6], uint8_t radio) {
    if (!addr || !godox_lookup(radio)) return ESP_ERR_INVALID_ARG;
    lock_state();
    esp_err_t err = ESP_ERR_NOT_FOUND;
    for (int i = 0; i < AMARAN_SCAN_MAX_DEVS && s_scanning; ++i) {
        amaran_scan_dev_t *d = &s_scan_list[i];
        if (!d->used || memcmp(d->addr, addr, 6) || now_ms() - d->last_seen_ms > 20000) continue;
        identify_scan_locked(d);
        if (d->identity.can_confirm && !amaran_pair_is_active(s_pair.state)) {
            d->manual_radio = radio;
            err = ESP_OK;
        }
        break;
    }
    unlock_state();
    return err;
}

esp_err_t mesh_choose_nanlite(const uint8_t addr[6], uint8_t model_id) {
    if (!addr || model_id == NANLITE_MODEL_UNKNOWN || model_id >= NANLITE_MODEL_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    lock_state();
    esp_err_t err = ESP_ERR_NOT_FOUND;
    for (int i = 0; i < AMARAN_SCAN_MAX_DEVS && s_scanning; ++i) {
        amaran_scan_dev_t *d = &s_scan_list[i];
        if (!d->used || memcmp(d->addr, addr, 6) || now_ms() - d->last_seen_ms > 20000) continue;
        identify_scan_locked(d);
        if (d->paired || d->identity.brand != BRAND_NANLITE || !d->identity.can_confirm) {
            unlock_state();
            return ESP_ERR_NOT_SUPPORTED;
        }
        d->manual_nanlite = model_id;
        err = ESP_OK;
        break;
    }
    for (int i = 0; i < NAME_CACHE_MAX && s_scanning; ++i) {
        ble_name_entry_t *e = &s_name_cache[i];
        if (!e->used || memcmp(e->addr, addr, 6) || now_ms() - e->seen > 20000) continue;
        if (!nanlite_is_brand_name(e->name) || e->radio || e->sidus_report) continue;
        e->manual_nanlite = model_id;
        err = ESP_OK;
        break;
    }
    unlock_state();
    return err;
}

// A real reset broadcasts a provisioning bearer. A proxy still belongs to
// a network. Restore either a retired Godox slot or a Sidus/Amaran fixture
// verified to advertise our local Mesh Network ID + unicast address.
static int restore_slot_locked(const uint8_t mac[6], uint16_t addr, uint32_t now,
                               const godox_model_t **out_godox,
                               amaran_model_t *out_amaran,
                               amaran_version_t *out_ver) {
    if (out_godox) *out_godox = NULL;
    if (out_amaran) *out_amaran = AMARAN_UNKNOWN;
    if (out_ver) *out_ver = (amaran_version_t){0};
    if (!s_scanning || addr < 2 || addr >= 0x8000 || addr == s_cfg.node_addr) return -1;
    for (int i = 0; i < AMARAN_SCAN_MAX_DEVS; ++i) {
        const amaran_scan_dev_t *d = &s_scan_list[i];
        if (d->used && !memcmp(d->addr, mac, 6) && now - d->last_seen_ms <= 20000) return -1;
    }
    int retired_godox = -1;
    int retired_sidus = -1;
    int free_slot = -1;
    for (int i = 0; i < AMARAN_SLOT_COUNT; ++i) {
        bool same = !memcmp(s_cfg.slot_mac[i], mac, 6);
        if (s_cfg.slot_paired[i]) {
            if (same || s_cfg.slot_addr[i] == addr) return -1;
        } else {
            if (same && godox_saved(s_cfg.slot_kind[i])) retired_godox = i;
            else if (same && !godox_saved(s_cfg.slot_kind[i])) retired_sidus = i;
            if (free_slot < 0) free_slot = i;
        }
    }

    // Check fresh cache entry matching MAC + reported unicast address.
    const ble_name_entry_t *match = NULL;
    for (int i = 0; i < NAME_CACHE_MAX; ++i) {
        const ble_name_entry_t *e = &s_name_cache[i];
        if (!e->used || e->reported_addr != addr ||
            !godox_proxy_fresh(now, e->proxy_seen, e->report_seen)) continue;
        if (memcmp(e->addr, mac, 6)) return -1;
        match = e;
        break;
    }
    if (!match) return -1;

    // Case 1: Godox retired slot restore.
    if (!match->sidus_report && match->radio) {
        if (retired_godox < 0) return -1;
        fixture_identity_t id = fixture_identify_report(match->name, match->radio, NULL, AMARAN_UNKNOWN);
        if (!id.godox || id.godox != godox_saved(s_cfg.slot_kind[retired_godox])) return -1;
        if (out_godox) *out_godox = id.godox;
        return retired_godox;
    }

    // Case 2: Sidus/Amaran provisioned proxy proven to be on our Mesh network.
    if (match->sidus_report && match->same_network) {
        int slot = retired_sidus >= 0 ? retired_sidus : free_slot;
        if (slot < 0) return -1;
        if (out_amaran) {
            amaran_model_t m = match->uuid_model ? match->uuid_model : amaran_identify(match->name);
            if (m == AMARAN_UNKNOWN) m = retired_amaran_model_locked(mac);
            *out_amaran = m;
        }
        if (out_ver && match->live_ver.valid) *out_ver = match->live_ver;
        return slot;
    }
    return -1;
}

esp_err_t mesh_restore_fixture(const uint8_t mac[6], uint16_t addr) {
    if (!mac || !amaran_mesh_is_ready() || !s_poll_task) return ESP_ERR_INVALID_STATE;
    lock_state();
    const godox_model_t *gd = NULL;
    amaran_model_t am_model = AMARAN_UNKNOWN;
    amaran_version_t ver = {0};
    int slot = restore_slot_locked(mac, addr, now_ms(), &gd, &am_model, &ver);
    if (slot < 0 || s_restore_running || amaran_pair_is_active(s_pair.state)) {
        unlock_state();
        return ESP_ERR_INVALID_STATE;
    }
    memset(&s_pair, 0, sizeof(s_pair));
    s_pair.state = AMARAN_PAIR_RESTORING;
    s_pair.target_slot = slot;
    s_pair.assigned_addr = addr;
    s_pair.godox = gd;
    s_pair.amaran_model = am_model;
    s_pair.restore_ver = ver;
    s_pair.detected_kind = gd ? gd->profile.kind :
                           am_model ? amaran_profile(am_model)->kind :
                           ver.valid ? ver.kind : AMARAN_KIND_UNKNOWN;
    memcpy(s_pair.addr, mac, 6);
    if (gd) {
        snprintf(s_pair.device_label, sizeof(s_pair.device_label), "Godox %s", gd->profile.name);
    } else if (am_model != AMARAN_UNKNOWN) {
        snprintf(s_pair.device_label, sizeof(s_pair.device_label), "amaran %s", amaran_profile(am_model)->name);
    } else {
        snprintf(s_pair.device_label, sizeof(s_pair.device_label), "Sidus %02X%02X", mac[4], mac[5]);
    }
    snprintf(s_pair.status_msg, sizeof(s_pair.status_msg), "%s", UI_SCAN_RESTORING);
    unlock_state();
    xTaskNotifyGive(s_poll_task);
    return ESP_OK;
}

esp_err_t mesh_restore_godox(const uint8_t mac[6], uint16_t addr) {
    return mesh_restore_fixture(mac, addr);
}

int amaran_mesh_get_scan_list(amaran_scan_dev_t *out, int max_count) {
    if (!out || max_count <= 0) return 0;
    int count = 0;
    lock_state();
    uint32_t now = now_ms();
    for (int i = 0; i < AMARAN_SCAN_MAX_DEVS && count < max_count; i++) {
        if (!s_scan_list[i].used) continue;
        // Expire stale beacons not heard for >20s
        if (now - s_scan_list[i].last_seen_ms > 20000) {
            s_scan_list[i].used = false;
            continue;
        }
        out[count] = s_scan_list[i];
        identify_scan_locked(&out[count++]);
    }
    // A provisioned proxy has no provisioning bearer. It can only be
    // restored after verifying it belongs to our network and replies live.
    for (int i = 0; i < NAME_CACHE_MAX && count < max_count; ++i) {
        const ble_name_entry_t *e = &s_name_cache[i];
        if (!e->used || now - e->seen > 20000) continue;
        bool duplicate = false;
        for (int j = 0; j < count; ++j)
            if (!memcmp(out[j].addr, e->addr, 6)) duplicate = true;
        if (duplicate) continue;
        amaran_scan_dev_t *d = &out[count];
        *d = (amaran_scan_dev_t){.used = true, .last_seen_ms = e->seen, .rssi = e->rssi,
                                 .addr_type = e->addr_type};
        memcpy(d->addr, e->addr, 6);
        apply_scan_info(d, e);
        identify_scan_locked(d);
        if (d->identity.brand == BRAND_NANLITE &&
            d->identity.nanlite_transport == NANLITE_TRANSPORT_UART && !d->paired) {
            d->bearer = FIXTURE_BEARER_BLE_UART;
        }
        if (godox_proxy_fresh(now, e->proxy_seen, e->report_seen))
            d->proxy_addr = e->reported_addr;
        d->can_restore = !d->paired &&
                         restore_slot_locked(d->addr, d->proxy_addr, now, NULL, NULL, NULL) >= 0;
        if (d->identity.brand != BRAND_UNKNOWN) ++count;
    }
    unlock_state();
    return count;
}

static uint16_t alloc_free_unicast_addr(uint8_t slot) {
    // Reuse slot's existing address if already valid, otherwise pick first unused even addr >= 0x0002
    for (uint16_t cand = 0x0002; cand <= 0x002E; cand += 2) {
        bool in_use = false;
        for (int i = 0; i < AMARAN_SLOT_COUNT; i++) {
            if (i != slot && s_cfg.slot_paired[i] && s_cfg.slot_addr[i] == cand) {
                in_use = true;
                break;
            }
        }
        if (!in_use) return cand;
    }
    return (uint16_t)(0x0002 + slot * 2);
}

enum { PAIR_SLOT_AUTO = -1 };

static int select_pair_slot(const amaran_scan_dev_t *dev) {
    int free_slot = -1;
    for (int i = 0; i < AMARAN_SLOT_COUNT; i++) {
        if (s_cfg.slot_paired[i]) {
            if (memcmp(s_cfg.slot_mac[i], dev->addr, sizeof(dev->addr)) == 0) {
                return i;
            }
        } else if (free_slot < 0) {
            free_slot = i;
        }
    }
    return free_slot;
}

static esp_err_t start_pairing_device(int slot, amaran_scan_dev_t *dev) {
    lock_state();
    if (s_restore_running || amaran_pair_is_active(s_pair.state)) {
        unlock_state();
        return ESP_ERR_INVALID_STATE;
    }
    // Revalidate the latest scan response under the lock before touching
    // slots, node records or the provisioning state (both UI and serial).
    bool current = false;
    for (int i = 0; i < AMARAN_SCAN_MAX_DEVS; ++i) {
        const amaran_scan_dev_t *live = &s_scan_list[i];
        if (!live->used || memcmp(live->uuid, dev->uuid, 16)) continue;
        if (memcmp(live->addr, dev->addr, 6)) { current = false; break; }
        *dev = *live;
        current = now_ms() - live->last_seen_ms <= 20000;
    }
    identify_scan_locked(dev);
    if (!s_scanning || !current || !fixture_can_pair(dev->identity, dev->bearer, dev->uuid)) {
        unlock_state();
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (slot == PAIR_SLOT_AUTO) slot = select_pair_slot(dev);
    if (slot < 0) {
        unlock_state();
        set_pair_state(AMARAN_PAIR_FAILED, "已达最大 10 台设备上限，请先移除旧设备");
        return ESP_ERR_NO_MEM;
    }
    if ((dev->identity.brand == BRAND_NANLITE && (!s_nl_bound || dev->paired || s_cfg.slot_paired[slot])) ||
        is_nanlite_slot(slot) || (s_cfg.slot_paired[slot] && memcmp(s_cfg.slot_mac[slot], dev->addr, 6))) {
        unlock_state();
        return ESP_ERR_INVALID_STATE;
    }
    uint16_t target_addr = alloc_free_unicast_addr(slot);

    memset(&s_pair, 0, sizeof(s_pair));
    s_pair.godox = dev->identity.godox;
    s_pair.nanlite_mesh = (dev->identity.brand == BRAND_NANLITE);
    s_pair.nanlite_manual = dev->identity.manual;
    s_pair.nanlite_model = dev->identity.nanlite ? (uint8_t)dev->identity.nanlite->id : dev->manual_nanlite;
    s_pair.addr_type = dev->addr_type;
    s_pair.amaran_model = s_pair.nanlite_mesh ? AMARAN_UNKNOWN :
                          (dev->uuid_model != AMARAN_UNKNOWN ? dev->uuid_model : amaran_identify(dev->name));
    s_pair.state         = AMARAN_PAIR_PROVISIONING;
    s_pair.target_slot   = slot;
    s_pair.assigned_addr = target_addr;
    memcpy(s_pair.uuid, dev->uuid, sizeof(dev->uuid));
    memcpy(s_pair.addr, dev->addr, sizeof(dev->addr));
    s_pair.detected_kind = s_pair.nanlite_mesh
                               ? nanlite_model_by_id(s_pair.nanlite_model)->profile.kind
                               : s_pair.amaran_model != AMARAN_UNKNOWN
                                     ? amaran_profile(s_pair.amaran_model)->kind
                                     : AMARAN_KIND_UNKNOWN;
    snprintf(s_pair.ble_name, sizeof(s_pair.ble_name), "%s", dev->name);
    if (s_pair.nanlite_mesh) {
        const nanlite_model_t *nlm = nanlite_model_by_id(s_pair.nanlite_model);
        if (nlm->id != NANLITE_MODEL_UNKNOWN) {
            snprintf(s_pair.device_label, sizeof(s_pair.device_label), "Nanlite %s", nlm->profile.name);
        } else if (dev->name[0]) {
            snprintf(s_pair.device_label, sizeof(s_pair.device_label), "%s", dev->name);
        } else {
            snprintf(s_pair.device_label, sizeof(s_pair.device_label), "Nanlite %02X%02X",
                     dev->addr[4], dev->addr[5]);
        }
    } else if (s_pair.godox) {
        snprintf(s_pair.device_label, sizeof(s_pair.device_label), "Godox %s", s_pair.godox->profile.name);
    } else if (s_pair.amaran_model != AMARAN_UNKNOWN) {
        snprintf(s_pair.device_label, sizeof(s_pair.device_label), "amaran %s",
                 amaran_profile(s_pair.amaran_model)->name);
    } else if (dev->name[0]) {
        snprintf(s_pair.device_label, sizeof(s_pair.device_label), "%s", dev->name);
    } else {
        snprintf(s_pair.device_label, sizeof(s_pair.device_label), "Sidus %02X%02X",
                 dev->addr[4], dev->addr[5]);
    }
    snprintf(s_pair.status_msg, sizeof(s_pair.status_msg), "正在配网 %s -> 0x%04X...",
             s_pair.device_label, target_addr);
    unlock_state();

    // Pause auxiliary BLE name scanning during provisioning so PB-ADV/PB-GATT has clean radio bandwidth
    stop_name_scan();

    // Remove any stale node record ONLY if it already exists
    if (bt_mesh_provisioner_get_node_with_addr(target_addr) != NULL) {
        esp_ble_mesh_provisioner_delete_node_with_addr(target_addr);
    }
    if (bt_mesh_provisioner_get_node_with_uuid(dev->uuid) != NULL) {
        esp_ble_mesh_provisioner_delete_node_with_uuid(dev->uuid);
    }

    if (s_pair_watchdog) {
        esp_timer_stop(s_pair_watchdog);
        esp_timer_start_once(s_pair_watchdog, PAIR_WATCHDOG_US);
    }

    ESP_LOGI(TAG, "Starting Provisioning: slot=%d addr=0x%04X bearer=%s MAC=%02X:%02X:%02X:%02X:%02X:%02X",
             slot, target_addr, (dev->bearer == ESP_BLE_MESH_PROV_ADV) ? "PB-ADV" : "PB-GATT",
             dev->addr[0], dev->addr[1], dev->addr[2], dev->addr[3], dev->addr[4], dev->addr[5]);

    esp_err_t err = esp_ble_mesh_provisioner_prov_device_with_addr(
        dev->uuid, dev->addr, (esp_ble_mesh_addr_type_t)dev->addr_type,
        (esp_ble_mesh_prov_bearer_t)dev->bearer, dev->oob_info, target_addr);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "prov_device_with_addr failed: %s", esp_err_to_name(err));
        set_pair_state(AMARAN_PAIR_FAILED, "发起蓝牙配网失败，请重试");
    }
    return err;
}

static esp_err_t pair_uart(int slot, const amaran_scan_dev_t *d) {
    if (!s_scanning || d->paired || d->identity.brand != BRAND_NANLITE ||
        d->bearer != FIXTURE_BEARER_BLE_UART || !fixture_can_pair(d->identity, d->bearer, d->uuid))
        return ESP_ERR_NOT_SUPPORTED;
    if (slot == PAIR_SLOT_AUTO) slot = select_pair_slot(d);
    if (slot < 0) return ESP_ERR_NO_MEM;
    uint8_t mid = d->identity.nanlite ? d->identity.nanlite->id : NANLITE_MODEL_UNKNOWN;
    esp_err_t err = save_nanlite_slot(slot, NANLITE_TRANSPORT_UART, mid, 0, d->addr,
                                      d->addr_type, d->name, d->identity.manual);
    if (err != ESP_OK) {
        if (err != ESP_ERR_INVALID_STATE)
            set_pair_state(AMARAN_PAIR_FAILED, err == ESP_ERR_NO_MEM ? "BLE UART 已达上限" : UI_SCAN_SAVE_ERROR);
        return err;
    }
    lock_state();
    memset(&s_pair, 0, sizeof(s_pair));
    s_pair.target_slot = slot;
    s_pair.detected_kind = nanlite_model_by_id(mid)->profile.kind;
    snprintf(s_pair.device_label, sizeof(s_pair.device_label), "%s", s_cfg.slot_name[slot]);
    s_caps_pending = true;
    unlock_state();
    set_pair_state(AMARAN_PAIR_DONE, "已保存 BLE 灯具，关闭扫描后验证连接");
    return ESP_OK;
}

esp_err_t amaran_mesh_pair_nanlite_uart(const uint8_t mac[6]) {
    if (!mac) return ESP_ERR_INVALID_ARG;
    amaran_scan_dev_t list[AMARAN_SCAN_MAX_DEVS];
    int count = amaran_mesh_get_scan_list(list, AMARAN_SCAN_MAX_DEVS);
    for (int i = 0; i < count; ++i)
        if (!memcmp(list[i].addr, mac, 6)) return pair_uart(PAIR_SLOT_AUTO, &list[i]);
    return ESP_ERR_NOT_FOUND;
}

esp_err_t amaran_mesh_pair_auto_by_uuid(const uint8_t uuid[AMARAN_SCAN_UUID_LEN]) {
    if (!uuid || !memcmp(uuid, (uint8_t[16]){0}, 16)) return ESP_ERR_INVALID_ARG;
    if (!s_provisioned) return ESP_ERR_INVALID_STATE;

    amaran_scan_dev_t list[AMARAN_SCAN_MAX_DEVS];
    int count = amaran_mesh_get_scan_list(list, AMARAN_SCAN_MAX_DEVS);
    for (int i = 0; i < count; i++) {
        if (memcmp(list[i].uuid, uuid, sizeof(list[i].uuid)) == 0) {
            return start_pairing_device(PAIR_SLOT_AUTO, &list[i]);
        }
    }
    return ESP_ERR_NOT_FOUND;
}

static esp_err_t pair_scanned_index(int slot, int scan_idx) {
    amaran_scan_dev_t list[AMARAN_SCAN_MAX_DEVS];
    int count = amaran_mesh_get_scan_list(list, AMARAN_SCAN_MAX_DEVS);
    if (scan_idx < 0 || scan_idx >= count) return ESP_ERR_NOT_FOUND;
    if (list[scan_idx].bearer == FIXTURE_BEARER_BLE_UART) return pair_uart(slot, &list[scan_idx]);
    return start_pairing_device(slot, &list[scan_idx]);
}

esp_err_t amaran_mesh_pair_auto(int scan_idx) {
    if (!s_provisioned) return ESP_ERR_INVALID_STATE;
    return pair_scanned_index(PAIR_SLOT_AUTO, scan_idx);
}

esp_err_t amaran_mesh_pair_start(uint8_t slot, int scan_idx) {
    if (!s_provisioned || slot >= AMARAN_SLOT_COUNT) return ESP_ERR_INVALID_ARG;
    return pair_scanned_index(slot, scan_idx);
}

void amaran_mesh_pair_cancel(void) {
    if (s_pair_watchdog) esp_timer_stop(s_pair_watchdog);
    set_pair_state(AMARAN_PAIR_IDLE, "");
}

void amaran_mesh_get_pair_status(amaran_pair_status_t *out) {
    if (!out) return;
    lock_state();
    out->state         = s_pair.state;
    out->target_slot   = s_pair.target_slot;
    out->assigned_addr = s_pair.assigned_addr;
    out->detected_kind = s_pair.detected_kind;
    snprintf(out->device_label, sizeof(out->device_label), "%s", s_pair.device_label);
    snprintf(out->status_msg, sizeof(out->status_msg), "%s", s_pair.status_msg);
    unlock_state();
}

/* ---- Telink 0x26 TX ----------------------------------------------------- */
static esp_err_t send_access(uint16_t dst, uint32_t opcode, uint8_t *payload, size_t len) {
    if (!s_bt_ready || !s_provisioned || !payload || len == 0) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_ble_mesh_msg_ctx_t ctx = {
        .net_idx  = NET_KEY_INDEX,
        .app_idx  = APP_KEY_INDEX,
        .addr     = dst,
        .send_ttl = 5,
    };

    esp_err_t err = esp_ble_mesh_client_model_send_msg(
        &s_vnd_models[0], &ctx, opcode,
        (uint16_t)len, payload, 0, false, ROLE_PROVISIONER);
    if (err == ESP_OK) {
        s_tx_count++;
        maybe_bump_seq_nvs();
    } else {
        s_tx_err_count++;
        ESP_LOGW(TAG, "send_access dst=0x%04X err=%s", dst, esp_err_to_name(err));
    }
    return err;
}

static esp_err_t send_telink_raw(uint16_t dst, uint8_t *payload, size_t len) {
    if (godox_node(dst) || nanlite_mesh_slot(dst) >= 0) return ESP_ERR_NOT_SUPPORTED;
    return send_access(dst, AMARAN_TELINK_OPCODE, payload, len);
}

static esp_err_t send_nanlite_mesh(uint16_t dst, uint8_t frame[NANLITE_MESH_FRAME_SIZE]) {
    int slot = nanlite_mesh_slot(dst);
    if (!s_bt_ready || !s_provisioned || !s_nl_bound || !frame || slot < 0) return ESP_ERR_INVALID_STATE;
    nanlite_mesh_format_set(frame, s_nl_full_state[slot]);
    esp_ble_mesh_msg_ctx_t ctx = {
        .net_idx  = NET_KEY_INDEX,
        .app_idx  = NANLITE_APP_KEY_INDEX,
        .addr     = dst,
        .send_ttl = 5,
    };
    esp_err_t err = esp_ble_mesh_client_model_send_msg(
        &s_vnd_models[1], &ctx, NANLITE_OP,
        NANLITE_MESH_FRAME_SIZE, frame, 0, false, ROLE_PROVISIONER);
    if (err == ESP_OK) {
        s_tx_count++;
        maybe_bump_seq_nvs();
    } else {
        s_tx_err_count++;
        ESP_LOGW(TAG, "send_nanlite_mesh dst=0x%04X err=%s", dst, esp_err_to_name(err));
    }
    return err;
}

static esp_err_t send_godox(uint16_t dst, uint8_t frame[GODOX_FRAME_SIZE]) {
    esp_err_t err = send_access(dst, GODOX_OP, frame, GODOX_FRAME_SIZE);
    if (frame[0] != 0xfd) amaran_mesh_schedule_refresh();
    ESP_LOGI(TAG, "[GODOX TX] dst=0x%04X cmd=%02x arg=%u value=%u %s",
             dst, frame[0], frame[1], frame[2], esp_err_to_name(err));
    return err;
}

// Read-only CMD_VERSION probe for provisioned Sidus/Amaran fixtures on our own Mesh network.
static void probe_sidus_versions_task(void) {
    uint16_t targets[AMARAN_SCAN_MAX_DEVS];
    int n_targets = 0;
    lock_state();
    uint32_t now = now_ms();
    for (int i = 0; i < NAME_CACHE_MAX && n_targets < AMARAN_SCAN_MAX_DEVS; ++i) {
        ble_name_entry_t *e = &s_name_cache[i];
        if (!e->used || !e->sidus_report || !e->same_network ||
            e->reported_addr < 2 || e->reported_addr >= 0x8000 ||
            e->reported_addr == s_cfg.node_addr ||
            now - e->seen > 20000 || e->live_ver.valid) continue;
        if (e->ver_probed && now - e->ver_probe_ms < 8000) continue;
        if (godox_node(e->reported_addr)) continue;
        e->ver_probed = true;
        e->ver_probe_ms = now;
        targets[n_targets++] = e->reported_addr;
    }
    unlock_state();
    for (int i = 0; i < n_targets; ++i) {
        uint16_t addr = targets[i];
        bool temporary = !bt_mesh_provisioner_get_node_with_addr(addr);
        ensure_slot_registered_in_pvnr(addr);
        amaran_mesh_send_version_req(addr);
        vTaskDelay(pdMS_TO_TICKS(220));
        bool paired = false;
        lock_state();
        for (int s = 0; s < AMARAN_SLOT_COUNT; ++s)
            if (s_cfg.slot_paired[s] && s_cfg.slot_addr[s] == addr) paired = true;
        unlock_state();
        if (temporary && !paired) esp_ble_mesh_provisioner_delete_node_with_addr(addr);
    }
}

// Runs on the poll task, never blocks LVGL or writes flash from the radio callback.
static void restore_fixture_task(void) {
    lock_state();
    if (s_pair.state != AMARAN_PAIR_RESTORING) {
        unlock_state();
        return;
    }
    uint16_t addr = s_pair.assigned_addr;
    uint8_t slot = s_pair.target_slot;
    const godox_model_t *gd = s_pair.godox;
    // The poll task may still have been in its startup delay at tap time.
    if (restore_slot_locked(s_pair.addr, addr, now_ms(), NULL, NULL, NULL) != slot) {
        s_pair.state = AMARAN_PAIR_FAILED;
        snprintf(s_pair.status_msg, sizeof(s_pair.status_msg), "%s", UI_SCAN_CHANGED);
        unlock_state();
        return;
    }
    s_restore_running = true;
    unlock_state();
    bool temporary = !bt_mesh_provisioner_get_node_with_addr(addr);
    ensure_slot_registered_in_pvnr(addr);
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (gd) {
            uint8_t frame[GODOX_FRAME_SIZE];
            godox_query(false, frame);
            send_godox(addr, frame);
        } else {
            amaran_mesh_send_version_req(addr);
            vTaskDelay(pdMS_TO_TICKS(100));
            amaran_mesh_send_status_req(addr);
        }
        vTaskDelay(pdMS_TO_TICKS(650));
        lock_state();
        bool stop = s_pair.state != AMARAN_PAIR_RESTORING || s_pair.restore_reply;
        unlock_state();
        if (stop) break;
    }

    lock_state();
    bool active = s_pair.state == AMARAN_PAIR_RESTORING &&
                  s_pair.assigned_addr == addr && s_pair.target_slot == slot;
    bool ok = active && s_pair.restore_reply &&
              restore_slot_locked(s_pair.addr, addr, now_ms(), NULL, NULL, NULL) == slot;
    const char *error = UI_SCAN_RETRY;
    if (ok) {
        s_cfg.slot_addr[slot] = addr;
        s_cfg.slot_paired[slot] = true;
        memcpy(s_cfg.slot_mac[slot], s_pair.addr, 6);
        if (gd) {
            s_cfg.slot_kind[slot] = godox_slot_kind(gd);
            snprintf(s_cfg.slot_name[slot], sizeof(s_cfg.slot_name[slot]), "Godox %s", gd->profile.name);
            s_godox_hsi[slot] = s_godox_query_cct[slot] = false;
        } else {
            amaran_model_t m = s_pair.amaran_model;
            s_slot_ver[slot] = s_pair.restore_ver;
            if (m != AMARAN_UNKNOWN) {
                s_cfg.slot_kind[slot] = amaran_profile(m)->kind;
                snprintf(s_cfg.slot_name[slot], sizeof(s_cfg.slot_name[slot]), "amaran %s",
                         amaran_profile(m)->name);
                if (!memcmp(s_models[slot].mac, s_pair.addr, 6) && s_models[slot].model == m)
                    s_models[slot].addr = addr;
            } else {
                s_cfg.slot_kind[slot] = s_pair.restore_ver.valid
                                            ? s_pair.restore_ver.kind
                                            : AMARAN_KIND_UNKNOWN;
                s_cfg.slot_name[slot][0] = '\0';
            }
        }
        if (save_cfg_nvs() != ESP_OK) {
            s_cfg.slot_addr[slot] = 0;
            s_cfg.slot_paired[slot] = false;
            s_cfg.slot_name[slot][0] = 0;
            s_slot_ver[slot] = (amaran_version_t){0};
            error = UI_SCAN_SAVE_ERROR;
            ok = false;
        } else {
            s_caps_pending = true;
        }
    }
    if (active) {
        s_pair.state = ok ? AMARAN_PAIR_DONE : AMARAN_PAIR_FAILED;
        if (ok) {
            const char *lbl = gd ? gd->profile.name :
                              s_pair.amaran_model ? amaran_profile(s_pair.amaran_model)->name :
                              s_pair.restore_ver.valid
                                  ? (s_pair.restore_ver.kind == AMARAN_KIND_RGB_CCT ? "全彩灯" : "双色温灯")
                                  : "Sidus";
            snprintf(s_pair.status_msg, sizeof(s_pair.status_msg), UI_SCAN_RESTORED, lbl, addr);
        } else {
            snprintf(s_pair.status_msg, sizeof(s_pair.status_msg), "%s", error);
        }
    }
    unlock_state();
    if (ok) amaran_mesh_schedule_refresh();
    else if (temporary) esp_ble_mesh_provisioner_delete_node_with_addr(addr);
    lock_state();
    s_restore_running = false;
    unlock_state();
}

esp_err_t amaran_mesh_send_onoff(uint16_t dst, bool on) {
    // No independent power bit. Callers restoring output must supply the saved level.
    if (nanlite_mesh_slot(dst) >= 0)
        return on ? ESP_ERR_NOT_SUPPORTED : amaran_mesh_send_brightness(dst, 0);
    if (godox_node(dst)) {
        uint8_t frame[GODOX_FRAME_SIZE];
        godox_power(on, frame);
        return send_godox(dst, frame);
    }
    uint8_t p[10];
    amaran_telink_onoff(on, p);
    esp_err_t err = send_telink_raw(dst, p, sizeof(p));
    amaran_mesh_schedule_refresh();
    return err;
}

esp_err_t amaran_mesh_send_brightness(uint16_t dst, uint8_t pct) {
    if (pct > 100) pct = 100;
    if (nanlite_mesh_slot(dst) >= 0) {
        uint8_t frame[NANLITE_MESH_FRAME_SIZE];
        nanlite_mesh_brightness(++s_nanlite_roll, pct, frame);
        return send_nanlite_mesh(dst, frame);
    }
    uint8_t p[10];
    amaran_telink_brightness((uint16_t)pct * 10, p);
    esp_err_t err = send_telink_raw(dst, p, sizeof(p));
    amaran_mesh_schedule_refresh();
    return err;
}

esp_err_t amaran_mesh_send_cct(uint16_t dst, uint16_t kelvin, uint8_t pct, int gm_neg100_pos100) {
    int nl_slot = nanlite_mesh_slot(dst);
    if (nl_slot >= 0) {
        const amaran_profile_t *prof = &nanlite_model_by_id(amaran_mesh_nanlite_model((uint8_t)nl_slot))->profile;
        uint8_t frame[NANLITE_MESH_FRAME_SIZE];
        esp_err_t err = ESP_OK;
        if (s_nl_full_state[nl_slot] && prof->kind == AMARAN_KIND_RGB_CCT) {
            nanlite_mesh_mode(++s_nanlite_roll, false, frame);
            err = send_nanlite_mesh(dst, frame);
        }
        nanlite_mesh_brightness(++s_nanlite_roll, pct, frame);
        if (err == ESP_OK) err = send_nanlite_mesh(dst, frame);
        if (err == ESP_OK && prof->kind != AMARAN_KIND_UNKNOWN && prof->max_k > prof->min_k) {
            nanlite_mesh_cct(++s_nanlite_roll, prof, kelvin, frame);
            err = send_nanlite_mesh(dst, frame);
        }
        if (err == ESP_OK && !s_nl_full_state[nl_slot] && nanlite_gm_limit(prof, NANLITE_TRANSPORT_MESH) > 0) {
            nanlite_mesh_gm(++s_nanlite_roll, prof, gm_neg100_pos100, frame);
            err = send_nanlite_mesh(dst, frame);
        }
        return err;
    }
    int slot = godox_slot(dst);
    if (slot >= 0) {
        uint8_t frame[GODOX_FRAME_SIZE];
        const godox_model_t *gd = godox_saved(s_cfg.slot_kind[slot]);
        godox_cct(&gd->profile, pct, kelvin, gm_neg100_pos100, frame);
        s_godox_hsi[slot] = false;
        return send_godox(dst, frame);
    }
    uint8_t p[10];
    if (pct > 100) pct = 100;
    amaran_telink_cct(kelvin, (uint16_t)pct * 10, gm_neg100_pos100 / 10, p);
    esp_err_t err = send_telink_raw(dst, p, sizeof(p));
    amaran_mesh_schedule_refresh();
    return err;
}

esp_err_t amaran_mesh_send_hsi(uint16_t dst, uint16_t hue_deg, uint8_t sat_pct, uint8_t pct) {
    int nl_slot = nanlite_mesh_slot(dst);
    if (nl_slot >= 0) {
        const amaran_profile_t *prof = &nanlite_model_by_id(amaran_mesh_nanlite_model((uint8_t)nl_slot))->profile;
        if (prof->kind != AMARAN_KIND_RGB_CCT) return ESP_ERR_NOT_SUPPORTED;
        uint8_t frame[NANLITE_MESH_FRAME_SIZE];
        esp_err_t err = ESP_OK;
        if (s_nl_full_state[nl_slot]) {
            nanlite_mesh_mode(++s_nanlite_roll, true, frame);
            err = send_nanlite_mesh(dst, frame);
        }
        nanlite_mesh_brightness(++s_nanlite_roll, pct, frame);
        if (err == ESP_OK) err = send_nanlite_mesh(dst, frame);
        if (err == ESP_OK) {
            nanlite_mesh_hue(++s_nanlite_roll, hue_deg, frame);
            err = send_nanlite_mesh(dst, frame);
        }
        if (err == ESP_OK) {
            nanlite_mesh_sat(++s_nanlite_roll, sat_pct, frame);
            err = send_nanlite_mesh(dst, frame);
        }
        return err;
    }
    int slot = godox_slot(dst);
    if (slot >= 0) {
        const godox_model_t *gd = godox_saved(s_cfg.slot_kind[slot]);
        if (gd->profile.kind != AMARAN_KIND_RGB_CCT) return ESP_ERR_NOT_SUPPORTED;
        uint8_t frame[GODOX_FRAME_SIZE];
        godox_hsi(pct, hue_deg, sat_pct, frame);
        s_godox_hsi[slot] = true;
        s_godox_query_cct[slot] = false;
        return send_godox(dst, frame);
    }
    uint8_t p[10];
    if (pct > 100) pct = 100;
    amaran_telink_hsi(hue_deg, sat_pct, (uint16_t)pct * 10, p);
    esp_err_t err = send_telink_raw(dst, p, sizeof(p));
    amaran_mesh_schedule_refresh();
    return err;
}

esp_err_t amaran_mesh_send_version_req(uint16_t dst) {
    if (godox_node(dst) || nanlite_mesh_slot(dst) >= 0) return ESP_ERR_NOT_SUPPORTED;
    uint8_t p[10];
    amaran_telink_version_request(p);
    return send_telink_raw(dst, p, sizeof(p));
}

esp_err_t amaran_mesh_send_status_req(uint16_t dst) {
    int nl_slot = nanlite_mesh_slot(dst);
    if (nl_slot >= 0) {
        uint8_t frame[NANLITE_MESH_FRAME_SIZE];
        int slot = nl_slot;
        nanlite_mesh_query_state(++s_nanlite_roll, frame);
        esp_err_t err = send_nanlite_mesh(dst, frame);
        if (s_nl_full_state[slot] || err != ESP_OK) return err;
        const amaran_profile_t *p = &nanlite_model_by_id(amaran_mesh_nanlite_model(slot))->profile;
        uint8_t opt = NANLITE_OPT_BRIGHTNESS;
        if (p->kind != AMARAN_KIND_UNKNOWN && p->min_k < p->max_k) {
            static const uint8_t opts[] = {NANLITE_OPT_BRIGHTNESS, NANLITE_OPT_CCT,
                NANLITE_OPT_BRIGHTNESS, NANLITE_OPT_GM, NANLITE_OPT_BRIGHTNESS,
                NANLITE_OPT_HUE, NANLITE_OPT_BRIGHTNESS, NANLITE_OPT_SAT};
            opt = opts[s_nl_query_index[slot]++ % sizeof(opts)];
            if ((opt == NANLITE_OPT_GM && p->gm == GM_NONE) ||
                (opt >= NANLITE_OPT_HUE && p->kind != AMARAN_KIND_RGB_CCT)) opt = NANLITE_OPT_BRIGHTNESS;
        }
        nanlite_mesh_query(++s_nanlite_roll, opt, frame);
        return send_nanlite_mesh(dst, frame);
    }
    int slot = godox_slot(dst);
    if (slot >= 0) {
        uint8_t frame[GODOX_FRAME_SIZE];
        // Some RGB firmware returns only A0. Keep checking presence while in HSI.
        bool hsi = s_godox_hsi[slot] && !s_godox_query_cct[slot];
        godox_query(hsi, frame);
        s_godox_query_cct[slot] = hsi;
        return send_godox(dst, frame);
    }
    uint8_t p[10];
    amaran_telink_status_request(p);
    return send_telink_raw(dst, p, sizeof(p));
}

void amaran_mesh_poll_all(void) {
    if (!s_provisioned) return;
    for (int i = 0; i < AMARAN_SLOT_COUNT; i++) {
        if (!s_cfg.slot_paired[i]) continue;
        if (amaran_mesh_nanlite_transport((uint8_t)i) == NANLITE_TRANSPORT_UART) continue;
        uint16_t addr = s_cfg.slot_addr[i];
        if (addr >= 0x0002 && addr < 0x8000) {
            if (!godox_saved(s_cfg.slot_kind[i]) && !is_nanlite_slot((uint8_t)i) && !s_slot_ver[i].valid) {
                amaran_mesh_send_version_req(addr);
                vTaskDelay(pdMS_TO_TICKS(45));
            }
            amaran_mesh_send_status_req(addr);
            vTaskDelay(pdMS_TO_TICKS(45));
        }
    }
}

void amaran_mesh_schedule_refresh(void) {
    if (!s_refresh_timer || !s_provisioned) return;
    esp_timer_stop(s_refresh_timer);
    esp_timer_start_once(s_refresh_timer, REFRESH_DEBOUNCE_US);
}
