#include "amaran_profile.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

// Device specifications and Sidus 5-char product IDs.
// Sources and third-party notices are listed in README.md and THIRD_PARTY_NOTICES.md.
static const amaran_profile_t profiles[AMARAN_MODEL_COUNT] = {
    [AMARAN_UNKNOWN]   = {"",          AMARAN_KIND_UNKNOWN,  2700,  6500, GM_NONE},
    [AMARAN_ACE_25C]   = {"Ace 25c",   AMARAN_KIND_RGB_CCT,  2300, 10000, GM_STEPS},
    [AMARAN_ACE_25X]   = {"Ace 25x",   AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE},
    [AMARAN_PANO_120C] = {"Pano 120c", AMARAN_KIND_RGB_CCT,  2300, 10000, GM_STEPS},
    [AMARAN_150C]      = {"150c",      AMARAN_KIND_RGB_CCT,  2500,  7500, GM_TENTHS},
    [AMARAN_300C]      = {"300c",      AMARAN_KIND_RGB_CCT,  2500,  7500, GM_TENTHS},
    [AMARAN_60X]       = {"COB 60x",   AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE},
    [AMARAN_60X_S]     = {"COB 60x S", AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE},
    [AMARAN_PANO_60C]  = {"Pano 60c",  AMARAN_KIND_RGB_CCT,  2300, 10000, GM_STEPS},
    [AMARAN_RAY_60C]   = {"Ray 60c",   AMARAN_KIND_RGB_CCT,  2300, 10000, GM_STEPS},
    [AMARAN_RAY_120C]  = {"Ray 120c",  AMARAN_KIND_RGB_CCT,  2300, 10000, GM_STEPS},
    [AMARAN_RAY_360C]  = {"Ray 360c",  AMARAN_KIND_RGB_CCT,  2300, 10000, GM_STEPS},
    [AMARAN_RAY_660C]  = {"Ray 660c",  AMARAN_KIND_RGB_CCT,  2300, 10000, GM_STEPS},
    [AMARAN_200C]      = {"200c",      AMARAN_KIND_RGB_CCT,  2500,  7500, GM_TENTHS},
    [AMARAN_100X]      = {"100x",      AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE},
    [AMARAN_100X_S]    = {"100x S",    AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE},
    [AMARAN_200X]      = {"200x",      AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE},
    [AMARAN_200X_S]    = {"200x S",    AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE},
    [AMARAN_300X]      = {"300x",      AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE},
    [AMARAN_60D]       = {"COB 60d",   AMARAN_KIND_BI_COLOR, 5600,  5600, GM_NONE},
    [AMARAN_60D_S]     = {"COB 60d S", AMARAN_KIND_BI_COLOR, 5600,  5600, GM_NONE},
    [AMARAN_100D]      = {"100d",      AMARAN_KIND_BI_COLOR, 5600,  5600, GM_NONE},
    [AMARAN_100D_S]    = {"100d S",    AMARAN_KIND_BI_COLOR, 5600,  5600, GM_NONE},
    [AMARAN_200D]      = {"200d",      AMARAN_KIND_BI_COLOR, 5600,  5600, GM_NONE},
    [AMARAN_200D_S]    = {"200d S",    AMARAN_KIND_BI_COLOR, 5600,  5600, GM_NONE},
    [AMARAN_P60C]      = {"P60c",      AMARAN_KIND_RGB_CCT,  2500,  7500, GM_TENTHS},
    [AMARAN_P60X]      = {"P60x",      AMARAN_KIND_BI_COLOR, 3200,  6500, GM_NONE},
    [AMARAN_P40X]      = {"P40x",      AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE},
    [AMARAN_F21C]      = {"F21c",      AMARAN_KIND_RGB_CCT,  2500,  7500, GM_TENTHS},
    [AMARAN_F21X]      = {"F21x",      AMARAN_KIND_BI_COLOR, 2500,  7500, GM_NONE},
    [AMARAN_F22C]      = {"F22c",      AMARAN_KIND_RGB_CCT,  2500,  7500, GM_TENTHS},
    [AMARAN_F22X]      = {"F22x",      AMARAN_KIND_BI_COLOR, 2500,  7500, GM_NONE},
    [AMARAN_T2C]       = {"T2c",       AMARAN_KIND_RGB_CCT,  2500,  7500, GM_TENTHS},
    [AMARAN_T4C]       = {"T4c",       AMARAN_KIND_RGB_CCT,  2500,  7500, GM_TENTHS},
    [AMARAN_PT1C]      = {"PT1c",      AMARAN_KIND_RGB_CCT,  2700, 10000, GM_TENTHS},
    [AMARAN_PT2C]      = {"PT2c",      AMARAN_KIND_RGB_CCT,  2700, 10000, GM_TENTHS},
    [AMARAN_PT4C]      = {"PT4c",      AMARAN_KIND_RGB_CCT,  2700, 10000, GM_TENTHS},
    [AMARAN_SM5C]      = {"SM5c",      AMARAN_KIND_RGB_CCT,  3200,  6500, GM_TENTHS},
    [AMARAN_GO]        = {"Go",        AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE},
    [AMARAN_VERGE]     = {"Verge",     AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE},
    [AMARAN_VERGE_MAX] = {"Verge Max", AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE},
    [AMARAN_HALO_60X]  = {"Halo 60x",  AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE},
    [AMARAN_HALO_100X] = {"Halo 100x", AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE},
    [AMARAN_HALO_200X] = {"Halo 200x", AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE},
    [AMARAN_HALO_300X] = {"Halo 300x", AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE},
    [AMARAN_HALO_600X] = {"Halo 600x", AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE},
};

static const char *const product_codes[AMARAN_MODEL_COUNT] = {
    [AMARAN_UNKNOWN]   = "",
    [AMARAN_ACE_25C]   = "400U5",
    [AMARAN_ACE_25X]   = "400T5",
    [AMARAN_PANO_120C] = "400X5",
    [AMARAN_150C]      = "400J5",
    [AMARAN_300C]      = "400K5",
    [AMARAN_60X]       = "40075",
    [AMARAN_60X_S]     = "400M5",
    [AMARAN_PANO_60C]  = "400W5",
    [AMARAN_RAY_60C]   = "40145",
    [AMARAN_RAY_120C]  = "40165",
    [AMARAN_RAY_360C]  = "40185",
    [AMARAN_RAY_660C]  = "401A5",
    [AMARAN_200C]      = "400R5",
    [AMARAN_100X]      = "40035",
    [AMARAN_100X_S]    = "400O5",
    [AMARAN_200X]      = "40055",
    [AMARAN_200X_S]    = "400Q5",
    [AMARAN_300X]      = "40195",
    [AMARAN_60D]       = "40065",
    [AMARAN_60D_S]     = "400L5",
    [AMARAN_100D]      = "40025",
    [AMARAN_100D_S]    = "400N5",
    [AMARAN_200D]      = "40045",
    [AMARAN_200D_S]    = "400P5",
    [AMARAN_P60C]      = "40015",
    [AMARAN_P60X]      = "40005",
    [AMARAN_P40X]      = "400S5",
    [AMARAN_F21C]      = "400C5",
    [AMARAN_F21X]      = "400B5",
    [AMARAN_F22C]      = "400E5",
    [AMARAN_F22X]      = "400D5",
    [AMARAN_T2C]       = "40085",
    [AMARAN_T4C]       = "40095",
    [AMARAN_PT1C]      = "400G5",
    [AMARAN_PT2C]      = "400H5",
    [AMARAN_PT4C]      = "400I5",
    [AMARAN_SM5C]      = "400F5",
    [AMARAN_GO]        = "400V5",
    [AMARAN_VERGE]     = "400Y5",
    [AMARAN_VERGE_MAX] = "400Z5",
    [AMARAN_HALO_60X]  = "401B5",
    [AMARAN_HALO_100X] = "401C5",
    [AMARAN_HALO_200X] = "401D5",
    [AMARAN_HALO_300X] = "401E5",
    [AMARAN_HALO_600X] = "401F5",
};

const amaran_profile_t *amaran_profile(amaran_model_t model) {
    return &profiles[(unsigned)model < AMARAN_MODEL_COUNT ? model : AMARAN_UNKNOWN];
}

const char *amaran_product_code(amaran_model_t model) {
    return product_codes[(unsigned)model < AMARAN_MODEL_COUNT ? model : AMARAN_UNKNOWN];
}

amaran_model_t amaran_identify_code(const char *code5) {
    if (!code5) return AMARAN_UNKNOWN;
    for (int i = 0; i < 5; ++i) {
        unsigned char c = (unsigned char)code5[i];
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')))
            return AMARAN_UNKNOWN;
    }
    if (code5[5] != '\0') return AMARAN_UNKNOWN;
    for (int i = 1; i < AMARAN_MODEL_COUNT; ++i) {
        if (product_codes[i][0] && strcasecmp(code5, product_codes[i]) == 0)
            return (amaran_model_t)i;
    }
    return AMARAN_UNKNOWN;
}

static bool valid_sidus_uuid_prefix(const uint8_t uuid[16], const uint8_t addr[6], char code_out[6]) {
    if (!uuid || !addr) return false;
    unsigned any = 0;
    for (int i = 0; i < 6; ++i) any |= addr[i];
    if (!any) return false;
    // Unprovisioned Sidus/amaran fixtures encode "<5-char Product ID>-<6-char MAC suffix>"
    // in ASCII at the start of the 16-byte Mesh Device UUID (both PB-ADV and PB-GATT 0x1827).
    if (uuid[5] != '-') return false;
    for (int i = 0; i < 5; ++i) {
        uint8_t c = uuid[i];
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z'))) return false;
    }
    char suffix[7];
    snprintf(suffix, sizeof(suffix), "%02X%02X%02X", addr[3], addr[4], addr[5]);
    if (memcmp(uuid + 6, suffix, 6) != 0) return false;
    if (code_out) {
        memcpy(code_out, uuid, 5);
        code_out[5] = '\0';
    }
    return true;
}

bool amaran_uuid_is_sidus(const uint8_t uuid[16], const uint8_t addr[6]) {
    return valid_sidus_uuid_prefix(uuid, addr, NULL);
}

amaran_model_t amaran_identify_uuid(const uint8_t uuid[16], const uint8_t addr[6]) {
    char code[6];
    if (!valid_sidus_uuid_prefix(uuid, addr, code)) return AMARAN_UNKNOWN;
    return amaran_identify_code(code);
}

static const char *skip_separators(const char *p) {
    while (*p == ' ' || *p == '-' || *p == '_') ++p;
    return p;
}

amaran_model_t amaran_identify(const char *name) {
    static const struct {
        const char *series;
        const char *code;
        bool require_series;
        bool require_brand;
        amaran_model_t id;
        amaran_model_t s_variant;
    } aliases[] = {
        {"ace",  "25c",   false, false, AMARAN_ACE_25C,   AMARAN_UNKNOWN},
        {"ace",  "25x",   false, false, AMARAN_ACE_25X,   AMARAN_UNKNOWN},
        {"pano", "120c",  true,  false, AMARAN_PANO_120C, AMARAN_UNKNOWN},
        {"pano", "60c",   true,  false, AMARAN_PANO_60C,  AMARAN_UNKNOWN},
        {"ray",  "60c",   true,  false, AMARAN_RAY_60C,   AMARAN_UNKNOWN},
        {"ray",  "120c",  true,  false, AMARAN_RAY_120C,  AMARAN_UNKNOWN},
        {"ray",  "360c",  true,  false, AMARAN_RAY_360C,  AMARAN_UNKNOWN},
        {"ray",  "660c",  true,  false, AMARAN_RAY_660C,  AMARAN_UNKNOWN},
        {"",     "150c",  false, false, AMARAN_150C,      AMARAN_UNKNOWN},
        {"",     "200c",  false, false, AMARAN_200C,      AMARAN_UNKNOWN},
        {"",     "300c",  false, false, AMARAN_300C,      AMARAN_UNKNOWN},
        {"halo", "60x",   true,  false, AMARAN_HALO_60X,  AMARAN_UNKNOWN},
        {"halo", "100x",  true,  false, AMARAN_HALO_100X, AMARAN_UNKNOWN},
        {"halo", "200x",  true,  false, AMARAN_HALO_200X, AMARAN_UNKNOWN},
        {"halo", "300x",  true,  false, AMARAN_HALO_300X, AMARAN_UNKNOWN},
        {"halo", "600x",  true,  false, AMARAN_HALO_600X, AMARAN_UNKNOWN},
        {"cob",  "60x",   false, false, AMARAN_60X,       AMARAN_60X_S},
        {"cob",  "60d",   false, false, AMARAN_60D,       AMARAN_60D_S},
        {"",     "100x",  false, false, AMARAN_100X,      AMARAN_100X_S},
        {"",     "200x",  false, false, AMARAN_200X,      AMARAN_200X_S},
        {"",     "300x",  false, false, AMARAN_300X,      AMARAN_UNKNOWN},
        {"",     "100d",  false, false, AMARAN_100D,      AMARAN_100D_S},
        {"",     "200d",  false, false, AMARAN_200D,      AMARAN_200D_S},
        {"",     "p60c",  false, false, AMARAN_P60C,      AMARAN_UNKNOWN},
        {"",     "p60x",  false, false, AMARAN_P60X,      AMARAN_UNKNOWN},
        {"",     "p40x",  false, false, AMARAN_P40X,      AMARAN_UNKNOWN},
        {"",     "f21c",  false, false, AMARAN_F21C,      AMARAN_UNKNOWN},
        {"",     "f21x",  false, false, AMARAN_F21X,      AMARAN_UNKNOWN},
        {"",     "f22c",  false, false, AMARAN_F22C,      AMARAN_UNKNOWN},
        {"",     "f22x",  false, false, AMARAN_F22X,      AMARAN_UNKNOWN},
        {"",     "t2c",   false, false, AMARAN_T2C,       AMARAN_UNKNOWN},
        {"",     "t4c",   false, false, AMARAN_T4C,       AMARAN_UNKNOWN},
        {"",     "pt1c",  false, false, AMARAN_PT1C,      AMARAN_UNKNOWN},
        {"",     "pt2c",  false, false, AMARAN_PT2C,      AMARAN_UNKNOWN},
        {"",     "pt4c",  false, false, AMARAN_PT4C,      AMARAN_UNKNOWN},
        {"",     "sm5c",  false, false, AMARAN_SM5C,      AMARAN_UNKNOWN},
        {"",     "verge", false, false, AMARAN_VERGE,     AMARAN_VERGE_MAX},
        {"",     "go",    false, true,  AMARAN_GO,        AMARAN_UNKNOWN},
    };
    amaran_model_t found = AMARAN_UNKNOWN;
    if (!name) return found;
    // Allow matching a bare 5-char product code (e.g. "400U5") directly.
    amaran_model_t by_code = amaran_identify_code(name);
    if (by_code != AMARAN_UNKNOWN) return by_code;

    for (const char *p = name; *p; ++p) {
        if (p != name && isalnum((unsigned char)p[-1])) continue;
        const char *start = p;
        bool has_brand = false;
        if (strncasecmp(start, "amaran", 6) == 0 &&
            (start[6] == '\0' || !isalpha((unsigned char)start[6]) ||
             strncasecmp(start + 6, "ace", 3) == 0 ||
             strncasecmp(start + 6, "pano", 4) == 0 ||
             strncasecmp(start + 6, "ray", 3) == 0 ||
             strncasecmp(start + 6, "cob", 3) == 0 ||
             strncasecmp(start + 6, "halo", 4) == 0)) {
            has_brand = true;
            start = skip_separators(start + 6);
        }
        bool matched_here = false;
        for (size_t i = 0; i < sizeof(aliases) / sizeof(aliases[0]); ++i) {
            if (aliases[i].require_brand && !has_brand) continue;
            const char *code = start;
            size_t n = strlen(aliases[i].series);
            bool has_series = false;
            if (n && strncasecmp(code, aliases[i].series, n) == 0) {
                has_series = true;
                code = skip_separators(code + n);
            } else if (aliases[i].require_series) {
                continue;
            }
            n = strlen(aliases[i].code);
            if (strncasecmp(code, aliases[i].code, n) != 0) continue;
            const char *end = code + n;
            amaran_model_t id = aliases[i].id;
            if (id == AMARAN_VERGE) {
                const char *suffix = skip_separators(end);
                if (strncasecmp(suffix, "max", 3) == 0 && !isalnum((unsigned char)suffix[3])) {
                    id = AMARAN_VERGE_MAX;
                    end = suffix + 3;
                }
            } else if (aliases[i].s_variant != AMARAN_UNKNOWN) {
                const char *suffix = skip_separators(end);
                if (tolower((unsigned char)*suffix) == 's' && !isalnum((unsigned char)suffix[1])) {
                    id = aliases[i].s_variant;
                    end = suffix + 1;
                }
            }
            if (isalnum((unsigned char)*end)) continue;
            // Avoid matching bare "60x" inside "Halo 60x" on a later loop iteration.
            if (!has_series && p != name) {
                const char *prev = p;
                while (prev > name && (prev[-1] == ' ' || prev[-1] == '-' || prev[-1] == '_')) --prev;
                if (prev - name >= 4 && strncasecmp(prev - 4, "halo", 4) == 0 &&
                    (prev - 4 == name || !isalnum((unsigned char)prev[-5])))
                    continue;
            }
            if (found != AMARAN_UNKNOWN && found != id) return AMARAN_UNKNOWN;
            found = id;
            matched_here = true;
            if (has_series || has_brand) break;
        }
        (void)matched_here;
    }
    return found;
}

uint16_t amaran_limit_cct(const amaran_profile_t *p, uint16_t kelvin) {
    if (kelvin < p->min_k) return p->min_k;
    if (kelvin > p->max_k) return p->max_k;
    return kelvin;
}
