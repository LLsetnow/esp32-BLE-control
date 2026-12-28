#include "amaran_profile.h"
#include "amaran_telink.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void check_profile(const char *name, amaran_model_t id, uint16_t min, uint16_t max,
                          amaran_gm_scale_t gm) {
    assert(amaran_identify(name) == id);
    const amaran_profile_t *p = amaran_profile(id);
    assert(amaran_identify(p->name) == id);
    assert(p->min_k == min && p->max_k == max && p->gm == gm);
    if (id) assert(p->kind == (gm == GM_NONE ? AMARAN_KIND_BI_COLOR : AMARAN_KIND_RGB_CCT));
    assert(amaran_limit_cct(p, 0) == min);
    assert(amaran_limit_cct(p, 20000) == max);
    for (int k = min; k <= max; k += 100) {
        assert(amaran_limit_cct(p, k) == k);
        for (int step = -10; step <= 10; ++step) {
            uint8_t packet[10];
            amaran_status_t status;
            amaran_telink_cct(k, 777, step, packet);
            assert(amaran_telink_decode_status(packet, &status));
            assert(status.valid && !status.is_hs && status.cct_kelvin == k);
            assert(status.gm == step && status.intensity == 777);
        }
    }
}

int main(void) {
    check_profile("Amaran Ace 25c", AMARAN_ACE_25C, 2300, 10000, GM_STEPS);
    check_profile("amaranACE25X-02", AMARAN_ACE_25X, 2700, 6500, GM_NONE);
    check_profile("AMARAN_Pano-120C", AMARAN_PANO_120C, 2300, 10000, GM_STEPS);
    check_profile("amaran150C", AMARAN_150C, 2500, 7500, GM_TENTHS);
    check_profile("300c 主灯", AMARAN_300C, 2500, 7500, GM_TENTHS);
    check_profile("COB60x", AMARAN_60X, 2700, 6500, GM_NONE);
    check_profile("60xS", AMARAN_60X_S, 2700, 6500, GM_NONE);
    check_profile("amaran Ray 120c", AMARAN_RAY_120C, 2300, 10000, GM_STEPS);
    check_profile("amaran Pano 60c", AMARAN_PANO_60C, 2300, 10000, GM_STEPS);
    check_profile("amaran Halo 60x", AMARAN_HALO_60X, 2700, 6500, GM_NONE);
    check_profile("amaran Verge Max", AMARAN_VERGE_MAX, 2700, 6500, GM_NONE);
    check_profile("amaran 100d", AMARAN_100D, 5600, 5600, GM_NONE);
    check_profile("", AMARAN_UNKNOWN, 2700, 6500, GM_NONE);
    assert(amaran_identify("主灯25C") == AMARAN_ACE_25C);
    assert(amaran_identify("Pano120c") == AMARAN_PANO_120C);
    assert(amaran_identify("120c") == AMARAN_UNKNOWN);
    assert(amaran_identify("60c") == AMARAN_UNKNOWN);
    assert(amaran_identify("Go") == AMARAN_UNKNOWN);
    assert(amaran_identify("amaran Go") == AMARAN_GO);
    assert(amaran_identify("25c/25x") == AMARAN_UNKNOWN);
    assert(amaran_identify("Sidus 025C") == AMARAN_UNKNOWN);
    assert(amaran_identify("25cPro") == AMARAN_UNKNOWN);
    assert(amaran_identify("1300c") == AMARAN_UNKNOWN);
    assert(amaran_identify(NULL) == AMARAN_UNKNOWN);

    // Sidus 5-char product codes and strict provisioning Device UUID matching.
    assert(amaran_identify_code("400U5") == AMARAN_ACE_25C);
    assert(amaran_identify_code("400T5") == AMARAN_ACE_25X);
    assert(amaran_identify_code("400X5") == AMARAN_PANO_120C);
    assert(amaran_identify_code("400J5") == AMARAN_150C);
    assert(amaran_identify_code("400K5") == AMARAN_300C);
    assert(amaran_identify_code("40075") == AMARAN_60X);
    assert(amaran_identify_code("400M5") == AMARAN_60X_S);
    assert(amaran_identify_code("05006") == AMARAN_UNKNOWN);
    assert(amaran_identify_code("400U") == AMARAN_UNKNOWN);

    const uint8_t ace25c_mac[6] = {0xA4, 0xC1, 0x38, 0x50, 0x37, 0x9D};
    const uint8_t ace25c_uuid[16] = "400U5-50379D000";
    assert(amaran_uuid_is_sidus(ace25c_uuid, ace25c_mac));
    assert(amaran_identify_uuid(ace25c_uuid, ace25c_mac) == AMARAN_ACE_25C);

    const uint8_t ace25x_mac[6] = {0xA4, 0xC1, 0x38, 0x51, 0xF6, 0xA5};
    const uint8_t ace25x_uuid[16] = "400T5-51F6A5000";
    assert(amaran_uuid_is_sidus(ace25x_uuid, ace25x_mac));
    assert(amaran_identify_uuid(ace25x_uuid, ace25x_mac) == AMARAN_ACE_25X);
    // Reject mismatched MAC suffix.
    assert(!amaran_uuid_is_sidus(ace25c_uuid, ace25x_mac));
    assert(amaran_identify_uuid(ace25c_uuid, ace25x_mac) == AMARAN_UNKNOWN);
    // Unlisted Sidus/Aputure product ID is still recognized as Sidus ecosystem.
    const uint8_t aputure_uuid[16] = "05006-50379D000";
    assert(amaran_uuid_is_sidus(aputure_uuid, ace25c_mac));
    assert(amaran_identify_uuid(aputure_uuid, ace25c_mac) == AMARAN_UNKNOWN);

    // Hardware-verified Telink CMD_VERSION replies from Ace 25c (0x0006) & Ace 25x (0x0004).
    uint8_t ver_req[10];
    amaran_telink_version_request(ver_req);
    for (int i = 0; i < 10; ++i) assert(ver_req[i] == 0);

    const uint8_t ver_25c[10] = {0x41, 0x03, 0xC0, 0xA3, 0x34, 0x20, 0x5F, 0x8C, 0x9C, 0x00};
    amaran_version_t v;
    assert(amaran_telink_decode_version(ver_25c, &v));
    assert(v.valid && v.kind == AMARAN_KIND_RGB_CCT && v.min_k == 2300 && v.max_k == 10000 && v.protocol_version == 39);

    const uint8_t ver_25x[10] = {0xF0, 0x03, 0xC0, 0xA3, 0x34, 0x08, 0x6E, 0x44, 0x9C, 0x00};
    assert(amaran_telink_decode_version(ver_25x, &v));
    assert(v.valid && v.kind == AMARAN_KIND_BI_COLOR && v.min_k == 2700 && v.max_k == 6500 && v.protocol_version == 39);

    uint8_t bad_ver[10];
    memcpy(bad_ver, ver_25c, 10);
    bad_ver[0] ^= 1;
    assert(!amaran_telink_decode_version(bad_ver, &v));
    puts("Amaran identification, CCT bounds and Telink round trips passed");
}
