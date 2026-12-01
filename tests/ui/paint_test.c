#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "wui_tk/color.h"
#include "wui_tk/damage.h"
#include "wui_tk/font.h"
#include "wui_tk/imm.h"
#include "wui_tk/scene.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

typedef struct paint_probe {
    uint32_t color;
    bool clip;
    bool unbalanced;
} paint_probe;

static void paint_probe_widget(
    const wui_tk_widget *widget,
    wui_tk_paint_context *paint) {
    const paint_probe *probe = (const paint_probe *)widget->userdata;
    wui_tk_rect2i r = wui_tk_rect2i_make(1, 2, 3, 4);
    if (probe->clip) {
        assert(wui_tk_paint_push_clip(
            paint, wui_tk_rect2i_make(0, 0, paint->size.x, paint->size.y)));
    }
    assert(wui_tk_paint_rect(paint, r, wui_tk_color_from_argb32(probe->color)));
    if (probe->clip && !probe->unbalanced) {
        assert(wui_tk_paint_pop_clip(paint));
    }
}

static const wui_tk_widget_ops PAINT_OPS = {
    .paint = paint_probe_widget,
};

static bool build_scene(wui_tk_widget *root, wui_tk_scene *scene) {
    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_root(&surface, root);
    bool valid = wui_tk_surface_build_scene(&surface, scene) == WUI_TK_OK;
    wui_tk_surface_destroy(&surface);
    return valid;
}

static void paint_order_translation_test(void) {
    paint_probe parent_probe = { .color = 0xFF000001u };
    paint_probe child_probe = { .color = 0xFF000002u };
    wui_tk_widget parent = {0};
    wui_tk_widget child = {0};
    wui_tk_widget_init(&parent, &PAINT_OPS, &parent_probe);
    wui_tk_widget_init(&child, &PAINT_OPS, &child_probe);
    assert(wui_tk_widget_add_child(&parent, &child));
    wui_tk_widget_place(&parent, wui_tk_rect2i_make(10, 20, 80, 60));
    child.bounds = wui_tk_rect2i_make(30, 50, 20, 10);

    wui_tk_scene scene = {0};
    assert(build_scene(&parent, &scene));
    assert(scene.op_count == 2u);
    assert(scene.ops[0].kind == WUI_TK_OP_RECT);
    assert(scene.ops[0].bounds_px.x == 11 && scene.ops[0].bounds_px.y == 22);
    assert(wui_tk_color_to_argb32(scene.ops[0].color0) == parent_probe.color);
    assert(scene.ops[1].bounds_px.x == 31 && scene.ops[1].bounds_px.y == 52);
    assert(wui_tk_color_to_argb32(scene.ops[1].color0) == child_probe.color);

    wui_tk_scene_destroy(&scene);
    wui_tk_widget_destroy(&parent);
}

static void clipping_and_zero_test(void) {
    wui_tk_scene scene = {0};
    assert(build_scene(NULL, &scene));
    assert(scene.op_count == 0u);

    paint_probe probe = { .color = 1u, .clip = true };
    wui_tk_widget widget = {0};
    wui_tk_widget_init(&widget, &PAINT_OPS, &probe);
    wui_tk_widget_place(&widget, wui_tk_rect2i_make(4, 5, 8, 9));
    assert(build_scene(&widget, &scene));
    assert(scene.op_count == 3u);
    assert(scene.ops[0].kind == WUI_TK_OP_PUSH_CLIP);
    assert(scene.ops[0].bounds_px.x == 4 && scene.ops[0].bounds_px.y == 5);
    assert(scene.ops[1].kind == WUI_TK_OP_RECT);
    assert(scene.ops[2].kind == WUI_TK_OP_POP_CLIP);

    probe.unbalanced = true;
    assert(!build_scene(&widget, &scene));
    wui_tk_scene_destroy(&scene);
    wui_tk_widget_destroy(&widget);
}

static bool damage_covers(const wui_tk_damage *damage, wui_tk_rect2i r) {
    for (int32_t i = 0; i < damage->count; i++) {
        wui_tk_rect2i d = damage->rects[i];
        if (d.x <= r.x && d.y <= r.y &&
            d.x + d.width >= r.x + r.width &&
            d.y + d.height >= r.y + r.height) {
            return true;
        }
    }
    return false;
}

static bool damage_within(const wui_tk_damage *damage, wui_tk_rect2i r) {
    if (wui_tk_damage_is_all(damage)) {
        return false;
    }
    for (int32_t i = 0; i < damage->count; i++) {
        wui_tk_rect2i d = damage->rects[i];
        if (d.x < r.x || d.y < r.y ||
            d.x + d.width > r.x + r.width ||
            d.y + d.height > r.y + r.height) {
            return false;
        }
    }
    return true;
}

static wui_tk_damage track(
    wui_tk_damage_tracker *t,
    wui_tk_scene *scene,
    wui_tk_widget *root) {
    assert(build_scene(root, scene));
    wui_tk_damage d;
    wui_tk_damage_track(t, scene, &d);
    return d;
}

static wui_tk_rect2i label_text(wui_tk_widget *widget, wui_tk_rect2i *ink) {
    wui_tk_scene scene = {0};
    assert(build_scene(widget, &scene));
    wui_tk_rect2i box = {0};
    for (uint32_t i = 0u; i < scene.op_count; i++) {
        if (scene.ops[i].kind == WUI_TK_OP_GRID_TEXT) {
            box = wui_tk_scene_grid_text_box(&scene, &scene.ops[i]);
            if (ink) {
                *ink = wui_tk_scene_grid_text_ink(&scene, &scene.ops[i]);
            }
            break;
        }
    }
    assert(!wui_tk_rect2i_is_empty(box));
    wui_tk_scene_destroy(&scene);
    return box;
}

static void label_text_damage_test(void) {
    wui_tk_label label = {0};
    wui_tk_label_init(&label);
    wui_tk_widget_place(&label.widget, wui_tk_rect2i_make(20, 12, 400, 20));
    wui_tk_damage_tracker t = {0};
    wui_tk_scene scene = {0};
    track(&t, &scene, &label.widget);
    wui_tk_label_set_text(&label, "A long label");
    wui_tk_rect2i near = {0};
    wui_tk_rect2i long_text = label_text(&label.widget, &near);
    wui_tk_damage d = track(&t, &scene, &label.widget);
    assert(damage_covers(&d, long_text));
    assert(damage_within(&d, near));

    wui_tk_label_set_text(&label, "x");
    wui_tk_rect2i short_text = label_text(&label.widget, NULL);
    d = track(&t, &scene, &label.widget);
    assert(damage_covers(&d, long_text));
    assert(damage_within(&d, near));

    wui_tk_label_set_text(&label, "");
    d = track(&t, &scene, &label.widget);
    assert(damage_covers(&d, short_text));

    d = track(&t, &scene, &label.widget);
    assert(wui_tk_damage_is_empty(&d));
    wui_tk_damage_tracker_destroy(&t);
    wui_tk_scene_destroy(&scene);
    wui_tk_widget_destroy(&label.widget);
}

static void moved_widget_damage_test(void) {
    paint_probe probe = { .color = 0xFF000003u };
    wui_tk_widget widget = {0};
    wui_tk_widget_init(&widget, &PAINT_OPS, &probe);
    wui_tk_widget_place(&widget, wui_tk_rect2i_make(1, 2, 10, 20));
    wui_tk_damage_tracker t = {0};
    wui_tk_scene scene = {0};
    track(&t, &scene, &widget);
    wui_tk_damage d = track(&t, &scene, &widget);
    assert(wui_tk_damage_is_empty(&d));

    wui_tk_widget_place(&widget, wui_tk_rect2i_make(50, 60, 10, 20));
    d = track(&t, &scene, &widget);
    assert(damage_covers(&d, wui_tk_rect2i_make(2, 4, 3, 4)));
    assert(damage_covers(&d, wui_tk_rect2i_make(51, 62, 3, 4)));
    wui_tk_damage_tracker_destroy(&t);
    wui_tk_scene_destroy(&scene);
    wui_tk_widget_destroy(&widget);
}

typedef struct box_probe {
    wui_tk_paint_box_style box;
    wui_tk_rect2i fill;
    int32_t stroke_w;
    wui_tk_color stroke_color;
} box_probe;

static void box_probe_paint(
    const wui_tk_widget *widget,
    wui_tk_paint_context *paint) {
    box_probe *probe = (box_probe *)widget->userdata;
    wui_tk_rect2i bounds = wui_tk_paint_bounds(paint);
    assert(wui_tk_paint_box(paint, bounds, &probe->box, &probe->fill));
    if (probe->stroke_w > 0) {
        assert(wui_tk_paint_rect_stroke(
            paint, bounds, probe->stroke_w, probe->stroke_color));
    }
}

static const wui_tk_widget_ops BOX_PROBE_OPS = {
    .paint = box_probe_paint,
};

static void paint_box_and_stroke_test(void) {
    box_probe probe = {
        .box = {
            .bg_color = wui_tk_color_from_argb32(0xFF445566u),
            .border_color = wui_tk_color_from_argb32(0xFF112233u),
            .border_width = 2,
            .radius = 6,
        },
        .stroke_w = 2,
        .stroke_color = wui_tk_color_from_argb32(0xFFABCDEFu),
    };
    wui_tk_widget widget = {0};
    wui_tk_widget_init(&widget, &BOX_PROBE_OPS, &probe);
    wui_tk_widget_place(&widget, wui_tk_rect2i_make(10, 20, 40, 24));
    wui_tk_scene scene = {0};
    assert(build_scene(&widget, &scene));
    assert(wui_tk_rect2i_eq(probe.fill, wui_tk_rect2i_make(2, 2, 36, 20)));
    assert(scene.op_count == 6u);
    assert(scene.ops[0].kind == WUI_TK_OP_RECT &&
           scene.ops[0].corner_radii[0] == 6.0f &&
           wui_tk_color_to_argb32(scene.ops[0].color0) == 0xFF112233u &&
           wui_tk_rect2i_eq(scene.ops[0].bounds_px, wui_tk_rect2i_make(10, 20, 40, 24)));
    assert(scene.ops[1].kind == WUI_TK_OP_RECT &&
           scene.ops[1].corner_radii[0] == 4.0f &&
           wui_tk_color_to_argb32(scene.ops[1].color0) == 0xFF445566u &&
           wui_tk_rect2i_eq(scene.ops[1].bounds_px, wui_tk_rect2i_make(12, 22, 36, 20)));
    for (int i = 2; i < 6; i++) {
        assert(scene.ops[i].kind == WUI_TK_OP_RECT);
        assert(wui_tk_color_to_argb32(scene.ops[i].color0) == 0xFFABCDEFu);
        for (int j = i + 1; j < 6; j++) {
            assert(wui_tk_rect2i_is_empty(wui_tk_rect2i_intersect(
                scene.ops[i].bounds_px, scene.ops[j].bounds_px)));
        }
    }

    probe.stroke_w = 0;
    probe.box.border_width = 3;
    probe.box.radius = 2;
    wui_tk_widget_invalidate_flags(&widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    assert(build_scene(&widget, &scene));
    assert(scene.op_count == 2u);
    assert(scene.ops[0].kind == WUI_TK_OP_RECT && scene.ops[0].corner_radii[0] == 2.0f);
    assert(scene.ops[1].kind == WUI_TK_OP_RECT && scene.ops[1].corner_radii[0] == 0.0f);

    probe.box.bg_color = wui_tk_color_from_argb32(0x00445566u);
    wui_tk_widget_invalidate_flags(&widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    assert(build_scene(&widget, &scene));
    assert(scene.op_count == 1u && !wui_tk_rect2i_is_empty(probe.fill));

    probe.box.bg_color = wui_tk_color_from_argb32(0xFF445566u);
    probe.box.border_width = 12;
    wui_tk_widget_invalidate_flags(&widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    assert(build_scene(&widget, &scene));
    assert(scene.op_count == 1u && wui_tk_rect2i_is_empty(probe.fill));

    probe.box.bg_color = wui_tk_color_from_argb32(0x80445566u);
    probe.box.border_width = 2;
    probe.box.radius = 0;
    wui_tk_widget_invalidate_flags(&widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    assert(build_scene(&widget, &scene));
    assert(scene.op_count == 5u);
    assert(wui_tk_rect2i_eq(probe.fill, wui_tk_rect2i_make(2, 2, 36, 20)));
    assert(scene.ops[4].kind == WUI_TK_OP_RECT &&
           wui_tk_color_to_argb32(scene.ops[4].color0) == 0x80445566u &&
           wui_tk_rect2i_eq(scene.ops[4].bounds_px, wui_tk_rect2i_make(12, 22, 36, 20)));
    for (int i = 0; i < 4; i++) {
        assert(scene.ops[i].kind == WUI_TK_OP_RECT);
        assert(wui_tk_color_to_argb32(scene.ops[i].color0) == 0xFF112233u);
        assert(wui_tk_rect2i_is_empty(wui_tk_rect2i_intersect(
            scene.ops[i].bounds_px, scene.ops[4].bounds_px)));
    }

    wui_tk_paint_context pctx = { .scene = &scene, .size = { .x = 20, .y = 10 } };
    assert(!wui_tk_paint_box(NULL, wui_tk_rect2i_make(0, 0, 10, 10), &probe.box, NULL));
    assert(!wui_tk_paint_box(&pctx, wui_tk_rect2i_make(0, 0, 10, 10), NULL, NULL));
    assert(wui_tk_paint_box(&pctx, (wui_tk_rect2i){0}, &probe.box, NULL));

    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".a { background: #00ff00; border-color: #ff0000; border-width: 2px; "
        "border-radius: 5px; opacity: 0.5; }"
        ".b { background: #112233; border-width: 4px; }")) == WUI_TK_OK);
    wui_tk_css_style a = {0}, b = {0};
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("a"), ((wui_tk_str){0}), ((wui_tk_str){0}), 0u, &a);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("b"), ((wui_tk_str){0}), ((wui_tk_str){0}), 0u, &b);
    wui_tk_paint_box_style ba = wui_tk_paint_box_style_of(&a, NULL);
    wui_tk_paint_box_style bb = wui_tk_paint_box_style_of(&b, NULL);
    assert(ba.border_width == 2 && ba.radius == 5);
    assert((wui_tk_color_to_argb32(ba.bg_color) >> 24) == 0x80u &&
           (wui_tk_color_to_argb32(ba.border_color) >> 24) == 0x80u);
    assert(bb.border_width == 0 && wui_tk_color_to_argb32(bb.bg_color) == 0xFF112233u);

    wui_tk_css_sheet_clear(&sheet);
    wui_tk_scene_destroy(&scene);
    wui_tk_widget_destroy(&widget);
}

static void selected_icon_button_paint_test(void) {
    wui_tk_slice slice = {0};
    wui_tk_rect2f frame = wui_tk_rect2f_make(0, 0, 32, 24);
    const uint32_t selection[] = {
        WUI_TK_STATE_SELECTED,
        WUI_TK_STATE_SELECTED | WUI_TK_STATE_SOLID_SELECTED,
    };
    for (size_t i = 0; i < sizeof(selection) / sizeof(selection[0]); ++i) {
        const uint32_t states[] = {
            selection[i],
            selection[i] | WUI_TK_STATE_HOVERED,
            selection[i] | WUI_TK_STATE_HOVERED | WUI_TK_STATE_ACTIVE,
        };
        uint32_t colors[3];
        for (size_t j = 0; j < sizeof(states) / sizeof(states[0]); ++j) {
            assert(wui_tk_slice_reset(&slice, frame) == WUI_TK_OK);
            assert(wui_tk_paint_icon_button(&slice, NULL, NULL, frame, WUI_TK_LIT("x"),
                states[j]) == WUI_TK_OK);
            assert(slice.op_count > 0 && slice.ops[0].kind == WUI_TK_OP_RECT);
            colors[j] = wui_tk_color_to_argb32(slice.ops[0].color0);
        }
        assert(colors[0] != colors[1] && colors[0] != colors[2] && colors[1] != colors[2]);
    }
    wui_tk_slice_destroy(&slice);
}

static void checked_checkbox_paint_test(void) {
    wui_tk_slice slice = {0};
    wui_tk_rect2f frame = wui_tk_rect2f_make(0, 0, 80, 24);
    wui_tk_palette palette = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    const uint32_t states[] = {
        WUI_TK_STATE_CHECKED,
        WUI_TK_STATE_CHECKED | WUI_TK_STATE_HOVERED,
        WUI_TK_STATE_CHECKED | WUI_TK_STATE_HOVERED |
            WUI_TK_STATE_ACTIVE | WUI_TK_STATE_FOCUSED,
    };
    const wui_tk_color fills[] = {palette.action, palette.action_hover, palette.action_active};
    for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); ++i) {
        assert(wui_tk_slice_reset(&slice, frame) == WUI_TK_OK);
        assert(wui_tk_paint_checkbox(&slice, &palette, NULL, frame, WUI_TK_LIT(""),
            states[i]) == WUI_TK_OK);
        assert(slice.op_count > 1 && slice.ops[0].kind == WUI_TK_OP_RECT);
        assert(wui_tk_color_to_argb32(slice.ops[0].color0) == wui_tk_color_to_argb32(fills[i]));
        wui_tk_color border = i == 2 ? palette.accent_hover : palette.accent;
        assert(wui_tk_color_to_argb32(slice.ops[0].border_color0) == wui_tk_color_to_argb32(border));
    }
    wui_tk_slice_destroy(&slice);
}

static void immediate_button_focus_test(void) {
    wui_tk_imm_ctx imm = {0};
    wui_tk_scene scene = {0};
    wui_tk_rect2f viewport = wui_tk_rect2f_make(0, 0, 320, 200);
    wui_tk_rect2f button = {0};
    wui_tk_id button_id = 0u;
    /* Frames 1 and 2 click the button, which draws no focus border. Frame 3
       focuses the button as a field, and the click outside it in frame 4
       clears that focus. */
    const bool focused[] = {false, false, false, true, false};
    for (size_t i = 0; i < sizeof(focused) / sizeof(focused[0]); ++i) {
        wui_tk_imm_input input = {.now_ms = i * 16u};
        input.mouse_pos = i == 1 || i == 2
            ? wui_tk_rect2f_center(button) : wui_tk_vec2f_make(300, 180);
        input.mouse_clicked[WUI_TK_MOUSE_LEFT] = i == 1 || i == 4;
        input.mouse_down[WUI_TK_MOUSE_LEFT] = input.mouse_clicked[WUI_TK_MOUSE_LEFT];
        input.mouse_released[WUI_TK_MOUSE_LEFT] = i == 2;
        if (i == 3) {
            wui_tk_imm_set_focused_field_id(&imm, button_id);
        }
        assert(wui_tk_imm_begin_frame(&imm, &scene, viewport, &input) == WUI_TK_OK);
        assert(wui_tk_imm_begin_slice(&imm, NULL, viewport) == WUI_TK_OK);
        (void)wui_tk_imm_primary_button(&imm, WUI_TK_LIT("Apply"), wui_tk_vec2f_make(80, 24));
        button = wui_tk_imm_last_item_rect(&imm);
        button_id = wui_tk_imm_last_item_id(&imm);
        assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);
        bool has_border = false;
        for (uint32_t j = 0; j < scene.op_count; ++j) {
            if (scene.ops[j].kind == WUI_TK_OP_RECT && scene.ops[j].border_color0.a > 0) {
                has_border = true;
            }
        }
        assert(has_border == focused[i]);
    }
    wui_tk_imm_destroy(&imm);
    wui_tk_scene_destroy(&scene);
}

static void immediate_advanced_toggle_paint_test(void) {
    wui_tk_imm_ctx imm = {0};
    wui_tk_scene scene = {0};
    wui_tk_rect2f viewport = wui_tk_rect2f_make(0, 0, 320, 200);
    wui_tk_rect2f link = {0};
    bool open = true;
    wui_tk_palette palette = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    const wui_tk_color underline[] = {palette.accent, palette.accent_hover, palette.action_active};
    for (size_t i = 0; i < sizeof(underline) / sizeof(underline[0]); ++i) {
        wui_tk_imm_input input = {.now_ms = i * 16u};
        input.mouse_pos = i ? wui_tk_rect2f_center(link) : wui_tk_vec2f_make(300, 180);
        input.mouse_down[WUI_TK_MOUSE_LEFT] = i == 2;
        input.mouse_clicked[WUI_TK_MOUSE_LEFT] = i == 2;
        assert(wui_tk_imm_begin_frame(&imm, &scene, viewport, &input) == WUI_TK_OK);
        assert(wui_tk_imm_begin_slice(&imm, NULL, viewport) == WUI_TK_OK);
        assert(wui_tk_imm_show_advanced_toggle(&imm, WUI_TK_LIT("advanced"),
            WUI_TK_LIT("Show advanced"), WUI_TK_LIT("Hide advanced"), &open) == (i != 2));
        link = wui_tk_imm_last_item_rect(&imm);
        assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);
        bool found = false;
        for (uint32_t j = 0; j < scene.op_count; ++j) {
            const wui_tk_scene_op *op = &scene.ops[j];
            if (op->kind == WUI_TK_OP_RECT && op->bounds.height == 2.0f &&
                wui_tk_color_to_argb32(op->color0) == wui_tk_color_to_argb32(underline[i])) {
                found = true;
                break;
            }
        }
        assert(found);
    }
    wui_tk_imm_destroy(&imm);
    wui_tk_scene_destroy(&scene);
}

static void selected_tab_paint_test(void) {
    wui_tk_slice slice = {0};
    wui_tk_rect2f frame = wui_tk_rect2f_make(0, 0, 80, 24);
    wui_tk_palette palette = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    const uint32_t states[] = {
        WUI_TK_STATE_SELECTED,
        WUI_TK_STATE_SELECTED | WUI_TK_STATE_HOVERED,
        WUI_TK_STATE_SELECTED | WUI_TK_STATE_HOVERED |
            WUI_TK_STATE_ACTIVE | WUI_TK_STATE_FOCUSED,
    };
    uint8_t previous_alpha = 0;
    for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); ++i) {
        assert(wui_tk_slice_reset(&slice, frame) == WUI_TK_OK);
        assert(wui_tk_paint_tab(&slice, &palette, NULL, frame, WUI_TK_LIT("Tab"),
            states[i]) == WUI_TK_OK);
        assert(slice.op_count >= 2 && slice.ops[0].kind == WUI_TK_OP_RECT);
        assert(slice.ops[0].color0.a > previous_alpha);
        previous_alpha = slice.ops[0].color0.a;
        assert(slice.ops[1].kind == WUI_TK_OP_RECT);
        assert(wui_tk_color_to_argb32(slice.ops[1].color0) == wui_tk_color_to_argb32(palette.accent));
        assert((slice.ops[0].border_color0.a != 0u) == (i == 2));
    }
    wui_tk_slice_destroy(&slice);
}

static void immediate_combo_paint_test(void) {
    wui_tk_imm_ctx imm = {0};
    wui_tk_scene scene = {0};
    wui_tk_rect2f viewport = wui_tk_rect2f_make(0, 0, 320, 240);
    wui_tk_rect2f trigger = {0};
    wui_tk_palette palette = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    wui_tk_color expanded = wui_tk_color_lighten(palette.field, 0.04f);
    const wui_tk_color fills[] = {
        palette.field, wui_tk_color_lighten(palette.field, 0.06f),
        wui_tk_color_lighten(expanded, 0.12f), wui_tk_color_lighten(expanded, 0.06f), expanded,
    };
    for (size_t i = 0; i < sizeof(fills) / sizeof(fills[0]); ++i) {
        wui_tk_imm_input input = {.now_ms = i * 16u};
        input.mouse_pos = i > 0 && i < 4
            ? wui_tk_rect2f_center(trigger) : wui_tk_vec2f_make(310, 0);
        input.mouse_clicked[WUI_TK_MOUSE_LEFT] = i == 2;
        input.mouse_down[WUI_TK_MOUSE_LEFT] = i == 2;
        input.mouse_released[WUI_TK_MOUSE_LEFT] = i == 3;
        assert(wui_tk_imm_begin_frame(&imm, &scene, viewport, &input) == WUI_TK_OK);
        assert(wui_tk_imm_begin_slice(&imm, NULL, viewport) == WUI_TK_OK);
        bool open = wui_tk_imm_begin_combo(&imm, WUI_TK_LIT("##choice"), WUI_TK_LIT("Choice"));
        assert(open == (i >= 2));
        if (open) wui_tk_imm_end_combo(&imm);
        trigger = wui_tk_imm_last_item_rect(&imm);
        assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);
        const wui_tk_scene_op *paint = NULL;
        for (uint32_t j = 0; j < scene.op_count; ++j) {
            if (scene.ops[j].kind == WUI_TK_OP_RECT) {
                paint = &scene.ops[j];
                break;
            }
        }
        assert(paint && wui_tk_color_to_argb32(paint->color0) == wui_tk_color_to_argb32(fills[i]));
        wui_tk_color border = i >= 2 ? palette.accent : palette.border_strong;
        assert(wui_tk_color_to_argb32(paint->border_color0) == wui_tk_color_to_argb32(border));
    }
    wui_tk_imm_destroy(&imm);
    wui_tk_scene_destroy(&scene);
}

static void immediate_selectable_paint_test(void) {
    wui_tk_imm_ctx imm = {0};
    wui_tk_scene scene = {0};
    wui_tk_rect2f viewport = wui_tk_rect2f_make(0, 0, 320, 200);
    wui_tk_rect2f row = {0};
    wui_tk_palette palette = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    const wui_tk_color fills[] = {
        palette.surface_raised, wui_tk_color_lighten(palette.surface_raised, 0.07f),
        wui_tk_color_lighten(palette.surface_raised, 0.14f),
    };
    for (size_t i = 0; i < sizeof(fills) / sizeof(fills[0]); ++i) {
        wui_tk_imm_input input = {.now_ms = i * 16u};
        input.mouse_pos = i ? wui_tk_rect2f_center(row) : wui_tk_vec2f_make(300, 180);
        input.mouse_clicked[WUI_TK_MOUSE_LEFT] = i == 2;
        input.mouse_down[WUI_TK_MOUSE_LEFT] = i == 2;
        assert(wui_tk_imm_begin_frame(&imm, &scene, viewport, &input) == WUI_TK_OK);
        wui_tk_imm_set_motion_preset(&imm, WUI_TK_MOTION_OFF);
        assert(wui_tk_imm_begin_slice(&imm, NULL, viewport) == WUI_TK_OK);
        (void)wui_tk_imm_selectable(&imm, WUI_TK_LIT("Selected"), true, wui_tk_vec2f_make(80, 24));
        row = wui_tk_imm_last_item_rect(&imm);
        assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);
        bool found = false;
        for (uint32_t j = 0; j < scene.instance_count; ++j) {
            const wui_tk_instance *instance = &scene.instances[j];
            if (wui_tk_color_to_argb32(instance->fill_to) == wui_tk_color_to_argb32(fills[i])) {
                assert(instance->border_width_q4 == 0u);
                found = true;
                break;
            }
        }
        assert(found);
    }
    wui_tk_imm_destroy(&imm);
    wui_tk_scene_destroy(&scene);
}

static void immediate_selectable_focus_border_test(void) {
    wui_tk_imm_ctx imm = {0};
    wui_tk_scene scene = {0};
    wui_tk_rect2f viewport = wui_tk_rect2f_make(0, 0, 320, 200);
    wui_tk_metrics metrics = wui_tk_metrics_default(1.25f);
    wui_tk_id row_id = 0u;
    for (size_t i = 0; i < 2; ++i) {
        wui_tk_imm_input input = {.now_ms = i * 16u, .mouse_pos = wui_tk_vec2f_make(300, 180)};
        if (i == 1) {
            wui_tk_imm_set_focused_field_id(&imm, row_id);
        }
        assert(wui_tk_imm_begin_frame(&imm, &scene, viewport, &input) == WUI_TK_OK);
        wui_tk_imm_set_metrics(&imm, &metrics);
        wui_tk_imm_set_motion_preset(&imm, WUI_TK_MOTION_OFF);
        assert(wui_tk_imm_begin_slice(&imm, NULL, viewport) == WUI_TK_OK);
        (void)wui_tk_imm_selectable(&imm, WUI_TK_LIT("Row"), false, wui_tk_vec2f_make(80, 24));
        row_id = wui_tk_imm_last_item_id(&imm);
        assert(wui_tk_imm_end_frame(&imm) == WUI_TK_OK);
    }
    /* At 125% scale the focus border is one whole device pixel, not 1.25. */
    bool found = false;
    for (uint32_t j = 0; j < scene.instance_count; ++j) {
        if (scene.instances[j].border_width_q4 != 0u) {
            assert(scene.instances[j].border_width_q4 == wui_tk_to_fixed_q4(1.0f));
            found = true;
        }
    }
    assert(found);
    wui_tk_imm_destroy(&imm);
    wui_tk_scene_destroy(&scene);
}

static void checked_menu_item_paint_test(void) {
    wui_tk_slice slice = {0};
    wui_tk_rect2f frame = wui_tk_rect2f_make(0, 0, 120, 24);
    wui_tk_palette palette = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    const uint32_t states[] = {
        WUI_TK_STATE_CHECKED | WUI_TK_STATE_HOVERED,
        WUI_TK_STATE_CHECKED | WUI_TK_STATE_HOVERED | WUI_TK_STATE_ACTIVE | WUI_TK_STATE_FOCUSED,
    };
    const wui_tk_color fills[] = {palette.surface_hover, wui_tk_color_lighten(palette.surface_hover, 0.12f)};
    for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); ++i) {
        assert(wui_tk_slice_reset(&slice, frame) == WUI_TK_OK);
        assert(wui_tk_paint_menu_item(&slice, &palette, NULL, frame, WUI_TK_LIT("Wrap"),
            WUI_TK_LIT(""), states[i]) == WUI_TK_OK);
        assert(slice.op_count >= 3 && slice.ops[0].kind == WUI_TK_OP_RECT);
        assert(wui_tk_color_to_argb32(slice.ops[0].color0) == wui_tk_color_to_argb32(fills[i]));
        assert((slice.ops[0].border_color0.a != 0u) == (i == 1));
        assert(slice.ops[1].kind == WUI_TK_OP_TEXT_RUN);
        assert(wui_tk_color_to_argb32(slice.ops[1].color0) == wui_tk_color_to_argb32(palette.accent));
    }
    wui_tk_slice_destroy(&slice);
}

int main(void) {
    selected_icon_button_paint_test();
    immediate_button_focus_test();
    checked_checkbox_paint_test();
    immediate_advanced_toggle_paint_test();
    selected_tab_paint_test();
    immediate_combo_paint_test();
    immediate_selectable_paint_test();
    immediate_selectable_focus_border_test();
    checked_menu_item_paint_test();
    paint_order_translation_test();
    clipping_and_zero_test();
    label_text_damage_test();
    moved_widget_damage_test();
    paint_box_and_stroke_test();
    wui_tk_font_done();
    wui_tk_ui_shutdown();
    return 0;
}
