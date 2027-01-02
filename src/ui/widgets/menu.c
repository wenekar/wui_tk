/* Retained multi-level cascading popup menu and modal menu layer implementation. */

#include "ui/ui_internal.h"

#include "wui_tk/unicode.h"
#include "wui_tk/widgets.h"
#include <stdlib.h>

#include <ctype.h>
#include <limits.h>
#include <string.h>

#define MENU_HOVER_DELAY_MS 400u
#define MENU_AIM_GRACE_MS   300u

static wui_tk_menu_level *level_of(const wui_tk_widget *widget) {
    return WUI_TK_CONTAINER_OF((wui_tk_widget *)widget, wui_tk_menu_level, widget);
}

static wui_tk_menu_level *top_level(wui_tk_menu *m) {
    return m->state.n_levels > 0 ? &m->levels[m->state.n_levels - 1] : NULL;
}

static void emit(
    wui_tk_menu *m,
    wui_tk_widget *source,
    wui_tk_action_kind kind,
    int32_t id,
    int32_t index,
    uint32_t modifiers) {
    if (m->state.actions.fn) {
        wui_tk_action act = {0};
        act.kind = kind;
        act.id = id;
        act.index = index;
        act.modifiers = modifiers;
        m->state.actions.fn(source, &act, m->state.actions.userdata);
    }
}

static void changed(wui_tk_menu *m) {
    m->state.generation++;
    wui_tk_widget_invalidate(&m->levels[0].widget);
}

static int32_t highlighted(wui_tk_menu *m) {
    wui_tk_menu_level *top = top_level(m);
    if (!top) {
        return -1;
    }
    int32_t index = wui_tk_list_hovered(&top->list);
    return index >= 0 ? index : wui_tk_list_selected(&top->list);
}

static void report_highlight(wui_tk_menu *m) {
    wui_tk_menu_level *top = top_level(m);
    int32_t index = highlighted(m);
    const wui_tk_list_item *it = top ? wui_tk_list_item_at(&top->list, index) : NULL;
    int32_t action = it ? it->action : -1;
    if (m->state.highlight_known && action == m->state.highlight) {
        return;
    }
    m->state.highlight = action;
    m->state.highlight_known = true;
    emit(m, top ? &top->widget : NULL, WUI_TK_ACTION_HIGHLIGHT, action, index, 0u);
}

static void close_above(wui_tk_menu *m, int32_t depth) {
    if (m->state.n_levels > depth + 1) {
        m->state.n_levels = depth + 1;
        changed(m);
    }
    m->state.pending_level = 0;
    m->state.aim_level = 0;
}

static bool open_submenu(
    wui_tk_menu *m,
    int32_t depth,
    int32_t index,
    bool select_first) {
    if (depth + 1 >= WUI_TK_MENU_MAX_LEVELS || depth >= m->state.n_levels) {
        return false;
    }
    wui_tk_menu_level *parent = &m->levels[depth];
    const wui_tk_list_item *it = wui_tk_list_item_at(&parent->list, index);
    if (!it || (it->flags & WUI_TK_LIST_ITEM_SUBMENU) == 0u) {
        return false;
    }
    int32_t n = 0;
    const wui_tk_menu_item *items = m->state.submenu
        ? m->state.submenu(m->state.submenu_userdata, it->action, &n)
        : NULL;
    if (!m->state.open || depth < 0 || depth >= m->state.n_levels) {
        return false;
    }
    close_above(m, depth);
    if (!items || n <= 0) {
        return false;
    }
    wui_tk_menu_level *child = &m->levels[depth + 1];
    if (wui_tk_list_set_items(&child->list, items, n) != WUI_TK_OK) {
        return false;
    }
    wui_tk_list_select(&child->list, -1);
    wui_tk_list_pin_metrics(&child->list, &m->levels[0].list);
    child->parent_item = index;
    m->state.n_levels = depth + 2;
    changed(m);
    if (select_first) {
        wui_tk_list_step(&child->list, 1);
    }
    report_highlight(m);
    return true;
}

static void activate(
    wui_tk_menu *m,
    wui_tk_menu_level *level,
    int32_t index,
    uint32_t modifiers) {
    const wui_tk_list_item *it = wui_tk_list_item_at(&level->list, index);
    if (!it || (it->flags & (WUI_TK_LIST_ITEM_DISABLED | WUI_TK_LIST_ITEM_SEPARATOR)) != 0u) {
        return;
    }
    if ((it->flags & WUI_TK_LIST_ITEM_SUBMENU) != 0u) {
        open_submenu(m, level->depth, index, false);
        return;
    }
    /* The action can replace this menu in the same layer. */
    uint32_t generation = m->state.generation;
    emit(m, &level->widget, WUI_TK_ACTION_ACTIVATE, it->action, index, modifiers);
    if (m->state.generation == generation) {
        wui_tk_menu_close(m);
    }
}

static wui_tk_rect2i child_rect(const wui_tk_menu *m, int32_t depth) {
    const wui_tk_menu_level *child = &m->levels[depth + 1];
    if (wui_tk_widget_surface(&child->widget) ==
        wui_tk_widget_surface(&m->levels[depth].widget)) {
        return child->widget.bounds;
    }
    wui_tk_rect2i anchor = wui_tk_menu_level_anchor(m, depth + 1);
    return wui_tk_rect2i_make(
        anchor.x + anchor.width,
        anchor.y,
        child->widget.measured_size.x,
        child->widget.measured_size.y);
}

static void pointer_moved(
    wui_tk_menu *m,
    wui_tk_menu_level *level,
    wui_tk_vec2i pos) {
    int32_t prev_pending = m->state.pending_level;
    int32_t prev_aim = m->state.aim_level;
    int32_t depth = level->depth;
    if (m->state.aim_level != 0 && depth >= m->state.aim_level) {
        m->state.aim_level = 0;
    }
    int32_t hovered = wui_tk_list_hovered(&level->list);
    bool child_open = (depth + 1 < m->state.n_levels);
    if (child_open && hovered != m->levels[depth + 1].parent_item) {
        wui_tk_rect2i sub = child_rect(m, depth);
        int64_t dx = (int64_t)pos.x - m->state.last_pointer.x;
        bool toward = (sub.x > m->state.last_pointer.x && dx > 0) ||
                      (wui_tk_rect2i_end(sub).x < m->state.last_pointer.x && dx < 0);
        if (toward) {
            m->state.aim_level = depth + 1;
            m->state.aim_deadline = m->state.now_ms + MENU_AIM_GRACE_MS;
        } else {
            close_above(m, depth);
            child_open = false;
        }
    } else if (child_open) {
        m->state.aim_level = 0;
    }

    const wui_tk_list_item *it = wui_tk_list_item_at(&level->list, hovered);
    bool opens_child = child_open && m->levels[depth + 1].parent_item == hovered;
    if (it && (it->flags & WUI_TK_LIST_ITEM_SUBMENU) != 0u &&
        !opens_child && m->state.aim_level == 0) {
        m->state.pending_level = depth + 1;
        m->state.pending_item = hovered;
        m->state.hover_deadline = m->state.now_ms +
            (m->state.hover_delay_ms ? m->state.hover_delay_ms : MENU_HOVER_DELAY_MS);
    } else if (m->state.pending_level == depth + 1 &&
               m->state.pending_item != hovered) {
        m->state.pending_level = 0;
    }
    m->state.last_pointer = pos;
    report_highlight(m);
    if ((prev_pending == 0 && m->state.pending_level != 0) ||
        (prev_aim == 0 && m->state.aim_level != 0)) {
        /* A newly armed hover or aim timer needs a tick pass to publish its
           deadline to the surface even when list hover did not change. */
        wui_tk_surface_request_frame(wui_tk_widget_surface(&level->widget));
    }
}

static void pop_level(wui_tk_menu *m) {
    close_above(m, m->state.n_levels - 2);
    report_highlight(m);
}

static uint32_t fold_unicode(uint32_t cp) {
    if (cp >= 'A' && cp <= 'Z') {
        return cp + 32u;
    }
    if ((cp >= 0x00C0u && cp <= 0x00D6u) || (cp >= 0x00D8u && cp <= 0x00DEu)) {
        return cp + 32u;
    }
    if (cp >= 0x0100u && cp <= 0x012Eu) {
        return (cp & 1u) == 0u ? cp + 1u : cp;
    }
    if (cp >= 0x0132u && cp <= 0x0136u) {
        return (cp & 1u) == 0u ? cp + 1u : cp;
    }
    if (cp >= 0x0139u && cp <= 0x0147u) {
        return (cp & 1u) != 0u ? cp + 1u : cp;
    }
    if (cp >= 0x014Au && cp <= 0x0176u) {
        return (cp & 1u) == 0u ? cp + 1u : cp;
    }
    if (cp == 0x0178u) {
        return 0x00FFu;
    }
    if (cp >= 0x0179u && cp <= 0x017Du) {
        return (cp & 1u) != 0u ? cp + 1u : cp;
    }
    if ((cp >= 0x0391u && cp <= 0x03A1u) || (cp >= 0x03A3u && cp <= 0x03ABu)) {
        return cp + 32u;
    }
    if (cp >= 0x0410u && cp <= 0x042Fu) {
        return cp + 32u;
    }
    if (cp >= 0x0400u && cp <= 0x040Fu) {
        return cp + 0x50u;
    }
    return cp;
}

static uint32_t fold_turkish(uint32_t cp) {
    if (cp == 0x0130u) {
        return 'i';
    }
    if (cp == 'I') {
        return 0x0131u;
    }
    return fold_unicode(cp);
}

static uint32_t fold_general(uint32_t cp) {
    if (cp == 0x0130u || cp == 0x0131u) {
        return 'i';
    }
    return fold_unicode(cp);
}

static uint32_t label_mnemonic_cp(const char *label) {
    if (!label || label[0] == '\0') {
        return 0u;
    }
    const char *key = NULL;
    for (const char *p = label; *p; p++) {
        if (*p == '&') {
            if (p[1] == '&') {
                p++;
                continue;
            }
            if (p[1] != '\0') {
                key = p + 1;
                break;
            }
        }
    }
    if (!key) {
        key = label;
    }
    uint32_t cp = 0u;
    int step = wui_tk_utf8_decode_one(wui_tk_cstr(key), &cp);
    if (step <= 0) {
        return (unsigned char)key[0];
    }
    /* Normalize NFD 'I' + COMBINING DOT ABOVE (U+0307) to Turkish dotted capital 'İ'. */
    if (cp == 'I' && key[step] != '\0') {
        uint32_t next_cp = 0u;
        if (wui_tk_utf8_decode_one(wui_tk_cstr(key + step), &next_cp) > 0 &&
            next_cp == 0x0307u) {
            return 0x0130u;
        }
    }
    return cp;
}

static bool mnemonic(wui_tk_menu *m, wui_tk_menu_level *top, uint32_t ch, uint32_t modifiers) {
    uint32_t want_tr = fold_turkish(ch);
    uint32_t want_gen = fold_general(ch);
    int32_t count = wui_tk_list_count(&top->list);
    /* Pass 0 prefers Turkish dotted/dotless-I exact matches (i/İ vs ı/I); pass 1 falls
       back to general case folding so English 'i' matches 'I'. */
    for (int pass = 0; pass < 2; pass++) {
        uint32_t want = pass == 0 ? want_tr : want_gen;
        for (int32_t i = 0; i < count; i++) {
            const wui_tk_list_item *it = wui_tk_list_item_at(&top->list, i);
            if (!it->label || (it->flags & (WUI_TK_LIST_ITEM_DISABLED | WUI_TK_LIST_ITEM_SEPARATOR)) != 0u) {
                continue;
            }
            uint32_t cp = label_mnemonic_cp(it->label);
            uint32_t got = pass == 0 ? fold_turkish(cp) : fold_general(cp);
            if (got != want) {
                continue;
            }
            uint32_t flags = it->flags;
            wui_tk_list_select(&top->list, i);
            report_highlight(m);
            if (!m->state.open || top != top_level(m) || !wui_tk_list_item_at(&top->list, i)) {
                return true;
            }
            if ((flags & WUI_TK_LIST_ITEM_SUBMENU) != 0u) {
                open_submenu(m, top->depth, i, true);
            } else {
                activate(m, top, i, modifiers);
            }
            return true;
        }
    }
    return false;
}

static void menu_key(wui_tk_menu *m, const wui_tk_key_event *key) {
    if (key->action == WUI_TK_UI_KEY_RELEASE) {
        return;
    }
    wui_tk_menu_level *top = top_level(m);
    if (!top) {
        return;
    }
    int32_t selected = wui_tk_list_selected(&top->list);
    const wui_tk_list_item *it = wui_tk_list_item_at(&top->list, selected);
    bool ctrl = (key->mods & WUI_TK_UI_MOD_CTRL) != 0u;
    switch (key->key) {
    case WUI_TK_UI_KEY_ESCAPE:
        if (m->state.n_levels > 1) pop_level(m);
        else wui_tk_menu_close(m);
        return;
    case WUI_TK_UI_KEY_LEFT:
        if (m->state.n_levels > 1) {
            pop_level(m);
        } else if (m->state.on_escape) {
            m->state.on_escape(m, -1, m->state.escape_userdata);
        }
        return;
    case WUI_TK_UI_KEY_BACKSPACE:
        if (m->state.n_levels > 1) pop_level(m);
        return;
    case WUI_TK_UI_KEY_UP:
    case WUI_TK_UI_KEY_DOWN:
        wui_tk_list_step(&top->list, key->key == WUI_TK_UI_KEY_DOWN ? 1 : -1);
        report_highlight(m);
        return;
    case WUI_TK_UI_KEY_HOME:
    case WUI_TK_UI_KEY_END:
        wui_tk_list_select_edge(&top->list, key->key == WUI_TK_UI_KEY_HOME ? 1 : -1);
        report_highlight(m);
        return;
    case WUI_TK_UI_KEY_PAGE_UP:
    case WUI_TK_UI_KEY_PAGE_DOWN: {
        int32_t direction = key->key == WUI_TK_UI_KEY_PAGE_DOWN ? 1 : -1;
        int32_t count = wui_tk_list_count(&top->list);
        int32_t page = top->list.widget.bounds.height;
        int32_t row = wui_tk_list_item_rect(&top->list, selected >= 0 ? selected : 0).height;
        if (row <= 0) {
            row = wui_tk_list_row_height(&top->list);
        }
        int32_t steps = row > 0 ? page / row : 1;
        if (steps < 1) {
            steps = 1;
        }
        if (count > 0 && steps > count) {
            steps = count;
        }
        for (int32_t i = 0; i < steps; i++) {
            wui_tk_list_step(&top->list, direction);
        }
        report_highlight(m);
        return;
    }
    case WUI_TK_UI_KEY_RIGHT:
        if (it && (it->flags & WUI_TK_LIST_ITEM_SUBMENU) != 0u) {
            open_submenu(m, top->depth, selected, true);
        } else if (m->state.on_escape) {
            m->state.on_escape(m, 1, m->state.escape_userdata);
        }
        return;
    case WUI_TK_UI_KEY_ENTER:
        if (it && (it->flags & WUI_TK_LIST_ITEM_SUBMENU) != 0u) {
            open_submenu(m, top->depth, selected, true);
        } else if (it) {
            activate(m, top, selected, key->mods);
        }
        return;
    case WUI_TK_UI_KEY_CHAR:
        if (ctrl && (key->text == 'c' || key->text == 'C')) {
            if (m->state.n_levels > 1) pop_level(m);
            else wui_tk_menu_close(m);
            return;
        }
        if (key->text &&
            ((key->text <= 0x7fu && isprint((int)key->text)) ||
             (key->text >= 0x80u && key->text <= 0x10FFFFu)) &&
            (key->mods & (WUI_TK_UI_MOD_ALT | WUI_TK_UI_MOD_CTRL | WUI_TK_UI_MOD_SUPER)) == 0u) {
            mnemonic(m, top, key->text, key->mods);
        }
        return;
    default:
        return;
    }
}

static bool level_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    wui_tk_menu_level *level = level_of(widget);
    wui_tk_menu *m = level->menu;
    if (event->time_ms != 0u) {
        m->state.now_ms = event->time_ms;
    }
    switch (event->kind) {
    case WUI_TK_EVENT_KEY:
        menu_key(m, &event->data.key);
        return true;
    case WUI_TK_EVENT_TEXT: {
        if (!event->data.text.data) {
            return true;
        }
        size_t i = 0u;
        while (m->state.open && i < event->data.text.len) {
            uint32_t cp = 0u;
            wui_tk_str rem = wui_tk_str_from(
                event->data.text.data + i, event->data.text.len - i);
            int step = wui_tk_utf8_decode_one(rem, &cp);
            if (step <= 0) {
                i++;
                continue;
            }
            i += (size_t)step;
            if (cp >= 0x20u && cp != 0x7fu) {
                wui_tk_key_event kev = {0};
                kev.key = WUI_TK_UI_KEY_CHAR;
                kev.text = cp;
                menu_key(m, &kev);
            }
        }
        return true;
    }
    case WUI_TK_EVENT_POINTER:
        if (event->data.pointer.kind == WUI_TK_POINTER_MOTION) {
            if (m->state.open) {
                pointer_moved(m, level, event->data.pointer.pos);
            }
            return false;
        }
        if (event->data.pointer.kind == WUI_TK_POINTER_LEAVE) {
            return false;
        }
        return true;
    case WUI_TK_EVENT_FOCUS_IN:
    case WUI_TK_EVENT_FOCUS_OUT:
        return true;
    default:
        return false;
    }
}

static bool level_action(
    wui_tk_widget *source,
    const wui_tk_action *action,
    void *userdata) {
    (void)source;
    wui_tk_menu_level *level = (wui_tk_menu_level *)userdata;
    if (action->kind == WUI_TK_ACTION_ACTIVATE) {
        activate(level->menu, level, action->index, action->modifiers);
    }
    return true;
}

static uint64_t level_tick(wui_tk_widget *widget, uint64_t now_ms) {
    wui_tk_menu_level *level = level_of(widget);
    return level->depth == 0 ? wui_tk_menu_tick(level->menu, now_ms) : 0u;
}

static const wui_tk_widget_ops LEVEL_OPS = {
    .name = "menu-level",
    .event_px = level_event,
    .tick = level_tick
};

void wui_tk_menu_init(wui_tk_menu *m) {
    if (!m) {
        return;
    }
    *m = (wui_tk_menu){0};
    for (int32_t i = 0; i < WUI_TK_MENU_MAX_LEVELS; i++) {
        wui_tk_menu_level *level = &m->levels[i];
        level->menu = m;
        level->depth = i;
        wui_tk_widget_init(&level->widget, &LEVEL_OPS, NULL);
        wui_tk_widget_set_focusable(&level->widget, true);
        wui_tk_list_init(&level->list);
        wui_tk_widget_set_builtin_identity(&level->list.widget, "context-menu menu-list", NULL);
        wui_tk_list_set_focusable(&level->list, false);
        wui_tk_widget_set_action_handler(&level->list.widget, level_action, level);
        wui_tk_widget_add_child(&level->widget, &level->list.widget);
    }
}

void wui_tk_menu_destroy(wui_tk_menu *m) {
    if (!m) {
        return;
    }
    m->state.open = false;
    m->state.n_levels = 0;
    for (int32_t i = 0; i < WUI_TK_MENU_MAX_LEVELS; i++) {
        wui_tk_widget_destroy(&m->levels[i].widget);
    }
}

void wui_tk_menu_set_action_handler(
    wui_tk_menu *m,
    wui_tk_action_fn fn,
    void *userdata) {
    if (m) {
        m->state.actions = (wui_tk_action_handler){ .fn = fn, .userdata = userdata };
    }
}

void wui_tk_menu_set_submenu_provider(
    wui_tk_menu *m,
    wui_tk_menu_submenu_provider_fn fn,
    void *userdata) {
    if (!m) {
        return;
    }
    m->state.submenu = fn;
    m->state.submenu_userdata = userdata;
}

void wui_tk_menu_set_escape_handler(
    wui_tk_menu *m,
    wui_tk_menu_escape_fn fn,
    void *userdata) {
    if (!m) {
        return;
    }
    m->state.on_escape = fn;
    m->state.escape_userdata = userdata;
}

void wui_tk_menu_set_hover_delay(wui_tk_menu *m, uint32_t ms) {
    if (m) {
        m->state.hover_delay_ms = ms;
    }
}

static bool replace_menu(
    wui_tk_menu *m,
    wui_tk_menu_layer *layer,
    const wui_tk_menu_item *items,
    int32_t n) {
    if (!m || !items || n <= 0) {
        return false;
    }
    if (m->state.open) {
        /* A close handler can destroy the layer or open a different menu. */
        wui_tk_widget_watch root_watch, layer_watch;
        wui_tk_widget_watch_push(&root_watch, &m->levels[0].widget);
        wui_tk_widget_watch_push(&layer_watch, wui_tk_menu_layer_widget(layer));
        wui_tk_menu_close(m);
        wui_tk_widget_watch_pop(&layer_watch);
        wui_tk_widget_watch_pop(&root_watch);
        if (!root_watch.widget || (layer && !layer_watch.widget) || m->state.open) {
            return false;
        }
    }
    wui_tk_menu_level *root = &m->levels[0];
    if (wui_tk_list_set_items(&root->list, items, n) != WUI_TK_OK) {
        return false;
    }
    wui_tk_list_select(&root->list, -1);
    root->list.state.metrics.valid = false;
    wui_tk_widget_restyle(&root->list.widget);
    wui_tk_list_pin_metrics(&root->list, NULL);
    m->state.n_levels = 1;
    m->state.open = true;
    m->state.highlight_known = false;
    m->state.pending_level = 0;
    m->state.aim_level = 0;
    changed(m);
    return true;
}

bool wui_tk_menu_open(
    wui_tk_menu *m,
    const wui_tk_menu_item *items,
    int32_t n) {
    return replace_menu(m, NULL, items, n);
}

static void layer_prepare(wui_tk_widget *widget);
static bool layer_event(wui_tk_widget *widget, const wui_tk_ui_event *event);
static void layer_destroy(wui_tk_widget *widget);

static const wui_tk_widget_ops LAYER_OPS = {
    .name = "menu-layer",
    .prepare = layer_prepare,
    .event_px = layer_event,
    .destroy = layer_destroy,
};

void wui_tk_menu_close(wui_tk_menu *m) {
    if (!wui_tk_menu_is_open(m)) {
        return;
    }
    wui_tk_widget_storage_enter();
    wui_tk_widget *source = &m->levels[0].widget;
    m->state.open = false;
    m->state.n_levels = 0;
    m->state.pending_level = 0;
    m->state.aim_level = 0;
    changed(m);
    /* Hide any owning inline menu layer immediately so end-of-dispatch modal
     * sync does not steal focus back from a widget focused by the menu action. */
    for (int32_t d = 0; d < WUI_TK_MENU_MAX_LEVELS; d++) {
        wui_tk_widget *p = m->levels[d].widget.parent;
        if (p && p->ops == &LAYER_OPS) {
            layer_prepare(p);
            break;
        }
    }
    emit(m, source, WUI_TK_ACTION_CLOSE, -1, -1, 0u);
    wui_tk_widget_storage_leave();
}

void wui_tk_menu_close_submenus(wui_tk_menu *m) {
    if (wui_tk_menu_is_open(m)) {
        close_above(m, 0);
    }
}

bool wui_tk_menu_is_open(const wui_tk_menu *m) {
    return m && m->state.open;
}

uint32_t wui_tk_menu_generation(const wui_tk_menu *m) {
    return m ? m->state.generation : 0u;
}

int32_t wui_tk_menu_level_count(const wui_tk_menu *m) {
    return m ? m->state.n_levels : 0;
}

wui_tk_widget *wui_tk_menu_level_widget(wui_tk_menu *m, int32_t depth) {
    return (m && depth >= 0 && depth < m->state.n_levels)
        ? &m->levels[depth].widget : NULL;
}

wui_tk_rect2i wui_tk_menu_level_anchor(const wui_tk_menu *m, int32_t depth) {
    if (!m || depth <= 0 || depth >= m->state.n_levels) {
        return (wui_tk_rect2i){0};
    }
    const wui_tk_menu_level *child = &m->levels[depth];
    wui_tk_rect2i row = wui_tk_list_item_rect(
        &m->levels[depth - 1].list, child->parent_item);
    row.y = wui_tk_sat_i32((int64_t)row.y - child->list.state.metrics.edge_pad);
    return row;
}

wui_tk_insets2i wui_tk_menu_level_shadow(const wui_tk_menu *m, int32_t depth) {
    return (m && depth >= 0 && depth < m->state.n_levels)
        ? wui_tk_list_shadow(&m->levels[depth].list) : (wui_tk_insets2i){0};
}

uint64_t wui_tk_menu_tick(wui_tk_menu *m, uint64_t now_ms) {
    if (!wui_tk_menu_is_open(m)) {
        return 0u;
    }
    m->state.now_ms = now_ms;
    if (m->state.pending_level != 0 && now_ms >= m->state.hover_deadline) {
        int32_t depth = m->state.pending_level - 1;
        m->state.pending_level = 0;
        open_submenu(m, depth, m->state.pending_item, false);
    }
    if (m->state.aim_level != 0 && now_ms >= m->state.aim_deadline) {
        close_above(m, m->state.aim_level - 1);
    }
    uint64_t next = m->state.pending_level ? m->state.hover_deadline : 0u;
    if (m->state.aim_level != 0 && (next == 0u || m->state.aim_deadline < next)) {
        next = m->state.aim_deadline;
    }
    return next;
}

static wui_tk_menu_layer *layer_of(const wui_tk_widget *widget) {
    return WUI_TK_CONTAINER_OF((wui_tk_widget *)widget, wui_tk_menu_layer, widget);
}

static void layer_prepare(wui_tk_widget *widget) {
    wui_tk_menu_layer *layer = layer_of(widget);
    wui_tk_menu *m = layer->state.menu;
    uint32_t gen = wui_tk_menu_generation(m);
    if (!layer->state.stale && layer->state.shown == gen) {
        return;
    }
    layer->state.stale = false;
    layer->state.shown = gen;
    int32_t first = layer->state.first_level;
    int32_t count = wui_tk_menu_level_count(m);
    if (count <= first) {
        /* Hide before removing levels so remove_child's sync_modal does not see
         * an empty visible modal layer and clear focus set by the menu action. */
        wui_tk_widget_set_hidden(widget, true);
    }
    for (wui_tk_widget *c = widget->first_child, *next = NULL; c; c = next) {
        next = c->next_sibling;
        if (c->ops != &LEVEL_OPS) {
            continue;
        }
        int32_t depth = level_of(c)->depth;
        if (depth < first || depth >= count) {
            wui_tk_widget_remove_child(widget, c);
        }
    }
    for (int32_t d = first; d < count; d++) {
        wui_tk_widget *level = wui_tk_menu_level_widget(m, d);
        wui_tk_rect2i anchor = (d == 0)
            ? wui_tk_rect2i_make(layer->state.origin.x, layer->state.origin.y, 0, 0)
            : wui_tk_menu_level_anchor(m, d);
        wui_tk_placement place = {0};
        place.kind = WUI_TK_PLACE_RIGHT;
        place.anchor = anchor;
        wui_tk_widget_set_placement(level, place);
        if (level->parent == widget) {
            continue;
        }
        if (level->parent) {
            wui_tk_widget_remove_child(level->parent, level);
        }
        wui_tk_widget_add_child(widget, level);
    }
    wui_tk_widget_set_hidden(widget, widget->first_child == NULL);
}

static bool layer_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    if (event->kind != WUI_TK_EVENT_POINTER) {
        return false;
    }
    const wui_tk_pointer_event *ptr = &event->data.pointer;
    if (ptr->kind == WUI_TK_POINTER_MOTION || ptr->kind == WUI_TK_POINTER_LEAVE) {
        return false;
    }
    if (wui_tk_pointer_is_button_press(ptr)) {
        wui_tk_menu_close(layer_of(widget)->state.menu);
    }
    return true;
}

static void layer_destroy(wui_tk_widget *widget) {
    wui_tk_menu_layer *layer = layer_of(widget);
    if (layer->state.owns_menu) {
        wui_tk_menu_destroy(layer->state.menu);
    }
}

void wui_tk_menu_layer_init(wui_tk_menu_layer *layer, wui_tk_menu *menu) {
    if (!layer) {
        return;
    }
    *layer = (wui_tk_menu_layer){ .state.menu = menu, .state.stale = true };
    wui_tk_widget_init(&layer->widget, &LAYER_OPS, NULL);
    wui_tk_widget_set_modal(&layer->widget, true);
    wui_tk_widget_set_hidden(&layer->widget, true);
}

wui_tk_widget *wui_tk_menu_layer_widget(wui_tk_menu_layer *layer) {
    return layer ? &layer->widget : NULL;
}

wui_tk_menu_layer *wui_tk_menu_layer_new(wui_tk_widget *parent) {
    struct {
        wui_tk_menu_layer layer;
        wui_tk_menu menu;
    } *storage = malloc(sizeof(*storage));
    if (!storage) {
        return NULL;
    }
    wui_tk_menu_layer *layer = &storage->layer;
    wui_tk_menu_init(&storage->menu);
    wui_tk_menu_layer_init(layer, &storage->menu);
    layer->state.owns_menu = true;
    return wui_tk_widget_finish_new(&layer->widget, parent, true) ? layer : NULL;
}

wui_tk_menu *wui_tk_menu_layer_menu(wui_tk_menu_layer *layer) {
    return layer ? layer->state.menu : NULL;
}

void wui_tk_menu_layer_set_origin(wui_tk_menu_layer *layer, wui_tk_vec2i origin) {
    if (!layer) {
        return;
    }
    layer->state.origin = origin;
    layer->state.stale = true;
    wui_tk_widget_invalidate(&layer->widget);
}

void wui_tk_menu_layer_set_first_level(wui_tk_menu_layer *layer, int32_t first) {
    if (!layer) {
        return;
    }
    if (first < 0) first = 0;
    if (first > WUI_TK_MENU_MAX_LEVELS) first = WUI_TK_MENU_MAX_LEVELS;
    if (layer->state.first_level == first) {
        return;
    }
    layer->state.first_level = first;
    layer->state.stale = true;
    wui_tk_widget_invalidate(&layer->widget);
}

bool wui_tk_menu_show(wui_tk_menu_layer *layer, const wui_tk_menu_desc *desc) {
    wui_tk_menu *menu = wui_tk_menu_layer_menu(layer);
    if (!desc || !replace_menu(menu, layer, desc->items, desc->count)) {
        return false;
    }
    wui_tk_menu_set_action_handler(menu, desc->on_action, desc->userdata);
    wui_tk_menu_set_submenu_provider(menu, desc->on_submenu, desc->userdata);
    wui_tk_menu_set_escape_handler(menu, desc->on_escape, desc->userdata);
    wui_tk_menu_set_hover_delay(menu, desc->hover_delay_ms);
    wui_tk_menu_layer_set_origin(layer, desc->pos);
    return true;
}
