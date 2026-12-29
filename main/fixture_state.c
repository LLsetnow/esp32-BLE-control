#include "fixture_internal.h"
#include "fixture_state.h"
#include "ble_mock_driver.h"
#include "amaran_mesh.h"
#include "nanlite.h"
#include "ui_console.h"
#include <string.h>
#ifdef BLE_DRIVER_TEST
#include "ble_driver_mock.h"
#else
#include "display_lvgl.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#endif

#define LOCAL_GRACE_MS 1500
#define FEEDBACK_CAPACITY 32

typedef struct {
    uint64_t sequence;
    int64_t received_ms;
    amaran_status_t status;
    uint16_t addr; // Mesh source, or zero for UART
    int8_t rssi;
    uint8_t slot, param, mac[6];
    bool connected;
} feedback_t;

static portMUX_TYPE s_feedback_lock = portMUX_INITIALIZER_UNLOCKED;
static feedback_t s_events[FEEDBACK_CAPACITY];
static unsigned s_head, s_count;
static uint32_t s_drops;
static uint64_t s_sequence;
static uint64_t s_invalid_through[FIXTURE_COUNT];
static int64_t s_last_local_tx_ms[FIXTURE_COUNT];
static _Atomic uint16_t s_godox_staged_addr[FIXTURE_COUNT];
// Mark only actual brightness-bearing feedback outside local edit grace.
static int64_t s_test_level_ms[FIXTURE_COUNT];
static fixture_t s_test_observed[FIXTURE_COUNT];

static int64_t feedback_now_ms(void) {
    return esp_timer_get_time() / 1000;
}

// The UI, BLE callback and USB tasks run on different cores. Publish a
// complete feedback snapshot and its 64-bit timestamp under the same lock.
void fixture_state_mark_edit(uint8_t slot) {
    portENTER_CRITICAL(&s_feedback_lock);
    s_last_local_tx_ms[slot] = feedback_now_ms();
    s_test_level_ms[slot] = 0;
    portEXIT_CRITICAL(&s_feedback_lock);
}

void fixture_state_mark_all(void) {
    portENTER_CRITICAL(&s_feedback_lock);
    int64_t t = feedback_now_ms();
    for (int i = 0; i < FIXTURE_COUNT; ++i) {
        s_last_local_tx_ms[i] = t;
        s_test_level_ms[i] = 0;
    }
    portEXIT_CRITICAL(&s_feedback_lock);
}

static bool can_merge_feedback(uint8_t slot, int64_t t) {
    portENTER_CRITICAL(&s_feedback_lock);
    bool ready = t - s_last_local_tx_ms[slot] > LOCAL_GRACE_MS;
    portEXIT_CRITICAL(&s_feedback_lock);
    return ready;
}

static void record_level(uint8_t slot, const fixture_t *f, int64_t t) {
    portENTER_CRITICAL(&s_feedback_lock);
    if (t - s_last_local_tx_ms[slot] > LOCAL_GRACE_MS) {
        s_test_observed[slot] = *f;
        s_test_level_ms[slot] = t;
    }
    portEXIT_CRITICAL(&s_feedback_lock);
}

bool fixture_same_target(const fixture_t *a, const fixture_t *b) {
    return b->paired && a->id == b->id && a->type == b->type &&
        a->proto == b->proto && a->mesh_addr == b->mesh_addr &&
        a->model == b->model && a->godox_kind == b->godox_kind &&
        a->nanlite_model == b->nanlite_model &&
        !memcmp(a->nanlite_mac,b->nanlite_mac,sizeof(a->nanlite_mac));
}

bool fixture_same_settings(const fixture_t *a, const fixture_t *b) {
    return a->on == b->on && a->intensity == b->intensity && a->mode == b->mode &&
           a->cct == b->cct && a->gm == b->gm && a->hue == b->hue && a->sat == b->sat;
}

void fixture_state_stage_godox(uint8_t slot, uint16_t addr) {
    s_godox_staged_addr[slot] = addr;
}

void fixture_state_invalidate(uint8_t slot) {
    portENTER_CRITICAL(&s_feedback_lock);
    s_invalid_through[slot] = s_sequence;
    s_last_local_tx_ms[slot] = 0;
    s_test_level_ms[slot] = 0;
    portEXIT_CRITICAL(&s_feedback_lock);
    fixture_state_stage_godox(slot, 0);
}

// Called even while the GATT mutex is held. Never wait on LVGL or run
// model/profile/storage code here. Retain the newest events on overload.
static void post_feedback(feedback_t *event) {
    portENTER_CRITICAL(&s_feedback_lock);
    event->sequence = ++s_sequence;
    event->received_ms = feedback_now_ms();
    if (s_count == FEEDBACK_CAPACITY) {
        s_head = (s_head + 1) % FEEDBACK_CAPACITY;
        --s_count;
        ++s_drops;
    }
    s_events[(s_head + s_count) % FEEDBACK_CAPACITY] = *event;
    ++s_count;
    portEXIT_CRITICAL(&s_feedback_lock);
}

void ble_driver_on_amaran_status(uint16_t src_addr, int8_t rssi, const amaran_status_t *st) {
    if (!st || !st->valid || src_addr < 2) return;
    feedback_t event = {.addr = src_addr, .rssi = rssi, .status = *st};
    post_feedback(&event);
}

void ble_driver_on_nanlite_uart_status(uint8_t slot, const uint8_t mac[6], bool connected,
                                       const amaran_status_t *st, uint8_t param) {
    if (slot >= FIXTURE_COUNT || !mac) return;
    feedback_t event = {.slot = slot, .connected = connected, .param = param};
    memcpy(event.mac, mac, sizeof(event.mac));
    if (st) event.status = *st;
    post_feedback(&event);
}

// A parameter read reports a cached value, not the active mode. Only the
// complete Mesh state carries a mode. Preserve the previous level at zero.
static void merge_nanlite(fixture_t *f, const amaran_status_t *st, uint8_t param) {
    bool full = param == NANLITE_OPT_STATE;
    if ((full || param == NANLITE_OPT_BRIGHTNESS) && !g_console.blackout && g_console.master_dimmer) {
        uint8_t pct = (st->intensity + 5) / 10;
        f->on = st->on;
        if (pct && g_console.master_dimmer == 100) f->intensity = pct;
    }
    if (full && !st->is_hs) f->mode = LIGHT_MODE_CCT;
    if (param == NANLITE_OPT_CCT || (full && !st->is_hs)) {
        if (amaran_limit_cct(fixture_profile(f), st->cct_kelvin) == st->cct_kelvin) f->cct = st->cct_kelvin;
    }
    if (param == NANLITE_OPT_GM && fixture_gm_scale(f) != GM_NONE) f->gm = st->gm;
    if (f->type == FIXTURE_TYPE_RGB_CCT) {
        if (full && st->is_hs && f->mode != LIGHT_MODE_WHEEL) f->mode = LIGHT_MODE_HSI;
        if (param == NANLITE_OPT_HUE || (full && st->is_hs)) f->hue = st->hue;
        if (param == NANLITE_OPT_SAT || (full && st->is_hs)) f->sat = st->sat;
    }
}

static void apply_mesh(const feedback_t *event) {
    uint16_t src_addr = event->addr;
    int8_t rssi = event->rssi;
    const amaran_status_t *st = &event->status;
    int idx = console_model_find_by_mesh_addr(src_addr);
    if (idx < 0 || idx >= FIXTURE_COUNT) return;

    if (event->sequence <= s_invalid_through[idx]) return;
    fixture_t *f = &g_console.fixtures[idx];
    const fixture_t before = *f;
    if (!fixture_uses_nanlite(f) && st->is_hs && !f->model && f->type != FIXTURE_TYPE_RGB_CCT && amaran_mesh_confirm_color(f->id, src_addr)) {
        f->type = FIXTURE_TYPE_RGB_CCT;
    }
    int64_t t = event->received_ms;
    f->rssi = rssi;
    f->connected = true;
    f->last_seen_ms = t;

    // Outside local-edit grace window: mirror real fixture changes (physical knob / iPad app) into UI
    bool godox = f->proto == PROTO_GODOX_MESH;
    bool nanlite_mesh = f->proto == PROTO_NANLITE_MESH;
    bool staged = godox && !f->on && s_godox_staged_addr[idx] == src_addr;
    if (!g_console.blackout && !st->presence_only && !staged && can_merge_feedback(idx, t)) {
        // A locally generated effect is reported by the lamp as ordinary CCT
        // or HSI. Keep the base settings, but honor a physical power-off.
        bool local_fx = f->proto == PROTO_AMARAN_MESH && f->mode == LIGHT_MODE_FX &&
                        f->on && fixture_is_online_at(&before, t);
        if (local_fx) {
            f->on = st->on;
        } else if (nanlite_mesh) {
            merge_nanlite(f, st, st->command_type);
        } else {
            // A0 carries brightness and temperature only, not the power flag.
            if (!godox) f->on = st->on;
            uint8_t pct = (uint8_t)((st->intensity + 5) / 10);
            if (pct > 100) pct = 100;
            // Device feedback is the scaled output. Keep the channel fader independent.
            if (g_console.master_dimmer == 100) f->intensity = pct;
            if (st->is_hs && f->type == FIXTURE_TYPE_RGB_CCT) {
                if (f->mode != LIGHT_MODE_WHEEL) f->mode = LIGHT_MODE_HSI;
                f->hue = st->hue;
                f->sat = st->sat;
            } else if (!st->is_hs) {
                f->mode = LIGHT_MODE_CCT;
                if (amaran_limit_cct(fixture_profile(f), st->cct_kelvin) == st->cct_kelvin) {
                    f->cct = st->cct_kelvin;
                }
                f->gm = fixture_gm_scale(f) == GM_NONE ? 0 : (int8_t)(godox ? st->gm : st->gm * 10);
            }
        }
        if (!local_fx && g_console.master_dimmer == 100 &&
            (!nanlite_mesh || st->command_type == NANLITE_OPT_BRIGHTNESS || st->command_type == NANLITE_OPT_STATE)) {
            record_level(idx, f, t);
        }
    }

    // Rebuilding all controls for each unchanged poll reply can swallow
    // the next tap. RSSI is only visible on the settings page.
    if (!before.connected || (g_console.active_tab == TAB_SETTINGS && before.rssi != rssi) ||
        before.type != f->type || before.on != f->on || before.mode != f->mode ||
        before.intensity != f->intensity || before.cct != f->cct ||
        before.gm != f->gm || before.hue != f->hue || before.sat != f->sat) {
        ui_console_notify_remote_state();
    }
}

static void apply_uart(const feedback_t *event) {
    uint8_t slot = event->slot, param = event->param;
    bool connected = event->connected;
    const amaran_status_t *st = &event->status;
    if (event->sequence <= s_invalid_through[slot]) return;
    fixture_t *f = &g_console.fixtures[slot];
    if (!f->paired || f->proto != PROTO_NANLITE_UART || memcmp(f->nanlite_mac, event->mac, 6)) return;

    const fixture_t before = *f;
    int64_t t = event->received_ms;
    f->connected = connected;
    if (connected) f->last_seen_ms = t;

    if (!g_console.blackout && connected && st->valid && !st->presence_only &&
        can_merge_feedback(slot, t)) {
        merge_nanlite(f, st, param);
        if (g_console.master_dimmer == 100 &&
            (param == NANLITE_OPT_BRIGHTNESS || param == NANLITE_OPT_STATE)) {
            record_level(slot, f, t);
        }
    }
    if (!connected) {
        portENTER_CRITICAL(&s_feedback_lock);
        s_test_level_ms[slot] = 0;
        portEXIT_CRITICAL(&s_feedback_lock);
    }

    if (before.connected != f->connected || before.on != f->on || before.mode != f->mode ||
        before.intensity != f->intensity || before.cct != f->cct ||
        before.gm != f->gm || before.hue != f->hue || before.sat != f->sat) {
        ui_console_notify_remote_state();
    }
}

void fixture_state_drain(void) {
    // Bound work per UI tick even when producers are continuously active.
    for (unsigned i = 0; i < FEEDBACK_CAPACITY; ++i) {
        portENTER_CRITICAL(&s_feedback_lock);
        if (!s_count) {
            portEXIT_CRITICAL(&s_feedback_lock);
            return;
        }
        feedback_t event = s_events[s_head];
        s_head = (s_head + 1) % FEEDBACK_CAPACITY;
        --s_count;
        portEXIT_CRITICAL(&s_feedback_lock);
        if (event.addr) apply_mesh(&event);
        else apply_uart(&event);
    }
}

static bool read_view(int slot, bool output, fixture_view_t *out) {
    if (!out || slot >= FIXTURE_COUNT || !display_lvgl_lock(500)) return false;
    if (slot < 0) slot = g_console.selected_fixture_id;
    if (slot >= FIXTURE_COUNT) {
        display_lvgl_unlock();
        return false;
    }
    *out = (fixture_view_t){
        .fixture = g_console.fixtures[slot],
        .active_tab = g_console.active_tab,
        .selected_fixture_id = g_console.selected_fixture_id,
        .master_dimmer = g_console.master_dimmer,
        .brightness = g_console.brightness,
        .active_scene_id = g_console.active_scene_id,
        .blackout = g_console.blackout,
    };
    out->profile = *fixture_profile(&out->fixture);
    if (output) fixture_limit_color(&out->fixture);
    portENTER_CRITICAL(&s_feedback_lock);
    out->feedback_drops = s_drops;
    out->fresh_level = s_test_level_ms[slot] > 0 &&
        feedback_now_ms() - s_test_level_ms[slot] <= 16000 &&
        fixture_same_target(&s_test_observed[slot], &out->fixture) &&
        fixture_same_settings(&s_test_observed[slot], &out->fixture);
    portEXIT_CRITICAL(&s_feedback_lock);
    display_lvgl_unlock();
    return true;
}

bool fixture_state_read(uint8_t slot, fixture_view_t *out) {
    return read_view(slot, false, out);
}

bool fixture_state_selected(fixture_view_t *out) {
    return read_view(-1, false, out);
}

bool fixture_state_output(uint8_t slot, fixture_view_t *out) {
    return read_view(slot, true, out);
}

bool fixture_state_overview(fixture_overview_t *out) {
    if (!out || !display_lvgl_lock(500)) return false;
    fixture_list_t list = fixture_list_at(g_console.fixtures, feedback_now_ms());
    out->online_mask = list.online_mask;
    out->paired_count = list.count;
    for (int i = 0; i < FIXTURE_COUNT; ++i) {
        out->address[i] = g_console.fixtures[i].mesh_addr;
        out->rssi[i] = g_console.fixtures[i].rssi;
    }
    display_lvgl_unlock();
    return true;
}
