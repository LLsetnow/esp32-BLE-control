#include "fixture_identity.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static const uint8_t uuid[16] = {1};
static fixture_identity_t identify(const char *name) {
    return fixture_identify(name, false, AMARAN_UNKNOWN);
}

static void check_ml(fixture_identity_t id) {
    assert(id.brand == BRAND_GODOX && id.profile);
    assert(!strcmp(id.profile->name, "ML100Bi"));
    assert(id.profile->kind == AMARAN_KIND_BI_COLOR && id.profile->gm == GM_NONE);
    assert(id.profile->min_k == 2800 && id.profile->max_k == 6500);
    assert(!fixture_can_pair_sidus(id, 1, uuid));
    assert(!fixture_can_pair_sidus(id, 2, uuid));
}

int main(void) {
    fixture_identity_t gd = identify("GD_LED");
    assert(gd.brand == BRAND_GODOX && !gd.profile && gd.can_confirm);
    assert(!fixture_can_pair_sidus(gd, 2, uuid));
    check_ml(identify("Godox ml100bi"));
    check_ml(identify("神牛 ML-100Bi"));
    check_ml(fixture_identify(NULL, true, AMARAN_UNKNOWN));
    fixture_identity_t manual = fixture_identify("GD_LED", true, AMARAN_ACE_25X);
    assert(manual.manual);
    check_ml(manual);
    assert(!identify("GD_LED").profile);
    assert(!identify("Godox ML60Bi").can_confirm);
    assert(!identify("Godox ML100BiPro").profile);
    assert(identify("Godox 300c").brand == BRAND_GODOX);
    assert(identify("Godox Amaran").brand == BRAND_CONFLICT);
    assert(!fixture_can_pair_sidus(identify("GD_LED Sidus"), 2, uuid));
    assert(!fixture_can_pair_sidus(fixture_identify("Ace 25c", true, AMARAN_UNKNOWN), 2, uuid));

    const char *unknown[] = {NULL, "", "Mesh Device", "300c", "Telink", "xGD_LED", "GODOXER", "ML100BiX"};
    for (size_t i = 0; i < sizeof(unknown) / sizeof(unknown[0]); ++i) {
        fixture_identity_t id = identify(unknown[i]);
        assert(id.brand == BRAND_UNKNOWN);
        assert(!fixture_can_pair_sidus(id, 1, uuid));
    }
    assert(identify("SLCK Light").brand == BRAND_SIDUS);
    assert(identify("amaranACE25X-02").brand == BRAND_AMARAN);
    assert(identify("COB60xS").brand == BRAND_AMARAN);
    assert(identify("Pano120c").brand == BRAND_AMARAN);
    fixture_identity_t ace = identify("艾蒙拉 Ace 25c");
    assert(ace.brand == BRAND_AMARAN && ace.profile == amaran_profile(AMARAN_ACE_25C));
    assert(fixture_can_pair_sidus(ace, 1, uuid) && fixture_can_pair_sidus(ace, 2, uuid));
    assert(!fixture_can_pair_sidus(ace, 0, uuid));
    assert(!fixture_can_pair_sidus(ace, 2, (uint8_t[16]){0}));
    assert(fixture_identify("Mesh Device", false, AMARAN_300C).brand == BRAND_AMARAN);

    uint8_t addr[] = {1, 2, 3, 4, 5, 6};
    uint8_t data[29] = {0x11, 0x02, 0, 1, 2, 3, 4, 5, 6, 2, 0x06, 0x00};
    assert(fixture_sidus_report(addr, data, sizeof(data)));
    assert(fixture_sidus_node(addr, data, sizeof(data)) == 0x0006);
    for (size_t n = 0; n < sizeof(data); ++n) assert(!fixture_sidus_report(addr, data, n));
    data[8] ^= 1;
    assert(!fixture_sidus_report(addr, data, sizeof(data)));
    assert(fixture_sidus_node(addr, data, sizeof(data)) == 0);

    // 0x1828 Proxy Network ID extraction
    const uint8_t proxy_ad[11] = {0x28, 0x18, 0x00, 0x6E, 0xEF, 0xE0, 0x4F, 0x11, 0xC1, 0x5B, 0xF3};
    uint8_t net_id[8] = {0};
    assert(fixture_proxy_net_id(0x16, proxy_ad, sizeof(proxy_ad), net_id));
    assert(net_id[0] == 0x6E && net_id[7] == 0xF3);
    assert(!fixture_proxy_net_id(0x03, proxy_ad, sizeof(proxy_ad), net_id));

    // 0x1827 Provisioning Service Data model extraction
    const uint8_t ace_mac[6] = {0xA4, 0xC1, 0x38, 0x50, 0x37, 0x9D};
    uint8_t prov_ad[20] = {0x27, 0x18};
    memcpy(prov_ad + 2, "400U5-50379D0000", 16);
    bool is_sidus = false;
    assert(fixture_prov_service_model(0x16, prov_ad, sizeof(prov_ad), ace_mac, &is_sidus) == AMARAN_ACE_25C);
    assert(is_sidus);
    puts("fixture identity tests passed");
}
