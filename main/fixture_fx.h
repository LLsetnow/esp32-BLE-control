#pragma once

#include "fixture_model.h"

// Index order is persisted in existing scene snapshots.
enum { FX_LIGHTNING, FX_TV, FX_BULB, FX_POLICE, FX_FIRE, FX_BREATHE };

// Sample a Sidus frame without modifying the user settings or the model.
bool fixture_fx_sample(const fixture_t *f, const amaran_profile_t *profile,
                       uint8_t master, uint32_t elapsed_ms, uint8_t out[10]);
