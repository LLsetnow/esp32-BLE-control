#include "ch422g_io.h"
#include "board_config.h"

#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "CH422G";

static i2c_master_bus_handle_t s_i2c_bus = NULL;
static i2c_master_dev_handle_t s_dev_set = NULL;
static i2c_master_dev_handle_t s_dev_io  = NULL;
static uint8_t s_io_state = 0;

static esp_err_t ch422g_write_raw_io(uint8_t val) {
    // Always enforce USB_SEL = 0 so USB-Serial/JTAG never disconnects
    val &= (uint8_t)(~CH422G_BIT_USB_SEL);
    s_io_state = val;
    if (!s_dev_io) {
        return ESP_ERR_INVALID_STATE;
    }
    return i2c_master_transmit(s_dev_io, &s_io_state, 1, 100);
}

esp_err_t ch422g_init(i2c_master_bus_handle_t *out_bus) {
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = PIN_I2C_SDA,
        .scl_io_num = PIN_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .intr_priority = 0,
        .trans_queue_depth = 0,
        .flags = {
            .enable_internal_pullup = true,
        },
    };
    esp_err_t err = i2c_new_master_bus(&bus_cfg, &s_i2c_bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2c_new_master_bus failed: %s", esp_err_to_name(err));
        return err;
    }

    i2c_device_config_t set_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = CH422G_ADDR_WR_SET,
        .scl_speed_hz = I2C_MASTER_FREQ_HZ,
    };
    err = i2c_master_bus_add_device(s_i2c_bus, &set_cfg, &s_dev_set);
    if (err != ESP_OK) return err;

    i2c_device_config_t io_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = CH422G_ADDR_WR_IO,
        .scl_speed_hz = I2C_MASTER_FREQ_HZ,
    };
    err = i2c_master_bus_add_device(s_i2c_bus, &io_cfg, &s_dev_io);
    if (err != ESP_OK) return err;

    // Enable push-pull output mode on IO0..IO7 (WR_SET bit 0 = IO_OE)
    uint8_t mode_val = 0x01;
    err = i2c_master_transmit(s_dev_set, &mode_val, 1, 100);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to write WR_SET: %s", esp_err_to_name(err));
        return err;
    }

    // Safe default: TP_RST=1, LCD_BL=1, LCD_RST=1, SD_CS=1, USB_SEL=0
    uint8_t init_io = CH422G_BIT_TP_RST | CH422G_BIT_LCD_BL | CH422G_BIT_LCD_RST | CH422G_BIT_SD_CS;
    err = ch422g_write_raw_io(init_io);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to write initial IO state: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "Initialized OK (IO=0x%02X, USB_SEL=0)", s_io_state);
    if (out_bus) *out_bus = s_i2c_bus;
    return ESP_OK;
}

esp_err_t ch422g_set_backlight(bool on) {
    uint8_t next = on ? (s_io_state | CH422G_BIT_LCD_BL) : (s_io_state & (uint8_t)(~CH422G_BIT_LCD_BL));
    return ch422g_write_raw_io(next);
}

esp_err_t ch422g_reset_lcd(void) {
    ch422g_write_raw_io(s_io_state & (uint8_t)(~CH422G_BIT_LCD_RST));
    vTaskDelay(pdMS_TO_TICKS(20));
    ch422g_write_raw_io(s_io_state | CH422G_BIT_LCD_RST);
    vTaskDelay(pdMS_TO_TICKS(100));
    return ESP_OK;
}

esp_err_t ch422g_reset_touch_int_low(void) {
    // Hold INT low during GT911 reset so GT911 latches I2C address 0x5D
    gpio_config_t io_out = {
        .pin_bit_mask = (1ULL << PIN_TOUCH_INT),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io_out);
    gpio_set_level(PIN_TOUCH_INT, 0);
    vTaskDelay(pdMS_TO_TICKS(10));

    ch422g_write_raw_io(s_io_state & (uint8_t)(~CH422G_BIT_TP_RST));
    vTaskDelay(pdMS_TO_TICKS(50));

    ch422g_write_raw_io(s_io_state | CH422G_BIT_TP_RST);
    vTaskDelay(pdMS_TO_TICKS(120));

    gpio_config_t io_in = {
        .pin_bit_mask = (1ULL << PIN_TOUCH_INT),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io_in);
    vTaskDelay(pdMS_TO_TICKS(50));
    return ESP_OK;
}

i2c_master_bus_handle_t ch422g_get_i2c_bus(void) {
    return s_i2c_bus;
}
