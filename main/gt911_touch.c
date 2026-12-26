#include "gt911_touch.h"
#include "board_config.h"

#include <ctype.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

static const char *TAG = "GT911";

#define GT911_REG_PRODUCT_ID  0x8140
#define GT911_REG_STATUS      0x814E
#define GT911_REG_POINT1      0x814F

static i2c_master_dev_handle_t s_dev = NULL;
static bool s_ready = false;
static bool s_last_pressed = false;
static int16_t s_last_x = 0;
static int16_t s_last_y = 0;

// Virtual touch override for closed-loop testing
static portMUX_TYPE s_inj_mux = portMUX_INITIALIZER_UNLOCKED;
static bool s_inj_active = false;
static bool s_inj_pressed = false;
static int16_t s_inj_x = 0;
static int16_t s_inj_y = 0;

static esp_err_t gt911_read_reg(i2c_master_dev_handle_t dev, uint16_t reg, uint8_t *buf, size_t len) {
    uint8_t addr_buf[2] = { (uint8_t)(reg >> 8), (uint8_t)(reg & 0xFF) };
    return i2c_master_transmit_receive(dev, addr_buf, sizeof(addr_buf), buf, len, 50);
}

static esp_err_t gt911_write_reg(i2c_master_dev_handle_t dev, uint16_t reg, uint8_t val) {
    uint8_t buf[3] = { (uint8_t)(reg >> 8), (uint8_t)(reg & 0xFF), val };
    return i2c_master_transmit(dev, buf, sizeof(buf), 50);
}

static bool gt911_probe(i2c_master_bus_handle_t bus, uint8_t addr) {
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = I2C_MASTER_FREQ_HZ,
    };
    i2c_master_dev_handle_t dev = NULL;
    if (i2c_master_bus_add_device(bus, &cfg, &dev) != ESP_OK) {
        return false;
    }
    uint8_t id[4] = {0};
    if (gt911_read_reg(dev, GT911_REG_PRODUCT_ID, id, sizeof(id)) == ESP_OK) {
        s_dev = dev;
        ESP_LOGI(TAG, "Found at 0x%02X, Product ID: %c%c%c%c",
                 addr,
                 isprint(id[0]) ? id[0] : '?',
                 isprint(id[1]) ? id[1] : '?',
                 isprint(id[2]) ? id[2] : '?',
                 isprint(id[3]) ? id[3] : '?');
        return true;
    }
    i2c_master_bus_rm_device(dev);
    return false;
}

esp_err_t gt911_init(i2c_master_bus_handle_t bus) {
    if (!bus) return ESP_ERR_INVALID_ARG;
    s_ready = gt911_probe(bus, GT911_ADDR_PRIMARY) || gt911_probe(bus, GT911_ADDR_SECONDARY);
    if (!s_ready) {
        ESP_LOGW(TAG, "Touch controller not detected on 0x5D or 0x14");
        return ESP_ERR_NOT_FOUND;
    }
    gt911_write_reg(s_dev, GT911_REG_STATUS, 0);
    return ESP_OK;
}

void gt911_inject_set(bool active, bool pressed, int16_t x, int16_t y) {
    if (x < 0) x = 0;
    if (x >= LCD_H_RES) x = LCD_H_RES - 1;
    if (y < 0) y = 0;
    if (y >= LCD_V_RES) y = LCD_V_RES - 1;
    portENTER_CRITICAL(&s_inj_mux);
    s_inj_active = active;
    s_inj_pressed = pressed;
    s_inj_x = x;
    s_inj_y = y;
    portEXIT_CRITICAL(&s_inj_mux);
}

void gt911_read(gt911_point_t *out) {
    if (!out) return;

    // Check virtual touch injection first
    bool inj_active = false;
    portENTER_CRITICAL(&s_inj_mux);
    inj_active = s_inj_active;
    if (inj_active) {
        out->pressed = s_inj_pressed;
        out->x = s_inj_x;
        out->y = s_inj_y;
    }
    portEXIT_CRITICAL(&s_inj_mux);
    if (inj_active) {
        return;
    }

    out->pressed = s_last_pressed;
    out->x = s_last_x;
    out->y = s_last_y;
    if (!s_ready || !s_dev) {
        out->pressed = false;
        return;
    }

    uint8_t status = 0;
    if (gt911_read_reg(s_dev, GT911_REG_STATUS, &status, 1) != ESP_OK) {
        return;
    }

    bool buf_ready = (status & 0x80) != 0;
    uint8_t count = status & 0x0F;

    if (!buf_ready) {
        // Hold last state between GT911 ~15ms scan cycles so dragging never flickers
        return;
    }

    if (count > 0 && count <= 5) {
        uint8_t pt[8] = {0};
        if (gt911_read_reg(s_dev, GT911_REG_POINT1, pt, sizeof(pt)) == ESP_OK) {
            int16_t rx = (int16_t)(pt[1] | (pt[2] << 8));
            int16_t ry = (int16_t)(pt[3] | (pt[4] << 8));
            if (rx < 0) rx = 0;
            if (rx >= LCD_H_RES) rx = LCD_H_RES - 1;
            if (ry < 0) ry = 0;
            if (ry >= LCD_V_RES) ry = LCD_V_RES - 1;
            s_last_x = rx;
            s_last_y = ry;
            s_last_pressed = true;
            out->pressed = true;
            out->x = rx;
            out->y = ry;
        }
    } else {
        s_last_pressed = false;
        out->pressed = false;
    }

    gt911_write_reg(s_dev, GT911_REG_STATUS, 0);
}
