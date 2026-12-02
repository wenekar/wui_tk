/* Comprehensive unit tests for wui_tk widgets, imm, CSS/look/view, audits, scripts, and hosts. */

#include "wui_tk/wui_tk.h"
#include "wui_tk/dialog.h"
#include "wui_tk/host_sdl3.h"
#include "wui_tk/icons.h"

#include "font/internal/shared.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>

static const char *resolve_system_ttf(bool bold) {
    static const char *const k_reg[] = {
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "C:/Windows/Fonts/segoeui.ttf",
        "C:/Windows/Fonts/arial.ttf"
    };
    static const char *const k_bold[] = {
        "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Bold.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
        "/usr/share/fonts/noto/NotoSans-Bold.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf",
        "/System/Library/Fonts/Supplemental/Arial Bold.ttf",
        "C:/Windows/Fonts/segoeuib.ttf",
        "C:/Windows/Fonts/arialbd.ttf"
    };
    const char *const *list = bold ? k_bold : k_reg;
    size_t count = bold ? (sizeof(k_bold) / sizeof(k_bold[0])) : (sizeof(k_reg) / sizeof(k_reg[0]));
    for (size_t i = 0u; i < count; i++) {
        FILE *fp = fopen(list[i], "rb");
        if (fp != NULL) {
            fclose(fp);
            return list[i];
        }
    }
    return NULL;
}

/* Clearing the shared font system also disables its system fallback, which leaves it in the state
 * of a font system created with WUI_TK_FONT_SYS_DISABLE_SYSTEM_FONTS and without faces. */
static wui_tk_font_system *empty_shared_fonts(void) {
    wui_tk_font_shared_system_destroy();
    wui_tk_font_system *fonts = wui_tk_font_shared_system();
    assert(fonts != NULL);
    wui_tk_font_system_clear(fonts);
    return fonts;
}

/* Waits for an active system-font scan on the shared font system and lets the next frame poll
 * apply its result. When no background scan was started, applies frame start without spinning. */
static void settle_shared_font_scan(void) {
    wui_tk_font_system *fonts = wui_tk_font_shared_system();
    assert(fonts != NULL);
    if (wui_tk_font_system_scan_is_started(fonts)) {
        for (int i = 0; i < 1000 && !wui_tk_font_system_scan_is_ready(fonts); i++) {
            thrd_sleep(&(struct timespec){ .tv_nsec = 10 * 1000 * 1000 }, NULL);
        }
        assert(wui_tk_font_system_scan_is_ready(fonts));
    }
    wui_tk_font_shared_begin_frame(0.0f);
}

static const char *inter_regular_path(void) {
    const char *v = getenv("WUI_TK_TEST_INTER_TTF");
    if (v != NULL && v[0] != '\0') {
        return v;
    }
    return resolve_system_ttf(false);
}

static const char *inter_bold_path(void) {
    const char *v = getenv("WUI_TK_TEST_INTER_BOLD_TTF");
    if (v != NULL && v[0] != '\0') {
        return v;
    }
    return resolve_system_ttf(true);
}

static const char *lucide_path(void) {
    const char *env = getenv("WUI_TK_TEST_LUCIDE_TTF");
    if (env == NULL || env[0] == '\0') {
        return NULL;
    }
    FILE *fp = fopen(env, "rb");
    if (fp == NULL) {
        return NULL;
    }
    fclose(fp);
    return env;
}

static void test_poisoned_empty_slices(void) {
    const char *poison = (const char *)(uintptr_t)0x1u;
    wui_tk_str empty = wui_tk_str_from(poison, 0u);

    wui_tk_parsed_label pl = wui_tk_split_label(empty);
    assert(pl.display.len == 0u && pl.id_text.len == 0u);

    wui_tk_imm_ctx imm = {0};
    wui_tk_scene scene = {0};
    wui_tk_rect2f vp = wui_tk_rect2f_make(0.0f, 0.0f, 800.0f, 600.0f);
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, NULL) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, NULL, vp) == WUI_TK_OK);

    assert(!wui_tk_imm_button(&imm, empty, wui_tk_vec2f_make(0.0f, 0.0f)));
    char buf[32] = "abc";
    wui_tk_imm_text_buf tbuf = { buf, 3u, sizeof(buf), NULL, NULL };
    wui_tk_imm_input_desc idesc = {0};
    idesc.hint = empty;
    assert(!wui_tk_imm_input_text(&imm, empty, &idesc, &tbuf));

    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);
    wui_tk_imm_destroy(&imm);
    wui_tk_scene_destroy(&scene);

    /* Poisoned empty CSS & script parse. */
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, empty) == WUI_TK_OK);
    wui_tk_css_sheet_destroy(&sheet);

    wui_tk_script script = {0};
    assert(wui_tk_script_parse(empty, &script, NULL) == WUI_TK_OK);
    assert(script.count == 0u);
    wui_tk_script_destroy(&script);

    /* Poisoned empty label inside wui_tk_view_mount. */
    wui_tk_node_desc btn_node = {0};
    btn_node.kind = WUI_TK_NODE_BUTTON;
    btn_node.key = empty;
    btn_node.props.button.text = empty;
    wui_tk_view_diagnostic diag = {0};
    struct wui_tk_view *view = wui_tk_view_mount(&btn_node, &diag);
    assert(view != NULL);
    assert(diag.error == WUI_TK_VIEW_OK);
    wui_tk_view_destroy(view);
}

static void test_imm_widgets_and_ping_pong_frames(void) {
    wui_tk_imm_ctx imm = {0};
    wui_tk_scene scene = {0};
    wui_tk_rect2f vp = wui_tk_rect2f_make(0.0f, 0.0f, 1024.0f, 768.0f);

    bool checked = false;
    float scrub_f = 12.0f;
    int32_t scrub_i = 5;
    double view_start = 10.0;
    double view_end = 40.0;
    wui_tk_zoom_scroll_state zstate = {0};
    char text_storage[64] = "Hi";
    wui_tk_imm_text_buf tbuf = { text_storage, 2u, sizeof(text_storage), NULL, NULL };
    int click_count = 0;

    /* Run 20 frames across both ping-pong arenas with pointer click, text typing, undo, and zoom. */
    wui_tk_rect2f btn_rect = {0};
    wui_tk_rect2f chk_rect = {0};
    wui_tk_rect2f inp_rect = {0};

    for (uint32_t frame = 0u; frame < 20u; frame++) {
        wui_tk_imm_input inp = {0};
        inp.now_ms = frame * 16u;
        inp.mouse_pos = wui_tk_vec2f_make(-1000.0f, -1000.0f);

        wui_tk_imm_key_event ke = {0};
        if (frame == 1u) {
            /* Hover and press button. */
            inp.mouse_pos = wui_tk_rect2f_center(btn_rect);
            inp.mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
            inp.mouse_clicked[WUI_TK_MOUSE_LEFT] = 1u;
            inp.mouse_click_origin[WUI_TK_MOUSE_LEFT] = inp.mouse_pos;
        } else if (frame == 2u) {
            /* Release button -> triggers click. */
            inp.mouse_pos = wui_tk_rect2f_center(btn_rect);
            inp.mouse_released[WUI_TK_MOUSE_LEFT] = 1u;
        } else if (frame == 3u) {
            inp.mouse_pos = wui_tk_rect2f_center(chk_rect);
            inp.mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
            inp.mouse_clicked[WUI_TK_MOUSE_LEFT] = 1u;
        } else if (frame == 4u) {
            inp.mouse_pos = wui_tk_rect2f_center(chk_rect);
            inp.mouse_released[WUI_TK_MOUSE_LEFT] = 1u;
        } else if (frame == 5u) {
            /* Focus input field. */
            inp.mouse_pos = wui_tk_rect2f_center(inp_rect);
            inp.mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
            inp.mouse_clicked[WUI_TK_MOUSE_LEFT] = 1u;
        } else if (frame == 6u) {
            /* Type UTF-8 emoji/combining sequence "e\xCC\x81!". */
            inp.mouse_pos = wui_tk_rect2f_center(inp_rect);
            inp.text_input = WUI_TK_LIT("e\xCC\x81!");
        } else if (frame == 7u) {
            /* Backspace deletes grapheme cluster or char cleanly. */
            ke.keycode = WUI_TK_KEY_BACKSPACE;
            inp.keys_pressed = &ke;
            inp.keys_pressed_count = 1u;
        } else if (frame == 8u) {
            /* Ctrl+Z (Cmd+Z on macOS) undoes backspace. */
            ke.keycode = WUI_TK_KEY_Z;
            inp.mods =
#ifdef __APPLE__
                WUI_TK_MOD_SUPER;
#else
                WUI_TK_MOD_CTRL;
#endif
            inp.keys_pressed = &ke;
            inp.keys_pressed_count = 1u;
        } else if (frame == 9u) {
            /* Double-click zoom scrollbar directly (jump + double-click). */
            inp.mouse_pos = wui_tk_vec2f_make(200.0f, 412.0f);
            inp.mouse_double_clicked[WUI_TK_MOUSE_LEFT] = 1u;
        }

        assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &inp) == WUI_TK_OK);
        assert(wui_tk_imm_begin_slice(&imm, NULL, vp) == WUI_TK_OK);

        if (wui_tk_imm_button(&imm, WUI_TK_LIT("Apply##btn1"), wui_tk_vec2f_make(0.0f, 0.0f))) {
            click_count++;
        }
        btn_rect = wui_tk_imm_last_item_rect(&imm);

        wui_tk_imm_same_line(&imm, 0.0f, -1.0f);
        (void)wui_tk_imm_primary_button(&imm, WUI_TK_LIT("Render"), wui_tk_vec2f_make(0.0f, 0.0f));
        wui_tk_imm_same_line(&imm, 0.0f, -1.0f);
        (void)wui_tk_imm_icon_button(
            &imm, WUI_TK_LIT("##play"), WUI_TK_LIT(WUI_TK_ICON_PLAY),
            WUI_TK_LIT("Play preview"), 0.0f, true, false);

        (void)wui_tk_imm_checkbox(&imm, WUI_TK_LIT("Auto captions"), &checked);
        chk_rect = wui_tk_imm_last_item_rect(&imm);

        wui_tk_imm_input_desc idesc = {0};
        idesc.hint = WUI_TK_LIT("Project name");
        (void)wui_tk_imm_input_text(&imm, WUI_TK_LIT("Name"), &idesc, &tbuf);
        inp_rect = wui_tk_imm_last_item_rect(&imm);

        wui_tk_imm_scrub_float_desc fdesc = { 0.5f, 0.0f, 100.0f, WUI_TK_LIT("%.1f px"), WUI_TK_SCRUB_ALWAYS_CLAMP, 0u };
        (void)wui_tk_imm_scrub_float(&imm, WUI_TK_LIT("##sx"), WUI_TK_LIT("Scale"), &scrub_f, &fdesc);

        wui_tk_imm_scrub_int_desc intd = { 1.0f, 0, 50, WUI_TK_LIT("%d"), WUI_TK_SCRUB_ALWAYS_CLAMP, 0u };
        (void)wui_tk_imm_scrub_int(&imm, WUI_TK_LIT("##si"), WUI_TK_LIT("Count"), &scrub_i, &intd);

        if (wui_tk_imm_begin_tab_bar(&imm, WUI_TK_LIT("##tabs"))) {
            if (wui_tk_imm_begin_tab_item(&imm, WUI_TK_LIT("Timeline"))) {
                (void)wui_tk_imm_selectable(&imm, WUI_TK_LIT("Clip 1"), true, wui_tk_vec2f_make(120.0f, 0.0f));
                wui_tk_imm_end_tab_item(&imm);
            }
            if (wui_tk_imm_begin_tab_item(&imm, WUI_TK_LIT("Captions"))) {
                wui_tk_imm_end_tab_item(&imm);
            }
            wui_tk_imm_end_tab_bar(&imm);
        }

        if (wui_tk_imm_begin_combo(&imm, WUI_TK_LIT("##preset"), WUI_TK_LIT("Dark"))) {
            (void)wui_tk_imm_menu_item(&imm, WUI_TK_LIT("Dark"), WUI_TK_LIT("Ctrl+1"), true, true);
            (void)wui_tk_imm_menu_item(&imm, WUI_TK_LIT("Light"), WUI_TK_LIT("Ctrl+2"), false, true);
            wui_tk_imm_end_combo(&imm);
        }

        (void)wui_tk_imm_tree_folder_row(&imm, WUI_TK_LIT("##media"), WUI_TK_LIT("Media"),
                                         WUI_TK_LIT(WUI_TK_ICON_FOLDER), true, false);
        wui_tk_imm_separator(&imm);
        wui_tk_imm_dummy(&imm, wui_tk_vec2f_make(10.0f, 4.0f));

        bool fit_req = false;
        (void)wui_tk_imm_zoom_scrollbar(
            &imm, WUI_TK_LIT("##zoom"),
            wui_tk_rect2f_make(20.0f, 400.0f, 400.0f, 24.0f),
            100.0, 5.0, &view_start, &view_end, &zstate, &fit_req);
        if (frame == 9u) {
            assert(fit_req);
            assert(fabs(view_start - 0.0) < 1e-6);
            assert(fabs(view_end - 100.0) < 1e-6);
        }

        assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);
        assert(wui_tk_scene_is_valid(&scene));
    }

    assert(click_count == 1);
    assert(checked == true);
    assert(strcmp(text_storage, "Hie\xCC\x81!") == 0);

    wui_tk_imm_destroy(&imm);
    wui_tk_scene_destroy(&scene);
}

static void run_4scale_audits(wui_tk_font_system *fonts, bool with_ttf) {
    float scales[WUI_TK_AUDIT_SCALE_COUNT];
    wui_tk_audit_standard_scales(scales);

    wui_tk_palette pal = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    wui_tk_imm_ctx imm = {0};
    wui_tk_scene scene = {0};
    assert(wui_tk_imm_init(&imm, &pal, NULL) == WUI_TK_OK);

    for (size_t si = 0u; si < WUI_TK_AUDIT_SCALE_COUNT; si++) {
        float sc = scales[si];
        wui_tk_metrics m = wui_tk_metrics_default(sc);
        wui_tk_imm_set_metrics(&imm, &m);
        if (fonts) {
            wui_tk_font_system_set_dpr(fonts, 1.0f);
        }

        wui_tk_rect2f vp = wui_tk_rect2f_make(0.0f, 0.0f, 1280.0f * sc, 720.0f * sc);
        assert(wui_tk_imm_begin_frame(&imm, &scene, vp, NULL) == WUI_TK_OK);
        assert(wui_tk_imm_begin_slice(&imm, NULL, vp) == WUI_TK_OK);

        /* Row of auto-height buttons: standard, primary, icon, icon+text, tab, menu item, scrub. */
        (void)wui_tk_imm_button(&imm, WUI_TK_LIT("Cancel"), wui_tk_vec2f_make(0.0f, 0.0f));
        wui_tk_imm_same_line(&imm, 0.0f, -1.0f);
        (void)wui_tk_imm_primary_button(&imm, WUI_TK_LIT("Export MP4"), wui_tk_vec2f_make(0.0f, 0.0f));
        wui_tk_imm_same_line(&imm, 0.0f, -1.0f);
        (void)wui_tk_imm_button(
            &imm, WUI_TK_LIT(WUI_TK_ICON_PLAY " Play"), wui_tk_vec2f_make(0.0f, 0.0f));
        wui_tk_imm_same_line(&imm, 0.0f, -1.0f);
        (void)wui_tk_imm_icon_button(
            &imm, WUI_TK_LIT("##settings"), WUI_TK_LIT(WUI_TK_ICON_SETTINGS),
            WUI_TK_LIT("Settings"), 0.0f, false, false);

        /* Explicit-height button (exempt from frame-height check). */
        (void)wui_tk_imm_button(
            &imm, WUI_TK_LIT("Tall Action"),
            wui_tk_vec2f_make(160.0f * sc, floorf(36.0f * sc + 0.5f)));

        if (wui_tk_imm_begin_tab_bar(&imm, WUI_TK_LIT("##audit_tabs"))) {
            if (wui_tk_imm_begin_tab_item(&imm, WUI_TK_LIT("Edit"))) {
                wui_tk_imm_end_tab_item(&imm);
            }
            if (wui_tk_imm_begin_tab_item(&imm, WUI_TK_LIT("Review"))) {
                wui_tk_imm_end_tab_item(&imm);
            }
            wui_tk_imm_end_tab_bar(&imm);
        }

        float sval = 100.0f;
        wui_tk_imm_scrub_float_desc sdesc = { 1.0f, 0.0f, 200.0f, WUI_TK_LIT("%.0f%%"), 0u, 0u };
        (void)wui_tk_imm_scrub_float(&imm, WUI_TK_LIT("##pct"), WUI_TK_LIT(""), &sval, &sdesc);

        (void)wui_tk_imm_menu_item(&imm, WUI_TK_LIT("Save Project"), WUI_TK_LIT("Ctrl+S"), false, true);

        assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);

        wui_tk_centering_audit ca = {0};
        assert(wui_tk_audit_centering(&scene, sc, NULL, &ca) == WUI_TK_OK);
        if (ca.off_center_count != 0u) {
            wui_tk_str js = wui_tk_audit_centering_to_json(&ca, wui_tk_imm_frame_arena(&imm));
            fprintf(stderr, "Centering failure (with_ttf=%d scale=%.2f):\n%.*s\n",
                    with_ttf ? 1 : 0, sc, (int)js.len, js.data);
        }
        assert(ca.item_count >= 6u);
        assert(ca.off_center_count == 0u);
        wui_tk_centering_audit_destroy(&ca);

        wui_tk_button_size_audit ba = {0};
        assert(wui_tk_audit_buttons(&imm, sc, NULL, &ba) == WUI_TK_OK);
        assert(ba.button_count == 4u);
        assert(ba.explicit_count == 1u);
        assert(ba.mismatched_count == 0u);

        wui_tk_str bjson = wui_tk_audit_buttons_to_json(&ba, wui_tk_imm_frame_arena(&imm));
        assert(bjson.len > 0u && strstr(bjson.data, "\"mismatched\": 0") != NULL);
        wui_tk_button_size_audit_destroy(&ba);

        wui_tk_scene_lint_report lint = {0};
        assert(wui_tk_audit_scene_lint(&scene, NULL, &lint) == WUI_TK_OK);
        assert(lint.item_count == 0u);
        wui_tk_scene_lint_report_destroy(&lint);
    }

    wui_tk_imm_destroy(&imm);
    wui_tk_scene_destroy(&scene);
}

static void test_fallback_icon_centering(const char *reg_path) {
    wui_tk_font_system *fonts = empty_shared_fonts();
    const wui_tk_codepoint_range excluded = { WUI_TK_ICON_FIRST_CP, WUI_TK_ICON_LAST_CP };
    /* Shift the text cap center away from the built-in fallback baseline. */
    const wui_tk_font_source_desc source = {
        .base_size_px = 26.0f,
        .glyph_offset = { .y = 2.0f },
        .exclude_ranges = &excluded,
        .exclude_range_count = 1u,
    };
    assert(wui_tk_font_add_file(
        fonts, WUI_TK_FONT_REGULAR, wui_tk_cstr(reg_path), &source, NULL) == WUI_TK_OK);

    wui_tk_rect2f frame = wui_tk_rect2f_make(10.0f, 10.0f, 116.0f, 46.0f);
    wui_tk_rect2f viewport = wui_tk_rect2f_make(0.0f, 0.0f, 160.0f, 80.0f);
    wui_tk_metrics metrics = wui_tk_metrics_default(2.0f);
    const float dprs[] = { 1.0f, 1.25f, 2.0f };
    for (size_t i = 0u; i < sizeof(dprs) / sizeof(dprs[0]); i++) {
        float dpr = dprs[i];
        wui_tk_font_system_set_dpr(fonts, dpr);
        float max_error = 0.5f / dpr + 1e-4f;
        wui_tk_slice slice = {0};
        assert(wui_tk_slice_reset(&slice, viewport) == WUI_TK_OK);
        assert(wui_tk_paint_button(&slice, NULL, &metrics, frame,
            WUI_TK_LIT(WUI_TK_ICON_PLAY " Play"), WUI_TK_STATE_NONE) == WUI_TK_OK);

        const wui_tk_slice *slices[] = { &slice };
        wui_tk_centering_audit painted = {0};
        assert(wui_tk_audit_centering_slices(slices, 1u, 2.0f, NULL, &painted) == WUI_TK_OK);
        assert(painted.item_count == 1u);
        assert(!wui_tk_rect2f_is_empty(painted.items[0].measurement.icon_visual));
        assert(fabsf(painted.items[0].measurement.icon_offset_y) <= max_error);
        wui_tk_centering_audit_destroy(&painted);

        wui_tk_scene scene = {0};
        assert(wui_tk_scene_reset(&scene, viewport) == WUI_TK_OK);
        assert(wui_tk_slice_commit(&scene, &slice) == WUI_TK_OK);
        wui_tk_centering_audit reshaped = {0};
        assert(wui_tk_audit_centering(&scene, 2.0f, NULL, &reshaped) == WUI_TK_OK);
        assert(reshaped.item_count == 1u);
        assert(!wui_tk_rect2f_is_empty(reshaped.items[0].measurement.icon_visual));
        assert(fabsf(reshaped.items[0].measurement.icon_offset_y) <= max_error);
        wui_tk_centering_audit_destroy(&reshaped);
        wui_tk_scene_destroy(&scene);
        wui_tk_slice_destroy(&slice);
    }
    wui_tk_font_shared_system_destroy();
}

static void test_4scale_audits_font5x7_and_ttf(void) {
    /* 1. Built-in 5x7 fallback (no external TTF loaded). */
    wui_tk_font_system *fallback_fonts = empty_shared_fonts();
    run_4scale_audits(fallback_fonts, false);
    wui_tk_font_shared_system_destroy();

    /* 2. Real regular/bold TTF (+ optional Lucide.ttf when WUI_TK_TEST_LUCIDE_TTF is set). */
    const char *reg_path = inter_regular_path();
    const char *bold_path = inter_bold_path();
    const char *icon_path = lucide_path();
    if (reg_path != NULL) {
        test_fallback_icon_centering(reg_path);
    }
    if (reg_path != NULL && bold_path != NULL) {
        wui_tk_font_system *ttf_fonts = empty_shared_fonts();
        assert(wui_tk_font_add_file(
            ttf_fonts, WUI_TK_FONT_REGULAR, wui_tk_cstr(reg_path), NULL, NULL) == WUI_TK_OK);
        assert(wui_tk_font_add_file(
            ttf_fonts, WUI_TK_FONT_BOLD, wui_tk_cstr(bold_path), NULL, NULL) == WUI_TK_OK);
        if (icon_path != NULL) {
            wui_tk_font_source_desc icon_desc = {0};
            icon_desc.base_size_px = 14.0f;
            icon_desc.flags = WUI_TK_FONT_SOURCE_CENTER_ON_LINE;
            assert(wui_tk_font_add_file(
                ttf_fonts, WUI_TK_FONT_ICON, wui_tk_cstr(icon_path), &icon_desc, NULL) == WUI_TK_OK);
        }

        run_4scale_audits(ttf_fonts, true);
        wui_tk_font_shared_system_destroy();
    }
}

typedef struct slice_embed_state {
    int imm_clicks;
    int retained_clicks;
} slice_embed_state;

static bool on_retained_button_action(
    struct wui_tk_widget *source,
    const wui_tk_action *action,
    void *userdata) {
    (void)source;
    slice_embed_state *st = (slice_embed_state *)userdata;
    if (action->kind == WUI_TK_ACTION_ACTIVATE) {
        st->retained_clicks++;
        return true;
    }
    return false;
}

static wui_tk_vec2f embed_slice_measure(wui_tk_vec2f avail, void *userdata) {
    (void)avail;
    (void)userdata;
    return wui_tk_vec2f_make(220.0f, 40.0f);
}

static void embed_slice_paint(
    wui_tk_slice *slice,
    wui_tk_imm_ctx *imm,
    wui_tk_rect2f bounds,
    void *userdata) {
    (void)slice;
    slice_embed_state *st = (slice_embed_state *)userdata;
    assert(bounds.width > 100.0f && bounds.height >= 24.0f);
    if (wui_tk_imm_button(imm, WUI_TK_LIT("Imm Inside Flex"), wui_tk_vec2f_make(0.0f, 0.0f))) {
        st->imm_clicks++;
    }
}

static void test_retained_view_css_look_and_slice_node(void) {
    wui_tk_look look = {0};
    wui_tk_metrics m = wui_tk_metrics_default(1.0f);
    assert(wui_tk_look_init(&look, WUI_TK_THEME_DARK, &m) == WUI_TK_OK);
    assert(wui_tk_look_theme_count(&look) == 4u);

    /* Preview Light theme and verify sheet switches, then cancel back to Dark. */
    assert(wui_tk_look_preview(&look, 3u));
    assert(wui_tk_look_previewed(&look) == 3);
    assert(wui_tk_look_palette(&look)->background.r > 200u);
    wui_tk_look_cancel(&look);
    assert(wui_tk_look_previewed(&look) == -1);
    assert(wui_tk_look_palette(&look)->background.r < 30u);

    /* Resolve CSS generated from palette. */
    const wui_tk_css_sheet *sheet = wui_tk_look_sheet(&look);
    assert(sheet != NULL);
    wui_tk_css_style btn_style = {0};
    wui_tk_css_style_resolve(
        sheet, WUI_TK_LIT("primary"), wui_tk_str_from(NULL, 0u),
        WUI_TK_LIT("button"), WUI_TK_CSS_PSEUDO_NONE, &btn_style);
    assert((btn_style.has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u);
    assert(wui_tk_color_eq(btn_style.bg_color, wui_tk_look_palette(&look)->action));

    /* Build declarative flex-box view with WUI_TK_NODE_SLICE embedding wui_tk_imm. */
    wui_tk_imm_ctx imm = {0};
    assert(wui_tk_imm_init(&imm, wui_tk_look_palette(&look), &m) == WUI_TK_OK);

    slice_embed_state state = {0};
    wui_tk_node_desc children[3];
    memset(children, 0, sizeof(children));

    children[0].kind = WUI_TK_NODE_LABEL;
    children[0].key = WUI_TK_LIT("title");
    children[0].props.label.text = WUI_TK_LIT("Inspector");

    children[1].kind = WUI_TK_NODE_BUTTON;
    children[1].key = WUI_TK_LIT("ok_btn");
    children[1].class_name = WUI_TK_LIT("primary");
    children[1].on_action = on_retained_button_action;
    children[1].action_userdata = &state;
    children[1].props.button.text = WUI_TK_LIT("OK");
    children[1].props.button.primary = 1u;

    children[2].kind = WUI_TK_NODE_SLICE;
    children[2].key = WUI_TK_LIT("imm_slice");
    children[2].props.slice.imm = &imm;
    children[2].props.slice.measure = embed_slice_measure;
    children[2].props.slice.paint = embed_slice_paint;
    children[2].props.slice.userdata = &state;

    wui_tk_node_desc root_desc = {0};
    root_desc.kind = WUI_TK_NODE_COLUMN;
    root_desc.key = WUI_TK_LIT("root");
    root_desc.children = children;
    root_desc.child_count = 3u;

    wui_tk_view_diagnostic diag = {0};
    struct wui_tk_view *view = wui_tk_view_mount(&root_desc, &diag);
    assert(view != NULL);

    struct wui_tk_surface *surface = wui_tk_surface_create(NULL);
    assert(surface != NULL);
    wui_tk_surface_set_sheet(surface, sheet);
    wui_tk_surface_set_theme(surface, wui_tk_look_palette(&look), &m);
    wui_tk_surface_resize(surface, wui_tk_vec2i_make(640, 480));
    assert(wui_tk_surface_set_root(surface, wui_tk_view_root(view)));

    wui_tk_scene scene = {0};
    wui_tk_imm_input idle_inp = {0};
    assert(wui_tk_imm_begin_frame(&imm, NULL, wui_tk_rect2f_make(0.0f, 0.0f, 640.0f, 480.0f), &idle_inp) == WUI_TK_OK);
    assert(wui_tk_surface_build_scene(surface, &scene) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);
    assert(wui_tk_scene_is_valid(&scene));
    assert(scene.op_count >= 4u);

    /* Verify flex column placed children top-to-bottom without overlap and slice embedded cleanly. */
    struct wui_tk_widget *w_title = wui_tk_view_find_key(view, WUI_TK_LIT("title"));
    struct wui_tk_widget *w_btn = wui_tk_view_find_key(view, WUI_TK_LIT("ok_btn"));
    struct wui_tk_widget *w_slice = wui_tk_view_find_key(view, WUI_TK_LIT("imm_slice"));
    assert(w_title && w_btn && w_slice);
    wui_tk_rect2i rb = wui_tk_widget_bounds(w_btn);
    wui_tk_rect2i rs = wui_tk_widget_bounds(w_slice);
    assert(rb.y > wui_tk_widget_bounds(w_title).y);
    assert(rs.y >= rb.y + rb.height);
    assert(rs.height == 40);

    /* Dispatch pointer click onto retained button and verify action callback fires. */
    wui_tk_ui_event ev_down = {0};
    ev_down.kind = WUI_TK_EVENT_POINTER;
    ev_down.time_ms = 10u;
    ev_down.data.pointer.kind = WUI_TK_POINTER_PRESS;
    ev_down.data.pointer.button = WUI_TK_MOUSE_LEFT;
    ev_down.data.pointer.pos = wui_tk_rect2i_center(rb);
    assert(wui_tk_surface_dispatch(surface, &ev_down));

    wui_tk_ui_event ev_up = ev_down;
    ev_up.time_ms = 20u;
    ev_up.data.pointer.kind = WUI_TK_POINTER_RELEASE;
    assert(wui_tk_surface_dispatch(surface, &ev_up));
    assert(state.retained_clicks == 1);

    wui_tk_scene_destroy(&scene);
    wui_tk_surface_destroy(surface);
    wui_tk_view_destroy(view);
    wui_tk_imm_destroy(&imm);
    wui_tk_look_destroy(&look);
    /* wui_tk_imm_init() created the shared font system; later tests start without it. */
    wui_tk_font_shared_system_destroy();
}

static void test_input_script_parsing_and_timing(void) {
    wui_tk_str src = WUI_TK_LIT(
        "# Verify InputScript seconds wait and click\n"
        "wait 0.25\n"
        "click 100 50\n"
        "type Hello\n"
        "key ctrl+a\n"
        "quit\n");
    wui_tk_script script = {0};
    wui_tk_str err = {0};
    assert(wui_tk_script_parse(src, &script, &err) == WUI_TK_OK);
    assert(script.count == 5u);
    assert(script.commands[0].kind == WUI_TK_SCRIPT_WAIT);
    assert(fabs(script.commands[0].seconds - 0.25) < 1e-6);
    assert(script.commands[1].kind == WUI_TK_SCRIPT_CLICK);
    assert(fabsf(script.commands[1].x - 100.0f) < 1e-5f);
    assert(script.commands[2].kind == WUI_TK_SCRIPT_TYPE);
    assert(wui_tk_str_eq(script.commands[2].text, WUI_TK_LIT("Hello")));
    assert(script.commands[3].kind == WUI_TK_SCRIPT_KEY);
    assert(script.commands[3].mods == WUI_TK_MOD_CTRL && script.commands[3].keycode == WUI_TK_KEY_A);

    wui_tk_script_runner runner = {0};
    wui_tk_script_runner_init(&runner, &script);
    wui_tk_imm_input inp = {0};

    /* t = 0.0 -> still waiting */
    assert(wui_tk_script_runner_step(&runner, 0.0, true, NULL, &inp) == WUI_TK_SCRIPT_RUNNING);
    assert(runner.next_index == 0u);
    /* t = 0.20 -> still waiting (0.25 s required) */
    assert(wui_tk_script_runner_step(&runner, 0.20, true, NULL, &inp) == WUI_TK_SCRIPT_RUNNING);
    assert(runner.next_index == 0u);
    /* t = 0.26 -> wait completes, advances to click */
    assert(wui_tk_script_runner_step(&runner, 0.26, true, NULL, &inp) == WUI_TK_SCRIPT_RUNNING);
    assert(runner.next_index == 1u);
    /* click press + release */
    assert(wui_tk_script_runner_step(&runner, 0.27, true, NULL, &inp) == WUI_TK_SCRIPT_RUNNING);
    assert(inp.mouse_clicked[WUI_TK_MOUSE_LEFT] == 1u);
    assert(wui_tk_script_runner_step(&runner, 0.28, true, NULL, &inp) == WUI_TK_SCRIPT_RUNNING);
    assert(inp.mouse_released[WUI_TK_MOUSE_LEFT] == 1u);
    assert(runner.next_index == 2u);
    /* type, key, quit */
    assert(wui_tk_script_runner_step(&runner, 0.29, true, NULL, &inp) == WUI_TK_SCRIPT_RUNNING);
    assert(wui_tk_str_eq(inp.text_input, WUI_TK_LIT("Hello")));
    assert(wui_tk_script_runner_step(&runner, 0.30, true, NULL, &inp) == WUI_TK_SCRIPT_RUNNING);
    assert(inp.keys_pressed_count == 1u && inp.mods == WUI_TK_MOD_CTRL);
    assert(wui_tk_script_runner_step(&runner, 0.31, true, NULL, &inp) == WUI_TK_SCRIPT_DONE);

    wui_tk_script_destroy(&script);
}

static bool grow_c_text_buf(void *userdata, char **io_data, size_t *io_cap, size_t needed) {
    (void)userdata;
    char *grown = (char *)realloc(*io_data, needed);
    if (!grown) {
        return false;
    }
    *io_data = grown;
    *io_cap = needed;
    return true;
}

typedef struct deferred_counter {
    int count;
} deferred_counter;

static void on_deferred_increment(void *userdata) {
    deferred_counter *dc = (deferred_counter *)userdata;
    if (dc) {
        dc->count++;
    }
}

static bool test_dialog_escape_block(void *userdata) {
    const bool *blocked = (const bool *)userdata;
    return blocked && *blocked;
}

static void test_window_chrome_layouts_and_hit_testing(void) {
    const wui_tk_chrome_rect rects[2] = {
        { 60.0f, 9.0f, 380.0f, 37.0f },
        { 862.0f, 0.0f, 1000.0f, 46.0f }
    };
    wui_tk_window_hit_test_input in = {0};
    in.width = 1000.0f;
    in.height = 600.0f;
    in.title_bar_height = 46.0f;
    in.resize_border = 5.0f;
    in.title_bar_draggable = 1u;
    in.interactive = rects;
    in.interactive_count = 2u;

    assert(wui_tk_chrome_compute_hit_area(&in, 500.0f, 20.0f) == WUI_TK_HIT_DRAGGABLE);
    assert(wui_tk_chrome_compute_hit_area(&in, 100.0f, 20.0f) == WUI_TK_HIT_NORMAL);
    assert(wui_tk_chrome_compute_hit_area(&in, 100.0f, 40.0f) == WUI_TK_HIT_DRAGGABLE);
    assert(wui_tk_chrome_compute_hit_area(&in, 950.0f, 20.0f) == WUI_TK_HIT_NORMAL);
    assert(wui_tk_chrome_compute_hit_area(&in, 500.0f, 2.0f) == WUI_TK_HIT_RESIZE_TOP);
    assert(wui_tk_chrome_compute_hit_area(&in, 500.0f, 598.0f) == WUI_TK_HIT_RESIZE_BOTTOM);
    assert(wui_tk_chrome_compute_hit_area(&in, 2.0f, 300.0f) == WUI_TK_HIT_RESIZE_LEFT);
    assert(wui_tk_chrome_compute_hit_area(&in, 998.0f, 300.0f) == WUI_TK_HIT_RESIZE_RIGHT);
    assert(wui_tk_chrome_compute_hit_area(&in, 12.0f, 2.0f) == WUI_TK_HIT_RESIZE_TOP_LEFT);
    assert(wui_tk_chrome_compute_hit_area(&in, 998.0f, 2.0f) == WUI_TK_HIT_RESIZE_TOP_RIGHT);
    assert(wui_tk_chrome_compute_hit_area(&in, 2.0f, 598.0f) == WUI_TK_HIT_RESIZE_BOTTOM_LEFT);
    assert(wui_tk_chrome_compute_hit_area(&in, 998.0f, 598.0f) == WUI_TK_HIT_RESIZE_BOTTOM_RIGHT);

    in.resize_border = 0.0f;
    assert(wui_tk_chrome_compute_hit_area(&in, 998.0f, 2.0f) == WUI_TK_HIT_NORMAL);
    in.title_bar_draggable = 0u;
    assert(wui_tk_chrome_compute_hit_area(&in, 500.0f, 20.0f) == WUI_TK_HIT_NORMAL);

    wui_tk_platform_decoration_env empty = {0};
    wui_tk_window_decoration_layout win = wui_tk_chrome_resolve_layout(WUI_TK_PLATFORM_WINDOWS, &empty);
    assert(win.style == WUI_TK_DECOR_WINDOWS && win.on_left == 0u && fabsf(win.width - 138.0f) < 1e-4f);
    assert(win.order[0] == WUI_TK_WIN_CTRL_MINIMIZE && win.order[2] == WUI_TK_WIN_CTRL_CLOSE);

    wui_tk_window_decoration_layout mac = wui_tk_chrome_resolve_layout(WUI_TK_PLATFORM_MACOS, &empty);
    assert(mac.style == WUI_TK_DECOR_MACOS && mac.on_left == 1u && fabsf(mac.width - 66.0f) < 1e-4f);
    assert(mac.order[0] == WUI_TK_WIN_CTRL_CLOSE && mac.order[2] == WUI_TK_WIN_CTRL_MAXIMIZE);

    wui_tk_platform_decoration_env gnome = {0};
    gnome.xdg_current_desktop = WUI_TK_LIT("ubuntu:GNOME");
    gnome.gtk_decoration_layout = WUI_TK_LIT("close,minimize,maximize:menu");
    wui_tk_window_decoration_layout gtk = wui_tk_chrome_resolve_layout(WUI_TK_PLATFORM_LINUX, &gnome);
    assert(gtk.style == WUI_TK_DECOR_GTK && gtk.on_left == 1u);
    assert(gtk.order[0] == WUI_TK_WIN_CTRL_CLOSE && gtk.order[1] == WUI_TK_WIN_CTRL_MINIMIZE);

    wui_tk_platform_decoration_env kde = {0};
    kde.kde_full_session = WUI_TK_LIT("true");
    kde.kwin_buttons_on_left = WUI_TK_LIT("XIA");
    wui_tk_window_decoration_layout qt = wui_tk_chrome_resolve_layout(WUI_TK_PLATFORM_LINUX, &kde);
    assert(qt.style == WUI_TK_DECOR_QT && qt.on_left == 1u);
    assert(qt.order[0] == WUI_TK_WIN_CTRL_CLOSE);
    assert(strcmp(wui_tk_chrome_decoration_style_name(WUI_TK_DECOR_QT), "Qt") == 0);
}

static void test_flex_distributor_and_inline_audit(void) {
    wui_tk_flex_item items[3] = {
        { 50.0f, 20.0f, 100.0f, 1.0f, 1.0f, 1u, 1u, {0} },
        { 50.0f, 40.0f, 80.0f, 2.0f, 1.0f, 1u, 1u, {0} },
        { 50.0f, 50.0f, 50.0f, 0.0f, 0.0f, 0u, 0u, {0} }
    };
    float leftover = wui_tk_flex_distribute_space(items, 3u, 90.0f, NULL);
    assert(fabsf(leftover - 10.0f) < 1e-4f);
    assert(fabsf(items[0].size - 100.0f) < 1e-4f);
    assert(fabsf(items[1].size - 80.0f) < 1e-4f);
    assert(fabsf(items[2].size - 50.0f) < 1e-4f);

    float shrink_left = wui_tk_flex_distribute_space(items, 3u, -100.0f, NULL);
    assert(fabsf(shrink_left) < 1e-4f);
    assert(items[0].size >= 20.0f && items[1].size >= 40.0f);

    /* Frames containing inline visual ornaments must suppress horizontal centering error checks. */
    wui_tk_audit_glyph glyph = { (uint32_t)'A', 0u, {0}, { 20.0f, 10.0f, 10.0f, 14.0f }, { 20.0f, 10.0f, 10.0f, 14.0f } };
    wui_tk_audit_text_run run = { &glyph, 1u, 0, 2, WUI_TK_FONT_REGULAR, 13.0f, WUI_TK_LIT("A") };
    wui_tk_audit_shape shapes[2] = {
        { { 10.0f, 6.0f, 140.0f, 22.0f }, 0, 1, wui_tk_rgb(40, 40, 44) },
        { { 120.0f, 10.0f, 20.0f, 14.0f }, 0, 3, wui_tk_rgb(180, 100, 100) }
    };
    wui_tk_arena arena = {0};
    wui_tk_centering_audit ca = {0};
    assert(wui_tk_audit_pair_runs(&run, 1u, shapes, 2u, 1.0f, &arena, &ca) == WUI_TK_OK);
    assert(ca.item_count == 1u);
    assert(ca.items[0].measurement.check_x == 0u);
    assert(ca.off_center_count == 0u);

    wui_tk_str json = wui_tk_audit_centering_to_json(&ca, &arena);
    assert(wui_tk_str_find(json, WUI_TK_LIT("offCenter"), NULL));
    wui_tk_arena_destroy(&arena);
}

static bool test_resolve_target_ex_cb(void *userdata, wui_tk_str name, wui_tk_script_target *out_target) {
    (void)userdata;
    if (wui_tk_str_eq(name, WUI_TK_LIT("btn.ok"))) {
        out_target->rect = wui_tk_rect2f_make(100.0f, 200.0f, 80.0f, 24.0f);
        out_target->viewport = 0u;
        out_target->id = 77u;
        out_target->enabled = 1u;
        return true;
    }
    return false;
}

static void test_input_script_all_29_commands_and_errors(void) {
    wui_tk_str full = WUI_TK_LIT(
        "# Full 29-command parse check\n"
        "wait 0.1\n"
        "wait-idle 5\n"
        "click 10 20\n"
        "doubleclick 15 25\n"
        "rightclick 30 40\n"
        "drag 1 2 3 4 hold\n"
        "release\n"
        "wheel 10 20 -2.5\n"
        "hover 50 60\n"
        "drop /tmp/a.mp4\n"
        "key alt+shift+return\n"
        "type Auto Edit\n"
        "screenshot /tmp/out.png\n"
        "audit-centering /tmp/c.json\n"
        "audit-buttons /tmp/b.json\n"
        "click-target btn.ok\n"
        "doubleclick-target btn.ok@0.25,0.5 2\n"
        "rightclick-target btn.ok 2\n"
        "drag-target btn.ok btn.ok@0.9,0.5 2 hold\n"
        "wheel-target btn.ok 1.5 2\n"
        "hover-target btn.ok 2\n"
        "wait-target btn.ok 2\n"
        "file-dialog /tmp/c.wav\n"
        "mark-log\n"
        "expect-log ready 1\n"
        "expect-no-log panic 0.2\n"
        "expect-playing 0.2 0.1\n"
        "failure-screenshot /tmp/fail.png\n"
        "quit\n");
    wui_tk_script s = {0};
    wui_tk_str err = {0};
    assert(wui_tk_script_parse(full, &s, &err) == WUI_TK_OK);
    assert(s.count == 29u);
    assert(s.commands[5].hold == 1u);
    assert(s.commands[16].kind == WUI_TK_SCRIPT_DOUBLE_CLICK_TARGET);
    assert(fabsf(s.commands[16].x - 0.25f) < 1e-4f);
    wui_tk_script_destroy(&s);

    const char *bad_lines[] = {
        "wait 1\nclick 10\n",
        "drag 1 2 3\n",
        "wheel 1 2 0\n",
        "swipe 1 2\n",
        "quit extra\n",
        "audit-centering a.json b.json\n"
    };
    for (size_t i = 0u; i < 6u; i++) {
        wui_tk_script bad = {0};
        wui_tk_str msg = {0};
        assert(wui_tk_script_parse(wui_tk_cstr(bad_lines[i]), &bad, &msg) != WUI_TK_OK);
        assert(!wui_tk_str_is_empty(msg));
        wui_tk_script_destroy(&bad);
    }

    /* Execute target click and captured-log assertion cleanly. */
    wui_tk_script_targets_clear();
    wui_tk_script_clear_captured_logs();
    wui_tk_script_capture_log_line(WUI_TK_LIT("vulkan ready"));

    wui_tk_script run_script = {0};
    assert(wui_tk_script_parse(
        WUI_TK_LIT("mark-log\nexpect-no-log fatal 0.05\nclick-target btn.ok 1\nquit\n"),
        &run_script, &err) == WUI_TK_OK);
    wui_tk_script_runner runner = {0};
    wui_tk_script_runner_init(&runner, &run_script);
    wui_tk_script_host host = {0};
    host.resolve_target_ex = test_resolve_target_ex_cb;
    wui_tk_imm_input inp = {0};
    double t = 0.0;
    wui_tk_script_run_status st = WUI_TK_SCRIPT_RUNNING;
    for (int step = 0; step < 30 && st == WUI_TK_SCRIPT_RUNNING; step++) {
        st = wui_tk_script_runner_step(&runner, t, true, &host, &inp);
        t += 0.05;
    }
    assert(st == WUI_TK_SCRIPT_DONE);
    assert(runner.clicks == 1u);
    wui_tk_script_runner_destroy(&runner);
    wui_tk_script_destroy(&run_script);
    wui_tk_script_targets_clear();
    wui_tk_script_clear_captured_logs();
}

/* A button fits its label at width zero, takes a positive width, and fills the
 * available width less the magnitude of a negative one. */
static void test_button_widths(void) {
    wui_tk_palette pal = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    wui_tk_metrics metrics = wui_tk_metrics_default(1.0f);
    wui_tk_imm_ctx imm = {0};
    assert(wui_tk_imm_init(&imm, &pal, &metrics) == WUI_TK_OK);
    wui_tk_imm_set_display_size(&imm, wui_tk_vec2f_make(900.0f, 600.0f), 1.0f);
    wui_tk_imm_set_motion_preset(&imm, WUI_TK_MOTION_OFF);
    wui_tk_imm_set_current(&imm);
    wui_tk_scene scene = {0};

    wui_tk_imm_input inp = {0};
    inp.dt_seconds = 1.0f / 60.0f;
    inp.now_ms = 1000u;
    assert(wui_tk_imm_begin_frame(&imm, &scene, wui_tk_rect2f_make(0.0f, 0.0f, 900.0f, 600.0f), &inp) == WUI_TK_OK);
    assert(wui_tk_imm_begin_named_slice(
        &imm, WUI_TK_LIT("##Buttons"), wui_tk_rect2f_make(0.0f, 0.0f, 400.0f, 300.0f), true) != NULL);

    (void)wui_tk_imm_button(&imm, WUI_TK_LIT("Fit"), wui_tk_vec2f_make(0.0f, 0.0f));
    float fit_w = wui_tk_imm_last_item_rect(&imm).width;
    (void)wui_tk_imm_button(&imm, WUI_TK_LIT("Fixed"), wui_tk_vec2f_make(120.0f, 0.0f));
    float fixed_w = wui_tk_imm_last_item_rect(&imm).width;
    float avail = wui_tk_imm_content_region_avail(&imm).x;
    (void)wui_tk_imm_button(&imm, WUI_TK_LIT("Row"), wui_tk_vec2f_make(-1.0f, 0.0f));
    float row_w = wui_tk_imm_last_item_rect(&imm).width;
    (void)wui_tk_imm_primary_button(&imm, WUI_TK_LIT("Primary row"), wui_tk_vec2f_make(-1.0f, 0.0f));
    float primary_w = wui_tk_imm_last_item_rect(&imm).width;

    assert(fit_w > 1.0f && fit_w < 120.0f);
    assert(fabsf(fixed_w - 120.0f) < 0.5f);
    assert(avail > 200.0f);
    assert(fabsf(row_w - (avail - 1.0f)) < 0.5f);
    assert(fabsf(primary_w - (avail - 1.0f)) < 0.5f);

    assert(wui_tk_imm_end_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);
    wui_tk_scene_destroy(&scene);
    wui_tk_imm_set_current(NULL);
    wui_tk_imm_destroy(&imm);
    /* wui_tk_imm_init() created the shared font system; later tests start without it. */
    wui_tk_font_shared_system_destroy();
}

/* Draws one card-mode frame of dialog "Reopen" and returns whether it began. */
static bool test_dialog_reopen_frame(wui_tk_imm_ctx *imm, wui_tk_scene *scene, int frame, bool open_request, bool *open_flag) {
    wui_tk_imm_input inp = {0};
    inp.dt_seconds = 1.0f / 60.0f;
    inp.now_ms = (uint32_t)(1000 + frame * 16);
    if (open_request) {
        wui_tk_dialog_open(WUI_TK_LIT("Reopen"));
    }
    assert(wui_tk_imm_begin_frame(
        imm, scene, wui_tk_rect2f_make(0.0f, 0.0f, 900.0f, 600.0f), &inp) == WUI_TK_OK);
    assert(wui_tk_imm_begin_named_slice(
        imm, WUI_TK_LIT("##ReopenSlice"), wui_tk_rect2f_make(0.0f, 0.0f, 900.0f, 600.0f), true) != NULL);
    wui_tk_dialog_options dopt = wui_tk_dialog_options_default();
    bool began = wui_tk_dialog_begin(imm, WUI_TK_LIT("Reopen"), WUI_TK_LIT("Reopen"), &dopt, open_flag);
    if (began) {
        wui_tk_imm_text_unformatted(imm, WUI_TK_LIT("Body"));
        wui_tk_dialog_end(imm);
    }
    assert(wui_tk_imm_end_slice(imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(imm) == WUI_TK_OK);
    return began;
}

/* A dialog opens again after it closed and the application drew other frames. */
static void test_dialog_reopens_after_close(void) {
    wui_tk_palette pal = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    wui_tk_metrics metrics = wui_tk_metrics_default(1.0f);
    wui_tk_imm_ctx imm = {0};
    assert(wui_tk_imm_init(&imm, &pal, &metrics) == WUI_TK_OK);
    wui_tk_imm_set_display_size(&imm, wui_tk_vec2f_make(900.0f, 600.0f), 1.0f);
    wui_tk_imm_set_motion_preset(&imm, WUI_TK_MOTION_OFF);
    wui_tk_imm_set_current(&imm);
    wui_tk_scene scene = {0};

    int frame = 0;
    for (int opening = 0; opening < 3; opening++) {
        bool open_flag = true;
        assert(test_dialog_reopen_frame(&imm, &scene, frame++, true, &open_flag));
        assert(test_dialog_reopen_frame(&imm, &scene, frame++, false, &open_flag));
        assert(wui_tk_dialog_is_open(WUI_TK_LIT("Reopen")));
        /* The caller closes the dialog, as a close button does. */
        open_flag = false;
        assert(!test_dialog_reopen_frame(&imm, &scene, frame++, false, &open_flag));
        assert(!wui_tk_dialog_is_open(WUI_TK_LIT("Reopen")));
        /* Frames without the dialog make the previous opening's stamps stale. */
        for (int idle = 0; idle < 3; idle++) {
            bool closed_flag = true;
            assert(!test_dialog_reopen_frame(&imm, &scene, frame++, false, &closed_flag));
        }
    }

    wui_tk_dialog_shutdown();
    wui_tk_scene_destroy(&scene);
    wui_tk_imm_set_current(NULL);
    wui_tk_imm_destroy(&imm);
    /* wui_tk_imm_init() created the shared font system; later tests start without it. */
    wui_tk_font_shared_system_destroy();
}

static void test_imm_v002_widgets_popups_dragdrop_zoom_and_dialog(void) {
    wui_tk_palette pal = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    wui_tk_metrics metrics = wui_tk_metrics_default(1.0f);
    wui_tk_imm_ctx imm = {0};
    assert(wui_tk_imm_init(&imm, &pal, &metrics) == WUI_TK_OK);
    wui_tk_imm_set_display_size(&imm, wui_tk_vec2f_make(900.0f, 600.0f), 1.0f);
    wui_tk_imm_set_motion_preset(&imm, WUI_TK_MOTION_OFF);
    wui_tk_imm_set_current(&imm);

    wui_tk_scene scene = {0};
    wui_tk_zoom_scroll_state zoom_st = {0};
    double view_start = 0.0;
    double view_end = 1000.0;
    bool fit_req = false;
    deferred_counter deferred = { 0 };
    bool escape_blocked = false;
    bool combo_open = false;

    size_t text_cap = 16u;
    char *text_data = (char *)calloc(1u, text_cap);
    assert(text_data != NULL);
    wui_tk_imm_text_buf tbuf = { text_data, 0u, text_cap, NULL, grow_c_text_buf };

    wui_tk_imm_open_popup(&imm, WUI_TK_LIT("##ctx_menu"), wui_tk_vec2f_make(40.0f, 40.0f), true);

    for (int f = 0; f < 8; f++) {
        wui_tk_imm_input inp = {0};
        wui_tk_imm_key_event keys[1] = { {0} };
        inp.dt_seconds = 1.0f / 60.0f;
        inp.now_ms = (uint32_t)(1000 + f * 16);
        if (f == 1) {
            /* Drag right circle handle of zoom_scrollbar inward using exact handle radius 5.44 + 3.0. */
            inp.mouse_pos = wui_tk_vec2f_make(500.0f - (5.44f + 3.0f), 58.0f);
            inp.mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
            inp.mouse_clicked[WUI_TK_MOUSE_LEFT] = 1u;
        } else if (f == 2) {
            inp.mouse_pos = wui_tk_vec2f_make(500.0f - (5.44f + 3.0f) - 100.0f, 58.0f);
            inp.mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
        } else if (f == 3) {
            inp.mouse_pos = wui_tk_vec2f_make(500.0f - (5.44f + 3.0f) - 100.0f, 58.0f);
            inp.mouse_released[WUI_TK_MOUSE_LEFT] = 1u;
        } else if (f == 4) {
            inp.text_input = WUI_TK_LIT("Line1\nLine2_longer_than_initial_16b_buffer");
        } else if (f == 5) {
            wui_tk_dialog_open(WUI_TK_LIT("SettingsModal"));
        } else if (f == 7) {
            keys[0].keycode = WUI_TK_KEY_ESCAPE;
            inp.keys_pressed = keys;
            inp.keys_pressed_count = 1u;
        }

        assert(wui_tk_imm_begin_frame(
            &imm, &scene, wui_tk_rect2f_make(0.0f, 0.0f, 900.0f, 600.0f), &inp) == WUI_TK_OK);
        wui_tk_slice *ps = wui_tk_imm_begin_named_slice(
            &imm, WUI_TK_LIT("##MainSlice"), wui_tk_rect2f_make(0.0f, 0.0f, 900.0f, 600.0f), true);
        assert(ps != NULL);

        (void)wui_tk_imm_zoom_scrollbar(
            &imm, WUI_TK_LIT("##Zoom"), wui_tk_rect2f_make(100.0f, 50.0f, 400.0f, 16.0f),
            1000.0, 10.0, &view_start, &view_end, &zoom_st, &fit_req);

        /* Focus multiline input cleanly on frame 3 via request_focus_next_item. */
        if (f == 3) {
            wui_tk_imm_request_focus_next_item(&imm);
        }
        (void)wui_tk_imm_input_text_multiline(
            &imm, WUI_TK_LIT("##Notes"), wui_tk_vec2f_make(240.0f, 70.0f),
            WUI_TK_INPUT_MULTILINE, &tbuf);

        combo_open = wui_tk_imm_begin_labeled_combo(
            &imm, WUI_TK_LIT("##Preset"), WUI_TK_LIT("Preset##HiddenId"), WUI_TK_LIT("Dark"));
        if (combo_open) {
            (void)wui_tk_imm_selectable(&imm, WUI_TK_LIT("Dark"), true, wui_tk_vec2f_make(0.0f, 0.0f));
            wui_tk_imm_end_combo(&imm);
        }

        if (wui_tk_imm_begin_child(&imm, WUI_TK_LIT("##ScrollChild"), wui_tk_vec2f_make(200.0f, 60.0f), true, true)) {
            wui_tk_imm_text_unformatted(&imm, WUI_TK_LIT("Scrollable content"));
            wui_tk_imm_end_child(&imm);
        }

        /* Cross-slice drag-and-drop payload smoke check. */
        const char payload_bytes[] = "clip-7";
        wui_tk_imm_begin_drag_drop_payload(
            &imm, WUI_TK_LIT("AE_CLIP"), payload_bytes, sizeof(payload_bytes), WUI_TK_LIT("Clip 7"), 101u);
        assert(wui_tk_imm_get_drag_drop_payload(&imm) != NULL);

        if (wui_tk_imm_begin_popup(&imm, WUI_TK_LIT("##ctx_menu"), wui_tk_vec2f_make(120.0f, 40.0f))) {
            assert(wui_tk_imm_popup_depth(&imm) >= 1);
            (void)wui_tk_imm_menu_item(&imm, WUI_TK_LIT("Split"), WUI_TK_LIT("Ctrl+K"), false, true);
            if (f == 0) {
                wui_tk_imm_close_current_popup(&imm);
            }
            wui_tk_imm_end_popup(&imm);
        }

        /* Defer callback on frame 0 and execute cleanly in end_frame. */
        if (f == 0) {
            wui_tk_imm_defer_action(&imm, on_deferred_increment, &deferred);
        }

        wui_tk_dialog_options dopt = wui_tk_dialog_options_default();
        dopt.escape_handled = test_dialog_escape_block;
        dopt.escape_userdata = &escape_blocked;
        bool open_flag = true;
        if (wui_tk_dialog_begin(&imm, WUI_TK_LIT("SettingsModal"), WUI_TK_LIT("Settings"), &dopt, &open_flag)) {
            wui_tk_imm_text_unformatted(&imm, WUI_TK_LIT("Modal body"));
            wui_tk_dialog_end(&imm);
        }

        assert(wui_tk_imm_end_slice(&imm) == WUI_TK_OK);
        assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);
    }

    assert(deferred.count == 1);
    assert(fabs(view_start) < 1e-6 && view_end < 800.0 && view_end > 650.0);
    assert(tbuf.len > 16u);
    assert(strstr(tbuf.data, "Line2") != NULL);
    /* Escape on frame 7 closes modal dialog in-window card mode. */
    assert(!wui_tk_dialog_is_open(WUI_TK_LIT("SettingsModal")));

    wui_tk_dialog_shutdown();
    free(tbuf.data);
    wui_tk_scene_destroy(&scene);
    wui_tk_imm_set_current(NULL);
    wui_tk_imm_destroy(&imm);
    /* wui_tk_imm_init() created the shared font system; later tests start without it. */
    wui_tk_font_shared_system_destroy();
}

static void test_host_sdl3_pacer_and_yasl_stub(void) {
    wui_tk_resize_pacer pacer = {0};
    uint64_t period = 16666666ull;
    wui_tk_resize_timing timing = {0};
    timing.presented_ns = 1000000000ull;
    timing.period_ns = period;
    assert(wui_tk_resize_timing_is_fresh(timing, 1020000000ull));
    assert(!wui_tk_resize_timing_is_fresh(timing, 1400000000ull));
    assert(wui_tk_resize_pacer_has_budget(&pacer, period));
    assert(wui_tk_resize_pacer_can_schedule(&pacer));

    uint64_t target = 0u;
    assert(!wui_tk_resize_pacer_begin_frame(&pacer, 1005000000ull, &target));
    wui_tk_resize_pacer_record_cost(&pacer, 1000000ull);
    wui_tk_resize_pacer_update(&pacer, 1006000000ull, timing, true, true);
    wui_tk_resize_pacer_begin_frame(&pacer, 1007000000ull, &target);
    wui_tk_resize_pacer_update(&pacer, 1008000000ull, timing, true, true);
    assert(wui_tk_resize_pacer_wait_ms(&pacer, 1008000000ull) >= 0);

    /* Three missed refreshes exhaust probe cutoff attempts cleanly. */
    for (int i = 0; i < 4; i++) {
        wui_tk_resize_pacer_note_missed_refresh(&pacer);
    }
    assert(!wui_tk_resize_pacer_can_schedule(&pacer));
    wui_tk_resize_pacer_reset(&pacer);
    assert(wui_tk_resize_pacer_can_schedule(&pacer));

    assert(!wui_tk_host_sdl3_consume_wake_event(NULL));

}

static void test_v002_css_fkeys_scroll_text_and_slice_meta(void) {
    /* 1. CSS named X11 gray colors */
    static const struct {
        const char *name;
        uint8_t r;
        uint8_t g;
        uint8_t b;
    } grays[] = {
        { "darkgray", 169u, 169u, 169u },
        { "darkgrey", 169u, 169u, 169u },
        { "dimgray", 105u, 105u, 105u },
        { "dimgrey", 105u, 105u, 105u },
        { "lightgray", 211u, 211u, 211u },
        { "lightgrey", 211u, 211u, 211u },
        { "silver", 192u, 192u, 192u }
    };
    for (size_t i = 0u; i < sizeof(grays) / sizeof(grays[0]); i++) {
        wui_tk_color c = {0};
        assert(wui_tk_css_parse_color(wui_tk_cstr(grays[i].name), &c));
        assert(c.r == grays[i].r && c.g == grays[i].g && c.b == grays[i].b && c.a == 255u);
    }

    /* 2. Script key f1..f12 + modifier combo */
    wui_tk_script ks = {0};
    wui_tk_str kerr = {0};
    assert(wui_tk_script_parse(
        WUI_TK_LIT("key f1\nkey F5\nkey Shift+f12\nkey Ctrl+F10\n"),
        &ks, &kerr) == WUI_TK_OK);
    assert(ks.count == 4u);
    assert(ks.commands[0].keycode == WUI_TK_KEY_F1 && ks.commands[0].mods == WUI_TK_MOD_NONE);
    assert(ks.commands[1].keycode == WUI_TK_KEY_F5 && ks.commands[1].mods == WUI_TK_MOD_NONE);
    assert(ks.commands[2].keycode == WUI_TK_KEY_F12 && ks.commands[2].mods == WUI_TK_MOD_SHIFT);
    assert(ks.commands[3].keycode == WUI_TK_KEY_F10 && ks.commands[3].mods == WUI_TK_MOD_CTRL);
    wui_tk_script_destroy(&ks);

    /* 3. Scroll state, text field state, and cached slice global_xform_base metadata */
    wui_tk_palette pal = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    wui_tk_metrics metrics = wui_tk_metrics_default(1.0f);
    wui_tk_imm_ctx imm = {0};
    assert(wui_tk_imm_init(&imm, &pal, &metrics) == WUI_TK_OK);
    settle_shared_font_scan();
    wui_tk_imm_set_display_size(&imm, wui_tk_vec2f_make(800.0f, 600.0f), 1.0f);
    wui_tk_imm_set_motion_preset(&imm, WUI_TK_MOTION_SNAPPY);

    wui_tk_scene scene = {0};
    char text_buf[64] = "hello";
    wui_tk_imm_text_buf tbuf = { text_buf, 5u, sizeof(text_buf), NULL, NULL };
    wui_tk_id fld_id = 0u;
    wui_tk_id child_id = 0u;

    for (int f = 0; f < 3; f++) {
        wui_tk_imm_input inp = {0};
        inp.dt_seconds = 1.0f / 60.0f;
        inp.now_ms = (uint32_t)(100 + f * 16);
        if (f == 1) {
            /* Set text caret & blink before rendering text input on Frame 1. */
            wui_tk_imm_set_focused_field_id(&imm, fld_id);
            wui_tk_imm_text_field_info tinfo = {0};
            tinfo.cursor_byte = 5u;
            tinfo.selection_anchor_byte = 5u;
            tinfo.last_blink_reset_ms = 555u;
            tinfo.initialized = 1u;
            assert(wui_tk_imm_set_text_field_state(&imm, fld_id, &tinfo));
            wui_tk_imm_text_field_info readback = {0};
            assert(wui_tk_imm_get_text_field_state(&imm, fld_id, &readback));
            assert(readback.last_blink_reset_ms == 555u);
            inp.text_input = WUI_TK_LIT("!");
        } else if (f == 2) {
            wui_tk_imm_scroll_state sstate = {0};
            assert(wui_tk_imm_get_scroll_state(&imm, child_id, &sstate));
            wui_tk_spring_set_target(&sstate.scroll_y, 75.0f);
            assert(wui_tk_imm_set_scroll_state(&imm, child_id, &sstate));
            assert(wui_tk_imm_needs_animation_frame(&imm));
            wui_tk_spring_snap(&sstate.scroll_x, 0.0f);
            wui_tk_spring_snap(&sstate.scroll_y, 0.0f);
            assert(wui_tk_imm_set_scroll_state(&imm, child_id, &sstate));
        }

        assert(wui_tk_imm_begin_frame(
            &imm, &scene, wui_tk_rect2f_make(0.0f, 0.0f, 800.0f, 600.0f), &inp) == WUI_TK_OK);

        /* Earlier dynamic slice adds 2 transforms on Frame 0..1, then 3 transforms on Frame 2. */
        assert(wui_tk_imm_begin_named_slice(
            &imm, WUI_TK_LIT("workspace.tools"), wui_tk_rect2f_make(0.0f, 0.0f, 200.0f, 600.0f), true) != NULL);
        int extra = (f == 2) ? 3 : 2;
        for (int k = 0; k < extra; k++) {
            (void)wui_tk_imm_push_transform(&imm, wui_tk_xform_translate((float)(k + 1) * 10.0f, 0.0f));
            (void)wui_tk_imm_add_solid_rect(
                &imm, wui_tk_rect2f_make(10.0f, 10.0f, 20.0f, 20.0f),
                pal.surface, 0.0f, pal.border, 0.0f, WUI_TK_CORNER_ALL);
            wui_tk_imm_pop_transform(&imm);
        }
        assert(wui_tk_imm_end_slice(&imm) == WUI_TK_OK);

        /* Timeline slice builds on Frame 0 and stays cached (force_rebuild == false) on Frames 1..2. */
        wui_tk_slice *tl = wui_tk_imm_begin_named_slice(
            &imm, WUI_TK_LIT("workspace.timeline"),
            wui_tk_rect2f_make(200.0f, 0.0f, 600.0f, 600.0f), f == 0);
        assert(tl != NULL);
        if (f > 0) {
            assert(tl->dirty == 0u);
        } else {
            uint8_t local_slot = wui_tk_imm_push_transform(&imm, wui_tk_xform_translate(123.0f, 0.0f));
            assert(local_slot == 1u);
            (void)wui_tk_imm_add_playhead_cap(&imm, wui_tk_vec2f_make(0.0f, 10.0f), 10.0f, 12.0f, pal.accent);
            wui_tk_imm_pop_transform(&imm);

            fld_id = wui_tk_imm_resolve_id(&imm, WUI_TK_LIT("##Name"));
            child_id = wui_tk_imm_resolve_id(&imm, WUI_TK_LIT("##ChildList"));
        }
        if (f == 1) {
            (void)wui_tk_imm_end_slice(&imm);
            assert(wui_tk_imm_begin_named_slice(
                &imm, WUI_TK_LIT("workspace.editor"),
                wui_tk_rect2f_make(200.0f, 0.0f, 300.0f, 100.0f), true) != NULL);
            wui_tk_imm_input_desc idesc = {0};
            (void)wui_tk_imm_input_text(&imm, WUI_TK_LIT("##Name"), &idesc, &tbuf);
            if (wui_tk_imm_begin_child(&imm, WUI_TK_LIT("##ChildList"), wui_tk_vec2f_make(200.0f, 40.0f), false, true)) {
                wui_tk_imm_dummy(&imm, wui_tk_vec2f_make(50.0f, 200.0f));
                wui_tk_imm_end_child(&imm);
            }
            assert(wui_tk_imm_end_slice(&imm) == WUI_TK_OK);
        } else {
            assert(wui_tk_imm_end_slice(&imm) == WUI_TK_OK);
        }

        assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);

        const wui_tk_slice *found_tl = wui_tk_imm_find_slice(&imm, WUI_TK_LIT("workspace.timeline"));
        assert(found_tl != NULL);
        wui_tk_imm_slice_meta meta = {0};
        assert(wui_tk_imm_slice_info(&imm, found_tl, &meta));
        assert(wui_tk_str_eq(meta.name, WUI_TK_LIT("workspace.timeline")));
        uint32_t expected_base = (f == 2) ? 4u : 3u;
        assert(meta.global_xform_base == expected_base);
        assert(meta.global_xform_base < scene.xform_count);
        assert(fabsf(scene.xforms[meta.global_xform_base].dx - 123.0f) < 1e-3f);
    }

    assert(strcmp(text_buf, "hello!") == 0);
    wui_tk_imm_text_field_info got_t = {0};
    assert(wui_tk_imm_get_text_field_state(&imm, fld_id, &got_t));
    assert(got_t.cursor_byte == 6u);
    assert(got_t.last_blink_reset_ms == 116u);

    wui_tk_imm_scroll_state got_s = {0};
    assert(wui_tk_imm_get_scroll_state(&imm, child_id, &got_s));
    assert(fabsf(got_s.scroll_y.position) < 1e-4f);
    assert(fabsf(got_s.scroll_x.position) < 1e-4f);

    wui_tk_scene_destroy(&scene);
    wui_tk_imm_destroy(&imm);
    /* wui_tk_imm_init() created the shared font system; later tests start without it. */
    wui_tk_font_shared_system_destroy();
}

static void test_popup_opening_click_persistence(void) {
    wui_tk_palette pal = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    wui_tk_metrics metrics = wui_tk_metrics_default(1.0f);
    wui_tk_imm_ctx imm = {0};
    assert(wui_tk_imm_init(&imm, &pal, &metrics) == WUI_TK_OK);
    wui_tk_imm_set_display_size(&imm, wui_tk_vec2f_make(800.0f, 600.0f), 1.0f);

    wui_tk_scene scene = {0};
    wui_tk_vec2f sub_pos = wui_tk_vec2f_make(0.0f, 0.0f);

    /* Frames:
     * 0: seed hit rects for File (100..160, 10..36) and Edit (170..230, 10..36).
     * 1: left-click (131, 23) opens popup "menu.file" at (131, 46); popup must survive end_frame.
     * 2: idle frame confirms "menu.file" remains open.
     * 3: click inside "menu.file" item opens submenu "menu.file.sub"; both must survive end_frame.
     * 4: click Edit title button at (200, 23) replaces open stack with "menu.edit" at (200, 46).
     * 5: outside click at (600, 500) dismisses "menu.edit". */
    for (int f = 0; f < 6; f++) {
        wui_tk_imm_input inp = {0};
        inp.dt_seconds = 1.0f / 60.0f;
        inp.now_ms = (uint32_t)(100 + f * 16);
        if (f == 1) {
            inp.mouse_pos = wui_tk_vec2f_make(131.0f, 23.0f);
            inp.mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
            inp.mouse_clicked[WUI_TK_MOUSE_LEFT] = 1u;
        } else if (f == 2) {
            inp.mouse_pos = wui_tk_vec2f_make(131.0f, 23.0f);
        } else if (f == 3) {
            inp.mouse_pos = sub_pos;
            inp.mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
            inp.mouse_clicked[WUI_TK_MOUSE_LEFT] = 1u;
        } else if (f == 4) {
            inp.mouse_pos = wui_tk_vec2f_make(200.0f, 23.0f);
            inp.mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
            inp.mouse_clicked[WUI_TK_MOUSE_LEFT] = 1u;
        } else if (f == 5) {
            inp.mouse_pos = wui_tk_vec2f_make(600.0f, 500.0f);
            inp.mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
            inp.mouse_clicked[WUI_TK_MOUSE_LEFT] = 1u;
        }

        assert(wui_tk_imm_begin_frame(
            &imm, &scene, wui_tk_rect2f_make(0.0f, 0.0f, 800.0f, 600.0f), &inp) == WUI_TK_OK);
        assert(wui_tk_imm_begin_named_slice(
            &imm, WUI_TK_LIT("titlebar"), wui_tk_rect2f_make(0.0f, 0.0f, 800.0f, 46.0f), true) != NULL);

        wui_tk_id file_btn = wui_tk_imm_resolve_id(&imm, WUI_TK_LIT("##title.file"));
        wui_tk_imm_submit_item(&imm, wui_tk_rect2f_make(100.0f, 10.0f, 60.0f, 26.0f), file_btn, WUI_TK_CURSOR_HAND);
        if (wui_tk_imm_is_item_clicked(&imm, WUI_TK_MOUSE_LEFT)) {
            wui_tk_imm_open_popup(&imm, WUI_TK_LIT("menu.file"), wui_tk_vec2f_make(131.0f, 46.0f), true);
        }

        wui_tk_id edit_btn = wui_tk_imm_resolve_id(&imm, WUI_TK_LIT("##title.edit"));
        wui_tk_imm_submit_item(&imm, wui_tk_rect2f_make(170.0f, 10.0f, 60.0f, 26.0f), edit_btn, WUI_TK_CURSOR_HAND);
        if (wui_tk_imm_is_item_clicked(&imm, WUI_TK_MOUSE_LEFT)) {
            wui_tk_imm_open_popup(&imm, WUI_TK_LIT("menu.edit"), wui_tk_vec2f_make(200.0f, 46.0f), true);
        }

        if (wui_tk_imm_begin_menu_popup(&imm, WUI_TK_LIT("menu.file"))) {
            bool sub_clicked = wui_tk_imm_selectable(
                &imm, WUI_TK_LIT("Recent >"), false, wui_tk_vec2f_make(0.0f, 0.0f));
            wui_tk_rect2f r = wui_tk_imm_last_item_rect(&imm);
            sub_pos = wui_tk_vec2f_make(r.x + r.width * 0.5f, r.y + r.height * 0.5f);
            if (sub_clicked) {
                wui_tk_imm_open_popup(
                    &imm, WUI_TK_LIT("menu.file.sub"),
                    wui_tk_vec2f_make(r.x + r.width + 2.0f, r.y), true);
            }
            if (wui_tk_imm_begin_menu_popup(&imm, WUI_TK_LIT("menu.file.sub"))) {
                (void)wui_tk_imm_menu_item(&imm, WUI_TK_LIT("Demo"), WUI_TK_LIT(""), false, true);
                wui_tk_imm_end_menu_popup(&imm);
            }
            wui_tk_imm_end_menu_popup(&imm);
        }
        if (wui_tk_imm_begin_menu_popup(&imm, WUI_TK_LIT("menu.edit"))) {
            (void)wui_tk_imm_menu_item(&imm, WUI_TK_LIT("Undo"), WUI_TK_LIT("Ctrl+Z"), false, true);
            wui_tk_imm_end_menu_popup(&imm);
        }

        assert(wui_tk_imm_end_slice(&imm) == WUI_TK_OK);
        assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);

        if (f == 1 || f == 2) {
            assert(wui_tk_imm_is_popup_open(&imm, WUI_TK_LIT("menu.file")));
            assert(wui_tk_imm_popup_depth(&imm) == 1);
        } else if (f == 3) {
            assert(wui_tk_imm_is_popup_open(&imm, WUI_TK_LIT("menu.file")));
            assert(wui_tk_imm_is_popup_open(&imm, WUI_TK_LIT("menu.file.sub")));
            assert(wui_tk_imm_popup_depth(&imm) == 2);
        } else if (f == 4) {
            assert(!wui_tk_imm_is_popup_open(&imm, WUI_TK_LIT("menu.file")));
            assert(wui_tk_imm_is_popup_open(&imm, WUI_TK_LIT("menu.edit")));
            assert(wui_tk_imm_popup_depth(&imm) == 1);
        } else if (f == 5) {
            assert(wui_tk_imm_popup_depth(&imm) == 0);
        }
    }

    wui_tk_scene_destroy(&scene);
    wui_tk_imm_destroy(&imm);
    /* wui_tk_imm_init() created the shared font system; later tests start without it. */
    wui_tk_font_shared_system_destroy();
}

static void test_text_field_focus_and_deactivation_lifecycle(void) {
    wui_tk_palette pal = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    wui_tk_imm_ctx imm = {0};
    wui_tk_scene scene = {0};
    assert(wui_tk_imm_init(&imm, &pal, NULL) == WUI_TK_OK);
    wui_tk_rect2f vp = wui_tk_rect2f_make(0.0f, 0.0f, 640.0f, 360.0f);

    char storage[64] = "Title";
    wui_tk_imm_text_buf tbuf = { storage, strlen(storage), sizeof(storage), NULL, NULL };
    wui_tk_rect2f input_rect = {0};
    wui_tk_rect2f btn_rect = {0};

    /* Frame 1: seed geometry. */
    wui_tk_imm_input in = {0};
    in.now_ms = 100u;
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, NULL, vp) == WUI_TK_OK);
    (void)wui_tk_imm_input_text(&imm, WUI_TK_LIT("##TitleText"), NULL, &tbuf);
    input_rect = wui_tk_imm_last_item_rect(&imm);
    (void)wui_tk_imm_button(&imm, WUI_TK_LIT("OtherBtn"), wui_tk_vec2f_make(0.0f, 0.0f));
    btn_rect = wui_tk_imm_last_item_rect(&imm);
    assert(wui_tk_imm_end_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);

    /* Case A: clicking a different widget clears focused_field_id, fires deactivated-after-edit,
       and drops wants_keyboard_capture after unmounting the input field. */
    in = (wui_tk_imm_input){0};
    in.now_ms = 120u;
    in.mouse_pos = wui_tk_vec2f_make(input_rect.x + 8.0f, input_rect.y + 8.0f);
    in.mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
    in.mouse_clicked[WUI_TK_MOUSE_LEFT] = 1u;
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, NULL, vp) == WUI_TK_OK);
    (void)wui_tk_imm_input_text(&imm, WUI_TK_LIT("##TitleText"), NULL, &tbuf);
    assert(wui_tk_imm_is_item_active(&imm));
    (void)wui_tk_imm_button(&imm, WUI_TK_LIT("OtherBtn"), wui_tk_vec2f_make(0.0f, 0.0f));
    assert(wui_tk_imm_end_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_wants_keyboard_capture(&imm));

    /* Edit text while focused. */
    in = (wui_tk_imm_input){0};
    in.now_ms = 140u;
    in.mouse_pos = wui_tk_vec2f_make(input_rect.x + 8.0f, input_rect.y + 8.0f);
    in.text_input = WUI_TK_LIT("!");
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, NULL, vp) == WUI_TK_OK);
    assert(wui_tk_imm_input_text(&imm, WUI_TK_LIT("##TitleText"), NULL, &tbuf));
    assert(wui_tk_imm_is_item_active(&imm));
    assert(!wui_tk_imm_is_item_deactivated(&imm));
    (void)wui_tk_imm_button(&imm, WUI_TK_LIT("OtherBtn"), wui_tk_vec2f_make(0.0f, 0.0f));
    assert(wui_tk_imm_end_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);

    /* Keep drawing input on deactivation frame first to verify IsItemDeactivatedAfterEdit. */
    in = (wui_tk_imm_input){0};
    in.now_ms = 160u;
    in.mouse_pos = wui_tk_vec2f_make(btn_rect.x + 8.0f, btn_rect.y + 8.0f);
    in.mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
    in.mouse_clicked[WUI_TK_MOUSE_LEFT] = 1u;
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_focused_field_id(&imm) == 0u);
    assert(wui_tk_imm_begin_slice(&imm, NULL, vp) == WUI_TK_OK);
    (void)wui_tk_imm_input_text(&imm, WUI_TK_LIT("##TitleText"), NULL, &tbuf);
    assert(!wui_tk_imm_is_item_active(&imm));
    assert(wui_tk_imm_is_item_deactivated(&imm));
    assert(wui_tk_imm_is_item_deactivated_after_edit(&imm));
    bool btn_clicked = wui_tk_imm_button(&imm, WUI_TK_LIT("OtherBtn"), wui_tk_vec2f_make(0.0f, 0.0f));
    assert(btn_clicked);
    (void)btn_clicked;
    assert(wui_tk_imm_end_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);

    /* Next idle frame: input unmounts, wants_keyboard_capture is false. */
    in = (wui_tk_imm_input){0};
    in.now_ms = 180u;
    in.mouse_pos = wui_tk_vec2f_make(btn_rect.x + 8.0f, btn_rect.y + 8.0f);
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, NULL, vp) == WUI_TK_OK);
    (void)wui_tk_imm_button(&imm, WUI_TK_LIT("OtherBtn"), wui_tk_vec2f_make(0.0f, 0.0f));
    assert(!wui_tk_imm_wants_keyboard_capture(&imm));
    assert(wui_tk_imm_end_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);

    /* Case B: re-mount input for 1 frame, focus on click, unmount on click of another button without redrawing input. */
    in = (wui_tk_imm_input){0};
    in.now_ms = 190u;
    in.mouse_pos = wui_tk_vec2f_make(input_rect.x + 8.0f, input_rect.y + 8.0f);
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, NULL, vp) == WUI_TK_OK);
    (void)wui_tk_imm_input_text(&imm, WUI_TK_LIT("##TitleText"), NULL, &tbuf);
    (void)wui_tk_imm_button(&imm, WUI_TK_LIT("OtherBtn"), wui_tk_vec2f_make(0.0f, 0.0f));
    assert(wui_tk_imm_end_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);

    in = (wui_tk_imm_input){0};
    in.now_ms = 200u;
    in.mouse_pos = wui_tk_vec2f_make(input_rect.x + 8.0f, input_rect.y + 8.0f);
    in.mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
    in.mouse_clicked[WUI_TK_MOUSE_LEFT] = 1u;
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, NULL, vp) == WUI_TK_OK);
    (void)wui_tk_imm_input_text(&imm, WUI_TK_LIT("##TitleText"), NULL, &tbuf);
    (void)wui_tk_imm_button(&imm, WUI_TK_LIT("OtherBtn"), wui_tk_vec2f_make(0.0f, 0.0f));
    assert(wui_tk_imm_end_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_focused_field_id(&imm) != 0u);

    in = (wui_tk_imm_input){0};
    in.now_ms = 220u;
    in.mouse_pos = wui_tk_vec2f_make(btn_rect.x + 8.0f, btn_rect.y + 8.0f);
    in.mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
    in.mouse_clicked[WUI_TK_MOUSE_LEFT] = 1u;
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_focused_field_id(&imm) == 0u);
    assert(wui_tk_imm_begin_slice(&imm, NULL, vp) == WUI_TK_OK);
    assert(wui_tk_imm_button(&imm, WUI_TK_LIT("OtherBtn"), wui_tk_vec2f_make(0.0f, 0.0f)));
    assert(wui_tk_imm_end_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);

    in = (wui_tk_imm_input){0};
    in.now_ms = 240u;
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, NULL, vp) == WUI_TK_OK);
    assert(!wui_tk_imm_wants_keyboard_capture(&imm));
    assert(wui_tk_imm_end_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);

    /* Case C: Escape inside focused input field deactivates item while keeping keyboard capture
       true for that frame, then drops keyboard capture on the next frame. */
    in = (wui_tk_imm_input){0};
    in.now_ms = 250u;
    in.mouse_pos = wui_tk_vec2f_make(input_rect.x + 8.0f, input_rect.y + 8.0f);
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, NULL, vp) == WUI_TK_OK);
    (void)wui_tk_imm_input_text(&imm, WUI_TK_LIT("##TitleText"), NULL, &tbuf);
    assert(wui_tk_imm_end_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);

    in = (wui_tk_imm_input){0};
    in.now_ms = 260u;
    in.mouse_pos = wui_tk_vec2f_make(input_rect.x + 8.0f, input_rect.y + 8.0f);
    in.mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
    in.mouse_clicked[WUI_TK_MOUSE_LEFT] = 1u;
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, NULL, vp) == WUI_TK_OK);
    (void)wui_tk_imm_input_text(&imm, WUI_TK_LIT("##TitleText"), NULL, &tbuf);
    assert(wui_tk_imm_end_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_focused_field_id(&imm) != 0u);

    wui_tk_imm_key_event esc_ev = { .keycode = WUI_TK_KEY_ESCAPE, .repeat = false };
    in = (wui_tk_imm_input){0};
    in.now_ms = 280u;
    in.keys_pressed = &esc_ev;
    in.keys_pressed_count = 1u;
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, NULL, vp) == WUI_TK_OK);
    (void)wui_tk_imm_input_text(&imm, WUI_TK_LIT("##TitleText"), NULL, &tbuf);
    assert(!wui_tk_imm_is_item_active(&imm));
    assert(wui_tk_imm_is_item_deactivated(&imm));
    assert(wui_tk_imm_wants_keyboard_capture(&imm));
    assert(wui_tk_imm_end_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);

    in = (wui_tk_imm_input){0};
    in.now_ms = 300u;
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, NULL, vp) == WUI_TK_OK);
    assert(!wui_tk_imm_wants_keyboard_capture(&imm));
    assert(wui_tk_imm_end_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);

    wui_tk_scene_destroy(&scene);
    wui_tk_imm_destroy(&imm);
    /* wui_tk_imm_init() created the shared font system; later tests start without it. */
    wui_tk_font_shared_system_destroy();
}

static void test_collapsible_reset_icon_and_segmented_pill_regressions(void) {
    const char *ttf = inter_regular_path();
    assert(ttf != NULL);

    wui_tk_font_system *fonts = empty_shared_fonts();
    assert(wui_tk_font_add_file(fonts, WUI_TK_FONT_REGULAR, wui_tk_cstr(ttf), NULL, NULL) == WUI_TK_OK);
    const char *bold_ttf = inter_bold_path();
    if (bold_ttf != NULL) {
        assert(wui_tk_font_add_file(fonts, WUI_TK_FONT_BOLD, wui_tk_cstr(bold_ttf), NULL, NULL) == WUI_TK_OK);
    }

    wui_tk_imm_ctx imm = {0};
    wui_tk_scene scene = {0};
    wui_tk_rect2f vp = wui_tk_rect2f_make(0.0f, 0.0f, 400.0f, 300.0f);
    wui_tk_imm_input in = {0};
    in.now_ms = 100u;

    /* 1. Collapsible section reset button must emit only the 3-byte rotate-ccw icon. */
    wui_tk_slice sec_slice = {0};
    bool open = true;
    bool reset_clicked = false;
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, &sec_slice, vp) == WUI_TK_OK);
    (void)wui_tk_imm_collapsible_section(
        &imm, WUI_TK_LIT("##Opacity"), WUI_TK_LIT("Opacity"),
        &open, &reset_clicked, WUI_TK_LIT("Reset opacity"));
    assert(wui_tk_imm_commit_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);

    bool saw_title = false;
    bool saw_reset_icon = false;
    const size_t expected_icon_len = strlen(WUI_TK_ICON_ROTATE_CCW);
    for (uint32_t i = 0u; i < sec_slice.op_count; i++) {
        const wui_tk_scene_op *op = &sec_slice.ops[i];
        if (op->kind != WUI_TK_OP_TEXT_RUN) {
            continue;
        }
        assert(op->data_offset + op->data_count <= sec_slice.text_len);
        const char *txt = sec_slice.text_buf + op->data_offset;
        if (op->data_count == 7u && memcmp(txt, "Opacity", 7u) == 0) {
            saw_title = true;
            continue;
        }
        assert(op->data_count == expected_icon_len);
        assert(memcmp(txt, WUI_TK_ICON_ROTATE_CCW, expected_icon_len) == 0);
        saw_reset_icon = true;
    }
    assert(saw_title);
    assert(saw_reset_icon);

    /* 2. Segmented control active pill must reserve its own slot and preserve segment 0 glyphs. */
    wui_tk_slice seg_slice = {0};
    const wui_tk_str labels[3] = { WUI_TK_LIT("A"), WUI_TK_LIT("B"), WUI_TK_LIT("C") };
    int32_t selected = 0;
    in.now_ms = 116u;
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, &seg_slice, vp) == WUI_TK_OK);
    (void)wui_tk_imm_segmented_control(
        &imm, WUI_TK_LIT("##SplitRegion"), labels, 3u, &selected, 240.0f, NULL);
    assert(wui_tk_imm_commit_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);

    assert(seg_slice.glyph_audit_count == 3u);
    uint32_t first_glyph_idx = seg_slice.instance_count;
    for (uint32_t i = 0u; i < seg_slice.glyph_audit_count; i++) {
        uint32_t idx = seg_slice.glyph_audits[i].instance_index;
        assert(idx < seg_slice.instance_count);
        assert(wui_tk_unpack_primitive_kind(seg_slice.instances[idx].kind_and_corners) == WUI_TK_PRIM_GLYPH);
        if (idx < first_glyph_idx) {
            first_glyph_idx = idx;
        }
    }
    uint32_t rects_before_glyphs = 0u;
    for (uint32_t i = 0u; i < first_glyph_idx; i++) {
        if (wui_tk_unpack_primitive_kind(seg_slice.instances[i].kind_and_corners) == WUI_TK_PRIM_SOLID_RECT &&
            seg_slice.instances[i].width > 0.0f && seg_slice.instances[i].height > 0.0f &&
            seg_slice.instances[i].fill_to.a > 0u) {
            rects_before_glyphs++;
        }
    }
    /* Both the outer track and the active pill must sit underneath the segment labels. */
    assert(rects_before_glyphs >= 2u);

    wui_tk_slice_destroy(&sec_slice);
    wui_tk_slice_destroy(&seg_slice);
    wui_tk_scene_destroy(&scene);
    wui_tk_imm_destroy(&imm);
    wui_tk_font_shared_system_destroy();
}

static uint32_t count_glyph_instances(const wui_tk_instance *instances, uint32_t count) {
    uint32_t glyphs = 0u;
    for (uint32_t i = 0u; i < count; i++) {
        if (wui_tk_unpack_primitive_kind(instances[i].kind_and_corners) == WUI_TK_PRIM_GLYPH &&
            instances[i].width > 0.0f && instances[i].height > 0.0f) {
            glyphs++;
        }
    }
    return glyphs;
}

static uint32_t count_text_run_ops(const wui_tk_scene_op *ops, uint32_t count) {
    uint32_t runs = 0u;
    for (uint32_t i = 0u; i < count; i++) {
        if (ops[i].kind == WUI_TK_OP_TEXT_RUN) {
            runs++;
        }
    }
    return runs;
}

static bool glyph_instances_span_y(const wui_tk_instance *instances, uint32_t count, float min_span) {
    float min_y = 1e9f;
    float max_y = -1e9f;
    uint32_t seen = 0u;
    for (uint32_t i = 0u; i < count; i++) {
        if (wui_tk_unpack_primitive_kind(instances[i].kind_and_corners) != WUI_TK_PRIM_GLYPH ||
            instances[i].width <= 0.0f || instances[i].height <= 0.0f) {
            continue;
        }
        if (instances[i].y < min_y) {
            min_y = instances[i].y;
        }
        if (instances[i].y > max_y) {
            max_y = instances[i].y;
        }
        seen++;
    }
    return seen >= 2u && (max_y - min_y) >= min_span;
}

static void test_tooltip_and_input_text_emit_glyph_instances(void) {
    const char *ttf = inter_regular_path();
    assert(ttf != NULL);

    wui_tk_font_system *fonts = empty_shared_fonts();
    assert(wui_tk_font_add_file(fonts, WUI_TK_FONT_REGULAR, wui_tk_cstr(ttf), NULL, NULL) == WUI_TK_OK);
    const char *bold_ttf = inter_bold_path();
    if (bold_ttf != NULL) {
        assert(wui_tk_font_add_file(fonts, WUI_TK_FONT_BOLD, wui_tk_cstr(bold_ttf), NULL, NULL) == WUI_TK_OK);
    }

    wui_tk_palette pal = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    wui_tk_metrics metrics = wui_tk_metrics_default(1.0f);
    wui_tk_rect2f vp = wui_tk_rect2f_make(0.0f, 0.0f, 400.0f, 300.0f);

    wui_tk_slice tip_slice = {0};
    assert(wui_tk_slice_reset(&tip_slice, vp) == WUI_TK_OK);
    assert(wui_tk_paint_tooltip(
        &tip_slice, &pal, &metrics,
        wui_tk_rect2f_make(12.0f, 12.0f, 200.0f, 32.0f),
        WUI_TK_LIT("Reset opacity")) == WUI_TK_OK);
    assert(count_text_run_ops(tip_slice.ops, tip_slice.op_count) >= 1u);
    assert(count_glyph_instances(tip_slice.instances, tip_slice.instance_count) > 0u);

    assert(wui_tk_slice_reset(&tip_slice, vp) == WUI_TK_OK);
    assert(wui_tk_paint_tooltip(
        &tip_slice, &pal, &metrics,
        wui_tk_rect2f_make(12.0f, 12.0f, 110.0f, 80.0f),
        WUI_TK_LIT("Toggle snap alignment across timeline tracks")) == WUI_TK_OK);
    assert(count_text_run_ops(tip_slice.ops, tip_slice.op_count) >= 1u);
    assert(count_glyph_instances(tip_slice.instances, tip_slice.instance_count) > 0u);
    assert(glyph_instances_span_y(
        tip_slice.instances, tip_slice.instance_count, metrics.small_size * 0.75f));

    wui_tk_imm_ctx imm = {0};
    wui_tk_scene scene = {0};
    assert(wui_tk_imm_init(&imm, &pal, &metrics) == WUI_TK_OK);

    wui_tk_rect2f btn_rect = {0};
    wui_tk_imm_input in = {0};
    in.now_ms = 100u;
    in.mouse_pos = wui_tk_vec2f_make(-1000.0f, -1000.0f);
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, NULL, vp) == WUI_TK_OK);
    (void)wui_tk_imm_button(&imm, WUI_TK_LIT("Go"), wui_tk_vec2f_make(0.0f, 0.0f));
    btn_rect = wui_tk_imm_last_item_rect(&imm);
    wui_tk_imm_item_tooltip(&imm, WUI_TK_LIT("Run export job"));
    assert(wui_tk_imm_commit_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);
    uint32_t baseline_glyphs = count_glyph_instances(scene.instances, scene.instance_count);
    assert(baseline_glyphs > 0u);

    /* Hovering starts the 400 ms tooltip delay timer, so advance now_ms past the delay to commit the tooltip. */
    in = (wui_tk_imm_input){0};
    in.now_ms = 200u;
    in.mouse_pos = wui_tk_rect2f_center(btn_rect);
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, NULL, vp) == WUI_TK_OK);
    (void)wui_tk_imm_button(&imm, WUI_TK_LIT("Go"), wui_tk_vec2f_make(0.0f, 0.0f));
    wui_tk_imm_item_tooltip(&imm, WUI_TK_LIT("Run export job"));
    assert(wui_tk_imm_commit_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_has_pending_hover_delay(&imm));
    assert(count_glyph_instances(scene.instances, scene.instance_count) == baseline_glyphs);

    in.now_ms = 700u;
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, NULL, vp) == WUI_TK_OK);
    (void)wui_tk_imm_button(&imm, WUI_TK_LIT("Go"), wui_tk_vec2f_make(0.0f, 0.0f));
    wui_tk_imm_item_tooltip(&imm, WUI_TK_LIT("Run export job"));
    assert(wui_tk_imm_commit_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);
    assert(!wui_tk_imm_has_pending_hover_delay(&imm));
    assert(count_text_run_ops(scene.ops, scene.op_count) >= 2u);
    assert(count_glyph_instances(scene.instances, scene.instance_count) > baseline_glyphs);

    /* Hidden ## labels omit external widget labels so every glyph instance in the slice originates from the field contents. */
    wui_tk_slice input_slice = {0};
    char single_text[32] = "Hello";
    wui_tk_imm_text_buf single_buf = { single_text, strlen(single_text), sizeof(single_text), NULL, NULL };
    wui_tk_imm_input_desc single_desc = {0};
    in = (wui_tk_imm_input){0};
    in.now_ms = 800u;
    in.mouse_pos = wui_tk_vec2f_make(-1000.0f, -1000.0f);
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, &input_slice, vp) == WUI_TK_OK);
    (void)wui_tk_imm_input_text(&imm, WUI_TK_LIT("##SingleValue"), &single_desc, &single_buf);
    assert(wui_tk_imm_commit_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);
    assert(count_text_run_ops(input_slice.ops, input_slice.op_count) >= 1u);
    assert(count_glyph_instances(input_slice.instances, input_slice.instance_count) > 0u);
    assert(count_glyph_instances(scene.instances, scene.instance_count) > 0u);

    char empty_single[32] = "";
    wui_tk_imm_text_buf empty_single_buf = { empty_single, 0u, sizeof(empty_single), NULL, NULL };
    wui_tk_imm_input_desc hint_desc = {0};
    hint_desc.hint = WUI_TK_LIT("Search...");
    in.now_ms = 816u;
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, &input_slice, vp) == WUI_TK_OK);
    (void)wui_tk_imm_input_text(&imm, WUI_TK_LIT("##SingleHint"), &hint_desc, &empty_single_buf);
    assert(wui_tk_imm_commit_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);
    assert(count_text_run_ops(input_slice.ops, input_slice.op_count) >= 1u);
    assert(count_glyph_instances(input_slice.instances, input_slice.instance_count) > 0u);
    assert(count_glyph_instances(scene.instances, scene.instance_count) > 0u);

    wui_tk_slice multi_slice = {0};
    char multi_text[64] = "Line 1\nLine 2";
    wui_tk_imm_text_buf multi_buf = { multi_text, strlen(multi_text), sizeof(multi_text), NULL, NULL };
    in.now_ms = 832u;
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, &multi_slice, vp) == WUI_TK_OK);
    (void)wui_tk_imm_input_text_multiline(
        &imm, WUI_TK_LIT("##MultiValue"), wui_tk_vec2f_make(240.0f, 80.0f), WUI_TK_INPUT_NONE, &multi_buf);
    assert(wui_tk_imm_commit_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);
    assert(count_text_run_ops(multi_slice.ops, multi_slice.op_count) >= 1u);
    assert(count_glyph_instances(multi_slice.instances, multi_slice.instance_count) >= 2u);
    assert(glyph_instances_span_y(
        multi_slice.instances, multi_slice.instance_count, metrics.body_size * 0.75f));

    /* wui_tk_imm_input_text_multiline() does not accept a hint parameter, so exercise the multiline
     * placeholder path through wui_tk_imm_input_text() with WUI_TK_INPUT_MULTILINE. */
    char empty_multi[64] = "";
    wui_tk_imm_text_buf empty_multi_buf = { empty_multi, 0u, sizeof(empty_multi), NULL, NULL };
    wui_tk_imm_input_desc multi_hint_desc = {0};
    multi_hint_desc.hint = WUI_TK_LIT("Enter notes");
    multi_hint_desc.size = wui_tk_vec2f_make(240.0f, 80.0f);
    multi_hint_desc.flags = WUI_TK_INPUT_MULTILINE;
    in.now_ms = 848u;
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, &multi_slice, vp) == WUI_TK_OK);
    (void)wui_tk_imm_input_text(&imm, WUI_TK_LIT("##MultiHint"), &multi_hint_desc, &empty_multi_buf);
    assert(wui_tk_imm_commit_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);
    assert(count_text_run_ops(multi_slice.ops, multi_slice.op_count) >= 1u);
    assert(count_glyph_instances(multi_slice.instances, multi_slice.instance_count) > 0u);
    assert(count_glyph_instances(scene.instances, scene.instance_count) > 0u);

    wui_tk_slice_destroy(&tip_slice);
    wui_tk_slice_destroy(&input_slice);
    wui_tk_slice_destroy(&multi_slice);
    wui_tk_scene_destroy(&scene);
    wui_tk_imm_destroy(&imm);
    wui_tk_font_shared_system_destroy();
}

/* Double-clicking inside a multiline text field must select the clicked word
 * rather than snapping the caret to the end of the buffer, and selections
 * spanning multiple lines must paint one highlight rectangle per selected line. */
static void test_multiline_double_click_and_multiline_selection(void) {
    const char *ttf = inter_regular_path();
    assert(ttf != NULL);

    wui_tk_font_system *fonts = empty_shared_fonts();
    assert(wui_tk_font_add_file(fonts, WUI_TK_FONT_REGULAR, wui_tk_cstr(ttf), NULL, NULL) == WUI_TK_OK);

    wui_tk_palette pal = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    wui_tk_metrics metrics = wui_tk_metrics_default(1.0f);
    wui_tk_rect2f vp = wui_tk_rect2f_make(0.0f, 0.0f, 400.0f, 300.0f);
    wui_tk_imm_ctx imm = {0};
    wui_tk_scene scene = {0};
    wui_tk_slice sl = {0};
    assert(wui_tk_imm_init(&imm, &pal, &metrics) == WUI_TK_OK);

    char text[64] = "First caption line\nSecond caption line";
    wui_tk_imm_text_buf buf = { text, strlen(text), sizeof(text), NULL, NULL };
    wui_tk_rect2f box = {0};
    wui_tk_id field_id = 0u;

    /* Frame 1: establish the hit box. */
    wui_tk_imm_input in = {0};
    in.now_ms = 100u;
    in.mouse_pos = wui_tk_vec2f_make(-1000.0f, -1000.0f);
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, &sl, vp) == WUI_TK_OK);
    (void)wui_tk_imm_input_text_multiline(
        &imm, WUI_TK_LIT("##Notes"), wui_tk_vec2f_make(260.0f, 80.0f), WUI_TK_INPUT_NONE, &buf);
    box = wui_tk_imm_last_item_rect(&imm);
    field_id = wui_tk_imm_last_item_id(&imm);
    assert(wui_tk_imm_commit_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);

    float font_px = roundf(metrics.body_size * metrics.scale);
    float pad_x = roundf(8.0f * metrics.scale);
    float pad_y = roundf(metrics.frame_padding_y * metrics.scale);
    wui_tk_vec2f line1_prefix = wui_tk_ui_measure_text(WUI_TK_FONT_REGULAR, font_px, WUI_TK_LIT("First cap"), 0.0f);
    wui_tk_vec2f caption_click = wui_tk_vec2f_make(box.x + pad_x + line1_prefix.x, box.y + pad_y + font_px * 0.4f);

    /* Click 1 focuses the multiline box on "caption"; click 2 double-clicks to select "caption". */
    in = (wui_tk_imm_input){0};
    in.now_ms = 116u;
    in.mouse_pos = caption_click;
    in.mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
    in.mouse_clicked[WUI_TK_MOUSE_LEFT] = 1u;
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, &sl, vp) == WUI_TK_OK);
    (void)wui_tk_imm_input_text_multiline(
        &imm, WUI_TK_LIT("##Notes"), wui_tk_vec2f_make(260.0f, 80.0f), WUI_TK_INPUT_NONE, &buf);
    assert(wui_tk_imm_commit_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);

    in = (wui_tk_imm_input){0};
    in.now_ms = 140u;
    in.mouse_pos = caption_click;
    in.mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
    in.mouse_clicked[WUI_TK_MOUSE_LEFT] = 1u;
    in.mouse_double_clicked[WUI_TK_MOUSE_LEFT] = 1u;
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, &sl, vp) == WUI_TK_OK);
    (void)wui_tk_imm_input_text_multiline(
        &imm, WUI_TK_LIT("##Notes"), wui_tk_vec2f_make(260.0f, 80.0f), WUI_TK_INPUT_NONE, &buf);
    assert(wui_tk_imm_commit_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);

    wui_tk_imm_text_field_info tinfo = {0};
    assert(wui_tk_imm_get_text_field_state(&imm, field_id, &tinfo));
    assert(tinfo.selection_anchor_byte == 6u);
    assert(tinfo.cursor_byte == 13u);

    /* Double-clicking beyond the end of line 1 selects "line", not '\n'. */
    wui_tk_vec2f line1_end_click = wui_tk_vec2f_make(box.x + box.width - 6.0f, box.y + pad_y + font_px * 0.4f);
    in = (wui_tk_imm_input){0};
    in.now_ms = 200u;
    in.mouse_pos = line1_end_click;
    in.mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
    in.mouse_clicked[WUI_TK_MOUSE_LEFT] = 1u;
    in.mouse_double_clicked[WUI_TK_MOUSE_LEFT] = 1u;
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, &sl, vp) == WUI_TK_OK);
    (void)wui_tk_imm_input_text_multiline(
        &imm, WUI_TK_LIT("##Notes"), wui_tk_vec2f_make(260.0f, 80.0f), WUI_TK_INPUT_NONE, &buf);
    assert(wui_tk_imm_commit_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_get_text_field_state(&imm, field_id, &tinfo));
    assert(tinfo.selection_anchor_byte == 14u);
    assert(tinfo.cursor_byte == 18u);

    /* Select all across both lines and confirm two selection highlight rects at distinct Y positions. */
    wui_tk_imm_key_event sel_all_key = { WUI_TK_KEY_A, 0u, { 0u, 0u, 0u } };
    in = (wui_tk_imm_input){0};
    in.now_ms = 240u;
    in.mouse_pos = line1_end_click;
    in.mods =
#ifdef __APPLE__
        WUI_TK_MOD_SUPER;
#else
        WUI_TK_MOD_CTRL;
#endif
    in.keys_pressed = &sel_all_key;
    in.keys_pressed_count = 1u;
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_slice(&imm, &sl, vp) == WUI_TK_OK);
    (void)wui_tk_imm_input_text_multiline(
        &imm, WUI_TK_LIT("##Notes"), wui_tk_vec2f_make(260.0f, 80.0f), WUI_TK_INPUT_NONE, &buf);
    assert(wui_tk_imm_commit_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);

    assert(wui_tk_imm_get_text_field_state(&imm, field_id, &tinfo));
    assert(tinfo.selection_anchor_byte == 0u);
    assert(tinfo.cursor_byte == strlen(text));

    wui_tk_color sel_col = wui_tk_color_with_alpha(pal.accent, 0.38f);
    uint32_t sel_rects = 0u;
    float sel_min_y = 1e9f;
    float sel_max_y = -1e9f;
    for (uint32_t i = 0u; i < sl.instance_count; i++) {
        const wui_tk_instance *inst = &sl.instances[i];
        if (wui_tk_unpack_primitive_kind(inst->kind_and_corners) == WUI_TK_PRIM_SOLID_RECT &&
            inst->fill_from.r == sel_col.r && inst->fill_from.g == sel_col.g &&
            inst->fill_from.b == sel_col.b && inst->fill_from.a == sel_col.a) {
            sel_rects++;
            if (inst->y < sel_min_y) sel_min_y = inst->y;
            if (inst->y > sel_max_y) sel_max_y = inst->y;
        }
    }
    assert(sel_rects == 2u);
    assert((sel_max_y - sel_min_y) >= font_px * 0.75f);

    wui_tk_slice_destroy(&sl);
    wui_tk_scene_destroy(&scene);
    wui_tk_imm_destroy(&imm);
    wui_tk_font_shared_system_destroy();
}

/* Exercises dynamic shared stacks across nested slices/children/cards/tabs and verifies
 * automatic stack rewinding on pop plus lazy ellipsize cache initialization/teardown. */
static void test_imm_nested_dynamic_stacks_and_unwinding(void) {
    wui_tk_palette pal = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    wui_tk_metrics metrics = wui_tk_metrics_default(1.0f);

    /* Minimal init + destroy with no lazy allocations exercised. */
    wui_tk_imm_ctx empty_imm = {0};
    assert(wui_tk_imm_init(&empty_imm, &pal, &metrics) == WUI_TK_OK);
    wui_tk_imm_destroy(&empty_imm);

    wui_tk_imm_ctx imm = {0};
    wui_tk_scene scene = {0};
    wui_tk_rect2f vp = wui_tk_rect2f_make(0.0f, 0.0f, 800.0f, 600.0f);
    assert(wui_tk_imm_init(&imm, &pal, &metrics) == WUI_TK_OK);

    wui_tk_imm_input in = {0};
    in.now_ms = 100u;
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    assert(wui_tk_imm_begin_named_slice(&imm, WUI_TK_LIT("outer"), vp, true) != NULL);

    /* Push 20 entries on all 5 shared stacks to force dynamic WUI_TK_GROW beyond initial cap. */
    for (int i = 0; i < 20; i++) {
        wui_tk_imm_push_id_int(&imm, (int64_t)(100 + i));
        wui_tk_imm_begin_disabled(&imm, (i % 5) == 0);
        wui_tk_imm_push_padding(&imm, wui_tk_vec2f_make((float)(2 + i), (float)(3 + i)));
        wui_tk_imm_push_item_spacing(&imm, wui_tk_vec2f_make((float)(4 + i), (float)(5 + i)));
        wui_tk_imm_push_font(
            &imm, (i & 1) ? WUI_TK_FONT_BOLD : WUI_TK_FONT_MONO, (float)(12 + i));
    }
    wui_tk_id outer_resolved_id = wui_tk_imm_resolve_id(&imm, WUI_TK_LIT("item"));
    wui_tk_vec2f outer_pad = wui_tk_imm_padding(&imm);
    wui_tk_vec2f outer_sp = wui_tk_imm_item_spacing(&imm);
    wui_tk_font_role outer_role = wui_tk_imm_font_role(&imm);
    float outer_fsz = wui_tk_imm_scaled_font_size(&imm);
    assert(fabsf(outer_pad.x - 21.0f) < 1e-4f && fabsf(outer_pad.y - 22.0f) < 1e-4f);
    assert(fabsf(outer_sp.x - 23.0f) < 1e-4f && fabsf(outer_sp.y - 24.0f) < 1e-4f);
    assert(outer_role == WUI_TK_FONT_BOLD && fabsf(outer_fsz - 31.0f) < 1e-4f);

    /* Nested child pushes further onto shared stacks and leaves pushes unpopped to verify rewind. */
    assert(wui_tk_imm_begin_child(
        &imm, WUI_TK_LIT("inner_child"), wui_tk_vec2f_make(300.0f, 200.0f), true, false));
    for (int i = 0; i < 18; i++) {
        wui_tk_imm_push_id_int(&imm, (int64_t)(500 + i));
        wui_tk_imm_begin_disabled(&imm, true);
        wui_tk_imm_push_padding(&imm, wui_tk_vec2f_make((float)(40 + i), (float)(41 + i)));
        wui_tk_imm_push_item_spacing(&imm, wui_tk_vec2f_make((float)(50 + i), (float)(51 + i)));
        wui_tk_imm_push_font(&imm, WUI_TK_FONT_MONO, (float)(20 + i));
    }
    assert(wui_tk_imm_resolve_id(&imm, WUI_TK_LIT("item")) != outer_resolved_id);
    assert(fabsf(wui_tk_imm_padding(&imm).x - 57.0f) < 1e-4f);
    assert(fabsf(wui_tk_imm_item_spacing(&imm).x - 67.0f) < 1e-4f);
    assert(wui_tk_imm_font_role(&imm) == WUI_TK_FONT_MONO);
    wui_tk_imm_end_child(&imm);

    /* Parent slice state must be 100% intact after child rewound shared stacks. */
    assert(wui_tk_imm_resolve_id(&imm, WUI_TK_LIT("item")) == outer_resolved_id);
    assert(fabsf(wui_tk_imm_padding(&imm).x - outer_pad.x) < 1e-4f);
    assert(fabsf(wui_tk_imm_item_spacing(&imm).x - outer_sp.x) < 1e-4f);
    assert(wui_tk_imm_font_role(&imm) == outer_role);
    assert(fabsf(wui_tk_imm_scaled_font_size(&imm) - outer_fsz) < 1e-4f);

    /* Unwind outer pushes cleanly and check restoration at every step. */
    for (int i = 19; i >= 0; i--) {
        wui_tk_imm_pop_font(&imm);
        wui_tk_imm_pop_item_spacing(&imm);
        wui_tk_imm_pop_padding(&imm);
        wui_tk_imm_end_disabled(&imm);
        wui_tk_imm_pop_id(&imm);
    }
    assert(wui_tk_imm_font_role(&imm) == WUI_TK_FONT_REGULAR);
    assert(fabsf(wui_tk_imm_scaled_font_size(&imm) - metrics.body_size) < 1e-4f);

    /* Exercise lazy card_stack, tab_stack, and ellipsize_cache allocations. */
    assert(wui_tk_imm_begin_card(&imm, WUI_TK_LIT("card1"), wui_tk_rgba(0, 0, 0, 0), 8.0f));
    if (wui_tk_imm_begin_tab_bar(&imm, WUI_TK_LIT("tabs1"))) {
        if (wui_tk_imm_begin_tab_item(&imm, WUI_TK_LIT("TabA"))) {
            wui_tk_str ell1 = wui_tk_imm_ellipsize_middle(
                &imm, WUI_TK_LIT("very_long_filename_for_lazy_cache_test.txt"), 64.0f, NULL);
            wui_tk_str ell2 = wui_tk_imm_ellipsize_middle(
                &imm, WUI_TK_LIT("very_long_filename_for_lazy_cache_test.txt"), 64.0f, NULL);
            assert(ell1.len > 0u && ell1.len == ell2.len);
            assert(memcmp(ell1.data, ell2.data, ell1.len) == 0);
            wui_tk_imm_end_tab_item(&imm);
        }
        wui_tk_imm_end_tab_bar(&imm);
    }
    wui_tk_imm_end_card(&imm);

    assert(wui_tk_imm_end_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);

    wui_tk_scene_destroy(&scene);
    wui_tk_imm_destroy(&imm);
    wui_tk_font_shared_system_destroy();
}

/* Verifies that mid-frame glyph atlas growth rescales earlier glyphs inside the active slice,
 * earlier slices in the same frame, the committed scene, and cached slices reused next frame. */
static void test_imm_mid_frame_atlas_grow_rescales_uvs(void) {
    const char *ttf = inter_regular_path();
    assert(ttf != NULL);

    wui_tk_font_system *fonts = empty_shared_fonts();
    assert(wui_tk_font_add_file(fonts, WUI_TK_FONT_REGULAR, wui_tk_cstr(ttf), NULL, NULL) == WUI_TK_OK);

    wui_tk_palette pal = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    wui_tk_metrics metrics = wui_tk_metrics_default(1.0f);
    wui_tk_rect2f vp = wui_tk_rect2f_make(0.0f, 0.0f, 800.0f, 600.0f);
    wui_tk_imm_ctx imm = {0};
    wui_tk_scene scene = {0};
    assert(wui_tk_imm_init(&imm, &pal, &metrics) == WUI_TK_OK);

    wui_tk_glyph_atlas atlas_start = {0};
    assert(wui_tk_font_get_atlas(fonts, &atlas_start) == WUI_TK_OK);
    assert(atlas_start.width > 0u && atlas_start.height > 0u);

    wui_tk_imm_input in = {0};
    in.now_ms = 100u;
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);

    /* Slice A emits small text before any atlas growth. */
    wui_tk_slice *slice_a = wui_tk_imm_begin_named_slice(
        &imm, WUI_TK_LIT("slice_a"), wui_tk_rect2f_make(0.0f, 0.0f, 400.0f, 100.0f), true);
    assert(slice_a != NULL);
    (void)wui_tk_imm_add_text(
        &imm, wui_tk_vec2f_make(10.0f, 10.0f), WUI_TK_LIT("HelloAtlas"),
        pal.text_primary, 0.0f);
    assert(wui_tk_imm_end_slice(&imm) == WUI_TK_OK);

    wui_tk_glyph_atlas atlas_after_a = {0};
    assert(wui_tk_font_get_atlas(fonts, &atlas_after_a) == WUI_TK_OK);
    assert(slice_a->instance_count > 0u);
    uint32_t a_count = slice_a->instance_count;
    wui_tk_instance *a_before = (wui_tk_instance *)malloc((size_t)a_count * sizeof(wui_tk_instance));
    assert(a_before != NULL);
    memcpy(a_before, slice_a->instances, (size_t)a_count * sizeof(wui_tk_instance));

    /* Slice B first emits small text, then bakes large glyphs until the shared atlas grows. */
    wui_tk_slice *slice_b = wui_tk_imm_begin_named_slice(
        &imm, WUI_TK_LIT("slice_b"), wui_tk_rect2f_make(0.0f, 120.0f, 800.0f, 480.0f), true);
    assert(slice_b != NULL);
    (void)wui_tk_imm_add_text(
        &imm, wui_tk_vec2f_make(10.0f, 130.0f), WUI_TK_LIT("EarlyInB"),
        pal.text_primary, 0.0f);
    uint32_t b_early_count = slice_b->instance_count;
    assert(b_early_count > 0u);
    wui_tk_instance *b_early_before = (wui_tk_instance *)malloc(
        (size_t)b_early_count * sizeof(wui_tk_instance));
    assert(b_early_before != NULL);
    memcpy(b_early_before, slice_b->instances, (size_t)b_early_count * sizeof(wui_tk_instance));

    static const char k_alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    wui_tk_glyph_atlas atlas_now = atlas_after_a;
    for (int sz_i = 0; sz_i < 8; sz_i++) {
        float big_px = 72.0f + (float)sz_i * 18.0f;
        wui_tk_imm_push_font(&imm, WUI_TK_FONT_REGULAR, big_px);
        (void)wui_tk_imm_add_text(
            &imm, wui_tk_vec2f_make(10.0f, 180.0f), wui_tk_cstr(k_alphabet),
            pal.text_primary, 0.0f);
        wui_tk_imm_pop_font(&imm);
        assert(wui_tk_font_get_atlas(fonts, &atlas_now) == WUI_TK_OK);
        if (atlas_now.width != atlas_after_a.width || atlas_now.height != atlas_after_a.height) {
            break;
        }
    }
    assert(atlas_now.width > atlas_after_a.width || atlas_now.height > atlas_after_a.height);

    /* Earlier glyphs inside Slice B must already be rescaled in-place by wui_tk_imm_add_text(). */
    wui_tk_font_rescale_glyph_uvs(
        b_early_before, b_early_count,
        atlas_after_a.width, atlas_after_a.height, atlas_now.width, atlas_now.height);
    for (uint32_t i = 0u; i < b_early_count; i++) {
        assert(slice_b->instances[i].uv_min_x == b_early_before[i].uv_min_x);
        assert(slice_b->instances[i].uv_min_y == b_early_before[i].uv_min_y);
        assert(slice_b->instances[i].uv_max_x == b_early_before[i].uv_max_x);
        assert(slice_b->instances[i].uv_max_y == b_early_before[i].uv_max_y);
    }

    assert(wui_tk_imm_end_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);

    /* Compute expected post-grow UVs for Slice A and verify both cached Slice A and scene. */
    wui_tk_font_rescale_glyph_uvs(
        a_before, a_count,
        atlas_after_a.width, atlas_after_a.height, atlas_now.width, atlas_now.height);
    const wui_tk_slice *found_a = wui_tk_imm_find_slice(&imm, WUI_TK_LIT("slice_a"));
    assert(found_a != NULL && found_a->instance_count == a_count);
    assert(scene.instance_count >= a_count);
    for (uint32_t i = 0u; i < a_count; i++) {
        assert(found_a->instances[i].uv_min_x == a_before[i].uv_min_x);
        assert(found_a->instances[i].uv_min_y == a_before[i].uv_min_y);
        assert(found_a->instances[i].uv_max_x == a_before[i].uv_max_x);
        assert(found_a->instances[i].uv_max_y == a_before[i].uv_max_y);
        assert(scene.instances[i].uv_min_x == a_before[i].uv_min_x);
        assert(scene.instances[i].uv_min_y == a_before[i].uv_min_y);
        assert(scene.instances[i].uv_max_x == a_before[i].uv_max_x);
        assert(scene.instances[i].uv_max_y == a_before[i].uv_max_y);
    }

    /* Frame 2: atlas_grow() bumped font_epoch so cached Slice A invalidates cleanly and rebuilds
     * at the new atlas dimensions; Frame 3 then hits the warm cache without rebuilding. */
    in.now_ms = 116u;
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    wui_tk_slice *rebuilt_a = wui_tk_imm_begin_named_slice(
        &imm, WUI_TK_LIT("slice_a"), wui_tk_rect2f_make(0.0f, 0.0f, 400.0f, 100.0f), false);
    assert(rebuilt_a != NULL && rebuilt_a->dirty != 0u);
    (void)wui_tk_imm_add_text(
        &imm, wui_tk_vec2f_make(10.0f, 10.0f), WUI_TK_LIT("HelloAtlas"),
        pal.text_primary, 0.0f);
    assert(wui_tk_imm_end_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);
    assert(scene.instance_count == a_count);
    for (uint32_t i = 0u; i < a_count; i++) {
        int32_t dx0 = (int32_t)scene.instances[i].uv_min_x - (int32_t)a_before[i].uv_min_x;
        int32_t dy0 = (int32_t)scene.instances[i].uv_min_y - (int32_t)a_before[i].uv_min_y;
        int32_t dx1 = (int32_t)scene.instances[i].uv_max_x - (int32_t)a_before[i].uv_max_x;
        int32_t dy1 = (int32_t)scene.instances[i].uv_max_y - (int32_t)a_before[i].uv_max_y;
        assert(dx0 >= -1 && dx0 <= 1);
        assert(dy0 >= -1 && dy0 <= 1);
        assert(dx1 >= -1 && dx1 <= 1);
        assert(dy1 >= -1 && dy1 <= 1);
    }

    in.now_ms = 132u;
    assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
    wui_tk_slice *reused_a = wui_tk_imm_begin_named_slice(
        &imm, WUI_TK_LIT("slice_a"), wui_tk_rect2f_make(0.0f, 0.0f, 400.0f, 100.0f), false);
    assert(reused_a != NULL && reused_a->dirty == 0u);
    assert(wui_tk_imm_end_slice(&imm) == WUI_TK_OK);
    assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);
    assert(scene.instance_count == a_count);

    free(b_early_before);
    free(a_before);
    wui_tk_scene_destroy(&scene);
    wui_tk_imm_destroy(&imm);
    wui_tk_font_shared_system_destroy();
}

static void test_imm_button_and_link_cursors(void) {
    wui_tk_palette pal = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    wui_tk_imm_ctx imm = {0};
    wui_tk_scene scene = {0};
    assert(wui_tk_imm_init(&imm, &pal, NULL) == WUI_TK_OK);
    wui_tk_rect2f vp = wui_tk_rect2f_make(0.0f, 0.0f, 400.0f, 240.0f);
    wui_tk_rect2f btn_rect = {0};
    wui_tk_rect2f primary_rect = {0};
    wui_tk_rect2f link_rect = {0};
    wui_tk_rect2f adv_rect = {0};
    bool advanced = false;

    for (int f = 0; f < 5; f++) {
        wui_tk_imm_input in = {0};
        in.now_ms = (uint64_t)(100 + f * 16);
        if (f == 1) {
            in.mouse_pos = wui_tk_vec2f_make(
                btn_rect.x + btn_rect.width * 0.5f, btn_rect.y + btn_rect.height * 0.5f);
        } else if (f == 2) {
            in.mouse_pos = wui_tk_vec2f_make(
                primary_rect.x + primary_rect.width * 0.5f, primary_rect.y + primary_rect.height * 0.5f);
        } else if (f == 3) {
            in.mouse_pos = wui_tk_vec2f_make(
                link_rect.x + link_rect.width * 0.5f, link_rect.y + link_rect.height * 0.5f);
        } else if (f == 4) {
            in.mouse_pos = wui_tk_vec2f_make(
                adv_rect.x + adv_rect.width * 0.5f, adv_rect.y + adv_rect.height * 0.5f);
        }

        assert(wui_tk_imm_begin_frame(&imm, &scene, vp, &in) == WUI_TK_OK);
        assert(wui_tk_imm_begin_slice(&imm, NULL, vp) == WUI_TK_OK);
        wui_tk_imm_set_cursor_local_pos(&imm, wui_tk_vec2f_make(12.0f, 12.0f));
        (void)wui_tk_imm_button(&imm, WUI_TK_LIT("Apply"), wui_tk_vec2f_make(0.0f, 0.0f));
        btn_rect = wui_tk_imm_last_item_rect(&imm);
        (void)wui_tk_imm_primary_button(&imm, WUI_TK_LIT("Save"), wui_tk_vec2f_make(0.0f, 0.0f));
        primary_rect = wui_tk_imm_last_item_rect(&imm);
        (void)wui_tk_imm_link_button(&imm, WUI_TK_LIT("https://example.org"));
        link_rect = wui_tk_imm_last_item_rect(&imm);
        (void)wui_tk_imm_show_advanced_toggle(
            &imm, WUI_TK_LIT("adv"), WUI_TK_LIT("Show advanced"), WUI_TK_LIT("Hide advanced"), &advanced);
        adv_rect = wui_tk_imm_last_item_rect(&imm);
        assert(wui_tk_imm_end_slice(&imm) == WUI_TK_OK);
        assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);

        if (f == 1 || f == 2 || f == 4) {
            assert(wui_tk_imm_cursor(&imm) == WUI_TK_CURSOR_ARROW);
        } else if (f == 3) {
            assert(wui_tk_imm_cursor(&imm) == WUI_TK_CURSOR_HAND);
        }
    }

    wui_tk_scene_destroy(&scene);
    wui_tk_imm_destroy(&imm);
    wui_tk_font_shared_system_destroy();
}

int main(void) {
    test_poisoned_empty_slices();
    test_imm_widgets_and_ping_pong_frames();
    test_4scale_audits_font5x7_and_ttf();
    test_retained_view_css_look_and_slice_node();
    test_input_script_parsing_and_timing();
    test_window_chrome_layouts_and_hit_testing();
    test_flex_distributor_and_inline_audit();
    test_input_script_all_29_commands_and_errors();
    test_imm_v002_widgets_popups_dragdrop_zoom_and_dialog();
    test_dialog_reopens_after_close();
    test_button_widths();
    test_host_sdl3_pacer_and_yasl_stub();
    test_v002_css_fkeys_scroll_text_and_slice_meta();
    test_popup_opening_click_persistence();
    test_text_field_focus_and_deactivation_lifecycle();
    test_collapsible_reset_icon_and_segmented_pill_regressions();
    test_tooltip_and_input_text_emit_glyph_instances();
    test_multiline_double_click_and_multiline_selection();
    test_imm_nested_dynamic_stacks_and_unwinding();
    test_imm_mid_frame_atlas_grow_rescales_uvs();
    test_imm_button_and_link_cursors();
    printf("test_ui: all tests passed!\n");
    return 0;
}
