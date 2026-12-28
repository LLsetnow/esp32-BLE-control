#include "ble_mock_driver.h"
#include "fixture_pulse.h"
#include "amaran_mesh.h"
#include "nanlite.h"
#include "nanlite_gatt.h"
#include "ui_console.h"

#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char *TAG = "BLE_TX";

#define BLE_THROTTLE_MS     60
#define MAX_THROTTLE_SLOTS  32
#define LOCAL_GRACE_MS      1500

typedef struct {
    ble_cmd_type_t type;
    int throttle_slot;
    fixture_t fixture;
    uint8_t master_dimmer;
    bool flag;
    char action[48];
} ble_msg_t;

typedef struct {
    bool pending;
    int64_t last_sent_ms;
    ble_msg_t msg;
} throttle_entry_t;

static QueueHandle_t s_queue = NULL;
static throttle_entry_t s_slots[MAX_THROTTLE_SLOTS];
static volatile int64_t s_last_local_tx_ms[FIXTURE_COUNT];
static uint16_t s_godox_staged_addr[FIXTURE_COUNT];
// Mark only actual brightness-bearing feedback outside local edit grace.
static int64_t s_test_level_ms[FIXTURE_COUNT];
static fixture_t s_test_observed[FIXTURE_COUNT];

static int64_t now_ms(void) {
    return esp_timer_get_time() / 1000;
}

static bool same_test_target(const fixture_t *a, const fixture_t *b);
// Only the already-paired, recently online continuous lamp with recent level feedback is eligible.
bool ble_driver_can_test_pulse(uint8_t slot) {
    if (slot >= FIXTURE_COUNT || g_console.blackout || g_console.master_dimmer != 100) return false;
    const fixture_t *f = &g_console.fixtures[slot];
    uint8_t dim;
    if (!fixture_is_online_at(f, now_ms()) || s_test_level_ms[slot] <= 0 ||
        now_ms() - s_test_level_ms[slot] > 16000 ||
        !same_test_target(&s_test_observed[slot],f) || s_test_observed[slot].intensity != f->intensity ||
        !s_test_observed[slot].on || !f->on || f->type == FIXTURE_TYPE_FLASH ||
        !fixture_pulse_level(f->intensity, &dim) || f->mode == LIGHT_MODE_FX) return false;
    amaran_mesh_stats_t st;
    amaran_mesh_get_stats(&st);
    amaran_pair_status_t pair;
    amaran_mesh_get_pair_status(&pair);
    if (st.scanning || amaran_pair_is_active(pair.state)) return false;
    if (f->proto == PROTO_NANLITE_UART) return nanlite_gatt_is_connected(slot);
    return fixture_uses_mesh(f) && f->mesh_addr >= 2 && f->mesh_addr <= 0x7fff && amaran_mesh_is_ready();
}

// Godox brightness is part of the native mode frame; never send Sidus frames
// to Godox. Nanlite and Sidus have independent brightness commands.
static esp_err_t test_send_level(const fixture_t *f, uint8_t level) {
    if (f->proto == PROTO_NANLITE_UART) return nanlite_gatt_send_brightness(f->id, level);
    if (f->proto == PROTO_GODOX_MESH) {
        if (f->mode == LIGHT_MODE_HSI || f->mode == LIGHT_MODE_WHEEL)
            return amaran_mesh_send_hsi(f->mesh_addr, f->hue, f->sat, level);
        return amaran_mesh_send_cct(f->mesh_addr, f->cct, level, f->gm);
    }
    if (f->proto == PROTO_AMARAN_MESH || f->proto == PROTO_NANLITE_MESH)
        return amaran_mesh_send_brightness(f->mesh_addr, level);
    return ESP_ERR_NOT_SUPPORTED;
}
static bool same_test_target(const fixture_t *a, const fixture_t *b) {
    return b->paired && a->proto == b->proto && a->mesh_addr == b->mesh_addr &&
        a->model == b->model && a->godox_kind == b->godox_kind &&
        a->nanlite_model == b->nanlite_model &&
        !memcmp(a->nanlite_mac,b->nanlite_mac,sizeof(a->nanlite_mac));
}
static bool same_test_state(const fixture_t *a, const fixture_t *b) {
    return a->on == b->on && a->intensity == b->intensity && a->mode == b->mode &&
           a->cct == b->cct && a->gm == b->gm && a->hue == b->hue && a->sat == b->sat &&
           !g_console.blackout && g_console.master_dimmer == 100;
}
ble_test_pulse_result_t ble_driver_test_pulse(uint8_t slot) {
    ble_test_pulse_result_t r = {.status = "not_eligible"};
    if (!ble_driver_can_test_pulse(slot)) return r;
    const fixture_t saved = g_console.fixtures[slot];
    r.original = saved.intensity;
    if (!fixture_pulse_level(r.original,&r.reduced)) return r;
    // Suppress reflecting our own transitory level into the console model.
    s_test_level_ms[slot] = 0;
    s_last_local_tx_ms[slot] = now_ms();
    esp_err_t down = test_send_level(&saved,r.reduced);
    vTaskDelay(pdMS_TO_TICKS(700));
    // Never restore a stale value to a different or externally edited slot.
    const fixture_t current = g_console.fixtures[slot];
    if (!same_test_target(&saved,&current) || !same_test_state(&saved,&current)) {
        r.status = "state_changed";
        return r;
    }
    s_last_local_tx_ms[slot] = now_ms();
    esp_err_t restored = test_send_level(&saved,r.original);
    if (restored != ESP_OK && same_test_target(&saved,&g_console.fixtures[slot]) &&
        same_test_state(&saved,&g_console.fixtures[slot])) {
        vTaskDelay(pdMS_TO_TICKS(100));
        restored = test_send_level(&saved,r.original);
    }
    r.restore_sent = restored == ESP_OK;
    r.status = restored != ESP_OK ? "restore_failed" : down != ESP_OK ? "send_failed" : "sent";
    return r;
}

static void send_godox_power(const fixture_t *f, bool on) {
    bool online = fixture_is_online_at(f, now_ms());
    if (amaran_mesh_send_onoff(f->mesh_addr, on) != ESP_OK || !online) return;
    if (mesh_remember_godox_power(f->id, f->mesh_addr, on) != ESP_OK)
        ESP_LOGW(TAG, "Unable to save Godox power hint for slot %u", f->id);
}

static void send_godox_settings(const fixture_t *f) {
    uint8_t level = fixture_get_effective_intensity(f);
    if (f->mode == LIGHT_MODE_HSI || f->mode == LIGHT_MODE_WHEEL)
        amaran_mesh_send_hsi(f->mesh_addr, f->hue, f->sat, level);
    else
        amaran_mesh_send_cct(f->mesh_addr, f->cct, level, f->gm);
}

static void send_mesh_fixture(const fixture_t *queued, const char *action, bool power) {
    if (!queued || queued->id >= FIXTURE_COUNT) return;
    const fixture_t *current = &g_console.fixtures[queued->id];
    // Ignore pending slider events if a different fixture/profile took over this slot.
    if (!current->paired || current->mesh_addr != queued->mesh_addr ||
        current->proto != queued->proto || current->godox_kind != queued->godox_kind ||
        current->nanlite_model != queued->nanlite_model ||
        (fixture_uses_nanlite(current) && memcmp(current->nanlite_mac, queued->nanlite_mac, 6)) ||
        current->model != queued->model || current->type != queued->type) return;
    fixture_t output = *queued;
    fixture_limit_color(&output);
    const fixture_t *f = &output;
    if (!fixture_uses_mesh(f) || f->mesh_addr < 0x0002) return;
    if (f->id < FIXTURE_COUNT) {
        s_last_local_tx_ms[f->id] = now_ms();
    }

    uint8_t eff = fixture_get_effective_intensity(f);
    bool live = amaran_mesh_is_ready() && f->paired && (f->mesh_addr >= 0x0002);
    esp_err_t err = ESP_ERR_INVALID_STATE;

    if (f->proto == PROTO_NANLITE_MESH) {
        if (live && fixture_is_online_at(current, now_ms())) {
            if (!f->on || g_console.blackout) {
                err = amaran_mesh_send_brightness(f->mesh_addr, 0);
            } else if (f->mode == LIGHT_MODE_HSI || f->mode == LIGHT_MODE_WHEEL) {
                err = amaran_mesh_send_hsi(f->mesh_addr, f->hue, f->sat, eff);
            } else {
                err = amaran_mesh_send_cct(f->mesh_addr, f->cct, eff, f->gm);
            }
        }
        ESP_LOGI(TAG, "[NANLITE MESH %s] %s -> %s | OP:0xC1 DST:0x%04X PWR:%d INT:%u%% CCT:%uK GM:%d",
                 live ? (err == ESP_OK ? "TX" : "ERR") : "SIM",
                 f->name, action, f->mesh_addr, f->on ? 1 : 0, eff, f->cct, f->gm);
        return;
    }

    if (f->proto == PROTO_GODOX_MESH) {
        if (!live || !fixture_is_online_at(current, now_ms())) return;
        if (!current->on && !power) s_godox_staged_addr[f->id] = f->mesh_addr;
        if (g_console.blackout || !current->on) {
            if (power) send_godox_power(f, false);
            return;
        }
        s_godox_staged_addr[f->id] = 0;
        // Both controls share one frame. Use the latest values if a delayed
        // brightness event crosses a CCT edit (or a power transition).
        if (power) {
            send_godox_power(f, true);
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        if (current->on && !g_console.blackout && current->mesh_addr == f->mesh_addr &&
            current->godox_kind == f->godox_kind) send_godox_settings(current);
        return;
    }

    if (live) {
        if (!f->on || g_console.blackout) {
            err = amaran_mesh_send_onoff(f->mesh_addr, false);
        } else if (power) {
            err = amaran_mesh_send_onoff(f->mesh_addr, true);
        } else if (f->mode == LIGHT_MODE_HSI || f->mode == LIGHT_MODE_WHEEL) {
            err = amaran_mesh_send_hsi(f->mesh_addr, f->hue, f->sat, eff);
        } else {
            err = amaran_mesh_send_cct(f->mesh_addr, f->cct, eff, f->gm);
        }
    }

    const char *tag_mode = live ? (err == ESP_OK ? "MESH TX" : "MESH ERR") : "MESH SIM";
    if (f->mode == LIGHT_MODE_CCT) {
        ESP_LOGI(TAG, "[%s] %s -> %s | OP:0x26 DST:0x%04X PWR:%d INT:%u%% CCT:%uK GM:%d",
                 tag_mode, f->name, action, f->mesh_addr, f->on ? 1 : 0, eff, f->cct, f->gm);
    } else {
        const char *ms = (f->mode == LIGHT_MODE_HSI || f->mode == LIGHT_MODE_WHEEL) ? "HSI" : "FX";
        ESP_LOGI(TAG, "[%s] %s -> %s | OP:0x26 DST:0x%04X PWR:%d MODE:%s H:%u S:%u I:%u%%",
                 tag_mode, f->name, action, f->mesh_addr, f->on ? 1 : 0, ms, f->hue, f->sat, eff);
    }
}

static void send_nanlite_uart_fixture(const fixture_t *queued, const char *action, bool power) {
    if (!queued || queued->id >= FIXTURE_COUNT) return;
    const fixture_t *current = &g_console.fixtures[queued->id];
    if (!current->paired || current->proto != PROTO_NANLITE_UART ||
        current->nanlite_model != queued->nanlite_model ||
        memcmp(current->nanlite_mac, queued->nanlite_mac, 6)) return;
    fixture_t output = *queued;
    fixture_limit_color(&output);
    const fixture_t *f = &output;
    s_last_local_tx_ms[f->id] = now_ms();

    uint8_t eff = fixture_get_effective_intensity(f);
    bool live = nanlite_gatt_is_connected(f->id);
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (live) {
        if (!f->on || g_console.blackout) {
            err = nanlite_gatt_send_power(f->id, false, 0);
        } else if (power) {
            err = nanlite_gatt_send_power(f->id, true, eff);
        } else if (f->mode == LIGHT_MODE_HSI || f->mode == LIGHT_MODE_WHEEL) {
            err = nanlite_gatt_send_hsi(f->id, eff, f->hue, f->sat);
        } else {
            err = nanlite_gatt_send_cct(f->id, eff, f->cct, f->gm);
        }
    }
    ESP_LOGI(TAG, "[NANLITE UART %s] %s -> %s | SLOT:%u PWR:%d INT:%u%% CCT:%uK GM:%d",
             live ? (err == ESP_OK ? "TX" : "ERR") : "SIM",
             f->name, action, f->id, f->on ? 1 : 0, eff, f->cct, f->gm);
}

static void dispatch_ble_msg(const ble_msg_t *m) {
    switch (m->type) {
    case BLE_CMD_POWER:
    case BLE_CMD_FIXTURE_UPDATE: {
        const fixture_t *f = &m->fixture;
        if (fixture_uses_mesh(f)) {
            send_mesh_fixture(f, m->action, m->type == BLE_CMD_POWER);
        } else if (f->proto == PROTO_NANLITE_UART) {
            send_nanlite_uart_fixture(f, m->action, m->type == BLE_CMD_POWER);
        } else if (f->proto == PROTO_BLE_GATT) {
            uint8_t eff = fixture_get_effective_intensity(f);
            ESP_LOGI(TAG, "[BLE GATT] %s -> %s | UUID:0xFFF1 PWR:%d INT:%u%% CCT:%uK",
                     f->name, m->action, f->on ? 1 : 0, eff, f->cct);
        } else {
            const ad200_step_t *p = &k_ad200_steps[f->power_idx < AD200_STEP_COUNT ? f->power_idx : 0];
            char grp = (char)('A' + (f->group_idx & 3));
            const char *fm = (f->flash_mode == FLASH_MODE_M) ? "M" :
                             (f->flash_mode == FLASH_MODE_TTL ? "TTL" : "Multi");
            ESP_LOGI(TAG, "[Godox 2.4G] %s (Grp %c) -> %s | Mode:%s Pwr:%s%s Mod:%s(%u%%)",
                     f->name, grp, m->action, fm, p->main_str, p->sub_str,
                     f->model_on ? "ON" : "OFF", f->model_int);
        }
        break;
    }
    case BLE_CMD_MASTER_SYNC:
        if (!g_console.blackout) {
            for (int i = 0; i < FIXTURE_COUNT; i++) {
                const fixture_t *f = &g_console.fixtures[i];
                if (!f->paired || !f->on || !fixture_is_online_at(f, now_ms())) continue;
                if (f->proto == PROTO_NANLITE_UART) {
                    s_last_local_tx_ms[i] = now_ms();
                    nanlite_gatt_send_brightness(f->id, fixture_get_effective_intensity(f));
                    vTaskDelay(pdMS_TO_TICKS(15));
                } else if (amaran_mesh_is_ready() && fixture_uses_mesh(f) && f->mesh_addr >= 0x0002) {
                    s_last_local_tx_ms[i] = now_ms();
                    if (f->proto == PROTO_GODOX_MESH)
                        send_godox_settings(f);
                    else
                        amaran_mesh_send_brightness(f->mesh_addr, fixture_get_effective_intensity(f));
                    vTaskDelay(pdMS_TO_TICKS(15));
                }
            }
        }
        ESP_LOGI(TAG, "[MASTER SYNC] Grand Master -> %u%%", m->master_dimmer);
        break;
    case BLE_CMD_BLACKOUT: {
        int64_t t = now_ms();
        for (int i = 0; i < AMARAN_SLOT_COUNT; i++) s_last_local_tx_ms[i] = t;
        if (m->flag) {
            if (amaran_mesh_is_ready()) {
                amaran_mesh_send_onoff(AMARAN_GROUP_ALL, false);
            }
            for (int i = 0; i < FIXTURE_COUNT; ++i) {
                const fixture_t *f = &g_console.fixtures[i];
                if (!f->paired) continue;
                if (f->proto == PROTO_GODOX_MESH && amaran_mesh_is_ready()) {
                    send_godox_power(f, false);
                } else if (f->proto == PROTO_NANLITE_MESH && amaran_mesh_is_ready() && f->mesh_addr >= 0x0002) {
                    amaran_mesh_send_brightness(f->mesh_addr, 0);
                } else if (f->proto == PROTO_NANLITE_UART) {
                    nanlite_gatt_send_power(f->id, false, 0);
                }
            }
        } else {
            for (int i = 0; i < FIXTURE_COUNT; i++) {
                const fixture_t *f = &g_console.fixtures[i];
                if (!f->paired) continue;
                if (f->proto == PROTO_NANLITE_UART) {
                    send_nanlite_uart_fixture(f, "解除熄灯", true);
                    vTaskDelay(pdMS_TO_TICKS(25));
                } else if (amaran_mesh_is_ready() && fixture_uses_mesh(f) && f->mesh_addr >= 0x0002) {
                    if (f->proto == PROTO_GODOX_MESH || f->proto == PROTO_NANLITE_MESH)
                        send_mesh_fixture(f, "场景同步", true);
                    else
                        amaran_mesh_send_onoff(f->mesh_addr, f->on);
                    vTaskDelay(pdMS_TO_TICKS(25));
                }
            }
        }
        ESP_LOGW(TAG, "[BROADCAST] %s", m->flag ? ">>> 全局 BLACKOUT 一键熄灯 <<<" : "解除 BLACKOUT，恢复输出");
        break;
    }
    case BLE_CMD_SCENE_APPLY:
        for (int i = 0; i < FIXTURE_COUNT; i++) {
            const fixture_t *f = &g_console.fixtures[i];
            if (!f->paired) continue;
            if (f->proto == PROTO_NANLITE_UART) {
                send_nanlite_uart_fixture(f, "场景同步", false);
                vTaskDelay(pdMS_TO_TICKS(35));
            } else if (amaran_mesh_is_ready() && fixture_uses_mesh(f) && f->mesh_addr >= 0x0002) {
                send_mesh_fixture(f, "场景同步", f->proto == PROTO_GODOX_MESH);
                vTaskDelay(pdMS_TO_TICKS(35));
            }
        }
        ESP_LOGI(TAG, "[Scene Sync] 一键应用场景 [%s] (Master:%u%%) -> 同步 %d 台设备", m->action, m->master_dimmer, FIXTURE_COUNT);
        break;
    case BLE_CMD_SCENE_SAVE:
        ESP_LOGI(TAG, "[NVS Flash] 已将当前灯具状态(Master %u%%)覆写保存至 [%s]", m->master_dimmer, m->action);
        break;
    case BLE_CMD_FLASH_TEST: {
        char grp = (char)('A' + (m->fixture.group_idx & 3));
        ESP_LOGW(TAG, "[Godox 2.4G] %s (Grp %c) -> >>> 触发 TEST 引闪测试 <<<", m->fixture.name, grp);
        break;
    }
    case BLE_CMD_RECONNECT_ALL:
        if (!m->flag) {
            ESP_LOGI(TAG, "[BLE Scan] Polling Mesh & Nanlite UART nodes...");
            amaran_mesh_poll_all();
            nanlite_gatt_poll_all();
        } else {
            ESP_LOGI(TAG, "[BLE Scan] BLE 节点状态刷新完成");
        }
        break;
    case BLE_CMD_SYS_INFO:
        ESP_LOGI(TAG, "[SYS] %s", m->action);
        break;
    }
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

void ble_driver_on_amaran_status(uint16_t src_addr, int8_t rssi, const amaran_status_t *st) {
    if (!st || !st->valid) return;
    int idx = console_model_find_by_mesh_addr(src_addr);
    if (idx < 0 || idx >= FIXTURE_COUNT) return;

    fixture_t *f = &g_console.fixtures[idx];
    const fixture_t before = *f;
    if (!fixture_uses_nanlite(f) && st->is_hs && !f->model && f->type != FIXTURE_TYPE_RGB_CCT && amaran_mesh_confirm_color(f->id, src_addr)) {
        f->type = FIXTURE_TYPE_RGB_CCT;
    }
    int64_t t = now_ms();
    f->rssi = rssi;
    f->connected = true;
    f->last_seen_ms = t;

    // Outside local-edit grace window: mirror real fixture changes (physical knob / iPad app) into UI
    bool godox = f->proto == PROTO_GODOX_MESH;
    bool nanlite_mesh = f->proto == PROTO_NANLITE_MESH;
    bool staged = godox && !f->on && s_godox_staged_addr[idx] == src_addr;
    if (!st->presence_only && !staged && t - s_last_local_tx_ms[idx] > LOCAL_GRACE_MS) {
        if (nanlite_mesh) {
            merge_nanlite(f, st, st->command_type);
        } else {
            // A0 carries brightness and temperature only, not the power flag.
            if (!godox) f->on = st->on;
            uint8_t pct = (uint8_t)((st->intensity + 5) / 10);
            if (pct > 100) pct = 100;
            if (!godox || g_console.master_dimmer == 100)
                f->intensity = pct;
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
        if (!g_console.blackout && g_console.master_dimmer == 100 &&
            (!nanlite_mesh || st->command_type == NANLITE_OPT_BRIGHTNESS || st->command_type == NANLITE_OPT_STATE)) {
            s_test_observed[idx] = *f;
            s_test_level_ms[idx] = t;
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

void ble_driver_on_nanlite_uart_status(uint8_t slot, bool connected,
                                       const amaran_status_t *st, uint8_t param) {
    if (slot >= FIXTURE_COUNT) return;
    fixture_t *f = &g_console.fixtures[slot];
    if (!f->paired || f->proto != PROTO_NANLITE_UART) return;

    const fixture_t before = *f;
    int64_t t = now_ms();
    f->connected = connected;
    if (connected) f->last_seen_ms = t;

    if (connected && st && st->valid && !st->presence_only &&
        t - s_last_local_tx_ms[slot] > LOCAL_GRACE_MS) {
        merge_nanlite(f, st, param);
        if (!g_console.blackout && g_console.master_dimmer == 100 &&
            (param == NANLITE_OPT_BRIGHTNESS || param == NANLITE_OPT_STATE)) {
            s_test_observed[slot] = *f;
            s_test_level_ms[slot] = t;
        }
    }
    if (!connected) s_test_level_ms[slot] = 0;

    if (before.connected != f->connected || before.on != f->on || before.mode != f->mode ||
        before.intensity != f->intensity || before.cct != f->cct ||
        before.gm != f->gm || before.hue != f->hue || before.sat != f->sat) {
        ui_console_notify_remote_state();
    }
}

static void ble_comm_task(void *arg) {
    (void)arg;
    ESP_LOGI(TAG, "Core %d BLE Dispatcher ready (Amaran + Godox + Nanlite + 60ms throttle, Wi-Fi disabled)", xPortGetCoreID());

    ble_msg_t msg;
    for (;;) {
        if (xQueueReceive(s_queue, &msg, pdMS_TO_TICKS(15)) == pdTRUE) {
            if (msg.throttle_slot >= 0 && msg.throttle_slot < MAX_THROTTLE_SLOTS) {
                throttle_entry_t *e = &s_slots[msg.throttle_slot];
                int64_t t = now_ms();
                if (t - e->last_sent_ms >= BLE_THROTTLE_MS) {
                    e->last_sent_ms = t;
                    e->pending = false;
                    dispatch_ble_msg(&msg);
                } else {
                    e->msg = msg;
                    e->pending = true;
                }
            } else {
                dispatch_ble_msg(&msg);
            }
        }

        int64_t t = now_ms();
        for (int i = 0; i < MAX_THROTTLE_SLOTS; i++) {
            if (s_slots[i].pending && (t - s_slots[i].last_sent_ms >= BLE_THROTTLE_MS)) {
                s_slots[i].last_sent_ms = t;
                s_slots[i].pending = false;
                dispatch_ble_msg(&s_slots[i].msg);
            }
        }
    }
}

void ble_mock_driver_start(void) {
    if (s_queue) return;
    memset(s_slots, 0, sizeof(s_slots));
    memset((void *)s_last_local_tx_ms, 0, sizeof(s_last_local_tx_ms));
    s_queue = xQueueCreate(32, sizeof(ble_msg_t));
    xTaskCreatePinnedToCore(ble_comm_task, "ble_comm_task", 5120, NULL, 4, NULL, 0);
}

static void enqueue_msg(const ble_msg_t *m) {
    if (!s_queue) return;
    xQueueSend(s_queue, m, 0);
}

void ble_mock_emit_fixture(const fixture_t *f, const char *action_desc, int throttle_slot) {
    if (!f) return;
    ble_msg_t m = {0};
    m.type = BLE_CMD_FIXTURE_UPDATE;
    m.throttle_slot = throttle_slot;
    m.fixture = *f;
    snprintf(m.action, sizeof(m.action), "%s", action_desc ? action_desc : "更新");
    enqueue_msg(&m);
}

void ble_emit_power(const fixture_t *f) {
    if (!f) return;
    ble_msg_t m = {.type = BLE_CMD_POWER, .throttle_slot = -1, .fixture = *f};
    snprintf(m.action, sizeof(m.action), "power=%d", f->on);
    enqueue_msg(&m);
}

void ble_mock_emit_master(uint8_t master_dimmer, bool immediate) {
    ble_msg_t m = {0};
    m.type = BLE_CMD_MASTER_SYNC;
    m.throttle_slot = immediate ? -1 : (MAX_THROTTLE_SLOTS - 1);
    m.master_dimmer = master_dimmer;
    enqueue_msg(&m);
}

void ble_mock_emit_blackout(bool active) {
    ble_msg_t m = {0};
    m.type = BLE_CMD_BLACKOUT;
    m.throttle_slot = -1;
    m.flag = active;
    enqueue_msg(&m);
}

void ble_mock_emit_scene_apply(const scene_t *sc) {
    if (!sc) return;
    ble_msg_t m = {0};
    m.type = BLE_CMD_SCENE_APPLY;
    m.throttle_slot = -1;
    m.master_dimmer = sc->master_dimmer;
    snprintf(m.action, sizeof(m.action), "%s", sc->name);
    enqueue_msg(&m);
}

void ble_mock_emit_scene_save(const scene_t *sc) {
    if (!sc) return;
    ble_msg_t m = {0};
    m.type = BLE_CMD_SCENE_SAVE;
    m.throttle_slot = -1;
    m.master_dimmer = sc->master_dimmer;
    snprintf(m.action, sizeof(m.action), "%s", sc->name);
    enqueue_msg(&m);
}

void ble_mock_emit_flash_test(const fixture_t *f) {
    if (!f) return;
    ble_msg_t m = {0};
    m.type = BLE_CMD_FLASH_TEST;
    m.throttle_slot = -1;
    m.fixture = *f;
    enqueue_msg(&m);
}

void ble_mock_emit_reconnect(bool finished) {
    ble_msg_t m = {0};
    m.type = BLE_CMD_RECONNECT_ALL;
    m.throttle_slot = -1;
    m.flag = finished;
    enqueue_msg(&m);
}

void ble_mock_emit_sys(const char *msg) {
    ble_msg_t m = {0};
    m.type = BLE_CMD_SYS_INFO;
    m.throttle_slot = -1;
    snprintf(m.action, sizeof(m.action), "%s", msg ? msg : "");
    enqueue_msg(&m);
}
