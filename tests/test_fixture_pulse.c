#include <assert.h>
#include <stdio.h>
#include "fixture_pulse.h"
int main(void) {
    uint8_t level=0;
    assert(!fixture_pulse_level(0,&level));
    assert(!fixture_pulse_level(1,&level));
    assert(!fixture_pulse_level(101,&level));
    assert(!fixture_pulse_level(60,NULL));
    for (unsigned n=2;n<=100;n++) {
        assert(fixture_pulse_level(n,&level));
        assert(level>=1 && level<n && level==n/2);
    }
    puts("Dim-only pulse level guards passed");
    return 0;
}
