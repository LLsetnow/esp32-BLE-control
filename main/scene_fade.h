#pragma once

#include <stdbool.h>
#include <stdint.h>

// Called under the UI lock. Time is monotonic and wraps at UINT32_MAX.
void scene_fade_start(uint8_t scene, uint16_t duration_ms, uint32_t now);
bool scene_fade_tick(uint32_t now);
void scene_fade_cancel(void);
bool scene_fade_active(void);
