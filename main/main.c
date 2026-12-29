#include "console_ota.h"
#include <stdio.h>
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "amaran_mesh.h"
#include "nanlite_gatt.h"
#include "board_config.h"
#include "ch422g_io.h"
#include "gt911_touch.h"
#include "fixture_model.h"
#include "ble_mock_driver.h"
#include "display_lvgl.h"
#include "ui_console.h"
#include "debug_bridge.h"

static const char *TAG = "MAIN";

void app_main(void) {
    // 1. Start binary-safe USB-Serial-JTAG bridge first for logging + SNAP + MESH CLI
    bool updating = console_ota_take_request();
    debug_bridge_start();

    ESP_LOGI(TAG, "========================================================");
    ESP_LOGI(TAG, "  ESP32-S3-Touch-LCD-4.3 Multi-Brand Lighting Console (rst=%d)", (int)esp_reset_reason());
    ESP_LOGI(TAG, "========================================================");

    // 2. Initialize NVS for scenes & Amaran Mesh keys persistence
    // Preserve pairings if a partition is full or belongs to a newer IDF.
    // Recovery must never silently erase the controller's NVS partition.
    ESP_ERROR_CHECK(nvs_flash_init());

    // 3. Init shared I2C bus + CH422G IO Expander (keeps USB_SEL=0!)
    i2c_master_bus_handle_t i2c_bus = NULL;
    ESP_ERROR_CHECK(ch422g_init(&i2c_bus));
    ch422g_reset_lcd();
    ESP_ERROR_CHECK(ch422g_reset_touch_int_low());

    // 4. Probe GT911 capacitive touch controller
    esp_err_t touch_err = gt911_init(i2c_bus);
    if (updating) {
        console_ota_run();
        return;
    }

    // 5. Load Fixture & Scene model (defaults + NVS)
    console_model_init();

    // 6. Initialize Stage 2 Real Amaran Sidus BLE Mesh on Core 0 (Wi-Fi disabled)
    esp_err_t mesh_err = amaran_mesh_init(ble_driver_on_amaran_status);
    if (mesh_err != ESP_OK) {
        ESP_LOGW(TAG, "Amaran Mesh init returned %s (continuing UI)", esp_err_to_name(mesh_err));
    }
    esp_err_t nl_err = nanlite_gatt_init(ble_driver_on_nanlite_uart_status);
    if (nl_err != ESP_OK) {
        ESP_LOGW(TAG, "Nanlite GATT init returned %s (continuing UI)", esp_err_to_name(nl_err));
    }
    console_model_sync_amaran_cfg();

    // 7. Start Core 0 BLE command dispatcher (60ms throttled queue -> Amaran Mesh)
    ble_mock_driver_start();

    // 8. Start Core 1 800x480 RGB565 Double-FB PSRAM LVGL 9.6 UI
    ESP_ERROR_CHECK(display_lvgl_start(ui_console_init));

    // Ensure backlight is ON after first frame is rendered
    ch422g_set_backlight(true);

    console_ota_check_boot(mesh_err == ESP_OK && nl_err == ESP_OK && touch_err == ESP_OK &&
                           display_lvgl_get_stats().frames > 0);
    ESP_LOGI(TAG, "Ready! PSRAM free=%u KB, SRAM free=%u KB | Mesh=%s",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             amaran_mesh_is_ready() ? "READY" : "AWAITING_KEYS");
}
