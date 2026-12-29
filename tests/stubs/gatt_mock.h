#pragma once
#include <assert.h>

typedef int esp_gatt_if_t;
typedef int esp_gattc_cb_event_t;
typedef int SemaphoreHandle_t;
typedef struct {
    int len;
    union { uint8_t uuid128[16]; uint16_t uuid16; } uuid;
} esp_bt_uuid_t;
typedef struct { uint16_t char_handle, properties; } esp_gattc_char_elem_t;
typedef struct { uint16_t handle; } esp_gattc_descr_elem_t;
typedef struct { int gattc_if; uint8_t remote_bda[6]; } esp_ble_gattc_cancel_open_params_t;
typedef union {
    struct { int status, app_id; } reg;
    struct { int status; uint16_t conn_id; uint8_t remote_bda[6]; } open, close, disconnect;
    struct { uint16_t conn_id, start_handle, end_handle; struct { esp_bt_uuid_t uuid; } srvc_id; } search_res;
    struct { uint16_t conn_id, handle; int status; } search_cmpl, dis_srvc_cmpl, reg_for_notify, write;
    struct { uint16_t conn_id, handle, value_len; uint8_t remote_bda[6], *value; } notify;
} esp_ble_gattc_cb_param_t;

enum {
    ESP_GATTC_REG_EVT, ESP_GATTC_OPEN_EVT, ESP_GATTC_DIS_SRVC_CMPL_EVT, ESP_GATTC_SEARCH_RES_EVT,
    ESP_GATTC_SEARCH_CMPL_EVT, ESP_GATTC_REG_FOR_NOTIFY_EVT, ESP_GATTC_WRITE_DESCR_EVT,
    ESP_GATTC_WRITE_CHAR_EVT, ESP_GATTC_NOTIFY_EVT, ESP_GATTC_CLOSE_EVT, ESP_GATTC_DISCONNECT_EVT,
    ESP_GATT_IF_NONE = 255, ESP_GATT_OK = 0, ESP_UUID_LEN_16 = 2, ESP_UUID_LEN_128 = 16,
    ESP_GATT_CHAR_PROP_BIT_NOTIFY = 1, ESP_GATT_CHAR_PROP_BIT_WRITE = 2,
    ESP_GATT_CHAR_PROP_BIT_WRITE_NR = 4, ESP_GATT_UUID_CHAR_CLIENT_CONFIG = 0x2902,
    ESP_GATT_WRITE_TYPE_RSP = 1, ESP_GATT_WRITE_TYPE_NO_RSP = 0, pdPASS = 1
};

static int64_t clock_ms;
static int mutex_held, opens, closes, cancelled, writes, descriptor_writes;
static uint8_t fragments[8][20], sizes[8], response[8];
#define esp_timer_get_time() (clock_ms * 1000)
#define ESP_LOGW(tag, ...) ((void)(tag))
#define ESP_LOGE(tag, ...) ((void)(tag))
#define xSemaphoreTake(lock, wait) do { assert(!mutex_held); ++mutex_held; } while (0)
#define xSemaphoreGive(lock) do { --mutex_held; assert(!mutex_held); } while (0)
#define xSemaphoreCreateMutex() 1
#define xTaskCreatePinnedToCore(fn, ...) ((void)(fn), pdPASS)
#define vTaskDelay(t) ((void)0)
#define esp_ble_gattc_open(...) (++opens, ESP_OK)
static esp_err_t esp_ble_gattc_close(esp_gatt_if_t iface, uint16_t conn) {
    (void)iface;
    (void)conn;
    ++closes;
    return ESP_OK;
}
static esp_err_t esp_ble_gattc_cancel_open(const esp_ble_gattc_cancel_open_params_t *params) {
    assert(params != NULL);
    ++cancelled;
    return ESP_OK;
}
#define esp_ble_gattc_register_callback(fn) ((void)(fn), ESP_OK)
#define esp_ble_gattc_app_register(...) ESP_OK
#define esp_ble_gattc_unregister_for_notify(...) ((void)0)
#define esp_ble_gattc_register_for_notify(...) ESP_OK
#define esp_ble_gattc_search_service(i, c, svc) ((void)(svc), ESP_OK)
#define esp_ble_gattc_get_descr_by_char_handle(i,c,t,u,d,n) ((void)(u), (d)->handle = 15, ESP_GATT_OK)
#define esp_ble_gattc_write_char_descr(i,c,h,n,data,...) ((void)(data), ++descriptor_writes, ESP_OK)
#define esp_ble_gattc_get_char_by_uuid(i,c,a,b,uuid,out,n) mock_find(uuid, out)
#define esp_ble_gattc_write_char(i,c,h,n,data,r,auth) mock_write(n,data,r)

static int mock_find(esp_bt_uuid_t id, esp_gattc_char_elem_t *out) {
    bool tx = !memcmp(id.uuid.uuid128, nanlite_uart_tx_uuid128, 16);
    assert(tx || !memcmp(id.uuid.uuid128, nanlite_uart_rx_uuid128, 16));
    out->char_handle = tx ? 14 : 17;
    out->properties = tx ? ESP_GATT_CHAR_PROP_BIT_NOTIFY :
        ESP_GATT_CHAR_PROP_BIT_WRITE | ESP_GATT_CHAR_PROP_BIT_WRITE_NR;
    return ESP_OK;
}

static int mock_write(size_t n, const uint8_t *data, int rsp) {
    assert(writes < 8 && n <= 20);
    memcpy(fragments[writes], data, n);
    sizes[writes] = n;
    response[writes++] = rsp;
    return ESP_OK;
}
