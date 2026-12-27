#pragma once

// Keep arithmetic signed until the result fits the destination field.
static inline int slider_step(int current, int direction, int step, int min, int max) {
    int next = current + direction * step;
    return next < min ? min : next > max ? max : next;
}
