#include "../../src/ui/widgets_internal.h"

#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "ui_test_helpers.h"
#include "wui_tk/color.h"
#include "wui_tk/damage.h"
#include "wui_tk/font.h"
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
    .paint_px = paint_probe_widget,
};

static bool build_scene(wui_tk_widget *root, wui_tk_scene *scene) {
    return ui_test_build_scene(root, scene);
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
    .paint_px = box_probe_paint,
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
           scene.ops[0].stroke_width == 0.0f &&
           wui_tk_color_to_argb32(scene.ops[0].color0) == 0xFF112233u &&
           wui_tk_rect2i_eq(scene.ops[0].bounds_px, wui_tk_rect2i_make(10, 20, 40, 24)));
    assert(scene.ops[1].kind == WUI_TK_OP_RECT &&
           scene.ops[1].corner_radii[0] == 4.0f &&
           scene.ops[1].stroke_width == 0.0f &&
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

    /* Translucent fills must reveal the backdrop through the interior. */
    probe.box.bg_color.a = 128u;
    wui_tk_widget_invalidate_flags(&widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    assert(build_scene(&widget, &scene));
    assert(scene.ops[0].stroke_width == 2.0f && scene.ops[1].color0.a == 128u);
    probe.box.bg_color.a = 255u;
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
    /* A transparent container can still clip its children to rounded corners. */
    wui_tk_css_style clip = { .border_radius = a.border_radius };
    wui_tk_css_scale_ctx scale = { .dpi_scale = 2.0f };
    wui_tk_paint_box_style bc = wui_tk_paint_box_style_of(&clip, &scale);
    assert(bc.radius == 10 && !bc.border_color.a && !bc.bg_color.a);
    wui_tk_rect2i local = wui_tk_rect2i_make(1, 2, 20, 30);
    wui_tk_rect2i fill = {0};
    assert(wui_tk_paint_box(&pctx, local, &bc, &fill));
    assert(wui_tk_rect2i_eq(fill, local));

    wui_tk_css_sheet_clear(&sheet);
    wui_tk_scene_destroy(&scene);
    wui_tk_widget_destroy(&widget);
}

static void per_edge_border_box_test(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".bottom-only { background: #223344; border-color: #AABBCC; "
        "border-top-width: 0; border-right-width: 0; border-bottom-width: 2px; border-left-width: 0; }"
        ".sides { background: #223344; border-color: #AABBCC; "
        "border-top-width: 0; border-right-width: 1px; border-bottom-width: 0; border-left-width: 3px; }"
        ".transparent-border { background: #223344; border-color: transparent; border-width: 2px; border-radius: 6px; }")) == WUI_TK_OK);

    wui_tk_css_style st = {0};
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("bottom-only"), (wui_tk_str){0}, (wui_tk_str){0}, 0u, &st);
    box_probe probe = { .box = wui_tk_paint_box_style_of(&st, NULL) };
    assert(probe.box.border_insets.top == 0 && probe.box.border_insets.right == 0 &&
           probe.box.border_insets.bottom == 2 && probe.box.border_insets.left == 0);

    wui_tk_widget w = {0};
    wui_tk_widget_init(&w, &BOX_PROBE_OPS, &probe);
    wui_tk_widget_place(&w, wui_tk_rect2i_make(0, 0, 50, 20));
    wui_tk_scene scene = {0};
    assert(build_scene(&w, &scene));
    assert(wui_tk_rect2i_eq(probe.fill, wui_tk_rect2i_make(0, 0, 50, 18)));
    assert(scene.op_count == 2u);
    assert(scene.ops[0].kind == WUI_TK_OP_RECT &&
           wui_tk_color_to_argb32(scene.ops[0].color0) == 0xFFAABBCCu &&
           wui_tk_rect2i_eq(scene.ops[0].bounds_px, wui_tk_rect2i_make(0, 18, 50, 2)));
    assert(scene.ops[1].kind == WUI_TK_OP_RECT &&
           wui_tk_color_to_argb32(scene.ops[1].color0) == 0xFF223344u &&
           wui_tk_rect2i_eq(scene.ops[1].bounds_px, wui_tk_rect2i_make(0, 0, 50, 18)));

    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("sides"), (wui_tk_str){0}, (wui_tk_str){0}, 0u, &st);
    probe.box = wui_tk_paint_box_style_of(&st, NULL);
    assert(probe.box.border_insets.left == 3 && probe.box.border_insets.right == 1);
    assert(probe.box.border_width == 3);
    assert(build_scene(&w, &scene));
    assert(wui_tk_rect2i_eq(probe.fill, wui_tk_rect2i_make(3, 0, 46, 20)));
    assert(scene.op_count == 3u);
    assert(wui_tk_rect2i_eq(scene.ops[0].bounds_px, wui_tk_rect2i_make(0, 0, 3, 20)));
    assert(wui_tk_rect2i_eq(scene.ops[1].bounds_px, wui_tk_rect2i_make(49, 0, 1, 20)));
    assert(wui_tk_rect2i_eq(scene.ops[2].bounds_px, wui_tk_rect2i_make(3, 0, 46, 20)));

    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("transparent-border"), (wui_tk_str){0}, (wui_tk_str){0}, 0u, &st);
    probe.box = wui_tk_paint_box_style_of(&st, NULL);
    assert(probe.box.border_width == 2 && !probe.box.border_color.a);
    assert(build_scene(&w, &scene));
    assert(wui_tk_rect2i_eq(probe.fill, wui_tk_rect2i_make(0, 0, 50, 20)));
    assert(scene.op_count == 1u && scene.ops[0].corner_radii[0] == 6.0f);

    wui_tk_css_sheet_clear(&sheet);
    wui_tk_scene_destroy(&scene);
    wui_tk_widget_destroy(&w);
}

static void per_edge_border_label_centering_test(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".hint { padding: 3px 8px; background: #1e1e1e; border-color: #3a3a3a; "
        "border-top-width: 1px; }")) == WUI_TK_OK);

    wui_tk_label label = {0};
    wui_tk_label_init(&label);
    wui_tk_label_set_text(&label, "Empty hint");
    assert(wui_tk_widget_set_class(&label.widget, "hint") == WUI_TK_OK);

    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_sheet(&surface, &sheet);
    wui_tk_surface_set_scale(
        &surface, (wui_tk_css_scale_ctx){ .dpi_scale = 1, .cell_w = 8, .cell_h = 16 });
    assert(wui_tk_surface_set_root(&surface, &label.widget));

    /* Natural height = 16 (line_h) + 6 (padding) + 1 (top border only) = 23. */
    wui_tk_vec2i nat = wui_tk_widget_measure(
        &label.widget, (wui_tk_constraints){ .max = { .x = 400, .y = 100 } });
    assert(nat.y == 23);
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(200, nat.y));

    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    wui_tk_rect2i fill = {0}, text = {0};
    for (uint32_t i = 0u; i < scene.op_count; i++) {
        const wui_tk_scene_op *op = &scene.ops[i];
        if (op->kind == WUI_TK_OP_RECT &&
            wui_tk_color_to_argb32(op->color0) == 0xFF1E1E1Eu) {
            fill = op->bounds_px;
        } else if (op->kind == WUI_TK_OP_GRID_TEXT) {
            text = wui_tk_scene_grid_text_box(&scene, op);
        }
    }
    /* Fill spans [y=1, y=23) (height 22); text box (height 16) sits symmetrically at [4, 20). */
    assert(wui_tk_rect2i_eq(fill, wui_tk_rect2i_make(0, 1, 200, 22)));
    assert(text.y - fill.y == (fill.y + fill.height) - (text.y + text.height));

    wui_tk_scene_destroy(&scene);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&label.widget);
    wui_tk_css_sheet_clear(&sheet);
}

static void rounded_clip_and_border_layering_test(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".card { background: #112233; border-color: #FF0000; border-width: 2px; "
        "border-radius: 10px; overflow: hidden; }"
        ".child { background: #00FF00; width: 100%; height: 100%; }")) == WUI_TK_OK);

    wui_tk_widget *card = wui_tk_column_new(NULL);
    wui_tk_widget *child = wui_tk_column_new(card);
    assert(card && child);
    assert(wui_tk_widget_set_class(card, "card") == WUI_TK_OK);
    assert(wui_tk_widget_set_class(child, "child") == WUI_TK_OK);

    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_sheet(&surface, &sheet);
    assert(wui_tk_surface_set_root(&surface, card));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(80, 60));

    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(scene.op_count == 5u);
    /* 0: inner container fill */
    assert(scene.ops[0].kind == WUI_TK_OP_RECT &&
           wui_tk_color_to_argb32(scene.ops[0].color0) == 0xFF112233u &&
           scene.ops[0].corner_radii[0] == 8.0f &&
           scene.ops[0].stroke_width == 0.0f);
    /* 1: rounded inner clip */
    assert(scene.ops[1].kind == WUI_TK_OP_PUSH_CLIP &&
           wui_tk_rect2i_eq(scene.ops[1].bounds_px, wui_tk_rect2i_make(2, 2, 76, 56)) &&
           scene.ops[1].corner_radii[0] == 8.0f &&
           scene.ops[1].corner_radii[1] == 8.0f &&
           scene.ops[1].corner_radii[2] == 8.0f &&
           scene.ops[1].corner_radii[3] == 8.0f);
    /* 2: child fill */
    assert(scene.ops[2].kind == WUI_TK_OP_RECT &&
           wui_tk_color_to_argb32(scene.ops[2].color0) == 0xFF00FF00u);
    /* 3: pop clip */
    assert(scene.ops[3].kind == WUI_TK_OP_POP_CLIP);
    /* 4: deferred container border ring drawn cleanly over clipped children */
    assert(scene.ops[4].kind == WUI_TK_OP_RECT &&
           wui_tk_color_to_argb32(scene.ops[4].color0) == 0xFFFF0000u &&
           wui_tk_rect2i_eq(scene.ops[4].bounds_px, wui_tk_rect2i_make(0, 0, 80, 60)) &&
           scene.ops[4].corner_radii[0] == 10.0f &&
           scene.ops[4].stroke_width == 2.0f);

    wui_tk_scene_destroy(&scene);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(card);
    wui_tk_css_sheet_clear(&sheet);
}

int main(void) {
    paint_order_translation_test();
    clipping_and_zero_test();
    label_text_damage_test();
    moved_widget_damage_test();
    paint_box_and_stroke_test();
    per_edge_border_box_test();
    per_edge_border_label_centering_test();
    rounded_clip_and_border_layering_test();
    wui_tk_ui_shutdown();
    return 0;
}
