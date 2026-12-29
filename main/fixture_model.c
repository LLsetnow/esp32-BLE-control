#include "scene_fade.h"
#include "fixture_fx.h"
#include "fixture_internal.h"
#include "ui_text.h"
#include "amaran_mesh.h"
#include "godox.h"
#include "nanlite.h"

#include <stdio.h>
#include <string.h>
#include <math.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"

static const char *TAG = "MODEL";
static const char *NVS_NS = "light_console";
static const char *NVS_KEY_SCENES = "scenes_v2";
static const char *NVS_KEY_SCENES_V1 = "scenes_v1";

typedef struct {
    uint8_t id;
    char name[32];
    char desc[64];
    uint8_t master_dimmer;
    fixture_snapshot_t snaps[5];
} scene_v1_t;

console_state_t g_console;

const ad200_step_t k_ad200_steps[AD200_STEP_COUNT] = {
    {"1/256", ""},     {"1/256", "+0.3"}, {"1/256", "+0.7"},
    {"1/128", ""},     {"1/128", "+0.3"}, {"1/128", "+0.7"},
    {"1/64",  ""},     {"1/64",  "+0.3"}, {"1/64",  "+0.7"},
    {"1/32",  ""},     {"1/32",  "+0.3"}, {"1/32",  "+0.7"},
    {"1/16",  ""},     {"1/16",  "+0.3"}, {"1/16",  "+0.7"},
    {"1/8",   ""},     {"1/8",   "+0.3"}, {"1/8",   "+0.7"},
    {"1/4",   ""},     {"1/4",   "+0.3"}, {"1/4",   "+0.7"},
    {"1/2",   ""},     {"1/2",   "+0.3"}, {"1/2",   "+0.7"},
    {"1/1",   ""},
};

const fx_item_t k_fx_list[FX_COUNT] = {
    [FX_LIGHTNING] = {"闪电",   "LTG"},
    [FX_TV] = {"电视",   "TV"},
    [FX_BULB] = {"坏灯泡", "BLB"},
    [FX_POLICE] = {"警车",   "COP"},
    [FX_FIRE] = {"火焰",   "FIR"},
    [FX_BREATHE] = {"呼吸",   "PLS"},
};

const gel_swatch_t k_gel_swatches[GEL_COUNT] = {
    {"CTO 橙", 28,  90, 0xFF8C1A},
    {"CTB 蓝", 205, 85, 0x2699FF},
    {"青色",   180, 95, 0x0DE5E5},
    {"洋红",   315, 90, 0xF024BA},
    {"红色",   0,   95, 0xF22626},
    {"翠绿",   145, 90, 0x19D969},
};

const amaran_profile_t *fixture_profile(const fixture_t *f) {
    if (fixture_uses_nanlite(f)) {
        return &nanlite_model_by_id(f->nanlite_model)->profile;
    }
    const godox_model_t *gd = godox_saved(f->godox_kind);
    if (gd) return &gd->profile;
    if (f->model != AMARAN_UNKNOWN) return amaran_profile(f->model);
    if (f->live_min_k && f->live_max_k >= f->live_min_k && f->id < FIXTURE_COUNT) {
        static amaran_profile_t live[FIXTURE_COUNT];
        live[f->id] = (amaran_profile_t){
            .name = "",
            .kind = f->type == FIXTURE_TYPE_RGB_CCT ? AMARAN_KIND_RGB_CCT : AMARAN_KIND_BI_COLOR,
            .min_k = f->live_min_k,
            .max_k = f->live_max_k,
            .gm = f->type == FIXTURE_TYPE_RGB_CCT ? GM_STEPS : GM_NONE,
        };
        return &live[f->id];
    }
    return amaran_profile(AMARAN_UNKNOWN);
}

amaran_gm_scale_t fixture_gm_scale(const fixture_t *f) {
    if (fixture_uses_nanlite(f)) {
        const amaran_profile_t *p = fixture_profile(f);
        if (p->gm == GM_NONE || amaran_mesh_nanlite_full_state(f->id)) return GM_NONE;
        return f->proto == PROTO_NANLITE_MESH ? GM_RANGE_50 : p->gm;
    }
    if (f->proto == PROTO_GODOX_MESH) return fixture_profile(f)->gm;
    if (f->type != FIXTURE_TYPE_RGB_CCT) return GM_NONE;
    return f->model ? fixture_profile(f)->gm : GM_STEPS;
}

void fixture_limit_color(fixture_t *f) {
    if (f->type == FIXTURE_TYPE_FLASH) return;
    if (f->fx >= FX_COUNT) f->fx = FX_BREATHE;
    if (f->fx_speed < 1 || f->fx_speed > 10) f->fx_speed = 5;
    if (f->proto != PROTO_AMARAN_MESH && f->mode == LIGHT_MODE_FX) {
        f->mode = LIGHT_MODE_CCT;
    }
    f->cct = amaran_limit_cct(fixture_profile(f), f->cct);
    if (f->type != FIXTURE_TYPE_RGB_CCT &&
        (f->mode == LIGHT_MODE_HSI || f->mode == LIGHT_MODE_WHEEL)) {
        f->mode = LIGHT_MODE_CCT;
    }
    if (fixture_uses_nanlite(f)) {
        nanlite_transport_t tr = (f->proto == PROTO_NANLITE_MESH) ? NANLITE_TRANSPORT_MESH : NANLITE_TRANSPORT_UART;
        int limit = nanlite_gm_limit(fixture_profile(f), tr);
        if (f->gm < -limit) f->gm = (int8_t)-limit;
        if (f->gm > limit) f->gm = (int8_t)limit;
        return;
    }
    if (f->proto == PROTO_GODOX_MESH) {
        int limit = godox_gm_limit(fixture_profile(f));
        if (f->gm < -limit) f->gm = -limit;
        if (f->gm > limit) f->gm = limit;
        return;
    }
    // Keep scenes in their original -100..100 units. Telink carries 21 steps.
    int gm = fixture_gm_scale(f) == GM_NONE ? 0 : f->gm;
    if (gm < -100) gm = -100;
    if (gm > 100) gm = 100;
    f->gm = (gm / 10) * 10;
}

static const char *k_default_amaran_names[3] = {
    "300c 主灯",
    "Pano 120c 辅灯",
    "25c 轮廓灯",
};

static void init_default_fixtures(void) {
    memset(g_console.fixtures, 0, sizeof(g_console.fixtures));

    fixture_t *f0 = &g_console.fixtures[0];
    f0->id = 0; strcpy(f0->name, k_default_amaran_names[0]); strcpy(f0->brand, "艾蒙拉");
    strcpy(f0->proto_label, "Mesh"); strcpy(f0->addr, "--"); f0->mesh_addr = 0;
    f0->type = FIXTURE_TYPE_RGB_CCT; f0->proto = PROTO_AMARAN_MESH;
    f0->on = true; f0->mode = LIGHT_MODE_CCT; f0->intensity = 75; f0->cct = 5600;
    f0->gm = 0; f0->hue = 28; f0->sat = 85; f0->fx = 0; f0->fx_speed = 5;
    f0->rssi = 0; f0->paired = false; f0->connected = false; f0->last_seen_ms = 0;

    fixture_t *f1 = &g_console.fixtures[1];
    f1->id = 1; strcpy(f1->name, k_default_amaran_names[1]); strcpy(f1->brand, "艾蒙拉");
    strcpy(f1->proto_label, "Mesh"); strcpy(f1->addr, "--"); f1->mesh_addr = 0;
    f1->type = FIXTURE_TYPE_RGB_CCT; f1->proto = PROTO_AMARAN_MESH;
    f1->on = true; f1->mode = LIGHT_MODE_CCT; f1->intensity = 50; f1->cct = 5600;
    f1->gm = 0; f1->hue = 315; f1->sat = 90; f1->fx = 1; f1->fx_speed = 4;
    f1->rssi = 0; f1->paired = false; f1->connected = false; f1->last_seen_ms = 0;

    fixture_t *f2 = &g_console.fixtures[2];
    f2->id = 2; strcpy(f2->name, k_default_amaran_names[2]); strcpy(f2->brand, "艾蒙拉");
    strcpy(f2->proto_label, "Mesh"); strcpy(f2->addr, "--"); f2->mesh_addr = 0;
    f2->type = FIXTURE_TYPE_RGB_CCT; f2->proto = PROTO_AMARAN_MESH;
    f2->on = true; f2->mode = LIGHT_MODE_CCT; f2->intensity = 40; f2->cct = 3200;
    f2->gm = 0; f2->hue = 205; f2->sat = 85; f2->fx = 3; f2->fx_speed = 6;
    f2->rssi = 0; f2->paired = false; f2->connected = false; f2->last_seen_ms = 0;

    fixture_t *f3 = &g_console.fixtures[3];
    f3->id = 3; strcpy(f3->name, "ML100Bi"); strcpy(f3->brand, "Godox");
    strcpy(f3->proto_label, "BLE"); strcpy(f3->addr, "--");
    f3->type = FIXTURE_TYPE_BI_COLOR; f3->proto = PROTO_BLE_GATT;
    f3->on = true; f3->mode = LIGHT_MODE_CCT; f3->intensity = 60; f3->cct = 4500;
    f3->gm = 0; f3->hue = 0; f3->sat = 0; f3->fx = 0; f3->fx_speed = 5;
    f3->rssi = 0; f3->paired = false; f3->connected = false;

    fixture_t *f4 = &g_console.fixtures[4];
    f4->id = 4; strcpy(f4->name, "AD200 闪光灯"); strcpy(f4->brand, "Godox");
    strcpy(f4->proto_label, "2.4G"); strcpy(f4->addr, "--");
    f4->type = FIXTURE_TYPE_FLASH; f4->proto = PROTO_GODOX_24G;
    f4->on = true; f4->flash_mode = FLASH_MODE_M; f4->group_idx = 0;
    f4->power_idx = 13; f4->ttl_ev_tenths = 0; f4->multi_hz = 5; f4->multi_times = 5;
    f4->model_on = true; f4->model_int = 50;
    f4->rssi = 0; f4->paired = false; f4->connected = false;

    for (int i = 5; i < FIXTURE_COUNT; i++) {
        fixture_t *f = &g_console.fixtures[i];
        f->id = (uint8_t)i;
        snprintf(f->name, sizeof(f->name), "灯具 %d", i + 1);
        strcpy(f->brand, "艾蒙拉");
        strcpy(f->proto_label, "Mesh");
        strcpy(f->addr, "--");
        f->mesh_addr = 0;
        f->type = FIXTURE_TYPE_RGB_CCT;
        f->proto = PROTO_AMARAN_MESH;
        f->on = true;
        f->mode = LIGHT_MODE_CCT;
        f->intensity = 50;
        f->cct = 5600;
        f->gm = 0;
        f->hue = 28;
        f->sat = 85;
        f->fx = 0;
        f->fx_speed = 5;
        f->rssi = 0;
        f->paired = false;
        f->connected = false;
        f->last_seen_ms = 0;
    }
}

static fixture_snapshot_t make_const_snap(bool on, light_mode_t mode, uint8_t intensity,
                                          uint16_t cct, int8_t gm, uint16_t hue, uint8_t sat) {
    fixture_snapshot_t s = {0};
    s.on = on;
    s.mode = mode;
    s.intensity = intensity;
    s.cct = cct;
    s.gm = gm;
    s.hue = hue;
    s.sat = sat;
    s.fx_speed = 5;
    return s;
}

static fixture_snapshot_t make_flash_snap(bool on, uint8_t power_idx, bool model_on, uint8_t model_int) {
    fixture_snapshot_t s = {0};
    s.on = on;
    s.flash_mode = FLASH_MODE_M;
    s.group_idx = 0;
    s.power_idx = power_idx;
    s.ttl_ev_tenths = 0;
    s.multi_hz = 5;
    s.multi_times = 5;
    s.model_on = model_on;
    s.model_int = model_int;
    return s;
}

static void init_default_scenes(void) {
    memset(g_console.scenes, 0, sizeof(g_console.scenes));

    scene_t *s0 = &g_console.scenes[0];
    s0->id = 0; strcpy(s0->name, "访谈暖调"); strcpy(s0->desc, "4200K 柔和主光 + 暖色轮廓"); s0->master_dimmer = 100;
    s0->snaps[0] = make_const_snap(true,  LIGHT_MODE_CCT, 75, 4200, 0, 28,  85);
    s0->snaps[1] = make_const_snap(true,  LIGHT_MODE_CCT, 45, 3200, 0, 315, 90);
    s0->snaps[2] = make_const_snap(true,  LIGHT_MODE_CCT, 50, 3200, 0, 205, 85);
    s0->snaps[3] = make_const_snap(true,  LIGHT_MODE_CCT, 35, 4200, 0, 0,   0);
    s0->snaps[4] = make_flash_snap(false, 12, false, 30);

    scene_t *s1 = &g_console.scenes[1];
    s1->id = 1; strcpy(s1->name, "棚拍纯白"); strcpy(s1->desc, "全 5600K 标准日光布光"); s1->master_dimmer = 100;
    s1->snaps[0] = make_const_snap(true,  LIGHT_MODE_CCT, 85, 5600, 0, 28,  85);
    s1->snaps[1] = make_const_snap(true,  LIGHT_MODE_CCT, 65, 5600, 0, 315, 90);
    s1->snaps[2] = make_const_snap(true,  LIGHT_MODE_CCT, 50, 5600, 0, 205, 85);
    s1->snaps[3] = make_const_snap(true,  LIGHT_MODE_CCT, 60, 5600, 0, 0,   0);
    s1->snaps[4] = make_flash_snap(false, 15, false, 50);

    scene_t *s2 = &g_console.scenes[2];
    s2->id = 2; strcpy(s2->name, "赛博蓝粉"); strcpy(s2->desc, "青蓝主光 + 洋红氛围轮廓"); s2->master_dimmer = 100;
    s2->snaps[0] = make_const_snap(true,  LIGHT_MODE_HSI, 80, 5600, 0, 200, 90);
    s2->snaps[1] = make_const_snap(true,  LIGHT_MODE_HSI, 70, 4500, 0, 318, 95);
    s2->snaps[2] = make_const_snap(true,  LIGHT_MODE_HSI, 85, 5600, 0, 185, 90);
    s2->snaps[3] = make_const_snap(false, LIGHT_MODE_CCT, 20, 5600, 0, 0,   0);
    s2->snaps[4] = make_flash_snap(true,  13, false, 40);

    scene_t *s3 = &g_console.scenes[3];
    s3->id = 3; strcpy(s3->name, "电影青橙"); strcpy(s3->desc, "3200K 暖人像 + 冰蓝背景光"); s3->master_dimmer = 100;
    s3->snaps[0] = make_const_snap(true,  LIGHT_MODE_CCT, 80, 3200, 0, 28,  85);
    s3->snaps[1] = make_const_snap(true,  LIGHT_MODE_HSI, 65, 5600, 0, 198, 88);
    s3->snaps[2] = make_const_snap(true,  LIGHT_MODE_HSI, 75, 3200, 0, 28,  90);
    s3->snaps[3] = make_const_snap(true,  LIGHT_MODE_CCT, 30, 3200, 0, 0,   0);
    s3->snaps[4] = make_flash_snap(false, 12, false, 40);

    scene_t *s4 = &g_console.scenes[4];
    s4->id = 4; strcpy(s4->name, "人像闪光"); strcpy(s4->desc, "AD200 1/8 主闪 + 微弱常亮造型"); s4->master_dimmer = 80;
    s4->snaps[0] = make_const_snap(true,  LIGHT_MODE_CCT, 25, 5600, 0, 28,  85);
    s4->snaps[1] = make_const_snap(false, LIGHT_MODE_CCT, 0,  5600, 0, 315, 90);
    s4->snaps[2] = make_const_snap(true,  LIGHT_MODE_CCT, 35, 5600, 0, 205, 85);
    s4->snaps[3] = make_const_snap(false, LIGHT_MODE_CCT, 0,  4500, 0, 0,   0);
    s4->snaps[4] = make_flash_snap(true,  15, true, 60);

    scene_t *s5 = &g_console.scenes[5];
    s5->id = 5; strcpy(s5->name, "全关待机"); strcpy(s5->desc, "关闭全部灯具输出"); s5->master_dimmer = 100;
    s5->snaps[0] = make_const_snap(false, LIGHT_MODE_CCT, 0,  5600, 0, 28,  85);
    s5->snaps[1] = make_const_snap(false, LIGHT_MODE_CCT, 0,  5600, 0, 315, 90);
    s5->snaps[2] = make_const_snap(false, LIGHT_MODE_CCT, 0,  3200, 0, 205, 85);
    s5->snaps[3] = make_const_snap(false, LIGHT_MODE_CCT, 0,  4500, 0, 0,   0);
    s5->snaps[4] = make_flash_snap(false, 13, false, 0);

    for (int i = 5; i < FIXTURE_COUNT; i++) {
        s0->snaps[i] = make_const_snap(true,  LIGHT_MODE_CCT, 45, 4200, 0, 28,  85);
        s1->snaps[i] = make_const_snap(true,  LIGHT_MODE_CCT, 60, 5600, 0, 28,  85);
        s2->snaps[i] = make_const_snap(true,  LIGHT_MODE_HSI, 70, 5600, 0, (i & 1) ? 318 : 195, 90);
        s3->snaps[i] = make_const_snap(true,  LIGHT_MODE_HSI, 60, 3200, 0, (i & 1) ? 198 : 28,  88);
        s4->snaps[i] = make_const_snap(false, LIGHT_MODE_CCT, 0,  5600, 0, 28,  85);
        s5->snaps[i] = make_const_snap(false, LIGHT_MODE_CCT, 0,  5600, 0, 28,  85);
    }
}

void console_model_reset_defaults(void) {
    scene_fade_cancel();
    for (int i = 0; i < FIXTURE_COUNT; ++i) fixture_state_invalidate(i);
    init_default_fixtures();
    init_default_scenes();
    g_console.active_tab = TAB_CONTROL;
    g_console.selected_fixture_id = 0;
    g_console.blackout = false;
    g_console.master_dimmer = 100;
    g_console.active_scene_id = -1;
    g_console.brightness = 100;
    g_console.sleep_mode = SLEEP_5M;
    g_console.battery_pct = 86;
    g_console.reconnecting = false;
}

void console_model_init(void) {
    console_model_reset_defaults();
    if (console_model_load_scenes_nvs()) {
        ESP_LOGI(TAG, "Loaded saved scenes from NVS");
    }
}

void console_model_save_scenes_nvs(void) {
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, NVS_KEY_SCENES, g_console.scenes, sizeof(g_console.scenes));
    nvs_commit(h);
    nvs_close(h);
}

bool console_model_load_scenes_nvs(void) {
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return false;
    size_t sz = sizeof(g_console.scenes);
    esp_err_t err = nvs_get_blob(h, NVS_KEY_SCENES, g_console.scenes, &sz);
    if (err == ESP_OK && sz == sizeof(g_console.scenes)) {
        nvs_close(h);
        return true;
    }

    scene_v1_t v1[SCENE_COUNT];
    size_t sz1 = sizeof(v1);
    err = nvs_get_blob(h, NVS_KEY_SCENES_V1, v1, &sz1);
    nvs_close(h);
    if (err == ESP_OK && sz1 == sizeof(v1)) {
        for (int s = 0; s < SCENE_COUNT; s++) {
            g_console.scenes[s].id = v1[s].id;
            memcpy(g_console.scenes[s].name, v1[s].name, sizeof(g_console.scenes[s].name));
            memcpy(g_console.scenes[s].desc, v1[s].desc, sizeof(g_console.scenes[s].desc));
            if (strcmp(g_console.scenes[s].desc, "关闭全部 5 盏灯具输出") == 0) {
                strcpy(g_console.scenes[s].desc, "关闭全部灯具输出");
            }
            g_console.scenes[s].master_dimmer = v1[s].master_dimmer;
            for (int k = 0; k < 5; k++) {
                g_console.scenes[s].snaps[k] = v1[s].snaps[k];
            }
        }
        console_model_save_scenes_nvs();
        ESP_LOGI(TAG, "Migrated scenes_v1 (5 slots) to scenes_v2 (%d slots)", FIXTURE_COUNT);
        return true;
    }
    return false;
}

uint8_t fixture_get_effective_intensity(const fixture_t *f) {
    return fixture_scaled_intensity(f, g_console.master_dimmer);
}

uint32_t cct_to_rgb24(uint16_t cct) {
    // Illustrative white-point preview, shared with the temperature track.
    static const struct { int k, r, g, b; } stops[] = {
        {1800, 255, 99, 0}, {2300, 255, 137, 38}, {3200, 255, 185, 110}, {4500, 255, 228, 181},
        {5600, 244, 248, 255}, {7500, 206, 230, 255}, {10000, 161, 202, 255},
    };
    unsigned i = 1;
    while (i + 1 < sizeof(stops) / sizeof(stops[0]) && cct > stops[i].k) ++i;
    float t = (float)(cct - stops[i-1].k) / (stops[i].k - stops[i-1].k);
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    int r = lroundf(stops[i-1].r + t * (stops[i].r - stops[i-1].r));
    int g = lroundf(stops[i-1].g + t * (stops[i].g - stops[i-1].g));
    int b = lroundf(stops[i-1].b + t * (stops[i].b - stops[i-1].b));
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

uint32_t hsl_to_rgb24(uint16_t h_deg, uint8_t s_pct, uint8_t l_pct) {
    float h = (float)(h_deg % 360) / 60.0f;
    float s = (float)s_pct / 100.0f;
    float l = (float)l_pct / 100.0f;
    float c = (1.0f - fabsf(2.0f * l - 1.0f)) * s;
    float x = c * (1.0f - fabsf(fmodf(h, 2.0f) - 1.0f));
    float m = l - c * 0.5f;
    float rf = 0, gf = 0, bf = 0;
    if (h < 1.0f)      { rf = c; gf = x; bf = 0; }
    else if (h < 2.0f) { rf = x; gf = c; bf = 0; }
    else if (h < 3.0f) { rf = 0; gf = c; bf = x; }
    else if (h < 4.0f) { rf = 0; gf = x; bf = c; }
    else if (h < 5.0f) { rf = x; gf = 0; bf = c; }
    else               { rf = c; gf = 0; bf = x; }
    uint32_t r = (uint32_t)lroundf((rf + m) * 255.0f);
    uint32_t g = (uint32_t)lroundf((gf + m) * 255.0f);
    uint32_t b = (uint32_t)lroundf((bf + m) * 255.0f);
    return (r << 16) | (g << 8) | b;
}

uint32_t hsv_to_rgb24(uint16_t h_deg, uint8_t s_pct, uint8_t v_pct) {
    float h = (float)(h_deg % 360) / 60.0f;
    float s = (float)s_pct / 100.0f;
    float v = (float)v_pct / 100.0f;
    float c = v * s;
    float x = c * (1.0f - fabsf(fmodf(h, 2.0f) - 1.0f));
    float m = v - c;
    float rf = 0, gf = 0, bf = 0;
    if (h < 1.0f)      { rf = c; gf = x; bf = 0; }
    else if (h < 2.0f) { rf = x; gf = c; bf = 0; }
    else if (h < 3.0f) { rf = 0; gf = c; bf = x; }
    else if (h < 4.0f) { rf = 0; gf = x; bf = c; }
    else if (h < 5.0f) { rf = x; gf = 0; bf = c; }
    else               { rf = c; gf = 0; bf = x; }
    uint32_t r = (uint32_t)lroundf((rf + m) * 255.0f);
    uint32_t g = (uint32_t)lroundf((gf + m) * 255.0f);
    uint32_t b = (uint32_t)lroundf((bf + m) * 255.0f);
    return (r << 16) | (g << 8) | b;
}

uint32_t fixture_get_color24(const fixture_t *f, bool ignore_blackout) {
    if (!f) return 0x374151;
    if ((!ignore_blackout && g_console.blackout) || !f->on) {
        return 0x374151;
    }
    if (f->type == FIXTURE_TYPE_FLASH) {
        return 0xFF9500;
    }
    if (f->mode == LIGHT_MODE_HSI || f->mode == LIGHT_MODE_WHEEL) {
        return hsv_to_rgb24(f->hue, f->sat, 100);
    }
    if (f->mode == LIGHT_MODE_FX) {
        return 0xA855F7;
    }
    return cct_to_rgb24(f->cct);
}

uint32_t snapshot_get_color24(const fixture_t *base, const fixture_snapshot_t *snap) {
    if (!base || !snap || !snap->on) return 0x374151;
    if (base->type == FIXTURE_TYPE_FLASH) return 0xFF9500;
    if (base->type == FIXTURE_TYPE_RGB_CCT && (snap->mode == LIGHT_MODE_HSI || snap->mode == LIGHT_MODE_WHEEL)) {
        return hsv_to_rgb24(snap->hue, snap->sat, 100);
    }
    if (base->proto != PROTO_GODOX_MESH && !fixture_uses_nanlite(base) && snap->mode == LIGHT_MODE_FX) return 0xA855F7;
    return cct_to_rgb24(amaran_limit_cct(fixture_profile(base), snap->cct ? snap->cct : 5600));
}

void fixture_get_summary(const fixture_t *f, bool online, char *buf, size_t buf_len) {
    if (!f || !buf || buf_len == 0) return;
    if (!online) {
        snprintf(buf, buf_len, UI_OFFLINE);
        return;
    }
    if (g_console.blackout) {
        snprintf(buf, buf_len, "BLACKOUT");
        return;
    }
    if (f->proto == PROTO_GODOX_MESH && f->power_source == GD_POWER_UNKNOWN) {
        snprintf(buf, buf_len, UI_POWER_UNKNOWN);
        return;
    }
    if (!f->on) {
        snprintf(buf, buf_len, f->power_source == GD_POWER_LAST ? UI_LAST_OFF : UI_POWER_OFF);
        return;
    }
    if (f->type == FIXTURE_TYPE_FLASH) {
        if (f->flash_mode == FLASH_MODE_M) {
            const ad200_step_t *p = &k_ad200_steps[f->power_idx < AD200_STEP_COUNT ? f->power_idx : 0];
            if (p->sub_str[0]) {
                snprintf(buf, buf_len, "M · %s %s", p->main_str, p->sub_str);
            } else {
                snprintf(buf, buf_len, "M · %s", p->main_str);
            }
        } else if (f->flash_mode == FLASH_MODE_TTL) {
            float ev = f->ttl_ev_tenths / 10.0f;
            snprintf(buf, buf_len, "TTL · %+.1f EV", ev);
        } else {
            snprintf(buf, buf_len, "Multi · %uHz", f->multi_hz);
        }
        return;
    }

    uint8_t eff = fixture_get_effective_intensity(f);
    char int_str[24];
    if (g_console.master_dimmer < 100) {
        snprintf(int_str, sizeof(int_str), "%u%%→%u%%", f->intensity, eff);
    } else {
        snprintf(int_str, sizeof(int_str), "%u%%", f->intensity);
    }

    if (f->mode == LIGHT_MODE_HSI || f->mode == LIGHT_MODE_WHEEL) {
        snprintf(buf, buf_len, UI_LIVE_HUE, int_str, f->hue);
    } else if (f->mode == LIGHT_MODE_FX) {
        const char *fx_name = (f->fx < FX_COUNT) ? k_fx_list[f->fx].name : "特效";
        snprintf(buf, buf_len, UI_LIVE_FX, int_str, fx_name);
    } else {
        snprintf(buf, buf_len, UI_LIVE_CCT, int_str, f->cct);
    }
}

void scene_apply(uint8_t scene_id) {
    if (scene_id >= SCENE_COUNT) return;
    const scene_t *sc = &g_console.scenes[scene_id];
    for (int i = 0; i < FIXTURE_COUNT; i++) {
        fixture_t *f = &g_console.fixtures[i];
        const fixture_snapshot_t *s = &sc->snaps[i];
        f->on = s->on;
        if (f->proto == PROTO_GODOX_MESH) f->power_source = GD_POWER_LOCAL;
        if (f->type == FIXTURE_TYPE_FLASH) {
            f->flash_mode = s->flash_mode;
            f->group_idx = s->group_idx;
            f->power_idx = s->power_idx;
            f->ttl_ev_tenths = s->ttl_ev_tenths;
            f->multi_hz = s->multi_hz ? s->multi_hz : 5;
            f->multi_times = s->multi_times ? s->multi_times : 5;
            f->model_on = s->model_on;
            f->model_int = s->model_int;
        } else {
            f->mode = s->mode;
            f->intensity = s->intensity;
            f->cct = s->cct ? s->cct : 5600;
            f->gm = s->gm;
            f->hue = s->hue;
            f->sat = s->sat;
            f->fx = s->fx;
            f->fx_speed = s->fx_speed ? s->fx_speed : 5;
            fixture_limit_color(f);
        }
    }
    g_console.master_dimmer = sc->master_dimmer;
    g_console.active_scene_id = (int8_t)scene_id;
    g_console.blackout = false;
}

void scene_save_current(uint8_t scene_id) {
    scene_fade_cancel();
    if (scene_id >= SCENE_COUNT) return;
    scene_t *sc = &g_console.scenes[scene_id];
    sc->master_dimmer = g_console.master_dimmer;
    for (int i = 0; i < FIXTURE_COUNT; i++) {
        const fixture_t *f = &g_console.fixtures[i];
        fixture_snapshot_t *s = &sc->snaps[i];
        s->on = f->on;
        s->mode = f->mode;
        s->intensity = f->intensity;
        s->cct = f->cct;
        s->gm = f->gm;
        s->hue = f->hue;
        s->sat = f->sat;
        s->fx = f->fx;
        s->fx_speed = f->fx_speed;
        s->flash_mode = f->flash_mode;
        s->group_idx = f->group_idx;
        s->power_idx = f->power_idx;
        s->ttl_ev_tenths = f->ttl_ev_tenths;
        s->multi_hz = f->multi_hz;
        s->multi_times = f->multi_times;
        s->model_on = f->model_on;
        s->model_int = f->model_int;
    }
    g_console.active_scene_id = (int8_t)scene_id;
    console_model_save_scenes_nvs();
}

void console_model_sync_amaran_cfg(void) {
    const amaran_mesh_cfg_t *cfg = amaran_mesh_get_cfg();
    if (!cfg) return;
    int first_paired = -1;
    for (int i = 0; i < AMARAN_SLOT_COUNT && i < FIXTURE_COUNT; i++) {
        fixture_t *f = &g_console.fixtures[i];
        nanlite_transport_t nl_tr = amaran_mesh_nanlite_transport((uint8_t)i);
        uint8_t nl_model = amaran_mesh_nanlite_model((uint8_t)i);
        bool is_nl_uart = cfg->slot_paired[i] && nl_tr == NANLITE_TRANSPORT_UART;
        bool is_nl_mesh = cfg->slot_paired[i] && nl_tr == NANLITE_TRANSPORT_MESH && (cfg->slot_addr[i] >= 0x0002);
        bool is_nl = is_nl_uart || is_nl_mesh;
        bool is_paired = is_nl_uart || (cfg->slot_paired[i] && (cfg->slot_addr[i] >= 0x0002));
        bool gd = is_paired && !is_nl && godox_saved(cfg->slot_kind[i]);
        uint8_t kind = gd ? cfg->slot_kind[i] : 0;
        fixture_proto_t next_proto = is_nl_uart ? PROTO_NANLITE_UART :
                                     is_nl_mesh ? PROTO_NANLITE_MESH :
                                     gd ? PROTO_GODOX_MESH : PROTO_AMARAN_MESH;
        bool mac_changed = is_nl && memcmp(f->nanlite_mac, cfg->slot_mac[i], 6);
        bool changed = is_paired != f->paired || mac_changed || f->mesh_addr != cfg->slot_addr[i] ||
                       kind != f->godox_kind || f->proto != next_proto || f->nanlite_model != nl_model;
        if (changed && (is_paired || f->paired)) {
            scene_fade_cancel();
            fixture_state_invalidate(i);
            if (f->mode == LIGHT_MODE_FX) f->mode = LIGHT_MODE_CCT;
        }
        if (!is_paired || changed) {
            f->godox_kind = kind;
            f->nanlite_model = is_nl ? nl_model : 0;
            f->power_source = GD_POWER_UNKNOWN;
            if (gd) {
                f->on = false;
                if (mesh_last_godox_power(i, &f->on)) f->power_source = GD_POWER_LAST;
                f->intensity = 1;
                f->cct = 5600;
            }
            if (is_nl) memcpy(f->nanlite_mac, cfg->slot_mac[i], 6);
            if (mac_changed || !is_nl_uart || !f->paired || f->proto != PROTO_NANLITE_UART) {
                f->connected = false;
                f->last_seen_ms = 0;
                f->rssi = 0;
            }
            f->live_min_k = 0;
            f->live_max_k = 0;
        }
        f->paired = is_paired;
        f->model = is_nl ? AMARAN_UNKNOWN : amaran_mesh_model(i);
        if (is_paired) {
            if (first_paired < 0) first_paired = i;
            f->proto = next_proto;
            if (is_nl) {
                strcpy(f->brand, "南光");
                strcpy(f->proto_label, is_nl_uart ? "BLE" : "Mesh");
            } else {
                strcpy(f->brand, gd ? "Godox" : "艾蒙拉");
                strcpy(f->proto_label, "Mesh");
            }
            amaran_version_t ver = {0};
            if (!gd && !is_nl && amaran_mesh_get_slot_version(i, &ver)) {
                f->live_min_k = ver.min_k;
                f->live_max_k = ver.max_k;
            }
            const amaran_profile_t *profile = fixture_profile(f);
            amaran_light_kind_t eff_kind = (gd || is_nl || f->model) ? profile->kind :
                                           ver.valid ? ver.kind : cfg->slot_kind[i];
            switch (eff_kind) {
            case AMARAN_KIND_RGB_CCT:  f->type = FIXTURE_TYPE_RGB_CCT; break;
            case AMARAN_KIND_BI_COLOR: f->type = FIXTURE_TYPE_BI_COLOR; break;
            default:                   f->type = FIXTURE_TYPE_UNKNOWN; break;
            }
            fixture_limit_color(f);
            f->mesh_addr = is_nl_uart ? 0 : cfg->slot_addr[i];
            if (is_nl_uart) {
                snprintf(f->addr, sizeof(f->addr), "%02X:%02X:%02X",
                         cfg->slot_mac[i][3], cfg->slot_mac[i][4], cfg->slot_mac[i][5]);
            } else {
                snprintf(f->addr, sizeof(f->addr), "0x%04X", f->mesh_addr);
            }
            if (is_nl && profile->name[0]) {
                snprintf(f->name, sizeof(f->name), "%s", profile->name);
            } else if (cfg->slot_name[i][0] != '\0') {
                snprintf(f->name, sizeof(f->name), "%s", cfg->slot_name[i]);
            } else if (is_nl) {
                snprintf(f->name, sizeof(f->name), "南光蓝牙灯");
            } else if (f->model) {
                snprintf(f->name, sizeof(f->name), "amaran %s", profile->name);
            } else if (ver.valid) {
                snprintf(f->name, sizeof(f->name), "%s",
                         ver.kind == AMARAN_KIND_RGB_CCT ? "艾蒙拉 全彩灯" : "艾蒙拉 双色灯");
            } else {
                snprintf(f->name, sizeof(f->name), "蓝牙灯具");
            }
        } else {
            f->mesh_addr = 0;
            f->nanlite_model = 0;
            strcpy(f->addr, "--");
        }
    }
    if (first_paired >= 0 && !g_console.fixtures[g_console.selected_fixture_id].paired) {
        g_console.selected_fixture_id = (uint8_t)first_paired;
    }
}

int console_model_find_by_mesh_addr(uint16_t mesh_addr) {
    if (mesh_addr < 0x0002) return -1;
    for (int i = 0; i < FIXTURE_COUNT; i++) {
        if (fixture_uses_mesh(&g_console.fixtures[i]) &&
            g_console.fixtures[i].paired &&
            g_console.fixtures[i].mesh_addr == mesh_addr) {
            return i;
        }
    }
    return -1;
}

uint8_t console_model_get_paired_count(void) {
    uint8_t cnt = 0;
    for (int i = 0; i < FIXTURE_COUNT; i++) {
        if (g_console.fixtures[i].paired) cnt++;
    }
    return cnt;
}

fixture_list_t console_model_fixture_list(void) {
    return fixture_list_at(g_console.fixtures, esp_timer_get_time() / 1000);
}
