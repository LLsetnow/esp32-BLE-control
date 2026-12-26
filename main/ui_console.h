#pragma once

#include <stdint.h>
#include "fixture_model.h"

void ui_console_init(void);
void ui_console_switch_tab(ui_tab_t tab);
void ui_console_select_fixture(uint8_t fixture_id);
void ui_console_show_toast(const char *msg);
void ui_console_refresh_all(void);
void ui_console_notify_remote_state(void);
