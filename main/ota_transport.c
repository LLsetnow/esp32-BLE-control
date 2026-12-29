#include "ota_transport.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_bt_device.h"
#include "esp_gap_ble_api.h"
#include "esp_gatts_api.h"
#include "esp_gatt_common_api.h"
#include "esp_check.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include <stdio.h>
#include <string.h>

#define TAG "OTA_BLE"
// 78c90a01-f69a-4783-b612-f7c0350180e7, little endian on air.
#define UUID_BYTES(id) 0xe7,0x80,0x01,0x35,0xc0,0xf7,0x12,0xb6,0x83,0x47,0x9a,0xf6,id,0x0a,0xc9,0x78
static uint8_t service_uuid[] = {UUID_BYTES(1)};
static esp_bt_uuid_t write_uuid = {.len = ESP_UUID_LEN_128, .uuid.uuid128 = {UUID_BYTES(2)}};
static esp_ble_adv_params_t advertising = {
    .adv_int_min = 0x40, .adv_int_max = 0x80, .adv_type = ADV_TYPE_IND,
    .own_addr_type = BLE_ADDR_TYPE_PUBLIC, .channel_map = ADV_CHNL_ALL,
    .adv_filter_policy = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY,
};
static QueueHandle_t requests;
static esp_gatt_if_t interface;
static uint16_t handle;
static _Atomic bool failed, disconnected;
static char name[12];

const char *ota_transport_name(void) { return name; }
bool ota_transport_failed(void) { return failed || disconnected; }

bool ota_transport_receive(ota_request_t *request) {
    return xQueueReceive(requests, request, pdMS_TO_TICKS(100)) == pdTRUE;
}

esp_err_t ota_transport_ack(const ota_request_t *request, bool accepted) {
    return esp_ble_gatts_send_response(interface, request->conn, request->transaction,
                                       accepted ? ESP_GATT_OK : ESP_GATT_ERROR, NULL);
}

static void gap(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *p) {
    if (event == ESP_GAP_BLE_ADV_DATA_SET_COMPLETE_EVT) {
        if (p->adv_data_cmpl.status != ESP_BT_STATUS_SUCCESS ||
            esp_ble_gap_start_advertising(&advertising) != ESP_OK) failed = true;
    } else if (event == ESP_GAP_BLE_ADV_START_COMPLETE_EVT &&
               p->adv_start_cmpl.status != ESP_BT_STATUS_SUCCESS) failed = true;
    else if (event == ESP_GAP_BLE_ADV_START_COMPLETE_EVT) ESP_LOGI(TAG, "Advertising OTA service");
}

static void gatts(esp_gatts_cb_event_t event, esp_gatt_if_t iface, esp_ble_gatts_cb_param_t *p) {
    switch (event) {
    case ESP_GATTS_REG_EVT: {
        interface = iface;
        esp_gatt_srvc_id_t id = {.is_primary = true, .id.uuid.len = ESP_UUID_LEN_128};
        memcpy(id.id.uuid.uuid.uuid128, service_uuid, sizeof(service_uuid));
        if (p->reg.status != ESP_GATT_OK || esp_ble_gatts_create_service(iface, &id, 4) != ESP_OK)
            failed = true;
        break;
    }
    case ESP_GATTS_CREATE_EVT: {
        esp_attr_control_t ctl = {.auto_rsp = ESP_GATT_RSP_BY_APP};
        esp_attr_value_t val = {.attr_max_len = OTA_FRAME_BYTES};
        if (p->create.status != ESP_GATT_OK ||
            esp_ble_gatts_add_char(p->create.service_handle, &write_uuid, ESP_GATT_PERM_WRITE,
                                   ESP_GATT_CHAR_PROP_BIT_WRITE, &val, &ctl) != ESP_OK) failed = true;
        break;
    }
    case ESP_GATTS_ADD_CHAR_EVT:
        handle = p->add_char.attr_handle;
        if (p->add_char.status != ESP_GATT_OK ||
            esp_ble_gatts_start_service(p->add_char.service_handle) != ESP_OK) failed = true;
        break;
    case ESP_GATTS_START_EVT: {
        esp_ble_adv_data_t adv = {
            .include_name = true, .service_uuid_len = sizeof(service_uuid),
            .p_service_uuid = service_uuid,
            .flag = ESP_BLE_ADV_FLAG_GEN_DISC | ESP_BLE_ADV_FLAG_BREDR_NOT_SPT,
        };
        if (p->start.status != ESP_GATT_OK || esp_ble_gap_config_adv_data(&adv) != ESP_OK) failed = true;
        break;
    }
    case ESP_GATTS_CONNECT_EVT: {
        // Request a shorter interval for acknowledged writes. The central
        // can keep its original interval without changing the protocol.
        esp_ble_conn_update_params_t params = {
            .min_int = 12, .max_int = 24, .latency = 0, .timeout = 400,
        };
        memcpy(params.bda, p->connect.remote_bda, sizeof(params.bda));
        esp_ble_gap_update_conn_params(&params);
        break;
    }
    case ESP_GATTS_WRITE_EVT: {
        if (!p->write.need_rsp) break;
        ota_request_t r = {.conn = p->write.conn_id, .transaction = p->write.trans_id, .len = p->write.len};
        if (p->write.handle == handle && !p->write.is_prep && !p->write.offset &&
            r.len && r.len <= sizeof(r.data)) {
            memcpy(r.data, p->write.value, r.len);
            if (xQueueSend(requests, &r, 0) == pdTRUE) break;
        }
        ota_transport_ack(&r, false);
        break;
    }
    case ESP_GATTS_DISCONNECT_EVT:
        disconnected = true; // Single central per boot. Never resume across connections.
        break;
    default: break;
    }
}

esp_err_t ota_transport_start(void) {
    requests = xQueueCreate(1, sizeof(ota_request_t));
    if (!requests) return ESP_ERR_NO_MEM;
    esp_bt_controller_config_t cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_bt_controller_init(&cfg), TAG, "controller");
    ESP_RETURN_ON_ERROR(esp_bt_controller_enable(ESP_BT_MODE_BLE), TAG, "BLE");
    ESP_RETURN_ON_ERROR(esp_bluedroid_init(), TAG, "host");
    ESP_RETURN_ON_ERROR(esp_bluedroid_enable(), TAG, "enable");
    const uint8_t *mac = esp_bt_dev_get_address();
    if (!mac) return ESP_FAIL;
    snprintf(name, sizeof(name), "LC-%02X%02X", mac[4], mac[5]);
    ESP_RETURN_ON_ERROR(esp_ble_gap_set_device_name(name), TAG, "name");
    ESP_RETURN_ON_ERROR(esp_ble_gap_register_callback(gap), TAG, "GAP");
    ESP_RETURN_ON_ERROR(esp_ble_gatts_register_callback(gatts), TAG, "GATT");
    ESP_RETURN_ON_ERROR(esp_ble_gatt_set_local_mtu(517), TAG, "MTU");
    return esp_ble_gatts_app_register(0);
}
