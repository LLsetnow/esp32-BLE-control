#include "mesh_internal.h"
// ESP-IDF v6.1.1 internal headers for zero-IDF-patch status snooping & Provisioner node registration
#include "mesh/adapter.h"
#include "net.h"
#include "crypto.h"
#include "access.h"
#include "pvnr_mgmt.h"

// Guard the short interval between cancellation and release of a probe node.
bool mesh_restore_running;

// A real reset broadcasts a provisioning bearer. A proxy still belongs to
// a network. Restore either a retired Godox slot or a Sidus/Amaran fixture
// verified to advertise our local Mesh Network ID + unicast address.
int mesh_restore_slot_locked(const uint8_t mac[6], uint16_t addr, uint32_t now,
                               const godox_model_t **out_godox,
                               amaran_model_t *out_amaran,
                               amaran_version_t *out_ver) {
    if (out_godox) *out_godox = NULL;
    if (out_amaran) *out_amaran = AMARAN_UNKNOWN;
    if (out_ver) *out_ver = (amaran_version_t){0};
    if (!mesh_discovery.scanning || addr < 2 || addr >= 0x8000 || addr == mesh_config.cfg.node_addr) return -1;
    for (int i = 0; i < AMARAN_SCAN_MAX_DEVS; ++i) {
        const amaran_scan_dev_t *d = &mesh_discovery.scan_list[i];
        if (d->used && !memcmp(d->addr, mac, 6) && now - d->last_seen_ms <= 20000) return -1;
    }
    int retired_godox = -1;
    int retired_sidus = -1;
    int free_slot = -1;
    for (int i = 0; i < AMARAN_SLOT_COUNT; ++i) {
        bool same = !memcmp(mesh_config.cfg.slot_mac[i], mac, 6);
        if (mesh_config.cfg.slot_paired[i]) {
            if (same || mesh_config.cfg.slot_addr[i] == addr) return -1;
        } else {
            if (same && godox_saved(mesh_config.cfg.slot_kind[i])) retired_godox = i;
            else if (same && !godox_saved(mesh_config.cfg.slot_kind[i])) retired_sidus = i;
            if (free_slot < 0) free_slot = i;
        }
    }

    // Check fresh cache entry matching MAC + reported unicast address.
    const ble_name_entry_t *match = NULL;
    for (int i = 0; i < NAME_CACHE_MAX; ++i) {
        const ble_name_entry_t *e = &mesh_discovery.name_cache[i];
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
        if (!id.godox || id.godox != godox_saved(mesh_config.cfg.slot_kind[retired_godox])) return -1;
        if (out_godox) *out_godox = id.godox;
        return retired_godox;
    }

    // Case 2: Sidus/Amaran provisioned proxy proven to be on our Mesh network.
    if (match->sidus_report && match->same_network) {
        int slot = retired_sidus >= 0 ? retired_sidus : free_slot;
        if (slot < 0) return -1;
        if (out_amaran) {
            amaran_model_t m = match->uuid_model ? match->uuid_model : amaran_identify(match->name);
            if (m == AMARAN_UNKNOWN) m = mesh_retired_amaran_model_locked(mac);
            *out_amaran = m;
        }
        if (out_ver && match->live_ver.valid) *out_ver = match->live_ver;
        return slot;
    }
    return -1;
}

esp_err_t mesh_restore_fixture(const uint8_t mac[6], uint16_t addr) {
    if (!mac || !amaran_mesh_is_ready() || !mesh_runtime.poll_task) return ESP_ERR_INVALID_STATE;
    mesh_lock_state();
    const godox_model_t *gd = NULL;
    amaran_model_t am_model = AMARAN_UNKNOWN;
    amaran_version_t ver = {0};
    int slot = mesh_restore_slot_locked(mac, addr, mesh_now_ms(), &gd, &am_model, &ver);
    if (slot < 0 || mesh_restore_running || amaran_pair_is_active(mesh_pair.state)) {
        mesh_unlock_state();
        return ESP_ERR_INVALID_STATE;
    }
    memset(&mesh_pair, 0, sizeof(mesh_pair));
    mesh_pair.state = AMARAN_PAIR_RESTORING;
    mesh_pair.target_slot = slot;
    mesh_pair.assigned_addr = addr;
    mesh_pair.godox = gd;
    mesh_pair.amaran_model = am_model;
    mesh_pair.restore_ver = ver;
    mesh_pair.detected_kind = gd ? gd->profile.kind :
                           am_model ? amaran_profile(am_model)->kind :
                           ver.valid ? ver.kind : AMARAN_KIND_UNKNOWN;
    memcpy(mesh_pair.addr, mac, 6);
    if (gd) {
        snprintf(mesh_pair.device_label, sizeof(mesh_pair.device_label), "Godox %s", gd->profile.name);
    } else if (am_model != AMARAN_UNKNOWN) {
        snprintf(mesh_pair.device_label, sizeof(mesh_pair.device_label), "amaran %s", amaran_profile(am_model)->name);
    } else {
        snprintf(mesh_pair.device_label, sizeof(mesh_pair.device_label), "Sidus %02X%02X", mac[4], mac[5]);
    }
    snprintf(mesh_pair.status_msg, sizeof(mesh_pair.status_msg), "%s", UI_SCAN_RESTORING);
    mesh_unlock_state();
    xTaskNotifyGive(mesh_runtime.poll_task);
    return ESP_OK;
}

esp_err_t mesh_restore_godox(const uint8_t mac[6], uint16_t addr) {
    return mesh_restore_fixture(mac, addr);
}

// Runs on the poll task, never blocks LVGL or writes flash from the radio callback.
void mesh_restore_fixture_task(void) {
    mesh_lock_state();
    if (mesh_pair.state != AMARAN_PAIR_RESTORING) {
        mesh_unlock_state();
        return;
    }
    uint16_t addr = mesh_pair.assigned_addr;
    uint8_t slot = mesh_pair.target_slot;
    const godox_model_t *gd = mesh_pair.godox;
    // The poll task may still have been in its startup delay at tap time.
    if (mesh_restore_slot_locked(mesh_pair.addr, addr, mesh_now_ms(), NULL, NULL, NULL) != slot) {
        mesh_pair.state = AMARAN_PAIR_FAILED;
        snprintf(mesh_pair.status_msg, sizeof(mesh_pair.status_msg), "%s", UI_SCAN_CHANGED);
        mesh_unlock_state();
        return;
    }
    mesh_restore_running = true;
    mesh_unlock_state();
    bool temporary = !bt_mesh_provisioner_get_node_with_addr(addr);
    mesh_ensure_slot_registered_in_pvnr(addr);
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (gd) {
            uint8_t frame[GODOX_FRAME_SIZE];
            godox_query(false, frame);
            mesh_send_godox(addr, frame);
        } else {
            amaran_mesh_send_version_req(addr);
            vTaskDelay(pdMS_TO_TICKS(100));
            amaran_mesh_send_status_req(addr);
        }
        vTaskDelay(pdMS_TO_TICKS(650));
        mesh_lock_state();
        bool stop = mesh_pair.state != AMARAN_PAIR_RESTORING || mesh_pair.restore_reply;
        mesh_unlock_state();
        if (stop) break;
    }

    mesh_lock_state();
    bool active = mesh_pair.state == AMARAN_PAIR_RESTORING &&
                  mesh_pair.assigned_addr == addr && mesh_pair.target_slot == slot;
    bool ok = active && mesh_pair.restore_reply &&
              mesh_restore_slot_locked(mesh_pair.addr, addr, mesh_now_ms(), NULL, NULL, NULL) == slot;
    const char *error = UI_SCAN_RETRY;
    if (ok) {
        mesh_config.cfg.slot_addr[slot] = addr;
        mesh_config.cfg.slot_paired[slot] = true;
        memcpy(mesh_config.cfg.slot_mac[slot], mesh_pair.addr, 6);
        if (gd) {
            mesh_config.cfg.slot_kind[slot] = godox_slot_kind(gd);
            snprintf(mesh_config.cfg.slot_name[slot], sizeof(mesh_config.cfg.slot_name[slot]), "Godox %s", gd->profile.name);
            mesh_runtime.godox_hsi[slot] = mesh_runtime.godox_query_cct[slot] = false;
        } else {
            amaran_model_t m = mesh_pair.amaran_model;
            mesh_config.slot_ver[slot] = mesh_pair.restore_ver;
            if (m != AMARAN_UNKNOWN) {
                mesh_config.cfg.slot_kind[slot] = amaran_profile(m)->kind;
                snprintf(mesh_config.cfg.slot_name[slot], sizeof(mesh_config.cfg.slot_name[slot]), "amaran %s",
                         amaran_profile(m)->name);
                if (!memcmp(mesh_config.models[slot].mac, mesh_pair.addr, 6) && mesh_config.models[slot].model == m)
                    mesh_config.models[slot].addr = addr;
            } else {
                mesh_config.cfg.slot_kind[slot] = mesh_pair.restore_ver.valid
                                            ? mesh_pair.restore_ver.kind
                                            : AMARAN_KIND_UNKNOWN;
                mesh_config.cfg.slot_name[slot][0] = '\0';
            }
        }
        if (mesh_save_cfg_nvs() != ESP_OK) {
            mesh_config.cfg.slot_addr[slot] = 0;
            mesh_config.cfg.slot_paired[slot] = false;
            mesh_config.cfg.slot_name[slot][0] = 0;
            mesh_config.slot_ver[slot] = (amaran_version_t){0};
            error = UI_SCAN_SAVE_ERROR;
            ok = false;
        } else {
            mesh_runtime.caps_pending = true;
        }
    }
    if (active) {
        mesh_pair.state = ok ? AMARAN_PAIR_DONE : AMARAN_PAIR_FAILED;
        if (ok) {
            const char *lbl = gd ? gd->profile.name :
                              mesh_pair.amaran_model ? amaran_profile(mesh_pair.amaran_model)->name :
                              mesh_pair.restore_ver.valid
                                  ? (mesh_pair.restore_ver.kind == AMARAN_KIND_RGB_CCT ? "全彩灯" : "双色温灯")
                                  : "Sidus";
            snprintf(mesh_pair.status_msg, sizeof(mesh_pair.status_msg), UI_SCAN_RESTORED, lbl, addr);
        } else {
            snprintf(mesh_pair.status_msg, sizeof(mesh_pair.status_msg), "%s", error);
        }
    }
    mesh_unlock_state();
    if (ok) amaran_mesh_schedule_refresh();
    else if (temporary) esp_ble_mesh_provisioner_delete_node_with_addr(addr);
    mesh_lock_state();
    mesh_restore_running = false;
    mesh_unlock_state();
}
