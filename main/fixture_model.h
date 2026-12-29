#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "amaran_profile.h"

#define FIXTURE_COUNT      10
#define SCENE_COUNT        6
#define AD200_STEP_COUNT   25
#define FX_COUNT           6
#define GEL_COUNT          6

typedef enum {
    FIXTURE_TYPE_RGB_CCT = 0,
    FIXTURE_TYPE_BI_COLOR,
    FIXTURE_TYPE_FLASH,
    FIXTURE_TYPE_UNKNOWN,
} fixture_type_t;

typedef enum {
    PROTO_AMARAN_MESH = 0,
    PROTO_BLE_GATT,
    PROTO_GODOX_24G,
    PROTO_GODOX_MESH,
    PROTO_NANLITE_MESH,
    PROTO_NANLITE_UART,
} fixture_proto_t;

typedef enum {
    LIGHT_MODE_CCT = 0,
    LIGHT_MODE_HSI,
    LIGHT_MODE_FX,
    LIGHT_MODE_WHEEL,
} light_mode_t;

typedef enum {
    FLASH_MODE_M = 0,
    FLASH_MODE_TTL,
    FLASH_MODE_MULTI,
} flash_mode_t;

typedef enum {
    TAB_CONTROL = 0,
    TAB_MIXER,
    TAB_SCENES,
    TAB_SETTINGS,
} ui_tab_t;

typedef enum {
    SLEEP_NEVER = 0,
    SLEEP_1M,
    SLEEP_5M,
} sleep_mode_t;

typedef struct {
    const char *main_str;
    const char *sub_str;
} ad200_step_t;

typedef struct {
    const char *name;
    const char *tag;
} fx_item_t;

typedef struct {
    const char *name;
    uint16_t hue;
    uint8_t sat;
    uint32_t hex_rgb;
} gel_swatch_t;

typedef struct {
    uint8_t id;
    char name[32];
    char brand[16];
    char proto_label[8];
    char addr[16];
    uint16_t mesh_addr;
    fixture_type_t type;
    fixture_proto_t proto;
    amaran_model_t model;
    uint16_t live_min_k;
    uint16_t live_max_k;
    uint8_t godox_kind;
    uint8_t nanlite_mac[6];
    uint8_t nanlite_model;
    enum { GD_POWER_UNKNOWN, GD_POWER_LAST, GD_POWER_LOCAL } power_source;

    bool on;
    light_mode_t mode;
    uint8_t intensity;   // 0..100
    uint16_t cct;        // Kelvin, limited by model
    int8_t gm;           // -100..+100
    uint16_t hue;        // 0..360
    uint8_t sat;         // 0..100
    uint8_t fx;          // 0..5
    uint8_t fx_speed;    // 1..10

    flash_mode_t flash_mode;
    uint8_t group_idx;   // 0=A, 1=B, 2=C, 3=D
    uint8_t power_idx;   // 0..24
    int8_t ttl_ev_tenths;// -30..+30 (-3.0..+3.0 EV)
    uint8_t multi_hz;    // 1..20
    uint8_t multi_times; // default 5
    bool model_on;
    uint8_t model_int;   // 0..100

    int8_t rssi;
    bool paired;
    bool connected;
    int64_t last_seen_ms;
} fixture_t;

static inline bool fixture_uses_mesh(const fixture_t *f) {
    return f->proto == PROTO_AMARAN_MESH || f->proto == PROTO_GODOX_MESH ||
           f->proto == PROTO_NANLITE_MESH;
}

static inline bool fixture_uses_nanlite(const fixture_t *f) {
    return f->proto == PROTO_NANLITE_MESH || f->proto == PROTO_NANLITE_UART;
}

const amaran_profile_t *fixture_profile(const fixture_t *f);

#define MESH_OFFLINE_MS 45000

static inline bool fixture_is_online_at(const fixture_t *f, int64_t now_ms) {
    return f->paired && f->connected &&
           ((!fixture_uses_mesh(f) && f->proto != PROTO_NANLITE_UART) ||
            (f->last_seen_ms > 0 && now_ms - f->last_seen_ms < MESH_OFFLINE_MS));
}

// Only sort visual rows. The fixture array is indexed by Mesh slots and scene snapshots.
typedef struct {
    uint8_t slots[FIXTURE_COUNT];
    uint8_t count;
    uint8_t online_count;
    uint32_t online_mask;
} fixture_list_t;

static inline fixture_list_t fixture_list_at(const fixture_t *fixtures, int64_t now_ms) {
    fixture_list_t list = {0};
    for (int i = 0; i < FIXTURE_COUNT; ++i) {
        if (fixture_is_online_at(&fixtures[i], now_ms)) {
            list.online_mask |= 1u << i;
            list.slots[list.count++] = i;
        }
    }
    list.online_count = list.count;
    for (int i = 0; i < FIXTURE_COUNT; ++i) {
        if (fixtures[i].paired && !(list.online_mask & (1u << i))) {
            list.slots[list.count++] = i;
        }
    }
    return list;
}

typedef struct {
    bool on;
    light_mode_t mode;
    uint8_t intensity;
    uint16_t cct;
    int8_t gm;
    uint16_t hue;
    uint8_t sat;
    uint8_t fx;
    uint8_t fx_speed;
    flash_mode_t flash_mode;
    uint8_t group_idx;
    uint8_t power_idx;
    int8_t ttl_ev_tenths;
    uint8_t multi_hz;
    uint8_t multi_times;
    bool model_on;
    uint8_t model_int;
} fixture_snapshot_t;

typedef struct {
    uint8_t id;
    char name[32];
    char desc[64];
    uint8_t master_dimmer;
    fixture_snapshot_t snaps[FIXTURE_COUNT];
} scene_t;

typedef struct {
    fixture_t fixtures[FIXTURE_COUNT];
    scene_t scenes[SCENE_COUNT];
    ui_tab_t active_tab;
    uint8_t selected_fixture_id;
    bool blackout;
    uint8_t master_dimmer;   // 0..100
    int8_t active_scene_id;  // -1 if none
    uint8_t brightness;      // 10..100
    sleep_mode_t sleep_mode;
    uint8_t battery_pct;
    bool reconnecting;
} console_state_t;

extern const ad200_step_t k_ad200_steps[AD200_STEP_COUNT];
extern const fx_item_t k_fx_list[FX_COUNT];
extern const gel_swatch_t k_gel_swatches[GEL_COUNT];
amaran_gm_scale_t fixture_gm_scale(const fixture_t *f);
void fixture_limit_color(fixture_t *f);

static inline uint8_t fixture_scaled_intensity(const fixture_t *f, uint8_t master) {
    if (!f) return 0;
    if (f->type == FIXTURE_TYPE_FLASH) return f->power_idx;
    return (uint8_t)((f->intensity * master + 50) / 100);
}

void console_model_init(void);
void console_model_reset_defaults(void);
void console_model_save_scenes_nvs(void);
bool console_model_load_scenes_nvs(void);

uint8_t fixture_get_effective_intensity(const fixture_t *f);
uint32_t cct_to_rgb24(uint16_t cct);
uint32_t hsl_to_rgb24(uint16_t h_deg, uint8_t s_pct, uint8_t l_pct);
uint32_t hsv_to_rgb24(uint16_t h_deg, uint8_t s_pct, uint8_t v_pct);
uint32_t fixture_get_color24(const fixture_t *f, bool ignore_blackout);
uint32_t snapshot_get_color24(const fixture_t *base, const fixture_snapshot_t *snap);
void fixture_get_summary(const fixture_t *f, bool online, char *buf, size_t buf_len);

void scene_apply(uint8_t scene_id);
void scene_save_current(uint8_t scene_id);
void console_model_sync_amaran_cfg(void);
int console_model_find_by_mesh_addr(uint16_t mesh_addr);
fixture_list_t console_model_fixture_list(void);
uint8_t console_model_get_paired_count(void);
