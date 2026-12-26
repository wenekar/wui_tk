/* Shared surface, event, scene, and geometry helpers for tests/ui/ tests. */

#ifndef WUI_TK_UI_TEST_HELPERS_H
#define WUI_TK_UI_TEST_HELPERS_H

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "wui_tk/audit.h"
#include "wui_tk/color.h"
#include "wui_tk/view.h"

#define UI_TEST_SCALE_1X ((wui_tk_css_scale_ctx){ \
    .dpi_scale = 1.0f, \
    .cell_w = 8.0f, \
    .cell_h = 16.0f, \
})

static inline bool ui_test_vec_is(wui_tk_vec2i v, int32_t x, int32_t y) {
    return v.x == x && v.y == y;
}

static inline bool ui_test_rect_is(
    wui_tk_rect2i r, int32_t x, int32_t y, int32_t w, int32_t h) {
    return r.x == x && r.y == y && r.width == w && r.height == h;
}

static inline void ui_test_parse_css(wui_tk_css_sheet *sheet, const char *css) {
    assert(wui_tk_css_parse(sheet, wui_tk_cstr(css)) == WUI_TK_OK);
}

static inline void ui_test_show(
    wui_tk_surface *surface,
    wui_tk_widget *root,
    const wui_tk_css_sheet *sheet,
    wui_tk_vec2i size) {
    wui_tk_surface_init(surface, NULL, NULL);
    if (sheet) {
        wui_tk_surface_set_sheet(surface, sheet);
    }
    assert(wui_tk_surface_set_root(surface, root));
    wui_tk_surface_set_scale(surface, UI_TEST_SCALE_1X);
    wui_tk_surface_resize(surface, size);
}

static inline void ui_test_finish(
    wui_tk_surface *surface,
    wui_tk_widget *root,
    wui_tk_css_sheet *sheet) {
    wui_tk_surface_destroy(surface);
    if (root) {
        wui_tk_widget_destroy(root);
    }
    if (sheet) {
        wui_tk_css_sheet_clear(sheet);
    }
}

static inline bool ui_test_build_scene(wui_tk_widget *root, wui_tk_scene *scene) {
    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    bool ok = wui_tk_surface_set_root(&surface, root);
    bool valid = ok && wui_tk_surface_build_scene(&surface, scene) == WUI_TK_OK;
    wui_tk_surface_destroy(&surface);
    return valid;
}

static inline bool ui_test_scene_has_color(const wui_tk_scene *scene, uint32_t argb) {
    for (uint32_t i = 0u; i < scene->op_count; i++) {
        if (wui_tk_color_to_argb32(scene->ops[i].color0) == argb) {
            return true;
        }
    }
    return false;
}

static inline const wui_tk_scene_op *ui_test_find_grid_text(
    const wui_tk_scene *scene, const char *text) {
    size_t len = strlen(text);
    for (uint32_t i = 0u; i < scene->op_count; i++) {
        const wui_tk_scene_op *op = &scene->ops[i];
        wui_tk_str t = wui_tk_scene_op_text(scene, op);
        if (op->kind == WUI_TK_OP_GRID_TEXT && t.len == len &&
            memcmp(t.data, text, len) == 0) {
            return op;
        }
    }
    return NULL;
}

static inline bool ui_test_scene_has_text(const wui_tk_scene *scene, const char *text) {
    return ui_test_find_grid_text(scene, text) != NULL;
}

static inline bool ui_test_pointer_ex(
    wui_tk_surface *surface,
    uint32_t kind,
    wui_tk_vec2i pos,
    uint32_t button,
    uint32_t mods,
    uint8_t clicks,
    uint64_t time_ms) {
    wui_tk_ui_event ev = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = kind,
            .pos = pos,
            .button = button,
            .mods = mods,
            .clicks = clicks,
        },
        time_ms);
    return wui_tk_surface_dispatch(surface, &ev);
}

static inline bool ui_test_pointer(
    wui_tk_surface *surface, uint32_t kind, int32_t x, int32_t y, uint32_t button) {
    return ui_test_pointer_ex(
        surface, kind, wui_tk_vec2i_make(x, y), button, 0u, 0u, 0u);
}

static inline bool ui_test_motion(
    wui_tk_surface *surface, int32_t x, int32_t y, uint64_t time_ms) {
    return ui_test_pointer_ex(
        surface, WUI_TK_POINTER_MOTION, wui_tk_vec2i_make(x, y), 0u, 0u, 0u, time_ms);
}

static inline bool ui_test_leave(wui_tk_surface *surface, uint64_t time_ms) {
    return ui_test_pointer_ex(
        surface, WUI_TK_POINTER_LEAVE, wui_tk_vec2i_make(0, 0), 0u, 0u, 0u, time_ms);
}

static inline void ui_test_click_ex(
    wui_tk_surface *surface,
    wui_tk_vec2i pos,
    uint32_t button,
    uint32_t mods,
    uint8_t clicks,
    uint64_t time_ms) {
    (void)ui_test_pointer_ex(surface, WUI_TK_POINTER_PRESS, pos, button, mods, clicks, time_ms);
    (void)ui_test_pointer_ex(
        surface, WUI_TK_POINTER_RELEASE, pos, button, mods, clicks, time_ms + 1u);
}

static inline void ui_test_click(wui_tk_surface *surface, wui_tk_vec2i pos) {
    ui_test_click_ex(surface, pos, 0u, 0u, 0u, 0u);
}

static inline bool ui_test_wheel(
    wui_tk_surface *surface, int32_t x, int32_t y, uint32_t button, float delta, uint32_t mods) {
    wui_tk_ui_event ev = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_SCROLL,
            .pos = wui_tk_vec2i_make(x, y),
            .button = button,
            .scroll_delta = delta,
            .scroll_lines = delta > 0.0f ? 1 : -1,
            .mods = mods,
        },
        0u);
    return wui_tk_surface_dispatch(surface, &ev);
}

static inline bool ui_test_key_ex(
    wui_tk_surface *surface, wui_tk_ui_key key, uint32_t text, uint32_t mods) {
    wui_tk_ui_event ev = wui_tk_ui_event_key(
        (wui_tk_key_event){
            .key = (uint8_t)key,
            .text = text,
            .mods = mods,
            .pressed = 1u,
            .action = WUI_TK_UI_KEY_PRESS,
        },
        0u);
    return wui_tk_surface_dispatch(surface, &ev);
}

static inline bool ui_test_key(wui_tk_surface *surface, wui_tk_ui_key key) {
    return ui_test_key_ex(surface, key, 0u, 0u);
}

static inline bool ui_test_text(wui_tk_surface *surface, const char *text) {
    wui_tk_ui_event ev = wui_tk_ui_event_text(text, strlen(text), 0u);
    return wui_tk_surface_dispatch(surface, &ev);
}

static inline wui_tk_vec2i ui_test_rect_center(wui_tk_rect2i r) {
    return wui_tk_vec2i_make(r.x + r.width / 2, r.y + r.height / 2);
}

static inline void ui_test_lint_scene(wui_tk_surface *surface, wui_tk_widget *root) {
    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(surface, &scene) == WUI_TK_OK);
    wui_tk_debug_view view = {
        .root = root,
        .surface = surface,
        .scene = &scene,
    };
    assert(wui_tk_debug_lint_scene(&view, NULL, 0) == 0);
    wui_tk_scene_destroy(&scene);
}

#endif
