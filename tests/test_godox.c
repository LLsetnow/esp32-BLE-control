#include "fixture_identity.h"
#include "fixture_model.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void matches(const uint8_t *p, const char *expected) {
    char hex[17];
    for (int i = 0; i < 8; ++i) snprintf(hex + i * 2, 3, "%02x", p[i]);
    if (strcmp(hex, expected)) fprintf(stderr, "%s != %s\n", hex, expected);
    assert(!strcmp(hex, expected));
}

int main(void) {
    const uint8_t uuid[16] = {1};
    uint8_t addr[6] = {1, 2, 3, 4, 5, 6};
    uint8_t blob[21] = {6, 5, 4, 3, 2, 1, 0x66, 0, 6, 5};
    for (int i = 0; i < 10; ++i) assert(!godox_report_id(addr, blob, i));
    addr[0]++;
    assert(!godox_report_id(addr, blob, sizeof(blob)));
    addr[0]--;
    // A provisioned report and its independent proxy service advertisement.
    uint8_t services[] = {0x27, 0x18, 0x28, 0x18};
    assert(!godox_proxy_service(3, services, 2));
    assert(godox_proxy_service(3, services, 4));
    assert(godox_proxy_service(2, services + 2, 2));
    assert(!godox_proxy_service(3, services, 3));
    assert(!godox_proxy_service(0xff, services, 4));
    assert(!godox_proxy_service(0x16, services, 4));
    assert(godox_proxy_service(0x16, services + 2, 2));
    assert(!godox_proxy_service(0x16, NULL, 2));
    assert(!godox_proxy_service(3, services, 1));
    assert(!godox_proxy_fresh(3000, 0, 2000));
    assert(!godox_proxy_fresh(3000, 2000, 0));
    assert(godox_proxy_fresh(6000, 1000, 5500));
    assert(!godox_proxy_fresh(6001, 1000, 5500));
    assert(!godox_proxy_fresh(6001, 5500, 1000));
    assert(godox_proxy_fresh(5, UINT32_MAX, 3));
    blob[8] = 0x34;
    blob[9] = 0x12;
    assert(godox_report_node(addr, blob, sizeof(blob)) == 0x1234);
    assert(!godox_report_node(addr, blob, 9));
    assert(!godox_report_node(NULL, blob, 10));
    blob[0]++;
    assert(!godox_report_node(addr, blob, 10));
    blob[0]--;
    blob[7] = 1;
    assert(!godox_report_node(addr, blob, 10));
    blob[7] = 0;
    blob[9] = 0x80;
    assert(!godox_report_node(addr, blob, 10));
    blob[9] = 0;
    blob[8] = 1;
    assert(!godox_report_node(addr, blob, 10));
    blob[8] = 0;
    assert(!godox_report_node(addr, blob, 10));
    const godox_model_t *ml = godox_lookup(GODOX_ML100BI);
    assert(godox_saved(3) == ml && !godox_saved(2));
    // Never restore another lamp's switch intent when a slot/address is reused.
    uint8_t kind = godox_slot_kind(ml);
    godox_power_record_t saved = {.addr = 10, .kind = kind, .state = 1};
    memcpy(saved.mac, addr, sizeof(saved.mac));
    assert(godox_power_matches(&saved, addr, 10, kind));
    saved.state = 2;
    assert(godox_power_matches(&saved, addr, 10, kind));
    assert(!godox_power_matches(&saved, addr, 12, kind));
    assert(!godox_power_matches(&saved, addr, 10, godox_slot_kind(godox_lookup(0xa4))));
    saved.mac[0]++;
    assert(!godox_power_matches(&saved, addr, 10, kind));
    saved.mac[0]--;
    saved.state = 0;
    assert(!godox_power_matches(&saved, addr, 10, kind));
    saved.state = 3;
    assert(!godox_power_matches(&saved, addr, 10, kind));
    saved.state = 1;
    saved.kind = 2;
    assert(!godox_power_matches(&saved, addr, 10, 2));
    saved.kind = kind;
    memset(saved.mac, 0, 6);
    assert(!godox_power_matches(&saved, saved.mac, 10, kind));
    assert(godox_lookup(0xa4)->profile.min_k == 2800);
    assert(!fixture_can_pair(fixture_identify("GD_LED", false, 0), 1, uuid));
    assert(!fixture_can_pair(fixture_identify_report("GD_LED", 0x166, ml, 0), 1, uuid));
    assert(!fixture_can_pair(fixture_identify_report("Sidus", 0x66, NULL, 0), 1, uuid));
    assert(!fixture_can_pair(fixture_identify_report("Godox ML100R", 0x66, NULL, 0), 1, uuid));
    assert(!fixture_identify("Godox SL300R", false, 0).profile);
    assert(godox_lookup(0x5d)->profile.min_k == 2500 && godox_lookup(0xa3)->profile.min_k == 1800);
    assert(fixture_identify("Godox TL60", false, 0).profile->max_k == 6500);
    assert(fixture_identify("ML100R", false, 0).profile->min_k == 1800);
    assert(fixture_identify("ML60IIBi", false, 0).profile->kind == AMARAN_KIND_BI_COLOR);
    size_t rgb = 0;
    uint8_t p[8];
    for (size_t i = 0; i < godox_count; ++i) {
        const godox_model_t *m = &godox_models[i];
        assert(m->radio <= 252 && godox_saved(godox_slot_kind(m)) == m);
        blob[6] = m->radio;
        uint16_t radio = godox_report_id(addr, blob, sizeof(blob));
        fixture_identity_t id = fixture_identify_report("GD_LED", radio, NULL, 0);
        assert(id.brand == BRAND_GODOX && id.godox == m && id.profile == &m->profile);
        assert(fixture_can_pair(id, 1, uuid) && fixture_can_pair(id, 2, uuid));
        assert(!fixture_can_pair_sidus(id, 2, uuid) && !fixture_can_pair(id, 0, uuid));
        assert(!fixture_can_pair(id, 1, (uint8_t[16]){0}));
        const amaran_profile_t *f = id.profile;
        rgb += f->kind == AMARAN_KIND_RGB_CCT;
        assert(f->min_k < f->max_k);
        godox_cct(f, 255, 0, -110, p);
        assert(p[1] == 100 && p[2] * 100 == f->min_k && p[5] == godox_gm_limit(f));
        godox_cct(f, 0, 65535, 110, p);
        assert(p[1] == 0 && p[2] * 100 == f->max_k && (int8_t)p[5] == -godox_gm_limit(f));
    }
    godox_power(false, p);
    matches(p, "fe01ffffffffff48");
    godox_cct(&ml->profile, 75, 5600, 60, p);
    matches(p, "f04b38320000003c");
    godox_cct(&godox_lookup(0x8f)->profile, 75, 5600, 20, p);
    matches(p, "f04b381e00ec0066");
    godox_hsi(100, 240, 100, p);
    matches(p, "f164f000640000fb");
    godox_hsi(120, 361, 200, p);
    assert(p[1] == 100 && p[2] == 104 && p[3] == 1 && p[4] == 100);
    amaran_status_t status;
    uint8_t rgb_reply[] = {0xa1, 25, 0x67, 1, 77, 0, 0, 102};
    assert(godox_decode(&godox_lookup(0x8f)->profile, rgb_reply, 8, &status));
    assert(status.is_hs && status.hue == 359 && status.sat == 77 && status.intensity == 250);
    assert(!godox_decode(&ml->profile, rgb_reply, 8, &status));
    godox_power(true, p);
    matches(p, "fe00ffffffffff7f");
    godox_query(false, p);
    matches(p, "fd01ffffffffa095");
    godox_query(true, p);
    matches(p, "fd01ffffffffa1cb");
    // ML100Bi fills unused bytes with FF on the read-only recovery probe.
    uint8_t probe[] = {0xa0, 1, 43, 0xff, 0xff, 0xff, 0xff, 0x4a};
    assert(godox_decode(&ml->profile, probe, sizeof(probe), &status));
    assert(!status.is_hs && status.cct_kelvin == 4300 && status.intensity == 10);
    uint8_t warm[] = {0xa0, 4, 28, 50, 0, 0, 0, 0xb6};
    uint8_t cool[] = {0xa0, 9, 65, 50, 0, 0, 0, 0x85};
    assert(godox_decode(&ml->profile, warm, 8, &status) && status.cct_kelvin == 2800 && status.intensity == 40);
    assert(godox_decode(&ml->profile, cool, 8, &status) && status.cct_kelvin == 6500 && status.intensity == 90);
    assert(!godox_decode(&ml->profile, cool, 7, &status));
    cool[1] ^= 1;
    assert(!godox_decode(&ml->profile, cool, 8, &status));
    fixture_t lamp = {.paired=true, .connected=true, .proto=PROTO_GODOX_MESH, .last_seen_ms=1};
    assert(fixture_is_online_at(&lamp, MESH_OFFLINE_MS));
    assert(!fixture_is_online_at(&lamp, MESH_OFFLINE_MS + 1));
    printf("Godox profiles: %zu radio IDs (%zu HSI, %zu bi-color), V2 frames passed\n",
           godox_count, rgb, godox_count - rgb);
}
