#include "ble_mock_driver.h"
#include "amaran_mesh.h"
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
#define MAX_THROTTLE_SLOTS  16
#define LOCAL_GRACE_MS      1500

typedef struct {
    ble_cmd_type_t type;
    int throttle_slot;
    fixture_t fixture;
    uint8_t master_dimmer;
    bool flag;
    char action[48];
    char extra[64];
} ble_msg_t;

typedef struct {
    bool pending;
    int64_t last_sent_ms;
    ble_msg_t msg;
} throttle_entry_t;

static QueueHandle_t s_queue = NULL;
static throttle_entry_t s_slots[MAX_THROTTLE_SLOTS];
static volatile int64_t s_last_local_tx_ms[FIXTURE_COUNT];

static int64_t now_ms(void) {
    return esp_timer_get_time() / 1000;
}

static void send_amaran_fixture_real(const fixture_t *queued, const char *action) {
    if (!queued || queued->id >= FIXTURE_COUNT) return;
    const fixture_t *current = &g_console.fixtures[queued->id];
    // Ignore pending slider events if a different fixture/profile took over this slot.
    if (!current->paired || current->mesh_addr != queued->mesh_addr ||
        current->model != queued->model || current->type != queued->type) return;
    fixture_t output = *queued;
    fixture_limit_color(&output);
    const fixture_t *f = &output;
    if (f->proto != PROTO_AMARAN_MESH || f->mesh_addr < 0x0002) return;
    if (f->id < FIXTURE_COUNT) {
        s_last_local_tx_ms[f->id] = now_ms();
    }

    uint8_t eff = fixture_get_effective_intensity(f);
    bool live = amaran_mesh_is_ready() && f->paired && (f->mesh_addr >= 0x0002);
    esp_err_t err = ESP_ERR_INVALID_STATE;

    if (live) {
        if (!f->on || g_console.blackout) {
            err = amaran_mesh_send_onoff(f->mesh_addr, false);
        } else if (action && strstr(action, "开启电源")) {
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

static void dispatch_ble_msg(const ble_msg_t *m) {
    switch (m->type) {
    case BLE_CMD_FIXTURE_UPDATE: {
        const fixture_t *f = &m->fixture;
        if (f->proto == PROTO_AMARAN_MESH) {
            send_amaran_fixture_real(f, m->action);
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
        if (amaran_mesh_is_ready() && !g_console.blackout) {
            for (int i = 0; i < FIXTURE_COUNT; i++) {
                const fixture_t *f = &g_console.fixtures[i];
                if (f->proto == PROTO_AMARAN_MESH && f->on && f->mesh_addr >= 0x0002 &&
                    fixture_is_online_at(f, now_ms())) {
                    s_last_local_tx_ms[i] = now_ms();
                    amaran_mesh_send_brightness(f->mesh_addr, fixture_get_effective_intensity(f));
                    vTaskDelay(pdMS_TO_TICKS(15));
                }
            }
        }
        ESP_LOGI(TAG, "[MASTER SYNC] Grand Master -> %u%% | %s", m->master_dimmer, m->extra);
        break;
    case BLE_CMD_BLACKOUT:
        if (amaran_mesh_is_ready()) {
            int64_t t = now_ms();
            for (int i = 0; i < AMARAN_SLOT_COUNT; i++) s_last_local_tx_ms[i] = t;
            if (m->flag) {
                amaran_mesh_send_onoff(AMARAN_GROUP_ALL, false);
            } else {
                for (int i = 0; i < FIXTURE_COUNT; i++) {
                    const fixture_t *f = &g_console.fixtures[i];
                    if (f->proto == PROTO_AMARAN_MESH && f->mesh_addr >= 0x0002) {
                        amaran_mesh_send_onoff(f->mesh_addr, f->on);
                        vTaskDelay(pdMS_TO_TICKS(25));
                    }
                }
            }
        }
        ESP_LOGW(TAG, "[BROADCAST] %s", m->flag ? ">>> 全局 BLACKOUT 一键熄灯 <<<" : "解除 BLACKOUT，恢复输出");
        break;
    case BLE_CMD_SCENE_APPLY:
        if (amaran_mesh_is_ready()) {
            for (int i = 0; i < FIXTURE_COUNT; i++) {
                const fixture_t *f = &g_console.fixtures[i];
                if (f->proto == PROTO_AMARAN_MESH && f->mesh_addr >= 0x0002) {
                    send_amaran_fixture_real(f, "场景同步");
                    vTaskDelay(pdMS_TO_TICKS(35));
                }
            }
        }
        ESP_LOGI(TAG, "[Scene Sync] 一键应用场景 [%s] (Master:%u%%) -> 同步 5 台设备", m->action, m->master_dimmer);
        break;
    case BLE_CMD_SCENE_SAVE:
        ESP_LOGI(TAG, "[NVS Flash] 已将当前 5 盏灯状态(Master %u%%)覆写保存至 [%s]", m->master_dimmer, m->action);
        break;
    case BLE_CMD_FLASH_TEST: {
        char grp = (char)('A' + (m->fixture.group_idx & 3));
        ESP_LOGW(TAG, "[Godox 2.4G] %s (Grp %c) -> >>> 触发 TEST 引闪测试 <<<", m->fixture.name, grp);
        break;
    }
    case BLE_CMD_RECONNECT_ALL:
        if (!m->flag) {
            ESP_LOGI(TAG, "[BLE Scan] 正在轮询 Amaran Sidus Mesh 节点状态...");
            amaran_mesh_poll_all();
        } else {
            ESP_LOGI(TAG, "[BLE Scan] BLE 节点状态刷新完成");
        }
        break;
    case BLE_CMD_SYS_INFO:
        ESP_LOGI(TAG, "[SYS] %s", m->action);
        break;
    }
}

void ble_driver_on_amaran_status(uint16_t src_addr, int8_t rssi, const amaran_status_t *st) {
    if (!st || !st->valid) return;
    int idx = console_model_find_by_mesh_addr(src_addr);
    if (idx < 0 || idx >= FIXTURE_COUNT) return;

    fixture_t *f = &g_console.fixtures[idx];
    const fixture_t before = *f;
    if (st->is_hs && !f->model && f->type != FIXTURE_TYPE_RGB_CCT && amaran_mesh_confirm_color(f->id, src_addr)) {
        f->type = FIXTURE_TYPE_RGB_CCT;
    }
    int64_t t = now_ms();
    f->rssi = rssi;
    f->connected = true;
    f->last_seen_ms = t;

    // Outside local-edit grace window: mirror real fixture changes (physical knob / iPad app) into UI
    if (t - s_last_local_tx_ms[idx] > LOCAL_GRACE_MS) {
        f->on = st->on;
        uint8_t pct = (uint8_t)((st->intensity + 5) / 10);
        if (pct > 100) pct = 100;
        f->intensity = pct;
        if (st->is_hs && f->type == FIXTURE_TYPE_RGB_CCT) {
            if (f->mode != LIGHT_MODE_WHEEL) f->mode = LIGHT_MODE_HSI;
            f->hue = st->hue;
            f->sat = st->sat;
        } else if (!st->is_hs) {
            f->mode = LIGHT_MODE_CCT;
            if (amaran_limit_cct(amaran_profile(f->model), st->cct_kelvin) == st->cct_kelvin) {
                f->cct = st->cct_kelvin;
            }
            f->gm = fixture_gm_scale(f) == GM_NONE ? 0 : (int8_t)(st->gm * 10);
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

static void ble_comm_task(void *arg) {
    (void)arg;
    ESP_LOGI(TAG, "Core %d BLE Dispatcher ready (Amaran Sidus Mesh + 60ms throttle, Wi-Fi disabled)", xPortGetCoreID());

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

void ble_mock_emit_master(uint8_t master_dimmer, bool immediate) {
    ble_msg_t m = {0};
    m.type = BLE_CMD_MASTER_SYNC;
    m.throttle_slot = immediate ? -1 : 15;
    m.master_dimmer = master_dimmer;
    snprintf(m.extra, sizeof(m.extra), "300c:%u%% 120c:%u%% 25c:%u%% MB100:%u%%",
             fixture_get_effective_intensity(&g_console.fixtures[0]),
             fixture_get_effective_intensity(&g_console.fixtures[1]),
             fixture_get_effective_intensity(&g_console.fixtures[2]),
             fixture_get_effective_intensity(&g_console.fixtures[3]));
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
