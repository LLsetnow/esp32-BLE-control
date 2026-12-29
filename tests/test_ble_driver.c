#define BLE_DRIVER_TEST
#include "../main/ble_mock_driver.c"

console_state_t g_console;
const ad200_step_t k_ad200_steps[AD200_STEP_COUNT] = {0};
static unsigned sends;
static uint8_t last_level;
static bool fail_restore;

static esp_err_t record(uint8_t level) {
    ++sends;
    last_level = level;
    return fail_restore && sends == 2 ? ESP_ERR_INVALID_STATE : ESP_OK;
}
bool amaran_mesh_is_ready(void) { return true; }
void amaran_mesh_get_stats(amaran_mesh_stats_t *s) { *s = (amaran_mesh_stats_t){0}; }
void amaran_mesh_get_pair_status(amaran_pair_status_t *p) { *p = (amaran_pair_status_t){0}; }
bool amaran_mesh_confirm_color(uint8_t i, uint16_t addr) { (void)i; (void)addr; return false; }
void amaran_mesh_poll_all(void) {}
void nanlite_gatt_poll_all(void) {}
void ui_console_notify_remote_state(void) {}
bool nanlite_gatt_is_connected(uint8_t slot) { return g_console.fixtures[slot].connected; }
esp_err_t mesh_remember_godox_power(uint8_t slot, uint16_t addr, bool on) {
    (void)slot; (void)addr; (void)on; return ESP_OK;
}
esp_err_t amaran_mesh_send_brightness(uint16_t addr, uint8_t pct) {
    (void)addr; return record(pct);
}
esp_err_t amaran_mesh_send_onoff(uint16_t addr, bool on) {
    (void)addr; return record(on ? 100 : 0);
}
esp_err_t amaran_mesh_send_cct(uint16_t addr, uint16_t k, uint8_t pct, int gm) {
    (void)addr; (void)k; (void)gm; return record(pct);
}
esp_err_t amaran_mesh_send_hsi(uint16_t addr, uint16_t hue, uint8_t sat, uint8_t pct) {
    (void)addr; (void)hue; (void)sat; return record(pct);
}
esp_err_t nanlite_gatt_send_brightness(uint8_t slot, uint8_t pct) {
    (void)slot; return record(pct);
}
esp_err_t nanlite_gatt_send_power(uint8_t slot, bool on, uint8_t pct) {
    (void)slot; return record(on ? pct : 0);
}
esp_err_t nanlite_gatt_send_cct(uint8_t slot, uint8_t pct, uint16_t k, int gm) {
    return amaran_mesh_send_cct(slot, k, pct, gm);
}
esp_err_t nanlite_gatt_send_hsi(uint8_t slot, uint8_t pct, uint16_t hue, uint8_t sat) {
    return amaran_mesh_send_hsi(slot, hue, sat, pct);
}
int console_model_find_by_mesh_addr(uint16_t addr) { return addr == 2 ? 0 : -1; }
const amaran_profile_t *fixture_profile(const fixture_t *f) { return amaran_profile(f->model); }
amaran_gm_scale_t fixture_gm_scale(const fixture_t *f) { return fixture_profile(f)->gm; }
void fixture_limit_color(fixture_t *f) { (void)f; }
uint8_t fixture_get_effective_intensity(const fixture_t *f) {
    return (f->intensity * g_console.master_dimmer + 50) / 100;
}

static fixture_t *setup(fixture_proto_t proto) {
    clock_ms += 2000;
    sends = 0;
    g_console = (console_state_t){.master_dimmer = 100};
    fixture_t *f = &g_console.fixtures[0];
    *f = (fixture_t){.proto=proto, .mesh_addr=2, .model=AMARAN_ACE_25C, .paired=true,
                     .on=true, .intensity=80, .cct=5600, .connected=true, .last_seen_ms=clock_ms};
    return f;
}

static void test_feedback(void) {
    fixture_t *f = setup(PROTO_AMARAN_MESH);
    g_console.master_dimmer = 50;
    amaran_status_t st = {.valid=true, .intensity=400, .on=true, .cct_kelvin=4500};
    ble_driver_on_amaran_status(2, -50, &st);
    assert(f->intensity == 80 && f->cct == 4500 && fixture_get_effective_intensity(f) == 40);
    g_console.master_dimmer = 100;
    g_console.blackout = true;
    st.on = false;
    st.intensity = 0;
    st.cct_kelvin = 3200;
    clock_ms += 5000;
    ble_driver_on_amaran_status(2, -45, &st);
    assert(f->last_seen_ms == clock_ms && f->rssi == -45);
    assert(f->on && f->intensity == 80 && f->cct == 4500);
    g_console.blackout = false;
    ble_driver_on_amaran_status(2, -45, &st);
    assert(!f->on && f->intensity == 0 && f->cct == 3200);
}

static void dispatch_command(void) {
    ble_msg_t msg;
    assert(xQueueReceive(s_queue, &msg, 0) == pdTRUE);
    dispatch_ble_msg(&msg);
}

static void test_dispatch(fixture_proto_t proto) {
    fixture_t *f = setup(proto);
    for (int i = 1; i <= 90; ++i) {
        f->intensity = i;
        ble_mock_emit_fixture(f, "edit", BLE_UPDATE_COALESCED);
    }
    assert(!queued);
    dispatch_pending();
    assert(sends == 1 && last_level == 90);
    f->intensity = 70;
    ble_mock_emit_fixture(f, "edit", BLE_UPDATE_COALESCED);
    clock_ms += BLE_THROTTLE_MS - 1;
    dispatch_pending();
    assert(sends == 1);
    f->on = false;
    ble_emit_power(f);
    dispatch_command();
    ++clock_ms;
    dispatch_pending();
    assert(sends == 2 && last_level == 0);

    f->on = true;
    ble_mock_emit_fixture(f, "old", BLE_UPDATE_COALESCED);
    f->intensity = 30;
    ble_mock_emit_fixture(f, "new", BLE_UPDATE_IMMEDIATE);
    dispatch_command();
    dispatch_pending();
    assert(sends == 3 && last_level == 30);

    ble_mock_emit_fixture(f, "old", BLE_UPDATE_COALESCED);
    if (proto == PROTO_NANLITE_UART) ++f->nanlite_mac[0];
    else ++f->mesh_addr;
    clock_ms += BLE_THROTTLE_MS;
    dispatch_pending();
    assert(sends == 3);
    ble_mock_emit_fixture(f, "offline", BLE_UPDATE_COALESCED);
    f->connected = false;
    clock_ms += BLE_THROTTLE_MS;
    dispatch_pending();
    assert(sends == 3);
}

static void test_global_edits(void) {
    fixture_t *f = setup(PROTO_AMARAN_MESH);
    amaran_status_t st = {.valid=true, .on=true, .intensity=800, .cct_kelvin=5600};
    ble_driver_on_amaran_status(2, -50, &st);
    assert(ble_driver_can_test_pulse(0));
    g_console.master_dimmer = 50;
    ble_mock_emit_master(50, false);
    dispatch_pending();
    assert(sends == 1 && last_level == 40);
    clock_ms += 2000;
    st.intensity = 400;
    g_console.master_dimmer = 100;
    ble_mock_emit_master(100, true);
    ble_driver_on_amaran_status(2, -50, &st);
    assert(f->intensity == 80 && !ble_driver_can_test_pulse(0));
    dispatch_command();
    assert(sends == 2 && last_level == 80);

    ble_mock_emit_fixture(f, "edit", BLE_UPDATE_COALESCED);
    ble_mock_emit_master(100, false);
    g_console.blackout = true;
    ble_mock_emit_blackout(true);
    dispatch_command();
    dispatch_pending();
    assert(sends == 3 && last_level == 0);
    clock_ms += 5000;
    st.on = false;
    ble_driver_on_amaran_status(2, -55, &st);
    g_console.blackout = false;
    ble_mock_emit_blackout(false);
    ble_driver_on_amaran_status(2, -55, &st);
    dispatch_command();
    assert(f->on && f->intensity == 80 && sends == 4 && last_level == 100);
}

static void change_on_retry(int ms) {
    if (ms == 100) g_console.fixtures[0].on = false;
}

static void test_pulse(void) {
    amaran_status_t st = {.valid=true, .intensity=800, .on=true, .cct_kelvin=5600};
    fixture_t *f = setup(PROTO_AMARAN_MESH);
    ble_driver_on_amaran_status(2, -45, &st);
    assert(ble_driver_can_test_pulse(0));
    f->cct = 4500;
    assert(!ble_driver_can_test_pulse(0));
    f->cct = 5600;
    fail_restore = true;
    on_delay = change_on_retry;
    ble_test_pulse_result_t result = ble_driver_test_pulse(0);
    assert(!strcmp(result.status, "state_changed") && !result.restore_sent && sends == 2);
    assert(!ble_driver_can_test_pulse(0));
    on_delay = NULL;
    setup(PROTO_AMARAN_MESH);
    ble_driver_on_amaran_status(2, -45, &st);
    result = ble_driver_test_pulse(0);
    assert(!strcmp(result.status, "sent") && result.restore_sent && sends == 3 && last_level == 80);
}

int main(void) {
    ble_mock_driver_start();
    test_feedback();
    test_dispatch(PROTO_AMARAN_MESH);
    test_dispatch(PROTO_NANLITE_MESH);
    test_dispatch(PROTO_NANLITE_UART);
    test_dispatch(PROTO_GODOX_MESH);
    test_global_edits();
    test_pulse();
    puts("BLE driver feedback and dispatch passed");
}
