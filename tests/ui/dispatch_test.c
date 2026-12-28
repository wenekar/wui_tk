#include "../../src/ui/widgets_internal.h"

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "ui_test_helpers.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

typedef struct dispatch_probe {
    int keys, texts, shortcuts, drops, captures, ime_texts;
    int focus_in, focus_out, leave, motions;
    bool handle_key;
    bool keep_text;
    bool invalidate_key;
    bool handle_capture;
    bool handle_other;
    int32_t shortcut_action;
    wui_tk_edit_command shortcut_edit;
    uint64_t ime_revision;
    int32_t ime_begin, ime_end;
    wui_tk_widget widget;
} dispatch_probe;

static bool probe_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    dispatch_probe *p = (dispatch_probe *)widget->userdata;
    switch (event->kind) {
    case WUI_TK_EVENT_KEY:
        p->keys++;
        if (p->keep_text) {
            wui_tk_surface_keep_key_text(wui_tk_widget_surface(widget));
        }
        if (p->invalidate_key) {
            wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
        }
        return p->handle_key;
    case WUI_TK_EVENT_TEXT:
        p->texts++;
        return p->handle_other;
    case WUI_TK_EVENT_SHORTCUT:
        p->shortcuts++;
        p->shortcut_action = event->data.shortcut.action;
        p->shortcut_edit = (wui_tk_edit_command)event->data.shortcut.edit;
        return p->handle_other;
    case WUI_TK_EVENT_DROP_FILES:
        p->drops++;
        return p->handle_other;
    case WUI_TK_EVENT_COMPOSITION:
    case WUI_TK_EVENT_TEXT_EDIT:
        p->ime_texts++;
        p->ime_revision = event->data.ime.revision;
        p->ime_begin = event->data.ime.begin;
        p->ime_end = event->data.ime.end;
        return p->handle_other;
    case WUI_TK_EVENT_POINTER:
        if (event->data.pointer.kind == WUI_TK_POINTER_LEAVE) {
            p->leave++;
        }
        if (event->data.pointer.kind == WUI_TK_POINTER_MOTION) {
            p->motions++;
        }
        return p->handle_other;
    default:
        return false;
    }
}

static bool probe_handler(
    wui_tk_widget *widget,
    const wui_tk_ui_event *event,
    void *userdata) {
    dispatch_probe *p = (dispatch_probe *)userdata;
    (void)widget;
    switch (event->kind) {
    case WUI_TK_EVENT_FOCUS_IN:
        p->focus_in++;
        return false;
    case WUI_TK_EVENT_FOCUS_OUT:
        p->focus_out++;
        return false;
    case WUI_TK_EVENT_POINTER:
        if (event->data.pointer.kind == WUI_TK_POINTER_LEAVE) {
            p->leave++;
        }
        return false;
    case WUI_TK_EVENT_CAPTURE_LOST:
        p->captures++;
        return false;
    default:
        return false;
    }
}

static bool probe_capture(
    wui_tk_widget *widget,
    const wui_tk_ui_event *event,
    void *userdata) {
    dispatch_probe *p = (dispatch_probe *)userdata;
    (void)widget;
    if (event->kind != WUI_TK_EVENT_KEY) {
        return false;
    }
    p->captures++;
    return p->handle_capture;
}

static const wui_tk_widget_ops PROBE_OPS = {
    .name = "probe",
    .event_px = probe_event,
};

static const wui_tk_widget_ops HANDLER_ONLY_OPS = {
    .name = "handler-only",
};

static void probe_init(dispatch_probe *p) {
    *p = (dispatch_probe){0};
    wui_tk_widget_init(&p->widget, &PROBE_OPS, p);
}

static void set_root_200x100(wui_tk_surface *s, wui_tk_widget *root) {
    assert(wui_tk_surface_set_root(s, root));
    wui_tk_surface_resize(s, wui_tk_vec2i_make(200, 100));
}

static void key_press(wui_tk_surface *s) {
    (void)ui_test_key_ex(s, WUI_TK_UI_KEY_CHAR, 'k', 0u);
}

static void default_focus_test(void) {
    dispatch_probe root, child;
    probe_init(&root);
    probe_init(&child);
    root.handle_key = true;
    child.handle_key = true;
    assert(wui_tk_widget_add_child(&root.widget, &child.widget));

    wui_tk_surface s = {0};
    set_root_200x100(&s, &root.widget);
    wui_tk_surface_prepare(&s);
    assert(!wui_tk_surface_focused(&s));

    wui_tk_surface_set_default_focus(&s, &child.widget);
    key_press(&s);
    assert(child.keys == 1 && root.keys == 0);

    wui_tk_surface_set_default_focus(&s, NULL);
    key_press(&s);
    assert(child.keys == 1 && root.keys == 1);

    wui_tk_surface_set_default_focus(&s, &child.widget);
    wui_tk_widget_set_hidden(&child.widget, true);
    key_press(&s);
    assert(child.keys == 1 && root.keys == 2);

    wui_tk_surface_destroy(&s);
    wui_tk_widget_destroy(&root.widget);
}

static void focus_beats_default_test(void) {
    dispatch_probe root, first, second;
    probe_init(&root);
    probe_init(&first);
    probe_init(&second);
    first.handle_key = true;
    second.handle_key = true;
    assert(wui_tk_widget_add_child(&root.widget, &first.widget));
    assert(wui_tk_widget_add_child(&root.widget, &second.widget));

    wui_tk_surface s = {0};
    set_root_200x100(&s, &root.widget);
    wui_tk_surface_set_default_focus(&s, &first.widget);
    wui_tk_surface_focus(&s, &second.widget);
    key_press(&s);
    assert(second.keys == 1 && first.keys == 0);

    wui_tk_surface_destroy(&s);
    wui_tk_widget_destroy(&root.widget);
}

static void capture_before_label_test(void) {
    dispatch_probe root;
    probe_init(&root);
    wui_tk_label label = {0};
    wui_tk_label_init(&label);
    wui_tk_label_set_text(&label, "Hello");
    wui_tk_label_set_selectable(&label, true);
    assert(wui_tk_widget_add_child(&root.widget, wui_tk_label_widget(&label)));

    wui_tk_surface s = {0};
    set_root_200x100(&s, &root.widget);
    wui_tk_surface_prepare(&s);
    wui_tk_surface_focus(&s, wui_tk_label_widget(&label));

    wui_tk_ui_event select_all = wui_tk_ui_event_key((wui_tk_key_event){
        .key = WUI_TK_UI_KEY_CHAR,
        .text = 'a',
        .mods = WUI_TK_UI_MOD_CTRL,
        .edit_command = (uint32_t)wui_tk_edit_command_for_key(
            WUI_TK_UI_KEY_CHAR, 'a', WUI_TK_UI_MOD_CTRL, WUI_TK_EDIT_BINDINGS_DEFAULT),
    }, 0u);
    wui_tk_widget_set_key_capture(&root.widget, probe_capture, &root);
    root.handle_capture = true;
    assert(wui_tk_surface_dispatch(&s, &select_all));
    size_t lo = 0u, hi = 0u;
    assert(root.captures == 1);
    assert(!wui_tk_label_selection(&label, &lo, &hi));

    root.handle_capture = false;
    assert(wui_tk_surface_dispatch(&s, &select_all));
    assert(root.captures == 2);
    assert(wui_tk_label_selection(&label, &lo, &hi) && lo == 0u && hi == 5u);

    wui_tk_surface_destroy(&s);
    wui_tk_widget_destroy(&root.widget);
}

static void capture_starts_at_modal_test(void) {
    dispatch_probe root, modal, child;
    probe_init(&root);
    probe_init(&modal);
    probe_init(&child);
    child.handle_key = true;
    root.handle_capture = true;
    assert(wui_tk_widget_add_child(&root.widget, &modal.widget));
    assert(wui_tk_widget_add_child(&modal.widget, &child.widget));
    wui_tk_widget_set_focusable(&child.widget, true);
    wui_tk_widget_set_key_capture(&root.widget, probe_capture, &root);
    wui_tk_widget_set_modal(&modal.widget, true);

    wui_tk_surface s = {0};
    set_root_200x100(&s, &root.widget);
    wui_tk_surface_prepare(&s);
    assert(wui_tk_surface_has_modal(&s));

    key_press(&s);
    assert(root.captures == 0);
    assert(child.keys == 1);

    wui_tk_surface_destroy(&s);
    wui_tk_widget_destroy(&root.widget);
}

static void shortcut_bubbles_test(void) {
    dispatch_probe root, leaf;
    probe_init(&root);
    probe_init(&leaf);
    assert(wui_tk_widget_add_child(&root.widget, &leaf.widget));
    root.handle_other = true;

    wui_tk_surface s = {0};
    set_root_200x100(&s, &root.widget);
    wui_tk_surface_focus(&s, &leaf.widget);

    wui_tk_ui_event copy = wui_tk_ui_event_shortcut(42, WUI_TK_EDIT_COPY, 0u);
    assert(wui_tk_surface_dispatch(&s, &copy));
    assert(leaf.shortcuts == 1 && root.shortcuts == 1);
    assert(root.shortcut_action == 42 && root.shortcut_edit == WUI_TK_EDIT_COPY);

    const char uris[] = "file:///tmp/a.txt";
    wui_tk_ui_event drop = wui_tk_ui_event_drop_files(uris, sizeof(uris) - 1u, 0u);
    assert(wui_tk_surface_dispatch(&s, &drop));
    assert(leaf.drops == 1 && root.drops == 1);

    wui_tk_surface_destroy(&s);
    wui_tk_widget_destroy(&root.widget);
}

static void keep_key_text_test(void) {
    dispatch_probe root;
    probe_init(&root);
    root.handle_key = true;
    root.keep_text = true;

    wui_tk_surface s = {0};
    set_root_200x100(&s, &root.widget);
    wui_tk_ui_event key = wui_tk_ui_event_key((wui_tk_key_event){
        .key = WUI_TK_UI_KEY_CHAR, .text = 'k', .text_deferred = true,
    }, 0u);
    assert(wui_tk_surface_dispatch(&s, &key));
    assert(wui_tk_surface_key_text_kept(&s));

    root.keep_text = false;
    assert(wui_tk_surface_dispatch(&s, &key));
    assert(!wui_tk_surface_key_text_kept(&s));

    wui_tk_surface_destroy(&s);
    wui_tk_widget_destroy(&root.widget);
}

static void frame_requests_test(void) {
    dispatch_probe root;
    probe_init(&root);
    root.handle_key = true;
    root.handle_other = true;

    wui_tk_surface s = {0};
    set_root_200x100(&s, &root.widget);
    wui_tk_surface_prepare(&s);

    wui_tk_surface_take_frame_request(&s);
    key_press(&s);
    assert(root.keys == 1 && !wui_tk_surface_frame_pending(&s));

    root.invalidate_key = true;
    key_press(&s);
    assert(wui_tk_surface_frame_pending(&s));
    wui_tk_surface_take_frame_request(&s);
    root.invalidate_key = false;

    wui_tk_ui_event press = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_PRESS, .pos = { .x = 10, .y = 10 },
    }, 0u);
    assert(wui_tk_surface_dispatch(&s, &press));
    assert(wui_tk_surface_frame_pending(&s));

    wui_tk_surface_destroy(&s);
    wui_tk_widget_destroy(&root.widget);
}

static void hover_leave_goes_to_one_widget_test(void) {
    wui_tk_box root = {0};
    dispatch_probe first, second;
    wui_tk_box_init(&root);
    probe_init(&first);
    probe_init(&second);
    wui_tk_widget_set_fixed_size(&first.widget, wui_tk_vec2i_make(20, 20));
    wui_tk_widget_set_fixed_size(&second.widget, wui_tk_vec2i_make(20, 20));
    assert(wui_tk_widget_add_child(&root.widget, &first.widget));
    assert(wui_tk_widget_add_child(&root.widget, &second.widget));
    dispatch_probe parent = {0};
    wui_tk_widget_set_event_handler(&root.widget, probe_handler, &parent);

    wui_tk_surface s = {0};
    set_root_200x100(&s, &root.widget);
    wui_tk_surface_prepare(&s);
    assert(first.widget.bounds.x == 0 && second.widget.bounds.x == 20);

    wui_tk_ui_event motion = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_MOTION, .pos = { .x = 5, .y = 5 },
    }, 0u);
    assert(!wui_tk_surface_dispatch(&s, &motion));
    assert(first.motions == 1 && second.motions == 0);

    motion.data.pointer.pos = wui_tk_vec2i_make(25, 5);
    assert(!wui_tk_surface_dispatch(&s, &motion));
    assert(first.leave == 1 && second.leave == 0);
    assert(parent.leave == 0);

    wui_tk_surface_destroy(&s);
    wui_tk_widget_destroy(&root.widget);
}

static void handler_gets_focus_and_capture_events_test(void) {
    wui_tk_box root = {0};
    dispatch_probe first = {0}, second = {0};
    wui_tk_box_init(&root);
    wui_tk_widget_init(&first.widget, &HANDLER_ONLY_OPS, &first);
    wui_tk_widget_init(&second.widget, &HANDLER_ONLY_OPS, &second);
    wui_tk_widget_set_event_handler(&first.widget, probe_handler, &first);
    wui_tk_widget_set_event_handler(&second.widget, probe_handler, &second);
    assert(wui_tk_widget_add_child(&root.widget, &first.widget));
    assert(wui_tk_widget_add_child(&root.widget, &second.widget));

    wui_tk_surface s = {0};
    set_root_200x100(&s, &root.widget);
    wui_tk_surface_prepare(&s);
    wui_tk_surface_focus(&s, &first.widget);
    assert(first.focus_in == 1 && first.focus_out == 0);

    wui_tk_surface_focus(&s, &second.widget);
    assert(first.focus_out == 1 && second.focus_in == 1);

    wui_tk_widget_capture_pointer(&second.widget);
    wui_tk_surface_cancel_capture(&s);
    assert(second.captures == 1);

    wui_tk_surface_destroy(&s);
    wui_tk_widget_destroy(&root.widget);
}

static void ime_events_go_to_focused_widget_test(void) {
    dispatch_probe root, child;
    probe_init(&root);
    probe_init(&child);
    child.handle_key = true;
    child.handle_other = true;
    assert(wui_tk_widget_add_child(&root.widget, &child.widget));

    wui_tk_surface s = {0};
    set_root_200x100(&s, &root.widget);
    wui_tk_surface_prepare(&s);
    wui_tk_surface_focus(&s, &child.widget);

    wui_tk_ime_text_event preedit = {
        .data = "ab", .len = 2u, .begin = 1, .end = 2, .revision = 7u,
    };
    wui_tk_ui_event composition = wui_tk_ui_event_composition(&preedit, 0u);
    assert(wui_tk_surface_dispatch(&s, &composition));
    wui_tk_ui_event edit = wui_tk_ui_event_text_edit(&preedit, 0u);
    assert(wui_tk_surface_dispatch(&s, &edit));
    assert(child.ime_texts == 2);
    assert(child.ime_revision == 7u);
    assert(child.ime_begin == 1 && child.ime_end == 2);
    assert(root.ime_texts == 0);

    wui_tk_surface_destroy(&s);
    wui_tk_widget_destroy(&root.widget);
}

typedef struct closing_widget {
    wui_tk_widget widget;
    wui_tk_retired_storage storage;
    bool released;
} closing_widget;

static void release_storage(wui_tk_retired_storage *storage) {
    closing_widget *owner = WUI_TK_CONTAINER_OF(storage, closing_widget, storage);
    assert(wui_tk_widget_is_destroyed(&owner->widget));
    assert(!owner->released);
    owner->released = true;
}

static bool close_during_event(wui_tk_widget *widget, const wui_tk_ui_event *event, void *userdata) {
    closing_widget *owner = userdata;
    if (event->kind != WUI_TK_EVENT_TEXT) return false;
    wui_tk_widget_destroy(widget);
    wui_tk_widget_storage_retire(&owner->storage);
    assert(!owner->released);
    return true;
}

static void caller_storage_test(void) {
    closing_widget owner = { .storage.release = release_storage };
    wui_tk_widget_init(&owner.widget, NULL, NULL);
    wui_tk_widget_set_event_handler(&owner.widget, close_during_event, &owner);
    wui_tk_ui_event event = wui_tk_ui_event_text("x", 1u, 0u);
    assert(wui_tk_widget_event(&owner.widget, &event));
    assert(owner.released);

    closing_widget idle = { .storage.release = release_storage };
    wui_tk_widget_init(&idle.widget, NULL, NULL);
    wui_tk_widget_destroy(&idle.widget);
    wui_tk_widget_storage_retire(&idle.storage);
    assert(idle.released);
}

int main(void) {
    caller_storage_test();
    ime_events_go_to_focused_widget_test();
    default_focus_test();
    focus_beats_default_test();
    capture_before_label_test();
    capture_starts_at_modal_test();
    shortcut_bubbles_test();
    keep_key_text_test();
    frame_requests_test();
    hover_leave_goes_to_one_widget_test();
    handler_gets_focus_and_capture_events_test();
    wui_tk_ui_shutdown();
    puts("PASS: IME text, default focus, shortcut events, key capture, hover leave, and handlers");
    return 0;
}
