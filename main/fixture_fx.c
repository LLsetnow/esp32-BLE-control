#include "fixture_fx.h"
#include "amaran_telink.h"

_Static_assert(FX_BREATHE + 1 == FX_COUNT, "FX and scene indices must agree");

// Values are percentages of the channel's effective maximum. Keep even the
// darkest steps distinct from a power command. A zero fader still means zero.
static const uint8_t lightning[] = {100, 8, 67, 4, 4, 4, 4, 4, 4, 4, 90, 14, 4, 4, 4, 4};
static const uint8_t bulb[] = {100, 98, 97, 12, 93, 6, 9, 100, 98, 100, 96, 100, 98, 38, 90, 100};
static const uint8_t tv[] = {82, 88, 48, 57, 52, 94, 76, 68, 39, 38, 55, 85, 91, 69, 72, 64};
static const uint8_t fire[] = {78, 96, 81, 66, 73, 91, 99, 84, 72, 90, 68, 57, 78, 83, 71, 88};

bool fixture_fx_sample(const fixture_t *f, const amaran_profile_t *profile,
                       uint8_t master, uint32_t elapsed_ms, uint8_t out[10]) {
    if (!f || !profile || !out || f->proto != PROTO_AMARAN_MESH ||
        f->type == FIXTURE_TYPE_FLASH || f->mode != LIGHT_MODE_FX || !f->on) return false;
    if (f->fx >= FX_COUNT) return false;
    unsigned peak = fixture_scaled_intensity(f, master);
    if (!peak) {
        // A muted channel needs one stable zero-level frame, even during
        // an effect which normally alternates colours.
        amaran_telink_cct(amaran_limit_cct(profile, f->cct), 0, f->gm / 10, out);
        return true;
    }
    unsigned speed = f->fx_speed >= 1 && f->fx_speed <= 10 ? f->fx_speed : 5;
    unsigned step_ms = 120 + (10 - speed) * 40;
    unsigned i = (elapsed_ms / step_ms) % 16;
    unsigned gain;
    uint16_t kelvin = f->cct;
    int gm = f->gm / 10;
    bool color = false;
    uint16_t hue = 0;
    switch (f->fx) {
    case FX_LIGHTNING:
        gain = lightning[i];
        kelvin = 7600;
        break;
    case FX_TV:
        gain = tv[i];
        kelvin = 4300 + ((i * 7) % 13) * 300;
        break;
    case FX_BULB:
        gain = bulb[i];
        kelvin = 2800;
        break;
    case FX_POLICE: {
        bool blue = (i / 2) % 2;
        gain = (i % 2) ? 12 : 100;
        color = f->type == FIXTURE_TYPE_RGB_CCT;
        hue = blue ? 240 : 0;
        kelvin = blue ? profile->max_k : profile->min_k;
        break;
    }
    case FX_FIRE: {
        unsigned fraction = elapsed_ms % step_ms;
        gain = (fire[i] * (step_ms - fraction) + fire[(i + 1) % 16] * fraction) / step_ms;
        kelvin = 1800 + gain * 14;
        break;
    }
    case FX_BREATHE: {
        // Smoothstep on each half-cycle, including the turnarounds.
        unsigned phase = (elapsed_ms % (step_ms * 16)) * 100 / (step_ms * 8);
        unsigned x = phase > 100 ? 200 - phase : phase;
        gain = 5 + (95 * x * x * (300 - 2 * x) + 500000) / 1000000;
        break;
    }
    default:
        return false;
    }
    uint16_t level = (peak * gain + 5) / 10; // Sidus uses tenths of a percent.
    if (color) amaran_telink_hsi(hue, 100, level, out);
    else amaran_telink_cct(amaran_limit_cct(profile, kelvin), level, gm, out);
    return true;
}
