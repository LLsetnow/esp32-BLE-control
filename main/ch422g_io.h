#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "driver/i2c_master.h"

esp_err_t ch422g_init(i2c_master_bus_handle_t *out_bus);
esp_err_t ch422g_set_backlight(bool on);
esp_err_t ch422g_reset_lcd(void);
esp_err_t ch422g_reset_touch_int_low(void);
i2c_master_bus_handle_t ch422g_get_i2c_bus(void);
