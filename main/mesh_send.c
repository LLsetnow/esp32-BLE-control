#include "mesh_internal.h"
#include "mesh/adapter.h"
#include "net.h"

static const char *TAG = "AMARAN_MESH";

static uint8_t s_nl_query_index[AMARAN_SLOT_COUNT];
static uint8_t s_nanlite_roll = 1;
int mesh_godox_slot(uint16_t addr) {
    for (int i = 0; i < AMARAN_SLOT_COUNT; ++i)
        if (mesh_config.cfg.slot_paired[i] && mesh_config.cfg.slot_addr[i] == addr && godox_saved(mesh_config.cfg.slot_kind[i]))
            return i;
    return -1;
}

const godox_model_t *mesh_godox_node(uint16_t addr) {
    int slot = mesh_godox_slot(addr);
    return slot < 0 ? NULL : godox_saved(mesh_config.cfg.slot_kind[slot]);
}

bool amaran_mesh_nanlite_full_state(uint8_t slot) {
    return slot < AMARAN_SLOT_COUNT && mesh_runtime.nl_full_state[slot];
}

int mesh_nanlite_mesh_slot(uint16_t addr) {
    if (addr < 0x0002) return -1;
    for (int i = 0; i < AMARAN_SLOT_COUNT; ++i) {
        if (mesh_config.cfg.slot_paired[i] && mesh_config.cfg.slot_addr[i] == addr &&
            mesh_config.nanlite[i].transport == NANLITE_TRANSPORT_MESH &&
            mesh_config.nanlite[i].mesh_addr == addr) {
            return i;
        }
    }
    return -1;
}

bool mesh_is_nanlite_slot(uint8_t slot) {
    return amaran_mesh_nanlite_transport(slot) != NANLITE_TRANSPORT_NONE;
}

/* ---- Telink 0x26 TX ----------------------------------------------------- */
static esp_err_t send_access(uint16_t dst, uint32_t opcode, uint8_t *payload, size_t len) {
    if (!mesh_runtime.bt_ready || !mesh_runtime.provisioned || !payload || len == 0) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_ble_mesh_msg_ctx_t ctx = {
        .net_idx  = NET_KEY_INDEX,
        .app_idx  = APP_KEY_INDEX,
        .addr     = dst,
        .send_ttl = 5,
    };

    esp_err_t err = esp_ble_mesh_client_model_send_msg(
        mesh_vendor_model(false), &ctx, opcode,
        (uint16_t)len, payload, 0, false, ROLE_PROVISIONER);
    if (err == ESP_OK) {
        mesh_runtime.tx_count++;
        mesh_maybe_bump_seq_nvs();
    } else {
        mesh_runtime.tx_err_count++;
        ESP_LOGW(TAG, "send_access dst=0x%04X err=%s", dst, esp_err_to_name(err));
    }
    return err;
}

static esp_err_t send_telink_raw(uint16_t dst, uint8_t *payload, size_t len) {
    if (mesh_godox_node(dst) || mesh_nanlite_mesh_slot(dst) >= 0) return ESP_ERR_NOT_SUPPORTED;
    return send_access(dst, AMARAN_TELINK_OPCODE, payload, len);
}

// Continuous FX must not restart the post-edit refresh timer for each frame.
// Normal background polling remains responsible for liveness.
esp_err_t amaran_mesh_send_fx_frame(uint8_t slot, uint16_t dst, uint8_t frame[10]) {
    if (slot >= AMARAN_SLOT_COUNT || !mesh_config.cfg.slot_paired[slot] ||
        mesh_config.cfg.slot_addr[slot] != dst || dst < 2 || dst > 0x7fff ||
        !frame || (frame[9] != 0x81 && frame[9] != 0x82)) return ESP_ERR_INVALID_STATE;
    return send_telink_raw(dst, frame, 10);
}

static esp_err_t send_nanlite_mesh(uint16_t dst, uint8_t frame[NANLITE_MESH_FRAME_SIZE]) {
    int slot = mesh_nanlite_mesh_slot(dst);
    if (!mesh_runtime.bt_ready || !mesh_runtime.provisioned || !mesh_config.nl_bound || !frame || slot < 0) return ESP_ERR_INVALID_STATE;
    nanlite_mesh_format_set(frame, mesh_runtime.nl_full_state[slot]);
    esp_ble_mesh_msg_ctx_t ctx = {
        .net_idx  = NET_KEY_INDEX,
        .app_idx  = NANLITE_APP_KEY_INDEX,
        .addr     = dst,
        .send_ttl = 5,
    };
    esp_err_t err = esp_ble_mesh_client_model_send_msg(
        mesh_vendor_model(true), &ctx, NANLITE_OP,
        NANLITE_MESH_FRAME_SIZE, frame, 0, false, ROLE_PROVISIONER);
    if (err == ESP_OK) {
        mesh_runtime.tx_count++;
        mesh_maybe_bump_seq_nvs();
    } else {
        mesh_runtime.tx_err_count++;
        ESP_LOGW(TAG, "send_nanlite_mesh dst=0x%04X err=%s", dst, esp_err_to_name(err));
    }
    return err;
}

esp_err_t mesh_send_godox(uint16_t dst, uint8_t frame[GODOX_FRAME_SIZE]) {
    esp_err_t err = send_access(dst, GODOX_OP, frame, GODOX_FRAME_SIZE);
    if (frame[0] != 0xfd) amaran_mesh_schedule_refresh();
    ESP_LOGI(TAG, "[GODOX TX] dst=0x%04X cmd=%02x arg=%u value=%u %s",
             dst, frame[0], frame[1], frame[2], esp_err_to_name(err));
    return err;
}

esp_err_t amaran_mesh_send_onoff(uint16_t dst, bool on) {
    // No independent power bit. Callers restoring output must supply the saved level.
    if (mesh_nanlite_mesh_slot(dst) >= 0)
        return on ? ESP_ERR_NOT_SUPPORTED : amaran_mesh_send_brightness(dst, 0);
    if (mesh_godox_node(dst)) {
        uint8_t frame[GODOX_FRAME_SIZE];
        godox_power(on, frame);
        return mesh_send_godox(dst, frame);
    }
    uint8_t p[10];
    amaran_telink_onoff(on, p);
    esp_err_t err = send_telink_raw(dst, p, sizeof(p));
    amaran_mesh_schedule_refresh();
    return err;
}

esp_err_t amaran_mesh_send_brightness(uint16_t dst, uint8_t pct) {
    if (pct > 100) pct = 100;
    if (mesh_nanlite_mesh_slot(dst) >= 0) {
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
    int nl_slot = mesh_nanlite_mesh_slot(dst);
    if (nl_slot >= 0) {
        const amaran_profile_t *prof = &nanlite_model_by_id(amaran_mesh_nanlite_model((uint8_t)nl_slot))->profile;
        uint8_t frame[NANLITE_MESH_FRAME_SIZE];
        esp_err_t err = ESP_OK;
        if (mesh_runtime.nl_full_state[nl_slot] && prof->kind == AMARAN_KIND_RGB_CCT) {
            nanlite_mesh_mode(++s_nanlite_roll, false, frame);
            err = send_nanlite_mesh(dst, frame);
        }
        nanlite_mesh_brightness(++s_nanlite_roll, pct, frame);
        if (err == ESP_OK) err = send_nanlite_mesh(dst, frame);
        if (err == ESP_OK && prof->kind != AMARAN_KIND_UNKNOWN && prof->max_k > prof->min_k) {
            nanlite_mesh_cct(++s_nanlite_roll, prof, kelvin, frame);
            err = send_nanlite_mesh(dst, frame);
        }
        if (err == ESP_OK && !mesh_runtime.nl_full_state[nl_slot] && nanlite_gm_limit(prof, NANLITE_TRANSPORT_MESH) > 0) {
            nanlite_mesh_gm(++s_nanlite_roll, prof, gm_neg100_pos100, frame);
            err = send_nanlite_mesh(dst, frame);
        }
        return err;
    }
    int slot = mesh_godox_slot(dst);
    if (slot >= 0) {
        uint8_t frame[GODOX_FRAME_SIZE];
        const godox_model_t *gd = godox_saved(mesh_config.cfg.slot_kind[slot]);
        godox_cct(&gd->profile, pct, kelvin, gm_neg100_pos100, frame);
        mesh_runtime.godox_hsi[slot] = false;
        return mesh_send_godox(dst, frame);
    }
    uint8_t p[10];
    if (pct > 100) pct = 100;
    amaran_telink_cct(kelvin, (uint16_t)pct * 10, gm_neg100_pos100 / 10, p);
    esp_err_t err = send_telink_raw(dst, p, sizeof(p));
    amaran_mesh_schedule_refresh();
    return err;
}

esp_err_t amaran_mesh_send_hsi(uint16_t dst, uint16_t hue_deg, uint8_t sat_pct, uint8_t pct) {
    int nl_slot = mesh_nanlite_mesh_slot(dst);
    if (nl_slot >= 0) {
        const amaran_profile_t *prof = &nanlite_model_by_id(amaran_mesh_nanlite_model((uint8_t)nl_slot))->profile;
        if (prof->kind != AMARAN_KIND_RGB_CCT) return ESP_ERR_NOT_SUPPORTED;
        uint8_t frame[NANLITE_MESH_FRAME_SIZE];
        esp_err_t err = ESP_OK;
        if (mesh_runtime.nl_full_state[nl_slot]) {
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
    int slot = mesh_godox_slot(dst);
    if (slot >= 0) {
        const godox_model_t *gd = godox_saved(mesh_config.cfg.slot_kind[slot]);
        if (gd->profile.kind != AMARAN_KIND_RGB_CCT) return ESP_ERR_NOT_SUPPORTED;
        uint8_t frame[GODOX_FRAME_SIZE];
        godox_hsi(pct, hue_deg, sat_pct, frame);
        mesh_runtime.godox_hsi[slot] = true;
        mesh_runtime.godox_query_cct[slot] = false;
        return mesh_send_godox(dst, frame);
    }
    uint8_t p[10];
    if (pct > 100) pct = 100;
    amaran_telink_hsi(hue_deg, sat_pct, (uint16_t)pct * 10, p);
    esp_err_t err = send_telink_raw(dst, p, sizeof(p));
    amaran_mesh_schedule_refresh();
    return err;
}

esp_err_t amaran_mesh_send_version_req(uint16_t dst) {
    if (mesh_godox_node(dst) || mesh_nanlite_mesh_slot(dst) >= 0) return ESP_ERR_NOT_SUPPORTED;
    uint8_t p[10];
    amaran_telink_version_request(p);
    return send_telink_raw(dst, p, sizeof(p));
}

esp_err_t amaran_mesh_send_status_req(uint16_t dst) {
    int nl_slot = mesh_nanlite_mesh_slot(dst);
    if (nl_slot >= 0) {
        uint8_t frame[NANLITE_MESH_FRAME_SIZE];
        int slot = nl_slot;
        nanlite_mesh_query_state(++s_nanlite_roll, frame);
        esp_err_t err = send_nanlite_mesh(dst, frame);
        if (mesh_runtime.nl_full_state[slot] || err != ESP_OK) return err;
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
    int slot = mesh_godox_slot(dst);
    if (slot >= 0) {
        uint8_t frame[GODOX_FRAME_SIZE];
        // Some RGB firmware returns only A0. Keep checking presence while in HSI.
        bool hsi = mesh_runtime.godox_hsi[slot] && !mesh_runtime.godox_query_cct[slot];
        godox_query(hsi, frame);
        mesh_runtime.godox_query_cct[slot] = hsi;
        return mesh_send_godox(dst, frame);
    }
    uint8_t p[10];
    amaran_telink_status_request(p);
    return send_telink_raw(dst, p, sizeof(p));
}

void amaran_mesh_poll_all(void) {
    if (!mesh_runtime.provisioned) return;
    for (int i = 0; i < AMARAN_SLOT_COUNT; i++) {
        if (!mesh_config.cfg.slot_paired[i]) continue;
        if (amaran_mesh_nanlite_transport((uint8_t)i) == NANLITE_TRANSPORT_UART) continue;
        uint16_t addr = mesh_config.cfg.slot_addr[i];
        if (addr >= 0x0002 && addr < 0x8000) {
            if (!godox_saved(mesh_config.cfg.slot_kind[i]) && !mesh_is_nanlite_slot((uint8_t)i) && !mesh_config.slot_ver[i].valid) {
                amaran_mesh_send_version_req(addr);
                vTaskDelay(pdMS_TO_TICKS(45));
            }
            amaran_mesh_send_status_req(addr);
            vTaskDelay(pdMS_TO_TICKS(45));
        }
    }
}
