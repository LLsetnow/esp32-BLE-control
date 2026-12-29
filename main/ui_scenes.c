#include "ui_internal.h"

// Scene long-press tracking
typedef struct {
    uint8_t scene_id;
    lv_obj_t *progress_bar;
    lv_timer_t *timer;
    uint32_t elapsed_ms;
    bool saved;
} scene_press_ctx_t;

static scene_press_ctx_t s_scene_press[SCENE_COUNT];

void ui_scenes_reset(void) {
    for (int i = 0; i < SCENE_COUNT; i++) {
        if (s_scene_press[i].timer) {
            lv_timer_delete(s_scene_press[i].timer);
            s_scene_press[i].timer = NULL;
        }
        s_scene_press[i].progress_bar = NULL;
    }
}

// ============================================================================
// Page 3: Scenes Page (3x2 grid, tap to apply, hold 1.2s to overwrite + NVS)
// ============================================================================
static void scene_hold_timer_cb(lv_timer_t *t) {
    scene_press_ctx_t *ctx = (scene_press_ctx_t *)lv_timer_get_user_data(t);
    if (!ctx) return;
    ctx->elapsed_ms += 40;
    int32_t w = (int32_t)((ctx->elapsed_ms * 227) / 1200);
    if (w > 227) w = 227;
    if (ctx->progress_bar) lv_obj_set_width(ctx->progress_bar, w);

    if (ctx->elapsed_ms >= 1200) {
        ctx->saved = true;
        uint8_t sid = ctx->scene_id;
        lv_timer_delete(ctx->timer);
        ctx->timer = NULL;

        scene_save_current(sid);
        ble_mock_emit_scene_save(&g_console.scenes[sid]);
        char msg[64];
        snprintf(msg, sizeof(msg), "已保存当前灯光至：%s", g_console.scenes[sid].name);
        ui_console_show_toast(msg);
        ui_render_scenes_page();
    }
}

static void on_scene_card_event(lv_event_t *e) {
    lv_event_code_t code = lv_event_get_code(e);
    uint8_t sid = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    if (sid >= SCENE_COUNT) return;
    scene_press_ctx_t *ctx = &s_scene_press[sid];

    if (code == LV_EVENT_PRESSED) {
        ctx->scene_id = sid;
        ctx->elapsed_ms = 0;
        ctx->saved = false;
        if (ctx->progress_bar) lv_obj_set_width(ctx->progress_bar, 0);
        if (ctx->timer) lv_timer_delete(ctx->timer);
        ctx->timer = lv_timer_create(scene_hold_timer_cb, 40, ctx);
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        bool was_holding = (ctx->timer != NULL);
        if (ctx->timer) {
            lv_timer_delete(ctx->timer);
            ctx->timer = NULL;
        }
        if (ctx->progress_bar) lv_obj_set_width(ctx->progress_bar, 0);

        if (code == LV_EVENT_RELEASED && !ctx->saved && was_holding) {
            scene_apply(sid);
            ble_mock_emit_scene_apply(&g_console.scenes[sid]);
            char msg[64];
            snprintf(msg, sizeof(msg), "已应用场景：%s", g_console.scenes[sid].name);
            ui_console_show_toast(msg);
            ui_render_screen();
        }
    }
}

void ui_render_scenes_page(void) {
    ui_clear_page_refs();
    lv_obj_clean(ui_content());

    for (int i = 0; i < SCENE_COUNT; i++) {
        scene_t *sc = &g_console.scenes[i];
        bool is_act = (g_console.active_scene_id == i);
        int col = i % 3;
        int row = i / 3;

        lv_obj_t *card = lv_obj_create(ui_content());
        ui_style_clean_box(card);
        lv_obj_set_pos(card, 14 + col * 261, 14 + row * 192);
        lv_obj_set_size(card, 249, 180);
        lv_obj_set_style_bg_color(card, is_act ? COL_BG_ELEVATED : COL_BG_CARD, 0);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(card, 14, 0);
        lv_obj_set_style_border_width(card, 1, 0);
        lv_obj_set_style_border_color(card, is_act ? COL_AMBER : COL_BORDER, 0);
        lv_obj_set_clickable(card, true);
        lv_obj_add_event_cb(card, on_scene_card_event, LV_EVENT_PRESSED, (void *)(uintptr_t)i);
        lv_obj_add_event_cb(card, on_scene_card_event, LV_EVENT_RELEASED, (void *)(uintptr_t)i);
        lv_obj_add_event_cb(card, on_scene_card_event, LV_EVENT_PRESS_LOST, (void *)(uintptr_t)i);

        // Title + active badge
        lv_obj_t *title = lv_label_create(card);
        lv_label_set_text(title, sc->name);
        lv_obj_set_pos(title, 14, 14);
        lv_obj_set_style_text_font(title, &ui_font_16, 0);
        lv_obj_set_style_text_color(title, COL_TEXT_MAIN, 0);

        if (is_act) {
            lv_obj_t *bdg = lv_obj_create(card);
            ui_style_clean_box(bdg);
            lv_obj_set_size(bdg, 42, 22);
            lv_obj_align(bdg, LV_ALIGN_TOP_RIGHT, -14, 13);
            lv_obj_set_style_bg_color(bdg, COL_AMBER, 0);
            lv_obj_set_style_bg_opa(bdg, LV_OPA_COVER, 0);
            lv_obj_set_style_radius(bdg, 5, 0);
            lv_obj_set_clickable(bdg, false);

            lv_obj_t *bl = lv_label_create(bdg);
            lv_label_set_text(bl, "当前");
            lv_obj_set_style_text_font(bl, &ui_font_12, 0);
            lv_obj_set_style_text_color(bl, COL_BG_SCREEN, 0);
            lv_obj_center(bl);
        }

        // Description
        lv_obj_t *desc = lv_label_create(card);
        lv_label_set_text(desc, sc->desc);
        lv_obj_set_pos(desc, 14, 42);
        lv_obj_set_width(desc, 220);
        lv_obj_set_style_text_font(desc, &ui_font_12, 0);
        lv_obj_set_style_text_color(desc, COL_TEXT_MUTED, 0);

        // Footer divider
        lv_obj_t *fdiv = lv_obj_create(card);
        ui_style_clean_box(fdiv);
        lv_obj_set_pos(fdiv, 14, 132);
        lv_obj_set_size(fdiv, 221, 1);
        lv_obj_set_style_bg_color(fdiv, COL_BORDER, 0);
        lv_obj_set_style_bg_opa(fdiv, LV_OPA_COVER, 0);
        lv_obj_set_clickable(fdiv, false);

        // Fixture Color Dots (2x5 grid for up to 10 fixtures)
        for (int k = 0; k < FIXTURE_COUNT; k++) {
            uint32_t c24 = snapshot_get_color24(&g_console.fixtures[k], &sc->snaps[k]);
            lv_obj_t *dot = lv_obj_create(card);
            ui_style_clean_box(dot);
            lv_obj_set_pos(dot, 14 + (k % 5) * 17, 139 + (k / 5) * 15);
            lv_obj_set_size(dot, 11, 11);
            lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(dot, lv_color_hex(c24), 0);
            lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(dot, 1, 0);
            lv_obj_set_style_border_color(dot, COL_BG_SCREEN, 0);
            lv_obj_set_clickable(dot, false);
        }

        lv_obj_t *hint = lv_label_create(card);
        lv_label_set_text(hint, "长按 1.2s 保存");
        lv_obj_align(hint, LV_ALIGN_BOTTOM_RIGHT, -14, -18);
        lv_obj_set_style_text_font(hint, &ui_font_12, 0);
        lv_obj_set_style_text_color(hint, COL_TEXT_DIM, 0);

        // Bottom long-press progress bar
        lv_obj_t *pbar = lv_obj_create(card);
        ui_style_clean_box(pbar);
        lv_obj_set_size(pbar, 0, 4);
        lv_obj_align(pbar, LV_ALIGN_BOTTOM_LEFT, 10, -1);
        lv_obj_set_style_radius(pbar, 2, 0);
        lv_obj_set_style_bg_color(pbar, COL_AMBER, 0);
        lv_obj_set_style_bg_opa(pbar, LV_OPA_COVER, 0);
        lv_obj_set_clickable(pbar, false);
        s_scene_press[i].progress_bar = pbar;
    }

    lv_obj_t *foot = lv_label_create(ui_content());
    lv_label_set_text(foot, "单击卡片一键应用全部灯具参数与总推子比例 · 长按 1.2 秒覆盖保存当前布光");
    lv_obj_set_style_text_font(foot, &ui_font_12, 0);
    lv_obj_set_style_text_color(foot, COL_TEXT_DIM, 0);
    lv_obj_align(foot, LV_ALIGN_BOTTOM_MID, 0, -10);
}
