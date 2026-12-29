#pragma once

#include "fixture_model.h"

// Owned by startup and then LVGL. Only access inside the recursive UI lock.
extern console_state_t g_console;
void fixture_state_drain(void);
void fixture_state_invalidate(uint8_t slot);
