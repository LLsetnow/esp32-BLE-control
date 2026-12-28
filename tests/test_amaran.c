#include "amaran_profile.h"
#include "amaran_telink.h"

#include <assert.h>
#include <stdio.h>

static void check_profile(const char *name, amaran_model_t id, uint16_t min, uint16_t max,
                          amaran_gm_scale_t gm) {
    assert(amaran_identify(name) == id);
    const amaran_profile_t *p = amaran_profile(id);
    assert(amaran_identify(p->name) == id);
    assert(p->min_k == min && p->max_k == max && p->gm == gm);
    if (id) assert(p->kind == (gm == GM_NONE ? AMARAN_KIND_BI_COLOR : AMARAN_KIND_RGB_CCT));
    assert(amaran_limit_cct(p, 0) == min);
    assert(amaran_limit_cct(p, 20000) == max);
    assert(amaran_cct_preset(p, 0) == min && amaran_cct_preset(p, 4) == max);
    for (unsigned i = 1; i < 5; ++i) {
        assert(amaran_cct_preset(p, i - 1) < amaran_cct_preset(p, i));
    }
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
    check_profile("", AMARAN_UNKNOWN, 2700, 6500, GM_NONE);
    assert(amaran_identify("主灯25C") == AMARAN_ACE_25C);
    assert(amaran_identify("Pano120c") == AMARAN_PANO_120C);
    assert(amaran_identify("amaran Ray 120c") == AMARAN_UNKNOWN);
    assert(amaran_identify("120c") == AMARAN_UNKNOWN);
    assert(amaran_identify("25c/25x") == AMARAN_UNKNOWN);
    assert(amaran_identify("Sidus 025C") == AMARAN_UNKNOWN);
    assert(amaran_identify("25cPro") == AMARAN_UNKNOWN);
    assert(amaran_identify("1300c") == AMARAN_UNKNOWN);
    assert(amaran_identify(NULL) == AMARAN_UNKNOWN);
    puts("Amaran identification, presets, CCT bounds and Telink round trips passed");
}
