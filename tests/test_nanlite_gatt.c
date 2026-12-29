#define NANLITE_GATT_TEST
#include "../main/nanlite_gatt.c"
#include <stdio.h>

static amaran_mesh_cfg_t cfg;
static int online, offline;

const amaran_mesh_cfg_t *amaran_mesh_get_cfg(void) { return &cfg; }
uint8_t amaran_mesh_nanlite_model(uint8_t slot) { (void)slot; return NANLITE_PAVOTUBE_II_6C; }
uint8_t amaran_mesh_nanlite_addr_type(uint8_t slot) { (void)slot; return 0; }
nanlite_transport_t amaran_mesh_nanlite_transport(uint8_t slot) {
    return cfg.slot_paired[slot] ? NANLITE_TRANSPORT_UART : NANLITE_TRANSPORT_NONE;
}

static void report(uint8_t slot, const uint8_t mac[6], bool connected, const amaran_status_t *st, uint8_t param) {
    assert(!slot && !memcmp(mac, cfg.slot_mac[slot], 6));
    if (connected) {
        assert(st && st->valid && st->intensity == 500 && param == 1);
        ++online;
    } else ++offline;
}

static void event(int type, esp_ble_gattc_cb_param_t p) {
    gattc_cb(type, 4, &p);
    assert(!mutex_held);
}

static void discover(int descriptor_status) {
    event(ESP_GATTC_OPEN_EVT, (esp_ble_gattc_cb_param_t){.open.remote_bda = {1}});
    assert(by_slot(0)->state == DISCOVERING);
    event(ESP_GATTC_DIS_SRVC_CMPL_EVT, (esp_ble_gattc_cb_param_t){0});
    assert(by_slot(0)->state == SEARCHING);
    esp_ble_gattc_cb_param_t res = {.search_res = {.start_handle=12, .end_handle=17}};
    res.search_res.srvc_id.uuid = uuid128(nanlite_uart_svc_uuid128);
    event(ESP_GATTC_SEARCH_RES_EVT, res);
    event(ESP_GATTC_SEARCH_CMPL_EVT, (esp_ble_gattc_cb_param_t){0});
    assert(by_slot(0)->state == REGISTERING);
    event(ESP_GATTC_REG_FOR_NOTIFY_EVT, (esp_ble_gattc_cb_param_t){.reg_for_notify.handle=14});
    assert(by_slot(0)->state == SUBSCRIBING);
    event(ESP_GATTC_WRITE_DESCR_EVT, (esp_ble_gattc_cb_param_t){.write={.handle=15,.status=descriptor_status}});
}

int main(void) {
    assert(nanlite_gatt_init(report) == ESP_OK);
    event(ESP_GATTC_REG_EVT, (esp_ble_gattc_cb_param_t){.reg.app_id=NANLITE_GATTC_APP_ID});
    cfg.slot_paired[0] = true;
    cfg.slot_mac[0][0] = 1;
    nanlite_gatt_set_paused(true);
    manage_once();
    assert(!opens);
    nanlite_gatt_set_paused(false);
    manage_once();
    assert(opens == 1 && by_slot(0)->state == OPENING);
    discover(1);
    assert(closes == 1 && !by_slot(0) && !online && !writes);
    manage_once();
    assert(opens == 1);
    clock_ms += RETRY_MS;
    manage_once();
    assert(opens == 2);
    discover(0);
    assert(descriptor_writes == 2 && !nanlite_gatt_is_connected(0));
    assert(nanlite_gatt_send_brightness(0, 100) == ESP_ERR_INVALID_STATE);
    manage_once();
    assert(writes == 1 && sizes[0] == 17 && fragments[0][6] == NANLITE_FLAG_READ_REQ);
    esp_ble_gattc_cb_param_t ack = {.write.handle=17};
    event(ESP_GATTC_WRITE_CHAR_EVT, ack);
    uint8_t reply[] = {0xfa,0x55,0,17,1,6,2,1,1,0,50,0,0,1,0x9e,13,10};
    esp_ble_gattc_cb_param_t packet = {.notify={.handle=14,.remote_bda={1},.value_len=8,.value=reply}};
    event(ESP_GATTC_NOTIFY_EVT, packet);
    assert(!online);
    packet.notify.value += 8;
    packet.notify.value_len = 9;
    event(ESP_GATTC_NOTIFY_EVT, packet);
    assert(online == 1 && nanlite_gatt_is_connected(0));
    assert(nanlite_gatt_send_cct(0, 50, 4000, 0) == ESP_OK);
    clock_ms += 60;
    manage_once();
    assert(writes == 3 && sizes[1] == 20 && sizes[2] == 7 && !response[1] && response[2]);
    event(ESP_GATTC_WRITE_CHAR_EVT, ack);
    clock_ms += 60;
    manage_once();
    assert(writes == 3);
    event(ESP_GATTC_WRITE_CHAR_EVT, ack);
    event(ESP_GATTC_DISCONNECT_EVT, (esp_ble_gattc_cb_param_t){.disconnect.remote_bda={1}});
    assert(offline == 1 && !nanlite_gatt_is_connected(0));
    clock_ms += RETRY_MS;
    manage_once();
    assert(opens == 3);
    clock_ms += OPEN_MS;
    manage_once();
    assert(cancelled == 1 && !by_slot(0));
    nanlite_gatt_sync_slots();
    manage_once();
    assert(opens == 4);
    cfg.slot_paired[0] = false;
    nanlite_gatt_sync_slots();
    assert(cancelled == 2 && !by_slot(0) && !mutex_held);
    event(ESP_GATTC_OPEN_EVT, (esp_ble_gattc_cb_param_t){.open.remote_bda={1}});
    assert(closes == 2);
    puts("Nanlite GATT simulated lifecycle passed");
}
