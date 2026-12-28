#include "ui_console.h"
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

static uint16_t *s_tex_cct   = NULL;
static uint16_t *s_tex_gm    = NULL;
static uint16_t *s_tex_hue   = NULL;
static uint16_t *s_tex_wheel = NULL;
static lv_image_dsc_t s_img_cct;
static lv_image_dsc_t s_img_gm;
static lv_image_dsc_t s_img_hue;
static lv_image_dsc_t s_img_wheel;

static inline uint16_t rgb888_to_rgb565_dither(float rf, float gf, float bf, int x, int y) {
    static const float bayer2x2[2][2] = {
        { -0.375f,  0.125f },
        {  0.375f, -0.125f },
    };
    float d = bayer2x2[y & 1][x & 1];
    int r = (int)(rf + d * 8.0f);
    int g = (int)(gf + d * 4.0f);
    int b = (int)(bf + d * 8.0f);
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

// Bake crisp anti-aliased 10px rounded corners + 1px #2C313C border into an RGB565 texture
// (avoids LVGL 9.6 clip_corner top-strip layer issue and renders in a single fast blit)
static void bake_rounded_border(uint16_t *buf, int w, int h, float radius) {
    const float bg_r = 13.0f, bg_g = 14.0f, bg_b = 18.0f;    // #0D0E12
    const float bd_r = 44.0f, bd_g = 49.0f, bd_b = 60.0f;    // #2C313C
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float dx = 0.0f, dy = 0.0f;
            if (x < radius) dx = radius - (float)x - 0.5f;
            else if (x >= w - radius) dx = (float)x + 0.5f - (w - radius);
            if (y < radius) dy = radius - (float)y - 0.5f;
            else if (y >= h - radius) dy = (float)y + 0.5f - (h - radius);

            float dist;
            if (dx > 0.0f && dy > 0.0f) {
                dist = sqrtf(dx * dx + dy * dy) - radius;
            } else {
                float ex = (x < w / 2) ? -(float)x - 0.5f : (float)(x - w) + 0.5f;
                float ey = (y < h / 2) ? -(float)y - 0.5f : (float)(y - h) + 0.5f;
                dist = (ex > ey) ? ex : ey;
            }

            if (dist >= 0.5f) {
                buf[y * w + x] = rgb888_to_rgb565_dither(bg_r, bg_g, bg_b, x, y);
            } else if (dist >= -1.1f) {
                // 1px border blended with background on outer edge
                float alpha = 0.5f - dist;
                if (alpha > 1.0f) alpha = 1.0f;
                if (alpha < 0.0f) alpha = 0.0f;
                float r = bg_r + alpha * (bd_r - bg_r);
                float g = bg_g + alpha * (bd_g - bg_g);
                float b = bg_b + alpha * (bd_b - bg_b);
                buf[y * w + x] = rgb888_to_rgb565_dither(r, g, b, x, y);
            }
        }
    }
}

static void update_cct_gradient(const amaran_profile_t *p) {
    static uint16_t min_k, max_k;
    if (!s_tex_cct || (min_k == p->min_k && max_k == p->max_k)) return;
    min_k = p->min_k;
    max_k = p->max_k;
    for (int x = 0; x < GRAD_W; ++x) {
        uint32_t rgb = cct_to_rgb24(min_k + x * (max_k - min_k) / (GRAD_W - 1));
        for (int y = 0; y < GRAD_H; ++y) {
            s_tex_cct[y * GRAD_W + x] = rgb888_to_rgb565_dither(
                rgb >> 16, (rgb >> 8) & 255, rgb & 255, x, y);
        }
    }
    bake_rounded_border(s_tex_cct, GRAD_W, GRAD_H, 10.0f);
}

static void init_gradient_textures(void) {
    if (s_tex_cct) return;

    s_tex_cct = heap_caps_malloc(GRAD_W * GRAD_H * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_tex_gm  = heap_caps_malloc(GRAD_W * GM_H * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_tex_hue = heap_caps_malloc(GRAD_W * GRAD_H * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);

    if (s_tex_cct) {
        s_img_cct.header.magic = LV_IMAGE_HEADER_MAGIC;
        s_img_cct.header.cf = LV_COLOR_FORMAT_RGB565;
        s_img_cct.header.w = GRAD_W;
        s_img_cct.header.h = GRAD_H;
        s_img_cct.header.stride = GRAD_W * 2;
        s_img_cct.data_size = GRAD_W * GRAD_H * 2;
        s_img_cct.data = (const uint8_t *)s_tex_cct;
    }

    // 2. G/M gradient with 2x2 Bayer dithering: Magenta -> #1A1D24 -> Green + center hairline
    if (s_tex_gm) {
        for (int y = 0; y < GM_H; y++) {
            uint16_t *dst = s_tex_gm + y * GRAD_W;
            for (int x = 0; x < GRAD_W; x++) {
                float t = (float)x / (float)(GRAD_W - 1);
                float r, g, b;
                if (t < 0.5f) {
                    float k = t * 2.0f;
                    r = 112.0f + k * (26.0f - 112.0f);
                    g =  47.0f + k * (29.0f -  47.0f);
                    b = 128.0f + k * (36.0f - 128.0f);
                } else {
                    float k = (t - 0.5f) * 2.0f;
                    r = 26.0f + k * ( 30.0f - 26.0f);
                    g = 29.0f + k * (105.0f - 29.0f);
                    b = 36.0f + k * ( 61.0f - 36.0f);
                }
                if (x == GRAD_W / 2) {
                    r = 100.0f; g = 105.0f; b = 115.0f;
                }
                dst[x] = rgb888_to_rgb565_dither(r, g, b, x, y);
            }
        }
        bake_rounded_border(s_tex_gm, GRAD_W, GM_H, 10.0f);
        s_img_gm.header.magic = LV_IMAGE_HEADER_MAGIC;
        s_img_gm.header.cf = LV_COLOR_FORMAT_RGB565;
        s_img_gm.header.w = GRAD_W;
        s_img_gm.header.h = GM_H;
        s_img_gm.header.stride = GRAD_W * 2;
        s_img_gm.data_size = GRAD_W * GM_H * 2;
        s_img_gm.data = (const uint8_t *)s_tex_gm;
    }

    // 3. Hue 0..360 full rainbow with 2x2 Bayer dithering
    if (s_tex_hue) {
        for (int y = 0; y < GRAD_H; y++) {
            uint16_t *dst = s_tex_hue + y * GRAD_W;
            for (int x = 0; x < GRAD_W; x++) {
                uint16_t deg = (uint16_t)((x * 360) / (GRAD_W - 1));
                uint32_t c = hsl_to_rgb24(deg, 100, 50);
                dst[x] = rgb888_to_rgb565_dither(
                    (float)((c >> 16) & 0xFF),
                    (float)((c >> 8) & 0xFF),
                    (float)(c & 0xFF),
                    x, y);
            }
        }
        bake_rounded_border(s_tex_hue, GRAD_W, GRAD_H, 10.0f);
        s_img_hue.header.magic = LV_IMAGE_HEADER_MAGIC;
        s_img_hue.header.cf = LV_COLOR_FORMAT_RGB565;
        s_img_hue.header.w = GRAD_W;
        s_img_hue.header.h = GRAD_H;
        s_img_hue.header.stride = GRAD_W * 2;
        s_img_hue.data_size = GRAD_W * GRAD_H * 2;
        s_img_hue.data = (const uint8_t *)s_tex_hue;
    }

    // 4. Circular HSV Color Wheel (296x296, white center -> 100% rainbow rim, 2x2 Bayer dithered + AA edge + outer ring)
    s_tex_wheel = heap_caps_malloc(WHEEL_SIZE * WHEEL_SIZE * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_tex_wheel) {
        const float cx = (WHEEL_SIZE - 1) * 0.5f;
        const float cy = (WHEEL_SIZE - 1) * 0.5f;
        const float bg_r = 13.0f, bg_g = 14.0f, bg_b = 18.0f; // #0D0E12
        const float ring_r = 44.0f, ring_g = 49.0f, ring_b = 60.0f; // #2C313C
        const float outer_ring_rad = WHEEL_R + 10.0f;

        for (int y = 0; y < WHEEL_SIZE; y++) {
            uint16_t *dst = s_tex_wheel + y * WHEEL_SIZE;
            float dy = cy - (float)y; // +Y up: 0° right (Red), 60° top-right (Yellow), 120° top-left (Green)
            for (int x = 0; x < WHEEL_SIZE; x++) {
                float dx = (float)x - cx;
                float dist = sqrtf(dx * dx + dy * dy);
                if (dist <= WHEEL_R + 1.0f) {
                    float sat = dist / WHEEL_R;
                    if (sat > 1.0f) sat = 1.0f;
                    float ang = atan2f(dy, dx) * (180.0f / 3.14159265f);
                    if (ang < 0.0f) ang += 360.0f;
                    uint16_t h_deg = (uint16_t)lroundf(ang) % 360;
                    uint8_t s_pct = (uint8_t)lroundf(sat * 100.0f);
                    uint32_t c = hsv_to_rgb24(h_deg, s_pct, 100);
                    float cr = (float)((c >> 16) & 0xFF);
                    float cg = (float)((c >> 8) & 0xFF);
                    float cb = (float)(c & 0xFF);
                    if (dist > WHEEL_R - 1.0f) {
                        float a = (WHEEL_R + 1.0f - dist) * 0.5f;
                        if (a < 0.0f) a = 0.0f;
                        if (a > 1.0f) a = 1.0f;
                        cr = bg_r + a * (cr - bg_r);
                        cg = bg_g + a * (cg - bg_g);
                        cb = bg_b + a * (cb - bg_b);
                    }
                    dst[x] = rgb888_to_rgb565_dither(cr, cg, cb, x, y);
                } else {
                    float rd = fabsf(dist - outer_ring_rad);
                    if (rd < 1.2f) {
                        float a = 1.0f - (rd / 1.2f);
                        float cr = bg_r + a * (ring_r - bg_r);
                        float cg = bg_g + a * (ring_g - bg_g);
                        float cb = bg_b + a * (ring_b - bg_b);
                        dst[x] = rgb888_to_rgb565_dither(cr, cg, cb, x, y);
                    } else {
                        dst[x] = (uint16_t)(((0x0D & 0xF8) << 8) | ((0x0E & 0xFC) << 3) | (0x12 >> 3));
                    }
                }
            }
        }
        s_img_wheel.header.magic = LV_IMAGE_HEADER_MAGIC;
        s_img_wheel.header.cf = LV_COLOR_FORMAT_RGB565;
        s_img_wheel.header.w = WHEEL_SIZE;
        s_img_wheel.header.h = WHEEL_SIZE;
        s_img_wheel.header.stride = WHEEL_SIZE * 2;
        s_img_wheel.data_size = WHEEL_SIZE * WHEEL_SIZE * 2;
        s_img_wheel.data = (const uint8_t *)s_tex_wheel;
    }
}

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
static bool s_selection_pending;
static lv_obj_t *s_tab_labels[4] = {0};
static lv_obj_t *s_cards[FIXTURE_COUNT];
static lv_obj_t *s_control_panel;
static lv_obj_t *s_master_badge = NULL;
static lv_obj_t *s_master_badge_lbl = NULL;
static lv_obj_t *s_ble_dot = NULL;
static lv_obj_t *s_ble_lbl = NULL;
static lv_obj_t *s_blackout_btn = NULL;
static volatile bool s_remote_dirty = false;
static lv_obj_t *s_model_picker;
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
static lv_timer_t *s_reconnect_timer = NULL;
static bool s_blackout_pulse_phase = false;
static int s_flash_burst_step = 0;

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

// Settings live references
static lv_obj_t *s_val_bright = NULL;
static lv_obj_t *s_fill_bright = NULL;

// Scroll containers & preserved scroll positions across refreshes
static lv_obj_t *s_ctrl_list = NULL;
static int32_t s_ctrl_list_scroll_y = 0;
static lv_obj_t *s_mixer_strips = NULL;
static int32_t s_mixer_scroll_x = 0;
static lv_obj_t *s_settings_list = NULL;
static int32_t s_settings_list_scroll_y = 0;

// Shared PSRAM RGB565 scroll atlas: blits a single opaque texture during active scroll
// (avoids re-rasterizing ~100 rounded-border widgets per frame on ESP32-S3).
#define SCROLL_ATLAS_MAX_BYTES (1256u * 436u * 2u)
static uint8_t *s_scroll_atlas_mem = NULL;
static lv_draw_buf_t s_scroll_atlas_buf;
static lv_timer_t *s_scroll_warm_timer = NULL;
static struct {
    lv_obj_t *scroller;
    lv_obj_t *live_box;
    lv_obj_t *snap_img;
    bool dirty;
    bool active;
} s_scroll_cache;

// Mixer fader gesture disambiguation: horizontal swipe scrolls channels; vertical drag adjusts fader
static struct {
    lv_obj_t *track;
    lv_point_t start_pt;
    bool locked_vert;
    bool aborted;
} s_fader_drag;

// Scene long-press tracking
typedef struct {
    uint8_t scene_id;
    lv_obj_t *progress_bar;
    lv_timer_t *timer;
    uint32_t elapsed_ms;
    bool saved;
} scene_press_ctx_t;

static scene_press_ctx_t s_scene_press[SCENE_COUNT];

// Forward declarations
static void render_screen(void);
static void render_control_page(void);
static void render_control_panel(void);
static void render_mixer_page(void);
static void render_scenes_page(void);
static void render_settings_page(void);
static void update_header_ui(void);

// ============================================================================
// Helper: Clean Box Style Reset
// ============================================================================
static void style_clean_box(lv_obj_t *obj) {
    lv_obj_remove_style_all(obj);
    lv_obj_set_scrollable(obj, false);
}

static void on_ctrl_list_scroll(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    if (obj == s_ctrl_list) s_ctrl_list_scroll_y = lv_obj_get_scroll_y(obj);
}

static void on_mixer_strips_scroll(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    if (obj == s_mixer_strips) s_mixer_scroll_x = lv_obj_get_scroll_x(obj);
}

static void on_settings_list_scroll(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    if (obj == s_settings_list) s_settings_list_scroll_y = lv_obj_get_scroll_y(obj);
}

static bool scroll_cache_capture_now(void) {
    if (!s_scroll_atlas_mem || !s_scroll_cache.live_box || !s_scroll_cache.snap_img) return false;
    if (s_scroll_cache.active) return true;
    lv_obj_update_layout(s_scroll_cache.live_box);
    if (lv_snapshot_take_to_draw_buf(s_scroll_cache.live_box, LV_COLOR_FORMAT_RGB565,
                                     &s_scroll_atlas_buf) != LV_RESULT_OK) {
        return false;
    }
    s_scroll_cache.dirty = false;
    return true;
}

static void scroll_cache_warm_cb(lv_timer_t *t) {
    (void)t;
    s_scroll_warm_timer = NULL;
    if (!s_scroll_cache.dirty || s_scroll_cache.active) return;
    lv_indev_t *touch = lv_indev_get_next(NULL);
    if (touch && lv_indev_get_state(touch) == LV_INDEV_STATE_PRESSED) {
        s_scroll_warm_timer = lv_timer_create(scroll_cache_warm_cb, 120, NULL);
        lv_timer_set_repeat_count(s_scroll_warm_timer, 1);
        return;
    }
    scroll_cache_capture_now();
}

static void scroll_cache_schedule_warm(uint32_t delay_ms) {
    if (!s_scroll_atlas_mem || !s_scroll_cache.scroller) return;
    if (s_scroll_warm_timer) {
        lv_timer_delete(s_scroll_warm_timer);
        s_scroll_warm_timer = NULL;
    }
    s_scroll_warm_timer = lv_timer_create(scroll_cache_warm_cb, delay_ms, NULL);
    lv_timer_set_repeat_count(s_scroll_warm_timer, 1);
}

static void scroll_cache_invalidate(void) {
    if (!s_scroll_cache.scroller) return;
    s_scroll_cache.dirty = true;
    if (!s_scroll_cache.active) {
        scroll_cache_schedule_warm(140);
    }
}

static void on_snap_draw_main(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    if (!layer || !s_scroll_atlas_mem || !s_scroll_atlas_buf.header.w || !s_scroll_atlas_buf.header.h) return;
    lv_area_t coords;
    lv_obj_get_coords(obj, &coords);
    lv_draw_image_dsc_t dsc;
    lv_draw_image_dsc_init(&dsc);
    dsc.src = &s_scroll_atlas_buf;
    dsc.opa = LV_OPA_COVER;
    dsc.image_area = coords;
    lv_draw_image(layer, &dsc, &coords);
    lv_event_stop_processing(e);
}

static void on_scroll_cache_begin(lv_event_t *e) {
    lv_obj_t *scroller = lv_event_get_target(e);
    if (scroller != s_scroll_cache.scroller || !s_scroll_atlas_mem || s_scroll_cache.active) return;
    if (s_scroll_cache.dirty && !scroll_cache_capture_now()) return;
    lv_obj_set_hidden(s_scroll_cache.snap_img, false);
    lv_obj_set_hidden(s_scroll_cache.live_box, true);
    s_scroll_cache.active = true;
}

static void on_scroll_cache_end(lv_event_t *e) {
    lv_obj_t *scroller = lv_event_get_target(e);
    if (scroller != s_scroll_cache.scroller || !s_scroll_cache.active) return;
    lv_obj_set_hidden(s_scroll_cache.live_box, false);
    lv_obj_set_hidden(s_scroll_cache.snap_img, true);
    s_scroll_cache.active = false;
    if (s_scroll_cache.dirty) {
        scroll_cache_schedule_warm(100);
    }
}

static void scroll_cache_attach(lv_obj_t *scroller, lv_obj_t *live_box, lv_obj_t *snap_img) {
    if (!s_scroll_atlas_mem) return;
    s_scroll_cache.scroller = scroller;
    s_scroll_cache.live_box = live_box;
    s_scroll_cache.snap_img = snap_img;
    s_scroll_cache.dirty = true;
    s_scroll_cache.active = false;
    lv_obj_add_event_cb(snap_img, on_snap_draw_main, LV_EVENT_DRAW_MAIN | LV_EVENT_PREPROCESS, NULL);
    lv_obj_add_event_cb(scroller, on_scroll_cache_begin, LV_EVENT_SCROLL_BEGIN, NULL);
    lv_obj_add_event_cb(scroller, on_scroll_cache_end, LV_EVENT_SCROLL_END, NULL);
    scroll_cache_schedule_warm(40);
}

static void configure_scroll_container(lv_obj_t *obj, lv_dir_t dir, lv_event_cb_t scroll_cb) {
    lv_obj_add_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(obj, dir);
    lv_obj_set_scrollbar_mode(obj, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_bg_color(obj, COL_TEXT_DIM, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(obj, LV_OPA_70, LV_PART_SCROLLBAR);
    lv_obj_set_style_radius(obj, 3, LV_PART_SCROLLBAR);
    lv_obj_set_style_width(obj, 4, LV_PART_SCROLLBAR);
    if (dir == LV_DIR_VER) {
        lv_obj_set_style_pad_right(obj, 2, LV_PART_SCROLLBAR);
        lv_obj_set_style_pad_ver(obj, 6, LV_PART_SCROLLBAR);
    } else {
        lv_obj_set_style_pad_bottom(obj, 2, LV_PART_SCROLLBAR);
        lv_obj_set_style_pad_hor(obj, 10, LV_PART_SCROLLBAR);
    }
    if (scroll_cb) {
        lv_obj_add_event_cb(obj, scroll_cb, LV_EVENT_SCROLL, NULL);
        lv_obj_add_event_cb(obj, scroll_cb, LV_EVENT_SCROLL_END, NULL);
    }
}

static lv_obj_t *create_fixture_name_label(lv_obj_t *parent, const fixture_t *f,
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

static const char *fixture_kind_label(const fixture_t *f) {
    switch (f->type) {
    case FIXTURE_TYPE_RGB_CCT:  return "全彩 RGB";
    case FIXTURE_TYPE_BI_COLOR: return "双色温";
    case FIXTURE_TYPE_FLASH:    return "闪光灯";
    default:                    return "类型待确认";
    }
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

static void clear_page_refs(void) {
    clear_panel_refs();
    s_control_panel = NULL;
    s_ctrl_list = NULL;
    s_mixer_strips = NULL;
    s_settings_list = NULL;
    if (s_scroll_warm_timer) {
        lv_timer_delete(s_scroll_warm_timer);
        s_scroll_warm_timer = NULL;
    }
    memset(&s_scroll_cache, 0, sizeof(s_scroll_cache));
    s_scroll_atlas_buf.header.w = 0;
    s_scroll_atlas_buf.header.h = 0;
    s_fader_drag.track = NULL;
    s_fader_drag.locked_vert = false;
    s_fader_drag.aborted = false;
    s_selection_pending = false;
    memset(s_cards, 0, sizeof(s_cards));
    memset(s_card_bars, 0, sizeof(s_card_bars));
    memset(s_card_metas, 0, sizeof(s_card_metas));
    memset(s_mix_val, 0, sizeof(s_mix_val));
    memset(s_mix_sub, 0, sizeof(s_mix_sub));
    memset(s_mix_fill, 0, sizeof(s_mix_fill));
    memset(s_mix_eff, 0, sizeof(s_mix_eff));
    memset(s_mix_cap, 0, sizeof(s_mix_cap));
    s_mix_master_val = s_mix_master_fill = s_mix_master_cap = NULL;
    s_mix_reset_btn = s_mix_reset_lbl = NULL;
    s_val_bright = s_fill_bright = NULL;

    for (int i = 0; i < SCENE_COUNT; i++) {
        if (s_scene_press[i].timer) {
            lv_timer_delete(s_scene_press[i].timer);
            s_scene_press[i].timer = NULL;
        }
        s_scene_press[i].progress_bar = NULL;
    }
}

// ============================================================================
// Toast, Flash Burst, Dimming & Blackout Pulse
// ============================================================================
// Only interpolate visual properties. LVGL cancels animations on object deletion.
// A new gesture always takes over from the current on-screen position.
static void move_x(void *obj, int32_t x) { lv_obj_set_x(obj, x); }
static void move_y(void *obj, int32_t y) { lv_obj_set_y(obj, y); }
static void size_x(void *obj, int32_t width) { lv_obj_set_width(obj, width); }
static void size_y(void *obj, int32_t height) { lv_obj_set_height(obj, height); }

static void tween(lv_obj_t *obj, lv_anim_exec_xcb_t apply, int32_t from, int32_t to, uint32_t ms) {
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

static void toast_hide_cb(lv_timer_t *t) {
    (void)t;
    if (s_toast_box) lv_obj_add_flag(s_toast_box, LV_OBJ_FLAG_HIDDEN);
    if (s_toast_timer) {
        lv_timer_delete(s_toast_timer);
        s_toast_timer = NULL;
    }
}

void ui_console_show_toast(const char *msg) {
    if (!s_toast_box || !s_toast_lbl || !msg) return;
    lv_label_set_text(s_toast_lbl, msg);
    lv_obj_clear_flag(s_toast_box, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_toast_box);
    tween(s_toast_box, move_y, 0, -14, 150);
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
        lv_obj_add_flag(s_flash_overlay, LV_OBJ_FLAG_HIDDEN);
        lv_timer_delete(s_flash_burst_timer);
        s_flash_burst_timer = NULL;
    }
}

static void trigger_flash_burst(void) {
    if (!s_flash_overlay) return;
    s_flash_burst_step = 0;
    lv_obj_set_style_bg_opa(s_flash_overlay, 235, 0);
    lv_obj_clear_flag(s_flash_overlay, LV_OBJ_FLAG_HIDDEN);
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

static void update_screen_dimmer(void) {
    if (!s_dim_overlay) return;
    // Map brightness 10..100 -> dark overlay opacity 165..0
    int b = g_console.brightness;
    if (b < 10) b = 10;
    if (b > 100) b = 100;
    if (b == 100) {
        lv_obj_add_flag(s_dim_overlay, LV_OBJ_FLAG_HIDDEN);
    } else {
        uint8_t opa = (uint8_t)(((100 - b) * 165) / 90);
        lv_obj_set_style_bg_opa(s_dim_overlay, opa, 0);
        lv_obj_clear_flag(s_dim_overlay, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(s_dim_overlay);
    }
}

// ============================================================================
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
    if (s_ctrl_list && s_scroll_cache.scroller == s_ctrl_list) {
        scroll_cache_invalidate();
    }
}

static void format_int_display(const fixture_t *f, char *buf, size_t len) {
    if (g_console.master_dimmer < 100) {
        snprintf(buf, len, "%u%% (实出 %u%%)", f->intensity, fixture_get_effective_intensity(f));
    } else {
        snprintf(buf, len, "%u%%", f->intensity);
    }
}

// A full page can take longer to draw than the animation itself. Start the
// small transitions after that frame, coalescing rapid changes to the latest target.
static void after_page_draw(lv_event_t *e) {
    (void)e;
    if (s_nav_pending) {
        s_nav_pending = false;
        int tab = g_console.active_tab;
        tween(s_tab_indicator, move_x, lv_obj_get_style_x(s_tab_indicator, 0), s_tab_x[tab], 185);
        tween(s_tab_indicator, size_x, lv_obj_get_style_width(s_tab_indicator, 0), TAB_WIDTHS[tab] - 20, 185);
    }
    if (s_selection_pending) {
        s_selection_pending = false;
        for (int i = 0; i < FIXTURE_COUNT; ++i) {
            if (s_cards[i]) lv_obj_set_checked(s_cards[i], i == g_console.selected_fixture_id);
        }
        if (s_ctrl_list && s_scroll_cache.scroller == s_ctrl_list) {
            scroll_cache_invalidate();
        }
    }
}

static void update_header_ui(void) {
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
        lv_obj_clear_flag(s_master_badge, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_master_badge, LV_OBJ_FLAG_HIDDEN);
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
        lv_obj_clear_flag(s_blackout_frame, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(s_blackout_frame);
        if (!s_blackout_pulse_timer) {
            s_blackout_pulse_timer = lv_timer_create(blackout_pulse_cb, 550, NULL);
        }
    } else {
        lv_obj_set_style_bg_color(s_blackout_btn, COL_RED_DARK, 0);
        lv_obj_set_style_text_color(s_blackout_lbl, COL_RED_TEXT, 0);
        lv_obj_add_flag(s_blackout_frame, LV_OBJ_FLAG_HIDDEN);
        if (s_blackout_pulse_timer) {
            lv_timer_delete(s_blackout_pulse_timer);
            s_blackout_pulse_timer = NULL;
        }
    }

    update_screen_dimmer();
}

// ============================================================================
// Top Bar Callbacks
// ============================================================================
static void on_tab_click(lv_event_t *e) {
    ui_tab_t tab = (ui_tab_t)(uintptr_t)lv_event_get_user_data(e);
    if (g_console.active_tab == tab) return;
    g_console.active_tab = tab;
    render_screen();
}

static void on_blackout_click(lv_event_t *e) {
    (void)e;
    g_console.blackout = !g_console.blackout;
    ble_mock_emit_blackout(g_console.blackout);
    ui_console_show_toast(g_console.blackout ? "已进入 BLACKOUT 全局熄灯" : "已恢复灯光输出");
    render_screen();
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
static int slider_value(lv_event_t *e, int current, int min, int max,
                        int drag_step, int fine_step, bool vertical) {
    if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED) {
        const int *direction = lv_event_get_param(e);
        return direction ? slider_step(current, *direction, fine_step, min, max) : current;
    }
    lv_obj_t *track = lv_event_get_target(e);
    float ratio = vertical ? calc_vert_ratio(track) : calc_horiz_ratio(track);
    return min + (int)lroundf(ratio * (max - min) / drag_step) * drag_step;
}

static void bind_step_button(lv_obj_t *btn, lv_event_cb_t cb, int direction) {
    lv_obj_set_style_transition(btn, &s_feedback, 0);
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

static void create_step_button(lv_obj_t *row, lv_obj_t *track, int direction, int height) {
    bool disabled = lv_obj_is_disabled(track);
    lv_obj_t *btn = lv_obj_create(row);
    style_clean_box(btn);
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
        bind_step_button(btn, on_step_button, direction);
    }
    // The bundled font has no usable U+2212 glyph. Draw matching marks.
    for (int i = 0; i < (direction < 0 ? 1 : 2); ++i) {
        lv_obj_t *stroke = lv_obj_create(btn);
        style_clean_box(stroke);
        lv_obj_remove_flag(stroke, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(stroke, i ? 3 : 17, i ? 17 : 3);
        lv_obj_set_style_radius(stroke, 2, 0);
        lv_obj_set_style_bg_color(stroke, disabled ? COL_TEXT_DIM : COL_AMBER, 0);
        lv_obj_set_style_bg_opa(stroke, LV_OPA_COVER, 0);
        lv_obj_center(stroke);
    }
}

static void bind_slider(lv_obj_t *track, lv_event_cb_t cb, void *data) {
    lv_obj_add_event_cb(track, cb, LV_EVENT_PRESSED, data);
    lv_obj_add_event_cb(track, cb, LV_EVENT_PRESSING, data);
    lv_obj_add_event_cb(track, cb, LV_EVENT_VALUE_CHANGED, data);
}

static lv_obj_t *create_step_row(lv_obj_t *parent, int width, int height) {
    lv_obj_t *row = lv_obj_create(parent);
    style_clean_box(row);
    lv_obj_set_size(row, width, height);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return row;
}

static lv_obj_t *create_slider_track(lv_obj_t *parent, int width, int height,
                                     lv_color_t bg, lv_event_cb_t cb) {
    lv_obj_t *row = create_step_row(parent, width, height);
    lv_obj_t *track = lv_obj_create(row);
    style_clean_box(track);
    lv_obj_set_size(track, TRACK_W(width), height);
    lv_obj_set_style_bg_color(track, bg, 0);
    lv_obj_set_style_bg_opa(track, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(track, 10, 0);
    lv_obj_set_style_border_width(track, 1, 0);
    lv_obj_set_style_border_color(track, COL_BORDER, 0);
    lv_obj_add_flag(track, LV_OBJ_FLAG_CLICKABLE);
    bind_slider(track, cb, NULL);
    create_step_button(row, track, -1, height);
    lv_obj_move_to_index(track, 1);
    create_step_button(row, track, 1, height);
    return track;
}

// Ease taps and button steps. During a drag, bypass easing and cancel any remaining motion.
static uint32_t slider_motion(lv_event_t *e) {
    return e && lv_event_get_code(e) != LV_EVENT_PRESSING ? 78 : 0;
}

static void fill_width(lv_event_t *e, lv_obj_t *fill, int32_t width) {
    if (fill) tween(fill, size_x, lv_obj_get_style_width(fill, 0), width, slider_motion(e));
}

static void fill_height(lv_event_t *e, lv_obj_t *fill, int32_t height) {
    if (fill) tween(fill, size_y, lv_obj_get_style_height(fill, 0), height, slider_motion(e));
}

static void position_thumb_x(lv_event_t *e, lv_obj_t *thumb, int32_t track_w, float ratio) {
    if (!thumb) return;
    int32_t x = (int32_t)lroundf(ratio * (float)(track_w - 6));
    if (x < 1) x = 1;
    if (x > track_w - 6) x = track_w - 6;
    tween(thumb, move_x, lv_obj_get_style_x(thumb, 0), x, slider_motion(e));
}

static void position_cap_y(lv_event_t *e, lv_obj_t *cap, int32_t track_h, float ratio) {
    if (!cap) return;
    int32_t cap_h = 16;
    int32_t y = (int32_t)lroundf((1.0f - ratio) * (float)(track_h - cap_h));
    if (y < 0) y = 0;
    if (y > track_h - cap_h) y = track_h - cap_h;
    tween(cap, move_y, lv_obj_get_style_y(cap, 0), y, slider_motion(e));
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
    render_control_page();
}

static void on_mode_click(lv_event_t *e) {
    light_mode_t mode = (light_mode_t)(uintptr_t)lv_event_get_user_data(e);
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    f->mode = mode;
    const char *ms = (mode == LIGHT_MODE_CCT) ? "切换模式 -> CCT" :
                     (mode == LIGHT_MODE_HSI ? "切换模式 -> HSI" :
                     (mode == LIGHT_MODE_WHEEL ? "切换模式 -> 色轮" : "切换模式 -> FX"));
    ble_mock_emit_fixture(f, ms, -1);
    sync_card_preview(f);
    render_control_panel();
}

static void on_slider_int_touch(lv_event_t *e) {
    lv_obj_t *track = lv_event_get_target(e);
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    uint8_t val = slider_value(e, f->intensity, 0, 100, 1, 1, false);
    if (val == f->intensity) return;
    f->intensity = val;

    int32_t max_w = lv_obj_get_width(track) - 2;
    fill_width(e, s_fill_int, (int32_t)((val * max_w) / 100));
    if (s_val_int) {
        char buf[36];
        format_int_display(f, buf, sizeof(buf));
        lv_label_set_text(s_val_int, buf);
    }
    sync_card_preview(f);
    char act[24];
    snprintf(act, sizeof(act), "亮度 %u%%", val);
    ble_mock_emit_fixture(f, act, f->id);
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
    ble_mock_emit_fixture(f, act, 2 * FIXTURE_COUNT + 1);
}

static void on_slider_cct_touch(lv_event_t *e) {
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    const amaran_profile_t *profile = fixture_profile(f);
    int span = profile->max_k - profile->min_k;
    if (span <= 0) return;
    int val = slider_value(e, f->cct, profile->min_k, profile->max_k, CCT_STEP_K, CCT_STEP_K, false);
    if (val == f->cct) return;
    f->cct = (uint16_t)val;

    float snapped = (float)(val - profile->min_k) / span;
    position_thumb_x(e, s_thumb_cct, GRAD_W, snapped);
    if (s_val_cct) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%uK", f->cct);
        lv_label_set_text(s_val_cct, buf);
    }
    sync_card_preview(f);
    char act[24];
    snprintf(act, sizeof(act), "色温 %uK", f->cct);
    ble_mock_emit_fixture(f, act, FIXTURE_COUNT + f->id);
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
    int val = slider_value(e, f->gm, -limit, limit, step, step, false);
    if (val == f->gm) return;
    f->gm = (int8_t)val;

    position_thumb_x(e, s_thumb_gm, GRAD_W, (float)(val + limit) / (2 * limit));
    char txt[24];
    format_gm(f, txt, sizeof(txt));
    if (s_val_gm) lv_label_set_text(s_val_gm, txt);
    char act[32];
    snprintf(act, sizeof(act), "G/M %s", txt);
    ble_mock_emit_fixture(f, act, 2 * FIXTURE_COUNT + 0);
}

static void on_slider_hue_touch(lv_event_t *e) {
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    uint16_t val = slider_value(e, f->hue, 0, 360, 1, 1, false);
    if (val == f->hue) return;
    f->hue = val;

    position_thumb_x(e, s_thumb_hue, GRAD_W, (float)val / 360.0f);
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
    ble_mock_emit_fixture(f, act, 2 * FIXTURE_COUNT + 1);
}

static void on_slider_sat_touch(lv_event_t *e) {
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    uint8_t val = slider_value(e, f->sat, 0, 100, 1, 1, false);
    if (val == f->sat) return;
    f->sat = val;

    fill_width(e, s_fill_sat, (int32_t)((val * (GRAD_W - 2)) / 100));
    if (s_val_sat) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%u%%", val);
        lv_label_set_text(s_val_sat, buf);
    }
    sync_card_preview(f);
    char act[24];
    snprintf(act, sizeof(act), "饱和度 %u%%", val);
    ble_mock_emit_fixture(f, act, 2 * FIXTURE_COUNT + 2);
}

static void on_gel_click(lv_event_t *e) {
    uint8_t idx = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx >= GEL_COUNT) return;
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    f->hue = k_gel_swatches[idx].hue;
    f->sat = k_gel_swatches[idx].sat;
    char act[32];
    snprintf(act, sizeof(act), "快捷色纸 %s", k_gel_swatches[idx].name);
    ble_mock_emit_fixture(f, act, -1);
    render_control_page();
}

static void on_fx_click(lv_event_t *e) {
    uint8_t idx = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx >= FX_COUNT) return;
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    f->fx = idx;
    char act[32];
    snprintf(act, sizeof(act), "切换特效 -> %s", k_fx_list[idx].name);
    ble_mock_emit_fixture(f, act, -1);
    render_control_page();
}

static void on_slider_fxspd_touch(lv_event_t *e) {
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    uint8_t val = slider_value(e, f->fx_speed, 1, 10, 1, 1, false);
    if (val == f->fx_speed) return;
    f->fx_speed = val;

    fill_width(e, s_fill_fxspd, (int32_t)(((val - 1) * (GRAD_W - 2)) / 9));
    if (s_val_fxspd) {
        char buf[16];
        snprintf(buf, sizeof(buf), "Lv.%u", val);
        lv_label_set_text(s_val_fxspd, buf);
    }
    char act[24];
    snprintf(act, sizeof(act), "特效速度 Lv.%u", val);
    ble_mock_emit_fixture(f, act, 2 * FIXTURE_COUNT + 3);
}

// --- AD200 Flash Events ---
static void on_flash_mode_click(lv_event_t *e) {
    flash_mode_t fm = (flash_mode_t)(uintptr_t)lv_event_get_user_data(e);
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    f->flash_mode = fm;
    const char *s = (fm == FLASH_MODE_M) ? "闪光模式 -> M" :
                    (fm == FLASH_MODE_TTL ? "闪光模式 -> TTL" : "闪光模式 -> Multi");
    ble_mock_emit_fixture(f, s, -1);
    render_control_page();
}

static void on_flash_group_click(lv_event_t *e) {
    uint8_t g = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    f->group_idx = g & 3;
    char act[24];
    snprintf(act, sizeof(act), "切换分组 -> %c", (char)('A' + f->group_idx));
    ble_mock_emit_fixture(f, act, -1);
    render_control_page();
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
    ble_mock_emit_fixture(f, act, -1);
    sync_flash_readout(f);
    sync_card_preview(f);
}

static void on_model_pwr_click(lv_event_t *e) {
    (void)e;
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    f->model_on = !f->model_on;
    ble_mock_emit_fixture(f, f->model_on ? "开启造型灯" : "关闭造型灯", -1);
    render_control_page();
}

static void on_slider_model_int_touch(lv_event_t *e) {
    lv_obj_t *track = lv_event_get_target(e);
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    uint8_t val = slider_value(e, f->model_int, 0, 100, 5, 1, false);
    if (val == f->model_int) return;
    f->model_int = val;
    if (val > 0 && !f->model_on) f->model_on = true;

    int32_t w = lv_obj_get_width(track) - 2;
    fill_width(e, s_fill_model_int, (val * w) / 100);
    if (s_val_model_int) {
        char buf[12];
        snprintf(buf, sizeof(buf), "%u%%", val);
        lv_label_set_text(s_val_model_int, buf);
    }
    char act[28];
    snprintf(act, sizeof(act), "造型灯亮度 %u%%", val);
    ble_mock_emit_fixture(f, act, 2 * FIXTURE_COUNT + 4);
}

static void on_flash_test_click(lv_event_t *e) {
    (void)e;
    fixture_t *f = &g_console.fixtures[g_console.selected_fixture_id];
    trigger_flash_burst();
    ble_mock_emit_flash_test(f);
    char msg[48];
    snprintf(msg, sizeof(msg), "已触发 AD200 (Grp %c) 引闪", (char)('A' + f->group_idx));
    ui_console_show_toast(msg);
}

// ============================================================================
// Helper: Build Horizontal Touch Slider Block
// ============================================================================
static lv_obj_t *create_slider_block(lv_obj_t *parent, const char *title, const char *val_text,
                                     int32_t track_h, lv_obj_t **out_val_lbl, lv_event_cb_t cb) {
    lv_obj_t *blk = lv_obj_create(parent);
    style_clean_box(blk);
    lv_obj_set_size(blk, SLIDER_W, 22 + 6 + track_h);
    lv_obj_set_flex_flow(blk, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(blk, 6, 0);

    lv_obj_t *hdr = lv_obj_create(blk);
    style_clean_box(hdr);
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

    return create_slider_track(blk, SLIDER_W, track_h, COL_BG_CARD, cb);
}

static lv_obj_t *create_fill_bar(lv_obj_t *track, int32_t width_px, int32_t height_px,
                                 lv_color_t fill_col, lv_color_t edge_col) {
    lv_obj_t *fill = lv_obj_create(track);
    style_clean_box(fill);
    lv_obj_set_pos(fill, 0, 0);
    lv_obj_set_size(fill, width_px, height_px);
    lv_obj_set_style_bg_color(fill, fill_col, 0);
    lv_obj_set_style_bg_opa(fill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(fill, 8, 0);
    lv_obj_set_style_border_width(fill, 3, 0);
    lv_obj_set_style_border_side(fill, LV_BORDER_SIDE_RIGHT, 0);
    lv_obj_set_style_border_color(fill, edge_col, 0);
    lv_obj_clear_flag(fill, LV_OBJ_FLAG_CLICKABLE);
    return fill;
}

static lv_obj_t *create_thumb_line(lv_obj_t *track, int32_t track_h, float ratio) {
    lv_obj_t *thumb = lv_obj_create(track);
    style_clean_box(thumb);
    lv_obj_set_size(thumb, 4, track_h - 8);
    lv_obj_set_y(thumb, 4);
    lv_obj_set_style_bg_color(thumb, COL_TEXT_MAIN, 0);
    lv_obj_set_style_bg_opa(thumb, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(thumb, 2, 0);
    lv_obj_set_style_border_width(thumb, 1, 0);
    lv_obj_set_style_border_color(thumb, lv_color_hex(0x111827), 0);
    lv_obj_clear_flag(thumb, LV_OBJ_FLAG_CLICKABLE);
    position_thumb_x(NULL, thumb, GRAD_W, ratio);
    return thumb;
}

static void open_scan_modal(void);

static void on_empty_scan_btn_click(lv_event_t *e) {
    (void)e;
    open_scan_modal();
}

static void render_empty_no_lights_page(void) {
    lv_obj_t *card = lv_obj_create(s_content);
    style_clean_box(card);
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
    style_clean_box(btn);
    lv_obj_set_size(btn, 210, 44);
    lv_obj_set_style_radius(btn, 10, 0);
    lv_obj_set_style_bg_color(btn, COL_AMBER, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(btn, on_empty_scan_btn_click, LV_EVENT_CLICKED, NULL);

    lv_obj_t *bl = lv_label_create(btn);
    lv_label_set_text(bl, "扫描添加蓝牙新灯");
    lv_obj_set_style_text_font(bl, &ui_font_14, 0);
    lv_obj_set_style_text_color(bl, COL_BG_SCREEN, 0);
    lv_obj_center(bl);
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

static const char *power_hint(const fixture_t *f) {
    if (f->proto != PROTO_GODOX_MESH || g_console.blackout) return NULL;
    if (f->power_source == GD_POWER_UNKNOWN) return UI_POWER_UNKNOWN;
    if (f->power_source == GD_POWER_LAST) return f->on ? UI_LAST_ON : UI_LAST_OFF;
    return NULL;
}

// ============================================================================
// Page 1: Render Control Page (240px left list + 560px right panel)
// ============================================================================
static void render_control_page(void) {
    clear_page_refs();
    lv_obj_clean(s_content);

    uint8_t paired_cnt = console_model_get_paired_count();
    if (paired_cnt == 0) {
        render_empty_no_lights_page();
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

    lv_obj_t *list = lv_obj_create(s_content);
    style_clean_box(list);
    s_ctrl_list = list;
    lv_obj_set_pos(list, 0, 0);
    lv_obj_set_size(list, 240, 436);
    lv_obj_set_style_bg_color(list, COL_BG_LIST, 0);
    lv_obj_set_style_bg_opa(list, LV_OPA_COVER, 0);
    configure_scroll_container(list, LV_DIR_VER, on_ctrl_list_scroll);

    lv_obj_t *list_box = lv_obj_create(list);
    style_clean_box(list_box);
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
        style_clean_box(card);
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
        lv_obj_set_style_transition(card, &s_feedback, 0);
        lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(card, on_card_click, LV_EVENT_CLICKED, (void *)(uintptr_t)f->id);

        // Left status color bar (sleek rounded indicator pill inside card border)
        lv_obj_t *bar = lv_obj_create(card);
        style_clean_box(bar);
        lv_obj_set_pos(bar, 3, 7);
        lv_obj_set_size(bar, 5, 62);
        lv_obj_set_style_radius(bar, 3, 0);
        lv_obj_set_style_bg_color(bar, online ? lv_color_hex(fixture_get_color24(f, false)) : COL_BORDER, 0);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
        lv_obj_clear_flag(bar, LV_OBJ_FLAG_CLICKABLE);
        s_card_bars[i] = bar;

        lv_obj_t *lbl_name = create_fixture_name_label(card, f, 151, &ui_font_14);
        lv_obj_set_pos(lbl_name, 13, 12);
        if (!online) lv_obj_set_style_text_color(lbl_name, COL_TEXT_DIM, 0);

        lv_obj_t *identity = lv_label_create(card);
        lv_label_set_text_fmt(identity, "%s · %s · %s", fixture_kind_label(f), f->proto_label, f->addr);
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
        style_clean_box(pwr);
        lv_obj_set_pos(pwr, 173, 18);
        lv_obj_set_size(pwr, 40, 40);
        lv_obj_set_style_bg_color(pwr, pwr_on ? COL_GREEN_DARK : COL_BG_BAR, 0);
        lv_obj_set_style_bg_opa(pwr, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(pwr, 8, 0);
        lv_obj_set_style_border_width(pwr, 1, 0);
        lv_obj_set_style_border_color(pwr, pwr_on ? COL_GREEN : COL_BORDER, 0);
        lv_obj_add_flag(pwr, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(pwr, on_fixture_pwr_click, LV_EVENT_CLICKED, (void *)(uintptr_t)f->id);

        lv_obj_t *pwr_ico = lv_label_create(pwr);
        lv_label_set_text(pwr_ico, LV_SYMBOL_POWER);
        lv_obj_set_style_text_font(pwr_ico, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(pwr_ico, pwr_on ? COL_GREEN : COL_TEXT_DIM, 0);
        lv_obj_center(pwr_ico);
    }

    if (has_add) {
        lv_obj_t *add_card = lv_obj_create(list_box);
        style_clean_box(add_card);
        lv_obj_set_size(add_card, 223, 44);
        lv_obj_set_style_bg_color(add_card, COL_BG_BAR, 0);
        lv_obj_set_style_bg_opa(add_card, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(add_card, 10, 0);
        lv_obj_set_style_border_width(add_card, 1, 0);
        lv_obj_set_style_border_color(add_card, lv_color_hex(0x2D3546), 0);
        lv_obj_add_flag(add_card, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(add_card, on_empty_scan_btn_click, LV_EVENT_CLICKED, NULL);

        lv_obj_t *al = lv_label_create(add_card);
        lv_label_set_text(al, "+ 添加蓝牙新灯");
        lv_obj_set_style_text_font(al, &ui_font_14, 0);
        lv_obj_set_style_text_color(al, COL_TEXT_MUTED, 0);
        lv_obj_center(al);
    }

    if (content_h > 436) {
        lv_obj_t *snap = lv_obj_create(list);
        style_clean_box(snap);
        lv_obj_set_pos(snap, 0, 0);
        lv_obj_set_size(snap, 240, content_h);
        lv_obj_set_style_bg_opa(snap, LV_OPA_COVER, 0);
        lv_obj_set_clickable(snap, false);
        lv_obj_set_hidden(snap, true);
        scroll_cache_attach(list, list_box, snap);
    }

    if (s_ctrl_list_scroll_y > 0) {
        lv_obj_update_layout(list);
        lv_obj_scroll_to_y(list, s_ctrl_list_scroll_y, LV_ANIM_OFF);
        s_ctrl_list_scroll_y = lv_obj_get_scroll_y(list);
    }

    // --- Right Control Panel (560 x 436) ---
    s_control_panel = lv_obj_create(s_content);
    style_clean_box(s_control_panel);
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
    style_clean_box(phdr);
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
    style_clean_box(body);
    lv_obj_set_pos(body, 0, 50);
    lv_obj_set_size(body, 560, 386);
    lv_obj_set_style_pad_hor(body, 18, 0);
    lv_obj_set_style_pad_ver(body, 14, 0);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(body, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    if (sel->type == FIXTURE_TYPE_FLASH) {
        // --- Flash Header: M / TTL / Multi + A B C D ---
        lv_obj_t *mg = lv_obj_create(phdr);
        style_clean_box(mg);
        lv_obj_set_size(mg, LV_SIZE_CONTENT, 34);
        lv_obj_set_flex_flow(mg, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(mg, 6, 0);

        static const char *fmodes[3] = {"M", "TTL", "Multi"};
        for (int m = 0; m < 3; m++) {
            bool act = ((int)sel->flash_mode == m);
            lv_obj_t *btn = lv_obj_create(mg);
            style_clean_box(btn);
            lv_obj_set_size(btn, LV_SIZE_CONTENT, 34);
            lv_obj_set_style_pad_hor(btn, 16, 0);
            lv_obj_set_style_radius(btn, 8, 0);
            lv_obj_set_style_bg_color(btn, act ? COL_AMBER : COL_BG_CARD, 0);
            lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(btn, 1, 0);
            lv_obj_set_style_border_color(btn, act ? COL_AMBER : COL_BORDER, 0);
            lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(btn, on_flash_mode_click, LV_EVENT_CLICKED, (void *)(uintptr_t)m);

            lv_obj_t *l = lv_label_create(btn);
            lv_label_set_text(l, fmodes[m]);
            lv_obj_set_style_text_font(l, &ui_font_14, 0);
            lv_obj_set_style_text_color(l, act ? COL_BG_SCREEN : COL_TEXT_MUTED, 0);
            lv_obj_center(l);
        }

        lv_obj_t *gg = lv_obj_create(phdr);
        style_clean_box(gg);
        lv_obj_set_size(gg, LV_SIZE_CONTENT, 34);
        lv_obj_set_flex_flow(gg, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(gg, 5, 0);

        for (int g = 0; g < 4; g++) {
            bool act = (sel->group_idx == g);
            lv_obj_t *btn = lv_obj_create(gg);
            style_clean_box(btn);
            lv_obj_set_size(btn, 34, 34);
            lv_obj_set_style_radius(btn, 7, 0);
            lv_obj_set_style_bg_color(btn, act ? COL_BG_ELEVATED : COL_BG_CARD, 0);
            lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(btn, 1, 0);
            lv_obj_set_style_border_color(btn, act ? COL_AMBER : COL_BORDER, 0);
            lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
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
        style_clean_box(pbox);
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
        style_clean_box(b_minus);
        lv_obj_set_size(b_minus, 96, 96);
        lv_obj_set_style_radius(b_minus, 14, 0);
        lv_obj_set_style_bg_color(b_minus, COL_BG_ELEVATED, 0);
        lv_obj_set_style_bg_opa(b_minus, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(b_minus, 1, 0);
        lv_obj_set_style_border_color(b_minus, lv_color_hex(0x374151), 0);
        lv_obj_add_flag(b_minus, LV_OBJ_FLAG_CLICKABLE);
        bind_step_button(b_minus, on_flash_step, -1);

        lv_obj_t *lm = lv_label_create(b_minus);
        lv_label_set_text(lm, "-");
        lv_obj_set_style_text_font(lm, &ui_font_48, 0);
        lv_obj_set_style_text_color(lm, COL_TEXT_MAIN, 0);
        lv_obj_center(lm);

        // Center Readout
        lv_obj_t *ro = lv_obj_create(pbox);
        style_clean_box(ro);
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
        style_clean_box(b_plus);
        lv_obj_set_size(b_plus, 96, 96);
        lv_obj_set_style_radius(b_plus, 14, 0);
        lv_obj_set_style_bg_color(b_plus, COL_BG_ELEVATED, 0);
        lv_obj_set_style_bg_opa(b_plus, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(b_plus, 1, 0);
        lv_obj_set_style_border_color(b_plus, lv_color_hex(0x374151), 0);
        lv_obj_add_flag(b_plus, LV_OBJ_FLAG_CLICKABLE);
        bind_step_button(b_plus, on_flash_step, +1);

        lv_obj_t *lp = lv_label_create(b_plus);
        lv_label_set_text(lp, "+");
        lv_obj_set_style_text_font(lp, &ui_font_48, 0);
        lv_obj_set_style_text_color(lp, COL_TEXT_MAIN, 0);
        lv_obj_center(lp);

        // --- Bottom Row: Modeling Lamp (296px) + TEST Button (216px) ---
        lv_obj_t *brow = lv_obj_create(body);
        style_clean_box(brow);
        lv_obj_set_size(brow, 524, 120);
        lv_obj_set_flex_flow(brow, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(brow, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

        lv_obj_t *mbox = lv_obj_create(brow);
        style_clean_box(mbox);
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
        style_clean_box(mhdr);
        lv_obj_set_size(mhdr, 270, 30);
        lv_obj_set_flex_flow(mhdr, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(mhdr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

        lv_obj_t *mlbl = lv_label_create(mhdr);
        lv_label_set_text(mlbl, "LED 造型灯");
        lv_obj_set_style_text_font(mlbl, &ui_font_14, 0);
        lv_obj_set_style_text_color(mlbl, COL_TEXT_MAIN, 0);

        lv_obj_t *mpwr = lv_obj_create(mhdr);
        style_clean_box(mpwr);
        lv_obj_set_size(mpwr, 54, 28);
        lv_obj_set_style_radius(mpwr, 6, 0);
        lv_obj_set_style_bg_color(mpwr, sel->model_on ? COL_GREEN_DARK : COL_BG_BAR, 0);
        lv_obj_set_style_bg_opa(mpwr, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(mpwr, 1, 0);
        lv_obj_set_style_border_color(mpwr, sel->model_on ? COL_GREEN : COL_BORDER, 0);
        lv_obj_add_flag(mpwr, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(mpwr, on_model_pwr_click, LV_EVENT_CLICKED, NULL);

        lv_obj_t *mpwr_l = lv_label_create(mpwr);
        lv_label_set_text(mpwr_l, sel->model_on ? "开启" : "关闭");
        lv_obj_set_style_text_font(mpwr_l, &ui_font_12, 0);
        lv_obj_set_style_text_color(mpwr_l, sel->model_on ? COL_GREEN : COL_TEXT_MUTED, 0);
        lv_obj_center(mpwr_l);

        lv_obj_t *msl = create_slider_track(mbox, 270, 44, COL_BG_BAR, on_slider_model_int_touch);
        s_fill_model_int = create_fill_bar(msl, (sel->model_int * (TRACK_W(270) - 2)) / 100, 42, COL_AMBER_DIM, COL_AMBER);

        char mbuf[12];
        snprintf(mbuf, sizeof(mbuf), "%u%%", sel->model_int);
        s_val_model_int = lv_label_create(msl);
        lv_label_set_text(s_val_model_int, mbuf);
        lv_obj_set_style_text_font(s_val_model_int, &ui_font_14, 0);
        lv_obj_set_style_text_color(s_val_model_int, COL_TEXT_MAIN, 0);
        lv_obj_align(s_val_model_int, LV_ALIGN_RIGHT_MID, -10, 0);

        // TEST Flash Button
        lv_obj_t *btest = lv_obj_create(brow);
        style_clean_box(btest);
        lv_obj_set_size(btest, 216, 120);
        lv_obj_set_style_radius(btest, 12, 0);
        lv_obj_set_style_bg_color(btest, COL_AMBER, 0);
        lv_obj_set_style_bg_opa(btest, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(btest, 1, 0);
        lv_obj_set_style_border_color(btest, lv_color_hex(0xFFB74D), 0);
        lv_obj_set_flex_flow(btest, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(btest, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(btest, 6, 0);
        lv_obj_add_flag(btest, LV_OBJ_FLAG_CLICKABLE);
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
    style_clean_box(mg);
    lv_obj_set_size(mg, LV_SIZE_CONTENT, 34);
    lv_obj_set_flex_flow(mg, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(mg, 6, 0);

    static const light_mode_t morder[4] = {LIGHT_MODE_CCT, LIGHT_MODE_HSI, LIGHT_MODE_WHEEL, LIGHT_MODE_FX};
    static const char *mnames[4] = {"CCT", "HSI", "色轮", "FX"};
    for (int i = 0; i < 4; i++) {
        light_mode_t m = morder[i];
        if ((sel->proto == PROTO_GODOX_MESH || fixture_uses_nanlite(sel)) && m == LIGHT_MODE_FX) continue;
        if (!supports_color && (m == LIGHT_MODE_HSI || m == LIGHT_MODE_WHEEL)) continue;
        bool act = (sel->mode == m);
        lv_obj_t *btn = lv_obj_create(mg);
        style_clean_box(btn);
        lv_obj_set_size(btn, LV_SIZE_CONTENT, 34);
        lv_obj_set_style_pad_hor(btn, 14, 0);
        lv_obj_set_style_radius(btn, 8, 0);
        lv_obj_set_style_bg_color(btn, act ? COL_AMBER : COL_BG_CARD, 0);
        lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(btn, 1, 0);
        lv_obj_set_style_border_color(btn, act ? COL_AMBER : COL_BORDER, 0);
        lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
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
    style_clean_box(rg);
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
    style_clean_box(bpwr);
    lv_obj_set_size(bpwr, 108, 34);
    lv_obj_set_style_radius(bpwr, 8, 0);
    lv_obj_set_style_bg_color(bpwr, pwr_on ? COL_GREEN_DARK : COL_BG_CARD, 0);
    lv_obj_set_style_bg_opa(bpwr, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(bpwr, 1, 0);
    lv_obj_set_style_border_color(bpwr, pwr_on ? COL_GREEN : COL_BORDER, 0);
    lv_obj_add_flag(bpwr, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(bpwr, on_fixture_pwr_click, LV_EVENT_CLICKED, (void *)(uintptr_t)sel->id);

    lv_obj_t *bpwr_l = lv_label_create(bpwr);
    const char *hint = power_hint(sel);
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
        lv_obj_t *tr_int = create_slider_block(body, "亮度 Intensity", int_buf, 52, &s_val_int, on_slider_int_touch);
        s_fill_int = create_fill_bar(tr_int, (sel->intensity * (GRAD_W - 2)) / 100, 50, COL_AMBER_DIM, COL_AMBER);

        // 2. CCT gradient slider (omitted for fixed-CCT daylight fixtures)
        const amaran_profile_t *profile = fixture_profile(sel);
        if (profile->max_k > profile->min_k && !(fixture_uses_nanlite(sel) && !sel->nanlite_model)) {
            char cct_buf[16];
            snprintf(cct_buf, sizeof(cct_buf), "%uK", sel->cct);
            update_cct_gradient(profile);
            char range[48];
            snprintf(range, sizeof(range), UI_CCT_RANGE, profile->min_k, profile->max_k);
            lv_obj_t *tr_cct = create_slider_block(body, range, cct_buf, 52, &s_val_cct, on_slider_cct_touch);
            lv_obj_set_style_bg_opa(tr_cct, LV_OPA_TRANSP, 0);
            lv_obj_set_style_border_width(tr_cct, 0, 0);
            if (s_tex_cct) {
                lv_obj_t *img = lv_image_create(tr_cct);
                lv_image_set_src(img, &s_img_cct);
                lv_obj_set_pos(img, 0, 0);
                lv_obj_clear_flag(img, LV_OBJ_FLAG_CLICKABLE);
            }
            float cct_r = (float)(sel->cct - profile->min_k) / (profile->max_k - profile->min_k);
            s_thumb_cct = create_thumb_line(tr_cct, 52, cct_r);
        }

        if (fixture_gm_scale(sel) != GM_NONE) {
            char gm_buf[24];
            format_gm(sel, gm_buf, sizeof(gm_buf));

            lv_obj_t *tr_gm = create_slider_block(body, "绿 / 洋红偏移 (G/M)", gm_buf, 44, &s_val_gm, on_slider_gm_touch);
            lv_obj_set_style_bg_opa(tr_gm, LV_OPA_TRANSP, 0);
            lv_obj_set_style_border_width(tr_gm, 0, 0);
            if (s_tex_gm) {
                lv_obj_t *img = lv_image_create(tr_gm);
                lv_image_set_src(img, &s_img_gm);
                lv_obj_set_pos(img, 0, 0);
                lv_obj_clear_flag(img, LV_OBJ_FLAG_CLICKABLE);
            }
            int limit = fixture_ui_gm_limit(sel);
            s_thumb_gm = create_thumb_line(tr_gm, 44, limit ? (float)(sel->gm + limit) / (2 * limit) : 0.5f);
        }
    } else if (sel->mode == LIGHT_MODE_HSI) {
        // 1. Hue Rainbow
        char hue_buf[16];
        snprintf(hue_buf, sizeof(hue_buf), "%u°", sel->hue);
        lv_obj_t *tr_hue = create_slider_block(body, "色相 Hue (0° - 360°)", hue_buf, 52, &s_val_hue, on_slider_hue_touch);
        lv_obj_set_style_bg_opa(tr_hue, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(tr_hue, 0, 0);
        if (s_tex_hue) {
            lv_obj_t *img = lv_image_create(tr_hue);
            lv_image_set_src(img, &s_img_hue);
            lv_obj_set_pos(img, 0, 0);
            lv_obj_clear_flag(img, LV_OBJ_FLAG_CLICKABLE);
        }
        s_thumb_hue = create_thumb_line(tr_hue, 52, (float)sel->hue / 360.0f);

        // 2. Saturation
        char sat_buf[16];
        snprintf(sat_buf, sizeof(sat_buf), "%u%%", sel->sat);
        lv_obj_t *tr_sat = create_slider_block(body, "饱和度 Saturation", sat_buf, 52, &s_val_sat, on_slider_sat_touch);
        lv_color_t sat_col = lv_color_hex(hsl_to_rgb24(sel->hue, 85, 45));
        s_fill_sat = create_fill_bar(tr_sat, (sel->sat * (GRAD_W - 2)) / 100, 50, sat_col, COL_TEXT_MAIN);

        // 3. Intensity
        lv_obj_t *tr_int = create_slider_block(body, "亮度 Intensity", int_buf, 52, &s_val_int, on_slider_int_touch);
        s_fill_int = create_fill_bar(tr_int, (sel->intensity * (GRAD_W - 2)) / 100, 50, COL_AMBER_DIM, COL_AMBER);

        // 4. 6 Gel Swatches
        lv_obj_t *grow = lv_obj_create(body);
        style_clean_box(grow);
        lv_obj_set_size(grow, 524, 44);
        lv_obj_set_flex_flow(grow, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(grow, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

        for (int i = 0; i < GEL_COUNT; i++) {
            lv_obj_t *gb = lv_obj_create(grow);
            style_clean_box(gb);
            lv_obj_set_size(gb, 80, 44);
            lv_obj_set_style_radius(gb, 8, 0);
            lv_obj_set_style_bg_color(gb, lv_color_hex(k_gel_swatches[i].hex_rgb), 0);
            lv_obj_set_style_bg_opa(gb, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(gb, 1, 0);
            lv_obj_set_style_border_color(gb, lv_color_hex(0x4B5563), 0);
            lv_obj_add_flag(gb, LV_OBJ_FLAG_CLICKABLE);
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
        style_clean_box(wlayout);
        lv_obj_set_size(wlayout, 524, 358);
        lv_obj_set_flex_flow(wlayout, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(wlayout, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

        // Left: 296x296 Interactive Circular HSV Color Wheel
        lv_obj_t *wbox = lv_obj_create(wlayout);
        style_clean_box(wbox);
        lv_obj_set_size(wbox, WHEEL_SIZE, WHEEL_SIZE);
        lv_obj_add_flag(wbox, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(wbox, on_wheel_touch, LV_EVENT_PRESSED, NULL);
        lv_obj_add_event_cb(wbox, on_wheel_touch, LV_EVENT_PRESSING, NULL);

        if (s_tex_wheel) {
            lv_obj_t *wimg = lv_image_create(wbox);
            lv_image_set_src(wimg, &s_img_wheel);
            lv_obj_set_pos(wimg, 0, 0);
            lv_obj_clear_flag(wimg, LV_OBJ_FLAG_CLICKABLE);
        }

        // Draggable reticle ring
        s_wheel_cursor = lv_obj_create(wbox);
        style_clean_box(s_wheel_cursor);
        lv_obj_set_size(s_wheel_cursor, 24, 24);
        lv_obj_set_style_radius(s_wheel_cursor, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(s_wheel_cursor, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(s_wheel_cursor, 3, 0);
        lv_obj_set_style_border_color(s_wheel_cursor, COL_TEXT_MAIN, 0);
        lv_obj_set_style_outline_width(s_wheel_cursor, 2, 0);
        lv_obj_set_style_outline_color(s_wheel_cursor, COL_BG_SCREEN, 0);
        lv_obj_clear_flag(s_wheel_cursor, LV_OBJ_FLAG_CLICKABLE);
        position_wheel_cursor(sel->hue, sel->sat);

        // Right Column (212 x 330): Live Swatch + H/S Readouts + INT Slider + 3x2 Quick Gels
        lv_obj_t *rcol = lv_obj_create(wlayout);
        style_clean_box(rcol);
        lv_obj_set_size(rcol, 212, 332);
        lv_obj_set_flex_flow(rcol, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(rcol, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

        // 1. Live Color Swatch
        s_wheel_swatch = lv_obj_create(rcol);
        style_clean_box(s_wheel_swatch);
        lv_obj_set_size(s_wheel_swatch, 212, 50);
        lv_obj_set_style_radius(s_wheel_swatch, 10, 0);
        lv_obj_set_style_bg_color(s_wheel_swatch, lv_color_hex(hsv_to_rgb24(sel->hue, sel->sat, 100)), 0);
        lv_obj_set_style_bg_opa(s_wheel_swatch, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(s_wheel_swatch, 1, 0);
        lv_obj_set_style_border_color(s_wheel_swatch, lv_color_hex(0x4B5563), 0);

        // 2. H & S Bordered Readout Pills
        lv_obj_t *hsrow = lv_obj_create(rcol);
        style_clean_box(hsrow);
        lv_obj_set_size(hsrow, 212, 42);
        lv_obj_set_flex_flow(hsrow, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(hsrow, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

        lv_obj_t *hpill = lv_obj_create(hsrow);
        style_clean_box(hpill);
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
        style_clean_box(spill);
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
        style_clean_box(iblk);
        lv_obj_set_size(iblk, 212, 76);
        lv_obj_set_flex_flow(iblk, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(iblk, 6, 0);

        lv_obj_t *ihdr = lv_obj_create(iblk);
        style_clean_box(ihdr);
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

        lv_obj_t *tr_wint = create_slider_track(iblk, 212, 48, COL_BG_CARD, on_slider_int_touch);
        s_fill_int = create_fill_bar(tr_wint, (sel->intensity * (TRACK_W(212) - 2)) / 100, 46, COL_AMBER_DIM, COL_AMBER);

        // 4. 3x2 Quick Gel Swatches
        lv_obj_t *ggrid = lv_obj_create(rcol);
        style_clean_box(ggrid);
        lv_obj_set_size(ggrid, 212, 104);
        lv_obj_set_flex_flow(ggrid, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_set_flex_align(ggrid, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_SPACE_BETWEEN);
        lv_obj_set_style_pad_row(ggrid, 8, 0);
        lv_obj_set_style_pad_column(ggrid, 7, 0);

        for (int i = 0; i < GEL_COUNT; i++) {
            lv_obj_t *gb = lv_obj_create(ggrid);
            style_clean_box(gb);
            lv_obj_set_size(gb, 66, 48);
            lv_obj_set_style_radius(gb, 8, 0);
            lv_obj_set_style_bg_color(gb, lv_color_hex(k_gel_swatches[i].hex_rgb), 0);
            lv_obj_set_style_bg_opa(gb, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(gb, 1, 0);
            lv_obj_set_style_border_color(gb, lv_color_hex(0x4B5563), 0);
            lv_obj_add_flag(gb, LV_OBJ_FLAG_CLICKABLE);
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
        style_clean_box(grid);
        lv_obj_set_size(grid, 524, 174);
        lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_SPACE_BETWEEN);
        lv_obj_set_style_pad_row(grid, 10, 0);
        lv_obj_set_style_pad_column(grid, 10, 0);

        for (int i = 0; i < FX_COUNT; i++) {
            bool act = (sel->fx == i);
            lv_obj_t *fc = lv_obj_create(grid);
            style_clean_box(fc);
            lv_obj_set_size(fc, 168, 82);
            lv_obj_set_style_radius(fc, 10, 0);
            lv_obj_set_style_bg_color(fc, act ? COL_AMBER_DARK : COL_BG_CARD, 0);
            lv_obj_set_style_bg_opa(fc, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(fc, 1, 0);
            lv_obj_set_style_border_color(fc, act ? COL_AMBER : COL_BORDER, 0);
            lv_obj_set_flex_flow(fc, LV_FLEX_FLOW_COLUMN);
            lv_obj_set_flex_align(fc, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
            lv_obj_set_style_pad_row(fc, 6, 0);
            lv_obj_add_flag(fc, LV_OBJ_FLAG_CLICKABLE);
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
        lv_obj_t *tr_sp = create_slider_block(body, "特效频率 / 速度 (1 - 10)", sp_buf, 46, &s_val_fxspd, on_slider_fxspd_touch);
        s_fill_fxspd = create_fill_bar(tr_sp, ((sel->fx_speed - 1) * (GRAD_W - 2)) / 9, 44, COL_PURPLE_DIM, COL_PURPLE);

        lv_obj_t *tr_int = create_slider_block(body, "亮度 Intensity", int_buf, 44, &s_val_int, on_slider_int_touch);
        s_fill_int = create_fill_bar(tr_int, (sel->intensity * (GRAD_W - 2)) / 100, 42, COL_AMBER_DIM, COL_AMBER);
    }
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
            fill_height(e, s_mix_eff[i], (eff * FADER_H) / 100);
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
            lv_obj_add_flag(track, LV_OBJ_FLAG_SCROLL_CHAIN_HOR);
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
                    lv_obj_clear_flag(track, LV_OBJ_FLAG_SCROLL_CHAIN_HOR);
                } else {
                    return;
                }
            }
        } else if (code == LV_EVENT_RELEASED) {
            lv_obj_add_flag(track, LV_OBJ_FLAG_SCROLL_CHAIN_HOR);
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
        uint8_t val = slider_value(e, f->power_idx, 0, AD200_STEP_COUNT - 1, 1, 1, true);
        if (val == f->power_idx) return;
        f->power_idx = val;
        float snapped = (float)val / (float)(AD200_STEP_COUNT - 1);
        if (s_mix_val[fid]) lv_label_set_text(s_mix_val[fid], k_ad200_steps[val].main_str);
        fill_height(e, s_mix_fill[fid], (int32_t)lroundf(snapped * FADER_H));
        if (s_mix_cap[fid]) position_cap_y(e, s_mix_cap[fid], FADER_H, snapped);
        char act[32];
        snprintf(act, sizeof(act), "推子台功率 %s%s", k_ad200_steps[val].main_str, k_ad200_steps[val].sub_str);
        ble_mock_emit_fixture(f, act, fid);
    } else {
        uint8_t val = slider_value(e, f->intensity, 0, 100, 1, 1, true);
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
        fill_height(e, s_mix_fill[fid], (int32_t)((val * FADER_H) / 100));
        fill_height(e, s_mix_eff[fid], (int32_t)((eff * FADER_H) / 100));
        if (s_mix_cap[fid]) position_cap_y(e, s_mix_cap[fid], FADER_H, snapped);
        char act[36];
        snprintf(act, sizeof(act), "推子台亮度 %u%% (实出 %u%%)", val, eff);
        ble_mock_emit_fixture(f, act, fid);
    }
    if (s_mixer_strips && s_scroll_cache.scroller == s_mixer_strips) {
        scroll_cache_invalidate();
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
    render_mixer_page();
}

static void on_master_fader_touch(lv_event_t *e) {
    uint8_t val = slider_value(e, g_console.master_dimmer, 0, 100, 1, 1, true);
    if (val == g_console.master_dimmer) return;
    g_console.master_dimmer = val;

    if (s_mix_master_val) {
        char mb[12];
        snprintf(mb, sizeof(mb), "%u%%", val);
        lv_label_set_text(s_mix_master_val, mb);
    }
    fill_height(e, s_mix_master_fill, (val * FADER_H) / 100);
    if (s_mix_master_cap) position_cap_y(e, s_mix_master_cap, FADER_H, (float)val / 100.0f);

    bool act = (val < 100);
    if (s_mix_reset_btn) {
        lv_obj_set_style_bg_color(s_mix_reset_btn, act ? COL_AMBER : COL_BG_BAR, 0);
        lv_obj_set_style_border_color(s_mix_reset_btn, act ? lv_color_hex(0xFFB74D) : COL_BORDER, 0);
    }
    if (s_mix_reset_lbl) {
        lv_obj_set_style_text_color(s_mix_reset_lbl, act ? COL_BG_SCREEN : COL_TEXT_DIM, 0);
    }

    update_header_ui();
    sync_all_mixer_eff_ui(e);
    if (s_mixer_strips && s_scroll_cache.scroller == s_mixer_strips) {
        scroll_cache_invalidate();
    }
    ble_mock_emit_master(val, false);
}

static void on_master_reset_click(lv_event_t *e) {
    (void)e;
    if (g_console.master_dimmer == 100) return;
    g_console.master_dimmer = 100;
    ble_mock_emit_master(100, true);
    ui_console_show_toast("总推子已复位至 100%");
    update_header_ui();
    render_mixer_page();
}

static lv_obj_t *create_fader_cap(lv_obj_t *track, lv_color_t bg, lv_color_t border, float ratio) {
    lv_obj_t *cap = lv_obj_create(track);
    style_clean_box(cap);
    lv_obj_set_size(cap, 44, 16);
    lv_obj_set_x(cap, 4);
    lv_obj_set_style_bg_color(cap, bg, 0);
    lv_obj_set_style_bg_opa(cap, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(cap, 4, 0);
    lv_obj_set_style_border_width(cap, 1, 0);
    lv_obj_set_style_border_color(cap, border, 0);
    lv_obj_clear_flag(cap, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *line = lv_obj_create(cap);
    style_clean_box(line);
    lv_obj_set_size(line, 24, 2);
    lv_obj_set_style_bg_color(line, lv_color_hex(0x1F2937), 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    lv_obj_center(line);
    lv_obj_clear_flag(line, LV_OBJ_FLAG_CLICKABLE);

    position_cap_y(NULL, cap, FADER_H, ratio);
    return cap;
}

static void create_fader_steps(lv_obj_t *strip, lv_obj_t *track) {
    lv_obj_t *row = create_step_row(strip, 106, 44);
    create_step_button(row, track, -1, 44);
    create_step_button(row, track, 1, 44);
}

static void render_mixer_page(void) {
    clear_page_refs();
    lv_obj_clean(s_content);

    fixture_list_t fixtures = console_model_fixture_list();
    if (fixtures.count == 0) {
        render_empty_no_lights_page();
        return;
    }

    bool scaled = (g_console.master_dimmer < 100);
    int32_t content_w = 16 + fixtures.count * 118 +
                        (fixtures.count > 1 ? (fixtures.count - 1) * 6 : 0);
    if (content_w < 644) content_w = 644;

    // Horizontally scrollable channel strip container (left of amber divider at x=648)
    lv_obj_t *strips = lv_obj_create(s_content);
    style_clean_box(strips);
    s_mixer_strips = strips;
    lv_obj_set_pos(strips, 0, 0);
    lv_obj_set_size(strips, 644, 436);
    lv_obj_set_style_bg_color(strips, COL_BG_SCREEN, 0);
    lv_obj_set_style_bg_opa(strips, LV_OPA_COVER, 0);
    configure_scroll_container(strips, LV_DIR_HOR, on_mixer_strips_scroll);

    lv_obj_t *live_row = lv_obj_create(strips);
    style_clean_box(live_row);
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
        style_clean_box(strip);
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
        style_clean_box(top);
        lv_obj_set_size(top, 106, 66);
        lv_obj_set_flex_flow(top, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(top, 3, 0);

        lv_obj_t *nl = create_fixture_name_label(top, f, 106, &ui_font_12);
        lv_label_set_long_mode(nl, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(nl, LV_TEXT_ALIGN_CENTER, 0);
        if (!online) lv_obj_set_style_text_color(nl, COL_TEXT_DIM, 0);

        lv_obj_t *nrow = lv_obj_create(top);
        style_clean_box(nrow);
        lv_obj_set_size(nrow, 106, ui_font_16.line_height);
        lv_obj_set_flex_flow(nrow, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(nrow, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(nrow, 4, 0);

        lv_obj_t *dot = lv_obj_create(nrow);
        style_clean_box(dot);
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
        style_clean_box(tr);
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
        style_clean_box(bf);
        lv_obj_set_size(bf, 52, (int32_t)lroundf(ratio * FADER_H));
        lv_obj_align(bf, LV_ALIGN_BOTTOM_LEFT, 0, 0);
        lv_obj_set_style_radius(bf, 8, 0);
        lv_obj_set_style_bg_color(bf, !online ? COL_BG_ELEVATED :
                                  is_flash ? COL_AMBER_DIM : lv_color_hex(0x282C36), 0);
        lv_obj_set_style_bg_opa(bf, LV_OPA_COVER, 0);
        lv_obj_clear_flag(bf, LV_OBJ_FLAG_CLICKABLE);
        s_mix_fill[i] = bf;

        if (online && !is_flash) {
            // Pre-blend 150/255 over #282C36 so the effective fill draws opaque without alpha blending.
            uint32_t c24 = fixture_get_color24(f, false);
            uint32_t er = (((c24 >> 16) & 0xFF) * 150u + 0x28u * 105u) / 255u;
            uint32_t eg = (((c24 >> 8)  & 0xFF) * 150u + 0x2Cu * 105u) / 255u;
            uint32_t eb = ((c24         & 0xFF) * 150u + 0x36u * 105u) / 255u;
            lv_obj_t *ef = lv_obj_create(tr);
            style_clean_box(ef);
            lv_obj_set_size(ef, 52, (eff * FADER_H) / 100);
            lv_obj_align(ef, LV_ALIGN_BOTTOM_LEFT, 0, 0);
            lv_obj_set_style_radius(ef, 8, 0);
            lv_obj_set_style_bg_color(ef, lv_color_hex((er << 16) | (eg << 8) | eb), 0);
            lv_obj_set_style_bg_opa(ef, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(ef, 2, 0);
            lv_obj_set_style_border_side(ef, LV_BORDER_SIDE_TOP, 0);
            lv_obj_set_style_border_color(ef, dot_col, 0);
            lv_obj_clear_flag(ef, LV_OBJ_FLAG_CLICKABLE);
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
        style_clean_box(btn);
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
        const char *hint = power_hint(f);
        lv_label_set_text(bl, !online ? UI_OFFLINE :
                          hint && f->power_source == GD_POWER_UNKNOWN ? UI_MIX_UNKNOWN :
                          hint ? hint : pwr_on ? UI_MIX_ON : UI_MIX_MUTE);
        lv_obj_set_style_text_font(bl, &ui_font_14, 0);
        lv_obj_set_style_text_color(bl, pwr_on ? COL_GREEN : COL_TEXT_DIM, 0);
        lv_obj_center(bl);
    }

    if (content_w > 644) {
        lv_obj_t *snap = lv_obj_create(strips);
        style_clean_box(snap);
        lv_obj_set_pos(snap, 0, 0);
        lv_obj_set_size(snap, content_w, 436);
        lv_obj_set_style_bg_opa(snap, LV_OPA_COVER, 0);
        lv_obj_set_clickable(snap, false);
        lv_obj_set_hidden(snap, true);
        scroll_cache_attach(strips, live_row, snap);
    }

    if (s_mixer_scroll_x > 0) {
        lv_obj_update_layout(strips);
        lv_obj_scroll_to_x(strips, s_mixer_scroll_x, LV_ANIM_OFF);
        s_mixer_scroll_x = lv_obj_get_scroll_x(strips);
    }

    // Vertical Amber Divider
    lv_obj_t *div = lv_obj_create(s_content);
    style_clean_box(div);
    lv_obj_set_pos(div, 648, 18);
    lv_obj_set_size(div, 2, 400);
    lv_obj_set_style_bg_color(div, lv_color_hex(0x784A10), 0);
    lv_obj_set_style_bg_opa(div, LV_OPA_COVER, 0);

    // Master Fader Strip (x=660, w=130, h=416)
    lv_obj_t *mstrip = lv_obj_create(s_content);
    style_clean_box(mstrip);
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
    style_clean_box(mtop);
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
    style_clean_box(mtr);
    lv_obj_set_size(mtr, 54, FADER_H + 2);
    lv_obj_set_style_bg_color(mtr, COL_BG_TRACK, 0);
    lv_obj_set_style_bg_opa(mtr, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(mtr, 10, 0);
    lv_obj_set_style_border_width(mtr, 1, 0);
    lv_obj_set_style_border_color(mtr, lv_color_hex(0x9A5B0C), 0);
    lv_obj_add_flag(mtr, LV_OBJ_FLAG_CLICKABLE);
    bind_slider(mtr, on_master_fader_touch, NULL);

    s_mix_master_fill = lv_obj_create(mtr);
    style_clean_box(s_mix_master_fill);
    lv_obj_set_size(s_mix_master_fill, 52, (g_console.master_dimmer * FADER_H) / 100);
    lv_obj_align(s_mix_master_fill, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_radius(s_mix_master_fill, 8, 0);
    lv_obj_set_style_bg_color(s_mix_master_fill, COL_AMBER_DIM, 0);
    lv_obj_set_style_bg_opa(s_mix_master_fill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_mix_master_fill, 2, 0);
    lv_obj_set_style_border_side(s_mix_master_fill, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_color(s_mix_master_fill, COL_AMBER, 0);
    lv_obj_clear_flag(s_mix_master_fill, LV_OBJ_FLAG_CLICKABLE);

    s_mix_master_cap = create_fader_cap(mtr, COL_AMBER, lv_color_hex(0xFFF7ED), (float)g_console.master_dimmer / 100.0f);

    create_fader_steps(mstrip, mtr);

    s_mix_reset_btn = lv_obj_create(mstrip);
    style_clean_box(s_mix_reset_btn);
    lv_obj_set_size(s_mix_reset_btn, 110, 36);
    lv_obj_set_style_radius(s_mix_reset_btn, 8, 0);
    lv_obj_set_style_bg_color(s_mix_reset_btn, scaled ? COL_AMBER : COL_BG_BAR, 0);
    lv_obj_set_style_bg_opa(s_mix_reset_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_mix_reset_btn, 1, 0);
    lv_obj_set_style_border_color(s_mix_reset_btn, scaled ? lv_color_hex(0xFFB74D) : COL_BORDER, 0);
    lv_obj_add_flag(s_mix_reset_btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_mix_reset_btn, on_master_reset_click, LV_EVENT_CLICKED, NULL);

    s_mix_reset_lbl = lv_label_create(s_mix_reset_btn);
    lv_label_set_text(s_mix_reset_lbl, "100% 复位");
    lv_obj_set_style_text_font(s_mix_reset_lbl, &ui_font_12, 0);
    lv_obj_set_style_text_color(s_mix_reset_lbl, scaled ? COL_BG_SCREEN : COL_TEXT_DIM, 0);
    lv_obj_center(s_mix_reset_lbl);
}

// ============================================================================
// Page 3: Scenes Page (3x2 grid, tap to apply, hold 1.2s to overwrite + NVS)
// ============================================================================
static void scene_hold_timer_cb(lv_timer_t *t) {
    scene_press_ctx_t *ctx = (scene_press_ctx_t *)lv_timer_get_user_data(t);
    if (!ctx) return;
    ctx->elapsed_ms += 40;
    int32_t w = (int32_t)((ctx->elapsed_ms * 227) / 1200);
    if (w > 227) w = 227;
    if (ctx->progress_bar) lv_obj_set_width(ctx->progress_bar, w);

    if (ctx->elapsed_ms >= 1200) {
        ctx->saved = true;
        uint8_t sid = ctx->scene_id;
        lv_timer_delete(ctx->timer);
        ctx->timer = NULL;

        scene_save_current(sid);
        ble_mock_emit_scene_save(&g_console.scenes[sid]);
        char msg[64];
        snprintf(msg, sizeof(msg), "已保存当前灯光至：%s", g_console.scenes[sid].name);
        ui_console_show_toast(msg);
        render_scenes_page();
    }
}

static void on_scene_card_event(lv_event_t *e) {
    lv_event_code_t code = lv_event_get_code(e);
    uint8_t sid = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    if (sid >= SCENE_COUNT) return;
    scene_press_ctx_t *ctx = &s_scene_press[sid];

    if (code == LV_EVENT_PRESSED) {
        ctx->scene_id = sid;
        ctx->elapsed_ms = 0;
        ctx->saved = false;
        if (ctx->progress_bar) lv_obj_set_width(ctx->progress_bar, 0);
        if (ctx->timer) lv_timer_delete(ctx->timer);
        ctx->timer = lv_timer_create(scene_hold_timer_cb, 40, ctx);
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        bool was_holding = (ctx->timer != NULL);
        if (ctx->timer) {
            lv_timer_delete(ctx->timer);
            ctx->timer = NULL;
        }
        if (ctx->progress_bar) lv_obj_set_width(ctx->progress_bar, 0);

        if (code == LV_EVENT_RELEASED && !ctx->saved && was_holding) {
            scene_apply(sid);
            ble_mock_emit_scene_apply(&g_console.scenes[sid]);
            char msg[64];
            snprintf(msg, sizeof(msg), "已应用场景：%s", g_console.scenes[sid].name);
            ui_console_show_toast(msg);
            render_screen();
        }
    }
}

static void render_scenes_page(void) {
    clear_page_refs();
    lv_obj_clean(s_content);

    for (int i = 0; i < SCENE_COUNT; i++) {
        scene_t *sc = &g_console.scenes[i];
        bool is_act = (g_console.active_scene_id == i);
        int col = i % 3;
        int row = i / 3;

        lv_obj_t *card = lv_obj_create(s_content);
        style_clean_box(card);
        lv_obj_set_pos(card, 14 + col * 261, 14 + row * 192);
        lv_obj_set_size(card, 249, 180);
        lv_obj_set_style_bg_color(card, is_act ? COL_BG_ELEVATED : COL_BG_CARD, 0);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(card, 14, 0);
        lv_obj_set_style_border_width(card, 1, 0);
        lv_obj_set_style_border_color(card, is_act ? COL_AMBER : COL_BORDER, 0);
        lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(card, on_scene_card_event, LV_EVENT_PRESSED, (void *)(uintptr_t)i);
        lv_obj_add_event_cb(card, on_scene_card_event, LV_EVENT_RELEASED, (void *)(uintptr_t)i);
        lv_obj_add_event_cb(card, on_scene_card_event, LV_EVENT_PRESS_LOST, (void *)(uintptr_t)i);

        // Title + active badge
        lv_obj_t *title = lv_label_create(card);
        lv_label_set_text(title, sc->name);
        lv_obj_set_pos(title, 14, 14);
        lv_obj_set_style_text_font(title, &ui_font_16, 0);
        lv_obj_set_style_text_color(title, COL_TEXT_MAIN, 0);

        if (is_act) {
            lv_obj_t *bdg = lv_obj_create(card);
            style_clean_box(bdg);
            lv_obj_set_size(bdg, 42, 22);
            lv_obj_align(bdg, LV_ALIGN_TOP_RIGHT, -14, 13);
            lv_obj_set_style_bg_color(bdg, COL_AMBER, 0);
            lv_obj_set_style_bg_opa(bdg, LV_OPA_COVER, 0);
            lv_obj_set_style_radius(bdg, 5, 0);
            lv_obj_clear_flag(bdg, LV_OBJ_FLAG_CLICKABLE);

            lv_obj_t *bl = lv_label_create(bdg);
            lv_label_set_text(bl, "当前");
            lv_obj_set_style_text_font(bl, &ui_font_12, 0);
            lv_obj_set_style_text_color(bl, COL_BG_SCREEN, 0);
            lv_obj_center(bl);
        }

        // Description
        lv_obj_t *desc = lv_label_create(card);
        lv_label_set_text(desc, sc->desc);
        lv_obj_set_pos(desc, 14, 42);
        lv_obj_set_width(desc, 220);
        lv_obj_set_style_text_font(desc, &ui_font_12, 0);
        lv_obj_set_style_text_color(desc, COL_TEXT_MUTED, 0);

        // Footer divider
        lv_obj_t *fdiv = lv_obj_create(card);
        style_clean_box(fdiv);
        lv_obj_set_pos(fdiv, 14, 132);
        lv_obj_set_size(fdiv, 221, 1);
        lv_obj_set_style_bg_color(fdiv, COL_BORDER, 0);
        lv_obj_set_style_bg_opa(fdiv, LV_OPA_COVER, 0);
        lv_obj_clear_flag(fdiv, LV_OBJ_FLAG_CLICKABLE);

        // Fixture Color Dots (2x5 grid for up to 10 fixtures)
        for (int k = 0; k < FIXTURE_COUNT; k++) {
            uint32_t c24 = snapshot_get_color24(&g_console.fixtures[k], &sc->snaps[k]);
            lv_obj_t *dot = lv_obj_create(card);
            style_clean_box(dot);
            lv_obj_set_pos(dot, 14 + (k % 5) * 17, 139 + (k / 5) * 15);
            lv_obj_set_size(dot, 11, 11);
            lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(dot, lv_color_hex(c24), 0);
            lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(dot, 1, 0);
            lv_obj_set_style_border_color(dot, COL_BG_SCREEN, 0);
            lv_obj_clear_flag(dot, LV_OBJ_FLAG_CLICKABLE);
        }

        lv_obj_t *hint = lv_label_create(card);
        lv_label_set_text(hint, "长按 1.2s 保存");
        lv_obj_align(hint, LV_ALIGN_BOTTOM_RIGHT, -14, -18);
        lv_obj_set_style_text_font(hint, &ui_font_12, 0);
        lv_obj_set_style_text_color(hint, COL_TEXT_DIM, 0);

        // Bottom long-press progress bar
        lv_obj_t *pbar = lv_obj_create(card);
        style_clean_box(pbar);
        lv_obj_set_size(pbar, 0, 4);
        lv_obj_align(pbar, LV_ALIGN_BOTTOM_LEFT, 10, -1);
        lv_obj_set_style_radius(pbar, 2, 0);
        lv_obj_set_style_bg_color(pbar, COL_AMBER, 0);
        lv_obj_set_style_bg_opa(pbar, LV_OPA_COVER, 0);
        lv_obj_clear_flag(pbar, LV_OBJ_FLAG_CLICKABLE);
        s_scene_press[i].progress_bar = pbar;
    }

    lv_obj_t *foot = lv_label_create(s_content);
    lv_label_set_text(foot, "单击卡片一键应用全部灯具参数与总推子比例 · 长按 1.2 秒覆盖保存当前布光");
    lv_obj_set_style_text_font(foot, &ui_font_12, 0);
    lv_obj_set_style_text_color(foot, COL_TEXT_DIM, 0);
    lv_obj_align(foot, LV_ALIGN_BOTTOM_MID, 0, -10);
}

// ============================================================================
// Page 4: Settings Page
// ============================================================================
static void on_slider_bright_touch(lv_event_t *e) {
    lv_obj_t *track = lv_event_get_target(e);
    uint8_t val = slider_value(e, g_console.brightness, 10, 100, 1, 1, false);
    if (val == g_console.brightness) return;
    g_console.brightness = val;

    int32_t tw = lv_obj_get_width(track) - 2;
    fill_width(e, s_fill_bright, (int32_t)lroundf(((float)(val - 10) / 90.0f) * tw));
    if (s_val_bright) {
        char buf[12];
        snprintf(buf, sizeof(buf), "%u%%", val);
        lv_label_set_text(s_val_bright, buf);
    }
    update_screen_dimmer();
}

static void on_sleep_click(lv_event_t *e) {
    sleep_mode_t sm = (sleep_mode_t)(uintptr_t)lv_event_get_user_data(e);
    g_console.sleep_mode = sm;
    const char *s = (sm == SLEEP_NEVER) ? "自动息屏时间 -> 常亮" :
                    (sm == SLEEP_1M ? "自动息屏时间 -> 1 分钟" : "自动息屏时间 -> 5 分钟");
    ble_mock_emit_sys(s);
    render_settings_page();
}

static void on_factory_reset_click(lv_event_t *e) {
    (void)e;
    console_model_reset_defaults();
    console_model_sync_amaran_cfg();
    console_model_save_scenes_nvs();
    g_console.active_tab = TAB_SETTINGS;
    ble_mock_emit_sys("已恢复出厂默认灯具参数与场景预设");
    ui_console_show_toast("已恢复出厂预设");
    render_screen();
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
    update_header_ui();
    if (g_console.active_tab == TAB_SETTINGS) {
        render_settings_page();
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
    render_settings_page();
    if (s_reconnect_timer) lv_timer_delete(s_reconnect_timer);
    s_reconnect_timer = lv_timer_create(reconnect_done_cb, 1200, NULL);
    lv_timer_set_repeat_count(s_reconnect_timer, 1);
}

// ============================================================================
// BLE Mesh Standalone Provisioner — On-Screen Scan & One-Tap Auto-Pair Modal
// ============================================================================
static lv_obj_t *s_scan_modal = NULL;
static lv_obj_t *s_scan_list_box = NULL;
static lv_obj_t *s_scan_status_lbl = NULL;
static lv_timer_t *s_scan_ui_timer = NULL;
static amaran_pair_state_t s_last_pair_state = AMARAN_PAIR_IDLE;
static uint32_t s_last_scan_sig = 0;
// Bind actions to the displayed device even if radio reports change order.
static struct scan_action {
    uint8_t uuid[AMARAN_SCAN_UUID_LEN];
    uint8_t addr[6];
    uint16_t proxy_addr;
    uint8_t bearer;
    fixture_brand_t brand;
    lv_obj_t *picker;
    lv_obj_t *meta;
} s_scan_actions[AMARAN_SCAN_MAX_DEVS];

static void close_scan_modal(void);
static void refresh_scan_modal_ui(bool force_list);

static void async_close_scan_modal(void *arg) {
    (void)arg;
    close_scan_modal();
}

static void async_refresh_scan_modal(void *arg) {
    (void)arg;
    refresh_scan_modal_ui(true);
}

static void on_scan_close_click(lv_event_t *e) {
    (void)e;
    lv_async_call(async_close_scan_modal, NULL);
}

static void on_scan_rescan_click(lv_event_t *e) {
    (void)e;
    amaran_mesh_pair_cancel();
    amaran_mesh_scan_start();
    s_last_scan_sig = 0;
    s_last_pair_state = AMARAN_PAIR_IDLE;
    lv_async_call(async_refresh_scan_modal, NULL);
}

static void on_scan_model_click(lv_event_t *e) {
    const struct scan_action *action = lv_event_get_user_data(e);
    uint32_t selected = lv_dropdown_get_selected(lv_event_get_target(e));
    if (!selected) return;
    if (action->brand == BRAND_NANLITE) {
        if (selected >= nanlite_model_count) return;
        if (mesh_choose_nanlite(action->addr, (uint8_t)selected) != ESP_OK)
            ui_console_show_toast(UI_MODEL_ERROR);
    } else {
        if (selected > godox_count) return;
        if (mesh_choose_godox(action->addr, godox_models[selected - 1].radio) != ESP_OK)
            ui_console_show_toast(UI_MODEL_ERROR);
    }
    lv_async_call(async_refresh_scan_modal, NULL);
}

static void on_scan_restore_click(lv_event_t *e) {
    const struct scan_action *action = lv_event_get_user_data(e);
    if (mesh_restore_fixture(action->addr, action->proxy_addr) != ESP_OK)
        ui_console_show_toast(UI_SCAN_CHANGED);
    lv_async_call(async_refresh_scan_modal, NULL);
}

static void on_scan_pair_btn_click(lv_event_t *e) {
    const struct scan_action *action = lv_event_get_user_data(e);
    esp_err_t err = (action->bearer == FIXTURE_BEARER_BLE_UART)
                        ? amaran_mesh_pair_nanlite_uart(action->addr)
                        : amaran_mesh_pair_auto_by_uuid(action->uuid);
    if (err != ESP_OK) {
        ui_console_show_toast(UI_SCAN_PAIR_ERROR);
    }
    lv_async_call(async_refresh_scan_modal, NULL);
}

static void update_scan_meta(lv_obj_t *label, const amaran_scan_dev_t *d) {
    char meta[88];
    const char *bname = d->bearer == FIXTURE_BEARER_PB_ADV ? "PB-ADV" :
                        d->bearer == FIXTURE_BEARER_PB_GATT ? "PB-GATT" :
                        d->bearer == FIXTURE_BEARER_BLE_UART ? "BLE UART" : "BLE";
    snprintf(meta, sizeof(meta), UI_SCAN_META,
             d->addr[0], d->addr[1], d->addr[2], d->addr[3], d->addr[4], d->addr[5],
             bname, d->rssi);
    if (strcmp(lv_label_get_text(label), meta)) lv_label_set_text(label, meta);
}

static void refresh_scan_modal_ui(bool force_list) {
    if (!s_scan_modal || !s_scan_list_box || !s_scan_status_lbl) return;

    amaran_pair_status_t ps;
    amaran_mesh_get_pair_status(&ps);

    // Handle pairing completion -> sync fixture model & refresh underlying page cleanly
    if (ps.state == AMARAN_PAIR_DONE && s_last_pair_state != AMARAN_PAIR_DONE) {
        console_model_sync_amaran_cfg();
        render_screen();
        if (s_scan_modal) lv_obj_move_foreground(s_scan_modal);
        if (s_toast_box) lv_obj_move_foreground(s_toast_box);
        ui_console_show_toast(ps.status_msg);
        force_list = true;
    } else if (ps.state != s_last_pair_state) {
        force_list = true;
    }
    s_last_pair_state = ps.state;

    bool pairing_busy = amaran_pair_is_active(ps.state);

    amaran_scan_dev_t list[AMARAN_SCAN_MAX_DEVS];
    int count = amaran_mesh_get_scan_list(list, AMARAN_SCAN_MAX_DEVS);

    uint32_t sig = ((uint32_t)ps.state << 24) ^ ((uint32_t)count << 16);
    for (int i = 0; i < count; i++) {
        for (size_t j = 0; j < sizeof(list[i].uuid); j++) {
            sig = (sig ^ list[i].uuid[j]) * 16777619u;
        }
        for (size_t j = 0; j < sizeof(list[i].addr); j++)
            sig = (sig ^ list[i].addr[j]) * 16777619u;
        for (const char *p = list[i].name; *p; ++p)
            sig = (sig ^ (uint8_t)*p) * 16777619u;
        sig = (sig ^ list[i].radio) * 16777619u;
        sig = (sig ^ list[i].proxy_addr ^ (list[i].can_restore << 16) ^
               (list[i].same_network << 17) ^ (list[i].other_network << 18) ^
               ((uint32_t)list[i].uuid_model << 19)) * 16777619u;
        sig = (sig ^ list[i].live_ver.valid ^ ((uint32_t)list[i].live_ver.kind << 2) ^
               ((uint32_t)list[i].live_ver.min_k << 4) ^ ((uint32_t)list[i].live_ver.max_k << 18)) * 16777619u;
        sig ^= (list[i].identity.brand << 8) | (list[i].identity.manual << 5) |
               (list[i].paired << 4) | list[i].bearer;
        if (list[i].identity.profile)
            for (const char *p = list[i].identity.profile->name; *p; ++p)
                sig = (sig ^ (uint8_t)*p) * 16777619u;
    }

    if (pairing_busy) {
        lv_label_set_text(s_scan_status_lbl, ps.status_msg);
        lv_obj_set_style_text_color(s_scan_status_lbl, COL_AMBER, 0);
    } else if (ps.state == AMARAN_PAIR_DONE) {
        lv_label_set_text(s_scan_status_lbl, ps.status_msg);
        lv_obj_set_style_text_color(s_scan_status_lbl, COL_GREEN, 0);
    } else if (ps.state == AMARAN_PAIR_FAILED) {
        lv_label_set_text(s_scan_status_lbl, ps.status_msg);
        lv_obj_set_style_text_color(s_scan_status_lbl, COL_RED_TEXT, 0);
    } else {
        char sbuf[64];
        snprintf(sbuf, sizeof(sbuf), UI_SCAN_COUNT, count);
        lv_label_set_text(s_scan_status_lbl, sbuf);
        lv_obj_set_style_text_color(s_scan_status_lbl, count > 0 ? COL_GREEN : COL_TEXT_MUTED, 0);
    }

    lv_indev_t *touch = lv_indev_get_next(NULL);
    if (!force_list && touch && lv_indev_get_state(touch) == LV_INDEV_STATE_PRESSED) return;
    if (!force_list && sig == s_last_scan_sig) {
        // Update RSSI without deleting the rows or resetting their scroll position.
        if (!pairing_busy) {
            for (int i = 0; i < count; ++i)
                update_scan_meta(s_scan_actions[i].meta, &list[i]);
        }
        return;
    }
    s_last_scan_sig = sig;

    for (int i = 0; i < AMARAN_SCAN_MAX_DEVS; ++i) {
        if (!force_list && s_scan_actions[i].picker && lv_dropdown_is_open(s_scan_actions[i].picker)) {
            s_last_scan_sig = 0;
            return;
        }
    }
    memset(s_scan_actions, 0, sizeof(s_scan_actions));
    lv_obj_clean(s_scan_list_box);

    if (pairing_busy) {
        lv_obj_t *box = lv_obj_create(s_scan_list_box);
        style_clean_box(box);
        lv_obj_set_size(box, 620, 224);
        lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(box, 10, 0);

        lv_obj_t *t1 = lv_label_create(box);
        lv_label_set_text(t1, ps.status_msg[0] ? ps.status_msg : "正在蓝牙配网，请稍候...");
        lv_obj_set_style_text_font(t1, &ui_font_16, 0);
        lv_obj_set_style_text_color(t1, COL_AMBER, 0);

        lv_obj_t *t2 = lv_label_create(box);
        lv_label_set_text(t2, ps.state == AMARAN_PAIR_RESTORING ? UI_SCAN_VERIFY : UI_SCAN_BIND);
        lv_obj_set_style_text_font(t2, &ui_font_12, 0);
        lv_obj_set_style_text_color(t2, COL_TEXT_MUTED, 0);
        return;
    }

    if (count == 0) {
        lv_obj_t *box = lv_obj_create(s_scan_list_box);
        style_clean_box(box);
        lv_obj_set_size(box, 620, 224);
        lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(box, 8, 0);

        lv_obj_t *t1 = lv_label_create(box);
        lv_label_set_text(t1, UI_SCAN_EMPTY);
        lv_obj_set_style_text_font(t1, &ui_font_14, 0);
        lv_obj_set_style_text_color(t1, COL_TEXT_SUB, 0);

        lv_obj_t *t2 = lv_label_create(box);
        lv_label_set_text(t2, UI_SCAN_READY);
        lv_obj_set_style_text_font(t2, &ui_font_12, 0);
        lv_obj_set_style_text_color(t2, COL_TEXT_DIM, 0);
        return;
    }

    for (int i = 0; i < count; i++) {
        const amaran_scan_dev_t *d = &list[i];
        lv_obj_t *row = lv_obj_create(s_scan_list_box);
        style_clean_box(row);
        lv_obj_set_size(row, 620, 54);
        lv_obj_set_style_bg_color(row, COL_BG_CARD, 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(row, 8, 0);
        lv_obj_set_style_border_width(row, 1, 0);
        lv_obj_set_style_border_color(row, COL_BORDER, 0);
        lv_obj_set_style_pad_hor(row, 12, 0);
        lv_obj_set_style_pad_ver(row, 6, 0);

        const fixture_identity_t *id = &d->identity;
        const char *brand = UI_SCAN_BRAND_WAIT;
        if (id->brand == BRAND_GODOX) brand = UI_SCAN_GODOX;
        if (id->brand == BRAND_AMARAN) brand = UI_SCAN_AMARAN;
        if (id->brand == BRAND_NANLITE) brand = UI_SCAN_NANLITE;
        if (id->brand == BRAND_SIDUS) brand = UI_SCAN_SIDUS;
        const char *model = id->profile && id->profile->name[0] ? id->profile->name : d->name;
        char title[104];
        if (id->profile && id->profile->name[0]) {
            if (id->profile->min_k == id->profile->max_k) {
                snprintf(title, sizeof(title), UI_SCAN_DAYLIGHT, brand, model, id->profile->min_k);
            } else {
                const char *format = id->profile->kind == AMARAN_KIND_RGB_CCT ? UI_SCAN_RGB : UI_SCAN_BICOLOR;
                snprintf(title, sizeof(title), format, brand, model,
                         id->profile->min_k, id->profile->max_k);
            }
        } else if (d->live_ver.valid) {
            if (d->live_ver.min_k == d->live_ver.max_k) {
                snprintf(title, sizeof(title), UI_SCAN_DAYLIGHT_LIVE, brand, d->live_ver.min_k);
            } else {
                const char *format = d->live_ver.kind == AMARAN_KIND_RGB_CCT
                                         ? UI_SCAN_RGB_LIVE
                                         : UI_SCAN_BICOLOR_LIVE;
                snprintf(title, sizeof(title), format, brand, d->live_ver.min_k, d->live_ver.max_k);
            }
        } else if (model[0] && !(id->brand == BRAND_SIDUS && !strcmp(model, "Sidus"))) {
            snprintf(title, sizeof(title), UI_SCAN_MODEL, brand, model);
        } else {
            snprintf(title, sizeof(title), "%s", brand);
        }
        lv_obj_t *ln = lv_label_create(row);
        lv_label_set_text(ln, title);
        lv_label_set_long_mode(ln, LV_LABEL_LONG_DOT);
        lv_obj_set_pos(ln, 0, 0);
        lv_obj_set_width(ln, 480);
        lv_obj_set_style_text_font(ln, &ui_font_14, 0);
        lv_obj_set_style_text_color(ln, COL_TEXT_MAIN, 0);

        lv_obj_t *lm = lv_label_create(row);
        s_scan_actions[i].meta = lm;
        update_scan_meta(lm, d);
        lv_obj_set_pos(lm, 0, 22);
        lv_obj_set_style_text_font(lm, &ui_font_12, 0);
        lv_obj_set_style_text_color(lm, COL_TEXT_MUTED, 0);

        lv_obj_t *pb = lv_obj_create(row);
        style_clean_box(pb);
        bool can_pair = !d->paired && fixture_can_pair(*id, d->bearer, d->uuid);
        bool can_set = d->bearer && !d->paired && id->can_confirm;
        if (can_set) {
            struct scan_action *data = &s_scan_actions[i];
            memcpy(data->addr, d->addr, sizeof(d->addr));
            data->brand = id->brand;
            lv_obj_t *picker = data->picker = lv_dropdown_create(row);
            lv_dropdown_set_options(picker, UI_MODEL_CHOOSE);
            if (id->brand == BRAND_NANLITE) {
                for (size_t j = 1; j < nanlite_model_count; ++j) {
                    lv_dropdown_add_option(picker, nanlite_models[j].profile.name, LV_DROPDOWN_POS_LAST);
                }
                if (id->nanlite) lv_dropdown_set_selected(picker, id->nanlite->id);
            } else {
                for (size_t j = 0; j < godox_count; ++j) {
                    char option[42];
                    snprintf(option, sizeof(option), "%s (%04X)", godox_models[j].profile.name, godox_models[j].radio);
                    lv_dropdown_add_option(picker, option, LV_DROPDOWN_POS_LAST);
                }
            }
            lv_obj_set_size(picker, 150, 34);
            lv_obj_align(picker, LV_ALIGN_RIGHT_MID, can_pair ? -117 : 0, 0);
            lv_obj_set_style_text_font(picker, &ui_font_14, 0);
            lv_obj_set_style_text_font(picker, &lv_font_montserrat_14, LV_PART_INDICATOR);
            lv_obj_set_style_bg_color(picker, COL_BG_ELEVATED, 0);
            lv_obj_set_style_text_color(picker, COL_AMBER, 0);
            lv_obj_t *options = lv_dropdown_get_list(picker);
            lv_obj_set_style_max_height(options, 280, 0);
            lv_obj_set_style_text_font(options, &ui_font_14, 0);
            lv_obj_set_style_text_line_space(options, 20, 0);
            lv_obj_set_style_bg_color(options, COL_BG_CARD, 0);
            lv_obj_set_style_text_color(options, COL_TEXT_MAIN, 0);
            lv_obj_add_event_cb(picker, on_scan_model_click, LV_EVENT_VALUE_CHANGED, data);
            lv_obj_set_width(ln, can_pair ? 320 : 430);
            if (!can_pair) { lv_obj_delete(pb); continue; }
        }
        bool enabled = can_pair || d->can_restore;
        const char *action = d->paired ? UI_SCAN_PAIRED :
                             (d->proxy_addr && (id->godox || d->sidus_report)) || d->other_network ? UI_SCAN_RESET :
                             (id->brand == BRAND_GODOX || id->brand == BRAND_NANLITE) ? UI_SCAN_KNOWN : UI_SCAN_WAIT;
        lv_obj_set_size(pb, 112, 34);
        lv_obj_align(pb, LV_ALIGN_RIGHT_MID, 0, 0);
        lv_obj_set_style_radius(pb, 8, 0);
        lv_obj_set_style_bg_color(pb, enabled ? COL_AMBER : COL_BG_ELEVATED, 0);
        lv_obj_set_style_bg_opa(pb, LV_OPA_COVER, 0);
        lv_obj_set_clickable(pb, enabled);
        struct scan_action *data = &s_scan_actions[i];
        data->bearer = d->bearer;
        data->brand = id->brand;
        memcpy(data->addr, d->addr, sizeof(d->addr));
        if (can_pair) {
            action = UI_SCAN_PAIR;
            memcpy(data->uuid, d->uuid, sizeof(d->uuid));
            lv_obj_add_event_cb(pb, on_scan_pair_btn_click, LV_EVENT_CLICKED, data);
        } else if (d->can_restore) {
            action = UI_SCAN_RESTORE;
            data->proxy_addr = d->proxy_addr;
            lv_obj_add_event_cb(pb, on_scan_restore_click, LV_EVENT_CLICKED, data);
        }

        lv_obj_t *pbl = lv_label_create(pb);
        lv_label_set_text(pbl, action);
        lv_obj_set_style_text_font(pbl, &ui_font_14, 0);
        lv_obj_set_style_text_color(pbl, enabled ? COL_BG_SCREEN : COL_TEXT_MUTED, 0);
        lv_obj_center(pbl);
    }
}

static void scan_modal_timer_cb(lv_timer_t *t) {
    (void)t;
    refresh_scan_modal_ui(false);
}

static void close_scan_modal(void) {
    if (s_scan_ui_timer) {
        lv_timer_delete(s_scan_ui_timer);
        s_scan_ui_timer = NULL;
    }
    amaran_mesh_scan_stop();
    if (s_scan_modal) {
        lv_obj_delete(s_scan_modal);
        s_scan_modal = NULL;
    }
    memset(s_scan_actions, 0, sizeof(s_scan_actions));
    s_scan_list_box = NULL;
    s_scan_status_lbl = NULL;
    console_model_sync_amaran_cfg();
    render_screen();
}

static void open_scan_modal(void) {
    if (s_scan_modal) close_scan_modal();
    s_last_scan_sig = 0;
    s_last_pair_state = AMARAN_PAIR_IDLE;

    amaran_mesh_scan_start();

    // Full-screen dim backdrop
    s_scan_modal = lv_obj_create(s_root);
    style_clean_box(s_scan_modal);
    lv_obj_set_pos(s_scan_modal, 0, 0);
    lv_obj_set_size(s_scan_modal, LCD_H_RES, LCD_V_RES);
    lv_obj_set_style_bg_color(s_scan_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_scan_modal, 190, 0);
    lv_obj_add_flag(s_scan_modal, LV_OBJ_FLAG_CLICKABLE);

    // Centered modal card (680 x 404)
    lv_obj_t *card = lv_obj_create(s_scan_modal);
    style_clean_box(card);
    lv_obj_set_size(card, 680, 404);
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, COL_BG_CARD, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x333C4D), 0);
    lv_obj_set_style_pad_all(card, 16, 0);

    // Header title + Close button
    lv_obj_t *title = lv_label_create(card);
    lv_label_set_text(title, UI_SCAN_TITLE);
    lv_obj_set_pos(title, 0, 4);
    lv_obj_set_style_text_font(title, &ui_font_16, 0);
    lv_obj_set_style_text_color(title, COL_TEXT_MAIN, 0);

    lv_obj_t *bclose = lv_obj_create(card);
    style_clean_box(bclose);
    lv_obj_set_size(bclose, 72, 32);
    lv_obj_align(bclose, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_set_style_radius(bclose, 8, 0);
    lv_obj_set_style_bg_color(bclose, COL_BG_ELEVATED, 0);
    lv_obj_set_style_bg_opa(bclose, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(bclose, 1, 0);
    lv_obj_set_style_border_color(bclose, COL_BORDER, 0);
    lv_obj_add_flag(bclose, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(bclose, on_scan_close_click, LV_EVENT_CLICKED, NULL);

    lv_obj_t *bcl = lv_label_create(bclose);
    lv_label_set_text(bcl, "关闭");
    lv_obj_set_style_text_font(bcl, &ui_font_14, 0);
    lv_obj_set_style_text_color(bcl, COL_TEXT_SUB, 0);
    lv_obj_center(bcl);

    // Hint text (no manual slot selector needed!)
    lv_obj_t *hint = lv_label_create(card);
    lv_label_set_text(hint, UI_SCAN_HINT);
    lv_obj_set_pos(hint, 0, 44);
    lv_obj_set_style_text_font(hint, &ui_font_12, 0);
    lv_obj_set_style_text_color(hint, COL_TEXT_MUTED, 0);

    // Roomier scrollable device list box (646 x 256)
    s_scan_list_box = lv_obj_create(card);
    style_clean_box(s_scan_list_box);
    lv_obj_set_pos(s_scan_list_box, 0, 68);
    lv_obj_set_size(s_scan_list_box, 646, 256);
    lv_obj_set_style_bg_color(s_scan_list_box, COL_BG_SCREEN, 0);
    lv_obj_set_style_bg_opa(s_scan_list_box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_scan_list_box, 10, 0);
    lv_obj_set_style_border_width(s_scan_list_box, 1, 0);
    lv_obj_set_style_border_color(s_scan_list_box, COL_BORDER, 0);
    lv_obj_set_style_pad_all(s_scan_list_box, 10, 0);
    lv_obj_set_flex_flow(s_scan_list_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_scan_list_box, 5, 0);
    lv_obj_add_flag(s_scan_list_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_scan_list_box, LV_DIR_VER);

    // Footer status + Rescan button
    s_scan_status_lbl = lv_label_create(card);
    lv_label_set_text_fmt(s_scan_status_lbl, UI_SCAN_COUNT, 0);
    lv_obj_align(s_scan_status_lbl, LV_ALIGN_BOTTOM_LEFT, 2, -8);
    lv_obj_set_style_text_font(s_scan_status_lbl, &ui_font_14, 0);
    lv_obj_set_style_text_color(s_scan_status_lbl, COL_TEXT_MUTED, 0);

    lv_obj_t *brescan = lv_obj_create(card);
    style_clean_box(brescan);
    lv_obj_set_size(brescan, 102, 36);
    lv_obj_align(brescan, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_radius(brescan, 8, 0);
    lv_obj_set_style_bg_color(brescan, COL_BG_ELEVATED, 0);
    lv_obj_set_style_bg_opa(brescan, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(brescan, 1, 0);
    lv_obj_set_style_border_color(brescan, lv_color_hex(0x374151), 0);
    lv_obj_add_flag(brescan, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(brescan, on_scan_rescan_click, LV_EVENT_CLICKED, NULL);

    lv_obj_t *brsl = lv_label_create(brescan);
    lv_label_set_text(brsl, "重新扫描");
    lv_obj_set_style_text_font(brsl, &ui_font_14, 0);
    lv_obj_set_style_text_color(brsl, COL_TEXT_MAIN, 0);
    lv_obj_center(brsl);

    if (s_toast_box) lv_obj_move_foreground(s_toast_box);

    refresh_scan_modal_ui(true);
    s_scan_ui_timer = lv_timer_create(scan_modal_timer_cb, 450, NULL);
}

static void on_open_scan_click(lv_event_t *e) {
    (void)e;
    open_scan_modal();
}

static void async_unpair_node(void *arg) {
    uint8_t slot = (uint8_t)(uintptr_t)arg;
    if (slot < AMARAN_SLOT_COUNT) {
        amaran_mesh_unpair_slot(slot);
        console_model_sync_amaran_cfg();
        update_header_ui();
        if (g_console.active_tab == TAB_SETTINGS) {
            render_settings_page();
        }
        ui_console_show_toast("已移除该蓝牙节点");
    }
}

static void on_unpair_node_click(lv_event_t *e) {
    void *slot_ptr = lv_event_get_user_data(e);
    lv_async_call(async_unpair_node, slot_ptr);
}

static void render_settings_page(void) {
    clear_page_refs();
    lv_obj_clean(s_content);

    // Left Column (x=14, w=379)
    // Card 1: Screen Backlight Brightness
    lv_obj_t *c1 = lv_obj_create(s_content);
    style_clean_box(c1);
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

    lv_obj_t *tr_b = create_slider_track(c1, 349, 44, COL_BG_BAR, on_slider_bright_touch);
    lv_obj_set_pos(lv_obj_get_parent(tr_b), 0, 32);
    int32_t bw = (int32_t)lroundf(((float)(g_console.brightness - 10) / 90.0f) * (TRACK_W(349) - 2));
    s_fill_bright = create_fill_bar(tr_b, bw, 42, COL_AMBER_DIM, COL_AMBER);

    // Card 2: Auto Sleep Time
    lv_obj_t *c2 = lv_obj_create(s_content);
    style_clean_box(c2);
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
        style_clean_box(sb);
        lv_obj_set_pos(sb, i * 119, 32);
        lv_obj_set_size(sb, 111, 40);
        lv_obj_set_style_radius(sb, 8, 0);
        lv_obj_set_style_bg_color(sb, act ? COL_AMBER : COL_BG_BAR, 0);
        lv_obj_set_style_bg_opa(sb, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(sb, 1, 0);
        lv_obj_set_style_border_color(sb, act ? COL_AMBER : COL_BORDER, 0);
        lv_obj_add_flag(sb, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(sb, on_sleep_click, LV_EVENT_CLICKED, (void *)(uintptr_t)i);

        lv_obj_t *sl = lv_label_create(sb);
        lv_label_set_text(sl, slabels[i]);
        lv_obj_set_style_text_font(sl, &ui_font_14, 0);
        lv_obj_set_style_text_color(sl, act ? COL_BG_SCREEN : COL_TEXT_SUB, 0);
        lv_obj_center(sl);
    }

    // Card 3: Factory Reset
    lv_obj_t *c3 = lv_obj_create(s_content);
    style_clean_box(c3);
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
    style_clean_box(breset);
    lv_obj_set_size(breset, 349, 44);
    lv_obj_align(breset, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_radius(breset, 10, 0);
    lv_obj_set_style_bg_color(breset, COL_RED_DARK, 0);
    lv_obj_set_style_bg_opa(breset, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(breset, 1, 0);
    lv_obj_set_style_border_color(breset, COL_RED, 0);
    lv_obj_add_flag(breset, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(breset, on_factory_reset_click, LV_EVENT_CLICKED, NULL);

    lv_obj_t *brl = lv_label_create(breset);
    lv_label_set_text(brl, "恢复出厂预设");
    lv_obj_set_style_text_font(brl, &ui_font_14, 0);
    lv_obj_set_style_text_color(brl, COL_RED_TEXT, 0);
    lv_obj_center(brl);

    // Right Column (x=407, w=379, h=408): BLE Node Status
    lv_obj_t *rc = lv_obj_create(s_content);
    style_clean_box(rc);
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
        style_clean_box(empty);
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
        style_clean_box(node_list);
        s_settings_list = node_list;
        lv_obj_set_pos(node_list, 0, 30);
        lv_obj_set_size(node_list, 351, 294);
        lv_obj_set_style_bg_color(node_list, COL_BG_CARD, 0);
        lv_obj_set_style_bg_opa(node_list, LV_OPA_COVER, 0);
        lv_obj_set_flex_flow(node_list, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(node_list, 7, 0);
        lv_obj_set_style_pad_right(node_list, 4, 0);
        configure_scroll_container(node_list, LV_DIR_VER, on_settings_list_scroll);

        for (int row_idx = 0; row_idx < paired_cnt; ++row_idx) {
            int i = fixtures.slots[row_idx];
            const fixture_t *f = &g_console.fixtures[i];
            bool online = row_idx < online_cnt;

            lv_obj_t *row = lv_obj_create(node_list);
            style_clean_box(row);
            lv_obj_set_size(row, 345, 51);
            lv_obj_set_style_bg_color(row, COL_BG_BAR, 0);
            lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
            lv_obj_set_style_radius(row, 10, 0);
            lv_obj_set_style_border_width(row, 1, 0);
            lv_obj_set_style_border_color(row, COL_BORDER, 0);
            lv_obj_set_style_pad_hor(row, 12, 0);
            lv_obj_set_style_pad_ver(row, 6, 0);

            lv_obj_t *rn = create_fixture_name_label(row, f, 176, &ui_font_14);
            lv_obj_set_pos(rn, 0, 0);
            if (!online) lv_obj_set_style_text_color(rn, COL_TEXT_DIM, 0);

            char rinfo[64];
            snprintf(rinfo, sizeof(rinfo), "%s · %s (%s)", fixture_kind_label(f), f->proto_label, f->addr);
            lv_obj_t *ri = lv_label_create(row);
            lv_label_set_text(ri, rinfo);
            lv_obj_set_pos(ri, 0, 21);
            lv_obj_set_style_text_font(ri, &ui_font_12, 0);
            lv_obj_set_style_text_color(ri, online ? COL_TEXT_MUTED : COL_TEXT_DIM, 0);

            bool active = online && f->on && !g_console.blackout;
            const char *hint = power_hint(f);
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
            style_clean_box(brm);
            lv_obj_set_size(brm, 44, 28);
            lv_obj_align(brm, LV_ALIGN_RIGHT_MID, 0, 0);
            lv_obj_set_style_radius(brm, 6, 0);
            lv_obj_set_style_bg_color(brm, COL_RED_DARK, 0);
            lv_obj_set_style_bg_opa(brm, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(brm, 1, 0);
            lv_obj_set_style_border_color(brm, COL_RED, 0);
            lv_obj_add_flag(brm, LV_OBJ_FLAG_CLICKABLE);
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
    style_clean_box(bscan);
    lv_obj_set_size(bscan, 206, 44);
    lv_obj_align(bscan, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_radius(bscan, 10, 0);
    lv_obj_set_style_bg_color(bscan, COL_AMBER, 0);
    lv_obj_set_style_bg_opa(bscan, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(bscan, 1, 0);
    lv_obj_set_style_border_color(bscan, COL_AMBER, 0);
    lv_obj_add_flag(bscan, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(bscan, on_open_scan_click, LV_EVENT_CLICKED, (void *)(uintptr_t)0xFF);

    lv_obj_t *bscan_l = lv_label_create(bscan);
    lv_label_set_text(bscan_l, "扫描添加蓝牙新灯");
    lv_obj_set_style_text_font(bscan_l, &ui_font_14, 0);
    lv_obj_set_style_text_color(bscan_l, COL_BG_SCREEN, 0);
    lv_obj_center(bscan_l);

    lv_obj_t *brec = lv_obj_create(rc);
    style_clean_box(brec);
    lv_obj_set_size(brec, 133, 44);
    lv_obj_align(brec, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_radius(brec, 10, 0);
    lv_obj_set_style_bg_color(brec, g_console.reconnecting ? COL_AMBER_DARK : COL_BG_ELEVATED, 0);
    lv_obj_set_style_bg_opa(brec, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(brec, 1, 0);
    lv_obj_set_style_border_color(brec, g_console.reconnecting ? COL_AMBER : lv_color_hex(0x374151), 0);
    lv_obj_add_flag(brec, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(brec, on_ble_reconnect_click, LV_EVENT_CLICKED, NULL);

    lv_obj_t *brec_l = lv_label_create(brec);
    lv_label_set_text(brec_l, g_console.reconnecting ? "握手中..." : "一键重连");
    lv_obj_set_style_text_font(brec_l, &ui_font_14, 0);
    lv_obj_set_style_text_color(brec_l, g_console.reconnecting ? COL_AMBER : COL_TEXT_MAIN, 0);
    lv_obj_center(brec_l);
}

// ============================================================================
// Master Screen Router & Persistent Shell Creation
// ============================================================================
static void render_screen(void) {
    update_header_ui();
    // The page is replaced as a unit. Avoid invalidating each child as it is built.
    lv_display_t *disp = lv_obj_get_display(s_content);
    lv_display_enable_invalidation(disp, false);
    switch (g_console.active_tab) {
    case TAB_CONTROL:  render_control_page();  break;
    case TAB_MIXER:    render_mixer_page();    break;
    case TAB_SCENES:   render_scenes_page();   break;
    case TAB_SETTINGS: render_settings_page(); break;
    }
    lv_display_enable_invalidation(disp, true);
    lv_obj_invalidate(s_content);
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
    if (!s_remote_dirty || (s_model_picker && lv_dropdown_is_open(s_model_picker))) return;
    // Keep the active drag / long press / scroll momentum alive while other fixtures report status.
    lv_indev_t *touch = lv_indev_get_next(NULL);
    if (touch && lv_indev_get_state(touch) == LV_INDEV_STATE_PRESSED) return;
    if ((s_ctrl_list && lv_obj_is_scrolling(s_ctrl_list)) ||
        (s_mixer_strips && lv_obj_is_scrolling(s_mixer_strips)) ||
        (s_settings_list && lv_obj_is_scrolling(s_settings_list))) return;
    s_remote_dirty = false;
    render_screen();
}

void ui_console_notify_remote_state(void) {
    s_remote_dirty = true;
}

void ui_console_init(void) {
    static const lv_style_prop_t props[] = {LV_STYLE_BG_COLOR, LV_STYLE_BORDER_COLOR, 0};
    lv_style_transition_dsc_init(&s_feedback, props, lv_anim_path_ease_out, 115, 0, NULL);
    init_gradient_textures();
    if (!s_scroll_atlas_mem) {
        s_scroll_atlas_mem = heap_caps_aligned_alloc(64, SCROLL_ATLAS_MAX_BYTES,
                                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_scroll_atlas_mem) {
            lv_draw_buf_init(&s_scroll_atlas_buf, 1256, 436, LV_COLOR_FORMAT_RGB565,
                             LV_STRIDE_AUTO, s_scroll_atlas_mem, SCROLL_ATLAS_MAX_BYTES);
        }
    }

    s_root = lv_screen_active();
    style_clean_box(s_root);
    lv_obj_set_size(s_root, LCD_H_RES, LCD_V_RES);
    lv_obj_set_style_bg_color(s_root, COL_BG_SCREEN, 0);
    lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, 0);

    // --- Top Status Bar (800 x 44) ---
    s_top_bar = lv_obj_create(s_root);
    style_clean_box(s_top_bar);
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
    style_clean_box(nav);
    lv_obj_set_size(nav, LV_SIZE_CONTENT, 43);
    lv_obj_set_flex_flow(nav, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(nav, 6, 0);

    static const char *tnames[4] = {"控灯", "推子台", "场景", "设置"};
    int32_t x = 10;
    for (int i = 0; i < 4; i++) {
        lv_obj_t *tb = lv_obj_create(nav);
        style_clean_box(tb);
        lv_obj_set_size(tb, TAB_WIDTHS[i], 43);
        lv_obj_add_flag(tb, LV_OBJ_FLAG_CLICKABLE);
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
    style_clean_box(s_tab_indicator);
    lv_obj_set_floating(s_tab_indicator, true);
    lv_obj_set_clickable(s_tab_indicator, false);
    lv_obj_set_height(s_tab_indicator, 3);
    lv_obj_set_y(s_tab_indicator, 40);
    lv_obj_set_style_bg_color(s_tab_indicator, COL_AMBER, 0);
    lv_obj_set_style_bg_opa(s_tab_indicator, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_tab_indicator, 2, 0);

    // Right Status Group
    lv_obj_t *tr = lv_obj_create(s_top_bar);
    style_clean_box(tr);
    lv_obj_set_size(tr, LV_SIZE_CONTENT, 40);
    lv_obj_set_flex_flow(tr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(tr, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(tr, 10, 0);

    // Master Dimmer Badge (M:XX%)
    s_master_badge = lv_obj_create(tr);
    style_clean_box(s_master_badge);
    lv_obj_set_size(s_master_badge, LV_SIZE_CONTENT, 24);
    lv_obj_set_style_pad_hor(s_master_badge, 8, 0);
    lv_obj_set_style_bg_color(s_master_badge, COL_AMBER, 0);
    lv_obj_set_style_bg_opa(s_master_badge, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_master_badge, 6, 0);
    lv_obj_add_flag(s_master_badge, LV_OBJ_FLAG_HIDDEN);

    s_master_badge_lbl = lv_label_create(s_master_badge);
    lv_label_set_text(s_master_badge_lbl, "M:100%");
    lv_obj_set_style_text_font(s_master_badge_lbl, &ui_font_12, 0);
    lv_obj_set_style_text_color(s_master_badge_lbl, COL_BG_SCREEN, 0);
    lv_obj_center(s_master_badge_lbl);

    // BLE 5/5 Pill
    lv_obj_t *pill = lv_obj_create(tr);
    style_clean_box(pill);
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
    style_clean_box(s_ble_dot);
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
    style_clean_box(batt);
    lv_obj_set_size(batt, LV_SIZE_CONTENT, 24);
    lv_obj_set_flex_flow(batt, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(batt, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(batt, 5, 0);

    lv_obj_t *bico = lv_obj_create(batt);
    style_clean_box(bico);
    lv_obj_set_size(bico, 22, 12);

    lv_obj_t *bbody = lv_obj_create(bico);
    style_clean_box(bbody);
    lv_obj_set_pos(bbody, 0, 0);
    lv_obj_set_size(bbody, 19, 12);
    lv_obj_set_style_radius(bbody, 2, 0);
    lv_obj_set_style_border_width(bbody, 2, 0);
    lv_obj_set_style_border_color(bbody, COL_GREEN, 0);

    lv_obj_t *bfill = lv_obj_create(bbody);
    style_clean_box(bfill);
    lv_obj_set_pos(bfill, 2, 2);
    lv_obj_set_size(bfill, 11, 4);
    lv_obj_set_style_bg_color(bfill, COL_GREEN, 0);
    lv_obj_set_style_bg_opa(bfill, LV_OPA_COVER, 0);

    lv_obj_t *bnub = lv_obj_create(bico);
    style_clean_box(bnub);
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
    style_clean_box(s_blackout_btn);
    lv_obj_set_size(s_blackout_btn, 92, 30);
    lv_obj_set_style_radius(s_blackout_btn, 7, 0);
    lv_obj_set_style_bg_color(s_blackout_btn, COL_RED_DARK, 0);
    lv_obj_set_style_bg_opa(s_blackout_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_blackout_btn, 1, 0);
    lv_obj_set_style_border_color(s_blackout_btn, COL_RED, 0);
    lv_obj_add_flag(s_blackout_btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_blackout_btn, on_blackout_click, LV_EVENT_CLICKED, NULL);

    s_blackout_lbl = lv_label_create(s_blackout_btn);
    lv_label_set_text(s_blackout_lbl, "BLACKOUT");
    lv_obj_set_style_text_font(s_blackout_lbl, &ui_font_12, 0);
    lv_obj_set_style_text_color(s_blackout_lbl, COL_RED_TEXT, 0);
    lv_obj_center(s_blackout_lbl);

    // --- Main Content Container (800 x 436) ---
    s_content = lv_obj_create(s_root);
    style_clean_box(s_content);
    lv_obj_set_pos(s_content, 0, 44);
    lv_obj_set_size(s_content, 800, 436);
    lv_obj_set_style_bg_color(s_content, COL_BG_SCREEN, 0);
    lv_obj_set_style_bg_opa(s_content, LV_OPA_COVER, 0);

    // --- Blackout Red Inset Frame (3px) ---
    s_blackout_frame = lv_obj_create(s_root);
    style_clean_box(s_blackout_frame);
    lv_obj_set_pos(s_blackout_frame, 0, 0);
    lv_obj_set_size(s_blackout_frame, 800, 480);
    lv_obj_set_style_border_width(s_blackout_frame, 3, 0);
    lv_obj_set_style_border_color(s_blackout_frame, COL_RED, 0);
    lv_obj_clear_flag(s_blackout_frame, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_blackout_frame, LV_OBJ_FLAG_HIDDEN);

    // --- Flash Test White Burst Overlay ---
    s_flash_overlay = lv_obj_create(s_root);
    style_clean_box(s_flash_overlay);
    lv_obj_set_pos(s_flash_overlay, 0, 0);
    lv_obj_set_size(s_flash_overlay, 800, 480);
    lv_obj_set_style_bg_color(s_flash_overlay, COL_TEXT_MAIN, 0);
    lv_obj_set_style_bg_opa(s_flash_overlay, 0, 0);
    lv_obj_clear_flag(s_flash_overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_flash_overlay, LV_OBJ_FLAG_HIDDEN);

    // --- Software Dimming Overlay ---
    s_dim_overlay = lv_obj_create(s_root);
    style_clean_box(s_dim_overlay);
    lv_obj_set_pos(s_dim_overlay, 0, 0);
    lv_obj_set_size(s_dim_overlay, 800, 480);
    lv_obj_set_style_bg_color(s_dim_overlay, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_dim_overlay, 0, 0);
    lv_obj_clear_flag(s_dim_overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_dim_overlay, LV_OBJ_FLAG_HIDDEN);

    // --- Bottom Center Toast ---
    s_toast_box = lv_obj_create(s_root);
    style_clean_box(s_toast_box);
    lv_obj_set_size(s_toast_box, LV_SIZE_CONTENT, 36);
    lv_obj_align(s_toast_box, LV_ALIGN_BOTTOM_MID, 0, -14);
    lv_obj_set_style_pad_hor(s_toast_box, 16, 0);
    lv_obj_set_style_bg_color(s_toast_box, COL_BG_ELEVATED, 0);
    lv_obj_set_style_bg_opa(s_toast_box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_toast_box, 8, 0);
    lv_obj_set_style_border_width(s_toast_box, 1, 0);
    lv_obj_set_style_border_color(s_toast_box, COL_AMBER, 0);
    lv_obj_clear_flag(s_toast_box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_toast_box, LV_OBJ_FLAG_HIDDEN);

    s_toast_lbl = lv_label_create(s_toast_box);
    lv_label_set_text(s_toast_lbl, "");
    lv_obj_set_style_text_font(s_toast_lbl, &ui_font_14, 0);
    lv_obj_set_style_text_color(s_toast_lbl, COL_TEXT_MAIN, 0);
    lv_obj_center(s_toast_lbl);

    lv_display_add_event_cb(lv_obj_get_display(s_root), after_page_draw, LV_EVENT_REFR_READY, NULL);
    render_screen();
    lv_timer_create(remote_sync_timer_cb, 250, NULL);
}

void ui_console_switch_tab(ui_tab_t tab) {
    if (s_scan_modal) close_scan_modal();
    g_console.active_tab = tab;
    render_screen();
}

void ui_console_select_fixture(uint8_t fixture_id) {
    if (fixture_id >= FIXTURE_COUNT || !g_console.fixtures[fixture_id].paired) return;
    g_console.selected_fixture_id = fixture_id;
    if (g_console.active_tab != TAB_CONTROL) return;
    if (!s_control_panel || !s_cards[fixture_id]) {
        render_control_page();
        return;
    }
    if (s_ctrl_list) {
        lv_obj_scroll_to_view(s_cards[fixture_id], LV_ANIM_ON);
    }
    s_selection_pending = true;
    render_control_panel();
}

void ui_console_refresh_all(void) {
    render_screen();
}
