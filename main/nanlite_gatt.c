#include "nanlite_gatt.h"
#include "amaran_mesh.h"
#include "fixture_model.h"

#include <string.h>
#ifdef NANLITE_GATT_TEST
#include "gatt_mock.h"
#else
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_gattc_api.h"
#include "esp_gatt_common_api.h"
#include "esp_gap_ble_api.h"
#endif

static const char *TAG = "NANLITE_GATT";

#define NANLITE_GATTC_APP_ID    0x4E

#define RETRY_MS 6000
#define OPEN_MS 15000
#define POLL_MS 12000
#define WRITE_MS 2000

// Bluedroid's registration completion carries a handle but no connection ID.
// Serialize discovery while allowing established connections to run in parallel.
typedef enum { IDLE, OPENING, DISCOVERING, SEARCHING, REGISTERING, SUBSCRIBING, READY } link_state_t;
typedef struct {
    link_state_t state;
    uint8_t slot, mac[6], seq;
    uint16_t conn, start, end, tx, rx, cccd;
    bool can_command, can_request, verified;
    uint8_t writing;
    int64_t deadline, next_poll, next_write, last_reply;
    nanlite_uart_stream_t stream;
    uint8_t pending[NANLITE_UART_MAX_FRAME_LEN];
    uint8_t pending_model;
    size_t pending_len;
    uint8_t poll_index;
} link_t;

static esp_gatt_if_t s_if = ESP_GATT_IF_NONE;
static nanlite_gatt_status_cb_t s_cb;
static SemaphoreHandle_t s_lock;
static link_t s_links[NANLITE_GATT_MAX_LINKS];
static int64_t s_retry[AMARAN_SLOT_COUNT];
static bool s_paused;
static uint8_t s_next;

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }
static void lock(void) { if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY); }
static void unlock(void) { if (s_lock) xSemaphoreGive(s_lock); }

static bool current(const link_t *l) {
    return amaran_mesh_nanlite_transport(l->slot) == NANLITE_TRANSPORT_UART &&
           !memcmp(amaran_mesh_get_cfg()->slot_mac[l->slot], l->mac, 6);
}

static link_t *by_conn(uint16_t conn) {
    for (int i = 0; i < NANLITE_GATT_MAX_LINKS; ++i)
        if (s_links[i].state >= DISCOVERING && s_links[i].conn == conn) return &s_links[i];
    return NULL;
}

static link_t *by_slot(uint8_t slot) {
    for (int i = 0; i < NANLITE_GATT_MAX_LINKS; ++i)
        if (s_links[i].state && s_links[i].slot == slot) return &s_links[i];
    return NULL;
}

static void drop(link_t *l, bool close) {
    if (l->tx) esp_ble_gattc_unregister_for_notify(s_if, l->mac, l->tx);
    if (close && l->state == OPENING) {
        esp_ble_gattc_cancel_open_params_t params = {.gattc_if = s_if};
        memcpy(params.remote_bda, l->mac, 6);
        esp_ble_gattc_cancel_open(&params);
    } else if (close) {
        esp_ble_gattc_close(s_if, l->conn); // connection zero is valid
    }
    if (l->verified && current(l) && s_cb) s_cb(l->slot, l->mac, false, NULL, 0);
    s_retry[l->slot] = now_ms() + RETRY_MS;
    *l = (link_t){0};
}

static esp_bt_uuid_t uuid128(const uint8_t bytes[16]) {
    esp_bt_uuid_t uuid = {.len = ESP_UUID_LEN_128};
    memcpy(uuid.uuid.uuid128, bytes, 16);
    return uuid;
}

static bool find_handles(link_t *l) {
    esp_gattc_char_elem_t tx, rx;
    uint16_t n = 1;
    if (!l->start || esp_ble_gattc_get_char_by_uuid(s_if, l->conn, l->start, l->end,
            uuid128(nanlite_uart_tx_uuid128), &tx, &n) != ESP_GATT_OK || !n ||
            !(tx.properties & ESP_GATT_CHAR_PROP_BIT_NOTIFY)) return false;
    n = 1;
    if (esp_ble_gattc_get_char_by_uuid(s_if, l->conn, l->start, l->end,
            uuid128(nanlite_uart_rx_uuid128), &rx, &n) != ESP_GATT_OK || !n) return false;
    l->can_command = (rx.properties & ESP_GATT_CHAR_PROP_BIT_WRITE_NR) != 0;
    l->can_request = (rx.properties & ESP_GATT_CHAR_PROP_BIT_WRITE) != 0;
    if (!l->can_command && !l->can_request) return false;
    esp_gattc_descr_elem_t desc;
    esp_bt_uuid_t cccd = {.len = ESP_UUID_LEN_16, .uuid.uuid16 = ESP_GATT_UUID_CHAR_CLIENT_CONFIG};
    n = 1;
    if (esp_ble_gattc_get_descr_by_char_handle(s_if, l->conn, tx.char_handle, cccd, &desc, &n)
            != ESP_GATT_OK || !n) return false;
    l->tx = tx.char_handle;
    l->rx = rx.char_handle;
    l->cccd = desc.handle;
    return true;
}

static const amaran_profile_t *profile(uint8_t slot) {
    return &nanlite_model_by_id(amaran_mesh_nanlite_model(slot))->profile;
}

static void notify(link_t *l, const uint8_t *data, size_t len) {
    uint8_t frame[NANLITE_UART_MAX_FRAME_LEN];
    for (size_t i = 0; i < len; ++i) {
        size_t n = nanlite_uart_stream_push(&l->stream, data[i], frame);
        amaran_status_t st = {0};
        uint8_t param;
        if (!n || !nanlite_uart_decode_frame(frame, n, profile(l->slot), &st, &param)) continue;
        l->verified = true;
        l->last_reply = now_ms();
        if (s_cb) s_cb(l->slot, l->mac, true, &st, param);
    }
}

static void gattc_cb(esp_gattc_cb_event_t event, esp_gatt_if_t iface, esp_ble_gattc_cb_param_t *p) {
    lock();
    link_t *l = NULL;
    if (event == ESP_GATTC_REG_EVT) {
        if (p->reg.app_id == NANLITE_GATTC_APP_ID && p->reg.status == ESP_GATT_OK) s_if = iface;
        else if (p->reg.app_id == NANLITE_GATTC_APP_ID) ESP_LOGE(TAG, "Registration failed %d", p->reg.status);
    } else if (s_if != ESP_GATT_IF_NONE && iface == s_if) switch (event) {
    case ESP_GATTC_OPEN_EVT: {
        for (int i = 0; i < NANLITE_GATT_MAX_LINKS; ++i)
            if (s_links[i].state == OPENING && !memcmp(s_links[i].mac, p->open.remote_bda, 6)) l = &s_links[i];
        if (!l) {
            if (p->open.status == ESP_GATT_OK && !by_conn(p->open.conn_id)) esp_ble_gattc_close(s_if, p->open.conn_id);
            break;
        }
        if (p->open.status != ESP_GATT_OK) { drop(l, false); break; }
        l->conn = p->open.conn_id;
        l->state = DISCOVERING;
        l->deadline = now_ms() + OPEN_MS;
        if (!current(l)) drop(l, true);
        break;
    }
    case ESP_GATTC_DIS_SRVC_CMPL_EVT: {
        // IDF 6.1.1 searches the local service cache. Wait for discovery to
        // populate it before filtering for the UART service.
        l = by_conn(p->dis_srvc_cmpl.conn_id);
        if (!l || l->state != DISCOVERING) break;
        esp_bt_uuid_t svc = uuid128(nanlite_uart_svc_uuid128);
        if (p->dis_srvc_cmpl.status != ESP_GATT_OK || !current(l) ||
            esp_ble_gattc_search_service(s_if, l->conn, &svc) != ESP_OK) drop(l, true);
        else l->state = SEARCHING;
        break;
    }
    case ESP_GATTC_SEARCH_RES_EVT:
        l = by_conn(p->search_res.conn_id);
        if (l && l->state == SEARCHING && p->search_res.srvc_id.uuid.len == ESP_UUID_LEN_128 &&
            !memcmp(p->search_res.srvc_id.uuid.uuid.uuid128, nanlite_uart_svc_uuid128, 16)) {
            l->start = p->search_res.start_handle;
            l->end = p->search_res.end_handle;
        }
        break;
    case ESP_GATTC_SEARCH_CMPL_EVT:
        l = by_conn(p->search_cmpl.conn_id);
        if (!l || l->state != SEARCHING) break;
        if (p->search_cmpl.status != ESP_GATT_OK || !find_handles(l) ||
            esp_ble_gattc_register_for_notify(s_if, l->mac, l->tx) != ESP_OK) {
            ESP_LOGW(TAG, "UART discovery failed slot=%u", l->slot);
            drop(l, true);
        } else l->state = REGISTERING;
        break;
    case ESP_GATTC_REG_FOR_NOTIFY_EVT: {
        for (int i = 0; i < NANLITE_GATT_MAX_LINKS; ++i)
            if (s_links[i].state == REGISTERING && s_links[i].tx == p->reg_for_notify.handle) l = &s_links[i];
        if (!l) break;
        uint8_t enable[] = {1, 0};
        if (p->reg_for_notify.status != ESP_GATT_OK ||
            esp_ble_gattc_write_char_descr(s_if, l->conn, l->cccd, sizeof(enable), enable,
                    ESP_GATT_WRITE_TYPE_RSP, ESP_GATT_AUTH_REQ_NONE) != ESP_OK) drop(l, true);
        else l->state = SUBSCRIBING;
        break;
    }
    case ESP_GATTC_WRITE_DESCR_EVT:
        l = by_conn(p->write.conn_id);
        if (!l || l->state != SUBSCRIBING || p->write.handle != l->cccd) break;
        if (p->write.status != ESP_GATT_OK) drop(l, true);
        else {
            l->state = READY;
            l->last_reply = now_ms();
            // No application writes until a valid read response is received.
        }
        break;
    case ESP_GATTC_WRITE_CHAR_EVT:
        l = by_conn(p->write.conn_id);
        if (l && l->state == READY && l->rx == p->write.handle) {
            if (p->write.status != ESP_GATT_OK) drop(l, true);
            else if (l->writing) --l->writing;
        }
        break;
    case ESP_GATTC_NOTIFY_EVT:
        l = by_conn(p->notify.conn_id);
        if (l && l->state == READY && current(l) && p->notify.handle == l->tx &&
            p->notify.value && !memcmp(l->mac, p->notify.remote_bda, 6))
            notify(l, p->notify.value, p->notify.value_len);
        break;
    case ESP_GATTC_CLOSE_EVT:
        l = by_conn(p->close.conn_id);
        if (l && !memcmp(l->mac, p->close.remote_bda, 6)) drop(l, false);
        break;
    case ESP_GATTC_DISCONNECT_EVT:
        l = by_conn(p->disconnect.conn_id);
        if (l && !memcmp(l->mac, p->disconnect.remote_bda, 6)) drop(l, false);
        break;
    default: break;
    }
    unlock();
}

// Only this worker submits frames. Keep the two fragments adjacent and wait
// for write completion before starting another packet on the same link.
static void pump(link_t *l, int64_t now) {
    if (now - l->last_reply > MESH_OFFLINE_MS || (l->writing && now >= l->deadline)) {
        drop(l, true);
        return;
    }
    if (l->writing || now < l->next_write) return;
    uint8_t poll[17];
    uint8_t *buf = l->pending;
    if (l->pending_model != amaran_mesh_nanlite_model(l->slot)) l->pending_len = 0;
    size_t len = l->pending_len;
    if (!len) {
        if (now < l->next_poll) return;
        const amaran_profile_t *p = profile(l->slot);
        const uint8_t opts[] = {NANLITE_OPT_BRIGHTNESS, NANLITE_OPT_CCT, NANLITE_OPT_GM,
                                NANLITE_OPT_HUE, NANLITE_OPT_SAT};
        while (l->poll_index < sizeof(opts)) {
            uint8_t opt = opts[l->poll_index++];
            if (opt == NANLITE_OPT_CCT && p->min_k == p->max_k) continue;
            if (opt == NANLITE_OPT_GM && p->gm == GM_NONE) continue;
            if (opt >= NANLITE_OPT_HUE && p->kind != AMARAN_KIND_RGB_CCT) continue;
            len = nanlite_uart_read_param(++l->seq, opt, poll, sizeof(poll));
            buf = poll;
            break;
        }
        if (l->poll_index >= sizeof(opts)) {
            l->poll_index = 0;
            l->next_poll = now + POLL_MS;
        }
        if (!len) return;
    }
    l->pending_len = 0;
    for (size_t off = 0; off < len; off += NANLITE_UART_BLE_CHUNK_MAX) {
        size_t n = len - off;
        if (n > NANLITE_UART_BLE_CHUNK_MAX) n = NANLITE_UART_BLE_CHUNK_MAX;
        bool rsp = !l->can_command || (off + n == len && l->can_request);
        if (esp_ble_gattc_write_char(s_if, l->conn, l->rx, n, buf + off,
                rsp ? ESP_GATT_WRITE_TYPE_RSP : ESP_GATT_WRITE_TYPE_NO_RSP,
                ESP_GATT_AUTH_REQ_NONE) != ESP_OK) {
            drop(l, true);
            return;
        }
        ++l->writing;
    }
    l->deadline = now + WRITE_MS;
    l->next_write = now + 60;
}

static void manage_once(void) {
    lock();
    int64_t now = now_ms();
    bool busy = s_paused || s_if == ESP_GATT_IF_NONE;
    link_t *free_link = NULL;
    for (int i = 0; i < NANLITE_GATT_MAX_LINKS; ++i) {
        link_t *l = &s_links[i];
        if (l->state && (!current(l) || (l->state != READY && now >= l->deadline))) drop(l, true);
        if (l->state == READY) pump(l, now);
        else if (l->state) busy = true;
        else free_link = l;
    }
    if (free_link && !busy) {
        for (int i = 0; i < AMARAN_SLOT_COUNT; ++i) {
            uint8_t slot = (s_next + i) % AMARAN_SLOT_COUNT;
            if (now < s_retry[slot] || by_slot(slot) ||
                amaran_mesh_nanlite_transport(slot) != NANLITE_TRANSPORT_UART) continue;
            s_next = (slot + 1) % AMARAN_SLOT_COUNT;
            link_t *l = free_link;
            *l = (link_t){.state = OPENING, .slot = slot, .deadline = now + OPEN_MS};
            memcpy(l->mac, amaran_mesh_get_cfg()->slot_mac[slot], 6);
            if (esp_ble_gattc_open(s_if, l->mac, amaran_mesh_nanlite_addr_type(slot), true) != ESP_OK)
                drop(l, false);
            break;
        }
    }
    unlock();
}

static void manage_task(void *arg) {
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(30));
        manage_once();
    }
}

esp_err_t nanlite_gatt_init(nanlite_gatt_status_cb_t cb) {
    if (s_lock) return ESP_ERR_INVALID_STATE;
    s_cb = cb;
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return ESP_ERR_NO_MEM;
    esp_err_t err = esp_ble_gattc_register_callback(gattc_cb);
    if (err != ESP_OK) return err;
    err = esp_ble_gattc_app_register(NANLITE_GATTC_APP_ID);
    if (err != ESP_OK) return err;
    return xTaskCreatePinnedToCore(manage_task, "nanlite_gatt", 4096, NULL, 3, NULL, 0) == pdPASS
           ? ESP_OK : ESP_ERR_NO_MEM;
}

void nanlite_gatt_set_paused(bool paused) {
    lock();
    s_paused = paused;
    unlock();
}

void nanlite_gatt_sync_slots(void) {
    lock();
    for (int i = 0; i < NANLITE_GATT_MAX_LINKS; ++i)
        if (s_links[i].state && !current(&s_links[i])) drop(&s_links[i], true);
    memset(s_retry, 0, sizeof(s_retry));
    unlock();
}

bool nanlite_gatt_is_connected(uint8_t slot) {
    lock();
    link_t *l = by_slot(slot);
    bool ok = l && l->verified && current(l);
    unlock();
    return ok;
}

typedef enum { DIM, CCT, HSI } command_t;

static esp_err_t queue_frame(uint8_t slot, command_t cmd, uint8_t pct, uint16_t value, int extra) {
    lock();
    link_t *l = by_slot(slot);
    if (!l || !l->verified || !current(l)) { unlock(); return ESP_ERR_INVALID_STATE; }
    const amaran_profile_t *p = profile(slot);
    uint8_t *buf = l->pending;
    size_t cap = sizeof(l->pending);
    if (cmd == HSI && p->kind != AMARAN_KIND_RGB_CCT) { unlock(); return ESP_ERR_NOT_SUPPORTED; }
    l->pending_model = amaran_mesh_nanlite_model(slot);
    if (cmd == HSI) l->pending_len = nanlite_uart_mode_hsi(++l->seq, pct, value, extra, buf, cap);
    else if (cmd == CCT && p->kind != AMARAN_KIND_UNKNOWN && p->min_k != p->max_k)
        l->pending_len = nanlite_uart_mode_cct(++l->seq, p, pct, value, extra, buf, cap);
    else l->pending_len = nanlite_uart_brightness(++l->seq, pct, buf, cap);
    unlock();
    return ESP_OK;
}

esp_err_t nanlite_gatt_send_brightness(uint8_t slot, uint8_t pct) {
    return queue_frame(slot, DIM, pct, 0, 0);
}

esp_err_t nanlite_gatt_send_power(uint8_t slot, bool on, uint8_t restore_pct) {
    return nanlite_gatt_send_brightness(slot, on ? restore_pct : 0);
}

esp_err_t nanlite_gatt_send_cct(uint8_t slot, uint8_t pct, uint16_t kelvin, int gm) {
    return queue_frame(slot, CCT, pct, kelvin, gm);
}

esp_err_t nanlite_gatt_send_hsi(uint8_t slot, uint8_t pct, uint16_t hue_deg, uint8_t sat_pct) {
    return queue_frame(slot, HSI, pct, hue_deg, sat_pct);
}

esp_err_t nanlite_gatt_poll_slot(uint8_t slot) {
    lock();
    link_t *l = by_slot(slot);
    bool ready = l && l->state == READY;
    if (ready) { l->poll_index = 0; l->next_poll = 0; }
    unlock();
    return ready ? ESP_OK : ESP_ERR_INVALID_STATE;
}

void nanlite_gatt_poll_all(void) {
    nanlite_gatt_sync_slots();
    for (uint8_t s = 0; s < AMARAN_SLOT_COUNT; ++s) nanlite_gatt_poll_slot(s);
}
