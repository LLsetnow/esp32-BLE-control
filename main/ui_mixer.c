#include "ui_internal.h"

// Mixer live references
static lv_obj_t *s_mix_val[FIXTURE_COUNT] = {0};
static lv_obj_t *s_mix_sub[FIXTURE_COUNT] = {0};
static lv_obj_t *s_mix_fill[FIXTURE_COUNT] = {0};
static lv_obj_t *s_mix_eff[FIXTURE_COUNT] = {0};
static lv_obj_t *s_mix_cap[FIXTURE_COUNT] = {0};
static lv_obj_t *s_mix_master_val = NULL;
static lv_obj_t *s_mix_master_fill = NULL;
static lv_obj_t *s_mix_master_cap = NULL;
static lv_obj_t *s_mix_reset_btn = NULL;
static lv_obj_t *s_mix_reset_lbl = NULL;

static lv_obj_t *s_mixer_strips = NULL;
static int32_t s_mixer_scroll_x = 0;
// Mixer fader gesture disambiguation: horizontal swipe scrolls channels; vertical drag adjusts fader
static struct {
    lv_obj_t *track;
    lv_point_t start_pt;
    bool locked_vert;
    bool aborted;
} s_fader_drag;

static void on_mixer_strips_scroll(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    if (obj == s_mixer_strips) s_mixer_scroll_x = lv_obj_get_scroll_x(obj);
}

bool ui_mixer_scrolling(void) { return s_mixer_strips && lv_obj_is_scrolling(s_mixer_strips); }

void ui_mixer_reset(void) {
    s_mixer_strips = NULL;
    s_fader_drag.track = NULL;
    s_fader_drag.locked_vert = false;
    s_fader_drag.aborted = false;
    memset(s_mix_val, 0, sizeof(s_mix_val));
    memset(s_mix_sub, 0, sizeof(s_mix_sub));
    memset(s_mix_fill, 0, sizeof(s_mix_fill));
    memset(s_mix_eff, 0, sizeof(s_mix_eff));
    memset(s_mix_cap, 0, sizeof(s_mix_cap));
    s_mix_master_val = s_mix_master_fill = s_mix_master_cap = NULL;
    s_mix_reset_btn = s_mix_reset_lbl = NULL;
}
// ============================================================================
// Page 2: Mixer View (Scrollable Channel Faders + Amber Divider + MASTER Fader)
// ============================================================================
static void sync_all_mixer_eff_ui(lv_event_t *e) {
    bool scaled = (g_console.master_dimmer < 100);
    uint32_t online = console_model_fixture_list().online_mask;
    for (int i = 0; i < FIXTURE_COUNT; i++) {
        fixture_t *f = &g_console.fixtures[i];
        if (!(online & (1u << i)) || f->type == FIXTURE_TYPE_FLASH) continue;
        uint8_t eff = fixture_get_effective_intensity(f);
        if (s_mix_sub[i]) {
            char sb[24];
            if (scaled) {
                snprintf(sb, sizeof(sb), "实出 %u%%", eff);
                lv_obj_set_style_text_color(s_mix_sub[i], COL_AMBER, 0);
            } else {
                if (f->mode == LIGHT_MODE_CCT) snprintf(sb, sizeof(sb), "%uK", f->cct);
                else if (f->mode == LIGHT_MODE_HSI || f->mode == LIGHT_MODE_WHEEL) snprintf(sb, sizeof(sb), "HSI");
                else snprintf(sb, sizeof(sb), "FX");
                lv_obj_set_style_text_color(s_mix_sub[i], COL_TEXT_MUTED, 0);
            }
            lv_label_set_text(s_mix_sub[i], sb);
        }
        if (s_mix_eff[i]) {
            ui_fill_height(e, s_mix_eff[i], (eff * FADER_H) / 100);
        }
    }
}

// The page rebuild waits for release. Reject events immediately if a light
// times out while its fader is being dragged or a step button is held.
static fixture_t *mixer_event_fixture(lv_event_t *e) {
    uint8_t fid = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    if (fid >= FIXTURE_COUNT || !(console_model_fixture_list().online_mask & (1u << fid))) return NULL;
    return &g_console.fixtures[fid];
}

static void bind_mixer_fader(lv_obj_t *track, lv_event_cb_t cb, void *data) {
    lv_obj_add_event_cb(track, cb, LV_EVENT_PRESSED, data);
    lv_obj_add_event_cb(track, cb, LV_EVENT_PRESSING, data);
    lv_obj_add_event_cb(track, cb, LV_EVENT_RELEASED, data);
    lv_obj_add_event_cb(track, cb, LV_EVENT_PRESS_LOST, data);
    lv_obj_add_event_cb(track, cb, LV_EVENT_VALUE_CHANGED, data);
}

static void on_mixer_fader_touch(lv_event_t *e) {
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t *track = lv_event_get_target(e);

    if (code != LV_EVENT_VALUE_CHANGED) {
        lv_indev_t *indev = lv_indev_active();
        lv_point_t pt = {0, 0};
        if (indev) lv_indev_get_point(indev, &pt);

        if (code == LV_EVENT_PRESSED) {
            s_fader_drag.track = track;
            s_fader_drag.start_pt = pt;
            s_fader_drag.locked_vert = false;
            s_fader_drag.aborted = false;
            return;
        }
        if (code == LV_EVENT_PRESS_LOST) {
            lv_obj_set_scroll_chain_hor(track, true);
            if (s_fader_drag.track == track) {
                s_fader_drag.aborted = true;
                s_fader_drag.track = NULL;
            }
            return;
        }
        if (code == LV_EVENT_PRESSING) {
            if (s_fader_drag.track != track || s_fader_drag.aborted) return;
            if (indev && lv_indev_get_scroll_obj(indev) != NULL) {
                s_fader_drag.aborted = true;
                return;
            }
            if (!s_fader_drag.locked_vert) {
                int32_t dx = abs(pt.x - s_fader_drag.start_pt.x);
                int32_t dy = abs(pt.y - s_fader_drag.start_pt.y);
                if (dy >= 6 && dy >= dx) {
                    s_fader_drag.locked_vert = true;
                    lv_obj_set_scroll_chain_hor(track, false);
                } else {
                    return;
                }
            }
        } else if (code == LV_EVENT_RELEASED) {
            lv_obj_set_scroll_chain_hor(track, true);
            bool is_tap = (s_fader_drag.track == track && !s_fader_drag.aborted &&
                           !s_fader_drag.locked_vert &&
                           (!indev || lv_indev_get_scroll_obj(indev) == NULL) &&
                           abs(pt.x - s_fader_drag.start_pt.x) < 10 &&
                           abs(pt.y - s_fader_drag.start_pt.y) < 10);
            s_fader_drag.track = NULL;
            s_fader_drag.locked_vert = false;
            s_fader_drag.aborted = false;
            if (!is_tap) return;
        }
    }

    fixture_t *f = mixer_event_fixture(e);
    if (!f) return;
    uint8_t fid = f->id;

    if (f->type == FIXTURE_TYPE_FLASH) {
        uint8_t val = ui_slider_value(e, f->power_idx, 0, AD200_STEP_COUNT - 1, 1, 1, true);
        if (val == f->power_idx) return;
        f->power_idx = val;
        float snapped = (float)val / (float)(AD200_STEP_COUNT - 1);
        if (s_mix_val[fid]) lv_label_set_text(s_mix_val[fid], k_ad200_steps[val].main_str);
        ui_fill_height(e, s_mix_fill[fid], (int32_t)lroundf(snapped * FADER_H));
        if (s_mix_cap[fid]) ui_position_cap_y(e, s_mix_cap[fid], FADER_H, snapped);
        char act[32];
        snprintf(act, sizeof(act), "推子台功率 %s%s", k_ad200_steps[val].main_str, k_ad200_steps[val].sub_str);
        ble_mock_emit_fixture(f, act, BLE_UPDATE_COALESCED);
    } else {
        uint8_t val = ui_slider_value(e, f->intensity, 0, 100, 1, 1, true);
        if (val == f->intensity) return;
        f->intensity = val;
        uint8_t eff = fixture_get_effective_intensity(f);
        float snapped = (float)val / 100.0f;
        if (s_mix_val[fid]) {
            char vb[12];
            snprintf(vb, sizeof(vb), "%u%%", val);
            lv_label_set_text(s_mix_val[fid], vb);
        }
        if (s_mix_sub[fid] && g_console.master_dimmer < 100) {
            char sb[24];
            snprintf(sb, sizeof(sb), "实出 %u%%", eff);
            lv_label_set_text(s_mix_sub[fid], sb);
        }
        ui_fill_height(e, s_mix_fill[fid], (int32_t)((val * FADER_H) / 100));
        ui_fill_height(e, s_mix_eff[fid], (int32_t)((eff * FADER_H) / 100));
        if (s_mix_cap[fid]) ui_position_cap_y(e, s_mix_cap[fid], FADER_H, snapped);
        char act[36];
        snprintf(act, sizeof(act), "推子台亮度 %u%% (实出 %u%%)", val, eff);
        ble_mock_emit_fixture(f, act, BLE_UPDATE_COALESCED);
    }
    if (ui_scroll_cached(s_mixer_strips)) {
        ui_scroll_cache_invalidate();
    }
}

static void on_mixer_pwr_click(lv_event_t *e) {
    fixture_t *f = mixer_event_fixture(e);
    if (!f) return;
    if (f->proto == PROTO_GODOX_MESH) {
        if (!(console_model_fixture_list().online_mask & (1u << f->id))) return;
        f->power_source = GD_POWER_LOCAL;
    }
    f->on = !f->on;
    ble_emit_power(f);
    ui_render_mixer_page();
}

static void on_master_fader_touch(lv_event_t *e) {
    uint8_t val = ui_slider_value(e, g_console.master_dimmer, 0, 100, 1, 1, true);
    if (val == g_console.master_dimmer) return;
    g_console.master_dimmer = val;

    if (s_mix_master_val) {
        char mb[12];
        snprintf(mb, sizeof(mb), "%u%%", val);
        lv_label_set_text(s_mix_master_val, mb);
    }
    ui_fill_height(e, s_mix_master_fill, (val * FADER_H) / 100);
    if (s_mix_master_cap) ui_position_cap_y(e, s_mix_master_cap, FADER_H, (float)val / 100.0f);

    bool act = (val < 100);
    if (s_mix_reset_btn) {
        lv_obj_set_style_bg_color(s_mix_reset_btn, act ? COL_AMBER : COL_BG_BAR, 0);
        lv_obj_set_style_border_color(s_mix_reset_btn, act ? lv_color_hex(0xFFB74D) : COL_BORDER, 0);
    }
    if (s_mix_reset_lbl) {
        lv_obj_set_style_text_color(s_mix_reset_lbl, act ? COL_BG_SCREEN : COL_TEXT_DIM, 0);
    }

    ui_update_header();
    sync_all_mixer_eff_ui(e);
    if (ui_scroll_cached(s_mixer_strips)) {
        ui_scroll_cache_invalidate();
    }
    ble_mock_emit_master(val, false);
}

static void on_master_reset_click(lv_event_t *e) {
    (void)e;
    if (g_console.master_dimmer == 100) return;
    g_console.master_dimmer = 100;
    ble_mock_emit_master(100, true);
    ui_console_show_toast("总推子已复位至 100%");
    ui_update_header();
    ui_render_mixer_page();
}

static lv_obj_t *create_fader_cap(lv_obj_t *track, lv_color_t bg, lv_color_t border, float ratio) {
    lv_obj_t *cap = lv_obj_create(track);
    ui_style_clean_box(cap);
    lv_obj_set_size(cap, 44, 16);
    lv_obj_set_x(cap, 4);
    lv_obj_set_style_bg_color(cap, bg, 0);
    lv_obj_set_style_bg_opa(cap, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(cap, 4, 0);
    lv_obj_set_style_border_width(cap, 1, 0);
    lv_obj_set_style_border_color(cap, border, 0);
    lv_obj_set_clickable(cap, false);

    lv_obj_t *line = lv_obj_create(cap);
    ui_style_clean_box(line);
    lv_obj_set_size(line, 24, 2);
    lv_obj_set_style_bg_color(line, lv_color_hex(0x1F2937), 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    lv_obj_center(line);
    lv_obj_set_clickable(line, false);

    ui_position_cap_y(NULL, cap, FADER_H, ratio);
    return cap;
}

static void create_fader_steps(lv_obj_t *strip, lv_obj_t *track) {
    lv_obj_t *row = ui_create_step_row(strip, 106, 44);
    ui_create_step_button(row, track, -1, 44);
    ui_create_step_button(row, track, 1, 44);
}

void ui_render_mixer_page(void) {
    ui_clear_page_refs();
    lv_obj_clean(ui_content());

    fixture_list_t fixtures = console_model_fixture_list();
    if (fixtures.count == 0) {
        ui_render_empty_no_lights_page();
        return;
    }

    bool scaled = (g_console.master_dimmer < 100);
    int32_t content_w = 16 + fixtures.count * 118 +
                        (fixtures.count > 1 ? (fixtures.count - 1) * 6 : 0);
    if (content_w < 644) content_w = 644;

    // Horizontally scrollable channel strip container (left of amber divider at x=648)
    lv_obj_t *strips = lv_obj_create(ui_content());
    ui_style_clean_box(strips);
    s_mixer_strips = strips;
    lv_obj_set_pos(strips, 0, 0);
    lv_obj_set_size(strips, 644, 436);
    lv_obj_set_style_bg_color(strips, COL_BG_SCREEN, 0);
    lv_obj_set_style_bg_opa(strips, LV_OPA_COVER, 0);
    ui_configure_scroll_container(strips, LV_DIR_HOR, on_mixer_strips_scroll);

    lv_obj_t *live_row = lv_obj_create(strips);
    ui_style_clean_box(live_row);
    lv_obj_set_pos(live_row, 0, 0);
    lv_obj_set_size(live_row, content_w, 436);
    lv_obj_set_style_bg_color(live_row, COL_BG_SCREEN, 0);
    lv_obj_set_style_bg_opa(live_row, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_left(live_row, 8, 0);
    lv_obj_set_style_pad_right(live_row, 8, 0);
    lv_obj_set_style_pad_top(live_row, 10, 0);
    lv_obj_set_style_pad_bottom(live_row, 10, 0);
    lv_obj_set_style_pad_column(live_row, 6, 0);
    lv_obj_set_flex_flow(live_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(live_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    // Sort columns only. Fader references and input events use the original slot.
    for (int col = 0; col < fixtures.count; ++col) {
        int i = fixtures.slots[col];
        fixture_t *f = &g_console.fixtures[i];
        bool online = col < fixtures.online_count;
        bool is_flash = (f->type == FIXTURE_TYPE_FLASH);
        float ratio = is_flash ? ((float)f->power_idx / (float)(AD200_STEP_COUNT - 1)) : ((float)f->intensity / 100.0f);
        uint8_t eff = is_flash ? 0 : fixture_get_effective_intensity(f);
        lv_color_t dot_col = online ? lv_color_hex(fixture_get_color24(f, false)) : COL_BORDER;
        bool pwr_on = online && f->on && !g_console.blackout;

        lv_obj_t *strip = lv_obj_create(live_row);
        ui_style_clean_box(strip);
        lv_obj_set_size(strip, 118, 416);
        lv_obj_set_style_bg_color(strip, COL_BG_CARD, 0);
        lv_obj_set_style_bg_opa(strip, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(strip, 12, 0);
        lv_obj_set_style_border_width(strip, 1, 0);
        lv_obj_set_style_border_color(strip, COL_BORDER, 0);
        lv_obj_set_style_pad_ver(strip, 10, 0);
        lv_obj_set_style_pad_hor(strip, 5, 0);
        lv_obj_set_flex_flow(strip, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(strip, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

        // Top info box
        lv_obj_t *top = lv_obj_create(strip);
        ui_style_clean_box(top);
        lv_obj_set_size(top, 106, 66);
        lv_obj_set_flex_flow(top, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(top, 3, 0);

        lv_obj_t *nl = ui_create_fixture_name_label(top, f, 106, &ui_font_12);
        lv_label_set_long_mode(nl, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(nl, LV_TEXT_ALIGN_CENTER, 0);
        if (!online) lv_obj_set_style_text_color(nl, COL_TEXT_DIM, 0);

        lv_obj_t *nrow = lv_obj_create(top);
        ui_style_clean_box(nrow);
        lv_obj_set_size(nrow, 106, ui_font_16.line_height);
        lv_obj_set_flex_flow(nrow, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(nrow, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(nrow, 4, 0);

        lv_obj_t *dot = lv_obj_create(nrow);
        ui_style_clean_box(dot);
        lv_obj_set_size(dot, 8, 8);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(dot, dot_col, 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);

        char vbuf[16];
        if (is_flash) snprintf(vbuf, sizeof(vbuf), "%s", k_ad200_steps[f->power_idx].main_str);
        else snprintf(vbuf, sizeof(vbuf), "%u%%", f->intensity);
        s_mix_val[i] = lv_label_create(nrow);
        lv_label_set_text(s_mix_val[i], vbuf);
        lv_obj_set_style_text_font(s_mix_val[i], &ui_font_16, 0);
        lv_obj_set_style_text_color(s_mix_val[i], online ? COL_TEXT_MAIN : COL_TEXT_DIM, 0);

        char sbuf[24];
        if (is_flash) {
            snprintf(sbuf, sizeof(sbuf), "闪光独立");
        } else if (online && scaled) {
            snprintf(sbuf, sizeof(sbuf), "实出 %u%%", eff);
        } else if (f->mode == LIGHT_MODE_CCT) {
            snprintf(sbuf, sizeof(sbuf), "%uK", f->cct);
        } else {
            snprintf(sbuf, sizeof(sbuf), "%s", (f->mode == LIGHT_MODE_HSI || f->mode == LIGHT_MODE_WHEEL) ? "HSI" : "FX");
        }
        s_mix_sub[i] = lv_label_create(top);
        lv_label_set_text(s_mix_sub[i], sbuf);
        lv_obj_set_style_text_font(s_mix_sub[i], &ui_font_12, 0);
        lv_obj_set_style_text_color(s_mix_sub[i], !online ? COL_TEXT_DIM :
                                    (!is_flash && scaled) ? COL_AMBER : COL_TEXT_MUTED, 0);

        // Vertical fader track
        lv_obj_t *tr = lv_obj_create(strip);
        ui_style_clean_box(tr);
        lv_obj_set_size(tr, 54, FADER_H + 2);
        lv_obj_set_style_bg_color(tr, COL_BG_TRACK, 0);
        lv_obj_set_style_bg_opa(tr, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(tr, 10, 0);
        lv_obj_set_style_border_width(tr, 1, 0);
        lv_obj_set_style_border_color(tr, COL_BORDER, 0);
        lv_obj_set_disabled(tr, !online);
        lv_obj_set_clickable(tr, online);
        if (online) bind_mixer_fader(tr, on_mixer_fader_touch, (void *)(uintptr_t)f->id);

        // Base fill
        lv_obj_t *bf = lv_obj_create(tr);
        ui_style_clean_box(bf);
        lv_obj_set_size(bf, 52, (int32_t)lroundf(ratio * FADER_H));
        lv_obj_align(bf, LV_ALIGN_BOTTOM_LEFT, 0, 0);
        lv_obj_set_style_radius(bf, 8, 0);
        lv_obj_set_style_bg_color(bf, !online ? COL_BG_ELEVATED :
                                  is_flash ? COL_AMBER_DIM : lv_color_hex(0x282C36), 0);
        lv_obj_set_style_bg_opa(bf, LV_OPA_COVER, 0);
        lv_obj_set_clickable(bf, false);
        s_mix_fill[i] = bf;

        if (online && !is_flash) {
            // Pre-blend 150/255 over #282C36 so the effective fill draws opaque without alpha blending.
            uint32_t c24 = fixture_get_color24(f, false);
            uint32_t er = (((c24 >> 16) & 0xFF) * 150u + 0x28u * 105u) / 255u;
            uint32_t eg = (((c24 >> 8)  & 0xFF) * 150u + 0x2Cu * 105u) / 255u;
            uint32_t eb = ((c24         & 0xFF) * 150u + 0x36u * 105u) / 255u;
            lv_obj_t *ef = lv_obj_create(tr);
            ui_style_clean_box(ef);
            lv_obj_set_size(ef, 52, (eff * FADER_H) / 100);
            lv_obj_align(ef, LV_ALIGN_BOTTOM_LEFT, 0, 0);
            lv_obj_set_style_radius(ef, 8, 0);
            lv_obj_set_style_bg_color(ef, lv_color_hex((er << 16) | (eg << 8) | eb), 0);
            lv_obj_set_style_bg_opa(ef, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(ef, 2, 0);
            lv_obj_set_style_border_side(ef, LV_BORDER_SIDE_TOP, 0);
            lv_obj_set_style_border_color(ef, dot_col, 0);
            lv_obj_set_clickable(ef, false);
            s_mix_eff[i] = ef;
        } else if (online) {
            lv_obj_set_style_border_width(bf, 2, 0);
            lv_obj_set_style_border_side(bf, LV_BORDER_SIDE_TOP, 0);
            lv_obj_set_style_border_color(bf, COL_AMBER, 0);
        }

        s_mix_cap[i] = create_fader_cap(tr, online ? lv_color_hex(0xE5E7EB) : COL_TEXT_DIM, lv_color_hex(0x111827), ratio);

        create_fader_steps(strip, tr);

        // ON / MUTE button
        lv_obj_t *btn = lv_obj_create(strip);
        ui_style_clean_box(btn);
        lv_obj_set_size(btn, 106, 36);
        lv_obj_set_style_radius(btn, 8, 0);
        lv_obj_set_style_bg_color(btn, pwr_on ? COL_GREEN_DARK : COL_BG_BAR, 0);
        lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(btn, 1, 0);
        lv_obj_set_style_border_color(btn, pwr_on ? COL_GREEN : COL_BORDER, 0);
        lv_obj_set_disabled(btn, !online);
        lv_obj_set_clickable(btn, online);
        if (online) lv_obj_add_event_cb(btn, on_mixer_pwr_click, LV_EVENT_CLICKED, (void *)(uintptr_t)f->id);

        lv_obj_t *bl = lv_label_create(btn);
        const char *hint = ui_power_hint(f);
        lv_label_set_text(bl, !online ? UI_OFFLINE :
                          hint && f->power_source == GD_POWER_UNKNOWN ? UI_MIX_UNKNOWN :
                          hint ? hint : pwr_on ? UI_MIX_ON : UI_MIX_MUTE);
        lv_obj_set_style_text_font(bl, &ui_font_14, 0);
        lv_obj_set_style_text_color(bl, pwr_on ? COL_GREEN : COL_TEXT_DIM, 0);
        lv_obj_center(bl);
    }

    if (content_w > 644) {
        lv_obj_t *snap = lv_obj_create(strips);
        ui_style_clean_box(snap);
        lv_obj_set_pos(snap, 0, 0);
        lv_obj_set_size(snap, content_w, 436);
        lv_obj_set_style_bg_opa(snap, LV_OPA_COVER, 0);
        lv_obj_set_clickable(snap, false);
        lv_obj_set_hidden(snap, true);
        ui_scroll_cache_attach(strips, live_row, snap);
    }

    if (s_mixer_scroll_x > 0) {
        lv_obj_update_layout(strips);
        lv_obj_scroll_to_x(strips, s_mixer_scroll_x, LV_ANIM_OFF);
        s_mixer_scroll_x = lv_obj_get_scroll_x(strips);
    }

    // Vertical Amber Divider
    lv_obj_t *div = lv_obj_create(ui_content());
    ui_style_clean_box(div);
    lv_obj_set_pos(div, 648, 18);
    lv_obj_set_size(div, 2, 400);
    lv_obj_set_style_bg_color(div, lv_color_hex(0x784A10), 0);
    lv_obj_set_style_bg_opa(div, LV_OPA_COVER, 0);

    // Master Fader Strip (x=660, w=130, h=416)
    lv_obj_t *mstrip = lv_obj_create(ui_content());
    ui_style_clean_box(mstrip);
    lv_obj_set_pos(mstrip, 660, 10);
    lv_obj_set_size(mstrip, 130, 416);
    lv_obj_set_style_bg_color(mstrip, lv_color_hex(0x1F1A14), 0);
    lv_obj_set_style_bg_opa(mstrip, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(mstrip, 12, 0);
    lv_obj_set_style_border_width(mstrip, 2, 0);
    lv_obj_set_style_border_color(mstrip, COL_AMBER, 0);
    lv_obj_set_style_pad_ver(mstrip, 10, 0);
    lv_obj_set_style_pad_hor(mstrip, 8, 0);
    lv_obj_set_flex_flow(mstrip, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(mstrip, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *mtop = lv_obj_create(mstrip);
    ui_style_clean_box(mtop);
    lv_obj_set_size(mtop, 112, 66);
    lv_obj_set_flex_flow(mtop, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(mtop, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(mtop, 2, 0);

    lv_obj_t *mt1 = lv_label_create(mtop);
    lv_label_set_text(mt1, "MASTER 总控");
    lv_obj_set_style_text_font(mt1, &ui_font_12, 0);
    lv_obj_set_style_text_color(mt1, COL_AMBER, 0);

    char mvbuf[12];
    snprintf(mvbuf, sizeof(mvbuf), "%u%%", g_console.master_dimmer);
    s_mix_master_val = lv_label_create(mtop);
    lv_label_set_text(s_mix_master_val, mvbuf);
    lv_obj_set_style_text_font(s_mix_master_val, &ui_font_20, 0);
    lv_obj_set_style_text_color(s_mix_master_val, COL_TEXT_MAIN, 0);

    lv_obj_t *mt3 = lv_label_create(mtop);
    lv_label_set_text(mt3, "常亮灯等比缩放");
    lv_obj_set_style_text_font(mt3, &ui_font_12, 0);
    lv_obj_set_style_text_color(mt3, COL_TEXT_SUB, 0);

    lv_obj_t *mtr = lv_obj_create(mstrip);
    ui_style_clean_box(mtr);
    lv_obj_set_size(mtr, 54, FADER_H + 2);
    lv_obj_set_style_bg_color(mtr, COL_BG_TRACK, 0);
    lv_obj_set_style_bg_opa(mtr, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(mtr, 10, 0);
    lv_obj_set_style_border_width(mtr, 1, 0);
    lv_obj_set_style_border_color(mtr, lv_color_hex(0x9A5B0C), 0);
    lv_obj_set_clickable(mtr, true);
    ui_bind_slider(mtr, on_master_fader_touch, NULL);

    s_mix_master_fill = lv_obj_create(mtr);
    ui_style_clean_box(s_mix_master_fill);
    lv_obj_set_size(s_mix_master_fill, 52, (g_console.master_dimmer * FADER_H) / 100);
    lv_obj_align(s_mix_master_fill, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_radius(s_mix_master_fill, 8, 0);
    lv_obj_set_style_bg_color(s_mix_master_fill, COL_AMBER_DIM, 0);
    lv_obj_set_style_bg_opa(s_mix_master_fill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_mix_master_fill, 2, 0);
    lv_obj_set_style_border_side(s_mix_master_fill, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_color(s_mix_master_fill, COL_AMBER, 0);
    lv_obj_set_clickable(s_mix_master_fill, false);

    s_mix_master_cap = create_fader_cap(mtr, COL_AMBER, lv_color_hex(0xFFF7ED), (float)g_console.master_dimmer / 100.0f);

    create_fader_steps(mstrip, mtr);

    s_mix_reset_btn = lv_obj_create(mstrip);
    ui_style_clean_box(s_mix_reset_btn);
    lv_obj_set_size(s_mix_reset_btn, 110, 36);
    lv_obj_set_style_radius(s_mix_reset_btn, 8, 0);
    lv_obj_set_style_bg_color(s_mix_reset_btn, scaled ? COL_AMBER : COL_BG_BAR, 0);
    lv_obj_set_style_bg_opa(s_mix_reset_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_mix_reset_btn, 1, 0);
    lv_obj_set_style_border_color(s_mix_reset_btn, scaled ? lv_color_hex(0xFFB74D) : COL_BORDER, 0);
    lv_obj_set_clickable(s_mix_reset_btn, true);
    lv_obj_add_event_cb(s_mix_reset_btn, on_master_reset_click, LV_EVENT_CLICKED, NULL);

    s_mix_reset_lbl = lv_label_create(s_mix_reset_btn);
    lv_label_set_text(s_mix_reset_lbl, "100% 复位");
    lv_obj_set_style_text_font(s_mix_reset_lbl, &ui_font_12, 0);
    lv_obj_set_style_text_color(s_mix_reset_lbl, scaled ? COL_BG_SCREEN : COL_TEXT_DIM, 0);
    lv_obj_center(s_mix_reset_lbl);
}
