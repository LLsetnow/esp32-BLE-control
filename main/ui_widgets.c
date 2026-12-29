#include "ui_internal.h"

// ============================================================================
// Helper: Clean Box Style Reset
// ============================================================================
void ui_style_clean_box(lv_obj_t *obj) {
    lv_obj_remove_style_all(obj);
    lv_obj_set_scrollable(obj, false);
}

lv_obj_t *ui_create_fixture_name_label(lv_obj_t *parent, const fixture_t *f,
                                          int32_t width, const lv_font_t *font) {
    char name[sizeof(f->name)];
    snprintf(name, sizeof(name), "%s", f->name);
    for (char *p = name; *p; p++) {
        if (*p == '\n' || *p == '\r' || *p == '\t') *p = ' ';
    }
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, COL_TEXT_MAIN, 0);
    lv_obj_set_size(label, width, font->line_height);
    lv_label_set_long_mode(label, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_label_set_text(label, name);
    return label;
}

const char *ui_fixture_kind_label(const fixture_t *f) {
    switch (f->type) {
    case FIXTURE_TYPE_RGB_CCT:  return "全彩 RGB";
    case FIXTURE_TYPE_BI_COLOR: return "双色温";
    case FIXTURE_TYPE_FLASH:    return "闪光灯";
    default:                    return "类型待确认";
    }
}

// Only interpolate visual properties. LVGL cancels animations on object deletion.
// A new gesture always takes over from the current on-screen position.
void ui_move_x(void *obj, int32_t x) { lv_obj_set_x(obj, x); }
void ui_move_y(void *obj, int32_t y) { lv_obj_set_y(obj, y); }
void ui_size_x(void *obj, int32_t width) { lv_obj_set_width(obj, width); }
static void size_y(void *obj, int32_t height) { lv_obj_set_height(obj, height); }

void ui_tween(lv_obj_t *obj, lv_anim_exec_xcb_t apply, int32_t from, int32_t to, uint32_t ms) {
    lv_anim_delete(obj, apply);
    if (!ms || from == to) {
        apply(obj, to);
        return;
    }
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, obj);
    lv_anim_set_exec_cb(&a, apply);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_duration(&a, ms);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

// ============================================================================
// Generic Touch Slider & Vertical Fader Coordinate Helpers
// ============================================================================
static float calc_horiz_ratio(lv_obj_t *track) {
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return 0.0f;
    lv_point_t pt;
    lv_indev_get_point(indev, &pt);
    lv_area_t area;
    lv_obj_get_coords(track, &area);
    int32_t w = lv_area_get_width(&area);
    if (w <= 1) return 0.0f;
    float r = (float)(pt.x - area.x1) / (float)(w - 1);
    if (r < 0.0f) r = 0.0f;
    if (r > 1.0f) r = 1.0f;
    return r;
}

static float calc_vert_ratio(lv_obj_t *track) {
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return 0.0f;
    lv_point_t pt;
    lv_indev_get_point(indev, &pt);
    lv_area_t area;
    lv_obj_get_coords(track, &area);
    int32_t h = lv_area_get_height(&area);
    if (h <= 1) return 0.0f;
    float r = 1.0f - (float)(pt.y - area.y1) / (float)(h - 1);
    if (r < 0.0f) r = 0.0f;
    if (r > 1.0f) r = 1.0f;
    return r;
}

// Both gestures use the track's existing callback, including its BLE throttle slot.
int ui_slider_value(lv_event_t *e, int current, int min, int max,
                        int drag_step, int fine_step, bool vertical) {
    if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED) {
        const int *direction = lv_event_get_param(e);
        return direction ? slider_step(current, *direction, fine_step, min, max) : current;
    }
    lv_obj_t *track = lv_event_get_target(e);
    float ratio = vertical ? calc_vert_ratio(track) : calc_horiz_ratio(track);
    return min + (int)lroundf(ratio * (max - min) / drag_step) * drag_step;
}

void ui_bind_step_button(lv_obj_t *btn, lv_event_cb_t cb, int direction) {
    ui_enable_feedback(btn);
    void *data = (void *)(intptr_t)direction;
    lv_obj_add_event_cb(btn, cb, LV_EVENT_PRESSED, data);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_LONG_PRESSED, data);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_LONG_PRESSED_REPEAT, data);
}

static void on_step_button(lv_event_t *e) {
    lv_obj_t *btn = lv_event_get_target(e);
    lv_obj_t *track = lv_obj_get_user_data(btn);
    int direction = (int)(intptr_t)lv_event_get_user_data(e);
    lv_obj_send_event(track, LV_EVENT_VALUE_CHANGED, &direction);
}

void ui_create_step_button(lv_obj_t *row, lv_obj_t *track, int direction, int height) {
    bool disabled = lv_obj_is_disabled(track);
    lv_obj_t *btn = lv_obj_create(row);
    ui_style_clean_box(btn);
    lv_obj_set_size(btn, STEP_W, height);
    lv_obj_set_style_radius(btn, 10, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(btn, disabled ? COL_BG_BAR : COL_BG_ELEVATED, 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_set_style_border_color(btn, COL_BORDER, 0);
    lv_obj_set_disabled(btn, disabled);
    lv_obj_set_clickable(btn, !disabled);
    if (!disabled) {
        lv_obj_set_style_bg_color(btn, COL_AMBER_DIM, LV_STATE_PRESSED);
        lv_obj_set_style_border_color(btn, COL_AMBER, LV_STATE_PRESSED);
        lv_obj_set_user_data(btn, track);
        ui_bind_step_button(btn, on_step_button, direction);
    }
    // The bundled font has no usable U+2212 glyph. Draw matching marks.
    for (int i = 0; i < (direction < 0 ? 1 : 2); ++i) {
        lv_obj_t *stroke = lv_obj_create(btn);
        ui_style_clean_box(stroke);
        lv_obj_set_clickable(stroke, false);
        lv_obj_set_size(stroke, i ? 3 : 17, i ? 17 : 3);
        lv_obj_set_style_radius(stroke, 2, 0);
        lv_obj_set_style_bg_color(stroke, disabled ? COL_TEXT_DIM : COL_AMBER, 0);
        lv_obj_set_style_bg_opa(stroke, LV_OPA_COVER, 0);
        lv_obj_center(stroke);
    }
}

void ui_bind_slider(lv_obj_t *track, lv_event_cb_t cb, void *data) {
    lv_obj_add_event_cb(track, cb, LV_EVENT_PRESSED, data);
    lv_obj_add_event_cb(track, cb, LV_EVENT_PRESSING, data);
    lv_obj_add_event_cb(track, cb, LV_EVENT_VALUE_CHANGED, data);
}

lv_obj_t *ui_create_step_row(lv_obj_t *parent, int width, int height) {
    lv_obj_t *row = lv_obj_create(parent);
    ui_style_clean_box(row);
    lv_obj_set_size(row, width, height);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return row;
}

lv_obj_t *ui_create_slider_track(lv_obj_t *parent, int width, int height,
                                     lv_color_t bg, lv_event_cb_t cb) {
    lv_obj_t *row = ui_create_step_row(parent, width, height);
    lv_obj_t *track = lv_obj_create(row);
    ui_style_clean_box(track);
    lv_obj_set_size(track, TRACK_W(width), height);
    lv_obj_set_style_bg_color(track, bg, 0);
    lv_obj_set_style_bg_opa(track, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(track, 10, 0);
    lv_obj_set_style_border_width(track, 1, 0);
    lv_obj_set_style_border_color(track, COL_BORDER, 0);
    lv_obj_set_clickable(track, true);
    ui_bind_slider(track, cb, NULL);
    ui_create_step_button(row, track, -1, height);
    lv_obj_move_to_index(track, 1);
    ui_create_step_button(row, track, 1, height);
    return track;
}

// Ease taps and button steps. During a drag, bypass easing and cancel any remaining motion.
static uint32_t slider_motion(lv_event_t *e) {
    return e && lv_event_get_code(e) != LV_EVENT_PRESSING ? 78 : 0;
}

void ui_fill_width(lv_event_t *e, lv_obj_t *fill, int32_t width) {
    if (fill) ui_tween(fill, ui_size_x, lv_obj_get_style_width(fill, 0), width, slider_motion(e));
}

void ui_fill_height(lv_event_t *e, lv_obj_t *fill, int32_t height) {
    if (fill) ui_tween(fill, size_y, lv_obj_get_style_height(fill, 0), height, slider_motion(e));
}

void ui_position_thumb_x(lv_event_t *e, lv_obj_t *thumb, int32_t track_w, float ratio) {
    if (!thumb) return;
    int32_t x = (int32_t)lroundf(ratio * (float)(track_w - 6));
    if (x < 1) x = 1;
    if (x > track_w - 6) x = track_w - 6;
    ui_tween(thumb, ui_move_x, lv_obj_get_style_x(thumb, 0), x, slider_motion(e));
}

void ui_position_cap_y(lv_event_t *e, lv_obj_t *cap, int32_t track_h, float ratio) {
    if (!cap) return;
    int32_t cap_h = 16;
    int32_t y = (int32_t)lroundf((1.0f - ratio) * (float)(track_h - cap_h));
    if (y < 0) y = 0;
    if (y > track_h - cap_h) y = track_h - cap_h;
    ui_tween(cap, ui_move_y, lv_obj_get_style_y(cap, 0), y, slider_motion(e));
}

// ============================================================================
// Helper: Build Horizontal Touch Slider Block
// ============================================================================
lv_obj_t *ui_create_slider_block(lv_obj_t *parent, const char *title, const char *val_text,
                                     int32_t track_h, lv_obj_t **out_val_lbl, lv_event_cb_t cb) {
    lv_obj_t *blk = lv_obj_create(parent);
    ui_style_clean_box(blk);
    lv_obj_set_size(blk, SLIDER_W, 22 + 6 + track_h);
    lv_obj_set_flex_flow(blk, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(blk, 6, 0);

    lv_obj_t *hdr = lv_obj_create(blk);
    ui_style_clean_box(hdr);
    lv_obj_set_size(hdr, SLIDER_W, 22);
    lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *l_title = lv_label_create(hdr);
    lv_label_set_text(l_title, title);
    lv_obj_set_style_text_font(l_title, &ui_font_14, 0);
    lv_obj_set_style_text_color(l_title, COL_TEXT_SUB, 0);

    lv_obj_t *l_val = lv_label_create(hdr);
    lv_label_set_text(l_val, val_text);
    lv_obj_set_style_text_font(l_val, &ui_font_16, 0);
    lv_obj_set_style_text_color(l_val, COL_TEXT_MAIN, 0);
    if (out_val_lbl) *out_val_lbl = l_val;

    return ui_create_slider_track(blk, SLIDER_W, track_h, COL_BG_CARD, cb);
}

lv_obj_t *ui_create_fill_bar(lv_obj_t *track, int32_t width_px, int32_t height_px,
                                 lv_color_t fill_col, lv_color_t edge_col) {
    lv_obj_t *fill = lv_obj_create(track);
    ui_style_clean_box(fill);
    lv_obj_set_pos(fill, 0, 0);
    lv_obj_set_size(fill, width_px, height_px);
    lv_obj_set_style_bg_color(fill, fill_col, 0);
    lv_obj_set_style_bg_opa(fill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(fill, 8, 0);
    lv_obj_set_style_border_width(fill, 3, 0);
    lv_obj_set_style_border_side(fill, LV_BORDER_SIDE_RIGHT, 0);
    lv_obj_set_style_border_color(fill, edge_col, 0);
    lv_obj_set_clickable(fill, false);
    return fill;
}

lv_obj_t *ui_create_thumb_line(lv_obj_t *track, int32_t track_h, float ratio) {
    lv_obj_t *thumb = lv_obj_create(track);
    ui_style_clean_box(thumb);
    lv_obj_set_size(thumb, 4, track_h - 8);
    lv_obj_set_y(thumb, 4);
    lv_obj_set_style_bg_color(thumb, COL_TEXT_MAIN, 0);
    lv_obj_set_style_bg_opa(thumb, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(thumb, 2, 0);
    lv_obj_set_style_border_width(thumb, 1, 0);
    lv_obj_set_style_border_color(thumb, lv_color_hex(0x111827), 0);
    lv_obj_set_clickable(thumb, false);
    ui_position_thumb_x(NULL, thumb, GRAD_W, ratio);
    return thumb;
}

void ui_on_empty_scan_btn_click(lv_event_t *e) {
    (void)e;
    ui_open_scan_modal();
}

void ui_render_empty_no_lights_page(void) {
    lv_obj_t *card = lv_obj_create(ui_content());
    ui_style_clean_box(card);
    lv_obj_set_size(card, 460, 210);
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, COL_BG_CARD, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 16, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, COL_BORDER, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(card, 12, 0);

    lv_obj_t *t1 = lv_label_create(card);
    lv_label_set_text(t1, "尚未连接任何蓝牙灯具");
    lv_obj_set_style_text_font(t1, &ui_font_20, 0);
    lv_obj_set_style_text_color(t1, COL_TEXT_MAIN, 0);

    lv_obj_t *t2 = lv_label_create(card);
    lv_label_set_text(t2, UI_SCAN_READY);
    lv_obj_set_style_text_font(t2, &ui_font_12, 0);
    lv_obj_set_style_text_color(t2, COL_TEXT_MUTED, 0);

    lv_obj_t *btn = lv_obj_create(card);
    ui_style_clean_box(btn);
    lv_obj_set_size(btn, 210, 44);
    lv_obj_set_style_radius(btn, 10, 0);
    lv_obj_set_style_bg_color(btn, COL_AMBER, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_clickable(btn, true);
    lv_obj_add_event_cb(btn, ui_on_empty_scan_btn_click, LV_EVENT_CLICKED, NULL);

    lv_obj_t *bl = lv_label_create(btn);
    lv_label_set_text(bl, "扫描添加蓝牙新灯");
    lv_obj_set_style_text_font(bl, &ui_font_14, 0);
    lv_obj_set_style_text_color(bl, COL_BG_SCREEN, 0);
    lv_obj_center(bl);
}
