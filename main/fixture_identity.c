#include "fixture_identity.h"

#include <ctype.h>
#include <string.h>
#include <strings.h>

static bool token(const char *text, const char *word) {
    size_t n = strlen(word);
    for (const char *p = text; *p; ++p) {
        if (p != text && isalnum((unsigned char)p[-1])) continue;
        if (!strncasecmp(p, word, n) && !isalnum((unsigned char)p[n])) return true;
    }
    return false;
}

fixture_identity_t fixture_identify(const char *name, bool confirmed_ml100bi, amaran_model_t paired) {
    return fixture_identify_report(name, 0, confirmed_ml100bi ? godox_lookup(GODOX_ML100BI) : NULL, paired);
}

fixture_identity_t fixture_identify_report(const char *name, uint16_t radio,
                                           const godox_model_t *saved, amaran_model_t paired) {
    return fixture_identify_ble(name, radio, saved, paired, false, false, NULL);
}

fixture_identity_t fixture_identify_ble(const char *name, uint16_t radio,
                                        const godox_model_t *saved, amaran_model_t paired,
                                        bool nanlite_uart_svc, bool feasy_svc,
                                        const nanlite_model_t *saved_nanlite) {
    if (!name) name = "";
    bool ml = token(name, "ML100Bi") || token(name, "ML-100Bi") || token(name, "ML 100Bi");
    bool generic = !strcasecmp(name, "GD_LED") || !strcasecmp(name, "Godox") || !strcmp(name, "神牛");
    const godox_model_t *reported = godox_lookup(radio);
    const godox_model_t *named = ml ? godox_lookup(GODOX_ML100BI) : NULL;
    bool ambiguous = false;
    if (name[0] && !generic && !ml) {
        for (size_t i = 0; i < godox_count; ++i) {
            const godox_model_t *candidate = &godox_models[i];
            if (!token(name, candidate->profile.name)) continue;
            if (named && strcmp(named->profile.name, candidate->profile.name))
                return (fixture_identity_t){.brand = BRAND_CONFLICT};
            if (named && named->profile.min_k != candidate->profile.min_k) ambiguous = true;
            named = candidate;
        }
    }
    bool godox = named || saved || reported || token(name, "GD_LED") ||
                 token(name, "Godox") || strstr(name, "神牛");
    bool sidus = token(name, "SLCK") || token(name, "Sidus") || token(name, "Aputure");
    amaran_model_t model = amaran_identify(name);
    bool series = model && (token(name, "Ace") || token(name, "Pano") || token(name, "Ray") ||
                            token(name, "Halo") || token(name, "Verge") || token(name, "COB") ||
                            token(name, "Ace25c") || token(name, "Ace25x") ||
                            token(name, "Pano60c") || token(name, "Pano120c") ||
                            token(name, "Ray60c") || token(name, "Ray120c") ||
                            token(name, "Ray360c") || token(name, "Ray660c") ||
                            token(name, "COB60x") || token(name, "COB60xS") ||
                            token(name, "COB60d") || token(name, "COB60dS"));
    bool amaran = token(name, "amaran") || strstr(name, "艾蒙拉") || series ||
                  (model && !strncasecmp(name, "amaran", 6));

    const nanlite_model_t *nl_named = nanlite_identify(name);
    bool nl_uart_name = nanlite_name_is_uart(name);
    // Both 0xFFF0 and the USR UART service are shared by unrelated devices.
    bool nanlite = nl_named || saved_nanlite || nanlite_is_brand_name(name);
    if (nanlite_legacy_tube(name)) return (fixture_identity_t){0};

    if (godox && (sidus || amaran || nanlite || (reported && named &&
        strcmp(reported->profile.name, named->profile.name))))
        return (fixture_identity_t){.brand = BRAND_CONFLICT};
    if (nanlite && (sidus || amaran || paired || radio))
        return (fixture_identity_t){.brand = BRAND_CONFLICT};

    // A known radio ID overrides a previous manual choice. Never map a new
    // unknown radio ID to the old ML100Bi default.
    const godox_model_t *found = radio ? reported : saved ? saved : ambiguous ? NULL : named;
    if (godox) return (fixture_identity_t){
        .brand = BRAND_GODOX, .profile = found ? &found->profile : NULL, .godox = found,
        .manual = !radio && saved, .can_confirm = !radio && (generic || ambiguous),
    };
    if (nanlite) {
        const nanlite_model_t *nl = nl_named ? nl_named :
                                    (saved_nanlite && saved_nanlite->id != NANLITE_MODEL_UNKNOWN ? saved_nanlite : NULL);
        nanlite_transport_t tr = nanlite_uart_svc ? NANLITE_TRANSPORT_UART :
                                 feasy_svc ? NANLITE_TRANSPORT_MESH :
                                 nl_uart_name ? NANLITE_TRANSPORT_UART : NANLITE_TRANSPORT_NONE;
        return (fixture_identity_t){
            .brand = BRAND_NANLITE,
            .profile = nl ? &nl->profile : &nanlite_model_by_id(NANLITE_MODEL_UNKNOWN)->profile,
            .nanlite = nl,
            .nanlite_transport = tr,
            .manual = !nl_named && (nl != NULL),
            .can_confirm = !nl_named,
        };
    }
    if (paired || amaran) return (fixture_identity_t){
        .brand = BRAND_AMARAN, .profile = amaran_profile(paired ? paired : model),
    };
    return (fixture_identity_t){.brand = sidus ? BRAND_SIDUS : BRAND_UNKNOWN};
}

bool fixture_can_pair(fixture_identity_t id, uint8_t bearer, const uint8_t uuid[16]) {
    if (id.brand == BRAND_GODOX && id.godox && id.profile == &id.godox->profile)
        return (bearer == 1 || bearer == 2) && uuid && memcmp(uuid, (uint8_t[16]){0}, 16);
    if (id.brand == BRAND_NANLITE) {
        if (bearer == FIXTURE_BEARER_BLE_UART) return id.nanlite_transport == NANLITE_TRANSPORT_UART;
        if (id.nanlite_transport == NANLITE_TRANSPORT_UART) return false;
        return (bearer == 1 || bearer == 2) && uuid && memcmp(uuid, (uint8_t[16]){0}, 16);
    }
    return fixture_can_pair_sidus(id, bearer, uuid);
}

bool fixture_can_pair_sidus(fixture_identity_t id, uint8_t bearer, const uint8_t uuid[16]) {
    return (id.brand == BRAND_AMARAN || id.brand == BRAND_SIDUS) &&
           (bearer == 1 || bearer == 2) && uuid && memcmp(uuid, (uint8_t[16]){0}, 16);
}

// Observed Sidus scan response includes its full address and protocol version.
// A Telink company ID, MAC prefix or Mesh service alone is shared across brands.
bool fixture_sidus_report(const uint8_t addr[6], const uint8_t *data, size_t len) {
    return len == 29 && data && addr && data[0] == 0x11 && data[1] == 0x02 && data[2] == 0 &&
           !memcmp(data + 3, addr, 6) && data[9] == 0x02;
}

uint16_t fixture_sidus_node(const uint8_t addr[6], const uint8_t *data, size_t len) {
    if (!fixture_sidus_report(addr, data, len)) return 0;
    uint16_t node = (uint16_t)data[10] | ((uint16_t)data[11] << 8);
    return (node >= 2 && node < 0x8000) ? node : 0;
}

bool fixture_proxy_net_id(uint8_t ad_type, const uint8_t *data, size_t len, uint8_t out_net_id[8]) {
    // AD Type 0x16 (Service Data 16-bit), UUID 0x1828 (Mesh Proxy), Identification Type 0x00 (Network ID) + 8 bytes.
    if (ad_type != 0x16 || !data || len != 11) return false;
    if (data[0] != 0x28 || data[1] != 0x18 || data[2] != 0x00) return false;
    if (out_net_id) memcpy(out_net_id, data + 3, 8);
    return true;
}

amaran_model_t fixture_prov_service_model(uint8_t ad_type, const uint8_t *data, size_t len,
                                          const uint8_t addr[6], bool *is_sidus) {
    if (is_sidus) *is_sidus = false;
    // AD Type 0x16 (Service Data 16-bit), UUID 0x1827 (Mesh Provisioning) + 16-byte Device UUID (+ 2-byte OOB).
    if (ad_type != 0x16 || !data || !addr || len < 18) return AMARAN_UNKNOWN;
    if (data[0] != 0x27 || data[1] != 0x18) return AMARAN_UNKNOWN;
    const uint8_t *uuid = data + 2;
    if (is_sidus) *is_sidus = amaran_uuid_is_sidus(uuid, addr);
    return amaran_identify_uuid(uuid, addr);
}
