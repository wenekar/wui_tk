#include "../../src/ui/widgets_internal.h"

#include "ui_test_helpers.h"
#include "wui_tk/audit.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

#include <assert.h>
#include <limits.h>
#include <math.h>
#include <string.h>

struct probe {
    wui_tk_widget widget;
    wui_tk_vec2i preferred;
};

static wui_tk_vec2i measure(const wui_tk_widget *widget, wui_tk_constraints constraints) {
    const struct probe *p = WUI_TK_CONTAINER_OF(widget, struct probe, widget);
    return wui_tk_constraints_clamp(constraints, p->preferred);
}

static const wui_tk_widget_ops OPS = { .name = "probe", .measure_px = measure };

static void probe_init(struct probe *p, const char *class_name, wui_tk_vec2i preferred) {
    wui_tk_widget_init(&p->widget, &OPS, NULL);
    p->preferred = preferred;
    wui_tk_widget_set_style_identity(&p->widget, class_name, NULL, NULL);
}

static void show(
    wui_tk_surface *surface,
    wui_tk_widget *root,
    wui_tk_css_sheet *sheet,
    wui_tk_vec2i size) {
    ui_test_show(surface, root, sheet, size);
}

static void row_sizing_test(void) {
    wui_tk_box row = {0};
    struct probe fixed = {0}, first = {0}, second = {0};
    wui_tk_surface surface = {0};
    wui_tk_css_sheet sheet = {0};
    wui_tk_box_init(&row);
    wui_tk_widget_set_style_identity(&row.widget, "row", NULL, NULL);
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".row { padding: 2px; gap: 3px; align-items: center; }"
        ".fixed { width: 20px; height: 10px; }"
        ".grow { width: grow; height: 10px; }")) == WUI_TK_OK);
    probe_init(&fixed, "fixed", wui_tk_vec2i_make(10, 10));
    probe_init(&first, "grow", wui_tk_vec2i_make(5, 10));
    probe_init(&second, "grow", wui_tk_vec2i_make(30, 10));
    assert(wui_tk_widget_add_children(
        &row.widget, (wui_tk_widget *[]){ &fixed.widget, &first.widget, &second.widget }, 3));
    show(&surface, &row.widget, &sheet, wui_tk_vec2i_make(100, 30));
    assert(fixed.widget.bounds.width == 20);
    assert(first.widget.bounds.width == 35 && second.widget.bounds.width == 35);
    assert(first.widget.bounds.x == 25 && second.widget.bounds.x == 63);
    assert(first.widget.bounds.y == 10);
    wui_tk_widget_set_hidden(&fixed.widget, true);
    wui_tk_surface_prepare(&surface);
    assert(first.widget.bounds.x == 2);
    assert(first.widget.bounds.width + second.widget.bounds.width == 93);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&row.widget);
    wui_tk_css_sheet_clear(&sheet);
}

static void nested_percent_and_limits_test(void) {
    wui_tk_box root = {0}, column = {0};
    struct probe first = {0}, second = {0};
    wui_tk_css_sheet sheet = {0};
    wui_tk_surface surface = {0};
    wui_tk_box_init(&root);
    wui_tk_box_init(&column);
    wui_tk_widget_set_style_identity(&root.widget, "root", NULL, NULL);
    wui_tk_widget_set_style_identity(&column.widget, "column", NULL, NULL);
    probe_init(&first, "first", wui_tk_vec2i_make(10, 10));
    probe_init(&second, "second", wui_tk_vec2i_make(10, 10));
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".root { padding: 10px; align-items: stretch; }"
        ".column { width: 50%; flex-direction: column; align-items: stretch; }"
        ".first { height: grow; max-height: 20px; }"
        ".second { height: grow; min-height: 30px; }")) == WUI_TK_OK);
    assert(wui_tk_widget_add_child(&root.widget, &column.widget));
    assert(wui_tk_widget_add_children(
        &column.widget, (wui_tk_widget *[]){ &first.widget, &second.widget }, 2));
    show(&surface, &root.widget, &sheet, wui_tk_vec2i_make(220, 100));
    assert(column.widget.bounds.width == 100);
    assert(first.widget.bounds.width == 100 && second.widget.bounds.width == 100);
    assert(first.widget.bounds.height == 20 && second.widget.bounds.height == 60);
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(120, 70));
    assert(column.widget.bounds.width == 50);
    assert(first.widget.bounds.height == 20 && second.widget.bounds.height == 30);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root.widget);
    wui_tk_css_sheet_clear(&sheet);
}

static void float_edges_test(void) {
    wui_tk_box row = {0};
    struct probe children[3] = {0};
    wui_tk_css_sheet sheet = {0};
    wui_tk_surface surface = {0};
    wui_tk_box_init(&row);
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(".grow { width: grow; height: 8.5px; }")) == WUI_TK_OK);
    for (int i = 0; i < 3; i++) {
        probe_init(&children[i], "grow", wui_tk_vec2i_make(10, 8));
        assert(wui_tk_widget_add_child(&row.widget, &children[i].widget));
    }
    show(&surface, &row.widget, &sheet, wui_tk_vec2i_make(130, 20));
    int end = 0;
    for (int i = 0; i < 3; i++) {
        assert(children[i].widget.bounds.x == end);
        end = wui_tk_rect2i_end(children[i].widget.bounds).x;
        assert(fabsf(children[i].widget.layout_bounds.width - 130.0f / 3.0f) < 0.001f);
        assert(children[i].widget.layout_bounds.height == 8.5f);
    }
    assert(end == 130);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&row.widget);
    wui_tk_css_sheet_clear(&sheet);
}

static void fixed_and_fit_overflow_test(void) {
    wui_tk_box row = {0};
    struct probe fixed = {0}, fit = {0};
    wui_tk_surface surface = {0};
    wui_tk_css_sheet sheet = {0};
    wui_tk_box_init(&row);
    probe_init(&fixed, "fixed", wui_tk_vec2i_make(30, 10));
    probe_init(&fit, "fit", wui_tk_vec2i_make(60, 10));
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".fixed { width: 30px; } .fit { width: fit; min-width: 10px; }")) == WUI_TK_OK);
    assert(wui_tk_widget_add_children(
        &row.widget, (wui_tk_widget *[]){ &fixed.widget, &fit.widget }, 2));
    show(&surface, &row.widget, &sheet, wui_tk_vec2i_make(50, 20));
    assert(fixed.widget.bounds.width == 30 && fit.widget.bounds.width == 20);
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(35, 20));
    assert(fixed.widget.bounds.width == 30 && fit.widget.bounds.width == 10);
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(".fit { max-width: 0px; min-width: 0px; }")) == WUI_TK_OK);
    wui_tk_surface_set_sheet(&surface, &sheet);
    wui_tk_surface_prepare(&surface);
    assert(fit.widget.bounds.width == 0);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&row.widget);
    wui_tk_css_sheet_clear(&sheet);
}

static void wrapped_label_test(void) {
    wui_tk_box root = {0}, column = {0};
    wui_tk_label label = {0};
    wui_tk_button button = {0};
    wui_tk_css_sheet sheet = {0};
    wui_tk_surface surface = {0};
    wui_tk_scene scene = {0};
    wui_tk_box_init(&root);
    wui_tk_box_init(&column);
    wui_tk_box_set_direction(&column, WUI_TK_BOX_COLUMN);
    wui_tk_widget_set_style_identity(&column.widget, "column", NULL, NULL);
    wui_tk_label_init(&label);
    assert(wui_tk_label_set_text(&label, "aaaaa bbbbb ccccc") == WUI_TK_OK);
    wui_tk_button_init(&button);
    wui_tk_button_set_text(&button, "OK");
    assert(wui_tk_css_parse(
        &sheet, WUI_TK_LIT(".column { width: 50%; align-items: stretch; }")) == WUI_TK_OK);
    assert(wui_tk_widget_add_child(&root.widget, &column.widget));
    assert(wui_tk_widget_add_children(
        &column.widget, (wui_tk_widget *[]){ &label.widget, &button.widget }, 2));
    show(&surface, &root.widget, &sheet, wui_tk_vec2i_make(200, 100));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(label.widget.bounds.height == 32);
    assert(button.widget.bounds.y >= wui_tk_rect2i_end(label.widget.bounds).y);
    wui_tk_debug_view view = { .root = &root.widget, .surface = &surface, .scene = &scene };
    assert(wui_tk_debug_lint_scene(&view, NULL, 0) == 0);
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(100, 160));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(label.widget.bounds.height == 48);
    assert(wui_tk_debug_lint_scene(&view, NULL, 0) == 0);
    wui_tk_vec2i natural = wui_tk_widget_measure(
        &root.widget, (wui_tk_constraints){ .max = { .x = 100, .y = 1000 } });
    assert(natural.y >= label.widget.bounds.height + button.widget.bounds.height);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root.widget);
    wui_tk_css_sheet_clear(&sheet);
    wui_tk_scene_destroy(&scene);
}

static void box_border_and_paint_test(void) {
    wui_tk_box box = {0}, stack = {0};
    struct probe child = {0}, stack_child = {0};
    wui_tk_css_sheet sheet = {0};
    wui_tk_surface surface = {0};
    wui_tk_scene scene = {0};
    wui_tk_debug_parts parts = {0};

    wui_tk_box_init(&box);
    wui_tk_widget_set_style_identity(&box.widget, "card", NULL, NULL);
    probe_init(&child, "child", wui_tk_vec2i_make(20, 10));
    assert(wui_tk_widget_add_child(&box.widget, &child.widget));

    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".card { padding: 4px; border-color: #112233; border-width: 2px; "
        "border-radius: 5px; background: #445566; align-items: stretch; }")) == WUI_TK_OK);
    show(&surface, &box.widget, &sheet, wui_tk_vec2i_make(100, 40));
    wui_tk_vec2i natural = wui_tk_widget_measure(
        &box.widget, (wui_tk_constraints){ .max = { .x = 200, .y = 200 } });
    assert(wui_tk_vec2i_eq(natural, wui_tk_vec2i_make(32, 22)));
    assert(wui_tk_rect2i_eq(child.widget.bounds, wui_tk_rect2i_make(6, 6, 20, 28)));
    wui_tk_debug_collect_parts(&box.widget, &parts);
    assert(parts.n == 1 && !strcmp(parts.items[0].name, "content"));
    assert(wui_tk_rect2i_eq(parts.items[0].rect, wui_tk_rect2i_make(6, 6, 88, 28)));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(scene.op_count == 2);
    assert(scene.ops[0].kind == WUI_TK_OP_RECT &&
           scene.ops[0].corner_radii[0] == 5.0f &&
           wui_tk_color_to_argb32(scene.ops[0].color0) == 0xFF112233u);
    assert(scene.ops[1].kind == WUI_TK_OP_RECT &&
           scene.ops[1].corner_radii[0] == 3.0f &&
           wui_tk_color_to_argb32(scene.ops[1].color0) == 0xFF445566u &&
           wui_tk_rect2i_eq(scene.ops[1].bounds_px, wui_tk_rect2i_make(2, 2, 96, 36)));

    wui_tk_box_init(&stack);
    wui_tk_box_set_direction(&stack, WUI_TK_BOX_STACK);
    wui_tk_widget_set_style_identity(&stack.widget, "card", NULL, NULL);
    probe_init(&stack_child, "child", wui_tk_vec2i_make(20, 10));
    assert(wui_tk_widget_add_child(&stack.widget, &stack_child.widget));
    wui_tk_surface_set_root(&surface, &stack.widget);
    wui_tk_surface_prepare(&surface);
    natural = wui_tk_widget_measure(
        &stack.widget, (wui_tk_constraints){ .max = { .x = 200, .y = 200 } });
    assert(wui_tk_vec2i_eq(natural, wui_tk_vec2i_make(32, 22)));
    assert(wui_tk_rect2i_eq(stack_child.widget.bounds, wui_tk_rect2i_make(6, 6, 88, 28)));

    wui_tk_debug_parts_free(&parts);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&box.widget);
    wui_tk_widget_destroy(&stack.widget);
    wui_tk_css_sheet_clear(&sheet);
    wui_tk_scene_destroy(&scene);
}

static void min_over_max_test(void) {
    wui_tk_css_sheet sheet = {0};
    wui_tk_surface standalone_surface = {0};
    wui_tk_surface row_surface = {0};
    wui_tk_box row = {0};
    struct probe standalone = {0}, child = {0};
    assert(wui_tk_css_parse(
        &sheet, WUI_TK_LIT(".overlap { min-width: 80px; max-width: 20px; }")) == WUI_TK_OK);

    probe_init(&standalone, "overlap", wui_tk_vec2i_make(10, 10));
    show(&standalone_surface, &standalone.widget, &sheet, wui_tk_vec2i_make(400, 100));
    wui_tk_vec2i natural = wui_tk_widget_measure(
        &standalone.widget, (wui_tk_constraints){ .max = { .x = 400, .y = 100 } });
    assert(natural.x == 80);

    wui_tk_box_init(&row);
    probe_init(&child, "overlap", wui_tk_vec2i_make(10, 10));
    assert(wui_tk_widget_add_child(&row.widget, &child.widget));
    show(&row_surface, &row.widget, &sheet, wui_tk_vec2i_make(400, 100));
    assert(child.widget.bounds.width == 80);

    wui_tk_surface_destroy(&standalone_surface);
    wui_tk_surface_destroy(&row_surface);
    wui_tk_widget_destroy(&row.widget);
    wui_tk_widget_destroy(&standalone.widget);
    wui_tk_css_sheet_clear(&sheet);
}

static void margin_moves_child_test(void) {
    wui_tk_css_sheet sheet = {0};
    wui_tk_surface row_surface = {0}, column_surface = {0}, stack_surface = {0};
    wui_tk_box row = {0}, column = {0}, stack = {0};
    struct probe margined[3] = {0}, next[2] = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".row { flex-direction: row; padding: 4px; }"
        ".column { flex-direction: column; padding: 4px; }"
        ".stack { padding: 4px; }"
        ".margined { width: 20px; height: 10px; margin: 6px 2px 4px 3px; }"
        ".next { width: 10px; height: 10px; }")) == WUI_TK_OK);

    wui_tk_box_init(&row);
    wui_tk_widget_set_style_identity(&row.widget, "row", NULL, NULL);
    probe_init(&margined[0], "margined", wui_tk_vec2i_make(20, 10));
    probe_init(&next[0], "next", wui_tk_vec2i_make(10, 10));
    assert(wui_tk_widget_add_children(
        &row.widget, (wui_tk_widget *[]){ &margined[0].widget, &next[0].widget }, 2));
    show(&row_surface, &row.widget, &sheet, wui_tk_vec2i_make(100, 40));
    assert(margined[0].widget.bounds.x == 7 && margined[0].widget.bounds.y == 10);
    assert(next[0].widget.bounds.x == 29);

    wui_tk_box_init(&column);
    wui_tk_box_set_direction(&column, WUI_TK_BOX_COLUMN);
    wui_tk_widget_set_style_identity(&column.widget, "column", NULL, NULL);
    probe_init(&margined[1], "margined", wui_tk_vec2i_make(20, 10));
    probe_init(&next[1], "next", wui_tk_vec2i_make(10, 10));
    assert(wui_tk_widget_add_children(
        &column.widget, (wui_tk_widget *[]){ &margined[1].widget, &next[1].widget }, 2));
    show(&column_surface, &column.widget, &sheet, wui_tk_vec2i_make(100, 40));
    assert(margined[1].widget.bounds.x == 7 && margined[1].widget.bounds.y == 10);
    assert(next[1].widget.bounds.y == 24);

    wui_tk_box_init(&stack);
    wui_tk_box_set_direction(&stack, WUI_TK_BOX_STACK);
    wui_tk_widget_set_style_identity(&stack.widget, "stack", NULL, NULL);
    probe_init(&margined[2], "margined", wui_tk_vec2i_make(20, 10));
    assert(wui_tk_widget_add_child(&stack.widget, &margined[2].widget));
    show(&stack_surface, &stack.widget, &sheet, wui_tk_vec2i_make(100, 40));
    assert(margined[2].widget.bounds.x == 7 && margined[2].widget.bounds.y == 10);

    wui_tk_surface_destroy(&row_surface);
    wui_tk_surface_destroy(&column_surface);
    wui_tk_surface_destroy(&stack_surface);
    wui_tk_widget_destroy(&row.widget);
    wui_tk_widget_destroy(&column.widget);
    wui_tk_widget_destroy(&stack.widget);
    wui_tk_css_sheet_clear(&sheet);
}

static void wide_sibling_test(void) {
    wui_tk_css_sheet sheet = {0};
    wui_tk_surface surface = {0};
    wui_tk_box root = {0}, column = {0};
    struct probe cells[40] = {0}, tail = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".column { flex-direction: column; }"
        ".cell { width: 10px; height: 5px; }")) == WUI_TK_OK);

    wui_tk_box_init(&root);
    wui_tk_box_set_direction(&root, WUI_TK_BOX_COLUMN);
    wui_tk_widget_set_style_identity(&root.widget, "root", NULL, NULL);
    wui_tk_box_init(&column);
    wui_tk_widget_set_style_identity(&column.widget, "column", NULL, NULL);
    for (size_t i = 0; i < 40; i++) {
        probe_init(&cells[i], "cell", wui_tk_vec2i_make(10, 5));
        assert(wui_tk_widget_add_child(&column.widget, &cells[i].widget));
    }
    probe_init(&tail, "cell", wui_tk_vec2i_make(10, 5));
    assert(wui_tk_widget_add_children(
        &root.widget, (wui_tk_widget *[]){ &column.widget, &tail.widget }, 2));

    show(&surface, &root.widget, &sheet, wui_tk_vec2i_make(100, 300));
    assert(column.widget.bounds.height == 200);
    assert(cells[39].widget.bounds.y == 195);
    assert(tail.widget.bounds.y == 200);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root.widget);
    wui_tk_css_sheet_clear(&sheet);
}

static void indefinite_percent_test(void) {
    wui_tk_css_sheet sheet = {0};
    wui_tk_surface surface = {0};
    struct probe half = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(".half { width: 50%; height: 50%; }")) == WUI_TK_OK);

    probe_init(&half, "half", wui_tk_vec2i_make(40, 10));
    show(&surface, &half.widget, &sheet, wui_tk_vec2i_make(100, 100));
    wui_tk_vec2i natural = wui_tk_widget_measure(
        &half.widget, (wui_tk_constraints){ .max = { .x = INT_MAX, .y = INT_MAX } });
    assert(wui_tk_vec2i_eq(natural, wui_tk_vec2i_make(40, 10)));

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&half.widget);
    wui_tk_css_sheet_clear(&sheet);
}

static void root_measure_only_test(void) {
    wui_tk_surface surface = {0};
    struct probe root = {0}, child = {0};
    probe_init(&root, "root", wui_tk_vec2i_make(40, 20));
    probe_init(&child, "child", wui_tk_vec2i_make(10, 10));
    assert(wui_tk_widget_add_child(&root.widget, &child.widget));

    show(&surface, &root.widget, NULL, wui_tk_vec2i_make(100, 50));
    assert(wui_tk_rect2i_eq(child.widget.bounds, wui_tk_rect2i_make(0, 0, 100, 50)));

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root.widget);
}

static void fixed_size_scale_test(void) {
    wui_tk_surface surface = {0};
    wui_tk_box row = {0};
    wui_tk_widget logical, pixels;
    wui_tk_box_init(&row);
    wui_tk_widget_init(&logical, NULL, NULL);
    wui_tk_widget_init(&pixels, NULL, NULL);
    wui_tk_widget_set_fixed_size(&logical, wui_tk_vec2i_make(21, 12));
    wui_tk_widget_set_fixed_size_px(&pixels, wui_tk_vec2i_make(21, 12));
    assert(wui_tk_widget_add_child(&row.widget, &logical));
    assert(wui_tk_widget_add_child(&row.widget, &pixels));
    show(&surface, &row.widget, NULL, wui_tk_vec2i_make(300, 100));
    assert(logical.bounds.width == 21 && pixels.bounds.width == 21);
    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){ .dpi_scale = 1.5f });
    assert(logical.bounds.width == 32 && logical.bounds.height == 18);
    assert(pixels.bounds.width == 21 && pixels.bounds.height == 12);
    wui_tk_widget_set_fixed_size_px(&logical, wui_tk_vec2i_make(21, 12));
    wui_tk_widget_set_fixed_size(&pixels, wui_tk_vec2i_make(21, 12));
    wui_tk_surface_prepare(&surface);
    assert(logical.bounds.width == 21 && pixels.bounds.width == 32);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&row.widget);
}

static void fixed_size_limits_test(void) {
    wui_tk_css_sheet sheet = {0};
    wui_tk_surface standalone_surface = {0}, row_surface = {0};
    wui_tk_box row = {0};
    struct probe standalone = {0}, child = {0};
    assert(wui_tk_css_parse(
        &sheet, WUI_TK_LIT(".bounded { max-width: 10px; min-height: 30px; }")) == WUI_TK_OK);

    probe_init(&standalone, "bounded", wui_tk_vec2i_make(5, 5));
    wui_tk_widget_set_fixed_size(&standalone.widget, wui_tk_vec2i_make(20, 10));
    show(&standalone_surface, &standalone.widget, &sheet, wui_tk_vec2i_make(400, 400));
    wui_tk_vec2i natural = wui_tk_widget_measure(
        &standalone.widget, (wui_tk_constraints){ .max = { .x = 400, .y = 400 } });
    assert(wui_tk_vec2i_eq(natural, wui_tk_vec2i_make(10, 30)));

    wui_tk_box_init(&row);
    probe_init(&child, "bounded", wui_tk_vec2i_make(5, 5));
    wui_tk_widget_set_fixed_size(&child.widget, wui_tk_vec2i_make(20, 10));
    assert(wui_tk_widget_add_child(&row.widget, &child.widget));
    show(&row_surface, &row.widget, &sheet, wui_tk_vec2i_make(400, 400));
    assert(child.widget.bounds.width == 10 && child.widget.bounds.height == 30);

    wui_tk_surface_destroy(&standalone_surface);
    wui_tk_surface_destroy(&row_surface);
    wui_tk_widget_destroy(&row.widget);
    wui_tk_widget_destroy(&standalone.widget);
    wui_tk_css_sheet_clear(&sheet);
}

static void justify_test(void) {
    wui_tk_css_sheet sheet = {0};
    wui_tk_box rows[3] = {0};
    struct probe cells[3] = {0};
    wui_tk_surface surfaces[3] = {0};
    static const char *const classes[3] = {
        "justify-start", "justify-center", "justify-end",
    };
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".justify-start { justify-content: start; }"
        ".justify-center { justify-content: center; }"
        ".justify-end { justify-content: end; }"
        ".cell { width: 10px; height: 10px; }")) == WUI_TK_OK);

    for (size_t i = 0; i < 3; i++) {
        wui_tk_box_init(&rows[i]);
        wui_tk_widget_set_style_identity(&rows[i].widget, classes[i], NULL, NULL);
        probe_init(&cells[i], "cell", wui_tk_vec2i_make(10, 10));
        assert(wui_tk_widget_add_child(&rows[i].widget, &cells[i].widget));
        show(&surfaces[i], &rows[i].widget, &sheet, wui_tk_vec2i_make(100, 40));
    }
    assert(cells[0].widget.bounds.x == 0);
    assert(cells[1].widget.bounds.x == 45);
    assert(cells[2].widget.bounds.x == 90);

    for (size_t i = 0; i < 3; i++) {
        wui_tk_surface_destroy(&surfaces[i]);
        wui_tk_widget_destroy(&rows[i].widget);
    }
    wui_tk_css_sheet_clear(&sheet);
}

static void align_and_stack_placement_test(void) {
    wui_tk_css_sheet sheet = {0};
    wui_tk_box rows[2] = {0}, stacks[2] = {0};
    struct probe cells[4] = {0};
    wui_tk_surface surfaces[4] = {0};
    static const char *const row_classes[2] = { "align-center", "align-end" };
    static const char *const stack_classes[2] = { "stack-center", "stack-end" };
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".align-center { align-items: center; }"
        ".align-end { align-items: end; }"
        ".stack-center { align-items: center; }"
        ".stack-end { align-items: end; }"
        ".cell { width: 10px; height: 10px; }"
        ".wide { width: 20px; height: 10px; }")) == WUI_TK_OK);

    for (size_t i = 0; i < 2; i++) {
        wui_tk_box_init(&rows[i]);
        wui_tk_widget_set_style_identity(&rows[i].widget, row_classes[i], NULL, NULL);
        probe_init(&cells[i], "cell", wui_tk_vec2i_make(10, 10));
        assert(wui_tk_widget_add_child(&rows[i].widget, &cells[i].widget));
        show(&surfaces[i], &rows[i].widget, &sheet, wui_tk_vec2i_make(100, 40));

        wui_tk_box_init(&stacks[i]);
        wui_tk_box_set_direction(&stacks[i], WUI_TK_BOX_STACK);
        wui_tk_widget_set_style_identity(&stacks[i].widget, stack_classes[i], NULL, NULL);
        probe_init(&cells[i + 2], "wide", wui_tk_vec2i_make(20, 10));
        assert(wui_tk_widget_add_child(&stacks[i].widget, &cells[i + 2].widget));
        show(&surfaces[i + 2], &stacks[i].widget, &sheet, wui_tk_vec2i_make(100, 40));
    }
    assert(cells[0].widget.bounds.y == 15);
    assert(cells[1].widget.bounds.y == 30);
    assert(cells[2].widget.bounds.x == 40 && cells[2].widget.bounds.y == 15);
    assert(cells[3].widget.bounds.x == 80 && cells[3].widget.bounds.y == 30);

    for (size_t i = 0; i < 4; i++) {
        wui_tk_surface_destroy(&surfaces[i]);
    }
    for (size_t i = 0; i < 2; i++) {
        wui_tk_widget_destroy(&rows[i].widget);
        wui_tk_widget_destroy(&stacks[i].widget);
    }
    wui_tk_css_sheet_clear(&sheet);
}

static void fractional_scale_rounding_test(void) {
    static const float scales[] = { 1.0f, 1.25f, 1.5f, 2.0f };
    static const int values[] = { 1, 3, 5, 7 };

    /* One length rounds to the nearest pixel, and a rectangle rounds each
       edge. The CSS int resolver, the fixed helper, and the layout must use
       the same rule at every scale. */
    for (size_t s = 0; s < sizeof(scales) / sizeof(scales[0]); s++) {
        wui_tk_css_scale_ctx ctx = {
            .dpi_scale = scales[s],
            .cell_w = 8.0f * scales[s],
            .cell_h = 16.0f * scales[s],
        };
        for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
            wui_tk_css_value v = {
                .val = (float)values[i],
                .unit = WUI_TK_CSS_UNIT_PX,
            };
            int expected = (int)lroundf((float)values[i] * scales[s]);
            assert(wui_tk_px(scales[s], values[i]) == expected);
            assert(wui_tk_css_resolve_int(v, 0, 0, &ctx, true) == expected);
            assert(wui_tk_css_ctx_size(&ctx, v, 0) == expected);
        }
    }

    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".row { padding: 1.5px; align-items: stretch; }"
        ".half { width: 2.5px; }"
        ".tail { width: 5.5px; }")) == WUI_TK_OK);

    wui_tk_box row = {0};
    struct probe half = {0}, tail = {0};
    wui_tk_box_init(&row);
    wui_tk_widget_set_style_identity(&row.widget, "row", NULL, NULL);
    probe_init(&half, "half", wui_tk_vec2i_make(0, 4));
    probe_init(&tail, "tail", wui_tk_vec2i_make(0, 4));
    assert(wui_tk_widget_add_children(
        &row.widget, (wui_tk_widget *[]){ &half.widget, &tail.widget }, 2));

    for (size_t s = 0; s < sizeof(scales) / sizeof(scales[0]); s++) {
        float scale = scales[s];
        wui_tk_css_scale_ctx ctx = {
            .dpi_scale = scale,
            .cell_w = 8.0f * scale,
            .cell_h = 16.0f * scale,
        };
        wui_tk_surface surface = {0};
        show(&surface, &row.widget, &sheet, wui_tk_vec2i_make(20, 10));
        wui_tk_surface_set_scale(&surface, ctx);

        int pad = (int)lroundf(1.5f * scale);
        float mid_edge = (float)pad + 2.5f * scale;
        int mid = (int)lroundf(mid_edge);
        int end = (int)lroundf(mid_edge + 5.5f * scale);
        assert(half.widget.bounds.x == pad);
        assert(half.widget.bounds.width == mid - pad);
        assert(tail.widget.bounds.x == mid);
        assert(tail.widget.bounds.width == end - mid);
        assert(wui_tk_rect2i_end(half.widget.bounds).x == tail.widget.bounds.x);
        assert(half.widget.layout_bounds.x == (float)pad);
        assert(half.widget.layout_bounds.width == 2.5f * scale);
        assert(tail.widget.layout_bounds.x == mid_edge);
        assert(tail.widget.layout_bounds.width == 5.5f * scale);

        wui_tk_vec2i natural = wui_tk_widget_measure(
            &row.widget, (wui_tk_constraints){ .max = { .x = 400, .y = 100 } });
        assert(natural.x == (int)lroundf(2.0f * (float)pad + 8.0f * scale));
        wui_tk_surface_destroy(&surface);
    }

    wui_tk_widget_destroy(&row.widget);
    wui_tk_css_sheet_clear(&sheet);
}

static void stack_keeps_direction_test(void) {
    wui_tk_css_sheet sheet = {0};
    wui_tk_surface surface = {0};
    wui_tk_box stack = {0};
    struct probe first = {0}, second = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".stack { flex-direction: column; }"
        ".small { width: 10px; height: 10px; }"
        ".large { width: 20px; height: 20px; }")) == WUI_TK_OK);
    wui_tk_box_init(&stack);
    wui_tk_box_set_direction(&stack, WUI_TK_BOX_STACK);
    wui_tk_widget_set_style_identity(&stack.widget, "stack", NULL, NULL);
    probe_init(&first, "small", wui_tk_vec2i_make(10, 10));
    probe_init(&second, "large", wui_tk_vec2i_make(20, 20));
    assert(wui_tk_widget_add_children(
        &stack.widget, (wui_tk_widget *[]){ &first.widget, &second.widget }, 2));
    show(&surface, &stack.widget, &sheet, wui_tk_vec2i_make(100, 100));
    assert(wui_tk_rect2i_eq(first.widget.bounds, wui_tk_rect2i_make(0, 0, 10, 10)));
    assert(wui_tk_rect2i_eq(second.widget.bounds, wui_tk_rect2i_make(0, 0, 20, 20)));
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&stack.widget);
    wui_tk_css_sheet_clear(&sheet);
}

static void percent_margin_and_limits_test(void) {
    wui_tk_css_sheet sheet = {0};
    wui_tk_surface surface = {0};
    wui_tk_box row = {0}, stack = {0};
    struct probe clamped_min = {0}, clamped_max = {0}, stack_child = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".row { align-items: start; }"
        ".clamped-min { height: 10px; width: 50%; margin: 0 10px; min-width: 70px; }"
        ".clamped-max { height: 10px; width: 100%; max-width: 60px; }"
        ".stack-child { height: 10px; width: 100%; margin: 0 10px; }")) == WUI_TK_OK);

    wui_tk_box_init(&row);
    wui_tk_widget_set_style_identity(&row.widget, "row", NULL, NULL);
    probe_init(&clamped_min, "clamped-min", wui_tk_vec2i_make(10, 10));
    probe_init(&clamped_max, "clamped-max", wui_tk_vec2i_make(10, 10));
    assert(wui_tk_widget_add_children(
        &row.widget, (wui_tk_widget *[]){ &clamped_min.widget, &clamped_max.widget }, 2));
    show(&surface, &row.widget, &sheet, wui_tk_vec2i_make(100, 40));
    /* The percentage names the space inside the margin: 50% of 80 is 40, and
       the minimum raises it to 70. The second child caps at 60. */
    assert(clamped_min.widget.bounds.width == 70);
    assert(clamped_max.widget.bounds.width == 60);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&row.widget);

    wui_tk_box_init(&stack);
    wui_tk_box_set_direction(&stack, WUI_TK_BOX_STACK);
    probe_init(&stack_child, "stack-child", wui_tk_vec2i_make(10, 10));
    assert(wui_tk_widget_add_child(&stack.widget, &stack_child.widget));
    show(&surface, &stack.widget, &sheet, wui_tk_vec2i_make(100, 40));
    assert(stack_child.widget.bounds.width == 80);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&stack.widget);
    wui_tk_css_sheet_clear(&sheet);
}

static void flex_wrap_test(void) {
    wui_tk_css_sheet sheet = {0};
    wui_tk_surface surface = {0};
    wui_tk_box row = {0};
    struct probe cells[3] = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".row { flex-wrap: wrap; }"
        ".cell { width: 40px; height: 10px; }")) == WUI_TK_OK);
    wui_tk_box_init(&row);
    wui_tk_widget_set_style_identity(&row.widget, "row", NULL, NULL);
    for (size_t i = 0; i < 3; i++) {
        probe_init(&cells[i], "cell", wui_tk_vec2i_make(40, 10));
        assert(wui_tk_widget_add_child(&row.widget, &cells[i].widget));
    }
    show(&surface, &row.widget, &sheet, wui_tk_vec2i_make(100, 40));
    assert(cells[0].widget.bounds.x == 0 && cells[0].widget.bounds.y == 0);
    assert(cells[1].widget.bounds.x == 40 && cells[1].widget.bounds.y == 0);
    assert(cells[2].widget.bounds.x == 0 && cells[2].widget.bounds.y == 10);
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(200, 40));
    assert(cells[2].widget.bounds.x == 80 && cells[2].widget.bounds.y == 0);
    wui_tk_vec2i natural = wui_tk_widget_measure(
        &row.widget, (wui_tk_constraints){ .max = { .x = 100, .y = 200 } });
    assert(wui_tk_vec2i_eq(natural, wui_tk_vec2i_make(80, 20)));
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&row.widget);
    wui_tk_css_sheet_clear(&sheet);
}

static void weighted_flex_test(void) {
    wui_tk_css_sheet sheet = {0};
    wui_tk_surface surface = {0};
    wui_tk_box row = {0};
    struct probe grow_one = {0}, grow_three = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".grow-one { width: grow; flex-grow: 1; }"
        ".grow-three { width: grow; flex-grow: 3; }"
        ".shrink-one { width: fit; flex-shrink: 1; }"
        ".shrink-three { width: fit; flex-shrink: 3; }")) == WUI_TK_OK);
    wui_tk_box_init(&row);
    probe_init(&grow_one, "grow-one", wui_tk_vec2i_make(10, 10));
    probe_init(&grow_three, "grow-three", wui_tk_vec2i_make(10, 10));
    assert(wui_tk_widget_add_children(
        &row.widget, (wui_tk_widget *[]){ &grow_one.widget, &grow_three.widget }, 2));
    show(&surface, &row.widget, &sheet, wui_tk_vec2i_make(100, 20));
    assert(grow_one.widget.bounds.width == 25);
    assert(grow_three.widget.bounds.width == 75);
    wui_tk_widget_set_hidden(&grow_three.widget, true);
    wui_tk_widget_set_hidden(&grow_one.widget, true);

    struct probe shrink_one = {0}, shrink_three = {0};
    probe_init(&shrink_one, "shrink-one", wui_tk_vec2i_make(80, 10));
    probe_init(&shrink_three, "shrink-three", wui_tk_vec2i_make(80, 10));

    assert(wui_tk_widget_add_children(
        &row.widget, (wui_tk_widget *[]){ &shrink_one.widget, &shrink_three.widget }, 2));
    wui_tk_surface_prepare(&surface);
    assert(shrink_one.widget.bounds.width == 65);
    assert(shrink_three.widget.bounds.width == 35);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&row.widget);
    wui_tk_css_sheet_clear(&sheet);
}

static void justify_spaces_test(void) {
    wui_tk_css_sheet sheet = {0};
    wui_tk_surface surface = {0};
    wui_tk_box rows[4] = {0};
    struct probe cells[4] = {0};
    static const char *const classes[4] = {
        "between", "around", "evenly", "between-single",
    };
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".between { justify-content: space-between; }"
        ".around { justify-content: space-around; }"
        ".evenly { justify-content: space-evenly; }"
        ".between-single { justify-content: space-between; }"
        ".cell { width: 10px; height: 10px; }")) == WUI_TK_OK);
    for (size_t i = 0; i < 3; i++) {
        wui_tk_box_init(&rows[i]);
        wui_tk_widget_set_style_identity(&rows[i].widget, classes[i], NULL, NULL);
        probe_init(&cells[i], "cell", wui_tk_vec2i_make(10, 10));
        assert(wui_tk_widget_add_child(&rows[i].widget, &cells[i].widget));
        show(&surface, &rows[i].widget, &sheet, wui_tk_vec2i_make(100, 20));
        wui_tk_surface_destroy(&surface);
    }
    wui_tk_box_init(&rows[3]);
    wui_tk_widget_set_style_identity(&rows[3].widget, "between-single", NULL, NULL);
    probe_init(&cells[3], "cell", wui_tk_vec2i_make(10, 10));
    assert(wui_tk_widget_add_child(&rows[3].widget, &cells[3].widget));
    show(&surface, &rows[3].widget, &sheet, wui_tk_vec2i_make(100, 20));
    assert(fabsf(cells[3].widget.layout_bounds.x - 0.0f) < 0.01f);
    wui_tk_surface_destroy(&surface);
    for (size_t i = 0; i < 3; i++) {
        wui_tk_widget_destroy(&rows[i].widget);
    }
    wui_tk_widget_destroy(&rows[3].widget);
    wui_tk_css_sheet_clear(&sheet);
}

static void align_self_test(void) {
    wui_tk_css_sheet sheet = {0};
    wui_tk_surface surface = {0};
    wui_tk_box row = {0};
    struct probe start = {0}, center = {0}, end = {0}, stretch = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".row { height: 40px; align-items: start; }"
        ".cell { width: 10px; height: 10px; }"
        ".center { align-self: center; }"
        ".end { align-self: end; }"
        ".stretch { align-self: stretch; height: auto; }")) == WUI_TK_OK);
    wui_tk_box_init(&row);
    wui_tk_widget_set_style_identity(&row.widget, "row", NULL, NULL);
    probe_init(&start, "cell", wui_tk_vec2i_make(10, 10));
    probe_init(&center, "cell center", wui_tk_vec2i_make(10, 10));
    probe_init(&end, "cell end", wui_tk_vec2i_make(10, 10));
    probe_init(&stretch, "cell stretch", wui_tk_vec2i_make(10, 10));
    assert(wui_tk_widget_add_children(
        &row.widget,
        (wui_tk_widget *[]){ &start.widget, &center.widget, &end.widget, &stretch.widget },
        4));
    show(&surface, &row.widget, &sheet, wui_tk_vec2i_make(100, 40));
    assert(start.widget.bounds.y == 0);
    assert(center.widget.bounds.y == 15);
    assert(end.widget.bounds.y == 30);
    assert(stretch.widget.bounds.y == 0 && stretch.widget.bounds.height == 40);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&row.widget);
    wui_tk_css_sheet_clear(&sheet);
}

static void stack_place_at_wrapping_label_test(void) {
    wui_tk_css_sheet sheet = {0};
    wui_tk_surface surface = {0};
    wui_tk_box stack = {0};
    wui_tk_label badge = {0};
    wui_tk_label wrapped = {0};

    wui_tk_box_init(&stack);
    wui_tk_box_set_direction(&stack, WUI_TK_BOX_STACK);

    wui_tk_label_init(&badge);
    assert(wui_tk_label_set_text(&badge, "00:01:23") == WUI_TK_OK);
    wui_tk_label_set_wrap(&badge, WUI_TK_LABEL_WRAP_WORD);
    wui_tk_widget_set_placement(&badge.widget, (wui_tk_placement){
        .kind = WUI_TK_PLACE_AT,
        .anchor = wui_tk_rect2i_make(20, 30, 0, 0),
    });

    wui_tk_label_init(&wrapped);
    assert(wui_tk_label_set_text(&wrapped, "one two three four five six") == WUI_TK_OK);
    wui_tk_label_set_wrap(&wrapped, WUI_TK_LABEL_WRAP_WORD);
    wui_tk_widget_set_placement(&wrapped.widget, (wui_tk_placement){
        .kind = WUI_TK_PLACE_AT,
        .anchor = wui_tk_rect2i_make(0, 60, 0, 0),
    });

    assert(wui_tk_widget_add_child(&stack.widget, &badge.widget));
    assert(wui_tk_widget_add_child(&stack.widget, &wrapped.widget));

    show(&surface, &stack.widget, &sheet, wui_tk_vec2i_make(300, 200));
    wui_tk_surface_prepare(&surface);

    /* Out-of-flow label must retain its natural width and height instead of collapsing to 0. */
    assert(badge.widget.bounds.x == 20 && badge.widget.bounds.y == 30);
    assert(badge.widget.bounds.width == 64);
    assert(badge.widget.bounds.height == 16);

    assert(wrapped.widget.bounds.width == 216);
    assert(wrapped.widget.bounds.height == 16);

    /* Shrinking the stack narrower than the long label wraps it without collapsing to 0. */
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(80, 200));
    wui_tk_surface_prepare(&surface);
    assert(badge.widget.bounds.width == 64 && badge.widget.bounds.height == 16);
    assert(wrapped.widget.bounds.width > 0 && wrapped.widget.bounds.width <= 80);
    assert(wrapped.widget.bounds.height >= 32);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&stack.widget);
    wui_tk_css_sheet_clear(&sheet);
}

static void cross_axis_stretch_ignores_flex_shrink_test(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".col { flex-direction: column; align-items: stretch; padding: 4px 10px; }"
        ".bar { height: 3px; flex-shrink: 0; }"
        ".fixed-bar { width: 40px; height: 3px; flex-shrink: 0; }")) == WUI_TK_OK);

    wui_tk_box col = {0};
    struct probe bar = {0}, fixed_bar = {0};
    wui_tk_box_init(&col);
    wui_tk_box_set_direction(&col, WUI_TK_BOX_COLUMN);
    wui_tk_widget_set_style_identity(&col.widget, "col", NULL, NULL);
    probe_init(&bar, "bar", wui_tk_vec2i_make(0, 3));
    probe_init(&fixed_bar, "fixed-bar", wui_tk_vec2i_make(0, 3));
    assert(wui_tk_widget_add_children(
        &col.widget, (wui_tk_widget *[]){ &bar.widget, &fixed_bar.widget }, 2u));

    wui_tk_surface surface = {0};
    show(&surface, &col.widget, &sheet, wui_tk_vec2i_make(200, 60));

    /* Auto-width child with flex-shrink: 0 stretches to inner width (200 - 20 = 180). */
    assert(bar.widget.bounds.x == 10 && bar.widget.bounds.width == 180 && bar.widget.bounds.height == 3);
    /* Explicit cross-axis width stays 40 even under align-items: stretch. */
    assert(fixed_bar.widget.bounds.x == 10 && fixed_bar.widget.bounds.width == 40 &&
           fixed_bar.widget.bounds.height == 3);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&col.widget);
    wui_tk_css_sheet_clear(&sheet);
}

int main(void) {
    stack_keeps_direction_test();
    stack_place_at_wrapping_label_test();
    cross_axis_stretch_ignores_flex_shrink_test();
    percent_margin_and_limits_test();
    flex_wrap_test();
    weighted_flex_test();
    justify_spaces_test();
    align_self_test();
    fractional_scale_rounding_test();
    wrapped_label_test();
    row_sizing_test();
    nested_percent_and_limits_test();
    float_edges_test();
    fixed_and_fit_overflow_test();
    box_border_and_paint_test();
    min_over_max_test();
    margin_moves_child_test();
    wide_sibling_test();
    indefinite_percent_test();
    root_measure_only_test();
    fixed_size_limits_test();
    fixed_size_scale_test();
    justify_test();
    align_and_stack_placement_test();
    wui_tk_ui_shutdown();
    return 0;
}
