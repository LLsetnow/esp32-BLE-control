#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "amaran_profile.h"

typedef enum {
    BRAND_UNKNOWN,
    BRAND_AMARAN,
    BRAND_SIDUS,  // Ecosystem only, e.g. SLCK Light
    BRAND_GODOX,
    BRAND_CONFLICT,
} fixture_brand_t;

typedef struct {
    fixture_brand_t brand;
    const amaran_profile_t *profile;  // shared CCT and color capabilities
    bool manual;
    bool can_confirm;
} fixture_identity_t;

fixture_identity_t fixture_identify(const char *name, bool confirmed_ml100bi, amaran_model_t paired);
bool fixture_can_pair_sidus(fixture_identity_t id, uint8_t bearer, const uint8_t uuid[16]);
bool fixture_sidus_report(const uint8_t addr[6], const uint8_t *data, size_t len);
