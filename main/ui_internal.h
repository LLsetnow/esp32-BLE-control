#pragma once

#include "ui_console.h"
#include "fixture_internal.h"
#include "ui_fonts.h"
#include "ui_text.h"
#include "slider_steps.h"
#include "board_config.h"
#include "amaran_mesh.h"
#include "ble_mock_driver.h"
#include "ch422g_io.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "lvgl.h"

// ============================================================================
// Theme Palette (1:1 match with esp32_s3_800_480.html)
// ============================================================================
#define COL_BG_SCREEN     lv_color_hex(0x0D0E12)
#define COL_BG_BAR        lv_color_hex(0x14171D)
#define COL_BG_LIST       lv_color_hex(0x101217)
#define COL_BG_HEADER     lv_color_hex(0x12151B)
#define COL_BG_CARD       lv_color_hex(0x1A1D24)
#define COL_BG_ELEVATED   lv_color_hex(0x222630)
#define COL_BG_TRACK      lv_color_hex(0x13151B)
#define COL_BORDER        lv_color_hex(0x2C313C)
#define COL_AMBER         lv_color_hex(0xFF9500)
#define COL_AMBER_DIM     lv_color_hex(0x4A3114)
#define COL_AMBER_DARK    lv_color_hex(0x2B2012)
#define COL_RED           lv_color_hex(0xE53935)
#define COL_RED_DARK      lv_color_hex(0x2B1416)
#define COL_RED_TEXT      lv_color_hex(0xFCA5A5)
#define COL_GREEN         lv_color_hex(0x22C55E)
#define COL_GREEN_DARK    lv_color_hex(0x162B1E)
#define COL_PURPLE        lv_color_hex(0xA855F7)
#define COL_PURPLE_DIM    lv_color_hex(0x3D235C)
#define COL_TEXT_MAIN     lv_color_hex(0xFFFFFF)
#define COL_TEXT_SUB      lv_color_hex(0xD1D5DB)
#define COL_TEXT_MUTED    lv_color_hex(0x9CA3AF)
#define COL_TEXT_DIM      lv_color_hex(0x6B7280)

// ============================================================================
// Precomputed RGB565 Gradient Textures in PSRAM (zero render overhead!)
// ============================================================================
#define SLIDER_W    524
#define STEP_W      48
#define STEP_GAP    8
#define TRACK_W(w)  ((w) - 2 * (STEP_W + STEP_GAP))
#define GRAD_W      TRACK_W(SLIDER_W)
#define FADER_H     210  // inner height, excluding the border
#define GRAD_H      52
#define GM_H        44
#define WHEEL_SIZE  296
#define WHEEL_R     132.0f

lv_obj_t *ui_content(void);
lv_obj_t *ui_root(void);
void ui_enable_feedback(lv_obj_t *obj);
void ui_control_reset(void);
void ui_mixer_reset(void);
void ui_settings_reset(void);
void ui_scenes_reset(void);
void ui_scroll_init(void);
void ui_scroll_reset(void);
bool ui_scroll_cached(lv_obj_t *obj);
bool ui_control_scrolling(void);
bool ui_mixer_scrolling(void);
bool ui_settings_scrolling(void);
bool ui_control_picker_open(void);
void ui_control_after_draw(void);
void ui_scan_close_if_open(void);
const lv_image_dsc_t *ui_cct_image(void);
const lv_image_dsc_t *ui_gm_image(void);
const lv_image_dsc_t *ui_hue_image(void);
const lv_image_dsc_t *ui_wheel_image(void);

void ui_clear_page_refs(void);
void ui_trigger_flash_burst(void);
void ui_update_screen_dimmer(void);
void ui_update_header(void);
void ui_render_screen(void);
const char *ui_power_hint(const fixture_t *f);
void ui_render_control_page(void);
void ui_render_mixer_page(void);
void ui_render_settings_page(void);
void ui_render_scenes_page(void);
void ui_open_scan_modal(void);
void ui_style_clean_box(lv_obj_t *obj);
lv_obj_t *ui_create_fixture_name_label(lv_obj_t *parent, const fixture_t *f,
                                          int32_t width, const lv_font_t *font);
const char *ui_fixture_kind_label(const fixture_t *f);
void ui_move_x(void *obj, int32_t x);
void ui_move_y(void *obj, int32_t y);
void ui_size_x(void *obj, int32_t width);
void ui_tween(lv_obj_t *obj, lv_anim_exec_xcb_t apply, int32_t from, int32_t to, uint32_t ms);
int ui_slider_value(lv_event_t *e, int current, int min, int max,
                        int drag_step, int fine_step, bool vertical);
void ui_bind_step_button(lv_obj_t *btn, lv_event_cb_t cb, int direction);
void ui_create_step_button(lv_obj_t *row, lv_obj_t *track, int direction, int height);
void ui_bind_slider(lv_obj_t *track, lv_event_cb_t cb, void *data);
lv_obj_t *ui_create_step_row(lv_obj_t *parent, int width, int height);
lv_obj_t *ui_create_slider_track(lv_obj_t *parent, int width, int height,
                                     lv_color_t bg, lv_event_cb_t cb);
void ui_fill_width(lv_event_t *e, lv_obj_t *fill, int32_t width);
void ui_fill_height(lv_event_t *e, lv_obj_t *fill, int32_t height);
void ui_position_thumb_x(lv_event_t *e, lv_obj_t *thumb, int32_t track_w, float ratio);
void ui_position_cap_y(lv_event_t *e, lv_obj_t *cap, int32_t track_h, float ratio);
lv_obj_t *ui_create_slider_block(lv_obj_t *parent, const char *title, const char *val_text,
                                     int32_t track_h, lv_obj_t **out_val_lbl, lv_event_cb_t cb);
lv_obj_t *ui_create_fill_bar(lv_obj_t *track, int32_t width_px, int32_t height_px,
                                 lv_color_t fill_col, lv_color_t edge_col);
lv_obj_t *ui_create_thumb_line(lv_obj_t *track, int32_t track_h, float ratio);
void ui_on_empty_scan_btn_click(lv_event_t *e);
void ui_render_empty_no_lights_page(void);
void ui_scroll_cache_invalidate(void);
void ui_scroll_cache_attach(lv_obj_t *scroller, lv_obj_t *live_box, lv_obj_t *snap_img);
void ui_configure_scroll_container(lv_obj_t *obj, lv_dir_t dir, lv_event_cb_t scroll_cb);
void ui_update_cct_gradient(const amaran_profile_t *p);
void ui_init_gradient_textures(void);
void ui_raise_toast(void);
