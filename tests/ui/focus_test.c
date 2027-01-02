#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ui_test_helpers.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"

typedef struct focus_probe {
    int focus_in;
    int focus_out;
    int pointer_events;
    int key_events;
    bool handle_key;
    bool decline_pointer;
    wui_tk_surface *surface;
    bool refocus_self;
    wui_tk_widget *focused_on_out;
    wui_tk_widget *focus_on_out;
    wui_tk_widget *root_on_out;
} focus_probe;

static bool probe_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    focus_probe *probe = (focus_probe *)widget->userdata;
    if (!event) {
        return false;
    }
    if (event->kind == WUI_TK_EVENT_FOCUS_IN) {
        probe->focus_in++;
        if (probe->refocus_self) {
            probe->refocus_self = false;
            wui_tk_surface_focus(probe->surface, widget);
        }
        return true;
    }
    if (event->kind == WUI_TK_EVENT_FOCUS_OUT) {
        probe->focus_out++;
        if (probe->surface) {
            probe->focused_on_out = wui_tk_surface_focused(probe->surface);
        }
        if (probe->focus_on_out) {
            wui_tk_widget *target = probe->focus_on_out;
            probe->focus_on_out = NULL;
            wui_tk_surface_focus(probe->surface, target);
        }
        if (probe->root_on_out) {
            wui_tk_widget *root = probe->root_on_out;
            probe->root_on_out = NULL;
            assert(wui_tk_surface_set_root(probe->surface, root));
        }
        return true;
    }
    if (event->kind == WUI_TK_EVENT_POINTER) {
        probe->pointer_events++;
        return !probe->decline_pointer;
    }
    if (event->kind == WUI_TK_EVENT_KEY) {
        probe->key_events++;
        return probe->handle_key;
    }
    return false;
}

static const wui_tk_widget_ops OPS = { .event_px = probe_event };

static void targeted_focus_test(void) {
    focus_probe a = {0}, b = {0};
    wui_tk_widget parent = {0}, wa = {0}, wb = {0};
    wui_tk_widget_init(&parent, NULL, NULL);
    wui_tk_widget_init(&wa, &OPS, &a);
    wui_tk_widget_init(&wb, &OPS, &b);
    assert(wui_tk_widget_add_child(&parent, &wa));
    assert(wui_tk_widget_add_child(&parent, &wb));

    wui_tk_surface context = {0};
    assert(wui_tk_surface_set_root(&context, &parent));

    wui_tk_surface_focus(&context, &wa);
    assert(a.focus_in == 1 && a.focus_out == 0);
    assert(b.focus_in == 0 && b.focus_out == 0);
    assert(wui_tk_surface_focused(&context) == &wa);

    wui_tk_surface_focus(&context, &wb);
    assert(a.focus_out == 1 && a.focus_in == 1);
    assert(b.focus_in == 1 && b.focus_out == 0);
    assert(wui_tk_surface_focused(&context) == &wb);

    wui_tk_surface_focus(&context, NULL);
    assert(b.focus_out == 1);
    assert(wui_tk_surface_focused(&context) == NULL);

    wui_tk_surface_focus(&context, NULL);
    assert(b.focus_out == 1);

    wui_tk_widget_destroy(&parent);
    wui_tk_surface_destroy(&context);
}

static void focus_cycle_test(void) {
    focus_probe a = {0}, b = {0}, c = {0};
    wui_tk_widget parent = {0}, wa = {0}, wb = {0}, wc = {0};
    wui_tk_widget_init(&parent, NULL, NULL);
    wui_tk_widget_init(&wa, &OPS, &a);
    wui_tk_widget_init(&wb, &OPS, &b);
    wui_tk_widget_init(&wc, &OPS, &c);
    wui_tk_widget_set_focusable(&wa, true);
    wui_tk_widget_set_focusable(&wc, true);
    assert(wui_tk_widget_add_child(&parent, &wa));
    assert(wui_tk_widget_add_child(&parent, &wb));
    assert(wui_tk_widget_add_child(&parent, &wc));

    wui_tk_surface context = {0};
    assert(wui_tk_surface_set_root(&context, &parent));

    assert(wui_tk_surface_focus_next(&context));
    assert(wui_tk_surface_focused(&context) == &wa);
    assert(wui_tk_surface_focus_next(&context));
    assert(wui_tk_surface_focused(&context) == &wc);
    assert(wui_tk_surface_focus_next(&context));
    assert(wui_tk_surface_focused(&context) == &wa);

    assert(wui_tk_surface_focus_prev(&context));
    assert(wui_tk_surface_focused(&context) == &wc);

    wui_tk_widget_destroy(&parent);
    wui_tk_surface_destroy(&context);
}

static void tab_focus_requests_frame_test(void) {
    focus_probe a = {0}, b = {0};
    wui_tk_widget parent = {0}, wa = {0}, wb = {0};
    wui_tk_widget_init(&parent, NULL, NULL);
    wui_tk_widget_init(&wa, &OPS, &a);
    wui_tk_widget_init(&wb, &OPS, &b);
    wui_tk_widget_set_focusable(&wa, true);
    wui_tk_widget_set_focusable(&wb, true);
    assert(wui_tk_widget_add_child(&parent, &wa));
    assert(wui_tk_widget_add_child(&parent, &wb));

    wui_tk_surface context = {0};
    assert(wui_tk_surface_set_root(&context, &parent));
    wui_tk_surface_focus(&context, &wa);
    wui_tk_surface_take_frame_request(&context);

    wui_tk_ui_event tab = wui_tk_ui_event_key((wui_tk_key_event){
        .key = WUI_TK_UI_KEY_TAB,
    }, 0u);
    assert(wui_tk_surface_dispatch(&context, &tab));
    assert(wui_tk_surface_focused(&context) == &wb);
    assert(wui_tk_surface_frame_pending(&context));

    wui_tk_widget_destroy(&parent);
    wui_tk_surface_destroy(&context);
}

static void focus_cycle_none_focusable_test(void) {
    focus_probe p = {0};
    wui_tk_widget root = {0};
    wui_tk_widget_init(&root, &OPS, &p);

    wui_tk_surface context = {0};
    assert(wui_tk_surface_set_root(&context, &root));

    assert(!wui_tk_surface_focus_next(&context));
    assert(!wui_tk_surface_focus_prev(&context));
    assert(wui_tk_surface_focused(&context) == NULL);

    wui_tk_widget_destroy(&root);
    wui_tk_surface_destroy(&context);
}

static void capture_routes_to_target_test(void) {
    focus_probe root_probe = {0}, child_probe = {0};
    wui_tk_widget root = {0}, child = {0};
    wui_tk_widget_init(&root, &OPS, &root_probe);
    wui_tk_widget_init(&child, &OPS, &child_probe);
    child.bounds = wui_tk_rect2i_make(0, 0, 10, 10);
    assert(wui_tk_widget_add_child(&root, &child));

    wui_tk_surface context = {0};
    assert(wui_tk_surface_set_root(&context, &root));
    wui_tk_surface_resize(&context, wui_tk_vec2i_make(10, 10));

    wui_tk_widget_capture_pointer(&child);

    wui_tk_ui_event pointer = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_PRESS,
        .pos = { .x = 500, .y = 500 },
    }, 0u);
    assert(wui_tk_surface_dispatch(&context, &pointer));
    assert(child_probe.pointer_events == 1);
    assert(root_probe.pointer_events == 0);

    wui_tk_widget_release_pointer(wui_tk_surface_captured(&context));
    pointer.data.pointer.pos = wui_tk_vec2i_make(5, 5);
    assert(wui_tk_surface_dispatch(&context, &pointer));
    assert(child_probe.pointer_events == 2);
    assert(root_probe.pointer_events == 0);

    wui_tk_widget_destroy(&root);
    wui_tk_surface_destroy(&context);
}

static void destroy_focused_clears_focus_test(void) {
    focus_probe leaf_probe = {0};
    wui_tk_widget root = {0}, leaf = {0};
    wui_tk_widget_init(&root, NULL, NULL);
    wui_tk_widget_init(&leaf, &OPS, &leaf_probe);
    assert(wui_tk_widget_add_child(&root, &leaf));

    wui_tk_surface context = {0};
    assert(wui_tk_surface_set_root(&context, &root));
    wui_tk_surface_focus(&context, &leaf);
    assert(leaf_probe.focus_in == 1);

    wui_tk_widget_destroy(&leaf);
    assert(leaf_probe.focus_out == 0);
    assert(wui_tk_surface_focused(&context) == NULL);

    wui_tk_ui_event key = wui_tk_ui_event_key((wui_tk_key_event){
        .key = WUI_TK_UI_KEY_ENTER,
    }, 0u);
    assert(!wui_tk_surface_dispatch(&context, &key));
    assert(leaf_probe.key_events == 0);

    wui_tk_widget_destroy(&root);
    wui_tk_surface_destroy(&context);
}

static void destroy_captured_clears_capture_test(void) {
    focus_probe root_probe = {0}, child_probe = {0};
    wui_tk_widget root = {0}, child = {0};
    wui_tk_widget_init(&root, &OPS, &root_probe);
    wui_tk_widget_init(&child, &OPS, &child_probe);
    assert(wui_tk_widget_add_child(&root, &child));

    wui_tk_surface context = {0};
    assert(wui_tk_surface_set_root(&context, &root));
    wui_tk_surface_resize(&context, wui_tk_vec2i_make(10, 10));
    wui_tk_widget_capture_pointer(&child);
    assert(wui_tk_surface_captured(&context) == &child);

    wui_tk_widget_destroy(&child);
    assert(wui_tk_surface_captured(&context) == NULL);

    wui_tk_ui_event pointer = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_PRESS,
        .pos = { .x = 1, .y = 1 },
    }, 0u);
    assert(wui_tk_surface_dispatch(&context, &pointer));
    assert(child_probe.pointer_events == 0);
    assert(root_probe.pointer_events == 1);

    wui_tk_widget_destroy(&root);
    wui_tk_surface_destroy(&context);
}

static void captured_decline_bubbles_without_sibling_fallback_test(void) {
    focus_probe root_probe = { .decline_pointer = true };
    focus_probe child_probe = { .decline_pointer = true };
    focus_probe sib_probe = {0};
    wui_tk_widget root = {0}, child = {0}, sib = {0};
    wui_tk_widget_init(&root, &OPS, &root_probe);
    wui_tk_widget_init(&child, &OPS, &child_probe);
    wui_tk_widget_init(&sib, &OPS, &sib_probe);
    assert(wui_tk_widget_add_child(&root, &child));
    assert(wui_tk_widget_add_child(&root, &sib));

    wui_tk_surface context = {0};
    assert(wui_tk_surface_set_root(&context, &root));
    wui_tk_widget_capture_pointer(&child);

    wui_tk_ui_event pointer = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_PRESS,
        .pos = { .x = 1, .y = 1 },
    }, 0u);
    assert(!wui_tk_surface_dispatch(&context, &pointer));
    assert(child_probe.pointer_events == 1);
    assert(root_probe.pointer_events == 1);
    assert(sib_probe.pointer_events == 0);

    wui_tk_widget_destroy(&root);
    wui_tk_surface_destroy(&context);
}

static void key_bubbles_to_ancestor_test(void) {
    focus_probe root_probe = { .handle_key = true };
    focus_probe leaf_probe = {0};
    focus_probe sib_probe = {0};
    wui_tk_widget root = {0}, leaf = {0}, sib = {0};
    wui_tk_widget_init(&root, &OPS, &root_probe);
    wui_tk_widget_init(&leaf, &OPS, &leaf_probe);
    wui_tk_widget_init(&sib, &OPS, &sib_probe);
    assert(wui_tk_widget_add_child(&root, &leaf));
    assert(wui_tk_widget_add_child(&root, &sib));

    wui_tk_surface context = {0};
    assert(wui_tk_surface_set_root(&context, &root));
    wui_tk_surface_focus(&context, &leaf);
    assert(leaf_probe.focus_in == 1);

    wui_tk_ui_event key = wui_tk_ui_event_key((wui_tk_key_event){
        .key = WUI_TK_UI_KEY_ENTER,
    }, 0u);
    assert(wui_tk_surface_dispatch(&context, &key));
    assert(leaf_probe.key_events == 1);
    assert(root_probe.key_events == 1);
    assert(sib_probe.key_events == 0);

    wui_tk_widget_destroy(&root);
    wui_tk_surface_destroy(&context);
}

static void remove_focused_detaches_subtree_test(void) {
    focus_probe leaf_probe = {0};
    wui_tk_widget root = {0}, mid = {0}, leaf = {0};
    wui_tk_widget_init(&root, NULL, NULL);
    wui_tk_widget_init(&mid, NULL, NULL);
    wui_tk_widget_init(&leaf, &OPS, &leaf_probe);
    assert(wui_tk_widget_add_child(&mid, &leaf));
    assert(wui_tk_widget_add_child(&root, &mid));

    wui_tk_surface context = {0};
    assert(wui_tk_surface_set_root(&context, &root));
    wui_tk_surface_focus(&context, &leaf);
    assert(leaf_probe.focus_in == 1);

    assert(wui_tk_widget_remove_child(&root, &mid));
    assert(leaf_probe.focus_out == 1);
    assert(wui_tk_surface_focused(&context) == NULL);
    assert(wui_tk_widget_surface(&mid) == NULL && wui_tk_widget_surface(&leaf) == NULL);

    wui_tk_widget_destroy(&mid);
    wui_tk_widget_destroy(&root);
    wui_tk_surface_destroy(&context);
}

static void focus_self_refocus_test(void) {
    focus_probe a = {0};
    wui_tk_widget root = {0}, wa = {0};
    wui_tk_widget_init(&root, NULL, NULL);
    wui_tk_widget_init(&wa, &OPS, &a);
    assert(wui_tk_widget_add_child(&root, &wa));

    wui_tk_surface context = {0};
    assert(wui_tk_surface_set_root(&context, &root));

    a.surface = &context;
    a.refocus_self = true;
    wui_tk_surface_focus(&context, &wa);
    assert(a.focus_in == 1);
    assert(wui_tk_surface_focused(&context) == &wa);

    wui_tk_widget_destroy(&root);
    wui_tk_surface_destroy(&context);
}

static void remove_captured_clears_capture_test(void) {
    wui_tk_widget root = {0}, child = {0};
    wui_tk_widget_init(&root, NULL, NULL);
    wui_tk_widget_init(&child, NULL, NULL);
    assert(wui_tk_widget_add_child(&root, &child));

    wui_tk_surface context = {0};
    assert(wui_tk_surface_set_root(&context, &root));
    wui_tk_widget_capture_pointer(&child);
    assert(wui_tk_surface_captured(&context) == &child);

    assert(wui_tk_widget_remove_child(&root, &child));
    assert(wui_tk_surface_captured(&context) == NULL);
    assert(wui_tk_widget_surface(&child) == NULL);

    wui_tk_widget_destroy(&child);
    wui_tk_widget_destroy(&root);
    wui_tk_surface_destroy(&context);
}

static void set_root_replaces_live_root_test(void) {
    focus_probe leaf_probe = {0};
    wui_tk_widget root_a = {0}, root_b = {0}, leaf = {0};
    wui_tk_widget_init(&root_a, NULL, NULL);
    wui_tk_widget_init(&root_b, NULL, NULL);
    wui_tk_widget_init(&leaf, &OPS, &leaf_probe);
    assert(wui_tk_widget_add_child(&root_a, &leaf));

    wui_tk_surface context = {0};
    assert(wui_tk_surface_set_root(&context, &root_a));
    leaf_probe.surface = &context;
    wui_tk_surface_focus(&context, &leaf);
    assert(leaf_probe.focus_in == 1);

    assert(wui_tk_surface_set_root(&context, &root_b));
    assert(leaf_probe.focus_out == 1);
    assert(leaf_probe.focused_on_out == NULL);
    assert(wui_tk_surface_focused(&context) == NULL);
    assert(wui_tk_widget_surface(&root_a) == NULL && wui_tk_widget_surface(&leaf) == NULL);
    assert(wui_tk_widget_surface(&root_b) == &context);
    assert(wui_tk_surface_root(&context) == &root_b);

    wui_tk_widget_destroy(&root_a);
    wui_tk_widget_destroy(&root_b);
    wui_tk_surface_destroy(&context);
}

static void focus_change_in_focus_out_test(void) {
    focus_probe a = {0}, b = {0}, c = {0};
    wui_tk_widget parent = {0}, wa = {0}, wb = {0}, wc = {0};
    wui_tk_widget_init(&parent, NULL, NULL);
    wui_tk_widget_init(&wa, &OPS, &a);
    wui_tk_widget_init(&wb, &OPS, &b);
    wui_tk_widget_init(&wc, &OPS, &c);
    assert(wui_tk_widget_add_child(&parent, &wa));
    assert(wui_tk_widget_add_child(&parent, &wb));
    assert(wui_tk_widget_add_child(&parent, &wc));

    wui_tk_surface context = {0};
    assert(wui_tk_surface_set_root(&context, &parent));
    wui_tk_surface_focus(&context, &wa);
    assert(a.focus_in == 1);

    a.surface = &context;
    a.focus_on_out = &wc;
    wui_tk_surface_focus(&context, &wb);

    assert(a.focus_out == 1);
    assert(wui_tk_surface_focused(&context) == &wc);
    assert(c.focus_in == 1);
    assert(b.focus_in == 0 && b.focus_out == 0);

    wui_tk_widget_destroy(&parent);
    wui_tk_surface_destroy(&context);
}

static bool reveal_on_focus_out(wui_tk_widget *widget, const wui_tk_ui_event *event, void *userdata) {
    (void)widget;
    if (event->kind == WUI_TK_EVENT_FOCUS_OUT) {
        (void)wui_tk_widget_scroll_into_view((wui_tk_widget *)userdata);
    }
    return false;
}

/* A request to scroll a widget into view waits for the next layout. Destroying the widget before
 * that layout has to drop the request, even when a focus handler makes it during the removal. */
static void destroy_drops_pending_reveal_test(void) {
    focus_probe a = {0}, b = {0};
    wui_tk_widget root = {0}, panel = {0}, wa = {0}, wb = {0};
    wui_tk_widget_init(&root, NULL, NULL);
    wui_tk_widget_init(&panel, NULL, NULL);
    wui_tk_widget_init(&wa, &OPS, &a);
    wui_tk_widget_init(&wb, &OPS, &b);
    assert(wui_tk_widget_add_child(&root, &panel));
    assert(wui_tk_widget_add_child(&panel, &wa));
    assert(wui_tk_widget_add_child(&panel, &wb));

    wui_tk_surface context = {0};
    assert(wui_tk_surface_set_root(&context, &root));
    wui_tk_surface_resize(&context, wui_tk_vec2i_make(200, 100));
    wui_tk_surface_prepare(&context);
    wui_tk_surface_focus(&context, &wa);
    wui_tk_surface_prepare(&context);

    wui_tk_widget_invalidate_flags(&panel, WUI_TK_WIDGET_INVALIDATE_LAYOUT);
    wui_tk_widget_set_event_handler(&wa, reveal_on_focus_out, &wb);
    wui_tk_widget_destroy(&panel);
    assert(a.focus_out == 1);
    assert(!context.impl.reveal);
    wui_tk_surface_prepare(&context);

    wui_tk_widget_destroy(&root);
    wui_tk_surface_destroy(&context);
}

static void set_root_in_detach_focus_out_test(void) {
    focus_probe leaf_probe = {0};
    wui_tk_widget root_a = {0}, root_b = {0}, root_x = {0}, leaf = {0};
    wui_tk_widget_init(&root_a, NULL, NULL);
    wui_tk_widget_init(&root_b, NULL, NULL);
    wui_tk_widget_init(&root_x, NULL, NULL);
    wui_tk_widget_init(&leaf, &OPS, &leaf_probe);
    assert(wui_tk_widget_add_child(&root_a, &leaf));

    wui_tk_surface context = {0};
    assert(wui_tk_surface_set_root(&context, &root_a));
    leaf_probe.surface = &context;
    wui_tk_surface_focus(&context, &leaf);
    assert(leaf_probe.focus_in == 1);

    leaf_probe.root_on_out = &root_x;
    assert(wui_tk_surface_set_root(&context, &root_b));

    assert(leaf_probe.focus_out == 1);
    assert(wui_tk_widget_surface(&root_x) == NULL);
    assert(wui_tk_widget_surface(&root_a) == NULL && wui_tk_widget_surface(&leaf) == NULL);
    assert(wui_tk_surface_root(&context) == &root_b && wui_tk_widget_surface(&root_b) == &context);
    assert(wui_tk_surface_focused(&context) == NULL);

    wui_tk_widget_destroy(&root_a);
    wui_tk_widget_destroy(&root_b);
    wui_tk_widget_destroy(&root_x);
    wui_tk_surface_destroy(&context);
}

static void invalid_targets_rejected_test(void) {
    wui_tk_surface a = {0}, b = {0};
    wui_tk_widget root_a = {0}, root_b = {0}, foreign = {0}, dead = {0};
    wui_tk_widget_init(&root_a, NULL, NULL);
    wui_tk_widget_init(&root_b, NULL, NULL);
    wui_tk_widget_init(&foreign, NULL, NULL);
    wui_tk_widget_init(&dead, NULL, NULL);
    assert(wui_tk_widget_add_child(&root_b, &foreign));
    assert(wui_tk_widget_add_child(&root_a, &dead));
    assert(wui_tk_surface_set_root(&a, &root_a));
    assert(wui_tk_surface_set_root(&b, &root_b));

    wui_tk_widget_destroy(&dead);
    wui_tk_surface_focus(&a, &dead);
    assert(wui_tk_surface_focused(&a) == NULL);
    wui_tk_widget_capture_pointer(&dead);
    assert(wui_tk_surface_captured(&a) == NULL);

    wui_tk_surface_focus(&a, &foreign);
    assert(wui_tk_surface_focused(&a) == NULL);
    wui_tk_widget_capture_pointer(&foreign);
    assert(wui_tk_surface_captured(&a) == NULL);

    wui_tk_surface_focus(&a, &root_a);
    assert(wui_tk_surface_focused(&a) == &root_a);
    wui_tk_widget_capture_pointer(&root_a);
    assert(wui_tk_surface_captured(&a) == &root_a);

    wui_tk_widget_destroy(&root_a);
    wui_tk_widget_destroy(&root_b);
    wui_tk_surface_destroy(&b);
    wui_tk_surface_destroy(&a);
}

static void dispatch_key(wui_tk_surface *surface, wui_tk_ui_key key, uint32_t mods) {
    (void)ui_test_key_ex(surface, key, 0u, mods);
}

static bool focus_visible(wui_tk_surface *surface, const wui_tk_widget *widget) {
    wui_tk_surface_prepare(surface);
    return (wui_tk_widget_style_pseudo(widget) & WUI_TK_CSS_PSEUDO_FOCUS_VISIBLE) != 0u;
}

static void focus_visible_follows_input_test(void) {
    focus_probe a = {0}, b = {0};
    wui_tk_widget parent = {0}, wa = {0}, wb = {0};
    wui_tk_widget_init(&parent, NULL, NULL);
    wui_tk_widget_init(&wa, &OPS, &a);
    wui_tk_widget_init(&wb, &OPS, &b);
    wui_tk_widget_set_focusable(&wa, true);
    wui_tk_widget_set_focusable(&wb, true);
    wui_tk_widget_set_fixed_size(&wa, wui_tk_vec2i_make(40, 20));
    wui_tk_widget_set_fixed_size(&wb, wui_tk_vec2i_make(40, 20));
    wui_tk_widget_set_placement(&wb, (wui_tk_placement){
        .kind = WUI_TK_PLACE_AT, .anchor = wui_tk_rect2i_make(0, 40, 0, 0) });
    assert(wui_tk_widget_add_child(&parent, &wa));
    assert(wui_tk_widget_add_child(&parent, &wb));
    wui_tk_surface context = {0};
    assert(wui_tk_surface_set_root(&context, &parent));
    wui_tk_surface_resize(&context, wui_tk_vec2i_make(200, 100));
    wui_tk_surface_prepare(&context);

    dispatch_key(&context, WUI_TK_UI_KEY_TAB, 0u);
    assert(wui_tk_surface_focused(&context) == &wa);
    assert(focus_visible(&context, &wa));

    wui_tk_ui_event press = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_PRESS, .pos = wui_tk_rect2i_center(wa.bounds) }, 0);
    (void)wui_tk_surface_dispatch(&context, &press);
    assert(wui_tk_surface_focused(&context) == &wa);
    assert(!focus_visible(&context, &wa));
    assert((wui_tk_widget_style_pseudo(&wa) & WUI_TK_CSS_PSEUDO_FOCUS) != 0u);

    dispatch_key(&context, WUI_TK_UI_KEY_CHAR, WUI_TK_UI_MOD_CTRL);
    assert(!focus_visible(&context, &wa));
    dispatch_key(&context, WUI_TK_UI_KEY_LSHIFT, WUI_TK_UI_MOD_SHIFT);
    assert(!focus_visible(&context, &wa));

    (void)wui_tk_surface_take_frame_request(&context);
    dispatch_key(&context, WUI_TK_UI_KEY_DOWN, 0u);
    assert(wui_tk_surface_frame_pending(&context));
    assert(focus_visible(&context, &wa));

    wui_tk_surface_focus(&context, &wb);
    assert(focus_visible(&context, &wb));
    assert((wui_tk_widget_style_pseudo(&wa) & WUI_TK_CSS_PSEUDO_FOCUS_VISIBLE) == 0u);

    wui_tk_widget_destroy(&parent);
    wui_tk_surface_destroy(&context);
}

int main(void) {
    targeted_focus_test();
    focus_visible_follows_input_test();
    focus_cycle_test();
    tab_focus_requests_frame_test();
    focus_cycle_none_focusable_test();
    capture_routes_to_target_test();
    destroy_focused_clears_focus_test();
    destroy_captured_clears_capture_test();
    captured_decline_bubbles_without_sibling_fallback_test();
    key_bubbles_to_ancestor_test();
    remove_focused_detaches_subtree_test();
    focus_self_refocus_test();
    remove_captured_clears_capture_test();
    set_root_replaces_live_root_test();
    focus_change_in_focus_out_test();
    destroy_drops_pending_reveal_test();
    set_root_in_detach_focus_out_test();
    invalid_targets_rejected_test();
    wui_tk_ui_shutdown();
    return 0;
}
