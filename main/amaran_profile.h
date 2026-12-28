#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    AMARAN_KIND_RGB_CCT = 0,
    AMARAN_KIND_BI_COLOR = 1,
    AMARAN_KIND_UNKNOWN = 2,
} amaran_light_kind_t;

// Stable IDs stored in NVS. Zero also means "use automatic identification".
// Never renumber existing values (0..7) so persisted NVS overrides remain valid.
typedef enum {
    AMARAN_UNKNOWN = 0,
    AMARAN_ACE_25C = 1,
    AMARAN_ACE_25X = 2,
    AMARAN_PANO_120C = 3,
    AMARAN_150C = 4,
    AMARAN_300C = 5,
    AMARAN_60X = 6,
    AMARAN_60X_S = 7,
    AMARAN_PANO_60C = 8,
    AMARAN_RAY_60C = 9,
    AMARAN_RAY_120C = 10,
    AMARAN_RAY_360C = 11,
    AMARAN_RAY_660C = 12,
    AMARAN_200C = 13,
    AMARAN_100X = 14,
    AMARAN_100X_S = 15,
    AMARAN_200X = 16,
    AMARAN_200X_S = 17,
    AMARAN_300X = 18,
    AMARAN_60D = 19,
    AMARAN_60D_S = 20,
    AMARAN_100D = 21,
    AMARAN_100D_S = 22,
    AMARAN_200D = 23,
    AMARAN_200D_S = 24,
    AMARAN_P60C = 25,
    AMARAN_P60X = 26,
    AMARAN_P40X = 27,
    AMARAN_F21C = 28,
    AMARAN_F21X = 29,
    AMARAN_F22C = 30,
    AMARAN_F22X = 31,
    AMARAN_T2C = 32,
    AMARAN_T4C = 33,
    AMARAN_PT1C = 34,
    AMARAN_PT2C = 35,
    AMARAN_PT4C = 36,
    AMARAN_SM5C = 37,
    AMARAN_GO = 38,
    AMARAN_VERGE = 39,
    AMARAN_VERGE_MAX = 40,
    AMARAN_HALO_60X = 41,
    AMARAN_HALO_100X = 42,
    AMARAN_HALO_200X = 43,
    AMARAN_HALO_300X = 44,
    AMARAN_HALO_600X = 45,
    AMARAN_MODEL_COUNT
} amaran_model_t;

typedef enum {
    GM_NONE,
    GM_STEPS,    // -10..10
    GM_TENTHS,   // -1.0..1.0
    GM_RANGE_50,
    GM_RANGE_100,
} amaran_gm_scale_t;

typedef struct {
    const char *name;
    amaran_light_kind_t kind;
    uint16_t min_k;
    uint16_t max_k;
    amaran_gm_scale_t gm;
} amaran_profile_t;

amaran_model_t amaran_identify(const char *name);
amaran_model_t amaran_identify_code(const char *code5);
amaran_model_t amaran_identify_uuid(const uint8_t uuid[16], const uint8_t addr[6]);
bool amaran_uuid_is_sidus(const uint8_t uuid[16], const uint8_t addr[6]);
const char *amaran_product_code(amaran_model_t model);
const amaran_profile_t *amaran_profile(amaran_model_t model);
uint16_t amaran_limit_cct(const amaran_profile_t *profile, uint16_t kelvin);
