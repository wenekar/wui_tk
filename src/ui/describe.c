/* Declarative node descriptor validation, 3-phase view reconciliation, and inspection. */

#include "ui_internal.h"

#include "wui_tk/platform.h"
#include "wui_tk/widgets.h"

#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UI_VIEW_MAX_DEPTH 128

static void log_out_of_memory(void);

struct place_log;

typedef struct wui_tk_slice_node {
    wui_tk_widget widget;
    wui_tk_node_slice_props props;
    wui_tk_slice owned_slice;
} wui_tk_slice_node;

static wui_tk_vec2i slice_node_measure(
    const struct wui_tk_widget *widget,
    wui_tk_constraints constraints) {
    const wui_tk_slice_node *node = WUI_TK_CONTAINER_OF(widget, wui_tk_slice_node, widget);
    wui_tk_vec2f sz = node->props.natural_size;
    if (node->props.measure) {
        float aw = (constraints.max.x >= INT32_MAX) ? 1e6f : (float)constraints.max.x;
        float ah = (constraints.max.y >= INT32_MAX) ? 1e6f : (float)constraints.max.y;
        sz = node->props.measure(wui_tk_vec2f_make(aw, ah), node->props.userdata);
    }
    int32_t w = (isfinite(sz.x) && sz.x > 0.0f) ? (int32_t)ceilf(sz.x) : 0;
    int32_t h = (isfinite(sz.y) && sz.y > 0.0f) ? (int32_t)ceilf(sz.y) : 0;
    return wui_tk_constraints_clamp(constraints, wui_tk_vec2i_make(w, h));
}

static void slice_node_paint(const struct wui_tk_widget *widget, wui_tk_paint_context *paint) {
    wui_tk_slice_node *node = WUI_TK_CONTAINER_OF((wui_tk_widget *)widget, wui_tk_slice_node, widget);
    if (!paint || !paint->scene) {
        return;
    }
    wui_tk_rect2f bounds_f = wui_tk_rect2f_make(
        0.0f, 0.0f, (float)paint->size.x, (float)paint->size.y);
    if (node->props.paint) {
        wui_tk_slice *target = node->props.slice ? node->props.slice : &node->owned_slice;
        if (wui_tk_slice_reset(target, bounds_f) == WUI_TK_OK) {
            node->props.paint(target, bounds_f, node->props.userdata);
            (void)wui_tk_slice_commit(paint->scene, target);
        }
    } else if (node->props.slice) {
        (void)wui_tk_slice_commit(paint->scene, node->props.slice);
    }
}

static void slice_node_destroy(struct wui_tk_widget *widget) {
    wui_tk_slice_node *node = WUI_TK_CONTAINER_OF(widget, wui_tk_slice_node, widget);
    wui_tk_slice_destroy(&node->owned_slice);
}

static const wui_tk_widget_ops SLICE_NODE_OPS = {
    .name = "slice",
    .measure = slice_node_measure,
    .paint = slice_node_paint,
    .destroy = slice_node_destroy,
};

typedef struct wui_tk_menu_node {
    wui_tk_menu menu;
    wui_tk_menu_layer layer;
} wui_tk_menu_node;

typedef struct wui_tk_view_node {
    const wui_tk_node_desc *desc;
    uint32_t parent;
    char *key;
    char *class_name;
    char *id_name;
    char *tag_name;
    void *storage;
    wui_tk_widget *widget;
    wui_tk_node_bindings bind;
    wui_tk_widget **bind_widget;
    void (*caller_observer)(wui_tk_widget *widget, void *userdata);
    void *caller_observer_userdata;
    uint32_t kind;
    /* Records that a descriptor applied the tooltip of a WUI_TK_NODE_WIDGET node. An update
       that drops the descriptor tooltip removes the tooltip only when this flag is set, so a
       tooltip that the application set on the supplied widget survives. */
    bool tooltip_applied;
} wui_tk_view_node;

struct wui_tk_view {
    wui_tk_view_node *nodes;
    size_t count;
    size_t capacity;
    wui_tk_widget *root;
    bool committed;
    bool destroying;
    bool updating;
    bool destroy_pending;
    wui_tk_view_node *pending;
    size_t pending_count;
    struct place_log *pending_log;
};

typedef struct validate_context {
    struct wui_tk_view *view;
    const struct wui_tk_view *mounted;
    wui_tk_view_error error;
    const wui_tk_node_desc *failed_node;
    const char *detail;
    const wui_tk_node_desc *path[UI_VIEW_MAX_DEPTH];
} validate_context;

static char *copy_cstr(const char *text) {
    if (!text) {
        return NULL;
    }
    size_t len = strlen(text);
    char *copy = (char *)malloc(len + 1u);
    if (copy) {
        memcpy(copy, text, len + 1u);
    }
    return copy;
}

static char *copy_str_n(wui_tk_str s) {
    if (!s.data || s.len == 0u) {
        return NULL;
    }
    if (s.len == SIZE_MAX) {
        return NULL;
    }
    char *copy = (char *)malloc(s.len + 1u);
    if (copy) {
        memcpy(copy, s.data, s.len);
        copy[s.len] = '\0';
    }
    return copy;
}

static const char *str_to_cstr(wui_tk_str s, char stack[256], char **heap) {
    *heap = NULL;
    if (!s.data) {
        return NULL;
    }
    if (s.len == 0u) {
        return "";
    }
    if (s.len < 256u) {
        memcpy(stack, s.data, s.len);
        stack[s.len] = '\0';
        return stack;
    }
    *heap = (char *)malloc(s.len + 1u);
    if (!*heap) {
        return NULL;
    }
    memcpy(*heap, s.data, s.len);
    (*heap)[s.len] = '\0';
    return *heap;
}

enum node_flag {
    NODE_SUPPORTED = 1u << 0,
    NODE_CONTAINER = 1u << 1,
    NODE_CHILDREN = 1u << 2
};

typedef struct node_kind_info {
    const char *class_name;
    const char *tag_name;
    size_t storage_size;
    unsigned flags;
} node_kind_info;

#define NODE_KIND(cls, tag, type, extra) \
    { .class_name = (cls), .tag_name = (tag), .storage_size = sizeof(type), \
      .flags = NODE_SUPPORTED | (extra) }

static const node_kind_info NODE_KINDS[] = {
    [WUI_TK_NODE_ROW]        = NODE_KIND(NULL, "box", wui_tk_box, NODE_CONTAINER | NODE_CHILDREN),
    [WUI_TK_NODE_COLUMN]     = NODE_KIND(NULL, "box", wui_tk_box, NODE_CONTAINER | NODE_CHILDREN),
    [WUI_TK_NODE_STACK]      = NODE_KIND(NULL, "box", wui_tk_box, NODE_CONTAINER | NODE_CHILDREN),
    [WUI_TK_NODE_LABEL]      = NODE_KIND("label", "label", wui_tk_label, 0),
    [WUI_TK_NODE_BUTTON]     = NODE_KIND("button", "button", wui_tk_button, 0),
    [WUI_TK_NODE_CHECKBOX]   = NODE_KIND("checkbox", "checkbox", wui_tk_toggle, 0),
    [WUI_TK_NODE_INPUT]      = NODE_KIND("text-input", "input", wui_tk_input, 0),
    [WUI_TK_NODE_DROPDOWN]   = NODE_KIND("dropdown", "dropdown", wui_tk_dropdown, 0),
    [WUI_TK_NODE_SCROLLVIEW] = NODE_KIND("scrollview", "scrollview", wui_tk_scrollview, NODE_CHILDREN),
    [WUI_TK_NODE_SLICE]      = NODE_KIND("slice", "slice", wui_tk_slice_node, 0),
    [WUI_TK_NODE_WIDGET]     = { .flags = NODE_SUPPORTED | NODE_CHILDREN },
    [WUI_TK_NODE_LIST]       = NODE_KIND("menu-list", NULL, wui_tk_list, 0),
    [WUI_TK_NODE_MENU]       = NODE_KIND("menu", "menu", wui_tk_menu_node, 0),
    [WUI_TK_NODE_RADIO]      = NODE_KIND("radio", "radio", wui_tk_toggle, 0),
    [WUI_TK_NODE_SWITCH]     = NODE_KIND("switch", "switch", wui_tk_toggle, 0),
    [WUI_TK_NODE_SLIDER]     = NODE_KIND("slider", "slider", wui_tk_slider, 0),
    [WUI_TK_NODE_PROGRESS]   = NODE_KIND("progress", "progress", wui_tk_progress, 0),
    [WUI_TK_NODE_SPINNER]    = NODE_KIND("spinner", "spinner", wui_tk_spinner, 0),
    [WUI_TK_NODE_ICON]       = NODE_KIND("icon", "icon", wui_tk_icon, 0),
    [WUI_TK_NODE_TABBAR]     = NODE_KIND("tabbar", "tabbar", wui_tk_tabbar, 0),
    [WUI_TK_NODE_PALETTE]    = NODE_KIND("palette", "palette", wui_tk_cmd_palette, 0)
};

#undef NODE_KIND

static const node_kind_info *get_node_kind_info(uint32_t kind) {
    size_t index = (size_t)kind;
    if (index >= sizeof(NODE_KINDS) / sizeof(*NODE_KINDS) ||
        (NODE_KINDS[index].flags & NODE_SUPPORTED) == 0u) {
        return NULL;
    }
    return &NODE_KINDS[index];
}

static bool node_has_flag(uint32_t kind, unsigned flag) {
    const node_kind_info *info = get_node_kind_info(kind);
    return info && (info->flags & flag) != 0u;
}

static bool node_is_container(uint32_t kind) {
    return node_has_flag(kind, NODE_CONTAINER);
}

static bool node_is_toggle(uint32_t kind) {
    return kind == WUI_TK_NODE_CHECKBOX ||
           kind == WUI_TK_NODE_RADIO ||
           kind == WUI_TK_NODE_SWITCH;
}

static bool node_has_children(uint32_t kind) {
    return node_has_flag(kind, NODE_CHILDREN);
}

static bool node_kind_valid(uint32_t kind) {
    return get_node_kind_info(kind) != NULL;
}

static bool view_holds_widget(const struct wui_tk_view *view, const wui_tk_widget *widget) {
    for (size_t i = 0u; view && i < view->count; i++) {
        if (view->nodes[i].kind == WUI_TK_NODE_WIDGET &&
            view->nodes[i].widget == widget) {
            return true;
        }
    }
    return false;
}

static bool node_props_valid(
    const wui_tk_node_desc *desc,
    const struct wui_tk_view *mounted,
    wui_tk_view_error *error,
    const char **detail) {
    if ((desc->bind.box && !node_is_container(desc->kind)) ||
        (desc->bind.label && desc->kind != WUI_TK_NODE_LABEL) ||
        (desc->bind.button && desc->kind != WUI_TK_NODE_BUTTON) ||
        (desc->bind.input && desc->kind != WUI_TK_NODE_INPUT) ||
        (desc->bind.dropdown && desc->kind != WUI_TK_NODE_DROPDOWN) ||
        (desc->bind.scrollview && desc->kind != WUI_TK_NODE_SCROLLVIEW) ||
        (desc->bind.list && desc->kind != WUI_TK_NODE_LIST) ||
        (desc->bind.menu && desc->kind != WUI_TK_NODE_MENU) ||
        (desc->bind.toggle && !node_is_toggle(desc->kind)) ||
        (desc->bind.slider && desc->kind != WUI_TK_NODE_SLIDER) ||
        (desc->bind.progress && desc->kind != WUI_TK_NODE_PROGRESS) ||
        (desc->bind.spinner && desc->kind != WUI_TK_NODE_SPINNER) ||
        (desc->bind.icon && desc->kind != WUI_TK_NODE_ICON) ||
        (desc->bind.tabbar && desc->kind != WUI_TK_NODE_TABBAR) ||
        (desc->bind.palette && desc->kind != WUI_TK_NODE_PALETTE)) {
        *error = WUI_TK_VIEW_ERR_INVALID_ARG;
        *detail = "Binding does not match the node kind";
        return false;
    }

    switch (desc->kind) {
    case WUI_TK_NODE_ROW:
    case WUI_TK_NODE_COLUMN:
    case WUI_TK_NODE_STACK:
        return true;
    case WUI_TK_NODE_LABEL:
        if (desc->props.label.wrap > WUI_TK_LABEL_ELLIPSIS ||
            desc->props.label.align > WUI_TK_LABEL_RIGHT) {
            *error = WUI_TK_VIEW_ERR_INVALID_ARG;
            *detail = "Invalid label wrap or alignment";
            return false;
        }
        return true;
    case WUI_TK_NODE_BUTTON:
    case WUI_TK_NODE_CHECKBOX:
    case WUI_TK_NODE_RADIO:
    case WUI_TK_NODE_SWITCH:
    case WUI_TK_NODE_INPUT:
    case WUI_TK_NODE_SLICE:
    case WUI_TK_NODE_SLIDER:
    case WUI_TK_NODE_PROGRESS:
    case WUI_TK_NODE_SPINNER:
    case WUI_TK_NODE_ICON:
    case WUI_TK_NODE_TABBAR:
    case WUI_TK_NODE_PALETTE:
        return true;
    case WUI_TK_NODE_DROPDOWN:
        if (desc->props.dropdown.item_count > (size_t)INT_MAX ||
            (desc->props.dropdown.item_count > 0u && !desc->props.dropdown.items)) {
            *error = WUI_TK_VIEW_ERR_INVALID_ARG;
            *detail = "Invalid dropdown items or count";
            return false;
        }
        return true;
    case WUI_TK_NODE_SCROLLVIEW:
        if (desc->props.scrollview.scroll_step < 0) {
            *error = WUI_TK_VIEW_ERR_INVALID_ARG;
            *detail = "Scroll step cannot be negative";
            return false;
        }
        return true;
    case WUI_TK_NODE_LIST:
        if (desc->props.list.count < 0 ||
            (desc->props.list.count > 0 && !desc->props.list.items)) {
            *error = WUI_TK_VIEW_ERR_INVALID_ARG;
            *detail = "Invalid list items or count";
            return false;
        }
        return true;
    case WUI_TK_NODE_MENU:
        if (desc->props.menu.count < 0 ||
            (desc->props.menu.count > 0 && !desc->props.menu.items)) {
            *error = WUI_TK_VIEW_ERR_INVALID_ARG;
            *detail = "Invalid menu items or count";
            return false;
        }
        return true;
    case WUI_TK_NODE_WIDGET:
        if (!desc->props.widget ||
            !wui_tk_widget_accessibility_id(desc->props.widget) ||
            desc->props.widget->impl.destroyed ||
            ((desc->props.widget->parent ||
              wui_tk_widget_surface(desc->props.widget)) &&
             !view_holds_widget(mounted, desc->props.widget))) {
            *error = WUI_TK_VIEW_ERR_INVALID_ARG;
            *detail = "Widget must be initialized and detached";
            return false;
        }
        return true;
    default:
        break;
    }

    *error = WUI_TK_VIEW_ERR_INVALID_KIND;
    *detail = "Node kind is not supported";
    return false;
}

static bool append_node(
    struct wui_tk_view *view,
    const wui_tk_node_desc *desc,
    uint32_t parent,
    uint32_t *index) {
    if (view->count >= UINT32_MAX) {
        return false;
    }
    if (view->count == view->capacity) {
        size_t capacity = view->capacity ? view->capacity * 2u : 16u;
        if (capacity < view->capacity ||
            capacity > SIZE_MAX / sizeof(*view->nodes)) {
            return false;
        }
        wui_tk_view_node *nodes = (wui_tk_view_node *)realloc(
            view->nodes, capacity * sizeof(*nodes));
        if (!nodes) {
            return false;
        }
        view->nodes = nodes;
        view->capacity = capacity;
    }
    *index = (uint32_t)view->count++;
    view->nodes[*index] = (wui_tk_view_node){
        .desc = desc,
        .parent = parent,
        .kind = desc->kind
    };
    return true;
}

static bool validate_node(
    validate_context *context,
    const wui_tk_node_desc *desc,
    uint32_t parent,
    size_t depth) {
    context->failed_node = desc;
    if (!desc) {
        context->error = WUI_TK_VIEW_ERR_INVALID_ARG;
        context->detail = "Descriptor is NULL";
        return false;
    }
    if (depth >= UI_VIEW_MAX_DEPTH) {
        context->error = WUI_TK_VIEW_ERR_INVALID_CHILDREN;
        context->detail = "Descriptor tree is too deep";
        return false;
    }
    for (size_t i = 0u; i < depth; i++) {
        if (context->path[i] == desc) {
            context->error = WUI_TK_VIEW_ERR_INVALID_CHILDREN;
            context->detail = "Descriptor tree contains a cycle";
            return false;
        }
    }
    if (!node_kind_valid(desc->kind)) {
        context->error = WUI_TK_VIEW_ERR_INVALID_KIND;
        context->detail = "Node kind is not supported";
        return false;
    }
    if (desc->child_count > 0u && !desc->children) {
        context->error = WUI_TK_VIEW_ERR_INVALID_CHILDREN;
        context->detail = "Child count is set but children is NULL";
        return false;
    }
    if (!node_has_children(desc->kind) && desc->child_count > 0u) {
        context->error = WUI_TK_VIEW_ERR_INVALID_CHILDREN;
        context->detail = "Node kind does not accept children";
        return false;
    }
    if (desc->kind == WUI_TK_NODE_SCROLLVIEW && desc->child_count > 1u) {
        context->error = WUI_TK_VIEW_ERR_INVALID_CHILDREN;
        context->detail = "Scrollview accepts at most one child";
        return false;
    }
    if (!node_props_valid(desc, context->mounted, &context->error, &context->detail)) {
        return false;
    }

    if (desc->key.data && desc->key.len > 0u) {
        for (size_t i = 0u; i < context->view->count; i++) {
            wui_tk_str key = context->view->nodes[i].desc->key;
            if (key.data && key.len > 0u && wui_tk_str_eq(key, desc->key)) {
                context->error = WUI_TK_VIEW_ERR_DUPLICATE_KEY;
                context->detail = "Node key occurs more than once";
                return false;
            }
        }
    }

    if (desc->kind == WUI_TK_NODE_WIDGET) {
        for (size_t i = 0u; i < context->view->count; i++) {
            const wui_tk_node_desc *other = context->view->nodes[i].desc;
            if (other->kind == WUI_TK_NODE_WIDGET &&
                other->props.widget == desc->props.widget) {
                context->error = WUI_TK_VIEW_ERR_INVALID_ARG;
                context->detail = "Widget occurs more than once";
                return false;
            }
        }
    }

    uint32_t index = 0u;
    if (!append_node(context->view, desc, parent, &index)) {
        context->error = WUI_TK_VIEW_ERR_OUT_OF_MEMORY;
        context->detail = "Cannot allocate descriptor list";
        return false;
    }

    context->path[depth] = desc;
    for (size_t i = 0u; i < desc->child_count; i++) {
        if (!validate_node(context, &desc->children[i], index, depth + 1u)) {
            return false;
        }
    }
    return true;
}

static wui_tk_view_node *plan_nodes(
    const struct wui_tk_view *mounted,
    const wui_tk_node_desc *root,
    size_t *count,
    wui_tk_view_diagnostic *diagnostic) {
    struct wui_tk_view plan = {0};
    validate_context context = { .view = &plan, .mounted = mounted };
    if (!validate_node(&context, root, UINT32_MAX, 0u)) {
        if (diagnostic) {
            diagnostic->error = (uint32_t)context.error;
            diagnostic->node = context.failed_node;
            diagnostic->detail = context.detail ? wui_tk_cstr(context.detail) : wui_tk_str_from(NULL, 0u);
        }
        free(plan.nodes);
        return NULL;
    }
    *count = plan.count;
    return plan.nodes;
}

static wui_tk_view_node *find_node(struct wui_tk_view *view, const char *key) {
    if (!view || !key) {
        return NULL;
    }
    for (size_t i = 0u; i < view->count; i++) {
        if (view->nodes[i].key && strcmp(view->nodes[i].key, key) == 0) {
            return &view->nodes[i];
        }
    }
    return NULL;
}

static const char *default_class(uint32_t kind) {
    const node_kind_info *info = get_node_kind_info(kind);
    return info ? info->class_name : NULL;
}

static const char *default_tag(uint32_t kind) {
    const node_kind_info *info = get_node_kind_info(kind);
    return info ? info->tag_name : NULL;
}

static void free_node_strings(wui_tk_view_node *node) {
    free(node->key);
    free(node->class_name);
    free(node->id_name);
    free(node->tag_name);
    node->key = NULL;
    node->class_name = NULL;
    node->id_name = NULL;
    node->tag_name = NULL;
}

static void free_node(wui_tk_view_node *node) {
    free_node_strings(node);
    if (node->kind == WUI_TK_NODE_MENU && node->storage) {
        wui_tk_menu_destroy(&((wui_tk_menu_node *)node->storage)->menu);
    }
    free(node->storage);
    node->storage = NULL;
}

static bool copy_node_strings(wui_tk_view_node *node) {
    const wui_tk_node_desc *desc = node->desc;
    const char *def_class = default_class(desc->kind);
    const char *def_tag = default_tag(desc->kind);
    if (desc->kind == WUI_TK_NODE_WIDGET && desc->class_name.data && desc->class_name.len) {
        def_class = desc->props.widget->impl.builtin_class;
    }

    node->key = copy_str_n(desc->key);
    wui_tk_status classes = wui_tk_widget_copy_classes(def_class, desc->class_name, &node->class_name);
    node->id_name = copy_str_n(desc->id_name);
    node->tag_name = (desc->tag_name.data && desc->tag_name.len > 0u)
        ? copy_str_n(desc->tag_name)
        : copy_cstr(def_tag);

    bool need_key = (desc->key.data && desc->key.len > 0u);
    bool need_id = (desc->id_name.data && desc->id_name.len > 0u);
    bool need_tag = ((desc->tag_name.data && desc->tag_name.len > 0u) || def_tag);

    return classes == WUI_TK_OK && (!need_key || node->key) &&
           (!need_id || node->id_name) &&
           (!need_tag || node->tag_name);
}

static size_t widget_size(uint32_t kind) {
    const node_kind_info *info = get_node_kind_info(kind);
    return info ? info->storage_size : 0u;
}

static bool node_create(wui_tk_view_node *node, wui_tk_view_error *error) {
    uint32_t kind = node->kind;
    if (kind == WUI_TK_NODE_WIDGET) {
        node->widget = node->desc->props.widget;
        return true;
    }
    node->storage = calloc(1u, widget_size(kind));
    if (!node->storage) {
        *error = WUI_TK_VIEW_ERR_OUT_OF_MEMORY;
        return false;
    }
    switch (kind) {
    case WUI_TK_NODE_ROW:
    case WUI_TK_NODE_COLUMN:
    case WUI_TK_NODE_STACK: {
        wui_tk_box *box = (wui_tk_box *)node->storage;
        wui_tk_box_init(box);
        node->widget = &box->widget;
        wui_tk_box_set_direction(box, kind == WUI_TK_NODE_COLUMN ? WUI_TK_BOX_COLUMN
                                    : kind == WUI_TK_NODE_STACK  ? WUI_TK_BOX_STACK
                                                                 : WUI_TK_BOX_ROW);
        break;
    }
    case WUI_TK_NODE_LABEL: {
        wui_tk_label *label = (wui_tk_label *)node->storage;
        wui_tk_label_init(label);
        node->widget = &label->widget;
        break;
    }
    case WUI_TK_NODE_BUTTON: {
        wui_tk_button *button = (wui_tk_button *)node->storage;
        wui_tk_button_init(button);
        node->widget = &button->widget;
        break;
    }
    case WUI_TK_NODE_CHECKBOX: {
        wui_tk_toggle *toggle = (wui_tk_toggle *)node->storage;
        wui_tk_checkbox_init(toggle);
        node->widget = &toggle->widget;
        break;
    }
    case WUI_TK_NODE_RADIO: {
        wui_tk_toggle *toggle = (wui_tk_toggle *)node->storage;
        wui_tk_radio_init(toggle);
        node->widget = &toggle->widget;
        break;
    }
    case WUI_TK_NODE_SWITCH: {
        wui_tk_toggle *toggle = (wui_tk_toggle *)node->storage;
        wui_tk_switch_init(toggle);
        node->widget = &toggle->widget;
        break;
    }
    case WUI_TK_NODE_INPUT: {
        wui_tk_input *input = (wui_tk_input *)node->storage;
        wui_tk_input_init(input);
        node->widget = &input->widget;
        break;
    }
    case WUI_TK_NODE_DROPDOWN: {
        wui_tk_dropdown *dropdown = (wui_tk_dropdown *)node->storage;
        node->widget = &dropdown->widget;
        if (!wui_tk_dropdown_init(dropdown)) {
            *error = WUI_TK_VIEW_ERR_OUT_OF_MEMORY;
            return false;
        }
        break;
    }
    case WUI_TK_NODE_SCROLLVIEW: {
        wui_tk_scrollview *scrollview = (wui_tk_scrollview *)node->storage;
        wui_tk_scrollview_init(scrollview);
        node->widget = &scrollview->widget;
        break;
    }
    case WUI_TK_NODE_SLICE: {
        wui_tk_slice_node *slice = (wui_tk_slice_node *)node->storage;
        wui_tk_widget_init(&slice->widget, &SLICE_NODE_OPS, slice);
        node->widget = &slice->widget;
        break;
    }
    case WUI_TK_NODE_LIST: {
        wui_tk_list *list = (wui_tk_list *)node->storage;
        wui_tk_list_init(list);
        node->widget = &list->widget;
        break;
    }
    case WUI_TK_NODE_MENU: {
        wui_tk_menu_node *menu = (wui_tk_menu_node *)node->storage;
        wui_tk_menu_init(&menu->menu);
        wui_tk_menu_layer_init(&menu->layer, &menu->menu);
        node->widget = &menu->layer.widget;
        break;
    }
    case WUI_TK_NODE_SLIDER: {
        wui_tk_slider *slider = (wui_tk_slider *)node->storage;
        wui_tk_slider_init(slider);
        node->widget = &slider->widget;
        break;
    }
    case WUI_TK_NODE_PROGRESS: {
        wui_tk_progress *progress = (wui_tk_progress *)node->storage;
        wui_tk_progress_init(progress);
        node->widget = &progress->widget;
        break;
    }
    case WUI_TK_NODE_SPINNER: {
        wui_tk_spinner *spinner = (wui_tk_spinner *)node->storage;
        wui_tk_spinner_init(spinner);
        node->widget = &spinner->widget;
        break;
    }
    case WUI_TK_NODE_ICON: {
        wui_tk_icon *icon = (wui_tk_icon *)node->storage;
        wui_tk_icon_init(icon);
        node->widget = &icon->widget;
        break;
    }
    case WUI_TK_NODE_TABBAR: {
        wui_tk_tabbar *tb = (wui_tk_tabbar *)node->storage;
        wui_tk_tabbar_init(tb);
        node->widget = &tb->widget;
        break;
    }
    case WUI_TK_NODE_PALETTE: {
        wui_tk_cmd_palette *pal = (wui_tk_cmd_palette *)node->storage;
        node->widget = &pal->widget;
        if (!wui_tk_cmd_palette_init(pal)) {
            *error = WUI_TK_VIEW_ERR_OUT_OF_MEMORY;
            return false;
        }
        break;
    }
    default:
        break;
    }
    return true;
}

static bool set_list_props(
    wui_tk_list *list,
    const wui_tk_view_node *node,
    wui_tk_view_error *error) {
    const wui_tk_node_desc *desc = node->desc;
    wui_tk_list_set_wrap_navigation(list, desc->props.list.wrap_navigation);
    if (wui_tk_list_set_items(list, desc->props.list.items, desc->props.list.count) != WUI_TK_OK) {
        *error = WUI_TK_VIEW_ERR_OUT_OF_MEMORY;
        return false;
    }
    if (desc->props.list.selected >= 0) {
        wui_tk_list_select(list, desc->props.list.selected);
    }
    return true;
}

static bool set_menu_props(
    wui_tk_menu_node *menu,
    const wui_tk_node_desc *desc,
    wui_tk_view_error *error) {
    bool same_submenus =
        menu->menu.state.submenu == desc->props.menu.on_submenu &&
        menu->menu.state.submenu_userdata == desc->props.menu.submenu_userdata;
    wui_tk_menu_set_action_handler(&menu->menu, desc->on_action, desc->action_userdata);
    wui_tk_menu_set_submenu_provider(
        &menu->menu, desc->props.menu.on_submenu, desc->props.menu.submenu_userdata);
    wui_tk_menu_set_hover_delay(&menu->menu, desc->props.menu.hover_delay_ms);
    wui_tk_menu_layer_set_origin(&menu->layer, desc->props.menu.pos);
    if (wui_tk_menu_is_open(&menu->menu) &&
        wui_tk_list_has_items(
            &menu->menu.levels[0].list, desc->props.menu.items, desc->props.menu.count)) {
        if (!same_submenus) {
            wui_tk_menu_close_submenus(&menu->menu);
        }
        return true;
    }
    if (desc->props.menu.count == 0) {
        wui_tk_menu_close(&menu->menu);
        return true;
    }
    if (!wui_tk_menu_open(&menu->menu, desc->props.menu.items, desc->props.menu.count)) {
        *error = WUI_TK_VIEW_ERR_INIT_FAILED;
        return false;
    }
    return true;
}

static bool node_set_props(wui_tk_view_node *node, wui_tk_view_error *error) {
    const wui_tk_node_desc *desc = node->desc;
    if (node->kind != WUI_TK_NODE_WIDGET) {
        wui_tk_widget_borrow_style_identity(
            node->widget, node->class_name, node->id_name, node->tag_name);
    }
    wui_tk_widget_set_debug_key(node->widget, node->key);
    wui_tk_widget_set_action_handler(node->widget, desc->on_action, desc->action_userdata);
    wui_tk_widget_set_event_handler(node->widget, desc->on_event, desc->event_userdata);
    bool has_tooltip = desc->tooltip.data && desc->tooltip.len > 0u;
    if ((node->kind != WUI_TK_NODE_WIDGET || has_tooltip || node->tooltip_applied) &&
        wui_tk_widget_set_tooltip_str(node->widget, desc->tooltip) != WUI_TK_OK) {
        *error = WUI_TK_VIEW_ERR_OUT_OF_MEMORY;
        return false;
    }
    node->tooltip_applied = node->kind == WUI_TK_NODE_WIDGET && has_tooltip;

    switch (node->kind) {
    case WUI_TK_NODE_ROW:
    case WUI_TK_NODE_COLUMN:
    case WUI_TK_NODE_STACK:
    case WUI_TK_NODE_TABBAR:
    case WUI_TK_NODE_PALETTE:
        return true;

    case WUI_TK_NODE_LABEL: {
        wui_tk_label *label = (wui_tk_label *)node->storage;
        char tbuf[256], lbuf[256];
        char *theap = NULL, *lheap = NULL;
        const char *text = str_to_cstr(desc->props.label.text, tbuf, &theap);
        const char *link = str_to_cstr(desc->props.label.link, lbuf, &lheap);
        bool failed_alloc = (desc->props.label.text.data && !text) ||
                            (desc->props.label.link.data && !link);
        bool ok = !failed_alloc &&
                  wui_tk_label_set_text(label, text) == WUI_TK_OK &&
                  (!link || wui_tk_label_set_link(label, link) == WUI_TK_OK);
        free(theap);
        free(lheap);
        if (!ok) {
            *error = WUI_TK_VIEW_ERR_INIT_FAILED;
            return false;
        }
        wui_tk_label_set_wrap(label, (wui_tk_label_wrap)desc->props.label.wrap);
        wui_tk_label_set_align(label, (wui_tk_label_align)desc->props.label.align);
        wui_tk_label_set_selectable(label, desc->props.label.selectable != 0u);
        wui_tk_label_set_disabled(label, desc->props.label.disabled != 0u);
        wui_tk_label_set_action_id(label, desc->action_id);
        return true;
    }

    case WUI_TK_NODE_BUTTON: {
        wui_tk_button *button = (wui_tk_button *)node->storage;
        char tbuf[256];
        char *theap = NULL;
        const char *text = str_to_cstr(desc->props.button.text, tbuf, &theap);
        bool ok = !(desc->props.button.text.data && !text) &&
                  wui_tk_button_set_text(button, text) == WUI_TK_OK;
        free(theap);
        if (!ok) {
            *error = WUI_TK_VIEW_ERR_INIT_FAILED;
            return false;
        }
        wui_tk_button_set_disabled(button, desc->props.button.disabled != 0u);
        wui_tk_button_set_action_id(button, desc->action_id);
        return true;
    }

    case WUI_TK_NODE_CHECKBOX:
    case WUI_TK_NODE_RADIO:
    case WUI_TK_NODE_SWITCH: {
        wui_tk_toggle *toggle = (wui_tk_toggle *)node->storage;
        char tbuf[256];
        char *theap = NULL;
        const char *text = str_to_cstr(desc->props.checkbox.text, tbuf, &theap);
        bool ok = !(desc->props.checkbox.text.data && !text) &&
                  wui_tk_toggle_set_label(toggle, text) == WUI_TK_OK;
        free(theap);
        if (!ok) {
            *error = WUI_TK_VIEW_ERR_INIT_FAILED;
            return false;
        }
        wui_tk_toggle_set_checked(toggle, desc->props.checkbox.checked != 0u);
        wui_tk_toggle_set_disabled(toggle, desc->props.checkbox.disabled != 0u);
        wui_tk_toggle_set_action_id(toggle, desc->action_id);
        return true;
    }

    case WUI_TK_NODE_INPUT: {
        wui_tk_input *input = (wui_tk_input *)node->storage;
        char tbuf[256], pbuf[256], abuf[256];
        char *theap = NULL, *pheap = NULL, *aheap = NULL;
        const char *text = str_to_cstr(desc->props.input.text, tbuf, &theap);
        const char *placeholder = str_to_cstr(desc->props.input.placeholder, pbuf, &pheap);
        const char *aname = str_to_cstr(desc->props.input.accessible_name, abuf, &aheap);
        bool ok = !(desc->props.input.text.data && !text) &&
                  !(desc->props.input.placeholder.data && !placeholder) &&
                  !(desc->props.input.accessible_name.data && !aname) &&
                  wui_tk_input_set_text(input, text) == WUI_TK_OK &&
                  wui_tk_input_set_placeholder(input, placeholder) == WUI_TK_OK &&
                  (!aname || wui_tk_widget_set_accessible_name(&input->widget, aname));
        free(theap);
        free(pheap);
        free(aheap);
        if (!ok) {
            *error = WUI_TK_VIEW_ERR_INIT_FAILED;
            return false;
        }
        wui_tk_widget_set_disabled(&input->widget, desc->props.input.disabled != 0u);
        wui_tk_input_set_action_id(input, desc->action_id);
        return true;
    }

    case WUI_TK_NODE_DROPDOWN: {
        wui_tk_dropdown *dropdown = (wui_tk_dropdown *)node->storage;
        if (wui_tk_dropdown_set_items(
                dropdown, desc->props.dropdown.items, desc->props.dropdown.item_count) != WUI_TK_OK) {
            *error = WUI_TK_VIEW_ERR_OUT_OF_MEMORY;
            return false;
        }
        char vbuf[256], abuf[256];
        char *vheap = NULL, *aheap = NULL;
        const char *sel_val = str_to_cstr(desc->props.dropdown.selected_value, vbuf, &vheap);
        const char *aname = str_to_cstr(desc->props.dropdown.accessible_name, abuf, &aheap);
        bool ok = !(desc->props.dropdown.selected_value.data && !sel_val) &&
                  !(desc->props.dropdown.accessible_name.data && !aname);
        if (ok && sel_val && sel_val[0] != '\0') {
            ok = wui_tk_dropdown_set_value(dropdown, sel_val) == WUI_TK_OK;
        } else if (ok && desc->props.dropdown.selected_index > 0u &&
                   desc->props.dropdown.selected_index < desc->props.dropdown.item_count) {
            const wui_tk_dropdown_item *item = &desc->props.dropdown.items[desc->props.dropdown.selected_index];
            const char *value = item->value ? item->value : item->label;
            ok = wui_tk_dropdown_set_value(dropdown, value ? value : "") == WUI_TK_OK;
        }
        if (ok && aname) {
            ok = wui_tk_widget_set_accessible_name(&dropdown->widget, aname);
        }
        free(vheap);
        free(aheap);
        if (!ok) {
            *error = WUI_TK_VIEW_ERR_INIT_FAILED;
            return false;
        }
        wui_tk_widget_set_disabled(&dropdown->widget, desc->props.dropdown.disabled != 0u);
        wui_tk_dropdown_set_action_id(dropdown, desc->action_id);
        return true;
    }

    case WUI_TK_NODE_SCROLLVIEW: {
        wui_tk_scrollview *scrollview = (wui_tk_scrollview *)node->storage;
        wui_tk_scrollview_set_scrollbar(scrollview, desc->props.scrollview.scrollbar != 0u);
        wui_tk_scrollview_set_scroll_step(scrollview, desc->props.scrollview.scroll_step);
        return true;
    }

    case WUI_TK_NODE_SLICE: {
        wui_tk_slice_node *slice = (wui_tk_slice_node *)node->storage;
        slice->props = desc->props.slice;
        wui_tk_widget_invalidate(&slice->widget);
        return true;
    }

    case WUI_TK_NODE_LIST:
        return set_list_props((wui_tk_list *)node->storage, node, error);

    case WUI_TK_NODE_MENU:
        return set_menu_props((wui_tk_menu_node *)node->storage, desc, error);

    case WUI_TK_NODE_SLIDER: {
        wui_tk_slider *slider = (wui_tk_slider *)node->storage;
        wui_tk_slider_set_range(slider, desc->props.slider.min, desc->props.slider.max);
        wui_tk_slider_set_step(slider, desc->props.slider.step);
        wui_tk_slider_set_value(slider, desc->props.slider.value);
        wui_tk_slider_set_disabled(slider, desc->props.slider.disabled);
        wui_tk_slider_set_action_id(slider, desc->action_id);
        return true;
    }

    case WUI_TK_NODE_PROGRESS: {
        wui_tk_progress *progress = (wui_tk_progress *)node->storage;
        wui_tk_progress_set_indeterminate(progress, desc->props.progress.indeterminate);
        wui_tk_progress_set_value(progress, desc->props.progress.value);
        return true;
    }

    case WUI_TK_NODE_SPINNER: {
        wui_tk_spinner *spinner = (wui_tk_spinner *)node->storage;
        wui_tk_spinner_set_cell_span(spinner, desc->props.spinner.cell_span);
        wui_tk_spinner_set_running(spinner, desc->props.spinner.running);
        return true;
    }

    case WUI_TK_NODE_ICON: {
        wui_tk_icon *icon = (wui_tk_icon *)node->storage;
        char lbuf[256];
        char *lheap = NULL;
        const char *label = str_to_cstr(desc->props.icon.label, lbuf, &lheap);
        bool ok = !(desc->props.icon.label.data && !label) &&
                  wui_tk_icon_set_label(icon, label) == WUI_TK_OK;
        free(lheap);
        if (!ok) {
            *error = WUI_TK_VIEW_ERR_INIT_FAILED;
            return false;
        }
        wui_tk_icon_set_image(icon, desc->props.icon.image);
        wui_tk_icon_set_action_id(icon, desc->action_id);
        return true;
    }

    case WUI_TK_NODE_WIDGET:
        return true;

    default:
        break;
    }

    *error = WUI_TK_VIEW_ERR_INVALID_KIND;
    return false;
}

static bool node_init(wui_tk_view_node *node, wui_tk_view_error *error) {
    if (!copy_node_strings(node)) {
        *error = WUI_TK_VIEW_ERR_OUT_OF_MEMORY;
        return false;
    }
    node->bind = node->desc->bind;
    node->bind_widget = node->desc->bind_widget;
    if (!node_create(node, error)) {
        return false;
    }
    return node_set_props(node, error);
}

static void clear_bind_slots(const wui_tk_view_node *node) {
    const wui_tk_node_bindings *bind = &node->bind;
    if (node->bind_widget && *node->bind_widget == node->widget) {
        *node->bind_widget = NULL;
    }
    if (bind->box && *bind->box == node->storage) *bind->box = NULL;
    if (bind->label && *bind->label == node->storage) *bind->label = NULL;
    if (bind->button && *bind->button == node->storage) *bind->button = NULL;
    if (bind->input && *bind->input == node->storage) *bind->input = NULL;
    if (bind->dropdown && *bind->dropdown == node->storage) *bind->dropdown = NULL;
    if (bind->scrollview && *bind->scrollview == node->storage) *bind->scrollview = NULL;
    if (bind->list && *bind->list == node->storage) *bind->list = NULL;
    if (bind->menu && *bind->menu == &((wui_tk_menu_node *)node->storage)->menu) *bind->menu = NULL;
    if (bind->toggle && *bind->toggle == node->storage) *bind->toggle = NULL;
    if (bind->slider && *bind->slider == node->storage) *bind->slider = NULL;
    if (bind->progress && *bind->progress == node->storage) *bind->progress = NULL;
    if (bind->spinner && *bind->spinner == node->storage) *bind->spinner = NULL;
    if (bind->icon && *bind->icon == node->storage) *bind->icon = NULL;
    if (bind->tabbar && *bind->tabbar == node->storage) *bind->tabbar = NULL;
    if (bind->palette && *bind->palette == node->storage) *bind->palette = NULL;
}

static void write_bind_slots(const wui_tk_view_node *node) {
    const wui_tk_node_bindings *bind = &node->bind;
    if (node->bind_widget) *node->bind_widget = node->widget;
    if (bind->box) *bind->box = (wui_tk_box *)node->storage;
    if (bind->label) *bind->label = (wui_tk_label *)node->storage;
    if (bind->button) *bind->button = (wui_tk_button *)node->storage;
    if (bind->input) *bind->input = (wui_tk_input *)node->storage;
    if (bind->dropdown) *bind->dropdown = (wui_tk_dropdown *)node->storage;
    if (bind->scrollview) *bind->scrollview = (wui_tk_scrollview *)node->storage;
    if (bind->list) *bind->list = (wui_tk_list *)node->storage;
    if (bind->menu) *bind->menu = node->storage ? &((wui_tk_menu_node *)node->storage)->menu : NULL;
    if (bind->toggle) *bind->toggle = (wui_tk_toggle *)node->storage;
    if (bind->slider) *bind->slider = (wui_tk_slider *)node->storage;
    if (bind->progress) *bind->progress = (wui_tk_progress *)node->storage;
    if (bind->spinner) *bind->spinner = (wui_tk_spinner *)node->storage;
    if (bind->icon) *bind->icon = (wui_tk_icon *)node->storage;
    if (bind->tabbar) *bind->tabbar = (wui_tk_tabbar *)node->storage;
    if (bind->palette) *bind->palette = (wui_tk_cmd_palette *)node->storage;
}

typedef struct wui_tk_view_garbage {
    wui_tk_view_node *nodes;
    size_t count;
} wui_tk_view_garbage;

static void free_garbage(struct wui_tk_surface *surface, void *userdata) {
    (void)surface;
    wui_tk_view_garbage *garbage = (wui_tk_view_garbage *)userdata;
    for (size_t i = 0u; i < garbage->count; i++) {
        free_node(&garbage->nodes[i]);
    }
    free(garbage->nodes);
    free(garbage);
}

static void dispose_nodes(
    struct wui_tk_surface *surface,
    wui_tk_view_node *nodes,
    size_t count) {
    if (!surface || !wui_tk_surface_busy(surface)) {
        for (size_t i = 0u; i < count; i++) {
            free_node(&nodes[i]);
        }
        free(nodes);
        return;
    }
    wui_tk_view_garbage *garbage = (wui_tk_view_garbage *)calloc(1u, sizeof(*garbage));
    if (garbage) {
        garbage->nodes = nodes;
        garbage->count = count;
        if (wui_tk_surface_post(surface, free_garbage, garbage)) {
            return;
        }
        free(garbage);
    }
    log_out_of_memory();
}

static void log_out_of_memory(void) {
    const wui_tk_app_identity *identity = wui_tk_app_identity_current();
    fprintf(stderr, "%s: view storage stays: out of memory\n",
            identity ? identity->id : "ui");
}

static void discard_nodes(
    const struct wui_tk_view *view,
    struct wui_tk_surface *surface,
    wui_tk_view_node *nodes,
    size_t count,
    const size_t *match) {
    for (size_t i = 0u; i < count; i++) {
        if (match && match[i] != SIZE_MAX) {
            free_node_strings(&nodes[i]);
            nodes[i] = (wui_tk_view_node){0};
            continue;
        }
        if (!nodes[i].widget) {
            continue;
        }
        if (nodes[i].kind == WUI_TK_NODE_WIDGET) {
            if (!view_holds_widget(view, nodes[i].widget)) {
                wui_tk_widget_set_destroy_observer(
                    nodes[i].widget,
                    nodes[i].caller_observer,
                    nodes[i].caller_observer_userdata);
                if (nodes[i].widget->parent) {
                    wui_tk_widget_remove_child(nodes[i].widget->parent, nodes[i].widget);
                }
            }
        } else {
            wui_tk_widget_destroy(nodes[i].widget);
        }
        nodes[i].widget = NULL;
    }
    dispose_nodes(surface, nodes, count);
}

static void retire_nodes(
    const struct wui_tk_view *view,
    struct wui_tk_surface *surface,
    wui_tk_view_node *nodes,
    size_t count,
    const bool *kept) {
    for (size_t i = 0u; i < count; i++) {
        if (kept[i]) {
            free_node_strings(&nodes[i]);
            nodes[i] = (wui_tk_view_node){0};
            continue;
        }
        clear_bind_slots(&nodes[i]);
        if (nodes[i].widget &&
            !(nodes[i].kind == WUI_TK_NODE_WIDGET &&
              view_holds_widget(view, nodes[i].widget))) {
            wui_tk_widget_destroy(nodes[i].widget);
        }
        nodes[i].widget = NULL;
    }
    dispose_nodes(surface, nodes, count);
}

static void forget_logged_widget(struct place_log *log, const wui_tk_widget *widget);

static void view_widget_destroyed(wui_tk_widget *widget, void *userdata) {
    struct wui_tk_view *view = (struct wui_tk_view *)userdata;
    if (!view) {
        return;
    }
    if (view->destroying) {
        for (size_t i = 0u; i < view->count; i++) {
            if (view->nodes[i].widget == widget) {
                view->nodes[i].widget = NULL;
            }
        }
        return;
    }
    if (view->root == widget) {
        view->root = NULL;
    }
    for (size_t i = 0u; i < view->count; i++) {
        if (view->nodes[i].widget != widget) {
            continue;
        }
        view->nodes[i].widget = NULL;
        clear_bind_slots(&view->nodes[i]);
    }
    for (size_t i = 0u; i < view->pending_count; i++) {
        if (view->pending[i].widget == widget) {
            view->pending[i].widget = NULL;
        }
    }
    if (view->pending_log) {
        forget_logged_widget(view->pending_log, widget);
    }
}

static void observe_new_widget(struct wui_tk_view *view, wui_tk_view_node *node) {
    wui_tk_widget *widget = node->widget;
    if (node->kind == WUI_TK_NODE_WIDGET &&
        !(widget->impl.destroy_observer == view_widget_destroyed &&
          widget->impl.destroy_observer_userdata == view)) {
        node->caller_observer = widget->impl.destroy_observer;
        node->caller_observer_userdata = widget->impl.destroy_observer_userdata;
    }
    wui_tk_widget_set_destroy_observer(widget, view_widget_destroyed, view);
}

static void observe_widgets(struct wui_tk_view *view) {
    for (size_t i = 0u; i < view->count; i++) {
        if (view->nodes[i].widget) {
            wui_tk_widget_set_destroy_observer(
                view->nodes[i].widget, view_widget_destroyed, view);
        }
    }
}

static void free_view(struct wui_tk_surface *surface, void *userdata) {
    (void)surface;
    struct wui_tk_view *view = (struct wui_tk_view *)userdata;
    for (size_t i = 0u; i < view->count; i++) {
        free_node(&view->nodes[i]);
    }
    free(view->nodes);
    free(view);
}

void wui_tk_view_destroy(struct wui_tk_view *view) {
    if (!view) {
        return;
    }
    if (view->updating) {
        view->destroy_pending = true;
        return;
    }
    if (view->destroying) {
        return;
    }
    view->destroying = true;
    struct wui_tk_surface *surface = NULL;
    if (view->root) {
        surface = wui_tk_widget_surface(view->root);
        if (surface && wui_tk_surface_root(surface) == view->root) {
            wui_tk_surface_set_root(surface, NULL);
        }
    }
    if (!view->committed) {
        for (size_t i = 0u; i < view->count; i++) {
            wui_tk_view_node *node = &view->nodes[i];
            if (node->kind != WUI_TK_NODE_WIDGET || !node->widget) {
                continue;
            }
            wui_tk_widget_set_destroy_observer(
                node->widget, node->caller_observer, node->caller_observer_userdata);
            if (node->widget->parent) {
                wui_tk_widget_remove_child(node->widget->parent, node->widget);
            }
        }
    }
    for (size_t i = 0u; i < view->count; i++) {
        wui_tk_view_node *node = &view->nodes[i];
        clear_bind_slots(node);
        if (node->widget && (view->committed || node->kind != WUI_TK_NODE_WIDGET)) {
            wui_tk_widget_destroy(node->widget);
        }
        node->widget = NULL;
    }
    if (surface && wui_tk_surface_busy(surface)) {
        if (wui_tk_surface_post(surface, free_view, view)) {
            return;
        }
        log_out_of_memory();
        return;
    }
    free_view(surface, view);
}

const char *wui_tk_view_error_message(wui_tk_view_error error) {
    switch (error) {
    case WUI_TK_VIEW_OK:               return "No error";
    case WUI_TK_VIEW_ERR_INVALID_ARG:  return "Invalid argument or property";
    case WUI_TK_VIEW_ERR_INVALID_KIND: return "Invalid node kind";
    case WUI_TK_VIEW_ERR_INVALID_CHILDREN: return "Invalid children";
    case WUI_TK_VIEW_ERR_DUPLICATE_KEY:    return "Duplicate key";
    case WUI_TK_VIEW_ERR_OUT_OF_MEMORY:    return "Out of memory";
    case WUI_TK_VIEW_ERR_BUSY:         return "View update is running";
    case WUI_TK_VIEW_ERR_INIT_FAILED:  return "Widget initialization failed";
    default: break;
    }
    return "Unknown error";
}

static bool node_matchable(const wui_tk_view_node *node, const wui_tk_node_desc *desc) {
    if (node->kind != desc->kind || !node->widget) {
        return false;
    }
    if (desc->kind == WUI_TK_NODE_WIDGET && node->widget != desc->props.widget) {
        return false;
    }
    if (desc->key.data && desc->key.len > 0u) {
        return node->key && strlen(node->key) == desc->key.len &&
               memcmp(node->key, desc->key.data, desc->key.len) == 0;
    }
    return !node->key;
}

static size_t mounted_child(const struct wui_tk_view *view, uint32_t parent, size_t ordinal) {
    size_t seen = 0u;
    for (size_t i = 0u; i < view->count; i++) {
        if (view->nodes[i].parent != parent) {
            continue;
        }
        if (seen++ == ordinal) {
            return i;
        }
    }
    return SIZE_MAX;
}

static size_t plan_ordinal(const wui_tk_view_node *nodes, size_t i, uint32_t parent) {
    size_t ordinal = 0u;
    for (size_t k = 0u; k < i; k++) {
        if (nodes[k].parent == parent) {
            ordinal++;
        }
    }
    return ordinal;
}

static void match_nodes(
    const struct wui_tk_view *view,
    const wui_tk_view_node *plan,
    size_t count,
    size_t *match,
    bool *taken) {
    for (size_t i = 0u; i < count; i++) {
        match[i] = SIZE_MAX;
        uint32_t parent = UINT32_MAX;
        size_t ordinal = 0u;
        if (i > 0u) {
            uint32_t plan_parent = plan[i].parent;
            if (match[plan_parent] == SIZE_MAX) {
                continue;
            }
            parent = (uint32_t)match[plan_parent];
            ordinal = plan_ordinal(plan, i, plan_parent);
        }
        if (plan[i].desc->key.data && plan[i].desc->key.len > 0u) {
            for (size_t j = 0u; j < view->count; j++) {
                if (taken[j] || view->nodes[j].parent != parent) {
                    continue;
                }
                if (node_matchable(&view->nodes[j], plan[i].desc)) {
                    match[i] = j;
                    break;
                }
            }
        } else {
            size_t j = mounted_child(view, parent, ordinal);
            if (j != SIZE_MAX && !taken[j] &&
                node_matchable(&view->nodes[j], plan[i].desc)) {
                match[i] = j;
            }
        }
        if (match[i] != SIZE_MAX) {
            taken[match[i]] = true;
        }
    }
}

static bool nodes_hold_widget(
    const wui_tk_view_node *nodes,
    size_t count,
    const wui_tk_widget *widget) {
    for (size_t i = 0u; i < count; i++) {
        if (nodes[i].widget == widget) {
            return true;
        }
    }
    return false;
}

static size_t foreign_children(
    const struct wui_tk_view *view,
    const wui_tk_view_node *nodes,
    size_t count,
    const wui_tk_widget *parent) {
    size_t foreign = 0u;
    for (const wui_tk_widget *c = parent->first_child; c; c = c->next_sibling) {
        if (!nodes_hold_widget(nodes, count, c) &&
            !nodes_hold_widget(view->nodes, view->count, c)) {
            foreign++;
        }
    }
    return foreign;
}

static bool placement_ok(
    const struct wui_tk_view *view,
    const wui_tk_view_node *nodes,
    size_t count,
    size_t *failed) {
    *failed = 0u;
    if (count > 0u && nodes[0].widget && nodes[0].widget == view->root) {
        for (const wui_tk_widget *p = nodes[0].widget->parent; p; p = p->parent) {
            for (size_t i = 1u; i < count; i++) {
                if (nodes[i].widget == p) {
                    *failed = i;
                    return false;
                }
            }
        }
    }
    for (size_t p = 0u; p < count; p++) {
        const wui_tk_widget *parent = nodes[p].widget;
        size_t limit = parent && parent->ops ? parent->ops->child_limit : 0u;
        if (!limit) {
            continue;
        }
        size_t children = foreign_children(view, nodes, count, parent);
        for (size_t i = p + 1u; i < count; i++) {
            if (nodes[i].parent != p) {
                continue;
            }
            if (++children > limit) {
                *failed = i;
                return false;
            }
        }
    }
    return true;
}

typedef struct place_step {
    wui_tk_widget *child;
    wui_tk_widget *parent;
    size_t index;
    bool remove;
} place_step;

struct place_log {
    place_step *steps;
    size_t count;
};

static size_t child_index(const wui_tk_widget *child) {
    size_t index = 0u;
    for (const wui_tk_widget *c = child->prev_sibling; c; c = c->prev_sibling) {
        index++;
    }
    return index;
}

static void detach_logged(struct place_log *log, wui_tk_widget *child) {
    log->steps[log->count++] = (place_step){
        .child = child,
        .parent = child->parent,
        .index = child_index(child)
    };
    wui_tk_widget_remove_child(child->parent, child);
}

static void forget_logged_widget(struct place_log *log, const wui_tk_widget *widget) {
    for (size_t i = 0u; i < log->count; i++) {
        place_step *step = &log->steps[i];
        if (step->child == widget || step->parent == widget) {
            step->child = NULL;
        }
    }
}

static wui_tk_widget *sibling_at(
    wui_tk_widget *parent,
    const wui_tk_widget *child,
    size_t index) {
    for (wui_tk_widget *c = parent->first_child; c; c = c->next_sibling) {
        if (c == child) {
            continue;
        }
        if (index-- == 0u) {
            return c;
        }
    }
    return NULL;
}

static void undo_placement(struct place_log *log) {
    while (log->count > 0u) {
        const place_step *step = &log->steps[--log->count];
        if (!step->child) {
            continue;
        }
        if (step->remove) {
            if (step->child->parent) {
                wui_tk_widget_remove_child(step->child->parent, step->child);
            }
        } else {
            wui_tk_widget_insert_child(
                step->parent,
                step->child,
                sibling_at(step->parent, step->child, step->index));
        }
    }
}

static bool place_nodes(
    const struct wui_tk_view *view,
    wui_tk_view_node *nodes,
    size_t count,
    wui_tk_widget **before,
    struct place_log *log,
    size_t *failed) {
    *failed = 0u;
    log->count = 0u;
    for (size_t i = 0u; i < count; i++) {
        wui_tk_widget *child = nodes[i].widget;
        if (!child || !child->parent) {
            continue;
        }
        bool moves = (i > 0u) ? (child->parent != nodes[nodes[i].parent].widget)
                              : (child != view->root);
        if (moves) {
            detach_logged(log, child);
        }
    }
    for (size_t j = 0u; j < view->count; j++) {
        wui_tk_widget *old = view->nodes[j].widget;
        if (old && old->parent &&
            !nodes_hold_widget(nodes, count, old) &&
            nodes_hold_widget(nodes, count, old->parent)) {
            detach_logged(log, old);
        }
    }
    for (size_t i = count; i-- > 1u;) {
        uint32_t parent = nodes[i].parent;
        wui_tk_widget *parent_widget = nodes[parent].widget;
        wui_tk_widget *child = nodes[i].widget;
        *failed = i;
        if (!parent_widget || !child) {
            goto undo;
        }
        place_step step = { .child = child, .remove = true };
        if (child->parent == parent_widget) {
            step = (place_step){
                .child = child,
                .parent = parent_widget,
                .index = child_index(child)
            };
        }
        if (!wui_tk_widget_insert_child(parent_widget, child, before[parent])) {
            goto undo;
        }
        log->steps[log->count++] = step;
        before[parent] = child;
    }
    *failed = 0u;
    return true;

undo:
    undo_placement(log);
    return false;
}

static void apply_supplied_attributes(struct wui_tk_view *view) {
    for (size_t i = 0u; i < view->count; i++) {
        wui_tk_view_node *node = &view->nodes[i];
        if (node->kind != WUI_TK_NODE_WIDGET || !node->widget || !node->desc) {
            continue;
        }
        const wui_tk_node_desc *desc = node->desc;
        wui_tk_widget *widget = node->widget;
        bool has_cls = desc->class_name.data && desc->class_name.len > 0u;
        bool has_id = desc->id_name.data && desc->id_name.len > 0u;
        bool has_tag = desc->tag_name.data && desc->tag_name.len > 0u;
        if (has_cls || has_id || has_tag) {
            wui_tk_widget_borrow_style_identity(
                widget,
                has_cls ? node->class_name : widget->impl.style_class,
                has_id ? node->id_name : widget->impl.style_id,
                has_tag ? node->tag_name : widget->impl.style_tag);
            if (has_cls) {
                widget->impl.owned_class = node->class_name;
                node->class_name = NULL;
            }
            if (has_id) {
                widget->impl.owned_id = node->id_name;
                node->id_name = NULL;
            }
            if (has_tag) {
                widget->impl.owned_tag = node->tag_name;
                node->tag_name = NULL;
            }
        }
        if (node->key) {
            wui_tk_widget_set_debug_key(widget, node->key);
        }
        if (desc->on_action) {
            wui_tk_widget_set_action_handler(
                widget, desc->on_action, desc->action_userdata);
        }
        if (desc->on_event) {
            wui_tk_widget_set_event_handler(
                widget, desc->on_event, desc->event_userdata);
        }
    }
}

static void restore_kept_strings(
    const struct wui_tk_view *view,
    const wui_tk_view_node *nodes,
    size_t count,
    const size_t *match) {
    for (size_t i = 0u; i < count; i++) {
        if (match[i] == SIZE_MAX || !nodes[i].widget) {
            continue;
        }
        const wui_tk_view_node *held = &view->nodes[match[i]];
        if (!held->widget) {
            continue;
        }
        if (held->kind != WUI_TK_NODE_WIDGET) {
            wui_tk_widget_borrow_style_identity(
                held->widget, held->class_name, held->id_name, held->tag_name);
        }
        wui_tk_widget_set_debug_key(held->widget, held->key);
    }
}

static bool view_update(
    struct wui_tk_view *view,
    const wui_tk_node_desc *root,
    wui_tk_view_diagnostic *diagnostic) {
    if (!root) {
        if (diagnostic) {
            diagnostic->error = WUI_TK_VIEW_ERR_INVALID_ARG;
            diagnostic->node = root;
            diagnostic->detail = WUI_TK_LIT("Root descriptor is NULL");
        }
        return false;
    }

    size_t count = 0u;
    wui_tk_view_node *plan = plan_nodes(view, root, &count, diagnostic);
    if (!plan) {
        return false;
    }

    struct wui_tk_surface *surface = view->root ? wui_tk_widget_surface(view->root) : NULL;
    size_t *match = (size_t *)malloc(count * sizeof(*match));
    bool *taken = (bool *)calloc(view->count ? view->count : 1u, sizeof(*taken));
    wui_tk_view_node *next = (wui_tk_view_node *)calloc(count ? count : 1u, sizeof(*next));
    wui_tk_widget **before = (wui_tk_widget **)calloc(count ? count : 1u, sizeof(*before));
    struct place_log log = {
        .steps = (count <= (SIZE_MAX / sizeof(place_step) - view->count) / 2u)
            ? (place_step *)calloc(2u * count + view->count, sizeof(place_step))
            : NULL
    };
    if (!match || !taken || !next || !before || !log.steps) {
        if (diagnostic) {
            diagnostic->error = WUI_TK_VIEW_ERR_OUT_OF_MEMORY;
            diagnostic->node = root;
            diagnostic->detail = WUI_TK_LIT("Cannot allocate the update");
        }
        free(match);
        free(taken);
        free(next);
        free(before);
        free(log.steps);
        free(plan);
        return false;
    }

    wui_tk_view_error error = WUI_TK_VIEW_OK;
    const wui_tk_node_desc *failed = root;
    bool kept_changed = false;
    view->pending = next;
    view->pending_count = count;
    view->pending_log = &log;
    match_nodes(view, plan, count, match, taken);

    for (size_t i = 0u; i < count; i++) {
        failed = plan[i].desc;
        if (match[i] == SIZE_MAX) {
            next[i].desc = plan[i].desc;
            next[i].kind = plan[i].kind;
            next[i].parent = plan[i].parent;
            if (!node_init(&next[i], &error)) {
                goto fail;
            }
            observe_new_widget(view, &next[i]);
            continue;
        }
        next[i] = view->nodes[match[i]];
        next[i].parent = plan[i].parent;
        next[i].desc = plan[i].desc;
        next[i].bind = plan[i].desc->bind;
        next[i].bind_widget = plan[i].desc->bind_widget;
        if (!copy_node_strings(&next[i])) {
            error = WUI_TK_VIEW_ERR_OUT_OF_MEMORY;
            goto fail;
        }
    }

    size_t bad = 0u;
    if (!placement_ok(view, next, count, &bad)) {
        failed = plan[bad].desc;
        error = WUI_TK_VIEW_ERR_INVALID_CHILDREN;
        goto fail;
    }
    if (!place_nodes(view, next, count, before, &log, &bad)) {
        failed = plan[bad].desc;
        error = WUI_TK_VIEW_ERR_INVALID_CHILDREN;
        goto fail;
    }

    kept_changed = true;
    for (size_t i = 0u; i < count; i++) {
        if (match[i] == SIZE_MAX || !next[i].widget) {
            continue;
        }
        failed = plan[i].desc;
        if (!node_set_props(&next[i], &error)) {
            goto fail;
        }
    }

    view->pending = NULL;
    view->pending_count = 0u;
    view->pending_log = NULL;
    wui_tk_view_node *old = view->nodes;
    size_t old_count = view->count;
    for (size_t i = 0u; i < count; i++) {
        if (next[i].widget) {
            write_bind_slots(&next[i]);
        }
    }
    view->nodes = next;
    view->count = count;
    view->capacity = count;
    view->root = count > 0u ? next[0].widget : NULL;
    view->committed = true;
    apply_supplied_attributes(view);
    observe_widgets(view);
    for (size_t i = 0u; i < count; i++) {
        view->nodes[i].desc = NULL;
    }
    retire_nodes(view, surface, old, old_count, taken);
    free(match);
    free(taken);
    free(before);
    free(log.steps);
    free(plan);
    return true;

fail:
    if (diagnostic) {
        wui_tk_view_error diag_err = (error == WUI_TK_VIEW_OK)
            ? WUI_TK_VIEW_ERR_INIT_FAILED : error;
        diagnostic->error = (uint32_t)diag_err;
        diagnostic->node = failed;
        diagnostic->detail = wui_tk_cstr(wui_tk_view_error_message(diag_err));
    }
    if (kept_changed) {
        undo_placement(&log);
        restore_kept_strings(view, next, count, match);
    }
    view->pending = NULL;
    view->pending_count = 0u;
    view->pending_log = NULL;
    discard_nodes(view, surface, next, count, match);
    free(match);
    free(taken);
    free(before);
    free(log.steps);
    free(plan);
    return false;
}

bool wui_tk_view_update(
    struct wui_tk_view *view,
    const wui_tk_node_desc *root,
    wui_tk_view_diagnostic *out_diag) {
    if (out_diag) {
        *out_diag = (wui_tk_view_diagnostic){0};
    }
    if (!view) {
        if (out_diag) {
            out_diag->error = WUI_TK_VIEW_ERR_INVALID_ARG;
            out_diag->node = root;
            out_diag->detail = WUI_TK_LIT("View is NULL");
        }
        return false;
    }
    if (view->updating || view->destroying) {
        if (out_diag) {
            out_diag->error = WUI_TK_VIEW_ERR_BUSY;
            out_diag->node = root;
            out_diag->detail = view->updating
                ? WUI_TK_LIT("View update is running")
                : WUI_TK_LIT("View is being destroyed");
        }
        return false;
    }
    view->updating = true;
    bool updated = view_update(view, root, out_diag);
    view->updating = false;
    if (!view->destroy_pending) {
        return updated;
    }
    if (out_diag) {
        out_diag->error = WUI_TK_VIEW_ERR_BUSY;
        out_diag->node = root;
        out_diag->detail = WUI_TK_LIT("View was destroyed during the update");
    }
    wui_tk_view_destroy(view);
    return false;
}

struct wui_tk_view *wui_tk_view_mount(
    const wui_tk_node_desc *root,
    wui_tk_view_diagnostic *out_diag) {
    struct wui_tk_view *view = (struct wui_tk_view *)calloc(1u, sizeof(*view));
    if (!view) {
        if (out_diag) {
            *out_diag = (wui_tk_view_diagnostic){
                .error = WUI_TK_VIEW_ERR_OUT_OF_MEMORY,
                .node = root,
                .detail = WUI_TK_LIT("Cannot allocate view")
            };
        }
        return NULL;
    }
    if (out_diag) {
        *out_diag = (wui_tk_view_diagnostic){0};
    }
    view->updating = true;
    bool mounted = view_update(view, root, out_diag);
    view->updating = false;
    if (!mounted || view->destroy_pending) {
        wui_tk_view_destroy(view);
        return NULL;
    }
    return view;
}

struct wui_tk_widget *wui_tk_view_root(const struct wui_tk_view *view) {
    return view ? view->root : NULL;
}

struct wui_tk_widget *wui_tk_view_find_key(
    const struct wui_tk_view *view,
    wui_tk_str key) {
    if (!view || !key.data || key.len == 0u) {
        return NULL;
    }
    for (size_t i = 0u; i < view->count; i++) {
        if (view->nodes[i].key &&
            strlen(view->nodes[i].key) == key.len &&
            memcmp(view->nodes[i].key, key.data, key.len) == 0) {
            return view->nodes[i].widget;
        }
    }
    return NULL;
}

#define UI_VIEW_TYPED_LOOKUP(name, type, expected) \
    type *name(struct wui_tk_view *view, const char *key) { \
        wui_tk_view_node *node = find_node(view, key); \
        return (node && node->widget && (expected)) ? (type *)node->storage : NULL; \
    }

UI_VIEW_TYPED_LOOKUP(wui_tk_view_box, wui_tk_box,
                     node->kind == WUI_TK_NODE_ROW ||
                     node->kind == WUI_TK_NODE_COLUMN ||
                     node->kind == WUI_TK_NODE_STACK)
UI_VIEW_TYPED_LOOKUP(wui_tk_view_label, wui_tk_label,
                     node->kind == WUI_TK_NODE_LABEL)
UI_VIEW_TYPED_LOOKUP(wui_tk_view_button, wui_tk_button,
                     node->kind == WUI_TK_NODE_BUTTON)
UI_VIEW_TYPED_LOOKUP(wui_tk_view_input, wui_tk_input,
                     node->kind == WUI_TK_NODE_INPUT)
UI_VIEW_TYPED_LOOKUP(wui_tk_view_dropdown, wui_tk_dropdown,
                     node->kind == WUI_TK_NODE_DROPDOWN)
UI_VIEW_TYPED_LOOKUP(wui_tk_view_scrollview, wui_tk_scrollview,
                     node->kind == WUI_TK_NODE_SCROLLVIEW)
UI_VIEW_TYPED_LOOKUP(wui_tk_view_list, wui_tk_list,
                     node->kind == WUI_TK_NODE_LIST)
UI_VIEW_TYPED_LOOKUP(wui_tk_view_toggle, wui_tk_toggle,
                     node_is_toggle(node->kind))
UI_VIEW_TYPED_LOOKUP(wui_tk_view_slider, wui_tk_slider,
                     node->kind == WUI_TK_NODE_SLIDER)
UI_VIEW_TYPED_LOOKUP(wui_tk_view_progress, wui_tk_progress,
                     node->kind == WUI_TK_NODE_PROGRESS)
UI_VIEW_TYPED_LOOKUP(wui_tk_view_spinner, wui_tk_spinner,
                     node->kind == WUI_TK_NODE_SPINNER)
UI_VIEW_TYPED_LOOKUP(wui_tk_view_icon, wui_tk_icon,
                     node->kind == WUI_TK_NODE_ICON)
UI_VIEW_TYPED_LOOKUP(wui_tk_view_tabbar, wui_tk_tabbar,
                     node->kind == WUI_TK_NODE_TABBAR)
UI_VIEW_TYPED_LOOKUP(wui_tk_view_cmd_palette, wui_tk_cmd_palette,
                     node->kind == WUI_TK_NODE_PALETTE)

#undef UI_VIEW_TYPED_LOOKUP

wui_tk_menu *wui_tk_view_menu(struct wui_tk_view *view, const char *key) {
    wui_tk_view_node *node = find_node(view, key);
    if (!node || node->kind != WUI_TK_NODE_MENU || !node->storage || !node->widget) {
        return NULL;
    }
    return &((wui_tk_menu_node *)node->storage)->menu;
}

wui_tk_str wui_tk_widget_text(const struct wui_tk_widget *widget) {
    if (!widget || widget->impl.destroyed || !widget->ops || !widget->ops->name) {
        return wui_tk_str_from(NULL, 0u);
    }
    const char *name = widget->ops->name;
    const char *out = NULL;
    if (strcmp(name, "label") == 0) {
        out = wui_tk_label_text(WUI_TK_CONTAINER_OF(widget, const wui_tk_label, widget));
    } else if (strcmp(name, "button") == 0) {
        out = wui_tk_button_text(WUI_TK_CONTAINER_OF(widget, const wui_tk_button, widget));
    } else if (strcmp(name, "input") == 0) {
        out = wui_tk_input_text(WUI_TK_CONTAINER_OF(widget, const wui_tk_input, widget));
    } else if (strcmp(name, "dropdown") == 0) {
        out = wui_tk_dropdown_value(WUI_TK_CONTAINER_OF(widget, const wui_tk_dropdown, widget));
    } else if (strcmp(name, "checkbox") == 0 || strcmp(name, "radio") == 0 ||
               strcmp(name, "switch") == 0 || strcmp(name, "toggle") == 0) {
        out = wui_tk_toggle_label(WUI_TK_CONTAINER_OF(widget, const wui_tk_toggle, widget));
    } else if (strcmp(name, "icon") == 0) {
        out = wui_tk_icon_label(WUI_TK_CONTAINER_OF(widget, const wui_tk_icon, widget));
    }
    return out ? wui_tk_cstr(out) : wui_tk_str_from(NULL, 0u);
}

#ifdef WUI_TK_ENABLE_JSON
static void view_inspect_node(wui_tk_json_writer *j, const struct wui_tk_widget *w) {
    wui_tk_json_obj_begin(j);
    wui_tk_json_key(j, "type");
    wui_tk_json_str(j, (w->ops && w->ops->name) ? w->ops->name : "widget");
    if (w->impl.debug_key) {
        wui_tk_json_key(j, "key");
        wui_tk_json_str(j, w->impl.debug_key);
    }
    if (w->impl.style_class) {
        wui_tk_json_key(j, "class");
        wui_tk_json_str(j, w->impl.style_class);
    }
    if (w->impl.style_id) {
        wui_tk_json_key(j, "id");
        wui_tk_json_str(j, w->impl.style_id);
    }
    wui_tk_json_key(j, "bounds");
    wui_tk_json_rect(j, w->bounds);
    if (w->first_child) {
        wui_tk_json_key(j, "children");
        wui_tk_json_arr_begin(j);
        for (const struct wui_tk_widget *c = w->first_child; c; c = c->next_sibling) {
            view_inspect_node(j, c);
        }
        wui_tk_json_arr_end(j);
    }
    wui_tk_json_obj_end(j);
}

wui_tk_str wui_tk_view_inspect_json(
    const struct wui_tk_surface *surface,
    wui_tk_arena *scratch_arena) {
    if (!surface || !surface->impl.root || !scratch_arena) {
        return wui_tk_str_from(NULL, 0u);
    }
    wui_tk_json_writer j = {0};
    view_inspect_node(&j, surface->impl.root);
    size_t len = 0u;
    char *written = wui_tk_json_take(&j, &len);
    if (!written) {
        return wui_tk_str_from(NULL, 0u);
    }
    wui_tk_str out = wui_tk_arena_dup_str(scratch_arena, wui_tk_str_from(written, len));
    free(written);
    return out;
}
#endif
