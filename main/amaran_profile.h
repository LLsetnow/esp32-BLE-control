#pragma once

#include <stdint.h>

typedef enum {
    AMARAN_KIND_RGB_CCT = 0,
    AMARAN_KIND_BI_COLOR = 1,
    AMARAN_KIND_UNKNOWN = 2,
} amaran_light_kind_t;

// Stable IDs stored in NVS. Zero also means "use automatic identification".
typedef enum {
    AMARAN_UNKNOWN = 0,
    AMARAN_ACE_25C = 1,
    AMARAN_ACE_25X = 2,
    AMARAN_PANO_120C = 3,
    AMARAN_150C = 4,
    AMARAN_300C = 5,
    AMARAN_60X = 6,
    AMARAN_60X_S = 7,
    AMARAN_MODEL_COUNT
} amaran_model_t;

typedef enum {
    GM_NONE,
    GM_STEPS,    // -10..10
    GM_TENTHS,   // -1.0..1.0
} amaran_gm_scale_t;

typedef struct {
    const char *name;
    amaran_light_kind_t kind;
    uint16_t min_k;
    uint16_t max_k;
    amaran_gm_scale_t gm;
} amaran_profile_t;

amaran_model_t amaran_identify(const char *name);
const amaran_profile_t *amaran_profile(amaran_model_t model);
uint16_t amaran_limit_cct(const amaran_profile_t *profile, uint16_t kelvin);
uint16_t amaran_cct_preset(const amaran_profile_t *profile, unsigned index);
