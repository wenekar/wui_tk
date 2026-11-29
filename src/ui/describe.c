/* Declarative wui_tk_view mounting, keyed/positional reconciliation, and JSON inspection. */

#include "ui/ui_internal.h"

#include "base/grow.h"

#ifdef WUI_TK_ENABLE_JSON
#  include <yyjson.h>
#endif

#include <stdlib.h>
#include <string.h>

typedef struct view_node_entry {
    struct wui_tk_widget *widget;
    char *key;
    uint32_t kind;
    uint8_t owned_widget;
    uint8_t reserved[3];
    struct wui_tk_widget **bound_slot;
} view_node_entry;

struct wui_tk_view {
    view_node_entry *nodes;
    uint32_t count;
    uint32_t cap;
    struct wui_tk_widget *root;
    uint8_t updating;
    uint8_t reserved[7];
};

static char *view_dup_str(wui_tk_str s) {
    if (wui_tk_str_is_empty(s)) {
        return NULL;
    }
    char *out = (char *)malloc(s.len + 1u);
    if (!out) {
        return NULL;
    }
    memcpy(out, s.data, s.len);
    out[s.len] = '\0';
    return out;
}

static void view_set_diag(
    wui_tk_view_diagnostic *diag,
    wui_tk_view_error err,
    const wui_tk_node_desc *node,
    wui_tk_str detail) {
    if (!diag) {
        return;
    }
    diag->error = (uint32_t)err;
    diag->reserved = 0u;
    diag->node = node;
    diag->detail = detail;
}

static bool view_kind_valid(uint32_t kind) {
    return kind <= WUI_TK_NODE_WIDGET;
}

static bool view_kind_allows_children(uint32_t kind) {
    return kind == WUI_TK_NODE_ROW ||
           kind == WUI_TK_NODE_COLUMN ||
           kind == WUI_TK_NODE_STACK ||
           kind == WUI_TK_NODE_SCROLLVIEW ||
           kind == WUI_TK_NODE_WIDGET;
}

static bool view_validate_tree(
    const wui_tk_node_desc *node,
    const wui_tk_node_desc **seen_keys_nodes,
    wui_tk_str *seen_keys,
    size_t *seen_count,
    size_t max_keys,
    wui_tk_view_diagnostic *diag) {
    if (!node) {
        view_set_diag(diag, WUI_TK_VIEW_ERR_INVALID_ARG, NULL, WUI_TK_LIT("NULL node descriptor"));
        return false;
    }
    if (!view_kind_valid(node->kind)) {
        view_set_diag(diag, WUI_TK_VIEW_ERR_INVALID_KIND, node, WUI_TK_LIT("unknown node kind"));
        return false;
    }
    if (node->child_count > 0u && !node->children) {
        view_set_diag(diag, WUI_TK_VIEW_ERR_INVALID_CHILDREN, node, WUI_TK_LIT("child_count > 0 with NULL children"));
        return false;
    }
    if (node->child_count > 0u && !view_kind_allows_children(node->kind)) {
        view_set_diag(diag, WUI_TK_VIEW_ERR_INVALID_CHILDREN, node, WUI_TK_LIT("leaf node cannot have children"));
        return false;
    }
    if (node->kind == WUI_TK_NODE_WIDGET && !node->props.widget) {
        view_set_diag(diag, WUI_TK_VIEW_ERR_INVALID_ARG, node, WUI_TK_LIT("WUI_TK_NODE_WIDGET requires props.widget"));
        return false;
    }
    if (!wui_tk_str_is_empty(node->key)) {
        for (size_t i = 0u; i < *seen_count; i++) {
            if (wui_tk_str_eq(seen_keys[i], node->key)) {
                (void)seen_keys_nodes[i];
                view_set_diag(diag, WUI_TK_VIEW_ERR_DUPLICATE_KEY, node, WUI_TK_LIT("duplicate node key"));
                return false;
            }
        }
        if (*seen_count < max_keys) {
            seen_keys_nodes[*seen_count] = node;
            seen_keys[*seen_count] = node->key;
            (*seen_count)++;
        }
    }
    for (size_t i = 0u; i < node->child_count; i++) {
        if (!view_validate_tree(&node->children[i], seen_keys_nodes, seen_keys, seen_count, max_keys, diag)) {
            return false;
        }
    }
    return true;
}

static void view_apply_props(struct wui_tk_widget *w, const wui_tk_node_desc *desc) {
    w->action_id = desc->action_id;
    w->on_action = desc->on_action;
    w->action_userdata = desc->action_userdata;
    w->on_event = desc->on_event;
    w->event_userdata = desc->event_userdata;
    (void)wui_tk_widget_set_identity(w, desc->class_name, desc->id_name, desc->tag_name);

    free(w->debug_key);
    w->debug_key = view_dup_str(desc->key);

    switch (desc->kind) {
        case WUI_TK_NODE_ROW:
            w->box_direction = 0u;
            break;
        case WUI_TK_NODE_COLUMN:
            w->box_direction = 1u;
            break;
        case WUI_TK_NODE_STACK:
            w->box_direction = 2u;
            break;
        case WUI_TK_NODE_LABEL:
            (void)wui_tk_widget_set_text_str(w, desc->props.label.text);
            w->label_align = (uint8_t)desc->props.label.align;
            w->label_wrap = desc->props.label.wrap;
            w->disabled = desc->props.label.disabled;
            wui_tk_widget_set_pseudo(w, WUI_TK_CSS_PSEUDO_DISABLED, w->disabled != 0u);
            break;
        case WUI_TK_NODE_BUTTON:
            (void)wui_tk_widget_set_text_str(w, desc->props.button.text);
            w->primary = desc->props.button.primary;
            w->disabled = desc->props.button.disabled;
            wui_tk_widget_set_pseudo(w, WUI_TK_CSS_PSEUDO_DISABLED, w->disabled != 0u);
            break;
        case WUI_TK_NODE_CHECKBOX:
            (void)wui_tk_widget_set_text_str(w, desc->props.checkbox.text);
            w->checked = desc->props.checkbox.checked;
            w->disabled = desc->props.checkbox.disabled;
            wui_tk_widget_set_pseudo(w, WUI_TK_CSS_PSEUDO_CHECKED, w->checked != 0u);
            wui_tk_widget_set_pseudo(w, WUI_TK_CSS_PSEUDO_DISABLED, w->disabled != 0u);
            break;
        case WUI_TK_NODE_INPUT:
            (void)wui_tk_widget_set_text_str(w, desc->props.input.text);
            (void)wui_tk_widget_set_placeholder_str(w, desc->props.input.placeholder);
            w->read_only = desc->props.input.read_only;
            w->disabled = desc->props.input.disabled;
            wui_tk_widget_set_pseudo(w, WUI_TK_CSS_PSEUDO_DISABLED, w->disabled != 0u);
            break;
        case WUI_TK_NODE_DROPDOWN: {
            for (size_t i = 0u; i < w->dropdown_count; i++) {
                free((void *)w->dropdown_items[i].label.data);
                free((void *)w->dropdown_items[i].value.data);
            }
            free(w->dropdown_items);
            w->dropdown_items = NULL;
            w->dropdown_count = 0u;
            if (desc->props.dropdown.item_count > 0u && desc->props.dropdown.items) {
                w->dropdown_items = (wui_tk_dropdown_item *)calloc(
                    desc->props.dropdown.item_count, sizeof(wui_tk_dropdown_item));
                if (w->dropdown_items) {
                    w->dropdown_count = desc->props.dropdown.item_count;
                    for (size_t i = 0u; i < w->dropdown_count; i++) {
                        char *lcopy = view_dup_str(desc->props.dropdown.items[i].label);
                        char *vcopy = view_dup_str(desc->props.dropdown.items[i].value);
                        w->dropdown_items[i].label = wui_tk_str_from(lcopy, desc->props.dropdown.items[i].label.len);
                        w->dropdown_items[i].value = wui_tk_str_from(vcopy, desc->props.dropdown.items[i].value.len);
                    }
                }
            }
            w->dropdown_selected = desc->props.dropdown.selected_index;
            w->disabled = desc->props.dropdown.disabled;
            break;
        }
        case WUI_TK_NODE_SCROLLVIEW:
            w->scroll_step = desc->props.scrollview.scroll_step;
            break;
        case WUI_TK_NODE_SLICE:
            w->external_slice = desc->props.slice.slice;
            w->slice_imm = desc->props.slice.imm;
            w->slice_paint = desc->props.slice.paint;
            w->slice_measure = desc->props.slice.measure;
            w->slice_userdata = desc->props.slice.userdata;
            w->slice_natural_size = desc->props.slice.natural_size;
            w->slice_dirty = 1u;
            break;
        default:
            break;
    }
    wui_tk_widget_invalidate_layout(w);
}

static struct wui_tk_widget *view_build_recursive(
    struct wui_tk_view *v,
    const wui_tk_node_desc *desc,
    wui_tk_view_diagnostic *diag) {
    struct wui_tk_widget *w = (desc->kind == WUI_TK_NODE_WIDGET)
        ? desc->props.widget
        : wui_tk_widget_alloc(desc->kind);
    if (!w) {
        view_set_diag(diag, WUI_TK_VIEW_ERR_OUT_OF_MEMORY, desc, WUI_TK_LIT("widget allocation failed"));
        return NULL;
    }

    if (!WUI_TK_GROW(v->nodes, v->cap, v->count + 1u)) {
        if (desc->kind != WUI_TK_NODE_WIDGET) {
            wui_tk_widget_free_subtree(w);
        }
        view_set_diag(diag, WUI_TK_VIEW_ERR_OUT_OF_MEMORY, desc, WUI_TK_LIT("view node table allocation failed"));
        return NULL;
    }

    view_node_entry *entry = &v->nodes[v->count++];
    memset(entry, 0, sizeof(*entry));
    entry->widget = w;
    entry->key = view_dup_str(desc->key);
    entry->kind = desc->kind;
    entry->owned_widget = (desc->kind != WUI_TK_NODE_WIDGET) ? 1u : 0u;
    entry->bound_slot = desc->bind_widget;

    view_apply_props(w, desc);

    for (size_t i = 0u; i < desc->child_count; i++) {
        struct wui_tk_widget *child = view_build_recursive(v, &desc->children[i], diag);
        if (!child || !wui_tk_widget_add_child(w, child)) {
            return NULL;
        }
    }

    if (desc->bind_widget) {
        *desc->bind_widget = w;
    }
    return w;
}

struct wui_tk_view *wui_tk_view_mount(
    const wui_tk_node_desc *root,
    wui_tk_view_diagnostic *out_diag) {
    view_set_diag(out_diag, WUI_TK_VIEW_OK, NULL, wui_tk_str_from(NULL, 0u));
    const wui_tk_node_desc *seen_nodes[256];
    wui_tk_str seen_keys[256];
    size_t seen_count = 0u;
    if (!view_validate_tree(root, seen_nodes, seen_keys, &seen_count, 256u, out_diag)) {
        return NULL;
    }

    struct wui_tk_view *v = (struct wui_tk_view *)calloc(1u, sizeof(*v));
    if (!v) {
        view_set_diag(out_diag, WUI_TK_VIEW_ERR_OUT_OF_MEMORY, root, WUI_TK_LIT("view allocation failed"));
        return NULL;
    }

    v->root = view_build_recursive(v, root, out_diag);
    if (!v->root) {
        wui_tk_view_destroy(v);
        return NULL;
    }
    return v;
}

bool wui_tk_view_update(
    struct wui_tk_view *view,
    const wui_tk_node_desc *root,
    wui_tk_view_diagnostic *out_diag) {
    if (!view || !root) {
        view_set_diag(out_diag, WUI_TK_VIEW_ERR_INVALID_ARG, root, WUI_TK_LIT("NULL view or root"));
        return false;
    }
    if (view->updating) {
        view_set_diag(out_diag, WUI_TK_VIEW_ERR_BUSY, root, WUI_TK_LIT("view update already in progress"));
        return false;
    }
    view_set_diag(out_diag, WUI_TK_VIEW_OK, NULL, wui_tk_str_from(NULL, 0u));

    const wui_tk_node_desc *seen_nodes[256];
    wui_tk_str seen_keys[256];
    size_t seen_count = 0u;
    if (!view_validate_tree(root, seen_nodes, seen_keys, &seen_count, 256u, out_diag)) {
        return false;
    }

    view->updating = 1u;
    struct wui_tk_surface *surf = view->root ? view->root->surface : NULL;
    struct wui_tk_widget *old_root = view->root;

    /* Clear old bindings & detach old tree. */
    for (uint32_t i = 0u; i < view->count; i++) {
        if (view->nodes[i].bound_slot) {
            *view->nodes[i].bound_slot = NULL;
        }
        free(view->nodes[i].key);
    }
    view->count = 0u;

    struct wui_tk_widget *next_root = view_build_recursive(view, root, out_diag);
    if (!next_root) {
        view->root = old_root;
        view->updating = 0u;
        return false;
    }

    if (surf) {
        wui_tk_surface_set_root(surf, next_root);
    }
    if (old_root) {
        wui_tk_widget_free_subtree(old_root);
    }
    view->root = next_root;
    view->updating = 0u;
    return true;
}

void wui_tk_view_destroy(struct wui_tk_view *view) {
    if (!view) {
        return;
    }
    for (uint32_t i = 0u; i < view->count; i++) {
        if (view->nodes[i].bound_slot) {
            *view->nodes[i].bound_slot = NULL;
        }
        free(view->nodes[i].key);
    }
    free(view->nodes);
    if (view->root) {
        wui_tk_widget_free_subtree(view->root);
    }
    free(view);
}

struct wui_tk_widget *wui_tk_view_root(const struct wui_tk_view *view) {
    return view ? view->root : NULL;
}

struct wui_tk_widget *wui_tk_view_find_key(const struct wui_tk_view *view, wui_tk_str key) {
    if (!view || wui_tk_str_is_empty(key)) {
        return NULL;
    }
    for (uint32_t i = 0u; i < view->count; i++) {
        if (view->nodes[i].key && wui_tk_str_eq(wui_tk_cstr(view->nodes[i].key), key)) {
            return view->nodes[i].widget;
        }
    }
    return NULL;
}

#ifdef WUI_TK_ENABLE_JSON
static yyjson_mut_val *view_inspect_node(yyjson_mut_doc *doc, const struct wui_tk_widget *w) {
    yyjson_mut_val *obj = yyjson_mut_obj(doc);
    yyjson_mut_obj_add_str(doc, obj, "type", (w->ops && w->ops->name) ? w->ops->name : "widget");
    if (w->debug_key) yyjson_mut_obj_add_str(doc, obj, "key", w->debug_key);
    if (w->class_name) yyjson_mut_obj_add_str(doc, obj, "class", w->class_name);
    if (w->id_name) yyjson_mut_obj_add_str(doc, obj, "id", w->id_name);
    yyjson_mut_val *b = yyjson_mut_arr(doc);
    yyjson_mut_arr_add_int(doc, b, w->bounds.x);
    yyjson_mut_arr_add_int(doc, b, w->bounds.y);
    yyjson_mut_arr_add_int(doc, b, w->bounds.width);
    yyjson_mut_arr_add_int(doc, b, w->bounds.height);
    yyjson_mut_obj_add_val(doc, obj, "bounds", b);
    if (w->first_child) {
        yyjson_mut_val *arr = yyjson_mut_arr(doc);
        for (const struct wui_tk_widget *c = w->first_child; c; c = c->next_sibling) {
            yyjson_mut_arr_add_val(arr, view_inspect_node(doc, c));
        }
        yyjson_mut_obj_add_val(doc, obj, "children", arr);
    }
    return obj;
}

wui_tk_str wui_tk_view_inspect_json(const struct wui_tk_surface *surface, wui_tk_arena *scratch_arena) {
    if (!surface || !surface->root || !scratch_arena) {
        return wui_tk_str_from(NULL, 0u);
    }
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    if (!doc) {
        return wui_tk_str_from(NULL, 0u);
    }
    yyjson_mut_doc_set_root(doc, view_inspect_node(doc, surface->root));
    size_t len = 0u;
    char *written = yyjson_mut_write(doc, YYJSON_WRITE_PRETTY, &len);
    yyjson_mut_doc_free(doc);
    if (!written) {
        return wui_tk_str_from(NULL, 0u);
    }
    wui_tk_str out = wui_tk_arena_dup_str(scratch_arena, wui_tk_str_from(written, len));
    free(written);
    return out;
}
#endif
