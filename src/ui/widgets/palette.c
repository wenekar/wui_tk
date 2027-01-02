/* Retained fuzzy-filter command palette widget implementation. */

#include "ui/ui_internal.h"

#include "wui_tk/unicode.h"
#include "wui_tk/widgets.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#define PALETTE_EMPTY_TEXT "No matching commands"

static wui_tk_cmd_palette *palette_of(const wui_tk_widget *widget) {
    return WUI_TK_CONTAINER_OF((wui_tk_widget *)widget, wui_tk_cmd_palette, widget);
}

static const wui_tk_css_scale_ctx *scale_of(const wui_tk_cmd_palette *p) {
    return &p->widget.style_scale;
}

static int32_t separator_height(const wui_tk_cmd_palette *p) {
    int32_t sep = wui_tk_ctx_px(scale_of(p), 1);
    return sep > 0 ? sep : 1;
}

static void free_cmds(wui_tk_cmd_palette *p) {
    for (int32_t i = 0; i < p->state.n_cmds; i++) {
        free((char *)p->state.cmds[i].label);
        free((char *)p->state.cmds[i].shortcut);
    }
    free(p->state.cmds);
    p->state.cmds = NULL;
    p->state.n_cmds = 0;
}

static bool matches(const char *query, const char *label) {
    for (; *query; query++) {
        while (*label && tolower((unsigned char)*label) != tolower((unsigned char)*query)) {
            label++;
        }
        if (!*label++) {
            return false;
        }
    }
    return true;
}

static int32_t fitting_rows(const wui_tk_cmd_palette *p, int32_t parent_height) {
    int32_t row = wui_tk_list_row_height(&p->list);
    if (row <= 0) {
        return WUI_TK_PALETTE_MAX_ROWS;
    }
    int64_t edge = wui_tk_list_edge_pad(&p->list);
    int64_t rows = ((int64_t)parent_height / 2 - 2 * edge) / row;
    return rows < 1 ? 1
         : rows > WUI_TK_PALETTE_MAX_ROWS ? WUI_TK_PALETTE_MAX_ROWS : (int32_t)rows;
}

static void refilter(wui_tk_cmd_palette *p) {
    wui_tk_list_item items[WUI_TK_PALETTE_MAX_ROWS];
    int32_t cap = p->state.max_rows > 0 ? p->state.max_rows : WUI_TK_PALETTE_MAX_ROWS;
    const char *query = wui_tk_input_text(&p->input);
    int32_t n = 0;
    for (int32_t i = 0; i < p->state.n_cmds && n < cap; i++) {
        if (matches(query, p->state.cmds[i].label)) {
            items[n++] = (wui_tk_list_item){
                .label = p->state.cmds[i].label,
                .shortcut = p->state.cmds[i].shortcut,
                .action = p->state.cmds[i].action
            };
        }
    }
    if (wui_tk_list_set_items(&p->list, items, n) != WUI_TK_OK) {
        return;
    }
    wui_tk_list_select(&p->list, n > 0 ? 0 : -1);
    wui_tk_widget_set_hidden(&p->list.widget, n == 0);
    wui_tk_widget_set_hidden(&p->empty.widget, n > 0 || !query[0]);
}

static void palette_prepare(wui_tk_widget *widget) {
    wui_tk_cmd_palette *p = palette_of(widget);
    if (p->state.stale) {
        p->state.stale = false;
        refilter(p);
    }
}

static void choose(wui_tk_cmd_palette *p, int32_t index, uint32_t modifiers) {
    const wui_tk_list_item *item = wui_tk_list_item_at(&p->list, index);
    if (!item) {
        return;
    }
    uint32_t open_gen = p->state.open_gen;
    wui_tk_action act = {0};
    act.kind = WUI_TK_ACTION_ACTIVATE;
    act.id = item->action;
    act.index = index;
    act.modifiers = modifiers;
    wui_tk_widget_notify(&p->widget, act);
    if (!wui_tk_widget_is_destroyed(&p->widget) && p->state.open_gen == open_gen) {
        wui_tk_cmd_palette_close(p);
    }
}

static bool input_action(
    wui_tk_widget *source,
    const wui_tk_action *action,
    void *userdata) {
    (void)source;
    wui_tk_cmd_palette *p = (wui_tk_cmd_palette *)userdata;
    if (action->kind == WUI_TK_ACTION_ACTIVATE) {
        choose(p, wui_tk_list_selected(&p->list), action->modifiers);
        return true;
    }
    if (action->kind == WUI_TK_ACTION_COMMIT) {
        return true;
    }
    if (action->kind != WUI_TK_ACTION_CHANGE) {
        return false;
    }
    p->state.stale = true;
    wui_tk_widget_invalidate(&p->widget);
    return true;
}

static bool list_action(
    wui_tk_widget *source,
    const wui_tk_action *action,
    void *userdata) {
    (void)source;
    if (action->kind == WUI_TK_ACTION_ACTIVATE) {
        choose((wui_tk_cmd_palette *)userdata, action->index, action->modifiers);
    }
    return true;
}

static void step(wui_tk_cmd_palette *p, int32_t dir, int32_t count) {
    for (int32_t i = 0; i < count; i++) {
        wui_tk_list_step(&p->list, dir);
    }
}

static bool palette_key(wui_tk_cmd_palette *p, const wui_tk_key_event *key) {
    switch (key->key) {
    case WUI_TK_UI_KEY_ESCAPE:
        if (key->action == WUI_TK_UI_KEY_PRESS) {
            wui_tk_cmd_palette_close(p);
        }
        return true;
    case WUI_TK_UI_KEY_UP:
    case WUI_TK_UI_KEY_DOWN:
        step(p, key->key == WUI_TK_UI_KEY_DOWN ? 1 : -1, 1);
        return true;
    case WUI_TK_UI_KEY_PAGE_UP:
    case WUI_TK_UI_KEY_PAGE_DOWN:
        step(p, key->key == WUI_TK_UI_KEY_PAGE_DOWN ? 1 : -1, WUI_TK_PALETTE_MAX_ROWS);
        return true;
    case WUI_TK_UI_KEY_TAB:
        if ((key->mods & WUI_TK_UI_MOD_SHIFT) != 0u) {
            step(p, -1, 1);
        }
        return true;
    case WUI_TK_UI_KEY_ENTER:
        if (key->action == WUI_TK_UI_KEY_PRESS) {
            choose(p, wui_tk_list_selected(&p->list), key->mods);
        }
        return true;
    case WUI_TK_UI_KEY_CHAR:
        if ((key->mods & WUI_TK_UI_MOD_CTRL) != 0u &&
            (key->text == 'c' || key->text == 'C')) {
            wui_tk_cmd_palette_close(p);
            return true;
        }
        return false;
    default:
        return false;
    }
}

static bool palette_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    wui_tk_cmd_palette *p = palette_of(widget);
    if (event->kind == WUI_TK_EVENT_KEY) {
        if (event->data.key.action == WUI_TK_UI_KEY_RELEASE) {
            return false;
        }
        return palette_key(p, &event->data.key);
    }
    if (event->kind != WUI_TK_EVENT_POINTER) {
        return false;
    }
    const wui_tk_pointer_event *ptr = &event->data.pointer;
    if (ptr->kind == WUI_TK_POINTER_MOTION || ptr->kind == WUI_TK_POINTER_LEAVE) {
        return false;
    }
    if (wui_tk_pointer_is_button_press(ptr) &&
        !wui_tk_rect2i_contains(widget->bounds, ptr->pos)) {
        wui_tk_cmd_palette_close(p);
    }
    return true;
}

static void palette_style_changed(wui_tk_widget *widget) {
    wui_tk_cmd_palette *p = palette_of(widget);
    wui_tk_placement place = {0};
    place.kind = WUI_TK_PLACE_CENTER;
    place.y_fraction = 0.125f;
    place.gap = wui_tk_widget_cell_h(&p->widget);
    wui_tk_widget_set_placement(widget, place);
}

static int32_t panel_width(const wui_tk_cmd_palette *p, int32_t parent_width) {
    int64_t margin = wui_tk_widget_cell_h(&p->widget);
    int64_t cell_w = wui_tk_widget_cell_w(&p->widget);
    int64_t width = (int64_t)parent_width / 2;
    int64_t min_w = 44 * cell_w;
    int64_t max_w = (int64_t)parent_width - 2 * margin;
    if (max_w < 8 * cell_w) {
        max_w = parent_width;
    }
    if (width < min_w) width = min_w;
    if (width > max_w) width = max_w;
    return width > 1 ? wui_tk_sat_i32(width) : 1;
}

static int32_t empty_line_h(const wui_tk_cmd_palette *p) {
    wui_tk_ui_font font;
    wui_tk_widget_font(&p->empty.widget, NULL, 0u, &font);
    return font.line_h;
}

static int32_t empty_height(const wui_tk_cmd_palette *p) {
    return wui_tk_sat_i32((int64_t)empty_line_h(p) + 2 * (int64_t)wui_tk_ctx_px(scale_of(p), 6));
}

static wui_tk_vec2i palette_measure(
    const wui_tk_widget *widget,
    wui_tk_constraints constraints) {
    wui_tk_cmd_palette *p = palette_of(widget);
    wui_tk_vec2i border = wui_tk_insets2i_extent(wui_tk_widget_border_insets(&p->widget));
    int32_t width = panel_width(p, constraints.max.x);
    int64_t inner64 = (int64_t)width - border.x;
    int32_t inner = inner64 > 0 ? wui_tk_sat_i32(inner64) : 0;
    wui_tk_constraints child = { .max = wui_tk_vec2i_make(inner, constraints.max.y) };
    int64_t height = (int64_t)border.y + separator_height(p) +
                     wui_tk_widget_measure(&p->input.widget, child).y;
    if (!wui_tk_widget_is_hidden(&p->list.widget)) {
        height += wui_tk_widget_measure(&p->list.widget, child).y;
    }
    if (!wui_tk_widget_is_hidden(&p->empty.widget)) {
        wui_tk_widget_measure(&p->empty.widget, child);
        height += empty_height(p);
    }
    return wui_tk_constraints_clamp(
        constraints, wui_tk_vec2i_make(width, wui_tk_sat_i32(height)));
}

static void palette_layout(wui_tk_widget *widget, wui_tk_rect2i bounds) {
    wui_tk_cmd_palette *p = palette_of(widget);
    wui_tk_rect2i inner = wui_tk_rect2i_apply_insets(bounds, wui_tk_widget_border_insets(&p->widget));
    int64_t offset64 = (int64_t)wui_tk_list_label_inset(&p->list) - wui_tk_input_text_inset(&p->input);
    int32_t offset = offset64 > 0 ? wui_tk_sat_i32(offset64) : 0;
    int32_t input_h = p->input.widget.measured_size.y;
    int64_t input_w = (int64_t)inner.width - offset;
    wui_tk_widget_place(
        &p->input.widget,
        wui_tk_rect2i_make(
            wui_tk_sat_i32((int64_t)inner.x + offset),
            inner.y,
            input_w > 0 ? wui_tk_sat_i32(input_w) : 0,
            input_h));
    int32_t y = wui_tk_sat_i32((int64_t)inner.y + input_h + separator_height(p));
    wui_tk_widget_place(
        &p->list.widget,
        wui_tk_rect2i_make(inner.x, y, inner.width, p->list.widget.measured_size.y));
    wui_tk_widget_place(
        &p->empty.widget,
        wui_tk_rect2i_make(
            wui_tk_sat_i32((int64_t)inner.x + wui_tk_list_label_inset(&p->list)),
            wui_tk_sat_i32((int64_t)y + ((int64_t)empty_height(p) - empty_line_h(p)) / 2),
            p->empty.widget.measured_size.x,
            p->empty.widget.measured_size.y));

    struct wui_tk_surface *surface = wui_tk_widget_surface(widget);
    int32_t parent_h = surface
        ? wui_tk_surface_viewport(surface).y
        : wui_tk_sat_i32((int64_t)bounds.height * 2);
    int32_t rows = fitting_rows(p, parent_h);
    if (rows != p->state.max_rows) {
        p->state.max_rows = rows;
        p->state.stale = true;
        wui_tk_widget_invalidate(widget);
    }
}

static void palette_paint(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    const wui_tk_cmd_palette *p = palette_of(widget);
    const wui_tk_css_style *s = &widget->style;
    wui_tk_paint_box_style box_style = wui_tk_paint_box_style_of(s, scale_of(p));
    wui_tk_rect2i fill = {0};
    if (!wui_tk_paint_box(paint, wui_tk_paint_bounds(paint), &box_style, &fill) ||
        wui_tk_rect2i_is_empty(fill)) {
        return;
    }
    int64_t sep_y = (int64_t)fill.y + p->input.widget.measured_size.y;
    int64_t rem = (int64_t)wui_tk_rect2i_end(fill).y - sep_y;
    int32_t sep_h = rem > 0 ? wui_tk_min_i32(separator_height(p), wui_tk_sat_i32(rem)) : 0;
    if (sep_h <= 0) {
        return;
    }
    wui_tk_color sep_color = (s->has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) != 0u
        ? box_style.border_color : (wui_tk_color){0};
    wui_tk_paint_rect(
        paint, wui_tk_rect2i_make(fill.x, wui_tk_sat_i32(sep_y), fill.width, sep_h), sep_color);
}

static void palette_destroy(wui_tk_widget *widget) {
    free_cmds(palette_of(widget));
}

static const wui_tk_widget_ops PALETTE_OPS = {
    .name = "palette",
    .prepare = palette_prepare,
    .measure_px = palette_measure,
    .layout_px = palette_layout,
    .event_px = palette_event,
    .paint_px = palette_paint,
    .style_changed = palette_style_changed,
    .destroy = palette_destroy
};

bool wui_tk_cmd_palette_init(wui_tk_cmd_palette *p) {
    if (!p) {
        return false;
    }
    *p = (wui_tk_cmd_palette){0};
    wui_tk_widget_init(&p->widget, &PALETTE_OPS, NULL);
    wui_tk_widget_set_builtin_identity(&p->widget, "context-menu command-palette", NULL);
    wui_tk_widget_set_modal(&p->widget, true);
    wui_tk_widget_set_hidden(&p->widget, true);

    wui_tk_input_init(&p->input);
    wui_tk_widget_set_action_handler(&p->input.widget, input_action, p);

    wui_tk_list_init(&p->list);
    wui_tk_widget_set_builtin_identity(&p->list.widget, "palette-list menu-list", NULL);
    wui_tk_list_set_focusable(&p->list, false);
    wui_tk_widget_set_action_handler(&p->list.widget, list_action, p);

    wui_tk_label_init(&p->empty);
    wui_tk_widget_set_builtin_identity(&p->empty.widget, "palette-empty", "label");
    wui_tk_widget_set_hidden(&p->empty.widget, true);

    wui_tk_widget_add_child(&p->widget, &p->input.widget);
    wui_tk_widget_add_child(&p->widget, &p->list.widget);
    wui_tk_widget_add_child(&p->widget, &p->empty.widget);
    return wui_tk_input_set_placeholder(&p->input, "Type a command") == WUI_TK_OK &&
           wui_tk_widget_set_accessible_name(&p->input.widget, "Search commands") &&
           wui_tk_label_set_text(&p->empty, PALETTE_EMPTY_TEXT) == WUI_TK_OK;
}

wui_tk_widget *wui_tk_cmd_palette_widget(wui_tk_cmd_palette *p) {
    return p ? &p->widget : NULL;
}

wui_tk_cmd_palette *wui_tk_cmd_palette_new(wui_tk_widget *parent) {
    wui_tk_cmd_palette *widget = malloc(sizeof(*widget));
    if (!widget) {
        return NULL;
    }
    bool initialized = wui_tk_cmd_palette_init(widget);
    return wui_tk_widget_finish_new(&widget->widget, parent, initialized) ? widget : NULL;
}

bool wui_tk_cmd_palette_open(
    wui_tk_cmd_palette *p,
    const wui_tk_palette_cmd *cmds,
    int32_t n) {
    if (!p || p->widget.impl.destroyed || !cmds || n <= 0) {
        return false;
    }
    free_cmds(p);
    p->state.cmds = (wui_tk_palette_cmd *)calloc((size_t)n, sizeof(*p->state.cmds));
    if (!p->state.cmds) {
        return false;
    }
    for (int32_t i = 0; i < n; i++) {
        if (!cmds[i].label) {
            continue;
        }
        wui_tk_palette_cmd *c = &p->state.cmds[p->state.n_cmds++];
        c->action = cmds[i].action;
        c->label = wui_tk_utf8_sanitize_dup(wui_tk_cstr(cmds[i].label));
        if (!c->label) {
            free_cmds(p);
            return false;
        }
        if (cmds[i].shortcut && cmds[i].shortcut[0]) {
            c->shortcut = wui_tk_utf8_sanitize_dup(wui_tk_cstr(cmds[i].shortcut));
            if (!c->shortcut) {
                free_cmds(p);
                return false;
            }
        }
    }
    p->state.open_gen++;
    wui_tk_input_clear(&p->input);
    p->state.stale = true;
    wui_tk_widget_set_hidden(&p->widget, false);
    return true;
}

void wui_tk_cmd_palette_close(wui_tk_cmd_palette *p) {
    if (!wui_tk_cmd_palette_is_open(p)) {
        return;
    }
    wui_tk_widget_storage_enter();
    wui_tk_widget_set_hidden(&p->widget, true);
    wui_tk_action act = {0};
    act.kind = WUI_TK_ACTION_CLOSE;
    act.id = -1;
    act.index = -1;
    wui_tk_widget_notify(&p->widget, act);
    wui_tk_widget_storage_leave();
}

bool wui_tk_cmd_palette_is_open(const wui_tk_cmd_palette *p) {
    return p && !wui_tk_widget_is_hidden(&p->widget);
}

const char *wui_tk_cmd_palette_query(const wui_tk_cmd_palette *p) {
    return p ? wui_tk_input_text(&p->input) : "";
}
