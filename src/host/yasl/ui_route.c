/*
 * Step 3 of the input path.
 *
 * It drains the queued input events, and it sends each UI event to the surface
 * that owns it. Step 1 is `native_input.c`. Step 2 is `ui_input.c`.
 */

#include <math.h>
#include <stdio.h>

#include "host/yasl/internal.h"
#include "host/yasl/ui_input_internal.h"
#include "wui_tk/chrome.h"
#include "wui_tk/host_yasl_inspector.h"
#include "wui_tk/input.h"

/* Returns the widget that takes a drop at `pos`, or NULL when no widget
 * takes it. That widget also draws the drop mark. Every type follows one
 * rule: the drop goes to the widget at its position, and it bubbles up from
 * there. While a modal is open, a drop outside the modal reaches nothing,
 * and a drop on the modal bubbles up to the modal at most. */
static wui_tk_widget *drop_mark_target(
    wui_tk_surface *surface,
    wui_tk_vec2i pos)
{
    return surface ? wui_tk_surface_drop_target(surface, pos) : NULL;
}

/* Ends the drag on the window surface before a release. The widget that the
 * drag was over gets one LEAVE, so its mark clears also when the release
 * lands on another widget. Returns the window surface, laid out for a hit
 * test. */
static wui_tk_surface *end_drag(
    wui_tk_yasl_window *w,
    wui_tk_vec2i pos,
    uint64_t now_ms)
{
    wui_tk_surface *screen = &wui_tk_yasl_ui_ptr(w)->screen;
    wui_tk_surface_prepare(screen);
    bool enter = false;
    wui_tk_widget *left = wui_tk_surface_drag_hover(screen, NULL, &enter);
    if (left) {
        wui_tk_drag_event drag = { .pos = pos };
        wui_tk_ui_event leave = wui_tk_ui_event_drag(
            WUI_TK_EVENT_DRAG_LEAVE, &drag, now_ms);
        wui_tk_surface_drop_event(screen, left, &leave);
    }
    return screen;
}

/* Sends the event of a drop release to the widget at the drop location
 * `pos` on the window surface. The event bubbles up from that widget, and
 * while a modal is open it stops at the modal. Hover state from the drag
 * does not choose the widget, and the focused widget is no fallback. When no
 * widget on that path takes the release, nothing takes it. */
static void route_release(
    wui_tk_yasl_window *w,
    wui_tk_vec2i pos,
    const wui_tk_ui_event *event,
    uint64_t now_ms)
{
    wui_tk_surface *screen = end_drag(w, pos, now_ms);
    wui_tk_widget *target = drop_mark_target(screen, pos);
    if (target) {
        wui_tk_surface_drop_event(screen, target, event);
    }
}

static wui_tk_edit_command shortcut_edit(wui_tk_command_id action)
{
    switch (action) {
    case WUI_TK_COMMAND_CUT:        return WUI_TK_EDIT_CUT;
    case WUI_TK_COMMAND_COPY:       return WUI_TK_EDIT_COPY;
    case WUI_TK_COMMAND_PASTE:      return WUI_TK_EDIT_PASTE;
    case WUI_TK_COMMAND_UNDO:       return WUI_TK_EDIT_UNDO;
    case WUI_TK_COMMAND_REDO:       return WUI_TK_EDIT_REDO;
    case WUI_TK_COMMAND_SELECT_ALL: return WUI_TK_EDIT_SELECT_ALL;
    default:                        return WUI_TK_EDIT_NONE;
    }
}

static wui_tk_window_hit_area chrome_hit(wui_tk_yasl_window *w, wui_tk_vec2i pos)
{
    if (!w->titlebar_area_count || !(w->chrome_state & YASL_STATE_CSD) ||
        (w->chrome_state & YASL_STATE_FULLSCREEN) || wui_tk_menu_is_open(w->ui.menu) ||
        wui_tk_surface_has_modal(&w->ui.screen) || wui_tk_surface_captured(&w->ui.screen)) {
        return WUI_TK_HIT_NORMAL;
    }
    if (!(w->chrome_state & (YASL_STATE_TILED | YASL_STATE_MAXIMIZED))) {
        wui_tk_vec2i size = wui_tk_surface_viewport(&w->ui.screen);
        wui_tk_window_hit_test_input input = {
            .width = (float)size.x, .height = (float)size.y,
            .resize_border = 4.0f * (float)wui_tk_yasl_window_scale(w),
        };
        wui_tk_window_hit_area hit = wui_tk_chrome_compute_hit_area(&input, (float)pos.x, (float)pos.y);
        if (hit != WUI_TK_HIT_NORMAL) return hit;
    }
    for (int i = 0; i < w->titlebar_area_count; ++i) {
        if (wui_tk_rect2i_contains(w->titlebar_areas[i], pos)) return WUI_TK_HIT_DRAGGABLE;
    }
    return WUI_TK_HIT_NORMAL;
}

static bool chrome_press(wui_tk_yasl_window *w, const wui_tk_input_mouse_event *mouse)
{
    if (!w->surface || mouse->popup || mouse->kind != WUI_TK_PTR_PRESS ||
        mouse->button != WUI_TK_POINTER_BUTTON_PRIMARY || mouse->device != WUI_TK_POINTER_DEVICE_MOUSE) {
        return false;
    }
    wui_tk_window_hit_area hit = chrome_hit(w, mouse->pos);
    if (hit == WUI_TK_HIT_NORMAL) return false;
    if (hit == WUI_TK_HIT_DRAGGABLE && mouse->clicks == 2) {
        return yasl_surface_request(w->surface, (w->chrome_state & YASL_STATE_MAXIMIZED)
            ? YASL_REQUEST_RESTORE : YASL_REQUEST_MAXIMIZE) == 0;
    }
    static const unsigned edges[] = {
        [WUI_TK_HIT_DRAGGABLE] = 0,
        [WUI_TK_HIT_RESIZE_TOP_LEFT] = YASL_EDGE_TOP | YASL_EDGE_LEFT,
        [WUI_TK_HIT_RESIZE_TOP] = YASL_EDGE_TOP,
        [WUI_TK_HIT_RESIZE_TOP_RIGHT] = YASL_EDGE_TOP | YASL_EDGE_RIGHT,
        [WUI_TK_HIT_RESIZE_RIGHT] = YASL_EDGE_RIGHT,
        [WUI_TK_HIT_RESIZE_BOTTOM_RIGHT] = YASL_EDGE_BOTTOM | YASL_EDGE_RIGHT,
        [WUI_TK_HIT_RESIZE_BOTTOM] = YASL_EDGE_BOTTOM,
        [WUI_TK_HIT_RESIZE_BOTTOM_LEFT] = YASL_EDGE_BOTTOM | YASL_EDGE_LEFT,
        [WUI_TK_HIT_RESIZE_LEFT] = YASL_EDGE_LEFT,
    };
    return yasl_surface_begin_move_resize(w->surface, edges[hit]) == 0;
}

static enum wui_tk_yasl_input_result ui_input_dispatch(
    wui_tk_yasl_window *w,
    const wui_tk_input_event *ev)
{
    uint64_t now_ms = wui_tk_yasl_window_frame_time_ms(w);
    wui_tk_surface *keys = wui_tk_yasl_ui_key_surface(w);
    wui_tk_ui_event event;
    switch (ev->kind) {
    case WUI_TK_INPUT_KIND_SHORTCUT:
        event = wui_tk_ui_event_shortcut(
            ev->shortcut.action,
            shortcut_edit(ev->shortcut.action),
            now_ms);
        wui_tk_surface_dispatch(keys, &event);
        return WUI_TK_YASL_INPUT_HANDLED;
    case WUI_TK_INPUT_KIND_KEY: {
        event = wui_tk_ui_event_key(wui_tk_yasl_ui_key_from_input(&ev->key), now_ms);
        bool handled = wui_tk_surface_dispatch(keys, &event);
        bool kept = wui_tk_surface_key_text_kept(keys);
        if (!handled) {
            return WUI_TK_YASL_INPUT_UNHANDLED;
        }
        return kept ? WUI_TK_YASL_INPUT_HANDLED : WUI_TK_YASL_INPUT_REPLACE_TEXT;
    }
    case WUI_TK_INPUT_KIND_TEXT:
        event = wui_tk_ui_event_text(ev->text.utf8, ev->text.len, now_ms);
        wui_tk_surface_dispatch(keys, &event);
        return WUI_TK_YASL_INPUT_HANDLED;
    case WUI_TK_INPUT_KIND_PASTE:
        event = wui_tk_ui_event_paste(ev->paste.data, ev->paste.len, now_ms);
        event.flags = ev->paste.file_paths ? WUI_TK_PASTE_FILE_PATHS : 0u;
        if (ev->paste.dropped) {
            route_release(w, ev->paste.pos, &event, now_ms);
        } else {
            /* A native menu can have keyboard focus while the main surface
             * is waiting for an earlier clipboard request. */
            wui_tk_surface *screen = wui_tk_yasl_ui_surface(w);
            wui_tk_surface_dispatch(screen && screen->impl.paste_count ? screen : keys, &event);
        }
        return WUI_TK_YASL_INPUT_HANDLED;
    case WUI_TK_INPUT_KIND_DROP_FILES:
        event = wui_tk_ui_event_drop_files(ev->drop.data, ev->drop.len, now_ms);
        /* The file drop goes only to the widget at its drop location. */
        route_release(w, ev->drop.pos, &event, now_ms);
        return WUI_TK_YASL_INPUT_HANDLED;
    case WUI_TK_INPUT_KIND_DROP: {
        /* The drop goes to the widget at its drop location. */
        const char *mimes[1] = { ev->drop_type.mime };
        wui_tk_drag_event drag = {
            .mimes = mimes,
            .mime_count = 1,
            .mime = ev->drop_type.mime,
            .data = ev->drop_type.data,
            .len = ev->drop_type.len,
            .pos = ev->drop_type.pos,
        };
        event = wui_tk_ui_event_drag(WUI_TK_EVENT_DROP, &drag, now_ms);
        /* A drop position is in the coordinates of the window surface. A menu
         * popup sits above that surface and takes no drop. */
        route_release(w, drag.pos, &event, now_ms);
        return WUI_TK_YASL_INPUT_HANDLED;
    }
    case WUI_TK_INPUT_KIND_DRAG: {
        /* A drag marks only the widget that will accept the drop. */
        const char *mimes[1] = { ev->drop_type.mime };
        wui_tk_drag_event drag = {
            .mimes = mimes,
            .mime_count = ev->drop_type.mime ? 1 : 0,
            .mime = ev->drop_type.mime,
            .pos = ev->drop_type.pos,
        };
        wui_tk_surface *screen = &wui_tk_yasl_ui_ptr(w)->screen;
        wui_tk_surface_prepare(screen);
        wui_tk_widget *target = ev->drop_type.leave
            ? NULL : drop_mark_target(screen, drag.pos);
        /* A drag that stays on one widget gets ENTER once, then OVER. A drag
         * that leaves the widget gives it LEAVE. */
        bool enter = false;
        /* The drop is hit-tested on the window surface, so its hover state
         * lives there too. A popup must not keep a target it cannot reach. */
        wui_tk_widget *left = wui_tk_surface_drag_hover(screen, target, &enter);
        if (left) {
            wui_tk_ui_event leave_event = wui_tk_ui_event_drag(
                WUI_TK_EVENT_DRAG_LEAVE, &drag, now_ms);
            wui_tk_surface_drop_event(screen, left, &leave_event);
        }
        if (target) {
            event = wui_tk_ui_event_drag(
                enter ? WUI_TK_EVENT_DRAG_ENTER : WUI_TK_EVENT_DRAG_OVER,
                &drag, now_ms);
            wui_tk_surface_drop_event(screen, target, &event);
        }
        return WUI_TK_YASL_INPUT_HANDLED;
    }
    case WUI_TK_INPUT_KIND_IME: {
        wui_tk_ime_text_event ime = {
            .data = ev->ime.data,
            .len = ev->ime.len,
            .begin = ev->ime.begin,
            .end = ev->ime.end,
            .revision = ev->ime.revision,
        };
        event = ev->ime.edit
            ? wui_tk_ui_event_text_edit(&ime, now_ms)
            : wui_tk_ui_event_composition(&ime, now_ms);
        bool handled = wui_tk_surface_dispatch(keys, &event);
        /* Widgets that ignore WUI_TK_EVENT_TEXT_EDIT (or reject a stale
         * revision) still receive the committed bytes as plain text. */
        if (ev->ime.edit && !handled && ev->ime.len > 0u) {
            wui_tk_ui_event fallback = wui_tk_ui_event_text(
                ev->ime.data, ev->ime.len, now_ms);
            wui_tk_surface_dispatch(keys, &fallback);
        }
        return WUI_TK_YASL_INPUT_HANDLED;
    }
    case WUI_TK_INPUT_KIND_MOUSE: {
        if (chrome_press(w, &ev->mouse)) return WUI_TK_YASL_INPUT_HANDLED;
        wui_tk_surface *surf = wui_tk_yasl_ui_surface_at(w, ev->mouse.popup);
        if (!surf) {
            return WUI_TK_YASL_INPUT_HANDLED;
        }
        event = wui_tk_ui_event_pointer(
            wui_tk_yasl_ui_pointer_from_input(&ev->mouse), now_ms);
        wui_tk_surface_dispatch(surf, &event);
        /* The surface already schedules a redraw when hover changes.
         * Leave a pending request for frame preparation. It can belong
         * to a different input or to an animation. */
        if (ev->mouse.kind == WUI_TK_PTR_MOTION || ev->mouse.kind == WUI_TK_PTR_LEAVE) {
            return WUI_TK_YASL_INPUT_HANDLED;
        }
        break;
    }
    default:
        return WUI_TK_YASL_INPUT_UNHANDLED;
    }
    wui_tk_yasl_window_redraw(w);
    return WUI_TK_YASL_INPUT_HANDLED;
}

static enum wui_tk_yasl_input_result ui_input(
    wui_tk_yasl_window *w,
    const wui_tk_input_event *ev)
{
    enum wui_tk_yasl_input_result result = ui_input_dispatch(w, ev);
    wui_tk_yasl_menu_reap(w);
    return result;
}

static enum yasl_cursor cursor_for(wui_tk_cursor cursor)
{
    switch (cursor) {
    case WUI_TK_CURSOR_TEXT_INPUT:  return YASL_CURSOR_TEXT;
    case WUI_TK_CURSOR_HAND:        return YASL_CURSOR_LINK;
    case WUI_TK_CURSOR_NONE:        return YASL_CURSOR_HIDDEN;
    case WUI_TK_CURSOR_CROSSHAIR:   return YASL_CURSOR_CROSSHAIR;
    case WUI_TK_CURSOR_RESIZE_ALL:  return YASL_CURSOR_MOVE;
    /* yasl has no grab cursor, so a grab shows the move cursor. */
    case WUI_TK_CURSOR_GRAB:        return YASL_CURSOR_MOVE;
    case WUI_TK_CURSOR_RESIZE_EW:   return YASL_CURSOR_RESIZE_EW;
    case WUI_TK_CURSOR_RESIZE_NS:   return YASL_CURSOR_RESIZE_NS;
    case WUI_TK_CURSOR_RESIZE_NWSE: return YASL_CURSOR_RESIZE_NWSE;
    case WUI_TK_CURSOR_RESIZE_NESW: return YASL_CURSOR_RESIZE_NESW;
    default:                        return YASL_CURSOR_ARROW;
    }
}

static enum yasl_cursor window_cursor(wui_tk_yasl_window *w)
{
    if (w->ui.pointer_hidden) {
        return YASL_CURSOR_HIDDEN;
    }
    switch (chrome_hit(w, w->pointer.pos)) {
    case WUI_TK_HIT_RESIZE_TOP_LEFT:
    case WUI_TK_HIT_RESIZE_BOTTOM_RIGHT: return YASL_CURSOR_RESIZE_NWSE;
    case WUI_TK_HIT_RESIZE_TOP_RIGHT:
    case WUI_TK_HIT_RESIZE_BOTTOM_LEFT: return YASL_CURSOR_RESIZE_NESW;
    case WUI_TK_HIT_RESIZE_TOP:
    case WUI_TK_HIT_RESIZE_BOTTOM: return YASL_CURSOR_RESIZE_NS;
    case WUI_TK_HIT_RESIZE_LEFT:
    case WUI_TK_HIT_RESIZE_RIGHT: return YASL_CURSOR_RESIZE_EW;
    default: return cursor_for(wui_tk_surface_cursor(&w->ui.screen));
    }
}

void wui_tk_yasl_ui_update_cursor(wui_tk_yasl_window *w)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    if (!ui) {
        return;
    }
    struct yasl_surface *surface = wui_tk_yasl_window_surface(w);
    if (!surface || !w->pointer.inside) {
        ui->cursor_surface = NULL;
        return;
    }
    enum yasl_cursor cursor = window_cursor(w);
    if (ui->cursor_surface == surface && ui->cursor == cursor) {
        return;
    }
    ui->cursor_surface = yasl_surface_set_cursor(surface, cursor) == 0 ? surface : NULL;
    ui->cursor = cursor;
}

void wui_tk_yasl_ui_hide_pointer(wui_tk_yasl_window *w)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    if (!ui) {
        return;
    }
    ui->pointer_hidden = true;
    wui_tk_yasl_ui_update_cursor(w);
}

static enum wui_tk_yasl_input_result menu_input(
    wui_tk_yasl_window *w,
    const wui_tk_input_event *ev)
{
    if (!wui_tk_menu_is_open(wui_tk_yasl_ui_ptr(w)->menu)) {
        return WUI_TK_YASL_INPUT_UNHANDLED;
    }
    if (ev->kind == WUI_TK_INPUT_KIND_MOUSE &&
        ev->mouse.kind == WUI_TK_PTR_PRESS &&
        wui_tk_yasl_ui_ptr(w)->menu_popups > 0 &&
        ev->mouse.popup == 0) {
        wui_tk_yasl_menu_close(w);
        return WUI_TK_YASL_INPUT_HANDLED;
    }
    enum wui_tk_yasl_input_result result = ui_input(w, ev);
    return result == WUI_TK_YASL_INPUT_UNHANDLED
        ? WUI_TK_YASL_INPUT_HANDLED
        : result;
}

static void route_event(wui_tk_yasl_window *w, wui_tk_input_event *ev)
{
    if (ev->kind == WUI_TK_INPUT_KIND_KEY && ev->key.action != WUI_TK_INPUT_RELEASE) {
        wui_tk_yasl_ui_ptr(w)->key_to_keymap = false;
    }
    if (ev->kind == WUI_TK_INPUT_KIND_KEY && ev->key.ime_handled) {
        return;
    }
    switch (ev->kind) {
    case WUI_TK_INPUT_KIND_MOUSE:
        if (ev->mouse.kind == WUI_TK_PTR_MOTION) {
            wui_tk_yasl_ui_ptr(w)->pointer_hidden = false;
        }
        break;
    case WUI_TK_INPUT_KIND_KEY:
        if (ev->key.action != WUI_TK_INPUT_RELEASE) {
            wui_tk_yasl_ui_ptr(w)->replace_key_text = false;
        }
        break;
    case WUI_TK_INPUT_KIND_FOCUS: {
        w->ui.cursor_surface = NULL;
        if (!ev->focus.focused) {
            wui_tk_yasl_ui_ptr(w)->replace_key_text = false;
            wui_tk_yasl_ui_ptr(w)->key_to_keymap = false;
        }
        wui_tk_ui_event focus = wui_tk_ui_event_window_focus(
            ev->focus.focused,
            wui_tk_yasl_window_frame_time_ms(w));
        struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_ptr(w);
        wui_tk_surface_deliver_window_focus(&ui->screen, ui->spec.root, &focus);
        wui_tk_yasl_menu_sync(w);
        return;
    }
    case WUI_TK_INPUT_KIND_SHORTCUT:
        if (ev->shortcut.action == WUI_TK_COMMAND_DEBUG_OVERLAY) {
            wui_tk_yasl_debug_toggle_overlay(w);
            return;
        }
        if (wui_tk_yasl_host_command(w, ev->shortcut.action)) {
            return;
        }
        break;
    default:
        break;
    }
    /* The route of a key decides its text. The text is dropped when the
     * key ran a command, or when the widget that took the key replaces its
     * text. A widget that took the key gets its text. */
    if (((ev->kind == WUI_TK_INPUT_KIND_TEXT &&
          ev->text.source == WUI_TK_INPUT_TEXT_KEY) ||
         (ev->kind == WUI_TK_INPUT_KIND_IME &&
          ev->ime.edit &&
          ev->ime.source == WUI_TK_INPUT_TEXT_KEY)) &&
        (wui_tk_yasl_ui_ptr(w)->key_to_keymap ||
         wui_tk_yasl_ui_ptr(w)->replace_key_text)) {
        return;
    }
    enum wui_tk_yasl_input_result result = menu_input(w, ev);
    if (result == WUI_TK_YASL_INPUT_UNHANDLED) {
        result = ui_input(w, ev);
    }
    /* The focused widget sees the key first. The keymap of the window runs
     * only for a key that no widget handles. */
    if (result == WUI_TK_YASL_INPUT_UNHANDLED &&
        ev->kind == WUI_TK_INPUT_KIND_KEY &&
        !ev->key.ime_handled) {
        /* A widget scope in the chain of the key target wins over the
         * app scope. The lookup reads that scope first and the app scope
         * after it. */
        wui_tk_input_key_route route = wui_tk_shortcut_route_key_scoped(
            wui_tk_yasl_window_keymap(w), &w->input, &w->sc_state, &ev->key,
            wui_tk_input_key_id(&ev->key),
            wui_tk_surface_command_scope(wui_tk_yasl_ui_key_surface(w)), NULL);
        if (route == WUI_TK_INPUT_KEY_DROPPED) {
            fprintf(stderr, "shortcut queue is full\n");
        }
        /* A command that the full queue dropped did not run, so the text
         * of the key is typed. */
        if (ev->key.action != WUI_TK_INPUT_RELEASE) {
            wui_tk_yasl_ui_ptr(w)->key_to_keymap =
                (route == WUI_TK_INPUT_KEY_SHORTCUT ||
                 route == WUI_TK_INPUT_KEY_SWALLOWED);
        }
    }
    if (ev->kind == WUI_TK_INPUT_KIND_KEY && ev->key.action != WUI_TK_INPUT_RELEASE) {
        wui_tk_yasl_ui_ptr(w)->replace_key_text =
            (result == WUI_TK_YASL_INPUT_REPLACE_TEXT);
    }
    wui_tk_yasl_menu_sync(w);
    if (ev->kind == WUI_TK_INPUT_KIND_MOUSE && !wui_tk_yasl_window_closed(w)) {
        wui_tk_yasl_ui_update_cursor(w);
    }
}

static wui_tk_session_input_kind timing_kind(const wui_tk_input_event *ev)
{
    switch (ev->kind) {
    case WUI_TK_INPUT_KIND_KEY:
        if (ev->key.action == WUI_TK_INPUT_REPEAT) return WUI_TK_SESSION_KEY_REPEAT;
        return ev->key.action == WUI_TK_INPUT_RELEASE
            ? WUI_TK_SESSION_KEY_RELEASE : WUI_TK_SESSION_KEY_PRESS;
    case WUI_TK_INPUT_KIND_MOUSE:
        switch (ev->mouse.kind) {
        case WUI_TK_PTR_PRESS:   return WUI_TK_SESSION_POINTER_PRESS;
        case WUI_TK_PTR_RELEASE: return WUI_TK_SESSION_POINTER_RELEASE;
        case WUI_TK_PTR_MOTION:  return WUI_TK_SESSION_POINTER_MOVE;
        case WUI_TK_PTR_SCROLL:  return WUI_TK_SESSION_SCROLL;
        case WUI_TK_PTR_LEAVE:   return WUI_TK_SESSION_POINTER_LEAVE;
        default:                 return WUI_TK_SESSION_OTHER_INPUT;
        }
    case WUI_TK_INPUT_KIND_TEXT:       return WUI_TK_SESSION_TEXT;
    case WUI_TK_INPUT_KIND_IME:        return WUI_TK_SESSION_IME;
    case WUI_TK_INPUT_KIND_SHORTCUT:   return WUI_TK_SESSION_COMMAND;
    case WUI_TK_INPUT_KIND_PASTE:      return WUI_TK_SESSION_PASTE;
    case WUI_TK_INPUT_KIND_DRAG:       return WUI_TK_SESSION_DRAG;
    case WUI_TK_INPUT_KIND_DROP_FILES:
    case WUI_TK_INPUT_KIND_DROP:       return WUI_TK_SESSION_DROP;
    default:                           return WUI_TK_SESSION_OTHER_INPUT;
    }
}

void wui_tk_yasl_ui_route(wui_tk_yasl_window *w, wui_tk_input_event *ev)
{
    wui_tk_session_input input;
    if (!w->timing.session || ev->kind == WUI_TK_INPUT_KIND_FOCUS ||
        !wui_tk_session_input_begin(&w->timing, &input)) {
        route_event(w, ev);
        return;
    }
    wui_tk_session_input_kind kind = timing_kind(ev);
    /* The retained surface coalesces redraws before it wakes the window.
     * Observe requests during routing even when the host is already awake. */
    wui_tk_session_track *previous = w->ui.screen.impl.timing;
    if (!w->suspended && !w->display_lost) {
        w->ui.screen.impl.timing = &w->timing;
    }
    route_event(w, ev);
    w->ui.screen.impl.timing = previous;
    wui_tk_session_input_end(&w->timing, &input, kind);
}

static int32_t route_round_i32(double v)
{
    if (!isfinite(v)) {
        return 0;
    }
    if (v <= (double)INT32_MIN) {
        return INT32_MIN;
    }
    if (v >= (double)INT32_MAX) {
        return INT32_MAX;
    }
    return (int32_t)llround(v);
}

static void track_pointer(
    wui_tk_yasl_window *w,
    wui_tk_input_mouse_event *m,
    const wui_tk_vec2i *popup_offset)
{
    if (m->kind == WUI_TK_PTR_LEAVE) {
        w->pointer.inside = false;
        return;
    }
    if (m->kind != WUI_TK_PTR_SCROLL &&
        (m->scroll_lines || m->scroll_delta != 0.0f || m->scroll_x != 0.0f || m->scroll_y != 0.0f)) {
        m->kind = WUI_TK_PTR_SCROLL;
    }
    wui_tk_vec2i pos = m->pos;
    if (m->popup > 0) {
        if (!popup_offset) {
            w->pointer.inside = false;
            return;
        }
        /* Keep the event local for popup dispatch and expose window-relative
         * coordinates to callers such as menu dismissal handlers. */
        double scale = wui_tk_yasl_window_scale(w);
        int32_t dx = route_round_i32(popup_offset->x * scale);
        int32_t dy = route_round_i32(popup_offset->y * scale);
        pos.x = wui_tk_sat_i32((int64_t)pos.x + dx);
        pos.y = wui_tk_sat_i32((int64_t)pos.y + dy);
        wui_tk_vec2i size = wui_tk_surface_viewport(&w->ui.screen);
        w->pointer.inside = pos.x >= 0 && pos.x < size.x && pos.y >= 0 && pos.y < size.y;
    } else {
        w->pointer.inside = true;
    }
    w->pointer.pos = pos;
}

static bool popup_offset_of(
    const wui_tk_yasl_window *w, int popup, wui_tk_vec2i *offset)
{
    const struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    int x, y, popup_x, popup_y;
    if (!ui || !ui->menu_popup || popup <= 0 || popup > ui->menu_popups ||
        !ui->menu_popup[popup - 1].surface || !w->surface ||
        yasl_surface_get_position(w->surface, &x, &y) < 0 ||
        yasl_surface_get_position(ui->menu_popup[popup - 1].surface, &popup_x, &popup_y) < 0) {
        return false;
    }
    *offset = wui_tk_vec2i_make(wui_tk_sat_i32((int64_t)popup_x - x),
                                wui_tk_sat_i32((int64_t)popup_y - y));
    return true;
}

void wui_tk_yasl_ui_test_route_popup_pointer(
    wui_tk_yasl_window *w, wui_tk_input_event *ev, wui_tk_vec2i popup_offset)
{
    track_pointer(w, &ev->mouse, &popup_offset);
    wui_tk_yasl_ui_route(w, ev);
}

/* Takes the held keys and the pointer of one input event into the window, so
 * the UI reads the state before the event. */
static void track_native(wui_tk_yasl_window *w, wui_tk_input_event *ev)
{
    switch (ev->kind) {
    case WUI_TK_INPUT_KIND_MOUSE: {
        wui_tk_vec2i offset;
        bool has_offset = popup_offset_of(w, ev->mouse.popup, &offset);
        track_pointer(w, &ev->mouse, has_offset ? &offset : NULL);
        break;
    }
    case WUI_TK_INPUT_KIND_KEY:
        wui_tk_input_keyboard_update(&w->keyboard, &ev->key);
        break;
    case WUI_TK_INPUT_KIND_FOCUS:
        if (!ev->focus.focused) {
            wui_tk_input_keyboard_reset(&w->keyboard);
        }
        break;
    default:
        break;
    }
}

void wui_tk_yasl_window_drain_input(wui_tk_yasl_window *w)
{
    if (!w->surface || w->closed) {
        return;
    }
    wui_tk_input_event ev;
    while (!w->closed &&
           (wui_tk_yasl_inject_pop(w, &ev) || wui_tk_input_queue_take(&w->input, &ev))) {
        track_native(w, &ev);
        if (wui_tk_yasl_window_mounted(w)) {
            wui_tk_yasl_ui_route(w, &ev);
        }
        wui_tk_input_event_release(&ev);
    }
}
