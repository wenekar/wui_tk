/* Retained UI inspector: tree queries, hit reporting, scene lint, and debug overlays. */

#include "ui_internal.h"
#include "scene/spi/text_run.h"

#include "wui_tk/audit.h"
#include "wui_tk/types.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *debug_dup_n(const char *s, size_t len) {
    char *out = (char *)malloc(len + 1u);
    if (!out) {
        return NULL;
    }
    if (len > 0u && s) {
        memcpy(out, s, len);
    }
    out[len] = '\0';
    return out;
}

void wui_tk_debug_part_text(
    wui_tk_debug_parts *out,
    const char *name,
    int32_t index,
    wui_tk_rect2i rect,
    const char *text,
    size_t len) {
    if (!out || !WUI_TK_GROW_I32(out->items, out->cap, out->n + 1)) {
        return;
    }
    wui_tk_debug_part_item *p = &out->items[out->n++];
    *p = (wui_tk_debug_part_item){
        .name = name,
        .index = index,
        .rect = rect,
    };
    if (text && len > 0u) {
        p->text = debug_dup_n(text, len);
    }
}

static void parts_clear(wui_tk_debug_parts *parts) {
    for (int32_t i = 0; i < parts->n; i++) {
        free(parts->items[i].text);
    }
    parts->n = 0;
}

void wui_tk_debug_parts_free(wui_tk_debug_parts *parts) {
    if (!parts) {
        return;
    }
    parts_clear(parts);
    free(parts->items);
    *parts = (wui_tk_debug_parts){0};
}

void wui_tk_debug_part(
    wui_tk_debug_parts *out,
    const char *name,
    int32_t index,
    wui_tk_rect2i rect) {
    wui_tk_debug_part_text(out, name, index, rect, NULL, 0u);
}

void wui_tk_debug_collect_parts(
    const wui_tk_widget *widget,
    wui_tk_debug_parts *out) {
    if (!out) {
        return;
    }
    parts_clear(out);
    if (widget && !widget->impl.destroyed && widget->ops &&
        widget->ops->debug_parts) {
        widget->ops->debug_parts(widget, out);
    }
    if (widget && !widget->impl.destroyed) {
        wui_tk_scroll_debug_parts(widget, out);
    }
}

const char *wui_tk_debug_type_name(const wui_tk_widget *widget) {
    return widget && widget->ops && widget->ops->name
        ? widget->ops->name
        : "widget";
}

static bool in_subtree(const wui_tk_widget *root, const wui_tk_widget *candidate) {
    if (!root || !candidate) {
        return false;
    }
    if (root == candidate) {
        return true;
    }
    for (const wui_tk_widget *c = root->first_child; c; c = c->next_sibling) {
        if (in_subtree(c, candidate)) {
            return true;
        }
    }
    return false;
}

static const wui_tk_surface *root_surface(const wui_tk_widget *root) {
    return root ? wui_tk_widget_surface(root) : NULL;
}

static const wui_tk_widget *top_at(const wui_tk_widget *root, size_t i) {
    const wui_tk_surface *surface = root_surface(root);
    size_t n = wui_tk_surface_overlay_count(surface);
    if (i == 0u) {
        return root;
    }
    return i <= n ? wui_tk_surface_overlay_at(surface, n - i) : NULL;
}

static bool in_tree(const wui_tk_widget *root, const wui_tk_widget *candidate) {
    for (size_t i = 0u;; i++) {
        const wui_tk_widget *top = top_at(root, i);
        if (!top) {
            return false;
        }
        if (in_subtree(top, candidate)) {
            return true;
        }
    }
}

static const wui_tk_widget *overlay_of(
    const wui_tk_widget *root,
    const wui_tk_widget *widget) {
    const wui_tk_surface *surface = root_surface(root);
    size_t n = wui_tk_surface_overlay_count(surface);
    for (size_t i = 0u; i < n; i++) {
        const wui_tk_widget *overlay = wui_tk_surface_overlay_at(surface, i);
        if (overlay != widget && !in_subtree(overlay, widget)) {
            continue;
        }
        return overlay;
    }
    return NULL;
}

static int child_index(const wui_tk_widget *widget) {
    int i = 0;
    for (const wui_tk_widget *s = widget->prev_sibling; s; s = s->prev_sibling) {
        i++;
    }
    return i;
}

static bool path_below(
    const wui_tk_widget *top,
    const wui_tk_widget *widget,
    char *buf,
    size_t cap) {
    int idx[64];
    int n = 0;
    for (const wui_tk_widget *w = widget; w && w != top; w = w->parent) {
        if (n >= (int)(sizeof(idx) / sizeof(idx[0]))) {
            return false;
        }
        idx[n++] = child_index(w);
    }
    size_t used = 0u;
    if (n == 0) {
        buf[0] = '/';
        buf[1] = '\0';
        return true;
    }
    while (n--) {
        int k = snprintf(buf + used, cap - used, "/%d", idx[n]);
        if (k < 0 || (size_t)k >= cap - used) {
            return false;
        }
        used += (size_t)k;
    }
    return true;
}

bool wui_tk_debug_path(
    const wui_tk_widget *root,
    const wui_tk_widget *widget,
    char *buf,
    size_t cap) {
    if (!buf || cap < 2u || !in_tree(root, widget)) {
        return false;
    }
    const wui_tk_widget *overlay = overlay_of(root, widget);
    if (!overlay) {
        return path_below(root, widget, buf, cap);
    }
    const wui_tk_surface *surface = root_surface(root);
    size_t index = 0u;
    size_t count = wui_tk_surface_overlay_count(surface);
    for (size_t i = 0u; i < count; i++) {
        if (wui_tk_surface_overlay_at(surface, i) == overlay) {
            index = i;
        }
    }
    int k = snprintf(buf, cap, "~%zu", index);
    if (k < 0 || (size_t)k >= cap) {
        return false;
    }
    char rest[200];
    if (!path_below(overlay, widget, rest, sizeof(rest))) {
        return false;
    }
    if (strcmp(rest, "/") == 0) {
        return true;
    }
    size_t used = (size_t)k;
    if (used + strlen(rest) >= cap) {
        return false;
    }
    snprintf(buf + used, cap - used, "%s", rest);
    return true;
}

static bool matches_class(const char *classes, const char *name) {
    size_t length = strlen(name);
    for (const char *p = classes; *p;) {
        p += strspn(p, " \t\r\n\f");
        size_t token = strcspn(p, " \t\r\n\f");
        if (token && token == length && memcmp(p, name, length) == 0) {
            return true;
        }
        p += token;
    }
    return false;
}

static const wui_tk_widget *find_by(
    const wui_tk_widget *w,
    char kind,
    const char *name) {
    if (!w || w->impl.destroyed) {
        return NULL;
    }
    const char *have = kind == '.' ? w->impl.style_class
                     : kind == '#' ? w->impl.style_id
                     : kind == '@' ? w->impl.debug_key
                                   : wui_tk_debug_type_name(w);
    if (have && (strcmp(have, name) == 0 || (kind == '.' && matches_class(have, name)))) {
        return w;
    }
    for (const wui_tk_widget *c = w->first_child; c; c = c->next_sibling) {
        const wui_tk_widget *hit = find_by(c, kind, name);
        if (hit) {
            return hit;
        }
    }
    return NULL;
}

static const wui_tk_widget *find_by_path(
    const wui_tk_widget *w,
    const char *selector) {
    if (selector[0] == '/') {
        const char *p = selector + 1;
        while (*p) {
            char *end = NULL;
            long i = strtol(p, &end, 10);
            if (end == p || i < 0) {
                return NULL;
            }
            const wui_tk_widget *c = w->first_child;
            while (c && i--) {
                c = c->next_sibling;
            }
            if (!c) {
                return NULL;
            }
            w = c;
            p = (*end == '/') ? end + 1 : end;
            if (*end && *end != '/') {
                return NULL;
            }
        }
        return w;
    }
    return w;
}

const wui_tk_widget *wui_tk_debug_find(
    const wui_tk_widget *root,
    const char *selector) {
    if (!root || !selector || !*selector) {
        return NULL;
    }
    if (selector[0] == '/') {
        return find_by_path(root, selector);
    }
    if (selector[0] == '~') {
        char *end = NULL;
        unsigned long index = strtoul(selector + 1, &end, 10);
        if (end == selector + 1 || (*end && *end != '/')) {
            return NULL;
        }
        const wui_tk_widget *overlay = wui_tk_surface_overlay_at(root_surface(root), index);
        if (!overlay) {
            return NULL;
        }
        return find_by_path(overlay, *end ? end : "/");
    }
    if (selector[0] == '0' && (selector[1] == 'x' || selector[1] == 'X')) {
        char *end = NULL;
        unsigned long long addr = strtoull(selector, &end, 16);
        if (*end) {
            return NULL;
        }
        const wui_tk_widget *w = (const wui_tk_widget *)(uintptr_t)addr;
        return in_tree(root, w) ? w : NULL;
    }
    char kind = (selector[0] == '.' || selector[0] == '#' || selector[0] == '@')
        ? selector[0]
        : 0;
    const char *name = kind ? selector + 1 : selector;
    for (size_t i = 0u;; i++) {
        const wui_tk_widget *top = top_at(root, i);
        if (!top) {
            return NULL;
        }
        const wui_tk_widget *hit = find_by(top, kind, name);
        if (hit) {
            return hit;
        }
    }
}

static bool part_is_region(const wui_tk_debug_part_item *part) {
    return strcmp(part->name, "content") != 0;
}

static bool part_hit(const wui_tk_widget *w, wui_tk_vec2i p, bool *has_parts) {
    wui_tk_debug_parts parts = {0};
    wui_tk_debug_collect_parts(w, &parts);
    *has_parts = false;
    bool hit = false;
    for (int32_t i = 0; i < parts.n; i++) {
        if (!part_is_region(&parts.items[i])) {
            continue;
        }
        *has_parts = true;
        if (wui_tk_rect2i_contains(parts.items[i].rect, p)) {
            hit = true;
            break;
        }
    }
    wui_tk_debug_parts_free(&parts);
    return hit;
}

static bool occupies(const wui_tk_widget *w, wui_tk_vec2i p) {
    if (!wui_tk_rect2i_contains(w->bounds, p)) {
        return false;
    }
    bool has_parts = false;
    return part_hit(w, p, &has_parts) || !has_parts;
}

const wui_tk_widget *wui_tk_debug_widget_at(
    const wui_tk_widget *root,
    wui_tk_vec2i p) {
    wui_tk_surface *surface = root ? (wui_tk_surface *)root_surface(root) : NULL;
    if (surface && wui_tk_surface_root(surface) == root) {
        wui_tk_widget *hit = wui_tk_surface_hit_test(surface, p);
        if (hit) {
            return hit;
        }
    }
    if (!root || root->impl.destroyed || root->impl.hidden ||
        root->impl.pointer_transparent) {
        return NULL;
    }
    if (!wui_tk_widget_clips(root) ||
        wui_tk_rect2i_contains(wui_tk_widget_clip_rect(root), p)) {
        for (const wui_tk_widget *c = root->last_child; c; c = c->prev_sibling) {
            const wui_tk_widget *hit = wui_tk_debug_widget_at(c, p);
            if (hit) {
                return hit;
            }
        }
    }
    return occupies(root, p) ? root : NULL;
}

const wui_tk_widget *wui_tk_debug_op_owner(
    const wui_tk_debug_view *view,
    int32_t op_index) {
    const wui_tk_scene *s = view ? view->scene : NULL;
    if (!s) {
        return NULL;
    }
    for (int32_t i = (int32_t)s->scope_count - 1; i >= 0; i--) {
        const wui_tk_scene_scope *sc = &s->scopes[i];
        const wui_tk_widget *owner = (const wui_tk_widget *)sc->owner;
        if (owner && op_index >= (int32_t)sc->first_op && op_index < (int32_t)sc->end_op) {
            return in_tree(view->root, owner) ? owner : NULL;
        }
    }
    return NULL;
}

static bool owned_by(
    const wui_tk_debug_view *view,
    int32_t op_index,
    const wui_tk_widget *filter) {
    if (!filter) {
        return true;
    }
    for (const wui_tk_widget *w = wui_tk_debug_op_owner(view, op_index);
         w; w = w->parent) {
        if (w == filter) {
            return true;
        }
    }
    return false;
}

wui_tk_rect2i wui_tk_debug_text_box(
    const wui_tk_scene *scene,
    const wui_tk_scene_op *op) {
    if (wui_tk_scene_op_is_text_run_px(op)) {
        return op->bounds_px;
    }
    return wui_tk_scene_grid_text_box(scene, op);
}

/* Returns true for the scene text ops that the debug views inspect: cell-grid text and
 * pixel-space proportional text runs. */
static bool is_px_text_op(const wui_tk_scene_op *op) {
    return op->kind == WUI_TK_OP_GRID_TEXT || wui_tk_scene_op_is_text_run_px(op);
}

static const char *op_kind_name(const wui_tk_scene_op *op) {
    switch (op->kind) {
    case WUI_TK_OP_PUSH_CLIP:
        return "push_clip";
    case WUI_TK_OP_POP_CLIP:
        return "pop_clip";
    case WUI_TK_OP_RECT:
        return (op->corner_radii[0] > 0.0f || op->corner_radii[1] > 0.0f ||
                op->corner_radii[2] > 0.0f || op->corner_radii[3] > 0.0f)
            ? "rounded_rect"
            : "rect";
    case WUI_TK_OP_BLEND_RECT:
        return "blend_rect";
    case WUI_TK_OP_CIRCLE:
        return "circle";
    case WUI_TK_OP_SHADOW:
        return "shadow";
    case WUI_TK_OP_IMAGE:
        return "image";
    case WUI_TK_OP_PATH:
        return "path";
    case WUI_TK_OP_LINEAR_GRADIENT:
        return "linear_gradient";
    case WUI_TK_OP_RADIAL_GRADIENT:
        return "radial_gradient";
    case WUI_TK_OP_GRID_TEXT:
    case WUI_TK_OP_TEXT_RUN:
        return "text";
    case WUI_TK_OP_GRID_SLOT:
        return "grid_slot";
    case WUI_TK_OP_WAVY_UNDERLINE:
        return "wavy_underline";
    default:
        return "?";
    }
}

static bool op_is_fill(const wui_tk_scene_op *op) {
    return op->kind == WUI_TK_OP_RECT ||
           (op->kind == WUI_TK_OP_BLEND_RECT && op->opacity > 0u);
}

static void write_color(wui_tk_json_writer *j, uint32_t argb) {
    char buf[12];
    snprintf(buf, sizeof(buf), "#%08x", argb);
    wui_tk_json_str(j, buf);
}

static void write_path(
    wui_tk_json_writer *j,
    const wui_tk_debug_view *view,
    const wui_tk_widget *w) {
    char path[256];
    if (wui_tk_debug_path(view->root, w, path, sizeof(path))) {
        wui_tk_json_str(j, path);
    } else {
        wui_tk_json_null(j);
    }
}

static void write_ref(
    wui_tk_json_writer *j,
    const wui_tk_debug_view *view,
    const wui_tk_widget *w) {
    if (!w) {
        wui_tk_json_null(j);
        return;
    }
    wui_tk_json_obj_begin(j);
    wui_tk_json_key(j, "type");
    wui_tk_json_str(j, wui_tk_debug_type_name(w));
    wui_tk_json_key(j, "path");
    write_path(j, view, w);
    wui_tk_json_key(j, "addr");
    wui_tk_json_hex(j, (uintptr_t)w);
    wui_tk_json_obj_end(j);
}

static void op_range(
    const wui_tk_debug_view *view,
    const wui_tk_widget *w,
    int32_t *first,
    int32_t *end) {
    *first = -1;
    *end = -1;
    const wui_tk_scene *s = view->scene;
    if (!s) {
        return;
    }
    for (uint32_t i = 0u; i < s->scope_count; i++) {
        if (s->scopes[i].owner == w) {
            *first = (int32_t)s->scopes[i].first_op;
            *end = (int32_t)s->scopes[i].end_op;
            return;
        }
    }
}

static void write_widget_head(
    wui_tk_json_writer *j,
    const wui_tk_debug_view *view,
    const wui_tk_widget *w) {
    wui_tk_json_key(j, "type");
    wui_tk_json_str(j, wui_tk_debug_type_name(w));
    wui_tk_json_key(j, "path");
    write_path(j, view, w);
    wui_tk_json_key(j, "addr");
    wui_tk_json_hex(j, (uintptr_t)w);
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
    if (w->impl.style_tag) {
        wui_tk_json_key(j, "tag");
        wui_tk_json_str(j, w->impl.style_tag);
    }
    wui_tk_json_key(j, "bounds");
    wui_tk_json_rect(j, w->bounds);
    wui_tk_json_key(j, "layout_bounds");
    wui_tk_json_obj_begin(j);
    wui_tk_json_key(j, "x");
    wui_tk_json_double(j, w->layout_bounds.x);
    wui_tk_json_key(j, "y");
    wui_tk_json_double(j, w->layout_bounds.y);
    wui_tk_json_key(j, "width");
    wui_tk_json_double(j, w->layout_bounds.width);
    wui_tk_json_key(j, "height");
    wui_tk_json_double(j, w->layout_bounds.height);
    wui_tk_json_obj_end(j);
    wui_tk_json_key(j, "measured");
    wui_tk_json_vec(j, w->measured_size);
    if (wui_tk_widget_scroll_axes(w) != 0u) {
        wui_tk_json_key(j, "scroll");
        wui_tk_json_vec(j, wui_tk_widget_scroll_offset(w));
    }

    wui_tk_json_key(j, "flags");
    wui_tk_json_arr_begin(j);
    const wui_tk_surface *surface = view->surface;
    if (surface && wui_tk_surface_focused(surface) == w) {
        wui_tk_json_str(j, "focused");
    }
    if (surface && wui_tk_surface_captured(surface) == w) {
        wui_tk_json_str(j, "captured");
    }
    if (w->impl.focusable) {
        wui_tk_json_str(j, "can_focus");
    }
    if (w->impl.hidden) {
        wui_tk_json_str(j, "hidden");
    }
    if (w->impl.destroyed) {
        wui_tk_json_str(j, "destroyed");
    }
    if (!w->impl.style_valid) {
        wui_tk_json_str(j, "style_stale");
    }
    if (w->ops && w->ops->clip_children) {
        wui_tk_json_str(j, "clip_children");
    }
    if (w->impl.modal) {
        wui_tk_json_str(j, "modal");
    }
    if (w->impl.pointer_transparent) {
        wui_tk_json_str(j, "pointer_transparent");
    }
    if (surface && w->impl.surface != surface) {
        wui_tk_json_str(j, "foreign_surface");
    }
    wui_tk_json_arr_end(j);

    wui_tk_json_key(j, "dirty");
    wui_tk_json_arr_begin(j);
    if (w->impl.invalidation & WUI_TK_WIDGET_INVALIDATE_MEASURE) {
        wui_tk_json_str(j, "measure");
    }
    if (w->impl.invalidation & WUI_TK_WIDGET_INVALIDATE_LAYOUT) {
        wui_tk_json_str(j, "layout");
    }
    wui_tk_json_arr_end(j);

    int32_t first = -1, end = -1;
    op_range(view, w, &first, &end);
    if (first >= 0) {
        wui_tk_json_key(j, "ops");
        wui_tk_json_arr_begin(j);
        wui_tk_json_int(j, first);
        wui_tk_json_int(j, end);
        wui_tk_json_arr_end(j);
    }
}

static void write_tree_node(
    wui_tk_json_writer *j,
    const wui_tk_debug_view *view,
    const wui_tk_widget *w,
    int32_t depth,
    int32_t max_depth) {
    wui_tk_json_obj_begin(j);
    write_widget_head(j, view, w);
    if (w->first_child) {
        wui_tk_json_key(j, "children");
        if (max_depth >= 0 && depth >= max_depth) {
            wui_tk_json_int(j, (int64_t)w->impl.child_count);
        } else {
            wui_tk_json_arr_begin(j);
            for (const wui_tk_widget *c = w->first_child; c; c = c->next_sibling) {
                write_tree_node(j, view, c, depth + 1, max_depth);
            }
            wui_tk_json_arr_end(j);
        }
    }
    if (view && w == view->root) {
        const wui_tk_surface *surface = root_surface(w);
        size_t count = wui_tk_surface_overlay_count(surface);
        if (count > 0u && !(max_depth >= 0 && depth >= max_depth)) {
            wui_tk_json_key(j, "overlays");
            wui_tk_json_arr_begin(j);
            for (size_t i = 0u; i < count; i++) {
                write_tree_node(
                    j, view, wui_tk_surface_overlay_at(surface, i),
                    depth + 1, max_depth);
            }
            wui_tk_json_arr_end(j);
        }
    }
    wui_tk_json_obj_end(j);
}

void wui_tk_debug_write_tree(
    wui_tk_json_writer *j,
    const wui_tk_debug_view *view,
    const wui_tk_widget *start,
    int32_t max_depth) {
    if (!start && view) {
        start = view->root;
    }
    if (!view || !start || !in_tree(view->root, start)) {
        wui_tk_json_null(j);
        return;
    }
    write_tree_node(j, view, start, 0, max_depth);
}

static void write_css_value(
    wui_tk_json_writer *j,
    wui_tk_css_value v,
    float basis,
    const wui_tk_css_scale_ctx *scale) {
    if (v.unit == WUI_TK_CSS_UNIT_GROW) {
        wui_tk_json_str(j, "grow");
        return;
    }
    if (v.unit == WUI_TK_CSS_UNIT_AUTO) {
        wui_tk_json_str(j, "auto");
        return;
    }
    if (v.unit == WUI_TK_CSS_UNIT_MAX_CONTENT) {
        wui_tk_json_str(j, "max-content");
        return;
    }
    wui_tk_json_int(j, wui_tk_css_resolve_int(v, basis, 0.0f, scale, false));
}

static void write_style(wui_tk_json_writer *j, const wui_tk_widget *w) {
    const wui_tk_css_style *s = &w->style;
    const wui_tk_css_scale_ctx *scale = &w->style_scale;
    wui_tk_vec2i basis = w->parent
        ? wui_tk_rect2i_size(w->parent->bounds)
        : wui_tk_rect2i_size(w->bounds);

    wui_tk_json_obj_begin(j);
    wui_tk_json_key(j, "scale");
    wui_tk_json_obj_begin(j);
    wui_tk_json_key(j, "dpi");
    wui_tk_json_double(j, scale->dpi_scale);
    wui_tk_json_key(j, "cell_w");
    wui_tk_json_double(j, scale->cell_w);
    wui_tk_json_key(j, "cell_h");
    wui_tk_json_double(j, scale->cell_h);
    wui_tk_json_key(j, "font_size");
    wui_tk_json_double(j, scale->font_size);
    wui_tk_json_obj_end(j);
    wui_tk_json_key(j, "width");
    write_css_value(j, s->width, (float)basis.x, scale);
    wui_tk_json_key(j, "height");
    write_css_value(j, s->height, (float)basis.y, scale);
    wui_tk_json_key(j, "min_width");
    write_css_value(j, s->min_width, (float)basis.x, scale);
    wui_tk_json_key(j, "min_height");
    write_css_value(j, s->min_height, (float)basis.y, scale);
    wui_tk_json_key(j, "max_width");
    write_css_value(j, s->max_width, (float)basis.x, scale);
    wui_tk_json_key(j, "max_height");
    write_css_value(j, s->max_height, (float)basis.y, scale);
    wui_tk_json_key(j, "padding");
    wui_tk_json_insets(j, wui_tk_css_resolve_insets(s->padding, wui_tk_rect2i_size(w->bounds), scale, false));
    wui_tk_json_key(j, "margin");
    wui_tk_json_insets(j, wui_tk_css_resolve_insets(s->margin, basis, scale, false));
    wui_tk_json_key(j, "gap");
    write_css_value(j, s->gap, (float)w->bounds.width, scale);
    if (s->has_flags & WUI_TK_CSS_HAS_FLEX_DIRECTION) {
        wui_tk_json_key(j, "flex_direction");
        wui_tk_json_str(j, s->flex_direction == WUI_TK_CSS_FLEX_COLUMN ? "column" : "row");
    }
    if (s->has_flags & WUI_TK_CSS_HAS_ALIGN_ITEMS) {
        static const char *const names[] = { "stretch", "start", "center", "end" };
        wui_tk_json_key(j, "align_items");
        wui_tk_json_str(j, (unsigned)s->align_items < 4u ? names[s->align_items] : "?");
    }
    if (s->has_flags & WUI_TK_CSS_HAS_JUSTIFY_CONTENT) {
        static const char *const names[] = { "start", "center", "end", "space-between", "space-around", "space-evenly" };
        wui_tk_json_key(j, "justify_content");
        wui_tk_json_str(j, (unsigned)s->justify_content < 6u ? names[s->justify_content] : "?");
    }
    if (s->has_flags & WUI_TK_CSS_HAS_BG_COLOR) {
        wui_tk_json_key(j, "background");
        write_color(j, wui_tk_color_to_argb32(s->bg_color));
    }
    if (s->has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) {
        wui_tk_json_key(j, "color");
        write_color(j, wui_tk_color_to_argb32(s->text_color));
    }
    if (s->has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) {
        wui_tk_json_key(j, "border_color");
        write_color(j, wui_tk_color_to_argb32(s->border_color));
    }
    wui_tk_json_key(j, "border_width");
    write_css_value(j, s->border_width, 0.0f, scale);
    wui_tk_json_key(j, "border_radius");
    write_css_value(j, s->border_radius, 0.0f, scale);
    if (s->has_flags & WUI_TK_CSS_HAS_OPACITY) {
        wui_tk_json_key(j, "opacity");
        wui_tk_json_double(j, s->opacity);
    }
    wui_tk_ui_font font;
    wui_tk_widget_font(w, NULL, 0u, &font);
    wui_tk_json_key(j, "font");
    wui_tk_json_obj_begin(j);
    wui_tk_json_key(j, "proportional");
    wui_tk_json_bool(j, font.session != NULL);
    if (font.session) {
        wui_tk_json_key(j, "family");
        wui_tk_json_str(j, font.style.family ? font.style.family : "");
        wui_tk_json_key(j, "size");
        wui_tk_json_double(j, font.style.size_px);
        wui_tk_json_key(j, "weight");
        wui_tk_json_int(j, (int32_t)font.style.weight);
        wui_tk_json_key(j, "italic");
        wui_tk_json_bool(j, font.style.italic);
    }
    wui_tk_json_key(j, "line_height");
    wui_tk_json_int(j, font.line_h);
    wui_tk_json_obj_end(j);
    wui_tk_json_obj_end(j);
}

static void write_parts(wui_tk_json_writer *j, const wui_tk_debug_parts *parts) {
    wui_tk_json_arr_begin(j);
    for (int32_t i = 0; i < parts->n; i++) {
        const wui_tk_debug_part_item *p = &parts->items[i];
        wui_tk_json_obj_begin(j);
        wui_tk_json_key(j, "name");
        wui_tk_json_str(j, p->name);
        if (p->index >= 0) {
            wui_tk_json_key(j, "index");
            wui_tk_json_int(j, p->index);
        }
        wui_tk_json_key(j, "rect");
        wui_tk_json_rect(j, p->rect);
        if (p->text) {
            wui_tk_json_key(j, "text");
            wui_tk_json_str(j, p->text);
        }
        wui_tk_json_obj_end(j);
    }
    wui_tk_json_arr_end(j);
}

static void write_op(
    wui_tk_json_writer *j,
    const wui_tk_debug_view *view,
    int32_t index,
    bool with_owner) {
    const wui_tk_scene *s = view->scene;
    const wui_tk_scene_op *op = &s->ops[index];
    wui_tk_json_obj_begin(j);
    wui_tk_json_key(j, "i");
    wui_tk_json_int(j, index);
    wui_tk_json_key(j, "kind");
    wui_tk_json_str(j, op_kind_name(op));
    wui_tk_json_key(j, "rect");
    wui_tk_json_rect(j, op->bounds_px);
    switch (op->kind) {
    case WUI_TK_OP_PUSH_CLIP:
    case WUI_TK_OP_POP_CLIP:
        break;
    case WUI_TK_OP_TEXT_RUN:
        if (wui_tk_scene_op_is_text_run_px(op)) {
            wui_tk_scene_text_run_info info;
            if (wui_tk_scene_text_run_get(s, op, &info)) {
                wui_tk_json_key(j, "text");
                wui_tk_json_strn(j, info.text.data, info.text.len);
                wui_tk_json_key(j, "box");
                wui_tk_json_rect(j, op->bounds_px);
                wui_tk_json_key(j, "family");
                wui_tk_json_strn(j, info.family.data, info.family.len);
                wui_tk_json_key(j, "role");
                wui_tk_json_int(j, info.role);
                wui_tk_json_key(j, "weight");
                wui_tk_json_int(j, info.weight ? info.weight : 400u);
                wui_tk_json_key(j, "italic");
                wui_tk_json_bool(j, info.italic);
                wui_tk_json_key(j, "size");
                wui_tk_json_double(j, (double)info.size_px);
                if (info.line_height_px > 0.0f) {
                    wui_tk_json_key(j, "line_height");
                    wui_tk_json_double(j, (double)info.line_height_px);
                }
                if (info.wrap_width_px > 0.0f) {
                    wui_tk_json_key(j, "wrap_width");
                    wui_tk_json_double(j, (double)info.wrap_width_px);
                }
            }
            wui_tk_json_key(j, "color");
            write_color(j, wui_tk_color_to_argb32(op->color0));
            break;
        }
        /* fall through */
    case WUI_TK_OP_GRID_TEXT: {
        wui_tk_str text = wui_tk_scene_op_text(s, op);
        wui_tk_json_key(j, "text");
        wui_tk_json_strn(j, text.data, text.len);
        wui_tk_json_key(j, "box");
        wui_tk_json_rect(j, wui_tk_debug_text_box(s, op));
        wui_tk_json_key(j, "advance");
        wui_tk_json_int(j, op->grid_text.advance);
        wui_tk_json_key(j, "cell_h");
        wui_tk_json_int(j, op->grid_text.cell_h);
        if (op->grid_text.flags) {
            wui_tk_json_key(j, "flags");
            wui_tk_json_int(j, op->grid_text.flags);
        }
        wui_tk_json_key(j, "color");
        write_color(j, wui_tk_color_to_argb32(op->color0));
        break;
    }
    case WUI_TK_OP_GRID_SLOT:
        wui_tk_json_key(j, "slot");
        wui_tk_json_int(j, (int64_t)op->data_offset);
        break;
    default:
        wui_tk_json_key(j, "color");
        write_color(j, wui_tk_color_to_argb32(op->color0));
        if (op->kind == WUI_TK_OP_WAVY_UNDERLINE) {
            wui_tk_json_key(j, "half_period");
            wui_tk_json_int(j, op->wave.half_period);
            wui_tk_json_key(j, "steps");
            wui_tk_json_int(j, op->wave.steps);
        }
        if (op->kind == WUI_TK_OP_BLEND_RECT || op->kind == WUI_TK_OP_CIRCLE) {
            wui_tk_json_key(j, "alpha");
            wui_tk_json_int(j, op->opacity);
        }
        int32_t radius = wui_tk_css_float_to_int(op->corner_radii[0], false);
        if (radius) {
            wui_tk_json_key(j, "radius");
            wui_tk_json_int(j, radius);
        }
        if (op->kind == WUI_TK_OP_SHADOW) {
            wui_tk_json_key(j, "blur");
            wui_tk_json_int(j, wui_tk_css_float_to_int(op->stroke_width, false));
        }
        break;
    }
    if (with_owner) {
        wui_tk_json_key(j, "owner");
        write_ref(j, view, wui_tk_debug_op_owner(view, index));
    }
    wui_tk_json_obj_end(j);
}

void wui_tk_debug_write_widget(
    wui_tk_json_writer *j,
    const wui_tk_debug_view *view,
    const wui_tk_widget *w) {
    if (!view || !w || !in_tree(view->root, w)) {
        wui_tk_json_null(j);
        return;
    }
    wui_tk_json_obj_begin(j);
    write_widget_head(j, view, w);
    wui_tk_json_key(j, "parent");
    write_ref(j, view, w == view->root ? NULL : w->parent);
    wui_tk_json_key(j, "child_count");
    wui_tk_json_int(j, (int64_t)w->impl.child_count);
    wui_tk_json_key(j, "style");
    write_style(j, w);

    wui_tk_debug_parts parts = {0};
    wui_tk_debug_collect_parts(w, &parts);
    wui_tk_json_key(j, "parts");
    write_parts(j, &parts);
    wui_tk_debug_parts_free(&parts);

    wui_tk_json_key(j, "text");
    wui_tk_json_arr_begin(j);
    if (view->scene) {
        for (uint32_t i = 0u; i < view->scene->op_count; i++) {
            if (is_px_text_op(&view->scene->ops[i]) &&
                owned_by(view, (int32_t)i, w)) {
                write_op(j, view, (int32_t)i, false);
            }
        }
    }
    wui_tk_json_arr_end(j);
    wui_tk_json_obj_end(j);
}

void wui_tk_debug_write_hit(
    wui_tk_json_writer *j,
    const wui_tk_debug_view *view,
    wui_tk_vec2i p) {
    if (!view || !view->root) {
        wui_tk_json_null(j);
        return;
    }
    const wui_tk_widget *target = wui_tk_debug_widget_at(view->root, p);
    wui_tk_json_obj_begin(j);
    wui_tk_json_key(j, "point");
    wui_tk_json_vec(j, p);
    wui_tk_json_key(j, "target");
    write_ref(j, view, target);

    wui_tk_json_key(j, "stack");
    wui_tk_json_arr_begin(j);
    const wui_tk_widget *chain[64];
    int32_t n = 0;
    for (const wui_tk_widget *w = target; w && n < 64; w = w->parent) {
        chain[n++] = w;
        if (w == view->root) {
            break;
        }
    }
    wui_tk_debug_parts parts = {0};
    while (n--) {
        const wui_tk_widget *w = chain[n];
        wui_tk_json_obj_begin(j);
        wui_tk_json_key(j, "type");
        wui_tk_json_str(j, wui_tk_debug_type_name(w));
        wui_tk_json_key(j, "path");
        write_path(j, view, w);
        wui_tk_json_key(j, "bounds");
        wui_tk_json_rect(j, w->bounds);
        wui_tk_debug_collect_parts(w, &parts);
        wui_tk_json_key(j, "parts");
        wui_tk_json_arr_begin(j);
        for (int32_t i = 0; i < parts.n; i++) {
            const wui_tk_debug_part_item *part = &parts.items[i];
            if (!wui_tk_rect2i_contains(part->rect, p)) {
                continue;
            }
            wui_tk_json_obj_begin(j);
            wui_tk_json_key(j, "name");
            wui_tk_json_str(j, part->name);
            if (part->index >= 0) {
                wui_tk_json_key(j, "index");
                wui_tk_json_int(j, part->index);
            }
            wui_tk_json_key(j, "rect");
            wui_tk_json_rect(j, part->rect);
            wui_tk_json_obj_end(j);
        }
        wui_tk_json_arr_end(j);
        wui_tk_json_obj_end(j);
    }
    wui_tk_debug_parts_free(&parts);
    wui_tk_json_arr_end(j);

    wui_tk_json_key(j, "ops");
    wui_tk_json_arr_begin(j);
    if (view->scene) {
        int32_t shown = 0;
        for (int32_t i = (int32_t)view->scene->op_count - 1; i >= 0 && shown < 8; i--) {
            const wui_tk_scene_op *op = &view->scene->ops[i];
            if (op->kind == WUI_TK_OP_PUSH_CLIP ||
                op->kind == WUI_TK_OP_POP_CLIP) {
                continue;
            }
            wui_tk_rect2i r = is_px_text_op(op)
                ? wui_tk_debug_text_box(view->scene, op)
                : op->bounds_px;
            if (!wui_tk_rect2i_contains(r, p)) {
                continue;
            }
            write_op(j, view, i, true);
            shown++;
        }
    }
    wui_tk_json_arr_end(j);
    wui_tk_json_obj_end(j);
}

void wui_tk_debug_write_scene(
    wui_tk_json_writer *j,
    const wui_tk_debug_view *view,
    const wui_tk_widget *filter) {
    const wui_tk_scene *s = view ? view->scene : NULL;
    if (!s) {
        wui_tk_json_null(j);
        return;
    }
    wui_tk_json_obj_begin(j);
    wui_tk_json_key(j, "valid");
    wui_tk_json_bool(j, wui_tk_scene_is_valid(s));
    wui_tk_json_key(j, "n_ops");
    wui_tk_json_int(j, (int64_t)s->op_count);
    wui_tk_json_key(j, "n_scopes");
    wui_tk_json_int(j, (int64_t)s->scope_count);
    wui_tk_json_key(j, "text_len");
    wui_tk_json_uint(j, s->text_len);
    wui_tk_json_key(j, "overflow");
    wui_tk_json_bool(j, s->overflow != 0u);
    wui_tk_json_key(j, "bounds");
    wui_tk_json_rect(j, wui_tk_scene_bounds_px(s));
    wui_tk_json_key(j, "ops");
    wui_tk_json_arr_begin(j);
    for (int32_t i = 0; i < (int32_t)s->op_count; i++) {
        if (owned_by(view, i, filter)) {
            write_op(j, view, i, true);
        }
    }
    wui_tk_json_arr_end(j);
    wui_tk_json_obj_end(j);
}

static bool rect_contains_text_start(wui_tk_rect2i r, wui_tk_rect2i box) {
    wui_tk_vec2i c = {
        .x = box.x,
        .y = wui_tk_sat_i32((int64_t)box.y + box.height / 2),
    };
    return wui_tk_rect2i_contains(r, c);
}

static bool rect_covers(wui_tk_rect2i a, wui_tk_rect2i b) {
    wui_tk_vec2i ae = wui_tk_rect2i_end(a);
    wui_tk_vec2i be = wui_tk_rect2i_end(b);
    return b.x >= a.x && b.y >= a.y && be.x <= ae.x && be.y <= ae.y;
}

static bool text_surface(
    const wui_tk_debug_view *view,
    int32_t index,
    const wui_tk_widget *owner,
    const wui_tk_debug_parts *parts,
    wui_tk_rect2i box,
    wui_tk_rect2i *out) {
    const wui_tk_scene *s = view->scene;
    int64_t row_max = (int64_t)box.height * 3;
    bool found = false;
    for (int pass = 0; pass < 2 && !found; pass++) {
        for (int32_t i = 0; parts && i < parts->n; i++) {
            wui_tk_rect2i r = parts->items[i].rect;
            if (r.height < box.height || r.height > row_max) {
                continue;
            }
            bool holds = (pass == 0)
                ? rect_covers(r, box)
                : rect_contains_text_start(r, box);
            if (!holds) {
                continue;
            }
            if (!found || (int64_t)r.width * r.height < (int64_t)out->width * out->height) {
                *out = r;
                found = true;
            }
        }
    }
    if (found) {
        return true;
    }
    for (int32_t i = index - 1; i >= 0; i--) {
        const wui_tk_scene_op *op = &s->ops[i];
        wui_tk_rect2i r = op->bounds_px;
        if (!op_is_fill(op) || r.width < box.height ||
            r.height < box.height || r.height > row_max ||
            !rect_contains_text_start(r, box)) {
            continue;
        }
        if (owner && wui_tk_debug_op_owner(view, i) != owner) {
            continue;
        }
        *out = r;
        return true;
    }
    if (owner && owner->bounds.height >= box.height &&
        owner->bounds.height <= row_max &&
        rect_contains_text_start(owner->bounds, box)) {
        *out = owner->bounds;
        return true;
    }
    return false;
}

static int32_t push_lint(
    wui_tk_debug_lint *out,
    int32_t cap,
    int32_t n,
    wui_tk_debug_lint finding) {
    if (out && n < cap) {
        out[n] = finding;
    }
    return n + 1;
}

int32_t wui_tk_debug_lint_scene(
    const wui_tk_debug_view *view,
    wui_tk_debug_lint *out,
    int32_t cap) {
    if (!view || !view->scene) {
        return 0;
    }
    const wui_tk_scene *s = view->scene;
    wui_tk_debug_parts parts = {0};
    const wui_tk_widget *parts_owner = NULL;
    bool parts_valid = false;
    wui_tk_centering_tolerance tol = wui_tk_centering_tolerance_for_scale(1.0f);
    int32_t v_center_limit = (int32_t)(tol.vertical * 4.0f + 0.5f);
    int32_t n = 0;

    for (int32_t i = 0; i < (int32_t)s->op_count; i++) {
        const wui_tk_scene_op *op = &s->ops[i];
        if (!is_px_text_op(op) ||
            (op->kind == WUI_TK_OP_GRID_TEXT && op->grid_text.cell_h <= 0)) {
            continue;
        }
        wui_tk_rect2i box = wui_tk_debug_text_box(s, op);
        if (wui_tk_rect2i_is_empty(box)) {
            continue;
        }
        const wui_tk_widget *owner = wui_tk_debug_op_owner(view, i);
        if (!parts_valid || owner != parts_owner) {
            wui_tk_debug_collect_parts(owner, &parts);
            parts_owner = owner;
            parts_valid = true;
        }

        wui_tk_rect2i surface = {0};
        if (text_surface(view, i, owner, &parts, box, &surface)) {
            int64_t top = (int64_t)box.y - surface.y;
            int64_t bottom = (int64_t)wui_tk_rect2i_end(surface).y - wui_tk_rect2i_end(box).y;
            int64_t diff = top - bottom;
            if (llabs((long long)diff) > v_center_limit) {
                n = push_lint(out, cap, n, (wui_tk_debug_lint){
                    .kind = WUI_TK_DEBUG_LINT_V_CENTER,
                    .op = i,
                    .other_op = -1,
                    .owner = owner,
                    .text_box = box,
                    .surface = surface,
                    .offset = wui_tk_sat_i32(diff / 2),
                });
            }
            int64_t over_r = (int64_t)wui_tk_rect2i_end(box).x - wui_tk_rect2i_end(surface).x;
            int64_t over_l = (int64_t)surface.x - box.x;
            int64_t over = over_r > over_l ? over_r : over_l;
            if (over > 0) {
                n = push_lint(out, cap, n, (wui_tk_debug_lint){
                    .kind = WUI_TK_DEBUG_LINT_OVERFLOW,
                    .op = i,
                    .other_op = -1,
                    .owner = owner,
                    .text_box = box,
                    .surface = surface,
                    .offset = wui_tk_sat_i32(over),
                });
            }
        }

        for (int32_t k = 0; k < i; k++) {
            const wui_tk_scene_op *prev = &s->ops[k];
            if (!is_px_text_op(prev) ||
                wui_tk_debug_op_owner(view, k) != owner) {
                continue;
            }
            wui_tk_rect2i pb = wui_tk_debug_text_box(s, prev);
            wui_tk_rect2i ov = wui_tk_rect2i_intersect(
                pb, wui_tk_rect2i_make(INT_MIN / 2, box.y, INT_MAX, box.height));
            int32_t min_h = pb.height < box.height ? pb.height : box.height;
            if ((int64_t)ov.height * 2 < min_h) {
                continue;
            }
            int64_t d2 = (2 * (int64_t)box.y + box.height) - (2 * (int64_t)pb.y + pb.height);
            if (llabs((long long)d2) > 2) {
                n = push_lint(out, cap, n, (wui_tk_debug_lint){
                    .kind = WUI_TK_DEBUG_LINT_ROW,
                    .op = i,
                    .other_op = k,
                    .owner = owner,
                    .text_box = box,
                    .surface = pb,
                    .offset = wui_tk_sat_i32(d2 / 2),
                });
            }
            break;
        }
    }
    wui_tk_debug_parts_free(&parts);
    return n;
}

static const char *lint_kind_name(wui_tk_debug_lint_kind kind) {
    switch (kind) {
    case WUI_TK_DEBUG_LINT_V_CENTER:
        return "v-center";
    case WUI_TK_DEBUG_LINT_OVERFLOW:
        return "overflow";
    case WUI_TK_DEBUG_LINT_ROW:
        return "row";
    }
    return "?";
}

static wui_tk_debug_lint *lint_all(const wui_tk_debug_view *view, int32_t *n) {
    *n = wui_tk_debug_lint_scene(view, NULL, 0);
    wui_tk_debug_lint *found = *n > 0 ? (wui_tk_debug_lint *)calloc((size_t)*n, sizeof(*found)) : NULL;
    if (!found) {
        *n = 0;
    } else {
        wui_tk_debug_lint_scene(view, found, *n);
    }
    return found;
}

void wui_tk_debug_write_lint(
    wui_tk_json_writer *j,
    const wui_tk_debug_view *view) {
    int32_t n = 0;
    wui_tk_debug_lint *found = lint_all(view, &n);
    wui_tk_json_obj_begin(j);
    wui_tk_json_key(j, "count");
    wui_tk_json_int(j, n);
    wui_tk_json_key(j, "findings");
    wui_tk_json_arr_begin(j);
    for (int32_t i = 0; i < n; i++) {
        const wui_tk_debug_lint *f = &found[i];
        const wui_tk_scene_op *op = &view->scene->ops[f->op];
        wui_tk_str text = wui_tk_scene_op_text(view->scene, op);
        wui_tk_json_obj_begin(j);
        wui_tk_json_key(j, "kind");
        wui_tk_json_str(j, lint_kind_name((wui_tk_debug_lint_kind)f->kind));
        wui_tk_json_key(j, "op");
        wui_tk_json_int(j, f->op);
        wui_tk_json_key(j, "text");
        wui_tk_json_strn(j, text.data, text.len);
        wui_tk_json_key(j, "owner");
        write_ref(j, view, f->owner);
        wui_tk_json_key(j, "box");
        wui_tk_json_rect(j, f->text_box);
        wui_tk_json_key(j, f->kind == WUI_TK_DEBUG_LINT_ROW ? "other_box" : "surface");
        wui_tk_json_rect(j, f->surface);
        if (f->other_op >= 0) {
            const wui_tk_scene_op *o = &view->scene->ops[f->other_op];
            wui_tk_str ot = wui_tk_scene_op_text(view->scene, o);
            wui_tk_json_key(j, "other_op");
            wui_tk_json_int(j, f->other_op);
            wui_tk_json_key(j, "other_text");
            wui_tk_json_strn(j, ot.data, ot.len);
        }
        wui_tk_json_key(j, "offset");
        wui_tk_json_int(j, f->offset);
        wui_tk_json_obj_end(j);
    }
    wui_tk_json_arr_end(j);
    wui_tk_json_obj_end(j);
    free(found);
}

#define OV_BOUNDS_ALPHA 170u
#define OV_BAND_ALPHA   70u

static const uint32_t OV_DEPTH_COLORS[] = {
    0x3FA9F5u, 0xF5A623u, 0x7ED321u, 0xBD10E0u, 0x50E3C2u, 0xF8E71Cu,
};
#define OV_MARGIN  0xF6B26Bu
#define OV_PADDING 0x93C47Du
#define OV_CONTENT 0x6FA8DCu
#define OV_TEXT    0x00E5FFu
#define OV_RECT    0xFF4FD8u
#define OV_PART    0xFFD400u
#define OV_LINT    0xFF3B30u

typedef struct overlay_ctx {
    wui_tk_scene *scene;
    int32_t line;
} overlay_ctx;

static void ov_fill(
    overlay_ctx *o,
    wui_tk_rect2i r,
    uint32_t rgb,
    uint8_t alpha) {
    if (!wui_tk_rect2i_is_empty(r)) {
        (void)wui_tk_scene_add_blend_rect_px(
            o->scene, r, wui_tk_color_from_argb32(rgb), alpha);
    }
}

static void ov_outline(
    overlay_ctx *o,
    wui_tk_rect2i r,
    uint32_t rgb,
    uint8_t alpha,
    int32_t t) {
    (void)wui_tk_scene_add_rect_stroke_px(
        o->scene, r, t,
        wui_tk_color_from_argb32(((uint32_t)alpha << 24) | (rgb & 0x00FFFFFFu)));
}

static void ov_band(
    overlay_ctx *o,
    wui_tk_rect2i outer,
    wui_tk_rect2i inner,
    uint32_t rgb,
    uint8_t alpha) {
    inner = wui_tk_rect2i_intersect(inner, outer);
    if (wui_tk_rect2i_is_empty(inner)) {
        ov_fill(o, outer, rgb, alpha);
        return;
    }
    wui_tk_vec2i oe = wui_tk_rect2i_end(outer);
    wui_tk_vec2i ie = wui_tk_rect2i_end(inner);
    ov_fill(o, wui_tk_rect2i_from_corners(wui_tk_rect2i_pos(outer), (wui_tk_vec2i){ .x = oe.x, .y = inner.y }), rgb, alpha);
    ov_fill(o, wui_tk_rect2i_from_corners((wui_tk_vec2i){ .x = outer.x, .y = ie.y }, oe), rgb, alpha);
    ov_fill(o, wui_tk_rect2i_from_corners((wui_tk_vec2i){ .x = outer.x, .y = inner.y }, (wui_tk_vec2i){ .x = inner.x, .y = ie.y }), rgb, alpha);
    ov_fill(o, wui_tk_rect2i_from_corners((wui_tk_vec2i){ .x = ie.x, .y = inner.y }, (wui_tk_vec2i){ .x = oe.x, .y = ie.y }), rgb, alpha);
}

static wui_tk_rect2i widget_content(
    const wui_tk_widget *w,
    const wui_tk_debug_parts *parts) {
    for (int32_t i = 0; i < parts->n; i++) {
        if (strcmp(parts->items[i].name, "content") == 0) {
            return parts->items[i].rect;
        }
    }
    wui_tk_insets2i pad = wui_tk_css_resolve_insets(
        w->style.padding, wui_tk_rect2i_size(w->bounds), &w->style_scale, true);
    return wui_tk_rect2i_apply_insets(
        wui_tk_rect2i_apply_insets(w->bounds, pad),
        wui_tk_widget_border_insets(w));
}

static void ov_box(
    overlay_ctx *o,
    const wui_tk_widget *w,
    const wui_tk_debug_parts *parts) {
    wui_tk_vec2i basis = w->parent
        ? wui_tk_rect2i_size(w->parent->bounds)
        : wui_tk_rect2i_size(w->bounds);
    wui_tk_insets2i m = wui_tk_css_resolve_insets(
        w->style.margin, basis, &w->style_scale, true);
    wui_tk_rect2i outer = wui_tk_rect2i_make(
        wui_tk_sat_i32((int64_t)w->bounds.x - m.left),
        wui_tk_sat_i32((int64_t)w->bounds.y - m.top),
        wui_tk_sat_i32((int64_t)w->bounds.width + m.left + m.right),
        wui_tk_sat_i32((int64_t)w->bounds.height + m.top + m.bottom));
    wui_tk_rect2i content = widget_content(w, parts);
    ov_band(o, outer, w->bounds, OV_MARGIN, OV_BAND_ALPHA);
    ov_band(o, w->bounds, content, OV_PADDING, OV_BAND_ALPHA);
    ov_fill(o, content, OV_CONTENT, OV_BAND_ALPHA);
}

static void ov_label(
    overlay_ctx *o,
    const wui_tk_debug_view *view,
    const wui_tk_widget *w,
    const wui_tk_debug_part_item *part,
    wui_tk_grid_text_style style) {
    char path[64];
    if (!wui_tk_debug_path(view->root, w, path, sizeof(path))) {
        snprintf(path, sizeof(path), "?");
    }
    char text[160];
    int len;
    if (part) {
        len = snprintf(
            text, sizeof(text), " %s %s %s[%d] %dx%d @%d,%d ",
            wui_tk_debug_type_name(w), path, part->name, part->index,
            part->rect.width, part->rect.height, part->rect.x, part->rect.y);
    } else {
        len = snprintf(
            text, sizeof(text), " %s %s %dx%d @%d,%d ",
            wui_tk_debug_type_name(w), path, w->bounds.width,
            w->bounds.height, w->bounds.x, w->bounds.y);
    }
    if (len <= 0) {
        return;
    }
    if ((size_t)len >= sizeof(text)) {
        len = (int)sizeof(text) - 1;
    }

    wui_tk_rect2i anchor = part ? part->rect : w->bounds;
    wui_tk_vec2i view_size = wui_tk_rect2i_size(view->root->bounds);
    wui_tk_rect2i box = wui_tk_rect2i_make(
        anchor.x,
        wui_tk_rect2i_end(anchor).y,
        wui_tk_sat_i32((int64_t)len * style.advance),
        style.cell_h);
    if ((int64_t)box.y + box.height > view_size.y) {
        box.y = wui_tk_sat_i32((int64_t)anchor.y - box.height);
    }
    if (box.y < 0) {
        box.y = 0;
    }
    if ((int64_t)box.x + box.width > view_size.x) {
        box.x = wui_tk_sat_i32((int64_t)view_size.x - box.width);
    }
    if (box.x < 0) {
        box.x = 0;
    }
    (void)wui_tk_scene_add_blend_rect_px(
        o->scene, box, wui_tk_color_from_argb32(0x101014u), 225u);
    (void)wui_tk_scene_add_grid_text_px(
        o->scene, box, style,
        wui_tk_color_from_argb32(0xFFFFFFFFu),
        wui_tk_str_from(text, (size_t)len));
}

bool wui_tk_debug_overlay_append(
    wui_tk_scene *scene,
    const wui_tk_debug_view *view,
    const wui_tk_debug_overlay *overlay) {
    if (!scene || !view || !view->root || !overlay || !overlay->flags ||
        !wui_tk_scene_is_valid(scene)) {
        return true;
    }
    const wui_tk_css_scale_ctx *scale = &view->root->style_scale;
    overlay_ctx o = {
        .scene = scene,
        .line = wui_tk_px(scale->dpi_scale, 1),
    };
    unsigned flags = overlay->flags;

    const wui_tk_scene *built = view->scene ? view->scene : scene;
    int32_t built_ops = (int32_t)built->op_count;
    wui_tk_debug_lint *found = NULL;
    int32_t n_lint = 0;
    if (flags & WUI_TK_DEBUG_OVERLAY_LINT) {
        wui_tk_debug_view lint_view = *view;
        lint_view.scene = built;
        found = lint_all(&lint_view, &n_lint);
    }

    if (flags & WUI_TK_DEBUG_OVERLAY_BOUNDS) {
        for (uint32_t i = 0u; i < built->scope_count; i++) {
            const wui_tk_scene_scope *sc = &built->scopes[i];
            const wui_tk_widget *w = (const wui_tk_widget *)sc->owner;
            if (!w || !in_tree(view->root, w) || w == view->root) {
                continue;
            }
            uint32_t rgb = OV_DEPTH_COLORS[(unsigned)sc->depth %
                (sizeof(OV_DEPTH_COLORS) / sizeof(OV_DEPTH_COLORS[0]))];
            ov_outline(&o, w->bounds, rgb, OV_BOUNDS_ALPHA, o.line);
        }
    }

    if (flags & WUI_TK_DEBUG_OVERLAY_TEXT) {
        for (int32_t i = 0; i < built_ops; i++) {
            const wui_tk_scene_op *op = &built->ops[i];
            if (!is_px_text_op(op)) {
                continue;
            }
            wui_tk_rect2i box = wui_tk_debug_text_box(built, op);
            wui_tk_rect2i op_rect = op->bounds_px;
            if (op_rect.height > box.height || op_rect.width > box.width) {
                ov_outline(&o, op_rect, OV_RECT, 150u, o.line);
            }
            ov_outline(&o, box, OV_TEXT, 200u, o.line);
        }
    }

    for (int32_t i = 0; i < n_lint; i++) {
        ov_outline(&o, found[i].surface, OV_LINT, 110u, o.line);
        ov_outline(&o, found[i].text_box, OV_LINT, 230u, wui_tk_sat_i32((int64_t)2 * o.line));
    }
    free(found);

    const wui_tk_widget *focus = NULL;
    if (overlay->selected && in_tree(view->root, overlay->selected)) {
        focus = overlay->selected;
    } else if (overlay->has_pointer) {
        focus = wui_tk_debug_widget_at(view->root, overlay->pointer);
    }

    if (focus) {
        wui_tk_debug_parts parts = {0};
        wui_tk_debug_collect_parts(focus, &parts);
        bool has_regions = false;
        for (int32_t i = 0; i < parts.n; i++) {
            has_regions |= part_is_region(&parts.items[i]);
        }
        if ((flags & WUI_TK_DEBUG_OVERLAY_BOX) && !has_regions) {
            ov_box(&o, focus, &parts);
        }
        const wui_tk_debug_part_item *hovered = NULL;
        if (flags & WUI_TK_DEBUG_OVERLAY_PARTS) {
            for (int32_t i = 0; i < parts.n; i++) {
                const wui_tk_debug_part_item *p = &parts.items[i];
                bool under = overlay->has_pointer &&
                             wui_tk_rect2i_contains(p->rect, overlay->pointer);
                if (under && (!hovered ||
                              (int64_t)p->rect.width * p->rect.height <
                              (int64_t)hovered->rect.width * hovered->rect.height)) {
                    hovered = p;
                }
                ov_outline(&o, p->rect, OV_PART, 120u, o.line);
            }
            if (hovered) {
                ov_outline(&o, hovered->rect, OV_PART, 255u, wui_tk_sat_i32((int64_t)2 * o.line));
            }
        }
        ov_outline(&o, focus->bounds, 0xFFFFFFu, 230u, o.line);
        if (flags & WUI_TK_DEBUG_OVERLAY_LABEL) {
            ov_label(&o, view, focus, hovered, wui_tk_widget_text_style(scale));
        }
        wui_tk_debug_parts_free(&parts);
    }
    return !o.scene->overflow;
}
