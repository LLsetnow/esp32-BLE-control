#include "scene_fade.h"
#include "ble_mock_driver.h"
#include "fixture_pulse.h"
#include "fixture_fx.h"
#include "amaran_mesh.h"
#include "nanlite.h"
#include "nanlite_gatt.h"
#include "fixture_state.h"

#include <stdio.h>
#include <string.h>
#ifdef BLE_DRIVER_TEST
#include "ble_driver_mock.h"
#else
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#endif

static const char *TAG = "BLE_TX";

#define BLE_THROTTLE_MS     60
#define MASTER_SLOT         FIXTURE_COUNT
#define MAX_THROTTLE_SLOTS  (FIXTURE_COUNT + 1)

typedef struct {
    ble_cmd_type_t type;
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
static portMUX_TYPE s_slot_lock = portMUX_INITIALIZER_UNLOCKED;
static throttle_entry_t s_slots[MAX_THROTTLE_SLOTS];

static int64_t now_ms(void) {
    return esp_timer_get_time() / 1000;
}

static bool pulse_candidate(uint8_t slot, fixture_view_t *view) {
    if (!fixture_state_read(slot, view) || view->blackout || view->master_dimmer != 100 ||
        !view->fresh_level) return false;
    const fixture_t *f = &view->fixture;
    uint8_t dim;
    if (f->id != slot || !fixture_is_online_at(f, now_ms()) || !f->on ||
        f->type == FIXTURE_TYPE_FLASH || f->mode == LIGHT_MODE_FX ||
        !fixture_pulse_level(f->intensity, &dim)) return false;
    amaran_mesh_stats_t st;
    amaran_mesh_get_stats(&st);
    amaran_pair_status_t pair;
    amaran_mesh_get_pair_status(&pair);
    if (st.scanning || amaran_pair_is_active(pair.state)) return false;
    if (f->proto == PROTO_NANLITE_UART) return nanlite_gatt_is_connected(slot);
    return fixture_uses_mesh(f) && f->mesh_addr >= 2 && f->mesh_addr <= 0x7fff && amaran_mesh_is_ready();
}

bool ble_driver_can_test_pulse(uint8_t slot) {
    fixture_view_t view;
    return pulse_candidate(slot, &view);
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
static bool can_restore(const fixture_t *saved) {
    fixture_view_t view;
    if (!fixture_state_read(saved->id, &view) || view.blackout || view.master_dimmer != 100) return false;
    const fixture_t *current = &view.fixture;
    return fixture_same_target(saved, current) && fixture_same_settings(saved, current) &&
           fixture_is_online_at(current, now_ms()) &&
           (current->proto != PROTO_NANLITE_UART || nanlite_gatt_is_connected(saved->id));
}

ble_test_pulse_result_t ble_driver_test_pulse(uint8_t slot) {
    ble_test_pulse_result_t r = {.status = "not_eligible"};
    fixture_view_t view;
    if (!pulse_candidate(slot, &view)) return r;
    const fixture_t saved = view.fixture;
    r.original = saved.intensity;
    if (!fixture_pulse_level(r.original,&r.reduced)) return r;
    // Suppress reflecting our own transitory level into the console model.
    fixture_state_mark_edit(slot);
    esp_err_t down = test_send_level(&saved,r.reduced);
    vTaskDelay(pdMS_TO_TICKS(700));
    // Never restore a stale value to a different or externally edited slot.
    if (!can_restore(&saved)) {
        r.status = "state_changed";
        return r;
    }
    fixture_state_mark_edit(slot);
    esp_err_t restored = test_send_level(&saved,r.original);
    if (restored != ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(100));
        if (!can_restore(&saved)) {
            r.status = "state_changed";
            return r;
        }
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

static void send_godox_settings(const fixture_t *f, uint8_t level) {
    if (f->mode == LIGHT_MODE_HSI || f->mode == LIGHT_MODE_WHEEL)
        amaran_mesh_send_hsi(f->mesh_addr, f->hue, f->sat, level);
    else
        amaran_mesh_send_cct(f->mesh_addr, f->cct, level, f->gm);
}

// Playback is owned by the BLE dispatcher. A periodic tick never enqueues
// another command, so a slow radio cannot build up stale FX frames.
typedef struct {
    uint16_t addr;
    uint8_t effect;
    int64_t start_ms, due_ms;
    bool sent;
    uint8_t last[10];
} fx_player_t;

static fx_player_t s_fx[FIXTURE_COUNT];
static _Atomic uint32_t s_fx_frames[FIXTURE_COUNT];

uint32_t ble_driver_fx_frames(uint8_t slot) {
    return slot < FIXTURE_COUNT ? s_fx_frames[slot] : 0;
}

static void arm_fx(const fixture_t *f) {
    fx_player_t *p = &s_fx[f->id];
    if (p->addr != f->mesh_addr || p->effect != f->fx) {
        *p = (fx_player_t){.addr = f->mesh_addr, .effect = f->fx, .start_ms = now_ms()};
    }
    p->due_ms = 0;
}

static void dispatch_fx(void) {
    static int64_t next_send_ms;
    static unsigned cursor;
    int64_t now = now_ms();
    if (now < next_send_ms) return;
    for (unsigned n = 0; n < FIXTURE_COUNT; ++n) {
        unsigned slot = cursor;
        cursor = (cursor + 1) % FIXTURE_COUNT;
        fx_player_t *p = &s_fx[slot];
        if (!p->addr || now < p->due_ms) continue;
        p->due_ms = now + 100;
        fixture_view_t view;
        if (!fixture_state_output(slot, &view)) return;
        const fixture_t *f = &view.fixture;
        now = now_ms();
        uint8_t frame[10];
        if (f->id != slot || p->addr != f->mesh_addr || p->effect != f->fx ||
            view.blackout || !fixture_is_online_at(f, now) ||
            !fixture_fx_sample(f, &view.profile, view.master_dimmer,
                               (uint32_t)(now - p->start_ms), frame)) {
            p->addr = 0;
            continue;
        }
        if (p->sent && !memcmp(frame, p->last, sizeof(frame))) continue;
        if (!amaran_mesh_is_ready()) return;
        amaran_mesh_stats_t stats;
        amaran_pair_status_t pair;
        amaran_mesh_get_stats(&stats);
        amaran_mesh_get_pair_status(&pair);
        if (stats.scanning || amaran_pair_is_active(pair.state)) return;
        // One packet per turn, round robin across active lamps.
        next_send_ms = now + 40;
        if (amaran_mesh_send_fx_frame(slot, p->addr, frame) == ESP_OK) {
            memcpy(p->last, frame, sizeof(frame));
            p->sent = true;
            ++s_fx_frames[slot];
        }
        return;
    }
}

static void send_mesh_fixture(const fixture_t *queued, const char *action, bool power) {
    if (!queued || queued->id >= FIXTURE_COUNT) return;
    fixture_view_t view;
    if (!fixture_state_output(queued->id, &view)) return;
    const fixture_t *f = &view.fixture;
    if (!fixture_same_target(queued, f) || !fixture_is_online_at(f, now_ms())) return;
    if (!fixture_uses_mesh(f) || f->mesh_addr < 0x0002) return;
    fixture_state_mark_edit(f->id);

    uint8_t eff = fixture_scaled_intensity(f, view.master_dimmer);
    bool live = amaran_mesh_is_ready() && f->paired && (f->mesh_addr >= 0x0002);
    esp_err_t err = ESP_ERR_INVALID_STATE;

    if (f->proto == PROTO_AMARAN_MESH && f->mode == LIGHT_MODE_FX && f->on && !view.blackout) {
        if (live) {
            if (power) amaran_mesh_send_onoff(f->mesh_addr, true);
            arm_fx(f);
        }
        return;
    }
    s_fx[f->id].addr = 0;
    if (f->proto == PROTO_NANLITE_MESH) {
        if (live) {
            if (!f->on || view.blackout) {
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
        if (!live) return;
        if (!f->on && !power) fixture_state_stage_godox(f->id, f->mesh_addr);
        if (view.blackout || !f->on) {
            if (power) send_godox_power(f, false);
            return;
        }
        fixture_state_stage_godox(f->id, 0);
        // Both controls share one frame. Use the latest values if a delayed
        // brightness event crosses a CCT edit (or a power transition).
        if (power) {
            send_godox_power(f, true);
            vTaskDelay(pdMS_TO_TICKS(100));
            if (!fixture_state_output(queued->id, &view)) return;
        }
        if (f->on && !view.blackout && fixture_same_target(queued, f) &&
            fixture_is_online_at(f, now_ms())) {
            send_godox_settings(f, fixture_scaled_intensity(f, view.master_dimmer));
        }
        return;
    }

    if (live) {
        if (!f->on || view.blackout) {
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
    fixture_view_t view;
    if (!fixture_state_output(queued->id, &view)) return;
    const fixture_t *f = &view.fixture;
    if (f->proto != PROTO_NANLITE_UART || !fixture_same_target(queued, f) ||
        !fixture_is_online_at(f, now_ms())) return;
    fixture_state_mark_edit(f->id);

    uint8_t eff = fixture_scaled_intensity(f, view.master_dimmer);
    bool live = nanlite_gatt_is_connected(f->id);
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (live) {
        if (!f->on || view.blackout) {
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
            send_mesh_fixture(f, m->action, m->type == BLE_CMD_POWER || m->flag);
        } else if (f->proto == PROTO_NANLITE_UART) {
            send_nanlite_uart_fixture(f, m->action, m->type == BLE_CMD_POWER);
        } else if (f->proto == PROTO_BLE_GATT) {
            fixture_view_t view;
            if (!fixture_state_read(f->id, &view)) return;
            f = &view.fixture;
            uint8_t eff = fixture_scaled_intensity(f, view.master_dimmer);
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
    case BLE_CMD_MASTER_SYNC: {
        fixture_view_t view;
        for (int i = 0; i < FIXTURE_COUNT; i++) {
            if (!fixture_state_output(i, &view) || view.blackout) break;
            const fixture_t *f = &view.fixture;
            if (!f->paired || !f->on || !fixture_is_online_at(f, now_ms())) continue;
            if (f->proto == PROTO_NANLITE_UART) {
                fixture_state_mark_edit(i);
                nanlite_gatt_send_brightness(f->id, fixture_scaled_intensity(f, view.master_dimmer));
                vTaskDelay(pdMS_TO_TICKS(15));
            } else if (amaran_mesh_is_ready() && fixture_uses_mesh(f) && f->mesh_addr >= 0x0002) {
                fixture_state_mark_edit(i);
                if (f->proto == PROTO_AMARAN_MESH && f->mode == LIGHT_MODE_FX)
                    arm_fx(f);
                else if (f->proto == PROTO_GODOX_MESH)
                    send_godox_settings(f, fixture_scaled_intensity(f, view.master_dimmer));
                else
                    amaran_mesh_send_brightness(f->mesh_addr, fixture_scaled_intensity(f, view.master_dimmer));
                vTaskDelay(pdMS_TO_TICKS(15));
            }
        }
        ESP_LOGI(TAG, "[MASTER SYNC] Grand Master -> %u%%", m->master_dimmer);
        break;
    }
    case BLE_CMD_BLACKOUT: {
        fixture_view_t view;
        if (!fixture_state_selected(&view) || view.blackout != m->flag) break;
        fixture_state_mark_all();
        if (m->flag) {
            memset(s_fx, 0, sizeof(s_fx));
            if (amaran_mesh_is_ready()) {
                amaran_mesh_send_onoff(AMARAN_GROUP_ALL, false);
            }
            for (int i = 0; i < FIXTURE_COUNT; ++i) {
                if (!fixture_state_read(i, &view) || !view.blackout) break;
                const fixture_t *f = &view.fixture;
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
                if (!fixture_state_output(i, &view) || view.blackout) break;
                const fixture_t *f = &view.fixture;
                if (!f->paired) continue;
                if (f->proto == PROTO_NANLITE_UART) {
                    send_nanlite_uart_fixture(f, "解除熄灯", true);
                    vTaskDelay(pdMS_TO_TICKS(25));
                } else if (amaran_mesh_is_ready() && fixture_uses_mesh(f) && f->mesh_addr >= 0x0002) {
                    if (f->proto == PROTO_GODOX_MESH || f->proto == PROTO_NANLITE_MESH || f->mode == LIGHT_MODE_FX)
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
    case BLE_CMD_SCENE_APPLY: {
        fixture_view_t view;
        for (int i = 0; i < FIXTURE_COUNT; i++) {
            if (!fixture_state_read(i, &view) || view.blackout) break;
            const fixture_t *f = &view.fixture;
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
    }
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

// Keep only the latest continuous edit before it can fill the command queue.
// Never hold the cross-core lock while sending BLE frames or waiting on a queue.
static void coalesce(int slot, const ble_msg_t *msg) {
    portENTER_CRITICAL(&s_slot_lock);
    s_slots[slot].msg = *msg;
    s_slots[slot].pending = true;
    portEXIT_CRITICAL(&s_slot_lock);
}

void ble_emit_scene_frame(const fixture_t *f, bool power) {
    if (!s_queue || f->id >= FIXTURE_COUNT) return;
    fixture_state_mark_edit(f->id);
    ble_msg_t msg = {.type = BLE_CMD_FIXTURE_UPDATE, .fixture = *f, .action = "fade"};
    portENTER_CRITICAL(&s_slot_lock);
    throttle_entry_t *entry = &s_slots[f->id];
    // Preserve a pending Godox power edge while skipping intermediate frames.
    msg.flag = f->proto == PROTO_GODOX_MESH &&
        (power || (entry->pending && entry->msg.flag && fixture_same_target(&entry->msg.fixture, f)));
    entry->msg = msg;
    entry->pending = true;
    portEXIT_CRITICAL(&s_slot_lock);
}

static void dispatch_pending(void) {
    int64_t t = now_ms();
    portENTER_CRITICAL(&s_slot_lock);
    for (int i = 0; i < MAX_THROTTLE_SLOTS; ++i) {
        throttle_entry_t *entry = &s_slots[i];
        if (!entry->pending || t - entry->last_sent_ms < BLE_THROTTLE_MS) continue;
        ble_msg_t msg = entry->msg;
        entry->pending = false;
        entry->last_sent_ms = t;
        portEXIT_CRITICAL(&s_slot_lock);

        dispatch_ble_msg(&msg);
        t = now_ms();
        portENTER_CRITICAL(&s_slot_lock);
    }
    portEXIT_CRITICAL(&s_slot_lock);
}

static void ble_comm_task(void *arg) {
    (void)arg;
    ESP_LOGI(TAG, "Core %d BLE Dispatcher ready (Amaran + Godox + Nanlite + 60ms throttle, Wi-Fi disabled)", xPortGetCoreID());
    ble_msg_t msg;
    for (;;) {
        if (xQueueReceive(s_queue, &msg, pdMS_TO_TICKS(15)) == pdTRUE) dispatch_ble_msg(&msg);
        dispatch_pending();
        dispatch_fx();
    }
}

void ble_mock_driver_start(void) {
    if (s_queue) return;
    memset(s_slots, 0, sizeof(s_slots));
    s_queue = xQueueCreate(32, sizeof(ble_msg_t));
    xTaskCreatePinnedToCore(ble_comm_task, "ble_comm_task", 5120, NULL, 4, NULL, 0);
}

static void enqueue_msg(const ble_msg_t *m) {
    if (!s_queue) return;
    // Immediate commands supersede older edits, but not edits queued after them.
    portENTER_CRITICAL(&s_slot_lock);
    if (m->type == BLE_CMD_SCENE_APPLY || m->type == BLE_CMD_BLACKOUT) {
        for (int i = 0; i < MAX_THROTTLE_SLOTS; ++i) s_slots[i].pending = false;
    } else if (m->type == BLE_CMD_MASTER_SYNC) {
        s_slots[MASTER_SLOT].pending = false;
    } else if ((m->type == BLE_CMD_POWER || m->type == BLE_CMD_FIXTURE_UPDATE) &&
               m->fixture.id < FIXTURE_COUNT) {
        s_slots[m->fixture.id].pending = false;
    }
    portEXIT_CRITICAL(&s_slot_lock);
    if (xQueueSend(s_queue, m, 0) != pdTRUE) ESP_LOGW(TAG, "BLE queue full, command %d dropped", m->type);
}

void ble_mock_emit_fixture(const fixture_t *f, const char *action_desc, ble_update_policy_t policy) {
    scene_fade_cancel();
    if (!s_queue || !f || f->id >= FIXTURE_COUNT) return;
    ble_msg_t m = {.type = BLE_CMD_FIXTURE_UPDATE};
    // Prevent a poll from replacing a local edit while it waits for dispatch.
    fixture_state_mark_edit(f->id);
    m.fixture = *f;
    snprintf(m.action, sizeof(m.action), "%s", action_desc ? action_desc : "更新");
    if (policy == BLE_UPDATE_COALESCED) coalesce(f->id, &m);
    else enqueue_msg(&m);
}

void ble_emit_power(const fixture_t *f) {
    scene_fade_cancel();
    if (!f || f->id >= FIXTURE_COUNT) return;
    fixture_state_mark_edit(f->id);
    ble_msg_t m = {.type = BLE_CMD_POWER, .fixture = *f};
    snprintf(m.action, sizeof(m.action), "power=%d", f->on);
    enqueue_msg(&m);
}

void ble_mock_emit_master(uint8_t master_dimmer, bool immediate) {
    scene_fade_cancel();
    ble_msg_t m = {0};
    m.type = BLE_CMD_MASTER_SYNC;
    if (!s_queue) return;
    fixture_state_mark_all();
    m.master_dimmer = master_dimmer;
    if (immediate) enqueue_msg(&m);
    else coalesce(MASTER_SLOT, &m);
}

void ble_mock_emit_blackout(bool active) {
    scene_fade_cancel();
    ble_msg_t m = {0};
    fixture_state_mark_all();
    m.type = BLE_CMD_BLACKOUT;
    m.flag = active;
    enqueue_msg(&m);
}

void ble_mock_emit_scene_apply(const scene_t *sc) {
    if (!sc) return;
    ble_msg_t m = {0};
    fixture_state_mark_all();
    m.type = BLE_CMD_SCENE_APPLY;
    m.master_dimmer = sc->master_dimmer;
    snprintf(m.action, sizeof(m.action), "%s", sc->name);
    enqueue_msg(&m);
}

void ble_mock_emit_scene_save(const scene_t *sc) {
    if (!sc) return;
    ble_msg_t m = {0};
    m.type = BLE_CMD_SCENE_SAVE;
    m.master_dimmer = sc->master_dimmer;
    snprintf(m.action, sizeof(m.action), "%s", sc->name);
    enqueue_msg(&m);
}

void ble_mock_emit_flash_test(const fixture_t *f) {
    if (!f) return;
    ble_msg_t m = {0};
    m.type = BLE_CMD_FLASH_TEST;
    m.fixture = *f;
    enqueue_msg(&m);
}

void ble_mock_emit_reconnect(bool finished) {
    ble_msg_t m = {0};
    m.type = BLE_CMD_RECONNECT_ALL;
    m.flag = finished;
    enqueue_msg(&m);
}

void ble_mock_emit_sys(const char *msg) {
    ble_msg_t m = {0};
    m.type = BLE_CMD_SYS_INFO;
    snprintf(m.action, sizeof(m.action), "%s", msg ? msg : "");
    enqueue_msg(&m);
}
