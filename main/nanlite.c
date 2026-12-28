#include "nanlite.h"

#include <ctype.h>
#include <string.h>
#include <strings.h>

// 0003cdd0-0000-1000-8000-00805f9b0131 (little-endian for BLE AD & Bluedroid)
const uint8_t nanlite_uart_svc_uuid128[16] = {
    0x31, 0x01, 0x9b, 0x5f, 0x80, 0x00, 0x00, 0x80,
    0x00, 0x10, 0x00, 0x00, 0xd0, 0xcd, 0x03, 0x00,
};

// 0003cdd1-0000-1000-8000-00805f9b0131 (TX notify from light)
const uint8_t nanlite_uart_tx_uuid128[16] = {
    0x31, 0x01, 0x9b, 0x5f, 0x80, 0x00, 0x00, 0x80,
    0x00, 0x10, 0x00, 0x00, 0xd1, 0xcd, 0x03, 0x00,
};

// 0003cdd2-0000-1000-8000-00805f9b0131 (RX write to light)
const uint8_t nanlite_uart_rx_uuid128[16] = {
    0x31, 0x01, 0x9b, 0x5f, 0x80, 0x00, 0x00, 0x80,
    0x00, 0x10, 0x00, 0x00, 0xd2, 0xcd, 0x03, 0x00,
};

// Candidate control ranges only. A profile makes no claim about the radio.
// Index 0 is the generic fallback; IDs 1..N match nanlite_model_id_t.
const nanlite_model_t nanlite_models[] = {
    {NANLITE_MODEL_UNKNOWN, {"",               AMARAN_KIND_UNKNOWN,  2700,  6500, GM_NONE}},
    // Nanlux Evoke series
    {NANLITE_EVOKE_150C, {"Evoke 150C",     AMARAN_KIND_RGB_CCT,  1000, 20000, GM_RANGE_100}},
    {NANLITE_EVOKE_600C, {"Evoke 600C",     AMARAN_KIND_RGB_CCT,  1000, 20000, GM_RANGE_100}},
    {NANLITE_EVOKE_900C, {"Evoke 900C",     AMARAN_KIND_RGB_CCT,  1800, 20000, GM_RANGE_100}},
    {NANLITE_EVOKE_1200, {"Evoke 1200",     AMARAN_KIND_BI_COLOR, 5600,  5600, GM_NONE}},
    {NANLITE_EVOKE_1200B, {"Evoke 1200B",    AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE}},
    {NANLITE_EVOKE_2400B, {"Evoke 2400B",    AMARAN_KIND_BI_COLOR, 2700,  6500, GM_RANGE_50}},
    {NANLITE_EVOKE_5000B, {"Evoke 5000B",    AMARAN_KIND_BI_COLOR, 2700,  6500, GM_RANGE_50}},
    // PavoTube II C / X tube lights
    {NANLITE_PAVOTUBE_II_6C, {"PavoTube II 6C", AMARAN_KIND_RGB_CCT,  2700,  7500, GM_RANGE_100}},
    {NANLITE_PAVOTUBE_II_6CP, {"PavoTube II 6CP",AMARAN_KIND_RGB_CCT,  2700,  7500, GM_RANGE_100}},
    {NANLITE_PAVOTUBE_II_6XR, {"PavoTube II 6XR",AMARAN_KIND_RGB_CCT,  2700, 12000, GM_RANGE_100}},
    {NANLITE_PAVOTUBE_II_15C, {"PavoTube II 15C",AMARAN_KIND_RGB_CCT,  2700,  7500, GM_RANGE_100}},
    {NANLITE_PAVOTUBE_II_30C, {"PavoTube II 30C",AMARAN_KIND_RGB_CCT,  2700,  7500, GM_RANGE_100}},
    {NANLITE_PAVOTUBE_II_15X, {"PavoTube II 15X",AMARAN_KIND_RGB_CCT,  2700, 12000, GM_RANGE_100}},
    {NANLITE_PAVOTUBE_II_30X, {"PavoTube II 30X",AMARAN_KIND_RGB_CCT,  2700, 12000, GM_RANGE_100}},
    {NANLITE_PAVOTUBE_II_60X, {"PavoTube II 60X",AMARAN_KIND_RGB_CCT,  2700, 12000, GM_RANGE_100}},
    {NANLITE_PAVOTUBE_T8_7X, {"PavoTube T8-7X", AMARAN_KIND_RGB_CCT,  2700,  7500, GM_RANGE_100}},
    // FC spotlight series
    {NANLITE_FC_60B, {"FC-60B",         AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE}},
    {NANLITE_FC_120B, {"FC-120B",        AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE}},
    {NANLITE_FC_120C, {"FC-120C",        AMARAN_KIND_RGB_CCT,  2700,  7500, GM_RANGE_100}},
    {NANLITE_FC_300B, {"FC-300B",        AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE}},
    {NANLITE_FC_500B, {"FC-500B",        AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE}},
    {NANLITE_FC_500C, {"FC-500C",        AMARAN_KIND_RGB_CCT,  2700,  7500, GM_RANGE_100}},
    // vela spotlight series
    {NANLITE_VELA_150B, {"vela 150b",      AMARAN_KIND_BI_COLOR, 2700,  7500, GM_NONE}},
    {NANLITE_VELA_150C, {"vela 150c",      AMARAN_KIND_RGB_CCT,  2400, 12000, GM_RANGE_100}},
    {NANLITE_VELA_300B, {"vela 300b",      AMARAN_KIND_BI_COLOR, 2700,  7500, GM_NONE}},
    {NANLITE_VELA_300C, {"vela 300c",      AMARAN_KIND_RGB_CCT,  2400, 12000, GM_RANGE_100}},
    // PavoSlim LED panel series
    {NANLITE_PAVOSLIM_60B, {"PavoSlim 60B",   AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE}},
    {NANLITE_PAVOSLIM_60C, {"PavoSlim 60C",   AMARAN_KIND_RGB_CCT,  2700,  7500, GM_RANGE_100}},
    {NANLITE_PAVOSLIM_60CL, {"PavoSlim 60CL",  AMARAN_KIND_RGB_CCT,  2700,  7500, GM_RANGE_100}},
    {NANLITE_PAVOSLIM_120B, {"PavoSlim 120B",  AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE}},
    {NANLITE_PAVOSLIM_120C, {"PavoSlim 120C",  AMARAN_KIND_RGB_CCT,  2700,  7500, GM_RANGE_100}},
    {NANLITE_PAVOSLIM_240B, {"PavoSlim 240B",  AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE}},
    {NANLITE_PAVOSLIM_240C, {"PavoSlim 240C",  AMARAN_KIND_RGB_CCT,  2700,  7500, GM_RANGE_100}},
    {NANLITE_PAVOSLIM_240CL, {"PavoSlim 240CL", AMARAN_KIND_RGB_CCT,  2700,  7500, GM_RANGE_100}},
    // FS / Forza / MixPanel / LitoLite
    {NANLITE_FS_150B, {"FS-150B",        AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE}},
    {NANLITE_FS_200B, {"FS-200B",        AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE}},
    {NANLITE_FS_300B, {"FS-300B",        AMARAN_KIND_BI_COLOR, 2700,  6500, GM_RANGE_50}},
    {NANLITE_FS_300C, {"FS-300C",        AMARAN_KIND_RGB_CCT,  2700,  7500, GM_RANGE_100}},
    {NANLITE_FORZA_60B_II, {"Forza 60B II",   AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE}},
    {NANLITE_FORZA_60C, {"Forza 60C",      AMARAN_KIND_RGB_CCT,  1800, 20000, GM_RANGE_100}},
    {NANLITE_FORZA_300B_II, {"Forza 300B II",  AMARAN_KIND_BI_COLOR, 2700,  6500, GM_RANGE_50}},
    {NANLITE_FORZA_500B_II, {"Forza 500B II",  AMARAN_KIND_BI_COLOR, 2700,  6500, GM_RANGE_50}},
    {NANLITE_FORZA_720B, {"Forza 720B",     AMARAN_KIND_BI_COLOR, 2700,  6500, GM_NONE}},
    {NANLITE_MIXPANEL_60, {"MixPanel 60",    AMARAN_KIND_RGB_CCT,  2700,  7500, GM_RANGE_100}},
    {NANLITE_MIXPANEL_150, {"MixPanel 150",   AMARAN_KIND_RGB_CCT,  2700,  7500, GM_RANGE_100}},
    {NANLITE_LITOLITE_5C, {"LitoLite 5C",    AMARAN_KIND_RGB_CCT,  2700,  7500, GM_RANGE_100}},
};

_Static_assert(sizeof(nanlite_models) / sizeof(nanlite_models[0]) == NANLITE_MODEL_COUNT,
               "Every persisted Nanlite ID must have a profile");
const size_t nanlite_model_count = NANLITE_MODEL_COUNT;

const nanlite_model_t *nanlite_model_by_id(uint8_t id) {
    if (id < nanlite_model_count) return &nanlite_models[id];
    return &nanlite_models[NANLITE_MODEL_UNKNOWN];
}

// Normalize a string to uppercase alphanumeric characters for resilient model matching
// (e.g., "PavoTubeII6C", "PavoTube II 6C", "FC 120B", "FC-120B", "Evoke1200B").
static size_t norm_alnum(const char *src, char *dst, size_t cap) {
    size_t n = 0;
    if (!src || !cap) return 0;
    for (; *src && n + 1 < cap; ++src) {
        unsigned char c = (unsigned char)*src;
        if (isalnum(c)) dst[n++] = (char)toupper(c);
    }
    dst[n] = '\0';
    return n;
}

static bool has_token_ci(const char *text, const char *word) {
    if (!text || !word || !word[0]) return false;
    size_t n = strlen(word);
    for (const char *p = text; *p; ++p) {
        if (p != text && isalnum((unsigned char)p[-1])) continue;
        if (!strncasecmp(p, word, n) && !isalnum((unsigned char)p[n])) return true;
    }
    return false;
}

// Check if normalized needle appears in normalized haystack without being a prefix
// of a longer number or variant letter (so "EVOKE1200" won't match "EVOKE1200B"
// and "PAVOSLIM60C" won't match "PAVOSLIM60CL").
static bool norm_contains_model(const char *hay, const char *needle) {
    size_t nlen = strlen(needle);
    if (!nlen) return false;
    const char *p = hay;
    while ((p = strstr(p, needle)) != NULL) {
        char after = p[nlen];
        // Disallow trailing digit or variant suffix letter immediately glued onto model code
        if (after == '\0' || (!isdigit((unsigned char)after) &&
            after != 'B' && after != 'C' && after != 'D' && after != 'L' &&
            after != 'P' && after != 'R' && after != 'S' && after != 'X' && after != 'I')) {
            return true;
        }
        p += 1;
    }
    return false;
}

const nanlite_model_t *nanlite_identify(const char *name) {
    if (!name || !name[0] || nanlite_legacy_tube(name)) return NULL;
    char hay[64];
    if (!norm_alnum(name, hay, sizeof(hay))) return NULL;

    // Try longest normalized model names first so e.g. "PavoSlim 60CL" beats "PavoSlim 60C",
    // "Evoke 1200B" beats "Evoke 1200", "PavoTube II 6CP" beats "PavoTube II 6C".
    const nanlite_model_t *best = NULL;
    size_t best_len = 0;

    for (size_t i = 1; i < nanlite_model_count; ++i) {
        char needle[40];
        size_t nlen = norm_alnum(nanlite_models[i].profile.name, needle, sizeof(needle));
        if (nlen > best_len && norm_contains_model(hay, needle)) {
            best = &nanlite_models[i];
            best_len = nlen;
        }
    }
    if (best) return best;

    // Short aliases, keeping first-generation 15C/30C distinct.
    static const struct { const char *alias; nanlite_model_id_t id; } k_aliases[] = {
        {"PAVOTUBE26CP",  NANLITE_PAVOTUBE_II_6CP},
        {"PAVOTUBE26C",   NANLITE_PAVOTUBE_II_6C},
        {"PAVOTUBE26XR",  NANLITE_PAVOTUBE_II_6XR},
        {"PAVOTUBE215C",  NANLITE_PAVOTUBE_II_15C},
        {"PAVOTUBE230C",  NANLITE_PAVOTUBE_II_30C},
        {"PAVOTUBE215X",  NANLITE_PAVOTUBE_II_15X},
        {"PAVOTUBE230X",  NANLITE_PAVOTUBE_II_30X},
        {"PAVOTUBE260X",  NANLITE_PAVOTUBE_II_60X},
        {"PAVOTUBE6C",    NANLITE_PAVOTUBE_II_6C},
        {"PAVOTUBE15X",   NANLITE_PAVOTUBE_II_15X},
        {"PAVOTUBE30X",   NANLITE_PAVOTUBE_II_30X},
        {"PAVOTUBE60X",   NANLITE_PAVOTUBE_II_60X},
        {"PT26C",         NANLITE_PAVOTUBE_II_6C},
        {"PT215C",        NANLITE_PAVOTUBE_II_15C},
        {"PT230C",        NANLITE_PAVOTUBE_II_30C},
        {"PTII6CP",       NANLITE_PAVOTUBE_II_6CP},
        {"PTII6C",        NANLITE_PAVOTUBE_II_6C},
        {"PTII15C",       NANLITE_PAVOTUBE_II_15C},
        {"PTII30C",       NANLITE_PAVOTUBE_II_30C},
        {"PTII15X",       NANLITE_PAVOTUBE_II_15X},
        {"PTII30X",       NANLITE_PAVOTUBE_II_30X},
        {"PTII60X",       NANLITE_PAVOTUBE_II_60X},
        {"FORZA60B2",     NANLITE_FORZA_60B_II},
        {"FORZA300B2",    NANLITE_FORZA_300B_II},
        {"FORZA500B2",    NANLITE_FORZA_500B_II},
    };
    for (size_t i = 0; i < sizeof(k_aliases) / sizeof(k_aliases[0]); ++i) {
        if (norm_contains_model(hay, k_aliases[i].alias)) {
            return nanlite_model_by_id(k_aliases[i].id);
        }
    }
    return NULL;
}

bool nanlite_legacy_tube(const char *name) {
    char norm[64];
    return norm_alnum(name, norm, sizeof(norm)) &&
           (norm_contains_model(norm, "PAVOTUBE15C") || norm_contains_model(norm, "PAVOTUBE30C"));
}

bool nanlite_name_is_uart(const char *name) {
    if (!name) return false;
    // USR-IOT WH-BLE 102 Nanlite fixtures advertise "..NL 004 00000A"
    return strncmp(name, "..NL", 4) == 0;
}

bool nanlite_is_brand_name(const char *name) {
    if (!name || !name[0]) return false;
    if (nanlite_name_is_uart(name)) return true;
    return has_token_ci(name, "Nanlite") ||
           has_token_ci(name, "Nanlux") ||
           has_token_ci(name, "Nanlink") ||
           has_token_ci(name, "Nanguang") ||
           has_token_ci(name, "Evoke") ||
           has_token_ci(name, "PavoTube") ||
           has_token_ci(name, "PavoSlim") ||
           has_token_ci(name, "Forza") ||
           has_token_ci(name, "MixPanel") ||
           has_token_ci(name, "LitoLite") ||
           has_token_ci(name, "vela") ||
           strstr(name, "南光") != NULL ||
           strstr(name, "南冠") != NULL;
}

bool nanlite_ad_has_uart_service(uint8_t ad_type, const uint8_t *data, size_t len) {
    if (ad_type == 0x21) return data && len >= 16 && !memcmp(data, nanlite_uart_svc_uuid128, 16);
    // AD Type 0x06 (Incomplete 128-bit UUIDs) or 0x07 (Complete 128-bit UUIDs)
    if ((ad_type != 0x06 && ad_type != 0x07) || !data || len < 16 || (len % 16) != 0) {
        return false;
    }
    for (size_t i = 0; i < len; i += 16) {
        if (memcmp(data + i, nanlite_uart_svc_uuid128, 16) == 0) return true;
    }
    return false;
}

bool nanlite_ad_has_feasy_service(uint8_t ad_type, const uint8_t *data, size_t len) {
    if (!data || len < 2) return false;
    if (ad_type == 0x16) {
        return data[0] == (NANLITE_FEASY_SVC_UUID16 & 0xFF) &&
               data[1] == ((NANLITE_FEASY_SVC_UUID16 >> 8) & 0xFF);
    }
    if ((ad_type != 0x02 && ad_type != 0x03) || (len % 2) != 0) return false;
    for (size_t i = 0; i < len; i += 2) {
        if (data[i] == (NANLITE_FEASY_SVC_UUID16 & 0xFF) &&
            data[i + 1] == ((NANLITE_FEASY_SVC_UUID16 >> 8) & 0xFF)) {
            return true;
        }
    }
    return false;
}

int nanlite_gm_limit(const amaran_profile_t *profile, nanlite_transport_t transport) {
    if (!profile || profile->gm == GM_NONE) return 0;
    if (transport == NANLITE_TRANSPORT_MESH) return 50;
    return profile->gm == GM_RANGE_50 ? 50 : 100;
}

// ============================================================================
// Protocol 1: Nanlite BLE UART (USR-IOT 0003cdd0)
// ============================================================================
uint16_t nanlite_uart_checksum(const uint8_t *buf, size_t len) {
    uint32_t sum = 0;
    for (size_t i = 0; i < len; ++i) sum += buf[i];
    return (uint16_t)((sum + 1u) & 0xFFFFu);
}

size_t nanlite_uart_wrap(const uint8_t *payload, size_t payload_len,
                         uint8_t *out, size_t out_cap) {
    if (!payload || !out || payload_len == 0 ||
        payload_len > NANLITE_UART_MAX_FRAME_LEN - NANLITE_UART_FRAME_OVERHEAD) return 0;
    size_t total = payload_len + NANLITE_UART_FRAME_OVERHEAD;
    if (total > out_cap || total > NANLITE_UART_MAX_FRAME_LEN) return 0;

    out[0] = 0xFA;
    out[1] = 0x55;
    out[2] = (uint8_t)((total >> 8) & 0xFF);
    out[3] = (uint8_t)(total & 0xFF);
    out[4] = 0x01;
    memcpy(out + 5, payload, payload_len);

    uint16_t csum = nanlite_uart_checksum(out, 5 + payload_len);
    out[5 + payload_len] = (uint8_t)((csum >> 8) & 0xFF);
    out[6 + payload_len] = (uint8_t)(csum & 0xFF);
    out[7 + payload_len] = 0x0D;
    out[8 + payload_len] = 0x0A;
    return total;
}

size_t nanlite_uart_write_param(uint8_t seq, uint8_t param, const uint8_t data[4],
                                uint8_t *out, size_t out_cap) {
    if (!data) return 0;
    uint8_t payload[8] = {
        seq, NANLITE_FLAG_WRITE_REQ, 0x01, param,
        data[0], data[1], data[2], data[3],
    };
    return nanlite_uart_wrap(payload, sizeof(payload), out, out_cap);
}

size_t nanlite_uart_read_param(uint8_t seq, uint8_t param, uint8_t *out, size_t out_cap) {
    uint8_t payload[8] = {
        seq, NANLITE_FLAG_READ_REQ, 0x01, param,
        0x00, 0x00, 0x00, 0x00,
    };
    return nanlite_uart_wrap(payload, sizeof(payload), out, out_cap);
}

size_t nanlite_uart_brightness(uint8_t seq, uint8_t pct, uint8_t *out, size_t out_cap) {
    if (pct > 100) pct = 100;
    uint8_t data[4] = {0x00, pct, 0x00, 0x04};
    return nanlite_uart_write_param(seq, NANLITE_OPT_BRIGHTNESS, data, out, out_cap);
}

size_t nanlite_uart_cct(uint8_t seq, const amaran_profile_t *profile, uint16_t kelvin,
                        uint8_t *out, size_t out_cap) {
    uint16_t k = profile ? amaran_limit_cct(profile, kelvin) : kelvin;
    uint8_t data[4] = {(uint8_t)(k >> 8), (uint8_t)(k & 0xFF), 0x00, 0x04};
    return nanlite_uart_write_param(seq, NANLITE_OPT_CCT, data, out, out_cap);
}

size_t nanlite_uart_gm(uint8_t seq, const amaran_profile_t *profile, int gm,
                       uint8_t *out, size_t out_cap) {
    int limit = nanlite_gm_limit(profile, NANLITE_TRANSPORT_UART);
    if (gm < -limit) gm = -limit;
    if (gm > limit) gm = limit;
    uint16_t raw = (uint16_t)(int16_t)gm;
    uint8_t data[4] = {(uint8_t)(raw >> 8), (uint8_t)(raw & 0xFF), 0x00, 0x04};
    return nanlite_uart_write_param(seq, NANLITE_OPT_GM, data, out, out_cap);
}

size_t nanlite_uart_hue(uint8_t seq, uint16_t hue_deg, uint8_t *out, size_t out_cap) {
    uint16_t h = hue_deg % 360;
    uint8_t data[4] = {(uint8_t)(h >> 8), (uint8_t)(h & 0xFF), 0x00, 0x04};
    return nanlite_uart_write_param(seq, NANLITE_OPT_HUE, data, out, out_cap);
}

size_t nanlite_uart_sat(uint8_t seq, uint8_t sat_pct, uint8_t *out, size_t out_cap) {
    if (sat_pct > 100) sat_pct = 100;
    uint8_t data[4] = {sat_pct, 0x00, 0x00, 0x04};
    return nanlite_uart_write_param(seq, NANLITE_OPT_SAT, data, out, out_cap);
}

size_t nanlite_uart_mode_cct(uint8_t seq, const amaran_profile_t *profile,
                             uint8_t pct, uint16_t kelvin, int gm,
                             uint8_t *out, size_t out_cap) {
    if (pct > 100) pct = 100;
    uint16_t k = profile ? amaran_limit_cct(profile, kelvin) : kelvin;
    int limit = nanlite_gm_limit(profile, NANLITE_TRANSPORT_UART);
    if (gm < -limit) gm = -limit;
    if (gm > limit) gm = limit;
    uint16_t raw_gm = (uint16_t)(int16_t)gm;

    // Extended packet: flags=0x24, unk1=0x0004, unk2=0x0101, opcode=0x01 (set_mode)
    // ssize=11: [ssize, bri_hi, bri_lo, mode=0x02, submode=0x02, 0x01, cct_hi, cct_lo, gm_hi, gm_lo, 0x01]
    uint8_t payload[18] = {
        seq,
        (uint8_t)(NANLITE_FLAG_WRITE_REQ | NANLITE_FLAG_EXTPKT),
        0x00, 0x04,
        0x01, 0x01,
        0x01, // opcode: set_mode
        0x0B, // ssize = 11 bytes
        0x00, pct,
        0x02, 0x02, // mode 02:02 CCT
        0x01,
        (uint8_t)(k >> 8), (uint8_t)(k & 0xFF),
        (uint8_t)(raw_gm >> 8), (uint8_t)(raw_gm & 0xFF),
        0x01,
    };
    return nanlite_uart_wrap(payload, sizeof(payload), out, out_cap);
}

size_t nanlite_uart_mode_hsi(uint8_t seq, uint8_t pct, uint16_t hue_deg, uint8_t sat_pct,
                             uint8_t *out, size_t out_cap) {
    if (pct > 100) pct = 100;
    uint16_t h = hue_deg % 360;
    if (sat_pct > 100) sat_pct = 100;

    // Extended packet: set_mode, ssize=8: [0x08, bri_hi, bri_lo, mode=0x03, submode=0x01, h_hi, h_lo, sat]
    uint8_t payload[15] = {
        seq,
        (uint8_t)(NANLITE_FLAG_WRITE_REQ | NANLITE_FLAG_EXTPKT),
        0x00, 0x04,
        0x01, 0x01,
        0x01, // opcode: set_mode
        0x08, // ssize = 8 bytes
        0x00, pct,
        0x03, 0x01, // mode 03:01 HSI
        (uint8_t)(h >> 8), (uint8_t)(h & 0xFF),
        sat_pct,
    };
    return nanlite_uart_wrap(payload, sizeof(payload), out, out_cap);
}

bool nanlite_uart_decode_frame(const uint8_t *frame, size_t len,
                               const amaran_profile_t *profile,
                               amaran_status_t *st, uint8_t *out_param) {
    if (!frame || !st || len < NANLITE_UART_SHORT_FRAME_LEN || len > NANLITE_UART_MAX_FRAME_LEN) {
        return false;
    }
    if (frame[0] != 0xFA || frame[1] != 0x55 || frame[4] != 0x01) return false;
    uint16_t declared = ((uint16_t)frame[2] << 8) | frame[3];
    if (declared != len) return false;
    if (frame[len - 2] != 0x0D || frame[len - 1] != 0x0A) return false;

    uint16_t got_csum = ((uint16_t)frame[len - 4] << 8) | frame[len - 3];
    uint16_t exp_csum = nanlite_uart_checksum(frame, len - 4);
    if (got_csum != exp_csum) return false;

    const uint8_t *p = frame + 5;
    size_t plen = len - NANLITE_UART_FRAME_OVERHEAD;
    if (plen != 8) return false;

    uint8_t flags = p[1];
    if (flags != NANLITE_FLAG_READ_RESP) return false;
    if (p[2] != 0x01) return false; // group 0x01 light parameters

    uint8_t param = p[3];
    if (out_param) *out_param = param;

    uint16_t u16 = ((uint16_t)p[4] << 8) | p[5];
    int16_t s16 = (int16_t)u16;

    st->valid = true;
    st->presence_only = false;
    st->command_type = param;
    switch (param) {
    case NANLITE_OPT_BRIGHTNESS:
        if (u16 > 100) return false;
        st->intensity = (uint16_t)(u16 * 10u);
        st->on = (u16 > 0);
        return true;
    case NANLITE_OPT_CCT: {
        uint16_t min_k = profile ? profile->min_k : 1000;
        uint16_t max_k = profile ? profile->max_k : 20000;
        if (u16 < min_k || u16 > max_k) return false;
        st->cct_kelvin = u16;
        st->is_hs = false;
        return true;
    }
    case NANLITE_OPT_GM: {
        int limit = nanlite_gm_limit(profile, NANLITE_TRANSPORT_UART);
        if (!profile) limit = 100;
        if (!limit || s16 < -limit || s16 > limit) return false;
        st->gm = s16;
        return true;
    }
    case NANLITE_OPT_HUE:
        if (u16 > 359) return false;
        st->hue = u16 % 360;
        st->is_hs = true;
        return true;
    case NANLITE_OPT_SAT:
        if (p[4] > 100) return false;
        st->sat = p[4];
        st->is_hs = true;
        return true;
    default:
        return false;
    }
}

void nanlite_uart_stream_reset(nanlite_uart_stream_t *s) {
    if (s) s->len = 0;
}

size_t nanlite_uart_stream_push(nanlite_uart_stream_t *s, uint8_t byte,
                                uint8_t out_frame[NANLITE_UART_MAX_FRAME_LEN]) {
    if (!s || !out_frame) return 0;

    if (s->len >= NANLITE_UART_MAX_FRAME_LEN) s->len = 0;
    if (s->len == 0) {
        if (byte == 0xFA) s->buf[s->len++] = byte;
        return 0;
    }
    if (s->len == 1) {
        if (byte == 0x55) {
            s->buf[s->len++] = byte;
        } else {
            s->len = (byte == 0xFA) ? 1 : 0;
            if (s->len) s->buf[0] = 0xFA;
        }
        return 0;
    }

    s->buf[s->len++] = byte;

    if (s->len >= 4) {
        uint16_t total = ((uint16_t)s->buf[2] << 8) | s->buf[3];
        if (total < NANLITE_UART_SHORT_FRAME_LEN || total > NANLITE_UART_MAX_FRAME_LEN) {
            s->len = 0;
            return 0;
        }
        if (s->len == total) {
            memcpy(out_frame, s->buf, total);
            s->len = 0;
            return total;
        }
    }
    return 0;
}

// ============================================================================
// Protocol 2: Nanlite Feasycom BLE Mesh (0x1111:0x1111, opcode 0xC1)
// ============================================================================
void nanlite_mesh_set(uint8_t roll, uint8_t option, uint16_t value,
                      uint8_t out[NANLITE_MESH_FRAME_SIZE]) {
    out[0] = roll & 7;
    out[1] = NANLITE_FLAG_WRITE_REQ; // bit5=1 (SET)
    out[2] = 0x01;                   // typeCode=1 (light control)
    out[3] = option;
    out[4] = (uint8_t)((value >> 8) & 0xFF);
    out[5] = (uint8_t)(value & 0xFF);
    out[6] = 0x00;
    out[7] = 0x00;
}

void nanlite_mesh_query(uint8_t roll, uint8_t option,
                        uint8_t out[NANLITE_MESH_FRAME_SIZE]) {
    out[0] = roll & 7;
    out[1] = NANLITE_FLAG_READ_REQ;  // bit5=0 (QUERY), bit0=1 (needReturn)
    out[2] = 0x01;
    out[3] = option;
    out[4] = 0x00;
    out[5] = 0x00;
    out[6] = 0x00;
    out[7] = 0x00;
}

void nanlite_mesh_brightness(uint8_t roll, uint8_t pct, uint8_t out[NANLITE_MESH_FRAME_SIZE]) {
    if (pct > 100) pct = 100;
    nanlite_mesh_set(roll, NANLITE_OPT_BRIGHTNESS, pct, out);
}

void nanlite_mesh_cct(uint8_t roll, const amaran_profile_t *profile, uint16_t kelvin,
                      uint8_t out[NANLITE_MESH_FRAME_SIZE]) {
    uint16_t k = profile ? amaran_limit_cct(profile, kelvin) : kelvin;
    nanlite_mesh_set(roll, NANLITE_OPT_CCT, k, out);
}

void nanlite_mesh_gm(uint8_t roll, const amaran_profile_t *profile, int gm,
                     uint8_t out[NANLITE_MESH_FRAME_SIZE]) {
    int limit = nanlite_gm_limit(profile, NANLITE_TRANSPORT_MESH);
    if (gm < -limit) gm = -limit;
    if (gm > limit) gm = limit;
    // Feasycom Mesh wire encoding: 0..100 for -50..+50 (wire = gm + 50)
    nanlite_mesh_set(roll, NANLITE_OPT_GM, (uint16_t)(gm + 50), out);
}

void nanlite_mesh_hue(uint8_t roll, uint16_t hue_deg, uint8_t out[NANLITE_MESH_FRAME_SIZE]) {
    nanlite_mesh_set(roll, NANLITE_OPT_HUE, (uint16_t)(hue_deg % 360), out);
}

void nanlite_mesh_sat(uint8_t roll, uint8_t sat_pct, uint8_t out[NANLITE_MESH_FRAME_SIZE]) {
    if (sat_pct > 100) sat_pct = 100;
    nanlite_mesh_set(roll, NANLITE_OPT_SAT, sat_pct, out);
}

bool nanlite_mesh_decode_reply(const amaran_profile_t *profile,
                               const uint8_t frame[NANLITE_MESH_FRAME_SIZE],
                               amaran_status_t *st, uint8_t *out_option) {
    if (!frame || !st) return false;
    if (frame[2] != 0x01) return false;
    if (frame[1] != NANLITE_FLAG_READ_RESP) return false;

    uint8_t opt = frame[3];
    if (out_option) *out_option = opt;
    uint16_t val = ((uint16_t)frame[4] << 8) | frame[5];

    st->valid = true;
    st->presence_only = false;
    st->command_type = opt;
    switch (opt) {
    case NANLITE_OPT_BRIGHTNESS:
        if (val > 100) return false;
        st->intensity = (uint16_t)(val * 10u);
        st->on = (val > 0);
        return true;
    case NANLITE_OPT_CCT: {
        uint16_t min_k = profile ? profile->min_k : 1000;
        uint16_t max_k = profile ? profile->max_k : 20000;
        if (val < min_k || val > max_k) return false;
        st->cct_kelvin = val;
        st->is_hs = false;
        return true;
    }
    case NANLITE_OPT_GM:
        if (val > 100) return false;
        st->gm = (int)val - 50;
        return true;
    case NANLITE_OPT_HUE:
        if (val > 360) return false;
        st->hue = val % 360;
        st->is_hs = true;
        return true;
    case NANLITE_OPT_SAT:
        if (val > 100) return false;
        st->sat = (uint8_t)val;
        st->is_hs = true;
        return true;
    default:
        return false;
    }
}

// ============================================================================

// A full-state report identifies the 0..1000 dialect. Fast-only fixtures
// use percentage brightness and the low byte for saturation.
void nanlite_mesh_query_state(uint8_t roll, uint8_t out[8]) {
    nanlite_mesh_query(roll, 1, out);
    out[2] = 3;
}

void nanlite_mesh_mode(uint8_t roll, bool hsi, uint8_t out[8]) {
    nanlite_mesh_set(roll, hsi ? 3 : 2, 0, out);
    out[2] = 9;
}

void nanlite_mesh_format_set(uint8_t frame[8], bool full_state) {
    if (!full_state || frame[1] != NANLITE_FLAG_WRITE_REQ) return;
    frame[7] = 1; // session used by the published full-state controller
    if (frame[2] != 1) return;
    uint16_t v = frame[5];
    if (frame[3] == NANLITE_OPT_BRIGHTNESS) v *= 10;
    else if (frame[3] == NANLITE_OPT_SAT) v <<= 8;
    else return;
    frame[4] = v >> 8;
    frame[5] = (uint8_t)v;
}

static uint16_t be16(const uint8_t *b) {
    return ((uint16_t)b[0] << 8) | b[1];
}

bool nanlite_mesh_decode_state(const amaran_profile_t *profile, const uint8_t *data,
                               size_t len, amaran_status_t *st) {
    static const uint8_t prefix[] = {1, 1, 4, 3, 1};
    if (!data || !st || (len != 21 && len != 24) ||
        !(data[1] & NANLITE_FLAG_READ_RESP) || memcmp(data + 4, prefix, sizeof(prefix)) ||
        data[12] || data[13] != len - 14 || be16(data + 14) > 1000) return false;
    amaran_status_t report = {.valid = true, .command_type = NANLITE_OPT_STATE,
                              .intensity = be16(data + 14)};
    report.on = report.intensity > 0;
    if (data[16] == 3 && len == 21 && data[17] == 1) {
        if (be16(data + 18) > 360 || data[20] > 100) return false;
        report.is_hs = true;
        report.hue = be16(data + 18) % 360;
        report.sat = data[20];
    } else if (data[16] == 2 && len == 24) {
        uint16_t k = be16(data + 19);
        if (k < 1000 || k > 20000 || (profile && profile->kind != AMARAN_KIND_UNKNOWN &&
            amaran_limit_cct(profile, k) != k)) return false;
        report.cct_kelvin = k;
        // The full-state tint scale is unconfirmed. Do not overwrite it.
    } else return false;
    *st = report;
    return true;
}

bool nanlite_mesh_primary_model(const uint8_t *data, size_t len) {
    if (!data || len < 14) return false;
    size_t pos = 14 + 2 * data[12];
    if (pos + 4 * data[13] > len) return false;
    for (unsigned i = 0; i < data[13]; ++i, pos += 4) {
        const uint8_t *v = data + pos;
        if ((v[0] | (v[1] << 8)) == NANLITE_MESH_COMPANY_ID &&
            (v[2] | (v[3] << 8)) == NANLITE_MESH_MODEL_ID) return true;
    }
    return false;
}

nanlite_transport_t nanlite_bound_transport(const nanlite_slot_meta_t *meta,
                                             const uint8_t mac[6], uint16_t addr) {
    if (!meta || !mac || memcmp(mac, meta->mac, 6) || meta->mesh_addr != addr ||
        meta->model_id >= NANLITE_MODEL_COUNT) return NANLITE_TRANSPORT_NONE;
    if (meta->transport == NANLITE_TRANSPORT_UART && !addr && meta->addr_type <= 1 &&
        memcmp(mac, (uint8_t[6]){0}, 6)) return NANLITE_TRANSPORT_UART;
    if (meta->transport == NANLITE_TRANSPORT_MESH && addr >= 2 && addr < 0x8000)
        return NANLITE_TRANSPORT_MESH;
    return NANLITE_TRANSPORT_NONE;
}

bool nanlite_endpoint_conflicts(nanlite_transport_t transport, const uint8_t mac[6], uint16_t addr,
                                const uint8_t paired_mac[6], uint16_t paired_addr) {
    return (transport == NANLITE_TRANSPORT_MESH && addr == paired_addr) ||
           (memcmp(mac, (uint8_t[6]){0}, 6) && !memcmp(mac, paired_mac, 6));
}
