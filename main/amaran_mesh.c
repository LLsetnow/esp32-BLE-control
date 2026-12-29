#include "mesh_internal.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_bt_device.h"

// ESP-IDF v6.1.1 internal headers for zero-IDF-patch status snooping & Provisioner node registration
#include "mesh/adapter.h"
#include "net.h"
#include "crypto.h"
#include "access.h"
#include "pvnr_mgmt.h"

static const char *TAG = "AMARAN_MESH";

static SemaphoreHandle_t s_lock = NULL;

mesh_runtime_t mesh_runtime;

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
uint32_t mesh_now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

void mesh_lock_state(void) {
    if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY);
}

void mesh_unlock_state(void) {
    if (s_lock) xSemaphoreGive(s_lock);
}

void mesh_ensure_slot_registered_in_pvnr(uint16_t uaddr) {
    if (!ESP_BLE_MESH_ADDR_IS_UNICAST(uaddr) || uaddr == mesh_config.cfg.node_addr) return;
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
                                           NET_KEY_INDEX, 0, mesh_config.cfg.iv_index,
                                           fake_dev_key, &node_idx, false);
    if (rc != 0) {
        ESP_LOGW(TAG, "register slot 0x%04X in pvnr table rc=%d", uaddr, rc);
    }
}

void mesh_register_all_slots_in_pvnr(void) {
    for (int i = 0; i < AMARAN_SLOT_COUNT; i++) {
        if (mesh_config.cfg.slot_paired[i] && mesh_config.cfg.slot_addr[i] >= 0x0002) {
            mesh_ensure_slot_registered_in_pvnr(mesh_config.cfg.slot_addr[i]);
        }
    }
}

void mesh_sync_provisioner_keys_now(void) {
    // 1. Update primary NetKey in Provisioner subnet 0
    esp_err_t err = esp_ble_mesh_provisioner_update_local_net_key(mesh_config.cfg.net_key, NET_KEY_INDEX);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "update_local_net_key err=%d", err);
    }
    // 2. Set IV Index & Provisioning Data Info
    bt_mesh.iv_index = mesh_config.cfg.iv_index;
    bt_mesh.seq = mesh_config.cfg.seq_base;
    esp_ble_mesh_prov_data_info_t info = {
        .net_idx  = NET_KEY_INDEX,
        .flag     = BIT(0), // BIT0: net_idx
    };
    esp_ble_mesh_provisioner_set_prov_data_info(&info);

    // 3. Add or update local AppKey 0 (Amaran/Godox) and AppKey 1 (Nanlite Feasycom)
    if (!mesh_runtime.app_key_added) {
        err = esp_ble_mesh_provisioner_add_local_app_key(mesh_config.cfg.app_key, NET_KEY_INDEX, APP_KEY_INDEX);
        if (err != ESP_OK) ESP_LOGE(TAG, "add_local_app_key err=%d", err);
    } else {
        err = esp_ble_mesh_provisioner_update_local_app_key(mesh_config.cfg.app_key, NET_KEY_INDEX, APP_KEY_INDEX);
        if (err != ESP_OK) ESP_LOGE(TAG, "update_local_app_key err=%d", err);
    }
    mesh_config.nl_bound = false;
    if (!mesh_config.nl_key_valid) return;
    if (!mesh_runtime.nl_app_key_added) {
        err = esp_ble_mesh_provisioner_add_local_app_key(mesh_config.nl_app_key, NET_KEY_INDEX, NANLITE_APP_KEY_INDEX);
        if (err != ESP_OK) ESP_LOGW(TAG, "add_local_app_key(nanlite) err=%d", err);
    } else {
        err = esp_ble_mesh_provisioner_update_local_app_key(mesh_config.nl_app_key, NET_KEY_INDEX, NANLITE_APP_KEY_INDEX);
        if (err != ESP_OK) ESP_LOGW(TAG, "update_local_app_key(nanlite) err=%d", err);
    }
}

/* ---- BLE Mesh Callbacks ------------------------------------------------- */
static void cfg_srv_cb(esp_ble_mesh_cfg_server_cb_event_t event,
                       esp_ble_mesh_cfg_server_cb_param_t *param) {
    (void)event;
    (void)param;
}

/* ---- Debounced Refresh & Periodic Poll Task ----------------------------- */
static void refresh_timer_cb(void *arg) {
    (void)arg;
    // Polling waits 45 ms per node. Blocking esp_timer here also stops the
    // LVGL tick, losing short taps during the post-adjustment refresh.
    if (mesh_runtime.poll_task) xTaskNotifyGive(mesh_runtime.poll_task);
}

static void mesh_poll_task(void *arg) {
    (void)arg;
    // Give already-paired, unnamed lights a chance to advertise a complete name.
    mesh_lock_state();
    for (int i = 0; i < AMARAN_SLOT_COUNT && !mesh_discovery.scanning; ++i) {
        if (mesh_config.cfg.slot_paired[i] && !mesh_config.cfg.slot_name[i][0]) {
            esp_ble_mesh_ble_scan_param_t sp = {0};
            mesh_discovery.name_probe = mesh_start_name_scan(&sp) == ESP_OK;
            break;
        }
    }
    mesh_unlock_state();
    vTaskDelay(pdMS_TO_TICKS(5000));
    mesh_lock_state();
    if (mesh_discovery.name_probe && !mesh_discovery.scanning) mesh_stop_name_scan();
    mesh_discovery.name_probe = false;
    mesh_unlock_state();
    for (;;) {
        mesh_lock_state();
        amaran_pair_state_t state = mesh_pair.state;
        bool scanning = mesh_discovery.scanning;
        mesh_unlock_state();
        if (state == AMARAN_PAIR_RESTORING) {
            mesh_restore_fixture_task();
        } else if (mesh_runtime.provisioned && !amaran_pair_is_active(state)) {
            if (scanning) mesh_probe_sidus_versions_task();
            amaran_mesh_poll_all();
        }
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(scanning ? 2500 : POLL_INTERVAL_MS));
    }
}

/* ---- Public API --------------------------------------------------------- */
esp_err_t amaran_mesh_init(amaran_status_cb_t status_cb) {
    mesh_runtime.status_cb = status_cb;
    s_lock = xSemaphoreCreateMutex();
    mesh_load_cfg_nvs();
    mesh_load_nanlite_key();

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

    mesh_runtime.bt_ready = true;

    esp_ble_mesh_register_prov_callback(mesh_prov_cb);
    esp_ble_mesh_register_config_server_callback(cfg_srv_cb);
    esp_ble_mesh_register_config_client_callback(mesh_cfg_cli_cb);
    esp_ble_mesh_register_custom_model_callback(mesh_custom_model_cb);
    esp_ble_mesh_register_ble_callback(mesh_ble_scan_cb);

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
    esp_timer_create(&refresh_args, &mesh_runtime.refresh_timer);

    const esp_timer_create_args_t wd_args = {
        .callback = mesh_pair_watchdog_cb,
        .name = "amaran_pair_wd",
    };
    esp_timer_create(&wd_args, &mesh_runtime.pair_watchdog);

    const esp_timer_create_args_t pp_args = {
        .callback = mesh_post_prov_timer_cb,
        .name = "amaran_post_prov",
    };
    esp_timer_create(&pp_args, &mesh_runtime.post_prov_timer);

    if (xTaskCreatePinnedToCore(mesh_poll_task, "amaran_poll", 4096, NULL, 3, &mesh_runtime.poll_task, 0) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

bool amaran_mesh_is_ready(void) {
    return mesh_runtime.bt_ready && mesh_config.cfg.configured && mesh_runtime.provisioned;
}

void amaran_mesh_get_stats(amaran_mesh_stats_t *out) {
    if (!out) return;
    out->bt_ready       = mesh_runtime.bt_ready;
    out->configured     = mesh_config.cfg.configured;
    out->provisioned    = mesh_runtime.provisioned;
    out->local_prov     = mesh_config.cfg.local_prov;
    out->scanning       = mesh_discovery.scanning;
    out->node_addr      = mesh_config.cfg.node_addr;
    out->iv_index       = mesh_runtime.provisioned ? bt_mesh.iv_index : mesh_config.cfg.iv_index;
    out->tx_count       = mesh_runtime.tx_count;
    out->tx_err_count   = mesh_runtime.tx_err_count;
    out->rx_snoop_count = mesh_runtime.rx_snoop_count;
}

const amaran_mesh_cfg_t *amaran_mesh_get_cfg(void) {
    return &mesh_config.cfg;
}

void amaran_mesh_schedule_refresh(void) {
    if (!mesh_runtime.refresh_timer || !mesh_runtime.provisioned) return;
    esp_timer_stop(mesh_runtime.refresh_timer);
    esp_timer_start_once(mesh_runtime.refresh_timer, REFRESH_DEBOUNCE_US);
}

esp_ble_mesh_model_t *mesh_config_client(void) { return s_cfg_cli.model; }
esp_ble_mesh_model_t *mesh_vendor_model(bool nanlite) { return &s_vnd_models[nanlite ? 1 : 0]; }
