#include "amaran_telink.h"

#include <string.h>

static uint8_t telink_checksum(const uint8_t p[10]) {
    uint16_t s = 0;
    for (int i = 1; i < 10; i++) s += p[i];
    return (uint8_t)(s & 0xFF);
}

uint8_t *amaran_telink_status_request(uint8_t out[10]) {
    memset(out, 0, 10);
    out[9] = 0x0E;
    out[0] = telink_checksum(out);
    return out;
}

uint8_t *amaran_telink_version_request(uint8_t out[10]) {
    memset(out, 0, 10);
    // CMD_VERSION = 0x00 (read), checksum = 0x00.
    return out;
}

static uint32_t telink_bits(const uint8_t p[10], int start, int width) {
    uint32_t out = 0;
    for (int i = 0; i < width; ++i) {
        int pos = start + i;
        if ((p[pos >> 3] >> (pos & 7)) & 1u) out |= (1u << i);
    }
    return out;
}

bool amaran_telink_decode_version(const uint8_t p[10], amaran_version_t *out) {
    if (!p || !out) return false;
    memset(out, 0, sizeof(*out));
    if (p[0] != telink_checksum(p)) return false;
    if ((p[9] & 0x7F) != 0x00) return false;

    uint8_t function = (uint8_t)telink_bits(p, 62, 4);
    uint8_t cct_low = (uint8_t)telink_bits(p, 50, 7);
    uint8_t cct_high = (uint8_t)telink_bits(p, 43, 7);
    if (function == 0 && cct_low != cct_high) {
        cct_low = 56;
        cct_high = 56;
    }
    uint16_t min_k = (uint16_t)(cct_low * 100u);
    uint16_t max_k = (uint16_t)(cct_high * 100u);
    if (min_k < 1500 || max_k < min_k || max_k > 20000) return false;

    out->valid = true;
    out->protocol_version = (uint8_t)telink_bits(p, 66, 6);
    out->function = function;
    out->led_type = (uint8_t)telink_bits(p, 57, 5);
    out->kind = function >= 2 ? AMARAN_KIND_RGB_CCT : AMARAN_KIND_BI_COLOR;
    out->min_k = min_k;
    out->max_k = max_k;
    return true;
}

uint8_t *amaran_telink_onoff(bool on, uint8_t out[10]) {
    memset(out, 0, 10);
    out[8] = on ? 0x01 : 0x00;
    out[9] = 0x8C;
    out[0] = telink_checksum(out);
    return out;
}

uint8_t *amaran_telink_brightness(uint16_t intensity_0_1000, uint8_t out[10]) {
    uint16_t v = intensity_0_1000 > 1000 ? 1000 : intensity_0_1000;
    memset(out, 0, 10);
    out[7] = (uint8_t)((v & 3) << 6);
    out[8] = (uint8_t)((v >> 2) & 0xFF);
    out[9] = 0x8F;
    out[0] = telink_checksum(out);
    return out;
}

uint8_t *amaran_telink_cct(uint16_t kelvin, uint16_t intensity_0_1000,
                           int gm_offset_neg10_pos10, uint8_t out[10]) {
    int v = intensity_0_1000 > 1000 ? 1000 : intensity_0_1000;
    if (v < 0) v = 0;

    int tcct = ((int)kelvin + 5) / 10; // kelvin/10 (80..2000)
    if (tcct < 80) tcct = 80;
    if (tcct > 2000) tcct = 2000;

    int g = gm_offset_neg10_pos10 + 10; // -10..+10 -> 0..20 (neutral 10)
    if (g < 0) g = 0;
    if (g > 20) g = 20;
    int gm_flag = 0;

    uint64_t low64 = ((uint64_t)(v & 0x03)) << 62;
    uint16_t high16 = (uint16_t)(0x8200 | ((v >> 2) & 0xFF));
    if (tcct < 1001) {
        low64 |= (uint64_t)tcct << 52;
        high16 |= (uint16_t)((tcct >> 12) & 0xFF);
    } else {
        low64 |= ((uint64_t)((tcct + 0x18) & 0x3FF)) << 52;
        low64 |= 0x0000040000000000ULL;
    }
    low64 |= (uint64_t)(gm_flag & 0x01) << 43;
    low64 |= (uint64_t)(g & 0x7F) << 45;

    for (int i = 0; i < 8; i++) out[i] = (uint8_t)((low64 >> (i * 8)) & 0xFF);
    out[8] = (uint8_t)(high16 & 0xFF);
    out[9] = (uint8_t)((high16 >> 8) & 0xFF);
    out[0] = telink_checksum(out);
    return out;
}

uint8_t *amaran_telink_hsi(uint16_t hue_deg, uint8_t saturation_0_100,
                           uint16_t intensity_0_1000, uint8_t out[10]) {
    uint16_t v = intensity_0_1000 > 1000 ? 1000 : intensity_0_1000;
    uint16_t h = hue_deg > 360 ? 360 : hue_deg;
    h &= 0x1FF;
    uint8_t s = saturation_0_100 > 100 ? 100 : saturation_0_100;
    s &= 0x7F;

    memset(out, 0, 10);
    out[5] = (uint8_t)((s & 3) << 6);
    out[6] = (uint8_t)(((h & 7) << 5) | ((s >> 2) & 0x1F));
    out[7] = (uint8_t)(((h >> 3) & 0x3F) | ((v & 3) << 6));
    out[8] = (uint8_t)((v >> 2) & 0xFF);
    out[9] = 0x81;
    out[0] = telink_checksum(out);
    return out;
}

bool amaran_telink_decode_status(const uint8_t p[10], amaran_status_t *out) {
    memset(out, 0, sizeof(*out));
    if (p[0] != telink_checksum(p)) {
        return false;
    }

    uint8_t cmd = p[9] & 0x7F;
    out->command_type = cmd;

    uint64_t low64 = 0;
    for (int i = 0; i < 8; i++) {
        low64 |= (uint64_t)p[i] << (i * 8);
    }
    uint16_t high16 = (uint16_t)p[8] | ((uint16_t)p[9] << 8);

    out->on = ((low64 >> 8) & 0x01) != 0;

    if (cmd == 0x02) { // CCT status reply
        out->is_hs = false;
        int cct_raw = (int)((low64 >> 52) & 0x3FF);
        int cct_flag = (int)((low64 >> 42) & 0x01);
        int telink_cct = cct_flag ? cct_raw + 1000 : cct_raw;
        out->cct_kelvin = (uint16_t)(telink_cct * 10);
        out->intensity = (uint16_t)((((uint32_t)high16 << 2) |
                                     (uint32_t)((low64 >> 62) & 0x03)) & 0x3FF);
        int gm_raw = (int)((low64 >> 45) & 0x7F);
        int gm = gm_raw - 10;
        if (gm < -10) gm = -10;
        if (gm > 10) gm = 10;
        out->gm = gm;
        out->valid = true;
        return true;
    }

    if (cmd == 0x01) { // HSI status reply
        out->is_hs = true;
        uint16_t sat = (uint16_t)(((p[6] & 0x1F) << 2) | ((p[5] >> 6) & 0x03));
        uint16_t hue = (uint16_t)(((p[7] & 0x3F) << 3) | ((p[6] >> 5) & 0x07));
        uint16_t v   = (uint16_t)(((uint16_t)p[8] << 2) | ((p[7] >> 6) & 0x03));
        out->sat = (uint8_t)(sat > 100 ? 100 : sat);
        out->hue = hue > 360 ? 360 : hue;
        out->intensity = v > 1000 ? 1000 : v;
        out->valid = true;
        return true;
    }

    return false;
}
