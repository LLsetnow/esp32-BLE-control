#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "amaran_profile.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AMARAN_VENDOR_COMPANY_ID   0x0211
#define AMARAN_VENDOR_OPCODE_BYTE  0x26
#define AMARAN_GROUP_ALL           0xC000
#define AMARAN_BROADCAST           0xFFFF

typedef struct {
    bool valid;
    bool presence_only;     // fresh response, no current mode values
    bool on;
    bool is_hs;
    uint16_t intensity;    // 0..1000
    uint16_t cct_kelvin;   // CCT mode (e.g. 2700..6500)
    int gm;                // -10..+10 (0 neutral)
    uint16_t hue;          // 0..360
    uint8_t sat;           // 0..100
    uint8_t command_type;  // raw p[9] & 0x7f
} amaran_status_t;

typedef struct {
    bool valid;
    uint8_t protocol_version;
    uint8_t function;
    uint8_t led_type;
    amaran_light_kind_t kind;
    uint16_t min_k;
    uint16_t max_k;
} amaran_version_t;

uint8_t *amaran_telink_onoff(bool on, uint8_t out[10]);
uint8_t *amaran_telink_brightness(uint16_t intensity_0_1000, uint8_t out[10]);
uint8_t *amaran_telink_cct(uint16_t kelvin, uint16_t intensity_0_1000,
                           int gm_offset_neg10_pos10, uint8_t out[10]);
uint8_t *amaran_telink_hsi(uint16_t hue_deg, uint8_t saturation_0_100,
                           uint16_t intensity_0_1000, uint8_t out[10]);
uint8_t *amaran_telink_status_request(uint8_t out[10]);
uint8_t *amaran_telink_version_request(uint8_t out[10]);
bool amaran_telink_decode_status(const uint8_t p[10], amaran_status_t *out);
bool amaran_telink_decode_version(const uint8_t p[10], amaran_version_t *out);

#ifdef __cplusplus
}
#endif
