#include "console_ota.h"
#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "debug_bridge.h"
#include "ble_mock_driver.h"
#include "amaran_mesh.h"
#include "nanlite_gatt.h"
#include <ctype.h>
#include <strings.h>
#include "board_config.h"
#include "display_lvgl.h"
#include "fixture_state.h"
#include "gt911_touch.h"
#include "ui_console.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "driver/usb_serial_jtag.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_rom_crc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static SemaphoreHandle_t s_tx_mutex = NULL;
static volatile bool s_snap_active = false;

// A disconnected host can leave the TX ring full. Bound both stalls and
// total capture time so the debug task can release the framebuffer and mutex.
static bool raw_write_all(const uint8_t *data, size_t len) {
    const int64_t deadline = esp_timer_get_time() + 15000000;
    unsigned stalls = 0;
    size_t sent = 0;
    while (sent < len && esp_timer_get_time() < deadline) {
        size_t chunk = (len - sent > 2048) ? 2048 : (len - sent);
        int w = usb_serial_jtag_write_bytes(data + sent, chunk, pdMS_TO_TICKS(500));
        if (w > 0) {
            sent += (size_t)w;
            stalls = 0;
        } else if (++stalls >= 3) {
            return false;
        } else {
            vTaskDelay(1);
        }
    }
    return sent == len;
}

static void debug_reply(const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if (n >= (int)sizeof(buf)) n = (int)sizeof(buf) - 1;

    if (s_tx_mutex && xSemaphoreTake(s_tx_mutex, pdMS_TO_TICKS(200)) == pdTRUE) {
        if (!s_snap_active) {
            raw_write_all((const uint8_t *)buf, (size_t)n);
        }
        xSemaphoreGive(s_tx_mutex);
    }
}

static int custom_log_vprintf(const char *fmt, va_list ap) {
    if (s_snap_active) {
        return 0;
    }
    char buf[320];
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    if (n <= 0) return n;
    if (n >= (int)sizeof(buf)) n = (int)sizeof(buf) - 1;

    if (s_tx_mutex && xSemaphoreTake(s_tx_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        if (!s_snap_active) {
            usb_serial_jtag_write_bytes(buf, (size_t)n, pdMS_TO_TICKS(20));
        }
        xSemaphoreGive(s_tx_mutex);
    }
    return n;
}

static void handle_snap(void) {
    if (!s_tx_mutex) return;
    if (xSemaphoreTake(s_tx_mutex, pdMS_TO_TICKS(1000)) != pdTRUE) return;
    s_snap_active = true;
    usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(100));
    vTaskDelay(pdMS_TO_TICKS(15));

    uint16_t *cap = heap_caps_malloc(LCD_FRAME_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!cap) {
        s_snap_active = false;
        const char *err = "ERR:PSRAM_ALLOC\n";
        raw_write_all((const uint8_t *)err, strlen(err));
        xSemaphoreGive(s_tx_mutex);
        return;
    }

    fixture_view_t view;
    bool locked = display_lvgl_lock(1500);
    bool captured = locked && display_lvgl_capture_fb(cap, 1500) && fixture_state_selected(&view);
    if (locked) display_lvgl_unlock();
    if (!captured) {
        heap_caps_free(cap);
        s_snap_active = false;
        const char *err = "ERR:CAPTURE_TIMEOUT\n";
        raw_write_all((const uint8_t *)err, strlen(err));
        xSemaphoreGive(s_tx_mutex);
        return;
    }

    const uint8_t *payload = (const uint8_t *)cap;
    uint32_t crc = esp_rom_crc32_le(0, payload, LCD_FRAME_BYTES);

    struct __attribute__((packed)) {
        char magic[8];
        uint16_t width;
        uint16_t height;
        uint8_t active_tab;
        uint8_t selected_id;
        uint8_t blackout;
        uint8_t master_dimmer;
        uint32_t payload_bytes;
        uint32_t crc32;
    } hdr;

    memcpy(hdr.magic, "LIGHTFB1", 8);
    hdr.width = LCD_H_RES;
    hdr.height = LCD_V_RES;
    hdr.active_tab = (uint8_t)view.active_tab;
    hdr.selected_id = view.selected_fixture_id;
    hdr.blackout = view.blackout ? 1 : 0;
    hdr.master_dimmer = view.master_dimmer;
    hdr.payload_bytes = LCD_FRAME_BYTES;
    hdr.crc32 = crc;

    if (raw_write_all((const uint8_t *)&hdr, sizeof(hdr)) &&
        raw_write_all(payload, LCD_FRAME_BYTES)) {
        usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(500));
    }

    heap_caps_free(cap);
    vTaskDelay(pdMS_TO_TICKS(20));
    s_snap_active = false;
    xSemaphoreGive(s_tx_mutex);
}

static const char *slot_transport(uint8_t slot) {
    if (slot >= AMARAN_SLOT_COUNT || !amaran_mesh_get_cfg()->slot_paired[slot]) return "none";
    switch (amaran_mesh_nanlite_transport(slot)) {
    case NANLITE_TRANSPORT_UART: return "nanlite-uart";
    case NANLITE_TRANSPORT_MESH: return amaran_mesh_nanlite_full_state(slot) ? "nanlite-mesh-full" : "nanlite-mesh";
    default: return godox_saved(amaran_mesh_get_cfg()->slot_kind[slot]) ? "godox" : "sidus";
    }
}

static bool lock_console(void) {
    if (display_lvgl_lock(500)) return true;
    debug_reply("ERR:CONSOLE_BUSY\n");
    return false;
}

static void handle_state(void) {
    const display_stats_t display = display_lvgl_get_stats();
    size_t free_psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    size_t free_sram = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    fixture_view_t view;
    if (!lock_console()) return;
    if (!fixture_state_selected(&view)) {
        display_lvgl_unlock();
        debug_reply("ERR:BAD_ID\n");
        return;
    }
    const fixture_t *sel = &view.fixture;
    const amaran_profile_t *profile = &view.profile;
    bool manual = fixture_uses_nanlite(sel) ? amaran_mesh_nanlite_manual(sel->id) :
                  amaran_mesh_model_override(sel->id) != AMARAN_UNKNOWN;
    const char *transport = slot_transport(sel->id);
    display_lvgl_unlock();
    debug_reply(
        "STATE {\"tab\":%d,\"sel\":%u,\"blackout\":%d,\"master\":%u,\"bright\":%u,"
        "\"t_ms\":%lu,\"frames\":%lu,\"flips\":%lu,\"reads\":%lu,\"timeouts\":%lu,"
        "\"scene\":%d,\"vsync\":%lu,\"psram_kb\":%u,\"sram_kb\":%u,"
        "\"sel_on\":%d,\"gd_power_source\":%d,\"sel_mode\":%d,\"sel_int\":%u,\"sel_cct\":%u,\"sel_gm\":%d,"
        "\"sel_hue\":%u,\"sel_sat\":%u,\"sel_fx\":%u,\"sel_fx_speed\":%u,\"sel_fx_frames\":%lu,\"sel_pwr_idx\":%u,"
        "\"model\":\"%s\",\"manual\":%d,\"min_k\":%u,\"max_k\":%u,\"transport\":\"%s\",\"feedback_drops\":%lu}\n",
        (int)view.active_tab,
        view.selected_fixture_id,
        view.blackout ? 1 : 0,
        view.master_dimmer,
        view.brightness,
        (unsigned long)(esp_timer_get_time() / 1000),
        (unsigned long)display.frames, (unsigned long)display.flips,
        (unsigned long)display.reads, (unsigned long)display.timeouts,
        (int)view.active_scene_id,
        (unsigned long)display.vsync,
        (unsigned)(free_psram / 1024),
        (unsigned)(free_sram / 1024),
        sel->on ? 1 : 0, (int)sel->power_source,
        (int)sel->mode,
        sel->intensity,
        sel->cct,
        sel->gm,
        sel->hue,
        sel->sat,
        sel->fx, sel->fx_speed, (unsigned long)ble_driver_fx_frames(sel->id),
        sel->power_idx, profile->name, manual, profile->min_k, profile->max_k, transport,
        (unsigned long)view.feedback_drops
    );
}

static bool parse_hex16(const char *hex, uint8_t out[16]) {
    if (!hex || strlen(hex) != 32) return false;
    for (int i = 0; i < 16; i++) {
        unsigned int byte = 0;
        if (!isxdigit((unsigned char)hex[i * 2]) || !isxdigit((unsigned char)hex[i * 2 + 1]) ||
            sscanf(hex + i * 2, "%2x", &byte) != 1) return false;
        out[i] = (uint8_t)byte;
    }
    return true;
}

static void handle_mesh_cmd(const char *arg) {
    if (strcmp(arg, "STATUS") == 0) {
        amaran_mesh_stats_t st;
        amaran_mesh_get_stats(&st);
        fixture_overview_t overview;
        if (!fixture_state_overview(&overview)) {
            debug_reply("ERR:CONSOLE_BUSY\n");
            return;
        }
        char slots_json[512];
        size_t pos = 0;
        for (int i = 0; i < AMARAN_SLOT_COUNT && pos < sizeof(slots_json); i++) {
            int w = snprintf(slots_json + pos, sizeof(slots_json) - pos,
                             "%s{\"addr\":\"0x%04X\",\"on\":%u,\"rssi\":%d}",
                             i > 0 ? "," : "",
                             overview.address[i], (unsigned)((overview.online_mask >> i) & 1u),
                             overview.rssi[i]);
            if (w <= 0) break;
            pos += (size_t)w < sizeof(slots_json) - pos ? (size_t)w : sizeof(slots_json) - pos - 1;
        }
        debug_reply(
            "MESH {\"bt\":%d,\"cfg\":%d,\"prov\":%d,\"local\":%d,\"scan\":%d,\"node\":\"0x%04X\",\"iv\":%lu,"
            "\"tx\":%lu,\"tx_err\":%lu,\"rx\":%lu,\"paired\":%u,\"slots\":[%s]}\n",
            st.bt_ready ? 1 : 0, st.configured ? 1 : 0, st.provisioned ? 1 : 0,
            st.local_prov ? 1 : 0, st.scanning ? 1 : 0,
            st.node_addr, (unsigned long)st.iv_index,
            (unsigned long)st.tx_count, (unsigned long)st.tx_err_count, (unsigned long)st.rx_snoop_count,
            overview.paired_count, slots_json);
        return;
    }

    if (strcmp(arg, "TEST LIST") == 0) {
        debug_reply("TEST_CAP 1\n");
        for (unsigned i = 0; i < FIXTURE_COUNT; ++i) {
            fixture_view_t view;
            if (!fixture_state_read(i, &view)) {
                debug_reply("ERR:CONSOLE_BUSY\n");
                return;
            }
            const fixture_t *f = &view.fixture;
            if (!f->paired) continue;
            const amaran_profile_t *p = &view.profile;
            debug_reply("TEST_SLOT %u eligible=%d level=%u model=%s transport=%s\n",
                        i, ble_driver_can_test_pulse(i), f->intensity,
                        p && p->name[0] ? p->name : "-", slot_transport(i));
        }
        debug_reply("TEST_LIST_END\n");
        return;
    }
    if (strncmp(arg, "TEST PULSE ", 11) == 0) {
        unsigned slot;
        char extra;
        if (sscanf(arg + 11, "%u%c", &slot, &extra) != 1 || slot >= FIXTURE_COUNT) {
            debug_reply("ERR:MESH_TEST_SLOT\n");
            return;
        }
        ble_test_pulse_result_t r = ble_driver_test_pulse(slot);
        debug_reply("TEST_RESULT slot=%u status=%s original=%u reduced=%u restore=%d\n",
                    slot,r.status,r.original,r.reduced,r.restore_sent);
        return;
    }

    if (strcmp(arg, "SLOTS") == 0) {
        const amaran_mesh_cfg_t *cfg = amaran_mesh_get_cfg();
        for (int i = 0; i < AMARAN_SLOT_COUNT; ++i) {
            fixture_view_t view;
            if (!lock_console()) return;
            bool paired = fixture_state_read(i, &view) && view.fixture.paired;
            uint8_t mac[6];
            char name[sizeof(cfg->slot_name[i])];
            memcpy(mac, cfg->slot_mac[i], sizeof(mac));
            memcpy(name, cfg->slot_name[i], sizeof(name));
            name[sizeof(name)-1] = 0;
            const char *transport = slot_transport(i);
            display_lvgl_unlock();
            if (!paired) continue;
            debug_reply("SLOT %d %02X:%02X:%02X:%02X:%02X:%02X addr=0x%04X model=%s name=%s transport=%s\n",
                        i, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], view.fixture.mesh_addr,
                        view.profile.name, name, transport);
        }
        return;
    }

    if (strcmp(arg, "SCAN ON") == 0) {
        amaran_mesh_scan_start();
        debug_reply("OK:MESH_SCAN=1\n");
        return;
    }

    if (strcmp(arg, "SCAN OFF") == 0) {
        amaran_mesh_scan_stop();
        debug_reply("OK:MESH_SCAN=0\n");
        return;
    }

    if (strcmp(arg, "SCAN LIST") == 0) {
        amaran_scan_dev_t list[AMARAN_SCAN_MAX_DEVS];
        int n = amaran_mesh_get_scan_list(list, AMARAN_SCAN_MAX_DEVS);
        debug_reply("SCAN_COUNT %d\n", n);
        for (int i = 0; i < n; i++) {
            static const char *brands[] = {"unknown", "amaran", "sidus", "godox", "nanlite", "conflict"};
            const fixture_identity_t *id = &list[i].identity;
            debug_reply("SCAN_DEV %d %02X:%02X:%02X:%02X:%02X:%02X rssi=%d bearer=%s name=%s brand=%s model=%s manual=%d radio=%04X pairable=%d proxy=%04X net=%s ver=%u-%u:%u restore=%d\n",
                        i,
                        list[i].addr[0], list[i].addr[1], list[i].addr[2],
                        list[i].addr[3], list[i].addr[4], list[i].addr[5],
                        list[i].rssi,
                        list[i].bearer == 1 ? "PB-ADV" : list[i].bearer == 2 ? "PB-GATT" :
                        list[i].bearer == FIXTURE_BEARER_BLE_UART ? "BLE-UART" : "-",
                        list[i].name[0] ? list[i].name : "-", brands[id->brand],
                        id->profile && id->profile->name[0] ? id->profile->name : "-", id->manual, list[i].radio,
                        !list[i].paired && fixture_can_pair(*id, list[i].bearer, list[i].uuid), list[i].proxy_addr,
                        list[i].same_network ? "same" : list[i].other_network ? "other" : "-",
                        list[i].live_ver.valid ? list[i].live_ver.min_k : 0,
                        list[i].live_ver.valid ? list[i].live_ver.max_k : 0,
                        list[i].live_ver.valid ? (unsigned)list[i].live_ver.kind : 2u,
                        list[i].can_restore);
        }
        return;
    }

    if (strcmp(arg, "PAIR STATUS") == 0) {
        amaran_pair_status_t ps;
        amaran_mesh_get_pair_status(&ps);
        debug_reply("PAIR {\"state\":%d,\"slot\":%u,\"addr\":\"0x%04X\",\"msg\":\"%s\"}\n",
                    (int)ps.state, ps.target_slot, ps.assigned_addr, ps.status_msg);
        return;
    }

    if (strncmp(arg, "PAIR ", 5) == 0) {
        int a = -1, b = -1;
        int n = sscanf(arg + 5, "%d %d", &a, &b);
        esp_err_t err;
        if (n == 1) {
            err = amaran_mesh_pair_auto(a);
        } else if (n == 2 && a >= 0 && a < AMARAN_SLOT_COUNT) {
            err = amaran_mesh_pair_start((uint8_t)a, b);
        } else {
            debug_reply("ERR:MESH_PAIR_USAGE: MESH PAIR <scan_idx>\n");
            return;
        }
        if (err == ESP_OK) {
            debug_reply("OK:MESH_PAIR\n");
        } else {
            debug_reply("ERR:MESH_PAIR:%s\n", esp_err_to_name(err));
        }
        return;
    }

    if (strncmp(arg, "CFG ", 4) == 0) {
        char nk_hex[40] = {0}, ak_hex[40] = {0};
        unsigned long iv = 0;
        unsigned int node = 0x0010;
        int n = sscanf(arg + 4, "%39s %39s %lx %x", nk_hex, ak_hex, &iv, &node);
        uint8_t nk[16], ak[16];
        if (n < 2 || !parse_hex16(nk_hex, nk) || !parse_hex16(ak_hex, ak)) {
            debug_reply("ERR:MESH_CFG_USAGE: MESH CFG <32hex_netkey> <32hex_appkey> [iv_hex] [node_hex]\n");
            return;
        }
        esp_err_t err = amaran_mesh_set_keys(nk, ak, (uint32_t)iv, (uint16_t)node);
        if (err == ESP_OK) {
            ui_console_notify_remote_state();
            debug_reply("OK:MESH_CFG node=0x%04X iv=0x%08lX prov=%d\n",
                        amaran_mesh_get_cfg()->node_addr, iv, amaran_mesh_is_ready() ? 1 : 0);
        } else {
            debug_reply("ERR:MESH_CFG:%s\n", esp_err_to_name(err));
        }
        return;
    }

    if (strncmp(arg, "LIGHT ", 6) == 0) {
        int slot = -1;
        char addr_str[16] = {0};
        char name_str[32] = {0};
        int n = sscanf(arg + 6, "%d %15s %31[^\n]", &slot, addr_str, name_str);
        if (n < 2 || slot < 0 || slot >= AMARAN_SLOT_COUNT) {
            debug_reply("ERR:MESH_LIGHT_USAGE: MESH LIGHT <0..%d> <addr> [name]\n", AMARAN_SLOT_COUNT - 1);
            return;
        }
        unsigned long addr = strtoul(addr_str, NULL, 0);
        if (addr < 2 || addr > 0x7FFF) {
            debug_reply("ERR:BAD_MESH_ADDR\n");
            return;
        }
        if (!lock_console()) return;
        esp_err_t err = amaran_mesh_set_slot((uint8_t)slot, (uint16_t)addr, n >= 3 ? name_str : NULL);
        if (err == ESP_OK) {
            console_model_sync_amaran_cfg();
            ui_console_notify_remote_state();
            fixture_view_t view;
            bool ready = fixture_state_read(slot, &view);
            display_lvgl_unlock();
            debug_reply("OK:MESH_LIGHT slot=%d addr=0x%04X name=%s\n",
                        slot, (unsigned)addr, ready ? view.fixture.name : "");
        } else {
            display_lvgl_unlock();
            debug_reply("ERR:MESH_LIGHT:%s\n", esp_err_to_name(err));
        }
        return;
    }

    if (strncmp(arg, "NANLITE MODEL ", 14) == 0) {
        int slot = -1;
        char name[32] = {0};
        if (sscanf(arg + 14, "%d %31[^\n]", &slot, name) != 2 || slot < 0 || slot >= AMARAN_SLOT_COUNT) {
            debug_reply("ERR:NANLITE_MODEL_USAGE\n");
            return;
        }
        const nanlite_model_t *m = !strcasecmp(name, "generic") ? nanlite_model_by_id(0) : nanlite_identify(name);
        if (!lock_console()) return;
        if (!m || amaran_mesh_set_nanlite_model(slot, m->id) != ESP_OK) {
            display_lvgl_unlock();
            debug_reply("ERR:BAD_NANLITE_MODEL\n");
            return;
        }
        console_model_sync_amaran_cfg();
        ui_console_notify_remote_state();
        display_lvgl_unlock();
        debug_reply("OK:NANLITE_MODEL slot=%d model=%u\n", slot, (unsigned)m->id);
        return;
    }

    if (strncmp(arg, "NANLITE ", 8) == 0) {
        // Usage: MESH NANLITE <slot> <uart|mesh> <addr_or_mac> [model_name]
        int slot = -1;
        char mode_str[12] = {0};
        char target_str[24] = {0};
        char name_str[32] = {0};
        int n = sscanf(arg + 8, "%d %11s %23s %31[^\n]", &slot, mode_str, target_str, name_str);
        if (n < 3 || slot < 0 || slot >= AMARAN_SLOT_COUNT) {
            debug_reply("ERR:MESH_NANLITE_USAGE: MESH NANLITE <0..%d> <uart|mesh> <mac|addr> [model]\n", AMARAN_SLOT_COUNT - 1);
            return;
        }
        nanlite_transport_t tr = (strcasecmp(mode_str, "uart") == 0) ? NANLITE_TRANSPORT_UART :
                                 (strcasecmp(mode_str, "mesh") == 0) ? NANLITE_TRANSPORT_MESH : NANLITE_TRANSPORT_NONE;
        if (tr == NANLITE_TRANSPORT_NONE) {
            debug_reply("ERR:BAD_NANLITE_TRANSPORT\n");
            return;
        }
        uint16_t uaddr = 0;
        uint8_t mac[6] = {0};
        if (tr == NANLITE_TRANSPORT_MESH) {
            char *end;
            unsigned long a = strtoul(target_str, &end, 0);
            if (*end || a < 2 || a > 0x7FFF) {
                debug_reply("ERR:BAD_MESH_ADDR\n");
                return;
            }
            uaddr = (uint16_t)a;
        } else {
            unsigned m[6];
            int used = 0;
            if (strlen(target_str) != 17 || strspn(target_str, "0123456789abcdefABCDEF:") != 17 ||
                sscanf(target_str, "%2x:%2x:%2x:%2x:%2x:%2x%n", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5], &used) != 6 || used != 17) {
                debug_reply("ERR:BAD_MAC\n");
                return;
            }
            for (int i = 0; i < 6; ++i) mac[i] = (uint8_t)m[i];
        }
        const nanlite_model_t *nm = (n >= 4) ? nanlite_identify(name_str) : NULL;
        if (n >= 4 && !nm) {
            debug_reply("ERR:BAD_NANLITE_MODEL\n");
            return;
        }
        uint8_t mid = nm ? (uint8_t)nm->id : NANLITE_MODEL_UNKNOWN;
        if (!lock_console()) return;
        esp_err_t err = amaran_mesh_set_nanlite_slot((uint8_t)slot, tr, mid, uaddr, mac, 0, NULL);
        if (err == ESP_OK) {
            console_model_sync_amaran_cfg();
            ui_console_notify_remote_state();
            fixture_view_t view;
            bool ready = fixture_state_read(slot, &view);
            display_lvgl_unlock();
            debug_reply("OK:MESH_NANLITE slot=%d tr=%s model=%u name=%s\n",
                        slot, tr == NANLITE_TRANSPORT_UART ? "uart" : "mesh",
                        mid, ready ? view.fixture.name : "");
        } else {
            display_lvgl_unlock();
            debug_reply("ERR:MESH_NANLITE:%s\n", esp_err_to_name(err));
        }
        return;
    }

    if (strncmp(arg, "POLL", 4) == 0) {
        if (!amaran_mesh_is_ready()) {
            debug_reply("ERR:MESH_NOT_PROVISIONED\n");
            return;
        }
        amaran_mesh_poll_all();
        nanlite_gatt_poll_all();
        debug_reply("OK:MESH_POLL\n");
        return;
    }

    if (strcmp(arg, "CLEAR") == 0) {
        if (!lock_console()) return;
        amaran_mesh_clear_keys();
        console_model_sync_amaran_cfg();
        ui_console_notify_remote_state();
        display_lvgl_unlock();
        debug_reply("OK:MESH_CLEAR\n");
        return;
    }

    debug_reply("ERR:MESH_UNKNOWN\n");
}

static void process_command(const char *line) {
    if (strcmp(line, "PING") == 0) {
        debug_reply("PONG\n");
        return;
    }
    if (strcmp(line, "SNAP") == 0) {
        handle_snap();
        return;
    }
    if (strcmp(line, "OTA STATUS") == 0) {
        const esp_partition_t *running = esp_ota_get_running_partition();
        debug_reply("OTA mode=%s version=%s slot=%s available=%u\n",
                    console_ota_active() ? "update" : "normal",
                    esp_app_get_description()->version, running->label, console_ota_available());
        return;
    }
    if (console_ota_active()) {
        // Keep diagnostics read-only. Installation requires a physical press.
        if (!strcmp(line, "OTA CANCEL")) {
            console_ota_cancel();
            debug_reply("OK:OTA_CANCEL\n");
        } else debug_reply("ERR:OTA_ACTIVE\n");
        return;
    }
    if (strcmp(line, "STATE") == 0) {
        handle_state();
        return;
    }
    if (strncmp(line, "MESH ", 5) == 0) {
        handle_mesh_cmd(line + 5);
        return;
    }

    if (strncmp(line, "TAB ", 4) == 0) {
        const char *arg = line + 4;
        ui_tab_t tab = TAB_CONTROL;
        if (strcmp(arg, "control") == 0 || strcmp(arg, "0") == 0) tab = TAB_CONTROL;
        else if (strcmp(arg, "mixer") == 0 || strcmp(arg, "1") == 0) tab = TAB_MIXER;
        else if (strcmp(arg, "scenes") == 0 || strcmp(arg, "2") == 0) tab = TAB_SCENES;
        else if (strcmp(arg, "settings") == 0 || strcmp(arg, "3") == 0) tab = TAB_SETTINGS;
        if (!lock_console()) return;
        ui_console_switch_tab(tab);
        display_lvgl_unlock();
        debug_reply("OK:TAB=%d\n", (int)tab);
        return;
    }

    if (strncmp(line, "SELECT ", 7) == 0) {
        int id = atoi(line + 7);
        if (id >= 0 && id < FIXTURE_COUNT) {
            if (!lock_console()) return;
            ui_console_select_fixture((uint8_t)id);
            display_lvgl_unlock();
            debug_reply("OK:SELECT=%d\n", id);
        } else {
            debug_reply("ERR:BAD_ID\n");
        }
        return;
    }

    if (strcmp(line, "RESET") == 0) {
        if (!lock_console()) return;
        console_model_reset_defaults();
        console_model_sync_amaran_cfg();
        ui_console_refresh_all();
        display_lvgl_unlock();
        debug_reply("OK:RESET\n");
        return;
    }

    if (strncmp(line, "TAP ", 4) == 0) {
        int x = 0, y = 0;
        if (sscanf(line + 4, "%d %d", &x, &y) == 2) {
            gt911_inject_set(true, true, (int16_t)x, (int16_t)y);
            vTaskDelay(pdMS_TO_TICKS(100));
            gt911_inject_set(true, false, (int16_t)x, (int16_t)y);
            vTaskDelay(pdMS_TO_TICKS(120));
            gt911_inject_set(false, false, 0, 0);
            debug_reply("OK:TAP %d %d\n", x, y);
        } else {
            debug_reply("ERR:TAP_ARGS\n");
        }
        return;
    }

    if (strncmp(line, "LONGPRESS ", 10) == 0) {
        int x = 0, y = 0, ms = 1350;
        int n = sscanf(line + 10, "%d %d %d", &x, &y, &ms);
        if (n >= 2) {
            if (ms < 100) ms = 100;
            if (ms > 5000) ms = 5000;
            gt911_inject_set(true, true, (int16_t)x, (int16_t)y);
            vTaskDelay(pdMS_TO_TICKS(ms));
            gt911_inject_set(true, false, (int16_t)x, (int16_t)y);
            vTaskDelay(pdMS_TO_TICKS(80));
            gt911_inject_set(false, false, 0, 0);
            debug_reply("OK:LONGPRESS %d %d %d\n", x, y, ms);
        } else {
            debug_reply("ERR:LONGPRESS_ARGS\n");
        }
        return;
    }

    if (strncmp(line, "DRAG ", 5) == 0) {
        int x1 = 0, y1 = 0, x2 = 0, y2 = 0, ms = 260;
        int n = sscanf(line + 5, "%d %d %d %d %d", &x1, &y1, &x2, &y2, &ms);
        if (n >= 4) {
            if (ms < 60) ms = 60;
            if (ms > 3000) ms = 3000;
            int steps = ms / 15;
            if (steps < 4) steps = 4;
            for (int i = 0; i <= steps; i++) {
                int cx = x1 + ((x2 - x1) * i) / steps;
                int cy = y1 + ((y2 - y1) * i) / steps;
                gt911_inject_set(true, true, (int16_t)cx, (int16_t)cy);
                vTaskDelay(pdMS_TO_TICKS(15));
            }
            gt911_inject_set(true, false, (int16_t)x2, (int16_t)y2);
            vTaskDelay(pdMS_TO_TICKS(60));
            gt911_inject_set(false, false, 0, 0);
            debug_reply("OK:DRAG %d %d -> %d %d\n", x1, y1, x2, y2);
        } else {
            debug_reply("ERR:DRAG_ARGS\n");
        }
        return;
    }

    debug_reply("ERR:UNKNOWN_CMD\n");
}

static void debug_rx_task(void *arg) {
    (void)arg;
    char line[128];
    size_t pos = 0;
    bool invalid = false;
    uint8_t rx_buf[64];

    for (;;) {
        int n = usb_serial_jtag_read_bytes(rx_buf, sizeof(rx_buf), pdMS_TO_TICKS(50));
        if (n <= 0) continue;
        for (int i = 0; i < n; i++) {
            char c = (char)rx_buf[i];
            if (c == '\r') continue;
            if (c == '\n') {
                line[pos] = '\0';
                if (invalid) debug_reply("ERR:INVALID_LINE\n");
                else if (pos > 0) process_command(line);
                pos = 0;
                invalid = false;
            } else if (pos >= sizeof(line) - 1 || c == '\0') {
                // Never execute a truncated prefix of a command.
                invalid = true;
            } else if (!invalid) {
                line[pos++] = c;
            }
        }
    }
}

void debug_bridge_start(void) {
    s_tx_mutex = xSemaphoreCreateMutex();

    usb_serial_jtag_driver_config_t cfg = {
        .rx_buffer_size = 1024,
        .tx_buffer_size = 8192,
    };
    if (!usb_serial_jtag_is_driver_installed()) {
        ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&cfg));
    }

    esp_log_set_vprintf(custom_log_vprintf);

    // SNAP can run a synchronous LVGL refresh on this task's stack.
    xTaskCreatePinnedToCore(debug_rx_task, "debug_bridge", 8192, NULL, 3, NULL, 0);
}
