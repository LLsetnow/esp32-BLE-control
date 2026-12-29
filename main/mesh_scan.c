#include "mesh_internal.h"
// ESP-IDF v6.1.1 internal headers for zero-IDF-patch status snooping & Provisioner node registration
#include "mesh/adapter.h"
#include "net.h"
#include "crypto.h"
#include "access.h"
#include "pvnr_mgmt.h"

static const char *TAG = "AMARAN_MESH";

mesh_discovery_t mesh_discovery;

static int s_name_cache_next = 0;
/* ---- BLE Name Cache & Unprovisioned Scanner ----------------------------- */
// Many lights only include their local name in the scan response. Request
// active scanning during discovery only, keeping the normal mesh path passive.
extern int __real_bt_le_scan_start(const struct bt_mesh_scan_param *param, bt_mesh_scan_cb_t cb);
int __wrap_bt_le_scan_start(const struct bt_mesh_scan_param *param, bt_mesh_scan_cb_t cb) {
    if (!param || !mesh_discovery.request_names) return __real_bt_le_scan_start(param, cb);
    struct bt_mesh_scan_param active = *param;
    active.type = BLE_MESH_SCAN_ACTIVE;
    // Let repeat responses refresh the 20 s TTL and repopulate a cleared
    // list on Rescan. Restore IDF duplicate filtering on passive scans.
    active.filter_dup = BLE_MESH_SCAN_FILTER_DUP_DISABLE;
    return __real_bt_le_scan_start(&active, cb);
}

static void set_name_scan_mode(bool active) {
    if (mesh_discovery.request_names == active) return;
    mesh_discovery.request_names = active;
    // Reapply the IDF defaults so the new type takes effect on an active scanner.
    esp_ble_mesh_scan_param_t params = {.scan_interval = 0x20, .uncoded_scan_window = 0x20};
    esp_err_t err = esp_ble_mesh_scan_params_update(&params);
    if (err != ESP_OK) {
        mesh_discovery.request_names = !active;
        ESP_LOGW(TAG, "Scan parameter update: %s", esp_err_to_name(err));
    }
}

esp_err_t mesh_start_name_scan(esp_ble_mesh_ble_scan_param_t *params) {
    esp_err_t err = esp_ble_mesh_start_ble_scanning(params);
    if (err == ESP_OK) set_name_scan_mode(true);
    return err;
}

void mesh_stop_name_scan(void) {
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
        if (mesh_discovery.name_cache[i].used && !memcmp(mesh_discovery.name_cache[i].addr, addr, 6)) {
            entry = &mesh_discovery.name_cache[i];
            break;
        }
    }
    if (!entry) {
        entry = &mesh_discovery.name_cache[s_name_cache_next];
        s_name_cache_next = (s_name_cache_next + 1) % NAME_CACHE_MAX;
        *entry = (ble_name_entry_t){.used = true};
        memcpy(entry->addr, addr, 6);
    }
    entry->seen = mesh_now_ms();
    entry->rssi = rssi;
    return entry;
}

static void sync_scan_list_locked(const uint8_t addr[6], const ble_name_entry_t *entry) {
    for (int j = 0; j < AMARAN_SCAN_MAX_DEVS; ++j) {
        if (mesh_discovery.scan_list[j].used && !memcmp(mesh_discovery.scan_list[j].addr, addr, 6))
            apply_scan_info(&mesh_discovery.scan_list[j], entry);
    }
}

// Names, manufacturer data, provisioning UUIDs and proxy services can arrive in separate reports.
static void cache_ble_info(const uint8_t addr[6], const char *name, bool complete, int8_t rssi,
                           uint16_t radio, uint16_t node, bool proxy, int8_t net_match,
                           amaran_model_t uuid_model, bool sidus_hint) {
    if (name && !name[0]) return;
    bool wake_probe = false;
    mesh_lock_state();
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
        if (complete) mesh_discovery.names_pending = true;
        snprintf(entry->name, sizeof(entry->name), "%s", name);
    }
    if (mesh_discovery.scanning && entry->sidus_report && entry->same_network &&
        entry->reported_addr >= 2 && !entry->live_ver.valid && !entry->ver_probed) {
        wake_probe = true;
    }
    sync_scan_list_locked(addr, entry);
    mesh_unlock_state();
    if (wake_probe && mesh_runtime.poll_task) xTaskNotifyGive(mesh_runtime.poll_task);
}

// Commit discoveries from the UI task, outside the BLE callback.
bool amaran_mesh_update_names(void) {
    mesh_lock_state();
    bool changed = false;
    bool save_nvs = false;
    if (mesh_discovery.names_pending) {
        mesh_discovery.names_pending = false;
        for (int i = 0; i < AMARAN_SLOT_COUNT; ++i) {
            if (!mesh_config.cfg.slot_paired[i] || mesh_config.cfg.slot_name[i][0]) continue;
            for (int j = 0; j < NAME_CACHE_MAX; ++j) {
                if (!mesh_discovery.name_cache[j].used || !mesh_discovery.name_cache[j].complete ||
                    memcmp(mesh_discovery.name_cache[j].addr, mesh_config.cfg.slot_mac[i], 6)) continue;
                const char *name = mesh_discovery.name_cache[j].name;
                fixture_brand_t brand = fixture_identify(name, false, AMARAN_UNKNOWN).brand;
                if (brand == BRAND_GODOX || brand == BRAND_NANLITE || brand == BRAND_CONFLICT) break;
                amaran_light_kind_t kind = mesh_kind_from_name(name);
                if (kind == AMARAN_KIND_UNKNOWN) break;
                snprintf(mesh_config.cfg.slot_name[i], sizeof(mesh_config.cfg.slot_name[i]), "%s", name);
                mesh_config.cfg.slot_kind[i] = kind;
                changed = save_nvs = true;
                break;
            }
        }
    }
    if (mesh_runtime.caps_pending) {
        mesh_runtime.caps_pending = false;
        changed = true;
        for (int i = 0; i < AMARAN_SLOT_COUNT; ++i) {
            if (!mesh_config.cfg.slot_paired[i] || godox_saved(mesh_config.cfg.slot_kind[i]) || mesh_is_nanlite_slot((uint8_t)i) || !mesh_config.slot_ver[i].valid)
                continue;
            if (mesh_config.cfg.slot_kind[i] != mesh_config.slot_ver[i].kind && !amaran_mesh_model(i)) {
                mesh_config.cfg.slot_kind[i] = mesh_config.slot_ver[i].kind;
                save_nvs = true;
            }
        }
    }
    mesh_unlock_state();
    if (save_nvs && mesh_save_cfg_nvs() != ESP_OK) ESP_LOGW(TAG, "Could not persist BLE fixture info");
    return changed;
}

static void lookup_ble_info_locked(amaran_scan_dev_t *dev) {
    for (int i = 0; i < NAME_CACHE_MAX; i++) {
        if (mesh_discovery.name_cache[i].used && !memcmp(mesh_discovery.name_cache[i].addr, dev->addr, 6) &&
            mesh_now_ms() - mesh_discovery.name_cache[i].seen <= 20000) {
            apply_scan_info(dev, &mesh_discovery.name_cache[i]);
            return;
        }
    }
}

static bool local_net_id_matches(const uint8_t net_id[8]) {
    if (!mesh_runtime.provisioned || !net_id) return false;
    struct bt_mesh_subnet *sub = bt_mesh.p_sub[0];
    if (!sub || sub->net_idx == BLE_MESH_KEY_UNUSED) return false;
    return memcmp(sub->keys[0].net_id, net_id, 8) == 0;
}

static void cache_nanlite_ad(const uint8_t addr[6], uint8_t addr_type, int8_t rssi,
                             bool uart_svc, bool feasy_svc) {
    mesh_lock_state();
    ble_name_entry_t *entry = find_or_alloc_cache_locked(addr, rssi);
    entry->addr_type = addr_type;
    if (uart_svc) entry->nanlite_uart_svc = true;
    if (feasy_svc) entry->feasy_svc = true;
    sync_scan_list_locked(addr, entry);
    mesh_unlock_state();
}

void mesh_ble_scan_cb(esp_ble_mesh_ble_cb_event_t event,
                        esp_ble_mesh_ble_cb_param_t *param) {
    if (event != ESP_BLE_MESH_SCAN_BLE_ADVERTISING_PKT_EVT || (!mesh_discovery.scanning && !mesh_discovery.name_probe)) return;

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
                int8_t match = mesh_runtime.provisioned ? (local_net_id_matches(net_id) ? 1 : -1) : 0;
                cache_ble_info(rpt->addr, NULL, false, rpt->rssi, 0, 0, true, match, AMARAN_UNKNOWN, false);
            } else if (godox_proxy_service(ad_type, data, dlen)) {
                cache_ble_info(rpt->addr, NULL, false, rpt->rssi, 0, 0, true, 0, AMARAN_UNKNOWN, false);
            }
        }
        pos += 1 + field_len;
    }
}

void mesh_record_unprov_device(const uint8_t uuid[16], const uint8_t addr[6],
                                 uint8_t addr_type, uint16_t oob_info,
                                 esp_ble_mesh_prov_bearer_t bearer, int8_t rssi) {
    if (!mesh_discovery.scanning) return;

    amaran_model_t uuid_model = amaran_identify_uuid(uuid, addr);
    bool uuid_sidus = amaran_uuid_is_sidus(uuid, addr);

    mesh_lock_state();
    int match = -1;
    int empty = -1;
    int oldest = 0;
    uint32_t oldest_ts = UINT32_MAX;

    for (int i = 0; i < AMARAN_SCAN_MAX_DEVS; i++) {
        if (mesh_discovery.scan_list[i].used) {
            if (!memcmp(mesh_discovery.scan_list[i].addr, addr, 6)) {
                match = i;
                break;
            }
            if (mesh_discovery.scan_list[i].last_seen_ms < oldest_ts) {
                oldest_ts = mesh_discovery.scan_list[i].last_seen_ms;
                oldest = i;
            }
        } else if (empty < 0) {
            empty = i;
        }
    }

    int idx = (match >= 0) ? match : (empty >= 0 ? empty : oldest);
    bool is_new = match < 0 || memcmp(mesh_discovery.scan_list[idx].uuid, uuid, 16);
    amaran_scan_dev_t *d = &mesh_discovery.scan_list[idx];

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
    d->last_seen_ms = mesh_now_ms();
    mesh_unlock_state();
}

/* ---- Scan & One-Tap Pair API -------------------------------------------- */
esp_err_t amaran_mesh_scan_start(void) {
    if (!mesh_runtime.bt_ready) return ESP_ERR_INVALID_STATE;

    mesh_lock_state();
    if (mesh_pair.state == AMARAN_PAIR_RESTORING) {
        mesh_unlock_state();
        return ESP_ERR_INVALID_STATE;
    }
    memset(mesh_discovery.scan_list, 0, sizeof(mesh_discovery.scan_list));
    memset(mesh_discovery.name_cache, 0, sizeof(mesh_discovery.name_cache));
    bool already_scanning = mesh_discovery.request_names && (mesh_discovery.name_probe || mesh_discovery.scanning);
    mesh_discovery.name_probe = false;
    mesh_discovery.scanning = true;
    if (mesh_pair.state == AMARAN_PAIR_DONE || mesh_pair.state == AMARAN_PAIR_FAILED) {
        mesh_pair.state = AMARAN_PAIR_IDLE;
        mesh_pair.status_msg[0] = '\0';
    }
    mesh_unlock_state();

    // Also start normal BLE scan callback so we pick up human-readable BLE Local Names
    nanlite_gatt_set_paused(true);
    esp_ble_mesh_ble_scan_param_t sp = { .duration = 0 }; // 0 = continuous until stop
    esp_err_t err = already_scanning ? ESP_OK : mesh_start_name_scan(&sp);
    ESP_LOGI(TAG, "BLE Mesh unprovisioned scan STARTED (ble_name_scan=%s)", esp_err_to_name(err));
    return ESP_OK;
}

esp_err_t amaran_mesh_scan_stop(void) {
    mesh_lock_state();
    mesh_discovery.scanning = false;
    if (mesh_pair.state == AMARAN_PAIR_RESTORING) mesh_pair.state = AMARAN_PAIR_IDLE;
    mesh_unlock_state();
    if (mesh_runtime.bt_ready) {
        mesh_stop_name_scan();
    }
    nanlite_gatt_set_paused(false);
    ESP_LOGI(TAG, "BLE Mesh unprovisioned scan STOPPED");
    return ESP_OK;
}

bool amaran_mesh_is_scanning(void) {
    return mesh_discovery.scanning;
}

static int ml100bi_index(const uint8_t addr[6]) {
    for (int i = 0; i < AMARAN_SCAN_MAX_DEVS; ++i)
        if (!memcmp(mesh_config.ml100bi[i], addr, 6)) return i;
    return -1;
}

amaran_model_t mesh_retired_amaran_model_locked(const uint8_t addr[6]) {
    if (!memcmp(addr, (uint8_t[6]){0}, 6)) return AMARAN_UNKNOWN;
    for (int i = 0; i < AMARAN_SLOT_COUNT; ++i) {
        if (!mesh_config.cfg.slot_paired[i] && !godox_saved(mesh_config.cfg.slot_kind[i]) &&
            !memcmp(mesh_config.models[i].mac, addr, 6) &&
            mesh_config.models[i].model > AMARAN_UNKNOWN && mesh_config.models[i].model < AMARAN_MODEL_COUNT) {
            return (amaran_model_t)mesh_config.models[i].model;
        }
    }
    return AMARAN_UNKNOWN;
}

void mesh_identify_scan_locked(amaran_scan_dev_t *dev) {
    amaran_model_t model = AMARAN_UNKNOWN;
    const godox_model_t *paired_godox = NULL;
    const nanlite_model_t *paired_nanlite = NULL;
    bool paired_is_nl = false;
    bool valid = memcmp(dev->addr, (uint8_t[6]){0}, 6) != 0;
    for (int i = 0; valid && i < AMARAN_SLOT_COUNT; ++i) {
        if (mesh_config.cfg.slot_paired[i] && !memcmp(mesh_config.cfg.slot_mac[i], dev->addr, 6)) {
            if (mesh_is_nanlite_slot((uint8_t)i)) {
                paired_is_nl = true;
                paired_nanlite = nanlite_model_by_id(amaran_mesh_nanlite_model((uint8_t)i));
                dev->paired = true;
            } else {
                model = amaran_mesh_model(i);
                paired_godox = godox_saved(mesh_config.cfg.slot_kind[i]);
                dev->paired = !dev->bearer;
            }
            break;
        }
    }
    if (dev->uuid_model != AMARAN_UNKNOWN) {
        model = dev->uuid_model;
    } else if (model == AMARAN_UNKNOWN && valid && !paired_is_nl) {
        model = mesh_retired_amaran_model_locked(dev->addr);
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
    mesh_lock_state();
    esp_err_t err = ESP_ERR_NOT_FOUND;
    for (int i = 0; i < AMARAN_SCAN_MAX_DEVS && mesh_discovery.scanning; ++i) {
        amaran_scan_dev_t *d = &mesh_discovery.scan_list[i];
        if (!d->used || memcmp(d->addr, addr, 6) || mesh_now_ms() - d->last_seen_ms > 20000) continue;
        mesh_identify_scan_locked(d);
        if (d->identity.can_confirm && !amaran_pair_is_active(mesh_pair.state)) {
            d->manual_radio = radio;
            err = ESP_OK;
        }
        break;
    }
    mesh_unlock_state();
    return err;
}

esp_err_t mesh_choose_nanlite(const uint8_t addr[6], uint8_t model_id) {
    if (!addr || model_id == NANLITE_MODEL_UNKNOWN || model_id >= NANLITE_MODEL_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    mesh_lock_state();
    esp_err_t err = ESP_ERR_NOT_FOUND;
    for (int i = 0; i < AMARAN_SCAN_MAX_DEVS && mesh_discovery.scanning; ++i) {
        amaran_scan_dev_t *d = &mesh_discovery.scan_list[i];
        if (!d->used || memcmp(d->addr, addr, 6) || mesh_now_ms() - d->last_seen_ms > 20000) continue;
        mesh_identify_scan_locked(d);
        if (d->paired || d->identity.brand != BRAND_NANLITE || !d->identity.can_confirm) {
            mesh_unlock_state();
            return ESP_ERR_NOT_SUPPORTED;
        }
        d->manual_nanlite = model_id;
        err = ESP_OK;
        break;
    }
    for (int i = 0; i < NAME_CACHE_MAX && mesh_discovery.scanning; ++i) {
        ble_name_entry_t *e = &mesh_discovery.name_cache[i];
        if (!e->used || memcmp(e->addr, addr, 6) || mesh_now_ms() - e->seen > 20000) continue;
        if (!nanlite_is_brand_name(e->name) || e->radio || e->sidus_report) continue;
        e->manual_nanlite = model_id;
        err = ESP_OK;
        break;
    }
    mesh_unlock_state();
    return err;
}

int amaran_mesh_get_scan_list(amaran_scan_dev_t *out, int max_count) {
    if (!out || max_count <= 0) return 0;
    int count = 0;
    mesh_lock_state();
    uint32_t now = mesh_now_ms();
    for (int i = 0; i < AMARAN_SCAN_MAX_DEVS && count < max_count; i++) {
        if (!mesh_discovery.scan_list[i].used) continue;
        // Expire stale beacons not heard for >20s
        if (now - mesh_discovery.scan_list[i].last_seen_ms > 20000) {
            mesh_discovery.scan_list[i].used = false;
            continue;
        }
        out[count] = mesh_discovery.scan_list[i];
        mesh_identify_scan_locked(&out[count++]);
    }
    // A provisioned proxy has no provisioning bearer. It can only be
    // restored after verifying it belongs to our network and replies live.
    for (int i = 0; i < NAME_CACHE_MAX && count < max_count; ++i) {
        const ble_name_entry_t *e = &mesh_discovery.name_cache[i];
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
        mesh_identify_scan_locked(d);
        if (d->identity.brand == BRAND_NANLITE &&
            d->identity.nanlite_transport == NANLITE_TRANSPORT_UART && !d->paired) {
            d->bearer = FIXTURE_BEARER_BLE_UART;
        }
        if (godox_proxy_fresh(now, e->proxy_seen, e->report_seen))
            d->proxy_addr = e->reported_addr;
        d->can_restore = !d->paired &&
                         mesh_restore_slot_locked(d->addr, d->proxy_addr, now, NULL, NULL, NULL) >= 0;
        if (d->identity.brand != BRAND_UNKNOWN) ++count;
    }
    mesh_unlock_state();
    return count;
}

// Read-only CMD_VERSION probe for provisioned Sidus/Amaran fixtures on our own Mesh network.
void mesh_probe_sidus_versions_task(void) {
    uint16_t targets[AMARAN_SCAN_MAX_DEVS];
    int n_targets = 0;
    mesh_lock_state();
    uint32_t now = mesh_now_ms();
    for (int i = 0; i < NAME_CACHE_MAX && n_targets < AMARAN_SCAN_MAX_DEVS; ++i) {
        ble_name_entry_t *e = &mesh_discovery.name_cache[i];
        if (!e->used || !e->sidus_report || !e->same_network ||
            e->reported_addr < 2 || e->reported_addr >= 0x8000 ||
            e->reported_addr == mesh_config.cfg.node_addr ||
            now - e->seen > 20000 || e->live_ver.valid) continue;
        if (e->ver_probed && now - e->ver_probe_ms < 8000) continue;
        if (mesh_godox_node(e->reported_addr)) continue;
        e->ver_probed = true;
        e->ver_probe_ms = now;
        targets[n_targets++] = e->reported_addr;
    }
    mesh_unlock_state();
    for (int i = 0; i < n_targets; ++i) {
        uint16_t addr = targets[i];
        bool temporary = !bt_mesh_provisioner_get_node_with_addr(addr);
        mesh_ensure_slot_registered_in_pvnr(addr);
        amaran_mesh_send_version_req(addr);
        vTaskDelay(pdMS_TO_TICKS(220));
        bool paired = false;
        mesh_lock_state();
        for (int s = 0; s < AMARAN_SLOT_COUNT; ++s)
            if (mesh_config.cfg.slot_paired[s] && mesh_config.cfg.slot_addr[s] == addr) paired = true;
        mesh_unlock_state();
        if (temporary && !paired) esp_ble_mesh_provisioner_delete_node_with_addr(addr);
    }
}
