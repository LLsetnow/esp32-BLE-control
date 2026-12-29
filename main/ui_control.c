#include "ui_internal.h"
#include "scene_fade.h"

static bool s_selection_pending;
static lv_obj_t *s_cards[FIXTURE_COUNT];
static lv_obj_t *s_control_panel;
static lv_obj_t *s_model_picker;
// Dynamic references inside active page for fast drag updates (zero page rebuild!)
static lv_obj_t *s_card_bars[FIXTURE_COUNT] = {0};
static lv_obj_t *s_card_metas[FIXTURE_COUNT] = {0};

static lv_obj_t *s_flash_main = NULL;
static lv_obj_t *s_flash_sub = NULL;
static lv_obj_t *s_val_int = NULL;
static lv_obj_t *s_fill_int = NULL;
static lv_obj_t *s_val_cct = NULL;
static lv_obj_t *s_thumb_cct = NULL;
static lv_obj_t *s_val_gm = NULL;
static lv_obj_t *s_thumb_gm = NULL;
static lv_obj_t *s_val_hue = NULL;
static lv_obj_t *s_thumb_hue = NULL;
static lv_obj_t *s_val_sat = NULL;
static lv_obj_t *s_fill_sat = NULL;
static lv_obj_t *s_val_fxspd = NULL;
static lv_obj_t *s_fill_fxspd = NULL;
static lv_obj_t *s_val_model_int = NULL;
static lv_obj_t *s_fill_model_int = NULL;
static lv_obj_t *s_wheel_cursor = NULL;
static lv_obj_t *s_wheel_swatch = NULL;
static lv_obj_t *s_wheel_val_h = NULL;
static lv_obj_t *s_wheel_val_s = NULL;

static lv_obj_t *s_ctrl_list = NULL;
static int32_t s_ctrl_list_scroll_y = 0;
static void render_control_panel(void);
static void on_ctrl_list_scroll(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    if (obj == s_ctrl_list) s_ctrl_list_scroll_y = lv_obj_get_scroll_y(obj);
}

static void clear_panel_refs(void) {
    s_model_picker = NULL;
    s_flash_main = s_flash_sub = NULL;
    s_val_int = s_fill_int = NULL;
    s_val_cct = s_thumb_cct = NULL;
    s_val_gm = s_thumb_gm = NULL;
    s_val_hue = s_thumb_hue = NULL;
    s_val_sat = s_fill_sat = NULL;
    s_val_fxspd = s_fill_fxspd = NULL;
    s_val_model_int = s_fill_model_int = NULL;
    s_wheel_cursor = s_wheel_swatch = s_wheel_val_h = s_wheel_val_s = NULL;
}

void ui_control_reset(void) {
    clear_panel_refs();
    s_control_panel = NULL;
    s_ctrl_list = NULL;
    s_selection_pending = false;
    memset(s_cards, 0, sizeof(s_cards));
    memset(s_card_bars, 0, sizeof(s_card_bars));
    memset(s_card_metas, 0, sizeof(s_card_metas));
}

bool ui_control_scrolling(void) { return s_ctrl_list && lv_obj_is_scrolling(s_ctrl_list); }
bool ui_control_picker_open(void) { return s_model_picker && lv_dropdown_is_open(s_model_picker); }

void ui_control_after_draw(void) {
    if (s_selection_pending) {
        s_selection_pending = false;
        for (int i = 0; i < FIXTURE_COUNT; ++i) {
            if (s_cards[i]) lv_obj_set_checked(s_cards[i], i == g_console.selected_fixture_id);
        }
        if (ui_scroll_cached(s_ctrl_list)) {
            ui_scroll_cache_invalidate();
        }
    }
}

// Sync Helpers (Fast live updates during touch drag)
// ============================================================================
static void sync_card_preview(const fixture_t *f) {
    if (!f || f->id >= FIXTURE_COUNT) return;
    bool online = console_model_fixture_list().online_mask & (1u << f->id);
    if (s_card_bars[f->id]) {
        lv_obj_set_style_bg_color(s_card_bars[f->id], online ? lv_color_hex(fixture_get_color24(f, false)) : COL_BORDER, 0);
    }
    if (s_card_metas[f->id]) {
        char buf[48];
        fixture_get_summary(f, online, buf, sizeof(buf));
        lv_label_set_text(s_card_metas[f->id], buf);
    }
    if (ui_scroll_cached(s_ctrl_list)) {
        ui_scroll_cache_invalidate();
    }
}

static void format_int_display(const fixture_t *f, char *buf, size_t len) {
    if (g_console.master_dimmer < 100) {
        snprintf(buf, len, "%u%% (实出 %u%%)", f->intensity, fixture_get_effective_intensity(f));
    } else {
        snprintf(buf, len, "%u%%", f->intensity);
    }
}

// ============================================================================
// Page 1: Control Page Events
// ============================================================================
static void on_card_click(lv_event_t *e) {
    uint8_t fid = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    if (fid >= FIXTURE_COUNT || g_console.selected_fixture_id == fid) return;
    ui_console_select_fixture(fid);
}

static void on_fixture_pwr_click(lv_event_t *e) {
    uint8_t fid = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    if (fid >= FIXTURE_COUNT) return;
    fixture_t *f = &g_console.fixtures[fid];
    if (f->proto == PROTO_GODOX_MESH) {
        if (!(console_model_fixture_list().online_mask & (1u << f->id))) return;
        f->power_source = GD_POWER_LOCAL;
    }
    f->on = !f->on;
    ble_emit_power(f);
    ui_render_control_page();
}

static void emit_panel_change(const fixture_t *f, const char *action) {
    if (f->mode == LIGHT_MODE_FX) {
        scene_fade_cancel();
        if (!(console_model_fixture_list().online_mask & (1u << f->id))) {
            ui_console_show_toast(UI_FX_OFFLINE);
            return;
        }
        if (g_console.blackout || !f->on) {
            ui_console_show_toast(g_console.blackout ? UI_FX_BLACKOUT : UI_FX_NEEDS_POWER);
            return;
        }
        if (!fixture_get_effective_intensity(f)) ui_console_show_toast(UI_FX_ZERO);
    }
    ble_mock_emit_fixture(f, action, BLE_UPDATE_IMMEDIATE);
}

static void on_mode_click(lv_event_t *e) {
    light_mode_t mode = (light_mode_t)(uintptr_t)lv_event_get_user_data(e);
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    f->mode = mode;
    const char *ms = (mode == LIGHT_MODE_CCT) ? "切换模式 -> CCT" :
                     (mode == LIGHT_MODE_HSI ? "切换模式 -> HSI" :
                     (mode == LIGHT_MODE_WHEEL ? "切换模式 -> 色轮" : "切换模式 -> FX"));
    emit_panel_change(f, ms);
    sync_card_preview(f);
    render_control_panel();
}

static void on_slider_int_touch(lv_event_t *e) {
    lv_obj_t *track = lv_event_get_target(e);
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    uint8_t val = ui_slider_value(e, f->intensity, 0, 100, 1, 1, false);
    if (val == f->intensity) return;
    f->intensity = val;

    int32_t max_w = lv_obj_get_width(track) - 2;
    ui_fill_width(e, s_fill_int, (int32_t)((val * max_w) / 100));
    if (s_val_int) {
        char buf[36];
        format_int_display(f, buf, sizeof(buf));
        lv_label_set_text(s_val_int, buf);
    }
    sync_card_preview(f);
    char act[24];
    snprintf(act, sizeof(act), "亮度 %u%%", val);
    ble_mock_emit_fixture(f, act, BLE_UPDATE_COALESCED);
}

static void position_wheel_cursor(uint16_t hue, uint8_t sat) {
    if (!s_wheel_cursor) return;
    const float cx = (WHEEL_SIZE - 1) * 0.5f;
    const float cy = (WHEEL_SIZE - 1) * 0.5f;
    float rad = (float)hue * (3.14159265f / 180.0f);
    float r = ((float)sat / 100.0f) * WHEEL_R;
    int32_t px = (int32_t)lroundf(cx + r * cosf(rad)) - 12;
    int32_t py = (int32_t)lroundf(cy - r * sinf(rad)) - 12;
    lv_obj_set_pos(s_wheel_cursor, px, py);
    lv_obj_set_style_bg_color(s_wheel_cursor, lv_color_hex(hsv_to_rgb24(hue, sat, 100)), 0);
}

static void on_wheel_touch(lv_event_t *e) {
    lv_obj_t *wbox = lv_event_get_target(e);
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;

    lv_point_t pt;
    lv_indev_get_point(indev, &pt);
    lv_area_t area;
    lv_obj_get_coords(wbox, &area);

    float cx = (float)(area.x1 + area.x2) * 0.5f;
    float cy = (float)(area.y1 + area.y2) * 0.5f;
    float dx = (float)pt.x - cx;
    float dy = cy - (float)pt.y; // +Y up matches wheel texture

    float dist = sqrtf(dx * dx + dy * dy);
    float sat_f = (dist / WHEEL_R) * 100.0f;
    if (sat_f > 100.0f) sat_f = 100.0f;
    if (sat_f < 0.0f) sat_f = 0.0f;

    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    uint16_t new_hue = f->hue;
    if (dist >= 2.0f) {
        float ang = atan2f(dy, dx) * (180.0f / 3.14159265f);
        if (ang < 0.0f) ang += 360.0f;
        new_hue = (uint16_t)lroundf(ang) % 360;
    }
    uint8_t new_sat = (uint8_t)lroundf(sat_f);

    if (new_hue == f->hue && new_sat == f->sat && lv_event_get_code(e) == LV_EVENT_PRESSING) return;
    f->hue = new_hue;
    f->sat = new_sat;

    position_wheel_cursor(f->hue, f->sat);
    if (s_wheel_swatch) {
        lv_obj_set_style_bg_color(s_wheel_swatch, lv_color_hex(hsv_to_rgb24(f->hue, f->sat, 100)), 0);
    }
    if (s_wheel_val_h) {
        char hb[16];
        snprintf(hb, sizeof(hb), "H: %u°", f->hue);
        lv_label_set_text(s_wheel_val_h, hb);
    }
    if (s_wheel_val_s) {
        char sb[16];
        snprintf(sb, sizeof(sb), "S: %u%%", f->sat);
        lv_label_set_text(s_wheel_val_s, sb);
    }
    sync_card_preview(f);
    char act[32];
    snprintf(act, sizeof(act), "色轮 H%u° S%u%%", f->hue, f->sat);
    ble_mock_emit_fixture(f, act, BLE_UPDATE_COALESCED);
}

static void on_slider_cct_touch(lv_event_t *e) {
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    const amaran_profile_t *profile = fixture_profile(f);
    int span = profile->max_k - profile->min_k;
    if (span <= 0) return;
    int val = ui_slider_value(e, f->cct, profile->min_k, profile->max_k, CCT_STEP_K, CCT_STEP_K, false);
    if (val == f->cct) return;
    f->cct = (uint16_t)val;

    float snapped = (float)(val - profile->min_k) / span;
    ui_position_thumb_x(e, s_thumb_cct, GRAD_W, snapped);
    if (s_val_cct) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%uK", f->cct);
        lv_label_set_text(s_val_cct, buf);
    }
    sync_card_preview(f);
    char act[24];
    snprintf(act, sizeof(act), "色温 %uK", f->cct);
    ble_mock_emit_fixture(f, act, BLE_UPDATE_COALESCED);
}

static int fixture_ui_gm_limit(const fixture_t *f) {
    if (fixture_uses_nanlite(f)) {
        nanlite_transport_t tr = (f->proto == PROTO_NANLITE_MESH) ? NANLITE_TRANSPORT_MESH : NANLITE_TRANSPORT_UART;
        return nanlite_gm_limit(fixture_profile(f), tr);
    }
    if (f->proto == PROTO_GODOX_MESH) return godox_gm_limit(fixture_profile(f));
    return 100;
}

static bool fixture_gm_unit_step(const fixture_t *f) {
    return f->proto == PROTO_GODOX_MESH || fixture_uses_nanlite(f);
}

static void format_gm(const fixture_t *f, char *buf, size_t size) {
    int step = fixture_gm_unit_step(f) ? f->gm : f->gm / 10;
    const char *side = step > 0 ? "G" : "M";
    if (!step) snprintf(buf, size, UI_GM_NEUTRAL);
    else if (fixture_gm_scale(f) == GM_TENTHS) {
        snprintf(buf, size, UI_GM_TENTHS, step > 0 ? '+' : '-', abs(step) / 10, abs(step) % 10, side);
    } else snprintf(buf, size, UI_GM_STEPS, step, side);
}

static void on_slider_gm_touch(lv_event_t *e) {
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    int step = fixture_gm_unit_step(f) ? 1 : 10;
    int limit = fixture_ui_gm_limit(f);
    if (!limit) return;
    int val = ui_slider_value(e, f->gm, -limit, limit, step, step, false);
    if (val == f->gm) return;
    f->gm = (int8_t)val;

    ui_position_thumb_x(e, s_thumb_gm, GRAD_W, (float)(val + limit) / (2 * limit));
    char txt[24];
    format_gm(f, txt, sizeof(txt));
    if (s_val_gm) lv_label_set_text(s_val_gm, txt);
    char act[32];
    snprintf(act, sizeof(act), "G/M %s", txt);
    ble_mock_emit_fixture(f, act, BLE_UPDATE_COALESCED);
}

static void on_slider_hue_touch(lv_event_t *e) {
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    uint16_t val = ui_slider_value(e, f->hue, 0, 360, 1, 1, false);
    if (val == f->hue) return;
    f->hue = val;

    ui_position_thumb_x(e, s_thumb_hue, GRAD_W, (float)val / 360.0f);
    if (s_val_hue) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%u°", val);
        lv_label_set_text(s_val_hue, buf);
    }
    if (s_fill_sat) {
        lv_obj_set_style_bg_color(s_fill_sat, lv_color_hex(hsl_to_rgb24(val, 85, 45)), 0);
    }
    sync_card_preview(f);
    char act[24];
    snprintf(act, sizeof(act), "色相 %u°", val);
    ble_mock_emit_fixture(f, act, BLE_UPDATE_COALESCED);
}

static void on_slider_sat_touch(lv_event_t *e) {
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    uint8_t val = ui_slider_value(e, f->sat, 0, 100, 1, 1, false);
    if (val == f->sat) return;
    f->sat = val;

    ui_fill_width(e, s_fill_sat, (int32_t)((val * (GRAD_W - 2)) / 100));
    if (s_val_sat) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%u%%", val);
        lv_label_set_text(s_val_sat, buf);
    }
    sync_card_preview(f);
    char act[24];
    snprintf(act, sizeof(act), "饱和度 %u%%", val);
    ble_mock_emit_fixture(f, act, BLE_UPDATE_COALESCED);
}

static void on_gel_click(lv_event_t *e) {
    uint8_t idx = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx >= GEL_COUNT) return;
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    f->hue = k_gel_swatches[idx].hue;
    f->sat = k_gel_swatches[idx].sat;
    char act[32];
    snprintf(act, sizeof(act), "快捷色纸 %s", k_gel_swatches[idx].name);
    ble_mock_emit_fixture(f, act, BLE_UPDATE_IMMEDIATE);
    ui_render_control_page();
}

static void on_fx_click(lv_event_t *e) {
    uint8_t idx = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx >= FX_COUNT) return;
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    f->mode = LIGHT_MODE_FX;
    f->fx = idx;
    char act[32];
    snprintf(act, sizeof(act), "切换特效 -> %s", k_fx_list[idx].name);
    emit_panel_change(f, act);
    ui_render_control_page();
}

static void on_slider_fxspd_touch(lv_event_t *e) {
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    uint8_t val = ui_slider_value(e, f->fx_speed, 1, 10, 1, 1, false);
    if (val == f->fx_speed) return;
    f->fx_speed = val;

    ui_fill_width(e, s_fill_fxspd, (int32_t)(((val - 1) * (GRAD_W - 2)) / 9));
    if (s_val_fxspd) {
        char buf[16];
        snprintf(buf, sizeof(buf), "Lv.%u", val);
        lv_label_set_text(s_val_fxspd, buf);
    }
    char act[24];
    snprintf(act, sizeof(act), "特效速度 Lv.%u", val);
    ble_mock_emit_fixture(f, act, BLE_UPDATE_COALESCED);
}

// --- AD200 Flash Events ---
static void on_flash_mode_click(lv_event_t *e) {
    flash_mode_t fm = (flash_mode_t)(uintptr_t)lv_event_get_user_data(e);
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    f->flash_mode = fm;
    const char *s = (fm == FLASH_MODE_M) ? "闪光模式 -> M" :
                    (fm == FLASH_MODE_TTL ? "闪光模式 -> TTL" : "闪光模式 -> Multi");
    ble_mock_emit_fixture(f, s, BLE_UPDATE_IMMEDIATE);
    ui_render_control_page();
}

static void on_flash_group_click(lv_event_t *e) {
    uint8_t g = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    f->group_idx = g & 3;
    char act[24];
    snprintf(act, sizeof(act), "切换分组 -> %c", (char)('A' + f->group_idx));
    ble_mock_emit_fixture(f, act, BLE_UPDATE_IMMEDIATE);
    ui_render_control_page();
}

static void sync_flash_readout(const fixture_t *f) {
    if (f->flash_mode == FLASH_MODE_M) {
        const ad200_step_t *p = &k_ad200_steps[f->power_idx];
        lv_label_set_text(s_flash_main, p->main_str);
        lv_label_set_text(s_flash_sub, p->sub_str[0] ? p->sub_str : UI_FLASH_WHOLE);
    } else if (f->flash_mode == FLASH_MODE_TTL) {
        char ev[24];
        snprintf(ev, sizeof(ev), "%+.1f", f->ttl_ev_tenths / 10.0f);
        lv_label_set_text(s_flash_main, ev);
        lv_label_set_text(s_flash_sub, UI_FLASH_EV);
    } else {
        lv_label_set_text_fmt(s_flash_main, "%u Hz", f->multi_hz);
        lv_label_set_text_fmt(s_flash_sub, UI_FLASH_TIMES, f->multi_times);
    }
}

static void on_flash_step(lv_event_t *e) {
    int delta = (int)(intptr_t)lv_event_get_user_data(e);
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    char act[36];
    if (f->flash_mode == FLASH_MODE_M) {
        int next = (int)f->power_idx + delta;
        if (next < 0) next = 0;
        if (next >= AD200_STEP_COUNT) next = AD200_STEP_COUNT - 1;
        if (next == f->power_idx) return;
        f->power_idx = (uint8_t)next;
        snprintf(act, sizeof(act), "功率步进 -> %s%s",
                 k_ad200_steps[f->power_idx].main_str, k_ad200_steps[f->power_idx].sub_str);
    } else if (f->flash_mode == FLASH_MODE_TTL) {
        int next = (int)f->ttl_ev_tenths + delta * 3;
        if (next < -30) next = -30;
        if (next > 30) next = 30;
        if (next == f->ttl_ev_tenths) return;
        f->ttl_ev_tenths = (int8_t)next;
        snprintf(act, sizeof(act), "TTL 补偿 -> %+.1f EV", f->ttl_ev_tenths / 10.0f);
    } else {
        int next = (int)f->multi_hz + delta;
        if (next < 1) next = 1;
        if (next > 20) next = 20;
        if (next == f->multi_hz) return;
        f->multi_hz = (uint8_t)next;
        snprintf(act, sizeof(act), "频闪频率 -> %u Hz", f->multi_hz);
    }
    ble_mock_emit_fixture(f, act, BLE_UPDATE_IMMEDIATE);
    sync_flash_readout(f);
    sync_card_preview(f);
}

static void on_model_pwr_click(lv_event_t *e) {
    (void)e;
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    f->model_on = !f->model_on;
    ble_mock_emit_fixture(f, f->model_on ? "开启造型灯" : "关闭造型灯", BLE_UPDATE_IMMEDIATE);
    ui_render_control_page();
}

static void on_slider_model_int_touch(lv_event_t *e) {
    lv_obj_t *track = lv_event_get_target(e);
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    uint8_t val = ui_slider_value(e, f->model_int, 0, 100, 5, 1, false);
    if (val == f->model_int) return;
    f->model_int = val;
    if (val > 0 && !f->model_on) f->model_on = true;

    int32_t w = lv_obj_get_width(track) - 2;
    ui_fill_width(e, s_fill_model_int, (val * w) / 100);
    if (s_val_model_int) {
        char buf[12];
        snprintf(buf, sizeof(buf), "%u%%", val);
        lv_label_set_text(s_val_model_int, buf);
    }
    char act[28];
    snprintf(act, sizeof(act), "造型灯亮度 %u%%", val);
    ble_mock_emit_fixture(f, act, BLE_UPDATE_COALESCED);
}

static void on_flash_test_click(lv_event_t *e) {
    (void)e;
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    ui_trigger_flash_burst();
    ble_mock_emit_flash_test(f);
    char msg[48];
    snprintf(msg, sizeof(msg), "已触发 AD200 (Grp %c) 引闪", (char)('A' + f->group_idx));
    ui_console_show_toast(msg);
}

static void on_model_change(lv_event_t *e) {
    uint8_t slot = (uintptr_t)lv_event_get_user_data(e);
    amaran_model_t model = lv_dropdown_get_selected(lv_event_get_target(e));
    if (amaran_mesh_set_model(slot, model) == ESP_OK) {
        console_model_sync_amaran_cfg();
    } else {
        ui_console_show_toast(UI_MODEL_ERROR);
    }
    // Defer replacing the dropdown until LVGL has finished handling the click.
    ui_console_notify_remote_state();
}

static void style_fixture_picker(lv_obj_t *picker, bool highlight);

static void on_nanlite_model_change(lv_event_t *e) {
    uint8_t slot = (uintptr_t)lv_event_get_user_data(e);
    uint32_t selected = lv_dropdown_get_selected(lv_event_get_target(e));
    if (selected < nanlite_model_count &&
        amaran_mesh_set_nanlite_model(slot, (uint8_t)selected) == ESP_OK) {
        console_model_sync_amaran_cfg();
    } else {
        ui_console_show_toast(UI_MODEL_ERROR);
    }
    ui_console_notify_remote_state();
}

static void create_nanlite_model_picker(lv_obj_t *parent, const fixture_t *f) {
    lv_obj_t *picker = lv_dropdown_create(parent);
    s_model_picker = picker;
    lv_dropdown_set_options(picker, "通用 · 仅亮度");
    for (size_t i = 1; i < nanlite_model_count; ++i) {
        lv_dropdown_add_option(picker, nanlite_models[i].profile.name, LV_DROPDOWN_POS_LAST);
    }
    uint8_t cur = f->nanlite_model;
    lv_dropdown_set_selected(picker, cur < nanlite_model_count ? cur : 0);
    char title[48];
    if (cur > NANLITE_MODEL_UNKNOWN && cur < nanlite_model_count) {
        snprintf(title, sizeof(title), amaran_mesh_nanlite_manual(f->id) ? UI_MODEL_MANUAL : UI_MODEL_DETECTED,
                 nanlite_model_by_id(cur)->profile.name);
        lv_dropdown_set_text(picker, title);
    } else {
        lv_dropdown_set_text(picker, UI_MODEL_CHOOSE);
    }
    lv_obj_add_event_cb(picker, on_nanlite_model_change, LV_EVENT_VALUE_CHANGED, (void *)(uintptr_t)f->id);
    style_fixture_picker(picker, cur == NANLITE_MODEL_UNKNOWN);
}

static void create_model_picker(lv_obj_t *parent, const fixture_t *f) {
    lv_obj_t *picker = lv_dropdown_create(parent);
    s_model_picker = picker;
    lv_dropdown_set_options(picker, UI_MODEL_AUTO);
    for (int i = 1; i < AMARAN_MODEL_COUNT; ++i) {
        lv_dropdown_add_option(picker, amaran_profile(i)->name, LV_DROPDOWN_POS_LAST);
    }
    amaran_model_t manual = amaran_mesh_model_override(f->id);
    lv_dropdown_set_selected(picker, manual);
    char title[48];
    if (f->model) {
        snprintf(title, sizeof(title), manual ? UI_MODEL_MANUAL : UI_MODEL_DETECTED,
                 amaran_profile(f->model)->name);
        lv_dropdown_set_text(picker, title);
    } else {
        lv_dropdown_set_text(picker, UI_MODEL_CHOOSE);
    }
    lv_obj_add_event_cb(picker, on_model_change, LV_EVENT_VALUE_CHANGED, (void *)(uintptr_t)f->id);
    style_fixture_picker(picker, !f->model);
}

static void style_fixture_picker(lv_obj_t *picker, bool highlight) {
    lv_obj_set_size(picker, 156, 34);
    lv_obj_set_style_pad_all(picker, 8, 0);
    lv_obj_set_style_radius(picker, 8, 0);
    lv_obj_set_style_bg_color(picker, COL_BG_CARD, 0);
    lv_obj_set_style_border_color(picker, COL_BORDER, 0);
    lv_obj_set_style_text_font(picker, &ui_font_12, 0);
    lv_obj_set_style_text_font(picker, &lv_font_montserrat_14, LV_PART_INDICATOR);
    lv_obj_set_style_text_color(picker, highlight ? COL_AMBER : COL_TEXT_SUB, 0);
    lv_obj_t *list = lv_dropdown_get_list(picker);
    lv_obj_set_style_max_height(list, 380, 0);
    lv_obj_set_style_text_font(list, &ui_font_14, 0);
    lv_obj_set_style_text_line_space(list, 24, 0);
    lv_obj_set_style_bg_color(list, COL_BG_CARD, 0);
    lv_obj_set_style_border_color(list, COL_BORDER, 0);
    lv_obj_set_style_text_color(list, COL_TEXT_MAIN, 0);
    lv_obj_set_style_bg_color(list, COL_AMBER_DARK, LV_PART_SELECTED | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(list, COL_AMBER, LV_PART_SELECTED | LV_STATE_CHECKED);
}

// Confirm a physical change without transmitting a power or mode command.
static void on_power_confirm(lv_event_t *e) {
    uint32_t selected = lv_dropdown_get_selected(lv_event_get_target(e));
    if (selected != 1 && selected != 2) return;
    fixture_t *f = lv_event_get_user_data(e);
    if (f->proto != PROTO_GODOX_MESH || g_console.blackout ||
        !(console_model_fixture_list().online_mask & (1u << f->id))) return;
    bool on = selected == 1;
    if (mesh_remember_godox_power(f->id, f->mesh_addr, on) == ESP_OK) {
        f->on = on;
        f->power_source = GD_POWER_LOCAL;
        ui_console_show_toast(UI_POWER_SAVED);
    } else {
        ui_console_show_toast(UI_POWER_ERROR);
    }
    ui_console_notify_remote_state();
}

const char *ui_power_hint(const fixture_t *f) {
    if (f->proto != PROTO_GODOX_MESH || g_console.blackout) return NULL;
    if (f->power_source == GD_POWER_UNKNOWN) return UI_POWER_UNKNOWN;
    if (f->power_source == GD_POWER_LAST) return f->on ? UI_LAST_ON : UI_LAST_OFF;
    return NULL;
}

// ============================================================================
// Page 1: Render Control Page (240px left list + 560px right panel)
// ============================================================================
void ui_render_control_page(void) {
    ui_clear_page_refs();
    lv_obj_clean(ui_content());

    uint8_t paired_cnt = console_model_get_paired_count();
    if (paired_cnt == 0) {
        ui_render_empty_no_lights_page();
        return;
    }

    if (!g_console.fixtures[g_console.selected_fixture_id].paired) {
        for (int i = 0; i < FIXTURE_COUNT; i++) {
            if (g_console.fixtures[i].paired) {
                g_console.selected_fixture_id = (uint8_t)i;
                break;
            }
        }
    }

    fixture_t *sel = &g_console.fixtures[g_console.selected_fixture_id];

    // --- Left Fixture List (240 x 436, vertically scrollable for up to 10 fixtures) ---
    fixture_list_t fixtures = console_model_fixture_list();
    bool has_add = (paired_cnt < FIXTURE_COUNT);
    int total_items = fixtures.count + (has_add ? 1 : 0);
    int32_t content_h = 16 + fixtures.count * 78 + (has_add ? 44 : 0) +
                        (total_items > 1 ? (total_items - 1) * 7 : 0);
    if (content_h < 436) content_h = 436;

    lv_obj_t *list = lv_obj_create(ui_content());
    ui_style_clean_box(list);
    s_ctrl_list = list;
    lv_obj_set_pos(list, 0, 0);
    lv_obj_set_size(list, 240, 436);
    lv_obj_set_style_bg_color(list, COL_BG_LIST, 0);
    lv_obj_set_style_bg_opa(list, LV_OPA_COVER, 0);
    ui_configure_scroll_container(list, LV_DIR_VER, on_ctrl_list_scroll);

    lv_obj_t *list_box = lv_obj_create(list);
    ui_style_clean_box(list_box);
    lv_obj_set_pos(list_box, 0, 0);
    lv_obj_set_size(list_box, 240, content_h);
    lv_obj_set_style_bg_color(list_box, COL_BG_LIST, 0);
    lv_obj_set_style_bg_opa(list_box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(list_box, 1, 0);
    lv_obj_set_style_border_side(list_box, LV_BORDER_SIDE_RIGHT, 0);
    lv_obj_set_style_border_color(list_box, COL_BORDER, 0);
    lv_obj_set_style_pad_all(list_box, 8, 0);
    lv_obj_set_style_pad_row(list_box, 7, 0);
    lv_obj_set_flex_flow(list_box, LV_FLEX_FLOW_COLUMN);

    for (int row = 0; row < fixtures.count; ++row) {
        int i = fixtures.slots[row];
        fixture_t *f = &g_console.fixtures[i];
        bool online = row < fixtures.online_count;
        bool is_sel = (f->id == sel->id);
        bool pwr_on = online && f->on && !g_console.blackout;

        lv_obj_t *card = lv_obj_create(list_box);
        ui_style_clean_box(card);
        lv_obj_set_size(card, 223, 78);
        s_cards[i] = card;
        lv_obj_set_style_bg_color(card, COL_BG_CARD, 0);
        lv_obj_set_style_bg_color(card, COL_BG_ELEVATED, LV_STATE_CHECKED);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(card, 10, 0);
        lv_obj_set_style_border_width(card, 1, 0);
        lv_obj_set_style_border_color(card, COL_BORDER, 0);
        lv_obj_set_style_border_color(card, COL_AMBER, LV_STATE_CHECKED);
        lv_obj_set_checked(card, is_sel);
        ui_enable_feedback(card);
        lv_obj_set_clickable(card, true);
        lv_obj_add_event_cb(card, on_card_click, LV_EVENT_CLICKED, (void *)(uintptr_t)f->id);

        // Left status color bar (sleek rounded indicator pill inside card border)
        lv_obj_t *bar = lv_obj_create(card);
        ui_style_clean_box(bar);
        lv_obj_set_pos(bar, 3, 7);
        lv_obj_set_size(bar, 5, 62);
        lv_obj_set_style_radius(bar, 3, 0);
        lv_obj_set_style_bg_color(bar, online ? lv_color_hex(fixture_get_color24(f, false)) : COL_BORDER, 0);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
        lv_obj_set_clickable(bar, false);
        s_card_bars[i] = bar;

        lv_obj_t *lbl_name = ui_create_fixture_name_label(card, f, 151, &ui_font_14);
        lv_obj_set_pos(lbl_name, 13, 12);
        if (!online) lv_obj_set_style_text_color(lbl_name, COL_TEXT_DIM, 0);

        lv_obj_t *identity = lv_label_create(card);
        lv_label_set_text_fmt(identity, "%s · %s · %s", ui_fixture_kind_label(f), f->proto_label, f->addr);
        lv_obj_set_style_text_font(identity, &ui_font_12, 0);
        lv_obj_set_style_text_color(identity, online ? COL_TEXT_MUTED : COL_TEXT_DIM, 0);
        lv_obj_set_pos(identity, 13, 58);

        // Meta summary
        char summary[48];
        fixture_get_summary(f, online, summary, sizeof(summary));
        lv_obj_t *lbl_meta = lv_label_create(card);
        lv_label_set_text(lbl_meta, summary);
        lv_label_set_long_mode(lbl_meta, LV_LABEL_LONG_DOT);
        lv_obj_set_pos(lbl_meta, 13, 33);
        lv_obj_set_width(lbl_meta, 156);
        lv_obj_set_style_text_font(lbl_meta, &ui_font_12, 0);
        lv_obj_set_style_text_color(lbl_meta, online ? COL_TEXT_MUTED : COL_TEXT_DIM, 0);
        s_card_metas[i] = lbl_meta;

        // Right 40x40 power toggle button
        lv_obj_t *pwr = lv_obj_create(card);
        ui_style_clean_box(pwr);
        lv_obj_set_pos(pwr, 173, 18);
        lv_obj_set_size(pwr, 40, 40);
        lv_obj_set_style_bg_color(pwr, pwr_on ? COL_GREEN_DARK : COL_BG_BAR, 0);
        lv_obj_set_style_bg_opa(pwr, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(pwr, 8, 0);
        lv_obj_set_style_border_width(pwr, 1, 0);
        lv_obj_set_style_border_color(pwr, pwr_on ? COL_GREEN : COL_BORDER, 0);
        lv_obj_set_clickable(pwr, true);
        lv_obj_add_event_cb(pwr, on_fixture_pwr_click, LV_EVENT_CLICKED, (void *)(uintptr_t)f->id);

        lv_obj_t *pwr_ico = lv_label_create(pwr);
        lv_label_set_text(pwr_ico, LV_SYMBOL_POWER);
        lv_obj_set_style_text_font(pwr_ico, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(pwr_ico, pwr_on ? COL_GREEN : COL_TEXT_DIM, 0);
        lv_obj_center(pwr_ico);
    }

    if (has_add) {
        lv_obj_t *add_card = lv_obj_create(list_box);
        ui_style_clean_box(add_card);
        lv_obj_set_size(add_card, 223, 44);
        lv_obj_set_style_bg_color(add_card, COL_BG_BAR, 0);
        lv_obj_set_style_bg_opa(add_card, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(add_card, 10, 0);
        lv_obj_set_style_border_width(add_card, 1, 0);
        lv_obj_set_style_border_color(add_card, lv_color_hex(0x2D3546), 0);
        lv_obj_set_clickable(add_card, true);
        lv_obj_add_event_cb(add_card, ui_on_empty_scan_btn_click, LV_EVENT_CLICKED, NULL);

        lv_obj_t *al = lv_label_create(add_card);
        lv_label_set_text(al, "+ 添加蓝牙新灯");
        lv_obj_set_style_text_font(al, &ui_font_14, 0);
        lv_obj_set_style_text_color(al, COL_TEXT_MUTED, 0);
        lv_obj_center(al);
    }

    if (content_h > 436) {
        lv_obj_t *snap = lv_obj_create(list);
        ui_style_clean_box(snap);
        lv_obj_set_pos(snap, 0, 0);
        lv_obj_set_size(snap, 240, content_h);
        lv_obj_set_style_bg_opa(snap, LV_OPA_COVER, 0);
        lv_obj_set_clickable(snap, false);
        lv_obj_set_hidden(snap, true);
        ui_scroll_cache_attach(list, list_box, snap);
    }

    if (s_ctrl_list_scroll_y > 0) {
        lv_obj_update_layout(list);
        lv_obj_scroll_to_y(list, s_ctrl_list_scroll_y, LV_ANIM_OFF);
        s_ctrl_list_scroll_y = lv_obj_get_scroll_y(list);
    }

    // --- Right Control Panel (560 x 436) ---
    s_control_panel = lv_obj_create(ui_content());
    ui_style_clean_box(s_control_panel);
    lv_obj_set_pos(s_control_panel, 240, 0);
    lv_obj_set_size(s_control_panel, 560, 436);
    render_control_panel();
}

// Switching fixture or light mode does not invalidate the entire fixture list.
static void populate_control_panel(lv_obj_t *panel);

static void render_control_panel(void) {
    lv_display_t *disp = lv_obj_get_display(s_control_panel);
    lv_display_enable_invalidation(disp, false);
    populate_control_panel(s_control_panel);
    lv_display_enable_invalidation(disp, true);
    lv_obj_invalidate(s_control_panel);
}

static void populate_control_panel(lv_obj_t *panel) {
    clear_panel_refs();
    lv_obj_clean(panel);
    fixture_t *sel = &g_console.fixtures[g_console.selected_fixture_id];

    // Panel Header (560 x 50)
    lv_obj_t *phdr = lv_obj_create(panel);
    ui_style_clean_box(phdr);
    lv_obj_set_pos(phdr, 0, 0);
    lv_obj_set_size(phdr, 560, 50);
    lv_obj_set_style_bg_color(phdr, COL_BG_HEADER, 0);
    lv_obj_set_style_bg_opa(phdr, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(phdr, 1, 0);
    lv_obj_set_style_border_side(phdr, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_color(phdr, COL_BORDER, 0);
    lv_obj_set_style_pad_hor(phdr, 16, 0);
    lv_obj_set_flex_flow(phdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(phdr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    // Panel Body (560 x 386)
    lv_obj_t *body = lv_obj_create(panel);
    ui_style_clean_box(body);
    lv_obj_set_pos(body, 0, 50);
    lv_obj_set_size(body, 560, 386);
    lv_obj_set_style_pad_hor(body, 18, 0);
    lv_obj_set_style_pad_ver(body, 14, 0);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(body, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    if (sel->type == FIXTURE_TYPE_FLASH) {
        // --- Flash Header: M / TTL / Multi + A B C D ---
        lv_obj_t *mg = lv_obj_create(phdr);
        ui_style_clean_box(mg);
        lv_obj_set_size(mg, LV_SIZE_CONTENT, 34);
        lv_obj_set_flex_flow(mg, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(mg, 6, 0);

        static const char *fmodes[3] = {"M", "TTL", "Multi"};
        for (int m = 0; m < 3; m++) {
            bool act = ((int)sel->flash_mode == m);
            lv_obj_t *btn = lv_obj_create(mg);
            ui_style_clean_box(btn);
            lv_obj_set_size(btn, LV_SIZE_CONTENT, 34);
            lv_obj_set_style_pad_hor(btn, 16, 0);
            lv_obj_set_style_radius(btn, 8, 0);
            lv_obj_set_style_bg_color(btn, act ? COL_AMBER : COL_BG_CARD, 0);
            lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(btn, 1, 0);
            lv_obj_set_style_border_color(btn, act ? COL_AMBER : COL_BORDER, 0);
            lv_obj_set_clickable(btn, true);
            lv_obj_add_event_cb(btn, on_flash_mode_click, LV_EVENT_CLICKED, (void *)(uintptr_t)m);

            lv_obj_t *l = lv_label_create(btn);
            lv_label_set_text(l, fmodes[m]);
            lv_obj_set_style_text_font(l, &ui_font_14, 0);
            lv_obj_set_style_text_color(l, act ? COL_BG_SCREEN : COL_TEXT_MUTED, 0);
            lv_obj_center(l);
        }

        lv_obj_t *gg = lv_obj_create(phdr);
        ui_style_clean_box(gg);
        lv_obj_set_size(gg, LV_SIZE_CONTENT, 34);
        lv_obj_set_flex_flow(gg, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(gg, 5, 0);

        for (int g = 0; g < 4; g++) {
            bool act = (sel->group_idx == g);
            lv_obj_t *btn = lv_obj_create(gg);
            ui_style_clean_box(btn);
            lv_obj_set_size(btn, 34, 34);
            lv_obj_set_style_radius(btn, 7, 0);
            lv_obj_set_style_bg_color(btn, act ? COL_BG_ELEVATED : COL_BG_CARD, 0);
            lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(btn, 1, 0);
            lv_obj_set_style_border_color(btn, act ? COL_AMBER : COL_BORDER, 0);
            lv_obj_set_clickable(btn, true);
            lv_obj_add_event_cb(btn, on_flash_group_click, LV_EVENT_CLICKED, (void *)(uintptr_t)g);

            char gs[2] = {(char)('A' + g), 0};
            lv_obj_t *l = lv_label_create(btn);
            lv_label_set_text(l, gs);
            lv_obj_set_style_text_font(l, &ui_font_14, 0);
            lv_obj_set_style_text_color(l, act ? COL_AMBER : COL_TEXT_MUTED, 0);
            lv_obj_center(l);
        }

        // --- Flash Power Box ---
        lv_obj_t *pbox = lv_obj_create(body);
        ui_style_clean_box(pbox);
        lv_obj_set_size(pbox, 524, 198);
        lv_obj_set_style_bg_color(pbox, COL_BG_CARD, 0);
        lv_obj_set_style_bg_opa(pbox, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(pbox, 14, 0);
        lv_obj_set_style_border_width(pbox, 1, 0);
        lv_obj_set_style_border_color(pbox, COL_BORDER, 0);
        lv_obj_set_style_pad_hor(pbox, 20, 0);
        lv_obj_set_flex_flow(pbox, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(pbox, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

        // Minus Step Button (96x96)
        lv_obj_t *b_minus = lv_obj_create(pbox);
        ui_style_clean_box(b_minus);
        lv_obj_set_size(b_minus, 96, 96);
        lv_obj_set_style_radius(b_minus, 14, 0);
        lv_obj_set_style_bg_color(b_minus, COL_BG_ELEVATED, 0);
        lv_obj_set_style_bg_opa(b_minus, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(b_minus, 1, 0);
        lv_obj_set_style_border_color(b_minus, lv_color_hex(0x374151), 0);
        lv_obj_set_clickable(b_minus, true);
        ui_bind_step_button(b_minus, on_flash_step, -1);

        lv_obj_t *lm = lv_label_create(b_minus);
        lv_label_set_text(lm, "-");
        lv_obj_set_style_text_font(lm, &ui_font_48, 0);
        lv_obj_set_style_text_color(lm, COL_TEXT_MAIN, 0);
        lv_obj_center(lm);

        // Center Readout
        lv_obj_t *ro = lv_obj_create(pbox);
        ui_style_clean_box(ro);
        lv_obj_set_size(ro, 280, 150);
        lv_obj_set_flex_flow(ro, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(ro, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(ro, 6, 0);

        s_flash_main = lv_label_create(ro);
        lv_obj_set_style_text_font(s_flash_main, &ui_font_48, 0);
        lv_obj_set_style_text_color(s_flash_main, COL_TEXT_MAIN, 0);
        s_flash_sub = lv_label_create(ro);
        lv_obj_set_style_text_font(s_flash_sub, &ui_font_20, 0);
        lv_obj_set_style_text_color(s_flash_sub, COL_AMBER, 0);
        sync_flash_readout(sel);

        const char *hint_txt = sel->flash_mode == FLASH_MODE_M ? UI_FLASH_HINT_M :
                               sel->flash_mode == FLASH_MODE_TTL ? UI_FLASH_HINT_TTL : UI_FLASH_HINT_MULTI;
        lv_obj_t *l_hint = lv_label_create(ro);
        lv_label_set_text(l_hint, hint_txt);
        lv_obj_set_style_text_font(l_hint, &ui_font_12, 0);
        lv_obj_set_style_text_color(l_hint, COL_TEXT_MUTED, 0);

        // Plus Step Button (96x96)
        lv_obj_t *b_plus = lv_obj_create(pbox);
        ui_style_clean_box(b_plus);
        lv_obj_set_size(b_plus, 96, 96);
        lv_obj_set_style_radius(b_plus, 14, 0);
        lv_obj_set_style_bg_color(b_plus, COL_BG_ELEVATED, 0);
        lv_obj_set_style_bg_opa(b_plus, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(b_plus, 1, 0);
        lv_obj_set_style_border_color(b_plus, lv_color_hex(0x374151), 0);
        lv_obj_set_clickable(b_plus, true);
        ui_bind_step_button(b_plus, on_flash_step, +1);

        lv_obj_t *lp = lv_label_create(b_plus);
        lv_label_set_text(lp, "+");
        lv_obj_set_style_text_font(lp, &ui_font_48, 0);
        lv_obj_set_style_text_color(lp, COL_TEXT_MAIN, 0);
        lv_obj_center(lp);

        // --- Bottom Row: Modeling Lamp (296px) + TEST Button (216px) ---
        lv_obj_t *brow = lv_obj_create(body);
        ui_style_clean_box(brow);
        lv_obj_set_size(brow, 524, 120);
        lv_obj_set_flex_flow(brow, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(brow, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

        lv_obj_t *mbox = lv_obj_create(brow);
        ui_style_clean_box(mbox);
        lv_obj_set_size(mbox, 296, 120);
        lv_obj_set_style_bg_color(mbox, COL_BG_CARD, 0);
        lv_obj_set_style_bg_opa(mbox, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(mbox, 12, 0);
        lv_obj_set_style_border_width(mbox, 1, 0);
        lv_obj_set_style_border_color(mbox, COL_BORDER, 0);
        lv_obj_set_style_pad_all(mbox, 12, 0);
        lv_obj_set_flex_flow(mbox, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(mbox, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

        lv_obj_t *mhdr = lv_obj_create(mbox);
        ui_style_clean_box(mhdr);
        lv_obj_set_size(mhdr, 270, 30);
        lv_obj_set_flex_flow(mhdr, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(mhdr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

        lv_obj_t *mlbl = lv_label_create(mhdr);
        lv_label_set_text(mlbl, "LED 造型灯");
        lv_obj_set_style_text_font(mlbl, &ui_font_14, 0);
        lv_obj_set_style_text_color(mlbl, COL_TEXT_MAIN, 0);

        lv_obj_t *mpwr = lv_obj_create(mhdr);
        ui_style_clean_box(mpwr);
        lv_obj_set_size(mpwr, 54, 28);
        lv_obj_set_style_radius(mpwr, 6, 0);
        lv_obj_set_style_bg_color(mpwr, sel->model_on ? COL_GREEN_DARK : COL_BG_BAR, 0);
        lv_obj_set_style_bg_opa(mpwr, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(mpwr, 1, 0);
        lv_obj_set_style_border_color(mpwr, sel->model_on ? COL_GREEN : COL_BORDER, 0);
        lv_obj_set_clickable(mpwr, true);
        lv_obj_add_event_cb(mpwr, on_model_pwr_click, LV_EVENT_CLICKED, NULL);

        lv_obj_t *mpwr_l = lv_label_create(mpwr);
        lv_label_set_text(mpwr_l, sel->model_on ? "开启" : "关闭");
        lv_obj_set_style_text_font(mpwr_l, &ui_font_12, 0);
        lv_obj_set_style_text_color(mpwr_l, sel->model_on ? COL_GREEN : COL_TEXT_MUTED, 0);
        lv_obj_center(mpwr_l);

        lv_obj_t *msl = ui_create_slider_track(mbox, 270, 44, COL_BG_BAR, on_slider_model_int_touch);
        s_fill_model_int = ui_create_fill_bar(msl, (sel->model_int * (TRACK_W(270) - 2)) / 100, 42, COL_AMBER_DIM, COL_AMBER);

        char mbuf[12];
        snprintf(mbuf, sizeof(mbuf), "%u%%", sel->model_int);
        s_val_model_int = lv_label_create(msl);
        lv_label_set_text(s_val_model_int, mbuf);
        lv_obj_set_style_text_font(s_val_model_int, &ui_font_14, 0);
        lv_obj_set_style_text_color(s_val_model_int, COL_TEXT_MAIN, 0);
        lv_obj_align(s_val_model_int, LV_ALIGN_RIGHT_MID, -10, 0);

        // TEST Flash Button
        lv_obj_t *btest = lv_obj_create(brow);
        ui_style_clean_box(btest);
        lv_obj_set_size(btest, 216, 120);
        lv_obj_set_style_radius(btest, 12, 0);
        lv_obj_set_style_bg_color(btest, COL_AMBER, 0);
        lv_obj_set_style_bg_opa(btest, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(btest, 1, 0);
        lv_obj_set_style_border_color(btest, lv_color_hex(0xFFB74D), 0);
        lv_obj_set_flex_flow(btest, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(btest, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(btest, 6, 0);
        lv_obj_set_clickable(btest, true);
        lv_obj_add_event_cb(btest, on_flash_test_click, LV_EVENT_CLICKED, NULL);

        lv_obj_t *bt1 = lv_label_create(btest);
        lv_label_set_text(bt1, LV_SYMBOL_CHARGE " TEST");
        lv_obj_set_style_text_font(bt1, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(bt1, COL_BG_SCREEN, 0);

        char tsub[32];
        snprintf(tsub, sizeof(tsub), "引闪测试 (Grp %c)", (char)('A' + sel->group_idx));
        lv_obj_t *bt2 = lv_label_create(btest);
        lv_label_set_text(bt2, tsub);
        lv_obj_set_style_text_font(bt2, &ui_font_12, 0);
        lv_obj_set_style_text_color(bt2, COL_BG_SCREEN, 0);
        return;
    }

    // --- Constant Light Header: CCT / (HSI) / FX + Big Power Button ---
    bool supports_color = (sel->type == FIXTURE_TYPE_RGB_CCT);
    bool sel_online = console_model_fixture_list().online_mask & (1u << sel->id);
    bool pwr_on = sel_online && sel->on && !g_console.blackout;

    lv_obj_t *mg = lv_obj_create(phdr);
    ui_style_clean_box(mg);
    lv_obj_set_size(mg, LV_SIZE_CONTENT, 34);
    lv_obj_set_flex_flow(mg, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(mg, 6, 0);

    static const light_mode_t morder[4] = {LIGHT_MODE_CCT, LIGHT_MODE_HSI, LIGHT_MODE_WHEEL, LIGHT_MODE_FX};
    static const char *mnames[4] = {"CCT", "HSI", "色轮", "FX"};
    for (int i = 0; i < 4; i++) {
        light_mode_t m = morder[i];
        if (sel->proto != PROTO_AMARAN_MESH && m == LIGHT_MODE_FX) continue;
        if (!supports_color && (m == LIGHT_MODE_HSI || m == LIGHT_MODE_WHEEL)) continue;
        bool act = (sel->mode == m);
        lv_obj_t *btn = lv_obj_create(mg);
        ui_style_clean_box(btn);
        lv_obj_set_size(btn, LV_SIZE_CONTENT, 34);
        lv_obj_set_style_pad_hor(btn, 14, 0);
        lv_obj_set_style_radius(btn, 8, 0);
        lv_obj_set_style_bg_color(btn, act ? COL_AMBER : COL_BG_CARD, 0);
        lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(btn, 1, 0);
        lv_obj_set_style_border_color(btn, act ? COL_AMBER : COL_BORDER, 0);
        lv_obj_set_clickable(btn, true);
        lv_obj_add_event_cb(btn, on_mode_click, LV_EVENT_CLICKED, (void *)(uintptr_t)m);

        lv_obj_t *l = lv_label_create(btn);
        lv_label_set_text(l, mnames[i]);
        lv_obj_set_style_text_font(l, &ui_font_14, 0);
        lv_obj_set_style_text_color(l, act ? COL_BG_SCREEN : COL_TEXT_MUTED, 0);
        lv_obj_center(l);
    }

    // Keep the fixture picker and power button grouped on the right so the
    // dropdown stays at a fixed x-position across RGB, bi-color, and Godox lights.
    lv_obj_t *rg = lv_obj_create(phdr);
    ui_style_clean_box(rg);
    lv_obj_set_size(rg, LV_SIZE_CONTENT, 34);
    lv_obj_set_flex_flow(rg, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(rg, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(rg, 10, 0);

    if (sel->proto == PROTO_AMARAN_MESH) create_model_picker(rg, sel);
    if (fixture_uses_nanlite(sel)) create_nanlite_model_picker(rg, sel);
    if (sel->proto == PROTO_GODOX_MESH && sel_online && !g_console.blackout) {
        s_model_picker = lv_dropdown_create(rg);
        lv_dropdown_set_options(s_model_picker, UI_POWER_OPTIONS);
        lv_dropdown_set_text(s_model_picker, UI_POWER_CONFIRM);
        style_fixture_picker(s_model_picker, sel->power_source == GD_POWER_UNKNOWN);
        lv_obj_add_event_cb(s_model_picker, on_power_confirm, LV_EVENT_VALUE_CHANGED, sel);
    }

    lv_obj_t *bpwr = lv_obj_create(rg);
    ui_style_clean_box(bpwr);
    lv_obj_set_size(bpwr, 108, 34);
    lv_obj_set_style_radius(bpwr, 8, 0);
    lv_obj_set_style_bg_color(bpwr, pwr_on ? COL_GREEN_DARK : COL_BG_CARD, 0);
    lv_obj_set_style_bg_opa(bpwr, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(bpwr, 1, 0);
    lv_obj_set_style_border_color(bpwr, pwr_on ? COL_GREEN : COL_BORDER, 0);
    lv_obj_set_clickable(bpwr, true);
    lv_obj_add_event_cb(bpwr, on_fixture_pwr_click, LV_EVENT_CLICKED, (void *)(uintptr_t)sel->id);

    lv_obj_t *bpwr_l = lv_label_create(bpwr);
    const char *hint = ui_power_hint(sel);
    lv_label_set_text(bpwr_l, !sel_online ? UI_OUTPUT_OFFLINE :
                      hint && sel->power_source == GD_POWER_UNKNOWN ? UI_POWER_START :
                      hint ? hint : pwr_on ? UI_OUTPUT_ON : UI_OUTPUT_OFF);
    lv_obj_set_style_text_font(bpwr_l, &ui_font_14, 0);
    lv_obj_set_style_text_color(bpwr_l, pwr_on ? COL_GREEN : COL_TEXT_MUTED, 0);
    lv_obj_center(bpwr_l);

    char int_buf[36];
    format_int_display(sel, int_buf, sizeof(int_buf));

    if (sel->mode == LIGHT_MODE_CCT) {
        if (!supports_color) {
            lv_obj_set_flex_align(body, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
            lv_obj_set_style_pad_row(body, 27, 0);
        }
        // 1. Intensity slider
        lv_obj_t *tr_int = ui_create_slider_block(body, "亮度 Intensity", int_buf, 52, &s_val_int, on_slider_int_touch);
        s_fill_int = ui_create_fill_bar(tr_int, (sel->intensity * (GRAD_W - 2)) / 100, 50, COL_AMBER_DIM, COL_AMBER);

        // 2. CCT gradient slider (omitted for fixed-CCT daylight fixtures)
        const amaran_profile_t *profile = fixture_profile(sel);
        if (profile->max_k > profile->min_k && !(fixture_uses_nanlite(sel) && !sel->nanlite_model)) {
            char cct_buf[16];
            snprintf(cct_buf, sizeof(cct_buf), "%uK", sel->cct);
            ui_update_cct_gradient(profile);
            char range[48];
            snprintf(range, sizeof(range), UI_CCT_RANGE, profile->min_k, profile->max_k);
            lv_obj_t *tr_cct = ui_create_slider_block(body, range, cct_buf, 52, &s_val_cct, on_slider_cct_touch);
            lv_obj_set_style_bg_opa(tr_cct, LV_OPA_TRANSP, 0);
            lv_obj_set_style_border_width(tr_cct, 0, 0);
            if (ui_cct_image()) {
                lv_obj_t *img = lv_image_create(tr_cct);
                lv_image_set_src(img, ui_cct_image());
                lv_obj_set_pos(img, 0, 0);
                lv_obj_set_clickable(img, false);
            }
            float cct_r = (float)(sel->cct - profile->min_k) / (profile->max_k - profile->min_k);
            s_thumb_cct = ui_create_thumb_line(tr_cct, 52, cct_r);
        }

        if (fixture_gm_scale(sel) != GM_NONE) {
            char gm_buf[24];
            format_gm(sel, gm_buf, sizeof(gm_buf));

            lv_obj_t *tr_gm = ui_create_slider_block(body, "绿 / 洋红偏移 (G/M)", gm_buf, 44, &s_val_gm, on_slider_gm_touch);
            lv_obj_set_style_bg_opa(tr_gm, LV_OPA_TRANSP, 0);
            lv_obj_set_style_border_width(tr_gm, 0, 0);
            if (ui_gm_image()) {
                lv_obj_t *img = lv_image_create(tr_gm);
                lv_image_set_src(img, ui_gm_image());
                lv_obj_set_pos(img, 0, 0);
                lv_obj_set_clickable(img, false);
            }
            int limit = fixture_ui_gm_limit(sel);
            s_thumb_gm = ui_create_thumb_line(tr_gm, 44, limit ? (float)(sel->gm + limit) / (2 * limit) : 0.5f);
        }
    } else if (sel->mode == LIGHT_MODE_HSI) {
        // 1. Hue Rainbow
        char hue_buf[16];
        snprintf(hue_buf, sizeof(hue_buf), "%u°", sel->hue);
        lv_obj_t *tr_hue = ui_create_slider_block(body, "色相 Hue (0° - 360°)", hue_buf, 52, &s_val_hue, on_slider_hue_touch);
        lv_obj_set_style_bg_opa(tr_hue, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(tr_hue, 0, 0);
        if (ui_hue_image()) {
            lv_obj_t *img = lv_image_create(tr_hue);
            lv_image_set_src(img, ui_hue_image());
            lv_obj_set_pos(img, 0, 0);
            lv_obj_set_clickable(img, false);
        }
        s_thumb_hue = ui_create_thumb_line(tr_hue, 52, (float)sel->hue / 360.0f);

        // 2. Saturation
        char sat_buf[16];
        snprintf(sat_buf, sizeof(sat_buf), "%u%%", sel->sat);
        lv_obj_t *tr_sat = ui_create_slider_block(body, "饱和度 Saturation", sat_buf, 52, &s_val_sat, on_slider_sat_touch);
        lv_color_t sat_col = lv_color_hex(hsl_to_rgb24(sel->hue, 85, 45));
        s_fill_sat = ui_create_fill_bar(tr_sat, (sel->sat * (GRAD_W - 2)) / 100, 50, sat_col, COL_TEXT_MAIN);

        // 3. Intensity
        lv_obj_t *tr_int = ui_create_slider_block(body, "亮度 Intensity", int_buf, 52, &s_val_int, on_slider_int_touch);
        s_fill_int = ui_create_fill_bar(tr_int, (sel->intensity * (GRAD_W - 2)) / 100, 50, COL_AMBER_DIM, COL_AMBER);

        // 4. 6 Gel Swatches
        lv_obj_t *grow = lv_obj_create(body);
        ui_style_clean_box(grow);
        lv_obj_set_size(grow, 524, 44);
        lv_obj_set_flex_flow(grow, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(grow, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

        for (int i = 0; i < GEL_COUNT; i++) {
            lv_obj_t *gb = lv_obj_create(grow);
            ui_style_clean_box(gb);
            lv_obj_set_size(gb, 80, 44);
            lv_obj_set_style_radius(gb, 8, 0);
            lv_obj_set_style_bg_color(gb, lv_color_hex(k_gel_swatches[i].hex_rgb), 0);
            lv_obj_set_style_bg_opa(gb, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(gb, 1, 0);
            lv_obj_set_style_border_color(gb, lv_color_hex(0x4B5563), 0);
            lv_obj_set_clickable(gb, true);
            lv_obj_add_event_cb(gb, on_gel_click, LV_EVENT_CLICKED, (void *)(uintptr_t)i);

            lv_obj_t *gl = lv_label_create(gb);
            lv_label_set_text(gl, k_gel_swatches[i].name);
            lv_obj_set_style_text_font(gl, &ui_font_12, 0);
            lv_obj_set_style_text_color(gl, (i == 2 || i == 5) ? COL_BG_SCREEN : COL_TEXT_MAIN, 0);
            lv_obj_center(gl);
        }
    } else if (sel->mode == LIGHT_MODE_WHEEL) {
        // Circular Color Wheel Sub-page (Sidus-style 2D HS wheel + live swatch + H/S pills + INT + 3x2 gels)
        lv_obj_t *wlayout = lv_obj_create(body);
        ui_style_clean_box(wlayout);
        lv_obj_set_size(wlayout, 524, 358);
        lv_obj_set_flex_flow(wlayout, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(wlayout, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

        // Left: 296x296 Interactive Circular HSV Color Wheel
        lv_obj_t *wbox = lv_obj_create(wlayout);
        ui_style_clean_box(wbox);
        lv_obj_set_size(wbox, WHEEL_SIZE, WHEEL_SIZE);
        lv_obj_set_clickable(wbox, true);
        lv_obj_add_event_cb(wbox, on_wheel_touch, LV_EVENT_PRESSED, NULL);
        lv_obj_add_event_cb(wbox, on_wheel_touch, LV_EVENT_PRESSING, NULL);

        if (ui_wheel_image()) {
            lv_obj_t *wimg = lv_image_create(wbox);
            lv_image_set_src(wimg, ui_wheel_image());
            lv_obj_set_pos(wimg, 0, 0);
            lv_obj_set_clickable(wimg, false);
        }

        // Draggable reticle ring
        s_wheel_cursor = lv_obj_create(wbox);
        ui_style_clean_box(s_wheel_cursor);
        lv_obj_set_size(s_wheel_cursor, 24, 24);
        lv_obj_set_style_radius(s_wheel_cursor, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(s_wheel_cursor, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(s_wheel_cursor, 3, 0);
        lv_obj_set_style_border_color(s_wheel_cursor, COL_TEXT_MAIN, 0);
        lv_obj_set_style_outline_width(s_wheel_cursor, 2, 0);
        lv_obj_set_style_outline_color(s_wheel_cursor, COL_BG_SCREEN, 0);
        lv_obj_set_clickable(s_wheel_cursor, false);
        position_wheel_cursor(sel->hue, sel->sat);

        // Right Column (212 x 330): Live Swatch + H/S Readouts + INT Slider + 3x2 Quick Gels
        lv_obj_t *rcol = lv_obj_create(wlayout);
        ui_style_clean_box(rcol);
        lv_obj_set_size(rcol, 212, 332);
        lv_obj_set_flex_flow(rcol, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(rcol, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

        // 1. Live Color Swatch
        s_wheel_swatch = lv_obj_create(rcol);
        ui_style_clean_box(s_wheel_swatch);
        lv_obj_set_size(s_wheel_swatch, 212, 50);
        lv_obj_set_style_radius(s_wheel_swatch, 10, 0);
        lv_obj_set_style_bg_color(s_wheel_swatch, lv_color_hex(hsv_to_rgb24(sel->hue, sel->sat, 100)), 0);
        lv_obj_set_style_bg_opa(s_wheel_swatch, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(s_wheel_swatch, 1, 0);
        lv_obj_set_style_border_color(s_wheel_swatch, lv_color_hex(0x4B5563), 0);

        // 2. H & S Bordered Readout Pills
        lv_obj_t *hsrow = lv_obj_create(rcol);
        ui_style_clean_box(hsrow);
        lv_obj_set_size(hsrow, 212, 42);
        lv_obj_set_flex_flow(hsrow, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(hsrow, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

        lv_obj_t *hpill = lv_obj_create(hsrow);
        ui_style_clean_box(hpill);
        lv_obj_set_size(hpill, 102, 42);
        lv_obj_set_style_radius(hpill, 8, 0);
        lv_obj_set_style_bg_color(hpill, COL_BG_BAR, 0);
        lv_obj_set_style_bg_opa(hpill, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(hpill, 1, 0);
        lv_obj_set_style_border_color(hpill, COL_BORDER, 0);

        char htxt[16];
        snprintf(htxt, sizeof(htxt), "H: %u°", sel->hue);
        s_wheel_val_h = lv_label_create(hpill);
        lv_label_set_text(s_wheel_val_h, htxt);
        lv_obj_set_style_text_font(s_wheel_val_h, &ui_font_14, 0);
        lv_obj_set_style_text_color(s_wheel_val_h, COL_TEXT_MAIN, 0);
        lv_obj_center(s_wheel_val_h);

        lv_obj_t *spill = lv_obj_create(hsrow);
        ui_style_clean_box(spill);
        lv_obj_set_size(spill, 102, 42);
        lv_obj_set_style_radius(spill, 8, 0);
        lv_obj_set_style_bg_color(spill, COL_BG_BAR, 0);
        lv_obj_set_style_bg_opa(spill, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(spill, 1, 0);
        lv_obj_set_style_border_color(spill, COL_BORDER, 0);

        char stxt[16];
        snprintf(stxt, sizeof(stxt), "S: %u%%", sel->sat);
        s_wheel_val_s = lv_label_create(spill);
        lv_label_set_text(s_wheel_val_s, stxt);
        lv_obj_set_style_text_font(s_wheel_val_s, &ui_font_14, 0);
        lv_obj_set_style_text_color(s_wheel_val_s, COL_TEXT_MAIN, 0);
        lv_obj_center(s_wheel_val_s);

        // 3. Brightness INT Slider Block (212px)
        lv_obj_t *iblk = lv_obj_create(rcol);
        ui_style_clean_box(iblk);
        lv_obj_set_size(iblk, 212, 76);
        lv_obj_set_flex_flow(iblk, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(iblk, 6, 0);

        lv_obj_t *ihdr = lv_obj_create(iblk);
        ui_style_clean_box(ihdr);
        lv_obj_set_size(ihdr, 212, 22);
        lv_obj_set_flex_flow(ihdr, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(ihdr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

        lv_obj_t *ititle = lv_label_create(ihdr);
        lv_label_set_text(ititle, "亮度 INT");
        lv_obj_set_style_text_font(ititle, &ui_font_14, 0);
        lv_obj_set_style_text_color(ititle, COL_TEXT_SUB, 0);

        s_val_int = lv_label_create(ihdr);
        lv_label_set_text(s_val_int, int_buf);
        lv_obj_set_style_text_font(s_val_int, &ui_font_14, 0);
        lv_obj_set_style_text_color(s_val_int, COL_TEXT_MAIN, 0);

        lv_obj_t *tr_wint = ui_create_slider_track(iblk, 212, 48, COL_BG_CARD, on_slider_int_touch);
        s_fill_int = ui_create_fill_bar(tr_wint, (sel->intensity * (TRACK_W(212) - 2)) / 100, 46, COL_AMBER_DIM, COL_AMBER);

        // 4. 3x2 Quick Gel Swatches
        lv_obj_t *ggrid = lv_obj_create(rcol);
        ui_style_clean_box(ggrid);
        lv_obj_set_size(ggrid, 212, 104);
        lv_obj_set_flex_flow(ggrid, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_set_flex_align(ggrid, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_SPACE_BETWEEN);
        lv_obj_set_style_pad_row(ggrid, 8, 0);
        lv_obj_set_style_pad_column(ggrid, 7, 0);

        for (int i = 0; i < GEL_COUNT; i++) {
            lv_obj_t *gb = lv_obj_create(ggrid);
            ui_style_clean_box(gb);
            lv_obj_set_size(gb, 66, 48);
            lv_obj_set_style_radius(gb, 8, 0);
            lv_obj_set_style_bg_color(gb, lv_color_hex(k_gel_swatches[i].hex_rgb), 0);
            lv_obj_set_style_bg_opa(gb, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(gb, 1, 0);
            lv_obj_set_style_border_color(gb, lv_color_hex(0x4B5563), 0);
            lv_obj_set_clickable(gb, true);
            lv_obj_add_event_cb(gb, on_gel_click, LV_EVENT_CLICKED, (void *)(uintptr_t)i);

            lv_obj_t *gl = lv_label_create(gb);
            lv_label_set_text(gl, k_gel_swatches[i].name);
            lv_obj_set_style_text_font(gl, &ui_font_12, 0);
            lv_obj_set_style_text_color(gl, (i == 2 || i == 5) ? COL_BG_SCREEN : COL_TEXT_MAIN, 0);
            lv_obj_center(gl);
        }
    } else {
        // FX Mode: 3x2 FX Cards + Speed Slider + Intensity Slider
        lv_obj_t *grid = lv_obj_create(body);
        ui_style_clean_box(grid);
        lv_obj_set_size(grid, 524, 174);
        lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_SPACE_BETWEEN);
        lv_obj_set_style_pad_row(grid, 10, 0);
        lv_obj_set_style_pad_column(grid, 10, 0);

        for (int i = 0; i < FX_COUNT; i++) {
            bool act = (sel->fx == i);
            lv_obj_t *fc = lv_obj_create(grid);
            ui_style_clean_box(fc);
            lv_obj_set_size(fc, 168, 82);
            lv_obj_set_style_radius(fc, 10, 0);
            lv_obj_set_style_bg_color(fc, act ? COL_AMBER_DARK : COL_BG_CARD, 0);
            lv_obj_set_style_bg_opa(fc, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(fc, 1, 0);
            lv_obj_set_style_border_color(fc, act ? COL_AMBER : COL_BORDER, 0);
            lv_obj_set_flex_flow(fc, LV_FLEX_FLOW_COLUMN);
            lv_obj_set_flex_align(fc, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
            lv_obj_set_style_pad_row(fc, 6, 0);
            lv_obj_set_clickable(fc, true);
            lv_obj_add_event_cb(fc, on_fx_click, LV_EVENT_CLICKED, (void *)(uintptr_t)i);

            lv_obj_t *fi = lv_label_create(fc);
            lv_label_set_text(fi, k_fx_list[i].tag);
            lv_obj_set_style_text_font(fi, &ui_font_16, 0);
            lv_obj_set_style_text_color(fi, act ? COL_AMBER : COL_TEXT_MUTED, 0);

            lv_obj_t *fn = lv_label_create(fc);
            lv_label_set_text(fn, k_fx_list[i].name);
            lv_obj_set_style_text_font(fn, &ui_font_14, 0);
            lv_obj_set_style_text_color(fn, act ? COL_AMBER : COL_TEXT_SUB, 0);
        }

        char sp_buf[16];
        snprintf(sp_buf, sizeof(sp_buf), "Lv.%u", sel->fx_speed);
        lv_obj_t *tr_sp = ui_create_slider_block(body, "特效频率 / 速度 (1 - 10)", sp_buf, 46, &s_val_fxspd, on_slider_fxspd_touch);
        s_fill_fxspd = ui_create_fill_bar(tr_sp, ((sel->fx_speed - 1) * (GRAD_W - 2)) / 9, 44, COL_PURPLE_DIM, COL_PURPLE);

        lv_obj_t *tr_int = ui_create_slider_block(body, "亮度 Intensity", int_buf, 44, &s_val_int, on_slider_int_touch);
        s_fill_int = ui_create_fill_bar(tr_int, (sel->intensity * (GRAD_W - 2)) / 100, 42, COL_AMBER_DIM, COL_AMBER);
    }
}

void ui_console_select_fixture(uint8_t fixture_id) {
    if (fixture_id >= FIXTURE_COUNT || !g_console.fixtures[fixture_id].paired) return;
    g_console.selected_fixture_id = fixture_id;
    if (g_console.active_tab != TAB_CONTROL) return;
    if (!s_control_panel || !s_cards[fixture_id]) {
        ui_render_control_page();
        return;
    }
    if (s_ctrl_list) {
        lv_obj_scroll_to_view(s_cards[fixture_id], LV_ANIM_ON);
    }
    s_selection_pending = true;
    render_control_panel();
}
