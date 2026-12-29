#include "mesh_internal.h"
#include "esp_random.h"
#include "nvs.h"
#include "nvs_flash.h"
// ESP-IDF v6.1.1 internal headers for zero-IDF-patch status snooping & Provisioner node registration
#include "mesh/adapter.h"
#include "net.h"
#include "crypto.h"
#include "access.h"
#include "pvnr_mgmt.h"

static const char *TAG = "AMARAN_MESH";

mesh_config_t mesh_config;

#define NVS_NAMESPACE            "amaran_mesh"
#define NVS_KEY_CFG              "cfg_v6"
#define NVS_KEY_CFG_V5           "cfg_v5"
#define NVS_KEY_CFG_V4           "cfg_v4"
#define NVS_KEY_CFG_V3           "cfg_v3"
#define SEQ_STORE_STEP           1024
#define NVS_KEY_NANLITE     "nanlite_v1"
#define NVS_KEY_NL_APP "nl_app_v1"
// Keep cfg_v6 and scene blobs compatible with older 5-slot NVS records via migration.
// Bind each override to the paired node; local model confirmations stay independent of Mesh keys.
#define NVS_KEY_ML100BI "ml100bi_v1"
#define NVS_KEY_MODELS    "models_v2"
#define NVS_KEY_MODELS_V1 "models_v1"
// Godox FE is unacknowledged. Save only a local hint, never replay it at boot.
#define GODOX_POWER_KEY "gd_pwr1_%u"

void mesh_forget_godox_power(uint8_t slot) {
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
    if (!on || slot >= AMARAN_SLOT_COUNT || !mesh_config.cfg.slot_paired[slot]) return false;
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) return false;
    char key[16];
    snprintf(key, sizeof(key), GODOX_POWER_KEY, slot);
    godox_power_record_t record;
    size_t len = sizeof(record);
    esp_err_t err = nvs_get_blob(h, key, &record, &len);
    nvs_close(h);
    if (err != ESP_OK || len != sizeof(record) ||
        !godox_power_matches(&record, mesh_config.cfg.slot_mac[slot], mesh_config.cfg.slot_addr[slot],
                             mesh_config.cfg.slot_kind[slot])) return false;
    *on = record.state == 2;
    return true;
}

esp_err_t mesh_remember_godox_power(uint8_t slot, uint16_t addr, bool on) {
    if (slot >= AMARAN_SLOT_COUNT) return ESP_ERR_INVALID_ARG;
    mesh_lock_state();
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (mesh_godox_slot(addr) == slot) {
        bool last;
        if (mesh_last_godox_power(slot, &last) && last == on) {
            mesh_unlock_state();
            return ESP_OK;
        }
        godox_power_record_t record = {.addr = addr, .kind = mesh_config.cfg.slot_kind[slot],
                                       .state = on ? 2 : 1};
        memcpy(record.mac, mesh_config.cfg.slot_mac[slot], sizeof(record.mac));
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
    mesh_unlock_state();
    return err;
}

static esp_err_t save_models(nvs_handle_t h) {
    return nvs_set_blob(h, NVS_KEY_MODELS, mesh_config.models, sizeof(mesh_config.models));
}

static esp_err_t save_nanlite_meta(nvs_handle_t h) {
    return nvs_set_blob(h, NVS_KEY_NANLITE, mesh_config.nanlite, sizeof(mesh_config.nanlite));
}

esp_err_t mesh_save_cfg_nvs(void) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    // Write identity metadata first. A partial write must not publish a new
    // Nanlite address in cfg_v6 without its matching transport record.
    err = save_nanlite_meta(h);
    if (err == ESP_OK) err = save_models(h);
    if (err == ESP_OK) err = nvs_set_blob(h, NVS_KEY_CFG, &mesh_config.cfg, sizeof(mesh_config.cfg));
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

nanlite_transport_t amaran_mesh_nanlite_transport(uint8_t slot) {
    if (slot >= AMARAN_SLOT_COUNT || !mesh_config.cfg.slot_paired[slot]) return NANLITE_TRANSPORT_NONE;
    if (godox_saved(mesh_config.cfg.slot_kind[slot])) return NANLITE_TRANSPORT_NONE;
    return nanlite_bound_transport(&mesh_config.nanlite[slot], mesh_config.cfg.slot_mac[slot], mesh_config.cfg.slot_addr[slot]);
}

bool amaran_mesh_nanlite_manual(uint8_t slot) {
    return mesh_is_nanlite_slot(slot) && mesh_config.nanlite[slot].manual;
}

uint8_t amaran_mesh_nanlite_model(uint8_t slot) {
    if (amaran_mesh_nanlite_transport(slot) == NANLITE_TRANSPORT_NONE) return NANLITE_MODEL_UNKNOWN;
    return nanlite_model_by_id(mesh_config.nanlite[slot].model_id)->id;
}

uint8_t amaran_mesh_nanlite_addr_type(uint8_t slot) {
    if (slot >= AMARAN_SLOT_COUNT) return 0;
    return mesh_config.nanlite[slot].addr_type;
}

esp_err_t amaran_mesh_set_nanlite_model(uint8_t slot, uint8_t model_id) {
    if (slot >= AMARAN_SLOT_COUNT || !mesh_config.cfg.slot_paired[slot] ||
        amaran_mesh_nanlite_transport(slot) == NANLITE_TRANSPORT_NONE ||
        model_id >= NANLITE_MODEL_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    nanlite_slot_meta_t old = mesh_config.nanlite[slot];
    mesh_config.nanlite[slot].model_id = model_id;
    mesh_config.nanlite[slot].manual = model_id != 0;
    err = save_nanlite_meta(h);
    if (err == ESP_OK) err = nvs_commit(h);
    if (err != ESP_OK) mesh_config.nanlite[slot] = old;
    nvs_close(h);
    return err;
}

// Keep the controller's own Nanlite AppKey separate from Sidus/Godox and
// from the fixed example material used in public protocol captures.
void mesh_load_nanlite_key(void) {
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return;
    size_t len = sizeof(mesh_config.nl_app_key);
    esp_err_t err = nvs_get_blob(h, NVS_KEY_NL_APP, mesh_config.nl_app_key, &len);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        len = sizeof(mesh_config.nl_app_key);
        esp_fill_random(mesh_config.nl_app_key, sizeof(mesh_config.nl_app_key));
        err = nvs_set_blob(h, NVS_KEY_NL_APP, mesh_config.nl_app_key, sizeof(mesh_config.nl_app_key));
        if (err == ESP_OK) err = nvs_commit(h);
    }
    nvs_close(h);
    mesh_config.nl_key_valid = err == ESP_OK && len == sizeof(mesh_config.nl_app_key);
    if (!mesh_config.nl_key_valid) ESP_LOGW(TAG, "Nanlite Mesh key unavailable");
}

amaran_model_t amaran_mesh_model_override(uint8_t slot) {
    if (slot >= AMARAN_SLOT_COUNT || !mesh_config.cfg.slot_paired[slot] || mesh_is_nanlite_slot(slot)) return AMARAN_UNKNOWN;
    const model_override_t *m = &mesh_config.models[slot];
    if (m->addr != mesh_config.cfg.slot_addr[slot] || memcmp(m->mac, mesh_config.cfg.slot_mac[slot], 6) ||
        m->model >= AMARAN_MODEL_COUNT) return AMARAN_UNKNOWN;
    return m->model;
}

amaran_model_t amaran_mesh_model(uint8_t slot) {
    if (slot >= AMARAN_SLOT_COUNT || !mesh_config.cfg.slot_paired[slot] || mesh_is_nanlite_slot(slot)) return AMARAN_UNKNOWN;
    amaran_model_t model = amaran_mesh_model_override(slot);
    return model ? model : amaran_identify(mesh_config.cfg.slot_name[slot]);
}

bool amaran_mesh_get_slot_version(uint8_t slot, amaran_version_t *out) {
    if (!out || slot >= AMARAN_SLOT_COUNT) return false;
    mesh_lock_state();
    bool ok = mesh_config.cfg.slot_paired[slot] && !godox_saved(mesh_config.cfg.slot_kind[slot]) && mesh_config.slot_ver[slot].valid;
    if (ok) *out = mesh_config.slot_ver[slot];
    mesh_unlock_state();
    return ok;
}

esp_err_t amaran_mesh_set_model(uint8_t slot, amaran_model_t model) {
    if (slot >= AMARAN_SLOT_COUNT || !mesh_config.cfg.slot_paired[slot] ||
        mesh_is_nanlite_slot(slot) || godox_saved(mesh_config.cfg.slot_kind[slot]) || (unsigned)model >= AMARAN_MODEL_COUNT) return ESP_ERR_INVALID_ARG;
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    model_override_t old = mesh_config.models[slot];
    mesh_config.models[slot] = (model_override_t){.addr = mesh_config.cfg.slot_addr[slot], .model = model};
    memcpy(mesh_config.models[slot].mac, mesh_config.cfg.slot_mac[slot], 6);
    err = save_models(h);
    if (err == ESP_OK) err = nvs_commit(h);
    if (err != ESP_OK) mesh_config.models[slot] = old;
    nvs_close(h);
    return err;
}

amaran_light_kind_t mesh_kind_from_name(const char *name) {
    return amaran_profile(amaran_identify(name))->kind;
}

static void migrate_fixture_identity(void) {
    static const char *const prefixes[] = {"艾蒙拉 RGB灯 (", "艾蒙拉 双色灯 ("};
    for (int i = 0; i < AMARAN_SLOT_COUNT; i++) {
        if (!mesh_config.cfg.slot_paired[i]) continue;
        char *name = mesh_config.cfg.slot_name[i];
        name[sizeof(mesh_config.cfg.slot_name[i]) - 1] = '\0';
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
        mesh_config.cfg.slot_kind[i] = mesh_kind_from_name(name);
    }
}

static void init_default_standalone_cfg(void) {
    memset(mesh_config.models, 0, sizeof(mesh_config.models));
    memset(mesh_config.nanlite, 0, sizeof(mesh_config.nanlite));
    memset(mesh_runtime.nl_full_state, 0, sizeof(mesh_runtime.nl_full_state));
    memset(&mesh_config.cfg, 0, sizeof(mesh_config.cfg));
    esp_fill_random(mesh_config.cfg.net_key, 16);
    esp_fill_random(mesh_config.cfg.app_key, 16);
    mesh_config.cfg.configured = true;
    mesh_config.cfg.local_prov = true;
    mesh_config.cfg.iv_index = 0;
    mesh_config.cfg.seq_base = SEQ_STORE_STEP;
    mesh_config.cfg.node_addr = DEFAULT_NODE_ADDR;
    mesh_save_cfg_nvs();
    ESP_LOGI(TAG, "Generated standalone Provisioner keys in NVS (node=0x%04X, empty node list)", mesh_config.cfg.node_addr);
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
    memset(&mesh_config.cfg, 0, sizeof(mesh_config.cfg));
    mesh_config.cfg.configured = true;
    mesh_config.cfg.local_prov = v5->local_prov;
    memcpy(mesh_config.cfg.net_key, v5->net_key, 16);
    memcpy(mesh_config.cfg.app_key, v5->app_key, 16);
    mesh_config.cfg.iv_index  = v5->iv_index;
    mesh_config.cfg.seq_base  = v5->seq_base;
    mesh_config.cfg.node_addr = v5->node_addr;
    for (int i = 0; i < 5; i++) {
        mesh_config.cfg.slot_paired[i] = v5->slot_paired[i];
        mesh_config.cfg.slot_addr[i]   = v5->slot_addr[i];
        mesh_config.cfg.slot_kind[i]   = v5->slot_kind[i];
        memcpy(mesh_config.cfg.slot_mac[i], v5->slot_mac[i], 6);
        memcpy(mesh_config.cfg.slot_name[i], v5->slot_name[i], sizeof(mesh_config.cfg.slot_name[i]));
    }
}

void mesh_load_cfg_nvs(void) {
    memset(&mesh_config.cfg, 0, sizeof(mesh_config.cfg));
    memset(mesh_config.models, 0, sizeof(mesh_config.models));
    memset(mesh_config.nanlite, 0, sizeof(mesh_config.nanlite));
    nvs_handle_t h;
    bool loaded = false;
    bool migrated_identity = false;
    bool migrated_slots = false;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) == ESP_OK) {
        size_t saved = sizeof(mesh_config.ml100bi);
        if (nvs_get_blob(h, NVS_KEY_ML100BI, mesh_config.ml100bi, &saved) != ESP_OK || saved != sizeof(mesh_config.ml100bi))
            memset(mesh_config.ml100bi, 0, sizeof(mesh_config.ml100bi));
        size_t len = sizeof(mesh_config.cfg);
        if (nvs_get_blob(h, NVS_KEY_CFG, &mesh_config.cfg, &len) == ESP_OK && len == sizeof(mesh_config.cfg) && mesh_config.cfg.configured) {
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
                memset(&mesh_config.cfg, 0, sizeof(mesh_config.cfg));
                mesh_config.cfg.configured = true;
                mesh_config.cfg.local_prov = v3.local_prov;
                memcpy(mesh_config.cfg.net_key, v3.net_key, 16);
                memcpy(mesh_config.cfg.app_key, v3.app_key, 16);
                mesh_config.cfg.iv_index  = v3.iv_index;
                mesh_config.cfg.seq_base  = v3.seq_base;
                mesh_config.cfg.node_addr = v3.node_addr;
                int dst = 0;
                for (int i = 0; i < 3; i++) {
                    if (v3.slot_paired[i] && v3.slot_addr[i] >= 0x0002) {
                        mesh_config.cfg.slot_paired[dst] = true;
                        mesh_config.cfg.slot_addr[dst] = v3.slot_addr[i];
                        memcpy(mesh_config.cfg.slot_name[dst], v3.slot_name[i], sizeof(mesh_config.cfg.slot_name[dst]));
                        dst++;
                    }
                }
                loaded = migrated_identity = migrated_slots = true;
            }
        }
        if (loaded) {
            size_t size = sizeof(mesh_config.models);
            if (nvs_get_blob(h, NVS_KEY_MODELS, mesh_config.models, &size) != ESP_OK || size != sizeof(mesh_config.models)) {
                memset(mesh_config.models, 0, sizeof(mesh_config.models));
                size_t size1 = 5 * sizeof(model_override_t);
                if (nvs_get_blob(h, NVS_KEY_MODELS_V1, mesh_config.models, &size1) == ESP_OK &&
                    size1 == 5 * sizeof(model_override_t)) {
                    ESP_LOGI(TAG, "Migrated 5-slot model overrides from models_v1 to models_v2");
                } else {
                    memset(mesh_config.models, 0, sizeof(mesh_config.models));
                }
            }
            size_t nl_sz = sizeof(mesh_config.nanlite);
            if (nvs_get_blob(h, NVS_KEY_NANLITE, mesh_config.nanlite, &nl_sz) != ESP_OK || nl_sz != sizeof(mesh_config.nanlite)) {
                memset(mesh_config.nanlite, 0, sizeof(mesh_config.nanlite));
            }
            for (int i = 0; i < AMARAN_SLOT_COUNT; ++i) {
                if (amaran_mesh_nanlite_transport(i) == NANLITE_TRANSPORT_NONE) {
                    mesh_config.nanlite[i] = (nanlite_slot_meta_t){0};
                    if (mesh_config.cfg.slot_addr[i] == 0) mesh_config.cfg.slot_paired[i] = false;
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
    if (mesh_config.cfg.node_addr == 0 || mesh_config.cfg.node_addr >= 0x8000) {
        mesh_config.cfg.node_addr = DEFAULT_NODE_ADDR;
    }
    // Advance seq_base on every boot so lights never reject packets due to replay protection
    mesh_config.cfg.seq_base += SEQ_STORE_STEP;
    mesh_save_cfg_nvs();
}

void mesh_maybe_bump_seq_nvs(void) {
    if (bt_mesh.seq >= mesh_config.cfg.seq_base) {
        mesh_config.cfg.seq_base = ((bt_mesh.seq / SEQ_STORE_STEP) + 1) * SEQ_STORE_STEP;
        mesh_save_cfg_nvs();
    }
}

esp_err_t amaran_mesh_set_keys(const uint8_t net_key[16], const uint8_t app_key[16],
                               uint32_t iv_index, uint16_t node_addr) {
    if (!net_key || !app_key) return ESP_ERR_INVALID_ARG;

    memcpy(mesh_config.cfg.net_key, net_key, 16);
    memcpy(mesh_config.cfg.app_key, app_key, 16);
    mesh_config.cfg.iv_index   = iv_index;
    mesh_config.cfg.node_addr  = (node_addr >= 0x0001 && node_addr < 0x8000) ? node_addr : DEFAULT_NODE_ADDR;
    mesh_config.cfg.configured = true;
    mesh_config.cfg.local_prov = false;
    mesh_config.cfg.seq_base  += SEQ_STORE_STEP;

    esp_err_t err = mesh_save_cfg_nvs();
    if (err != ESP_OK) return err;

    if (mesh_runtime.bt_ready) {
        esp_ble_mesh_provisioner_set_primary_elem_addr(mesh_config.cfg.node_addr);
        mesh_sync_provisioner_keys_now();
    }
    return ESP_OK;
}

esp_err_t amaran_mesh_set_slot(uint8_t slot, uint16_t unicast_addr, const char *opt_name) {
    if (slot >= AMARAN_SLOT_COUNT) return ESP_ERR_INVALID_ARG;
    if (amaran_pair_is_active(mesh_pair.state)) return ESP_ERR_INVALID_STATE;
    if (mesh_godox_node(unicast_addr) || mesh_nanlite_mesh_slot(unicast_addr) >= 0 || mesh_is_nanlite_slot(slot)) return ESP_ERR_NOT_SUPPORTED;
    if (mesh_config.cfg.slot_addr[slot] != unicast_addr || !mesh_config.cfg.slot_paired[slot]) {
        mesh_config.models[slot] = (model_override_t){0};
        memset(&mesh_config.nanlite[slot], 0, sizeof(mesh_config.nanlite[slot]));
        mesh_config.cfg.slot_kind[slot] = AMARAN_KIND_UNKNOWN;
        mesh_config.cfg.slot_name[slot][0] = '\0';
        memset(mesh_config.cfg.slot_mac[slot], 0, sizeof(mesh_config.cfg.slot_mac[slot]));
    }
    mesh_config.cfg.slot_paired[slot] = (unicast_addr >= 0x0002 && unicast_addr < 0x8000);
    mesh_config.cfg.slot_addr[slot] = mesh_config.cfg.slot_paired[slot] ? unicast_addr : 0;
    if (opt_name && opt_name[0]) {
        snprintf(mesh_config.cfg.slot_name[slot], sizeof(mesh_config.cfg.slot_name[slot]), "%s", opt_name);
        amaran_light_kind_t kind = mesh_kind_from_name(opt_name);
        if (kind != AMARAN_KIND_UNKNOWN) mesh_config.cfg.slot_kind[slot] = kind;
    }
    if (mesh_runtime.provisioned && mesh_config.cfg.slot_paired[slot]) {
        mesh_ensure_slot_registered_in_pvnr(unicast_addr);
    }
    return mesh_save_cfg_nvs();
}

esp_err_t mesh_save_nanlite_slot(uint8_t slot, nanlite_transport_t transport,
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
    mesh_lock_state();
    if (mesh_config.cfg.slot_paired[slot] || mesh_restore_running || amaran_pair_is_active(mesh_pair.state) ||
        (transport == NANLITE_TRANSPORT_MESH && unicast_addr == mesh_config.cfg.node_addr)) {
        mesh_unlock_state();
        return ESP_ERR_INVALID_STATE;
    }
    int uart_slots = 0;
    for (int i = 0; i < AMARAN_SLOT_COUNT; ++i) {
        if (!mesh_config.cfg.slot_paired[i]) continue;
        if (nanlite_endpoint_conflicts(transport, mac, unicast_addr, mesh_config.cfg.slot_mac[i], mesh_config.cfg.slot_addr[i])) {
            mesh_unlock_state();
            return ESP_ERR_INVALID_STATE;
        }
        if (amaran_mesh_nanlite_transport(i) == NANLITE_TRANSPORT_UART) ++uart_slots;
    }
    if (transport == NANLITE_TRANSPORT_UART && uart_slots >= NANLITE_GATT_MAX_LINKS) {
        mesh_unlock_state();
        return ESP_ERR_NO_MEM;
    }
    const nanlite_model_t *m = nanlite_model_by_id(model_id);
    model_override_t old_model = mesh_config.models[slot];
    uint8_t old_kind = mesh_config.cfg.slot_kind[slot], old_mac[6];
    char old_name[sizeof(mesh_config.cfg.slot_name[slot])];
    memcpy(old_mac, mesh_config.cfg.slot_mac[slot], 6);
    memcpy(old_name, mesh_config.cfg.slot_name[slot], sizeof(old_name));
    mesh_config.models[slot] = (model_override_t){0};
    mesh_config.slot_ver[slot] = (amaran_version_t){0};
    mesh_runtime.nl_full_state[slot] = false;
    mesh_config.cfg.slot_addr[slot] = (transport == NANLITE_TRANSPORT_MESH) ? unicast_addr : 0;
    mesh_config.cfg.slot_kind[slot] = m->profile.kind;
    memcpy(mesh_config.cfg.slot_mac[slot], mac, 6);

    memset(&mesh_config.nanlite[slot], 0, sizeof(mesh_config.nanlite[slot]));
    mesh_config.nanlite[slot].transport = (uint8_t)transport;
    mesh_config.nanlite[slot].model_id = model_id;
    mesh_config.nanlite[slot].manual = manual;
    mesh_config.nanlite[slot].addr_type = addr_type;
    mesh_config.nanlite[slot].mesh_addr = mesh_config.cfg.slot_addr[slot];
    memcpy(mesh_config.nanlite[slot].mac, mesh_config.cfg.slot_mac[slot], 6);

    if (opt_name && opt_name[0]) {
        snprintf(mesh_config.cfg.slot_name[slot], sizeof(mesh_config.cfg.slot_name[slot]), "%s", opt_name);
    } else if (m->id != NANLITE_MODEL_UNKNOWN) {
        snprintf(mesh_config.cfg.slot_name[slot], sizeof(mesh_config.cfg.slot_name[slot]), "Nanlite %s", m->profile.name);
    } else {
        snprintf(mesh_config.cfg.slot_name[slot], sizeof(mesh_config.cfg.slot_name[slot]), "南光蓝牙灯");
    }

    mesh_config.cfg.slot_paired[slot] = true;
    esp_err_t err = mesh_save_cfg_nvs();
    if (err != ESP_OK) {
        mesh_config.cfg.slot_paired[slot] = false;
        mesh_config.cfg.slot_addr[slot] = 0;
        mesh_config.cfg.slot_kind[slot] = old_kind;
        memcpy(mesh_config.cfg.slot_mac[slot], old_mac, 6);
        memcpy(mesh_config.cfg.slot_name[slot], old_name, sizeof(old_name));
        mesh_config.models[slot] = old_model;
        mesh_config.nanlite[slot] = (nanlite_slot_meta_t){0};
    }
    mesh_unlock_state();
    if (err != ESP_OK) return err;
    mesh_forget_godox_power(slot);
    if (mesh_runtime.provisioned && transport == NANLITE_TRANSPORT_MESH)
        mesh_ensure_slot_registered_in_pvnr(unicast_addr);
    if (transport == NANLITE_TRANSPORT_UART) nanlite_gatt_sync_slots();
    return ESP_OK;
}

esp_err_t amaran_mesh_set_nanlite_slot(uint8_t slot, nanlite_transport_t transport,
                                       uint8_t model_id, uint16_t unicast_addr,
                                       const uint8_t mac[6], uint8_t addr_type, const char *name) {
    return mesh_save_nanlite_slot(slot, transport, model_id, unicast_addr, mac, addr_type, name, model_id != 0);
}

bool amaran_mesh_confirm_color(uint8_t slot, uint16_t addr) {
    if (slot >= AMARAN_SLOT_COUNT) return false;
    mesh_lock_state();
    bool changed = !mesh_is_nanlite_slot(slot) && !godox_saved(mesh_config.cfg.slot_kind[slot]) &&
                   mesh_config.cfg.slot_paired[slot] && mesh_config.cfg.slot_addr[slot] == addr &&
                   mesh_config.cfg.slot_kind[slot] != AMARAN_KIND_RGB_CCT;
    if (changed) mesh_config.cfg.slot_kind[slot] = AMARAN_KIND_RGB_CCT;
    mesh_unlock_state();
    if (changed) {
        esp_err_t err = mesh_save_cfg_nvs();
        ESP_LOGI(TAG, "Fixture 0x%04X confirmed RGB by HSI status (save=%s)", addr, esp_err_to_name(err));
    }
    return changed;
}

static void remember_retired_model(uint8_t slot) {
    if (slot >= AMARAN_SLOT_COUNT || godox_saved(mesh_config.cfg.slot_kind[slot])) return;
    amaran_model_t model = amaran_mesh_model(slot);
    if (model != AMARAN_UNKNOWN && memcmp(mesh_config.cfg.slot_mac[slot], (uint8_t[6]){0}, 6)) {
        mesh_config.models[slot].addr = 0;
        mesh_config.models[slot].model = (uint8_t)model;
        memcpy(mesh_config.models[slot].mac, mesh_config.cfg.slot_mac[slot], 6);
    } else {
        mesh_config.models[slot].addr = 0;
    }
}

esp_err_t amaran_mesh_unpair_slot(uint8_t slot) {
    if (slot >= AMARAN_SLOT_COUNT) return ESP_ERR_INVALID_ARG;
    // Keep slot_mac, slot_kind, and MAC-bound model as identity hints only, not a live pairing.
    uint16_t old_addr = mesh_config.cfg.slot_addr[slot];
    bool was_nl_uart = (amaran_mesh_nanlite_transport(slot) == NANLITE_TRANSPORT_UART);
    remember_retired_model(slot);
    mesh_config.slot_ver[slot] = (amaran_version_t){0};
    memset(&mesh_config.nanlite[slot], 0, sizeof(mesh_config.nanlite[slot]));
    mesh_runtime.nl_full_state[slot] = false;
    mesh_config.cfg.slot_paired[slot] = false;
    mesh_forget_godox_power(slot);
    mesh_config.cfg.slot_addr[slot] = 0;
    mesh_config.cfg.slot_name[slot][0] = '\0';
    if (mesh_runtime.bt_ready && old_addr >= 0x0002) {
        esp_ble_mesh_provisioner_delete_node_with_addr(old_addr);
    }
    esp_err_t err = mesh_save_cfg_nvs();
    if (was_nl_uart) nanlite_gatt_sync_slots();
    return err;
}

esp_err_t amaran_mesh_unpair_all(void) {
    for (int i = 0; i < AMARAN_SLOT_COUNT; i++) {
        uint16_t old_addr = mesh_config.cfg.slot_addr[i];
        remember_retired_model(i);
        mesh_config.slot_ver[i] = (amaran_version_t){0};
        memset(&mesh_config.nanlite[i], 0, sizeof(mesh_config.nanlite[i]));
        mesh_runtime.nl_full_state[i] = false;
        mesh_config.cfg.slot_paired[i] = false;
        mesh_forget_godox_power(i);
        mesh_config.cfg.slot_addr[i] = 0;
        mesh_config.cfg.slot_name[i][0] = '\0';
        if (mesh_runtime.bt_ready && old_addr >= 0x0002) {
            esp_ble_mesh_provisioner_delete_node_with_addr(old_addr);
        }
    }
    esp_err_t err = mesh_save_cfg_nvs();
    nanlite_gatt_sync_slots();
    return err;
}

esp_err_t amaran_mesh_clear_keys(void) {
    init_default_standalone_cfg();
    nanlite_gatt_sync_slots();
    if (mesh_runtime.bt_ready) {
        esp_ble_mesh_provisioner_set_primary_elem_addr(mesh_config.cfg.node_addr);
        mesh_sync_provisioner_keys_now();
    }
    return ESP_OK;
}
