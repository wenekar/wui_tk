#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <yasl/yasl.h>
#include "wui_tk/host_yasl.h"
#include "wui_tk/host_yasl_testing.h"
#include "wui_tk/input.h"
#include "wui_tk/view.h"

/*
 * - A requested paste targets the widget focused when the request began.
 * - Only a drop release goes to the drop target, and the drop location on the
 *   window surface gives it.
 * - A drop release goes to the widget at its drop location, and it bubbles up
 *   from there. It never falls back to the focused widget. When no widget on
 *   that path takes it, nothing takes it. This applies to text, file, and
 *   typed drops.
 * - Every release ends the drag.
 * - A text drop follows the same rule as a file drop. The focus and the
 *   default focus do not limit it.
 * - While a modal is open, a release outside the modal reaches nothing. A
 *   release on the modal bubbles up to the modal at most. A part of the
 *   modal outside its bounds takes a drop like the rest of the modal.
 *
 * The file drop case uses the order of a real backend: the drag enters, the
 * LEAVE comes, and then the release lands.
 */

struct probe {
    wui_tk_widget widget;
    int enter;
    int leave;
    int drop;
    wui_tk_vec2i drop_pos;
    /* The widget declines every drop release. */
    bool decline;
    /* The widget declines every drag ENTER, OVER, and LEAVE. */
    bool decline_drag;
};

static wui_tk_yasl_host host;

static bool probe_event(wui_tk_widget *widget, const wui_tk_ui_event *event);

static const wui_tk_widget_ops PROBE_OPS = {
    .name = "drop-route-probe",
    .event_px = probe_event,
};

static bool probe_event(wui_tk_widget *widget, const wui_tk_ui_event *event)
{
    struct probe *p = widget->userdata;
    if (event->kind == WUI_TK_EVENT_DRAG_ENTER || event->kind == WUI_TK_EVENT_DRAG_OVER) {
        p->enter++;
    }
    if (event->kind == WUI_TK_EVENT_DRAG_LEAVE) {
        p->leave++;
    }
    if (event->kind == WUI_TK_EVENT_DROP) {
        p->drop++;
        p->drop_pos = event->data.drag.pos;
    }
    if (event->kind == WUI_TK_EVENT_DROP_FILES || event->kind == WUI_TK_EVENT_PASTE) {
        p->drop++;
    }
    if (p->decline && (event->kind == WUI_TK_EVENT_DROP ||
                       event->kind == WUI_TK_EVENT_DROP_FILES ||
                       event->kind == WUI_TK_EVENT_PASTE)) {
        return false;
    }
    if (p->decline_drag && (event->kind == WUI_TK_EVENT_DRAG_ENTER ||
                            event->kind == WUI_TK_EVENT_DRAG_OVER ||
                            event->kind == WUI_TK_EVENT_DRAG_LEAVE)) {
        return false;
    }
    /* The widget accepts the drop and the drag events, so it is the receiver
     * of the drag. */
    return true;
}

struct fixture {
    wui_tk_widget root;
    struct probe pane;
    struct probe mark;
    wui_tk_yasl_window *window;
};

/* Places `p` at `r` in the frame of its parent. */
static void probe_place(struct probe *p, wui_tk_rect2i r)
{
    *p = (struct probe){0};
    wui_tk_widget_init(&p->widget, &PROBE_OPS, p);
    wui_tk_widget_set_fixed_size(&p->widget, wui_tk_rect2i_size(r));
    wui_tk_widget_set_placement(&p->widget, (wui_tk_placement){
        .kind = WUI_TK_PLACE_AT,
        .anchor = { .x = r.x, .y = r.y },
    });
}

/* Opens a window that shows `root`. */
static wui_tk_yasl_window *open_tree(wui_tk_widget *root)
{
    /* The host borrows the config, so it must outlive the host. */
    static const wui_tk_yasl_config config = { .size = { .x = 320, .y = 200 } };
    wui_tk_yasl_host_init(&host, NULL, &config, NULL);
    wui_tk_yasl_window *w = wui_tk_yasl_window_create(&host, &(wui_tk_yasl_open_spec){0});
    assert(w);
    assert(wui_tk_yasl_ui_mount(w, &(wui_tk_yasl_ui_spec){ .root = root }));
    /* A window with no native surface gets no relayout, so the test sizes the
     * screen itself. */
    wui_tk_surface_resize(
        wui_tk_yasl_ui_key_surface(w), (wui_tk_vec2i){ .x = 320, .y = 200 });
    wui_tk_surface_prepare(wui_tk_yasl_ui_key_surface(w));
    return w;
}

static void close_tree(wui_tk_yasl_window *w)
{
    wui_tk_yasl_window_destroy(w);
    wui_tk_yasl_host_test_cleanup(&host);
}

static void show(struct fixture *f)
{
    *f = (struct fixture){0};
    wui_tk_widget_init(&f->root, NULL, NULL);
    /* The pane owns the top half of the window, and the mark the bottom. */
    probe_place(&f->pane, (wui_tk_rect2i){ .width = 320, .height = 100 });
    probe_place(&f->mark, (wui_tk_rect2i){ .y = 100, .width = 320, .height = 100 });
    wui_tk_widget_set_focusable(&f->pane.widget, true);
    assert(wui_tk_widget_add_child(&f->root, &f->pane.widget));
    assert(wui_tk_widget_add_child(&f->root, &f->mark.widget));
    f->window = open_tree(&f->root);
}

static void teardown(struct fixture *f)
{
    close_tree(f->window);
    wui_tk_widget_destroy(&f->root);
}

static void drag(
    struct fixture *f,
    wui_tk_input_kind kind,
    const char *mime,
    wui_tk_vec2i pos)
{
    wui_tk_input_event ev = {
        .kind = kind,
        .drop_type = { .mime = (char *)mime, .pos = pos },
    };
    wui_tk_yasl_ui_test_route(f->window, &ev);
}

static void leave(struct fixture *f, wui_tk_vec2i pos)
{
    wui_tk_input_event ev = {
        .kind = WUI_TK_INPUT_KIND_DRAG,
        .drop_type = { .mime = (char *)"", .pos = pos, .leave = true },
    };
    wui_tk_yasl_ui_test_route(f->window, &ev);
}

static void drop(struct fixture *f, const char *mime, wui_tk_vec2i pos)
{
    wui_tk_input_event ev = {
        .kind = WUI_TK_INPUT_KIND_DROP,
        .drop_type = {
            .mime = (char *)mime,
            .data = (char *)"x",
            .len = 1,
            .pos = pos,
        },
    };
    wui_tk_yasl_ui_test_route(f->window, &ev);
}

/* A text drag over a widget outside the focus draws the mark there, and the
 * drop goes to that widget. The focused pane gets nothing. */
static void text_drag_marks_the_widget_at_its_position_test(void)
{
    struct fixture f;
    show(&f);
    wui_tk_surface_focus(wui_tk_yasl_ui_key_surface(f.window), &f.pane.widget);
    wui_tk_vec2i over_mark = { .x = 40, .y = 150 };
    drag(&f, WUI_TK_INPUT_KIND_DRAG, "text/plain;charset=utf-8", over_mark);
    assert(f.mark.enter == 1);
    assert(f.pane.enter == 0);
    drop(&f, "text/plain;charset=utf-8", over_mark);
    assert(f.mark.drop == 1);
    assert(f.pane.drop == 0);
    teardown(&f);
}

/* A drag of a type that lands at its position draws the mark there, and the
 * drop goes to the widget that drew it. */
static void position_drop_goes_to_the_marked_widget_test(void)
{
    struct fixture f;
    show(&f);
    wui_tk_surface_focus(wui_tk_yasl_ui_key_surface(f.window), &f.pane.widget);
    wui_tk_vec2i over_mark = { .x = 40, .y = 150 };
    drag(&f, WUI_TK_INPUT_KIND_DRAG, "image/png", over_mark);
    assert(f.mark.enter == 1);
    assert(f.pane.enter == 0);
    drop(&f, "image/png", over_mark);
    assert(f.mark.drop == 1);
    assert(f.mark.drop_pos.x == over_mark.x &&
           f.mark.drop_pos.y == over_mark.y);
    teardown(&f);
}

/* A file drop goes to the widget at its drop location, also after the LEAVE
 * that Wayland and X11 send before the release. */
static void file_drop_goes_to_the_marked_widget_test(void)
{
    struct fixture f;
    show(&f);
    wui_tk_surface_focus(wui_tk_yasl_ui_key_surface(f.window), &f.pane.widget);
    wui_tk_vec2i over_mark = { .x = 40, .y = 150 };
    drag(&f, WUI_TK_INPUT_KIND_DRAG, "text/uri-list", over_mark);
    assert(f.mark.enter == 1);
    leave(&f, over_mark);
    assert(f.mark.leave == 1);
    wui_tk_input_event ev = {
        .kind = WUI_TK_INPUT_KIND_DROP_FILES,
        .drop = {
            .data = (char *)"file:///tmp/a\r\n",
            .len = 17,
            .pos = over_mark,
            .dropped = true,
        },
    };
    wui_tk_yasl_ui_test_route(f.window, &ev);
    assert(f.mark.drop == 1);
    teardown(&f);
}

/* A text drag over the focused widget draws its mark, because that widget
 * takes the drop. */
static void text_drag_marks_the_focused_widget_test(void)
{
    struct fixture f;
    show(&f);
    wui_tk_surface_focus(wui_tk_yasl_ui_key_surface(f.window), &f.pane.widget);
    wui_tk_vec2i over_pane = { .x = 40, .y = 20 };
    drag(&f, WUI_TK_INPUT_KIND_DRAG, "text/plain", over_pane);
    assert(f.pane.enter == 1);
    assert(f.mark.enter == 0);
    teardown(&f);
}

/* A release ends the drag. The widget that the drag was over gets one LEAVE,
 * and the surface holds no drop target. */
static void release_ends_the_drag_test(void)
{
    struct fixture f;
    show(&f);
    wui_tk_surface_focus(wui_tk_yasl_ui_key_surface(f.window), &f.pane.widget);
    wui_tk_vec2i over_mark = { .x = 40, .y = 150 };
    drag(&f, WUI_TK_INPUT_KIND_DRAG, "image/png", over_mark);
    assert(f.mark.enter == 1);
    drop(&f, "image/png", over_mark);
    assert(f.mark.drop == 1);
    assert(f.mark.leave == 1);
    assert(!wui_tk_surface_drag_target(wui_tk_yasl_ui_key_surface(f.window)));
    teardown(&f);
}

static void release_files(struct fixture *f, wui_tk_vec2i pos)
{
    wui_tk_input_event ev = {
        .kind = WUI_TK_INPUT_KIND_DROP_FILES,
        .drop = {
            .data = (char *)"file:///tmp/a\r\n",
            .len = 15,
            .pos = pos,
            .dropped = true,
        },
    };
    wui_tk_yasl_ui_test_route(f->window, &ev);
}

static void release_text(struct fixture *f, wui_tk_vec2i pos)
{
    wui_tk_input_event ev = {
        .kind = WUI_TK_INPUT_KIND_PASTE,
        .paste = {
            .data = (char *)"x",
            .len = 1,
            .pos = pos,
            .dropped = true,
        },
    };
    wui_tk_yasl_ui_test_route(f->window, &ev);
}

/* The widget at the drop location declines the file drop. No other widget
 * sees it, and the focused widget is no fallback. */
static void declined_release_reaches_no_other_widget_test(void)
{
    struct fixture f;
    show(&f);
    wui_tk_surface_focus(wui_tk_yasl_ui_key_surface(f.window), &f.pane.widget);
    f.mark.decline = true;
    wui_tk_vec2i over_mark = { .x = 40, .y = 150 };
    drag(&f, WUI_TK_INPUT_KIND_DRAG, "text/uri-list", over_mark);
    release_files(&f, over_mark);
    assert(f.mark.drop == 1);
    assert(f.pane.drop == 0);
    /* The release still ends the drag. */
    assert(f.mark.leave == 1);
    assert(!wui_tk_surface_drag_target(wui_tk_yasl_ui_key_surface(f.window)));
    teardown(&f);
}

/* A text drop outside the focused subtree goes to the widget at its drop
 * location. */
static void text_release_outside_the_focus_reaches_the_widget_there_test(void)
{
    struct fixture f;
    show(&f);
    wui_tk_surface_focus(wui_tk_yasl_ui_key_surface(f.window), &f.pane.widget);
    wui_tk_vec2i over_mark = { .x = 40, .y = 150 };
    release_text(&f, over_mark);
    assert(f.mark.drop == 1);
    assert(f.pane.drop == 0);
    teardown(&f);
}

/* A text drop on the focused widget reaches it. */
static void text_release_on_the_focus_reaches_it_test(void)
{
    struct fixture f;
    show(&f);
    wui_tk_surface_focus(wui_tk_yasl_ui_key_surface(f.window), &f.pane.widget);
    release_text(&f, (wui_tk_vec2i){ .x = 40, .y = 20 });
    assert(f.pane.drop == 1);
    assert(f.mark.drop == 0);
    teardown(&f);
}

/* Nothing has the focus, and the pane is the default focus. A text drop on
 * each widget reaches that widget. */
static void text_release_ignores_the_default_focus_test(void)
{
    struct fixture f;
    show(&f);
    wui_tk_surface_set_default_focus(
        wui_tk_yasl_ui_key_surface(f.window), &f.pane.widget);
    release_text(&f, (wui_tk_vec2i){ .x = 40, .y = 20 });
    assert(f.pane.drop == 1);
    release_text(&f, (wui_tk_vec2i){ .x = 40, .y = 150 });
    assert(f.pane.drop == 1);
    assert(f.mark.drop == 1);
    teardown(&f);
}

/* Opens a modal dialog over the pane, at x 200..299 and y 20..69. */
static void open_dialog(struct fixture *f, struct probe *dialog)
{
    probe_place(dialog, (wui_tk_rect2i){ .x = 200, .y = 20, .width = 100, .height = 50 });
    wui_tk_widget_set_modal(&dialog->widget, true);
    assert(wui_tk_widget_add_child(&f->root, &dialog->widget));
    wui_tk_surface_prepare(wui_tk_yasl_ui_key_surface(f->window));
    assert(wui_tk_surface_has_modal(wui_tk_yasl_ui_key_surface(f->window)));
}

/* A modal is open. A text drop or a file drop on the modal reaches it. A
 * drop outside the modal reaches nothing: not the modal, and not the widget
 * under the point. */
static void release_outside_a_modal_reaches_nothing_test(void)
{
    struct fixture f;
    show(&f);
    struct probe dialog;
    open_dialog(&f, &dialog);
    wui_tk_vec2i on_dialog = { .x = 250, .y = 40 };
    wui_tk_vec2i off_dialog = { .x = 40, .y = 150 };
    release_text(&f, on_dialog);
    release_files(&f, on_dialog);
    assert(dialog.drop == 2);
    drag(&f, WUI_TK_INPUT_KIND_DRAG, "text/uri-list", off_dialog);
    assert(dialog.enter == 0 && f.mark.enter == 0);
    release_text(&f, off_dialog);
    release_files(&f, off_dialog);
    drop(&f, "image/png", off_dialog);
    assert(dialog.drop == 2);
    assert(f.mark.drop == 0 && f.pane.drop == 0);
    wui_tk_widget_destroy(&dialog.widget);
    teardown(&f);
}

static void route(wui_tk_yasl_window *w, wui_tk_input_event ev)
{
    wui_tk_yasl_ui_test_route(w, &ev);
}

/* Sends a text, a file, and a typed release at `pos`. */
static void release_all(wui_tk_yasl_window *w, wui_tk_vec2i pos)
{
    route(w, (wui_tk_input_event){
        .kind = WUI_TK_INPUT_KIND_PASTE,
        .paste = { .data = (char *)"x", .len = 1, .pos = pos, .dropped = true },
    });
    route(w, (wui_tk_input_event){
        .kind = WUI_TK_INPUT_KIND_DROP_FILES,
        .drop = { .data = (char *)"file:///tmp/a\r\n", .len = 15, .pos = pos, .dropped = true },
    });
    route(w, (wui_tk_input_event){
        .kind = WUI_TK_INPUT_KIND_DROP,
        .drop_type = { .mime = (char *)"image/png", .data = (char *)"x", .len = 1, .pos = pos },
    });
}

/* The modal is a child of a panel that covers the window. The modal declines
 * every drag event and every drop. Nothing bubbles past the modal to the
 * panel, and a drop outside the modal reaches nothing. */
static void declined_drop_stops_at_the_modal_test(void)
{
    wui_tk_widget root;
    struct probe panel, modal;
    wui_tk_widget_init(&root, NULL, NULL);
    probe_place(&panel, (wui_tk_rect2i){ .width = 320, .height = 200 });
    probe_place(&modal, (wui_tk_rect2i){ .x = 100, .y = 50, .width = 100, .height = 50 });
    assert(wui_tk_widget_add_child(&root, &panel.widget));
    assert(wui_tk_widget_add_child(&panel.widget, &modal.widget));
    wui_tk_widget_set_modal(&modal.widget, true);
    wui_tk_yasl_window *w = open_tree(&root);
    modal.decline = true;
    modal.decline_drag = true;
    wui_tk_vec2i on_modal = { .x = 150, .y = 70 };
    wui_tk_vec2i off_modal = { .x = 20, .y = 20 };

    route(w, (wui_tk_input_event){
        .kind = WUI_TK_INPUT_KIND_DRAG,
        .drop_type = { .mime = (char *)"image/png", .pos = on_modal },
    });
    route(w, (wui_tk_input_event){
        .kind = WUI_TK_INPUT_KIND_DRAG,
        .drop_type = { .mime = (char *)"image/png", .pos = on_modal },
    });
    assert(modal.enter == 2);
    release_all(w, on_modal);
    assert(modal.leave == 1);
    assert(modal.drop == 3);
    release_all(w, off_modal);
    assert(modal.drop == 3);
    assert(panel.enter == 0 && panel.leave == 0 && panel.drop == 0);

    close_tree(w);
    wui_tk_widget_destroy(&modal.widget);
    wui_tk_widget_destroy(&panel.widget);
    wui_tk_widget_destroy(&root);
}

/* Lays out a modal that hangs its first part 20 pixels below its own
 * bounds, as a popup list of a dropdown does. */
static void hanging_layout(wui_tk_widget *widget, wui_tk_rect2i bounds)
{
    wui_tk_widget *part = widget->first_child;
    if (part && !wui_tk_widget_is_hidden(part)) {
        wui_tk_widget_place(part, (wui_tk_rect2i){
            .x = bounds.x,
            .y = bounds.y + bounds.height + 20,
            .width = bounds.width,
            .height = 40,
        });
    }
}

static wui_tk_vec2i hanging_measure(
    const wui_tk_widget *widget,
    wui_tk_constraints constraints)
{
    (void)widget;
    (void)constraints;
    return (wui_tk_vec2i){ .x = 100, .y = 50 };
}

static const wui_tk_widget_ops HANGING_OPS = {
    .name = "drop-route-hanging-modal",
    .event_px = probe_event,
    .measure_px = hanging_measure,
    .layout_px = hanging_layout,
};

/* A part of the modal sits outside the bounds of the modal. A drop on the
 * part reaches the part, as a press does. A drop on a hidden part reaches
 * the modal. */
static void drop_on_a_modal_part_outside_its_bounds_test(void)
{
    wui_tk_widget root;
    struct probe base, modal, part, hidden;
    wui_tk_widget_init(&root, NULL, NULL);
    probe_place(&base, (wui_tk_rect2i){ .width = 320, .height = 200 });
    modal = (struct probe){0};
    wui_tk_widget_init(&modal.widget, &HANGING_OPS, &modal);
    wui_tk_widget_set_fixed_size(&modal.widget, (wui_tk_vec2i){ .x = 100, .y = 50 });
    wui_tk_widget_set_placement(&modal.widget, (wui_tk_placement){
        .kind = WUI_TK_PLACE_AT,
        .anchor = { .x = 100, .y = 50 },
    });
    /* The part hangs below the modal, at y 120..159 of the window. */
    probe_place(&part, (wui_tk_rect2i){ .width = 100, .height = 40 });
    probe_place(&hidden, (wui_tk_rect2i){ .width = 100, .height = 50 });
    assert(wui_tk_widget_add_child(&root, &base.widget));
    assert(wui_tk_widget_add_child(&root, &modal.widget));
    assert(wui_tk_widget_add_child(&modal.widget, &part.widget));
    assert(wui_tk_widget_add_child(&modal.widget, &hidden.widget));
    wui_tk_widget_set_hidden(&hidden.widget, true);
    wui_tk_widget_set_modal(&modal.widget, true);
    wui_tk_yasl_window *w = open_tree(&root);
    wui_tk_vec2i on_part = { .x = 150, .y = 140 };
    assert(wui_tk_surface_hit_test(wui_tk_yasl_ui_key_surface(w), on_part) ==
           &part.widget);

    release_all(w, on_part);
    assert(part.drop == 3);
    release_all(w, (wui_tk_vec2i){ .x = 150, .y = 70 });
    assert(modal.drop == 3 && hidden.drop == 0);
    assert(base.drop == 0);

    close_tree(w);
    wui_tk_widget_destroy(&hidden.widget);
    wui_tk_widget_destroy(&part.widget);
    wui_tk_widget_destroy(&modal.widget);
    wui_tk_widget_destroy(&base.widget);
    wui_tk_widget_destroy(&root);
}

static void mock_paste_request(void *userdata)
{
    (void)userdata;
}

static void clipboard_transfer_order_test(void)
{
    struct fixture f;
    show(&f);
    wui_tk_surface *surface = wui_tk_yasl_ui_surface(f.window);
    wui_tk_widget_set_focusable(&f.mark.widget, true);
    wui_tk_widget_focus(&f.pane.widget);
    /* The headless window has no native surface to start a transfer. */
    assert(wui_tk_surface_paste_text(surface));
    assert(surface->impl.paste_count == 0 && !wui_tk_widget_paste_pending(&f.pane.widget));

    surface->impl.host.paste_text = mock_paste_request;
    assert(wui_tk_surface_paste_text(surface));
    wui_tk_widget_focus(&f.mark.widget);
    assert(wui_tk_surface_paste_text(surface));
    wui_tk_widget_focus(&f.pane.widget);
    struct yasl_event failed = { .type = YASL_EVENT_CLIPBOARD, .action = YASL_TRANSFER_FAILED };
    struct yasl_event success = {
        .type = YASL_EVENT_CLIPBOARD, .action = YASL_TRANSFER_OK, .text = "abc", .length = 3,
    };
    wui_tk_yasl_window_native_input(f.window, &failed);
    wui_tk_yasl_window_native_input(f.window, &success);
    wui_tk_input_queue *queue = wui_tk_yasl_window_input_queue(f.window);
    wui_tk_input_event event;
    while (wui_tk_input_queue_take(queue, &event)) {
        route(f.window, event);
        wui_tk_input_event_release(&event);
    }
    assert(!surface->impl.paste_count && !f.pane.drop && f.mark.drop == 1);

    /* A full input queue loses the middle transfer, but the other two
     * deliveries keep their original targets. */
    assert(wui_tk_surface_paste_text(surface));
    wui_tk_widget_focus(&f.mark.widget);
    assert(wui_tk_surface_paste_text(surface));
    wui_tk_widget_focus(&f.pane.widget);
    assert(wui_tk_surface_paste_text(surface));
    wui_tk_widget_focus(&f.mark.widget);
    wui_tk_yasl_window_native_input(f.window, &success);
    wui_tk_input_event key = { .kind = WUI_TK_INPUT_KIND_KEY };
    for (unsigned i = 2; i < WUI_TK_INPUT_QUEUE_SIZE; ++i) {
        assert(wui_tk_input_queue_add(queue, &key) == WUI_TK_INPUT_PUSH_OK);
    }
    wui_tk_yasl_window_native_input(f.window, &success);
    assert(wui_tk_input_queue_take(queue, &event));
    route(f.window, event);
    wui_tk_input_event_release(&event);
    assert(f.pane.drop == 1 && f.mark.drop == 1);
    wui_tk_yasl_window_native_input(f.window, &success);
    while (wui_tk_input_queue_take(queue, &event)) {
        if (event.kind == WUI_TK_INPUT_KIND_PASTE) route(f.window, event);
        wui_tk_input_event_release(&event);
    }
    assert(!surface->impl.paste_count && f.pane.drop == 2 && f.mark.drop == 1);
    teardown(&f);
}

int main(void)
{
    clipboard_transfer_order_test();
    text_drag_marks_the_widget_at_its_position_test();
    position_drop_goes_to_the_marked_widget_test();
    text_drag_marks_the_focused_widget_test();
    file_drop_goes_to_the_marked_widget_test();
    release_ends_the_drag_test();
    declined_release_reaches_no_other_widget_test();
    text_release_outside_the_focus_reaches_the_widget_there_test();
    text_release_on_the_focus_reaches_it_test();
    text_release_ignores_the_default_focus_test();
    release_outside_a_modal_reaches_nothing_test();
    declined_drop_stops_at_the_modal_test();
    drop_on_a_modal_part_outside_its_bounds_test();
    return 0;
}
