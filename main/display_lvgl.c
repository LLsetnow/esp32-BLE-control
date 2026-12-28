#include "display_lvgl.h"
#include "board_config.h"
#include "gt911_touch.h"

#include <string.h>
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "DISPLAY";

static esp_lcd_panel_handle_t s_panel = NULL;
static lv_display_t *s_disp = NULL;
static lv_indev_t *s_indev = NULL;
static SemaphoreHandle_t s_lvgl_mutex = NULL;
static SemaphoreHandle_t s_sem_vsync_end = NULL;
static SemaphoreHandle_t s_sem_gui_ready = NULL;
static SemaphoreHandle_t s_sem_init_done = NULL;

static void *s_fb0 = NULL;
static void *s_fb1 = NULL;
static const void *s_displayed_fb = NULL;
static const void *s_pending_fb = NULL;
static volatile display_stats_t s_stats;
static display_ui_init_cb_t s_ui_init_cb = NULL;
static esp_err_t s_init_result = ESP_FAIL;

static bool IRAM_ATTR on_rgb_vsync_event(esp_lcd_panel_handle_t panel,
                                         const esp_lcd_rgb_panel_event_data_t *edata,
                                         void *user_ctx) {
    (void)panel;
    (void)edata;
    (void)user_ctx;
    s_stats.vsync++;
    return false;
}

static bool IRAM_ATTR on_frame_complete(esp_lcd_panel_handle_t panel,
                                        const esp_lcd_rgb_panel_event_data_t *edata,
                                        void *user_ctx) {
    (void)panel;
    (void)edata;
    (void)user_ctx;
    s_stats.frames++;
    BaseType_t high_task_awoken = pdFALSE;
    if (s_sem_gui_ready && s_sem_vsync_end &&
        xSemaphoreTakeFromISR(s_sem_gui_ready, &high_task_awoken) == pdTRUE) {
        xSemaphoreGiveFromISR(s_sem_vsync_end, &high_task_awoken);
    }
    return high_task_awoken == pdTRUE;
}

static uint32_t lvgl_now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

// DIRECT mode waits before synchronizing dirty regions into the old front
// buffer. Leave the time between submission and reuse free for touch events.
static void lvgl_wait_for_flip(lv_display_t *disp) {
    (void)disp;
    if (!s_pending_fb) return;
    if (xSemaphoreTake(s_sem_vsync_end, pdMS_TO_TICKS(100)) != pdTRUE) {
        s_stats.timeouts++;
        ESP_LOGW(TAG, "LCD frame completion timeout");
    }
    s_displayed_fb = s_pending_fb;
    s_pending_fb = NULL;
}

static void lvgl_flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map) {
    (void)area;
    if (!lv_display_flush_is_last(disp)) {
        lv_display_flush_ready(disp);
        return;
    }
    ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(s_panel, 0, 0, LCD_H_RES, LCD_V_RES, px_map));
    s_pending_fb = px_map;
    s_stats.flips++;
    xSemaphoreGive(s_sem_gui_ready);
}

static void lvgl_touch_read_cb(lv_indev_t *indev, lv_indev_data_t *data) {
    (void)indev;
    gt911_point_t pt;
    gt911_read(&pt);
    s_stats.reads++;
    data->point.x = pt.x;
    data->point.y = pt.y;
    data->state = pt.pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static esp_err_t init_rgb_panel_on_core1(void) {
    esp_lcd_rgb_panel_config_t panel_cfg = {
        .clk_src = LCD_CLK_SRC_DEFAULT,
        .timings = {
            .pclk_hz = LCD_PCLK_HZ,
            .h_res = LCD_H_RES,
            .v_res = LCD_V_RES,
            .hsync_pulse_width = LCD_HSYNC_PULSE_WIDTH,
            .hsync_back_porch = LCD_HSYNC_BACK_PORCH,
            .hsync_front_porch = LCD_HSYNC_FRONT_PORCH,
            .vsync_pulse_width = LCD_VSYNC_PULSE_WIDTH,
            .vsync_back_porch = LCD_VSYNC_BACK_PORCH,
            .vsync_front_porch = LCD_VSYNC_FRONT_PORCH,
            .flags = {
                .pclk_active_neg = 1,
            },
        },
        .data_width = 16,
        .in_color_format = LCD_COLOR_FMT_RGB565,
        .out_color_format = LCD_COLOR_FMT_RGB565,
        .num_fbs = 2,
        .bounce_buffer_size_px = LCD_BOUNCE_BUFFER_PX,
        .dma_burst_size = 64,
        .hsync_gpio_num = PIN_LCD_HSYNC,
        .vsync_gpio_num = PIN_LCD_VSYNC,
        .de_gpio_num = PIN_LCD_DE,
        .pclk_gpio_num = PIN_LCD_PCLK,
        .disp_gpio_num = PIN_LCD_DISP,
        .data_gpio_nums = {
            PIN_LCD_DATA0,  PIN_LCD_DATA1,  PIN_LCD_DATA2,  PIN_LCD_DATA3,
            PIN_LCD_DATA4,  PIN_LCD_DATA5,  PIN_LCD_DATA6,  PIN_LCD_DATA7,
            PIN_LCD_DATA8,  PIN_LCD_DATA9,  PIN_LCD_DATA10, PIN_LCD_DATA11,
            PIN_LCD_DATA12, PIN_LCD_DATA13, PIN_LCD_DATA14, PIN_LCD_DATA15,
        },
        .flags = {
            .fb_in_psram = 1,
        },
    };

    esp_err_t err = esp_lcd_new_rgb_panel(&panel_cfg, &s_panel);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_lcd_new_rgb_panel failed: %s", esp_err_to_name(err));
        return err;
    }

    esp_lcd_rgb_panel_event_callbacks_t cbs = {
        .on_vsync = on_rgb_vsync_event,
        .on_frame_buf_complete = on_frame_complete,
    };
    ESP_ERROR_CHECK(esp_lcd_rgb_panel_register_event_callbacks(s_panel, &cbs, NULL));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(s_panel));

    ESP_ERROR_CHECK(esp_lcd_rgb_panel_get_frame_buffer(s_panel, 2, &s_fb0, &s_fb1));
    memset(s_fb0, 0, LCD_FRAME_BYTES);
    memset(s_fb1, 0, LCD_FRAME_BYTES);
    s_displayed_fb = s_fb0;

    ESP_LOGI(TAG, "RGB565 800x480 ready on Core %d (fb0=%p, fb1=%p, bounce=%d lines)",
             xPortGetCoreID(), s_fb0, s_fb1, LCD_BOUNCE_BUFFER_PX / LCD_H_RES);
    return ESP_OK;
}

static void lvgl_ui_task(void *arg) {
    (void)arg;

    s_init_result = init_rgb_panel_on_core1();
    if (s_init_result != ESP_OK) {
        xSemaphoreGive(s_sem_init_done);
        vTaskDelete(NULL);
        return;
    }

    lv_init();

    lv_tick_set_cb(lvgl_now_ms);

    s_disp = lv_display_create(LCD_H_RES, LCD_V_RES);
    lv_display_set_color_format(s_disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(s_disp, s_fb0, s_fb1, LCD_FRAME_BYTES, LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(s_disp, lvgl_flush_cb);
    lv_display_set_flush_wait_cb(s_disp, lvgl_wait_for_flip);
    lv_timer_set_period(lv_display_get_refr_timer(s_disp), 16);

    s_indev = lv_indev_create();
    lv_indev_set_type(s_indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_display(s_indev, s_disp);
    lv_indev_set_read_cb(s_indev, lvgl_touch_read_cb);
    lv_timer_set_period(lv_indev_get_read_timer(s_indev), 10);
    lv_indev_set_scroll_limit(s_indev, 6);
    // Step buttons repeat after a short hold. Scene saving has its own 1.2 s timer.
    lv_indev_set_long_press_time(s_indev, 350);
    lv_indev_set_long_press_repeat_time(s_indev, 90);

    if (display_lvgl_lock(2000)) {
        if (s_ui_init_cb) {
            s_ui_init_cb();
        }
        lv_refr_now(s_disp);
        lvgl_wait_for_flip(s_disp);
        display_lvgl_unlock();
    }

    s_init_result = ESP_OK;
    xSemaphoreGive(s_sem_init_done);

    for (;;) {
        uint32_t delay_ms = 10;
        if (display_lvgl_lock(100)) {
            delay_ms = lv_timer_handler();
            display_lvgl_unlock();
        }
        if (delay_ms < 1) delay_ms = 1;
        if (delay_ms > 20) delay_ms = 20;
        vTaskDelay(pdMS_TO_TICKS(delay_ms));
    }
}

esp_err_t display_lvgl_start(display_ui_init_cb_t ui_init_cb) {
    s_ui_init_cb = ui_init_cb;
    s_lvgl_mutex = xSemaphoreCreateRecursiveMutex();
    s_sem_vsync_end = xSemaphoreCreateBinary();
    s_sem_gui_ready = xSemaphoreCreateBinary();
    s_sem_init_done = xSemaphoreCreateBinary();
    if (!s_lvgl_mutex || !s_sem_vsync_end || !s_sem_gui_ready || !s_sem_init_done) {
        return ESP_ERR_NO_MEM;
    }

    // Core 1 dedicated to LCD DMA ISR + LVGL UI rendering per PLAN.md
    BaseType_t ok = xTaskCreatePinnedToCore(lvgl_ui_task, "lvgl_ui_task", 12288, NULL, 5, NULL, 1);
    if (ok != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    xSemaphoreTake(s_sem_init_done, pdMS_TO_TICKS(5000));
    return s_init_result;
}

bool display_lvgl_lock(uint32_t timeout_ms) {
    if (!s_lvgl_mutex) return false;
    return xSemaphoreTakeRecursive(s_lvgl_mutex, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

void display_lvgl_unlock(void) {
    if (s_lvgl_mutex) {
        xSemaphoreGiveRecursive(s_lvgl_mutex);
    }
}

bool display_lvgl_capture_fb(uint16_t *dst_rgb565, uint32_t timeout_ms) {
    if (!dst_rgb565 || !s_displayed_fb) return false;
    if (!display_lvgl_lock(timeout_ms)) return false;

    // Ensure any pending UI invalidations are flushed to the displayed hardware FB
    if (s_disp) {
        lv_refr_now(s_disp);
        lvgl_wait_for_flip(s_disp);
    }
    const void *src = (const void *)s_displayed_fb;
    memcpy(dst_rgb565, src, LCD_FRAME_BYTES);

    display_lvgl_unlock();
    return true;
}

display_stats_t display_lvgl_get_stats(void) {
    return s_stats;
}

lv_display_t *display_lvgl_get_disp(void) {
    return s_disp;
}
