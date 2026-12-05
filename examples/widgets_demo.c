#include <inttypes.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <wui_tk/app.h>

static const char *const THEME_NAMES[] = { "Dark", "Midnight", "Contrast", "Light" };
static const char *const REGION_NAMES[] = { "Full", "Top", "Bottom" };
enum { THEME_COUNT = 4, REGION_COUNT = 3 };
enum {
    ACT_FIT = 1, ACT_FILL, ACT_TRANSFORM, ACT_RESET, ACT_OPACITY, ACT_ROTATION, ACT_INPUT,
    ACT_THEME = 16, ACT_REGION = 24,
};

static const float DEFAULT_SPLIT = 0.55f;

static const char DEMO_CSS[] =
    ":root { --fg: var(--text); --muted: var(--text-muted); --control-bg: var(--surface-raised);"
    " --control-hover-bg: var(--surface-hover); --button-focus-fg: var(--text);"
    " --selection-bg: var(--surface-hover); --selection-fg: var(--text); --caret-color: var(--text); }"
    ".demo { background: var(--bg); padding: 14px; gap: 10px; align-items: stretch; }"
    ".demo-header { gap: 4px; }"
    ".demo-title { color: var(--fg); }"
    ".demo-meta { color: var(--text-secondary); }"
    ".demo-heading, .demo-status { color: var(--accent); }"
    ".demo-split, .demo-scroll { width: grow; height: grow; }"
    ".demo-pane { padding: 12px; background: var(--surface); border-color: var(--border);"
    " border-width: 1px; border-radius: 8px; align-items: stretch; }"
    ".demo-content { width: grow; align-items: stretch; gap: 8px; }"
    ".demo-row { flex-wrap: wrap; align-items: center; gap: 8px; }"
    ".demo-flex { width: grow; }"
    ".demo-slider { width: grow; height: 24px; }"
    ".demo-sample { padding: 6px 8px; background: var(--field); color: var(--fg); border-radius: 4px; }"
    ".demo-grip { color: var(--border-strong); cursor: ew-resize; }"
    ".demo-grip:hover, .demo-grip:active, .demo-grip:focus-visible { color: var(--accent); }"
    ".demo-tile, .demo-target, .demo-pad { background: var(--field); border-color: var(--border-strong);"
    " border-width: 1px; border-radius: 6px; }"
    ".demo-tile, .demo-target { padding: 10px; }"
    ".demo-tile { background: var(--surface-raised); cursor: grab; }"
    ".demo-tile:hover, .demo-tile:focus-visible, .demo-pad:focus-visible { border-color: var(--accent); }"
    ".demo-tile:active, .demo-target:checked { background: var(--surface-hover); border-color: var(--accent); }"
    ".demo-pad { height: 216px; cursor: crosshair; }";

typedef struct demo {
    wui_tk_css_sheet sheets[THEME_COUNT];
    wui_tk_theme_preset theme;
    wui_tk_widget *root, *panes[2], *transform, *tile, *target;
    wui_tk_widget stats_line, split, grip, pad;
    wui_tk_scrollview scroll[2];
    wui_tk_toggle themes[THEME_COUNT], regions[REGION_COUNT];
    wui_tk_slider opacity, rotation;
    wui_tk_label *host, *stats, *status, *opacity_value, *rotation_value, *drops_value, *coords;
    wui_tk_widget *drag;
    wui_tk_vec2f point;
    float split_fraction;
    int32_t grab_x;
    uint64_t grip_click_ms;
    wui_tk_vec2i grip_click_pos;
    int region;
    unsigned fits, fills, drops;
    /* wui_tk_time_now_ns() when the current frame started. Read on the UI thread only. */
    uint64_t frame_start_ns;
    /* Frame start to display presentation of the newest presented frame in nanoseconds,
     * shifted left by one, with bit 0 set when the time is an estimate; 0 before the host
     * reports a frame. on_presented writes it on the UI thread or a presentation feedback
     * thread, so the time and its estimate bit share a single atomic value. */
    _Atomic uint64_t display_ns;
} demo;

static const char *renderer_name(wui_tk_app_renderer renderer) {
    return renderer == WUI_TK_APP_RENDERER_VULKAN ? "Vulkan"
        : renderer == WUI_TK_APP_RENDERER_METAL ? "Metal" : "CPU";
}

static wui_tk_status load_styles(demo *ui) {
    wui_tk_css_sheet layout = {0};
    wui_tk_status status = wui_tk_css_parse_deferred(&layout, wui_tk_cstr(DEMO_CSS), NULL, NULL);
    for (int i = 0; status == WUI_TK_OK && i < THEME_COUNT; i++) {
        wui_tk_palette palette = wui_tk_palette_preset((wui_tk_theme_preset)i);
        wui_tk_css_sheet theme = {0};
        status = wui_tk_css_from_palette(&theme, &palette, NULL);
        wui_tk_css_init_default(&ui->sheets[i]);
        if (status == WUI_TK_OK) status = wui_tk_css_sheet_append(&ui->sheets[i], &theme);
        if (status == WUI_TK_OK) status = wui_tk_css_sheet_append(&ui->sheets[i], &layout);
        wui_tk_css_sheet_destroy(&theme);
    }
    wui_tk_css_sheet_destroy(&layout);
    return status;
}

static void set_choice(wui_tk_toggle *choices, int count, int chosen) {
    for (int i = 0; i < count; i++) {
        wui_tk_toggle_set_checked(&choices[i], i == chosen);
    }
}

static void refresh_transform(demo *ui) {
    (void)wui_tk_label_set_textf(ui->opacity_value, "Opacity: %.0f%%", (double)wui_tk_slider_value(&ui->opacity));
    (void)wui_tk_label_set_textf(ui->rotation_value, "Rotation: %.0f deg", (double)wui_tk_slider_value(&ui->rotation));
    wui_tk_widget_invalidate_flags(&ui->pad, WUI_TK_WIDGET_INVALIDATE_PAINT);
}

static bool demo_action(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    demo *ui = userdata;
    int id = action->id;
    if (action->kind == WUI_TK_ACTION_CHANGE) {
        if (id == ACT_OPACITY || id == ACT_ROTATION) {
            refresh_transform(ui);
            (void)wui_tk_label_set_text(ui->status, id == ACT_OPACITY ? "Changed opacity" : "Changed rotation");
        } else if (id == ACT_INPUT) {
            const wui_tk_input *input = WUI_TK_CONTAINER_OF(source, const wui_tk_input, widget);
            (void)wui_tk_label_set_textf(ui->status, "Edited text (%zu bytes)", strlen(wui_tk_input_text(input)));
        } else {
            return false;
        }
        return true;
    }
    if (action->kind != WUI_TK_ACTION_ACTIVATE) {
        return false;
    }
    if (id >= ACT_THEME && id < ACT_THEME + THEME_COUNT) {
        int i = id - ACT_THEME;
        ui->theme = (wui_tk_theme_preset)i;
        set_choice(ui->themes, THEME_COUNT, i);
        wui_tk_surface *surface = wui_tk_widget_surface(source);
        wui_tk_palette palette = wui_tk_palette_preset(ui->theme);
        wui_tk_surface_set_sheet(surface, &ui->sheets[i]);
        wui_tk_surface_set_theme(surface, &palette, NULL);
        (void)wui_tk_label_set_textf(ui->status, "Theme: %s", THEME_NAMES[i]);
        return true;
    }
    if (id >= ACT_REGION && id < ACT_REGION + REGION_COUNT) {
        ui->region = id - ACT_REGION;
        set_choice(ui->regions, REGION_COUNT, ui->region);
        wui_tk_widget_invalidate_flags(&ui->pad, WUI_TK_WIDGET_INVALIDATE_PAINT);
        (void)wui_tk_label_set_textf(ui->status, "Split screen: %s", REGION_NAMES[ui->region]);
        return true;
    }
    switch (id) {
    case ACT_FIT:
        (void)wui_tk_label_set_textf(ui->status, "Fit to frame (%u)", ++ui->fits);
        return true;
    case ACT_FILL:
        (void)wui_tk_label_set_textf(ui->status, "Fill frame (%u)", ++ui->fills);
        return true;
    case ACT_TRANSFORM:
        wui_tk_widget_set_hidden(ui->transform, action->index == 0);
        return true;
    case ACT_RESET:
        wui_tk_slider_set_value(&ui->opacity, 100.0f);
        wui_tk_slider_set_value(&ui->rotation, 0.0f);
        refresh_transform(ui);
        (void)wui_tk_label_set_text(ui->status, "Reset opacity and rotation");
        return true;
    default:
        return false;
    }
}

static wui_tk_vec2i preferred_size(const wui_tk_widget *widget, wui_tk_constraints constraints,
                                    int32_t width, int32_t height) {
    const wui_tk_css_scale_ctx *scale = &widget->style_scale;
    return wui_tk_constraints_clamp(constraints, wui_tk_vec2i_make(wui_tk_ctx_px(scale, width),
                                                                 wui_tk_ctx_px(scale, height)));
}

static wui_tk_vec2i measure_split(const wui_tk_widget *widget, wui_tk_constraints constraints) {
    return preferred_size(widget, constraints, 640, 400);
}

static wui_tk_vec2i measure_grip(const wui_tk_widget *widget, wui_tk_constraints constraints) {
    return preferred_size(widget, constraints, 12, 48);
}

static wui_tk_vec2i measure_pad(const wui_tk_widget *widget, wui_tk_constraints constraints) {
    return preferred_size(widget, constraints, 160, 216);
}

static int32_t divider_width(const demo *ui, int32_t width) {
    return wui_tk_min_i32(wui_tk_ctx_px(&ui->split.style_scale, 12), width);
}

static void layout_split(wui_tk_widget *widget, wui_tk_rect2i bounds) {
    demo *ui = widget->userdata;
    int32_t divider = divider_width(ui, bounds.width);
    int32_t available = bounds.width - divider;
    int32_t left = (int32_t)lroundf(ui->split_fraction * (float)available);
    for (int i = 0; i < 2; i++) {
        int32_t width = i == 0 ? left : available - left;
        int32_t x = i == 0 ? bounds.x : bounds.x + left + divider;
        wui_tk_vec2i size = wui_tk_vec2i_make(width, bounds.height);
        (void)wui_tk_widget_measure(ui->panes[i], (wui_tk_constraints){ .min = size, .max = size });
        wui_tk_widget_place(ui->panes[i], wui_tk_rect2i_make(x, bounds.y, width, bounds.height));
    }
    wui_tk_widget_place(&ui->grip, wui_tk_rect2i_make(bounds.x + left, bounds.y, divider, bounds.height));
}

static void paint_grip(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    wui_tk_rect2i r = wui_tk_paint_bounds(paint);
    int32_t width = wui_tk_min_i32(r.width, wui_tk_ctx_px(&widget->style_scale, 2));
    int32_t height = wui_tk_min_i32(r.height, wui_tk_ctx_px(&widget->style_scale, 48));
    r = wui_tk_rect2i_make((r.width - width) / 2, (r.height - height) / 2, width, height);
    wui_tk_paint_rounded_rect(paint, r, width, widget->style.text_color);
}

static wui_tk_rect2i pad_area(const wui_tk_widget *widget, wui_tk_rect2i bounds) {
    return wui_tk_rect2i_inset(bounds, wui_tk_ctx_px(&widget->style_scale, 18));
}

static void paint_pad(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    const demo *ui = widget->userdata;
    wui_tk_paint_box_style box = wui_tk_paint_box_style_of(&widget->style, &widget->style_scale);
    wui_tk_rect2i fill;
    if (!wui_tk_paint_box(paint, wui_tk_paint_bounds(paint), &box, &fill)) return;
    wui_tk_rect2i area = pad_area(widget, wui_tk_paint_bounds(paint));
    if (wui_tk_rect2i_is_empty(area) || !wui_tk_paint_push_clip(paint, fill)) return;
    wui_tk_palette palette = wui_tk_palette_preset(ui->theme);
    wui_tk_rect2i region = fill;
    if (ui->region != 0) {
        int32_t half = fill.height / 2;
        region.y += ui->region == 2 ? half : 0;
        region.height = ui->region == 2 ? fill.height - half : half;
    }
    wui_tk_paint_rect(paint, region, wui_tk_color_opacity(palette.accent, 0.10f));
    wui_tk_vec2i middle = wui_tk_rect2i_center(area);
    wui_tk_paint_rect(paint, wui_tk_rect2i_make(fill.x, middle.y, fill.width, 1), palette.border);
    wui_tk_paint_rect(paint, wui_tk_rect2i_make(middle.x, fill.y, 1, fill.height), palette.border);
    int32_t x = area.x + (int32_t)lroundf(ui->point.x * (float)area.width);
    int32_t y = area.y + (int32_t)lroundf(ui->point.y * (float)area.height);
    int32_t radius = wui_tk_ctx_px(&widget->style_scale, 8);
    float angle = wui_tk_slider_value(&ui->rotation) * 0.0174532925f;
    int32_t tip_x = x + (int32_t)lroundf(1.6f * (float)radius * cosf(angle));
    int32_t tip_y = y + (int32_t)lroundf(1.6f * (float)radius * sinf(angle));
    wui_tk_color accent = ui->drag == widget ? palette.accent_hover : palette.accent;
    accent = wui_tk_color_opacity(accent, wui_tk_slider_value(&ui->opacity) / 100.0f);
    wui_tk_paint_rounded_rect(paint, wui_tk_rect2i_make(x - radius, y - radius, radius * 2, radius * 2), radius, accent);
    int32_t tip = wui_tk_ctx_px(&widget->style_scale, 2);
    wui_tk_paint_rounded_rect(paint, wui_tk_rect2i_make(tip_x - tip, tip_y - tip, tip * 2, tip * 2), tip, accent);
    wui_tk_paint_pop_clip(paint);
}

static void set_split(demo *ui, float fraction) {
    ui->split_fraction = wui_tk_clamp_f(fraction, 0.30f, 0.70f);
    wui_tk_widget_invalidate_flags(&ui->split, WUI_TK_WIDGET_INVALIDATE_LAYOUT);
    (void)wui_tk_label_set_textf(ui->status, "Divider: %.0f%%", (double)(ui->split_fraction * 100.0f));
}

static void set_point(demo *ui, wui_tk_vec2f point) {
    ui->point = wui_tk_vec2f_clamp(point, wui_tk_vec2f_make(0.0f, 0.0f), wui_tk_vec2f_make(1.0f, 1.0f));
    (void)wui_tk_label_set_textf(ui->coords, "X: %.2f  Y: %.2f", (double)ui->point.x, (double)ui->point.y);
    wui_tk_widget_invalidate_flags(&ui->pad, WUI_TK_WIDGET_INVALIDATE_PAINT);
}

static void record_drop(demo *ui) {
    (void)wui_tk_label_set_textf(ui->drops_value, "Drop target (%u)", ++ui->drops);
    (void)wui_tk_label_set_text(ui->status, "Dropped sample tile #42");
}

static void set_pseudo(wui_tk_widget *widget, unsigned flag, bool on) {
    unsigned state = wui_tk_widget_style_pseudo(widget);
    wui_tk_widget_set_style_pseudo(widget, on ? state | flag : state & ~flag);
}

static void end_drag(demo *ui) {
    wui_tk_widget_release_pointer(ui->drag);
    set_pseudo(ui->drag, WUI_TK_CSS_PSEUDO_ACTIVE, false);
    set_pseudo(ui->target, WUI_TK_CSS_PSEUDO_CHECKED, false);
    ui->drag = NULL;
}

static bool over_drop_target(const demo *ui, wui_tk_vec2i pos) {
    return wui_tk_rect2i_contains(wui_tk_rect2i_intersect(ui->target->bounds, ui->scroll[1].widget.bounds), pos);
}

static void drag_to(demo *ui, wui_tk_widget *widget, wui_tk_vec2i pos) {
    if (widget == &ui->grip) {
        int32_t width = ui->split.bounds.width;
        int32_t span = width - divider_width(ui, width);
        int32_t x = wui_tk_widget_to_local(&ui->split, pos).x;
        if (span > 0) set_split(ui, ((float)x - (float)ui->grab_x) / (float)span);
        ui->grip_click_ms = 0u;
    } else if (widget == &ui->pad) {
        wui_tk_rect2i area = pad_area(widget, widget->bounds);
        if (!wui_tk_rect2i_is_empty(area)) {
            set_point(ui, wui_tk_vec2f_make((float)((int64_t)pos.x - area.x) / (float)area.width,
                                            (float)((int64_t)pos.y - area.y) / (float)area.height));
        }
    } else {
        set_pseudo(ui->target, WUI_TK_CSS_PSEUDO_CHECKED, over_drop_target(ui, pos));
    }
}

static bool drag_event(wui_tk_widget *widget, const wui_tk_ui_event *event, void *userdata) {
    demo *ui = userdata;
    if (event->kind == WUI_TK_EVENT_CAPTURE_LOST || event->kind == WUI_TK_EVENT_FOCUS_OUT ||
        (event->kind == WUI_TK_EVENT_WINDOW_FOCUS && !event->data.window_focused)) {
        if (ui->drag == widget) {
            if (widget == &ui->grip) ui->grip_click_ms = 0u;
            end_drag(ui);
        }
        return false;
    }
    if (event->kind == WUI_TK_EVENT_KEY && event->data.key.action != WUI_TK_UI_KEY_RELEASE) {
        uint8_t key = event->data.key.key;
        int dx = (key == WUI_TK_UI_KEY_RIGHT) - (key == WUI_TK_UI_KEY_LEFT);
        int dy = (key == WUI_TK_UI_KEY_DOWN) - (key == WUI_TK_UI_KEY_UP);
        if (widget == &ui->grip && (dx || key == WUI_TK_UI_KEY_HOME)) {
            set_split(ui, dx ? ui->split_fraction + (float)dx * 0.025f : DEFAULT_SPLIT);
            return true;
        }
        if (widget == &ui->pad && (dx || dy)) {
            set_point(ui, wui_tk_vec2f_make(ui->point.x + (float)dx * 0.025f, ui->point.y + (float)dy * 0.025f));
            return true;
        }
        if (widget == ui->tile && key == WUI_TK_UI_KEY_ENTER) {
            record_drop(ui);
            return true;
        }
    }
    if (event->kind != WUI_TK_EVENT_POINTER) return false;
    const wui_tk_pointer_event *p = &event->data.pointer;
    if (p->kind == WUI_TK_POINTER_PRESS && p->button == WUI_TK_POINTER_BUTTON_PRIMARY && !ui->drag) {
        wui_tk_widget_focus(widget);
        if (widget == &ui->grip) {
            int32_t near = wui_tk_ctx_px(&widget->style_scale, 4);
            wui_tk_vec2i delta = wui_tk_vec2i_sub(p->pos, ui->grip_click_pos);
            uint32_t interval = wui_tk_surface_double_click_interval_ms(wui_tk_widget_surface(widget));
            bool quick = ui->grip_click_ms && event->time_ms >= ui->grip_click_ms &&
                event->time_ms - ui->grip_click_ms <= interval;
            if (p->clicks == 2u || (quick && delta.x >= -near && delta.x <= near &&
                                   delta.y >= -near && delta.y <= near)) {
                ui->grip_click_ms = 0u;
                set_split(ui, DEFAULT_SPLIT);
                return true;
            }
            ui->grip_click_ms = event->time_ms;
            ui->grip_click_pos = p->pos;
            ui->grab_x = wui_tk_widget_to_local(widget, p->pos).x;
        }
        ui->drag = widget;
        wui_tk_widget_capture_pointer(widget);
        set_pseudo(widget, WUI_TK_CSS_PSEUDO_ACTIVE, true);
        if (widget == &ui->pad) drag_to(ui, widget, p->pos);
        return true;
    }
    if (ui->drag != widget) return false;
    if (p->kind == WUI_TK_POINTER_MOTION) {
        drag_to(ui, widget, p->pos);
        return true;
    }
    if (p->kind == WUI_TK_POINTER_RELEASE && p->button == WUI_TK_POINTER_BUTTON_PRIMARY) {
        if (widget == ui->tile && over_drop_target(ui, p->pos)) record_drop(ui);
        end_drag(ui);
        return true;
    }
    return false;
}

static const wui_tk_widget_ops SPLIT_OPS = {
    .name = "demo-split", .measure = measure_split, .layout = layout_split, .clip_children = true,
};
static const wui_tk_widget_ops GRIP_OPS = { .name = "demo-divider", .measure = measure_grip, .paint = paint_grip };
static const wui_tk_widget_ops PAD_OPS = { .name = "demo-pad", .measure = measure_pad, .paint = paint_pad };

/* Runs at the start of every frame, before layout and paint. The runner discards frame
 * requests raised before the scene is built, so these label updates join this frame
 * instead of scheduling another. The timings describe earlier frames: render_ms covers
 * the previous frame's present call, and display_ns covers the newest frame the host
 * reported as presented. */
static uint64_t stats_tick(wui_tk_widget *widget, uint64_t now_ms) {
    (void)now_ms;
    demo *ui = widget->userdata;
    ui->frame_start_ns = wui_tk_time_now_ns();
    wui_tk_app_info info = {0};
    wui_tk_app_get_info(NULL, &info);
    (void)wui_tk_label_set_textf(ui->host, "%.*s / %s | %.2fx (%dx%d)", (int)info.platform.len,
                                 info.platform.data, renderer_name(info.renderer), (double)info.dpr,
                                 info.pixel_size.x, info.pixel_size.y);
    uint64_t display = atomic_load_explicit(&ui->display_ns, memory_order_relaxed);
    if (display) {
        (void)wui_tk_label_set_textf(ui->stats, "Frame %" PRIu64 " | Render %.2f ms | Frame start -> display %.2f ms%s",
                                     info.frame_index, info.render_ms, (double)(display >> 1) / 1e6,
                                     (display & 1u) ? " (estimate)" : "");
    } else {
        (void)wui_tk_label_set_textf(ui->stats, "Frame %" PRIu64 " | Render %.2f ms | Frame start -> display n/a",
                                     info.frame_index, info.render_ms);
    }
    return 0u;
}

/* Tags each frame that the host tracks with its start time. The host calls it after the frame
 * is built and before the frame is queued for display. */
static uint64_t stats_begin_present(void *userdata) {
    const demo *ui = userdata;
    return ui->frame_start_ns;
}

static void stats_presented(void *userdata, const wui_tk_host_presentation *info) {
    demo *ui = userdata;
    if (!info->discarded && info->token && info->presented_ns > info->token) {
        bool estimated = (info->flags & WUI_TK_HOST_PRESENT_ESTIMATED) != 0;
        atomic_store_explicit(&ui->display_ns, ((info->presented_ns - info->token) << 1) | estimated,
                              memory_order_relaxed);
    }
}

/* Wraps the stats label. Without measure or layout, the toolkit sizes it to its child. */
static const wui_tk_widget_ops STATS_OPS = { .name = "demo-stats", .tick = stats_tick };

static void identify(wui_tk_widget *widget, const char *class_name, const char *key) {
    wui_tk_widget_set_style_identity(widget, class_name, NULL, NULL);
    if (key) wui_tk_widget_set_debug_key(widget, key);
}

static wui_tk_label *label(wui_tk_widget *parent, const char *text, const char *class_name) {
    wui_tk_label *out = wui_tk_label_new(parent, text);
    if (out) identify(wui_tk_label_widget(out), class_name, NULL);
    return out;
}

static wui_tk_widget *row(wui_tk_widget *parent) {
    wui_tk_widget *out = wui_tk_row_new(parent);
    if (out) identify(out, "demo-row", NULL);
    return out;
}

static bool button(wui_tk_widget *parent, const char *text, const char *help, int id) {
    wui_tk_button *out = wui_tk_button_new(parent, text);
    if (!out) return false;
    wui_tk_button_set_action_id(out, id);
    identify(wui_tk_button_widget(out), "button demo-flex", NULL);
    return !help || wui_tk_widget_set_accessible_description(wui_tk_button_widget(out), help);
}

static bool choices(wui_tk_widget *parent, wui_tk_toggle *group, const char *const *names, int count, int first_id) {
    wui_tk_widget *strip = row(parent);
    if (!strip) return false;
    for (int i = 0; i < count; i++) {
        wui_tk_radio_init(&group[i]);
        wui_tk_widget *item = wui_tk_toggle_widget(&group[i]);
        if (!wui_tk_widget_add_child(strip, item)) {
            wui_tk_widget_destroy(item);
            return false;
        }
        if (!wui_tk_toggle_set_label(&group[i], names[i])) return false;
        wui_tk_toggle_set_action_id(&group[i], first_id + i);
    }
    set_choice(group, count, 0);
    return true;
}

static bool slider(wui_tk_widget *parent, wui_tk_slider *control, const char *name,
                   float min, float max, float value, int id) {
    wui_tk_slider_init(control);
    wui_tk_widget *widget = wui_tk_slider_widget(control);
    if (!wui_tk_widget_add_child(parent, widget)) {
        wui_tk_widget_destroy(widget);
        return false;
    }
    identify(widget, "slider demo-slider", NULL);
    wui_tk_slider_set_range(control, min, max);
    wui_tk_slider_set_step(control, 1.0f);
    wui_tk_slider_set_value(control, value);
    wui_tk_slider_set_action_id(control, id);
    return wui_tk_widget_set_accessible_name(widget, name);
}

static bool build_controls(demo *ui, wui_tk_widget *panel) {
    if (!label(panel, "Theme", "demo-heading") ||
        !choices(panel, ui->themes, THEME_NAMES, THEME_COUNT, ACT_THEME) ||
        !label(panel, "Frame buttons", "demo-heading")) return false;
    wui_tk_widget *frames = row(panel);
    if (!frames || !button(frames, "Fit to frame", "Preserve the whole image in the frame.", ACT_FIT) ||
        !button(frames, "Fill frame", "Cover the full frame, cropping if required.", ACT_FILL) ||
        !label(panel, "Split screen", "demo-heading") ||
        !choices(panel, ui->regions, REGION_NAMES, REGION_COUNT, ACT_REGION)) return false;

    wui_tk_widget *header = row(panel);
    wui_tk_toggle *expanded = header ? wui_tk_checkbox_new(header, "Transform controls", true) : NULL;
    if (!expanded || !button(header, "Reset", "Reset opacity and rotation.", ACT_RESET)) return false;
    wui_tk_toggle_set_action_id(expanded, ACT_TRANSFORM);
    ui->transform = wui_tk_column_new(panel);
    if (!ui->transform) return false;
    identify(ui->transform, "demo-content", NULL);
    ui->opacity_value = label(ui->transform, "Opacity: 100%", "demo-meta");
    if (!ui->opacity_value || !slider(ui->transform, &ui->opacity, "Opacity", 0.0f, 100.0f, 100.0f, ACT_OPACITY)) return false;
    ui->rotation_value = label(ui->transform, "Rotation: 0 deg", "demo-meta");
    if (!ui->rotation_value || !slider(ui->transform, &ui->rotation, "Rotation", -180.0f, 180.0f, 0.0f, ACT_ROTATION) ||
        !label(panel, "Text selection", "demo-heading")) return false;
    wui_tk_input *input = wui_tk_input_new(panel, "Editable text");
    if (!input || !wui_tk_widget_set_accessible_name(wui_tk_input_widget(input), "Single-line text")) return false;
    wui_tk_input_set_action_id(input, ACT_INPUT);
    wui_tk_label *sample = label(panel, "First caption line\nSecond caption line", "demo-sample");
    if (!sample) return false;
    wui_tk_label_set_selectable(sample, true);
    return label(panel, "Double-click a word or triple-click a line.", "demo-meta") != NULL;
}

static bool drag_control(demo *ui, wui_tk_widget *widget, const char *name, const char *help) {
    wui_tk_widget_set_focusable(widget, true);
    wui_tk_widget_set_event_handler(widget, drag_event, ui);
    return wui_tk_widget_set_accessible_name(widget, name) && wui_tk_widget_set_accessible_description(widget, help);
}

static bool build_sandbox(demo *ui, wui_tk_widget *panel) {
    if (!label(panel, "Drag sandbox", "demo-heading") ||
        !label(panel, "Drag the divider, sample tile, or dot.", "demo-meta")) return false;
    ui->tile = wui_tk_column_new(panel);
    ui->target = wui_tk_column_new(panel);
    if (!ui->tile || !ui->target) return false;
    identify(ui->tile, "demo-tile", "tile");
    identify(ui->target, "demo-target", "drop-target");
    wui_tk_label *text = label(ui->tile, "Drag sample tile #42", "demo-title");
    if (!text || !drag_control(ui, ui->tile, "Sample tile", "Drag to the drop target or press Enter.")) return false;
    wui_tk_widget_set_pointer_transparent(wui_tk_label_widget(text), true);
    ui->drops_value = label(ui->target, "Drop target (0)", "demo-title");
    if (!ui->drops_value || !label(panel, "2D drag pad", "demo-heading")) return false;
    wui_tk_widget_init(&ui->pad, &PAD_OPS, ui);
    if (!wui_tk_widget_add_child(panel, &ui->pad)) return false;
    identify(&ui->pad, "demo-pad", "drag-pad");
    ui->coords = label(panel, "X: 0.50  Y: 0.50", "demo-meta");
    return ui->coords && drag_control(ui, &ui->pad, "2D drag pad", "Drag the dot or use the arrow keys.");
}

static bool build_demo(demo *ui) {
    ui->split_fraction = DEFAULT_SPLIT;
    ui->point = wui_tk_vec2f_make(0.5f, 0.5f);
    ui->root = wui_tk_column_new(NULL);
    if (!ui->root) return false;
    identify(ui->root, "demo", NULL);
    wui_tk_widget_set_action_handler(ui->root, demo_action, ui);
    wui_tk_widget *header = wui_tk_column_new(ui->root);
    if (!header) return false;
    identify(header, "demo-header", NULL);
    if (!label(header, "wui_tk Retained Widgets", "demo-title")) return false;
    ui->host = label(header, "Control gallery and pointer sandbox", "demo-meta");
    if (!ui->host) return false;
    wui_tk_widget_init(&ui->stats_line, &STATS_OPS, ui);
    if (!wui_tk_widget_add_child(header, &ui->stats_line)) return false;
    ui->stats = label(&ui->stats_line, "", "demo-meta");
    if (!ui->stats) return false;
    wui_tk_widget_init(&ui->split, &SPLIT_OPS, ui);
    if (!wui_tk_widget_add_child(ui->root, &ui->split)) return false;
    identify(&ui->split, "demo-split", NULL);
    for (int i = 0; i < 2; i++) {
        ui->panes[i] = wui_tk_column_new(&ui->split);
        if (!ui->panes[i]) return false;
        identify(ui->panes[i], "demo-pane", NULL);
        wui_tk_scrollview_init(&ui->scroll[i]);
        wui_tk_widget *scroll = wui_tk_scrollview_widget(&ui->scroll[i]);
        if (!wui_tk_widget_add_child(ui->panes[i], scroll)) {
            wui_tk_widget_destroy(scroll);
            return false;
        }
        identify(scroll, "demo-scroll", NULL);
        wui_tk_widget *contents = wui_tk_column_new(scroll);
        if (!contents) return false;
        identify(contents, "demo-content", NULL);
        if (!(i == 0 ? build_controls(ui, contents) : build_sandbox(ui, contents))) return false;
    }
    wui_tk_widget_init(&ui->grip, &GRIP_OPS, ui);
    if (!wui_tk_widget_insert_child(&ui->split, &ui->grip, ui->panes[1])) return false;
    identify(&ui->grip, "demo-grip", "divider");
    if (!drag_control(ui, &ui->grip, "Pane divider", "Drag or use Left and Right. Double-click or press Home to reset.")) return false;
    ui->status = label(ui->root, "Ready", "demo-status");
    return ui->status != NULL;
}

int main(int argc, char **argv) {
    wui_tk_app_renderer renderer = WUI_TK_APP_RENDERER_AUTO;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--cpu")) {
            renderer = WUI_TK_APP_RENDERER_CPU;
        } else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            printf("Usage: %s [--cpu]\n", argv[0]);
            puts("WUI_TK_SURFACE and WUI_TK_RENDERER also select the window host and renderer.");
            return EXIT_SUCCESS;
        } else {
            fprintf(stderr, "Unrecognized option: %s\nUsage: %s [--cpu]\n", argv[i], argv[0]);
            return EXIT_FAILURE;
        }
    }
    demo ui = {0};
    const wui_tk_host_observer observer = {
        .begin_present = stats_begin_present, .on_presented = stats_presented, .userdata = &ui,
    };
    wui_tk_status status = load_styles(&ui);
    if (status == WUI_TK_OK && build_demo(&ui)) {
        status = wui_tk_app_run(&(wui_tk_app_desc){
            .title = "wui_tk Retained Widgets", .app_id = "org.wui_tk.example.widgets",
            .size = { .x = 900, .y = 650 }, .renderer = renderer, .sheet = &ui.sheets[0],
            .root = ui.root, .observer = &observer, .userdata = &ui,
        });
    } else {
        wui_tk_widget_destroy(ui.root);
        if (status == WUI_TK_OK) status = WUI_TK_ERR_OUT_OF_MEMORY;
    }
    for (int i = 0; i < THEME_COUNT; i++) {
        wui_tk_css_sheet_destroy(&ui.sheets[i]);
    }
    if (status != WUI_TK_OK) fprintf(stderr, "Widgets demo: %s\n", wui_tk_status_string(status));
    return status == WUI_TK_OK ? EXIT_SUCCESS : EXIT_FAILURE;
}
