#include "fixture_identity.h"

#include <ctype.h>
#include <string.h>
#include <strings.h>

static const amaran_profile_t ml100bi = {"ML100Bi", AMARAN_KIND_BI_COLOR, 2800, 6500, GM_NONE};

static bool token(const char *text, const char *word) {
    size_t n = strlen(word);
    for (const char *p = text; *p; ++p) {
        if (p != text && isalnum((unsigned char)p[-1])) continue;
        if (!strncasecmp(p, word, n) && !isalnum((unsigned char)p[n])) return true;
    }
    return false;
}

fixture_identity_t fixture_identify(const char *name, bool confirmed_ml100bi, amaran_model_t paired) {
    if (!name) name = "";
    bool ml = token(name, "ML100Bi") || token(name, "ML-100Bi") || token(name, "ML 100Bi");
    bool generic = !strcasecmp(name, "GD_LED") || !strcasecmp(name, "Godox") || !strcmp(name, "神牛");
    bool godox = ml || confirmed_ml100bi || token(name, "GD_LED") ||
                 token(name, "Godox") || strstr(name, "神牛");
    bool sidus = token(name, "SLCK") || token(name, "Sidus") || token(name, "Aputure");
    amaran_model_t model = amaran_identify(name);
    bool series = model && (token(name, "Ace") || token(name, "Pano") || token(name, "COB") ||
                            token(name, "Ace25c") || token(name, "Ace25x") || token(name, "Pano120c") ||
                            token(name, "COB60x") || token(name, "COB60xS"));
    bool amaran = token(name, "amaran") || strstr(name, "艾蒙拉") || series ||
                  (model && !strncasecmp(name, "amaran", 6));
    if (godox && (sidus || amaran)) return (fixture_identity_t){.brand = BRAND_CONFLICT};
    if (godox) return (fixture_identity_t){
        .brand = BRAND_GODOX, .profile = (confirmed_ml100bi || ml) ? &ml100bi : NULL,
        .manual = confirmed_ml100bi, .can_confirm = generic,
    };
    if (paired || amaran) return (fixture_identity_t){
        .brand = BRAND_AMARAN, .profile = amaran_profile(paired ? paired : model),
    };
    return (fixture_identity_t){.brand = sidus ? BRAND_SIDUS : BRAND_UNKNOWN};
}

bool fixture_can_pair_sidus(fixture_identity_t id, uint8_t bearer, const uint8_t uuid[16]) {
    return (id.brand == BRAND_AMARAN || id.brand == BRAND_SIDUS) &&
           (bearer == 1 || bearer == 2) && uuid && memcmp(uuid, (uint8_t[16]){0}, 16);
}

// Observed Sidus scan response includes its full address and protocol version.
// A Telink company ID, MAC prefix or Mesh service alone is shared across brands.
bool fixture_sidus_report(const uint8_t addr[6], const uint8_t *data, size_t len) {
    return len == 29 && data[0] == 0x11 && data[1] == 0x02 && data[2] == 0 &&
           !memcmp(data + 3, addr, 6) && data[9] == 0x02;
}
