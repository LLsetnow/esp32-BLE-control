#include "amaran_profile.h"

#include <ctype.h>
#include <string.h>
#include <strings.h>

// Device specifications and sources are listed in README.md.
static const amaran_profile_t profiles[AMARAN_MODEL_COUNT] = {
    [AMARAN_UNKNOWN]   = {"",          AMARAN_KIND_UNKNOWN,  2700,  6500, GM_NONE},
    [AMARAN_ACE_25C]   = {"Ace 25c",   AMARAN_KIND_RGB_CCT,  2300, 10000, GM_STEPS},
    [AMARAN_ACE_25X]   = {"Ace 25x",   AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE},
    [AMARAN_PANO_120C] = {"Pano 120c", AMARAN_KIND_RGB_CCT,  2300, 10000, GM_STEPS},
    [AMARAN_150C]      = {"150c",      AMARAN_KIND_RGB_CCT,  2500,  7500, GM_TENTHS},
    [AMARAN_300C]      = {"300c",      AMARAN_KIND_RGB_CCT,  2500,  7500, GM_TENTHS},
    [AMARAN_60X]       = {"COB 60x",   AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE},
    [AMARAN_60X_S]     = {"COB 60x S", AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE},
};

const amaran_profile_t *amaran_profile(amaran_model_t model) {
    return &profiles[(unsigned)model < AMARAN_MODEL_COUNT ? model : AMARAN_UNKNOWN];
}

static const char *skip_separators(const char *p) {
    while (*p == ' ' || *p == '-' || *p == '_') ++p;
    return p;
}

amaran_model_t amaran_identify(const char *name) {
    static const struct {
        const char *series;
        const char *code;
        amaran_model_t id;
    } aliases[] = {
        {"ace", "25c", AMARAN_ACE_25C}, {"ace", "25x", AMARAN_ACE_25X},
        {"pano", "120c", AMARAN_PANO_120C},
        {"", "150c", AMARAN_150C}, {"", "300c", AMARAN_300C},
        {"cob", "60x", AMARAN_60X},
    };
    amaran_model_t found = AMARAN_UNKNOWN;
    if (!name) return found;
    for (const char *p = name; *p; ++p) {
        if (p != name && isalnum((unsigned char)p[-1])) continue;
        const char *start = p;
        if (strncasecmp(start, "amaran", 6) == 0) start = skip_separators(start + 6);
        for (size_t i = 0; i < sizeof(aliases) / sizeof(aliases[0]); ++i) {
            const char *code = start;
            size_t n = strlen(aliases[i].series);
            if (n && strncasecmp(code, aliases[i].series, n) == 0) {
                code = skip_separators(code + n);
            } else if (aliases[i].id == AMARAN_PANO_120C) {
                continue; // Ray 120c also exists.
            }
            n = strlen(aliases[i].code);
            if (strncasecmp(code, aliases[i].code, n) != 0) continue;
            const char *end = code + n;
            amaran_model_t id = aliases[i].id;
            if (id == AMARAN_60X) {
                const char *suffix = skip_separators(end);
                if (tolower((unsigned char)*suffix) == 's' && !isalnum((unsigned char)suffix[1])) {
                    id = AMARAN_60X_S;
                    end = suffix + 1;
                }
            }
            if (isalnum((unsigned char)*end)) continue;
            if (found != AMARAN_UNKNOWN && found != id) return AMARAN_UNKNOWN;
            found = id;
        }
    }
    return found;
}

uint16_t amaran_limit_cct(const amaran_profile_t *p, uint16_t kelvin) {
    if (kelvin < p->min_k) return p->min_k;
    if (kelvin > p->max_k) return p->max_k;
    return kelvin;
}

uint16_t amaran_cct_preset(const amaran_profile_t *p, unsigned index) {
    const uint16_t presets[] = {p->min_k, 3200, 4500, 5600, p->max_k};
    return index < 5 ? amaran_limit_cct(p, presets[index]) : p->min_k;
}
