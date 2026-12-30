/* Logical custom widgets on a retained tree that moves between display scales. */

#include "wui_tk/custom.h"
#include "../font/fixture_font.h"
#include "ui_test_helpers.h"

#include <math.h>

static const wui_tk_text_spec font = { .family = "WUI TK Custom Fixture", .size = 20.0f };
static const wui_tk_rect2f regions[] = {
    { -6.5f, 2.25f, 5.0f, 8.5f },
    { -1.5f, 2.25f, 6.75f, 8.5f },
    { 5.25f, 2.25f, 12.5f, 8.5f },
};

typedef struct probe {
    wui_tk_vec2f available, measured, text, motion, tooltip;
    wui_tk_vec2i raw;
    wui_tk_vec2f scroll, drag, offset;
    bool distance;
    wui_tk_rect2f root, child;
} probe;

static wui_tk_vec2f measure_child(const wui_tk_widget *widget, wui_tk_constraintsf limits) {
    (void)widget;
    assert(limits.min.x == 4 && limits.min.y == 8);
    assert(limits.max.x == 96 && limits.max.y == INFINITY);
    return wui_tk_vec2f_make(64, 48);
}

static wui_tk_vec2f measure_root(const wui_tk_widget *widget, wui_tk_constraintsf limits) {
    probe *p = widget->userdata;
    p->available = limits.max;
    p->measured = wui_tk_custom_measure_child(wui_tk_widget_child_at(widget, 0),
        (wui_tk_constraintsf){ .min = { 4, 8 }, .max = { 96, INFINITY } });
    return limits.max;
}

static void layout_root(wui_tk_widget *widget, wui_tk_rect2f bounds) {
    probe *p = widget->userdata;
    p->root = bounds;
    wui_tk_custom_place_child(wui_tk_widget_child_at(widget, 0),
        wui_tk_rect2f_make(13, 9, p->measured.x, p->measured.y));
}

static void layout_child(wui_tk_widget *widget, wui_tk_rect2f bounds) {
    probe *p = widget->userdata;
    p->child = bounds;
}

static void paint_pixels(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    (void)widget;
    assert(wui_tk_paint_rect(paint, wui_tk_rect2i_make(1, 2, 3, 4), wui_tk_rgb(0, 0, 0)));
}

static void paint_child(const wui_tk_widget *widget, wui_tk_canvas *canvas) {
    probe *p = widget->userdata;
    assert(wui_tk_rect2f_eq(canvas->bounds, p->child));
    assert(wui_tk_rect2f_eq(canvas->bounds, wui_tk_custom_bounds(widget)));
    for (uint8_t i = 0; i < 3; i++) {
        assert(wui_tk_canvas_rect(canvas, regions[i], wui_tk_rgb(i + 1, 0, 0)));
    }
    assert(wui_tk_canvas_circle(canvas, wui_tk_vec2f_make(28, 20), 4, wui_tk_rgba(9, 0, 0, 99)));
    static const uint32_t pixel = 0xffffffffu;
    const wui_tk_image_ref image = { .pixels = &pixel, .size = { 1, 1 } };
    wui_tk_rect2f box = wui_tk_rect2f_make(32, 12, 8, 8);
    assert(wui_tk_canvas_image(canvas, box, &image, 0));
    assert(wui_tk_canvas_image(canvas, box, &image, 128));
    wui_tk_str text = WUI_TK_LIT("AB\nC");
    p->text = wui_tk_widget_measure_text(widget, font, text);
    assert(wui_tk_canvas_text(canvas, wui_tk_rect2f_make(4, 16, p->text.x, p->text.y),
                              text, wui_tk_rgb(255, 255, 255), font));
}

static bool hit(const wui_tk_widget *widget, wui_tk_vec2f pos) {
    return wui_tk_custom_contains(widget, regions[2], pos);
}

static wui_tk_cursor cursor(const wui_tk_widget *widget, wui_tk_vec2f pos) {
    return hit(widget, pos) ? WUI_TK_CURSOR_HAND : WUI_TK_CURSOR_ARROW;
}

static const char *tooltip(const wui_tk_widget *widget, wui_tk_vec2f pos) {
    probe *p = widget->userdata;
    p->tooltip = pos;
    return "Region";
}

static bool event(wui_tk_widget *widget, const wui_tk_custom_event *ev) {
    probe *p = widget->userdata;
    if (ev->raw->kind == WUI_TK_EVENT_DRAG_OVER) {
        p->drag = ev->pos;
        return true;
    }
    if (ev->raw->kind != WUI_TK_EVENT_POINTER) return false;
    if (ev->raw->data.pointer.kind == WUI_TK_POINTER_SCROLL) {
        p->scroll = ev->scroll;
        p->offset = wui_tk_scroll_delta(ev, wui_tk_vec2f_make(32, 20));
        p->distance = ev->scroll_is_distance;
        return true;
    }
    if (ev->raw->data.pointer.kind != WUI_TK_POINTER_MOTION) return false;
    p->motion = ev->pos;
    p->raw = ev->raw->data.pointer.pos;
    return true;
}

static const wui_tk_scene_op *find_op(const wui_tk_scene *scene, uint8_t kind, uint8_t red) {
    for (uint32_t i = 0; i < scene->op_count; i++) {
        const wui_tk_scene_op *op = &scene->ops[i];
        if (op->kind == kind && op->color0.r == red) {
            return op;
        }
    }
    assert(false);
    return NULL;
}

static int32_t px(float scale, float value) {
    return (int32_t)lroundf(scale * value);
}

static void check_regions(wui_tk_surface *surface, wui_tk_widget *child,
                          const wui_tk_scene *scene, float scale) {
    wui_tk_rect2i bounds = wui_tk_widget_bounds(child);
    assert(ui_test_rect_is(bounds, px(scale, 13), px(scale, 9), px(scale, 64), px(scale, 48)));
    assert(ui_test_rect_is(find_op(scene, WUI_TK_OP_RECT, 0)->bounds_px, 1, 2, 3, 4));

    const wui_tk_scene_op *circle = find_op(scene, WUI_TK_OP_CIRCLE, 9);
    assert(circle->opacity == 99 && circle->param0 == px(scale, 4));
    assert(scene->cpu_image_count == 1);
    const wui_tk_scene_op *image = find_op(scene, WUI_TK_OP_IMAGE, 0);
    assert(image->opacity == 128 && image->bounds_px.width == px(scale, 8));

    /* Snapping widths independently would leave gaps or overlaps at these edges. */
    const float edges[] = { -6.5f, -1.5f, 5.25f, 17.75f };
    wui_tk_rect2i rect = {0};
    for (uint8_t i = 0; i < 3; i++) {
        rect = find_op(scene, WUI_TK_OP_RECT, i + 1)->bounds_px;
        assert(rect.x == bounds.x + px(scale, edges[i]));
        assert(rect.x + rect.width == bounds.x + px(scale, edges[i + 1]));
        assert(rect.y == bounds.y + px(scale, 2.25f));
        assert(rect.y + rect.height == bounds.y + px(scale, 10.75f));
    }
    for (int32_t x = rect.x - 1; x <= rect.x + rect.width; x++) {
        wui_tk_vec2i pos = wui_tk_vec2i_make(x, rect.y);
        bool hits_child = wui_tk_surface_hit_test(surface, pos) == child;
        assert(hits_child == wui_tk_rect2i_contains(rect, pos));
    }
    int32_t x = rect.x + rect.width - 1, y = rect.y + rect.height - 1;
    assert(ui_test_motion(surface, x, y, 0));
    assert(wui_tk_surface_cursor(surface) == WUI_TK_CURSOR_HAND);
    const probe *p = child->userdata;
    assert(ui_test_vec_is(p->raw, x, y));
    wui_tk_vec2f local = wui_tk_vec2f_make((float)(x - bounds.x) / scale, (float)(y - bounds.y) / scale);
    assert(wui_tk_vec2f_eq(p->motion, local));
    assert(wui_tk_vec2f_eq(p->tooltip, local));

    wui_tk_drag_event drag = { .pos = p->raw };
    wui_tk_ui_event ev = wui_tk_ui_event_drag(WUI_TK_EVENT_DRAG_OVER, &drag, 1);
    assert(wui_tk_surface_drop_event(surface, child, &ev));
    assert(wui_tk_vec2f_eq(p->drag, local));

    wui_tk_pointer_event scroll = {
        .kind = WUI_TK_POINTER_SCROLL, .pos = p->raw,
        .scroll_x = 4 * scale, .scroll_y = -8 * scale,
    };
    ev = wui_tk_ui_event_pointer(scroll, 2);
    assert(wui_tk_surface_dispatch(surface, &ev));
    assert(p->distance && wui_tk_vec2f_eq(p->scroll, wui_tk_vec2f_make(4, -8)));
    assert(wui_tk_vec2f_eq(p->offset, wui_tk_vec2f_make(4, 8)));
    scroll.scroll_x = 0;
    scroll.scroll_y = 2;
    scroll.notches = true;
    ev = wui_tk_ui_event_pointer(scroll, 3);
    assert(wui_tk_surface_dispatch(surface, &ev));
    assert(!p->distance && p->scroll.y == 2);
    scroll = (wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_SCROLL, .pos = p->raw,
        .button = WUI_TK_POINTER_WHEEL_LEFT, .scroll_delta = -0.25f,
    };
    ev = wui_tk_ui_event_pointer(scroll, 4);
    assert(wui_tk_surface_dispatch(surface, &ev));
    assert(!p->distance && p->scroll.x == -0.25f);
    assert(wui_tk_vec2f_eq(p->offset, wui_tk_vec2f_make(-8, 0)));
    scroll.scroll_x = -0.25f;
    scroll.scroll_y = 0.125f;
    ev = wui_tk_ui_event_pointer(scroll, 5);
    assert(wui_tk_surface_dispatch(surface, &ev));
    assert(!p->distance && wui_tk_vec2f_eq(p->offset, wui_tk_vec2f_make(-8, -2.5f)));
}

static void check_text(const wui_tk_scene *scene, wui_tk_font_session *fonts,
                       const probe *p, float scale) {
    wui_tk_font_text_style style = {
        .family = font.family, .size_px = font.size * scale, .device_pixel_ratio = scale,
    };
    wui_tk_font_text_extent extent;
    assert(wui_tk_font_measure_text_px(fonts, &style, WUI_TK_LIT("AB"), 0, &extent) == WUI_TK_OK);
    assert(fabsf(p->text.x * scale - extent.width_px) < 0.001f);
    assert(fabsf(p->text.y * scale - extent.height_px) < 0.001f);
    const wui_tk_scene_op *op = find_op(scene, WUI_TK_OP_TEXT_RUN, 255);
    assert(wui_tk_str_eq(wui_tk_scene_op_text(scene, op), WUI_TK_LIT("AB")));
    assert(op->param0 == style.size_px);
    assert(ui_test_rect_is(op->bounds_px, px(scale, 17), px(scale, 25),
                           px(scale, p->text.x), px(scale, p->text.y)));
}

static void check_scroll_units(void) {
    wui_tk_vec2f step = wui_tk_vec2f_make(40, 24);
    wui_tk_pointer_event p = {
        .kind = WUI_TK_POINTER_SCROLL, .scroll_x = 0.25f, .scroll_y = -0.5f,
    };
    /* An axes-only event is already a distance, even without a surface. */
    assert(wui_tk_vec2f_eq(wui_tk_scroll_delta_px(&p, step), wui_tk_vec2f_make(0.25f, 0.5f)));
    p.notches = true;
    p.mods = WUI_TK_UI_MOD_SHIFT;
    assert(wui_tk_vec2f_eq(wui_tk_scroll_delta_px(&p, step), wui_tk_vec2f_make(10, 12)));
    p.scroll_x = 0;
    assert(wui_tk_vec2f_eq(wui_tk_scroll_delta_px(&p, step), wui_tk_vec2f_make(20, 0)));
    p.scroll_y = 0;
    p.notches = false;
    p.scroll_lines = 1;
    p.scroll_delta = 0.125f;
    assert(wui_tk_vec2f_eq(wui_tk_scroll_delta_px(&p, step), wui_tk_vec2f_make(-5, 0)));
    p.scroll_is_distance = true;
    p.button = WUI_TK_POINTER_WHEEL_RIGHT;
    assert(wui_tk_vec2f_eq(wui_tk_scroll_delta_px(&p, step), wui_tk_vec2f_make(0.125f, 0)));
    p.scroll_x = NAN;
    p.scroll_y = -0.5f;
    p.mods = 0;
    assert(wui_tk_vec2f_eq(wui_tk_scroll_delta_px(&p, step), wui_tk_vec2f_make(0, 0.5f)));

    float fraction = 0;
    assert(wui_tk_scroll_accumulate(&fraction, -0.75f) == 0);
    assert(wui_tk_scroll_accumulate(&fraction, NAN) == 0);
    assert(wui_tk_scroll_accumulate(&fraction, -0.5f) == -1);
    assert(wui_tk_scroll_accumulate(&fraction, 1.25f) == 1 && fraction == 0);
    assert(wui_tk_scroll_accumulate(&fraction, 1e30f) == (1 << 24) && fraction == 0);

    int64_t end = INT64_C(1) << 35;
    fraction = 0.5f;
    assert(wui_tk_scroll_clamp(-1, end, &fraction) == 0 && fraction == 0.5f);
    assert(wui_tk_scroll_clamp(end + 1, end, &fraction) == end && fraction == 0);
    fraction = -0.5f;
    assert(wui_tk_scroll_clamp(1, -1, &fraction) == 0 && fraction == 0);

    /* A terminal row is exactly forty one-pixel updates in either direction. */
    for (int sign = -1; sign <= 1; sign += 2) {
        for (int n = 1; n < 40; n++) {
            assert(wui_tk_scroll_accumulate_steps(&fraction, (float)sign, 40) == 0);
        }
        assert(wui_tk_scroll_accumulate_steps(&fraction, (float)sign, 0) == 0);
        assert(wui_tk_scroll_accumulate_steps(&fraction, (float)sign, 40) == sign);
        assert(fraction == 0.0f);
    }
}

int main(void) {
    check_scroll_units();
    static const wui_tk_widget_ops root_ops = {
        .paint_px = paint_pixels, .measure = measure_root, .layout = layout_root,
    };
    static const wui_tk_widget_ops child_ops = {
        .measure = measure_child, .layout = layout_child, .paint = paint_child,
        .hit_test = hit, .event = event, .cursor = cursor, .tooltip = tooltip,
    };
    probe p = {0};
    wui_tk_widget root = {0}, child = {0};
    wui_tk_widget_init(&root, &root_ops, &p);
    wui_tk_widget_init(&child, &child_ops, &p);
    assert(wui_tk_widget_add_child(&root, &child));
    wui_tk_surface surface = {0};
    wui_tk_scene scene = {0};
    ui_test_show(&surface, &root, NULL, wui_tk_vec2i_make(241, 161));

    uint8_t data[FIXTURE_FONT_MAX_BYTES];
    size_t len = fixture_font_build(font.family, data, sizeof(data));
    wui_tk_font_session *fonts = NULL;
    assert(len && wui_tk_font_new_session(&fonts) == WUI_TK_OK);
    const wui_tk_font_attach_args args = { .role = WUI_TK_FONT_REGULAR };
    assert(wui_tk_font_attach_memory(fonts, data, len, &args) == WUI_TK_OK);
    wui_tk_surface_set_fonts(&surface, fonts);

    const float scales[] = { 1, 1.25f, 1.5f, 2, 1 };
    for (size_t i = 0; i < sizeof(scales) / sizeof(scales[0]); i++) {
        float scale = scales[i];
        wui_tk_font_begin_frame(fonts, scale);
        wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
            .dpi_scale = scale,
        });
        assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
        assert(wui_tk_vec2f_eq(p.available, wui_tk_vec2f_make(241 / scale, 161 / scale)));
        assert(wui_tk_rect2f_eq(p.root, wui_tk_rect2f_make(0, 0, p.available.x, p.available.y)));
        assert(wui_tk_rect2f_eq(p.child, wui_tk_rect2f_make(0, 0, 64, 48)));
        check_regions(&surface, &child, &scene, scale);
        check_text(&scene, fonts, &p, scale);

        if (scale == 2) {
            wui_tk_surface_set_fonts(&surface, NULL);
            assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
            assert(p.text.x == 16 && p.text.y == 16);
            const wui_tk_scene_op *grid = ui_test_find_grid_text(&scene, "AB");
            assert(grid && grid->grid_text.advance == 16 && grid->grid_text.cell_h == 32);
            wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
                .dpi_scale = scale, .cell_w = 11, .cell_h = 19,
            });
            assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
            grid = ui_test_find_grid_text(&scene, "AB");
            assert(grid && grid->grid_text.advance == 11 && grid->grid_text.cell_h == 19);
            wui_tk_surface_set_fonts(&surface, fonts);
        }
    }
    wui_tk_scene_destroy(&scene);
    ui_test_finish(&surface, &root, NULL);
    wui_tk_font_done_session(fonts);
    wui_tk_ui_shutdown();
    return 0;
}
