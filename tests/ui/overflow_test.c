#include "../../src/ui/ui_internal.h"

#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ui_test_helpers.h"
#include "wui_tk/audit.h"
#include "wui_tk/color.h"
#include "wui_tk/damage.h"
#include "wui_tk/scene.h"
#include "wui_tk/script.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

typedef struct probe {
    wui_tk_widget widget;
    wui_tk_vec2i preferred;
    int measures;
    int presses;
    bool consume_wheel;
} probe;

static wui_tk_vec2i probe_measure(const wui_tk_widget *widget, wui_tk_constraints constraints) {
    probe *p = WUI_TK_CONTAINER_OF((wui_tk_widget *)widget, probe, widget);
    p->measures++;
    return wui_tk_constraints_clamp(constraints, p->preferred);
}

static bool probe_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    probe *p = WUI_TK_CONTAINER_OF(widget, probe, widget);
    if (event->kind != WUI_TK_EVENT_POINTER) {
        return false;
    }
    if (event->data.pointer.kind == WUI_TK_POINTER_PRESS) {
        p->presses++;
    }
    return event->data.pointer.kind == WUI_TK_POINTER_SCROLL && p->consume_wheel;
}

static void probe_paint(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    (void)widget;
    (void)wui_tk_paint_rect(paint, wui_tk_paint_bounds(paint), wui_tk_rgba(10u, 20u, 30u, 255u));
}

static const wui_tk_widget_ops PROBE_OPS = {
    .name = "probe",
    .measure_px = probe_measure,
    .event_px = probe_event,
    .paint_px = probe_paint,
};

static void probe_init(probe *p, int w, int h) {
    memset(p, 0, sizeof(*p));
    wui_tk_widget_init(&p->widget, &PROBE_OPS, NULL);
    p->preferred = wui_tk_vec2i_make(w, h);
    assert(wui_tk_widget_set_class(&p->widget, "row") == WUI_TK_OK);
}

static wui_tk_widget *column(const char *class_name) {
    wui_tk_widget *box = wui_tk_column_new(NULL);
    assert(box);
    if (class_name) {
        assert(wui_tk_widget_set_class(box, class_name) == WUI_TK_OK);
    }
    return box;
}

static void show(wui_tk_surface *surface, wui_tk_widget *root, wui_tk_css_sheet *sheet, wui_tk_vec2i size) {
    ui_test_show(surface, root, sheet, size);
}

static void parse(wui_tk_css_sheet *sheet, const char *css) {
    ui_test_parse_css(sheet, css);
}

static bool pointer(wui_tk_surface *surface, uint32_t kind, int x, int y, uint32_t button) {
    return ui_test_pointer(surface, kind, x, y, button);
}

static bool wheel(wui_tk_surface *surface, int x, int y, uint32_t button, float delta, uint32_t mods) {
    return ui_test_wheel(surface, x, y, button, delta, mods);
}

static bool key(wui_tk_surface *surface, wui_tk_ui_key k) {
    return ui_test_key(surface, k);
}

typedef struct action_log {
    int count;
    wui_tk_widget *source;
    wui_tk_action last;
} action_log;

static bool log_action(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    action_log *log = (action_log *)userdata;
    if (action->kind == WUI_TK_ACTION_SCROLL) {
        log->count++;
        log->source = source;
        log->last = *action;
    }
    return false;
}

static bool vec_eq(wui_tk_vec2i v, int x, int y) {
    return ui_test_vec_is(v, x, y);
}

static void finish(wui_tk_surface *surface, wui_tk_widget *root, wui_tk_css_sheet *sheet) {
    ui_test_finish(surface, root, sheet);
}

/* A scroll container lays its children out at content size, moves them by the negated
   offset, and clamps the offset to the content after every layout. */
static void layout_offsets_and_clamping_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet, ".list { overflow-y: auto; padding: 5px; }");
    wui_tk_widget *list = column("list");
    probe rows[10];
    for (int i = 0; i < 10; i++) {
        probe_init(&rows[i], 50, 30);
        assert(wui_tk_widget_add_child(list, &rows[i].widget));
    }
    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(0, 40)) == WUI_TK_OK);
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 40));
    wui_tk_surface surface = { 0 };
    show(&surface, list, &sheet, wui_tk_vec2i_make(200, 100));
    /* The request made before the first layout survives because it fits the range. */
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 40));
    assert(rows[0].widget.bounds.y == 5 - 40);
    assert(rows[0].widget.bounds.height == 30);
    assert(vec_eq(wui_tk_rect2i_pos(wui_tk_widget_bounds(&rows[9].widget)), 5, 275 - 40));

    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(0, 50)) == WUI_TK_OK);
    assert(rows[0].widget.bounds.y == -45);
    assert(rows[0].widget.layout_bounds.y == -45.0f);
    /* x computes to auto as in CSS but has no overflow, and y clamps to content (310) minus
       viewport (100). */
    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(7, 1000)) == WUI_TK_OK);
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 210));
    assert(wui_tk_rect2i_end(rows[9].widget.bounds).y == 95);
    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(-5, -5)) == WUI_TK_OK);
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 0));
    assert(rows[0].widget.bounds.y == 5);

    /* Content that shrinks keeps the view valid. */
    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(0, 210)) == WUI_TK_OK);
    for (int i = 5; i < 10; i++) {
        wui_tk_widget_set_hidden(&rows[i].widget, true);
    }
    wui_tk_surface_prepare(&surface);
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 60));
    assert(rows[0].widget.bounds.y == 5 - 60);
    for (int i = 2; i < 5; i++) {
        wui_tk_widget_set_hidden(&rows[i].widget, true);
    }
    wui_tk_surface_prepare(&surface);
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 0));
    assert(rows[0].widget.bounds.y == 5);

    /* A request made while layout is pending waits for the new content size. */
    for (int i = 2; i < 10; i++) {
        wui_tk_widget_set_hidden(&rows[i].widget, false);
    }
    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(0, 1000)) == WUI_TK_OK);
    wui_tk_surface_prepare(&surface);
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 210));

    assert(wui_tk_widget_set_scroll_offset(NULL, wui_tk_vec2i_make(0, 1)) == WUI_TK_ERR_INVALID_ARG);
    assert(vec_eq(wui_tk_widget_scroll_offset(NULL), 0, 0));
    assert(vec_eq(wui_tk_widget_scroll_offset(&rows[0].widget), 0, 0));
    finish(&surface, list, &sheet);
}

/* Children of a scroll axis measure without the viewport limit; a percentage on that axis
   still resolves against the viewport. */
static void unconstrained_children_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet,
          ".list { overflow-y: auto; align-items: stretch; }"
          ".tall { height: 50%; }"
          ".strip { flex-direction: row; overflow-x: auto; height: 40px; }");
    wui_tk_widget *list = column("list");
    probe big, half;
    probe_init(&big, 50, 500);
    probe_init(&half, 50, 10);
    assert(wui_tk_widget_set_class(&half.widget, "tall") == WUI_TK_OK);
    wui_tk_widget *strip = column("strip");
    probe cells[3];
    assert(wui_tk_widget_add_child(list, &big.widget));
    assert(wui_tk_widget_add_child(list, &half.widget));
    assert(wui_tk_widget_add_child(list, strip));
    for (int i = 0; i < 3; i++) {
        probe_init(&cells[i], 80, 20);
        assert(wui_tk_widget_add_child(strip, &cells[i].widget));
    }
    wui_tk_surface surface = { 0 };
    show(&surface, list, &sheet, wui_tk_vec2i_make(100, 120));
    assert(big.widget.bounds.height == 500);
    assert(half.widget.bounds.height == 60);
    assert(strip->bounds.width == 100 && strip->bounds.height == 40);
    assert(cells[2].widget.bounds.x == 160 && cells[2].widget.bounds.width == 80);
    assert(wui_tk_widget_set_scroll_offset(strip, wui_tk_vec2i_make(1000, 0)) == WUI_TK_OK);
    assert(vec_eq(wui_tk_widget_scroll_offset(strip), 140, 0));
    assert(cells[0].widget.bounds.x == -140);
    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(0, 1000)) == WUI_TK_OK);
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 500 + 60 + 40 - 120));
    /* Scrolling the outer container moves the nested container and its children. */
    assert(strip->bounds.y == 560 - 480);
    assert(cells[0].widget.bounds.y == 80 && cells[0].widget.bounds.x == -140);
    finish(&surface, list, &sheet);
}

/* Hit testing and clipping follow the scrolled positions, and children scrolled out of the
   viewport do not take pointer input over neighboring widgets. */
static void hit_test_scrolled_child_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet, ".list { overflow-y: auto; height: 100px; }");
    wui_tk_widget *root = column(NULL);
    probe header;
    probe_init(&header, 200, 40);
    wui_tk_widget *list = column("list");
    probe rows[10];
    assert(wui_tk_widget_add_child(root, &header.widget));
    assert(wui_tk_widget_add_child(root, list));
    for (int i = 0; i < 10; i++) {
        probe_init(&rows[i], 150, 30);
        assert(wui_tk_widget_add_child(list, &rows[i].widget));
    }
    wui_tk_surface surface = { 0 };
    show(&surface, root, &sheet, wui_tk_vec2i_make(200, 140));
    assert(list->bounds.y == 40 && list->bounds.height == 100);
    assert(wui_tk_surface_hit_test(&surface, wui_tk_vec2i_make(10, 45)) == &rows[0].widget);
    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(0, 45)) == WUI_TK_OK);
    assert(wui_tk_surface_hit_test(&surface, wui_tk_vec2i_make(10, 10)) == &header.widget);
    assert(wui_tk_surface_hit_test(&surface, wui_tk_vec2i_make(10, 30)) == &header.widget);
    assert(wui_tk_surface_hit_test(&surface, wui_tk_vec2i_make(10, 60)) == &rows[2].widget);
    assert(vec_eq(wui_tk_rect2i_pos(wui_tk_widget_bounds(&rows[2].widget)), 0, 55));
    assert(pointer(&surface, WUI_TK_POINTER_PRESS, 10, 30, 0u) == false);
    assert(rows[0].presses == 0 && header.presses == 1);
    assert(pointer(&surface, WUI_TK_POINTER_PRESS, 10, 60, 0u) == false);
    assert(rows[2].presses == 1);
    finish(&surface, root, &sheet);
}

/* The wheel scrolls the innermost container that can still move and chains outward, after
   widgets under the pointer had the chance to consume it. */
static void wheel_chaining_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet, ".outer { overflow-y: auto; } .inner { overflow-y: auto; height: 60px; }");
    wui_tk_widget *outer = column("outer");
    wui_tk_widget *inner = column("inner");
    probe inner_rows[5], outer_rows[5];
    assert(wui_tk_widget_add_child(outer, inner));
    for (int i = 0; i < 5; i++) {
        probe_init(&inner_rows[i], 150, 30);
        probe_init(&outer_rows[i], 150, 30);
        assert(wui_tk_widget_add_child(inner, &inner_rows[i].widget));
        assert(wui_tk_widget_add_child(outer, &outer_rows[i].widget));
    }
    action_log log = { 0 };
    wui_tk_widget_set_action_handler(outer, log_action, &log);
    wui_tk_surface surface = { 0 };
    show(&surface, outer, &sheet, wui_tk_vec2i_make(200, 100));
    /* One wheel line scrolls three 16 px line heights. */
    assert(wheel(&surface, 10, 10, WUI_TK_POINTER_WHEEL_DOWN, -1.0f, 0u));
    assert(vec_eq(wui_tk_widget_scroll_offset(inner), 0, 48));
    assert(vec_eq(wui_tk_widget_scroll_offset(outer), 0, 0));
    assert(log.count == 1 && log.source == inner && vec_eq(log.last.pos, 0, 48));
    assert(log.last.id == 0 && log.last.index == 0 && log.last.arg == 0);
    assert(wheel(&surface, 10, 10, WUI_TK_POINTER_WHEEL_DOWN, -1.0f, 0u));
    assert(vec_eq(wui_tk_widget_scroll_offset(inner), 0, 90));
    assert(wheel(&surface, 10, 10, WUI_TK_POINTER_WHEEL_DOWN, -1.0f, 0u));
    assert(vec_eq(wui_tk_widget_scroll_offset(inner), 0, 90));
    assert(vec_eq(wui_tk_widget_scroll_offset(outer), 0, 48));
    assert(log.count == 3 && log.source == outer);
    assert(inner->bounds.y == -48);
    /* The inner container still sits under the pointer and can move up again. */
    assert(wheel(&surface, 10, 5, WUI_TK_POINTER_WHEEL_UP, 1.0f, 0u));
    assert(vec_eq(wui_tk_widget_scroll_offset(inner), 0, 42));
    assert(vec_eq(wui_tk_widget_scroll_offset(outer), 0, 48));
    /* Fractional precise deltas accumulate. */
    int before = wui_tk_widget_scroll_offset(outer).y;
    for (int i = 0; i < 4; i++) {
        assert(wheel(&surface, 10, 90, WUI_TK_POINTER_WHEEL_DOWN, -0.125f, 0u));
    }
    assert(wui_tk_widget_scroll_offset(outer).y == before + 24);
    /* A widget that consumes the wheel stops the container fallback. */
    outer_rows[3].consume_wheel = true;
    int count = log.count;
    wui_tk_rect2i last = wui_tk_widget_bounds(&outer_rows[3].widget);
    assert(last.y + 5 < 100);
    assert(wheel(&surface, 10, last.y + 5, WUI_TK_POINTER_WHEEL_DOWN, -1.0f, 0u));
    assert(log.count == count);
    assert(wui_tk_widget_scroll_offset(outer).y == before + 24);
    /* At the end of every container the wheel is not handled. */
    outer_rows[3].consume_wheel = false;
    assert(wui_tk_widget_set_scroll_offset(outer, wui_tk_vec2i_make(0, 1000)) == WUI_TK_OK);
    assert(wui_tk_widget_set_scroll_offset(inner, wui_tk_vec2i_make(0, 1000)) == WUI_TK_OK);
    assert(log.count == count);
    assert(!wheel(&surface, 10, 95, WUI_TK_POINTER_WHEEL_DOWN, -1.0f, 0u));
    finish(&surface, outer, &sheet);
}

/* A 200 x 100 surface whose root stacks a list of ten 30 px labels, which take no pointer
   input, under the widgets that a test adds. */
typedef struct covered_list {
    wui_tk_css_sheet sheet;
    wui_tk_surface surface;
    wui_tk_widget *root;
    wui_tk_widget *list;
} covered_list;

static void covered_list_init(covered_list *c) {
    memset(c, 0, sizeof(*c));
    parse(&c->sheet,
          ".list { overflow-y: auto; } .label { height: 30px; } .clipbox { overflow: hidden; }"
          ".fixed { height: 40px; } .layers { align-items: stretch; }");
    c->root = wui_tk_stack_new(NULL);
    c->list = column("list");
    assert(c->root && wui_tk_widget_set_class(c->root, "layers") == WUI_TK_OK);
    assert(wui_tk_widget_add_child(c->root, c->list));
    for (int i = 0; i < 10; i++) {
        wui_tk_label *label = wui_tk_label_new(c->list, "row");
        assert(label && wui_tk_widget_set_class(wui_tk_label_widget(label), "label") == WUI_TK_OK);
    }
    show(&c->surface, c->root, &c->sheet, wui_tk_vec2i_make(200, 100));
}

/* Sends a wheel-down event at (x, y) and returns the distance that the list scrolled, after
   which the list returns to its start. */
static int covered_list_wheel(covered_list *c, int x, int y) {
    wui_tk_surface_prepare(&c->surface);
    bool handled = wheel(&c->surface, x, y, WUI_TK_POINTER_WHEEL_DOWN, -1.0f, 0u);
    int moved = wui_tk_widget_scroll_offset(c->list).y;
    assert(handled == (moved != 0));
    assert(wui_tk_widget_set_scroll_offset(c->list, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
    return moved;
}

static bool top_half_hit(const wui_tk_widget *widget, wui_tk_vec2i pos) {
    return pos.y < widget->bounds.y + widget->bounds.height / 2;
}

static const wui_tk_widget_ops TOP_HALF_OPS = {
    .name = "top_half",
    .measure_px = probe_measure,
    .event_px = probe_event,
    .hit_test_px = top_half_hit,
};

/* The wheel passes through the widgets that a click passes through and stops at the widgets
   that take the click, whether they cover the list as an overlay or as a sibling. */
static void wheel_passes_through_passive_cover_test(bool overlay) {
    covered_list c;
    covered_list_init(&c);
    assert(covered_list_wheel(&c, 10, 10) == 48);

    wui_tk_widget *cover = column(NULL);
    probe card;
    probe_init(&card, 200, 40);
    assert(wui_tk_widget_set_class(&card.widget, "fixed") == WUI_TK_OK);
    assert(wui_tk_widget_add_child(cover, &card.widget));
    wui_tk_label *caption = wui_tk_label_new(cover, "caption");
    assert(caption);
    assert(overlay ? wui_tk_surface_add_overlay(&c.surface, cover)
                   : wui_tk_widget_add_child(c.root, cover));
    wui_tk_surface_prepare(&c.surface);
    assert(wui_tk_rect2i_eq(cover->bounds, wui_tk_rect2i_make(0, 0, 200, 100)));
    wui_tk_rect2i text = wui_tk_widget_bounds(wui_tk_label_widget(caption));
    assert(text.y == 40 && text.height > 0);

    /* The card takes the pointer; the caption and the empty area of the cover do not. */
    assert(wui_tk_surface_hit_test(&c.surface, wui_tk_vec2i_make(10, 10)) == &card.widget);
    assert(covered_list_wheel(&c, 10, 10) == 0);
    assert(covered_list_wheel(&c, text.x + 1, text.y + 1) == 48);
    assert(covered_list_wheel(&c, 10, 90) == 48);
    assert(wui_tk_scroll_bar_at(c.list, wui_tk_vec2i_make(198, 90), NULL));
    assert(covered_list_wheel(&c, 198, 90) == 48);

    /* A cover that clips but gives the user nothing to scroll is passive too. */
    assert(wui_tk_widget_set_class(cover, "clipbox") == WUI_TK_OK);
    assert(covered_list_wheel(&c, 10, 90) == 48);

    /* A scroll container takes the wheel without an event handler. */
    assert(wui_tk_widget_set_class(cover, "list") == WUI_TK_OK);
    assert(covered_list_wheel(&c, 10, 90) == 0);
    assert(wui_tk_widget_set_class(cover, NULL) == WUI_TK_OK);

    /* A tooltip makes the whole box of its widget take the pointer. */
    assert(wui_tk_widget_set_tooltip(cover, "tip") == WUI_TK_OK);
    assert(covered_list_wheel(&c, 10, 90) == 0);
    assert(wui_tk_widget_set_tooltip(cover, NULL) == WUI_TK_OK);

    /* A custom hit region blocks the wheel only inside the region. */
    assert(wui_tk_widget_remove_child(cover, &card.widget));
    wui_tk_widget_destroy(&card.widget);
    memset(&card, 0, sizeof(card));
    wui_tk_widget_init(&card.widget, &TOP_HALF_OPS, NULL);
    card.preferred = wui_tk_vec2i_make(200, 40);
    assert(wui_tk_widget_set_class(&card.widget, "fixed") == WUI_TK_OK);
    assert(wui_tk_widget_insert_child(cover, &card.widget, wui_tk_label_widget(caption)));
    wui_tk_surface_prepare(&c.surface);
    assert(card.widget.bounds.y == 0 && card.widget.bounds.height == 40);
    assert(covered_list_wheel(&c, 10, 10) == 0);
    assert(covered_list_wheel(&c, 10, 30) == 48);

    if (overlay) {
        assert(wui_tk_surface_remove_overlay(&c.surface, cover));
        wui_tk_widget_destroy(cover);
    }
    finish(&c.surface, c.root, &c.sheet);
}

/* An open modal without an event handler or scrolling overflow keeps the wheel away from the
   content behind it, inside and outside its bounds, and still scrolls its own content. */
static void wheel_stays_inside_passive_modal_test(bool overlay) {
    covered_list c;
    covered_list_init(&c);
    wui_tk_widget *modal = column("fixed");
    wui_tk_widget *pane = column("list");
    wui_tk_widget_set_modal(modal, true);
    wui_tk_widget_set_placement(
        modal, (wui_tk_placement){ .kind = WUI_TK_PLACE_CENTER, .y_fraction = 0.5f });
    wui_tk_widget_set_fixed_size(modal, wui_tk_vec2i_make(100, 40));
    wui_tk_widget_set_fixed_size(pane, wui_tk_vec2i_make(50, 40));
    for (int i = 0; i < 4; i++) {
        wui_tk_label *label = wui_tk_label_new(pane, "row");
        assert(label && wui_tk_widget_set_class(wui_tk_label_widget(label), "label") == WUI_TK_OK);
    }
    assert(wui_tk_widget_add_child(modal, pane));
    assert(overlay ? wui_tk_surface_add_overlay(&c.surface, modal)
                   : wui_tk_widget_add_child(c.root, modal));
    wui_tk_surface_prepare(&c.surface);
    assert(wui_tk_surface_has_modal(&c.surface));
    assert(wui_tk_rect2i_eq(modal->bounds, wui_tk_rect2i_make(50, 30, 100, 40)));
    assert(wui_tk_rect2i_eq(pane->bounds, wui_tk_rect2i_make(50, 30, 50, 40)));

    assert(covered_list_wheel(&c, 10, 10) == 0);
    assert(covered_list_wheel(&c, 140, 50) == 0);
    assert(wheel(&c.surface, 60, 50, WUI_TK_POINTER_WHEEL_DOWN, -1.0f, 0u));
    assert(vec_eq(wui_tk_widget_scroll_offset(pane), 0, 48));
    assert(vec_eq(wui_tk_widget_scroll_offset(c.list), 0, 0));

    if (overlay) {
        assert(wui_tk_surface_remove_overlay(&c.surface, modal));
        wui_tk_widget_destroy(modal);
    }
    finish(&c.surface, c.root, &c.sheet);
}

/* A captured pointer sends the wheel to the capturing widget first; when that widget does not
   consume it, the container under the pointer scrolls. */
static void wheel_with_captured_pointer_test(void) {
    covered_list c;
    covered_list_init(&c);
    probe owner;
    probe_init(&owner, 200, 20);
    wui_tk_widget_set_placement(
        &owner.widget, (wui_tk_placement){ .kind = WUI_TK_PLACE_AT });
    assert(wui_tk_widget_add_child(c.root, &owner.widget));
    wui_tk_surface_prepare(&c.surface);
    wui_tk_widget_capture_pointer(&owner.widget);
    assert(covered_list_wheel(&c, 10, 60) == 48);
    owner.consume_wheel = true;
    assert(wheel(&c.surface, 10, 60, WUI_TK_POINTER_WHEEL_DOWN, -1.0f, 0u));
    assert(vec_eq(wui_tk_widget_scroll_offset(c.list), 0, 0));
    wui_tk_widget_release_pointer(&owner.widget);
    finish(&c.surface, c.root, &c.sheet);
}

static bool pan(wui_tk_surface *surface, float dx, float dy) {
    wui_tk_ui_event ev = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_SCROLL, .pos = { 10, 10 },
        .scroll_x = dx, .scroll_y = -dy, .scroll_is_distance = true,
    }, 0);
    return wui_tk_surface_dispatch(surface, &ev);
}

static void diagonal_pan_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet, ".outer { overflow-y: auto; } .inner { overflow: auto; height: 50px; }"
                  ".wide { width: 360px; height: 180px; } .below { height: 160px; }");
    wui_tk_widget *outer = column("outer");
    wui_tk_widget *inner = column("inner");
    assert(wui_tk_widget_add_child(outer, inner));
    assert(wui_tk_widget_add_child(outer, column("below")));
    assert(wui_tk_widget_add_child(inner, column("wide")));
    action_log log = { 0 };
    wui_tk_widget_set_action_handler(outer, log_action, &log);
    wui_tk_surface surface = { 0 };
    show(&surface, outer, &sheet, wui_tk_vec2i_make(100, 90));

    /* Subpixel input stays in the inner viewport. Both axes move in one
       notification when they cross whole-pixel boundaries together. */
    assert(pan(&surface, 0.25f, 0.5f));
    assert(log.count == 0);
    for (int i = 0; i < 3; i++) assert(pan(&surface, 0.25f, 0.5f));
    assert(log.count == 2 && log.source == inner && vec_eq(log.last.pos, 1, 2));
    assert(vec_eq(wui_tk_widget_scroll_offset(outer), 0, 0));
    assert(pan(&surface, 12, 3));
    assert(log.count == 3 && vec_eq(log.last.pos, 13, 5));

    /* Only the axis at its limit bubbles, and a clipped fraction must
       not delay the first pixel of a reversal. */
    assert(pan(&surface, 0, 200.75f));
    assert(vec_eq(wui_tk_widget_scroll_offset(inner), 13, 130));
    assert(pan(&surface, 2, 4));
    assert(vec_eq(wui_tk_widget_scroll_offset(inner), 15, 130));
    assert(vec_eq(wui_tk_widget_scroll_offset(outer), 0, 4));
    assert(pan(&surface, -1, -1));
    assert(vec_eq(wui_tk_widget_scroll_offset(inner), 14, 129));
    assert(vec_eq(wui_tk_widget_scroll_offset(outer), 0, 4));
    assert(pan(&surface, 0.75f, 0.75f));
    assert(wui_tk_widget_set_scroll_offset(inner, wui_tk_vec2i_make(10, 10)) == WUI_TK_OK);
    assert(pan(&surface, 0.25f, 0.25f));
    assert(vec_eq(wui_tk_widget_scroll_offset(inner), 10, 10));
    finish(&surface, outer, &sheet);
}

/* Shift with a vertical wheel and a horizontal wheel scroll the x axis of a horizontal
   strip. */
static void horizontal_wheel_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet, ".strip { flex-direction: row; overflow-x: auto; }");
    wui_tk_widget *strip = column("strip");
    probe cells[3];
    for (int i = 0; i < 3; i++) {
        probe_init(&cells[i], 80, 30);
        assert(wui_tk_widget_add_child(strip, &cells[i].widget));
    }
    wui_tk_surface surface = { 0 };
    show(&surface, strip, &sheet, wui_tk_vec2i_make(100, 50));
    /* As in CSS, the visible y axis computes to auto. */
    assert(wui_tk_widget_overflow(strip, 1) == WUI_TK_CSS_OVERFLOW_AUTO);
    assert(wui_tk_widget_scroll_axes(strip) == (WUI_TK_SCROLL_AXIS_X | WUI_TK_SCROLL_AXIS_Y));
    assert(wui_tk_widget_clips(strip));
    assert(wheel(&surface, 10, 10, WUI_TK_POINTER_WHEEL_DOWN, -1.0f, WUI_TK_UI_MOD_SHIFT));
    assert(vec_eq(wui_tk_widget_scroll_offset(strip), 48, 0));
    assert(cells[0].widget.bounds.x == -48);
    assert(wheel(&surface, 10, 10, WUI_TK_POINTER_WHEEL_RIGHT, 1.0f, 0u));
    assert(vec_eq(wui_tk_widget_scroll_offset(strip), 96, 0));
    assert(wheel(&surface, 10, 10, WUI_TK_POINTER_WHEEL_UP, 1.0f, WUI_TK_UI_MOD_SHIFT));
    assert(vec_eq(wui_tk_widget_scroll_offset(strip), 48, 0));
    assert(wheel(&surface, 10, 10, WUI_TK_POINTER_WHEEL_LEFT, -1.0f, 0u));
    assert(vec_eq(wui_tk_widget_scroll_offset(strip), 0, 0));
    /* The cells fit the y axis, so a plain wheel has nothing to scroll. */
    assert(!wheel(&surface, 10, 10, WUI_TK_POINTER_WHEEL_DOWN, -1.0f, 0u));
    finish(&surface, strip, &sheet);
}

/* Dragging the thumb scrolls proportionally, pressing the track pages toward the pointer,
   and each bar keeps its own hover and active state. */
static void scrollbar_drag_and_page_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet, ".list { overflow: scroll; }");
    wui_tk_widget *list = column("list");
    probe rows[10];
    for (int i = 0; i < 10; i++) {
        probe_init(&rows[i], 50, 30);
        assert(wui_tk_widget_add_child(list, &rows[i].widget));
    }
    action_log log = { 0 };
    wui_tk_widget_set_action_handler(list, log_action, &log);
    wui_tk_surface surface = { 0 };
    show(&surface, list, &sheet, wui_tk_vec2i_make(200, 100));
    const wui_tk_widget_scroll *st = list->impl.scroll;
    assert(st && vec_eq(st->max, 0, 200));

    /* overflow: scroll shows both bars; the rendered idle vertical track is 8 px wide while
       its hit lane already spans the 12 px hover width. */
    wui_tk_scroll_hit hit = { 0 };
    assert(wui_tk_scroll_bar_at(list, wui_tk_vec2i_make(195, 50), &hit));
    assert(hit.widget == list && hit.axis == 1 && !hit.thumb);
    assert(wui_tk_scroll_bar_at(list, wui_tk_vec2i_make(195, 5), &hit) && hit.thumb);
    assert(wui_tk_scroll_bar_at(list, wui_tk_vec2i_make(50, 95), &hit) && hit.axis == 0);
    assert(wui_tk_scroll_bar_at(list, wui_tk_vec2i_make(190, 50), &hit) && hit.axis == 1);
    assert(!wui_tk_scroll_bar_at(list, wui_tk_vec2i_make(187, 50), &hit));

    wui_tk_debug_parts idle_parts = { 0 };
    wui_tk_debug_collect_parts(list, &idle_parts);
    bool idle_slim = false;
    for (int32_t i = 0; i < idle_parts.n; i++) {
        if (strcmp(idle_parts.items[i].name, "scrollbar") == 0 && idle_parts.items[i].index == 1) {
            assert(idle_parts.items[i].rect.width == 8);
            idle_slim = true;
        }
    }
    assert(idle_slim);
    wui_tk_debug_parts_free(&idle_parts);

    assert(!pointer(&surface, WUI_TK_POINTER_MOTION, 195, 50, 0u));
    assert(st->bar_state[1] == 1u && st->bar_state[0] == 0u);
    /* The hovered track grows visually to 12 px, keeping the pointer on it. */
    assert(wui_tk_scroll_bar_at(list, wui_tk_vec2i_make(190, 50), &hit) && hit.axis == 1);
    assert(!pointer(&surface, WUI_TK_POINTER_MOTION, 50, 96, 0u));
    assert(st->bar_state[1] == 0u && st->bar_state[0] == 1u);
    assert(!pointer(&surface, WUI_TK_POINTER_MOTION, 50, 50, 0u));
    assert(st->bar_state[1] == 0u && st->bar_state[0] == 0u);

    /* The track below the thumb pages down by the viewport height. */
    assert(pointer(&surface, WUI_TK_POINTER_PRESS, 195, 80, 0u));
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 100));
    assert(st->bar_state[1] == 2u);
    assert(log.count == 1 && vec_eq(log.last.pos, 0, 100));
    assert(pointer(&surface, WUI_TK_POINTER_RELEASE, 195, 80, 0u));
    assert(st->bar_state[1] == 1u);
    for (int i = 0; i < 10; i++) {
        assert(rows[i].presses == 0);
    }
    /* The track above the thumb pages up. */
    assert(pointer(&surface, WUI_TK_POINTER_PRESS, 195, 2, 0u));
    assert(pointer(&surface, WUI_TK_POINTER_RELEASE, 195, 2, 0u));
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 0));

    /* The 8 px horizontal bar leaves the vertical track a 92 px run, so the thumb is
       92 * 100 / 300 = 30 px long and travels 62 px over the 200 px range. */
    assert(pointer(&surface, WUI_TK_POINTER_PRESS, 195, 10, 0u));
    assert(surface.impl.scroll_drag == list && surface.impl.scroll_drag_thumb);
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 0));
    assert(pointer(&surface, WUI_TK_POINTER_MOTION, 195, 30, 0u));
    int dragged = wui_tk_widget_scroll_offset(list).y;
    assert(dragged == (20 * 200 + 31) / 62);
    assert(rows[0].widget.bounds.y == -dragged);
    /* The drag keeps the pointer even outside the bar and clamps at the end. */
    assert(pointer(&surface, WUI_TK_POINTER_MOTION, 20, 500, 0u));
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 200));
    assert(pointer(&surface, WUI_TK_POINTER_RELEASE, 20, 500, 0u));
    assert(surface.impl.scroll_drag == NULL);
    assert(st->bar_state[1] == 0u);
    for (int i = 0; i < 10; i++) {
        assert(rows[i].presses == 0);
    }
    /* A primary press during a drag whose release the host lost ends the drag and reaches
       the content. */
    assert(pointer(&surface, WUI_TK_POINTER_PRESS, 195, 80, 0u));
    assert(surface.impl.scroll_drag == list && surface.impl.scroll_drag_thumb);
    assert(!pointer(&surface, WUI_TK_POINTER_PRESS, 10, 10, 0u));
    assert(surface.impl.scroll_drag == NULL && st->bar_state[1] == 0u);
    assert(pointer(&surface, WUI_TK_POINTER_RELEASE, 10, 10, 0u) == false);
    /* Pointer presses outside the bars reach the content. */
    assert(!pointer(&surface, WUI_TK_POINTER_PRESS, 10, 10, 0u));
    assert(pointer(&surface, WUI_TK_POINTER_RELEASE, 10, 10, 0u) == false);
    int pressed = 0;
    for (int i = 0; i < 10; i++) {
        pressed += rows[i].presses;
    }
    assert(pressed == 2);

    /* The inspector reports both bars as parts indexed by axis. */
    wui_tk_debug_parts parts = { 0 };
    wui_tk_debug_collect_parts(list, &parts);
    int bars = 0;
    for (int32_t i = 0; i < parts.n; i++) {
        if (strcmp(parts.items[i].name, "scrollbar-thumb") == 0 && parts.items[i].index == 1) {
            assert(parts.items[i].rect.y == 62 && parts.items[i].rect.height == 30);
            bars++;
        } else if (strcmp(parts.items[i].name, "scrollbar") == 0) {
            bars++;
        }
    }
    assert(bars == 3);
    wui_tk_debug_parts_free(&parts);

    /* The scene draws the bars after the children in part scopes. */
    wui_tk_scene scene = { 0 };
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    bool thumb = false;
    for (uint32_t i = 0u; i < scene.op_count; i++) {
        const wui_tk_scene_op *op = &scene.ops[i];
        if (op->kind == WUI_TK_OP_RECT) {
            if (op->bounds_px.x >= 192 && op->bounds_px.height > 20 && op->bounds_px.height < 40) {
                thumb = true;
            }
        }
    }
    assert(thumb);
    wui_tk_scene_destroy(&scene);
    finish(&surface, list, &sheet);
}

/* Keyboard focus reveals the focused widget through every scrolling ancestor, and Page Up
   and Page Down scroll the container around the key target. */
static void focus_reveal_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet, ".outer { overflow-y: auto; } .inner { overflow-y: auto; height: 90px; }");
    wui_tk_widget *outer = column("outer");
    probe top;
    probe_init(&top, 50, 150);
    wui_tk_widget *inner = column("inner");
    probe rows[10];
    assert(wui_tk_widget_add_child(outer, &top.widget));
    assert(wui_tk_widget_add_child(outer, inner));
    for (int i = 0; i < 10; i++) {
        probe_init(&rows[i], 50, 30);
        wui_tk_widget_set_focusable(&rows[i].widget, true);
        assert(wui_tk_widget_add_child(inner, &rows[i].widget));
    }
    action_log log = { 0 };
    wui_tk_widget_set_action_handler(outer, log_action, &log);
    wui_tk_surface surface = { 0 };
    show(&surface, outer, &sheet, wui_tk_vec2i_make(200, 100));
    wui_tk_surface_focus(&surface, &rows[8].widget);
    /* The inner container scrolls the row into its viewport first, then the outer one
       scrolls the inner container's view of the row into the window. */
    assert(vec_eq(wui_tk_widget_scroll_offset(inner), 0, 270 - 90));
    wui_tk_rect2i r = wui_tk_widget_bounds(&rows[8].widget);
    assert(r.y >= 0 && wui_tk_rect2i_end(r).y <= 100);
    assert(wui_tk_rect2i_end(r).y == wui_tk_rect2i_end(inner->bounds).y);
    assert(log.count == 0);
    wui_tk_surface_focus(&surface, &rows[0].widget);
    r = wui_tk_widget_bounds(&rows[0].widget);
    assert(vec_eq(wui_tk_widget_scroll_offset(inner), 0, 0));
    assert(r.y >= 0 && wui_tk_rect2i_end(r).y <= 100);

    /* A request made with layout pending applies after the next layout. */
    probe extra;
    probe_init(&extra, 50, 30);
    assert(wui_tk_widget_add_child(inner, &extra.widget));
    assert(wui_tk_widget_scroll_into_view(&extra.widget) == WUI_TK_OK);
    assert(surface.impl.reveal == &extra.widget);
    wui_tk_surface_prepare(&surface);
    assert(surface.impl.reveal == NULL);
    r = wui_tk_widget_bounds(&extra.widget);
    assert(r.y >= 0 && wui_tk_rect2i_end(r).y <= 100);
    assert(vec_eq(wui_tk_widget_scroll_offset(inner), 0, 330 - 90));
    assert(log.count == 0);
    probe detached;
    probe_init(&detached, 1, 1);
    assert(wui_tk_widget_scroll_into_view(&detached.widget) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_widget_scroll_into_view(NULL) == WUI_TK_ERR_INVALID_ARG);
    wui_tk_widget_destroy(&detached.widget);

    /* Page Down scrolls the innermost container around the focused row that can move. */
    assert(wui_tk_surface_focused(&surface) == &rows[0].widget);
    assert(wui_tk_widget_set_scroll_offset(inner, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
    int outer_before = wui_tk_widget_scroll_offset(outer).y;
    assert(key(&surface, WUI_TK_UI_KEY_PAGE_DOWN));
    assert(vec_eq(wui_tk_widget_scroll_offset(inner), 0, 90));
    assert(wui_tk_widget_scroll_offset(outer).y == outer_before);
    assert(log.count == 1 && log.source == inner);
    assert(key(&surface, WUI_TK_UI_KEY_PAGE_UP));
    assert(vec_eq(wui_tk_widget_scroll_offset(inner), 0, 0));
    assert(log.count == 2);
    finish(&surface, outer, &sheet);
}

typedef struct timeline {
    wui_tk_widget widget;
    probe marker;
    wui_tk_vec2i content;
    wui_tk_vec2i painted_offset;
    int paints;
} timeline;

static void timeline_layout(wui_tk_widget *widget, wui_tk_rect2i bounds) {
    timeline *t = WUI_TK_CONTAINER_OF(widget, timeline, widget);
    wui_tk_widget_place(&t->marker.widget, wui_tk_rect2i_make(bounds.x + 500, bounds.y + 10, 40, 20));
}

static wui_tk_vec2i timeline_content(const wui_tk_widget *widget) {
    const timeline *t = WUI_TK_CONTAINER_OF(widget, const timeline, widget);
    return t->content;
}

static void timeline_paint(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    timeline *t = WUI_TK_CONTAINER_OF((wui_tk_widget *)widget, timeline, widget);
    t->painted_offset = wui_tk_widget_scroll_offset(widget);
    t->paints++;
    (void)wui_tk_paint_rect(paint, wui_tk_rect2i_make(1, 2, 3, 4), wui_tk_rgba(1u, 2u, 3u, 255u));
}

static const wui_tk_widget_ops TIMELINE_OPS = {
    .name = "timeline",
    .layout_px = timeline_layout,
    .paint_px = timeline_paint,
    .content_size_px = timeline_content,
};

/* A widget that paints its own large content reports its size, reads the offset in paint,
   and paints the visible range itself; only its children move. */
static void virtual_content_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet, ".timeline { overflow-x: auto; }");
    timeline t = { 0 };
    wui_tk_widget_init(&t.widget, &TIMELINE_OPS, NULL);
    assert(wui_tk_widget_set_class(&t.widget, "timeline") == WUI_TK_OK);
    probe_init(&t.marker, 40, 20);
    assert(wui_tk_widget_add_child(&t.widget, &t.marker.widget));
    t.content = wui_tk_vec2i_make(2000, 50);
    wui_tk_surface surface = { 0 };
    show(&surface, &t.widget, &sheet, wui_tk_vec2i_make(200, 100));
    assert(t.widget.impl.scroll && vec_eq(t.widget.impl.scroll->max, 1800, 0));
    assert(t.marker.widget.bounds.x == 500);
    assert(wui_tk_widget_set_scroll_offset(&t.widget, wui_tk_vec2i_make(300, 0)) == WUI_TK_OK);
    assert(t.marker.widget.bounds.x == 200 && t.marker.widget.bounds.y == 10);
    assert(t.widget.bounds.x == 0);

    wui_tk_scene scene = { 0 };
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(vec_eq(t.painted_offset, 300, 0));
    assert(scene.op_count >= 1u && scene.ops[0].kind == WUI_TK_OP_RECT);
    assert(scene.ops[0].bounds_px.x == 1 && scene.ops[0].bounds_px.y == 2);

    /* A layout pass keeps the marker scrolled. */
    wui_tk_widget_invalidate_flags(&t.widget, WUI_TK_WIDGET_INVALIDATE_LAYOUT);
    wui_tk_surface_prepare(&surface);
    assert(t.marker.widget.bounds.x == 200);
    assert(wui_tk_widget_set_scroll_offset(&t.widget, wui_tk_vec2i_make(5000, 9)) == WUI_TK_OK);
    assert(vec_eq(wui_tk_widget_scroll_offset(&t.widget), 1800, 0));
    assert(t.marker.widget.bounds.x == 500 - 1800);
    /* Content that shrinks clamps on the next layout. */
    t.content = wui_tk_vec2i_make(1000, 50);
    wui_tk_widget_invalidate_flags(&t.widget, WUI_TK_WIDGET_INVALIDATE_LAYOUT);
    wui_tk_surface_prepare(&surface);
    assert(vec_eq(wui_tk_widget_scroll_offset(&t.widget), 800, 0));
    assert(t.marker.widget.bounds.x == 500 - 800);
    /* The wheel scrolls the virtual content too. */
    assert(wheel(&surface, 50, 50, WUI_TK_POINTER_WHEEL_UP, 1.0f, WUI_TK_UI_MOD_SHIFT));
    assert(vec_eq(wui_tk_widget_scroll_offset(&t.widget), 800 - 48, 0));
    wui_tk_scene_destroy(&scene);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&t.widget);
    wui_tk_css_sheet_clear(&sheet);
}

static bool damage_within(const wui_tk_damage *damage, wui_tk_rect2i r) {
    if (wui_tk_damage_is_all(damage)) {
        return false;
    }
    for (int32_t i = 0; i < damage->count; i++) {
        wui_tk_rect2i d = damage->rects[i];
        if (d.x < r.x || d.y < r.y ||
            wui_tk_rect2i_end(d).x > wui_tk_rect2i_end(r).x ||
            wui_tk_rect2i_end(d).y > wui_tk_rect2i_end(r).y) {
            return false;
        }
    }
    return true;
}

static wui_tk_damage track(wui_tk_damage_tracker *tracker, wui_tk_scene *scene, wui_tk_surface *surface) {
    assert(wui_tk_surface_build_scene(surface, scene) == WUI_TK_OK);
    wui_tk_damage damage;
    wui_tk_damage_track(tracker, scene, &damage);
    return damage;
}

/* Scrolling one container damages only its viewport, and its scrolled-out children emit no
   scene operations. */
static void damage_on_scroll_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet, ".list { overflow-y: auto; height: 100px; border: 2px #ff0000; }");
    wui_tk_widget *root = column(NULL);
    probe header;
    probe_init(&header, 200, 50);
    wui_tk_widget *list = column("list");
    probe rows[20];
    assert(wui_tk_widget_add_child(root, &header.widget));
    assert(wui_tk_widget_add_child(root, list));
    for (int i = 0; i < 20; i++) {
        probe_init(&rows[i], 150, 30);
        assert(wui_tk_widget_add_child(list, &rows[i].widget));
    }
    wui_tk_surface surface = { 0 };
    show(&surface, root, &sheet, wui_tk_vec2i_make(200, 200));
    wui_tk_damage_tracker tracker = { 0 };
    wui_tk_scene scene = { 0 };
    wui_tk_damage d = track(&tracker, &scene, &surface);
    assert(wui_tk_damage_is_all(&d));
    d = track(&tracker, &scene, &surface);
    assert(wui_tk_damage_is_empty(&d));
    /* Four rows overlap the 96 px viewport, so the others emit nothing. */
    uint32_t rects = 0u;
    for (uint32_t i = 0u; i < scene.op_count; i++) {
        if (scene.ops[i].kind == WUI_TK_OP_RECT && scene.ops[i].bounds_px.width == 150) {
            rects++;
        }
    }
    assert(rects == 4u);

    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(0, 30)) == WUI_TK_OK);
    d = track(&tracker, &scene, &surface);
    assert(!wui_tk_damage_is_empty(&d));
    wui_tk_rect2i viewport = wui_tk_rect2i_make(2, 52, 196, 96);
    assert(damage_within(&d, viewport));
    assert(!wui_tk_damage_intersects(&d, header.widget.bounds));
    d = track(&tracker, &scene, &surface);
    assert(wui_tk_damage_is_empty(&d));
    wui_tk_damage_tracker_destroy(&tracker);
    wui_tk_scene_destroy(&scene);
    finish(&surface, root, &sheet);
}

/* Returns true when the last clip that the scene of surface pushes is rect. */
static bool last_clip_is(wui_tk_surface *surface, wui_tk_rect2i rect) {
    wui_tk_scene scene = { 0 };
    assert(wui_tk_surface_build_scene(surface, &scene) == WUI_TK_OK);
    bool match = false;
    for (uint32_t i = 0u; i < scene.op_count; i++) {
        if (scene.ops[i].kind == WUI_TK_OP_PUSH_CLIP) {
            match = wui_tk_rect2i_eq(scene.ops[i].bounds_px, rect);
        }
    }
    wui_tk_scene_destroy(&scene);
    return match;
}

static int scrollbar_parts(wui_tk_widget *widget) {
    wui_tk_debug_parts parts = { 0 };
    wui_tk_debug_collect_parts(widget, &parts);
    int bars = 0;
    for (int32_t i = 0; i < parts.n; i++) {
        if (strncmp(parts.items[i].name, "scrollbar", 9) == 0) {
            bars++;
        }
    }
    wui_tk_debug_parts_free(&parts);
    return bars;
}

/* overflow: hidden and overflow: clip clip children to the padding box. As in CSS, hidden
   makes a scroll container that the application and reveal scroll but the user does not,
   while clip never scrolls. The rows of the hidden box keep their content height as items of
   a scroll container; the clip box is not one, and outside scroll containers wui_tk lets flex
   items shrink below their content, so its rows set flex-shrink: 0. */
static void hidden_and_clip_test(void) {
    static const char *const values[2] = { "hidden", "clip" };
    for (int v = 0; v < 2; v++) {
        bool hidden = v == 0;
        char css[160];
        snprintf(css, sizeof(css),
                 ".box { overflow: %s; width: 200px; height: 60px; border: 3px #00ff00; }%s",
                 values[v], hidden ? "" : ".row { flex-shrink: 0; }");
        wui_tk_css_sheet sheet = { 0 };
        parse(&sheet, css);
        wui_tk_widget *root = column(NULL);
        wui_tk_widget *box = column("box");
        probe rows[5], below;
        probe_init(&below, 50, 40);
        assert(wui_tk_widget_add_child(root, box));
        assert(wui_tk_widget_add_child(root, &below.widget));
        for (int i = 0; i < 5; i++) {
            probe_init(&rows[i], 180, 30);
            assert(wui_tk_widget_add_child(box, &rows[i].widget));
        }
        wui_tk_surface surface = { 0 };
        show(&surface, root, &sheet, wui_tk_vec2i_make(200, 100));
        assert(wui_tk_widget_scroll_axes(box) ==
               (hidden ? (WUI_TK_SCROLL_AXIS_X | WUI_TK_SCROLL_AXIS_Y) : 0u));
        assert(wui_tk_widget_user_scroll_axes(box) == 0u);
        assert(wui_tk_widget_clips(box));
        assert(box->bounds.height == 60 && rows[0].widget.bounds.y == 3);
        for (int i = 0; i < 5; i++) {
            assert(rows[i].widget.bounds.height == 30);
        }
        /* Rows that overflow the padding box are neither hit nor painted outside it. */
        assert(wui_tk_surface_hit_test(&surface, wui_tk_vec2i_make(150, 50)) == &rows[1].widget);
        assert(wui_tk_rect2i_contains(rows[2].widget.bounds, wui_tk_vec2i_make(150, 70)));
        assert(wui_tk_surface_hit_test(&surface, wui_tk_vec2i_make(150, 70)) == NULL);
        assert(wui_tk_surface_hit_test(&surface, wui_tk_vec2i_make(10, 70)) == &below.widget);
        assert(last_clip_is(&surface, wui_tk_rect2i_make(3, 3, 194, 54)));
        /* Neither value shows scrollbars or scrolls for the wheel. */
        assert(scrollbar_parts(box) == 0);
        assert(!wheel(&surface, 10, 10, WUI_TK_POINTER_WHEEL_DOWN, -1.0f, 0u));
        assert(rows[0].widget.bounds.y == 3);
        assert(wui_tk_widget_set_scroll_offset(box, wui_tk_vec2i_make(0, 20)) == WUI_TK_OK);
        if (hidden) {
            assert(vec_eq(wui_tk_widget_scroll_offset(box), 0, 20));
            assert(rows[0].widget.bounds.y == 3 - 20);
            assert(wui_tk_widget_scroll_into_view(&rows[4].widget) == WUI_TK_OK);
            assert(wui_tk_rect2i_end(rows[4].widget.bounds).y == 57);
        } else {
            assert(vec_eq(wui_tk_widget_scroll_offset(box), 0, 0));
            assert(rows[0].widget.bounds.y == 3);
            assert(wui_tk_widget_scroll_into_view(&rows[4].widget) == WUI_TK_OK);
            assert(rows[0].widget.bounds.y == 3);
        }
        finish(&surface, root, &sheet);
    }
}

/* As in CSS, visible computes to auto and clip to hidden when the other axis is hidden,
   scroll, or auto, while clip next to visible clips only its own axis. */
static void computed_overflow_test(void) {
    static const struct {
        const char *css;
        wui_tk_css_overflow x;
        wui_tk_css_overflow y;
    } cases[] = {
        { "overflow-y: auto;", WUI_TK_CSS_OVERFLOW_AUTO, WUI_TK_CSS_OVERFLOW_AUTO },
        { "overflow-x: scroll;", WUI_TK_CSS_OVERFLOW_SCROLL, WUI_TK_CSS_OVERFLOW_AUTO },
        { "overflow-x: hidden;", WUI_TK_CSS_OVERFLOW_HIDDEN, WUI_TK_CSS_OVERFLOW_AUTO },
        { "overflow: clip auto;", WUI_TK_CSS_OVERFLOW_HIDDEN, WUI_TK_CSS_OVERFLOW_AUTO },
        { "overflow: visible clip;", WUI_TK_CSS_OVERFLOW_VISIBLE, WUI_TK_CSS_OVERFLOW_CLIP },
        { "overflow: clip;", WUI_TK_CSS_OVERFLOW_CLIP, WUI_TK_CSS_OVERFLOW_CLIP },
        { "padding: 0px;", WUI_TK_CSS_OVERFLOW_VISIBLE, WUI_TK_CSS_OVERFLOW_VISIBLE },
    };
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char css[96];
        snprintf(css, sizeof(css), ".box { %s }", cases[i].css);
        wui_tk_css_sheet sheet = { 0 };
        parse(&sheet, css);
        wui_tk_widget *box = column("box");
        wui_tk_surface surface = { 0 };
        show(&surface, box, &sheet, wui_tk_vec2i_make(100, 100));
        assert(wui_tk_widget_overflow(box, 0) == cases[i].x);
        assert(wui_tk_widget_overflow(box, 1) == cases[i].y);
        finish(&surface, box, &sheet);
    }

    /* overflow-x: clip with a visible y axis clips horizontally only. */
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet, ".box { overflow-x: clip; width: 100px; height: 40px; } .row { flex-shrink: 0; }");
    wui_tk_widget *root = column(NULL);
    wui_tk_widget *box = column("box");
    probe wide, tall;
    probe_init(&wide, 150, 20);
    probe_init(&tall, 50, 60);
    assert(wui_tk_widget_add_child(root, box));
    assert(wui_tk_widget_add_child(box, &wide.widget));
    assert(wui_tk_widget_add_child(box, &tall.widget));
    wui_tk_surface surface = { 0 };
    show(&surface, root, &sheet, wui_tk_vec2i_make(200, 200));
    assert(wui_tk_widget_scroll_axes(box) == 0u && wui_tk_widget_clips(box));
    assert(wui_tk_surface_hit_test(&surface, wui_tk_vec2i_make(90, 10)) == &wide.widget);
    assert(wui_tk_surface_hit_test(&surface, wui_tk_vec2i_make(120, 10)) == NULL);
    assert(tall.widget.bounds.y == 20 && tall.widget.bounds.height == 60);
    assert(wui_tk_surface_hit_test(&surface, wui_tk_vec2i_make(10, 70)) == &tall.widget);
    wui_tk_rect2i clip = wui_tk_widget_clip_rect(box);
    assert(clip.x == 0 && clip.width == 100 && clip.y < -1000000 && clip.height > 2000000);
    finish(&surface, root, &sheet);
}

typedef struct clipper {
    wui_tk_widget widget;
    probe child;
} clipper;

static wui_tk_vec2i clipper_measure(const wui_tk_widget *widget, wui_tk_constraints constraints) {
    (void)widget;
    return wui_tk_constraints_clamp(constraints, wui_tk_vec2i_make(100, 50));
}

static void clipper_layout(wui_tk_widget *widget, wui_tk_rect2i bounds) {
    clipper *c = WUI_TK_CONTAINER_OF(widget, clipper, widget);
    wui_tk_widget_place(&c->child.widget, wui_tk_rect2i_make(
        bounds.x - 30, bounds.y + bounds.height - 10, bounds.width + 60, 40));
}

static const wui_tk_widget_ops CLIPPER_OPS = {
    .name = "clipper",
    .measure_px = clipper_measure,
    .layout_px = clipper_layout,
    .clip_children = true,
};

/* A widget with ops->clip_children keeps clipping its children to its bounds on the axis
   that overflow: clip leaves visible, while overflow: clip narrows the other axis to the
   padding box. */
static void clip_children_with_clip_axis_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet, ".clipper { border: 2px #ff0000; } .axis { overflow-x: clip; }");
    wui_tk_widget *root = column(NULL);
    clipper c;
    memset(&c, 0, sizeof(c));
    wui_tk_widget_init(&c.widget, &CLIPPER_OPS, NULL);
    assert(wui_tk_widget_set_class(&c.widget, "clipper") == WUI_TK_OK);
    probe_init(&c.child, 160, 40);
    assert(wui_tk_widget_add_child(&c.widget, &c.child.widget));
    assert(wui_tk_widget_add_child(root, &c.widget));
    wui_tk_surface surface = { 0 };
    show(&surface, root, &sheet, wui_tk_vec2i_make(300, 300));
    wui_tk_surface_prepare(&surface);
    assert(wui_tk_rect2i_eq(c.widget.bounds, wui_tk_rect2i_make(0, 0, 100, 50)));
    assert(wui_tk_rect2i_eq(c.child.widget.bounds, wui_tk_rect2i_make(-30, 40, 160, 40)));
    assert(wui_tk_rect2i_eq(wui_tk_widget_clip_rect(&c.widget), c.widget.bounds));
    assert(wui_tk_surface_hit_test(&surface, wui_tk_vec2i_make(1, 45)) == &c.child.widget);

    assert(wui_tk_widget_set_class(&c.widget, "clipper axis") == WUI_TK_OK);
    wui_tk_surface_prepare(&surface);
    assert(wui_tk_widget_scroll_axes(&c.widget) == 0u);
    wui_tk_rect2i clip = wui_tk_rect2i_make(2, 0, 96, 50);
    assert(wui_tk_rect2i_eq(wui_tk_widget_clip_rect(&c.widget), clip));
    assert(wui_tk_surface_hit_test(&surface, wui_tk_vec2i_make(10, 45)) == &c.child.widget);
    assert(wui_tk_surface_hit_test(&surface, wui_tk_vec2i_make(10, 70)) != &c.child.widget);
    assert(wui_tk_surface_hit_test(&surface, wui_tk_vec2i_make(1, 45)) != &c.child.widget);
    assert(last_clip_is(&surface, clip));
    wui_tk_surface_destroy(&surface);
    (void)wui_tk_widget_remove_child(root, &c.widget);
    wui_tk_widget_destroy(&c.widget);
    wui_tk_widget_destroy(root);
    wui_tk_css_sheet_clear(&sheet);
}

/* overflow: hidden does not take user scrolling: the wheel and Page Down over a hidden box
   scroll its overflow-y: auto ancestor, while focus reveal scrolls the hidden box first and
   then the ancestor. */
static void hidden_inside_auto_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet, ".outer { overflow-y: auto; } .clipbox { overflow: hidden; height: 60px; }");
    wui_tk_widget *outer = column("outer");
    probe top, inner[5], after[5];
    probe_init(&top, 150, 60);
    assert(wui_tk_widget_add_child(outer, &top.widget));
    wui_tk_widget *box = column("clipbox");
    assert(wui_tk_widget_add_child(outer, box));
    for (int i = 0; i < 5; i++) {
        probe_init(&inner[i], 150, 30);
        wui_tk_widget_set_focusable(&inner[i].widget, true);
        assert(wui_tk_widget_add_child(box, &inner[i].widget));
        probe_init(&after[i], 150, 30);
        assert(wui_tk_widget_add_child(outer, &after[i].widget));
    }
    wui_tk_surface surface = { 0 };
    show(&surface, outer, &sheet, wui_tk_vec2i_make(200, 100));
    assert(box->impl.scroll && vec_eq(box->impl.scroll->max, 0, 150 - 60));
    assert(outer->impl.scroll && vec_eq(outer->impl.scroll->max, 0, 270 - 100));

    assert(wheel(&surface, 10, 70, WUI_TK_POINTER_WHEEL_DOWN, -1.0f, 0u));
    assert(vec_eq(wui_tk_widget_scroll_offset(outer), 0, 48));
    assert(vec_eq(wui_tk_widget_scroll_offset(box), 0, 0));
    assert(wui_tk_widget_set_scroll_offset(outer, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);

    wui_tk_surface_focus(&surface, &inner[0].widget);
    assert(vec_eq(wui_tk_widget_scroll_offset(outer), 0, 0));
    assert(key(&surface, WUI_TK_UI_KEY_PAGE_DOWN));
    assert(vec_eq(wui_tk_widget_scroll_offset(outer), 0, 100));
    assert(vec_eq(wui_tk_widget_scroll_offset(box), 0, 0));
    assert(wui_tk_widget_set_scroll_offset(outer, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);

    /* The last row ends at 150 in the box, so the box scrolls by 150 - 60, which moves the
       row to 90..120, and the outer container then scrolls the row's lower 20 px into view. */
    wui_tk_surface_focus(&surface, &inner[4].widget);
    assert(vec_eq(wui_tk_widget_scroll_offset(box), 0, 90));
    assert(vec_eq(wui_tk_widget_scroll_offset(outer), 0, 20));
    assert(wui_tk_rect2i_end(inner[4].widget.bounds).y == 100);
    finish(&surface, outer, &sheet);
}

/* A vertical list keeps wrapping its rows to the viewport although its x axis computes to
   auto, and only a row wider than the viewport makes it scroll horizontally, as in CSS. */
static void cross_axis_fills_viewport_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet,
          ".list { overflow-y: auto; align-items: stretch; width: 120px; height: 80px; }"
          ".wide { width: 300px; }");
    wui_tk_widget *root = column(NULL);
    wui_tk_widget *list = column("list");
    assert(wui_tk_widget_add_child(root, list));
    wui_tk_label *label = wui_tk_label_new(list, "one two three four five six seven eight nine ten");
    assert(label);
    probe rows[4];
    for (int i = 0; i < 4; i++) {
        probe_init(&rows[i], 50, 30);
        assert(wui_tk_widget_add_child(list, &rows[i].widget));
    }
    wui_tk_surface surface = { 0 };
    show(&surface, root, &sheet, wui_tk_vec2i_make(200, 200));
    wui_tk_rect2i text = wui_tk_widget_bounds(wui_tk_label_widget(label));
    assert(text.width == 120 && text.height > wui_tk_widget_cell_h(list));
    assert(rows[0].widget.bounds.width == 120);
    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(500, 0)) == WUI_TK_OK);
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 0));
    assert(scrollbar_parts(list) == 2);

    /* A row wider than the viewport extends the horizontal scroll range. */
    assert(wui_tk_widget_set_class(&rows[3].widget, "wide") == WUI_TK_OK);
    wui_tk_surface_prepare(&surface);
    assert(rows[3].widget.bounds.width == 300 && rows[0].widget.bounds.width == 120);
    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(500, 0)) == WUI_TK_OK);
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 300 - 120, 0));
    assert(rows[0].widget.bounds.x == -180);
    assert(wheel(&surface, 10, 10, WUI_TK_POINTER_WHEEL_LEFT, -1.0f, 0u));
    assert(wui_tk_widget_scroll_offset(list).x == 180 - 48);
    finish(&surface, root, &sheet);
}

/* Scrolling a long list runs no measure pass, and wheel input refreshes hover for the
   content that moved under the pointer. */
static void scrolling_skips_measure_test(void) {
    enum { ROWS = 3000 };
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet, ".list { overflow-y: auto; }");
    wui_tk_widget *list = column("list");
    static probe rows[ROWS];
    for (int i = 0; i < ROWS; i++) {
        probe_init(&rows[i], 150, 20);
        assert(wui_tk_widget_add_child(list, &rows[i].widget));
    }
    wui_tk_surface surface = { 0 };
    show(&surface, list, &sheet, wui_tk_vec2i_make(200, 300));
    wui_tk_scene scene = { 0 };
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    for (int i = 0; i < ROWS; i++) {
        rows[i].measures = 0;
    }
    for (int step = 0; step < 40; step++) {
        assert(wheel(&surface, 20, 150, WUI_TK_POINTER_WHEEL_DOWN, -1.0f, 0u));
        assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
        assert(scene.op_count < 64u);
    }
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 40 * 48));
    int measures = 0;
    for (int i = 0; i < ROWS; i++) {
        measures += rows[i].measures;
    }
    assert(measures == 0);
    assert(!wui_tk_widget_needs_layout(list));
    /* The row now under the pointer became the hovered widget. */
    int under = (40 * 48 + 150) / 20;
    assert(surface.impl.hovered == &rows[under].widget);
    wui_tk_scene_destroy(&scene);
    finish(&surface, list, &sheet);
}

/* A dropdown popup follows its anchor when a scroll container moves it and closes when the
   anchor leaves the container's viewport. */
static void dropdown_follows_scroll_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet, ".list { overflow-y: auto; }");
    wui_tk_widget *list = column("list");
    probe top;
    probe_init(&top, 50, 60);
    assert(wui_tk_widget_add_child(list, &top.widget));
    wui_tk_dropdown *dropdown = wui_tk_dropdown_new(list);
    assert(dropdown);
    static const wui_tk_dropdown_item items[] = { { .label = "first" }, { .label = "second" } };
    assert(wui_tk_dropdown_set_items(dropdown, items, 2u) == WUI_TK_OK);
    probe rest[20];
    for (int i = 0; i < 20; i++) {
        probe_init(&rest[i], 50, 50);
        assert(wui_tk_widget_add_child(list, &rest[i].widget));
    }
    wui_tk_surface surface = { 0 };
    show(&surface, list, &sheet, wui_tk_vec2i_make(400, 700));
    assert(wui_tk_dropdown_open(dropdown));
    wui_tk_surface_prepare(&surface);
    int before = dropdown->panel.widget.bounds.y;
    assert(before >= wui_tk_rect2i_end(dropdown->widget.bounds).y);
    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(0, 20)) == WUI_TK_OK);
    wui_tk_surface_prepare(&surface);
    assert(wui_tk_dropdown_is_open(dropdown));
    assert(dropdown->panel.widget.bounds.y == before - 20);
    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(0, 200)) == WUI_TK_OK);
    wui_tk_surface_prepare(&surface);
    assert(!wui_tk_dropdown_is_open(dropdown));
    finish(&surface, list, &sheet);
}

/* The scrollview keeps managing its own scrolling even though the theme sheet gives it
   overflow: auto. */
static void scrollview_unchanged_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet, "scrollview { overflow: auto; }");
    wui_tk_scrollview *sv = wui_tk_scrollview_new(NULL);
    assert(sv);
    wui_tk_widget *content = column(NULL);
    probe rows[10];
    assert(wui_tk_widget_add_child(wui_tk_scrollview_widget(sv), content));
    for (int i = 0; i < 10; i++) {
        probe_init(&rows[i], 50, 30);
        assert(wui_tk_widget_add_child(content, &rows[i].widget));
    }
    wui_tk_surface surface = { 0 };
    show(&surface, wui_tk_scrollview_widget(sv), &sheet, wui_tk_vec2i_make(200, 100));
    assert(wui_tk_widget_scroll_axes(wui_tk_scrollview_widget(sv)) == 0u);
    assert(wui_tk_scrollview_content_height(sv) == 300);
    wui_tk_scrollview_scroll_to(sv, 50);
    wui_tk_surface_prepare(&surface);
    assert(wui_tk_scrollview_offset(sv) == 50);
    assert(rows[0].widget.bounds.y == -50);
    assert(vec_eq(wui_tk_widget_scroll_offset(wui_tk_scrollview_widget(sv)), 0, 0));
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(wui_tk_scrollview_widget(sv));
    wui_tk_css_sheet_clear(&sheet);
}

typedef struct script_trace {
    wui_tk_surface *surface;
    wui_tk_widget *pressed;
    wui_tk_widget *moved_over;
    int presses;
    int motions;
    int releases;
} script_trace;

/* Records the widget under each synthesized press and motion at the moment the runner
   sends it, before the surface dispatches the event. */
static void trace_event(void *userdata, const wui_tk_ui_event *event) {
    script_trace *t = (script_trace *)userdata;
    if (event->kind != WUI_TK_EVENT_POINTER) {
        return;
    }
    const wui_tk_pointer_event *p = &event->data.pointer;
    if (p->kind == WUI_TK_POINTER_PRESS) {
        t->presses++;
        t->pressed = wui_tk_surface_hit_test(t->surface, p->pos);
    } else if (p->kind == WUI_TK_POINTER_MOTION) {
        t->motions++;
        t->moved_over = wui_tk_surface_hit_test(t->surface, p->pos);
    } else if (p->kind == WUI_TK_POINTER_RELEASE) {
        t->releases++;
    }
}

static wui_tk_script_run_status run_script(wui_tk_surface *surface, const char *text, script_trace *trace) {
    wui_tk_script script = { 0 };
    assert(wui_tk_script_parse(wui_tk_cstr(text), &script, NULL) == WUI_TK_OK);
    wui_tk_script_host host = { 0 };
    host.userdata = trace;
    host.on_event = trace_event;
    wui_tk_script_runner runner = { 0 };
    wui_tk_script_runner_init(&runner, &script);
    wui_tk_script_run_status status = WUI_TK_SCRIPT_RUNNING;
    for (int i = 0; i < 100 && status == WUI_TK_SCRIPT_RUNNING; i++) {
        status = wui_tk_script_runner_step(&runner, surface, 0.02 * (double)i, true, &host);
    }
    wui_tk_script_runner_destroy(&runner);
    wui_tk_script_destroy(&script);
    return status;
}

/* Pointer script commands scroll their target into view before aiming, wait-target leaves
   the view alone, and drag-target presses its source before it scrolls the destination
   into view, so the press lands on the source even when both do not fit in the viewport. */
static void script_targets_scroll_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet, ".list { overflow-y: auto; }");
    wui_tk_widget *list = column("list");
    probe rows[20];
    for (int i = 0; i < 20; i++) {
        probe_init(&rows[i], 150, 30);
        assert(wui_tk_widget_add_child(list, &rows[i].widget));
    }
    wui_tk_widget_set_debug_key(&rows[0].widget, "first");
    wui_tk_widget_set_debug_key(&rows[8].widget, "mid");
    wui_tk_widget_set_debug_key(&rows[15].widget, "far");
    wui_tk_surface surface = { 0 };
    show(&surface, list, &sheet, wui_tk_vec2i_make(200, 100));
    script_trace trace = { .surface = &surface };

    assert(run_script(&surface, "wait-target @far\n", &trace) == WUI_TK_SCRIPT_DONE);
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 0));
    assert(trace.presses == 0);

    assert(run_script(&surface, "drag-target @first @far\n", &trace) == WUI_TK_SCRIPT_DONE);
    assert(trace.presses == 1 && trace.motions == 1 && trace.releases == 1);
    assert(trace.pressed == &rows[0].widget);
    assert(rows[0].presses == 1);
    /* Row 15 ends at 480, so the minimal reveal leaves a 380 px offset. */
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 380));
    assert(trace.moved_over == &rows[15].widget);
    for (int i = 1; i < 20; i++) {
        assert(rows[i].presses == 0);
    }

    assert(run_script(&surface, "click-target @mid\n", &trace) == WUI_TK_SCRIPT_DONE);
    assert(trace.pressed == &rows[8].widget && rows[8].presses == 1);
    /* Row 8 spans 240..270; revealing it from offset 380 aligns its top with the view. */
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 240));
    finish(&surface, list, &sheet);
}

static bool row_visible(const wui_tk_list *list, int32_t index, wui_tk_rect2i view) {
    wui_tk_rect2i r = wui_tk_list_item_rect(list, index);
    return !wui_tk_rect2i_is_empty(r) && r.y >= view.y &&
           wui_tk_rect2i_end(r).y <= wui_tk_rect2i_end(view).y;
}

static wui_tk_list *make_list(wui_tk_widget *parent, wui_tk_list_item *items, char (*labels)[16], int count) {
    wui_tk_list *list = wui_tk_list_new(parent);
    assert(list);
    memset(items, 0, sizeof(*items) * (size_t)count);
    for (int i = 0; i < count; i++) {
        snprintf(labels[i], sizeof(labels[i]), "item %d", i);
        items[i].label = labels[i];
    }
    assert(wui_tk_list_set_items(list, items, (size_t)count) == WUI_TK_OK);
    return list;
}

/* Keyboard navigation in a list reveals the selected row, both when the list itself is the
   scroll container and when the list sits inside one. */
static void list_keyboard_reveal_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet, ".items { overflow-y: auto; height: 100px; } .box { overflow-y: auto; height: 100px; }");
    wui_tk_list_item items[40];
    char labels[40][16];

    wui_tk_widget *root = column(NULL);
    wui_tk_list *list = make_list(root, items, labels, 40);
    wui_tk_widget *lw = wui_tk_list_widget(list);
    assert(wui_tk_widget_set_class(lw, "items") == WUI_TK_OK);
    wui_tk_surface surface = { 0 };
    show(&surface, root, &sheet, wui_tk_vec2i_make(200, 300));
    assert(lw->bounds.height == 100 && lw->impl.scroll && lw->impl.scroll->max.y > 0);
    wui_tk_surface_focus(&surface, lw);
    wui_tk_rect2i view = wui_tk_widget_clip_rect(lw);
    assert(key(&surface, WUI_TK_UI_KEY_END));
    assert(wui_tk_list_selected(list) == 39);
    assert(wui_tk_widget_scroll_offset(lw).y == lw->impl.scroll->max.y);
    assert(row_visible(list, 39, view));
    assert(key(&surface, WUI_TK_UI_KEY_UP));
    assert(wui_tk_list_selected(list) == 38 && row_visible(list, 38, view));
    assert(key(&surface, WUI_TK_UI_KEY_HOME));
    assert(wui_tk_list_selected(list) == 0 && row_visible(list, 0, view));
    /* The minimal reveal from the end stops when the row reaches the top of the view, which
       can leave the list's edge padding scrolled out. */
    assert(wui_tk_list_item_rect(list, 0).y == view.y);
    /* Up from the first row wraps to the last one, which the list scrolls back to. */
    assert(key(&surface, WUI_TK_UI_KEY_UP));
    assert(wui_tk_list_selected(list) == 39 && row_visible(list, 39, view));
    assert(key(&surface, WUI_TK_UI_KEY_DOWN));
    assert(wui_tk_list_selected(list) == 0 && row_visible(list, 0, view));
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(root);

    wui_tk_widget *outer = column(NULL);
    wui_tk_widget *box = column("box");
    assert(wui_tk_widget_add_child(outer, box));
    list = make_list(box, items, labels, 40);
    lw = wui_tk_list_widget(list);
    wui_tk_surface nested = { 0 };
    show(&nested, outer, &sheet, wui_tk_vec2i_make(200, 300));
    assert(box->bounds.height == 100 && lw->bounds.height > 100);
    wui_tk_surface_focus(&nested, lw);
    assert(vec_eq(wui_tk_widget_scroll_offset(box), 0, 0));
    view = wui_tk_widget_clip_rect(box);
    assert(key(&nested, WUI_TK_UI_KEY_END));
    assert(wui_tk_list_selected(list) == 39);
    assert(wui_tk_widget_scroll_offset(box).y > 0);
    assert(row_visible(list, 39, view));
    assert(wui_tk_rect2i_end(wui_tk_list_item_rect(list, 39)).y == wui_tk_rect2i_end(view).y);
    assert(key(&nested, WUI_TK_UI_KEY_HOME));
    assert(wui_tk_list_selected(list) == 0 && row_visible(list, 0, view));
    finish(&nested, outer, &sheet);
}

/* Until a widget is styled its scrolling axes are unknown, so a request reads back as
   made; once styled, an axis that does not scroll reads 0. */
static void offset_axes_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet, ".list { overflow-y: auto; } .plain { padding: 0px; }");
    wui_tk_widget *list = column("list");
    probe rows[10];
    for (int i = 0; i < 10; i++) {
        probe_init(&rows[i], 150, 30);
        assert(wui_tk_widget_add_child(list, &rows[i].widget));
    }
    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(25, 40)) == WUI_TK_OK);
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 25, 40));
    wui_tk_surface surface = { 0 };
    show(&surface, list, &sheet, wui_tk_vec2i_make(200, 100));
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 40));
    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(25, 10)) == WUI_TK_OK);
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 10));
    assert(rows[0].widget.bounds.x == 0);
    /* A container that stops scrolling drops its offset at the next layout. */
    assert(wui_tk_widget_set_class(list, "plain") == WUI_TK_OK);
    wui_tk_surface_prepare(&surface);
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 0));
    assert(rows[0].widget.bounds.y == 0);
    finish(&surface, list, &sheet);
}

/* Pressing anywhere along the main-axis span of a tall thumb, including track side gutters
   in both idle and hovered states, drags smoothly without jumping. */
static void tall_thumb_body_drag_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet, ".list { overflow-y: auto; }");
    wui_tk_widget *list = column("list");
    probe rows[11];
    for (int i = 0; i < 11; i++) {
        probe_init(&rows[i], 150, 30);
        assert(wui_tk_widget_add_child(list, &rows[i].widget));
    }
    wui_tk_surface surface = { 0 };
    show(&surface, list, &sheet, wui_tk_vec2i_make(200, 200));
    const wui_tk_widget_scroll *st = list->impl.scroll;
    assert(st && vec_eq(st->max, 0, 130));

    /* A 330 px content height in a 200 px viewport gives a 121 px thumb with 79 px travel,
       sitting at y = 79..200 (~40% down to the bottom) when scrolled to max. */
    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(0, 130)) == WUI_TK_OK);
    wui_tk_debug_parts parts = { 0 };
    wui_tk_debug_collect_parts(list, &parts);
    wui_tk_rect2i idle_track = { 0 }, idle_thumb = { 0 };
    for (int32_t i = 0; i < parts.n; i++) {
        if (strcmp(parts.items[i].name, "scrollbar") == 0) {
            idle_track = parts.items[i].rect;
        } else if (strcmp(parts.items[i].name, "scrollbar-thumb") == 0) {
            idle_thumb = parts.items[i].rect;
        }
    }
    wui_tk_debug_parts_free(&parts);
    assert(idle_track.width == 8 && idle_thumb.width == 3);
    assert(idle_thumb.y == 79 && idle_thumb.height == 121);

    /* Idle hit lane spans the 12 px hover width ([188, 200)) even while the rendered idle
       track remains 8 px wide ([192, 200)); every x along the thumb body hits the thumb, while
       the track above the thumb stays a page-up region. */
    wui_tk_scroll_hit hit = { 0 };
    int32_t idle_hit_x = wui_tk_rect2i_end(idle_track).x - 12;
    int32_t body_y = idle_thumb.y + idle_thumb.height / 2;
    int32_t bot_y = wui_tk_rect2i_end(idle_thumb).y - 4;
    assert(!wui_tk_scroll_bar_at(list, wui_tk_vec2i_make(idle_hit_x - 1, body_y), &hit));
    for (int32_t x = idle_hit_x; x < wui_tk_rect2i_end(idle_track).x; x++) {
        assert(wui_tk_scroll_bar_at(list, wui_tk_vec2i_make(x, body_y), &hit) && hit.thumb);
        assert(wui_tk_scroll_bar_at(list, wui_tk_vec2i_make(x, bot_y), &hit) && hit.thumb);
    }
    assert(wui_tk_scroll_bar_at(list, wui_tk_vec2i_make(idle_hit_x, 10), &hit) && !hit.thumb);

    /* Cold press on the outer hover-lane edge (x = 188, outside the 8 px idle visual track)
       without prior motion grabs the thumb and drags smoothly. */
    assert(pointer(&surface, WUI_TK_POINTER_PRESS, idle_hit_x, body_y, 0u));
    assert(surface.impl.scroll_drag == list && surface.impl.scroll_drag_thumb);
    assert(st->bar_state[1] == 2u);
    assert(pointer(&surface, WUI_TK_POINTER_MOTION, idle_hit_x, body_y, 0u));
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 130));
    assert(pointer(&surface, WUI_TK_POINTER_MOTION, idle_hit_x, body_y - 40, 0u));
    assert(wui_tk_widget_scroll_offset(list).y == (39 * 130 + 39) / 79);
    assert(pointer(&surface, WUI_TK_POINTER_RELEASE, idle_hit_x, body_y - 40, 0u));

    /* Hovered track (12 px wide, 8 px thumb): dragging from head, middle, bottom, and both
       2 px side gutters moves by the exact same delta without jumping. */
    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(0, 130)) == WUI_TK_OK);
    assert(!pointer(&surface, WUI_TK_POINTER_MOTION, 195, body_y, 0u));
    assert(st->bar_state[1] == 1u);
    wui_tk_debug_collect_parts(list, &parts);
    wui_tk_rect2i hov_track = { 0 }, hov_thumb = { 0 };
    for (int32_t i = 0; i < parts.n; i++) {
        if (strcmp(parts.items[i].name, "scrollbar") == 0) {
            hov_track = parts.items[i].rect;
        } else if (strcmp(parts.items[i].name, "scrollbar-thumb") == 0) {
            hov_thumb = parts.items[i].rect;
        }
    }
    wui_tk_debug_parts_free(&parts);
    assert(hov_track.width == 12 && hov_thumb.width == 8);
    const int32_t xs[] = {
        hov_track.x,
        hov_track.x + 1,
        hov_thumb.x + hov_thumb.width / 2,
        wui_tk_rect2i_end(hov_track).x - 2,
        wui_tk_rect2i_end(hov_track).x - 1,
    };
    const int32_t ys[] = { hov_thumb.y + 4, body_y, bot_y };
    const int32_t expected_y = (39 * 130 + 39) / 79;
    for (size_t xi = 0u; xi < sizeof(xs) / sizeof(xs[0]); xi++) {
        for (size_t yi = 0u; yi < sizeof(ys) / sizeof(ys[0]); yi++) {
            assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(0, 130)) == WUI_TK_OK);
            assert(!pointer(&surface, WUI_TK_POINTER_MOTION, xs[xi], ys[yi], 0u));
            assert(pointer(&surface, WUI_TK_POINTER_PRESS, xs[xi], ys[yi], 0u));
            assert(surface.impl.scroll_drag == list && surface.impl.scroll_drag_thumb);
            assert(pointer(&surface, WUI_TK_POINTER_MOTION, xs[xi], ys[yi], 0u));
            assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 130));
            assert(pointer(&surface, WUI_TK_POINTER_MOTION, xs[xi], ys[yi] - 40, 0u));
            assert(wui_tk_widget_scroll_offset(list).y == expected_y);
            assert(pointer(&surface, WUI_TK_POINTER_RELEASE, xs[xi], ys[yi] - 40, 0u));
            assert(surface.impl.scroll_drag == NULL);
        }
    }

    /* Pressing above the thumb still pages up rather than starting a thumb drag. */
    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(0, 130)) == WUI_TK_OK);
    assert(pointer(&surface, WUI_TK_POINTER_PRESS, hov_track.x + 1, 10, 0u));
    assert(surface.impl.scroll_drag == list && !surface.impl.scroll_drag_thumb);
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 0));
    assert(pointer(&surface, WUI_TK_POINTER_RELEASE, hov_track.x + 1, 10, 0u));

    /* Changing track top padding on :active keeps scroll_grab anchored to the active thumb. */
    wui_tk_css_sheet active_sheet = { 0 };
    parse(&active_sheet,
          ".list { overflow-y: auto; }"
          ".scrollbar { width: 10px; padding: 0px; }"
          ".scrollbar:active { width: 10px; padding: 10px 0px 0px 0px; }");
    wui_tk_surface_set_sheet(&surface, &active_sheet);
    wui_tk_surface_prepare(&surface);
    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(0, 130)) == WUI_TK_OK);
    wui_tk_debug_collect_parts(list, &parts);
    wui_tk_rect2i pad_thumb = { 0 };
    for (int32_t i = 0; i < parts.n; i++) {
        if (strcmp(parts.items[i].name, "scrollbar-thumb") == 0) {
            pad_thumb = parts.items[i].rect;
        }
    }
    wui_tk_debug_parts_free(&parts);
    int32_t py = pad_thumb.y + pad_thumb.height / 2;
    assert(pointer(&surface, WUI_TK_POINTER_PRESS, 195, py, 0u));
    assert(surface.impl.scroll_drag_thumb);
    assert(pointer(&surface, WUI_TK_POINTER_MOTION, 195, py, 0u));
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 130));
    assert(pointer(&surface, WUI_TK_POINTER_RELEASE, 195, py, 0u));
    wui_tk_surface_set_sheet(&surface, &sheet);
    wui_tk_css_sheet_clear(&active_sheet);
    finish(&surface, list, &sheet);
}

static void nonfinite_and_extreme_scroll_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet, ".timeline { overflow: scroll; }");
    timeline t = { 0 };
    wui_tk_widget_init(&t.widget, &TIMELINE_OPS, NULL);
    assert(wui_tk_widget_set_class(&t.widget, "timeline") == WUI_TK_OK);
    probe_init(&t.marker, 40, 20);
    assert(wui_tk_widget_add_child(&t.widget, &t.marker.widget));
    t.content = wui_tk_vec2i_make(INT32_MAX - 100, INT32_MAX - 100);
    wui_tk_surface surface = { 0 };
    show(&surface, &t.widget, &sheet, wui_tk_vec2i_make(200, 100));

    /* Non-finite wheel/pan deltas must not invoke float-to-int UB. */
    (void)pan(&surface, NAN, NAN);
    (void)pan(&surface, INFINITY, -INFINITY);
    (void)wheel(&surface, 10, 10, WUI_TK_POINTER_WHEEL_DOWN, NAN, 0u);
    (void)wheel(&surface, 10, 10, WUI_TK_POINTER_WHEEL_DOWN, -INFINITY, 0u);
    assert(wui_tk_widget_scroll_offset(&t.widget).y >= 0);

    /* Extreme thumb drag positions must clamp before scaling by max scroll range. */
    assert(wui_tk_widget_set_scroll_offset(&t.widget, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
    assert(pointer(&surface, WUI_TK_POINTER_PRESS, 195, 5, 0u));
    assert(surface.impl.scroll_drag == &t.widget && surface.impl.scroll_drag_thumb);
    assert(pointer(&surface, WUI_TK_POINTER_MOTION, 195, INT32_MAX / 2, 0u));
    assert(wui_tk_widget_scroll_offset(&t.widget).y == t.widget.impl.scroll->max.y);
    assert(pointer(&surface, WUI_TK_POINTER_MOTION, 195, INT32_MIN / 2, 0u));
    assert(wui_tk_widget_scroll_offset(&t.widget).y == 0);
    assert(pointer(&surface, WUI_TK_POINTER_RELEASE, 195, 0, 0u));

    finish(&surface, &t.widget, &sheet);
}

int main(void) {
    layout_offsets_and_clamping_test();
    unconstrained_children_test();
    hit_test_scrolled_child_test();
    wheel_chaining_test();
    wheel_passes_through_passive_cover_test(true);
    wheel_passes_through_passive_cover_test(false);
    wheel_stays_inside_passive_modal_test(true);
    wheel_stays_inside_passive_modal_test(false);
    wheel_with_captured_pointer_test();
    horizontal_wheel_test();
    diagonal_pan_test();
    scrollbar_drag_and_page_test();
    tall_thumb_body_drag_test();
    focus_reveal_test();
    virtual_content_test();
    damage_on_scroll_test();
    hidden_and_clip_test();
    computed_overflow_test();
    clip_children_with_clip_axis_test();
    hidden_inside_auto_test();
    cross_axis_fills_viewport_test();
    scrolling_skips_measure_test();
    dropdown_follows_scroll_test();
    scrollview_unchanged_test();
    script_targets_scroll_test();
    list_keyboard_reveal_test();
    offset_axes_test();
    nonfinite_and_extreme_scroll_test();
    wui_tk_ui_shutdown();
    printf("PASS: overflow scrolling tests\n");
    return 0;
}
