/* Retained widget accessibility snapshot builder, publish diffing, and action dispatch. */

#include "wui_tk/accessibility.h"
#include "wui_tk/str.h"
#include "wui_tk/unicode.h"
#include "wui_tk/view.h"

#include <stdlib.h>
#include <string.h>

static char *copy_string(const char *src) {
    return src ? wui_tk_utf8_sanitize_dup(wui_tk_cstr(src)) : NULL;
}

static size_t sanitized_offset(const char *text, size_t offset) {
    if (!text) {
        return 0u;
    }
    size_t length = strlen(text);
    if (offset > length) {
        offset = length;
    }
    size_t source = 0u;
    size_t result = 0u;
    while (source < offset) {
        uint32_t codepoint = 0u;
        int bytes = wui_tk_utf8_decode_one(
            wui_tk_str_from(text + source, length - source), &codepoint);
        if (bytes <= 0) {
            source++;
            continue;
        }
        if (source + (size_t)bytes > offset) {
            break;
        }
        source += (size_t)bytes;
        result += (size_t)bytes;
    }
    return result;
}

static void free_node(wui_tk_accessibility_node *node) {
    free(node->name);
    free(node->description);
    free(node->value);
    *node = (wui_tk_accessibility_node){ 0 };
}

static size_t index_slot(const wui_tk_accessibility_tree *tree, uint64_t id) {
    size_t mask = tree->id_index_capacity - 1u;
    size_t slot = (size_t)wui_tk_hash64_finish(id) & mask;
    while (tree->id_index[slot] &&
           tree->nodes[tree->id_index[slot] - 1u].id != id) {
        slot = (slot + 1u) & mask;
    }
    return slot;
}

static bool index_reserve(wui_tk_accessibility_tree *tree, size_t count) {
    if (count <= tree->id_index_capacity / 2u) {
        return true;
    }
    size_t capacity = tree->id_index_capacity ? tree->id_index_capacity : 16u;
    while (count > capacity / 2u) {
        if (capacity > SIZE_MAX / 2u) {
            return false;
        }
        capacity *= 2u;
    }
    if (capacity > SIZE_MAX / sizeof(*tree->id_index)) {
        return false;
    }
    size_t *index = (size_t *)calloc(capacity, sizeof(*index));
    if (!index) {
        return false;
    }
    free(tree->id_index);
    tree->id_index = index;
    tree->id_index_capacity = capacity;
    for (size_t i = 0u; i < tree->count; i++) {
        tree->id_index[index_slot(tree, tree->nodes[i].id)] = i + 1u;
    }
    return true;
}

static bool tree_reserve(wui_tk_accessibility_tree *tree, size_t count) {
    if (count <= tree->capacity) {
        return true;
    }
    if (count > SIZE_MAX / sizeof(*tree->nodes)) {
        return false;
    }
    size_t capacity = tree->capacity ? tree->capacity : 8u;
    while (capacity < count) {
        if (capacity > SIZE_MAX / 2u) {
            capacity = count;
            break;
        }
        capacity *= 2u;
    }
    if (capacity > SIZE_MAX / sizeof(*tree->nodes)) {
        capacity = count;
    }
    void *nodes = realloc(tree->nodes, capacity * sizeof(*tree->nodes));
    if (!nodes) {
        return false;
    }
    tree->nodes = (wui_tk_accessibility_node *)nodes;
    tree->capacity = capacity;
    return true;
}

static bool tree_add(
    wui_tk_accessibility_tree *tree,
    const wui_tk_accessibility_node_spec *spec,
    wui_tk_accessibility_tree *previous) {
    if (!tree || !spec || !spec->id ||
        wui_tk_accessibility_tree_find(tree, spec->id) ||
        (spec->parent_id && !wui_tk_accessibility_tree_find(tree, spec->parent_id)) ||
        tree->count == SIZE_MAX ||
        !tree_reserve(tree, tree->count + 1u) ||
        !index_reserve(tree, tree->count + 1u)) {
        return false;
    }

    bool password = (spec->states & WUI_TK_ACCESSIBILITY_STATE_PASSWORD) != 0u;
    wui_tk_accessibility_node node = { 0 };
    node.id = spec->id;
    node.parent_id = spec->parent_id;
    node.order = spec->order;
    node.role = spec->role;
    node.states = spec->states;
    node.actions = spec->actions;
    node.bounds = spec->bounds;

    wui_tk_accessibility_node *old = (previous && spec->value && !password)
        ? (wui_tk_accessibility_node *)wui_tk_accessibility_tree_find(previous, spec->id)
        : NULL;
    if (old && old->value && strcmp(old->value, spec->value) == 0) {
        wui_tk_str value_s = wui_tk_cstr(old->value);
        node.value = old->value;
        old->value = NULL;
        node.caret_offset = wui_tk_utf8_clamp_boundary(value_s, spec->caret_offset);
        node.selection_start = wui_tk_utf8_clamp_boundary(value_s, spec->selection_start);
        node.selection_end = wui_tk_utf8_clamp_boundary(value_s, spec->selection_end);
    } else if (!password && !spec->value && spec->text) {
        node.caret_offset = spec->caret_offset;
        node.selection_start = spec->selection_start;
        node.selection_end = spec->selection_end;
    } else if (!password) {
        node.caret_offset = sanitized_offset(spec->value, spec->caret_offset);
        node.selection_start = sanitized_offset(spec->value, spec->selection_start);
        node.selection_end = sanitized_offset(spec->value, spec->selection_end);
        node.value = copy_string(spec->value);
    }
    node.name = copy_string(spec->name);
    node.description = copy_string(spec->description);
    node.text = spec->text;
    if (node.text) {
        node.text_offset = spec->text_offset;
        node.text_length = spec->text_length;
        node.text_direction = spec->text_direction;
        node.text_version = spec->text_version;
    }
    if ((spec->name && !node.name) ||
        (spec->description && !node.description) ||
        (spec->value && !password && !node.value)) {
        free_node(&node);
        return false;
    }

    size_t slot = index_slot(tree, node.id);
    tree->nodes[tree->count++] = node;
    tree->id_index[slot] = tree->count;
    if (node.parent_id) {
        size_t parent = tree->id_index[index_slot(tree, node.parent_id)];
        if (parent) {
            tree->nodes[parent - 1u].child_count++;
        }
    }
    return true;
}

bool wui_tk_accessibility_tree_add(
    wui_tk_accessibility_tree *tree,
    const wui_tk_accessibility_node_spec *spec) {
    return tree_add(tree, spec, NULL);
}

void wui_tk_accessibility_tree_clear(wui_tk_accessibility_tree *tree) {
    if (!tree) {
        return;
    }
    for (size_t i = 0u; i < tree->count; i++) {
        free_node(&tree->nodes[i]);
    }
    tree->count = 0u;
    if (tree->id_index) {
        memset(tree->id_index, 0, tree->id_index_capacity * sizeof(*tree->id_index));
    }
}

void wui_tk_accessibility_tree_destroy(wui_tk_accessibility_tree *tree) {
    if (!tree) {
        return;
    }
    wui_tk_accessibility_tree_clear(tree);
    free(tree->nodes);
    free(tree->id_index);
    *tree = (wui_tk_accessibility_tree){ 0 };
}

const wui_tk_accessibility_node *wui_tk_accessibility_tree_find(
    const wui_tk_accessibility_tree *tree,
    uint64_t id) {
    if (!tree || !id || !tree->id_index_capacity) {
        return NULL;
    }
    size_t entry = tree->id_index[index_slot(tree, id)];
    return entry ? &tree->nodes[entry - 1u] : NULL;
}

static bool node_is_provider(const wui_tk_accessibility_node *node) {
    return node && node->text && node->text->length && node->text->read;
}

size_t wui_tk_accessibility_node_text_length(const wui_tk_accessibility_node *node) {
    if (!node) {
        return 0u;
    }
    if (node_is_provider(node)) {
        size_t total = node->text->length(node->text->instance);
        if (node->text_offset >= total) {
            return 0u;
        }
        size_t rest = total - node->text_offset;
        return node->text_length < rest ? node->text_length : rest;
    }
    return node->value ? strlen(node->value) : 0u;
}

size_t wui_tk_accessibility_node_text_read(
    const wui_tk_accessibility_node *node,
    size_t offset,
    char *out,
    size_t capacity) {
    if (!out || !capacity) {
        return 0u;
    }
    size_t length = wui_tk_accessibility_node_text_length(node);
    if (offset >= length) {
        return 0u;
    }
    size_t count = length - offset;
    if (count > capacity) {
        count = capacity;
    }
    if (node_is_provider(node)) {
        size_t read = node->text->read(node->text->instance,
                                       node->text_offset + offset, out, count);
        return read < count ? read : count;
    }
    memcpy(out, node->value + offset, count);
    return count;
}

static size_t publish_slot(const wui_tk_accessibility_publish_set *set, uint64_t id) {
    size_t mask = set->index_capacity - 1u;
    size_t slot = (size_t)wui_tk_hash64_finish(id) & mask;
    while (set->index[slot] && set->ids[set->index[slot] - 1u] != id) {
        slot = (slot + 1u) & mask;
    }
    return slot;
}

bool wui_tk_accessibility_publish_set_has(
    const wui_tk_accessibility_publish_set *set,
    uint64_t id) {
    if (!set || !id || !set->index_capacity) {
        return false;
    }
    size_t entry = set->index[publish_slot(set, id)];
    return entry && set->ids[entry - 1u] == id;
}

static bool publish_reserve(wui_tk_accessibility_publish_set *set, size_t count) {
    if (count > set->index_capacity / 2u || !set->index_capacity) {
        size_t capacity = set->index_capacity ? set->index_capacity : 16u;
        while (count > capacity / 2u) {
            if (capacity > SIZE_MAX / 2u) {
                return false;
            }
            capacity *= 2u;
        }
        if (capacity > SIZE_MAX / sizeof(*set->index)) {
            return false;
        }
        size_t *index = (size_t *)calloc(capacity, sizeof(*index));
        if (!index) {
            return false;
        }
        free(set->index);
        set->index = index;
        set->index_capacity = capacity;
        for (size_t i = 0u; i < set->count; i++) {
            set->index[publish_slot(set, set->ids[i])] = i + 1u;
        }
    }
    if (count > set->capacity) {
        size_t capacity = set->capacity ? set->capacity : 8u;
        while (capacity < count) {
            if (capacity > SIZE_MAX / 2u) {
                return false;
            }
            capacity *= 2u;
        }
        if (capacity > SIZE_MAX / sizeof(*set->ids)) {
            return false;
        }
        uint64_t *ids = (uint64_t *)realloc(set->ids, capacity * sizeof(*ids));
        if (!ids) {
            return false;
        }
        set->ids = ids;
        set->capacity = capacity;
    }
    return true;
}

static bool publish_add(wui_tk_accessibility_publish_set *set, uint64_t id) {
    if (!id || wui_tk_accessibility_publish_set_has(set, id)) {
        return true;
    }
    if (!publish_reserve(set, set->count + 1u)) {
        return false;
    }
    set->ids[set->count++] = id;
    set->index[publish_slot(set, id)] = set->count;
    return true;
}

static bool same_text(const char *a, const char *b) {
    return a == b || (a && b && strcmp(a, b) == 0);
}

static bool node_changed(
    const wui_tk_accessibility_node *old,
    const wui_tk_accessibility_node *node) {
    return old->parent_id != node->parent_id || old->order != node->order ||
           old->role != node->role || old->states != node->states ||
           old->actions != node->actions ||
           !wui_tk_rect2i_eq(old->bounds, node->bounds) ||
           old->caret_offset != node->caret_offset ||
           old->selection_start != node->selection_start ||
           old->selection_end != node->selection_end ||
           old->text != node->text || old->text_offset != node->text_offset ||
           old->text_length != node->text_length ||
           old->text_direction != node->text_direction ||
           old->text_version != node->text_version ||
           old->child_count != node->child_count ||
           !same_text(old->name, node->name) ||
           !same_text(old->description, node->description) ||
           !same_text(old->value, node->value);
}

bool wui_tk_accessibility_publish_set_build(
    const wui_tk_accessibility_tree *previous,
    const wui_tk_accessibility_tree *next,
    wui_tk_accessibility_publish_set *set) {
    if (!next || !set) {
        return false;
    }
    set->count = 0u;
    if (set->index && set->index_capacity > 0u) {
        memset(set->index, 0, set->index_capacity * sizeof(*set->index));
    }
    bool full = !previous || !previous->count;
    for (size_t i = 0u; !full && i < previous->count; i++) {
        if (!wui_tk_accessibility_tree_find(next, previous->nodes[i].id)) {
            full = true;
        }
    }
    if (full) {
        for (size_t i = 0u; i < next->count; i++) {
            if (!publish_add(set, next->nodes[i].id)) {
                return false;
            }
        }
        return true;
    }
    for (size_t i = 0u; i < next->count; i++) {
        const wui_tk_accessibility_node *node = &next->nodes[i];
        const wui_tk_accessibility_node *old = wui_tk_accessibility_tree_find(previous, node->id);
        if (old && !node_changed(old, node)) {
            continue;
        }
        if (!publish_add(set, node->id) ||
            (node->parent_id && !publish_add(set, node->parent_id))) {
            return false;
        }
    }
    return true;
}

void wui_tk_accessibility_publish_set_destroy(wui_tk_accessibility_publish_set *set) {
    if (!set) {
        return;
    }
    free(set->ids);
    free(set->index);
    *set = (wui_tk_accessibility_publish_set){ 0 };
}

static bool widget_visible(const wui_tk_widget *widget) {
    for (const wui_tk_widget *w = widget; w; w = w->parent) {
        if (w->impl.destroyed || w->impl.hidden) {
            return false;
        }
    }
    return widget != NULL;
}

static const wui_tk_widget *modal_in_tree(const wui_tk_widget *widget) {
    if (!widget_visible(widget) || widget->impl.pointer_transparent ||
        wui_tk_widget_is_disabled(widget)) {
        return NULL;
    }
    for (const wui_tk_widget *child = widget->last_child; child; child = child->prev_sibling) {
        const wui_tk_widget *modal = modal_in_tree(child);
        if (modal) {
            return modal;
        }
    }
    return widget->impl.modal ? widget : NULL;
}

static bool widget_is_ancestor(const wui_tk_widget *ancestor, const wui_tk_widget *widget) {
    if (!ancestor || !widget) {
        return false;
    }
    for (const wui_tk_widget *cur = widget; cur; cur = cur->parent) {
        if (cur == ancestor) {
            return true;
        }
    }
    return false;
}

static bool widget_in_modal_scope(const wui_tk_widget *widget, const wui_tk_widget *modal) {
    return !modal || widget_is_ancestor(widget, modal) || widget_is_ancestor(modal, widget);
}

static bool build_widget(
    const wui_tk_widget *widget,
    uint64_t parent_id,
    uint32_t *parent_order,
    wui_tk_accessibility_tree *tree,
    wui_tk_accessibility_tree *previous,
    const wui_tk_widget *modal) {
    if (!widget_visible(widget) || !widget_in_modal_scope(widget, modal)) {
        return true;
    }
    const wui_tk_widget_ops *ops = widget->ops;
    size_t virtual_count = (ops && ops->accessibility_child_count)
        ? ops->accessibility_child_count(widget) : 0u;
    bool has_children = (widget->first_child != NULL) || (virtual_count != 0u);
    wui_tk_accessibility_node_spec spec = { 0 };
    spec.role = has_children ? WUI_TK_ACCESSIBILITY_ROLE_GROUP : WUI_TK_ACCESSIBILITY_ROLE_UNKNOWN;
    spec.bounds = widget->bounds;

    bool include = false;
    if (!widget->impl.accessibility_ignored) {
        include = (ops && ops->accessibility)
            ? ops->accessibility(widget, &spec)
            : (has_children || widget->impl.focusable || widget->impl.accessible_name != NULL);
    }
    if (widget->impl.accessible_name) {
        spec.name = widget->impl.accessible_name;
    }
    if (widget->impl.accessible_description) {
        spec.description = widget->impl.accessible_description;
    } else if (!spec.description && widget->impl.tooltip) {
        spec.description = widget->impl.tooltip;
    }
    if (widget->impl.accessibility_invalid) {
        spec.states |= WUI_TK_ACCESSIBILITY_STATE_INVALID;
    }
    if (wui_tk_widget_is_focusable(widget)) {
        spec.states |= WUI_TK_ACCESSIBILITY_STATE_FOCUSABLE;
        spec.actions |= WUI_TK_ACCESSIBILITY_ACTION_FOCUS;
    }
    if (wui_tk_widget_has_focus(widget)) {
        spec.states |= WUI_TK_ACCESSIBILITY_STATE_FOCUSED;
    }
    if (modal && !widget_is_ancestor(modal, widget)) {
        spec.states &= ~(WUI_TK_ACCESSIBILITY_STATE_FOCUSABLE | WUI_TK_ACCESSIBILITY_STATE_FOCUSED);
        spec.actions = 0u;
    }
    bool disabled = wui_tk_widget_is_disabled(widget);
    if (disabled) {
        spec.states |= WUI_TK_ACCESSIBILITY_STATE_DISABLED;
        spec.states &= ~(WUI_TK_ACCESSIBILITY_STATE_FOCUSABLE | WUI_TK_ACCESSIBILITY_STATE_FOCUSED);
        spec.actions = 0u;
    }

    uint64_t id = widget->impl.accessibility_id;
    if (!id) {
        include = false;
    }
    uint32_t local_order = 0u;
    uint32_t *child_order = include ? &local_order : parent_order;
    uint64_t child_parent = include ? id : parent_id;
    if (include) {
        if (*parent_order == UINT32_MAX) {
            return false;
        }
        spec.id = id;
        spec.parent_id = parent_id;
        spec.order = (*parent_order)++;
        if (!tree_add(tree, &spec, previous)) {
            return false;
        }
    }

    for (const wui_tk_widget *child = widget->first_child; child; child = child->next_sibling) {
        if (!build_widget(child, child_parent, child_order, tree, previous, modal)) {
            return false;
        }
    }

    if ((!modal || widget_is_ancestor(modal, widget)) && ops && ops->accessibility_child) {
        for (size_t i = 0u; i < virtual_count; i++) {
            wui_tk_accessibility_node_spec child = { 0 };
            if (!ops->accessibility_child(widget, i, &child)) {
                continue;
            }
            if (!child.id || *child_order == UINT32_MAX) {
                return false;
            }
            if (disabled) {
                child.states |= WUI_TK_ACCESSIBILITY_STATE_DISABLED;
                child.states &= ~(WUI_TK_ACCESSIBILITY_STATE_FOCUSABLE | WUI_TK_ACCESSIBILITY_STATE_FOCUSED);
                child.actions = 0u;
            }
            child.parent_id = child_parent;
            child.order = (*child_order)++;
            if (!tree_add(tree, &child, previous)) {
                return false;
            }
        }
    }
    return true;
}

bool wui_tk_accessibility_tree_build(
    const wui_tk_widget *root,
    wui_tk_accessibility_tree *tree) {
    if (!tree) {
        return false;
    }
    wui_tk_accessibility_tree previous = *tree;
    *tree = (wui_tk_accessibility_tree){ 0 };
    uint32_t root_order = 0u;
    const wui_tk_widget *modal = modal_in_tree(root);
    bool built = build_widget(root, 0u, &root_order, tree, &previous, modal);
    wui_tk_accessibility_tree_destroy(&previous);
    if (!built) {
        wui_tk_accessibility_tree_clear(tree);
    }
    return built;
}

static const wui_tk_widget *surface_modal(const wui_tk_surface *surface) {
    for (size_t i = wui_tk_surface_overlay_count(surface); i > 0u; i--) {
        const wui_tk_widget *modal = modal_in_tree(wui_tk_surface_overlay_at(surface, i - 1u));
        if (modal) {
            return modal;
        }
    }
    return modal_in_tree(wui_tk_surface_root(surface));
}

bool wui_tk_accessibility_tree_build_surface(
    const wui_tk_surface *surface,
    wui_tk_accessibility_tree *tree) {
    if (!tree) {
        return false;
    }
    wui_tk_accessibility_tree previous = *tree;
    *tree = (wui_tk_accessibility_tree){ 0 };
    const wui_tk_widget *modal = surface_modal(surface);
    uint32_t order = 0u;
    bool built = build_widget(wui_tk_surface_root(surface), 0u, &order, tree, &previous, modal);
    uint64_t parent = tree->count ? tree->nodes[0].id : 0u;
    for (size_t i = 0u; built && i < wui_tk_surface_overlay_count(surface); i++) {
        built = build_widget(wui_tk_surface_overlay_at(surface, i), parent, &order, tree, &previous, modal);
    }
    wui_tk_accessibility_tree_destroy(&previous);
    if (!built) {
        wui_tk_accessibility_tree_clear(tree);
    }
    return built;
}

static bool dispatch_widget_action(
    wui_tk_widget *widget,
    const wui_tk_accessibility_action_request *request,
    const wui_tk_widget *modal) {
    if (!widget_visible(widget) || !widget_in_modal_scope(widget, modal) ||
        wui_tk_widget_is_disabled(widget)) {
        return false;
    }
    const wui_tk_widget_ops *ops = widget->ops;
    bool inside_modal = !modal || widget_is_ancestor(modal, widget);
    if (inside_modal && !widget->impl.accessibility_ignored &&
        request->node_id == widget->impl.accessibility_id) {
        wui_tk_accessibility_node_spec spec = { 0 };
        bool described = ops && ops->accessibility && ops->accessibility(widget, &spec);
        if ((ops && ops->accessibility && !described) ||
            (spec.states & (WUI_TK_ACCESSIBILITY_STATE_DISABLED | WUI_TK_ACCESSIBILITY_STATE_HIDDEN)) != 0u) {
            return false;
        }
        if (request->action == WUI_TK_ACCESSIBILITY_ACTION_FOCUS && widget->impl.focusable) {
            wui_tk_widget_focus(widget);
            return true;
        }
        return described && (spec.actions & request->action) != 0u &&
               ops->accessibility_action &&
               ops->accessibility_action(widget, request->node_id, request);
    }

    size_t virtual_count = (ops && ops->accessibility_child_count)
        ? ops->accessibility_child_count(widget) : 0u;
    if (inside_modal && ops && ops->accessibility_child && ops->accessibility_action) {
        for (size_t i = 0u; i < virtual_count; i++) {
            wui_tk_accessibility_node_spec child = { 0 };
            if (ops->accessibility_child(widget, i, &child) && child.id == request->node_id) {
                return (child.states & (WUI_TK_ACCESSIBILITY_STATE_DISABLED | WUI_TK_ACCESSIBILITY_STATE_HIDDEN)) == 0u &&
                       (child.actions & request->action) != 0u &&
                       ops->accessibility_action(widget, request->node_id, request);
            }
        }
    }

    for (wui_tk_widget *child = widget->first_child; child; child = child->next_sibling) {
        if (dispatch_widget_action(child, request, modal)) {
            return true;
        }
    }
    return false;
}

bool wui_tk_accessibility_dispatch_action(
    wui_tk_widget *root,
    const wui_tk_accessibility_action_request *request) {
    if (!root || !request || !request->node_id || !request->action ||
        ((unsigned)request->action & ((unsigned)request->action - 1u)) != 0u) {
        return false;
    }
    const wui_tk_widget *modal = modal_in_tree(root);
    return dispatch_widget_action(root, request, modal);
}

bool wui_tk_accessibility_dispatch_surface_action(
    wui_tk_surface *surface,
    const wui_tk_accessibility_action_request *request) {
    if (!surface || !request || !request->node_id || !request->action ||
        ((unsigned)request->action & ((unsigned)request->action - 1u)) != 0u) {
        return false;
    }
    const wui_tk_widget *modal = surface_modal(surface);
    if (dispatch_widget_action(wui_tk_surface_root(surface), request, modal)) {
        return true;
    }
    for (size_t i = 0u; i < wui_tk_surface_overlay_count(surface); i++) {
        if (dispatch_widget_action(wui_tk_surface_overlay_at(surface, i), request, modal)) {
            return true;
        }
    }
    return false;
}

bool wui_tk_accessibility_provider_attach(
    wui_tk_accessibility_provider *provider,
    const wui_tk_accessibility_provider_ops *ops,
    void *native_handle,
    wui_tk_accessibility_action_sink_fn action_sink,
    void *action_userdata) {
    if (!provider || provider->ops || provider->instance || !ops ||
        !ops->attach || !ops->publish_snapshot || !ops->detach) {
        return false;
    }
    void *instance = ops->attach(native_handle, action_sink, action_userdata);
    if (!instance) {
        return false;
    }
    provider->ops = ops;
    provider->instance = instance;
    return true;
}

bool wui_tk_accessibility_provider_publish_snapshot(
    const wui_tk_accessibility_provider *provider,
    const wui_tk_accessibility_tree *snapshot) {
    if (!provider || !provider->ops || !provider->ops->publish_snapshot || !snapshot) {
        return false;
    }
    return provider->ops->publish_snapshot(provider->instance, snapshot);
}

bool wui_tk_accessibility_provider_is_active(const wui_tk_accessibility_provider *provider) {
    if (!provider || !provider->ops || !provider->instance) {
        return false;
    }
    if (provider->ops->is_active) {
        return provider->ops->is_active(provider->instance);
    }
    return true;
}

void wui_tk_accessibility_provider_detach(wui_tk_accessibility_provider *provider) {
    if (!provider) {
        return;
    }
    if (provider->ops && provider->ops->detach) {
        provider->ops->detach(provider->instance);
    }
    *provider = (wui_tk_accessibility_provider){ 0 };
}
