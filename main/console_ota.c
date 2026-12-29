#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "console_ota.h"
#include "ota_transport.h"
#include "ch422g_io.h"
#include "display_lvgl.h"
#include "ui_internal.h"
#include "esp_app_desc.h"
#include "esp_image_format.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include <stdatomic.h>

#define REQUEST_MAGIC 0x4c434f54u
#define TAG "CONSOLE_OTA"
static RTC_DATA_ATTR uint32_t request_token;
static bool active;
static atomic_bool cancelled, approved;
static lv_obj_t *subtitle, *status, *digest, *install, *cancel_button, *progress;
static const esp_partition_t *target;
static esp_ota_handle_t writer;
static bool writing;
static ota_stream_t stream;

bool console_ota_available(void) {
#ifndef CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
    return false;
#endif
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *next = esp_ota_get_next_update_partition(NULL);
    return running && next && running->address != next->address &&
           esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, NULL);
}

// On this S3 a software restart from the display task can be reported as
// a watchdog reset. Use a one-shot timer wake with retained RTC data, so an
// unrelated reset or power cycle never enters the update service.
static void reboot(uint32_t token) {
    request_token = token;
    ch422g_set_backlight(false);
    ESP_ERROR_CHECK(esp_sleep_enable_timer_wakeup(300000));
    esp_deep_sleep_start();
}

void console_ota_request(void) {
    if (!console_ota_available()) return;
    reboot(REQUEST_MAGIC);
}

bool console_ota_take_request(void) {
    active = esp_reset_reason() == ESP_RST_DEEPSLEEP &&
             (esp_sleep_get_wakeup_causes() & BIT(ESP_SLEEP_WAKEUP_TIMER)) &&
             request_token == REQUEST_MAGIC && console_ota_available();
    request_token = 0;
    return active;
}

bool console_ota_active(void) { return active; }
void console_ota_cancel(void) { cancelled = true; }

void console_ota_check_boot(bool healthy) {
    esp_ota_img_states_t state;
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (esp_ota_get_state_partition(running, &state) != ESP_OK ||
        state != ESP_OTA_IMG_PENDING_VERIFY) return;
    if (healthy && esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
        ESP_LOGI(TAG, "Verified boot on %s", running->label);
        return;
    }
    ESP_LOGE(TAG, "Startup checks failed, rolling back");
    ESP_ERROR_CHECK(esp_ota_mark_app_invalid_rollback_and_reboot());
}

static lv_obj_t *label(lv_obj_t *parent, const char *text, const lv_font_t *font, lv_color_t color, int y) {
    lv_obj_t *obj = lv_label_create(parent);
    lv_obj_set_style_text_font(obj, font, 0);
    lv_obj_set_style_text_color(obj, color, 0);
    lv_obj_set_style_text_align(obj, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(obj, text);
    lv_obj_align(obj, LV_ALIGN_TOP_MID, 0, y);
    return obj;
}

static void action(lv_event_t *e) {
    if (lv_event_get_target(e) == install) approved = true;
    else console_ota_cancel();
}

static lv_obj_t *button(lv_obj_t *parent, const char *text, bool confirm) {
    lv_obj_t *btn = lv_obj_create(parent);
    ui_style_clean_box(btn);
    lv_obj_set_size(btn, 238, 56);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_MID, confirm ? 130 : -130, -44);
    lv_obj_set_style_bg_color(btn, confirm ? COL_AMBER : COL_BG_ELEVATED, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(btn, 12, 0);
    lv_obj_set_clickable(btn, true);
    lv_obj_add_event_cb(btn, action, confirm ? LV_EVENT_LONG_PRESSED : LV_EVENT_CLICKED, NULL);
    lv_obj_center(label(btn, text, &ui_font_16, confirm ? COL_BG_SCREEN : COL_TEXT_MAIN, 0));
    return btn;
}

static void draw_screen(void) {
    lv_obj_t *root = lv_screen_active();
    lv_obj_set_style_bg_color(root, COL_BG_SCREEN, 0);
    label(root, UI_OTA_TITLE, &ui_font_20, COL_AMBER, 54);
    subtitle = label(root, UI_OTA_INIT, &ui_font_16, COL_TEXT_MAIN, 122);
    status = label(root, "", &ui_font_16, COL_TEXT_MUTED, 178);
    digest = label(root, "", &ui_font_20, COL_TEXT_MAIN, 244);
    progress = lv_bar_create(root);
    lv_obj_set_size(progress, 432, 10);
    lv_obj_align(progress, LV_ALIGN_CENTER, 0, 8);
    lv_obj_set_style_bg_color(progress, COL_BG_ELEVATED, LV_PART_MAIN);
    lv_obj_set_style_bg_color(progress, COL_AMBER, LV_PART_INDICATOR);
    lv_obj_set_hidden(progress, true);
    cancel_button = button(root, UI_OTA_CANCEL, false);
    lv_obj_align(cancel_button, LV_ALIGN_BOTTOM_MID, 0, -44);
    install = button(root, UI_OTA_INSTALL, true);
    lv_obj_set_hidden(install, true);
}

static void finish(const char *message) {
    if (writing) esp_ota_abort(writer);
    if (display_lvgl_lock(500)) {
        lv_obj_set_hidden(install, true);
        lv_obj_set_hidden(cancel_button, true);
        lv_obj_set_hidden(progress, true);
        lv_label_set_text(status, message);
        display_lvgl_unlock();
    }
    vTaskDelay(pdMS_TO_TICKS(1350));
    reboot(0);
}

static bool review_image(void) {
    esp_app_desc_t desc;
    esp_image_metadata_t image;
    esp_partition_pos_t pos = {.offset = target->address, .size = target->size};
    const esp_app_desc_t *current = esp_app_get_description();
    if (esp_ota_get_partition_description(target, &desc) != ESP_OK ||
        memcmp(desc.project_name, current->project_name, sizeof(desc.project_name)) ||
        esp_image_verify(ESP_IMAGE_VERIFY, &pos, &image) != ESP_OK ||
        image.image_len != stream.size || !image.image.hash_appended) return false;
    char hash[66];
    for (unsigned i = 0; i < 32; ++i)
        snprintf(hash + i * 2 + (i >= 16), 3, "%02x", image.image_digest[i]);
    hash[32] = '\n';
    // Version text is untrusted until the user has checked the digest.
    desc.version[sizeof(desc.version) - 1] = 0;
    for (char *p = desc.version; *p; ++p) if (*p < 32 || *p > 126) *p = '?';
    if (!display_lvgl_lock(500)) return false;
    lv_label_set_text_fmt(subtitle, UI_OTA_VERSION, current->version, desc.version);
    lv_label_set_text(status, UI_OTA_REVIEW);
    lv_label_set_text(digest, hash);
    lv_obj_set_hidden(progress, true);
    lv_obj_align(cancel_button, LV_ALIGN_BOTTOM_MID, -130, -44);
    lv_obj_set_hidden(install, false);
    display_lvgl_unlock();
    return true;
}

static bool process(const ota_request_t *r) {
    if (!ota_stream_accept(&stream, r->data, r->len, target->size)) return false;
    if (r->data[0] == OTA_BEGIN) {
        writing = esp_ota_begin(target, OTA_WITH_SEQUENTIAL_WRITES, &writer) == ESP_OK;
        return writing;
    }
    if (r->data[0] == OTA_END) {
        writing = false; // esp_ota_end releases its handle on success and failure.
        return esp_ota_end(writer) == ESP_OK && review_image();
    }
    if (esp_ota_write(writer, r->data + 5, r->len - 5) != ESP_OK) return false;
    static int last_pct = -1;
    int pct = (int)(100u * stream.written / stream.size);
    if (pct != last_pct && display_lvgl_lock(100)) {
        lv_label_set_text_fmt(status, UI_OTA_RX, (unsigned)pct);
        lv_obj_set_hidden(progress, false);
        lv_bar_set_value(progress, pct, LV_ANIM_OFF);
        display_lvgl_unlock();
        last_pct = pct;
    }
    return true;
}

void console_ota_run(void) {
    ESP_ERROR_CHECK(display_lvgl_start(draw_screen));
    ch422g_set_backlight(true);
    target = esp_ota_get_next_update_partition(NULL);
    if (!target || ota_transport_start() != ESP_OK) finish(UI_OTA_FAILED);
    if (display_lvgl_lock(500)) {
        lv_label_set_text_fmt(subtitle, UI_OTA_CONNECT, ota_transport_name());
        lv_label_set_text(status, UI_OTA_WAIT);
        display_lvgl_unlock();
    }
    ESP_LOGI(TAG, "BLE OTA mode, target %s", target->label);
    int64_t started = esp_timer_get_time(), last = started;
    while (!cancelled) {
        int64_t now = esp_timer_get_time();
        if (now - last > 90000000LL || now - started > 1200000000LL) finish(UI_OTA_TIMEOUT);
        if (stream.complete) {
            if (approved && !cancelled)
                finish(esp_ota_set_boot_partition(target) == ESP_OK ? UI_OTA_SUCCESS : UI_OTA_FAILED);
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (ota_transport_failed()) finish(UI_OTA_FAILED);
        ota_request_t request;
        if (!ota_transport_receive(&request)) continue;
        bool ok = process(&request);
        if (ota_transport_ack(&request, ok) != ESP_OK || !ok) finish(UI_OTA_FAILED);
        last = esp_timer_get_time();
    }
    finish(UI_OTA_CANCELLED);
}
