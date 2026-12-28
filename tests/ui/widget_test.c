#include "../../src/ui/widgets_internal.h"

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>

#include "wui_tk/ui.h"
#include "wui_tk/view.h"

struct probe {
    int measures;
    int layouts;
    int events;
    int ticks;
    int destroys;
    int focus_out;
    bool animate;
    bool handle_event;
    wui_tk_widget *destroy_in_event;
    wui_tk_widget *remove_in_event;
    wui_tk_widget *remove_on_focus_out;
    wui_tk_widget *destroy_in_tick;
    wui_tk_rect2i bounds;
};

static wui_tk_vec2i measure(const wui_tk_widget *widget, wui_tk_constraints constraints) {
    struct probe *probe = widget->userdata;
    probe->measures++;
    for (wui_tk_widget *child = widget->first_child; child; child = child->next_sibling) {
        wui_tk_widget_measure(child, constraints);
    }
    return wui_tk_vec2i_make(100, 30);
}

static void layout(wui_tk_widget *widget, wui_tk_rect2i bounds) {
    struct probe *probe = widget->userdata;
    probe->layouts++;
    probe->bounds = bounds;
    for (wui_tk_widget *child = widget->first_child; child; child = child->next_sibling) {
        wui_tk_widget_place(child, bounds);
    }
}

static bool event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    struct probe *probe = widget->userdata;
    probe->events++;
    if (event && event->kind == WUI_TK_EVENT_FOCUS_OUT) {
        probe->focus_out++;
    }
    if (probe->destroy_in_event) {
        wui_tk_widget_destroy(probe->destroy_in_event);
        probe->destroy_in_event = NULL;
    }
    if (probe->remove_in_event) {
        wui_tk_widget *victim = probe->remove_in_event;
        probe->remove_in_event = NULL;
        if (victim->parent) {
            wui_tk_widget_remove_child(victim->parent, victim);
        }
    }
    if (event && event->kind == WUI_TK_EVENT_FOCUS_OUT && probe->remove_on_focus_out) {
        wui_tk_widget *victim = probe->remove_on_focus_out;
        probe->remove_on_focus_out = NULL;
        if (victim->parent) {
            wui_tk_widget_remove_child(victim->parent, victim);
        }
    }
    return probe->handle_event && event && event->kind == WUI_TK_EVENT_KEY;
}

static uint64_t tick(wui_tk_widget *widget, uint64_t now_ms) {
    struct probe *probe = widget->userdata;
    probe->ticks++;
    if (probe->destroy_in_tick) {
        wui_tk_widget_destroy(probe->destroy_in_tick);
        probe->destroy_in_tick = NULL;
    }
    return probe->animate ? now_ms : 0;
}

static void destroy(wui_tk_widget *widget) {
    struct probe *probe = widget->userdata;
    probe->destroys++;
}

static const wui_tk_widget_ops OPS = {
    .measure_px = measure,
    .layout_px = layout,
    .event_px = event,
    .tick = tick,
    .destroy = destroy,
};

static void widget_lifecycle_test(void) {
    struct probe probe = { .handle_event = true };
    wui_tk_widget widget = {0};
    wui_tk_widget_init(&widget, &OPS, &probe);
    assert(wui_tk_widget_needs_measure(&widget) && wui_tk_widget_needs_layout(&widget));

    wui_tk_vec2i size = wui_tk_widget_measure(
        &widget,
        (wui_tk_constraints){
            .min = { .x = 10, .y = 5 },
            .max = { .x = 80, .y = 20 },
        });
    assert(size.x == 80 && size.y == 20);
    assert(!wui_tk_widget_needs_measure(&widget));

    wui_tk_rect2i bounds = wui_tk_rect2i_make(3, 4, 50, 60);
    wui_tk_widget_place(&widget, bounds);
    assert(probe.layouts == 1);
    assert(widget.bounds.x == 3 && widget.bounds.height == 60);
    assert(!wui_tk_widget_needs_layout(&widget));

    wui_tk_ui_event key = wui_tk_ui_event_key((wui_tk_key_event){ .key = WUI_TK_UI_KEY_ENTER }, 42);
    assert(wui_tk_widget_event(&widget, &key));
    assert(probe.events == 1);

    probe.animate = true;
    wui_tk_surface context = {0};
    wui_tk_surface_set_root(&context, &widget);
    assert(wui_tk_surface_tick(&context, 42));
    assert(probe.ticks == 1);

    wui_tk_surface_destroy(&context);
    wui_tk_widget_destroy(&widget);
    assert(probe.destroys == 1);
}

static void context_clock_test(void) {
    struct probe probe = { .animate = true, .handle_event = true };
    wui_tk_widget widget = {0};
    wui_tk_widget_init(&widget, &OPS, &probe);

    wui_tk_surface context = {0};
    wui_tk_surface_set_root(&context, &widget);
    assert(wui_tk_surface_frame_pending(&context));
    assert(wui_tk_surface_take_frame_request(&context));
    wui_tk_surface_resize(&context, wui_tk_vec2i_make(640, 480));
    assert(wui_tk_surface_frame_pending(&context));
    assert(wui_tk_surface_take_frame_request(&context));
    assert(probe.layouts == 1);
    assert(probe.bounds.width == 640 && probe.bounds.height == 480);

    wui_tk_ui_event key = wui_tk_ui_event_key((wui_tk_key_event){ .key = WUI_TK_UI_KEY_ENTER }, 10);
    assert(wui_tk_surface_dispatch(&context, &key));
    assert(!wui_tk_surface_frame_pending(&context));

    assert(wui_tk_surface_tick(&context, 10));
    assert(wui_tk_surface_frame_pending(&context));
    assert(wui_tk_surface_take_frame_request(&context));
    assert(!wui_tk_surface_frame_pending(&context));

    wui_tk_surface_request_frame(&context);
    assert(wui_tk_surface_take_frame_request(&context));
    assert(!wui_tk_surface_take_frame_request(&context));
    wui_tk_surface_destroy(&context);
}

static void paint_invalidation_asks_for_a_frame_test(void) {
    wui_tk_box box = {0};
    struct probe probe = {0};
    wui_tk_widget child = {0};
    wui_tk_box_init(&box);
    wui_tk_widget_init(&child, &OPS, &probe);
    assert(wui_tk_widget_add_child(&box.widget, &child));

    wui_tk_surface context = {0};
    wui_tk_surface_set_root(&context, &box.widget);
    wui_tk_surface_resize(&context, wui_tk_vec2i_make(640, 480));
    wui_tk_surface_prepare(&context);
    assert(wui_tk_surface_take_frame_request(&context));

    wui_tk_widget_invalidate_flags(&child, WUI_TK_WIDGET_INVALIDATE_PAINT);
    assert(wui_tk_surface_frame_pending(&context));

    wui_tk_surface_destroy(&context);
    wui_tk_widget_destroy(&box.widget);
}

static void hierarchy_test(void) {
    struct probe parent_probe = { .handle_event = true };
    struct probe first_probe = {0};
    struct probe second_probe = { .animate = true, .handle_event = true };
    wui_tk_widget parent = {0};
    wui_tk_widget first = {0};
    wui_tk_widget second = {0};
    wui_tk_widget_init(&parent, &OPS, &parent_probe);
    wui_tk_widget_init(&first, &OPS, &first_probe);
    wui_tk_widget_init(&second, &OPS, &second_probe);

    assert(wui_tk_widget_add_child(&parent, &first));
    assert(wui_tk_widget_add_child(&parent, &second));
    assert(!wui_tk_widget_add_child(&parent, &second));
    assert(!wui_tk_widget_add_child(&first, &parent));
    assert(wui_tk_widget_child_count(&parent) == 2);
    assert(wui_tk_widget_child_at(&parent, 0) == &first);
    assert(wui_tk_widget_child_at(&parent, 1) == &second);
    assert(wui_tk_widget_child_at(&parent, 2) == NULL);
    assert(first.parent == &parent && second.parent == &parent);

    wui_tk_constraints constraints = {
        .min = { .x = 1, .y = 1 },
        .max = { .x = 200, .y = 100 },
    };
    wui_tk_widget_measure(&parent, constraints);
    assert(parent_probe.measures == 1);
    assert(first_probe.measures == 1 && second_probe.measures == 1);

    wui_tk_rect2i bounds = wui_tk_rect2i_make(5, 6, 70, 30);
    first.bounds = bounds;
    second.bounds = bounds;
    wui_tk_widget_place(&parent, bounds);
    assert(parent_probe.layouts == 1);
    assert(first_probe.layouts == 1 && second_probe.layouts == 1);

    wui_tk_ui_event key = wui_tk_ui_event_key((wui_tk_key_event){ .key = WUI_TK_UI_KEY_ENTER }, 10);
    wui_tk_surface context = {0};
    wui_tk_surface_set_root(&context, &parent);
    wui_tk_surface_resize(&context, wui_tk_vec2i_make(bounds.width, bounds.height));
    assert(wui_tk_widget_event(&first, &key));
    assert(parent_probe.events == 1);
    assert(first_probe.events == 1 && second_probe.events == 0);

    assert(wui_tk_surface_tick(&context, 10));
    assert(parent_probe.ticks == 1);
    assert(first_probe.ticks == 1 && second_probe.ticks == 1);

    wui_tk_widget_invalidate_flags(&second, WUI_TK_WIDGET_INVALIDATE_PAINT);
    assert(!wui_tk_widget_needs_layout(&second));
    assert(!wui_tk_widget_needs_layout(&parent));

    assert(wui_tk_widget_remove_child(&parent, &first));
    assert(first.parent == NULL && wui_tk_widget_child_count(&parent) == 1);
    assert(!wui_tk_widget_remove_child(&parent, &first));
    wui_tk_widget_destroy(&second);
    assert(second.parent == NULL);
    assert(wui_tk_widget_child_count(&parent) == 0);
    assert(second_probe.destroys == 1);
    wui_tk_widget_destroy(&parent);
    assert(parent_probe.destroys == 1);
    assert(first_probe.destroys == 0);
    wui_tk_widget_destroy(&parent);
    assert(parent_probe.destroys == 1);

    wui_tk_widget_destroy(&first);
    assert(first_probe.destroys == 1);
    wui_tk_surface_destroy(&context);
}

static void ctx_propagation_test(void) {
    struct probe root_probe = {0}, mid_probe = {0}, leaf_probe = {0};
    wui_tk_widget root = {0}, mid = {0}, leaf = {0};
    wui_tk_widget_init(&root, &OPS, &root_probe);
    wui_tk_widget_init(&mid, &OPS, &mid_probe);
    wui_tk_widget_init(&leaf, &OPS, &leaf_probe);

    assert(wui_tk_widget_add_child(&mid, &leaf));
    assert(wui_tk_widget_surface(&mid) == NULL && wui_tk_widget_surface(&leaf) == NULL);

    wui_tk_surface context = {0};
    wui_tk_surface_set_root(&context, &root);
    assert(wui_tk_widget_surface(&root) == &context);

    assert(wui_tk_widget_add_child(&root, &mid));
    assert(wui_tk_widget_surface(&mid) == &context);
    assert(wui_tk_widget_surface(&leaf) == &context);

    wui_tk_widget_destroy(&root);
    wui_tk_surface_destroy(&context);
}

static void zero_init_test(void) {
    wui_tk_widget widget = {0};
    wui_tk_surface context = {0};
    wui_tk_pointer_event pointer = {0};
    wui_tk_ui_event event = {0};
    wui_tk_constraints constraints = {0};

    assert(pointer.kind == WUI_TK_POINTER_NONE);
    assert(event.kind == WUI_TK_EVENT_NONE);
    assert(wui_tk_constraints_clamp(constraints, (wui_tk_vec2i){0}).x == 0);
    assert(!wui_tk_widget_needs_layout(&widget));
    assert(wui_tk_widget_measure(&widget, constraints).x == 0);
    assert(!wui_tk_widget_event(&widget, NULL));
    assert(!wui_tk_surface_dispatch(&context, NULL));
    assert(!wui_tk_surface_tick(&context, 0));
    assert(!wui_tk_surface_frame_pending(&context));
    assert(!wui_tk_surface_take_frame_request(&context));
    assert(wui_tk_surface_next_deadline(&context) == 0);
    /* The zeroed widget also mounts and ticks with no work. */
    assert(wui_tk_surface_set_root(&context, &widget));
    assert(!wui_tk_surface_tick(&context, 0));
    assert(wui_tk_surface_next_deadline(&context) == 0);
    wui_tk_surface_destroy(&context);
}

static void destroy_parent_during_dispatch_test(void) {
    struct probe root_probe = {0};
    struct probe child_probe = {0};
    struct probe sibling_probe = {0};
    wui_tk_widget root = {0}, child = {0}, sibling = {0};
    wui_tk_widget_init(&root, &OPS, &root_probe);
    wui_tk_widget_init(&child, &OPS, &child_probe);
    wui_tk_widget_init(&sibling, &OPS, &sibling_probe);
    assert(wui_tk_widget_add_child(&root, &child));
    assert(wui_tk_widget_add_child(&root, &sibling));

    wui_tk_surface context = {0};
    wui_tk_surface_set_root(&context, &root);
    child_probe.destroy_in_event = &root;

    wui_tk_ui_event key = wui_tk_ui_event_key((wui_tk_key_event){ .key = WUI_TK_UI_KEY_ENTER }, 1);
    assert(!wui_tk_widget_event(&child, &key));
    assert(root_probe.events == 0);
    assert(child_probe.events == 1);
    assert(sibling_probe.events == 0);
    assert(wui_tk_widget_is_destroyed(&root) && wui_tk_widget_is_destroyed(&child) &&
           wui_tk_widget_is_destroyed(&sibling));
    assert(root_probe.destroys == 1 && child_probe.destroys == 1 && sibling_probe.destroys == 1);
    wui_tk_surface_destroy(&context);
}

static void detach_mutation_robust_test(void) {
    struct probe root_probe = {0}, trigger_probe = {0};
    struct probe a = {0}, b = {0}, c = {0};
    wui_tk_widget root = {0}, parent = {0}, trigger = {0};
    wui_tk_widget wa = {0}, wb = {0}, wc = {0};
    wui_tk_widget_init(&root, &OPS, &root_probe);
    wui_tk_widget_init(&parent, NULL, NULL);
    wui_tk_widget_init(&trigger, &OPS, &trigger_probe);
    wui_tk_widget_init(&wa, &OPS, &a);
    wui_tk_widget_init(&wb, &OPS, &b);
    wui_tk_widget_init(&wc, &OPS, &c);
    assert(wui_tk_widget_add_child(&parent, &wa));
    assert(wui_tk_widget_add_child(&parent, &wb));
    assert(wui_tk_widget_add_child(&parent, &wc));
    assert(wui_tk_widget_add_child(&root, &parent));
    assert(wui_tk_widget_add_child(&root, &trigger));

    wui_tk_surface context = {0};
    wui_tk_surface_set_root(&context, &root);
    wui_tk_surface_focus(&context, &wb);

    trigger_probe.remove_in_event = &parent;
    b.remove_on_focus_out = &wa;

    wui_tk_ui_event key = wui_tk_ui_event_key((wui_tk_key_event){ .key = WUI_TK_UI_KEY_ENTER }, 1);
    assert(!wui_tk_widget_event(&trigger, &key));

    assert(b.focus_out == 1);
    assert(wa.parent == NULL);
    assert(wui_tk_widget_surface(&parent) == NULL && wui_tk_widget_surface(&trigger) == &context);
    assert(wui_tk_widget_surface(&wa) == NULL && wui_tk_widget_surface(&wb) == NULL &&
           wui_tk_widget_surface(&wc) == NULL);
    assert(wui_tk_surface_focused(&context) == NULL);

    wui_tk_widget_destroy(&wa);
    wui_tk_widget_destroy(&wb);
    wui_tk_widget_destroy(&wc);
    wui_tk_widget_destroy(&parent);
    wui_tk_widget_destroy(&root);
    wui_tk_surface_destroy(&context);
}

static void tick_destroyed_parent_test(void) {
    struct probe parent_probe = {0};
    struct probe child_probe = {0};
    struct probe sibling_probe = {0};
    wui_tk_widget parent = {0}, child = {0}, sibling = {0};
    wui_tk_widget_init(&parent, &OPS, &parent_probe);
    wui_tk_widget_init(&child, &OPS, &child_probe);
    wui_tk_widget_init(&sibling, &OPS, &sibling_probe);
    assert(wui_tk_widget_add_child(&parent, &child));
    assert(wui_tk_widget_add_child(&parent, &sibling));

    wui_tk_surface context = {0};
    wui_tk_surface_set_root(&context, &parent);
    child_probe.destroy_in_tick = &parent;
    assert(!wui_tk_surface_tick(&context, 10));
    assert(parent_probe.ticks == 1);
    assert(child_probe.ticks == 1 && sibling_probe.ticks == 0);
    assert(wui_tk_widget_is_destroyed(&parent) && wui_tk_widget_is_destroyed(&child) &&
           wui_tk_widget_is_destroyed(&sibling));
    wui_tk_surface_destroy(&context);
}

struct typed_widget_probe {
    wui_tk_widget widget;
    int value;
};

static void add_children_test(void) {
    struct typed_widget_probe parent_probe = {0};
    struct typed_widget_probe child_a = {0};
    struct typed_widget_probe child_b = {0};
    struct typed_widget_probe child_c = {0};

    assert(WUI_TK_WIDGET(&parent_probe) == &parent_probe.widget);
    wui_tk_widget_init(WUI_TK_WIDGET(&parent_probe), NULL, NULL);
    wui_tk_widget_init(WUI_TK_WIDGET(&child_a), NULL, NULL);
    wui_tk_widget_init(WUI_TK_WIDGET(&child_b), NULL, NULL);
    wui_tk_widget_init(WUI_TK_WIDGET(&child_c), NULL, NULL);

    wui_tk_widget *items[] = {
        WUI_TK_WIDGET(&child_a),
        WUI_TK_WIDGET(&child_b),
        WUI_TK_WIDGET(&child_c),
    };
    assert(wui_tk_widget_add_children(WUI_TK_WIDGET(&parent_probe), items, 3));
    assert(wui_tk_widget_child_count(WUI_TK_WIDGET(&parent_probe)) == 3);
    assert(parent_probe.widget.first_child == WUI_TK_WIDGET(&child_a));
    assert(child_a.widget.next_sibling == WUI_TK_WIDGET(&child_b));
    assert(child_b.widget.next_sibling == WUI_TK_WIDGET(&child_c));
    assert(child_c.widget.next_sibling == NULL);
    assert(parent_probe.widget.last_child == WUI_TK_WIDGET(&child_c));
    assert(child_a.widget.parent == WUI_TK_WIDGET(&parent_probe));
    assert(child_b.widget.parent == WUI_TK_WIDGET(&parent_probe));
    assert(child_c.widget.parent == WUI_TK_WIDGET(&parent_probe));

    assert(wui_tk_widget_add_children(WUI_TK_WIDGET(&parent_probe), NULL, 0));
    assert(wui_tk_widget_child_count(WUI_TK_WIDGET(&parent_probe)) == 3);

    wui_tk_widget extra = {0};
    wui_tk_widget_init(&extra, NULL, NULL);
    assert(!wui_tk_widget_add_children(NULL, (wui_tk_widget *[]){ &extra }, 1));

    wui_tk_widget dead_parent = {0};
    wui_tk_widget_init(&dead_parent, NULL, NULL);
    wui_tk_widget_destroy(&dead_parent);
    assert(!wui_tk_widget_add_children(&dead_parent, (wui_tk_widget *[]){ &extra }, 1));

    assert(!wui_tk_widget_add_children(WUI_TK_WIDGET(&parent_probe), NULL, 2));

    wui_tk_widget p2 = {0}, c1 = {0}, c2 = {0};
    wui_tk_widget_init(&p2, NULL, NULL);
    wui_tk_widget_init(&c1, NULL, NULL);
    wui_tk_widget_init(&c2, NULL, NULL);
    assert(!wui_tk_widget_add_children(&p2, (wui_tk_widget *[]){ &c1, NULL, &c2 }, 3));
    assert(wui_tk_widget_child_count(&p2) == 0);
    assert(c1.parent == NULL && c2.parent == NULL);

    assert(!wui_tk_widget_add_children(&p2, (wui_tk_widget *[]){ &p2 }, 1));
    assert(wui_tk_widget_child_count(&p2) == 0);

    assert(!wui_tk_widget_add_children(&p2, (wui_tk_widget *[]){ &c1, &c2, &c1 }, 3));
    assert(wui_tk_widget_child_count(&p2) == 0);
    assert(c1.parent == NULL && c2.parent == NULL);

    assert(!wui_tk_widget_add_children(
        &p2, (wui_tk_widget *[]){ &c1, WUI_TK_WIDGET(&child_a) }, 2));
    assert(wui_tk_widget_child_count(&p2) == 0);
    assert(c1.parent == NULL);

    wui_tk_widget dead_child = {0};
    wui_tk_widget_init(&dead_child, NULL, NULL);
    wui_tk_widget_destroy(&dead_child);
    assert(!wui_tk_widget_add_children(&p2, (wui_tk_widget *[]){ &c1, &dead_child }, 2));
    assert(wui_tk_widget_child_count(&p2) == 0);
    assert(c1.parent == NULL);

    static const wui_tk_widget_ops LIMITED_OPS = { .child_limit = 2 };
    wui_tk_widget limited = {0}, lim_a = {0}, lim_b = {0}, lim_c = {0};
    wui_tk_widget_init(&limited, &LIMITED_OPS, NULL);
    wui_tk_widget_init(&lim_a, NULL, NULL);
    wui_tk_widget_init(&lim_b, NULL, NULL);
    wui_tk_widget_init(&lim_c, NULL, NULL);
    assert(!wui_tk_widget_add_children(
        &limited, (wui_tk_widget *[]){ &lim_a, &lim_b, &lim_c }, 3));
    assert(wui_tk_widget_child_count(&limited) == 0);
    assert(lim_a.parent == NULL && lim_b.parent == NULL && lim_c.parent == NULL);

    assert(wui_tk_widget_add_children(&limited, (wui_tk_widget *[]){ &lim_a, &lim_b }, 2));
    assert(wui_tk_widget_child_count(&limited) == 2);
    assert(!wui_tk_widget_add_children(&limited, (wui_tk_widget *[]){ &lim_c }, 1));
    assert(wui_tk_widget_child_count(&limited) == 2);
    assert(lim_c.parent == NULL);

    assert(!wui_tk_widget_add_children(
        WUI_TK_WIDGET(&child_a), (wui_tk_widget *[]){ WUI_TK_WIDGET(&parent_probe) }, 1));

    wui_tk_widget_destroy(&limited);
    wui_tk_widget_destroy(&lim_c);
    wui_tk_widget_destroy(&p2);
    wui_tk_widget_destroy(&c1);
    wui_tk_widget_destroy(&c2);
    wui_tk_widget_destroy(&extra);
    wui_tk_widget_destroy(WUI_TK_WIDGET(&parent_probe));
}

static void layout_only_widget_measure_test(void) {
    static const wui_tk_widget_ops layout_ops = {.layout_px = layout};
    struct probe probe = {0};
    wui_tk_widget parent;
    wui_tk_widget child;
    wui_tk_widget_init(&parent, &layout_ops, &probe);
    wui_tk_widget_init(&child, NULL, NULL);
    wui_tk_widget_set_fixed_size(&child, wui_tk_vec2i_make(31, 17));
    assert(wui_tk_widget_add_child(&parent, &child));
    wui_tk_vec2i size = wui_tk_widget_measure(&parent, (wui_tk_constraints){.max = {100, 100}});
    assert(wui_tk_vec2i_eq(size, wui_tk_vec2i_make(31, 17)));
    wui_tk_widget_destroy(&parent);
}

static void hidden_widget_invalidation_skips_frame_request_test(void) {
    wui_tk_widget root = {0}, branch = {0}, leaf = {0};
    wui_tk_widget_init(&root, NULL, NULL);
    wui_tk_widget_init(&branch, NULL, NULL);
    wui_tk_widget_init(&leaf, NULL, NULL);
    assert(wui_tk_widget_add_child(&root, &branch));
    assert(wui_tk_widget_add_child(&branch, &leaf));

    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    assert(wui_tk_surface_set_root(&surface, &root));
    wui_tk_widget_set_hidden(&branch, true);
    wui_tk_surface_prepare(&surface);
    wui_tk_surface_take_frame_request(&surface);

    /* Invalidating a hidden subtree must not wake the host loop. */
    wui_tk_widget_invalidate(&leaf);
    wui_tk_widget_invalidate(&branch);
    assert(!wui_tk_surface_frame_pending(&surface));

    /* Showing the branch requests a frame and restores visible invalidation. */
    wui_tk_widget_set_hidden(&branch, false);
    assert(wui_tk_surface_frame_pending(&surface));
    wui_tk_surface_take_frame_request(&surface);
    wui_tk_widget_invalidate(&leaf);
    assert(wui_tk_surface_frame_pending(&surface));

    /* Hiding a visible root still schedules one frame so the host clears it. */
    wui_tk_surface_take_frame_request(&surface);
    wui_tk_widget_set_hidden(&root, true);
    assert(wui_tk_surface_frame_pending(&surface));

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root);
}

static void set_class_unchanged_is_noop_test(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".alpha { width: 40px; } .beta { height: 20px; }")) == WUI_TK_OK);

    wui_tk_widget root = {0};
    wui_tk_widget_init(&root, NULL, NULL);
    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_sheet(&surface, &sheet);
    assert(wui_tk_surface_set_root(&surface, &root));

    assert(wui_tk_widget_set_class(&root, "alpha beta") == WUI_TK_OK);
    wui_tk_surface_prepare(&surface);
    wui_tk_surface_take_frame_request(&surface);
    assert(wui_tk_widget_is_style_current(&root));

    /* Reapplying the identical class list must neither dirty style nor request a frame. */
    assert(wui_tk_widget_set_class(&root, "alpha beta") == WUI_TK_OK);
    assert(wui_tk_widget_is_style_current(&root));
    assert(!wui_tk_surface_frame_pending(&surface));

    /* Clearing twice also stays a no-op on the second call. */
    assert(wui_tk_widget_set_class(&root, NULL) == WUI_TK_OK);
    wui_tk_surface_prepare(&surface);
    wui_tk_surface_take_frame_request(&surface);
    assert(wui_tk_widget_set_class(&root, NULL) == WUI_TK_OK);
    assert(wui_tk_widget_set_class(&root, "") == WUI_TK_OK);
    assert(wui_tk_widget_is_style_current(&root));
    assert(!wui_tk_surface_frame_pending(&surface));

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root);
    wui_tk_css_sheet_clear(&sheet);
}

int main(void) {
    widget_lifecycle_test();
    context_clock_test();
    hierarchy_test();
    ctx_propagation_test();
    destroy_parent_during_dispatch_test();
    detach_mutation_robust_test();
    tick_destroyed_parent_test();
    zero_init_test();
    paint_invalidation_asks_for_a_frame_test();
    add_children_test();
    layout_only_widget_measure_test();
    hidden_widget_invalidation_skips_frame_request_test();
    set_class_unchanged_is_noop_test();
    wui_tk_ui_shutdown();
    return 0;
}
