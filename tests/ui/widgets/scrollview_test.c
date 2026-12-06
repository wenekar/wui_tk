#include "../../../src/ui/widgets_internal.h"

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "wui_tk/audit.h"
#include "wui_tk/color.h"
#include "wui_tk/scene.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

struct probe_child {
    wui_tk_widget widget;
    wui_tk_vec2i preferred;
    int presses;
    wui_tk_vec2i last_press;
    int keys;
    int motions;
    int leaves;
    bool capture_on_press;
    bool handle_press;
    bool consume_motion;
};

#define PROBE_COLOR 0xff123456u

static bool replace_child(wui_tk_scrollview *sv, wui_tk_widget *child) {
    wui_tk_widget *old = wui_tk_scrollview_child(sv);
    if (old) {
        wui_tk_widget_remove_child(&sv->widget, old);
    }
    return !child || wui_tk_widget_add_child(&sv->widget, child);
}

static wui_tk_vec2i probe_measure(const wui_tk_widget *widget, wui_tk_constraints constraints) {
    const struct probe_child *p = WUI_TK_CONTAINER_OF(widget, struct probe_child, widget);
    return wui_tk_constraints_clamp(constraints, p->preferred);
}

static bool probe_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    struct probe_child *p = WUI_TK_CONTAINER_OF(widget, struct probe_child, widget);
    if (event->kind == WUI_TK_EVENT_KEY) {
        p->keys++;
        return false;
    }
    if (event->kind != WUI_TK_EVENT_POINTER) {
        return false;
    }
    if (event->data.pointer.kind == WUI_TK_POINTER_MOTION) {
        p->motions++;
        return p->consume_motion;
    }
    if (event->data.pointer.kind == WUI_TK_POINTER_LEAVE) {
        p->leaves++;
        return false;
    }
    if (event->data.pointer.kind != WUI_TK_POINTER_PRESS ||
        !wui_tk_rect2i_contains(widget->bounds, event->data.pointer.pos)) {
        return false;
    }
    p->presses++;
    p->last_press = event->data.pointer.pos;
    if (p->capture_on_press && wui_tk_widget_surface(widget)) {
        p->capture_on_press = false;
        wui_tk_widget_capture_pointer(widget);
        return true;
    }
    return p->handle_press;
}

static void probe_paint(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    (void)widget;
    assert(wui_tk_paint_rect(
        paint, wui_tk_paint_bounds(paint), wui_tk_color_from_argb32(PROBE_COLOR)));
}

static const wui_tk_widget_ops PROBE_OPS = {
    .measure = probe_measure,
    .event = probe_event,
    .paint = probe_paint,
};

static void probe_init(struct probe_child *p, wui_tk_vec2i preferred) {
    p->preferred = preferred;
    p->handle_press = true;
    wui_tk_widget_init(&p->widget, &PROBE_OPS, NULL);
}

static wui_tk_ui_event scroll_event(wui_tk_vec2i pos, int lines) {
    return wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_SCROLL,
            .pos = pos,
            .scroll_lines = lines,
        },
        0);
}

static bool build_scene(wui_tk_widget *root, wui_tk_scene *scene) {
    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    bool ok = wui_tk_surface_set_root(&surface, root);
    bool valid = ok && wui_tk_surface_build_scene(&surface, scene) == WUI_TK_OK;
    wui_tk_surface_destroy(&surface);
    return valid;
}

static void layout_at(wui_tk_widget *widget, wui_tk_rect2i bounds) {
    wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_LAYOUT);
    wui_tk_widget_place(widget, bounds);
}

static wui_tk_ui_event press_event(wui_tk_vec2i pos, uint64_t time_ms) {
    return wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_PRESS,
            .pos = pos,
        },
        time_ms);
}

static void fit(wui_tk_scrollview *sv, wui_tk_rect2i rect) {
    wui_tk_widget_measure(
        &sv->widget, (wui_tk_constraints){ .max = { .x = rect.width, .y = rect.height } });
    layout_at(&sv->widget, rect);
}

static void set_root_100x50(wui_tk_surface *ctx, wui_tk_widget *root) {
    wui_tk_surface_set_root(ctx, root);
    wui_tk_surface_resize(ctx, wui_tk_vec2i_make(100, 50));
}

static int max_offset(const wui_tk_scrollview *sv) {
    return wui_tk_scrollview_content_height(sv) - wui_tk_scrollview_viewport_height(sv);
}

static void init_plain(wui_tk_scrollview *sv) {
    wui_tk_scrollview_init(sv);
    wui_tk_scrollview_set_scrollbar(sv, false);
}

static void test_zero(void) {
    wui_tk_scrollview sv = {0};
    assert(wui_tk_scrollview_offset(&sv) == 0);
    assert(wui_tk_scrollview_content_height(&sv) == 0);
    assert(wui_tk_scrollview_viewport_height(&sv) == 0);
    assert(wui_tk_scrollview_child(&sv) == NULL);
    wui_tk_scrollview_scroll_by(&sv, 10);
    assert(wui_tk_scrollview_offset(&sv) == 0);

    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0, 0, 0, 0)) == WUI_TK_OK);
    assert(build_scene(&sv.widget, &scene));
    assert(scene.op_count == 0);
    wui_tk_scene_destroy(&scene);
    wui_tk_widget_destroy(&sv.widget);
}

static void test_measure_layout(void) {
    wui_tk_scrollview sv = {0};
    init_plain(&sv);
    struct probe_child child = {0};
    probe_init(&child, wui_tk_vec2i_make(40, 200));
    assert(replace_child(&sv, &child.widget));
    assert(wui_tk_scrollview_child(&sv) == &child.widget);
    assert(child.widget.parent == &sv.widget);

    wui_tk_vec2i measured = wui_tk_widget_measure(
        &sv.widget,
        (wui_tk_constraints){ .min = { .x = 0, .y = 0 }, .max = { .x = 100, .y = 50 } });
    assert(measured.x == 40 && measured.y == 50);
    assert(wui_tk_scrollview_content_height(&sv) == 200);

    layout_at(&sv.widget, wui_tk_rect2i_make(10, 20, 100, 50));
    assert(wui_tk_scrollview_viewport_height(&sv) == 50);
    assert(child.widget.bounds.x == 10);
    assert(child.widget.bounds.y == 20);
    assert(child.widget.bounds.width == 100);
    assert(child.widget.bounds.height == 200);
    wui_tk_widget_destroy(&sv.widget);
}

static void test_scroll_and_forward(void) {
    wui_tk_scrollview sv = {0};
    init_plain(&sv);
    struct probe_child child = {0};
    probe_init(&child, wui_tk_vec2i_make(100, 200));
    replace_child(&sv, &child.widget);
    fit(&sv, wui_tk_rect2i_make(0, 0, 100, 50));

    wui_tk_ui_event ev = scroll_event(wui_tk_vec2i_make(5, 5), -1);
    assert(wui_tk_widget_event(&sv.widget, &ev));
    assert(wui_tk_scrollview_offset(&sv) == 48);
    layout_at(&sv.widget, sv.widget.bounds);
    assert(child.widget.bounds.y == -48);

    ev = scroll_event(wui_tk_vec2i_make(5, 5), -100);
    assert(wui_tk_widget_event(&sv.widget, &ev));
    assert(wui_tk_scrollview_offset(&sv) == 150);
    ev = scroll_event(wui_tk_vec2i_make(5, 5), 100);
    assert(wui_tk_widget_event(&sv.widget, &ev));
    assert(wui_tk_scrollview_offset(&sv) == 0);
    layout_at(&sv.widget, sv.widget.bounds);
    assert(child.widget.bounds.y == 0);

    ev = scroll_event(wui_tk_vec2i_make(200, 5), -1);
    assert(!wui_tk_widget_event(&sv.widget, &ev));
    assert(wui_tk_scrollview_offset(&sv) == 0);

    ev = scroll_event(wui_tk_vec2i_make(5, 5), -1);
    ev.data.pointer.button = WUI_TK_POINTER_WHEEL_UP + 3;
    assert(!wui_tk_widget_event(&sv.widget, &ev));
    assert(wui_tk_scrollview_offset(&sv) == 0);

    wui_tk_ui_event press = press_event(wui_tk_vec2i_make(10, 10), 0);
    assert(wui_tk_widget_event(&sv.widget, &press));
    assert(child.presses == 1 && child.last_press.y == 10);

    press.data.pointer.pos = wui_tk_vec2i_make(10, 60);
    assert(!wui_tk_widget_event(&sv.widget, &press));
    assert(child.presses == 1);
    wui_tk_widget_destroy(&sv.widget);
}

static wui_tk_ui_event smooth_scroll_event(float delta) {
    return wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_SCROLL,
            .pos = { .x = 5, .y = 5 },
            .scroll_delta = delta,
        },
        0);
}

static void test_extreme_scroll_deltas(void) {
    wui_tk_scrollview sv = {0};
    init_plain(&sv);
    struct probe_child child = {0};
    probe_init(&child, wui_tk_vec2i_make(100, 200));
    replace_child(&sv, &child.widget);
    fit(&sv, wui_tk_rect2i_make(0, 0, 100, 50));

    wui_tk_ui_event ev = smooth_scroll_event(-1e30f);
    wui_tk_widget_event(&sv.widget, &ev);
    assert(wui_tk_scrollview_offset(&sv) == 150);
    ev = smooth_scroll_event(1e30f);
    wui_tk_widget_event(&sv.widget, &ev);
    assert(wui_tk_scrollview_offset(&sv) == 0);

    ev = smooth_scroll_event(NAN);
    wui_tk_widget_event(&sv.widget, &ev);
    assert(wui_tk_scrollview_offset(&sv) == 0);
    ev = scroll_event(wui_tk_vec2i_make(5, 5), -1);
    assert(wui_tk_widget_event(&sv.widget, &ev));
    assert(wui_tk_scrollview_offset(&sv) == 48);
    wui_tk_widget_destroy(&sv.widget);
}

static void test_press_hits_scrolled_child(void) {
    wui_tk_scrollview sv = {0};
    init_plain(&sv);
    struct probe_child child = {0};
    probe_init(&child, wui_tk_vec2i_make(100, 200));
    replace_child(&sv, &child.widget);
    fit(&sv, wui_tk_rect2i_make(10, 20, 100, 50));
    wui_tk_scrollview_scroll_to(&sv, 48);
    layout_at(&sv.widget, sv.widget.bounds);
    assert(child.widget.bounds.y == -28);

    wui_tk_ui_event press = press_event(wui_tk_vec2i_make(15, 50), 0);
    assert(wui_tk_widget_event(&sv.widget, &press));
    assert(child.presses == 1);
    assert(child.last_press.y - child.widget.bounds.y == 78);
    wui_tk_widget_destroy(&sv.widget);
}

static void test_paint_clips_viewport(void) {
    wui_tk_scrollview sv = {0};
    init_plain(&sv);
    struct probe_child child = {0};
    probe_init(&child, wui_tk_vec2i_make(40, 80));
    replace_child(&sv, &child.widget);
    wui_tk_widget_measure(
        &sv.widget,
        (wui_tk_constraints){ .min = { .x = 0, .y = 0 }, .max = { .x = 100, .y = 30 } });
    layout_at(&sv.widget, wui_tk_rect2i_make(100, 50, 20, 30));
    wui_tk_scrollview_scroll_to(&sv, 10);
    layout_at(&sv.widget, sv.widget.bounds);

    wui_tk_scene scene = {0};
    assert(build_scene(&sv.widget, &scene));
    assert(scene.op_count == 3);
    assert(scene.ops[0].kind == WUI_TK_OP_PUSH_CLIP);
    assert(scene.ops[0].bounds_px.x == 100 && scene.ops[0].bounds_px.y == 50);
    assert(scene.ops[0].bounds_px.width == 20 && scene.ops[0].bounds_px.height == 30);
    assert(scene.ops[1].kind == WUI_TK_OP_RECT);
    assert(scene.ops[1].bounds_px.x == 100 && scene.ops[1].bounds_px.y == 40);
    assert(scene.ops[1].bounds_px.width == 20 && scene.ops[1].bounds_px.height == 80);
    assert(scene.ops[2].kind == WUI_TK_OP_POP_CLIP);
    assert(scene.clip_depth == 0);
    wui_tk_widget_destroy(&sv.widget);
    wui_tk_scene_destroy(&scene);
}

static void test_offset_clamps_when_emptied(void) {
    wui_tk_scrollview sv = {0};
    init_plain(&sv);
    struct probe_child child = {0};
    probe_init(&child, wui_tk_vec2i_make(100, 200));
    replace_child(&sv, &child.widget);
    fit(&sv, wui_tk_rect2i_make(0, 0, 100, 50));
    wui_tk_scrollview_scroll_to(&sv, 48);
    assert(wui_tk_scrollview_offset(&sv) == 48);

    assert(replace_child(&sv, NULL));
    layout_at(&sv.widget, sv.widget.bounds);
    assert(wui_tk_scrollview_offset(&sv) == 0);
    wui_tk_widget_destroy(&sv.widget);
}

static void test_captured_child_declines_once(void) {
    wui_tk_surface ctx = {0};
    wui_tk_scrollview sv = {0};
    init_plain(&sv);
    struct probe_child child = {0};
    probe_init(&child, wui_tk_vec2i_make(100, 200));
    child.capture_on_press = true;
    child.handle_press = false;
    replace_child(&sv, &child.widget);
    set_root_100x50(&ctx, &sv.widget);

    wui_tk_ui_event press = press_event(wui_tk_vec2i_make(10, 10), 1);
    assert(wui_tk_surface_dispatch(&ctx, &press));
    assert(child.presses == 1);
    assert(wui_tk_surface_captured(&ctx) == &child.widget);

    press.data.pointer.pos = wui_tk_vec2i_make(20, 20);
    assert(!wui_tk_surface_dispatch(&ctx, &press));
    assert(child.presses == 2);
    wui_tk_widget_destroy(&sv.widget);
    wui_tk_surface_destroy(&ctx);
}

static void test_captured_scrollview_skips_children(void) {
    wui_tk_surface ctx = {0};
    wui_tk_scrollview sv = {0};
    init_plain(&sv);
    struct probe_child child = {0};
    probe_init(&child, wui_tk_vec2i_make(100, 200));
    child.handle_press = false;
    replace_child(&sv, &child.widget);
    set_root_100x50(&ctx, &sv.widget);
    wui_tk_widget_capture_pointer(&sv.widget);

    wui_tk_ui_event press = press_event(wui_tk_vec2i_make(10, 10), 1);
    assert(!wui_tk_surface_dispatch(&ctx, &press));
    assert(child.presses == 0);
    wui_tk_widget_destroy(&sv.widget);
    wui_tk_surface_destroy(&ctx);
}

static void test_focused_child_key_bubbles_once(void) {
    wui_tk_surface ctx = {0};
    wui_tk_scrollview sv = {0};
    init_plain(&sv);
    struct probe_child child = {0};
    probe_init(&child, wui_tk_vec2i_make(100, 200));
    wui_tk_widget_set_focusable(&child.widget, true);
    replace_child(&sv, &child.widget);
    set_root_100x50(&ctx, &sv.widget);
    wui_tk_surface_focus(&ctx, &child.widget);
    assert(wui_tk_surface_focused(&ctx) == &child.widget);

    wui_tk_ui_event key = wui_tk_ui_event_key((wui_tk_key_event){ .key = WUI_TK_UI_KEY_LEFT }, 1);
    assert(!wui_tk_surface_dispatch(&ctx, &key));
    assert(child.keys == 1);
    wui_tk_widget_destroy(&sv.widget);
    wui_tk_surface_destroy(&ctx);
}

static void test_key_bubble_stays_on_ancestor_chain(void) {
    wui_tk_surface ctx = {0};
    wui_tk_scrollview sv = {0};
    init_plain(&sv);
    struct probe_child container = {0};
    probe_init(&container, wui_tk_vec2i_make(100, 200));
    struct probe_child leaf = {0};
    struct probe_child sibling = {0};
    probe_init(&leaf, wui_tk_vec2i_make(50, 50));
    probe_init(&sibling, wui_tk_vec2i_make(50, 50));
    wui_tk_widget_set_focusable(&leaf.widget, true);
    assert(wui_tk_widget_add_child(&container.widget, &leaf.widget));
    assert(wui_tk_widget_add_child(&container.widget, &sibling.widget));
    replace_child(&sv, &container.widget);
    set_root_100x50(&ctx, &sv.widget);
    wui_tk_surface_focus(&ctx, &leaf.widget);

    wui_tk_ui_event key = wui_tk_ui_event_key((wui_tk_key_event){ .key = WUI_TK_UI_KEY_LEFT }, 1);
    assert(!wui_tk_surface_dispatch(&ctx, &key));
    assert(leaf.keys == 1);
    assert(container.keys == 1);
    assert(sibling.keys == 0);
    wui_tk_widget_destroy(&sv.widget);
    wui_tk_surface_destroy(&ctx);
}

static void test_motion_and_leave_respect_viewport_clip(void) {
    wui_tk_surface ctx = {0};
    wui_tk_scrollview sv = {0};
    init_plain(&sv);
    struct probe_child child = {0};
    probe_init(&child, wui_tk_vec2i_make(100, 200));
    replace_child(&sv, &child.widget);
    set_root_100x50(&ctx, &sv.widget);

    wui_tk_ui_event motion = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_MOTION,
            .pos = { .x = 500, .y = 500 },
        },
        1);
    assert(!wui_tk_surface_dispatch(&ctx, &motion));
    assert(child.motions == 0);

    wui_tk_ui_event leave = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_LEAVE,
            .pos = { .x = 500, .y = 500 },
        },
        2);
    assert(!wui_tk_surface_dispatch(&ctx, &leave));
    assert(child.leaves == 0);
    wui_tk_widget_destroy(&sv.widget);
    wui_tk_surface_destroy(&ctx);
}

static void test_set_child_and_lifecycle(void) {
    wui_tk_surface ctx = {0};
    wui_tk_scrollview sv = {0};
    init_plain(&sv);
    wui_tk_surface_set_root(&ctx, &sv.widget);

    struct probe_child first = {0};
    struct probe_child second = {0};
    probe_init(&first, wui_tk_vec2i_make(10, 10));
    probe_init(&second, wui_tk_vec2i_make(10, 10));

    assert(replace_child(&sv, &first.widget));
    assert(wui_tk_widget_surface(&first.widget) == &ctx);
    assert(replace_child(&sv, &second.widget));
    assert(wui_tk_widget_surface(&first.widget) == NULL && first.widget.parent == NULL);
    assert(!wui_tk_widget_is_destroyed(&first.widget));
    assert(wui_tk_widget_surface(&second.widget) == &ctx);
    assert(second.widget.parent == &sv.widget);

    assert(replace_child(&sv, NULL));
    assert(wui_tk_scrollview_child(&sv) == NULL);
    assert(wui_tk_widget_surface(&second.widget) == NULL &&
           !wui_tk_widget_is_destroyed(&second.widget));

    assert(replace_child(&sv, &first.widget));
    wui_tk_widget_destroy(&sv.widget);
    assert(wui_tk_widget_is_destroyed(&first.widget));
    wui_tk_widget_destroy(&first.widget);
    wui_tk_widget_destroy(&second.widget);
    wui_tk_surface_destroy(&ctx);
}

static bool release_capture_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    if (event->kind != WUI_TK_EVENT_POINTER) {
        return false;
    }
    int *deliveries = widget->userdata;
    (*deliveries)++;
    wui_tk_widget_release_pointer(wui_tk_surface_captured(wui_tk_widget_surface(widget)));
    return false;
}

static void test_capture_released_before_fallback(void) {
    wui_tk_surface ctx = {0};
    wui_tk_scrollview outer = {0}, inner = {0};
    wui_tk_widget child = {0};
    int deliveries = 0;
    const wui_tk_widget_ops ops = { .event = release_capture_event };
    init_plain(&outer);
    init_plain(&inner);
    wui_tk_widget_init(&child, &ops, &deliveries);
    assert(replace_child(&outer, &inner.widget));
    assert(replace_child(&inner, &child));
    wui_tk_surface_set_root(&ctx, &outer.widget);
    wui_tk_surface_resize(&ctx, wui_tk_vec2i_make(100, 100));
    wui_tk_widget_capture_pointer(&child);
    wui_tk_ui_event event = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_MOTION,
            .pos = { .x = 1, .y = 1 },
        },
        0);
    assert(!wui_tk_surface_dispatch(&ctx, &event));
    assert(deliveries == 1);
    assert(!wui_tk_surface_dispatch(&ctx, &event));
    assert(deliveries == 2);
    wui_tk_widget_destroy(&outer.widget);
    wui_tk_surface_destroy(&ctx);
}

struct fixture {
    wui_tk_surface surface;
    wui_tk_widget root;
    wui_tk_widget frame;
    wui_tk_scrollview sv;
    struct probe_child content;
    wui_tk_css_sheet sheet;
    wui_tk_scene scene;
    int changes;
    int offset;
    int frame_presses;
};

static struct fixture *frame_fixture(const wui_tk_widget *frame) {
    return WUI_TK_CONTAINER_OF((wui_tk_widget *)frame, struct fixture, frame);
}

static bool frame_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    if (event->kind != WUI_TK_EVENT_POINTER ||
        event->data.pointer.kind != WUI_TK_POINTER_PRESS) {
        return false;
    }
    frame_fixture(widget)->frame_presses++;
    return true;
}

static const wui_tk_widget_ops FRAME_OPS = {
    .name = "frame",
    .event = frame_event,
};

static bool on_action(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    (void)source;
    struct fixture *f = userdata;
    if (action->kind != WUI_TK_ACTION_CHANGE) {
        return false;
    }
    f->changes++;
    f->offset = action->index;
    return true;
}

static void setup(
    struct fixture *f,
    const char *css,
    wui_tk_vec2i frame_pos,
    wui_tk_vec2i frame_size,
    int content_h) {
    *f = (struct fixture){ .offset = -1 };
    if (css) {
        assert(wui_tk_css_parse(&f->sheet, wui_tk_cstr(css)) == WUI_TK_OK);
    }
    wui_tk_widget_init(&f->root, NULL, NULL);
    wui_tk_widget_init(&f->frame, &FRAME_OPS, NULL);
    wui_tk_widget_set_fixed_size(&f->frame, frame_size);
    wui_tk_widget_set_placement(
        &f->frame,
        (wui_tk_placement){
            .kind = WUI_TK_PLACE_AT,
            .anchor = wui_tk_rect2i_make(frame_pos.x, frame_pos.y, 0, 0),
        });
    wui_tk_scrollview_init(&f->sv);
    wui_tk_widget_set_action_handler(&f->sv.widget, on_action, f);
    probe_init(&f->content, wui_tk_vec2i_make(frame_size.x, content_h));
    assert(wui_tk_widget_add_child(&f->root, &f->frame));
    assert(wui_tk_widget_add_child(&f->frame, &f->sv.widget));
    assert(wui_tk_widget_add_child(&f->sv.widget, &f->content.widget));
    wui_tk_surface_set_sheet(&f->surface, &f->sheet);
    wui_tk_surface_set_scale(
        &f->surface, (wui_tk_css_scale_ctx){ .dpi_scale = 1, .cell_w = 8, .cell_h = 16 });
    wui_tk_surface_set_root(&f->surface, &f->root);
    wui_tk_surface_resize(&f->surface, wui_tk_vec2i_add(frame_pos, frame_size));
    wui_tk_surface_prepare(&f->surface);
}

static void teardown(struct fixture *f) {
    wui_tk_surface_destroy(&f->surface);
    wui_tk_widget_destroy(&f->root);
    wui_tk_scene_destroy(&f->scene);
    wui_tk_css_sheet_clear(&f->sheet);
}

static bool pointer(
    struct fixture *f,
    wui_tk_pointer_kind kind,
    wui_tk_vec2i pos,
    int button,
    unsigned mods) {
    wui_tk_ui_event e = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = kind,
            .pos = pos,
            .button = (uint32_t)button,
            .mods = mods,
        },
        0);
    bool handled = wui_tk_surface_dispatch(&f->surface, &e);
    wui_tk_surface_prepare(&f->surface);
    return handled;
}

static void set_metrics(struct fixture *f, int history, int visible, int offset) {
    wui_tk_scrollview_set_metrics(
        &f->sv,
        (wui_tk_scroll_metrics){
            .history_lines = history,
            .visible_lines = visible,
            .view_offset = offset,
        });
    wui_tk_surface_prepare(&f->surface);
}

static void show_overlay_bar(struct fixture *f) {
    wui_tk_scrollview_set_overlay(&f->sv, true);
    set_metrics(f, 300, 30, 0);
    wui_tk_scrollview_flash(&f->sv);
}

static wui_tk_rect2i named_part(const wui_tk_widget *widget, const char *name) {
    wui_tk_debug_parts parts = {0};
    wui_tk_debug_collect_parts(widget, &parts);
    wui_tk_rect2i r = {0};
    for (int i = 0; i < parts.n; i++) {
        if (!strcmp(parts.items[i].name, name)) {
            r = parts.items[i].rect;
        }
    }
    wui_tk_debug_parts_free(&parts);
    return r;
}

static wui_tk_rect2i part(struct fixture *f, const char *name) {
    wui_tk_rect2i r = named_part(&f->sv.bar, name);
    return wui_tk_rect2i_is_empty(r) ? named_part(&f->sv.widget, name) : r;
}

static const wui_tk_scene *paint(struct fixture *f) {
    wui_tk_scene_destroy(&f->scene);
    assert(wui_tk_surface_build_scene(&f->surface, &f->scene) == WUI_TK_OK);
    return &f->scene;
}

static bool is_fill(const wui_tk_scene_op *op) {
    return op->kind == WUI_TK_OP_RECT;
}

static int fill_index(const wui_tk_scene *scene, uint32_t color) {
    for (uint32_t i = 0; i < scene->op_count; i++) {
        if (is_fill(&scene->ops[i]) && wui_tk_color_to_argb32(scene->ops[i].color0) == color) {
            return (int)i;
        }
    }
    return -1;
}

static int bar_fills(const wui_tk_scene *scene) {
    int n = 0;
    for (uint32_t i = 0; i < scene->op_count; i++) {
        if (is_fill(&scene->ops[i]) &&
            wui_tk_color_to_argb32(scene->ops[i].color0) != PROBE_COLOR) {
            n++;
        }
    }
    return n;
}

static bool has_fill_op(const wui_tk_scene *scene, wui_tk_rect2i rect, uint32_t color) {
    int i = fill_index(scene, color);
    return i >= 0 && wui_tk_rect2i_eq(scene->ops[i].bounds_px, rect);
}

static wui_tk_vec2i center(wui_tk_rect2i r) {
    return wui_tk_vec2i_make(r.x + r.width / 2, r.y + r.height / 2);
}

static void run_to_hide(struct fixture *f, uint64_t now) {
    wui_tk_surface_tick(&f->surface, now);
    uint64_t deadline = wui_tk_surface_next_deadline(&f->surface);
    assert(deadline > now);
    wui_tk_surface_tick(&f->surface, deadline);
}

static void css_drives_track_and_thumb_test(void) {
    const int W = 100, H = 400;
    struct fixture f;
    setup(
        &f,
        ".scrollbar { width: 10px; margin: 4px 2px 6px; padding: 0 3px; }"
        ".scrollbar:hover { width: 16px; }"
        ".scrollbar:active { width: 16px; margin: 0 0 0; }"
        ".scrollbar-thumb { width: 4px; min-height: 30px; background: #112233; "
        "border-radius: 2px; }"
        ".scrollbar-thumb:hover { width: 10px; background: #445566; }"
        ".scrollbar-thumb:active { width: 10px; background: #778899; }",
        (wui_tk_vec2i){0},
        wui_tk_vec2i_make(W, H),
        200);
    wui_tk_scrollview_set_overlay(&f.sv, true);
    set_metrics(&f, 300, 30, 150);

    assert(wui_tk_rect2i_is_empty(part(&f, "scroll-track")));
    assert(wui_tk_rect2i_is_empty(part(&f, "scroll-thumb")));

    wui_tk_scrollview_flash(&f.sv);
    wui_tk_rect2i track = part(&f, "scroll-track");
    assert(track.width == 10 && track.x == W - 2 - 10);
    assert(track.y == 4 && wui_tk_rect2i_end(track).y == H - 6);
    const wui_tk_scene *s = paint(&f);
    wui_tk_rect2i thumb = part(&f, "scroll-thumb");
    assert(thumb.width == 4 && thumb.x == W - 2 - 10 + 3);
    assert(thumb.height >= 30);
    assert(thumb.y >= 4 && wui_tk_rect2i_end(thumb).y <= H - 6);
    int idle = fill_index(s, 0xFF112233u);
    assert(idle >= 0 && wui_tk_rect2i_eq(s->ops[idle].bounds_px, thumb));
    int content = fill_index(s, PROBE_COLOR);
    assert(content >= 0 && idle > content);

    assert(!pointer(&f, WUI_TK_POINTER_MOTION, center(track), 0, 0));
    s = paint(&f);
    track = part(&f, "scroll-track");
    assert(track.width == 16 && track.x == W - 2 - 16);
    thumb = part(&f, "scroll-thumb");
    int hover = fill_index(s, 0xFF445566u);
    assert(hover >= 0 && wui_tk_rect2i_eq(s->ops[hover].bounds_px, thumb));
    assert(s->ops[hover].bounds_px.width == 10 && s->ops[hover].bounds_px.x == W - 2 - 16 + 3);

    assert(pointer(&f, WUI_TK_POINTER_PRESS, center(part(&f, "scroll-thumb")), 0, 0));
    s = paint(&f);
    int active = fill_index(s, 0xFF778899u);
    assert(active >= 0 && s->ops[active].bounds_px.x == W - 16 + 3);
    teardown(&f);

    setup(
        &f,
        ".scrollbar { width: 10px; background: #010203; }"
        ".scrollbar-thumb { background: #445566; }",
        (wui_tk_vec2i){0},
        wui_tk_vec2i_make(W, H),
        200);
    set_metrics(&f, 300, 30, 0);
    wui_tk_scrollview_flash(&f.sv);
    s = paint(&f);
    int track_fill = fill_index(s, 0xFF010203u);
    assert(track_fill >= 0 && s->ops[track_fill].bounds_px.height == H);
    assert(s->ops[track_fill].bounds_px.x == W - 10);
    assert(fill_index(s, 0xFF445566u) >= 0);
    teardown(&f);
}

static void thumb_size_follows_metrics_test(void) {
    struct fixture f;
    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(100, 200), 200);
    wui_tk_scrollview_set_overlay(&f.sv, true);
    wui_tk_scrollview_flash(&f.sv);

    set_metrics(&f, 100, 100, 0);
    assert(part(&f, "scroll-thumb").height == 100);
    set_metrics(&f, 300, 100, 0);
    assert(part(&f, "scroll-thumb").height == 50);
    set_metrics(&f, 10000, 1, 0);
    assert(part(&f, "scroll-thumb").height == 24);
    set_metrics(&f, 0, 30, 0);
    assert(wui_tk_rect2i_is_empty(part(&f, "scroll-track")));
    teardown(&f);

    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(100, 10), 10);
    wui_tk_scrollview_set_overlay(&f.sv, true);
    wui_tk_scrollview_flash(&f.sv);
    set_metrics(&f, 10000, 1, 0);
    assert(part(&f, "scroll-thumb").height == 10);
    teardown(&f);
}

static void drag_reports_offsets_test(void) {
    struct fixture f;
    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(100, 200), 200);
    set_metrics(&f, 40, 10, 20);
    wui_tk_scrollview_flash(&f.sv);

    wui_tk_rect2i thumb = part(&f, "scroll-thumb");
    assert(pointer(&f, WUI_TK_POINTER_PRESS, center(thumb), 0, 0));
    assert(f.changes == 0 || (f.offset >= 19 && f.offset <= 21));

    assert(pointer(&f, WUI_TK_POINTER_MOTION, wui_tk_vec2i_make(10, -50), 0, 0));
    assert(f.offset == 40);
    assert(pointer(&f, WUI_TK_POINTER_MOTION, wui_tk_vec2i_make(500, 250), 0, 0));
    assert(f.offset == 0);
    assert(pointer(&f, WUI_TK_POINTER_RELEASE, wui_tk_vec2i_make(500, 250), 0, 0));

    int changes = f.changes;
    pointer(&f, WUI_TK_POINTER_MOTION, wui_tk_vec2i_make(95, 10), 0, 0);
    assert(f.changes == changes);
    teardown(&f);
}

static void line_mode_press_reports_offset_test(void) {
    struct fixture f;
    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(100, 200), 200);
    set_metrics(&f, 300, 30, 150);
    wui_tk_scrollview_flash(&f.sv);

    wui_tk_rect2i track = part(&f, "scroll-track");
    wui_tk_vec2i bottom =
        wui_tk_vec2i_make(track.x + track.width / 2, wui_tk_rect2i_end(track).y - 1);
    assert(pointer(&f, WUI_TK_POINTER_PRESS, bottom, 0, 0));
    assert(f.changes == 1 && f.offset == 0);
    assert(wui_tk_scrollview_offset(&f.sv) == 0);
    assert(f.content.widget.bounds.y == 0);
    pointer(&f, WUI_TK_POINTER_RELEASE, bottom, 0, 0);
    teardown(&f);
}

static void wheel_follows_mode_test(void) {
    struct fixture f;
    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(100, 200), 1000);
    set_metrics(&f, 300, 30, 150);
    wui_tk_ui_event ev = scroll_event(wui_tk_vec2i_make(5, 5), -1);
    assert(!wui_tk_surface_dispatch(&f.surface, &ev));
    assert(wui_tk_scrollview_offset(&f.sv) == 0);
    assert(f.changes == 0);
    teardown(&f);

    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(100, 200), 1000);
    ev = scroll_event(wui_tk_vec2i_make(5, 5), -1);
    assert(wui_tk_surface_dispatch(&f.surface, &ev));
    assert(wui_tk_scrollview_offset(&f.sv) == 48);
    teardown(&f);
}

static void paints_where_it_hits_test(void) {
    const int BAR_H = 37;
    struct fixture f;
    setup(
        &f,
        ".scrollbar-thumb { background: #445566; }",
        wui_tk_vec2i_make(0, BAR_H),
        wui_tk_vec2i_make(100, 300),
        300);
    wui_tk_scrollview_set_overlay(&f.sv, true);
    set_metrics(&f, 300, 30, 100);
    wui_tk_scrollview_flash(&f.sv);

    wui_tk_rect2i track = part(&f, "scroll-track");
    assert(track.y >= BAR_H && wui_tk_rect2i_end(track).y <= BAR_H + 300);
    const wui_tk_scene *s = paint(&f);
    wui_tk_rect2i thumb = part(&f, "scroll-thumb");
    assert(has_fill_op(s, thumb, 0xFF445566u));
    assert(pointer(&f, WUI_TK_POINTER_PRESS, center(thumb), 0, 0));
    assert(f.changes == 0 || (f.offset >= 99 && f.offset <= 101));
    teardown(&f);
}

static void declined_press_reaches_parent_test(void) {
    struct fixture f;
    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(100, 200), 200);
    show_overlay_bar(&f);
    wui_tk_vec2i on_track = center(part(&f, "scroll-track"));

    assert(pointer(&f, WUI_TK_POINTER_PRESS, on_track, 0, WUI_TK_UI_MOD_SHIFT));
    assert(f.content.presses == 1 && f.frame_presses == 0 && f.changes == 0);
    pointer(&f, WUI_TK_POINTER_RELEASE, on_track, 0, WUI_TK_UI_MOD_SHIFT);

    assert(pointer(&f, WUI_TK_POINTER_PRESS, on_track, 1, 0));
    assert(f.content.presses == 2 && f.frame_presses == 0 && f.changes == 0);
    pointer(&f, WUI_TK_POINTER_RELEASE, on_track, 1, 0);

    assert(pointer(&f, WUI_TK_POINTER_PRESS, wui_tk_vec2i_make(10, 10), 0, 0));
    assert(f.content.presses == 3 && f.frame_presses == 0);
    pointer(&f, WUI_TK_POINTER_RELEASE, wui_tk_vec2i_make(10, 10), 0, 0);

    assert(pointer(&f, WUI_TK_POINTER_PRESS, on_track, 0, 0));
    assert(f.content.presses == 3 && f.changes == 1);
    pointer(&f, WUI_TK_POINTER_RELEASE, on_track, 0, 0);

    f.content.handle_press = false;
    assert(pointer(&f, WUI_TK_POINTER_PRESS, on_track, 0, WUI_TK_UI_MOD_SHIFT));
    assert(f.content.presses == 4 && f.frame_presses == 1);
    pointer(&f, WUI_TK_POINTER_RELEASE, on_track, 0, WUI_TK_UI_MOD_SHIFT);
    teardown(&f);
}

static void hidden_bar_takes_no_press_test(void) {
    struct fixture f;
    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(100, 200), 200);
    show_overlay_bar(&f);
    wui_tk_vec2i on_track = center(part(&f, "scroll-track"));
    wui_tk_scrollview_hide(&f.sv);

    assert(!wui_tk_scrollview_is_shown(&f.sv));
    assert(pointer(&f, WUI_TK_POINTER_PRESS, on_track, 0, 0));
    assert(f.content.presses == 1 && f.frame_presses == 0 && f.changes == 0);
    pointer(&f, WUI_TK_POINTER_RELEASE, on_track, 0, 0);

    pointer(&f, WUI_TK_POINTER_MOTION, on_track, 0, 0);
    assert(wui_tk_scrollview_is_shown(&f.sv));
    teardown(&f);
}

static void idle_bar_leaves_child_columns_test(void) {
    struct fixture f;
    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(100, 200), 1000);
    wui_tk_scrollview_set_overlay(&f.sv, false);
    wui_tk_surface_prepare(&f.surface);
    wui_tk_rect2i track = part(&f, "scroll-track");
    assert(track.width == 8 && track.x == 92);
    assert(f.content.widget.bounds.width == 92);

    wui_tk_vec2i edge = wui_tk_vec2i_make(90, 10);
    pointer(&f, WUI_TK_POINTER_MOTION, edge, 0, 0);
    assert(part(&f, "scroll-track").width == 8);
    assert(pointer(&f, WUI_TK_POINTER_PRESS, edge, 0, 0));
    assert(f.content.presses == 1 && f.changes == 0);
    pointer(&f, WUI_TK_POINTER_RELEASE, edge, 0, 0);
    teardown(&f);
}

static void bar_press_keeps_focus_test(void) {
    struct fixture f;
    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(100, 200), 1000);
    wui_tk_scrollview_flash(&f.sv);
    struct probe_child other = {0};
    probe_init(&other, wui_tk_vec2i_make(10, 10));
    wui_tk_widget_set_focusable(&other.widget, true);
    assert(wui_tk_widget_add_child(&f.root, &other.widget));
    wui_tk_widget_set_placement(
        &other.widget,
        (wui_tk_placement){
            .kind = WUI_TK_PLACE_AT,
            .anchor = wui_tk_rect2i_make(400, 400, 0, 0),
        });
    wui_tk_widget_set_fixed_size(&other.widget, wui_tk_vec2i_make(10, 10));
    wui_tk_surface_prepare(&f.surface);
    wui_tk_surface_focus(&f.surface, &other.widget);
    assert(wui_tk_surface_focused(&f.surface) == &other.widget);

    wui_tk_vec2i on_track = center(part(&f, "scroll-track"));
    assert(pointer(&f, WUI_TK_POINTER_PRESS, on_track, 0, 0));
    assert(wui_tk_surface_focused(&f.surface) == &other.widget);
    int before = wui_tk_scrollview_offset(&f.sv);
    pointer(&f, WUI_TK_POINTER_MOTION, wui_tk_vec2i_make(on_track.x, 190), 0, 0);
    assert(wui_tk_surface_focused(&f.surface) == &other.widget);
    assert(wui_tk_scrollview_offset(&f.sv) != before);
    pointer(&f, WUI_TK_POINTER_RELEASE, wui_tk_vec2i_make(on_track.x, 190), 0, 0);
    assert(wui_tk_surface_focused(&f.surface) == &other.widget);

    assert(pointer(&f, WUI_TK_POINTER_PRESS, wui_tk_vec2i_make(10, 10), 0, 0));
    assert(f.content.presses == 1);
    assert(wui_tk_surface_focused(&f.surface) == NULL);
    pointer(&f, WUI_TK_POINTER_RELEASE, wui_tk_vec2i_make(10, 10), 0, 0);
    teardown(&f);
}

static void bar_paints_after_content_test(void) {
    struct fixture f;
    setup(
        &f,
        ".scrollbar-thumb { background: #445566; }",
        (wui_tk_vec2i){0},
        wui_tk_vec2i_make(100, 200),
        300);
    wui_tk_scrollview_set_overlay(&f.sv, true);
    set_metrics(&f, 300, 30, 100);
    wui_tk_scrollview_flash(&f.sv);
    const wui_tk_scene *s = paint(&f);
    int content = fill_index(s, PROBE_COLOR);
    int thumb = fill_index(s, 0xFF445566u);
    assert(content >= 0 && thumb >= 0 && thumb > content);

    assert(pointer(&f, WUI_TK_POINTER_PRESS, center(part(&f, "scroll-track")), 0, 0));
    pointer(&f, WUI_TK_POINTER_RELEASE, center(part(&f, "scroll-track")), 0, 0);
    assert(f.content.presses == 0);
    teardown(&f);
}

static void blank_press_clears_focus_test(void) {
    struct fixture f;
    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(100, 200), 50);
    struct probe_child other = {0};
    probe_init(&other, wui_tk_vec2i_make(10, 10));
    wui_tk_widget_set_focusable(&other.widget, true);
    assert(wui_tk_widget_add_child(&f.root, &other.widget));
    wui_tk_widget_set_placement(
        &other.widget,
        (wui_tk_placement){
            .kind = WUI_TK_PLACE_AT,
            .anchor = wui_tk_rect2i_make(400, 400, 0, 0),
        });
    wui_tk_widget_set_fixed_size(&other.widget, wui_tk_vec2i_make(10, 10));
    wui_tk_surface_prepare(&f.surface);
    wui_tk_surface_focus(&f.surface, &other.widget);

    wui_tk_vec2i blank = wui_tk_vec2i_make(10, 150);
    assert(!wui_tk_rect2i_contains(f.content.widget.bounds, blank));
    assert(wui_tk_rect2i_contains(f.sv.widget.bounds, blank));
    pointer(&f, WUI_TK_POINTER_PRESS, blank, 0, 0);
    assert(wui_tk_surface_focused(&f.surface) == NULL);
    pointer(&f, WUI_TK_POINTER_RELEASE, blank, 0, 0);
    teardown(&f);
}

static void hover_shows_bar_when_child_consumes_motion_test(void) {
    struct fixture f;
    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(100, 200), 1000);
    wui_tk_scrollview_set_overlay(&f.sv, true);
    set_metrics(&f, 300, 30, 0);
    f.content.consume_motion = true;
    assert(!wui_tk_scrollview_is_shown(&f.sv));

    wui_tk_vec2i on_track = wui_tk_vec2i_make(100 - 4, 100);
    pointer(&f, WUI_TK_POINTER_MOTION, on_track, 0, 0);
    assert(wui_tk_scrollview_is_shown(&f.sv));
    assert(f.content.motions == 1);
    assert(part(&f, "scroll-track").width == 12);

    pointer(&f, WUI_TK_POINTER_MOTION, wui_tk_vec2i_make(10, 10), 0, 0);
    assert(f.content.motions == 2);
    assert(part(&f, "scroll-track").width == 8);
    teardown(&f);
}

static void debug_track_reports_drawn_bar_test(void) {
    struct fixture f;
    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(100, 200), 200);
    wui_tk_scrollview_set_overlay(&f.sv, true);
    set_metrics(&f, 300, 30, 0);
    assert(wui_tk_rect2i_is_empty(part(&f, "scroll-track")));

    wui_tk_scrollview_flash(&f.sv);
    assert(part(&f, "scroll-track").width == 8);
    assert(!wui_tk_rect2i_is_empty(part(&f, "scroll-thumb")));

    pointer(&f, WUI_TK_POINTER_MOTION, center(part(&f, "scroll-track")), 0, 0);
    assert(part(&f, "scroll-track").width == 12);

    wui_tk_scrollview_hide(&f.sv);
    assert(wui_tk_rect2i_is_empty(part(&f, "scroll-track")));
    assert(wui_tk_rect2i_is_empty(part(&f, "scroll-thumb")));
    teardown(&f);
}

static wui_tk_cursor text_cursor(const wui_tk_widget *widget, wui_tk_vec2i pos) {
    (void)widget;
    (void)pos;
    return WUI_TK_CURSOR_TEXT_INPUT;
}

static bool text_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    (void)widget;
    (void)event;
    return false;
}

static const wui_tk_widget_ops TEXT_OPS = {
    .name = "text",
    .event = text_event,
    .cursor = text_cursor,
};

static wui_tk_cursor cursor_after_motion(wui_tk_surface *surface, wui_tk_vec2i pos) {
    wui_tk_ui_event e = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){ .kind = WUI_TK_POINTER_MOTION, .pos = pos }, 0);
    wui_tk_surface_dispatch(surface, &e);
    wui_tk_surface_prepare(surface);
    return wui_tk_surface_cursor(surface);
}

static void track_cursor_is_not_child_cursor_test(void) {
    const wui_tk_vec2i view = wui_tk_vec2i_make(100, 200);
    wui_tk_scrollview sv = {0};
    wui_tk_widget text = {0};
    wui_tk_surface surface = {0};
    wui_tk_css_sheet sheet = {0};

    wui_tk_scrollview_init(&sv);
    wui_tk_widget_init(&text, &TEXT_OPS, NULL);
    wui_tk_widget_set_fixed_size(&text, wui_tk_vec2i_make(100, 400));
    assert(wui_tk_widget_add_child(&sv.widget, &text));
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_sheet(&surface, &sheet);
    wui_tk_surface_set_scale(
        &surface, (wui_tk_css_scale_ctx){ .dpi_scale = 1, .cell_w = 8, .cell_h = 16 });
    wui_tk_surface_set_root(&surface, &sv.widget);
    wui_tk_surface_resize(&surface, view);
    wui_tk_surface_prepare(&surface);

    wui_tk_scrollview_flash(&sv);
    wui_tk_surface_prepare(&surface);
    wui_tk_rect2i track = named_part(&sv.bar, "scroll-track");
    assert(!wui_tk_rect2i_is_empty(track));
    assert(cursor_after_motion(&surface, center(track)) == WUI_TK_CURSOR_ARROW);

    assert(cursor_after_motion(&surface, wui_tk_vec2i_make(10, 100)) ==
           WUI_TK_CURSOR_TEXT_INPUT);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&sv.widget);
    wui_tk_css_sheet_clear(&sheet);
}

static void clear_metrics_returns_to_pixel_mode_test(void) {
    struct fixture f;
    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(100, 200), 1000);
    set_metrics(&f, 300, 30, 150);
    wui_tk_ui_event ev = scroll_event(wui_tk_vec2i_make(5, 5), -1);
    assert(!wui_tk_surface_dispatch(&f.surface, &ev));

    wui_tk_scrollview_clear_metrics(&f.sv);
    wui_tk_surface_prepare(&f.surface);
    ev = scroll_event(wui_tk_vec2i_make(5, 5), -1);
    assert(wui_tk_surface_dispatch(&f.surface, &ev));
    assert(wui_tk_scrollview_offset(&f.sv) == 48);
    wui_tk_surface_prepare(&f.surface);
    assert(f.content.widget.bounds.y == -48);

    wui_tk_rect2i thumb = part(&f, "scroll-thumb");
    wui_tk_rect2i track = part(&f, "scroll-track");
    assert(pointer(&f, WUI_TK_POINTER_PRESS, center(thumb), 0, 0));
    assert(pointer(&f, WUI_TK_POINTER_MOTION, wui_tk_rect2i_end(track), 0, 0));
    assert(wui_tk_scrollview_offset(&f.sv) == max_offset(&f.sv));
    assert(f.changes == 0);
    pointer(&f, WUI_TK_POINTER_RELEASE, wui_tk_rect2i_end(track), 0, 0);
    teardown(&f);
}

static void hides_after_idle_test(void) {
    struct fixture f;
    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(100, 200), 200);
    show_overlay_bar(&f);
    wui_tk_vec2i on_track = center(part(&f, "scroll-track"));
    wui_tk_scrollview_hide(&f.sv);

    assert(!wui_tk_scrollview_is_shown(&f.sv));
    pointer(&f, WUI_TK_POINTER_MOTION, on_track, 0, 0);
    assert(wui_tk_scrollview_is_shown(&f.sv));
    wui_tk_surface_tick(&f.surface, 1000);
    assert(wui_tk_surface_next_deadline(&f.surface) == 0);

    pointer(&f, WUI_TK_POINTER_MOTION, wui_tk_vec2i_make(10, 10), 0, 0);
    wui_tk_surface_tick(&f.surface, 1000);
    uint64_t deadline = wui_tk_surface_next_deadline(&f.surface);
    assert(deadline > 1000);
    wui_tk_surface_tick(&f.surface, deadline - 1);
    assert(wui_tk_scrollview_is_shown(&f.sv));
    wui_tk_surface_tick(&f.surface, deadline);
    assert(!wui_tk_scrollview_is_shown(&f.sv));
    assert(wui_tk_surface_next_deadline(&f.surface) == 0);
    assert(bar_fills(paint(&f)) == 0);

    wui_tk_scrollview_flash(&f.sv);
    run_to_hide(&f, 5000);
    assert(!wui_tk_scrollview_is_shown(&f.sv));
    teardown(&f);
}

static void overlay_gates_bar_test(void) {
    struct fixture f;
    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(100, 200), 1000);
    assert(!wui_tk_scrollview_is_shown(&f.sv));
    assert(wui_tk_rect2i_is_empty(part(&f, "scroll-thumb")));
    assert(bar_fills(paint(&f)) == 0);

    wui_tk_scrollview_flash(&f.sv);
    assert(wui_tk_scrollview_is_shown(&f.sv));
    assert(bar_fills(paint(&f)) == 1);

    wui_tk_scrollview_set_overlay(&f.sv, false);
    assert(wui_tk_scrollview_is_shown(&f.sv));
    assert(!wui_tk_rect2i_is_empty(part(&f, "scroll-thumb")));

    wui_tk_scrollview_set_overlay(&f.sv, true);
    assert(!wui_tk_scrollview_is_shown(&f.sv));
    assert(wui_tk_rect2i_is_empty(part(&f, "scroll-thumb")));
    teardown(&f);
}

static void same_metrics_request_no_frame_test(void) {
    struct fixture f;
    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(100, 200), 200);
    wui_tk_scrollview_flash(&f.sv);
    set_metrics(&f, 300, 30, 0);
    (void)wui_tk_surface_take_frame_request(&f.surface);
    set_metrics(&f, 300, 30, 0);
    assert(!wui_tk_surface_take_frame_request(&f.surface));
    set_metrics(&f, 300, 30, 5);
    assert(wui_tk_surface_take_frame_request(&f.surface));
    teardown(&f);
}

static void hide_ends_drag_test(void) {
    struct fixture f;
    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(100, 200), 200);
    show_overlay_bar(&f);
    assert(pointer(&f, WUI_TK_POINTER_PRESS, center(part(&f, "scroll-thumb")), 0, 0));
    wui_tk_scrollview_hide(&f.sv);
    int changes = f.changes;
    pointer(&f, WUI_TK_POINTER_MOTION, wui_tk_vec2i_make(10, 0), 0, 0);
    assert(f.changes == changes);
    assert(!wui_tk_scrollview_is_shown(&f.sv));
    teardown(&f);
}

static void set_scrollbar_off_test(void) {
    struct fixture f;
    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(100, 200), 1000);
    wui_tk_scrollview_set_overlay(&f.sv, false);
    wui_tk_surface_prepare(&f.surface);
    f.content.handle_press = false;
    wui_tk_vec2i on_track = center(part(&f, "scroll-track"));

    wui_tk_scrollview_set_scrollbar(&f.sv, false);
    assert(!wui_tk_scrollview_is_shown(&f.sv));
    assert(wui_tk_rect2i_is_empty(part(&f, "scroll-track")));
    assert(pointer(&f, WUI_TK_POINTER_PRESS, on_track, 0, 0));
    assert(f.frame_presses == 1 && f.changes == 0);
    pointer(&f, WUI_TK_POINTER_RELEASE, on_track, 0, 0);

    wui_tk_scrollview_set_scrollbar(&f.sv, true);
    assert(wui_tk_scrollview_is_shown(&f.sv));
    assert(!wui_tk_rect2i_is_empty(part(&f, "scroll-track")));
    teardown(&f);
}

static void pixel_drag_scrolls_child_test(void) {
    struct fixture f;
    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(240, 200), 1000);
    wui_tk_scrollview_flash(&f.sv);
    assert(wui_tk_scrollview_is_shown(&f.sv));
    wui_tk_rect2i thumb = part(&f, "scroll-thumb");
    wui_tk_rect2i track = part(&f, "scroll-track");
    assert(!wui_tk_rect2i_is_empty(thumb) && !wui_tk_rect2i_is_empty(track));

    wui_tk_ui_event event = press_event(wui_tk_vec2i_make(thumb.x, thumb.y), 0);
    assert(wui_tk_surface_dispatch(&f.surface, &event));
    event.data.pointer.kind = WUI_TK_POINTER_MOTION;
    event.data.pointer.pos = wui_tk_rect2i_end(track);
    assert(wui_tk_surface_dispatch(&f.surface, &event));
    assert(wui_tk_scrollview_offset(&f.sv) == max_offset(&f.sv));
    event.data.pointer.kind = WUI_TK_POINTER_RELEASE;
    assert(wui_tk_surface_dispatch(&f.surface, &event));
    assert(!wui_tk_surface_captured(&f.surface));
    teardown(&f);
}

static void pixel_wheel_scrolls_test(void) {
    struct fixture f;
    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(100, 200), 1000);
    wui_tk_ui_event ev = scroll_event(wui_tk_vec2i_make(5, 5), -1);
    assert(wui_tk_surface_dispatch(&f.surface, &ev));
    assert(wui_tk_scrollview_offset(&f.sv) == 48);
    teardown(&f);
}

static void part_sheet_drives_bar_test(void) {
    struct fixture f;
    setup(
        &f,
        ".scrollbar { width: 12px; padding: 0; background: #112233; }"
        ".scrollbar-thumb { width: 12px; min-height: 40px; background: #445566; }",
        (wui_tk_vec2i){0},
        wui_tk_vec2i_make(240, 200),
        1000);
    wui_tk_scrollview_set_overlay(&f.sv, false);
    wui_tk_surface_prepare(&f.surface);
    wui_tk_css_sheet narrow = {0};
    assert(wui_tk_css_parse(&narrow, WUI_TK_LIT(
        ".scrollbar { width: 3px; padding: 0; }"
        ".scrollbar-thumb { width: 3px; min-height: 90px; background: #778899; }")) == WUI_TK_OK);

    wui_tk_rect2i track = part(&f, "scroll-track");
    wui_tk_rect2i thumb = part(&f, "scroll-thumb");
    assert(track.width == 12 && track.x == 228);
    assert(thumb.width == 12 && thumb.height == 40);
    assert(f.content.widget.bounds.width == 228);
    const wui_tk_scene *s = paint(&f);
    assert(has_fill_op(s, track, 0xff112233u));
    assert(has_fill_op(s, thumb, 0xff445566u));

    wui_tk_surface_set_sheet(&f.surface, &narrow);
    wui_tk_surface_prepare(&f.surface);
    track = part(&f, "scroll-track");
    thumb = part(&f, "scroll-thumb");
    assert(track.width == 3 && track.x == 237);
    assert(thumb.width == 3 && thumb.height == 90);
    assert(f.content.widget.bounds.width == 237);
    s = paint(&f);
    assert(has_fill_op(s, thumb, 0xff778899u));

    teardown(&f);
    wui_tk_css_sheet_clear(&narrow);
}

static uint32_t fill_color_at(const wui_tk_scene *scene, wui_tk_rect2i rect) {
    for (uint32_t i = 0; i < scene->op_count; i++) {
        uint32_t c = wui_tk_color_to_argb32(scene->ops[i].color0);
        if (is_fill(&scene->ops[i]) && c != PROBE_COLOR &&
            wui_tk_rect2i_eq(scene->ops[i].bounds_px, rect)) {
            return c;
        }
    }
    return 0;
}

static void overlay_default_test(void) {
    struct fixture f;
    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(100, 200), 1000);
    assert(!wui_tk_scrollview_is_shown(&f.sv));
    assert(wui_tk_rect2i_is_empty(part(&f, "scroll-track")));
    assert(bar_fills(paint(&f)) == 0);

    wui_tk_vec2i on_track = wui_tk_vec2i_make(96, 50);
    assert(pointer(&f, WUI_TK_POINTER_PRESS, on_track, 0, 0));
    assert(f.content.presses == 1 && f.changes == 0);
    pointer(&f, WUI_TK_POINTER_RELEASE, on_track, 0, 0);

    pointer(&f, WUI_TK_POINTER_MOTION, on_track, 0, 0);
    assert(wui_tk_scrollview_is_shown(&f.sv));
    assert(!wui_tk_rect2i_is_empty(part(&f, "scroll-track")));

    pointer(&f, WUI_TK_POINTER_MOTION, wui_tk_vec2i_make(10, 10), 0, 0);
    run_to_hide(&f, 1000);
    assert(!wui_tk_scrollview_is_shown(&f.sv));
    teardown(&f);
}

static void hover_widens_without_moving_child_test(void) {
    struct fixture f;
    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(100, 200), 1000);
    wui_tk_scrollview_flash(&f.sv);
    wui_tk_rect2i child = f.content.widget.bounds;
    assert(child.width == 100);
    wui_tk_rect2i track = part(&f, "scroll-track");
    assert(track.width == 8 && wui_tk_rect2i_end(track).x == 100);

    pointer(&f, WUI_TK_POINTER_MOTION, center(track), 0, 0);
    track = part(&f, "scroll-track");
    assert(track.width == 12 && wui_tk_rect2i_end(track).x == 100);
    assert(wui_tk_rect2i_eq(f.content.widget.bounds, child));
    teardown(&f);
}

static void track_hover_color_test(void) {
    struct fixture f;
    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(100, 200), 1000);
    wui_tk_scrollview_flash(&f.sv);
    const wui_tk_scene *s = paint(&f);
    assert(fill_color_at(s, part(&f, "scroll-track")) == 0);
    assert(has_fill_op(s, part(&f, "scroll-thumb"), 0xFFA6ADC8u));

    pointer(&f, WUI_TK_POINTER_MOTION, center(part(&f, "scroll-track")), 0, 0);
    s = paint(&f);
    assert(fill_color_at(s, part(&f, "scroll-track")) == 0x26BAC2DEu);
    assert(has_fill_op(s, part(&f, "scroll-thumb"), 0xFFBAC2DEu));
    teardown(&f);
}

static void wheel_flashes_bar_test(void) {
    struct fixture f;
    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(100, 200), 1000);
    wui_tk_ui_event up = scroll_event(wui_tk_vec2i_make(5, 5), 1);
    assert(!wui_tk_surface_dispatch(&f.surface, &up));
    assert(!wui_tk_scrollview_is_shown(&f.sv));

    wui_tk_ui_event down = scroll_event(wui_tk_vec2i_make(5, 5), -1);
    assert(wui_tk_surface_dispatch(&f.surface, &down));
    assert(wui_tk_scrollview_offset(&f.sv) == 48);
    assert(wui_tk_scrollview_is_shown(&f.sv));
    assert(!wui_tk_rect2i_is_empty(part(&f, "scroll-thumb")));

    wui_tk_scrollview_hide(&f.sv);
    wui_tk_widget_set_focusable(&f.content.widget, true);
    wui_tk_surface_focus(&f.surface, &f.content.widget);
    wui_tk_ui_event page = wui_tk_ui_event_key(
        (wui_tk_key_event){ .key = WUI_TK_UI_KEY_PAGE_DOWN }, 1);
    assert(wui_tk_surface_dispatch(&f.surface, &page));
    assert(wui_tk_scrollview_offset(&f.sv) > 48);
    assert(wui_tk_scrollview_is_shown(&f.sv));
    teardown(&f);
}

static void wheel_flash_keeps_drag_test(void) {
    struct fixture f;
    setup(&f, NULL, (wui_tk_vec2i){0}, wui_tk_vec2i_make(100, 200), 1000);
    wui_tk_ui_event wheel = scroll_event(wui_tk_vec2i_make(5, 5), -1);
    assert(wui_tk_surface_dispatch(&f.surface, &wheel));
    assert(wui_tk_scrollview_is_shown(&f.sv));

    wui_tk_rect2i track = part(&f, "scroll-track");
    assert(pointer(&f, WUI_TK_POINTER_PRESS, center(part(&f, "scroll-thumb")), 0, 0));
    assert(f.content.presses == 0);
    assert(pointer(&f, WUI_TK_POINTER_MOTION, wui_tk_rect2i_end(track), 0, 0));
    int bottom = max_offset(&f.sv);
    assert(wui_tk_scrollview_offset(&f.sv) == bottom);

    wheel = scroll_event(wui_tk_vec2i_make(5, 5), 1);
    assert(wui_tk_surface_dispatch(&f.surface, &wheel));
    assert(wui_tk_scrollview_offset(&f.sv) == bottom - 48);
    assert(wui_tk_surface_captured(&f.surface) == &f.sv.widget);
    assert(wui_tk_scrollview_is_shown(&f.sv));

    assert(pointer(&f, WUI_TK_POINTER_MOTION, wui_tk_rect2i_end(track), 0, 0));
    assert(wui_tk_scrollview_offset(&f.sv) == bottom);
    pointer(&f, WUI_TK_POINTER_RELEASE, wui_tk_rect2i_end(track), 0, 0);
    assert(!wui_tk_surface_captured(&f.surface));

    run_to_hide(&f, 1000);
    assert(!wui_tk_scrollview_is_shown(&f.sv));
    teardown(&f);
}

int main(void) {
    test_zero();
    test_measure_layout();
    test_scroll_and_forward();
    test_extreme_scroll_deltas();
    test_press_hits_scrolled_child();
    test_paint_clips_viewport();
    test_offset_clamps_when_emptied();
    test_captured_child_declines_once();
    test_captured_scrollview_skips_children();
    test_focused_child_key_bubbles_once();
    test_key_bubble_stays_on_ancestor_chain();
    test_motion_and_leave_respect_viewport_clip();
    test_set_child_and_lifecycle();
    test_capture_released_before_fallback();
    css_drives_track_and_thumb_test();
    thumb_size_follows_metrics_test();
    drag_reports_offsets_test();
    line_mode_press_reports_offset_test();
    wheel_follows_mode_test();
    paints_where_it_hits_test();
    declined_press_reaches_parent_test();
    hidden_bar_takes_no_press_test();
    idle_bar_leaves_child_columns_test();
    bar_press_keeps_focus_test();
    bar_paints_after_content_test();
    blank_press_clears_focus_test();
    hover_shows_bar_when_child_consumes_motion_test();
    debug_track_reports_drawn_bar_test();
    clear_metrics_returns_to_pixel_mode_test();
    hides_after_idle_test();
    overlay_gates_bar_test();
    same_metrics_request_no_frame_test();
    hide_ends_drag_test();
    set_scrollbar_off_test();
    pixel_drag_scrolls_child_test();
    pixel_wheel_scrolls_test();
    part_sheet_drives_bar_test();
    overlay_default_test();
    hover_widens_without_moving_child_test();
    track_hover_color_test();
    wheel_flashes_bar_test();
    wheel_flash_keeps_drag_test();
    track_cursor_is_not_child_cursor_test();
    wui_tk_ui_shutdown();
    return 0;
}
