/* Retained searchable dropdown widget implementation. */

#include "ui_internal.h"

#include "wui_tk/accessibility.h"
#include "wui_tk/widgets.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *copy_text(const char *text) {
    const char *source = text ? text : "";
    size_t length = strlen(source);
    char *copy = malloc(length + 1u);
    if (copy) {
        memcpy(copy, source, length + 1u);
    }
    return copy;
}

static bool ascii_casestr(const char *haystack, const char *needle) {
    if (!needle || !needle[0]) {
        return true;
    }
    if (!haystack) {
        return false;
    }
    size_t nlen = strlen(needle);
    for (size_t i = 0u; haystack[i]; i++) {
        size_t j = 0u;
        while (j < nlen && haystack[i + j]) {
            char a = haystack[i + j];
            char b = needle[j];
            if (a >= 'A' && a <= 'Z') a = (char)(a + ('a' - 'A'));
            if (b >= 'A' && b <= 'Z') b = (char)(b + ('a' - 'A'));
            if (a != b) {
                break;
            }
            j++;
        }
        if (j == nlen) {
            return true;
        }
        if (!haystack[i + j]) {
            return false;
        }
    }
    return false;
}

static void free_items(wui_tk_dropdown_item_owned *items, size_t count) {
    if (!items) {
        return;
    }
    for (size_t i = 0u; i < count; i++) {
        free(items[i].label);
        free(items[i].value);
    }
    free(items);
}

static char *make_caption(const char *text) {
    size_t size = strlen(text) + 1u;
    char *caption = malloc(size);
    return caption ? memcpy(caption, text, size) : NULL;
}

static bool show_label(wui_tk_dropdown *d, const char *text) {
    char *caption = make_caption(text);
    if (!caption) {
        return false;
    }
    wui_tk_button_take_text(&d->button, caption);
    return true;
}

static wui_tk_status filter_items(
    wui_tk_dropdown *d, const wui_tk_dropdown_item_owned *choices,
    size_t choice_count, int32_t choice, bool keep_view) {
    wui_tk_list_item *items = choice_count ? calloc(choice_count, sizeof(*items)) : NULL;
    if (choice_count && !items) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    const char *query = wui_tk_input_text(&d->search);
    int32_t count = 0;
    int32_t selected = -1;
    for (size_t i = 0u; i < choice_count; i++) {
        if (!ascii_casestr(choices[i].label, query) && !ascii_casestr(choices[i].value, query)) {
            continue;
        }
        if ((int32_t)i == choice) {
            selected = count;
        }
        items[count++] = (wui_tk_list_item){
            .label = choices[i].label,
            .key = choices[i].value,
            .action = (int32_t)i,
            .flags = ((int32_t)i == choice) ? WUI_TK_LIST_ITEM_CHECKED : 0u,
        };
    }
    wui_tk_status status = wui_tk_list_set_items(&d->list, items, count);
    free(items);
    if (status != WUI_TK_OK) {
        return status;
    }
    if (!keep_view || wui_tk_list_selected(&d->list) < 0) {
        d->list.state.selected = selected >= 0 ? selected : (count > 0 ? 0 : -1);
        wui_tk_widget_invalidate_flags(&d->list.widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    }
    wui_tk_widget_set_hidden(&d->empty.widget, count != 0);
    if (!keep_view) {
        wui_tk_scrollview_scroll_to(&d->scroll, 0);
    }
    return WUI_TK_OK;
}

static bool filter(wui_tk_dropdown *d) {
    return filter_items(d, d->state.items, d->state.count, d->state.selected, false) == WUI_TK_OK;
}

static void scroll_to_selection(wui_tk_dropdown *d) {
    int32_t selected = wui_tk_list_selected(&d->list);
    if (selected < 0) {
        return;
    }
    wui_tk_rect2i row = wui_tk_list_item_rect(&d->list, selected);
    wui_tk_rect2i view = d->scroll.widget.bounds;
    if (wui_tk_rect2i_is_empty(row) || wui_tk_rect2i_is_empty(view)) {
        return;
    }
    int64_t row_end = (int64_t)row.y + row.height;
    int64_t view_end = (int64_t)view.y + view.height;
    int64_t dy = row.y < view.y ? (int64_t)row.y - view.y
               : (row_end > view_end ? row_end - view_end : 0);
    if (dy != 0) {
        wui_tk_scrollview_scroll_by(&d->scroll, wui_tk_sat_i32(dy));
    }
}

static void reveal_selection(wui_tk_dropdown *d) {
    if (wui_tk_list_selected(&d->list) < 0) {
        return;
    }
    struct wui_tk_surface *surface = wui_tk_widget_surface(&d->layer);
    if (!surface) {
        return;
    }
    if (wui_tk_surface_busy(surface) &&
        (wui_tk_widget_needs_layout(&d->layer) ||
         wui_tk_rect2i_is_empty(d->scroll.widget.bounds))) {
        d->state.pending_reveal = true;
        wui_tk_widget_invalidate_flags(&d->layer, WUI_TK_WIDGET_INVALIDATE_LAYOUT);
        return;
    }
    d->state.pending_reveal = false;
    wui_tk_surface_prepare(surface);
    scroll_to_selection(d);
}

static void step_page(wui_tk_dropdown *d, int32_t dir) {
    int32_t count = wui_tk_list_count(&d->list);
    if (count == 0) {
        return;
    }
    int32_t selected = wui_tk_list_selected(&d->list);
    if (selected < 0) {
        selected = dir > 0 ? -1 : count;
    }
    wui_tk_rect2i row = wui_tk_list_item_rect(&d->list, selected >= 0 ? selected : 0);
    int32_t row_height = row.height;
    int32_t page = row_height > 0 ? (d->scroll.widget.bounds.height / row_height) : 1;
    if (page < 1) {
        page = 1;
    }
    int64_t target64 = (int64_t)selected + (dir > 0 ? (int64_t)page : -(int64_t)page);
    int32_t target = target64 < 0 ? 0 : (target64 >= count ? count - 1 : (int32_t)target64);
    for (int32_t i = target; i >= 0 && i < count; i += dir) {
        const wui_tk_list_item *item = wui_tk_list_item_at(&d->list, i);
        if (item && (item->flags & (WUI_TK_LIST_ITEM_DISABLED | WUI_TK_LIST_ITEM_SEPARATOR)) == 0u) {
            wui_tk_list_select(&d->list, i);
            return;
        }
    }
    for (int32_t i = target; i >= 0 && i < count; i -= dir) {
        const wui_tk_list_item *item = wui_tk_list_item_at(&d->list, i);
        if (item && (item->flags & (WUI_TK_LIST_ITEM_DISABLED | WUI_TK_LIST_ITEM_SEPARATOR)) == 0u) {
            wui_tk_list_select(&d->list, i);
            return;
        }
    }
}

static void step_selection(wui_tk_dropdown *d, int32_t dir) {
    int32_t count = wui_tk_list_count(&d->list);
    if (count == 0) {
        return;
    }
    int32_t selected = wui_tk_list_selected(&d->list);
    if (selected < 0) {
        selected = dir > 0 ? -1 : count;
    }
    for (int32_t next = selected + dir; next >= 0 && next < count; next += dir) {
        const wui_tk_list_item *item = wui_tk_list_item_at(&d->list, next);
        if (item && (item->flags & (WUI_TK_LIST_ITEM_DISABLED | WUI_TK_LIST_ITEM_SEPARATOR)) == 0u) {
            wui_tk_list_select(&d->list, next);
            return;
        }
    }
}

static void choose(wui_tk_dropdown *d, int32_t index, uint32_t modifiers) {
    if (index < 0 || (size_t)index >= d->state.count) {
        return;
    }
    if (!show_label(d, d->state.items[index].label)) {
        wui_tk_dropdown_close(d);
        return;
    }
    bool is_changed = d->state.selected != index;
    d->state.selected = index;
    wui_tk_dropdown_close(d);
    if (is_changed) {
        wui_tk_action act = {0};
        act.kind = WUI_TK_ACTION_CHANGE;
        act.id = d->state.action_id;
        act.index = index;
        act.modifiers = modifiers;
        wui_tk_widget_notify(&d->widget, act);
    }
}

static void choose_selected(wui_tk_dropdown *d, uint32_t modifiers) {
    const wui_tk_list_item *item = wui_tk_list_item_at(&d->list, wui_tk_list_selected(&d->list));
    if (item && (item->flags & (WUI_TK_LIST_ITEM_DISABLED | WUI_TK_LIST_ITEM_SEPARATOR)) == 0u) {
        choose(d, item->action, modifiers);
    }
}

static bool popup_action(
    wui_tk_widget *source,
    const wui_tk_action *action,
    void *userdata) {
    wui_tk_dropdown *d = (wui_tk_dropdown *)userdata;
    if (source == wui_tk_input_widget(&d->search)) {
        if (action->kind == WUI_TK_ACTION_CHANGE) {
            if (!filter(d)) {
                wui_tk_dropdown_close(d);
            }
            return true;
        }
        if (action->kind == WUI_TK_ACTION_ACTIVATE) {
            choose_selected(d, action->modifiers);
            return true;
        }
        return action->kind == WUI_TK_ACTION_COMMIT;
    }
    if (source != wui_tk_list_widget(&d->list)) {
        return false;
    }
    if (action->kind == WUI_TK_ACTION_ACTIVATE) {
        choose(d, action->id, action->modifiers);
    } else if (action->kind == WUI_TK_ACTION_CHANGE) {
        reveal_selection(d);
    }
    return true;
}

static bool layer_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    wui_tk_dropdown *d = (wui_tk_dropdown *)widget->userdata;
    if (event->kind == WUI_TK_EVENT_POINTER &&
        (event->data.pointer.kind == WUI_TK_POINTER_MOTION ||
         event->data.pointer.kind == WUI_TK_POINTER_LEAVE)) {
        wui_tk_widget_deliver(&d->button.widget, event);
    }
    if (event->kind == WUI_TK_EVENT_POINTER &&
        wui_tk_pointer_is_button_press(&event->data.pointer) &&
        !wui_tk_rect2i_contains(d->panel.widget.bounds, event->data.pointer.pos)) {
        wui_tk_dropdown_close(d);
        return true;
    }
    if (event->kind != WUI_TK_EVENT_KEY) {
        return false;
    }
    switch (event->data.key.key) {
    case WUI_TK_UI_KEY_ESCAPE:
        if (event->data.key.action == WUI_TK_UI_KEY_PRESS) {
            wui_tk_dropdown_close(d);
        }
        return true;
    case WUI_TK_UI_KEY_UP:
    case WUI_TK_UI_KEY_DOWN:
        if (event->data.key.action == WUI_TK_UI_KEY_RELEASE) {
            return true;
        }
        step_selection(d, event->data.key.key == WUI_TK_UI_KEY_UP ? -1 : 1);
        reveal_selection(d);
        return true;
    case WUI_TK_UI_KEY_HOME:
    case WUI_TK_UI_KEY_END:
        if (event->data.key.action == WUI_TK_UI_KEY_PRESS) {
            wui_tk_list_select_edge(&d->list, event->data.key.key == WUI_TK_UI_KEY_HOME ? 1 : -1);
        }
        reveal_selection(d);
        return true;
    case WUI_TK_UI_KEY_PAGE_UP:
    case WUI_TK_UI_KEY_PAGE_DOWN:
        if (event->data.key.action == WUI_TK_UI_KEY_RELEASE) {
            return true;
        }
        step_page(d, event->data.key.key == WUI_TK_UI_KEY_PAGE_DOWN ? 1 : -1);
        reveal_selection(d);
        return true;
    case WUI_TK_UI_KEY_ENTER:
        if (event->data.key.action == WUI_TK_UI_KEY_PRESS) {
            choose_selected(d, event->data.key.mods);
        }
        return true;
    default:
        return false;
    }
}

static bool button_action(
    wui_tk_widget *source,
    const wui_tk_action *action,
    void *userdata) {
    (void)source;
    if (action->kind != WUI_TK_ACTION_ACTIVATE) {
        return false;
    }
    wui_tk_dropdown_open((wui_tk_dropdown *)userdata);
    return true;
}

static bool dropdown_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    if (event->kind != WUI_TK_EVENT_KEY ||
        (event->data.key.key != WUI_TK_UI_KEY_DOWN &&
         event->data.key.key != WUI_TK_UI_KEY_UP)) {
        return false;
    }
    return wui_tk_dropdown_open((wui_tk_dropdown *)widget->userdata);
}

static bool dropdown_accessibility(
    const wui_tk_widget *widget,
    wui_tk_accessibility_node_spec *out) {
    const wui_tk_dropdown *d = (const wui_tk_dropdown *)widget->userdata;
    out->role = WUI_TK_ACCESSIBILITY_ROLE_COMBO_BOX;
    out->states |= WUI_TK_ACCESSIBILITY_STATE_FOCUSABLE;
    out->actions |= WUI_TK_ACCESSIBILITY_ACTION_FOCUS |
                    WUI_TK_ACCESSIBILITY_ACTION_INVOKE;
    if (wui_tk_widget_has_focus(&d->button.widget)) {
        out->states |= WUI_TK_ACCESSIBILITY_STATE_FOCUSED;
    }
    if (d->state.open) {
        out->states |= WUI_TK_ACCESSIBILITY_STATE_EXPANDED;
    }
    if (d->state.selected >= 0 && (size_t)d->state.selected < d->state.count) {
        out->value = d->state.items[d->state.selected].label;
    }
    return true;
}

static bool dropdown_accessibility_action(
    wui_tk_widget *widget,
    uint64_t node_id,
    const wui_tk_accessibility_action_request *request) {
    wui_tk_dropdown *d = (wui_tk_dropdown *)widget->userdata;
    if (node_id != wui_tk_widget_accessibility_id(widget)) {
        return false;
    }
    if (request->action == WUI_TK_ACCESSIBILITY_ACTION_FOCUS) {
        wui_tk_widget_focus(&d->button.widget);
        return true;
    }
    if (request->action != WUI_TK_ACCESSIBILITY_ACTION_INVOKE) {
        return false;
    }
    if (d->state.open) {
        wui_tk_dropdown_close(d);
        return true;
    }
    return wui_tk_dropdown_open(d);
}

static void dropdown_destroy(wui_tk_widget *widget) {
    wui_tk_dropdown *d = (wui_tk_dropdown *)widget->userdata;
    wui_tk_dropdown_close(d);
    wui_tk_widget_destroy(&d->layer);
    free_items(d->state.items, d->state.count);
    d->state.items = NULL;
    d->state.count = 0u;
}

static void dropdown_cancel_interaction(wui_tk_widget *widget) {
    wui_tk_dropdown_close((wui_tk_dropdown *)widget->userdata);
}

static const wui_tk_widget_ops DROPDOWN_OPS = {
    .name = "dropdown",
    .event_px = dropdown_event,
    .destroy = dropdown_destroy,
    .accessibility = dropdown_accessibility,
    .accessibility_action = dropdown_accessibility_action,
    .cancel_interaction = dropdown_cancel_interaction,
};

static wui_tk_vec2i layer_measure(
    const wui_tk_widget *widget,
    wui_tk_constraints constraints) {
    wui_tk_dropdown *d = (wui_tk_dropdown *)widget->userdata;
    wui_tk_widget_measure(wui_tk_box_widget(&d->panel), constraints);
    return constraints.max;
}

static void layer_prepare(wui_tk_widget *widget) {
    wui_tk_dropdown *d = (wui_tk_dropdown *)widget->userdata;
    if (d->state.open &&
        wui_tk_widget_stale(wui_tk_widget_surface(widget), &d->widget)) {
        wui_tk_dropdown_close(d);
    } else if (d->state.open) {
        wui_tk_widget *root = wui_tk_surface_root(wui_tk_widget_surface(widget));
        if (wui_tk_widget_needs_layout(root)) {
            wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_LAYOUT);
        }
    }
}

static bool anchor_visible(const wui_tk_dropdown *d) {
    wui_tk_vec2i at = wui_tk_rect2i_center(d->widget.bounds);
    for (const wui_tk_widget *w = d->widget.parent; w; w = w->parent) {
        if (wui_tk_widget_clips(w) && !wui_tk_rect2i_contains(wui_tk_widget_clip_rect(w), at)) {
            return false;
        }
    }
    return true;
}

static void layer_layout(wui_tk_widget *widget, wui_tk_rect2i bounds) {
    wui_tk_dropdown *d = (wui_tk_dropdown *)widget->userdata;
    if (!anchor_visible(d)) {
        wui_tk_dropdown_close(d);
        return;
    }
    wui_tk_placement place = {0};
    place.kind = WUI_TK_PLACE_BELOW;
    place.anchor = d->widget.bounds;
    wui_tk_widget_set_placement(&d->panel.widget, place);
    wui_tk_widget_place_child(&d->panel.widget, bounds);
    if (d->state.pending_reveal) {
        d->state.pending_reveal = false;
        int32_t before = wui_tk_scrollview_offset(&d->scroll);
        scroll_to_selection(d);
        if (wui_tk_scrollview_offset(&d->scroll) != before) {
            wui_tk_widget_place(&d->scroll.widget, d->scroll.widget.bounds);
        }
    }
}

static const wui_tk_widget_ops LAYER_OPS = {
    .name = "dropdown-layer",
    .event_px = layer_event,
    .measure_px = layer_measure,
    .prepare = layer_prepare,
    .layout_px = layer_layout
};

bool wui_tk_dropdown_init(wui_tk_dropdown *d) {
    if (!d) {
        return false;
    }
    *d = (wui_tk_dropdown){0};
    d->state.selected = -1;
    wui_tk_widget_init(&d->widget, &DROPDOWN_OPS, d);
    wui_tk_widget_set_builtin_identity(&d->widget, "dropdown", "dropdown");
    wui_tk_button_init(&d->button);
    d->button.state.trailing_icon = WUI_TK_SVG_CHEVRON_DOWN;
    wui_tk_widget_set_accessibility_ignored(&d->button.widget, true);
    wui_tk_widget_set_builtin_identity(&d->button.widget, "button dropdown-button", "button");
    wui_tk_widget_set_action_handler(&d->button.widget, button_action, d);
    wui_tk_widget_add_child(&d->widget, &d->button.widget);
    wui_tk_widget_init(&d->layer, &LAYER_OPS, d);
    /* The popup opens as an overlay without a parent, and its text matches the caption. */
    d->layer.impl.style_owner = &d->widget;
    wui_tk_widget_set_hidden(&d->layer, true);
    wui_tk_widget_set_modal(&d->layer, true);
    wui_tk_widget_set_action_handler(&d->layer, popup_action, d);
    wui_tk_box_init(&d->panel);
    wui_tk_box_set_direction(&d->panel, WUI_TK_BOX_COLUMN);
    wui_tk_widget_set_builtin_identity(&d->panel.widget, "dropdown-popup", "box");
    wui_tk_input_init(&d->search);
    wui_tk_scrollview_init(&d->scroll);
    wui_tk_scrollview_set_scrollbar(&d->scroll, true);
    wui_tk_widget_set_builtin_identity(&d->scroll.widget, "dropdown-scroll", "scrollview");
    wui_tk_list_init(&d->list);
    wui_tk_list_set_wrap_navigation(&d->list, false);
    wui_tk_label_init(&d->empty);
    wui_tk_widget_add_child(&d->layer, &d->panel.widget);
    wui_tk_widget *panel_children[3] = {
        wui_tk_input_widget(&d->search),
        wui_tk_scrollview_widget(&d->scroll),
        wui_tk_label_widget(&d->empty)
    };
    wui_tk_widget_add_children(&d->panel.widget, panel_children, 3u);
    wui_tk_widget_add_child(&d->scroll.widget, wui_tk_list_widget(&d->list));
    return wui_tk_input_set_placeholder(&d->search, "Search choices...") == WUI_TK_OK &&
           wui_tk_widget_set_accessible_name(&d->search.widget, "Search choices") &&
           wui_tk_label_set_text(&d->empty, "No matching choices") == WUI_TK_OK &&
           show_label(d, "Choose");
}

wui_tk_widget *wui_tk_dropdown_widget(wui_tk_dropdown *dropdown) {
    return dropdown ? &dropdown->widget : NULL;
}

wui_tk_dropdown *wui_tk_dropdown_new(wui_tk_widget *parent) {
    wui_tk_dropdown *widget = malloc(sizeof(*widget));
    if (!widget) {
        return NULL;
    }
    bool initialized = wui_tk_dropdown_init(widget);
    return wui_tk_widget_finish_new(&widget->widget, parent, initialized) ? widget : NULL;
}

static int32_t index_for_value(const wui_tk_dropdown_item_owned *items, size_t count, const char *value) {
    if (value) {
        for (size_t i = 0u; i < count; i++) {
            if (strcmp(items[i].value, value) == 0) {
                return (int32_t)i;
            }
        }
    }
    return -1;
}

wui_tk_status wui_tk_dropdown_splice(
    wui_tk_dropdown *d, size_t index, size_t remove_count,
    const wui_tk_dropdown_item *items, size_t add_count) {
    if (!d || d->widget.impl.destroyed || index > d->state.count ||
        remove_count > d->state.count - index || (add_count && !items)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    size_t remaining = d->state.count - remove_count;
    if (add_count > (size_t)INT_MAX - remaining) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (!remove_count && !add_count) {
        return WUI_TK_OK;
    }
    size_t count = remaining + add_count;
    wui_tk_dropdown_item_owned *next = count ? calloc(count, sizeof(*next)) : NULL;
    if (count && !next) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    wui_tk_status status = WUI_TK_OK;
    for (size_t i = 0u; i < add_count; i++) {
        wui_tk_dropdown_item_owned *choice = &next[index + i];
        choice->label = copy_text(items[i].label);
        choice->value = copy_text(items[i].value ? items[i].value : items[i].label);
        if (!choice->label || !choice->value) {
            status = WUI_TK_ERR_OUT_OF_MEMORY;
            goto fail;
        }
    }
    for (size_t i = 0u; i < index; i++) {
        next[i] = d->state.items[i];
    }
    for (size_t i = index + remove_count; i < d->state.count; i++) {
        next[i - remove_count + add_count] = d->state.items[i];
    }

    const char *value = d->state.selected >= 0 ? d->state.items[d->state.selected].value : NULL;
    int32_t selected = index_for_value(next, count, value);
    if (selected < 0 && count) {
        selected = 0;
    }
    char *caption = make_caption(selected >= 0 ? next[selected].label : "Choose");
    if (!caption) {
        status = WUI_TK_ERR_OUT_OF_MEMORY;
        goto fail;
    }
    if (d->state.open && count) {
        status = filter_items(d, next, count, selected, true);
        if (status != WUI_TK_OK) {
            free(caption);
            goto fail;
        }
    }
    wui_tk_button_take_text(&d->button, caption);
    for (size_t i = index; i < index + remove_count; i++) {
        free(d->state.items[i].label);
        free(d->state.items[i].value);
    }
    free(d->state.items);
    d->state.items = next;
    d->state.count = count;
    d->state.selected = selected;
    if (!count) {
        wui_tk_dropdown_close(d);
    }
    return WUI_TK_OK;

fail:
    for (size_t i = 0u; i < add_count; i++) {
        free(next[index + i].label);
        free(next[index + i].value);
    }
    free(next);
    return status;
}

wui_tk_status wui_tk_dropdown_set_items(
    wui_tk_dropdown *d, const wui_tk_dropdown_item *items, size_t count) {
    return wui_tk_dropdown_splice(d, 0u, d ? d->state.count : 0u, items, count);
}

wui_tk_status wui_tk_dropdown_set_value(wui_tk_dropdown *d, const char *value) {
    if (!d || d->widget.impl.destroyed) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    int32_t selected = index_for_value(d->state.items, d->state.count, value);
    if (value && selected < 0) {
        return WUI_TK_ERR_NOT_FOUND;
    }
    if (selected == d->state.selected) {
        return WUI_TK_OK;
    }
    char *caption = make_caption(selected >= 0 ? d->state.items[selected].label : "Choose");
    if (!caption) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (d->state.open) {
        wui_tk_status status = filter_items(d, d->state.items, d->state.count, selected, true);
        if (status != WUI_TK_OK) {
            free(caption);
            return status;
        }
    }
    d->state.selected = selected;
    wui_tk_button_take_text(&d->button, caption);
    return WUI_TK_OK;
}

void wui_tk_dropdown_set_action_id(wui_tk_dropdown *d, int32_t id) {
    if (!d) {
        return;
    }
    wui_tk_dropdown_widget(d);
    d->state.action_id = id;
}

const char *wui_tk_dropdown_value(const wui_tk_dropdown *d) {
    return (d && d->state.selected >= 0) ? d->state.items[d->state.selected].value : "";
}

bool wui_tk_dropdown_open(wui_tk_dropdown *d) {
    if (!d || wui_tk_widget_is_disabled(&d->widget)) {
        return false;
    }
    wui_tk_dropdown_widget(d);
    if (d->state.open) {
        return true;
    }
    struct wui_tk_surface *surface = wui_tk_widget_surface(&d->widget);
    if (!surface || d->state.count == 0u) {
        return false;
    }
    wui_tk_input_clear(&d->search);
    if (!filter(d)) {
        return false;
    }
    wui_tk_placement place = {0};
    place.kind = WUI_TK_PLACE_BELOW;
    place.anchor = d->widget.bounds;
    wui_tk_widget_set_placement(&d->panel.widget, place);
    wui_tk_widget_set_hidden(&d->layer, false);
    if (!wui_tk_surface_add_overlay(surface, &d->layer)) {
        wui_tk_widget_set_hidden(&d->layer, true);
        return false;
    }
    d->state.open = true;
    wui_tk_button_set_checked_internal(&d->button, true);
    wui_tk_surface_prepare(surface);
    wui_tk_widget_focus(wui_tk_input_widget(&d->search));
    reveal_selection(d);
    return true;
}

void wui_tk_dropdown_close(wui_tk_dropdown *d) {
    if (!d || !d->state.open) {
        return;
    }
    d->state.open = false;
    d->state.pending_reveal = false;
    wui_tk_button_set_checked_internal(&d->button, false);
    wui_tk_widget_set_hidden(&d->layer, true);
    struct wui_tk_surface *surface = wui_tk_widget_surface(&d->layer);
    if (surface) {
        wui_tk_surface_remove_overlay(surface, &d->layer);
    }
    surface = wui_tk_widget_surface(&d->widget);
    if (surface) {
        wui_tk_surface_prepare(surface);
    }
}

bool wui_tk_dropdown_is_open(const wui_tk_dropdown *d) {
    return d && d->state.open;
}
