#include "scene_fade.h"
#include "ui_internal.h"
#include <stdatomic.h>

// ============================================================================
// Persistent Root & Header Widgets
// ============================================================================
static lv_obj_t *s_root = NULL;
static lv_obj_t *s_top_bar = NULL;
static lv_obj_t *s_tab_indicator;
static int32_t s_tab_x[4];
static const int32_t TAB_WIDTHS[] = {64, 78, 64, 64};
static lv_style_transition_dsc_t s_feedback;
static bool s_nav_pending;
static lv_obj_t *s_tab_labels[4] = {0};
static lv_obj_t *s_master_badge = NULL;
static lv_obj_t *s_master_badge_lbl = NULL;
static lv_obj_t *s_ble_dot = NULL;
static lv_obj_t *s_ble_lbl = NULL;
static lv_obj_t *s_blackout_btn = NULL;
static _Atomic bool s_remote_dirty = false;
static lv_obj_t *s_blackout_lbl = NULL;
static lv_obj_t *s_blackout_frame = NULL;
static lv_obj_t *s_content = NULL;
static lv_obj_t *s_flash_overlay = NULL;
static lv_obj_t *s_dim_overlay = NULL;
static lv_obj_t *s_toast_box = NULL;
static lv_obj_t *s_toast_lbl = NULL;

static lv_timer_t *s_toast_timer = NULL;
static lv_timer_t *s_blackout_pulse_timer = NULL;
static lv_timer_t *s_flash_burst_timer = NULL;
static bool s_blackout_pulse_phase = false;
static int s_flash_burst_step = 0;

void ui_clear_page_refs(void) {
    ui_control_reset();
    ui_mixer_reset();
    ui_settings_reset();
    ui_scenes_reset();
    ui_scroll_reset();
}
// ============================================================================
// Toast, Flash Burst, Dimming & Blackout Pulse
// ============================================================================
static void toast_hide_cb(lv_timer_t *t) {
    (void)t;
    if (s_toast_box) lv_obj_set_hidden(s_toast_box, true);
    if (s_toast_timer) {
        lv_timer_delete(s_toast_timer);
        s_toast_timer = NULL;
    }
}

void ui_console_show_toast(const char *msg) {
    if (!s_toast_box || !s_toast_lbl || !msg) return;
    lv_label_set_text(s_toast_lbl, msg);
    lv_obj_set_hidden(s_toast_box, false);
    lv_obj_move_foreground(s_toast_box);
    ui_tween(s_toast_box, ui_move_y, 0, -14, 150);
    if (s_toast_timer) {
        lv_timer_delete(s_toast_timer);
    }
    s_toast_timer = lv_timer_create(toast_hide_cb, 1700, NULL);
    lv_timer_set_repeat_count(s_toast_timer, 1);
}

static void flash_burst_cb(lv_timer_t *t) {
    (void)t;
    static const lv_opa_t opacities[] = {230, 175, 115, 65, 25, 0};
    if (s_flash_burst_step < 6) {
        lv_obj_set_style_bg_opa(s_flash_overlay, opacities[s_flash_burst_step], 0);
        s_flash_burst_step++;
    }
    if (s_flash_burst_step >= 6) {
        lv_obj_set_hidden(s_flash_overlay, true);
        lv_timer_delete(s_flash_burst_timer);
        s_flash_burst_timer = NULL;
    }
}

void ui_trigger_flash_burst(void) {
    if (!s_flash_overlay) return;
    s_flash_burst_step = 0;
    lv_obj_set_style_bg_opa(s_flash_overlay, 235, 0);
    lv_obj_set_hidden(s_flash_overlay, false);
    lv_obj_move_foreground(s_flash_overlay);
    if (s_flash_burst_timer) lv_timer_delete(s_flash_burst_timer);
    s_flash_burst_timer = lv_timer_create(flash_burst_cb, 45, NULL);
}

static void blackout_pulse_cb(lv_timer_t *t) {
    (void)t;
    if (!g_console.blackout || !s_blackout_btn || !s_blackout_lbl) return;
    s_blackout_pulse_phase = !s_blackout_pulse_phase;
    if (s_blackout_pulse_phase) {
        lv_obj_set_style_bg_color(s_blackout_btn, COL_RED, 0);
        lv_obj_set_style_text_color(s_blackout_lbl, COL_TEXT_MAIN, 0);
    } else {
        lv_obj_set_style_bg_color(s_blackout_btn, lv_color_hex(0x991B1B), 0);
        lv_obj_set_style_text_color(s_blackout_lbl, lv_color_hex(0xFECACA), 0);
    }
}

void ui_update_screen_dimmer(void) {
    if (!s_dim_overlay) return;
    // Map brightness 10..100 -> dark overlay opacity 165..0
    int b = g_console.brightness;
    if (b < 10) b = 10;
    if (b > 100) b = 100;
    if (b == 100) {
        lv_obj_set_hidden(s_dim_overlay, true);
    } else {
        uint8_t opa = (uint8_t)(((100 - b) * 165) / 90);
        lv_obj_set_style_bg_opa(s_dim_overlay, opa, 0);
        lv_obj_set_hidden(s_dim_overlay, false);
        lv_obj_move_foreground(s_dim_overlay);
    }
}

// ============================================================================
// A full page can take longer to draw than the animation itself. Start the
// small transitions after that frame, coalescing rapid changes to the latest target.
static void after_page_draw(lv_event_t *e) {
    (void)e;
    if (s_nav_pending) {
        s_nav_pending = false;
        int tab = g_console.active_tab;
        ui_tween(s_tab_indicator, ui_move_x, lv_obj_get_style_x(s_tab_indicator, 0), s_tab_x[tab], 185);
        ui_tween(s_tab_indicator, ui_size_x, lv_obj_get_style_width(s_tab_indicator, 0), TAB_WIDTHS[tab] - 20, 185);
    }
    ui_control_after_draw();
}

void ui_update_header(void) {
    static int last_tab = -1;
    int tab = g_console.active_tab;
    if (tab != last_tab) {
        for (int i = 0; i < 4; i++) {
            lv_obj_set_style_text_color(s_tab_labels[i], tab == i ? COL_TEXT_MAIN : COL_TEXT_MUTED, 0);
        }
        if (last_tab < 0) {
            lv_obj_set_x(s_tab_indicator, s_tab_x[tab]);
            lv_obj_set_width(s_tab_indicator, TAB_WIDTHS[tab] - 20);
        } else {
            s_nav_pending = true;
        }
        last_tab = tab;
    }

    if (g_console.master_dimmer < 100) {
        char buf[16];
        snprintf(buf, sizeof(buf), "M:%u%%", g_console.master_dimmer);
        lv_label_set_text(s_master_badge_lbl, buf);
        lv_obj_set_hidden(s_master_badge, false);
    } else {
        lv_obj_set_hidden(s_master_badge, true);
    }

    if (s_ble_dot && s_ble_lbl) {
        bool mesh_ok = amaran_mesh_is_ready();
        fixture_list_t list = console_model_fixture_list();
        uint8_t online = list.online_count;
        uint8_t paired = list.count;
        char ble_txt[24];
        if (!mesh_ok) {
            snprintf(ble_txt, sizeof(ble_txt), "BLE 初始化");
            lv_obj_set_style_bg_color(s_ble_dot, COL_AMBER, 0);
        } else if (paired == 0) {
            snprintf(ble_txt, sizeof(ble_txt), "BLE 0 台");
            lv_obj_set_style_bg_color(s_ble_dot, COL_TEXT_DIM, 0);
        } else {
            snprintf(ble_txt, sizeof(ble_txt), "BLE %u/%u", online, paired);
            lv_obj_set_style_bg_color(s_ble_dot, online > 0 ? COL_GREEN : COL_AMBER, 0);
        }
        lv_label_set_text(s_ble_lbl, ble_txt);
    }

    if (g_console.blackout) {
        lv_obj_set_style_bg_color(s_blackout_btn, COL_RED, 0);
        lv_obj_set_style_text_color(s_blackout_lbl, COL_TEXT_MAIN, 0);
        lv_obj_set_hidden(s_blackout_frame, false);
        lv_obj_move_foreground(s_blackout_frame);
        if (!s_blackout_pulse_timer) {
            s_blackout_pulse_timer = lv_timer_create(blackout_pulse_cb, 550, NULL);
        }
    } else {
        lv_obj_set_style_bg_color(s_blackout_btn, COL_RED_DARK, 0);
        lv_obj_set_style_text_color(s_blackout_lbl, COL_RED_TEXT, 0);
        lv_obj_set_hidden(s_blackout_frame, true);
        if (s_blackout_pulse_timer) {
            lv_timer_delete(s_blackout_pulse_timer);
            s_blackout_pulse_timer = NULL;
        }
    }

    ui_update_screen_dimmer();
}

// ============================================================================
// Top Bar Callbacks
// ============================================================================
static void on_tab_click(lv_event_t *e) {
    ui_tab_t tab = (ui_tab_t)(uintptr_t)lv_event_get_user_data(e);
    if (g_console.active_tab == tab) return;
    g_console.active_tab = tab;
    ui_render_screen();
}

static void on_blackout_click(lv_event_t *e) {
    (void)e;
    g_console.blackout = !g_console.blackout;
    ble_mock_emit_blackout(g_console.blackout);
    ui_console_show_toast(g_console.blackout ? "已进入 BLACKOUT 全局熄灯" : "已恢复灯光输出");
    ui_render_screen();
}

// ============================================================================
// Master Screen Router & Persistent Shell Creation
// ============================================================================
void ui_render_screen(void) {
    ui_update_header();
    // The page is replaced as a unit. Avoid invalidating each child as it is built.
    lv_display_t *disp = lv_obj_get_display(s_content);
    lv_display_enable_invalidation(disp, false);
    switch (g_console.active_tab) {
    case TAB_CONTROL:  ui_render_control_page();  break;
    case TAB_MIXER:    ui_render_mixer_page();    break;
    case TAB_SCENES:   ui_render_scenes_page();   break;
    case TAB_SETTINGS: ui_render_settings_page(); break;
    }
    lv_display_enable_invalidation(disp, true);
    lv_obj_invalidate(s_content);
}

static void feedback_timer_cb(lv_timer_t *timer) {
    (void)timer;
    if (scene_fade_tick(lv_tick_get())) {
        if (g_console.active_tab == TAB_SCENES) ui_update_header();
        else ui_console_notify_remote_state();
    }
    fixture_state_drain();
}

static void remote_sync_timer_cb(lv_timer_t *t) {
    (void)t;
    static uint32_t last_online;
    uint32_t online = console_model_fixture_list().online_mask;
    if (online != last_online) {
        last_online = online;
        s_remote_dirty = true;
    }
    if (amaran_mesh_update_names()) {
        console_model_sync_amaran_cfg();
        s_remote_dirty = true;
    }
    if (!s_remote_dirty || ui_control_picker_open()) return;
    // Keep the active drag / long press / scroll momentum alive while other fixtures report status.
    lv_indev_t *touch = lv_indev_get_next(NULL);
    if (touch && lv_indev_get_state(touch) == LV_INDEV_STATE_PRESSED) return;
    if (ui_control_scrolling() || ui_mixer_scrolling() || ui_settings_scrolling()) return;
    if (atomic_exchange(&s_remote_dirty, false)) ui_render_screen();
}

void ui_console_notify_remote_state(void) {
    s_remote_dirty = true;
}

void ui_console_init(void) {
    static const lv_style_prop_t props[] = {LV_STYLE_BG_COLOR, LV_STYLE_BORDER_COLOR, 0};
    lv_style_transition_dsc_init(&s_feedback, props, lv_anim_path_ease_out, 115, 0, NULL);
    ui_init_gradient_textures();
    ui_scroll_init();
    s_root = lv_screen_active();
    ui_style_clean_box(s_root);
    lv_obj_set_size(s_root, LCD_H_RES, LCD_V_RES);
    lv_obj_set_style_bg_color(s_root, COL_BG_SCREEN, 0);
    lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, 0);

    // --- Top Status Bar (800 x 44) ---
    s_top_bar = lv_obj_create(s_root);
    ui_style_clean_box(s_top_bar);
    lv_obj_set_pos(s_top_bar, 0, 0);
    lv_obj_set_size(s_top_bar, 800, 44);
    lv_obj_set_style_bg_color(s_top_bar, COL_BG_BAR, 0);
    lv_obj_set_style_bg_opa(s_top_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_top_bar, 1, 0);
    lv_obj_set_style_border_side(s_top_bar, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_color(s_top_bar, COL_BORDER, 0);
    lv_obj_set_style_pad_hor(s_top_bar, 12, 0);
    lv_obj_set_flex_flow(s_top_bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_top_bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    // Left Nav Tabs
    lv_obj_t *nav = lv_obj_create(s_top_bar);
    ui_style_clean_box(nav);
    lv_obj_set_size(nav, LV_SIZE_CONTENT, 43);
    lv_obj_set_flex_flow(nav, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(nav, 6, 0);

    static const char *tnames[4] = {"控灯", "推子台", "场景", "设置"};
    int32_t x = 10;
    for (int i = 0; i < 4; i++) {
        lv_obj_t *tb = lv_obj_create(nav);
        ui_style_clean_box(tb);
        lv_obj_set_size(tb, TAB_WIDTHS[i], 43);
        lv_obj_set_clickable(tb, true);
        lv_obj_add_event_cb(tb, on_tab_click, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        s_tab_x[i] = x;
        x += TAB_WIDTHS[i] + 6;

        lv_obj_t *tl = lv_label_create(tb);
        lv_label_set_text(tl, tnames[i]);
        lv_obj_set_style_text_font(tl, &ui_font_14, 0);
        lv_obj_center(tl);
        s_tab_labels[i] = tl;
    }

    s_tab_indicator = lv_obj_create(nav);
    ui_style_clean_box(s_tab_indicator);
    lv_obj_set_floating(s_tab_indicator, true);
    lv_obj_set_clickable(s_tab_indicator, false);
    lv_obj_set_height(s_tab_indicator, 3);
    lv_obj_set_y(s_tab_indicator, 40);
    lv_obj_set_style_bg_color(s_tab_indicator, COL_AMBER, 0);
    lv_obj_set_style_bg_opa(s_tab_indicator, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_tab_indicator, 2, 0);

    // Right Status Group
    lv_obj_t *tr = lv_obj_create(s_top_bar);
    ui_style_clean_box(tr);
    lv_obj_set_size(tr, LV_SIZE_CONTENT, 40);
    lv_obj_set_flex_flow(tr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(tr, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(tr, 10, 0);

    // Master Dimmer Badge (M:XX%)
    s_master_badge = lv_obj_create(tr);
    ui_style_clean_box(s_master_badge);
    lv_obj_set_size(s_master_badge, LV_SIZE_CONTENT, 24);
    lv_obj_set_style_pad_hor(s_master_badge, 8, 0);
    lv_obj_set_style_bg_color(s_master_badge, COL_AMBER, 0);
    lv_obj_set_style_bg_opa(s_master_badge, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_master_badge, 6, 0);
    lv_obj_set_hidden(s_master_badge, true);

    s_master_badge_lbl = lv_label_create(s_master_badge);
    lv_label_set_text(s_master_badge_lbl, "M:100%");
    lv_obj_set_style_text_font(s_master_badge_lbl, &ui_font_12, 0);
    lv_obj_set_style_text_color(s_master_badge_lbl, COL_BG_SCREEN, 0);
    lv_obj_center(s_master_badge_lbl);

    // BLE 5/5 Pill
    lv_obj_t *pill = lv_obj_create(tr);
    ui_style_clean_box(pill);
    lv_obj_set_size(pill, LV_SIZE_CONTENT, 26);
    lv_obj_set_style_pad_hor(pill, 10, 0);
    lv_obj_set_style_bg_color(pill, COL_BG_CARD, 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(pill, 6, 0);
    lv_obj_set_style_border_width(pill, 1, 0);
    lv_obj_set_style_border_color(pill, COL_BORDER, 0);
    lv_obj_set_flex_flow(pill, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(pill, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(pill, 6, 0);

    s_ble_dot = lv_obj_create(pill);
    ui_style_clean_box(s_ble_dot);
    lv_obj_set_size(s_ble_dot, 8, 8);
    lv_obj_set_style_radius(s_ble_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_ble_dot, COL_AMBER, 0);
    lv_obj_set_style_bg_opa(s_ble_dot, LV_OPA_COVER, 0);

    s_ble_lbl = lv_label_create(pill);
    lv_label_set_text(s_ble_lbl, "BLE 未配网");
    lv_obj_set_style_text_font(s_ble_lbl, &ui_font_12, 0);
    lv_obj_set_style_text_color(s_ble_lbl, COL_TEXT_SUB, 0);

    // Battery Icon + 86%
    lv_obj_t *batt = lv_obj_create(tr);
    ui_style_clean_box(batt);
    lv_obj_set_size(batt, LV_SIZE_CONTENT, 24);
    lv_obj_set_flex_flow(batt, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(batt, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(batt, 5, 0);

    lv_obj_t *bico = lv_obj_create(batt);
    ui_style_clean_box(bico);
    lv_obj_set_size(bico, 22, 12);

    lv_obj_t *bbody = lv_obj_create(bico);
    ui_style_clean_box(bbody);
    lv_obj_set_pos(bbody, 0, 0);
    lv_obj_set_size(bbody, 19, 12);
    lv_obj_set_style_radius(bbody, 2, 0);
    lv_obj_set_style_border_width(bbody, 2, 0);
    lv_obj_set_style_border_color(bbody, COL_GREEN, 0);

    lv_obj_t *bfill = lv_obj_create(bbody);
    ui_style_clean_box(bfill);
    lv_obj_set_pos(bfill, 2, 2);
    lv_obj_set_size(bfill, 11, 4);
    lv_obj_set_style_bg_color(bfill, COL_GREEN, 0);
    lv_obj_set_style_bg_opa(bfill, LV_OPA_COVER, 0);

    lv_obj_t *bnub = lv_obj_create(bico);
    ui_style_clean_box(bnub);
    lv_obj_set_pos(bnub, 20, 3);
    lv_obj_set_size(bnub, 2, 6);
    lv_obj_set_style_bg_color(bnub, COL_GREEN, 0);
    lv_obj_set_style_bg_opa(bnub, LV_OPA_COVER, 0);

    lv_obj_t *blbl = lv_label_create(batt);
    lv_label_set_text(blbl, "86%");
    lv_obj_set_style_text_font(blbl, &ui_font_12, 0);
    lv_obj_set_style_text_color(blbl, COL_TEXT_SUB, 0);

    // BLACKOUT Button
    s_blackout_btn = lv_obj_create(tr);
    ui_style_clean_box(s_blackout_btn);
    lv_obj_set_size(s_blackout_btn, 92, 30);
    lv_obj_set_style_radius(s_blackout_btn, 7, 0);
    lv_obj_set_style_bg_color(s_blackout_btn, COL_RED_DARK, 0);
    lv_obj_set_style_bg_opa(s_blackout_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_blackout_btn, 1, 0);
    lv_obj_set_style_border_color(s_blackout_btn, COL_RED, 0);
    lv_obj_set_clickable(s_blackout_btn, true);
    lv_obj_add_event_cb(s_blackout_btn, on_blackout_click, LV_EVENT_CLICKED, NULL);

    s_blackout_lbl = lv_label_create(s_blackout_btn);
    lv_label_set_text(s_blackout_lbl, "BLACKOUT");
    lv_obj_set_style_text_font(s_blackout_lbl, &ui_font_12, 0);
    lv_obj_set_style_text_color(s_blackout_lbl, COL_RED_TEXT, 0);
    lv_obj_center(s_blackout_lbl);

    // --- Main Content Container (800 x 436) ---
    s_content = lv_obj_create(s_root);
    ui_style_clean_box(s_content);
    lv_obj_set_pos(s_content, 0, 44);
    lv_obj_set_size(s_content, 800, 436);
    lv_obj_set_style_bg_color(s_content, COL_BG_SCREEN, 0);
    lv_obj_set_style_bg_opa(s_content, LV_OPA_COVER, 0);

    // --- Blackout Red Inset Frame (3px) ---
    s_blackout_frame = lv_obj_create(s_root);
    ui_style_clean_box(s_blackout_frame);
    lv_obj_set_pos(s_blackout_frame, 0, 0);
    lv_obj_set_size(s_blackout_frame, 800, 480);
    lv_obj_set_style_border_width(s_blackout_frame, 3, 0);
    lv_obj_set_style_border_color(s_blackout_frame, COL_RED, 0);
    lv_obj_set_clickable(s_blackout_frame, false);
    lv_obj_set_hidden(s_blackout_frame, true);

    // --- Flash Test White Burst Overlay ---
    s_flash_overlay = lv_obj_create(s_root);
    ui_style_clean_box(s_flash_overlay);
    lv_obj_set_pos(s_flash_overlay, 0, 0);
    lv_obj_set_size(s_flash_overlay, 800, 480);
    lv_obj_set_style_bg_color(s_flash_overlay, COL_TEXT_MAIN, 0);
    lv_obj_set_style_bg_opa(s_flash_overlay, 0, 0);
    lv_obj_set_clickable(s_flash_overlay, false);
    lv_obj_set_hidden(s_flash_overlay, true);

    // --- Software Dimming Overlay ---
    s_dim_overlay = lv_obj_create(s_root);
    ui_style_clean_box(s_dim_overlay);
    lv_obj_set_pos(s_dim_overlay, 0, 0);
    lv_obj_set_size(s_dim_overlay, 800, 480);
    lv_obj_set_style_bg_color(s_dim_overlay, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_dim_overlay, 0, 0);
    lv_obj_set_clickable(s_dim_overlay, false);
    lv_obj_set_hidden(s_dim_overlay, true);

    // --- Bottom Center Toast ---
    s_toast_box = lv_obj_create(s_root);
    ui_style_clean_box(s_toast_box);
    lv_obj_set_size(s_toast_box, LV_SIZE_CONTENT, 36);
    lv_obj_align(s_toast_box, LV_ALIGN_BOTTOM_MID, 0, -14);
    lv_obj_set_style_pad_hor(s_toast_box, 16, 0);
    lv_obj_set_style_bg_color(s_toast_box, COL_BG_ELEVATED, 0);
    lv_obj_set_style_bg_opa(s_toast_box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_toast_box, 8, 0);
    lv_obj_set_style_border_width(s_toast_box, 1, 0);
    lv_obj_set_style_border_color(s_toast_box, COL_AMBER, 0);
    lv_obj_set_clickable(s_toast_box, false);
    lv_obj_set_hidden(s_toast_box, true);

    s_toast_lbl = lv_label_create(s_toast_box);
    lv_label_set_text(s_toast_lbl, "");
    lv_obj_set_style_text_font(s_toast_lbl, &ui_font_14, 0);
    lv_obj_set_style_text_color(s_toast_lbl, COL_TEXT_MAIN, 0);
    lv_obj_center(s_toast_lbl);

    lv_display_add_event_cb(lv_obj_get_display(s_root), after_page_draw, LV_EVENT_REFR_READY, NULL);
    ui_render_screen();
    lv_timer_create(feedback_timer_cb, 20, NULL);
    lv_timer_create(remote_sync_timer_cb, 250, NULL);
}

void ui_console_switch_tab(ui_tab_t tab) {
    ui_scan_close_if_open();
    g_console.active_tab = tab;
    ui_render_screen();
}

void ui_console_refresh_all(void) {
    ui_render_screen();
}

lv_obj_t *ui_content(void) { return s_content; }
lv_obj_t *ui_root(void) { return s_root; }
void ui_enable_feedback(lv_obj_t *obj) { lv_obj_set_style_transition(obj, &s_feedback, 0); }
void ui_raise_toast(void) { if (s_toast_box) lv_obj_move_foreground(s_toast_box); }
