#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

// GATT write with response. Acknowledgement follows the corresponding flash operation.
enum { OTA_BEGIN = 1, OTA_DATA = 2, OTA_END = 3, OTA_FRAME_BYTES = 512 };
typedef struct {
    uint32_t size;
    uint32_t written;
    bool complete;
} ota_stream_t;

static inline bool ota_stream_accept(ota_stream_t *s, const uint8_t *p, size_t len, uint32_t capacity) {
    if (!p || !len || len > OTA_FRAME_BYTES || s->complete) return false;
    if (p[0] == OTA_END) {
        if (len != 1 || !s->size || s->written != s->size) return false;
        s->complete = true;
        return true;
    }
    if (len < 5) return false;
    uint32_t arg = p[1] | (uint32_t)p[2] << 8 | (uint32_t)p[3] << 16 | (uint32_t)p[4] << 24;
    if (p[0] == OTA_BEGIN) {
        if (s->size || len != 5 || arg < 288 || arg > capacity) return false;
        s->size = arg;
        return true;
    }
    if (p[0] != OTA_DATA || !s->size || len == 5 || arg != s->written ||
        len - 5 > s->size - s->written || (!arg && p[5] != 0xe9)) return false;
    s->written += len - 5;
    return true;
}
