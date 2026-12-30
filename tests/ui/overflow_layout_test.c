#include "../../src/ui/ui_internal.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ui_test_helpers.h"
#include "wui_tk/audit.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

typedef struct probe {
    wui_tk_widget widget;
    wui_tk_vec2i preferred;
} probe;

static wui_tk_vec2i probe_measure(const wui_tk_widget *widget, wui_tk_constraints constraints) {
    probe *p = WUI_TK_CONTAINER_OF((wui_tk_widget *)widget, probe, widget);
    return wui_tk_constraints_clamp(constraints, p->preferred);
}

static bool probe_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    (void)widget;
    (void)event;
    return false;
}

static const wui_tk_widget_ops PROBE_OPS = {
    .name = "probe",
    .measure_px = probe_measure,
    .event_px = probe_event,
};

static void probe_init(probe *p, int w, int h, const char *class_name) {
    memset(p, 0, sizeof(*p));
    wui_tk_widget_init(&p->widget, &PROBE_OPS, NULL);
    p->preferred = wui_tk_vec2i_make(w, h);
    assert(wui_tk_widget_set_class(&p->widget, class_name ? class_name : "row") == WUI_TK_OK);
}

static void add(wui_tk_widget *parent, probe *p, int w, int h, const char *class_name) {
    probe_init(p, w, h, class_name);
    assert(wui_tk_widget_add_child(parent, &p->widget));
}

static wui_tk_widget *column(wui_tk_widget *parent, const char *class_name) {
    wui_tk_widget *box = wui_tk_column_new(parent);
    assert(box);
    if (class_name) {
        assert(wui_tk_widget_set_class(box, class_name) == WUI_TK_OK);
    }
    return box;
}

static void show(wui_tk_surface *surface, wui_tk_widget *root, wui_tk_css_sheet *sheet, wui_tk_vec2i size) {
    ui_test_show(surface, root, sheet, size);
    wui_tk_surface_prepare(surface);
}

static void parse(wui_tk_css_sheet *sheet, const char *css) {
    ui_test_parse_css(sheet, css);
}

static void finish(wui_tk_surface *surface, wui_tk_widget *root, wui_tk_css_sheet *sheet) {
    ui_test_finish(surface, root, sheet);
}

static bool wheel_down(wui_tk_surface *surface, int x, int y) {
    return ui_test_wheel(surface, x, y, WUI_TK_POINTER_WHEEL_DOWN, -1.0f, 0u);
}

static bool vec_eq(wui_tk_vec2i v, int x, int y) {
    return ui_test_vec_is(v, x, y);
}

static wui_tk_vec2i range_of(const wui_tk_widget *widget) {
    assert(widget->impl.scroll && widget->impl.scroll->laid_out);
    return widget->impl.scroll->max;
}

static bool rect_is(wui_tk_rect2i r, int x, int y, int w, int h) {
    return ui_test_rect_is(r, x, y, w, h);
}

/* Returns the number of scrollbar parts that the inspector reports for widget on axis. */
static int bar_parts(wui_tk_widget *widget, int axis) {
    wui_tk_debug_parts parts = { 0 };
    wui_tk_debug_collect_parts(widget, &parts);
    int bars = 0;
    for (int32_t i = 0; i < parts.n; i++) {
        if (strncmp(parts.items[i].name, "scrollbar", 9) == 0 && parts.items[i].index == axis) {
            bars++;
        }
    }
    wui_tk_debug_parts_free(&parts);
    return bars;
}

/* A growing scroll pane between fixed rows of a hidden or auto frame shrinks to the free
   space, because the automatic minimum size of a scroll container is 0, and scrolls its own
   rows, which keep their content height as ordinary items of a scroll container. With less
   content the pane grows into the free space of the frame's viewport. */
static void pane_in_scrolling_frame_test(void) {
    static const char *const values[2] = { "hidden", "auto" };
    for (int v = 0; v < 2; v++) {
        char css[200];
        snprintf(css, sizeof(css),
                 ".frame { overflow: %s; width: 200px; height: 200px; }"
                 ".fixed { flex-shrink: 0; }"
                 ".pane { flex-grow: 1; height: grow; overflow-y: auto; }",
                 values[v]);
        wui_tk_css_sheet sheet = { 0 };
        parse(&sheet, css);
        wui_tk_widget *root = column(NULL, NULL);
        wui_tk_widget *frame = column(root, "frame");
        probe header, footer, rows[20];
        add(frame, &header, 200, 30, "fixed");
        wui_tk_widget *pane = column(frame, "pane");
        add(frame, &footer, 200, 30, "fixed");
        for (int i = 0; i < 20; i++) {
            add(pane, &rows[i], 200, 30, NULL);
        }
        wui_tk_surface surface = { 0 };
        show(&surface, root, &sheet, wui_tk_vec2i_make(400, 400));
        assert(rect_is(pane->bounds, 0, 30, 200, 140));
        assert(footer.widget.bounds.y == 170 && footer.widget.bounds.height == 30);
        for (int i = 0; i < 20; i++) {
            assert(rows[i].widget.bounds.height == 30);
        }
        assert(wui_tk_rect2i_end(rows[19].widget.bounds).y == 30 + 600);
        assert(vec_eq(range_of(pane), 0, 600 - 140));
        assert(vec_eq(range_of(frame), 0, 0));
        assert(wheel_down(&surface, 100, 100));
        assert(vec_eq(wui_tk_widget_scroll_offset(pane), 0, 48));
        assert(vec_eq(wui_tk_widget_scroll_offset(frame), 0, 0));
        assert(rows[0].widget.bounds.y == 30 - 48);

        for (int i = 2; i < 20; i++) {
            wui_tk_widget_set_hidden(&rows[i].widget, true);
        }
        wui_tk_surface_prepare(&surface);
        assert(rect_is(pane->bounds, 0, 30, 200, 140));
        assert(footer.widget.bounds.y == 170);
        assert(vec_eq(range_of(pane), 0, 0) && vec_eq(range_of(frame), 0, 0));
        assert(rows[0].widget.bounds.y == 30);
        finish(&surface, root, &sheet);
    }
}

/* An explicit min-height replaces the automatic minimum on the main axis of a scroll
   container: a scroll pane does not shrink below it, and an ordinary item with min-height
   0 shrinks to the free space. */
static void explicit_minimum_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet,
          ".frame { overflow: hidden; width: 200px; height: 200px; }"
          ".fixed { flex-shrink: 0; }"
          ".pane { overflow-y: auto; min-height: 160px; }"
          ".squash { min-height: 0px; }");
    wui_tk_widget *root = column(NULL, NULL);
    wui_tk_widget *first = column(root, "frame");
    probe header, footer, rows[20];
    add(first, &header, 200, 30, "fixed");
    wui_tk_widget *pane = column(first, "pane");
    add(first, &footer, 200, 30, "fixed");
    for (int i = 0; i < 20; i++) {
        add(pane, &rows[i], 200, 30, NULL);
    }
    wui_tk_widget *second = column(root, "frame");
    probe top, squash, bottom;
    add(second, &top, 200, 30, "fixed");
    add(second, &squash, 200, 600, "squash");
    add(second, &bottom, 200, 30, "fixed");
    wui_tk_surface surface = { 0 };
    show(&surface, root, &sheet, wui_tk_vec2i_make(400, 400));
    assert(pane->bounds.height == 160 && footer.widget.bounds.y == 190);
    assert(vec_eq(range_of(first), 0, 20));
    assert(vec_eq(range_of(pane), 0, 600 - 160));
    assert(squash.widget.bounds.height == 140);
    assert(bottom.widget.bounds.y == 200 + 170);
    assert(vec_eq(range_of(second), 0, 0));
    finish(&surface, root, &sheet);
}

/* A wrapping row that scrolls vertically breaks its lines at its own width, also when its
   parent offers more space, and its lines extend the vertical scroll extent only. With
   wrap-reverse the lines stack up from the end of their extent, so scrolling reaches every
   line. */
static void wrapping_row_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet,
          ".grid { flex-direction: row; flex-wrap: wrap; overflow-y: auto; width: 200px; height: 70px; }"
          ".reverse { flex-direction: row; flex-wrap: wrap-reverse; overflow-y: auto; width: 200px; height: 70px; }"
          ".split { flex-direction: row; height: 70px; align-items: stretch; }"
          ".side { width: 200px; flex-shrink: 0; }"
          ".fill { flex-direction: row; flex-wrap: wrap; overflow-y: auto; flex-grow: 1; }"
          ".cell { flex-shrink: 0; }");
    wui_tk_widget *root = column(NULL, NULL);
    wui_tk_widget *grid = column(root, "grid");
    wui_tk_widget *split = column(root, "split");
    probe side;
    add(split, &side, 200, 70, "side");
    wui_tk_widget *fill = column(split, "fill");
    wui_tk_widget *reverse = column(root, "reverse");
    probe cells[10], fill_cells[10], reverse_cells[10];
    for (int i = 0; i < 10; i++) {
        add(grid, &cells[i], 50, 30, "cell");
        add(fill, &fill_cells[i], 50, 30, "cell");
        add(reverse, &reverse_cells[i], 50, 30, "cell");
    }
    wui_tk_surface surface = { 0 };
    show(&surface, root, &sheet, wui_tk_vec2i_make(400, 400));

    assert(rect_is(grid->bounds, 0, 0, 200, 70));
    assert(vec_eq(wui_tk_rect2i_pos(cells[3].widget.bounds), 150, 0));
    assert(vec_eq(wui_tk_rect2i_pos(cells[4].widget.bounds), 0, 30));
    assert(vec_eq(wui_tk_rect2i_pos(cells[9].widget.bounds), 50, 60));
    assert(vec_eq(range_of(grid), 0, 90 - 70));
    assert(bar_parts(grid, 0) == 0 && bar_parts(grid, 1) == 2);

    wui_tk_rect2i area = fill->bounds;
    assert(area.x == 200 && area.width == 200 && area.height == 70);
    assert(vec_eq(wui_tk_rect2i_pos(fill_cells[4].widget.bounds), 200, area.y + 30));
    assert(vec_eq(wui_tk_rect2i_pos(fill_cells[9].widget.bounds), 250, area.y + 60));
    assert(vec_eq(range_of(fill), 0, 90 - 70));
    assert(bar_parts(fill, 0) == 0);

    int top = reverse->bounds.y;
    assert(reverse_cells[0].widget.bounds.y == top + 60);
    assert(reverse_cells[4].widget.bounds.y == top + 30);
    assert(reverse_cells[8].widget.bounds.y == top);
    assert(vec_eq(range_of(reverse), 0, 90 - 70));
    finish(&surface, root, &sheet);
}

/* Children of a vertical list receive at most its width, so a flex row that shrinks its
   items to fit adds no horizontal scroll range and no horizontal scrollbar. */
static void shrinking_row_in_list_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet,
          ".list { overflow-y: auto; align-items: stretch; width: 120px; height: 80px; }"
          ".item { flex-direction: row; }"
          ".grow { flex-grow: 1; }"
          ".fixed { flex-shrink: 0; }");
    wui_tk_widget *root = column(NULL, NULL);
    wui_tk_widget *list = column(root, "list");
    wui_tk_widget *first = column(list, "item");
    probe cells[3];
    for (int i = 0; i < 3; i++) {
        add(first, &cells[i], 80, 20, NULL);
    }
    wui_tk_widget *second = column(list, "item");
    wui_tk_label *label = wui_tk_label_new(second, "Some file name.txt");
    assert(label && wui_tk_widget_set_class(wui_tk_label_widget(label), "grow") == WUI_TK_OK);
    probe button;
    add(second, &button, 40, 20, "fixed");
    wui_tk_surface surface = { 0 };
    show(&surface, root, &sheet, wui_tk_vec2i_make(400, 400));
    assert(first->bounds.width == 120 && second->bounds.width == 120);
    assert(cells[2].widget.bounds.x == 80 && cells[2].widget.bounds.width == 40);
    assert(wui_tk_rect2i_end(button.widget.bounds).x == 120);
    assert(wui_tk_rect2i_end(wui_tk_label_widget(label)->bounds).x <= 80);
    assert(wui_tk_rect2i_end(second->bounds).y <= 80);
    assert(vec_eq(range_of(list), 0, 0));
    assert(bar_parts(list, 0) == 0 && bar_parts(list, 1) == 0);
    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(50, 0)) == WUI_TK_OK);
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 0));
    finish(&surface, root, &sheet);
}

/* Fixed-width cells that overflow a table-like row inside a vertical list extend the
   horizontal scroll extent of the list to the margin box of the last cell plus the list's
   end padding, while the row keeps the list's width. */
static void table_row_in_list_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet,
          ".list { overflow-y: auto; align-items: stretch; padding: 4px; width: 120px; height: 80px; }"
          ".tr { flex-direction: row; }"
          ".td { width: 80px; }"
          ".last { width: 80px; margin-right: 6px; }");
    wui_tk_widget *root = column(NULL, NULL);
    wui_tk_widget *list = column(root, "list");
    wui_tk_widget *rows[3];
    probe cells[3][3];
    for (int r = 0; r < 3; r++) {
        rows[r] = column(list, "tr");
        for (int c = 0; c < 3; c++) {
            add(rows[r], &cells[r][c], 10, 20, c == 2 ? "last" : "td");
        }
    }
    wui_tk_surface surface = { 0 };
    show(&surface, root, &sheet, wui_tk_vec2i_make(400, 400));
    assert(rows[0]->bounds.width == 112);
    assert(cells[0][2].widget.bounds.x == 164 && cells[0][2].widget.bounds.width == 80);
    /* The last cell ends at 244, its margin at 250, and the end padding at 254. */
    assert(vec_eq(range_of(list), 254 - 120, 0));
    assert(bar_parts(list, 0) == 2 && bar_parts(list, 1) == 0);
    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(1000, 0)) == WUI_TK_OK);
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 134, 0));
    assert(cells[0][0].widget.bounds.x == 4 - 134);
    assert(rows[2]->bounds.x == 4 - 134);
    finish(&surface, root, &sheet);
}

/* A stack scroll container grows downward: stretched children fill the larger of the
   viewport and the tallest size that a child requires, a child that is itself a scroll
   container requires 0 there and scrolls on its own, and children receive the viewport
   width, so only a wider child extends the horizontal scroll extent. */
static void stack_scroll_container_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet,
          ".stack { overflow: auto; width: 100px; height: 100px; align-items: stretch; }"
          ".inner { overflow-y: auto; }"
          ".wide { width: 150px; }");
    wui_tk_widget *root = column(NULL, NULL);
    wui_tk_widget *stack = column(root, "stack");
    wui_tk_box_set_direction((wui_tk_box *)stack->userdata, WUI_TK_BOX_STACK);
    probe back, tall, wide, rows[10];
    add(stack, &back, 10, 10, NULL);
    wui_tk_widget *inner = column(stack, "inner");
    for (int i = 0; i < 10; i++) {
        add(inner, &rows[i], 50, 50, NULL);
    }
    add(stack, &tall, 50, 300, NULL);
    add(stack, &wide, 10, 10, "wide");
    wui_tk_widget_set_hidden(&tall.widget, true);
    wui_tk_widget_set_hidden(&wide.widget, true);
    wui_tk_surface surface = { 0 };
    show(&surface, root, &sheet, wui_tk_vec2i_make(400, 400));
    assert(rect_is(back.widget.bounds, 0, 0, 100, 100));
    assert(rect_is(inner->bounds, 0, 0, 100, 100));
    assert(vec_eq(range_of(inner), 0, 500 - 100));
    assert(vec_eq(range_of(stack), 0, 0));

    wui_tk_widget_set_hidden(&tall.widget, false);
    wui_tk_surface_prepare(&surface);
    assert(rect_is(back.widget.bounds, 0, 0, 100, 300));
    assert(rect_is(inner->bounds, 0, 0, 100, 300));
    assert(vec_eq(range_of(inner), 0, 500 - 300));
    assert(vec_eq(range_of(stack), 0, 300 - 100));

    wui_tk_widget_set_hidden(&wide.widget, false);
    wui_tk_surface_prepare(&surface);
    assert(back.widget.bounds.width == 100 && wide.widget.bounds.width == 150);
    assert(vec_eq(range_of(stack), 150 - 100, 300 - 100));
    finish(&surface, root, &sheet);
}

/* Shrinking content clamps the offset after placement: the children move back by the
   difference, and their bounds match a fresh layout at the clamped offset. */
static void clamp_after_placement_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet, ".list { overflow-y: auto; width: 100px; height: 100px; } .box { flex-direction: row; }");
    wui_tk_widget *root = column(NULL, NULL);
    wui_tk_widget *list = column(root, "list");
    wui_tk_widget *nested = column(list, "box");
    probe inside, rows[10];
    add(nested, &inside, 40, 30, NULL);
    for (int i = 0; i < 10; i++) {
        add(list, &rows[i], 50, 30, NULL);
    }
    wui_tk_surface surface = { 0 };
    show(&surface, root, &sheet, wui_tk_vec2i_make(400, 400));
    assert(vec_eq(range_of(list), 0, 330 - 100));
    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(0, 200)) == WUI_TK_OK);
    assert(inside.widget.bounds.y == -200);
    for (int i = 4; i < 10; i++) {
        wui_tk_widget_set_hidden(&rows[i].widget, true);
    }
    wui_tk_surface_prepare(&surface);
    assert(vec_eq(range_of(list), 0, 150 - 100));
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 50));
    assert(list->impl.scroll->applied.y == 50);
    assert(nested->bounds.y == -50 && nested->layout_bounds.y == -50.0f);
    assert(inside.widget.bounds.y == -50 && inside.widget.layout_bounds.y == -50.0f);
    assert(rows[3].widget.bounds.y == 120 - 50);
    finish(&surface, root, &sheet);
}

static wui_tk_vec2i wrapped_measure(const wui_tk_widget *widget, wui_tk_constraints constraints) {
    (void)widget;
    int32_t height = constraints.max.x < 150 ? 180 : 40;
    return wui_tk_constraints_clamp(constraints, wui_tk_vec2i_make(200, height));
}

/* Placement starts with the height measured at the previous width. The interim range
   must not discard an offset that fits after text wraps at its new width. */
static void rewrapped_offset_test(void) {
    static const wui_tk_widget_ops wrapped_ops = {
        .name = "wrapped",
        .measure_px = wrapped_measure,
        .width_sensitive = true,
    };
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet, ".list { overflow-y: auto; align-items: stretch; }");
    wui_tk_widget *list = column(NULL, "list");
    wui_tk_widget wrapped = { 0 };
    wui_tk_widget_init(&wrapped, &wrapped_ops, NULL);
    assert(wui_tk_widget_add_child(list, &wrapped));
    wui_tk_surface surface = { 0 };
    show(&surface, list, &sheet, wui_tk_vec2i_make(200, 60));
    assert(vec_eq(range_of(list), 0, 0));
    wui_tk_widget_invalidate_flags(list, WUI_TK_WIDGET_INVALIDATE_LAYOUT);
    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(0, INT32_MAX)) == WUI_TK_OK);
    wui_tk_widget_layout(list, wui_tk_rect2i_make(0, 0, 100, 60));
    assert(vec_eq(range_of(list), 0, 120));
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 120));
    assert(rect_is(wrapped.bounds, 0, -120, 100, 180));

    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(0, 90)) == WUI_TK_OK);
    wui_tk_constraints wide = { .max = wui_tk_vec2i_make(200, INT32_MAX) };
    assert(vec_eq(wui_tk_widget_measure(&wrapped, wide), 200, 40));
    wui_tk_widget_layout(list, list->bounds);
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 90));
    assert(rect_is(wrapped.bounds, 0, -90, 100, 180));

    wui_tk_widget_layout(list, wui_tk_rect2i_make(0, 0, 200, 60));
    assert(vec_eq(range_of(list), 0, 0));
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 0));
    wui_tk_widget_layout(list, wui_tk_rect2i_make(0, 0, 100, 60));
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 0));
    assert(rect_is(wrapped.bounds, 0, 0, 100, 180));
    finish(&surface, list, &sheet);
}

/* A request far past the range while layout is pending, such as INT32_MAX to scroll to the
   end after appending rows, places the rows at the end of the range with their exact sizes,
   including the children of a nested row. A first layout whose natural size underestimates
   the range still clamps to the actual range and matches a fresh layout at that offset. */
static void pending_offset_past_range_test(void) {
    static const int32_t requests[2] = { 100000000, INT32_MAX };
    for (int r = 0; r < 2; r++) {
        wui_tk_css_sheet sheet = { 0 };
        parse(&sheet, ".list { overflow-y: auto; width: 100px; height: 100px; } .box { flex-direction: row; }");
        wui_tk_widget *root = column(NULL, NULL);
        wui_tk_widget *list = column(root, "list");
        probe rows[19], inside;
        for (int i = 0; i < 19; i++) {
            add(list, &rows[i], 50, 30, NULL);
        }
        wui_tk_widget *nested = column(list, "box");
        add(nested, &inside, 40, 30, NULL);
        for (int i = 10; i < 19; i++) {
            wui_tk_widget_set_hidden(&rows[i].widget, true);
        }
        wui_tk_widget_set_hidden(nested, true);
        wui_tk_surface surface = { 0 };
        show(&surface, root, &sheet, wui_tk_vec2i_make(400, 400));
        assert(vec_eq(range_of(list), 0, 300 - 100));

        for (int i = 10; i < 19; i++) {
            wui_tk_widget_set_hidden(&rows[i].widget, false);
        }
        wui_tk_widget_set_hidden(nested, false);
        assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(0, requests[r])) == WUI_TK_OK);
        wui_tk_surface_prepare(&surface);
        assert(vec_eq(range_of(list), 0, 600 - 100));
        assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 500));
        assert(rect_is(rows[16].widget.bounds, 0, -20, 50, 30));
        assert(rows[16].widget.layout_bounds.y == -20.0f);
        assert(rect_is(rows[18].widget.bounds, 0, 40, 50, 30));
        assert(rect_is(nested->bounds, 0, 70, 40, 30));
        assert(rect_is(inside.widget.bounds, 0, 70, 40, 30));
        finish(&surface, root, &sheet);
    }

    /* The grid measures its natural size at the 400 px that its parent offers, so it
       expects two lines and no range, but it wraps at its own 200 px into three lines. */
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet,
          ".grid { flex-direction: row; flex-wrap: wrap; overflow-y: auto; width: 200px; height: 70px; }"
          ".cell { flex-shrink: 0; }");
    wui_tk_widget *root = column(NULL, NULL);
    wui_tk_widget *grid = column(root, "grid");
    probe cells[10];
    for (int i = 0; i < 10; i++) {
        add(grid, &cells[i], 50, 30, "cell");
    }
    assert(wui_tk_widget_set_scroll_offset(grid, wui_tk_vec2i_make(0, INT32_MAX)) == WUI_TK_OK);
    wui_tk_surface surface = { 0 };
    show(&surface, root, &sheet, wui_tk_vec2i_make(400, 400));
    assert(vec_eq(range_of(grid), 0, 90 - 70));
    assert(vec_eq(wui_tk_widget_scroll_offset(grid), 0, 20));
    assert(vec_eq(wui_tk_rect2i_pos(cells[0].widget.bounds), 0, -20));
    assert(vec_eq(wui_tk_rect2i_pos(cells[9].widget.bounds), 50, 40));
    wui_tk_widget_invalidate_flags(grid, WUI_TK_WIDGET_INVALIDATE_LAYOUT);
    wui_tk_surface_prepare(&surface);
    assert(vec_eq(wui_tk_widget_scroll_offset(grid), 0, 20));
    assert(vec_eq(wui_tk_rect2i_pos(cells[9].widget.bounds), 50, 40));
    finish(&surface, root, &sheet);
}

/* An anchored (out-of-flow) child of a stack scroll container stays at its anchor when
   layout clamps the offset, after a pending request past the range and after the content
   shrinks, while the in-flow content moves to the clamped offset. */
static void anchored_child_in_stack_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet, ".stack { overflow: auto; width: 100px; height: 100px; align-items: start; }");
    wui_tk_widget *root = column(NULL, NULL);
    wui_tk_widget *stack = column(root, "stack");
    wui_tk_box_set_direction((wui_tk_box *)stack->userdata, WUI_TK_BOX_STACK);
    probe tall, badge;
    add(stack, &tall, 50, 300, NULL);
    add(stack, &badge, 20, 20, NULL);
    wui_tk_placement place = { 0 };
    place.kind = WUI_TK_PLACE_AT;
    place.anchor = wui_tk_rect2i_make(70, 10, 20, 20);
    wui_tk_widget_set_placement(&badge.widget, place);
    wui_tk_surface surface = { 0 };
    show(&surface, root, &sheet, wui_tk_vec2i_make(400, 400));
    assert(rect_is(badge.widget.bounds, 70, 10, 20, 20));
    assert(vec_eq(range_of(stack), 0, 300 - 100));

    wui_tk_widget_invalidate_flags(stack, WUI_TK_WIDGET_INVALIDATE_LAYOUT);
    assert(wui_tk_widget_set_scroll_offset(stack, wui_tk_vec2i_make(0, 1000)) == WUI_TK_OK);
    wui_tk_surface_prepare(&surface);
    assert(vec_eq(wui_tk_widget_scroll_offset(stack), 0, 200));
    assert(tall.widget.bounds.y == -200);
    assert(rect_is(badge.widget.bounds, 70, 10, 20, 20));

    tall.preferred = wui_tk_vec2i_make(50, 150);
    wui_tk_widget_invalidate_flags(&tall.widget, WUI_TK_WIDGET_INVALIDATE_MEASURE);
    wui_tk_surface_prepare(&surface);
    assert(vec_eq(range_of(stack), 0, 150 - 100));
    assert(vec_eq(wui_tk_widget_scroll_offset(stack), 0, 50));
    assert(tall.widget.bounds.y == -50);
    assert(rect_is(badge.widget.bounds, 70, 10, 20, 20));
    finish(&surface, root, &sheet);
}

/* In a stack scroll container, a child that does not stretch requires its placed height,
   also when its automatic minimum is smaller: a child that is itself a scroll container
   (automatic minimum 0) or one with a smaller min-height. align-items center and end
   therefore start it at the content origin, where the stack scrolls over all of it, instead
   of above that origin, where no offset reaches. */
static void stack_alignment_in_scroll_container_test(void) {
    static const char *const aligns[3] = { "start", "center", "end" };
    static const int inner_x[3] = { 0, 25, 50 };
    for (int a = 0; a < 3; a++) {
        char css[240];
        snprintf(css, sizeof(css),
                 ".stack { overflow: auto; width: 100px; height: 100px; align-items: %s; }"
                 ".inner { overflow-y: auto; }"
                 ".floor { min-height: 20px; }",
                 aligns[a]);
        wui_tk_css_sheet sheet = { 0 };
        parse(&sheet, css);
        wui_tk_widget *root = column(NULL, NULL);
        wui_tk_widget *stack = column(root, "stack");
        wui_tk_box_set_direction((wui_tk_box *)stack->userdata, WUI_TK_BOX_STACK);
        wui_tk_widget *inner = column(stack, "inner");
        probe rows[10], floored;
        for (int i = 0; i < 10; i++) {
            add(inner, &rows[i], 50, 50, NULL);
        }
        add(stack, &floored, 50, 300, "floor");
        wui_tk_surface surface = { 0 };
        show(&surface, root, &sheet, wui_tk_vec2i_make(400, 400));
        assert(rect_is(inner->bounds, inner_x[a], 0, 50, 500));
        assert(vec_eq(range_of(inner), 0, 0));
        assert(vec_eq(range_of(stack), 0, 500 - 100));
        /* The floored child aligns within the 500 px that the inner column requires. */
        int floored_y[3] = { 0, 100, 200 };
        assert(rect_is(floored.widget.bounds, inner_x[a], floored_y[a], 50, 300));

        wui_tk_widget_set_hidden(inner, true);
        wui_tk_surface_prepare(&surface);
        assert(rect_is(floored.widget.bounds, inner_x[a], 0, 50, 300));
        assert(vec_eq(range_of(stack), 0, 300 - 100));
        finish(&surface, root, &sheet);
    }
}

static wui_tk_label *text(wui_tk_widget *parent, const char *value, const char *class_name) {
    wui_tk_label *label = wui_tk_label_new(parent, value);
    assert(label && wui_tk_widget_set_class(wui_tk_label_widget(label), class_name) == WUI_TK_OK);
    return label;
}

/* A row with min-width: max-content keeps the width of its content, counting growing labels
   and percentage limits at full length, and makes a narrower vertical list scroll
   horizontally. Shorter rows end at the viewport, so their trailing cells stay in view, and
   every row fills a wider list. The last row, without max-content, still shrinks to fit. */
static void max_content_row_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet,
          ".list { overflow-y: auto; align-items: stretch; padding: 2px 0; width: 120px; height: 100px; }"
          ".wide { width: 400px; }"
          ".item { flex-direction: row; width: grow; min-width: max-content; padding: 0 4px; gap: 2px; }"
          ".plain { flex-direction: row; width: grow; }"
          ".name { width: grow; min-width: 0; }"
          ".note { max-width: 40%; }"
          ".badge { flex-shrink: 0; }");
    wui_tk_widget *root = column(NULL, NULL);
    wui_tk_widget *list = column(root, "list");
    wui_tk_widget *rows[3];
    wui_tk_label *names[3];
    probe badges[3];
    static const char *const values[3] = { "a long file name.txt", "short", "a long file name.txt" };
    for (int i = 0; i < 3; i++) {
        rows[i] = column(list, i < 2 ? "item" : "plain");
        names[i] = text(rows[i], values[i], "name");
        text(rows[i], "note", "note");
        add(rows[i], &badges[i], 10, 16, "badge");
    }
    wui_tk_surface surface = { 0 };
    show(&surface, root, &sheet, wui_tk_vec2i_make(500, 400));
    /* 20 and 4 cells of 8 px, the badge, two gaps, and the padding. */
    int content = 160 + 32 + 10 + 2 * 2 + 2 * 4;
    assert(rows[0]->bounds.width == content && rows[0]->bounds.height == 16);
    assert(wui_tk_label_widget(names[0])->bounds.width >= 160);
    assert(wui_tk_rect2i_end(badges[0].widget.bounds).x == content - 4);
    assert(rows[1]->bounds.width == 120 && rows[1]->bounds.height == 16);
    assert(wui_tk_rect2i_end(badges[1].widget.bounds).x == 120 - 4);
    assert(rows[2]->bounds.width == 120 && rows[2]->bounds.height > 16);
    assert(vec_eq(range_of(list), content - 120, 0));
    assert(bar_parts(list, 0) == 2 && bar_parts(list, 1) == 0);

    ui_test_wheel(&surface, 10, 10, WUI_TK_POINTER_WHEEL_DOWN, -1.0f, WUI_TK_UI_MOD_SHIFT);
    wui_tk_surface_prepare(&surface);
    assert(wui_tk_widget_scroll_offset(list).x > 0);
    assert(rows[1]->bounds.x == -wui_tk_widget_scroll_offset(list).x);
    assert(wui_tk_widget_set_scroll_offset(list, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
    assert(wui_tk_widget_scroll_into_view(&badges[0].widget) == WUI_TK_OK);
    wui_tk_surface_prepare(&surface);
    assert(wui_tk_rect2i_end(badges[0].widget.bounds).x == 120);

    /* The width follows the text in both directions, and the offset follows the range. */
    assert(wui_tk_label_set_text(names[0], "a long file name with a suffix.txt") == WUI_TK_OK);
    wui_tk_surface_prepare(&surface);
    assert(rows[0]->bounds.width == content + 14 * 8 && rows[1]->bounds.width == 120);
    assert(wui_tk_label_set_text(names[0], "b.txt") == WUI_TK_OK);
    wui_tk_surface_prepare(&surface);
    assert(rows[0]->bounds.width == 120 && vec_eq(range_of(list), 0, 0));
    assert(vec_eq(wui_tk_widget_scroll_offset(list), 0, 0) && bar_parts(list, 0) == 0);

    assert(wui_tk_label_set_text(names[0], values[0]) == WUI_TK_OK);
    assert(wui_tk_widget_set_class(list, "list wide") == WUI_TK_OK);
    wui_tk_surface_prepare(&surface);
    assert(rows[0]->bounds.width == 400 && rows[1]->bounds.width == 400);
    assert(vec_eq(range_of(list), 0, 0));
    assert(wui_tk_widget_set_class(list, "list") == WUI_TK_OK);
    wui_tk_surface_prepare(&surface);
    assert(rows[0]->bounds.width == content && rows[1]->bounds.width == 120);
    finish(&surface, root, &sheet);
}

/* width: max-content fixes a child at the width of its content on either axis of a row or
   column and in a stack: it neither stretches, grows, nor shrinks. max-width limits it, and
   its text then wraps, while min-width: max-content overrides max-width as in CSS. */
static void max_content_width_test(void) {
    static const wui_tk_box_direction directions[3] = {
        WUI_TK_BOX_ROW, WUI_TK_BOX_COLUMN, WUI_TK_BOX_STACK,
    };
    for (int d = 0; d < 3; d++) {
        wui_tk_css_sheet sheet = { 0 };
        parse(&sheet,
              ".box { align-items: stretch; overflow: auto; width: 100px; height: 100px; }"
              ".fixed { width: max-content; }"
              ".capped { width: max-content; max-width: 48px; }"
              ".floor { min-width: max-content; max-width: 48px; }");
        wui_tk_widget *root = column(NULL, NULL);
        wui_tk_widget *box = column(root, "box");
        wui_tk_box_set_direction((wui_tk_box *)box->userdata, directions[d]);
        wui_tk_widget *shorter = wui_tk_label_widget(text(box, "abcd", "fixed"));
        wui_tk_widget *longer = wui_tk_label_widget(text(box, "abcd efgh ijkl mnop", "fixed"));
        wui_tk_widget *capped = wui_tk_label_widget(text(box, "abcd efgh", "capped"));
        wui_tk_widget *floored = wui_tk_label_widget(text(box, "abcd efgh", "floor"));
        wui_tk_surface surface = { 0 };
        show(&surface, root, &sheet, wui_tk_vec2i_make(400, 400));
        assert(shorter->bounds.width == 4 * 8);
        assert(longer->bounds.width == 19 * 8);
        assert(capped->bounds.width == 48);
        assert(floored->bounds.width == 9 * 8);
        if (directions[d] == WUI_TK_BOX_COLUMN) {
            assert(longer->bounds.height == 16 && capped->bounds.height == 32);
            assert(floored->bounds.y == wui_tk_rect2i_end(capped->bounds).y);
        }
        int content = directions[d] == WUI_TK_BOX_ROW ? 32 + 152 + 48 + 72 : 152;
        assert(range_of(box).x == content - 100);
        finish(&surface, root, &sheet);
    }
}

typedef struct narrow_host {
    wui_tk_widget widget;
    int measured_width;
    int placed_width;
} narrow_host;

static wui_tk_vec2i narrow_host_measure(const wui_tk_widget *widget, wui_tk_constraints constraints) {
    const narrow_host *host = WUI_TK_CONTAINER_OF((wui_tk_widget *)widget, narrow_host, widget);
    wui_tk_constraints wide = { 0 };
    wide.min.x = host->measured_width;
    wide.max = wui_tk_vec2i_make(host->measured_width, constraints.max.y);
    (void)wui_tk_widget_measure(widget->first_child, wide);
    return constraints.max;
}

static void narrow_host_layout(wui_tk_widget *widget, wui_tk_rect2i bounds) {
    const narrow_host *host = WUI_TK_CONTAINER_OF(widget, narrow_host, widget);
    bounds.width = host->placed_width;
    wui_tk_widget_place(widget->first_child, bounds);
}

static const wui_tk_widget_ops NARROW_HOST_OPS = {
    .name = "narrow_host",
    .measure_px = narrow_host_measure,
    .layout_px = narrow_host_layout,
};

/* A parent can place a list narrower than it measured the list. Labels then keep the width
   that they grew to in the wider pass as their measured size, which does not count as the
   content width of their row: the short row still ends at the viewport. */
static void max_content_placed_narrower_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet,
          ".list { overflow: auto; align-items: stretch; }"
          ".item { flex-direction: row; min-width: max-content; }"
          ".name { width: grow; }");
    narrow_host host = { .measured_width = 600, .placed_width = 100 };
    wui_tk_widget_init(&host.widget, &NARROW_HOST_OPS, NULL);
    wui_tk_widget *list = column(&host.widget, "list");
    wui_tk_widget *longer = column(list, "item");
    text(longer, "a long file name.txt", "name");
    wui_tk_widget *shorter = column(list, "item");
    text(shorter, "short", "name");
    wui_tk_widget *empty = column(list, "item");
    wui_tk_surface surface = { 0 };
    show(&surface, &host.widget, &sheet, wui_tk_vec2i_make(400, 400));
    assert(list->bounds.width == 100);
    assert(longer->bounds.width == 160 && shorter->bounds.width == 100 && empty->bounds.width == 100);
    assert(vec_eq(range_of(list), 60, 0));
    finish(&surface, &host.widget, &sheet);
}

/* A custom widget that measures its child with a width limit receives the content width, as
   it does with a pixel min-width, and max-width limits a max-content width there too. */
static void max_content_measured_directly_test(void) {
    wui_tk_css_sheet sheet = { 0 };
    parse(&sheet,
          ".floor { min-width: max-content; }"
          ".fixed { width: max-content; }"
          ".capped { width: max-content; max-width: 48px; }");
    static const struct { const char *cls; const char *value; int w; int h; } cases[] = {
        { "floor", "abcd efgh ijkl", 14 * 8, 16 }, { "fixed", "abcd efgh ijkl", 14 * 8, 16 },
        { "fixed", "ab", 2 * 8, 16 }, { "capped", "abcd efgh ijkl", 48, 48 },
    };
    wui_tk_widget *root = column(NULL, NULL);
    wui_tk_widget *row = column(root, "floor");
    text(row, cases[0].value, "row");
    wui_tk_widget *labels[4];
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i++) {
        labels[i] = wui_tk_label_widget(text(root, cases[i].value, cases[i].cls));
    }
    wui_tk_surface surface = { 0 };
    show(&surface, root, &sheet, wui_tk_vec2i_make(400, 400));
    wui_tk_constraints narrow = { .max = wui_tk_vec2i_make(80, 400) };
    assert(vec_eq(wui_tk_widget_measure(row, narrow), 14 * 8, 16));
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i++) {
        /* The parent limit still bounds a fixed width, as it bounds one in pixels. */
        int w = i > 0u ? wui_tk_min_i32(cases[i].w, 80) : cases[i].w;
        wui_tk_vec2i size = wui_tk_widget_measure(labels[i], narrow);
        assert(size.x == w && (i == 1u || size.y == cases[i].h));
    }
    finish(&surface, root, &sheet);
}

int main(void) {
    pane_in_scrolling_frame_test();
    explicit_minimum_test();
    wrapping_row_test();
    shrinking_row_in_list_test();
    table_row_in_list_test();
    stack_scroll_container_test();
    clamp_after_placement_test();
    rewrapped_offset_test();
    pending_offset_past_range_test();
    anchored_child_in_stack_test();
    stack_alignment_in_scroll_container_test();
    max_content_row_test();
    max_content_width_test();
    max_content_placed_narrower_test();
    max_content_measured_directly_test();
    wui_tk_ui_shutdown();
    printf("PASS: overflow layout tests\n");
    return 0;
}
