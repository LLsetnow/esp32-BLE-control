#pragma once
#include <assert.h>

static bool ui_locked, ui_busy;
static bool display_lvgl_lock(uint32_t timeout) {
    (void)timeout;
    assert(!ui_locked);
    if (ui_busy) return false;
    ui_locked = true;
    return true;
}
static void display_lvgl_unlock(void) {
    assert(ui_locked);
    ui_locked = false;
}

static int64_t clock_ms = 10000;
static void (*on_delay)(int);
static int64_t esp_timer_get_time(void) { return clock_ms * 1000; }
static void vTaskDelay(int ms) {
    assert(!ui_locked);
    clock_ms += ms;
    if (on_delay) on_delay(ms);
}

#define ESP_LOGI(tag, ...) do { (void)(tag); if (0) printf(__VA_ARGS__); } while (0)
#define ESP_LOGW ESP_LOGI
#define pdMS_TO_TICKS(ms) (ms)
#define pdTRUE 1
#define xPortGetCoreID() 0
#define xTaskCreatePinnedToCore(task, ...) ((void)(task))
typedef void *QueueHandle_t;
static unsigned char queue_data[512];
static size_t item_size;
static bool queued;
static QueueHandle_t xQueueCreate(int length, size_t size) {
    assert(length > 0 && size <= sizeof(queue_data));
    item_size = size;
    return queue_data;
}
static int xQueueSend(QueueHandle_t q, const void *msg, int wait) {
    (void)wait;
    assert(q && !queued);
    memcpy(q, msg, item_size);
    queued = true;
    return pdTRUE;
}
static int xQueueReceive(QueueHandle_t q, void *msg, int wait) {
    (void)wait;
    if (!queued) return 0;
    memcpy(msg, q, item_size);
    queued = false;
    return pdTRUE;
}
typedef bool portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED false
#define portENTER_CRITICAL(lock) do { assert(!*(lock)); *(lock) = true; } while (0)
#define portEXIT_CRITICAL(lock) do { assert(*(lock)); *(lock) = false; } while (0)
