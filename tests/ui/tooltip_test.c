/* Retained tooltip tests: hover delay and deadline, grace period, hide triggers, scrollbar
 * drags, disabled owners, region callbacks, owner destruction, placement and remeasurement,
 * owners blocked by a parent-attached modal, view descriptors, accessibility, and script
 * replay. Font inheritance from the root is tested in text_font_test.c. */

#include "../../src/ui/ui_internal.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui_test_helpers.h"
#include "wui_tk/accessibility.h"
#include "wui_tk/scene.h"
#include "wui_tk/script.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

#define GRACE_MS 300u

typedef struct fixture {
    wui_tk_surface surface;
    wui_tk_widget root;
    wui_tk_scene scene;
    unsigned frames;
    uint32_t delay;
} fixture;

static const wui_tk_widget_ops ROOT_OPS = { .name = "test-root" };

static void on_request_frame(void *userdata) {
    ((fixture *)userdata)->frames++;
}

static uint32_t on_tooltip_delay(void *userdata) {
    return ((fixture *)userdata)->delay;
}

static void fixture_init(fixture *f, wui_tk_vec2i viewport) {
    memset(f, 0, sizeof(*f));
    wui_tk_surface_host host = {
        .request_frame = on_request_frame,
        .tooltip_delay_ms = on_tooltip_delay,
        .userdata = f,
    };
    wui_tk_surface_init(&f->surface, &host, f);
    wui_tk_widget_init(&f->root, &ROOT_OPS, NULL);
    assert(wui_tk_surface_set_root(&f->surface, &f->root));
    wui_tk_surface_resize(&f->surface, viewport);
}

static void fixture_finish(fixture *f) {
    assert(wui_tk_surface_finish(&f->surface));
    wui_tk_widget_destroy(&f->root);
    wui_tk_scene_destroy(&f->scene);
}

static wui_tk_widget *place(wui_tk_widget *widget, int32_t x, int32_t y, int32_t w, int32_t h) {
    assert(widget);
    wui_tk_widget_set_fixed_size(widget, wui_tk_vec2i_make(w, h));
    wui_tk_widget_set_placement(widget, (wui_tk_placement){
        .anchor = wui_tk_rect2i_make(x, y, w, h),
        .kind = WUI_TK_PLACE_AT,
    });
    return widget;
}

static wui_tk_widget *button_at(fixture *f, const char *tip, int32_t x, int32_t y) {
    wui_tk_widget *button = place(wui_tk_button_widget(wui_tk_button_new(&f->root, "B")), x, y, 60, 20);
    if (tip) {
        assert(wui_tk_widget_set_tooltip(button, tip) == WUI_TK_OK);
    }
    return button;
}

/* Clears the frame counter and the surface frame request flag so the next request counts. */
static void reset_frames(fixture *f) {
    (void)wui_tk_surface_take_frame_request(&f->surface);
    f->frames = 0u;
}

static void frame(fixture *f) {
    assert(wui_tk_surface_build_scene(&f->surface, &f->scene) == WUI_TK_OK);
}

static void pointer(fixture *f, uint32_t kind, int32_t x, int32_t y, uint64_t time_ms) {
    wui_tk_pointer_event pe = {
        .kind = kind,
        .pos = wui_tk_vec2i_make(x, y),
        .scroll_y = kind == WUI_TK_POINTER_SCROLL ? -1.0f : 0.0f,
    };
    wui_tk_ui_event ev = wui_tk_ui_event_pointer(pe, time_ms);
    (void)wui_tk_surface_dispatch(&f->surface, &ev);
}

static void move(fixture *f, int32_t x, int32_t y, uint64_t time_ms) {
    (void)ui_test_motion(&f->surface, x, y, time_ms);
}

static void tick(fixture *f, uint64_t now_ms) {
    (void)wui_tk_surface_tick(&f->surface, now_ms);
}

static const char *shown(const fixture *f) {
    const wui_tk_widget *tooltip = wui_tk_surface_tooltip_widget(&f->surface);
    return tooltip ? wui_tk_widget_text(tooltip).data : NULL;
}

static bool shows(const fixture *f, const char *text) {
    const char *current = shown(f);
    return current && strcmp(current, text) == 0;
}

static wui_tk_rect2i tooltip_rect(fixture *f) {
    frame(f);
    const wui_tk_widget *tooltip = wui_tk_surface_tooltip_widget(&f->surface);
    assert(tooltip);
    return tooltip->bounds;
}

/* Shows the tooltip of the widget under (x, y) by resting the pointer there from time_ms. */
static void rest(fixture *f, int32_t x, int32_t y, uint64_t time_ms) {
    tick(f, time_ms);
    move(f, x, y, time_ms);
    tick(f, time_ms + WUI_TK_TOOLTIP_DELAY_MS);
}

static void api_test(void) {
    assert(wui_tk_widget_set_tooltip(NULL, "x") == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_widget_tooltip(NULL) == NULL);
    wui_tk_widget widget = {0};
    wui_tk_widget_init(&widget, &ROOT_OPS, NULL);
    assert(wui_tk_widget_tooltip(&widget) == NULL);
    char text[] = "Copy";
    assert(wui_tk_widget_set_tooltip(&widget, text) == WUI_TK_OK);
    text[0] = 'X';
    assert(strcmp(wui_tk_widget_tooltip(&widget), "Copy") == 0);
    assert(wui_tk_widget_set_tooltip(&widget, "Copy") == WUI_TK_OK);
    assert(wui_tk_widget_set_tooltip(&widget, "") == WUI_TK_OK);
    assert(wui_tk_widget_tooltip(&widget) == NULL);
    assert(wui_tk_widget_set_tooltip(&widget, "Paste") == WUI_TK_OK);
    assert(wui_tk_widget_set_tooltip(&widget, NULL) == WUI_TK_OK);
    assert(wui_tk_widget_tooltip(&widget) == NULL);
    wui_tk_widget_destroy(&widget);
    assert(wui_tk_widget_set_tooltip(&widget, "Late") == WUI_TK_ERR_INVALID_ARG);
}

static void delay_and_deadline_test(void) {
    fixture f;
    fixture_init(&f, wui_tk_vec2i_make(400, 300));
    (void)button_at(&f, "Save the project", 10, 10);
    tick(&f, 1000u);
    reset_frames(&f);
    move(&f, 20, 15, 1000u);
    assert(!shown(&f));
    assert(wui_tk_surface_next_deadline(&f.surface) == 1000u + WUI_TK_TOOLTIP_DELAY_MS);
    /* Hosts read the deadline after a frame, so arming the delay requests one. */
    assert(f.frames > 0u);
    frame(&f);
    assert(wui_tk_surface_next_deadline(&f.surface) == 1500u);
    tick(&f, 1499u);
    assert(!shown(&f));
    assert(wui_tk_surface_next_deadline(&f.surface) == 1500u);
    reset_frames(&f);
    tick(&f, 1500u);
    assert(shows(&f, "Save the project"));
    assert(f.frames > 0u);
    assert(wui_tk_surface_next_deadline(&f.surface) == 0u);
    wui_tk_rect2i rect = tooltip_rect(&f);
    assert(rect.x == 20 && rect.y == 15 + 16);
    assert(rect.width > 0 && rect.height > 0);

    /* Steady hover keeps the tooltip where it appeared and arms nothing. */
    reset_frames(&f);
    move(&f, 25, 18, 1600u);
    move(&f, 30, 20, 1700u);
    assert(shows(&f, "Save the project"));
    assert(wui_tk_rect2i_eq(tooltip_rect(&f), rect));
    assert(wui_tk_surface_next_deadline(&f.surface) == 0u);

    /* A host delay replaces the default; 0 selects the default again. */
    move(&f, 300, 250, 1800u);
    assert(!shown(&f));
    f.delay = 200u;
    tick(&f, 3000u);
    move(&f, 20, 15, 3000u);
    assert(wui_tk_surface_next_deadline(&f.surface) == 3200u);
    tick(&f, 3200u);
    assert(shows(&f, "Save the project"));
    move(&f, 300, 250, 3300u);
    f.delay = 0u;
    tick(&f, 5000u);
    /* An event without a timestamp uses the last tick time. */
    move(&f, 20, 15, 0u);
    assert(wui_tk_surface_next_deadline(&f.surface) == 5000u + WUI_TK_TOOLTIP_DELAY_MS);
    fixture_finish(&f);
}

static void grace_period_test(void) {
    fixture f;
    fixture_init(&f, wui_tk_vec2i_make(400, 300));
    (void)button_at(&f, "First", 10, 10);
    (void)button_at(&f, "Second", 100, 10);
    rest(&f, 20, 15, 1000u);
    assert(shows(&f, "First"));

    /* Moving straight to another owner switches without a delay. */
    move(&f, 110, 15, 1600u);
    assert(shows(&f, "Second"));

    /* Within the grace period after hiding, the next owner shows at once. */
    move(&f, 300, 250, 1700u);
    assert(!shown(&f));
    move(&f, 20, 15, 1700u + GRACE_MS - 1u);
    assert(shows(&f, "First"));

    /* After the grace period, the hover delay applies again. */
    move(&f, 300, 250, 2100u);
    assert(!shown(&f));
    tick(&f, 2100u + GRACE_MS);
    move(&f, 110, 15, 2100u + GRACE_MS);
    assert(!shown(&f));
    assert(wui_tk_surface_next_deadline(&f.surface) == 2100u + GRACE_MS + WUI_TK_TOOLTIP_DELAY_MS);

    /* A pending tooltip that never appeared opens no grace period. */
    move(&f, 300, 250, 2500u);
    move(&f, 20, 15, 2550u);
    assert(!shown(&f));
    fixture_finish(&f);
}

typedef enum trigger {
    TRIGGER_LEAVE,
    TRIGGER_MOVE_AWAY,
    TRIGGER_PRESS,
    TRIGGER_KEY,
    TRIGGER_SHORTCUT,
    TRIGGER_TEXT,
    TRIGGER_COMPOSITION,
    TRIGGER_WHEEL,
    TRIGGER_FOCUS_LOSS,
    TRIGGER_FOCUS_LOSS_DELIVERED,
    TRIGGER_CAPTURE,
    TRIGGER_HIDDEN,
    TRIGGER_ANCESTOR_HIDDEN,
    TRIGGER_DISABLED,
    TRIGGER_REMOVED,
    TRIGGER_DESTROYED,
    TRIGGER_MODAL,
    TRIGGER_VIEWPORT,
    TRIGGER_TOOLTIP_REMOVED,
    TRIGGER_ROOT_REPLACED,
    TRIGGER_COUNT
} trigger;

static bool modal_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    (void)widget;
    (void)event;
    return false;
}

static const wui_tk_widget_ops MODAL_OPS = { .name = "test-modal", .event_px = modal_event };

static void hide_trigger_test(trigger which) {
    fixture f;
    fixture_init(&f, wui_tk_vec2i_make(400, 300));
    wui_tk_widget *group = place(wui_tk_column_new(&f.root), 0, 0, 200, 100);
    wui_tk_widget *owner = place(wui_tk_button_widget(wui_tk_button_new(group, "B")), 10, 10, 60, 20);
    assert(wui_tk_widget_set_tooltip(owner, "Owner") == WUI_TK_OK);
    rest(&f, 20, 15, 1000u);
    assert(shows(&f, "Owner"));
    frame(&f);
    bool suppressed = false;
    wui_tk_widget modal = {0};
    wui_tk_widget other_root = {0};
    switch (which) {
    case TRIGGER_LEAVE:
        pointer(&f, WUI_TK_POINTER_LEAVE, 0, 0, 1600u);
        break;
    case TRIGGER_MOVE_AWAY:
        move(&f, 300, 250, 1600u);
        break;
    case TRIGGER_PRESS:
        pointer(&f, WUI_TK_POINTER_PRESS, 20, 15, 1600u);
        pointer(&f, WUI_TK_POINTER_RELEASE, 20, 15, 1610u);
        suppressed = true;
        break;
    case TRIGGER_KEY: {
        wui_tk_key_event key = { .key = WUI_TK_UI_KEY_CHAR, .text = 'a', .pressed = 1u };
        wui_tk_ui_event ev = wui_tk_ui_event_key(key, 1600u);
        (void)wui_tk_surface_dispatch(&f.surface, &ev);
        suppressed = true;
        break;
    }
    case TRIGGER_SHORTCUT: {
        /* The YASL host delivers a keymap shortcut such as Ctrl+Z without a key event. */
        wui_tk_ui_event ev = wui_tk_ui_event_shortcut(WUI_TK_COMMAND_UNDO, WUI_TK_EDIT_UNDO, 1600u);
        (void)wui_tk_surface_dispatch(&f.surface, &ev);
        suppressed = true;
        break;
    }
    case TRIGGER_TEXT: {
        wui_tk_ui_event ev = wui_tk_ui_event_text("x", 1u, 1600u);
        (void)wui_tk_surface_dispatch(&f.surface, &ev);
        suppressed = true;
        break;
    }
    case TRIGGER_COMPOSITION: {
        wui_tk_ime_text_event ime = { .data = "ka", .len = 2u, .begin = 2, .end = 2 };
        wui_tk_ui_event ev = wui_tk_ui_event_composition(&ime, 1600u);
        (void)wui_tk_surface_dispatch(&f.surface, &ev);
        suppressed = true;
        break;
    }
    case TRIGGER_WHEEL:
        pointer(&f, WUI_TK_POINTER_SCROLL, 20, 15, 1600u);
        suppressed = true;
        break;
    case TRIGGER_FOCUS_LOSS: {
        wui_tk_ui_event ev = wui_tk_ui_event_window_focus(false, 1600u);
        (void)wui_tk_surface_dispatch(&f.surface, &ev);
        break;
    }
    case TRIGGER_FOCUS_LOSS_DELIVERED: {
        wui_tk_ui_event ev = wui_tk_ui_event_window_focus(false, 1600u);
        wui_tk_surface_deliver_window_focus(&f.surface, &f.root, &ev);
        break;
    }
    case TRIGGER_CAPTURE:
        wui_tk_widget_capture_pointer(owner);
        assert(wui_tk_widget_is_captured(owner));
        /* The owner stays suppressed through the drag. */
        move(&f, 25, 18, 1650u);
        tick(&f, 3000u);
        assert(!shown(&f));
        wui_tk_widget_release_pointer(owner);
        suppressed = true;
        break;
    case TRIGGER_HIDDEN:
        wui_tk_widget_set_hidden(owner, true);
        break;
    case TRIGGER_ANCESTOR_HIDDEN:
        wui_tk_widget_set_hidden(group, true);
        break;
    case TRIGGER_DISABLED:
        wui_tk_widget_set_disabled(owner, true);
        break;
    case TRIGGER_REMOVED:
        assert(wui_tk_widget_remove_child(group, owner));
        break;
    case TRIGGER_DESTROYED:
        wui_tk_widget_destroy(owner);
        owner = NULL;
        break;
    case TRIGGER_MODAL:
        wui_tk_widget_init(&modal, &MODAL_OPS, NULL);
        place(&modal, 150, 150, 100, 100);
        wui_tk_widget_set_modal(&modal, true);
        assert(wui_tk_surface_add_overlay(&f.surface, &modal));
        break;
    case TRIGGER_VIEWPORT:
        wui_tk_surface_resize(&f.surface, wui_tk_vec2i_make(500, 300));
        break;
    case TRIGGER_TOOLTIP_REMOVED:
        assert(wui_tk_widget_set_tooltip(owner, NULL) == WUI_TK_OK);
        frame(&f);
        break;
    case TRIGGER_ROOT_REPLACED:
        wui_tk_widget_init(&other_root, &ROOT_OPS, NULL);
        assert(wui_tk_surface_set_root(&f.surface, &other_root));
        break;
    default:
        assert(false);
    }
    assert(!shown(&f));
    assert(wui_tk_surface_tooltip_deadline(&f.surface) == 0u);
    frame(&f);
    assert(!wui_tk_surface_tooltip_widget(&f.surface));

    if (suppressed) {
        /* The dismissed tooltip stays hidden while the pointer remains on its owner. */
        move(&f, 22, 16, 1700u);
        tick(&f, 3000u);
        assert(!shown(&f));
        assert(wui_tk_surface_tooltip_deadline(&f.surface) == 0u);
        /* Leaving and returning arms it again. */
        move(&f, 300, 250, 3100u);
        move(&f, 20, 15, 3200u);
        assert(wui_tk_surface_tooltip_deadline(&f.surface) == 3200u + WUI_TK_TOOLTIP_DELAY_MS);
        tick(&f, 3700u);
        assert(shows(&f, "Owner"));
    }

    if (which == TRIGGER_MODAL) {
        assert(wui_tk_surface_remove_overlay(&f.surface, &modal));
        wui_tk_widget_destroy(&modal);
    }
    if (which == TRIGGER_REMOVED) {
        wui_tk_widget_destroy(owner);
    }
    if (which == TRIGGER_ROOT_REPLACED) {
        assert(wui_tk_surface_set_root(&f.surface, &f.root));
        wui_tk_widget_destroy(&other_root);
    }
    fixture_finish(&f);
}

static void hide_triggers_test(void) {
    for (int which = 0; which < TRIGGER_COUNT; which++) {
        hide_trigger_test((trigger)which);
    }
}

static void disabled_owner_test(void) {
    fixture f;
    fixture_init(&f, wui_tk_vec2i_make(400, 300));
    wui_tk_widget *button = button_at(&f, "Add a clip first", 10, 10);
    wui_tk_widget_set_disabled(button, true);
    rest(&f, 20, 15, 1000u);
    assert(shows(&f, "Add a clip first"));
    frame(&f);
    assert((wui_tk_widget_style_pseudo(button) & WUI_TK_CSS_PSEUDO_HOVER) == 0u);

    /* A disabled container passes its children's tooltips through. */
    wui_tk_widget *group = place(wui_tk_column_new(&f.root), 0, 100, 200, 60);
    wui_tk_widget *child = place(wui_tk_button_widget(wui_tk_button_new(group, "C")), 10, 110, 60, 20);
    assert(wui_tk_widget_set_tooltip(child, "Child") == WUI_TK_OK);
    wui_tk_widget_set_disabled(group, true);
    move(&f, 20, 115, 1600u);
    assert(shows(&f, "Child"));

    /* A plain label with a tooltip becomes a hover target. */
    wui_tk_widget *row = place(wui_tk_column_new(&f.root), 0, 200, 200, 40);
    wui_tk_widget *label = wui_tk_label_widget(wui_tk_label_new(row, "Info"));
    assert(wui_tk_widget_set_tooltip(label, "More information") == WUI_TK_OK);
    move(&f, 2, 205, 1700u);
    assert(shows(&f, "More information"));

    /* A descendant without a tooltip shows its ancestor's tooltip. */
    wui_tk_widget *panel = place(wui_tk_column_new(&f.root), 200, 0, 150, 100);
    assert(wui_tk_widget_set_tooltip(panel, "Panel") == WUI_TK_OK);
    (void)place(wui_tk_button_widget(wui_tk_button_new(panel, "P")), 210, 10, 60, 20);
    move(&f, 220, 15, 1800u);
    assert(shows(&f, "Panel"));
    fixture_finish(&f);
}

/* Shows the scroll offset as the tooltip of the scroll container, as an application that
 * labels a scroll position does. */
static bool show_offset(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    (void)userdata;
    if (action->kind != WUI_TK_ACTION_SCROLL) {
        return false;
    }
    char text[32];
    (void)snprintf(text, sizeof(text), "Offset %d", (int)action->pos.y);
    assert(wui_tk_widget_set_tooltip(source, text) == WUI_TK_OK);
    return true;
}

/* A scrollbar press, like a pointer capture, lasts until release, and a tooltip change during
 * a thumb drag or track paging shows no tooltip before the release. */
static void scrollbar_drag_test(void) {
    fixture f;
    fixture_init(&f, wui_tk_vec2i_make(400, 300));
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, wui_tk_cstr(".list { overflow: scroll; }")) == WUI_TK_OK);
    wui_tk_surface_set_sheet(&f.surface, &sheet);
    wui_tk_widget *list = place(wui_tk_column_new(&f.root), 0, 0, 200, 100);
    assert(wui_tk_widget_set_class(list, "list") == WUI_TK_OK);
    for (int i = 0; i < 10; i++) {
        wui_tk_widget_set_fixed_size(wui_tk_column_new(list), wui_tk_vec2i_make(50, 30));
    }
    assert(wui_tk_widget_set_tooltip(list, "Offset 0") == WUI_TK_OK);
    wui_tk_widget_set_action_handler(list, show_offset, NULL);
    frame(&f);

    /* Press the thumb at the top of the vertical bar and drag it down. */
    tick(&f, 1000u);
    move(&f, 195, 10, 1000u);
    pointer(&f, WUI_TK_POINTER_PRESS, 195, 10, 1100u);
    assert(f.surface.impl.scroll_drag == list && f.surface.impl.scroll_drag_thumb);
    uint64_t now = 1100u;
    for (int32_t y = 15; y <= 60; y += 5) {
        now += 50u;
        tick(&f, now);
        move(&f, 195, y, now);
        frame(&f);
    }
    assert(wui_tk_widget_scroll_offset(list).y > 0);
    assert(strcmp(wui_tk_widget_tooltip(list), "Offset 0") != 0);
    /* Holding the thumb still past the hover delay shows nothing. */
    now += WUI_TK_TOOLTIP_DELAY_MS + 10u;
    tick(&f, now);
    frame(&f);
    assert(f.surface.impl.scroll_drag == list);
    assert(!shown(&f) && wui_tk_surface_tooltip_deadline(&f.surface) == 0u);

    /* After the release, resting on the bar shows the latest text. */
    pointer(&f, WUI_TK_POINTER_RELEASE, 195, 60, now);
    assert(!f.surface.impl.scroll_drag && !shown(&f));
    now += 100u;
    move(&f, 195, 61, now);
    tick(&f, now + WUI_TK_TOOLTIP_DELAY_MS);
    assert(shows(&f, wui_tk_widget_tooltip(list)));

    /* A track press that pages lasts until release as well. */
    now += 1000u;
    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
    frame(&f);
    pointer(&f, WUI_TK_POINTER_PRESS, 195, 85, now);
    assert(f.surface.impl.scroll_drag == list && !f.surface.impl.scroll_drag_thumb);
    assert(wui_tk_widget_scroll_offset(list).y > 0);
    frame(&f);
    now += WUI_TK_TOOLTIP_DELAY_MS + 10u;
    tick(&f, now);
    frame(&f);
    assert(!shown(&f) && wui_tk_surface_tooltip_deadline(&f.surface) == 0u);
    pointer(&f, WUI_TK_POINTER_RELEASE, 195, 85, now);
    assert(!f.surface.impl.scroll_drag);

    /* A widget pointer capture behaves the same way. */
    now += 1000u;
    move(&f, 100, 50, now);
    wui_tk_widget_capture_pointer(list);
    assert(wui_tk_widget_set_tooltip(list, "Captured") == WUI_TK_OK);
    frame(&f);
    now += WUI_TK_TOOLTIP_DELAY_MS + 10u;
    tick(&f, now);
    frame(&f);
    assert(!shown(&f) && wui_tk_surface_tooltip_deadline(&f.surface) == 0u);
    wui_tk_widget_release_pointer(list);

    fixture_finish(&f);
    wui_tk_css_sheet_destroy(&sheet);
}

typedef struct timeline {
    wui_tk_widget widget;
    unsigned calls;
    char buffer[32];
} timeline;

static const char *timeline_tooltip(const wui_tk_widget *widget, wui_tk_vec2i pos) {
    timeline *t = WUI_TK_CONTAINER_OF((wui_tk_widget *)widget, timeline, widget);
    t->calls++;
    int32_t x = wui_tk_widget_to_local(widget, pos).x;
    if (x >= 100) {
        return x >= 150 ? "" : NULL;
    }
    /* The surface copies the string, so the widget can reuse its buffer. */
    memcpy(t->buffer, x < 50 ? "Clip A" : "Clip B", 7u);
    return t->buffer;
}

static const wui_tk_widget_ops TIMELINE_OPS = { .name = "test-timeline", .tooltip_px = timeline_tooltip };

static void region_callback_test(void) {
    fixture f;
    fixture_init(&f, wui_tk_vec2i_make(400, 300));
    timeline line = {0};
    wui_tk_widget_init(&line.widget, &TIMELINE_OPS, NULL);
    assert(wui_tk_widget_add_child(&f.root, place(&line.widget, 10, 100, 200, 40)));

    rest(&f, 20, 110, 1000u);
    assert(shows(&f, "Clip A"));
    assert(line.calls > 0u);
    wui_tk_rect2i first = tooltip_rect(&f);

    /* Steady hover queries the region without changing the tooltip. */
    unsigned calls = line.calls;
    move(&f, 25, 112, 1600u);
    assert(line.calls == calls + 1u);
    assert(shows(&f, "Clip A"));
    assert(wui_tk_rect2i_eq(tooltip_rect(&f), first));

    /* A region with different text replaces the visible tooltip at the pointer. */
    move(&f, 80, 112, 1700u);
    assert(shows(&f, "Clip B"));
    wui_tk_rect2i second = tooltip_rect(&f);
    assert(second.x == 80 && second.x != first.x);

    /* A region without text hides the tooltip, whether NULL or empty. */
    move(&f, 130, 112, 1800u);
    assert(!shown(&f));
    move(&f, 20, 112, 1810u);
    assert(shows(&f, "Clip A"));
    move(&f, 180, 112, 1820u);
    assert(!shown(&f));

    /* A pending tooltip restarts its delay in a new region. */
    tick(&f, 5000u);
    move(&f, 20, 112, 5000u);
    assert(wui_tk_surface_tooltip_deadline(&f.surface) == 5500u);
    move(&f, 80, 112, 5200u);
    assert(wui_tk_surface_tooltip_deadline(&f.surface) == 5700u);
    tick(&f, 5700u);
    assert(shows(&f, "Clip B"));

    /* A static tooltip takes precedence over the callback. */
    assert(wui_tk_widget_set_tooltip(&line.widget, "Timeline") == WUI_TK_OK);
    frame(&f);
    assert(shows(&f, "Timeline"));
    assert(wui_tk_widget_set_tooltip(&line.widget, NULL) == WUI_TK_OK);
    frame(&f);
    assert(shows(&f, "Clip B"));

    wui_tk_widget_destroy(&line.widget);
    assert(!shown(&f));
    fixture_finish(&f);
}

static bool destroy_on_motion(wui_tk_widget *widget, const wui_tk_ui_event *event, void *userdata) {
    (void)userdata;
    if (event->kind == WUI_TK_EVENT_POINTER && event->data.pointer.kind == WUI_TK_POINTER_MOTION) {
        wui_tk_widget_destroy(widget);
        return true;
    }
    return false;
}

static void owner_destroyed_test(void) {
    fixture f;
    fixture_init(&f, wui_tk_vec2i_make(400, 300));

    /* Constructor-owned storage: the toolkit frees the owner after destruction. */
    wui_tk_widget *button = button_at(&f, "Heap owner", 10, 10);
    rest(&f, 20, 15, 1000u);
    assert(shows(&f, "Heap owner"));
    frame(&f);
    wui_tk_widget_destroy(button);
    assert(!shown(&f));
    move(&f, 21, 16, 1600u);
    tick(&f, 3000u);
    frame(&f);
    assert(!shown(&f));

    /* Caller-owned storage released right after destruction. */
    wui_tk_widget *custom = (wui_tk_widget *)malloc(sizeof(*custom));
    assert(custom);
    wui_tk_widget_init(custom, &MODAL_OPS, NULL);
    assert(wui_tk_widget_add_child(&f.root, place(custom, 100, 10, 60, 20)));
    assert(wui_tk_widget_set_tooltip(custom, "Caller owner") == WUI_TK_OK);
    rest(&f, 110, 15, 4000u);
    assert(shows(&f, "Caller owner"));
    frame(&f);
    wui_tk_widget_destroy(custom);
    free(custom);
    assert(!shown(&f));
    move(&f, 111, 16, 4600u);
    tick(&f, 6000u);
    frame(&f);

    /* Destruction while the tooltip is pending. */
    button = button_at(&f, "Pending owner", 10, 50);
    tick(&f, 7000u);
    move(&f, 20, 55, 7000u);
    assert(wui_tk_surface_tooltip_deadline(&f.surface) == 7500u);
    wui_tk_widget_destroy(button);
    tick(&f, 8000u);
    frame(&f);
    assert(!shown(&f));

    /* The owner destroys itself inside its motion handler. */
    button = button_at(&f, "Self destroying", 10, 80);
    wui_tk_widget_set_event_handler(button, destroy_on_motion, NULL);
    tick(&f, 9000u);
    move(&f, 20, 85, 9000u);
    tick(&f, 10000u);
    frame(&f);
    assert(!shown(&f));
    fixture_finish(&f);
}

static void fill_long_text(char *text, size_t len) {
    for (size_t i = 0u; i < len; i++) {
        text[i] = (i % 6u == 5u) ? ' ' : 'w';
    }
    text[len] = '\0';
}

static void placement_test(void) {
    fixture f;
    fixture_init(&f, wui_tk_vec2i_make(200, 100));
    (void)button_at(&f, "Hello", 0, 0);
    wui_tk_widget *corner = place(wui_tk_button_widget(wui_tk_button_new(&f.root, "C")), 140, 70, 60, 30);
    assert(wui_tk_widget_set_tooltip(corner, "Bottom right corner") == WUI_TK_OK);

    rest(&f, 5, 5, 1000u);
    wui_tk_rect2i below = tooltip_rect(&f);
    assert(below.x == 5 && below.y == 5 + 16);

    /* Near the bottom edge the tooltip flips above the pointer; near the right edge it
       shifts left into the viewport. */
    move(&f, 195, 90, 1600u);
    assert(shows(&f, "Bottom right corner"));
    wui_tk_rect2i flipped = tooltip_rect(&f);
    assert(flipped.y + flipped.height == 90 - 4);
    assert(flipped.x + flipped.width == 200);
    assert(flipped.x >= 0 && flipped.y >= 0);
    fixture_finish(&f);

    /* Explicit line breaks and max-width wrapping. */
    fixture_init(&f, wui_tk_vec2i_make(1000, 600));
    wui_tk_widget *one = button_at(&f, "One line", 10, 10);
    rest(&f, 20, 15, 1000u);
    int32_t one_line = tooltip_rect(&f).height;
    assert(wui_tk_widget_set_tooltip(one, "Line one\nLine two") == WUI_TK_OK);
    frame(&f);
    assert(shows(&f, "Line one\nLine two"));
    int32_t two_lines = tooltip_rect(&f).height;
    int32_t cell_h = wui_tk_widget_cell_h(wui_tk_surface_tooltip_widget(&f.surface));
    assert(two_lines == one_line + cell_h);

    char long_text[401];
    fill_long_text(long_text, 400u);
    assert(wui_tk_widget_set_tooltip(one, long_text) == WUI_TK_OK);
    frame(&f);
    const wui_tk_widget *tooltip = wui_tk_surface_tooltip_widget(&f.surface);
    wui_tk_rect2i wrapped = tooltip_rect(&f);
    int32_t cell_w = wui_tk_widget_cell_w(tooltip);
    assert(wrapped.width <= 48 * cell_w + 64);
    assert(wrapped.width > 30 * cell_w);
    assert(wrapped.height >= one_line + 6 * cell_h);
    fixture_finish(&f);
}

/* Returns the tooltip bounds for a long string shown first in a viewport of narrow_w by 600,
   or first at 1000 by 600 and again, unchanged, after the viewport shrinks to narrow_w. */
static wui_tk_rect2i long_tooltip_rect(int32_t narrow_w, bool shrink) {
    char long_text[401];
    fill_long_text(long_text, 400u);
    fixture f;
    fixture_init(&f, wui_tk_vec2i_make(shrink ? 1000 : narrow_w, 600));
    (void)button_at(&f, long_text, 10, 10);
    rest(&f, 20, 15, 1000u);
    assert(shows(&f, long_text));
    if (shrink) {
        assert(tooltip_rect(&f).width > narrow_w);
        wui_tk_surface_resize(&f.surface, wui_tk_vec2i_make(narrow_w, 600));
        assert(!shown(&f));
        rest(&f, 20, 15, 3000u);
        assert(shows(&f, long_text));
    }
    wui_tk_rect2i rect = tooltip_rect(&f);
    /* The bounds hold the whole measured text instead of clipping a stale measurement. */
    wui_tk_vec2i measured = wui_tk_surface_tooltip_widget(&f.surface)->measured_size;
    assert(measured.x == rect.width && measured.y == rect.height);
    fixture_finish(&f);
    return rect;
}

static void remeasure_test(void) {
    wui_tk_rect2i fresh = long_tooltip_rect(150, false);
    wui_tk_rect2i shrunk = long_tooltip_rect(150, true);
    assert(fresh.width <= 150);
    assert(shrunk.width == fresh.width && shrunk.height == fresh.height);
}

static unsigned panel_calls;

static const char *panel_tooltip(const wui_tk_widget *widget, wui_tk_vec2i pos) {
    (void)widget;
    (void)pos;
    panel_calls++;
    return "Panel region";
}

static const wui_tk_widget_ops PANEL_OPS = {
    .name = "test-panel",
    .event_px = modal_event,
    .tooltip_px = panel_tooltip,
};

static void parent_modal_test(void) {
    fixture f;
    fixture_init(&f, wui_tk_vec2i_make(400, 300));
    wui_tk_widget panel = {0};
    wui_tk_widget_init(&panel, &PANEL_OPS, NULL);
    assert(wui_tk_widget_add_child(&f.root, place(&panel, 0, 0, 300, 200)));
    wui_tk_widget modal = {0};
    wui_tk_widget_init(&modal, &MODAL_OPS, NULL);
    assert(wui_tk_widget_add_child(&panel, place(&modal, 150, 100, 100, 80)));
    wui_tk_widget *inner = place(wui_tk_button_widget(wui_tk_button_new(&modal, "I")), 160, 150, 60, 20);
    assert(wui_tk_widget_set_tooltip(inner, "Inside the modal") == WUI_TK_OK);
    frame(&f);

    rest(&f, 20, 20, 1000u);
    assert(shows(&f, "Panel region"));

    /* A child of the owner that becomes modal blocks the owner and hides its tooltip. */
    wui_tk_widget_set_modal(&modal, true);
    frame(&f);
    assert(!shown(&f));
    unsigned calls = panel_calls;

    /* Inside the modal the walk stops at the modal widget; outside it, the hit test reports
       the modal itself, and nothing shows. */
    rest(&f, 160, 110, 2000u);
    assert(!shown(&f));
    assert(wui_tk_surface_tooltip_deadline(&f.surface) == 0u);
    rest(&f, 20, 20, 3000u);
    assert(!shown(&f));
    assert(wui_tk_surface_tooltip_deadline(&f.surface) == 0u);
    assert(panel_calls == calls);

    /* Tooltips inside the modal still show, and the modal owns its tooltip only inside its
       bounds. */
    rest(&f, 170, 155, 4000u);
    assert(shows(&f, "Inside the modal"));
    assert(wui_tk_widget_set_tooltip(&modal, "Modal") == WUI_TK_OK);
    move(&f, 160, 110, 4600u);
    assert(shows(&f, "Modal"));
    move(&f, 20, 20, 4700u);
    assert(!shown(&f));
    tick(&f, 6000u);
    assert(!shown(&f));
    assert(panel_calls == calls);

    /* Closing the modal makes the owner reachable again. */
    wui_tk_widget_set_modal(&modal, false);
    frame(&f);
    rest(&f, 21, 21, 7000u);
    assert(shows(&f, "Panel region"));
    assert(panel_calls > calls);

    wui_tk_widget_destroy(&panel);
    assert(!shown(&f));
    fixture_finish(&f);
}

static wui_tk_node_desc view_children[2];

static void view_test(void) {
    fixture f;
    fixture_init(&f, wui_tk_vec2i_make(400, 300));
    wui_tk_widget custom = {0};
    wui_tk_widget_init(&custom, &MODAL_OPS, NULL);
    assert(wui_tk_widget_set_tooltip(&custom, "Own tooltip") == WUI_TK_OK);
    view_children[0] = (wui_tk_node_desc){
        .kind = WUI_TK_NODE_BUTTON,
        .key = WUI_TK_LIT("save"),
        .tooltip = WUI_TK_LIT("Save the project"),
        .props.button = { .text = WUI_TK_LIT("Save") },
    };
    view_children[1] = (wui_tk_node_desc){
        .kind = WUI_TK_NODE_WIDGET,
        .key = WUI_TK_LIT("custom"),
        .props.widget = &custom,
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .children = view_children,
        .child_count = 2u,
    };
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view);
    wui_tk_widget *save = wui_tk_view_find_key(view, WUI_TK_LIT("save"));
    assert(strcmp(wui_tk_widget_tooltip(save), "Save the project") == 0);
    assert(strcmp(wui_tk_widget_tooltip(&custom), "Own tooltip") == 0);

    assert(wui_tk_widget_add_child(&f.root, place(wui_tk_view_root(view), 0, 0, 200, 100)));
    frame(&f);
    wui_tk_rect2i bounds = wui_tk_widget_bounds(save);
    rest(&f, bounds.x + 2, bounds.y + 2, 1000u);
    assert(shows(&f, "Save the project"));

    /* Updating reconciles the tooltip of a kept widget, including the visible one. */
    view_children[0].tooltip = WUI_TK_LIT("Write the project to disk");
    assert(wui_tk_view_update(view, &root, NULL));
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("save")) == save);
    assert(strcmp(wui_tk_widget_tooltip(save), "Write the project to disk") == 0);
    frame(&f);
    assert(shows(&f, "Write the project to disk"));
    assert(strcmp(wui_tk_widget_tooltip(&custom), "Own tooltip") == 0);

    view_children[1].tooltip = WUI_TK_LIT("Supplied tooltip");
    assert(wui_tk_view_update(view, &root, NULL));
    assert(strcmp(wui_tk_widget_tooltip(&custom), "Supplied tooltip") == 0);

    /* A supplied widget loses a tooltip that its descriptor applied once the descriptor
       drops it. */
    view_children[0].tooltip = WUI_TK_LIT("");
    view_children[1].tooltip = WUI_TK_LIT("");
    assert(wui_tk_view_update(view, &root, NULL));
    assert(wui_tk_widget_tooltip(save) == NULL);
    assert(wui_tk_widget_tooltip(&custom) == NULL);
    frame(&f);
    assert(!shown(&f));

    /* A tooltip that the application sets after the descriptor dropped its own survives
       later updates. */
    assert(wui_tk_widget_set_tooltip(&custom, "Own again") == WUI_TK_OK);
    assert(wui_tk_view_update(view, &root, NULL));
    assert(strcmp(wui_tk_widget_tooltip(&custom), "Own again") == 0);
    view_children[1].tooltip = WUI_TK_LIT("Supplied again");
    assert(wui_tk_view_update(view, &root, NULL));
    assert(strcmp(wui_tk_widget_tooltip(&custom), "Supplied again") == 0);
    view_children[1].tooltip = (wui_tk_str){0};
    assert(wui_tk_view_update(view, &root, NULL));
    assert(wui_tk_widget_tooltip(&custom) == NULL);

    assert(wui_tk_widget_remove_child(&f.root, wui_tk_view_root(view)));
    wui_tk_view_destroy(view);
    wui_tk_widget_destroy(&custom);
    fixture_finish(&f);
}

static const wui_tk_accessibility_node *find_node(
    const wui_tk_accessibility_tree *tree, const wui_tk_widget *widget) {
    return wui_tk_accessibility_tree_find(tree, wui_tk_widget_accessibility_id(widget));
}

static void accessibility_test(void) {
    fixture f;
    fixture_init(&f, wui_tk_vec2i_make(400, 300));
    wui_tk_widget *button = button_at(&f, "Undo the last edit", 10, 10);
    wui_tk_accessibility_tree tree = {0};
    frame(&f);
    assert(wui_tk_accessibility_tree_build_surface(&f.surface, &tree));
    const wui_tk_accessibility_node *node = find_node(&tree, button);
    assert(node && node->description && strcmp(node->description, "Undo the last edit") == 0);

    assert(wui_tk_widget_set_accessible_description(button, "Reverts the timeline"));
    assert(wui_tk_accessibility_tree_build_surface(&f.surface, &tree));
    node = find_node(&tree, button);
    assert(node && strcmp(node->description, "Reverts the timeline") == 0);

    assert(wui_tk_widget_set_accessible_description(button, NULL));
    assert(wui_tk_widget_set_tooltip(button, NULL) == WUI_TK_OK);
    assert(wui_tk_accessibility_tree_build_surface(&f.surface, &tree));
    node = find_node(&tree, button);
    assert(node && !node->description);
    wui_tk_accessibility_tree_destroy(&tree);
    fixture_finish(&f);
}

static wui_tk_script_run_status run_script(fixture *f, const char *text, double start, double end) {
    wui_tk_script script = {0};
    wui_tk_str error = {0};
    assert(wui_tk_script_parse(wui_tk_cstr(text), &script, &error) == WUI_TK_OK);
    wui_tk_script_runner runner = {0};
    wui_tk_script_runner_init(&runner, &script);
    wui_tk_script_run_status status = WUI_TK_SCRIPT_RUNNING;
    for (double t = start; t <= end && status == WUI_TK_SCRIPT_RUNNING; t += 0.05) {
        uint64_t now_ms = (uint64_t)(t * 1000.0 + 0.5);
        tick(f, now_ms);
        frame(f);
        status = wui_tk_script_runner_step(&runner, &f->surface, t, true, NULL);
    }
    wui_tk_script_runner_destroy(&runner);
    wui_tk_script_destroy(&script);
    return status;
}

static void script_test(void) {
    fixture f;
    fixture_init(&f, wui_tk_vec2i_make(400, 300));
    (void)button_at(&f, "Save the project", 10, 10);
    assert(run_script(&f, "hover 20 15\nwait 0.6\nexpect-tooltip ^Save 0.1\n", 1.0, 3.0) ==
           WUI_TK_SCRIPT_DONE);
    assert(shows(&f, "Save the project"));
    assert(run_script(&f, "expect-tooltip ^S[a-z]+ the (project|file)$ 0.1\n", 3.1, 3.5) ==
           WUI_TK_SCRIPT_DONE);
    assert(run_script(&f, "hover 300 250\nexpect-tooltip Save 0.3\n", 4.0, 6.0) ==
           WUI_TK_SCRIPT_FAILED);
    assert(!shown(&f));

    wui_tk_script script = {0};
    wui_tk_str error = {0};
    assert(wui_tk_script_parse(WUI_TK_LIT("expect-tooltip\n"), &script, &error) == WUI_TK_ERR_VALIDATION);
    wui_tk_script_destroy(&script);
    assert(wui_tk_script_parse(WUI_TK_LIT("expect-tooltip Clip [AB] 2.5\n"), &script, &error) == WUI_TK_OK);
    assert(script.count == 1u && script.commands[0].kind == WUI_TK_SCRIPT_EXPECT_TOOLTIP);
    assert(script.commands[0].seconds == 2.5);
    assert(wui_tk_str_eq(script.commands[0].text, WUI_TK_LIT("Clip [AB]")));
    wui_tk_script_destroy(&script);
    fixture_finish(&f);
}

int main(void) {
    api_test();
    delay_and_deadline_test();
    grace_period_test();
    hide_triggers_test();
    scrollbar_drag_test();
    disabled_owner_test();
    region_callback_test();
    owner_destroyed_test();
    placement_test();
    remeasure_test();
    parent_modal_test();
    view_test();
    accessibility_test();
    script_test();
    wui_tk_ui_shutdown();
    return 0;
}
