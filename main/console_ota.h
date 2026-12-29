#pragma once
#include <stdbool.h>
#include "esp_err.h"

bool console_ota_available(void);
bool console_ota_active(void);
bool console_ota_take_request(void);
void console_ota_request(void);
void console_ota_cancel(void);
void console_ota_run(void);
void console_ota_check_boot(bool healthy);
