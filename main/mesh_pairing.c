#include "mesh_internal.h"
// ESP-IDF v6.1.1 internal headers for zero-IDF-patch status snooping & Provisioner node registration
#include "mesh/adapter.h"
#include "net.h"
#include "crypto.h"
#include "access.h"
#include "pvnr_mgmt.h"

static const char *TAG = "AMARAN_MESH";

mesh_pair_context_t mesh_pair;

/* ---- Provisioner Key Sync & Auto-Config Client State Machine ------------ */
static void set_pair_state(amaran_pair_state_t st, const char *msg) {
    mesh_lock_state();
    mesh_pair.state = st;
    if (msg) {
        snprintf(mesh_pair.status_msg, sizeof(mesh_pair.status_msg), "%s", msg);
    }
    bool resume_scan = mesh_discovery.scanning && !mesh_discovery.request_names && (st == AMARAN_PAIR_DONE || st == AMARAN_PAIR_FAILED || st == AMARAN_PAIR_IDLE);
    mesh_unlock_state();
    if (st == AMARAN_PAIR_DONE || st == AMARAN_PAIR_FAILED || st == AMARAN_PAIR_IDLE) {
        if (mesh_runtime.pair_watchdog) esp_timer_stop(mesh_runtime.pair_watchdog);
        if (mesh_runtime.post_prov_timer) esp_timer_stop(mesh_runtime.post_prov_timer);
        if (resume_scan && mesh_runtime.bt_ready) {
            esp_ble_mesh_ble_scan_param_t sp = { .duration = 0 };
            mesh_start_name_scan(&sp);
        }
    }
}

static void cfg_set_common(esp_ble_mesh_client_common_param_t *common, uint16_t addr, uint32_t opcode);

void mesh_post_prov_timer_cb(void *arg) {
    (void)arg;
    mesh_lock_state();
    bool active = (mesh_pair.state == AMARAN_PAIR_COMP_DATA);
    uint16_t uaddr = mesh_pair.assigned_addr;
    mesh_unlock_state();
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

void mesh_pair_watchdog_cb(void *arg) {
    (void)arg;
    mesh_lock_state();
    bool active = amaran_pair_is_active(mesh_pair.state) && mesh_pair.state != AMARAN_PAIR_RESTORING;
    mesh_unlock_state();
    if (active) {
        ESP_LOGW(TAG, "Pairing watchdog timeout");
        esp_ble_mesh_device_delete_t del = {0};
        memcpy(del.uuid, mesh_pair.uuid, 16);
        del.flag = BIT(1); // BIT(1) = delete by UUID
        esp_ble_mesh_provisioner_delete_dev(&del);
        set_pair_state(AMARAN_PAIR_FAILED, "配网超时，请确认灯具已蓝牙重置且在附近");
    }
}

static void cfg_set_common(esp_ble_mesh_client_common_param_t *common, uint16_t addr, uint32_t opcode) {
    memset(common, 0, sizeof(*common));
    common->opcode       = opcode;
    common->model        = mesh_config_client();
    common->ctx.net_idx  = NET_KEY_INDEX;
    common->ctx.app_idx  = 0xFFFF; // Config Client uses DevKey
    common->ctx.addr     = addr;
    common->ctx.send_ttl = 5;
    common->msg_timeout  = 4000;
}

static void send_next_model_bind(void);
static void send_next_model_sub(void);

static void finish_pairing_success(void) {
    uint8_t slot = mesh_pair.target_slot;
    uint16_t addr = mesh_pair.assigned_addr;

    if (slot < AMARAN_SLOT_COUNT) {
        if (mesh_pair.nanlite_mesh && mesh_config.cfg.slot_paired[slot]) {
            set_pair_state(AMARAN_PAIR_FAILED, UI_SCAN_CHANGED);
            return;
        }
        bool same_device = mesh_config.cfg.slot_paired[slot] && !memcmp(mesh_config.cfg.slot_mac[slot], mesh_pair.addr, 6);
        if (!same_device || mesh_pair.godox || mesh_pair.nanlite_mesh || mesh_pair.amaran_model != AMARAN_UNKNOWN) {
            mesh_config.models[slot] = (model_override_t){0};
        } else {
            mesh_config.models[slot].addr = addr;
        }
        mesh_config.slot_ver[slot] = (amaran_version_t){0};
        mesh_forget_godox_power(slot);
        mesh_config.cfg.slot_paired[slot] = true;
        mesh_config.cfg.slot_addr[slot]   = addr;
        memset(&mesh_config.nanlite[slot], 0, sizeof(mesh_config.nanlite[slot]));
        if (mesh_pair.nanlite_mesh) {
            const nanlite_model_t *nlm = nanlite_model_by_id(mesh_pair.nanlite_model);
            mesh_config.nanlite[slot].transport = NANLITE_TRANSPORT_MESH;
            mesh_config.nanlite[slot].model_id  = mesh_pair.nanlite_model;
            mesh_config.nanlite[slot].manual = mesh_pair.nanlite_manual;
            mesh_config.nanlite[slot].addr_type = mesh_pair.addr_type;
            mesh_config.nanlite[slot].mesh_addr = addr;
            memcpy(mesh_config.nanlite[slot].mac, mesh_pair.addr, 6);
            mesh_config.cfg.slot_kind[slot] = nlm->profile.kind;
        } else if (mesh_pair.godox) {
            mesh_config.cfg.slot_kind[slot] = godox_slot_kind(mesh_pair.godox);
        } else if (mesh_pair.amaran_model != AMARAN_UNKNOWN) {
            mesh_config.cfg.slot_kind[slot] = amaran_profile(mesh_pair.amaran_model)->kind;
        } else {
            mesh_config.cfg.slot_kind[slot] = mesh_pair.detected_kind;
        }
        mesh_runtime.godox_hsi[slot] = mesh_runtime.godox_query_cct[slot] = false;
        memcpy(mesh_config.cfg.slot_mac[slot], mesh_pair.addr, 6);

        if (mesh_pair.nanlite_mesh) {
            const nanlite_model_t *nlm = nanlite_model_by_id(mesh_pair.nanlite_model);
            if (nlm->id != NANLITE_MODEL_UNKNOWN) {
                snprintf(mesh_config.cfg.slot_name[slot], sizeof(mesh_config.cfg.slot_name[slot]), "Nanlite %s", nlm->profile.name);
            } else if (mesh_pair.ble_name[0]) {
                snprintf(mesh_config.cfg.slot_name[slot], sizeof(mesh_config.cfg.slot_name[slot]), "%s", mesh_pair.ble_name);
            } else {
                snprintf(mesh_config.cfg.slot_name[slot], sizeof(mesh_config.cfg.slot_name[slot]), "Nanlite Mesh");
            }
        } else if (mesh_pair.godox) {
            snprintf(mesh_config.cfg.slot_name[slot], sizeof(mesh_config.cfg.slot_name[slot]), "Godox %s", mesh_pair.godox->profile.name);
        } else if (mesh_pair.amaran_model != AMARAN_UNKNOWN) {
            if (mesh_pair.ble_name[0] && amaran_identify(mesh_pair.ble_name) == mesh_pair.amaran_model) {
                snprintf(mesh_config.cfg.slot_name[slot], sizeof(mesh_config.cfg.slot_name[slot]), "%s", mesh_pair.ble_name);
            } else {
                snprintf(mesh_config.cfg.slot_name[slot], sizeof(mesh_config.cfg.slot_name[slot]), "amaran %s",
                         amaran_profile(mesh_pair.amaran_model)->name);
            }
        } else if (!same_device || mesh_pair.ble_name[0]) {
            snprintf(mesh_config.cfg.slot_name[slot], sizeof(mesh_config.cfg.slot_name[slot]), "%s", mesh_pair.ble_name);
        }
        mesh_runtime.nl_full_state[slot] = false;
        if (mesh_save_cfg_nvs() != ESP_OK) {
            set_pair_state(AMARAN_PAIR_FAILED, UI_SCAN_SAVE_ERROR);
            return;
        }
        mesh_lock_state();
        mesh_runtime.caps_pending = true;
        mesh_unlock_state();
    }

    // Remove paired device from scan list so user doesn't tap it again
    mesh_lock_state();
    for (int i = 0; i < AMARAN_SCAN_MAX_DEVS; i++) {
        if (mesh_discovery.scan_list[i].used && memcmp(mesh_discovery.scan_list[i].uuid, mesh_pair.uuid, 16) == 0) {
            mesh_discovery.scan_list[i].used = false;
        }
    }
    mesh_unlock_state();

    const amaran_profile_t *profile = amaran_profile(amaran_mesh_model(slot));
    const char *kind_label = mesh_pair.nanlite_mesh
                                 ? (mesh_pair.nanlite_model ? nanlite_model_by_id(mesh_pair.nanlite_model)->profile.name : "Nanlite Mesh")
                                 : mesh_pair.godox ? mesh_pair.godox->profile.name
                                 : profile->name[0] ? profile->name
                                 : mesh_pair.detected_kind == AMARAN_KIND_RGB_CCT ? "全彩 RGB"
                                 : mesh_pair.detected_kind == AMARAN_KIND_BI_COLOR ? "双色温" : "类型待确认";
    char msg[80];
    snprintf(msg, sizeof(msg), "配对成功！%s (0x%04X)", kind_label, addr);
    set_pair_state(AMARAN_PAIR_DONE, msg);
    ESP_LOGI(TAG, "Pairing complete! slot=%d addr=0x%04X kind=%s name='%s'",
             slot, addr, kind_label, mesh_config.cfg.slot_name[slot]);

    // Trigger immediate capability + status poll so the newly paired light shows online + live state
    if (!mesh_pair.godox && !mesh_pair.nanlite_mesh) amaran_mesh_send_version_req(addr);
    amaran_mesh_send_status_req(addr);
    amaran_mesh_schedule_refresh();
}

static void send_next_model_sub(void) {
    while (mesh_pair.sub_idx < mesh_pair.model_count && !mesh_pair.models[mesh_pair.sub_idx].sub_group) {
        mesh_pair.sub_idx++;
    }
    if (mesh_pair.sub_idx >= mesh_pair.model_count) {
        finish_pairing_success();
        return;
    }

    bind_model_item_t *m = &mesh_pair.models[mesh_pair.sub_idx];
    esp_ble_mesh_client_common_param_t common;
    esp_ble_mesh_cfg_client_set_state_t set_state = {0};
    cfg_set_common(&common, mesh_pair.assigned_addr, ESP_BLE_MESH_MODEL_OP_MODEL_SUB_ADD);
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
    if (mesh_pair.bind_idx >= mesh_pair.model_count) {
        mesh_pair.sub_idx = 0;
        mesh_pair.retries = 0;
        send_next_model_sub();
        return;
    }

    bind_model_item_t *m = &mesh_pair.models[mesh_pair.bind_idx];
    esp_ble_mesh_client_common_param_t common;
    esp_ble_mesh_cfg_client_set_state_t set_state = {0};
    cfg_set_common(&common, mesh_pair.assigned_addr, ESP_BLE_MESH_MODEL_OP_MODEL_APP_BIND);
    set_state.model_app_bind.element_addr  = m->elem_addr;
    set_state.model_app_bind.model_app_idx = APP_KEY_INDEX;
    set_state.model_app_bind.model_id      = m->model_id;
    set_state.model_app_bind.company_id    = m->cid;

    char msg[80];
    snprintf(msg, sizeof(msg), "正在绑定控制模型 (%d/%d)...", mesh_pair.bind_idx + 1, mesh_pair.model_count);
    set_pair_state(AMARAN_PAIR_BIND_MODEL, msg);

    ESP_LOGI(TAG, "Bind model[%d/%d]: elem=0x%04X cid=0x%04X mid=0x%04X",
             mesh_pair.bind_idx + 1, mesh_pair.model_count, m->elem_addr, m->cid, m->model_id);
    esp_err_t err = esp_ble_mesh_config_client_set_state(&common, &set_state);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "model_app_bind err=%d", err);
        set_pair_state(AMARAN_PAIR_FAILED, "绑定模型失败");
    }
}

// Parse SIG Bluetooth Mesh Composition Data Page 0 dynamically & auto-detect light kind
static void parse_comp_data_page0(const uint8_t *data, size_t len, uint16_t primary_addr) {
    mesh_pair.model_count = 0;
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
                if (elem_addr == primary_addr && mid == 0x1000 && mesh_pair.model_count < MAX_BIND_MODELS) {
                    mesh_pair.models[mesh_pair.model_count++] = (bind_model_item_t){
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
                if (mesh_pair.model_count < MAX_BIND_MODELS) {
                    mesh_pair.models[mesh_pair.model_count++] = (bind_model_item_t){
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

    if (mesh_pair.godox) {
        // Only bind the Godox vendor server on the primary element. Do not
        // subscribe this fixture to the Sidus group or issue SIG light sets.
        mesh_pair.detected_kind = mesh_pair.godox->profile.kind;
        mesh_pair.model_count = 0;
        mesh_pair.models[mesh_pair.model_count++] = (bind_model_item_t){
            .elem_addr = primary_addr, .cid = GODOX_COMPANY_ID, .model_id = 0,
        };
        return;
    }

    if (mesh_pair.nanlite_mesh) {
        if (!nanlite_mesh_primary_model(data, len)) {
            mesh_pair.model_count = 0;
            return;
        }
        // Bind Feasycom vendor server 0x1111:0x1111 on primary element; skip Sidus group sub.
        mesh_pair.detected_kind = nanlite_model_by_id(mesh_pair.nanlite_model)->profile.kind;
        mesh_pair.model_count = 0;
        mesh_pair.models[mesh_pair.model_count++] = (bind_model_item_t){
            .elem_addr = primary_addr,
            .cid = NANLITE_MESH_COMPANY_ID,
            .model_id = NANLITE_MESH_MODEL_ID,
            .sub_group = false,
        };
        return;
    }

    // A vendor model can provide color controls even when SIG only lists CTL.
    mesh_pair.detected_kind = mesh_kind_from_name(mesh_pair.ble_name);
    if (has_hsl) {
        mesh_pair.detected_kind = AMARAN_KIND_RGB_CCT;
    } else if (mesh_pair.detected_kind == AMARAN_KIND_UNKNOWN && has_ctl && !has_vendor) {
        mesh_pair.detected_kind = AMARAN_KIND_BI_COLOR;
    }
    ESP_LOGI(TAG, "Fixture kind=%u (color_model=%d ctl_model=%d vendor_model=%d name='%s')",
             mesh_pair.detected_kind, has_hsl, has_ctl, has_vendor, mesh_pair.ble_name);

    // Fallback if CompData had no parsed vendor models: bind standard Telink Vendor Server 0x0211:0x0000
    if (mesh_pair.model_count == 0) {
        mesh_pair.models[mesh_pair.model_count++] = (bind_model_item_t){
            .elem_addr = primary_addr,
            .cid = AMARAN_VENDOR_COMPANY_ID,
            .model_id = 0x0000,
            .sub_group = true,
        };
    }
}

void mesh_prov_cb(esp_ble_mesh_prov_cb_event_t event,
                    esp_ble_mesh_prov_cb_param_t *param) {
    switch (event) {
    case ESP_BLE_MESH_PROVISIONER_PROV_ENABLE_COMP_EVT:
        ESP_LOGI(TAG, "Provisioner enabled err=%d", param->provisioner_prov_enable_comp.err_code);
        if (param->provisioner_prov_enable_comp.err_code == ESP_OK) {
            // Wildcard match (len=0) so ALL unprovisioned Mesh lights are reported, without auto-prov
            esp_ble_mesh_provisioner_set_dev_uuid_match(NULL, 0, 0, false);
            mesh_sync_provisioner_keys_now();
        }
        break;

    case ESP_BLE_MESH_PROVISIONER_ADD_LOCAL_APP_KEY_COMP_EVT:
        if (param->provisioner_add_app_key_comp.err_code == ESP_OK) {
            if (param->provisioner_add_app_key_comp.app_idx == NANLITE_APP_KEY_INDEX) {
                mesh_runtime.nl_app_key_added = true;
                esp_ble_mesh_provisioner_bind_app_key_to_local_model(
                    mesh_config.cfg.node_addr, NANLITE_APP_KEY_INDEX, NANLITE_MESH_MODEL_ID, NANLITE_MESH_COMPANY_ID);
            } else {
                mesh_runtime.app_key_added = true;
                esp_ble_mesh_provisioner_bind_app_key_to_local_model(
                    mesh_config.cfg.node_addr, APP_KEY_INDEX, 0x0000, AMARAN_VENDOR_COMPANY_ID);
            }
        }
        break;

    case ESP_BLE_MESH_PROVISIONER_UPDATE_LOCAL_APP_KEY_COMP_EVT:
        if (param->provisioner_update_app_key_comp.err_code == ESP_OK) {
            if (param->provisioner_update_app_key_comp.app_idx == NANLITE_APP_KEY_INDEX) {
                esp_ble_mesh_provisioner_bind_app_key_to_local_model(
                    mesh_config.cfg.node_addr, NANLITE_APP_KEY_INDEX, NANLITE_MESH_MODEL_ID, NANLITE_MESH_COMPANY_ID);
            } else {
                esp_ble_mesh_provisioner_bind_app_key_to_local_model(
                    mesh_config.cfg.node_addr, APP_KEY_INDEX, 0x0000, AMARAN_VENDOR_COMPANY_ID);
            }
        }
        break;

    case ESP_BLE_MESH_PROVISIONER_BIND_APP_KEY_TO_MODEL_COMP_EVT:
        if (param->provisioner_bind_app_key_to_model_comp.err_code == ESP_OK) {
            if (param->provisioner_bind_app_key_to_model_comp.company_id == NANLITE_MESH_COMPANY_ID) {
                mesh_config.nl_bound = true;
                ESP_LOGI(TAG, "Nanlite Feasycom Mesh model 0x1111:0x1111 bound to AppKey %u", NANLITE_APP_KEY_INDEX);
                break;
            }
            mesh_register_all_slots_in_pvnr();
            mesh_runtime.provisioned = true;
            ESP_LOGI(TAG, "Sidus Provisioner READY (%s): node=0x%04X iv=0x%08lX seq=%lu slots=[0x%04X, 0x%04X, 0x%04X]",
                     mesh_config.cfg.local_prov ? "STANDALONE" : "IMPORTED",
                     mesh_config.cfg.node_addr, (unsigned long)bt_mesh.iv_index,
                     (unsigned long)bt_mesh.seq,
                     mesh_config.cfg.slot_addr[0], mesh_config.cfg.slot_addr[1], mesh_config.cfg.slot_addr[2]);
        } else {
            ESP_LOGE(TAG, "Bind local vendor model err=%d",
                     param->provisioner_bind_app_key_to_model_comp.err_code);
        }
        break;

    case ESP_BLE_MESH_PROVISIONER_RECV_UNPROV_ADV_PKT_EVT:
        mesh_record_unprov_device(param->provisioner_recv_unprov_adv_pkt.dev_uuid,
                             param->provisioner_recv_unprov_adv_pkt.addr,
                             param->provisioner_recv_unprov_adv_pkt.addr_type,
                             param->provisioner_recv_unprov_adv_pkt.oob_info,
                             param->provisioner_recv_unprov_adv_pkt.bearer,
                             param->provisioner_recv_unprov_adv_pkt.rssi);
        break;

    case ESP_BLE_MESH_PROVISIONER_PROV_LINK_OPEN_EVT:
        ESP_LOGI(TAG, "Provisioning link opened (%s)",
                 param->provisioner_prov_link_open.bearer == ESP_BLE_MESH_PROV_ADV ? "PB-ADV" : "PB-GATT");
        if (mesh_pair.state == AMARAN_PAIR_PROVISIONING) {
            set_pair_state(AMARAN_PAIR_PROVISIONING, "已建立配网链路，正在交换密钥...");
        }
        break;

    case ESP_BLE_MESH_PROVISIONER_PROV_LINK_CLOSE_EVT:
        ESP_LOGI(TAG, "Provisioning link closed reason=0x%02X",
                 param->provisioner_prov_link_close.reason);
        if (mesh_pair.state == AMARAN_PAIR_PROVISIONING &&
            param->provisioner_prov_link_close.reason != 0x00) {
            set_pair_state(AMARAN_PAIR_FAILED, "蓝牙配网中断，请重试");
        }
        break;

    case ESP_BLE_MESH_PROVISIONER_PROV_COMPLETE_EVT: {
        uint16_t uaddr = param->provisioner_prov_complete.unicast_addr;
        if (mesh_pair.state != AMARAN_PAIR_PROVISIONING || uaddr != mesh_pair.assigned_addr ||
            memcmp(param->provisioner_prov_complete.device_uuid, mesh_pair.uuid, sizeof(mesh_pair.uuid)) != 0) {
            ESP_LOGW(TAG, "Ignoring unexpected provisioning completion from 0x%04X", uaddr);
            break;
        }
        ESP_LOGI(TAG, "PROV_COMPLETE node_idx=%d addr=0x%04X elems=%d",
                 param->provisioner_prov_complete.node_idx, uaddr,
                 param->provisioner_prov_complete.element_num);
        mesh_pair.retries = 0;

        // Give Telink lamp 800ms to save keys to flash & enter provisioned ADV RX mode
        set_pair_state(AMARAN_PAIR_COMP_DATA, "正在读取灯具模型信息...");
        if (mesh_runtime.post_prov_timer) {
            esp_timer_stop(mesh_runtime.post_prov_timer);
            esp_timer_start_once(mesh_runtime.post_prov_timer, 800 * 1000);
        } else {
            mesh_post_prov_timer_cb(NULL);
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

void mesh_cfg_cli_cb(esp_ble_mesh_cfg_client_cb_event_t event,
                       esp_ble_mesh_cfg_client_cb_param_t *param) {
    if (!param || !param->params) return;
    uint32_t opcode = param->params->opcode;
    uint16_t addr   = param->params->ctx.addr;

    mesh_lock_state();
    uint32_t expected_opcode = pair_config_opcode(mesh_pair.state);
    uint16_t target_addr = mesh_pair.assigned_addr;
    mesh_unlock_state();
    if (expected_opcode == UINT32_MAX || opcode != expected_opcode || addr != target_addr) return;

    if (event == ESP_BLE_MESH_CFG_CLIENT_TIMEOUT_EVT) {
        ESP_LOGW(TAG, "Config Client timeout op=0x%04lX addr=0x%04X retry=%d",
                 (unsigned long)opcode, addr, mesh_pair.retries);
        if (mesh_pair.retries < CFG_MAX_RETRIES) {
            mesh_pair.retries++;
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
                       mesh_pair.nanlite_mesh ? mesh_config.nl_app_key : mesh_config.cfg.app_key, 16);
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
        mesh_pair.retries = 0;
        struct net_buf_simple *cd = param->status_cb.comp_data_status.composition_data;
        parse_comp_data_page0(cd ? cd->data : NULL, cd ? cd->len : 0, addr);

        if (mesh_pair.nanlite_mesh && (param->status_cb.comp_data_status.page != 0 || !mesh_pair.model_count)) {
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
               mesh_pair.nanlite_mesh ? mesh_config.nl_app_key : mesh_config.cfg.app_key, 16);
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
            mesh_pair.retries = 0;
            mesh_pair.bind_idx = 0;
            send_next_model_bind();
        } else if (opcode == ESP_BLE_MESH_MODEL_OP_MODEL_APP_BIND) {
            if (mesh_pair.bind_idx >= mesh_pair.model_count) return;
            const bind_model_item_t *model = &mesh_pair.models[mesh_pair.bind_idx];
            const esp_ble_mesh_cfg_mod_app_status_cb_t *status = &param->status_cb.model_app_status;
            if (status->app_idx != APP_KEY_INDEX || status->element_addr != model->elem_addr ||
                status->company_id != model->cid || status->model_id != model->model_id) return;
            if (status->status != 0) {
                ESP_LOGW(TAG, "Model App Bind rejected by 0x%04X: status=0x%02X", addr, status->status);
                set_pair_state(AMARAN_PAIR_FAILED, "绑定模型失败");
                return;
            }
            mesh_pair.retries = 0;
            mesh_pair.bind_idx++;
            send_next_model_bind();
        } else if (opcode == ESP_BLE_MESH_MODEL_OP_MODEL_SUB_ADD) {
            mesh_pair.retries = 0;
            mesh_pair.sub_idx++;
            send_next_model_sub();
        }
    }
}

static uint16_t alloc_free_unicast_addr(uint8_t slot) {
    // Reuse slot's existing address if already valid, otherwise pick first unused even addr >= 0x0002
    for (uint16_t cand = 0x0002; cand <= 0x002E; cand += 2) {
        bool in_use = false;
        for (int i = 0; i < AMARAN_SLOT_COUNT; i++) {
            if (i != slot && mesh_config.cfg.slot_paired[i] && mesh_config.cfg.slot_addr[i] == cand) {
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
        if (mesh_config.cfg.slot_paired[i]) {
            if (memcmp(mesh_config.cfg.slot_mac[i], dev->addr, sizeof(dev->addr)) == 0) {
                return i;
            }
        } else if (free_slot < 0) {
            free_slot = i;
        }
    }
    return free_slot;
}

static esp_err_t start_pairing_device(int slot, amaran_scan_dev_t *dev) {
    mesh_lock_state();
    if (mesh_restore_running || amaran_pair_is_active(mesh_pair.state)) {
        mesh_unlock_state();
        return ESP_ERR_INVALID_STATE;
    }
    // Revalidate the latest scan response under the lock before touching
    // slots, node records or the provisioning state (both UI and serial).
    bool current = false;
    for (int i = 0; i < AMARAN_SCAN_MAX_DEVS; ++i) {
        const amaran_scan_dev_t *live = &mesh_discovery.scan_list[i];
        if (!live->used || memcmp(live->uuid, dev->uuid, 16)) continue;
        if (memcmp(live->addr, dev->addr, 6)) { current = false; break; }
        *dev = *live;
        current = mesh_now_ms() - live->last_seen_ms <= 20000;
    }
    mesh_identify_scan_locked(dev);
    if (!mesh_discovery.scanning || !current || !fixture_can_pair(dev->identity, dev->bearer, dev->uuid)) {
        mesh_unlock_state();
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (slot == PAIR_SLOT_AUTO) slot = select_pair_slot(dev);
    if (slot < 0) {
        mesh_unlock_state();
        set_pair_state(AMARAN_PAIR_FAILED, "已达最大 10 台设备上限，请先移除旧设备");
        return ESP_ERR_NO_MEM;
    }
    if ((dev->identity.brand == BRAND_NANLITE && (!mesh_config.nl_bound || dev->paired || mesh_config.cfg.slot_paired[slot])) ||
        mesh_is_nanlite_slot(slot) || (mesh_config.cfg.slot_paired[slot] && memcmp(mesh_config.cfg.slot_mac[slot], dev->addr, 6))) {
        mesh_unlock_state();
        return ESP_ERR_INVALID_STATE;
    }
    uint16_t target_addr = alloc_free_unicast_addr(slot);

    memset(&mesh_pair, 0, sizeof(mesh_pair));
    mesh_pair.godox = dev->identity.godox;
    mesh_pair.nanlite_mesh = (dev->identity.brand == BRAND_NANLITE);
    mesh_pair.nanlite_manual = dev->identity.manual;
    mesh_pair.nanlite_model = dev->identity.nanlite ? (uint8_t)dev->identity.nanlite->id : dev->manual_nanlite;
    mesh_pair.addr_type = dev->addr_type;
    mesh_pair.amaran_model = mesh_pair.nanlite_mesh ? AMARAN_UNKNOWN :
                          (dev->uuid_model != AMARAN_UNKNOWN ? dev->uuid_model : amaran_identify(dev->name));
    mesh_pair.state         = AMARAN_PAIR_PROVISIONING;
    mesh_pair.target_slot   = slot;
    mesh_pair.assigned_addr = target_addr;
    memcpy(mesh_pair.uuid, dev->uuid, sizeof(dev->uuid));
    memcpy(mesh_pair.addr, dev->addr, sizeof(dev->addr));
    mesh_pair.detected_kind = mesh_pair.nanlite_mesh
                               ? nanlite_model_by_id(mesh_pair.nanlite_model)->profile.kind
                               : mesh_pair.amaran_model != AMARAN_UNKNOWN
                                     ? amaran_profile(mesh_pair.amaran_model)->kind
                                     : AMARAN_KIND_UNKNOWN;
    snprintf(mesh_pair.ble_name, sizeof(mesh_pair.ble_name), "%s", dev->name);
    if (mesh_pair.nanlite_mesh) {
        const nanlite_model_t *nlm = nanlite_model_by_id(mesh_pair.nanlite_model);
        if (nlm->id != NANLITE_MODEL_UNKNOWN) {
            snprintf(mesh_pair.device_label, sizeof(mesh_pair.device_label), "Nanlite %s", nlm->profile.name);
        } else if (dev->name[0]) {
            snprintf(mesh_pair.device_label, sizeof(mesh_pair.device_label), "%s", dev->name);
        } else {
            snprintf(mesh_pair.device_label, sizeof(mesh_pair.device_label), "Nanlite %02X%02X",
                     dev->addr[4], dev->addr[5]);
        }
    } else if (mesh_pair.godox) {
        snprintf(mesh_pair.device_label, sizeof(mesh_pair.device_label), "Godox %s", mesh_pair.godox->profile.name);
    } else if (mesh_pair.amaran_model != AMARAN_UNKNOWN) {
        snprintf(mesh_pair.device_label, sizeof(mesh_pair.device_label), "amaran %s",
                 amaran_profile(mesh_pair.amaran_model)->name);
    } else if (dev->name[0]) {
        snprintf(mesh_pair.device_label, sizeof(mesh_pair.device_label), "%s", dev->name);
    } else {
        snprintf(mesh_pair.device_label, sizeof(mesh_pair.device_label), "Sidus %02X%02X",
                 dev->addr[4], dev->addr[5]);
    }
    snprintf(mesh_pair.status_msg, sizeof(mesh_pair.status_msg), "正在配网 %s -> 0x%04X...",
             mesh_pair.device_label, target_addr);
    mesh_unlock_state();

    // Pause auxiliary BLE name scanning during provisioning so PB-ADV/PB-GATT has clean radio bandwidth
    mesh_stop_name_scan();

    // Remove any stale node record ONLY if it already exists
    if (bt_mesh_provisioner_get_node_with_addr(target_addr) != NULL) {
        esp_ble_mesh_provisioner_delete_node_with_addr(target_addr);
    }
    if (bt_mesh_provisioner_get_node_with_uuid(dev->uuid) != NULL) {
        esp_ble_mesh_provisioner_delete_node_with_uuid(dev->uuid);
    }

    if (mesh_runtime.pair_watchdog) {
        esp_timer_stop(mesh_runtime.pair_watchdog);
        esp_timer_start_once(mesh_runtime.pair_watchdog, PAIR_WATCHDOG_US);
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
    if (!mesh_discovery.scanning || d->paired || d->identity.brand != BRAND_NANLITE ||
        d->bearer != FIXTURE_BEARER_BLE_UART || !fixture_can_pair(d->identity, d->bearer, d->uuid))
        return ESP_ERR_NOT_SUPPORTED;
    if (slot == PAIR_SLOT_AUTO) slot = select_pair_slot(d);
    if (slot < 0) return ESP_ERR_NO_MEM;
    uint8_t mid = d->identity.nanlite ? d->identity.nanlite->id : NANLITE_MODEL_UNKNOWN;
    esp_err_t err = mesh_save_nanlite_slot(slot, NANLITE_TRANSPORT_UART, mid, 0, d->addr,
                                      d->addr_type, d->name, d->identity.manual);
    if (err != ESP_OK) {
        if (err != ESP_ERR_INVALID_STATE)
            set_pair_state(AMARAN_PAIR_FAILED, err == ESP_ERR_NO_MEM ? "BLE UART 已达上限" : UI_SCAN_SAVE_ERROR);
        return err;
    }
    mesh_lock_state();
    memset(&mesh_pair, 0, sizeof(mesh_pair));
    mesh_pair.target_slot = slot;
    mesh_pair.detected_kind = nanlite_model_by_id(mid)->profile.kind;
    snprintf(mesh_pair.device_label, sizeof(mesh_pair.device_label), "%s", mesh_config.cfg.slot_name[slot]);
    mesh_runtime.caps_pending = true;
    mesh_unlock_state();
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
    if (!mesh_runtime.provisioned) return ESP_ERR_INVALID_STATE;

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
    if (!mesh_runtime.provisioned) return ESP_ERR_INVALID_STATE;
    return pair_scanned_index(PAIR_SLOT_AUTO, scan_idx);
}

esp_err_t amaran_mesh_pair_start(uint8_t slot, int scan_idx) {
    if (!mesh_runtime.provisioned || slot >= AMARAN_SLOT_COUNT) return ESP_ERR_INVALID_ARG;
    return pair_scanned_index(slot, scan_idx);
}

void amaran_mesh_pair_cancel(void) {
    if (mesh_runtime.pair_watchdog) esp_timer_stop(mesh_runtime.pair_watchdog);
    set_pair_state(AMARAN_PAIR_IDLE, "");
}

void amaran_mesh_get_pair_status(amaran_pair_status_t *out) {
    if (!out) return;
    mesh_lock_state();
    out->state         = mesh_pair.state;
    out->target_slot   = mesh_pair.target_slot;
    out->assigned_addr = mesh_pair.assigned_addr;
    out->detected_kind = mesh_pair.detected_kind;
    snprintf(out->device_label, sizeof(out->device_label), "%s", mesh_pair.device_label);
    snprintf(out->status_msg, sizeof(out->status_msg), "%s", mesh_pair.status_msg);
    mesh_unlock_state();
}
