#pragma once
#include <stdint.h>
#include <stdbool.h>
// A single dim-only pulse. Never turns an off lamp on or increases intensity.
static inline bool fixture_pulse_level(uint8_t original, uint8_t *level) {
    if (!level || original < 2 || original > 100) return false;
    *level = original / 2;
    return true;
}
