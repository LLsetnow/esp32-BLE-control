#include "ui_internal.h"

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

void ui_scroll_init(void) {
    if (!s_scroll_atlas_mem) {
        s_scroll_atlas_mem = heap_caps_aligned_alloc(64, SCROLL_ATLAS_MAX_BYTES,
                                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_scroll_atlas_mem) {
            lv_draw_buf_init(&s_scroll_atlas_buf, 1256, 436, LV_COLOR_FORMAT_RGB565,
                             LV_STRIDE_AUTO, s_scroll_atlas_mem, SCROLL_ATLAS_MAX_BYTES);
        }
    }

}

void ui_scroll_reset(void) {
    if (s_scroll_warm_timer) {
        lv_timer_delete(s_scroll_warm_timer);
        s_scroll_warm_timer = NULL;
    }
    memset(&s_scroll_cache, 0, sizeof(s_scroll_cache));
    s_scroll_atlas_buf.header.w = 0;
    s_scroll_atlas_buf.header.h = 0;
}

bool ui_scroll_cached(lv_obj_t *obj) {
    return obj && obj == s_scroll_cache.scroller;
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

void ui_scroll_cache_invalidate(void) {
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

void ui_scroll_cache_attach(lv_obj_t *scroller, lv_obj_t *live_box, lv_obj_t *snap_img) {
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

void ui_configure_scroll_container(lv_obj_t *obj, lv_dir_t dir, lv_event_cb_t scroll_cb) {
    lv_obj_set_scrollable(obj, true);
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
