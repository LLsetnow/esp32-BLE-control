#include "godox.h"
#include <string.h>

// Radio IDs, CCT limits and tint capabilities from the Godox catalogue.
// See README.md and THIRD_PARTY_NOTICES.md. Keep both ML100Bi hardware IDs.
const godox_model_t godox_models[] = {
    {0x47, {"C10R", AMARAN_KIND_RGB_CCT, 2000, 10000, GM_RANGE_50}},
    {0xA1, {"C30R", AMARAN_KIND_RGB_CCT, 1800, 10000, GM_RANGE_50}},
    {0x17, {"C5R", AMARAN_KIND_RGB_CCT, 2500, 8500, GM_NONE}},
    {0x46, {"C7R", AMARAN_KIND_RGB_CCT, 2000, 10000, GM_RANGE_50}},
    {0x83, {"F100R", AMARAN_KIND_RGB_CCT, 1800, 10000, GM_RANGE_100}},
    {0x53, {"F200Bi", AMARAN_KIND_BI_COLOR, 2700, 8500, GM_NONE}},
    {0x82, {"F200R", AMARAN_KIND_RGB_CCT, 1800, 10000, GM_RANGE_100}},
    {0x86, {"F200SR", AMARAN_KIND_RGB_CCT, 1800, 10000, GM_RANGE_100}},
    {0x54, {"F400Bi", AMARAN_KIND_BI_COLOR, 2700, 8500, GM_NONE}},
    {0x81, {"F400R", AMARAN_KIND_RGB_CCT, 1800, 10000, GM_RANGE_100}},
    {0x77, {"F800R", AMARAN_KIND_RGB_CCT, 1800, 10000, GM_RANGE_100}},
    {0x48, {"FH50Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x49, {"FH50R", AMARAN_KIND_RGB_CCT, 2500, 10000, GM_RANGE_50}},
    {0x22, {"LA150Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x75, {"LA150R", AMARAN_KIND_RGB_CCT, 1800, 10000, GM_RANGE_100}},
    {0x24, {"LA200Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x85, {"LA200R", AMARAN_KIND_RGB_CCT, 1800, 10000, GM_RANGE_100}},
    {0x79, {"LA300Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x74, {"LA300R", AMARAN_KIND_RGB_CCT, 1800, 10000, GM_RANGE_100}},
    {0x95, {"LA600Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x94, {"LA600R", AMARAN_KIND_RGB_CCT, 1800, 10000, GM_RANGE_100}},
    {0x63, {"LC1000", AMARAN_KIND_BI_COLOR, 2500, 8500, GM_NONE}},
    {0x64, {"LC1000R", AMARAN_KIND_RGB_CCT, 2500, 8500, GM_RANGE_50}},
    {0x9B, {"LC500 Air", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x5E, {"LC500 Mini", AMARAN_KIND_BI_COLOR, 2500, 8500, GM_NONE}},
    {0x9C, {"LC500R Air", AMARAN_KIND_RGB_CCT, 2800, 10000, GM_RANGE_100}},
    {0x5F, {"LC500R Mini", AMARAN_KIND_RGB_CCT, 2500, 8500, GM_NONE}},
    {0x05, {"LD150R", AMARAN_KIND_RGB_CCT, 2500, 8500, GM_RANGE_50}},
    {0x06, {"LD150RS", AMARAN_KIND_RGB_CCT, 2500, 8500, GM_RANGE_50}},
    {0x04, {"LD75R", AMARAN_KIND_RGB_CCT, 2500, 8500, GM_RANGE_50}},
    {0x42, {"LDX100Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x44, {"LDX100R", AMARAN_KIND_RGB_CCT, 2500, 10000, GM_RANGE_50}},
    {0x41, {"LDX50Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x43, {"LDX50R", AMARAN_KIND_RGB_CCT, 2500, 10000, GM_RANGE_50}},
    {0x7C, {"LP1200Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x7F, {"LP1200R", AMARAN_KIND_RGB_CCT, 1800, 10000, GM_RANGE_50}},
    {0x7A, {"LP400Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x7D, {"LP400R", AMARAN_KIND_RGB_CCT, 1800, 10000, GM_RANGE_50}},
    {0x7B, {"LP600Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x7E, {"LP600R", AMARAN_KIND_RGB_CCT, 1800, 10000, GM_RANGE_50}},
    {0xA8, {"LP800Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x67, {"M1000Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x1C, {"M200Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x1E, {"M300Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x8C, {"M300R", AMARAN_KIND_RGB_CCT, 1800, 10000, GM_RANGE_100}},
    {0x20, {"M600Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x60, {"M600R", AMARAN_KIND_RGB_CCT, 1800, 10000, GM_RANGE_100}},
    {0x66, {"ML100Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0xA4, {"ML100Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x8F, {"ML100R", AMARAN_KIND_RGB_CCT, 1800, 10000, GM_RANGE_100}},
    {0xA5, {"ML150Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x12, {"ML30Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0xA6, {"ML40Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0xA7, {"ML40R", AMARAN_KIND_RGB_CCT, 1800, 10000, GM_RANGE_100}},
    {0x10, {"ML60Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x65, {"ML60IIBi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x8E, {"ML60R", AMARAN_KIND_RGB_CCT, 1800, 10000, GM_RANGE_100}},
    {0x97, {"ML80Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0xC4, {"MS15R", AMARAN_KIND_RGB_CCT, 1800, 10000, GM_RANGE_100}},
    {0x84, {"MS60Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x78, {"MS60R", AMARAN_KIND_RGB_CCT, 1800, 10000, GM_RANGE_100}},
    {0xB3, {"RS100Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0xB4, {"RS100R", AMARAN_KIND_RGB_CCT, 1800, 10000, GM_RANGE_100}},
    {0x8B, {"RS60Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x8A, {"RS60R", AMARAN_KIND_RGB_CCT, 1800, 10000, GM_RANGE_100}},
    {0x0F, {"SL100Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x3E, {"SL150IIIBi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x5C, {"SL150R", AMARAN_KIND_RGB_CCT, 2500, 10000, GM_RANGE_50}},
    {0xD1, {"SL200Bi", AMARAN_KIND_BI_COLOR, 1800, 10000, GM_RANGE_100}},
    {0x3F, {"SL200IIIBi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0xD0, {"SL300Bi", AMARAN_KIND_BI_COLOR, 1800, 10000, GM_RANGE_100}},
    {0x35, {"SL300IIBi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x40, {"SL300IIIBi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x5D, {"SL300R", AMARAN_KIND_RGB_CCT, 2500, 10000, GM_RANGE_50}},
    {0xA3, {"SL300R", AMARAN_KIND_RGB_CCT, 1800, 10000, GM_RANGE_100}},
    {0x3A, {"SL60IIBi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x03, {"SZ150R", AMARAN_KIND_RGB_CCT, 2800, 6500, GM_RANGE_50}},
    {0x08, {"SZ200Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x4A, {"SZ300R", AMARAN_KIND_RGB_CCT, 2500, 10000, GM_RANGE_50}},
    {0x18, {"TL120", AMARAN_KIND_RGB_CCT, 2700, 6500, GM_NONE}},
    {0x19, {"TL180", AMARAN_KIND_RGB_CCT, 2700, 6500, GM_NONE}},
    {0x02, {"TL30", AMARAN_KIND_RGB_CCT, 2700, 6500, GM_RANGE_50}},
    {0x01, {"TL60", AMARAN_KIND_RGB_CCT, 2700, 6500, GM_NONE}},
    {0x2A, {"TP2R", AMARAN_KIND_RGB_CCT, 2000, 10000, GM_RANGE_50}},
    {0x2B, {"TP4R", AMARAN_KIND_RGB_CCT, 2000, 10000, GM_RANGE_50}},
    {0x45, {"TP8R", AMARAN_KIND_RGB_CCT, 2000, 10000, GM_RANGE_50}},
    {0x58, {"TPC2R", AMARAN_KIND_RGB_CCT, 2000, 10000, GM_RANGE_50}},
    {0x59, {"TPC4R", AMARAN_KIND_RGB_CCT, 2000, 10000, GM_RANGE_50}},
    {0x5A, {"TPC8R", AMARAN_KIND_RGB_CCT, 2000, 10000, GM_RANGE_50}},
    {0x1D, {"UL150IIBi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
    {0x16, {"UL60Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE}},
};

const size_t godox_count = sizeof(godox_models) / sizeof(godox_models[0]);

const godox_model_t *godox_lookup(uint16_t radio) {
    if (radio) {
        for (size_t i = 0; i < godox_count; ++i)
            if (godox_models[i].radio == radio) return &godox_models[i];
    }
    return NULL;
}

// cfg_v5 stores 0..2 for Amaran kinds and 3 for the first ML100Bi build.
// Offsetting radio IDs avoids collisions without changing the slot layout.
const godox_model_t *godox_saved(uint8_t kind) {
    if (kind < 3) return NULL;
    return godox_lookup(kind == 3 ? GODOX_ML100BI : kind - 3);
}

uint8_t godox_slot_kind(const godox_model_t *model) {
    return model->radio + 3;
}

bool godox_power_matches(const godox_power_record_t *record, const uint8_t mac[6],
                         uint16_t addr, uint8_t kind) {
    return record && mac && addr >= 2 && addr < 0x8000 && godox_saved(kind) &&
           record->addr == addr && record->kind == kind &&
           (record->state == 1 || record->state == 2) &&
           memcmp(mac, (uint8_t[6]){0}, 6) && !memcmp(mac, record->mac, 6);
}

uint16_t godox_report_id(const uint8_t addr[6], const uint8_t *data, size_t len) {
    // Manufacturer data includes the two company bytes. Validate all six
    // address bytes before interpreting the following little-endian ID.
    if (!data || !addr || len < 10) return 0;
    unsigned any = 0;
    for (int i = 0; i < 6; ++i) {
        if (addr[i] != data[5 - i]) return 0;
        any |= addr[i];
    }
    return any ? data[6] | (data[7] << 8) : 0;
}

uint16_t godox_report_node(const uint8_t addr[6], const uint8_t *data, size_t len) {
    if (!godox_lookup(godox_report_id(addr, data, len))) return 0;
    // Bytes 8..9 are the primary unicast address on the provisioned ML100Bi.
    // Before provisioning they can be a MAC suffix. Require a separate 1828
    // service observation and a live status response before restoring a node.
    uint16_t node = data[8] | (data[9] << 8);
    return node >= 2 && node < 0x8000 ? node : 0;
}

bool godox_proxy_service(uint8_t type, const uint8_t *data, size_t len) {
    if (!data || len < 2) return false;
    if (type == 0x16) len = 2; // Only the first UUID in Service Data
    else if ((type != 0x02 && type != 0x03) || len % 2) return false;
    for (size_t i = 0; i < len; i += 2)
        if (data[i] == 0x28 && data[i + 1] == 0x18) return true;
    return false;
}

bool godox_proxy_fresh(uint32_t now, uint32_t proxy_seen, uint32_t report_seen) {
    // New name packets must not refresh evidence from before a Bluetooth reset.
    return proxy_seen && report_seen && now - proxy_seen <= 5000 && now - report_seen <= 5000;
}

int godox_gm_limit(const amaran_profile_t *profile) {
    return profile->gm == GM_RANGE_100 ? 100 : profile->gm == GM_RANGE_50 ? 50 : 0;
}

// Godox V2 uses CRC-8/MAXIM over the first seven bytes of the vendor payload.
static uint8_t checksum(const uint8_t *data) {
    uint8_t crc = 0;
    for (int i = 0; i < 7; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? 0x8c : 0);
    }
    return crc;
}

static void command(uint8_t *p, uint8_t cmd, uint8_t arg, uint8_t record) {
    p[0] = cmd;
    p[1] = arg;
    p[2] = p[3] = p[4] = p[5] = 0xff;
    p[6] = record;
    p[7] = checksum(p);
}

void godox_power(bool on, uint8_t p[GODOX_FRAME_SIZE]) {
    command(p, 0xfe, on ? 0 : 1, 0xff);
}

void godox_query(bool hsi, uint8_t p[GODOX_FRAME_SIZE]) {
    command(p, 0xfd, 1, hsi ? 0xa1 : 0xa0);
}

void godox_cct(const amaran_profile_t *profile, uint8_t percent, uint16_t kelvin,
               int gm, uint8_t p[GODOX_FRAME_SIZE]) {
    int limit = godox_gm_limit(profile);
    // The console uses positive green. Godox uses positive magenta.
    int tint = gm > limit ? -limit : gm < -limit ? limit : -gm;
    p[0] = 0xf0;
    p[1] = percent > 100 ? 100 : percent;
    p[2] = (amaran_limit_cct(profile, kelvin) + 50) / 100;
    p[3] = (uint8_t)(50 + tint);
    p[4] = 0;
    p[5] = (uint8_t)tint;
    p[6] = 0;
    p[7] = checksum(p);
}

void godox_hsi(uint8_t percent, uint16_t hue, uint8_t sat, uint8_t p[GODOX_FRAME_SIZE]) {
    if (hue > 360) hue = 360;
    p[0] = 0xf1;
    p[1] = percent > 100 ? 100 : percent;
    p[2] = hue & 0xff;
    p[3] = hue >> 8;
    p[4] = sat > 100 ? 100 : sat;
    p[5] = p[6] = 0;
    p[7] = checksum(p);
}

bool godox_status_valid(const uint8_t *p, size_t len) {
    return p && len == GODOX_FRAME_SIZE && (p[0] == 0xa0 || p[0] == 0xa1) &&
           p[7] == checksum(p);
}

bool godox_decode(const amaran_profile_t *profile, const uint8_t *p, size_t len,
                  amaran_status_t *out) {
    if (!profile || !out || !godox_status_valid(p, len) || p[1] > 100)
        return false;
    amaran_status_t st = {.valid = true, .intensity = p[1] * 10, .command_type = p[0]};
    if (p[0] == 0xa0) {
        st.cct_kelvin = p[2] * 100;
        if (amaran_limit_cct(profile, st.cct_kelvin) != st.cct_kelvin) return false;
        // Some firmwares pad all unused bytes with FF. Never read padding as tint.
        int limit = godox_gm_limit(profile);
        int gm = -(int8_t)(p[3] - 50);
        if ((p[3] != 0xff || p[5] == (uint8_t)-gm) && gm >= -limit && gm <= limit) st.gm = gm;
    } else if (p[0] == 0xa1 && profile->kind == AMARAN_KIND_RGB_CCT) {
        st.hue = p[2] | (p[3] << 8);
        st.sat = p[4];
        if (st.hue > 360 || st.sat > 100) return false;
        st.is_hs = true;
    } else return false;
    *out = st;
    return true;
}
