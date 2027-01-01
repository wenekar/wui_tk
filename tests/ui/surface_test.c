#include "../../src/ui/widgets_internal.h"

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ui_test_helpers.h"
#include "wui_tk/audit.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

struct host_probe {
    int requests;
    int primary_copies, primary_pastes, text_inputs;
};

static void request_frame(void *userdata) {
    ((struct host_probe *)userdata)->requests++;
}

static void copy_primary(void *userdata, wui_tk_str text) {
    (void)text;
    ((struct host_probe *)userdata)->primary_copies++;
}

static void paste_primary(void *userdata) {
    ((struct host_probe *)userdata)->primary_pastes++;
}

static void set_text_input(void *userdata, const wui_tk_text_input *input) {
    if (input) {
        ((struct host_probe *)userdata)->text_inputs++;
    }
}

static void paint_widget(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    uint32_t color = (uint32_t)(uintptr_t)widget->userdata;
    assert(wui_tk_paint_rect(paint, wui_tk_rect2i_make(1, 2, 4, 5), wui_tk_color_from_argb32(color)));
}

static const wui_tk_widget_ops OPS = { .paint_px = paint_widget };

static void independent_surfaces_test(void) {
    struct host_probe first_host = {0};
    struct host_probe second_host = {0};
    const wui_tk_surface_host host = {
        .request_frame = request_frame,
        .userdata = &first_host,
    };
    wui_tk_surface first = {0};
    wui_tk_surface second = {0};
    wui_tk_widget first_root = {0};
    wui_tk_widget second_root = {0};
    wui_tk_widget_init(&first_root, &OPS, (void *)(uintptr_t)0xff000001u);
    wui_tk_widget_init(&second_root, &OPS, (void *)(uintptr_t)0xff000002u);

    wui_tk_surface_init(&first, &host, NULL);
    wui_tk_surface_init(&second, &host, &second_host);
    assert(host.userdata == &first_host);
    wui_tk_surface_set_root(&first, &first_root);
    wui_tk_surface_set_root(&second, &second_root);
    wui_tk_surface_set_scale(&first, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f,
        .cell_w = 8.0f,
        .cell_h = 16.0f,
    });
    wui_tk_surface_resize(&first, wui_tk_vec2i_make(80, 40));
    wui_tk_surface_set_scale(&second, (wui_tk_css_scale_ctx){
        .dpi_scale = 2.0f,
        .cell_w = 9.0f,
        .cell_h = 18.0f,
    });
    wui_tk_surface_resize(&second, wui_tk_vec2i_make(120, 60));

    assert(first_host.requests == 1 && second_host.requests == 1);
    assert(wui_tk_surface_viewport(&first).x == 80);
    assert(wui_tk_surface_viewport(&second).x == 120);
    assert(wui_tk_surface_scale(&first).dpi_scale == 1.0f);
    assert(wui_tk_surface_scale(&second).dpi_scale == 2.0f);

    wui_tk_scene first_scene = {0};
    wui_tk_scene second_scene = {0};
    assert(wui_tk_surface_build_scene(&first, &first_scene) == WUI_TK_OK);
    assert(wui_tk_surface_build_scene(&second, &second_scene) == WUI_TK_OK);
    assert(first_scene.op_count == 1 && second_scene.op_count == 1);
    assert(wui_tk_color_to_argb32(first_scene.ops[0].color0) == 0xff000001u);
    assert(wui_tk_color_to_argb32(second_scene.ops[0].color0) == 0xff000002u);

    assert(wui_tk_surface_frame_pending(&first));
    assert(wui_tk_surface_take_frame_request(&first));
    assert(!wui_tk_surface_frame_pending(&first));
    wui_tk_surface_destroy(&first);

    assert(wui_tk_surface_root(&first) == NULL);
    wui_tk_surface_destroy(&second);

    wui_tk_widget_destroy(&first_root);
    wui_tk_widget_destroy(&second_root);
    wui_tk_scene_destroy(&first_scene);
    wui_tk_scene_destroy(&second_scene);
}

struct flex_probe {
    wui_tk_vec2i preferred;
    int measures;
};

static wui_tk_vec2i flex_measure(const wui_tk_widget *widget, wui_tk_constraints constraints) {
    struct flex_probe *probe = widget->userdata;
    probe->measures++;
    return wui_tk_constraints_clamp(constraints, probe->preferred);
}

static const wui_tk_widget_ops FLEX_OPS = { .measure_px = flex_measure };

static void primary_and_text_input_host_test(void) {
    struct host_probe probe = {0};
    const wui_tk_surface_host host = {
        .copy_primary = copy_primary,
        .paste_primary = paste_primary,
        .set_text_input = set_text_input,
    };
    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, &host, &probe);

    assert(wui_tk_surface_can_copy_primary(&surface));
    assert(wui_tk_surface_can_paste_primary(&surface));
    assert(wui_tk_surface_copy_primary(&surface, "primary"));
    assert(wui_tk_surface_paste_primary(&surface));
    wui_tk_text_input input = {
        .purpose = WUI_TK_TEXT_NORMAL,
        .text = "ab",
        .length = 2,
        .revision = 3,
    };
    assert(wui_tk_surface_set_text_input(&surface, &input));
    assert(probe.primary_copies == 1 && probe.primary_pastes == 1);
    assert(probe.text_inputs == 1);

    wui_tk_surface_destroy(&surface);
}

static void ordered_clipboard_delivery_test(void) {
    struct host_probe probe = {0};
    wui_tk_surface surface;
    const wui_tk_surface_host host = {.paste_text = paste_primary, .paste_primary = paste_primary};
    wui_tk_surface_init(&surface, &host, &probe);
    wui_tk_widget root;
    wui_tk_widget_init(&root, NULL, NULL);
    wui_tk_input first, second;
    wui_tk_input_init(&first);
    wui_tk_input_init(&second);
    wui_tk_widget *a = wui_tk_input_widget(&first), *b = wui_tk_input_widget(&second);
    assert(wui_tk_widget_add_child(&root, a) && wui_tk_widget_add_child(&root, b));
    assert(wui_tk_surface_set_root(&surface, &root));
    wui_tk_surface_resize(&surface, (wui_tk_vec2i){200,100});
    wui_tk_ui_event x = wui_tk_ui_event_paste("x", 1, 0);
    wui_tk_ui_event y = wui_tk_ui_event_paste("y", 1, 0);
    wui_tk_ui_event failed = wui_tk_ui_event_paste(NULL, 0, 0);

    wui_tk_widget_focus(a);
    assert(wui_tk_surface_paste_text(&surface));
    wui_tk_widget_focus(b);
    assert(wui_tk_widget_paste_pending(a) && !wui_tk_widget_paste_pending(b));
    assert(wui_tk_surface_paste_primary(&surface));
    assert(wui_tk_surface_dispatch(&surface, &x));
    assert(!wui_tk_widget_paste_pending(a) && wui_tk_widget_paste_pending(b));
    assert(wui_tk_surface_dispatch(&surface, &y));
    assert(!wui_tk_widget_paste_pending(b) && !wui_tk_widget_paste_pending(NULL));
    assert(!strcmp(wui_tk_input_text(&first), "x") && !strcmp(wui_tk_input_text(&second), "y"));

    wui_tk_widget_focus(a);
    assert(wui_tk_surface_paste_text(&surface));
    wui_tk_widget_cancel_paste(&root);
    assert(!wui_tk_widget_paste_pending(a));
    assert(wui_tk_surface_paste_primary(&surface));
    assert(!wui_tk_surface_dispatch(&surface, &x));
    assert(wui_tk_surface_dispatch(&surface, &y));
    assert(!strcmp(wui_tk_input_text(&first), "xy"));

    assert(wui_tk_surface_paste_text(&surface));
    wui_tk_widget_set_hidden(a, true);
    wui_tk_widget_set_hidden(a, false);
    wui_tk_widget_focus(a);
    assert(!wui_tk_surface_dispatch(&surface, &x));
    assert(wui_tk_surface_paste_text(&surface));
    wui_tk_widget_set_disabled(a, true);
    wui_tk_widget_set_disabled(a, false);
    wui_tk_widget_focus(a);
    assert(!wui_tk_surface_dispatch(&surface, &x));
    assert(wui_tk_surface_paste_text(&surface));
    wui_tk_widget_set_modal(b, true);
    assert(!wui_tk_surface_dispatch(&surface, &x));
    wui_tk_widget_set_modal(b, false);
    assert(!strcmp(wui_tk_input_text(&first), "xy"));

    wui_tk_widget_focus(a);
    assert(wui_tk_surface_paste_text(&surface));
    wui_tk_widget_remove_child(&root, a);
    wui_tk_widget_destroy(a);
    wui_tk_widget_focus(b);
    assert(wui_tk_surface_paste_text(&surface));
    assert(wui_tk_surface_paste_text(&surface));
    assert(!wui_tk_surface_dispatch(&surface, &x));
    assert(!wui_tk_surface_dispatch(&surface, &failed));
    assert(wui_tk_widget_paste_pending(b));
    assert(wui_tk_surface_dispatch(&surface, &x));
    assert(!wui_tk_widget_paste_pending(b));
    assert(!strcmp(wui_tk_input_text(&second), "yx"));

    assert(wui_tk_surface_paste_text(&surface));
    assert(wui_tk_surface_set_root(&surface, NULL));
    assert(!wui_tk_surface_dispatch(&surface, &y));
    assert(wui_tk_surface_set_root(&surface, &root));
    wui_tk_widget_focus(b);
    assert(wui_tk_surface_dispatch(&surface, &y));
    assert(!strcmp(wui_tk_input_text(&second), "yxy"));
    assert(probe.primary_pastes == 11);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root);
}

static void style_application_grow_test(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(".grow { width: grow; }")) == WUI_TK_OK);

    wui_tk_box row = {0};
    wui_tk_box_init(&row);

    struct flex_probe fixed_probe = { .preferred = { .x = 20, .y = 10 } };
    struct flex_probe grow_probe = { .preferred = { .x = 20, .y = 10 } };
    wui_tk_widget fixed = {0};
    wui_tk_widget grow = {0};
    wui_tk_widget_init(&fixed, &FLEX_OPS, &fixed_probe);
    wui_tk_widget_init(&grow, &FLEX_OPS, &grow_probe);
    wui_tk_widget_set_style_identity(&grow, "grow", NULL, NULL);

    assert(wui_tk_widget_add_child(&row.widget, &fixed));
    assert(wui_tk_widget_add_child(&row.widget, &grow));

    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_sheet(&surface, &sheet);
    wui_tk_surface_set_root(&surface, &row.widget);
    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){0});
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(100, 10));

    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);

    assert(fixed.bounds.width == 20);
    assert(grow.bounds.width == 80);
    assert(grow.bounds.x == 20 && fixed.bounds.x == 0);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&row.widget);
    wui_tk_scene_destroy(&scene);
    wui_tk_css_sheet_clear(&sheet);
}

static bool scene_has_color(const wui_tk_scene *scene, uint32_t color) {
    return ui_test_scene_has_color(scene, color);
}

static void hover_restyle_test(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".tint:hover { background: #112233; }"
        ".grow:hover { padding: 0 10px; }")) == WUI_TK_OK);

    wui_tk_box row = {0};
    wui_tk_box_init(&row);
    wui_tk_label tint = {0}, grow = {0};
    wui_tk_label_init(&tint);
    wui_tk_label_init(&grow);
    wui_tk_label_set_text(&tint, "ab");
    wui_tk_label_set_text(&grow, "ab");
    wui_tk_widget_set_style_identity(&tint.widget, "tint", NULL, "label");
    wui_tk_widget_set_style_identity(&grow.widget, "grow", NULL, "label");
    struct flex_probe probe = { .preferred = { .x = 30, .y = 10 } };
    wui_tk_widget meter = {0};
    wui_tk_widget_init(&meter, &FLEX_OPS, &probe);
    assert(wui_tk_widget_add_child(&row.widget, &tint.widget));
    assert(wui_tk_widget_add_child(&row.widget, &grow.widget));
    assert(wui_tk_widget_add_child(&row.widget, &meter));

    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_sheet(&surface, &sheet);
    wui_tk_surface_set_root(&surface, &row.widget);
    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f,
        .cell_w = 8.0f,
        .cell_h = 16.0f,
    });
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(200, 40));
    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(!scene_has_color(&scene, 0xFF112233u));
    int measures = probe.measures;
    int grow_width = grow.widget.bounds.width;

    wui_tk_widget_set_style_pseudo(&tint.widget, WUI_TK_CSS_PSEUDO_HOVER);
    assert(wui_tk_surface_frame_pending(&surface));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(scene_has_color(&scene, 0xFF112233u));
    assert(probe.measures == measures);

    wui_tk_widget_set_style_pseudo(&grow.widget, WUI_TK_CSS_PSEUDO_HOVER);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(grow.widget.bounds.width == grow_width + 20);
    assert(meter.bounds.x == grow.widget.bounds.x + grow.widget.bounds.width);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&row.widget);
    wui_tk_scene_destroy(&scene);
    wui_tk_css_sheet_clear(&sheet);
}

static void update_cycle_test(void) {
    struct host_probe host = {0};
    const wui_tk_surface_host surface_host = {
        .request_frame = request_frame,
    };
    wui_tk_surface surface = {0};
    wui_tk_box box = {0};
    wui_tk_box_init(&box);
    wui_tk_box_set_direction(&box, WUI_TK_BOX_COLUMN);
    wui_tk_label label = {0};
    wui_tk_label_init(&label);
    struct flex_probe probe = { .preferred = { .x = 30, .y = 10 } };
    wui_tk_widget meter = {0};
    wui_tk_widget_init(&meter, &FLEX_OPS, &probe);
    assert(wui_tk_widget_add_child(&box.widget, &label.widget));
    assert(wui_tk_widget_add_child(&box.widget, &meter));

    wui_tk_surface_init(&surface, &surface_host, &host);
    wui_tk_surface_set_root(&surface, &box.widget);
    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f,
        .cell_w = 8.0f,
        .cell_h = 16.0f,
    });
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(200, 100));
    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(wui_tk_surface_take_frame_request(&surface));
    assert(label.widget.bounds.height == 16);

    int requests = host.requests;
    wui_tk_widget_set_fixed_size(&label.widget, wui_tk_vec2i_make(80, 24));
    wui_tk_label_set_text(&label, "changed");
    assert(host.requests == requests + 1);

    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(label.widget.bounds.width == 80);
    assert(label.widget.bounds.height == 24);
    assert(!wui_tk_widget_needs_layout(&box.widget));

    int measures = probe.measures;
    wui_tk_widget_invalidate_flags(&meter, WUI_TK_WIDGET_INVALIDATE_LAYOUT);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(probe.measures == measures);
    assert(!wui_tk_widget_needs_layout(&meter));

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&box.widget);
    wui_tk_scene_destroy(&scene);
}

static void zero_size_retains_layout_test(void) {
    wui_tk_surface surface = {0};
    wui_tk_box box = {0};
    wui_tk_box_init(&box);
    struct flex_probe probe = { .preferred = { .x = 30, .y = 10 } };
    wui_tk_widget meter = {0};
    wui_tk_widget_init(&meter, &FLEX_OPS, &probe);
    assert(wui_tk_widget_add_child(&box.widget, &meter));

    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_root(&surface, &box.widget);
    assert(probe.measures == 1);

    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(wui_tk_widget_needs_layout(&box.widget));
    assert(probe.measures == 1);

    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){0});
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(100, 50));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(!wui_tk_widget_needs_layout(&box.widget));
    assert(meter.bounds.width == 30 && meter.bounds.height == 10);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&box.widget);
    wui_tk_scene_destroy(&scene);
}

struct focus_probe {
    int focus_in;
    int focus_out;
    int capture_lost;
};

static bool focus_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    struct focus_probe *probe = widget->userdata;
    if (event && event->kind == WUI_TK_EVENT_FOCUS_IN) {
        probe->focus_in++;
    }
    if (event && event->kind == WUI_TK_EVENT_FOCUS_OUT) {
        probe->focus_out++;
    }
    if (event && event->kind == WUI_TK_EVENT_CAPTURE_LOST) {
        assert(!wui_tk_widget_is_captured(widget));
        probe->capture_lost++;
    }
    return true;
}

static const wui_tk_widget_ops FOCUS_OPS = { .event_px = focus_event };

struct retire_on_event {
    wui_tk_widget *victim;
    wui_tk_event_kind kind;
};

static bool free_on_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    struct retire_on_event *probe = widget->userdata;
    if (event->kind == (uint32_t)probe->kind && probe->victim) {
        wui_tk_widget *victim = probe->victim;
        probe->victim = NULL;
        wui_tk_widget_destroy(victim);
        free(victim);
        return true;
    }
    return false;
}

static const wui_tk_widget_ops RETIRE_OPS = { .event_px = free_on_event };

static wui_tk_widget *new_victim(struct retire_on_event *probe, wui_tk_event_kind kind) {
    wui_tk_widget *widget = calloc(1, sizeof(*widget));
    assert(widget);
    *probe = (struct retire_on_event){ .victim = widget, .kind = kind };
    wui_tk_widget_init(widget, &RETIRE_OPS, probe);
    return widget;
}

static void focus_callback_lifetime_test(void) {
    wui_tk_surface surface = {0};
    wui_tk_widget root, source;
    struct retire_on_event probe;
    wui_tk_widget_init(&root, NULL, NULL);
    wui_tk_widget_init(&source, &RETIRE_OPS, &probe);
    assert(wui_tk_widget_add_child(&root, &source));
    assert(wui_tk_surface_set_root(&surface, &root));

    /* A focus-out commit can rebuild the form that contains the next target. */
    wui_tk_widget *next = new_victim(&probe, WUI_TK_EVENT_FOCUS_OUT);
    assert(wui_tk_widget_add_child(&root, next));
    wui_tk_surface_focus(&surface, &source);
    wui_tk_surface_focus(&surface, next);
    assert(!probe.victim && !wui_tk_surface_focused(&surface));

    next = new_victim(&probe, WUI_TK_EVENT_FOCUS_IN);
    assert(wui_tk_widget_add_child(&root, next));
    wui_tk_surface_focus(&surface, next);
    assert(!probe.victim && !wui_tk_surface_focused(&surface));

    next = new_victim(&probe, WUI_TK_EVENT_FOCUS_OUT);
    assert(wui_tk_widget_add_child(&root, next));
    wui_tk_surface_focus(&surface, next);
    assert(wui_tk_widget_remove_child(&root, next));
    assert(!probe.victim && !wui_tk_surface_focused(&surface));

    next = new_victim(&probe, WUI_TK_EVENT_FOCUS_OUT);
    assert(wui_tk_widget_add_child(&root, next));
    wui_tk_surface_focus(&surface, next);
    wui_tk_widget_set_disabled(next, true);
    assert(!probe.victim && !wui_tk_surface_focused(&surface));

    /* The host still has a borrowed root when capture cancellation runs. */
    wui_tk_widget *replacement = new_victim(&probe, WUI_TK_EVENT_CAPTURE_LOST);
    assert(wui_tk_surface_set_root(&surface, replacement));
    wui_tk_widget_capture_pointer(replacement);
    wui_tk_ui_event blur = wui_tk_ui_event_window_focus(false, 1);
    wui_tk_surface_deliver_window_focus(&surface, replacement, &blur);
    assert(!probe.victim && !wui_tk_surface_root(&surface));
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root);
}

static void destroy_releases_focus_capture_test(void) {
    struct host_probe host = {0};
    wui_tk_surface surface = {0};
    wui_tk_widget root = {0}, child = {0};
    struct focus_probe probe = {0};
    wui_tk_widget_init(&root, NULL, NULL);
    wui_tk_widget_init(&child, &FOCUS_OPS, &probe);
    assert(wui_tk_widget_add_child(&root, &child));

    wui_tk_surface_init(&surface, NULL, &host);
    wui_tk_surface_set_root(&surface, &root);
    wui_tk_surface_focus(&surface, &child);
    wui_tk_widget_capture_pointer(&child);
    assert(probe.focus_in == 1);
    assert(wui_tk_surface_focused(&surface) == &child);
    assert(wui_tk_surface_captured(&surface) == &child);

    wui_tk_ui_event blur = wui_tk_ui_event_window_focus(false, 1);
    (void)wui_tk_surface_dispatch(&surface, &blur);
    assert(!wui_tk_surface_captured(&surface) && probe.capture_lost == 1);
    assert(wui_tk_surface_focused(&surface) == &child);
    wui_tk_widget_capture_pointer(&child);
    wui_tk_surface_deliver_window_focus(&surface, &root, &blur);
    wui_tk_surface_deliver_window_focus(&surface, &root, &blur);
    assert(!wui_tk_surface_captured(&surface) && probe.capture_lost == 2);
    wui_tk_widget_capture_pointer(&child);

    wui_tk_surface_destroy(&surface);
    assert(probe.focus_out == 1);
    assert(wui_tk_widget_surface(&root) == NULL && wui_tk_widget_surface(&child) == NULL);
    assert(wui_tk_surface_root(&surface) == NULL);

    wui_tk_widget_destroy(&root);
}

static void destroy_detaches_external_root_test(void) {
    struct host_probe host = {0};
    wui_tk_surface surface = {0};
    wui_tk_widget root = {0};
    wui_tk_widget_init(&root, &OPS, (void *)(uintptr_t)0xff000003u);
    wui_tk_surface_init(&surface, NULL, &host);
    wui_tk_surface_set_root(&surface, &root);
    assert(wui_tk_widget_surface(&root) == &surface);

    wui_tk_surface_destroy(&surface);
    assert(wui_tk_widget_surface(&root) == NULL);

    wui_tk_widget_destroy(&root);
}

static void set_scale_rescales_styled_size_test(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(".fixed { width: 20px; height: 10px; }")) == WUI_TK_OK);

    wui_tk_surface surface = {0};
    wui_tk_box box = {0};
    wui_tk_widget child = {0};
    wui_tk_box_init(&box);
    wui_tk_widget_init(&child, NULL, NULL);
    wui_tk_widget_set_style_identity(&child, "fixed", NULL, NULL);
    assert(wui_tk_widget_add_child(&box.widget, &child));
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_sheet(&surface, &sheet);
    wui_tk_surface_set_root(&surface, &box.widget);
    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f,
        .cell_w = 8.0f,
        .cell_h = 16.0f,
    });
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(100, 50));
    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(child.measured_size.x == 20 && child.measured_size.y == 10);
    assert(child.bounds.width == 20 && child.bounds.height == 10);

    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 2.0f,
        .cell_w = 8.0f,
        .cell_h = 16.0f,
    });
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(child.measured_size.x == 40 && child.measured_size.y == 20);
    assert(child.bounds.width == 40 && child.bounds.height == 20);

    wui_tk_widget_destroy(&box.widget);
    wui_tk_surface_destroy(&surface);
    wui_tk_scene_destroy(&scene);
    wui_tk_css_sheet_clear(&sheet);
}

static void nested_scale_change_keeps_text_visible_test(void) {
    wui_tk_widget root = {0};
    wui_tk_box panel = {0}, fields = {0};
    wui_tk_label title = {0}, first = {0}, second = {0};
    wui_tk_scrollview scroll = {0};
    wui_tk_widget_init(&root, NULL, NULL);
    wui_tk_box_init(&panel);
    wui_tk_box_set_direction(&panel, WUI_TK_BOX_COLUMN);
    wui_tk_box_init(&fields);
    wui_tk_box_set_direction(&fields, WUI_TK_BOX_COLUMN);
    wui_tk_label_init(&title);
    wui_tk_label_init(&first);
    wui_tk_label_init(&second);
    wui_tk_label_set_text(&title, "Settings");
    wui_tk_label_set_text(&first, "First");
    wui_tk_label_set_text(&second, "Second");
    wui_tk_scrollview_init(&scroll);
    wui_tk_widget_set_style_identity(&scroll.widget, "view", NULL, NULL);
    assert(wui_tk_widget_add_child(&root, &panel.widget));
    assert(wui_tk_widget_add_child(&panel.widget, &title.widget));
    assert(wui_tk_widget_add_child(&panel.widget, &scroll.widget));
    assert(wui_tk_widget_add_child(&scroll.widget, &fields.widget));
    assert(wui_tk_widget_add_child(&fields.widget, &first.widget));
    assert(wui_tk_widget_add_child(&fields.widget, &second.widget));

    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(".view { height: grow; }")) == WUI_TK_OK);
    wui_tk_surface surface = {0};
    wui_tk_scene scene = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_sheet(&surface, &sheet);
    wui_tk_surface_set_root(&surface, &root);
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(240, 80));

    const int scales[] = { 1, 2, 1, 2 };
    for (size_t i = 0; i < sizeof(scales) / sizeof(scales[0]); i++) {
        int scale = scales[i];
        wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
            .dpi_scale = (float)scale,
            .cell_w = (float)(8 * scale),
            .cell_h = (float)(16 * scale),
        });
        for (int frame = 0; frame < 3; frame++) {
            if (frame == 1) {
                wui_tk_scrollview_scroll_by(&scroll, 8);
            }
            assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
            int text_runs = 0;
            for (uint32_t op = 0; op < scene.op_count; op++) {
                if (scene.ops[op].kind == WUI_TK_OP_GRID_TEXT) {
                    text_runs++;
                }
            }
            assert(text_runs == 3);
            const wui_tk_debug_view view = {
                .root = &root,
                .surface = &surface,
                .scene = &scene,
            };
            assert(wui_tk_debug_lint_scene(&view, NULL, 0) == 0);
        }
    }

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root);
    wui_tk_scene_destroy(&scene);
    wui_tk_css_sheet_clear(&sheet);
}

static void zero_surface_test(void) {
    wui_tk_surface surface = {0};
    wui_tk_scene scene = {0};
    assert(!wui_tk_surface_dispatch(&surface, NULL));
    assert(!wui_tk_surface_tick(&surface, 0));
    assert(!wui_tk_surface_frame_pending(&surface));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(scene.op_count == 0);
    wui_tk_surface_destroy(&surface);
    wui_tk_scene_destroy(&scene);
}

/* A widget that fills its placement, takes the pointer, and records events. */
struct layer_probe {
    wui_tk_widget widget;
    int presses;
    uint32_t color;
    bool small;
};

static void layer_paint(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    const struct layer_probe *probe = widget->userdata;
    wui_tk_paint_rect(
        paint, wui_tk_paint_bounds(paint), wui_tk_color_from_argb32(probe->color));
}

static bool layer_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    struct layer_probe *probe = (struct layer_probe *)widget->userdata;
    if (event->kind != WUI_TK_EVENT_POINTER ||
        event->data.pointer.kind != WUI_TK_POINTER_PRESS) {
        return false;
    }
    probe->presses++;
    return true;
}

static wui_tk_vec2i overlay_measure(const wui_tk_widget *widget, wui_tk_constraints constraints) {
    const struct layer_probe *probe = widget->userdata;
    return probe->small ? wui_tk_vec2i_make(20, 20) : constraints.max;
}

static const wui_tk_widget_ops LAYER_OPS = {
    .name = "overlay-probe",
    .measure_px = overlay_measure,
    .event_px = layer_event,
    .paint_px = layer_paint,
};

struct changing_measure {
    int width;
    bool change_during_measure;
};

static wui_tk_vec2i changing_measure_cb(const wui_tk_widget *widget, wui_tk_constraints constraints) {
    struct changing_measure *state = widget->userdata;
    int width = state->width;
    if (state->change_during_measure) {
        state->change_during_measure = false;
        state->width = 40;
        wui_tk_widget_invalidate_flags((wui_tk_widget *)widget, WUI_TK_WIDGET_INVALIDATE_MEASURE);
    }
    return wui_tk_constraints_clamp(constraints, wui_tk_vec2i_make(width, 10));
}

static void measurement_change_requests_another_frame_test(void) {
    wui_tk_surface surface = {0};
    wui_tk_box box = {0};
    wui_tk_widget child = {0};
    struct changing_measure state = { .width = 20 };
    const wui_tk_widget_ops ops = { .measure_px = changing_measure_cb };
    wui_tk_box_init(&box);
    wui_tk_widget_init(&child, &ops, &state);
    assert(wui_tk_widget_add_child(&box.widget, &child));
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_root(&surface, &box.widget);
    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){0});
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(100, 50));
    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    wui_tk_surface_take_frame_request(&surface);
    state.change_during_measure = true;
    wui_tk_widget_invalidate_flags(&child, WUI_TK_WIDGET_INVALIDATE_MEASURE);
    assert(wui_tk_surface_take_frame_request(&surface));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(wui_tk_surface_take_frame_request(&surface));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(child.bounds.width == 40);
    assert(!wui_tk_surface_frame_pending(&surface));
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&box.widget);
    wui_tk_scene_destroy(&scene);
}

static void overlay_layer_test(void) {
    wui_tk_surface surface = {0};
    wui_tk_box root = {0};
    struct layer_probe first = { .color = 0xFF000001u };
    struct layer_probe second = { .color = 0xFF000002u };
    wui_tk_widget child = {0};
    wui_tk_box_init(&root);
    wui_tk_widget_init(&first.widget, &LAYER_OPS, &first);
    wui_tk_widget_init(&second.widget, &LAYER_OPS, &second);
    wui_tk_widget_init(&child, NULL, NULL);
    assert(wui_tk_widget_add_child(&root.widget, &child));

    struct host_probe host = {0};
    const wui_tk_surface_host surface_host = { .request_frame = request_frame };
    wui_tk_surface_init(&surface, &surface_host, &host);
    wui_tk_surface_set_root(&surface, &root.widget);
    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f,
        .cell_w = 8.0f,
        .cell_h = 16.0f,
    });
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(100, 80));

    /* A widget that another widget holds is not an overlay. */
    assert(!wui_tk_surface_add_overlay(&surface, &child));
    assert(wui_tk_surface_add_overlay(&surface, &first.widget));
    assert(wui_tk_surface_add_overlay(&surface, &second.widget));
    assert(wui_tk_surface_overlay_count(&surface) == 2);
    assert(wui_tk_surface_overlay_at(&surface, 0) == &first.widget);
    assert(wui_tk_surface_overlay_at(&surface, 1) == &second.widget);

    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    /* The overlays are placed against the viewport and painted last. */
    assert(wui_tk_rect2i_eq(first.widget.bounds, wui_tk_rect2i_make(0, 0, 100, 80)));
    assert(wui_tk_rect2i_eq(second.widget.bounds, first.widget.bounds));
    assert(scene.op_count == 2);
    assert(wui_tk_color_to_argb32(scene.ops[0].color0) == 0xFF000001u);
    assert(wui_tk_color_to_argb32(scene.ops[1].color0) == 0xFF000002u);

    /* The topmost overlay takes the press. */
    wui_tk_ui_event press = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_PRESS,
            .pos = { .x = 10, .y = 10 },
        },
        0);
    assert(wui_tk_surface_dispatch(&surface, &press));
    assert(second.presses == 1 && first.presses == 0);

    assert(wui_tk_surface_remove_overlay(&surface, &second.widget));
    assert(wui_tk_surface_overlay_count(&surface) == 1);
    assert(!wui_tk_surface_remove_overlay(&surface, &second.widget));
    assert(wui_tk_widget_surface(&second.widget) == NULL);
    press.data.pointer.pos = wui_tk_vec2i_make(20, 20);
    assert(wui_tk_surface_dispatch(&surface, &press));
    assert(first.presses == 1);

    wui_tk_surface_destroy(&surface);
    assert(wui_tk_surface_overlay_count(&surface) == 0);
    wui_tk_widget_destroy(&root.widget);
    wui_tk_widget_destroy(&first.widget);
    wui_tk_widget_destroy(&second.widget);
    wui_tk_scene_destroy(&scene);
}

static void overlay_growth_test(void) {
    enum { OVERLAYS = 6 };
    wui_tk_box root = {0};
    struct layer_probe layers[OVERLAYS] = {0};
    wui_tk_box_init(&root);
    for (int i = 0; i < OVERLAYS; i++) {
        layers[i].color = 0xFF000100u + (uint32_t)i;
        wui_tk_widget_init(&layers[i].widget, &LAYER_OPS, &layers[i]);
    }

    struct host_probe host = {0};
    const wui_tk_surface_host surface_host = { .request_frame = request_frame };
    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, &surface_host, &host);
    wui_tk_surface_set_root(&surface, &root.widget);
    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f,
        .cell_w = 8.0f,
        .cell_h = 16.0f,
    });
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(100, 80));

    /* The surface grows its list, so it takes more than the first four. */
    for (int i = 0; i < OVERLAYS; i++) {
        assert(wui_tk_surface_add_overlay(&surface, &layers[i].widget));
    }
    assert(wui_tk_surface_overlay_count(&surface) == OVERLAYS);
    for (int i = 0; i < OVERLAYS; i++) {
        assert(wui_tk_surface_overlay_at(&surface, (size_t)i) == &layers[i].widget);
    }

    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(scene.op_count == OVERLAYS);
    for (int i = 0; i < OVERLAYS; i++) {
        assert(wui_tk_rect2i_eq(layers[i].widget.bounds, wui_tk_rect2i_make(0, 0, 100, 80)));
        assert(wui_tk_color_to_argb32(scene.ops[i].color0) == layers[i].color);
    }

    /* The last overlay in the list takes the press. */
    wui_tk_ui_event press = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_PRESS,
            .pos = { .x = 10, .y = 10 },
        },
        0);
    assert(wui_tk_surface_dispatch(&surface, &press));
    assert(layers[OVERLAYS - 1].presses == 1);
    for (int i = 0; i < OVERLAYS - 1; i++) {
        assert(layers[i].presses == 0);
    }

    /* A remove in the middle keeps the order of the rest. */
    assert(wui_tk_surface_remove_overlay(&surface, &layers[2].widget));
    assert(wui_tk_widget_surface(&layers[2].widget) == NULL);
    assert(wui_tk_surface_overlay_count(&surface) == OVERLAYS - 1);
    const int order[] = { 0, 1, 3, 4, 5 };
    for (size_t i = 0; i < sizeof(order) / sizeof(order[0]); i++) {
        assert(wui_tk_surface_overlay_at(&surface, i) == &layers[order[i]].widget);
    }

    wui_tk_surface_destroy(&surface);
    assert(wui_tk_surface_overlay_count(&surface) == 0);
    wui_tk_widget_destroy(&root.widget);
    for (int i = 0; i < OVERLAYS; i++) {
        wui_tk_widget_destroy(&layers[i].widget);
    }
    wui_tk_scene_destroy(&scene);
}

static void overlay_modal_focus_test(void) {
    struct layer_probe root_button = { .color = 0xFF000003u };
    struct layer_probe layer = { .color = 0xFF000004u, .small = true };
    struct layer_probe row = { .color = 0xFF000005u, .small = true };
    wui_tk_box root = {0};
    wui_tk_box_init(&root);
    wui_tk_widget_init(&root_button.widget, &LAYER_OPS, &root_button);
    wui_tk_widget_set_focusable(&root_button.widget, true);
    wui_tk_widget_init(&layer.widget, &LAYER_OPS, &layer);
    wui_tk_widget_init(&row.widget, &LAYER_OPS, &row);
    wui_tk_widget_set_focusable(&row.widget, true);
    assert(wui_tk_widget_add_child(&layer.widget, &row.widget));
    assert(wui_tk_widget_add_child(&root.widget, &root_button.widget));
    wui_tk_widget_set_modal(&layer.widget, true);

    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_root(&surface, &root.widget);
    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f,
        .cell_w = 8.0f,
        .cell_h = 16.0f,
    });
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(100, 80));
    wui_tk_surface_prepare(&surface);
    wui_tk_surface_focus(&surface, &root_button.widget);
    assert(wui_tk_surface_focused(&surface) == &root_button.widget);
    assert(!wui_tk_surface_has_modal(&surface));

    /* A modal overlay takes the focus and masks the root. */
    wui_tk_widget_set_placement(&layer.widget, (wui_tk_placement){ .kind = WUI_TK_PLACE_CENTER });
    assert(wui_tk_surface_add_overlay(&surface, &layer.widget));
    assert(wui_tk_surface_has_modal(&surface));
    assert(wui_tk_rect2i_eq(layer.widget.bounds, wui_tk_rect2i_make(40, 0, 20, 20)));
    assert(wui_tk_surface_focused(&surface) == &row.widget);
    assert(wui_tk_surface_hit_test(&surface, wui_tk_vec2i_make(45, 5)) == &row.widget);

    wui_tk_ui_event press = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_PRESS,
            .pos = { .x = 90, .y = 70 },
        },
        0);
    assert(wui_tk_surface_hit_test(&surface, press.data.pointer.pos) == &layer.widget);
    assert(wui_tk_surface_dispatch(&surface, &press));
    assert(layer.presses == 1 && root_button.presses == 0);
    assert(wui_tk_surface_focused(&surface) == &root_button.widget ||
           wui_tk_surface_focused(&surface) == &row.widget);

    /* The focus goes back to the widget that held it before. */
    assert(wui_tk_surface_remove_overlay(&surface, &layer.widget));
    assert(!wui_tk_surface_has_modal(&surface));
    wui_tk_surface_prepare(&surface);
    assert(wui_tk_surface_focused(&surface) == &root_button.widget);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root.widget);
    wui_tk_widget_destroy(&layer.widget);
}

struct modal_probe {
    wui_tk_widget widget;
    int focus_in;
    int focus_out;
};

static bool modal_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    struct modal_probe *probe = widget->userdata;
    if (event->kind == WUI_TK_EVENT_FOCUS_IN) {
        probe->focus_in++;
        return true;
    }
    if (event->kind == WUI_TK_EVENT_FOCUS_OUT) {
        probe->focus_out++;
        return true;
    }
    return false;
}

static const wui_tk_widget_ops MODAL_OPS = {
    .name = "modal-probe",
    .event_px = modal_event,
};

static void open_two_modals(
    wui_tk_surface *surface,
    wui_tk_widget *first_modal,
    wui_tk_widget *first_row,
    wui_tk_widget *last_row,
    wui_tk_widget *second_modal,
    wui_tk_widget *second_row) {
    assert(wui_tk_surface_add_overlay(surface, first_modal));
    assert(wui_tk_surface_focused(surface) == first_row);
    wui_tk_surface_focus(surface, last_row);
    assert(wui_tk_surface_add_overlay(surface, second_modal));
    assert(wui_tk_surface_focused(surface) == second_row);
}

static void nested_modal_focus_test(void) {
    struct modal_probe button = {0}, first_row = {0}, last_row = {0};
    struct modal_probe second_row = {0};
    wui_tk_box root = {0};
    wui_tk_widget first_modal = {0}, second_modal = {0};
    wui_tk_box_init(&root);
    wui_tk_widget_init(&button.widget, &MODAL_OPS, &button);
    wui_tk_widget_init(&first_row.widget, &MODAL_OPS, &first_row);
    wui_tk_widget_init(&last_row.widget, &MODAL_OPS, &last_row);
    wui_tk_widget_init(&second_row.widget, &MODAL_OPS, &second_row);
    wui_tk_widget_init(&first_modal, NULL, NULL);
    wui_tk_widget_init(&second_modal, NULL, NULL);
    wui_tk_widget_set_focusable(&button.widget, true);
    wui_tk_widget_set_focusable(&first_row.widget, true);
    wui_tk_widget_set_focusable(&last_row.widget, true);
    wui_tk_widget_set_focusable(&second_row.widget, true);
    assert(wui_tk_widget_add_child(&root.widget, &button.widget));
    assert(wui_tk_widget_add_child(&first_modal, &first_row.widget));
    assert(wui_tk_widget_add_child(&first_modal, &last_row.widget));
    assert(wui_tk_widget_add_child(&second_modal, &second_row.widget));
    wui_tk_widget_set_modal(&first_modal, true);
    wui_tk_widget_set_modal(&second_modal, true);

    wui_tk_surface surface = {0};
    ui_test_show(&surface, &root.widget, NULL, wui_tk_vec2i_make(100, 80));
    wui_tk_surface_prepare(&surface);
    wui_tk_surface_focus(&surface, &button.widget);
    assert(button.focus_in == 1);

    /* Each modal takes focus and restores it in reverse order. */
    open_two_modals(&surface, &first_modal, &first_row.widget, &last_row.widget,
                    &second_modal, &second_row.widget);
    assert(button.focus_out == 1 && last_row.focus_out == 1);

    /* The top modal gives the focus back to the widget that it took it from,
     * not to the widget below the first modal. */
    assert(wui_tk_surface_remove_overlay(&surface, &second_modal));
    assert(wui_tk_surface_focused(&surface) == &last_row.widget);
    assert(wui_tk_surface_has_modal(&surface));
    assert(surface.impl.focus_count == 1);
    assert(wui_tk_surface_remove_overlay(&surface, &first_modal));
    assert(wui_tk_surface_focused(&surface) == &button.widget);
    assert(!wui_tk_surface_has_modal(&surface));

    /* A modal can close below the top one. */
    open_two_modals(&surface, &first_modal, &first_row.widget, &last_row.widget,
                    &second_modal, &second_row.widget);
    assert(wui_tk_surface_remove_overlay(&surface, &first_modal));
    assert(wui_tk_surface_has_modal(&surface));
    assert(wui_tk_surface_focused(&surface) == &second_row.widget);
    assert(wui_tk_surface_remove_overlay(&surface, &second_modal));
    assert(!wui_tk_surface_has_modal(&surface));
    assert(wui_tk_surface_focused(&surface) == &button.widget);

    /* Dialogs that stop being modal give the focus back in the same way. */
    open_two_modals(&surface, &first_modal, &first_row.widget, &last_row.widget,
                    &second_modal, &second_row.widget);
    wui_tk_widget_set_modal(&first_modal, false);
    assert(wui_tk_surface_focused(&surface) == &second_row.widget);
    wui_tk_widget_set_modal(&second_modal, false);
    assert(!wui_tk_surface_has_modal(&surface));
    assert(wui_tk_surface_focused(&surface) == &button.widget);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root.widget);
    wui_tk_widget_destroy(&first_modal);
    wui_tk_widget_destroy(&second_modal);
}

static void retiring_background_modal_test(void) {
    wui_tk_surface surface = {0};
    wui_tk_widget root, top;
    wui_tk_widget_init(&root, NULL, NULL);
    wui_tk_widget_init(&top, NULL, NULL);
    wui_tk_widget_set_modal(&top, true);
    wui_tk_widget_set_focusable(&top, true);
    assert(wui_tk_surface_set_root(&surface, &root));
    wui_tk_surface_focus(&surface, &root);

    wui_tk_widget *dialog = wui_tk_column_new(NULL);
    wui_tk_widget *disabled = wui_tk_column_new(dialog);
    wui_tk_widget *enabled = wui_tk_column_new(dialog);
    assert(dialog && disabled && enabled);
    wui_tk_widget_set_focusable(disabled, true);
    wui_tk_widget_set_disabled(disabled, true);
    wui_tk_widget_set_focusable(enabled, true);
    wui_tk_widget_set_modal(dialog, true);
    assert(wui_tk_surface_add_overlay(&surface, dialog));
    assert(wui_tk_surface_focused(&surface) == enabled);
    assert(wui_tk_surface_add_overlay(&surface, &top));
    assert(wui_tk_surface_remove_overlay(&surface, dialog));
    wui_tk_widget_destroy(dialog);
    assert(wui_tk_surface_focused(&surface) == &top);
    assert(wui_tk_surface_remove_overlay(&surface, &top));
    assert(wui_tk_surface_focused(&surface) == &root);
    assert(surface.impl.focus_count == 0);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root);
    wui_tk_widget_destroy(&top);
}

struct post_probe {
    int runs;
    bool ran_busy;
    wui_tk_widget widget;
};

static void post_run(wui_tk_surface *surface, void *userdata) {
    struct post_probe *probe = userdata;
    probe->runs++;
    probe->ran_busy = wui_tk_surface_busy(surface);
}

static bool post_press(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    struct post_probe *probe = widget->userdata;
    if (event->kind != WUI_TK_EVENT_KEY) {
        return false;
    }
    /* The surface is busy during dispatch, so a handler posts its work
     * instead of freeing a widget. */
    assert(wui_tk_surface_busy(wui_tk_widget_surface(widget)));
    assert(wui_tk_surface_post(wui_tk_widget_surface(widget), post_run, probe));
    return true;
}

struct input_events {
    int entered, left, text;
};

static bool observe_input(wui_tk_widget *widget, const wui_tk_ui_event *event, void *userdata) {
    struct input_events *events = userdata;
    if (event->kind == WUI_TK_EVENT_FOCUS_IN) {
        assert(wui_tk_widget_has_focus(widget));
        events->entered++;
    } else if (event->kind == WUI_TK_EVENT_FOCUS_OUT) {
        assert(!wui_tk_widget_has_focus(widget));
        events->left++;
    } else if (event->kind == WUI_TK_EVENT_TEXT) {
        events->text++;
    }
    return false;
}

static void control_focus_notifications_test(void) {
    struct input_events events = {0};
    wui_tk_surface surface;
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_widget *root = wui_tk_column_new(NULL);
    wui_tk_input *input = wui_tk_input_new(root, "");
    wui_tk_widget *widget = wui_tk_input_widget(input);
    wui_tk_widget_set_event_handler(widget, observe_input, &events);
    assert(wui_tk_surface_set_root(&surface, root));
    wui_tk_widget_focus(widget);
    wui_tk_widget_focus(widget);
    wui_tk_ui_event text = wui_tk_ui_event_text("a", 1u, 1u);
    assert(wui_tk_surface_dispatch(&surface, &text));
    assert(wui_tk_input_text(input)[0] == 'a');
    wui_tk_surface_focus(&surface, NULL);
    assert(events.entered == 1 && events.left == 1 && events.text == 0);
    assert(wui_tk_surface_finish(&surface));
    wui_tk_widget_destroy(root);
}

static bool post_handler(wui_tk_widget *widget, const wui_tk_ui_event *event, void *userdata) {
    (void)userdata;
    return post_press(widget, event);
}

static const wui_tk_widget_ops POST_OPS = {
    .name = "post-probe",
    .event_px = post_press,
};

static void surface_post_runs_after_dispatch_test(void) {
    struct post_probe probe = {0};
    wui_tk_widget_init(&probe.widget, &POST_OPS, &probe);
    wui_tk_widget_set_focusable(&probe.widget, true);

    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_root(&surface, &probe.widget);
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(100, 80));
    wui_tk_surface_prepare(&surface);

    wui_tk_ui_event key = wui_tk_ui_event_key(
        (wui_tk_key_event){
            .key = WUI_TK_UI_KEY_CHAR,
            .text = 'k',
        },
        0);
    assert(wui_tk_surface_dispatch(&surface, &key));
    assert(probe.runs == 1 && !probe.ran_busy);

    /* An idle surface runs the function at once. */
    assert(wui_tk_surface_post(&surface, post_run, &probe));
    assert(probe.runs == 2);

    /* A post from the dispatch runs when the dispatch ends. */
    wui_tk_widget_set_event_handler(&probe.widget, post_handler, &probe);
    assert(wui_tk_surface_dispatch(&surface, &key));
    assert(wui_tk_surface_busy(&surface) == false);
    wui_tk_surface_destroy(&surface);
    assert(wui_tk_surface_root(&surface) == NULL);
    assert(wui_tk_surface_overlay_count(&surface) == 0);
    wui_tk_widget_destroy(&probe.widget);
}

static bool destroy_while_busy(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    if (event->kind != WUI_TK_EVENT_KEY) {
        return false;
    }
    wui_tk_surface *surface = wui_tk_widget_surface(widget);
    assert(wui_tk_surface_busy(surface));
    wui_tk_surface_destroy(surface);
    assert(!wui_tk_surface_finish(surface));
    return true;
}

static void busy_heap_surface_destroy_test(void) {
    static const wui_tk_widget_ops ops = { .event_px = destroy_while_busy };
    wui_tk_widget root = {0};
    wui_tk_widget_init(&root, &ops, NULL);
    wui_tk_surface *surface = wui_tk_surface_create(NULL);
    assert(wui_tk_surface_set_root(surface, &root));
    wui_tk_ui_event key = wui_tk_ui_event_key((wui_tk_key_event){0}, 0);
    assert(wui_tk_surface_dispatch(surface, &key));
    assert(wui_tk_surface_root(surface) == &root);
    assert(wui_tk_surface_finish(surface));
    assert(!wui_tk_widget_surface(&root));
    wui_tk_surface_destroy(surface);
    wui_tk_widget_destroy(&root);
}

static void destroy_post(wui_tk_surface *surface, void *userdata) {
    post_run(surface, userdata);
    wui_tk_surface_destroy(surface);
}

static void dispatch_post(wui_tk_surface *surface, void *userdata) {
    (void)userdata;
    wui_tk_ui_event key = wui_tk_ui_event_key((wui_tk_key_event){0}, 0);
    assert(wui_tk_surface_dispatch(surface, &key));
}

static bool queue_destroy(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    wui_tk_surface *surface = wui_tk_widget_surface(widget);
    if (event->kind == WUI_TK_EVENT_WINDOW_FOCUS) {
        assert(wui_tk_surface_post(surface, dispatch_post, NULL));
    } else if (event->kind == WUI_TK_EVENT_KEY || event->kind == WUI_TK_EVENT_FOCUS_OUT) {
        assert(wui_tk_surface_post(surface, destroy_post, widget->userdata));
    } else {
        return false;
    }
    assert(wui_tk_surface_post(surface, post_run, widget->userdata));
    return true;
}

static void destroy_during_post_drain_test(void) {
    static const wui_tk_widget_ops ops = { .event_px = queue_destroy };
    struct post_probe probe = {0};
    wui_tk_widget_init(&probe.widget, &ops, &probe);
    wui_tk_surface *surface = wui_tk_surface_create(NULL);
    assert(wui_tk_surface_set_root(surface, &probe.widget));
    wui_tk_ui_event focus = wui_tk_ui_event_window_focus(true, 0);
    assert(wui_tk_surface_dispatch(surface, &focus));
    assert(probe.runs == 1 && !probe.ran_busy);
    assert(!wui_tk_widget_surface(&probe.widget));

    /* Detaching a focused root can queue another destroy during teardown. */
    surface = wui_tk_surface_create(NULL);
    assert(wui_tk_surface_set_root(surface, &probe.widget));
    wui_tk_surface_focus(surface, &probe.widget);
    wui_tk_surface_destroy(surface);
    assert(probe.runs == 2 && !probe.ran_busy);
    assert(!wui_tk_widget_surface(&probe.widget));

    surface = wui_tk_surface_create(NULL);
    assert(wui_tk_surface_set_root(surface, &probe.widget));
    wui_tk_surface_focus(surface, &probe.widget);
    assert(wui_tk_surface_set_root(surface, NULL));
    assert(probe.runs == 3 && !probe.ran_busy);
    assert(!wui_tk_widget_surface(&probe.widget));
    wui_tk_widget_destroy(&probe.widget);
}

static void direct_focus_posts_destroy_test(void) {
    static const wui_tk_widget_ops ops = { .event_px = queue_destroy };
    struct post_probe probe = {0};
    wui_tk_widget_init(&probe.widget, &ops, &probe);
    wui_tk_surface *surface = wui_tk_surface_create(NULL);
    assert(wui_tk_surface_set_root(surface, &probe.widget));
    wui_tk_surface_focus(surface, &probe.widget);
    wui_tk_surface_focus(surface, NULL);
    assert(probe.runs == 1 && !probe.ran_busy);
    assert(!wui_tk_widget_surface(&probe.widget));
    wui_tk_widget_destroy(&probe.widget);
}

static bool destroy_surface_on_blur(
    wui_tk_widget *widget, const wui_tk_ui_event *event, void *userdata) {
    if (event->kind != WUI_TK_EVENT_FOCUS_OUT) {
        return false;
    }
    wui_tk_surface *surface = wui_tk_widget_surface(widget);
    assert(wui_tk_surface_busy(surface));
    assert(wui_tk_surface_post(surface, destroy_post, userdata));
    return true;
}

static void destroy_focused_view_posts_destroy_test(void) {
    struct post_probe probe = {0};
    wui_tk_widget *root = NULL;
    struct wui_tk_view *view = wui_tk_view_mount(&(wui_tk_node_desc){
        .kind = WUI_TK_NODE_COLUMN,
        .bind_widget = &root,
        .on_event = destroy_surface_on_blur,
        .event_userdata = &probe,
    }, NULL);
    assert(view && root);
    wui_tk_surface *surface = wui_tk_surface_create(NULL);
    assert(wui_tk_surface_set_root(surface, root));
    wui_tk_surface_focus(surface, root);
    wui_tk_view_destroy(view);
    assert(!root && probe.runs == 1 && !probe.ran_busy);
}

struct retiring_view {
    struct wui_tk_view *view;
    struct post_probe posts;
};

static void reinit_post(wui_tk_surface *surface, void *userdata) {
    post_run(surface, userdata);
    assert(wui_tk_surface_finish(surface));
    wui_tk_surface_init(surface, NULL, NULL);
}

static bool retire_view_on_blur(
    wui_tk_widget *widget, const wui_tk_ui_event *event, void *userdata) {
    if (event->kind != WUI_TK_EVENT_FOCUS_OUT) {
        return false;
    }
    struct retiring_view *probe = userdata;
    wui_tk_surface *surface = wui_tk_widget_surface(widget);
    assert(wui_tk_surface_busy(surface));
    assert(wui_tk_surface_post(surface, reinit_post, &probe->posts));
    /* Finishing cancels the ordinary post but must reclaim both generations of nodes. */
    assert(wui_tk_view_update(probe->view, &(wui_tk_node_desc){ .kind = WUI_TK_NODE_COLUMN }, NULL));
    wui_tk_view_destroy(probe->view);
    probe->view = NULL;
    assert(wui_tk_surface_post(surface, post_run, &probe->posts));
    return true;
}

static void canceled_posts_reclaim_view_storage_test(void) {
    struct retiring_view probe = {0};
    wui_tk_node_desc label = { .kind = WUI_TK_NODE_LABEL, .key = WUI_TK_LIT("retired") };
    probe.view = wui_tk_view_mount(&(wui_tk_node_desc){
        .kind = WUI_TK_NODE_COLUMN,
        .children = &label,
        .child_count = 1,
        .on_event = retire_view_on_blur,
        .event_userdata = &probe,
    }, NULL);
    assert(probe.view);
    wui_tk_surface surface = {0};
    wui_tk_widget next = {0};
    wui_tk_widget_init(&next, NULL, NULL);
    assert(wui_tk_surface_set_root(&surface, wui_tk_view_root(probe.view)));
    wui_tk_surface_focus(&surface, wui_tk_view_root(probe.view));
    assert(wui_tk_surface_set_root(&surface, &next));
    assert(!probe.view && probe.posts.runs == 1 && !probe.posts.ran_busy);
    assert(!wui_tk_widget_surface(&next) && !wui_tk_surface_root(&surface));
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&next);
}

struct post_window {
    wui_tk_scene scene;
    wui_tk_surface surface;
    bool close_on_request;
};

static void close_window_post(wui_tk_surface *surface, void *userdata) {
    struct post_window *window = userdata;
    assert(wui_tk_surface_finish(surface));
    wui_tk_scene_destroy(&window->scene);
    free(window);
}

static void queue_window_close(wui_tk_widget *widget) {
    if (widget->userdata) {
        wui_tk_surface *surface = wui_tk_widget_surface(widget);
        assert(wui_tk_surface_busy(surface));
        assert(wui_tk_surface_post(surface, close_window_post, widget->userdata));
    }
}

static bool close_from_focus_out(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    if (event->kind != WUI_TK_EVENT_FOCUS_OUT) {
        return false;
    }
    queue_window_close(widget);
    return true;
}

static void close_on_frame_request(void *userdata) {
    struct post_window *window = userdata;
    assert(wui_tk_surface_busy(&window->surface));
    if (!window->close_on_request) {
        return;
    }
    assert(wui_tk_surface_post(&window->surface, close_window_post, window));
    /* Finishing the embedded surface must cancel the second close. */
    assert(wui_tk_surface_post(&window->surface, close_window_post, window));
}

static bool handle_window_focus(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    (void)widget;
    return event->kind == WUI_TK_EVENT_WINDOW_FOCUS;
}

static uint64_t request_next_frame(wui_tk_widget *widget, uint64_t now_ms) {
    (void)widget;
    return now_ms;
}

static void post_closes_window_after_frame_request_test(void) {
    static const wui_tk_widget_ops ops = { .event_px = handle_window_focus, .tick = request_next_frame };
    const wui_tk_surface_host host = { .request_frame = close_on_frame_request };
    for (int tick = 0; tick < 2; tick++) {
        struct post_window *window = calloc(1, sizeof(*window));
        assert(window);
        wui_tk_widget root = {0};
        wui_tk_widget_init(&root, &ops, NULL);
        wui_tk_surface_init(&window->surface, &host, window);
        assert(wui_tk_surface_set_root(&window->surface, &root));
        assert(wui_tk_surface_take_frame_request(&window->surface));
        window->close_on_request = true;
        if (tick) {
            assert(wui_tk_surface_tick(&window->surface, 1));
        } else {
            wui_tk_ui_event focus = wui_tk_ui_event_window_focus(true, 0);
            assert(wui_tk_surface_dispatch(&window->surface, &focus));
        }
        assert(!wui_tk_widget_surface(&root));
        wui_tk_widget_destroy(&root);
    }
}

static void post_releases_enclosing_window_test(void) {
    static const wui_tk_widget_ops ops = {
        .prepare = queue_window_close,
        .event_px = close_from_focus_out,
    };
    wui_tk_widget root = {0};
    struct post_window *window = calloc(1, sizeof(*window));
    assert(window);
    wui_tk_widget_init(&root, &ops, window);
    assert(wui_tk_surface_set_root(&window->surface, &root));
    assert(!wui_tk_widget_surface(&root));

    window = calloc(1, sizeof(*window));
    assert(window);
    root.userdata = NULL;
    assert(wui_tk_surface_set_root(&window->surface, &root));
    root.userdata = window;
    assert(wui_tk_surface_build_scene(&window->surface, &window->scene) == WUI_TK_OK);
    assert(!wui_tk_widget_surface(&root));

    window = calloc(1, sizeof(*window));
    assert(window);
    root.userdata = NULL;
    assert(wui_tk_surface_set_root(&window->surface, &root));
    root.userdata = window;
    wui_tk_surface_focus(&window->surface, &root);
    assert(wui_tk_surface_finish(&window->surface));
    assert(!wui_tk_widget_surface(&root));
    wui_tk_widget_destroy(&root);
}

static bool attach_on_focus_out(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    if (event->kind != WUI_TK_EVENT_FOCUS_OUT) {
        return false;
    }
    assert(wui_tk_widget_add_child(widget, widget->userdata));
    return true;
}

static void root_attached_during_replacement_test(void) {
    static const wui_tk_widget_ops ops = { .event_px = attach_on_focus_out };
    wui_tk_surface surface = {0};
    wui_tk_widget old = {0}, next = {0};
    wui_tk_widget_init(&next, NULL, NULL);
    wui_tk_widget_init(&old, &ops, &next);
    assert(wui_tk_surface_set_root(&surface, &old));
    wui_tk_surface_focus(&surface, &old);
    assert(!wui_tk_surface_set_root(&surface, &next));
    assert(!wui_tk_surface_root(&surface));
    assert(next.parent == &old && !wui_tk_widget_surface(&next));
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&old);
}

static void exclusive_surface_attachment_test(void) {
    wui_tk_surface first = {0}, second = {0};
    wui_tk_widget root = {0}, other = {0}, child = {0};
    wui_tk_widget *overlay = wui_tk_column_new(NULL);
    assert(overlay);
    wui_tk_widget_init(&root, NULL, NULL);
    wui_tk_widget_init(&other, NULL, NULL);
    wui_tk_widget_init(&child, NULL, NULL);
    assert(wui_tk_surface_set_root(&first, &root));
    assert(wui_tk_surface_set_root(&second, &other));
    assert(wui_tk_surface_add_overlay(&first, overlay));
    assert(!wui_tk_surface_add_overlay(&first, overlay));
    assert(!wui_tk_surface_add_overlay(&first, &root));
    assert(!wui_tk_surface_set_root(&first, overlay));
    assert(!wui_tk_surface_set_root(&second, overlay));
    assert(!wui_tk_surface_set_root(&second, &root));
    assert(!wui_tk_widget_add_child(&root, overlay));
    assert(!wui_tk_widget_insert_child(overlay, &root, NULL));
    assert(!wui_tk_widget_add_child(&other, &root));
    assert(!wui_tk_surface_add_overlay(&second, overlay));
    wui_tk_widget *batch[] = { &child, overlay };
    assert(!wui_tk_widget_add_children(&other, batch, 2));
    assert(!child.parent && !wui_tk_widget_surface(&child));
    assert(wui_tk_surface_root(&second) == &other);
    assert(wui_tk_widget_surface(&other) == &second && !other.first_child);
    assert(wui_tk_surface_overlay_count(&second) == 0);
    assert(wui_tk_surface_root(&first) == &root);
    assert(wui_tk_widget_surface(&root) == &first && !root.parent && !root.first_child);
    assert(wui_tk_surface_set_root(&first, &root));
    assert(wui_tk_surface_overlay_count(&first) == 1);
    assert(wui_tk_surface_overlay_at(&first, 0) == overlay);
    assert(wui_tk_widget_surface(overlay) == &first && !overlay->parent);

    assert(wui_tk_surface_remove_overlay(&first, overlay));
    assert(wui_tk_surface_set_root(&first, overlay));
    assert(wui_tk_surface_add_overlay(&first, &root));
    assert(wui_tk_surface_remove_overlay(&first, &root));
    assert(wui_tk_surface_set_root(&first, NULL));
    assert(wui_tk_surface_set_root(&second, overlay));
    assert(!wui_tk_widget_surface(&other));
    assert(wui_tk_widget_add_child(overlay, &root));
    assert(wui_tk_widget_add_child(overlay, &child));
    assert(wui_tk_widget_insert_child(overlay, &child, &root));
    assert(overlay->first_child == &child && overlay->last_child == &root);
    assert(wui_tk_widget_remove_child(overlay, &root));
    assert(wui_tk_widget_remove_child(overlay, &child));
    assert(wui_tk_surface_set_root(&second, &root));
    assert(wui_tk_surface_add_overlay(&second, overlay));
    wui_tk_widget_destroy(overlay);
    assert(wui_tk_surface_overlay_count(&second) == 0);
    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&second, &scene) == WUI_TK_OK);
    wui_tk_scene_destroy(&scene);
    wui_tk_surface_destroy(&first);
    wui_tk_surface_destroy(&second);
    wui_tk_widget_destroy(&root);
    wui_tk_widget_destroy(&other);
    wui_tk_widget_destroy(&child);
}

static bool drop_over_event(wui_tk_widget *widget, const wui_tk_ui_event *event, void *userdata) {
    (void)widget;
    (void)userdata;
    return event->kind == WUI_TK_EVENT_DRAG_OVER;
}

static void drag_hover_leave_once_test(void) {
    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_widget a = {0}, b = {0};
    bool enter = false;
    assert(!wui_tk_surface_drag_hover(&surface, &a, &enter) && enter);
    assert(!wui_tk_surface_drag_hover(&surface, &a, &enter) && !enter);
    assert(wui_tk_surface_drag_target(&surface) == &a);
    assert(wui_tk_surface_drag_hover(&surface, &b, &enter) == &a && enter);
    assert(wui_tk_surface_drag_target(&surface) == &b);
    assert(wui_tk_surface_drag_hover(&surface, NULL, &enter) == &b);
    assert(wui_tk_surface_drag_target(&surface) == NULL);
    assert(!wui_tk_surface_drag_hover(&surface, NULL, &enter));
    wui_tk_surface_destroy(&surface);
}

static void drop_target_clears_on_leave_test(void) {
    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_widget root = {0};
    wui_tk_widget_init(&root, NULL, NULL);
    assert(wui_tk_surface_set_root(&surface, &root));

    wui_tk_widget *target = malloc(sizeof *target);
    assert(target);
    wui_tk_widget_init(target, NULL, NULL);
    wui_tk_widget_set_event_handler(target, drop_over_event, NULL);
    assert(wui_tk_widget_add_child(&root, target));

    bool enter = false;
    assert(!wui_tk_surface_drag_hover(&surface, target, &enter) && enter);
    assert(wui_tk_surface_drag_target(&surface) == target);

    wui_tk_widget_destroy(target);
    free(target);

    wui_tk_ui_event over = { .kind = WUI_TK_EVENT_DRAG_OVER };
    wui_tk_widget *stale = wui_tk_surface_drag_target(&surface);
    if (stale) {
        wui_tk_widget_event(stale, &over);
    }
    assert(wui_tk_surface_drag_target(&surface) == NULL);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root);
}

struct pointer_probe {
    int motions;
    int leaves;
};

static bool pointer_probe_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    struct pointer_probe *probe = widget->userdata;
    if (event->kind != WUI_TK_EVENT_POINTER) {
        return false;
    }
    if (event->data.pointer.kind == WUI_TK_POINTER_MOTION) {
        probe->motions++;
    }
    if (event->data.pointer.kind == WUI_TK_POINTER_LEAVE) {
        probe->leaves++;
    }
    return true;
}

static const wui_tk_widget_ops POINTER_PROBE_OPS = {
    .name = "pointer-probe",
    .event_px = pointer_probe_event,
};

static void hover_leave_skips_a_destroyed_subtree_test(void) {
    for (int destroy = 0; destroy < 2; destroy++) {
        wui_tk_surface surface = {0};
        wui_tk_surface_init(&surface, NULL, NULL);
        wui_tk_widget root = {0}, parent = {0};
        struct pointer_probe probe = {0};
        wui_tk_widget child = {0};
        wui_tk_widget_init(&root, NULL, NULL);
        wui_tk_widget_init(&parent, NULL, NULL);
        wui_tk_widget_init(&child, &POINTER_PROBE_OPS, &probe);
        wui_tk_widget_set_fixed_size(&child, wui_tk_vec2i_make(40, 40));
        assert(wui_tk_widget_add_child(&root, &parent));
        assert(wui_tk_widget_add_child(&parent, &child));
        assert(wui_tk_surface_set_root(&surface, &root));
        wui_tk_surface_resize(&surface, wui_tk_vec2i_make(100, 100));
        wui_tk_surface_prepare(&surface);
        wui_tk_ui_event move = wui_tk_ui_event_pointer(
            (wui_tk_pointer_event){
                .kind = WUI_TK_POINTER_MOTION,
                .pos = { .x = 10, .y = 10 },
            },
            0);
        wui_tk_surface_dispatch(&surface, &move);
        assert(probe.motions == 1 && probe.leaves == 0);

        if (destroy) {
            wui_tk_widget_destroy(&parent);
            assert(probe.leaves == 0);
        } else {
            assert(wui_tk_widget_remove_child(&root, &parent));
            assert(probe.leaves == 1);
        }
        wui_tk_surface_dispatch(&surface, &move);
        assert(probe.leaves == (destroy ? 0 : 1));
        wui_tk_surface_destroy(&surface);
        wui_tk_widget_destroy(&child);
        wui_tk_widget_destroy(&parent);
        wui_tk_widget_destroy(&root);
    }
}

struct scroll_probe {
    float last_delta;
    wui_tk_vec2f offset;
    uint32_t last_button;
    int32_t last_lines;
    int count;
};

static bool scroll_probe_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    struct scroll_probe *p = widget->userdata;
    if (event->kind == WUI_TK_EVENT_POINTER &&
        event->data.pointer.kind == WUI_TK_POINTER_SCROLL) {
        p->last_delta = event->data.pointer.scroll_delta;
        p->offset = wui_tk_scroll_delta_px(&event->data.pointer, wui_tk_vec2f_splat(32));
        p->last_button = event->data.pointer.button;
        p->last_lines = event->data.pointer.scroll_lines;
        p->count++;
        return true;
    }
    return false;
}

static const wui_tk_widget_ops SCROLL_PROBE_OPS = { .event_px = scroll_probe_event };

static void scroll_delta_preserves_sign_test(void) {
    wui_tk_surface surface = {0};
    wui_tk_widget root = {0};
    struct scroll_probe probe = {0};
    wui_tk_widget_init(&root, &SCROLL_PROBE_OPS, &probe);
    ui_test_show(&surface, &root, NULL, wui_tk_vec2i_make(100, 100));
    wui_tk_surface_prepare(&surface);

    static const struct {
        float sx, sy;
        float lo, hi;
        int32_t lines;
        uint32_t button;
    } cases[] = {
        { 0.0f, 2.0f, 1.5f, 2.5f, 1, (uint32_t)WUI_TK_POINTER_WHEEL_UP },
        { 0.0f, -3.0f, -3.5f, -2.5f, -1, (uint32_t)WUI_TK_POINTER_WHEEL_DOWN },
        { 1.5f, 0.0f, 1.0f, 2.0f, 1, (uint32_t)WUI_TK_POINTER_WHEEL_RIGHT },
        { -2.5f, 0.0f, -3.0f, -2.0f, -1, (uint32_t)WUI_TK_POINTER_WHEEL_LEFT },
    };
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i++) {
        wui_tk_ui_event ev = wui_tk_ui_event_pointer(
            (wui_tk_pointer_event){
                .kind = WUI_TK_POINTER_SCROLL,
                .pos = { .x = 20, .y = 20 },
                .scroll_x = cases[i].sx,
                .scroll_y = cases[i].sy,
            }, 0u);
        assert(wui_tk_surface_dispatch(&surface, &ev));
        assert(probe.count == (int)(i + 1u));
        assert(probe.last_delta > cases[i].lo && probe.last_delta < cases[i].hi);
        assert(probe.last_lines == cases[i].lines && probe.last_button == cases[i].button);
    }
    wui_tk_ui_event motion = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_SCROLL, .pos = { 20, 20 }, .scroll_is_distance = true,
        .scroll_x = 0.25f, .scroll_y = -0.125f, .scroll_delta = 0.25f,
    }, 0);
    assert(wui_tk_surface_dispatch(&surface, &motion));
    assert(wui_tk_vec2f_eq(probe.offset, wui_tk_vec2f_make(0.25f, 0.125f)));
    assert(probe.last_button == WUI_TK_POINTER_WHEEL_RIGHT);
    motion.data.pointer.scroll_x = NAN;
    assert(wui_tk_surface_dispatch(&surface, &motion));
    assert(probe.last_button == WUI_TK_POINTER_WHEEL_DOWN);
    assert(wui_tk_vec2f_eq(probe.offset, wui_tk_vec2f_make(0, 0.125f)));

    /* A stationary gesture end is not a wheel step. */
    int count = probe.count;
    motion.data.pointer.scroll_x = motion.data.pointer.scroll_y = 0;
    motion.data.pointer.scroll_delta = 0;
    motion.data.pointer.button = WUI_TK_POINTER_WHEEL_DOWN;
    assert(!wui_tk_surface_dispatch(&surface, &motion));
    assert(probe.count == count);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root);
}

struct window_focus_log {
    const wui_tk_widget *order[8];
    int count;
    uint8_t last_focused;
};

struct window_focus_node {
    wui_tk_widget widget;
    struct window_focus_log *log;
    bool consume;
};

static bool window_focus_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    struct window_focus_node *node = widget->userdata;
    if (event->kind != WUI_TK_EVENT_WINDOW_FOCUS) {
        return false;
    }
    assert(node->log->count < (int)(sizeof(node->log->order) / sizeof(node->log->order[0])));
    node->log->order[node->log->count++] = widget;
    node->log->last_focused = event->data.window_focused;
    return node->consume;
}

static const wui_tk_widget_ops WINDOW_FOCUS_OPS = {
    .name = "window-focus-probe",
    .event_px = window_focus_event,
};

static void check_focus_delivery(
    struct window_focus_log *log,
    wui_tk_surface *surface,
    wui_tk_widget *focus_target,
    wui_tk_widget *root,
    const wui_tk_ui_event *ev,
    wui_tk_widget *const *want_order,
    int want_count) {
    if (focus_target) {
        wui_tk_surface_focus(surface, focus_target);
    }
    *log = (struct window_focus_log){0};
    wui_tk_surface_deliver_window_focus(surface, root, ev);
    assert(log->count == want_count && log->last_focused == ev->data.window_focused);
    for (int i = 0; i < want_count; i++) {
        assert(log->order[i] == want_order[i]);
    }
}

static void deliver_window_focus_test(void) {
    struct window_focus_log log = {0};
    struct window_focus_node outer = { .log = &log };
    struct window_focus_node root = { .log = &log };
    struct window_focus_node child = { .log = &log };
    struct window_focus_node modal = { .log = &log };
    struct window_focus_node modal_child = { .log = &log };
    struct window_focus_node overlay = { .log = &log };
    struct window_focus_node *nodes[] = { &outer, &root, &child, &modal, &modal_child, &overlay };
    for (size_t i = 0u; i < sizeof(nodes) / sizeof(nodes[0]); i++) {
        wui_tk_widget_init(&nodes[i]->widget, &WINDOW_FOCUS_OPS, nodes[i]);
        wui_tk_widget_set_focusable(&nodes[i]->widget, true);
    }

    assert(wui_tk_widget_add_child(&outer.widget, &root.widget));
    assert(wui_tk_widget_add_child(&root.widget, &child.widget));
    assert(wui_tk_widget_add_child(&root.widget, &modal.widget));
    assert(wui_tk_widget_add_child(&modal.widget, &modal_child.widget));

    wui_tk_surface surface = {0};
    ui_test_show(&surface, &outer.widget, NULL, wui_tk_vec2i_make(100, 100));
    assert(wui_tk_surface_add_overlay(&surface, &overlay.widget));
    wui_tk_surface_prepare(&surface);

    const wui_tk_ui_event ev_true = wui_tk_ui_event_window_focus(true, 1u);
    const wui_tk_ui_event ev_false = wui_tk_ui_event_window_focus(false, 2u);

    /* NULL surface, root, or event arguments are skipped safely. */
    wui_tk_surface_focus(&surface, &child.widget);
    wui_tk_surface_deliver_window_focus(NULL, NULL, NULL);
    wui_tk_surface_deliver_window_focus(&surface, &root.widget, NULL);
    assert(log.count == 0);

    wui_tk_widget *ro[] = { &root.widget, &outer.widget };
    wui_tk_widget *ch[] = { &child.widget };
    wui_tk_widget *oro[] = { &overlay.widget, &root.widget, &outer.widget };
    wui_tk_widget *cro[] = { &child.widget, &root.widget, &outer.widget };
    wui_tk_widget *mro[] = { &modal.widget, &root.widget, &outer.widget };
    wui_tk_widget *mcro[] = { &modal_child.widget, &modal.widget, &root.widget, &outer.widget };
    wui_tk_widget *cmro[] = { &child.widget, &modal.widget, &root.widget, &outer.widget };
    wui_tk_widget *mo[] = { &modal.widget };

    check_focus_delivery(&log, NULL, NULL, &root.widget, &ev_false, ro, 2);
    check_focus_delivery(&log, &surface, NULL, NULL, &ev_true, ch, 1);

    /* A focused widget outside the upward path from root receives the event before root. */
    check_focus_delivery(&log, &surface, &overlay.widget, &root.widget, &ev_false, oro, 3);
    check_focus_delivery(&log, &surface, &child.widget, &root.widget, &ev_true, cro, 3);

    /* A focused widget on the root delivery path receives the event once without duplication. */
    check_focus_delivery(&log, &surface, &root.widget, &root.widget, &ev_false, ro, 2);
    check_focus_delivery(&log, &surface, &outer.widget, &root.widget, &ev_true, ro, 2);

    /* Active modal scopes the root delivery path to modal -> root -> outer. */
    wui_tk_widget_set_modal(&modal.widget, true);
    check_focus_delivery(&log, &surface, &modal.widget, &root.widget, &ev_false, mro, 3);
    check_focus_delivery(&log, &surface, &modal_child.widget, &root.widget, &ev_true, mcro, 4);
    check_focus_delivery(&log, &surface, &child.widget, &root.widget, &ev_false, cmro, 4);

    modal.consume = true;
    check_focus_delivery(&log, &surface, &root.widget, &root.widget, &ev_true, mo, 1);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&outer.widget);
    wui_tk_widget_destroy(&overlay.widget);
}

struct teardown_root_probe {
    wui_tk_widget *content;
    int prepares;
};

static void teardown_root_prepare(wui_tk_widget *widget) {
    struct teardown_root_probe *probe = widget->userdata;
    probe->prepares++;
    if (probe->content && widget->first_child != probe->content) {
        if (probe->content->parent) {
            (void)wui_tk_widget_remove_child(probe->content->parent, probe->content);
        }
        (void)wui_tk_widget_insert_child(widget, probe->content, widget->first_child);
    }
}

static const wui_tk_widget_ops TEARDOWN_ROOT_OPS = {
    .name = "teardown-root-probe",
    .prepare = teardown_root_prepare,
};

static void destroy_with_overlays_skips_prepare_and_frame_request_test(void) {
    struct host_probe host = {0};
    const wui_tk_surface_host surface_host = { .request_frame = request_frame };
    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, &surface_host, &host);

    wui_tk_widget *content = wui_tk_column_new(NULL);
    assert(content);
    wui_tk_scrollview *sv = wui_tk_scrollview_new(content);
    assert(sv);

    struct focus_probe root_focus = {0};
    wui_tk_widget root_focusable = {0};
    wui_tk_widget_init(&root_focusable, &FOCUS_OPS, &root_focus);
    wui_tk_widget_set_focusable(&root_focusable, true);
    assert(wui_tk_widget_add_child(content, &root_focusable));

    struct teardown_root_probe root_probe = { .content = content };
    wui_tk_widget root = {0};
    wui_tk_widget_init(&root, &TEARDOWN_ROOT_OPS, &root_probe);

    struct focus_probe overlay_focus = {0};
    wui_tk_widget modal_overlay = {0};
    wui_tk_widget modal_child = {0};
    wui_tk_widget_init(&modal_overlay, NULL, NULL);
    wui_tk_widget_set_modal(&modal_overlay, true);
    wui_tk_widget_init(&modal_child, &FOCUS_OPS, &overlay_focus);
    wui_tk_widget_set_focusable(&modal_child, true);
    assert(wui_tk_widget_add_child(&modal_overlay, &modal_child));

    struct pointer_probe hover_probe = {0};
    wui_tk_widget hover_overlay = {0};
    wui_tk_widget_init(&hover_overlay, &POINTER_PROBE_OPS, &hover_probe);
    wui_tk_widget_set_fixed_size(&hover_overlay, wui_tk_vec2i_make(60, 60));

    assert(wui_tk_surface_set_root(&surface, &root));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(120, 80));
    wui_tk_surface_focus(&surface, &root_focusable);
    assert(root_focus.focus_in == 1);

    assert(wui_tk_surface_add_overlay(&surface, &modal_overlay));
    assert(wui_tk_surface_focused(&surface) == &modal_child);
    assert(overlay_focus.focus_in == 1 && root_focus.focus_out == 1);

    assert(wui_tk_surface_add_overlay(&surface, &hover_overlay));
    wui_tk_ui_event move = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_MOTION,
            .pos = { .x = 10, .y = 10 },
        },
        0u);
    wui_tk_surface_dispatch(&surface, &move);
    assert(hover_probe.motions == 1);

    /* Detach caller-owned content before surface teardown; teardown must not
       run prepare() on root or request another frame while dropping overlays. */
    assert(wui_tk_widget_remove_child(&root, content));
    (void)wui_tk_surface_take_frame_request(&surface);
    int prepares_before = root_probe.prepares;
    int requests_before = host.requests;
    int root_focus_in_before = root_focus.focus_in;

    wui_tk_surface_destroy(&surface);

    assert(root_probe.prepares == prepares_before);
    assert(host.requests == requests_before);
    assert(root_focus.focus_in == root_focus_in_before);
    assert(overlay_focus.focus_out == 1);
    assert(hover_probe.leaves == 1);
    assert(wui_tk_surface_overlay_count(&surface) == 0u);
    assert(wui_tk_surface_root(&surface) == NULL);
    assert(wui_tk_widget_surface(&root) == NULL);
    assert(wui_tk_widget_surface(&modal_overlay) == NULL);
    assert(wui_tk_widget_surface(&hover_overlay) == NULL);
    assert(content->parent == NULL);

    /* Destroying root must leave detached caller content and its heap child live. */
    wui_tk_widget_destroy(&root);
    assert(!wui_tk_widget_is_destroyed(content));
    assert(!wui_tk_widget_is_destroyed(wui_tk_scrollview_widget(sv)));
    assert(wui_tk_widget_remove_child(content, wui_tk_scrollview_widget(sv)));
    wui_tk_widget_destroy(wui_tk_scrollview_widget(sv));
    assert(wui_tk_widget_remove_child(content, &root_focusable));
    wui_tk_widget_destroy(&root_focusable);
    wui_tk_widget_destroy(content);
    wui_tk_widget_destroy(&modal_overlay);
    wui_tk_widget_destroy(&hover_overlay);
}

static void set_root_null_with_overlays_skips_retiring_prepare_test(void) {
    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, NULL, NULL);

    wui_tk_widget content = {0};
    wui_tk_widget_init(&content, NULL, NULL);
    struct focus_probe root_focus = {0};
    wui_tk_widget root_focusable = {0};
    wui_tk_widget_init(&root_focusable, &FOCUS_OPS, &root_focus);
    wui_tk_widget_set_focusable(&root_focusable, true);
    assert(wui_tk_widget_add_child(&content, &root_focusable));

    struct teardown_root_probe root_probe = { .content = &content };
    wui_tk_widget root = {0};
    wui_tk_widget_init(&root, &TEARDOWN_ROOT_OPS, &root_probe);

    struct focus_probe overlay_focus = {0};
    wui_tk_widget modal_overlay = {0};
    wui_tk_widget modal_child = {0};
    wui_tk_widget_init(&modal_overlay, NULL, NULL);
    wui_tk_widget_set_modal(&modal_overlay, true);
    wui_tk_widget_init(&modal_child, &FOCUS_OPS, &overlay_focus);
    wui_tk_widget_set_focusable(&modal_child, true);
    assert(wui_tk_widget_add_child(&modal_overlay, &modal_child));

    assert(wui_tk_surface_set_root(&surface, &root));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(100, 60));
    wui_tk_surface_focus(&surface, &root_focusable);
    assert(wui_tk_surface_add_overlay(&surface, &modal_overlay));
    assert(wui_tk_surface_focused(&surface) == &modal_child);

    assert(wui_tk_widget_remove_child(&root, &content));
    int prepares_before = root_probe.prepares;
    int root_focus_in_before = root_focus.focus_in;

    assert(wui_tk_surface_set_root(&surface, NULL));
    assert(root_probe.prepares == prepares_before);
    assert(root_focus.focus_in == root_focus_in_before);
    assert(overlay_focus.focus_out == 1);
    assert(content.parent == NULL);
    assert(wui_tk_surface_overlay_count(&surface) == 0u);
    assert(wui_tk_widget_surface(&modal_overlay) == NULL);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root);
    wui_tk_widget_destroy(&content);
    wui_tk_widget_destroy(&modal_overlay);
}

int main(void) {
    focus_callback_lifetime_test();
    retiring_background_modal_test();
    surface_post_runs_after_dispatch_test();
    busy_heap_surface_destroy_test();
    destroy_during_post_drain_test();
    direct_focus_posts_destroy_test();
    destroy_focused_view_posts_destroy_test();
    canceled_posts_reclaim_view_storage_test();
    post_releases_enclosing_window_test();
    post_closes_window_after_frame_request_test();
    exclusive_surface_attachment_test();
    root_attached_during_replacement_test();
    overlay_layer_test();
    overlay_growth_test();
    overlay_modal_focus_test();
    nested_modal_focus_test();
    measurement_change_requests_another_frame_test();
    independent_surfaces_test();
    primary_and_text_input_host_test();
    ordered_clipboard_delivery_test();
    style_application_grow_test();
    hover_restyle_test();
    update_cycle_test();
    zero_size_retains_layout_test();
    destroy_releases_focus_capture_test();
    destroy_detaches_external_root_test();
    destroy_with_overlays_skips_prepare_and_frame_request_test();
    set_root_null_with_overlays_skips_retiring_prepare_test();
    set_scale_rescales_styled_size_test();
    nested_scale_change_keeps_text_visible_test();
    zero_surface_test();
    drag_hover_leave_once_test();
    drop_target_clears_on_leave_test();
    hover_leave_skips_a_destroyed_subtree_test();
    scroll_delta_preserves_sign_test();
    deliver_window_focus_test();
    control_focus_notifications_test();
    wui_tk_ui_shutdown();
    return 0;
}
