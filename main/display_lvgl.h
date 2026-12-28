#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "lvgl.h"

typedef void (*display_ui_init_cb_t)(void);

esp_err_t display_lvgl_start(display_ui_init_cb_t ui_init_cb);
bool display_lvgl_lock(uint32_t timeout_ms);
void display_lvgl_unlock(void);

// Copies the exact currently displayed 800x480 RGB565 hardware LCD framebuffer
bool display_lvgl_capture_fb(uint16_t *dst_rgb565, uint32_t timeout_ms);
typedef struct {
    uint32_t vsync;   // Physical panel scans
    uint32_t frames;  // Completed bounce-buffer frames
    uint32_t flips;   // New LVGL frames submitted
    uint32_t reads;   // Touch samples
    uint32_t timeouts;
} display_stats_t;

display_stats_t display_lvgl_get_stats(void);
lv_display_t *display_lvgl_get_disp(void);
