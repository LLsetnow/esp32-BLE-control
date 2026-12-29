#include "scene_fade.h"
#include "fixture_internal.h"
#include "ble_mock_driver.h"

#define FRAME_MS 100

typedef struct {
    uint8_t intensity;
    uint16_t cct;
    bool on;
    light_mode_t mode;
} endpoint_t;

static struct {
    endpoint_t from[FIXTURE_COUNT], to[FIXTURE_COUNT];
    uint8_t from_master, to_master;
    uint16_t duration;
    uint32_t next_frame;
    uint32_t start;
} fade;

static endpoint_t endpoint(const fixture_t *f) {
    return (endpoint_t){f->intensity, f->cct, f->on && !g_console.blackout, f->mode};
}

bool scene_fade_active(void) { return fade.duration != 0; }

void scene_fade_cancel(void) {
    if (!fade.duration) return;
    fade.duration = 0;
    g_console.active_scene_id = -1;
}

static uint32_t blend(uint32_t a, uint32_t b, uint32_t elapsed) {
    return (a * (fade.duration - elapsed) + b * elapsed + fade.duration / 2) / fade.duration;
}

bool scene_fade_tick(uint32_t now) {
    uint32_t elapsed = now - fade.start;
    if (!fade.duration || (elapsed < fade.next_frame && elapsed < fade.duration)) return false;
    bool done = elapsed >= fade.duration;
    if (done) elapsed = fade.duration;
    g_console.master_dimmer = blend(fade.from_master, fade.to_master, elapsed);
    for (int i = 0; i < FIXTURE_COUNT; ++i) {
        fixture_t *f = &g_console.fixtures[i];
        if (f->type == FIXTURE_TYPE_FLASH) continue;
        endpoint_t a = fade.from[i], b = fade.to[i];
        f->on = b.on || (a.on && !done);
        f->mode = !b.on && !done ? a.mode : b.mode;
        // Interpolate the actual output. Interpolating two factors separately
        // would produce a brightness hump when master and level cross.
        uint32_t scaled = blend(a.on ? a.intensity * fade.from_master : 0,
                                b.on ? b.intensity * fade.to_master : 0, elapsed);
        uint8_t master = g_console.master_dimmer;
        uint32_t level = master ? (scaled + master / 2) / master : 0;
        f->intensity = done ? b.intensity : (level > 100 ? 100 : level);
        f->cct = done ? b.cct : !b.on ? a.cct : blend(a.cct, b.cct, elapsed);
        if (f->paired && (a.on || b.on || done)) {
            bool power = (!a.on && b.on && !elapsed) || (!b.on && done);
            ble_emit_scene_frame(f, power);
        }
    }
    fade.next_frame = elapsed + FRAME_MS;
    if (done) fade.duration = 0;
    return true;
}

void scene_fade_start(uint8_t scene, uint16_t duration_ms, uint32_t now) {
    if (scene >= SCENE_COUNT) return;
    scene_fade_cancel();
    if (!duration_ms) {
        scene_apply(scene);
        ble_mock_emit_scene_apply(&g_console.scenes[scene]);
        return;
    }
    fade.from_master = g_console.master_dimmer;
    for (int i = 0; i < FIXTURE_COUNT; ++i) fade.from[i] = endpoint(&g_console.fixtures[i]);
    // Resolve model limits and non-interpolated parameters with the same
    // code path as an instant recall. No intermediate state leaves the lock.
    scene_apply(scene);
    fade.to_master = g_console.master_dimmer;
    for (int i = 0; i < FIXTURE_COUNT; ++i) fade.to[i] = endpoint(&g_console.fixtures[i]);
    fade.duration = duration_ms;
    fade.start = now;
    fade.next_frame = 0;
    scene_fade_tick(now);
}
