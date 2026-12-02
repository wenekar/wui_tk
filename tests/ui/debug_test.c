#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wui_tk/audit.h"
#include "wui_tk/color.h"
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
    .paint = probe_paint,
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
    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    bool ok = wui_tk_surface_set_root(&surface, root);
    bool valid = ok && wui_tk_surface_build_scene(&surface, scene) == WUI_TK_OK;
    wui_tk_surface_destroy(&surface);
    return valid;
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

int main(void) {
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
    wui_tk_ui_shutdown();
    puts("PASS: ui debug tests");
    return 0;
}
