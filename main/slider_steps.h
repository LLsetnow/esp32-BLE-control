#pragma once

// The 150c reports whole 100 K steps even though Telink encodes tens of kelvin.
#define CCT_STEP_K 100

// Keep arithmetic signed until the result fits the destination field.
static inline int slider_step(int current, int direction, int step, int min, int max) {
    int next = current + direction * step;
    return next < min ? min : next > max ? max : next;
}
