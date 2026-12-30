#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../font/fixture_font.h"
#include "ui_test_helpers.h"
#include "wui_tk/audit.h"
#include "wui_tk/color.h"
#include "wui_tk/font.h"
#include "wui_tk/platform.h"
#include "wui_tk/scene.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"

typedef struct probe {
    wui_tk_widget widget;
    uint32_t color;
    const char *text;
    wui_tk_vec2i text_at;
    wui_tk_rect2i part;
    bool has_part;
} probe;

static void probe_paint(const wui_tk_widget *w, wui_tk_paint_context *paint) {
    const probe *p = (const probe *)w->userdata;
    wui_tk_paint_rect(
        paint, wui_tk_paint_bounds(paint), wui_tk_color_from_argb32(p->color));
    if (p->text) {
        wui_tk_grid_text_style style = { .advance = 8, .cell_h = 16 };
        wui_tk_rect2i r = wui_tk_rect2i_make(
            p->text_at.x, p->text_at.y, 8 * (int32_t)strlen(p->text), 16);
        wui_tk_paint_text(
            paint, r, style, wui_tk_color_from_argb32(0xFFFFFFFFu),
            wui_tk_cstr(p->text));
    }
}

static void probe_parts(const wui_tk_widget *w, wui_tk_debug_parts *out) {
    const probe *p = (const probe *)w->userdata;
    if (p->has_part) {
        wui_tk_debug_part(out, "row", 0, p->part);
    }
}

static const wui_tk_widget_ops PROBE_OPS = {
    .name = "probe",
    .paint_px = probe_paint,
    .debug_parts = probe_parts,
};

static void probe_init(probe *p, wui_tk_rect2i bounds, uint32_t color) {
    *p = (probe){ .color = color };
    wui_tk_widget_init(&p->widget, &PROBE_OPS, p);
    p->widget.bounds = bounds;
}

static wui_tk_rect2i R(int32_t x, int32_t y, int32_t w, int32_t h) {
    return wui_tk_rect2i_make(x, y, w, h);
}

typedef struct traced {
    wui_tk_scene scene;
} traced;

static bool build_scene(wui_tk_widget *root, wui_tk_scene *scene) {
    return ui_test_build_scene(root, scene);
}

static wui_tk_debug_view build(traced *t, wui_tk_widget *root) {
    assert(build_scene(root, &t->scene));
    return (wui_tk_debug_view){ .root = root, .scene = &t->scene };
}

static void selectors_resolve_test(void) {
    probe root, a, b;
    probe_init(&root, R(0, 0, 100, 100), 0xFF000000u);
    probe_init(&a, R(0, 0, 50, 50), 0xFF111111u);
    probe_init(&b, R(50, 0, 50, 50), 0xFF222222u);
    wui_tk_widget_set_style_identity(&b.widget, "chip", "second", NULL);
    wui_tk_widget_set_debug_key(&b.widget, "save");
    assert(wui_tk_widget_add_child(&root.widget, &a.widget));
    assert(wui_tk_widget_add_child(&root.widget, &b.widget));

    assert(wui_tk_debug_find(&root.widget, "/") == &root.widget);
    assert(wui_tk_debug_find(&root.widget, "/1") == &b.widget);
    assert(wui_tk_debug_find(&root.widget, "/2") == NULL);
    assert(wui_tk_debug_find(&root.widget, ".chip") == &b.widget);
    assert(wui_tk_debug_find(&root.widget, "#second") == &b.widget);
    assert(wui_tk_debug_find(&root.widget, "@save") == &b.widget);
    assert(wui_tk_debug_find(&root.widget, "probe") == &root.widget);

    char sel[32];
    snprintf(sel, sizeof(sel), "0x%llx", (unsigned long long)(uintptr_t)&a.widget);
    assert(wui_tk_debug_find(&root.widget, sel) == &a.widget);
    probe stray;
    probe_init(&stray, R(0, 0, 1, 1), 0u);
    snprintf(sel, sizeof(sel), "0x%llx", (unsigned long long)(uintptr_t)&stray.widget);
    assert(wui_tk_debug_find(&root.widget, sel) == NULL);

    char path[16];
    assert(wui_tk_debug_path(&root.widget, &b.widget, path, sizeof(path)));
    assert(strcmp(path, "/1") == 0);
    assert(!wui_tk_debug_path(&root.widget, &stray.widget, path, sizeof(path)));

    wui_tk_widget_destroy(&stray.widget);
    wui_tk_widget_destroy(&root.widget);
}

static void overlay_paths_and_selectors_test(void) {
    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    probe root, overlay, child, top;
    probe_init(&root, R(0, 0, 200, 100), 0xFF000000u);
    probe_init(&overlay, R(0, 0, 100, 100), 0xFF111111u);
    probe_init(&child, R(0, 0, 50, 50), 0xFF222222u);
    probe_init(&top, R(0, 0, 160, 80), 0xFF333333u);
    wui_tk_widget_set_debug_key(&child.widget, "float");
    wui_tk_widget_set_debug_key(&top.widget, "upper");
    assert(wui_tk_widget_add_child(&overlay.widget, &child.widget));
    assert(wui_tk_surface_set_root(&surface, &root.widget));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(200, 100));
    assert(wui_tk_surface_add_overlay(&surface, &overlay.widget));
    assert(wui_tk_surface_add_overlay(&surface, &top.widget));

    char path[32];
    assert(wui_tk_debug_path(&root.widget, &child.widget, path, sizeof(path)));
    assert(strcmp(path, "~0/0") == 0);
    assert(wui_tk_debug_path(&root.widget, &top.widget, path, sizeof(path)));
    assert(strcmp(path, "~1") == 0);
    assert(wui_tk_debug_find(&root.widget, "~0/0") == &child.widget);
    assert(wui_tk_debug_find(&root.widget, "~0") == &overlay.widget);
    assert(wui_tk_debug_find(&root.widget, "~1") == &top.widget);
    assert(wui_tk_debug_find(&root.widget, "@upper") == &top.widget);
    assert(wui_tk_debug_find(&root.widget, "~2") == NULL);
    assert(wui_tk_debug_find(&root.widget, "~") == NULL);
    assert(wui_tk_debug_find(&root.widget, "~x") == NULL);
    assert(wui_tk_debug_find(&root.widget, "@float") == &child.widget);
    assert(wui_tk_debug_widget_at(&root.widget, wui_tk_vec2i_make(10, 10)) == &root.widget);

    assert(wui_tk_surface_remove_overlay(&surface, &overlay.widget));
    snprintf(path, sizeof(path), "0x%llx", (unsigned long long)(uintptr_t)&child.widget);
    assert(wui_tk_debug_find(&root.widget, path) == NULL);
    assert(wui_tk_debug_find(&root.widget, "~0") == &top.widget);
    assert(wui_tk_debug_find(&root.widget, "~1") == NULL);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root.widget);
    wui_tk_widget_destroy(&overlay.widget);
    wui_tk_widget_destroy(&top.widget);
}

static void widget_at_matches_what_is_visible_test(void) {
    probe root, under, over, canvas;
    probe_init(&root, R(0, 0, 200, 100), 0xFF000000u);
    probe_init(&under, R(0, 0, 100, 100), 0xFF111111u);
    probe_init(&over, R(50, 0, 100, 100), 0xFF222222u);
    probe_init(&canvas, R(0, 0, 200, 100), 0xFF333333u);
    canvas.has_part = true;
    canvas.part = R(180, 0, 20, 20);
    assert(wui_tk_widget_add_child(&root.widget, &under.widget));
    assert(wui_tk_widget_add_child(&root.widget, &over.widget));
    assert(wui_tk_widget_add_child(&root.widget, &canvas.widget));

    wui_tk_vec2i shared = wui_tk_vec2i_make(75, 50);
    assert(wui_tk_debug_widget_at(&root.widget, shared) == &over.widget);
    assert(wui_tk_debug_widget_at(&root.widget, wui_tk_vec2i_make(10, 10)) == &under.widget);
    assert(wui_tk_debug_widget_at(&root.widget, wui_tk_vec2i_make(190, 5)) == &canvas.widget);
    assert(wui_tk_debug_widget_at(&root.widget, wui_tk_vec2i_make(190, 90)) == &root.widget);
    wui_tk_widget_destroy(&root.widget);
}

static void ops_are_attributed_to_their_widget_test(void) {
    probe root, child;
    probe_init(&root, R(0, 0, 100, 100), 0xFF000000u);
    probe_init(&child, R(10, 10, 20, 20), 0xFF00FF00u);
    assert(wui_tk_widget_add_child(&root.widget, &child.widget));

    traced t = {0};
    wui_tk_debug_view view = build(&t, &root.widget);
    int child_op = -1;
    for (uint32_t i = 0u; i < t.scene.op_count; i++) {
        if (wui_tk_color_to_argb32(t.scene.ops[i].color0) == 0xFF00FF00u) {
            child_op = (int)i;
        }
    }
    assert(child_op >= 0);
    assert(wui_tk_debug_op_owner(&view, child_op) == &child.widget);
    assert(wui_tk_debug_op_owner(&view, 0) == &root.widget);

    wui_tk_widget_remove_child(&root.widget, &child.widget);
    assert(wui_tk_debug_op_owner(&view, child_op) != &child.widget);
    wui_tk_scene_destroy(&t.scene);
    wui_tk_widget_destroy(&child.widget);
    wui_tk_widget_destroy(&root.widget);
}

static int lint_count(probe *root, wui_tk_debug_lint_kind kind) {
    traced t = {0};
    wui_tk_debug_view view = build(&t, &root->widget);
    wui_tk_debug_lint found[8];
    int n = wui_tk_debug_lint_scene(&view, found, 8);
    int k = 0;
    for (int i = 0; i < n && i < 8; i++) {
        k += (found[i].kind == (uint32_t)kind);
    }
    wui_tk_scene_destroy(&t.scene);
    return k;
}

static void lint_flags_off_center_text_test(void) {
    probe root;
    probe_init(&root, R(0, 0, 200, 200), 0xFF000000u);
    root.has_part = true;
    root.part = R(0, 0, 200, 24);
    root.text = "row";

    root.text_at = wui_tk_vec2i_make(8, 4);
    assert(lint_count(&root, WUI_TK_DEBUG_LINT_V_CENTER) == 0);
    root.text_at = wui_tk_vec2i_make(8, 0);
    assert(lint_count(&root, WUI_TK_DEBUG_LINT_V_CENTER) == 1);
    root.text_at = wui_tk_vec2i_make(190, 4);
    assert(lint_count(&root, WUI_TK_DEBUG_LINT_OVERFLOW) == 1);
    wui_tk_widget_destroy(&root.widget);
}

static void overlay_never_breaks_the_scene_test(void) {
    probe root, child;
    probe_init(&root, R(0, 0, 100, 100), 0xFF000000u);
    probe_init(&child, R(10, 10, 20, 20), 0xFF00FF00u);
    child.text = "hi";
    assert(wui_tk_widget_add_child(&root.widget, &child.widget));
    root.widget.style_scale = (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f, .cell_w = 8.0f, .cell_h = 16.0f,
    };

    traced t = {0};
    wui_tk_debug_view view = build(&t, &root.widget);
    wui_tk_debug_overlay overlay = {
        .flags = ~0u, .pointer = { .x = 15, .y = 15 }, .has_pointer = true,
    };
    uint32_t before = t.scene.op_count;
    size_t bytes = (size_t)before * sizeof(t.scene.ops[0]);
    wui_tk_scene_op *snapshot = (wui_tk_scene_op *)malloc(bytes);
    assert(snapshot);
    memcpy(snapshot, t.scene.ops, bytes);
    assert(wui_tk_debug_overlay_append(&t.scene, &view, &overlay));
    assert(wui_tk_scene_is_valid(&t.scene));
    assert(t.scene.op_count > before);
    assert(memcmp(t.scene.ops, snapshot, bytes) == 0);
    free(snapshot);

    for (int i = 0; i < 5000; i++) {
        wui_tk_scene_add_rect_px(&t.scene, R(0, 0, 1, 1), wui_tk_color_from_argb32(0u));
    }
    assert(wui_tk_debug_overlay_append(&t.scene, &view, &overlay));
    assert(wui_tk_scene_is_valid(&t.scene));
    wui_tk_scene_destroy(&t.scene);
    wui_tk_widget_destroy(&root.widget);
}

#ifdef WUI_TK_ENABLE_JSON
static void json_describes_the_tree_test(void) {
    probe root, child;
    probe_init(&root, R(0, 0, 100, 100), 0xFF000000u);
    probe_init(&child, R(10, 10, 20, 20), 0xFF00FF00u);
    wui_tk_widget_set_style_identity(&child.widget, "chip", NULL, NULL);
    wui_tk_widget_set_debug_key(&child.widget, "save");
    assert(wui_tk_widget_add_child(&root.widget, &child.widget));
    traced t = {0};
    wui_tk_debug_view view = build(&t, &root.widget);

    wui_tk_json_writer j = {0};
    wui_tk_debug_write_tree(&j, &view, NULL, -1);
    char *tree = wui_tk_json_take(&j, NULL);
    assert(tree);
    assert(strstr(tree, "\"path\":\"/0\""));
    assert(strstr(tree, "\"class\":\"chip\""));
    assert(strstr(tree, "\"key\":\"save\""));
    assert(strstr(tree, "\"bounds\":[10,10,20,20]"));
    free(tree);

    wui_tk_debug_write_hit(&j, &view, wui_tk_vec2i_make(15, 15));
    char *hit = wui_tk_json_take(&j, NULL);
    assert(hit && strstr(hit, "\"target\":{\"type\":\"probe\",\"path\":\"/0\""));
    free(hit);

    child.widget.style.width = wui_tk_css_val(0.0f, WUI_TK_CSS_UNIT_GROW);
    child.widget.style.min_width = wui_tk_css_val(0.0f, WUI_TK_CSS_UNIT_MAX_CONTENT);
    wui_tk_debug_write_widget(&j, &view, &child.widget);
    char *styled = wui_tk_json_take(&j, NULL);
    assert(styled && strstr(styled, "\"width\":\"grow\""));
    assert(strstr(styled, "\"min_width\":\"max-content\""));
    free(styled);

    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_root(&surface, &root.widget);
    wui_tk_arena scratch = {0};
    wui_tk_str inspected = wui_tk_view_inspect_json(&surface, &scratch);
    assert(inspected.data != NULL && inspected.len > 0u);
    assert(strstr(inspected.data, "\"type\":\"probe\"") != NULL);
    assert(strstr(inspected.data, "\"key\":\"save\"") != NULL);
    assert(strstr(inspected.data, "\"class\":\"chip\"") != NULL);
    assert(strstr(inspected.data, "\"bounds\":[10,10,20,20]") != NULL);
    wui_tk_arena_destroy(&scratch);
    wui_tk_surface_set_root(&surface, NULL);
    assert(wui_tk_surface_finish(&surface));

    wui_tk_scene_destroy(&t.scene);
    wui_tk_widget_destroy(&root.widget);
}

static void json_writer_escapes_and_nests_test(void) {
    wui_tk_json_writer j = {0};
    wui_tk_json_obj_begin(&j);
    wui_tk_json_key(&j, "s");
    wui_tk_json_str(&j, "a\"b\\c\n\x01");
    wui_tk_json_key(&j, "a");
    wui_tk_json_arr_begin(&j);
    wui_tk_json_int(&j, -3);
    wui_tk_json_bool(&j, true);
    wui_tk_json_null(&j);
    wui_tk_json_arr_end(&j);
    wui_tk_json_obj_end(&j);
    size_t len = 0u;
    char *s = wui_tk_json_take(&j, &len);
    assert(s && strcmp(s, "{\"s\":\"a\\\"b\\\\c\\n\\u0001\",\"a\":[-3,true,null]}") == 0);
    assert(len == strlen(s));
    free(s);

    wui_tk_json_arr_begin(&j);
    assert(!wui_tk_json_take(&j, NULL));
    wui_tk_json_reset(&j);
}
#endif

static void text_run_ops_are_described_test(void) {
    wui_tk_scene s = {0};
    const wui_tk_scene_text_style st = {
        .family = "Inter, sans-serif",
        .weight = 600u,
        .italic = true,
        .size_px = 15.0f,
        .line_height_px = 20.0f,
        .color = wui_tk_color_from_argb32(0xFF102030u),
    };
    assert(wui_tk_scene_add_text_run_px(&s, R(4, 5, 60, 20), wui_tk_cstr("Run"), &st) ==
           WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&s, R(0, 0, 8, 8), wui_tk_color_from_argb32(0xFF000000u)) ==
           WUI_TK_OK);
    assert(wui_tk_rect2i_eq(wui_tk_debug_text_box(&s, &s.ops[0]), R(4, 5, 60, 20)));
    assert(wui_tk_rect2i_is_empty(wui_tk_debug_text_box(&s, &s.ops[1])));
#ifdef WUI_TK_ENABLE_JSON
    const wui_tk_debug_view view = { .name = "text-run", .scene = &s };
    wui_tk_json_writer j = {0};
    wui_tk_debug_write_scene(&j, &view, NULL);
    char *json = wui_tk_json_take(&j, NULL);
    assert(json != NULL);
    assert(strstr(json, "\"kind\":\"text\"") != NULL);
    assert(strstr(json, "\"text\":\"Run\"") != NULL);
    assert(strstr(json, "\"family\":\"Inter, sans-serif\"") != NULL);
    assert(strstr(json, "\"weight\":600") != NULL);
    assert(strstr(json, "\"italic\":true") != NULL);
    assert(strstr(json, "\"line_height\":") != NULL);
    assert(strstr(json, "\"advance\"") == NULL);
    free(json);
#endif
    wui_tk_scene_destroy(&s);
}

/* Audits measure a pixel-space text run in physical pixels with its family and slant, as the
 * renderers draw it. The fixture font draws each character as a box from 0.05 to 0.55 em
 * horizontally and 0.7 em high with a 0.6 em advance, so at a device pixel ratio of 2 a
 * 40-pixel run "HH" at x = 10 has ink from x = 12 to 56 and 28 pixels high; the synthetic
 * oblique of an italic run widens that ink, and a line height moves it down. */
static void text_run_audits_measure_physical_pixels_test(void) {
    static uint8_t font[FIXTURE_FONT_MAX_BYTES];
    const size_t len = fixture_font_build("WUI TK AUDIT FIXTURE", font, sizeof(font));
    assert(len > 0u);
    wui_tk_font_session *fonts = NULL;
    assert(wui_tk_font_new_session(&fonts) == WUI_TK_OK);
    const wui_tk_font_settings settings = {
        .hinting = WUI_TK_FONT_HINT_NONE,
        .antialias = WUI_TK_FONT_AA_GRAYSCALE,
    };
    assert(wui_tk_font_set_settings(fonts, &settings) == WUI_TK_OK);
    const wui_tk_font_attach_args args = { .role = WUI_TK_FONT_REGULAR };
    assert(wui_tk_font_attach_memory(fonts, font, len, &args) == WUI_TK_OK);
    wui_tk_font_begin_frame(fonts, 2.0f);

    wui_tk_rect2f inks[3];
    for (int k = 0; k < 3; k++) {
        wui_tk_scene s = {0};
        const wui_tk_scene_text_style st = {
            .family = "WUI TK AUDIT FIXTURE",
            .italic = (k == 1),
            .size_px = 40.0f,
            .line_height_px = (k == 2) ? 80.0f : 0.0f,
            .color = wui_tk_color_from_argb32(0xFFFFFFFFu),
        };
        assert(wui_tk_scene_add_rect_px(&s, R(0, 0, 200, 120),
                                        wui_tk_color_from_argb32(0xFF202020u)) == WUI_TK_OK);
        assert(wui_tk_scene_add_text_run_px(&s, R(10, 0, 180, 40), wui_tk_cstr("HH"), &st) ==
               WUI_TK_OK);

        wui_tk_centering_audit ca = {0};
        assert(wui_tk_audit_centering(&s, fonts, 2.0f, NULL, &ca) == WUI_TK_OK);
        assert(ca.item_count == 1u && ca.items[0].font_size == 40.0f);
        const wui_tk_rect2f ink = ca.items[0].measurement.ink;
        inks[k] = ink;
        if (k == 0) {
            assert(fabsf(ink.x - 12.0f) < 0.5f && fabsf(ink.width - 44.0f) < 0.5f);
            assert(fabsf(ink.height - 28.0f) < 0.5f);
        }
        wui_tk_centering_audit_destroy(&ca);

        /* The run sits at the top of a 120-pixel surface, so the lint reports it off center
         * with its cap box in physical pixels. */
        wui_tk_scene_lint_report lint = {0};
        assert(wui_tk_audit_scene_lint(&s, fonts, NULL, &lint) == WUI_TK_OK);
        bool reported = false;
        for (size_t i = 0u; i < lint.item_count; i++) {
            const wui_tk_scene_lint_item *it = &lint.items[i];
            if (it->kind == WUI_TK_LINT_V_CENTER && it->op_index == 1) {
                reported = true;
                assert(it->text_box.x >= 10.0f && it->text_box.width < 60.0f);
                assert(wui_tk_str_eq(it->text, WUI_TK_LIT("HH")));
            }
        }
        assert(reported);
        wui_tk_scene_lint_report_destroy(&lint);
        wui_tk_scene_destroy(&s);
    }
    /* The slant widens the ink, and an 80-pixel line height adds 20 pixels above the line. */
    assert(inks[1].width > inks[0].width + 1.0f);
    assert(fabsf(inks[2].y - (inks[0].y + 20.0f)) < 0.5f && inks[2].width == inks[0].width);

    /* Renderers skip a run without the session's role-based font system, so audits find no
     * glyphs to measure. */
    wui_tk_scene s = {0};
    const wui_tk_scene_text_style st = {
        .size_px = 40.0f,
        .color = wui_tk_color_from_argb32(0xFFFFFFFFu),
    };
    assert(wui_tk_scene_add_rect_px(&s, R(0, 0, 200, 120),
                                    wui_tk_color_from_argb32(0xFF202020u)) == WUI_TK_OK);
    assert(wui_tk_scene_add_text_run_px(&s, R(10, 0, 180, 40), wui_tk_cstr("HH"), &st) ==
           WUI_TK_OK);
    wui_tk_centering_audit ca = {0};
    assert(wui_tk_audit_centering(&s, NULL, 2.0f, NULL, &ca) == WUI_TK_OK);
    assert(ca.item_count == 0u);
    wui_tk_centering_audit_destroy(&ca);
    wui_tk_scene_destroy(&s);
    wui_tk_font_done_session(fonts);
}

static void extreme_bounds_lint_and_audit_nan_test(void) {
    probe root;
    probe_init(&root, R(INT32_MIN / 2, INT32_MIN / 2, INT32_MAX, INT32_MAX), 0xFF000000u);
    root.has_part = true;
    root.part = R(INT32_MIN / 2, INT32_MIN / 2, INT32_MAX, INT32_MAX);
    root.text = "row";
    root.text_at = wui_tk_vec2i_make(INT32_MAX - 8, INT32_MAX - 8);

    traced t = {0};
    wui_tk_debug_view view = build(&t, &root.widget);
    wui_tk_debug_lint found[8];
    (void)wui_tk_debug_lint_scene(&view, found, 8);
    wui_tk_debug_overlay overlay = {
        .flags = ~0u, .pointer = { .x = 0, .y = 0 }, .has_pointer = true,
    };
    assert(wui_tk_debug_overlay_append(&t.scene, &view, &overlay));
    assert(wui_tk_scene_is_valid(&t.scene));
    wui_tk_scene_destroy(&t.scene);
    wui_tk_widget_destroy(&root.widget);

    /* NaN glyph coordinates must still maintain strict weak ordering in audit qsort. */
    wui_tk_audit_glyph glyphs[4] = {
        { 'A', 0u, {0}, { NAN, 10.0f, 8.0f, 14.0f }, { NAN, 10.0f, 8.0f, 14.0f } },
        { 'B', 0u, {0}, { 20.0f, NAN, 8.0f, 14.0f }, { 20.0f, NAN, 8.0f, 14.0f } },
        { 'C', 0u, {0}, { 30.0f, 10.0f, 8.0f, 14.0f }, { 30.0f, 10.0f, 8.0f, 14.0f } },
        { 'D', 0u, {0}, { NAN, NAN, 8.0f, 14.0f }, { NAN, NAN, 8.0f, 14.0f } },
    };
    wui_tk_audit_text_run run = { glyphs, 4u, 0, 2, WUI_TK_FONT_REGULAR, 13.0f, WUI_TK_LIT("ABCD") };
    wui_tk_audit_shape shape = { { 0.0f, 0.0f, 200.0f, 40.0f }, 0, 1, wui_tk_rgb(40, 40, 44) };
    wui_tk_arena arena = {0};
    wui_tk_centering_audit ca = {0};
    assert(wui_tk_audit_pair_runs(&run, 1u, &shape, 1u, 1.0f, &arena, &ca) == WUI_TK_OK);
    wui_tk_arena_destroy(&arena);
}

int main(void) {
    text_run_ops_are_described_test();
    text_run_audits_measure_physical_pixels_test();
    selectors_resolve_test();
    overlay_paths_and_selectors_test();
    widget_at_matches_what_is_visible_test();
    ops_are_attributed_to_their_widget_test();
    lint_flags_off_center_text_test();
    overlay_never_breaks_the_scene_test();
#ifdef WUI_TK_ENABLE_JSON
    json_describes_the_tree_test();
    json_writer_escapes_and_nests_test();
#endif
    extreme_bounds_lint_and_audit_nan_test();
    wui_tk_ui_shutdown();
    puts("PASS: ui debug tests");
    return 0;
}
