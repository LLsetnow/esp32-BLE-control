#include "ui_internal.h"

// ============================================================================
// BLE Mesh Standalone Provisioner — On-Screen Scan & One-Tap Auto-Pair Modal
// ============================================================================
static lv_obj_t *s_scan_modal = NULL;
static lv_obj_t *s_scan_list_box = NULL;
static lv_obj_t *s_scan_status_lbl = NULL;
static lv_timer_t *s_scan_ui_timer = NULL;
static amaran_pair_state_t s_last_pair_state = AMARAN_PAIR_IDLE;
static uint32_t s_last_scan_sig = 0;
// Bind actions to the displayed device even if radio reports change order.
static struct scan_action {
    uint8_t uuid[AMARAN_SCAN_UUID_LEN];
    uint8_t addr[6];
    uint16_t proxy_addr;
    uint8_t bearer;
    fixture_brand_t brand;
    lv_obj_t *picker;
    lv_obj_t *meta;
} s_scan_actions[AMARAN_SCAN_MAX_DEVS];

static void close_scan_modal(void);
static void refresh_scan_modal_ui(bool force_list);

static void async_close_scan_modal(void *arg) {
    (void)arg;
    close_scan_modal();
}

static void async_refresh_scan_modal(void *arg) {
    (void)arg;
    refresh_scan_modal_ui(true);
}

static void on_scan_close_click(lv_event_t *e) {
    (void)e;
    lv_async_call(async_close_scan_modal, NULL);
}

static void on_scan_rescan_click(lv_event_t *e) {
    (void)e;
    amaran_mesh_pair_cancel();
    amaran_mesh_scan_start();
    s_last_scan_sig = 0;
    s_last_pair_state = AMARAN_PAIR_IDLE;
    lv_async_call(async_refresh_scan_modal, NULL);
}

static void on_scan_model_click(lv_event_t *e) {
    const struct scan_action *action = lv_event_get_user_data(e);
    uint32_t selected = lv_dropdown_get_selected(lv_event_get_target(e));
    if (!selected) return;
    if (action->brand == BRAND_NANLITE) {
        if (selected >= nanlite_model_count) return;
        if (mesh_choose_nanlite(action->addr, (uint8_t)selected) != ESP_OK)
            ui_console_show_toast(UI_MODEL_ERROR);
    } else {
        if (selected > godox_count) return;
        if (mesh_choose_godox(action->addr, godox_models[selected - 1].radio) != ESP_OK)
            ui_console_show_toast(UI_MODEL_ERROR);
    }
    lv_async_call(async_refresh_scan_modal, NULL);
}

static void on_scan_restore_click(lv_event_t *e) {
    const struct scan_action *action = lv_event_get_user_data(e);
    if (mesh_restore_fixture(action->addr, action->proxy_addr) != ESP_OK)
        ui_console_show_toast(UI_SCAN_CHANGED);
    lv_async_call(async_refresh_scan_modal, NULL);
}

static void on_scan_pair_btn_click(lv_event_t *e) {
    const struct scan_action *action = lv_event_get_user_data(e);
    esp_err_t err = (action->bearer == FIXTURE_BEARER_BLE_UART)
                        ? amaran_mesh_pair_nanlite_uart(action->addr)
                        : amaran_mesh_pair_auto_by_uuid(action->uuid);
    if (err != ESP_OK) {
        ui_console_show_toast(UI_SCAN_PAIR_ERROR);
    }
    lv_async_call(async_refresh_scan_modal, NULL);
}

static void update_scan_meta(lv_obj_t *label, const amaran_scan_dev_t *d) {
    char meta[88];
    const char *bname = d->bearer == FIXTURE_BEARER_PB_ADV ? "PB-ADV" :
                        d->bearer == FIXTURE_BEARER_PB_GATT ? "PB-GATT" :
                        d->bearer == FIXTURE_BEARER_BLE_UART ? "BLE UART" : "BLE";
    snprintf(meta, sizeof(meta), UI_SCAN_META,
             d->addr[0], d->addr[1], d->addr[2], d->addr[3], d->addr[4], d->addr[5],
             bname, d->rssi);
    if (strcmp(lv_label_get_text(label), meta)) lv_label_set_text(label, meta);
}

static void refresh_scan_modal_ui(bool force_list) {
    if (!s_scan_modal || !s_scan_list_box || !s_scan_status_lbl) return;

    amaran_pair_status_t ps;
    amaran_mesh_get_pair_status(&ps);

    // Handle pairing completion -> sync fixture model & refresh underlying page cleanly
    if (ps.state == AMARAN_PAIR_DONE && s_last_pair_state != AMARAN_PAIR_DONE) {
        console_model_sync_amaran_cfg();
        ui_render_screen();
        if (s_scan_modal) lv_obj_move_foreground(s_scan_modal);
        ui_raise_toast();
        ui_console_show_toast(ps.status_msg);
        force_list = true;
    } else if (ps.state != s_last_pair_state) {
        force_list = true;
    }
    s_last_pair_state = ps.state;

    bool pairing_busy = amaran_pair_is_active(ps.state);

    amaran_scan_dev_t list[AMARAN_SCAN_MAX_DEVS];
    int count = amaran_mesh_get_scan_list(list, AMARAN_SCAN_MAX_DEVS);

    uint32_t sig = ((uint32_t)ps.state << 24) ^ ((uint32_t)count << 16);
    for (int i = 0; i < count; i++) {
        for (size_t j = 0; j < sizeof(list[i].uuid); j++) {
            sig = (sig ^ list[i].uuid[j]) * 16777619u;
        }
        for (size_t j = 0; j < sizeof(list[i].addr); j++)
            sig = (sig ^ list[i].addr[j]) * 16777619u;
        for (const char *p = list[i].name; *p; ++p)
            sig = (sig ^ (uint8_t)*p) * 16777619u;
        sig = (sig ^ list[i].radio) * 16777619u;
        sig = (sig ^ list[i].proxy_addr ^ (list[i].can_restore << 16) ^
               (list[i].same_network << 17) ^ (list[i].other_network << 18) ^
               ((uint32_t)list[i].uuid_model << 19)) * 16777619u;
        sig = (sig ^ list[i].live_ver.valid ^ ((uint32_t)list[i].live_ver.kind << 2) ^
               ((uint32_t)list[i].live_ver.min_k << 4) ^ ((uint32_t)list[i].live_ver.max_k << 18)) * 16777619u;
        sig ^= (list[i].identity.brand << 8) | (list[i].identity.manual << 5) |
               (list[i].paired << 4) | list[i].bearer;
        if (list[i].identity.profile)
            for (const char *p = list[i].identity.profile->name; *p; ++p)
                sig = (sig ^ (uint8_t)*p) * 16777619u;
    }

    if (pairing_busy) {
        lv_label_set_text(s_scan_status_lbl, ps.status_msg);
        lv_obj_set_style_text_color(s_scan_status_lbl, COL_AMBER, 0);
    } else if (ps.state == AMARAN_PAIR_DONE) {
        lv_label_set_text(s_scan_status_lbl, ps.status_msg);
        lv_obj_set_style_text_color(s_scan_status_lbl, COL_GREEN, 0);
    } else if (ps.state == AMARAN_PAIR_FAILED) {
        lv_label_set_text(s_scan_status_lbl, ps.status_msg);
        lv_obj_set_style_text_color(s_scan_status_lbl, COL_RED_TEXT, 0);
    } else {
        char sbuf[64];
        snprintf(sbuf, sizeof(sbuf), UI_SCAN_COUNT, count);
        lv_label_set_text(s_scan_status_lbl, sbuf);
        lv_obj_set_style_text_color(s_scan_status_lbl, count > 0 ? COL_GREEN : COL_TEXT_MUTED, 0);
    }

    lv_indev_t *touch = lv_indev_get_next(NULL);
    if (!force_list && touch && lv_indev_get_state(touch) == LV_INDEV_STATE_PRESSED) return;
    if (!force_list && sig == s_last_scan_sig) {
        // Update RSSI without deleting the rows or resetting their scroll position.
        if (!pairing_busy) {
            for (int i = 0; i < count; ++i)
                update_scan_meta(s_scan_actions[i].meta, &list[i]);
        }
        return;
    }
    s_last_scan_sig = sig;

    for (int i = 0; i < AMARAN_SCAN_MAX_DEVS; ++i) {
        if (!force_list && s_scan_actions[i].picker && lv_dropdown_is_open(s_scan_actions[i].picker)) {
            s_last_scan_sig = 0;
            return;
        }
    }
    memset(s_scan_actions, 0, sizeof(s_scan_actions));
    lv_obj_clean(s_scan_list_box);

    if (pairing_busy) {
        lv_obj_t *box = lv_obj_create(s_scan_list_box);
        ui_style_clean_box(box);
        lv_obj_set_size(box, 620, 224);
        lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(box, 10, 0);

        lv_obj_t *t1 = lv_label_create(box);
        lv_label_set_text(t1, ps.status_msg[0] ? ps.status_msg : "正在蓝牙配网，请稍候...");
        lv_obj_set_style_text_font(t1, &ui_font_16, 0);
        lv_obj_set_style_text_color(t1, COL_AMBER, 0);

        lv_obj_t *t2 = lv_label_create(box);
        lv_label_set_text(t2, ps.state == AMARAN_PAIR_RESTORING ? UI_SCAN_VERIFY : UI_SCAN_BIND);
        lv_obj_set_style_text_font(t2, &ui_font_12, 0);
        lv_obj_set_style_text_color(t2, COL_TEXT_MUTED, 0);
        return;
    }

    if (count == 0) {
        lv_obj_t *box = lv_obj_create(s_scan_list_box);
        ui_style_clean_box(box);
        lv_obj_set_size(box, 620, 224);
        lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(box, 8, 0);

        lv_obj_t *t1 = lv_label_create(box);
        lv_label_set_text(t1, UI_SCAN_EMPTY);
        lv_obj_set_style_text_font(t1, &ui_font_14, 0);
        lv_obj_set_style_text_color(t1, COL_TEXT_SUB, 0);

        lv_obj_t *t2 = lv_label_create(box);
        lv_label_set_text(t2, UI_SCAN_READY);
        lv_obj_set_style_text_font(t2, &ui_font_12, 0);
        lv_obj_set_style_text_color(t2, COL_TEXT_DIM, 0);
        return;
    }

    for (int i = 0; i < count; i++) {
        const amaran_scan_dev_t *d = &list[i];
        lv_obj_t *row = lv_obj_create(s_scan_list_box);
        ui_style_clean_box(row);
        lv_obj_set_size(row, 620, 54);
        lv_obj_set_style_bg_color(row, COL_BG_CARD, 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(row, 8, 0);
        lv_obj_set_style_border_width(row, 1, 0);
        lv_obj_set_style_border_color(row, COL_BORDER, 0);
        lv_obj_set_style_pad_hor(row, 12, 0);
        lv_obj_set_style_pad_ver(row, 6, 0);

        const fixture_identity_t *id = &d->identity;
        const char *brand = UI_SCAN_BRAND_WAIT;
        if (id->brand == BRAND_GODOX) brand = UI_SCAN_GODOX;
        if (id->brand == BRAND_AMARAN) brand = UI_SCAN_AMARAN;
        if (id->brand == BRAND_NANLITE) brand = UI_SCAN_NANLITE;
        if (id->brand == BRAND_SIDUS) brand = UI_SCAN_SIDUS;
        const char *model = id->profile && id->profile->name[0] ? id->profile->name : d->name;
        char title[104];
        if (id->profile && id->profile->name[0]) {
            if (id->profile->min_k == id->profile->max_k) {
                snprintf(title, sizeof(title), UI_SCAN_DAYLIGHT, brand, model, id->profile->min_k);
            } else {
                const char *format = id->profile->kind == AMARAN_KIND_RGB_CCT ? UI_SCAN_RGB : UI_SCAN_BICOLOR;
                snprintf(title, sizeof(title), format, brand, model,
                         id->profile->min_k, id->profile->max_k);
            }
        } else if (d->live_ver.valid) {
            if (d->live_ver.min_k == d->live_ver.max_k) {
                snprintf(title, sizeof(title), UI_SCAN_DAYLIGHT_LIVE, brand, d->live_ver.min_k);
            } else {
                const char *format = d->live_ver.kind == AMARAN_KIND_RGB_CCT
                                         ? UI_SCAN_RGB_LIVE
                                         : UI_SCAN_BICOLOR_LIVE;
                snprintf(title, sizeof(title), format, brand, d->live_ver.min_k, d->live_ver.max_k);
            }
        } else if (model[0] && !(id->brand == BRAND_SIDUS && !strcmp(model, "Sidus"))) {
            snprintf(title, sizeof(title), UI_SCAN_MODEL, brand, model);
        } else {
            snprintf(title, sizeof(title), "%s", brand);
        }
        lv_obj_t *ln = lv_label_create(row);
        lv_label_set_text(ln, title);
        lv_label_set_long_mode(ln, LV_LABEL_LONG_DOT);
        lv_obj_set_pos(ln, 0, 0);
        lv_obj_set_width(ln, 480);
        lv_obj_set_style_text_font(ln, &ui_font_14, 0);
        lv_obj_set_style_text_color(ln, COL_TEXT_MAIN, 0);

        lv_obj_t *lm = lv_label_create(row);
        s_scan_actions[i].meta = lm;
        update_scan_meta(lm, d);
        lv_obj_set_pos(lm, 0, 22);
        lv_obj_set_style_text_font(lm, &ui_font_12, 0);
        lv_obj_set_style_text_color(lm, COL_TEXT_MUTED, 0);

        lv_obj_t *pb = lv_obj_create(row);
        ui_style_clean_box(pb);
        bool can_pair = !d->paired && fixture_can_pair(*id, d->bearer, d->uuid);
        bool can_set = d->bearer && !d->paired && id->can_confirm;
        if (can_set) {
            struct scan_action *data = &s_scan_actions[i];
            memcpy(data->addr, d->addr, sizeof(d->addr));
            data->brand = id->brand;
            lv_obj_t *picker = data->picker = lv_dropdown_create(row);
            lv_dropdown_set_options(picker, UI_MODEL_CHOOSE);
            if (id->brand == BRAND_NANLITE) {
                for (size_t j = 1; j < nanlite_model_count; ++j) {
                    lv_dropdown_add_option(picker, nanlite_models[j].profile.name, LV_DROPDOWN_POS_LAST);
                }
                if (id->nanlite) lv_dropdown_set_selected(picker, id->nanlite->id);
            } else {
                for (size_t j = 0; j < godox_count; ++j) {
                    char option[42];
                    snprintf(option, sizeof(option), "%s (%04X)", godox_models[j].profile.name, godox_models[j].radio);
                    lv_dropdown_add_option(picker, option, LV_DROPDOWN_POS_LAST);
                }
            }
            lv_obj_set_size(picker, 150, 34);
            lv_obj_align(picker, LV_ALIGN_RIGHT_MID, can_pair ? -117 : 0, 0);
            lv_obj_set_style_text_font(picker, &ui_font_14, 0);
            lv_obj_set_style_text_font(picker, &lv_font_montserrat_14, LV_PART_INDICATOR);
            lv_obj_set_style_bg_color(picker, COL_BG_ELEVATED, 0);
            lv_obj_set_style_text_color(picker, COL_AMBER, 0);
            lv_obj_t *options = lv_dropdown_get_list(picker);
            lv_obj_set_style_max_height(options, 280, 0);
            lv_obj_set_style_text_font(options, &ui_font_14, 0);
            lv_obj_set_style_text_line_space(options, 20, 0);
            lv_obj_set_style_bg_color(options, COL_BG_CARD, 0);
            lv_obj_set_style_text_color(options, COL_TEXT_MAIN, 0);
            lv_obj_add_event_cb(picker, on_scan_model_click, LV_EVENT_VALUE_CHANGED, data);
            lv_obj_set_width(ln, can_pair ? 320 : 430);
            if (!can_pair) { lv_obj_delete(pb); continue; }
        }
        bool enabled = can_pair || d->can_restore;
        const char *action = d->paired ? UI_SCAN_PAIRED :
                             (d->proxy_addr && (id->godox || d->sidus_report)) || d->other_network ? UI_SCAN_RESET :
                             (id->brand == BRAND_GODOX || id->brand == BRAND_NANLITE) ? UI_SCAN_KNOWN : UI_SCAN_WAIT;
        lv_obj_set_size(pb, 112, 34);
        lv_obj_align(pb, LV_ALIGN_RIGHT_MID, 0, 0);
        lv_obj_set_style_radius(pb, 8, 0);
        lv_obj_set_style_bg_color(pb, enabled ? COL_AMBER : COL_BG_ELEVATED, 0);
        lv_obj_set_style_bg_opa(pb, LV_OPA_COVER, 0);
        lv_obj_set_clickable(pb, enabled);
        struct scan_action *data = &s_scan_actions[i];
        data->bearer = d->bearer;
        data->brand = id->brand;
        memcpy(data->addr, d->addr, sizeof(d->addr));
        if (can_pair) {
            action = UI_SCAN_PAIR;
            memcpy(data->uuid, d->uuid, sizeof(d->uuid));
            lv_obj_add_event_cb(pb, on_scan_pair_btn_click, LV_EVENT_CLICKED, data);
        } else if (d->can_restore) {
            action = UI_SCAN_RESTORE;
            data->proxy_addr = d->proxy_addr;
            lv_obj_add_event_cb(pb, on_scan_restore_click, LV_EVENT_CLICKED, data);
        }

        lv_obj_t *pbl = lv_label_create(pb);
        lv_label_set_text(pbl, action);
        lv_obj_set_style_text_font(pbl, &ui_font_14, 0);
        lv_obj_set_style_text_color(pbl, enabled ? COL_BG_SCREEN : COL_TEXT_MUTED, 0);
        lv_obj_center(pbl);
    }
}

static void scan_modal_timer_cb(lv_timer_t *t) {
    (void)t;
    refresh_scan_modal_ui(false);
}

static void close_scan_modal(void) {
    if (s_scan_ui_timer) {
        lv_timer_delete(s_scan_ui_timer);
        s_scan_ui_timer = NULL;
    }
    amaran_mesh_scan_stop();
    if (s_scan_modal) {
        lv_obj_delete(s_scan_modal);
        s_scan_modal = NULL;
    }
    memset(s_scan_actions, 0, sizeof(s_scan_actions));
    s_scan_list_box = NULL;
    s_scan_status_lbl = NULL;
    console_model_sync_amaran_cfg();
    ui_render_screen();
}

void ui_open_scan_modal(void) {
    if (s_scan_modal) close_scan_modal();
    s_last_scan_sig = 0;
    s_last_pair_state = AMARAN_PAIR_IDLE;

    amaran_mesh_scan_start();

    // Full-screen dim backdrop
    s_scan_modal = lv_obj_create(ui_root());
    ui_style_clean_box(s_scan_modal);
    lv_obj_set_pos(s_scan_modal, 0, 0);
    lv_obj_set_size(s_scan_modal, LCD_H_RES, LCD_V_RES);
    lv_obj_set_style_bg_color(s_scan_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_scan_modal, 190, 0);
    lv_obj_set_clickable(s_scan_modal, true);

    // Centered modal card (680 x 404)
    lv_obj_t *card = lv_obj_create(s_scan_modal);
    ui_style_clean_box(card);
    lv_obj_set_size(card, 680, 404);
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, COL_BG_CARD, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x333C4D), 0);
    lv_obj_set_style_pad_all(card, 16, 0);

    // Header title + Close button
    lv_obj_t *title = lv_label_create(card);
    lv_label_set_text(title, UI_SCAN_TITLE);
    lv_obj_set_pos(title, 0, 4);
    lv_obj_set_style_text_font(title, &ui_font_16, 0);
    lv_obj_set_style_text_color(title, COL_TEXT_MAIN, 0);

    lv_obj_t *bclose = lv_obj_create(card);
    ui_style_clean_box(bclose);
    lv_obj_set_size(bclose, 72, 32);
    lv_obj_align(bclose, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_set_style_radius(bclose, 8, 0);
    lv_obj_set_style_bg_color(bclose, COL_BG_ELEVATED, 0);
    lv_obj_set_style_bg_opa(bclose, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(bclose, 1, 0);
    lv_obj_set_style_border_color(bclose, COL_BORDER, 0);
    lv_obj_set_clickable(bclose, true);
    lv_obj_add_event_cb(bclose, on_scan_close_click, LV_EVENT_CLICKED, NULL);

    lv_obj_t *bcl = lv_label_create(bclose);
    lv_label_set_text(bcl, "关闭");
    lv_obj_set_style_text_font(bcl, &ui_font_14, 0);
    lv_obj_set_style_text_color(bcl, COL_TEXT_SUB, 0);
    lv_obj_center(bcl);

    // Hint text (no manual slot selector needed!)
    lv_obj_t *hint = lv_label_create(card);
    lv_label_set_text(hint, UI_SCAN_HINT);
    lv_obj_set_pos(hint, 0, 44);
    lv_obj_set_style_text_font(hint, &ui_font_12, 0);
    lv_obj_set_style_text_color(hint, COL_TEXT_MUTED, 0);

    // Roomier scrollable device list box (646 x 256)
    s_scan_list_box = lv_obj_create(card);
    ui_style_clean_box(s_scan_list_box);
    lv_obj_set_pos(s_scan_list_box, 0, 68);
    lv_obj_set_size(s_scan_list_box, 646, 256);
    lv_obj_set_style_bg_color(s_scan_list_box, COL_BG_SCREEN, 0);
    lv_obj_set_style_bg_opa(s_scan_list_box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_scan_list_box, 10, 0);
    lv_obj_set_style_border_width(s_scan_list_box, 1, 0);
    lv_obj_set_style_border_color(s_scan_list_box, COL_BORDER, 0);
    lv_obj_set_style_pad_all(s_scan_list_box, 10, 0);
    lv_obj_set_flex_flow(s_scan_list_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_scan_list_box, 5, 0);
    lv_obj_set_scrollable(s_scan_list_box, true);
    lv_obj_set_scroll_dir(s_scan_list_box, LV_DIR_VER);

    // Footer status + Rescan button
    s_scan_status_lbl = lv_label_create(card);
    lv_label_set_text_fmt(s_scan_status_lbl, UI_SCAN_COUNT, 0);
    lv_obj_align(s_scan_status_lbl, LV_ALIGN_BOTTOM_LEFT, 2, -8);
    lv_obj_set_style_text_font(s_scan_status_lbl, &ui_font_14, 0);
    lv_obj_set_style_text_color(s_scan_status_lbl, COL_TEXT_MUTED, 0);

    lv_obj_t *brescan = lv_obj_create(card);
    ui_style_clean_box(brescan);
    lv_obj_set_size(brescan, 102, 36);
    lv_obj_align(brescan, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_radius(brescan, 8, 0);
    lv_obj_set_style_bg_color(brescan, COL_BG_ELEVATED, 0);
    lv_obj_set_style_bg_opa(brescan, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(brescan, 1, 0);
    lv_obj_set_style_border_color(brescan, lv_color_hex(0x374151), 0);
    lv_obj_set_clickable(brescan, true);
    lv_obj_add_event_cb(brescan, on_scan_rescan_click, LV_EVENT_CLICKED, NULL);

    lv_obj_t *brsl = lv_label_create(brescan);
    lv_label_set_text(brsl, "重新扫描");
    lv_obj_set_style_text_font(brsl, &ui_font_14, 0);
    lv_obj_set_style_text_color(brsl, COL_TEXT_MAIN, 0);
    lv_obj_center(brsl);

    ui_raise_toast();

    refresh_scan_modal_ui(true);
    s_scan_ui_timer = lv_timer_create(scan_modal_timer_cb, 450, NULL);
}

void ui_scan_close_if_open(void) {
    if (s_scan_modal) close_scan_modal();
}
