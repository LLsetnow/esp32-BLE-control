#define BLE_DRIVER_TEST
#include "../main/ble_mock_driver.c"
#include "../main/fixture_state.c"
#include "../main/scene_fade.c"

console_state_t g_console;
const ad200_step_t k_ad200_steps[AD200_STEP_COUNT] = {0};
static unsigned sends;
static uint8_t last_level;
static bool fail_restore, scanning, fail_frame;
static amaran_status_t last_frame;
static unsigned fx_sends[FIXTURE_COUNT];

esp_err_t amaran_mesh_send_fx_frame(uint8_t slot, uint16_t addr, uint8_t frame[10]) {
    assert(!ui_locked && !s_feedback_lock && !s_slot_lock);
    assert(addr == g_console.fixtures[slot].mesh_addr);
    assert(amaran_telink_decode_status(frame, &last_frame));
    if (fail_frame) return ESP_ERR_INVALID_STATE;
    ++fx_sends[slot];
    return ESP_OK;
}

static esp_err_t record(uint8_t level) {
    assert(!ui_locked && !s_feedback_lock && !s_slot_lock);
    ++sends;
    last_level = level;
    return fail_restore && sends == 2 ? ESP_ERR_INVALID_STATE : ESP_OK;
}
bool amaran_mesh_is_ready(void) { return true; }
void amaran_mesh_get_stats(amaran_mesh_stats_t *s) { *s = (amaran_mesh_stats_t){.scanning=scanning}; }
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
    fixture_state_drain();
    assert(f->intensity == 80 && f->cct == 4500 && fixture_get_effective_intensity(f) == 40);
    g_console.master_dimmer = 100;
    g_console.blackout = true;
    st.on = false;
    st.intensity = 0;
    st.cct_kelvin = 3200;
    clock_ms += 5000;
    ble_driver_on_amaran_status(2, -45, &st);
    fixture_state_drain();
    assert(f->last_seen_ms == clock_ms && f->rssi == -45);
    assert(f->on && f->intensity == 80 && f->cct == 4500);
    g_console.blackout = false;
    ble_driver_on_amaran_status(2, -45, &st);
    fixture_state_drain();
    assert(!f->on && f->intensity == 0 && f->cct == 3200);
}

static void test_buffered_feedback(void) {
    fixture_t *f = setup(PROTO_AMARAN_MESH);
    amaran_status_t st = {.valid=true, .intensity=400, .on=true, .cct_kelvin=4500};
    int64_t received = clock_ms;
    ui_locked = true; // Producers cannot wait for the UI, even when it is busy.
    ble_driver_on_amaran_status(2, -50, &st);
    st.intensity = 700;
    assert(f->intensity == 80);
    clock_ms += 100;
    fixture_state_drain();
    assert(f->intensity == 40 && f->last_seen_ms == received);
    ui_locked = false;
    fixture_view_t view;
    assert(fixture_state_selected(&view) && view.fresh_level);
    ble_driver_on_amaran_status(2, -55, &st);
    f->intensity = 95;
    fixture_state_mark_edit(0);
    clock_ms += LOCAL_GRACE_MS + 1;
    fixture_state_drain();
    assert(f->intensity == 95 && view.fixture.intensity == 40 && f->rssi == -55);
    assert(!ble_driver_can_test_pulse(0));
    ble_driver_on_amaran_status(2, -60, &st);
    fixture_state_invalidate(0);
    fixture_state_drain();
    assert(f->rssi == -55 && f->intensity == 95);
    for (int i = 0; i < FEEDBACK_CAPACITY + 3; ++i) {
        st.intensity = 10 * i;
        ble_driver_on_amaran_status(2, -45, &st);
    }
    fixture_state_drain();
    assert(fixture_state_read(0, &view) && view.feedback_drops == 3);
    assert(view.fixture.intensity == FEEDBACK_CAPACITY + 2);
    fixture_overview_t overview;
    assert(fixture_state_overview(&overview) && overview.paired_count == 1 && overview.online_mask == 1);
    ui_busy = true;
    assert(!fixture_state_read(0, &view) && !ble_driver_can_test_pulse(0));
    ui_busy = false;
    assert(!fixture_state_read(FIXTURE_COUNT, &view));

    f = setup(PROTO_NANLITE_UART);
    st.intensity = 610;
    ble_driver_on_nanlite_uart_status(0, f->nanlite_mac, true, &st, NANLITE_OPT_BRIGHTNESS);
    st.cct_kelvin = 3500;
    ble_driver_on_nanlite_uart_status(0, f->nanlite_mac, true, &st, NANLITE_OPT_CCT);
    fixture_state_drain();
    assert(f->intensity == 61 && f->cct == 3500);
    ble_driver_on_nanlite_uart_status(0, f->nanlite_mac, false, NULL, 0);
    ++f->nanlite_mac[0];
    fixture_state_drain();
    assert(f->connected);
    ble_driver_on_nanlite_uart_status(0, f->nanlite_mac, false, NULL, 0);
    fixture_state_drain();
    assert(!f->connected && !ble_driver_can_test_pulse(0));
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

// Only target resolution is stubbed. Exercise the actual fade clock, model,
// command coalescing, manual takeover and packet routing together.
void scene_apply(uint8_t id) {
    const scene_t *scene = &g_console.scenes[id];
    fixture_t *f = &g_console.fixtures[0];
    f->on = scene->snaps[0].on;
    f->intensity = scene->snaps[0].intensity;
    f->cct = scene->snaps[0].cct;
    g_console.master_dimmer = scene->master_dimmer;
    g_console.blackout = false;
    g_console.active_scene_id = id;
}

static void test_fades(void) {
    fixture_t *f = setup(PROTO_AMARAN_MESH);
    scene_t *scene = &g_console.scenes[0];
    scene->master_dimmer = 100;
    scene->snaps[0] = (fixture_snapshot_t){.on=true, .cct=3200, .intensity=40};
    g_console.master_dimmer = 50;
    uint32_t start = UINT32_MAX - 400;
    scene_fade_start(0, 1000, start);
    assert(scene_fade_active() && f->intensity == 80 && f->cct == 5600);
    assert(!scene_fade_tick(start + 99));
    assert(scene_fade_tick(start + 500));
    assert(f->cct == 4400 && g_console.master_dimmer == 75);
    dispatch_pending();
    assert(sends == 1 && last_level == 40);
    clock_ms += 1000;
    assert(scene_fade_tick(start + 1150));
    assert(f->cct == 3200 && f->intensity == 40 && g_console.master_dimmer == 100);
    assert(!scene_fade_active());
    dispatch_pending();
    assert(sends == 2 && last_level == 40);

    scene->snaps[0].on = false;
    scene_fade_start(0, 2000, 0);
    assert(scene_fade_tick(1000) && f->on && f->intensity == 20);
    assert(scene_fade_tick(2000) && !f->on && f->intensity == 40);
    clock_ms += 2000;
    dispatch_pending();
    assert(last_level == 0);
    scene->snaps[0].on = true;
    scene_fade_start(0, 2000, 0);
    assert(f->on && !f->intensity);
    assert(scene_fade_tick(500) && f->intensity == 10);
    scene_fade_start(0, 500, 500);
    assert(f->intensity == 10);
    f->intensity = 67;
    ble_mock_emit_fixture(f, "manual", BLE_UPDATE_IMMEDIATE);
    dispatch_command();
    assert(!scene_fade_tick(1000) && f->intensity == 67 && last_level == 67);
    assert(g_console.active_scene_id == -1);
    scene_fade_start(0, 1000, 0);
    g_console.blackout = true;
    ble_mock_emit_blackout(true);
    dispatch_command();
    assert(!scene_fade_tick(1500) && g_console.blackout && last_level == 0);
    scene_fade_start(0, 0, 0);
    dispatch_command();
    assert(!scene_fade_active() && !g_console.blackout && last_level == 40);

    f = setup(PROTO_GODOX_MESH);
    f->on = false;
    g_console.scenes[0].master_dimmer = 100;
    g_console.scenes[0].snaps[0] = (fixture_snapshot_t){.on=true, .intensity=80, .cct=5600};
    scene_fade_start(0, 500, 0);
    scene_fade_tick(250);
    dispatch_pending();
    assert(sends == 2 && last_level == 40);
    scene_fade_tick(500);
    dispatch_pending();
    assert(sends == 3 && last_level == 80);
}

static void test_global_edits(void) {
    fixture_t *f = setup(PROTO_AMARAN_MESH);
    amaran_status_t st = {.valid=true, .on=true, .intensity=800, .cct_kelvin=5600};
    ble_driver_on_amaran_status(2, -50, &st);
    fixture_state_drain();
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
    fixture_state_drain();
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
    fixture_state_drain();
    g_console.blackout = false;
    ble_mock_emit_blackout(false);
    ble_driver_on_amaran_status(2, -55, &st);
    fixture_state_drain();
    dispatch_command();
    assert(f->on && f->intensity == 80 && sends == 4 && last_level == 100);
}

static void edit_during_power_on(int ms) {
    assert(ms == 100);
    g_console.fixtures[0].intensity = 50;
    g_console.master_dimmer = 50;
}

static void test_power_snapshot(void) {
    fixture_t *f = setup(PROTO_GODOX_MESH);
    ble_emit_power(f);
    on_delay = edit_during_power_on;
    dispatch_command();
    on_delay = NULL;
    assert(sends == 2 && last_level == 25);
}

static void change_on_retry(int ms) {
    if (ms == 100) g_console.fixtures[0].on = false;
}

static void test_pulse(void) {
    amaran_status_t st = {.valid=true, .intensity=800, .on=true, .cct_kelvin=5600};
    fixture_t *f = setup(PROTO_AMARAN_MESH);
    ble_driver_on_amaran_status(2, -45, &st);
    fixture_state_drain();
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
    fixture_state_drain();
    result = ble_driver_test_pulse(0);
    assert(!strcmp(result.status, "sent") && result.restore_sent && sends == 3 && last_level == 80);
}

static void test_fx_playback(void) {
    fixture_t *f = setup(PROTO_AMARAN_MESH);
    f->mode = LIGHT_MODE_FX;
    f->fx = FX_POLICE;
    f->fx_speed = 10;
    g_console.master_dimmer = 50;
    ble_mock_emit_fixture(f, "fx", BLE_UPDATE_IMMEDIATE);
    dispatch_command();
    assert(!sends); // No static CCT fallback.
    dispatch_fx();
    assert(fx_sends[0] == 1 && last_frame.is_hs && !last_frame.hue && last_frame.intensity == 400);
    clock_ms += 40;
    dispatch_fx();
    assert(fx_sends[0] == 1);
    clock_ms += 200;
    dispatch_fx();
    assert(fx_sends[0] == 2 && last_frame.hue == 240);
    g_console.master_dimmer = 100;
    ble_mock_emit_master(100, true);
    dispatch_command();
    assert(!sends);
    clock_ms += 2000;
    last_frame.on = true;
    last_frame.intensity = 90;
    ble_driver_on_amaran_status(2, -52, &last_frame);
    fixture_state_drain();
    assert(f->mode == LIGHT_MODE_FX && f->intensity == 80 && !f->hue && f->rssi == -52);
    assert(!ble_driver_can_test_pulse(0));
    f->fx = FX_BREATHE;
    ble_mock_emit_fixture(f, "breathe", BLE_UPDATE_IMMEDIATE);
    dispatch_command();
    scanning = true;
    dispatch_fx();
    assert(fx_sends[0] == 2);
    scanning = false;
    clock_ms += 120;
    fail_frame = true;
    dispatch_fx();
    fail_frame = false;
    assert(ble_driver_fx_frames(0) == 2);
    clock_ms += 120;
    dispatch_fx();
    assert(fx_sends[0] == 3 && !last_frame.is_hs);
    g_console.blackout = true;
    ble_mock_emit_blackout(true);
    dispatch_command();
    clock_ms += 200;
    dispatch_fx();
    assert(fx_sends[0] == 3 && sends == 1 && last_level == 0);
    g_console.blackout = false;
    ble_mock_emit_blackout(false);
    dispatch_command();
    dispatch_fx();
    assert(fx_sends[0] == 4);
    clock_ms += 2000;
    amaran_status_t off = {.valid = true, .on = false};
    ble_driver_on_amaran_status(2, -50, &off);
    fixture_state_drain();
    dispatch_fx();
    assert(!f->on && fx_sends[0] == 4);
    f->on = true;
    ble_emit_power(f);
    dispatch_command();
    dispatch_fx();
    assert(fx_sends[0] == 5);
    f->mode = LIGHT_MODE_CCT;
    ble_mock_emit_fixture(f, "stop", BLE_UPDATE_IMMEDIATE);
    dispatch_command();
    clock_ms += 200;
    dispatch_fx();
    assert(fx_sends[0] == 5 && last_level == 80);

    f->mode = LIGHT_MODE_FX;
    ble_mock_emit_fixture(f, "start", BLE_UPDATE_IMMEDIATE);
    dispatch_command();
    ++f->mesh_addr;
    dispatch_fx();
    assert(fx_sends[0] == 5);
    ble_mock_emit_fixture(f, "start", BLE_UPDATE_IMMEDIATE);
    dispatch_command();
    clock_ms += MESH_OFFLINE_MS;
    dispatch_fx();
    assert(fx_sends[0] == 5 && !s_fx[0].addr);
}

static void test_fx_fairness(void) {
    fixture_t *f = setup(PROTO_AMARAN_MESH);
    memset(fx_sends, 0, sizeof(fx_sends));
    f->mode = LIGHT_MODE_FX;
    f->fx = FX_FIRE;
    f->fx_speed = 6;
    for (int i = 0; i < FIXTURE_COUNT; ++i) {
        fixture_t *lamp = &g_console.fixtures[i];
        *lamp = *f;
        lamp->id = i;
        lamp->mesh_addr = 2 + i;
        ble_mock_emit_fixture(lamp, "fx", BLE_UPDATE_IMMEDIATE);
        dispatch_command();
    }
    for (int i = 0; i < 200; ++i) {
        dispatch_fx();
        clock_ms += 15;
    }
    unsigned frames = 0;
    for (int i = 0; i < FIXTURE_COUNT; ++i) {
        assert(fx_sends[i] >= 4);
        frames += fx_sends[i];
    }
    assert(frames <= 75 && !sends && !queued);
    memset(s_fx, 0, sizeof(s_fx));
}

int main(void) {
    ble_mock_driver_start();
    test_feedback();
    test_buffered_feedback();
    test_power_snapshot();
    test_dispatch(PROTO_AMARAN_MESH);
    test_dispatch(PROTO_NANLITE_MESH);
    test_dispatch(PROTO_NANLITE_UART);
    test_dispatch(PROTO_GODOX_MESH);
    test_fades();
    test_global_edits();
    test_fx_playback();
    test_fx_fairness();
    test_pulse();
    puts("BLE driver feedback and dispatch passed");
}
