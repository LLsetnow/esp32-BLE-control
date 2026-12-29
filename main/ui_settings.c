#include "console_ota.h"
#include "scene_fade.h"
#include "ui_internal.h"

static lv_timer_t *s_reconnect_timer = NULL;
// Settings live references
static lv_obj_t *s_val_bright = NULL;
static lv_obj_t *s_fill_bright = NULL;

static lv_obj_t *s_settings_list = NULL;
static int32_t s_settings_list_scroll_y = 0;
static void on_settings_list_scroll(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    if (obj == s_settings_list) s_settings_list_scroll_y = lv_obj_get_scroll_y(obj);
}

bool ui_settings_scrolling(void) { return s_settings_list && lv_obj_is_scrolling(s_settings_list); }

void ui_settings_reset(void) {
    s_settings_list = NULL;
    s_val_bright = s_fill_bright = NULL;
}
// ============================================================================
// Page 4: Settings Page
// ============================================================================
static void on_slider_bright_touch(lv_event_t *e) {
    lv_obj_t *track = lv_event_get_target(e);
    uint8_t val = ui_slider_value(e, g_console.brightness, 10, 100, 1, 1, false);
    if (val == g_console.brightness) return;
    g_console.brightness = val;

    int32_t tw = lv_obj_get_width(track) - 2;
    ui_fill_width(e, s_fill_bright, (int32_t)lroundf(((float)(val - 10) / 90.0f) * tw));
    if (s_val_bright) {
        char buf[12];
        snprintf(buf, sizeof(buf), "%u%%", val);
        lv_label_set_text(s_val_bright, buf);
    }
    ui_update_screen_dimmer();
}

static void on_sleep_click(lv_event_t *e) {
    sleep_mode_t sm = (sleep_mode_t)(uintptr_t)lv_event_get_user_data(e);
    g_console.sleep_mode = sm;
    const char *s = (sm == SLEEP_NEVER) ? "自动息屏时间 -> 常亮" :
                    (sm == SLEEP_1M ? "自动息屏时间 -> 1 分钟" : "自动息屏时间 -> 5 分钟");
    ble_mock_emit_sys(s);
    ui_render_settings_page();
}

static void on_ota_hold(lv_event_t *e) {
    (void)e;
    amaran_mesh_stats_t stats;
    amaran_pair_status_t pair;
    amaran_mesh_get_stats(&stats);
    amaran_mesh_get_pair_status(&pair);
    if (!console_ota_available()) ui_console_show_toast(UI_OTA_UNAVAILABLE);
    else if (stats.scanning || amaran_pair_is_active(pair.state) || scene_fade_active())
        ui_console_show_toast(UI_OTA_BUSY);
    else console_ota_request();
}

static void on_factory_reset_click(lv_event_t *e) {
    (void)e;
    console_model_reset_defaults();
    console_model_sync_amaran_cfg();
    console_model_save_scenes_nvs();
    g_console.active_tab = TAB_SETTINGS;
    ble_mock_emit_sys("已恢复出厂默认灯具参数与场景预设");
    ui_console_show_toast("已恢复出厂预设");
    ui_render_screen();
}

static void reconnect_done_cb(lv_timer_t *t) {
    (void)t;
    s_reconnect_timer = NULL;
    g_console.reconnecting = false;
    ble_mock_emit_reconnect(true);
    if (console_model_get_paired_count() == 0) {
        ui_console_show_toast("当前暂无蓝牙节点，请先扫描添加");
    } else if (amaran_mesh_is_ready()) {
        ui_console_show_toast(UI_MESH_POLLED);
    } else {
        ui_console_show_toast("BLE Mesh 正在初始化");
    }
    ui_update_header();
    if (g_console.active_tab == TAB_SETTINGS) {
        ui_render_settings_page();
    }
}

static void on_ble_reconnect_click(lv_event_t *e) {
    (void)e;
    if (console_model_get_paired_count() == 0) {
        ui_console_show_toast("当前暂无蓝牙节点，请先扫描添加");
        return;
    }
    if (g_console.reconnecting) return;
    g_console.reconnecting = true;
    ble_mock_emit_reconnect(false);
    ui_render_settings_page();
    if (s_reconnect_timer) lv_timer_delete(s_reconnect_timer);
    s_reconnect_timer = lv_timer_create(reconnect_done_cb, 1200, NULL);
    lv_timer_set_repeat_count(s_reconnect_timer, 1);
}

static void on_open_scan_click(lv_event_t *e) {
    (void)e;
    ui_open_scan_modal();
}

static void async_unpair_node(void *arg) {
    uint8_t slot = (uint8_t)(uintptr_t)arg;
    if (slot < AMARAN_SLOT_COUNT) {
        amaran_mesh_unpair_slot(slot);
        console_model_sync_amaran_cfg();
        ui_update_header();
        if (g_console.active_tab == TAB_SETTINGS) {
            ui_render_settings_page();
        }
        ui_console_show_toast("已移除该蓝牙节点");
    }
}

static void on_unpair_node_click(lv_event_t *e) {
    void *slot_ptr = lv_event_get_user_data(e);
    lv_async_call(async_unpair_node, slot_ptr);
}

void ui_render_settings_page(void) {
    ui_clear_page_refs();
    lv_obj_clean(ui_content());

    // Left Column (x=14, w=379)
    // Card 1: Screen Backlight Brightness
    lv_obj_t *c1 = lv_obj_create(ui_content());
    ui_style_clean_box(c1);
    lv_obj_set_pos(c1, 14, 14);
    lv_obj_set_size(c1, 379, 108);
    lv_obj_set_style_bg_color(c1, COL_BG_CARD, 0);
    lv_obj_set_style_bg_opa(c1, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c1, 14, 0);
    lv_obj_set_style_border_width(c1, 1, 0);
    lv_obj_set_style_border_color(c1, COL_BORDER, 0);
    lv_obj_set_style_pad_all(c1, 14, 0);

    lv_obj_t *c1_t = lv_label_create(c1);
    lv_label_set_text(c1_t, "屏幕背光亮度 (CH422G)");
    lv_obj_set_pos(c1_t, 0, 0);
    lv_obj_set_style_text_font(c1_t, &ui_font_14, 0);
    lv_obj_set_style_text_color(c1_t, COL_TEXT_MAIN, 0);

    char bbuf[12];
    snprintf(bbuf, sizeof(bbuf), "%u%%", g_console.brightness);
    s_val_bright = lv_label_create(c1);
    lv_label_set_text(s_val_bright, bbuf);
    lv_obj_align(s_val_bright, LV_ALIGN_TOP_RIGHT, 0, -1);
    lv_obj_set_style_text_font(s_val_bright, &ui_font_16, 0);
    lv_obj_set_style_text_color(s_val_bright, COL_AMBER, 0);

    lv_obj_t *tr_b = ui_create_slider_track(c1, 349, 44, COL_BG_BAR, on_slider_bright_touch);
    lv_obj_set_pos(lv_obj_get_parent(tr_b), 0, 32);
    int32_t bw = (int32_t)lroundf(((float)(g_console.brightness - 10) / 90.0f) * (TRACK_W(349) - 2));
    s_fill_bright = ui_create_fill_bar(tr_b, bw, 42, COL_AMBER_DIM, COL_AMBER);

    // Card 2: Auto Sleep Time
    lv_obj_t *c2 = lv_obj_create(ui_content());
    ui_style_clean_box(c2);
    lv_obj_set_pos(c2, 14, 134);
    lv_obj_set_size(c2, 379, 104);
    lv_obj_set_style_bg_color(c2, COL_BG_CARD, 0);
    lv_obj_set_style_bg_opa(c2, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c2, 14, 0);
    lv_obj_set_style_border_width(c2, 1, 0);
    lv_obj_set_style_border_color(c2, COL_BORDER, 0);
    lv_obj_set_style_pad_all(c2, 14, 0);

    lv_obj_t *c2_t = lv_label_create(c2);
    lv_label_set_text(c2_t, "自动息屏时间");
    lv_obj_set_pos(c2_t, 0, 0);
    lv_obj_set_style_text_font(c2_t, &ui_font_14, 0);
    lv_obj_set_style_text_color(c2_t, COL_TEXT_MAIN, 0);

    static const char *slabels[3] = {"常亮", "1 分钟", "5 分钟"};
    for (int i = 0; i < 3; i++) {
        bool act = ((int)g_console.sleep_mode == i);
        lv_obj_t *sb = lv_obj_create(c2);
        ui_style_clean_box(sb);
        lv_obj_set_pos(sb, i * 119, 32);
        lv_obj_set_size(sb, 111, 40);
        lv_obj_set_style_radius(sb, 8, 0);
        lv_obj_set_style_bg_color(sb, act ? COL_AMBER : COL_BG_BAR, 0);
        lv_obj_set_style_bg_opa(sb, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(sb, 1, 0);
        lv_obj_set_style_border_color(sb, act ? COL_AMBER : COL_BORDER, 0);
        lv_obj_set_clickable(sb, true);
        lv_obj_add_event_cb(sb, on_sleep_click, LV_EVENT_CLICKED, (void *)(uintptr_t)i);

        lv_obj_t *sl = lv_label_create(sb);
        lv_label_set_text(sl, slabels[i]);
        lv_obj_set_style_text_font(sl, &ui_font_14, 0);
        lv_obj_set_style_text_color(sl, act ? COL_BG_SCREEN : COL_TEXT_SUB, 0);
        lv_obj_center(sl);
    }

    // Card 3: Factory Reset
    lv_obj_t *c3 = lv_obj_create(ui_content());
    ui_style_clean_box(c3);
    lv_obj_set_pos(c3, 14, 250);
    lv_obj_set_size(c3, 379, 172);
    lv_obj_set_style_bg_color(c3, COL_BG_CARD, 0);
    lv_obj_set_style_bg_opa(c3, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c3, 14, 0);
    lv_obj_set_style_border_width(c3, 1, 0);
    lv_obj_set_style_border_color(c3, COL_BORDER, 0);
    lv_obj_set_style_pad_all(c3, 14, 0);

    lv_obj_t *c3_t = lv_label_create(c3);
    lv_label_set_text(c3_t, "系统与出厂预设");
    lv_obj_set_pos(c3_t, 0, 0);
    lv_obj_set_style_text_font(c3_t, &ui_font_14, 0);
    lv_obj_set_style_text_color(c3_t, COL_TEXT_MAIN, 0);

    lv_obj_t *c3_d = lv_label_create(c3);
    lv_label_set_text(c3_d, "重置全部灯具参数、总推子及 6 组片场场景");
    lv_obj_set_pos(c3_d, 0, 26);
    lv_obj_set_width(c3_d, 349);
    lv_obj_set_style_text_font(c3_d, &ui_font_12, 0);
    lv_obj_set_style_text_color(c3_d, COL_TEXT_MUTED, 0);

    lv_obj_t *breset = lv_obj_create(c3);
    ui_style_clean_box(breset);
    lv_obj_set_size(breset, 166, 44);
    lv_obj_align(breset, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_radius(breset, 10, 0);
    lv_obj_set_style_bg_color(breset, COL_RED_DARK, 0);
    lv_obj_set_style_bg_opa(breset, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(breset, 1, 0);
    lv_obj_set_style_border_color(breset, COL_RED, 0);
    lv_obj_set_clickable(breset, true);
    lv_obj_add_event_cb(breset, on_factory_reset_click, LV_EVENT_CLICKED, NULL);

    lv_obj_t *brl = lv_label_create(breset);
    lv_label_set_text(brl, "恢复出厂预设");
    lv_obj_set_style_text_font(brl, &ui_font_14, 0);
    lv_obj_set_style_text_color(brl, COL_RED_TEXT, 0);
    lv_obj_center(brl);

    lv_obj_t *update = lv_obj_create(c3);
    ui_style_clean_box(update);
    lv_obj_set_size(update, 169, 44);
    lv_obj_align(update, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_radius(update, 10, 0);
    lv_obj_set_style_bg_color(update, COL_BG_ELEVATED, 0);
    lv_obj_set_style_bg_opa(update, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(update, 1, 0);
    lv_obj_set_style_border_color(update, COL_BORDER, 0);
    lv_obj_set_clickable(update, true);
    lv_obj_add_event_cb(update, on_ota_hold, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_t *update_label = lv_label_create(update);
    lv_label_set_text(update_label, UI_OTA_ENTRY);
    lv_obj_set_style_text_font(update_label, &ui_font_14, 0);
    lv_obj_set_style_text_color(update_label, COL_AMBER, 0);
    lv_obj_center(update_label);

    // Right Column (x=407, w=379, h=408): BLE Node Status
    lv_obj_t *rc = lv_obj_create(ui_content());
    ui_style_clean_box(rc);
    lv_obj_set_pos(rc, 407, 14);
    lv_obj_set_size(rc, 379, 408);
    lv_obj_set_style_bg_color(rc, COL_BG_CARD, 0);
    lv_obj_set_style_bg_opa(rc, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(rc, 14, 0);
    lv_obj_set_style_border_width(rc, 1, 0);
    lv_obj_set_style_border_color(rc, COL_BORDER, 0);
    lv_obj_set_style_pad_all(rc, 14, 0);

    bool mesh_ready = amaran_mesh_is_ready();
    bool local_prov = amaran_mesh_get_cfg()->local_prov;
    fixture_list_t fixtures = console_model_fixture_list();
    uint8_t online_cnt = fixtures.online_count;
    uint8_t paired_cnt = fixtures.count;
    char rt1_buf[44];
    if (paired_cnt == 0) {
        snprintf(rt1_buf, sizeof(rt1_buf), "BLE 节点列表 (0)");
    } else {
        snprintf(rt1_buf, sizeof(rt1_buf), "BLE 节点列表 (%u/%u)", online_cnt, paired_cnt);
    }
    lv_obj_t *rt1 = lv_label_create(rc);
    lv_label_set_text(rt1, rt1_buf);
    lv_obj_set_pos(rt1, 0, 0);
    lv_obj_set_style_text_font(rt1, &ui_font_14, 0);
    lv_obj_set_style_text_color(rt1, COL_TEXT_MAIN, 0);

    lv_obj_t *rt2 = lv_label_create(rc);
    lv_label_set_text(rt2, mesh_ready ? (local_prov ? "独立配网器就绪" : "Mesh 已就绪") : "初始化中");
    lv_obj_align(rt2, LV_ALIGN_TOP_RIGHT, 0, 2);
    lv_obj_set_style_text_font(rt2, &ui_font_12, 0);
    lv_obj_set_style_text_color(rt2, mesh_ready ? COL_GREEN : COL_AMBER, 0);

    if (paired_cnt == 0) {
        lv_obj_t *empty = lv_obj_create(rc);
        ui_style_clean_box(empty);
        lv_obj_set_pos(empty, 0, 32);
        lv_obj_set_size(empty, 349, 286);
        lv_obj_set_style_bg_color(empty, COL_BG_BAR, 0);
        lv_obj_set_style_bg_opa(empty, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(empty, 10, 0);
        lv_obj_set_style_border_width(empty, 1, 0);
        lv_obj_set_style_border_color(empty, COL_BORDER, 0);
        lv_obj_set_flex_flow(empty, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(empty, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(empty, 8, 0);

        lv_obj_t *et1 = lv_label_create(empty);
        lv_label_set_text(et1, "暂无蓝牙设备节点");
        lv_obj_set_style_text_font(et1, &ui_font_14, 0);
        lv_obj_set_style_text_color(et1, COL_TEXT_SUB, 0);

        lv_obj_t *et2 = lv_label_create(empty);
        lv_label_set_text(et2, "点击下方「扫描添加蓝牙新灯」配对连接");
        lv_obj_set_style_text_font(et2, &ui_font_12, 0);
        lv_obj_set_style_text_color(et2, COL_TEXT_DIM, 0);
    } else {
        lv_obj_t *node_list = lv_obj_create(rc);
        ui_style_clean_box(node_list);
        s_settings_list = node_list;
        lv_obj_set_pos(node_list, 0, 30);
        lv_obj_set_size(node_list, 351, 294);
        lv_obj_set_style_bg_color(node_list, COL_BG_CARD, 0);
        lv_obj_set_style_bg_opa(node_list, LV_OPA_COVER, 0);
        lv_obj_set_flex_flow(node_list, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(node_list, 7, 0);
        lv_obj_set_style_pad_right(node_list, 4, 0);
        ui_configure_scroll_container(node_list, LV_DIR_VER, on_settings_list_scroll);

        for (int row_idx = 0; row_idx < paired_cnt; ++row_idx) {
            int i = fixtures.slots[row_idx];
            const fixture_t *f = &g_console.fixtures[i];
            bool online = row_idx < online_cnt;

            lv_obj_t *row = lv_obj_create(node_list);
            ui_style_clean_box(row);
            lv_obj_set_size(row, 345, 51);
            lv_obj_set_style_bg_color(row, COL_BG_BAR, 0);
            lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
            lv_obj_set_style_radius(row, 10, 0);
            lv_obj_set_style_border_width(row, 1, 0);
            lv_obj_set_style_border_color(row, COL_BORDER, 0);
            lv_obj_set_style_pad_hor(row, 12, 0);
            lv_obj_set_style_pad_ver(row, 6, 0);

            lv_obj_t *rn = ui_create_fixture_name_label(row, f, 176, &ui_font_14);
            lv_obj_set_pos(rn, 0, 0);
            if (!online) lv_obj_set_style_text_color(rn, COL_TEXT_DIM, 0);

            char rinfo[64];
            snprintf(rinfo, sizeof(rinfo), "%s · %s (%s)", ui_fixture_kind_label(f), f->proto_label, f->addr);
            lv_obj_t *ri = lv_label_create(row);
            lv_label_set_text(ri, rinfo);
            lv_obj_set_pos(ri, 0, 21);
            lv_obj_set_style_text_font(ri, &ui_font_12, 0);
            lv_obj_set_style_text_color(ri, online ? COL_TEXT_MUTED : COL_TEXT_DIM, 0);

            bool active = online && f->on && !g_console.blackout;
            const char *hint = ui_power_hint(f);
            const char *st_txt = !online ? UI_OFFLINE : hint ? hint : active ? UI_ONLINE : UI_POWER_OFF;
            lv_color_t st_col = !online ? COL_TEXT_DIM : active ? COL_GREEN : COL_TEXT_MUTED;
            char rssi_buf[20] = "-- dBm";
            if (online) {
                snprintf(rssi_buf, sizeof(rssi_buf), "%d dBm", f->rssi);
            }

            lv_obj_t *rs = lv_label_create(row);
            lv_label_set_text(rs, st_txt);
            lv_obj_align(rs, LV_ALIGN_TOP_RIGHT, -54, 1);
            lv_obj_set_style_text_font(rs, &ui_font_12, 0);
            lv_obj_set_style_text_color(rs, st_col, 0);

            lv_obj_t *rr = lv_label_create(row);
            lv_label_set_text(rr, rssi_buf);
            lv_obj_align(rr, LV_ALIGN_BOTTOM_RIGHT, -54, -1);
            lv_obj_set_style_text_font(rr, &ui_font_12, 0);
            lv_obj_set_style_text_color(rr, COL_TEXT_MUTED, 0);

            // Per-row Remove button
            lv_obj_t *brm = lv_obj_create(row);
            ui_style_clean_box(brm);
            lv_obj_set_size(brm, 44, 28);
            lv_obj_align(brm, LV_ALIGN_RIGHT_MID, 0, 0);
            lv_obj_set_style_radius(brm, 6, 0);
            lv_obj_set_style_bg_color(brm, COL_RED_DARK, 0);
            lv_obj_set_style_bg_opa(brm, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(brm, 1, 0);
            lv_obj_set_style_border_color(brm, COL_RED, 0);
            lv_obj_set_clickable(brm, true);
            lv_obj_add_event_cb(brm, on_unpair_node_click, LV_EVENT_CLICKED, (void *)(uintptr_t)i);

            lv_obj_t *brml = lv_label_create(brm);
            lv_label_set_text(brml, "移除");
            lv_obj_set_style_text_font(brml, &ui_font_12, 0);
            lv_obj_set_style_text_color(brml, COL_RED_TEXT, 0);
            lv_obj_center(brml);
        }

        if (s_settings_list_scroll_y > 0) {
            lv_obj_update_layout(node_list);
            lv_obj_scroll_to_y(node_list, s_settings_list_scroll_y, LV_ANIM_OFF);
            s_settings_list_scroll_y = lv_obj_get_scroll_y(node_list);
        }
    }

    // Bottom action row: [扫描添加蓝牙新灯] (Primary Amber) + [一键重连] (Secondary)
    lv_obj_t *bscan = lv_obj_create(rc);
    ui_style_clean_box(bscan);
    lv_obj_set_size(bscan, 206, 44);
    lv_obj_align(bscan, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_radius(bscan, 10, 0);
    lv_obj_set_style_bg_color(bscan, COL_AMBER, 0);
    lv_obj_set_style_bg_opa(bscan, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(bscan, 1, 0);
    lv_obj_set_style_border_color(bscan, COL_AMBER, 0);
    lv_obj_set_clickable(bscan, true);
    lv_obj_add_event_cb(bscan, on_open_scan_click, LV_EVENT_CLICKED, (void *)(uintptr_t)0xFF);

    lv_obj_t *bscan_l = lv_label_create(bscan);
    lv_label_set_text(bscan_l, "扫描添加蓝牙新灯");
    lv_obj_set_style_text_font(bscan_l, &ui_font_14, 0);
    lv_obj_set_style_text_color(bscan_l, COL_BG_SCREEN, 0);
    lv_obj_center(bscan_l);

    lv_obj_t *brec = lv_obj_create(rc);
    ui_style_clean_box(brec);
    lv_obj_set_size(brec, 133, 44);
    lv_obj_align(brec, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_radius(brec, 10, 0);
    lv_obj_set_style_bg_color(brec, g_console.reconnecting ? COL_AMBER_DARK : COL_BG_ELEVATED, 0);
    lv_obj_set_style_bg_opa(brec, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(brec, 1, 0);
    lv_obj_set_style_border_color(brec, g_console.reconnecting ? COL_AMBER : lv_color_hex(0x374151), 0);
    lv_obj_set_clickable(brec, true);
    lv_obj_add_event_cb(brec, on_ble_reconnect_click, LV_EVENT_CLICKED, NULL);

    lv_obj_t *brec_l = lv_label_create(brec);
    lv_label_set_text(brec_l, g_console.reconnecting ? "握手中..." : "一键重连");
    lv_obj_set_style_text_font(brec_l, &ui_font_14, 0);
    lv_obj_set_style_text_color(brec_l, g_console.reconnecting ? COL_AMBER : COL_TEXT_MAIN, 0);
    lv_obj_center(brec_l);
}
