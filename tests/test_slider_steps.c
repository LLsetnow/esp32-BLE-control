#include "amaran_profile.h"
#include "slider_steps.h"

#include <assert.h>
#include <stdio.h>

static void check_steps(int min, int max, int step) {
    assert(slider_step(min, -1, step, min, max) == min);
    assert(slider_step(max, 1, step, min, max) == max);
    for (int v = min; v + step <= max; v += step) {
        int up = slider_step(v, 1, step, min, max);
        assert(up == v + step);
        assert(slider_step(up, -1, step, min, max) == v);
    }
}

int main(void) {
    for (int i = 0; i < AMARAN_MODEL_COUNT; ++i) {
        const amaran_profile_t *p = amaran_profile(i);
        assert((p->max_k - p->min_k) % CCT_STEP_K == 0);
        check_steps(p->min_k, p->max_k, CCT_STEP_K);
    }
    check_steps(0, 100, 1);
    check_steps(10, 100, 1);
    check_steps(0, 360, 1);
    check_steps(-100, 100, 10);
    check_steps(1, 10, 1);
    assert(slider_step(9990, 1, CCT_STEP_K, 2300, 10000) == 10000);
    assert(slider_step(2310, -1, CCT_STEP_K, 2300, 10000) == 2300);
    puts("Slider steps and limits passed");
}
