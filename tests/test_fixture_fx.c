#include "fixture_fx.h"
#include "amaran_telink.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static amaran_status_t sample(fixture_t *f, uint8_t master, unsigned ms) {
    uint8_t frame[10];
    const amaran_profile_t *p = amaran_profile(f->model);
    assert(fixture_fx_sample(f, p, master, ms, frame));
    amaran_status_t st;
    assert(amaran_telink_decode_status(frame, &st));
    assert(st.intensity <= 10 * fixture_scaled_intensity(f, master));
    if (st.is_hs) {
        assert(f->fx == FX_POLICE && f->type == FIXTURE_TYPE_RGB_CCT);
        assert(st.sat == 100 && (st.hue == 0 || st.hue == 240));
    } else {
        assert(st.cct_kelvin >= p->min_k && st.cct_kelvin <= p->max_k);
    }
    return st;
}

int main(void) {
    fixture_t f = {.proto = PROTO_AMARAN_MESH, .mode = LIGHT_MODE_FX, .on = true,
                   .intensity = 80, .cct = 4500, .gm = 10};
    const amaran_model_t models[] = {AMARAN_ACE_25C, AMARAN_ACE_25X, AMARAN_60D};
    for (unsigned m = 0; m < 3; ++m) {
        f.model = models[m];
        f.type = m ? FIXTURE_TYPE_BI_COLOR : FIXTURE_TYPE_RGB_CCT;
        for (f.fx = 0; f.fx < FX_COUNT; ++f.fx) {
            unsigned last_changes = 0;
            for (f.fx_speed = 1; f.fx_speed <= 10; ++f.fx_speed) {
                unsigned changes = 0;
                uint16_t previous = sample(&f, 50, 0).intensity;
                unsigned lo = previous, hi = previous;
                for (unsigned t = 100; t <= 12000; t += 100) {
                    amaran_status_t st = sample(&f, 50, t);
                    if (st.intensity != previous) ++changes;
                    if (st.intensity < lo) lo = st.intensity;
                    if (st.intensity > hi) hi = st.intensity;
                    previous = st.intensity;
                }
                assert(hi > lo && changes > 0);
                assert(sample(&f, 0, 860).intensity == 0);
                if (f.fx_speed == 1) last_changes = changes;
                if (f.fx_speed == 10 && f.fx != FX_BREATHE && f.fx != FX_FIRE)
                    assert(changes > last_changes);
            }
        }
    }
    f.model = AMARAN_ACE_25C;
    f.type = FIXTURE_TYPE_RGB_CCT;
    f.fx = FX_POLICE;
    f.fx_speed = 10;
    assert(sample(&f, 100, 0).is_hs && sample(&f, 100, 0).hue == 0);
    assert(sample(&f, 100, 240).hue == 240);
    f.fx = FX_BREATHE;
    assert(sample(&f, 50, 960).intensity == 400);
    f.fx_speed = 1;
    assert(sample(&f, 50, 960).intensity < 100);
    assert(sample(&f, 50, 3840).intensity == 400);
    f.fx = FX_FIRE;
    assert(sample(&f, 100, 240).cct_kelvin != sample(&f, 100, 0).cct_kelvin);
    uint8_t out[10];
    const amaran_profile_t *p = amaran_profile(f.model);
    f.fx = FX_COUNT;
    assert(!fixture_fx_sample(&f, p, 100, 0, out));
    f.fx = FX_TV;
    f.on = false;
    assert(!fixture_fx_sample(&f, p, 100, 0, out));
    f.on = true;
    f.proto = PROTO_GODOX_MESH;
    assert(!fixture_fx_sample(&f, p, 100, 0, out));
    f.proto = PROTO_NANLITE_MESH;
    assert(!fixture_fx_sample(&f, p, 100, 0, out));
    puts("Six FX patterns, ten speeds and three lamp profiles passed");
}
