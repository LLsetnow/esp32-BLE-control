#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "driver/i2c_master.h"

typedef struct {
    bool pressed;
    int16_t x;
    int16_t y;
} gt911_point_t;

esp_err_t gt911_init(i2c_master_bus_handle_t bus);
void gt911_read(gt911_point_t *out);

// Virtual touch injection for closed-loop automated UI verification
void gt911_inject_set(bool active, bool pressed, int16_t x, int16_t y);
