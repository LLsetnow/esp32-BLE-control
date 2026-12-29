#pragma once

#include "fixture_model.h"

// Copies only. No pointers into the mutable model survive the UI lock.
typedef struct {
    fixture_t fixture;
    amaran_profile_t profile;
    ui_tab_t active_tab;
    uint8_t selected_fixture_id;
    uint8_t master_dimmer;
    uint8_t brightness;
    int8_t active_scene_id;
    bool blackout;
    bool fresh_level;
    uint32_t feedback_drops;
} fixture_view_t;

typedef struct {
    uint32_t online_mask;
    uint8_t paired_count;
    int8_t rssi[FIXTURE_COUNT];
    uint16_t address[FIXTURE_COUNT];
} fixture_overview_t;

bool fixture_state_read(uint8_t slot, fixture_view_t *out);
bool fixture_state_selected(fixture_view_t *out);
bool fixture_state_output(uint8_t slot, fixture_view_t *out);
bool fixture_state_overview(fixture_overview_t *out);

bool fixture_same_target(const fixture_t *a, const fixture_t *b);
bool fixture_same_settings(const fixture_t *a, const fixture_t *b);
void fixture_state_mark_edit(uint8_t slot);
void fixture_state_mark_all(void);
void fixture_state_stage_godox(uint8_t slot, uint16_t addr);
