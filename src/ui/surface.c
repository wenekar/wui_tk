/* Retained widget surface managing hit testing, focus, dispatch, and scene building. */

#include "ui/ui_internal.h"

#ifdef WUI_TK_ENABLE_ACCESSIBILITY
#  include <accesskit.h>
#endif

#include <stdlib.h>
#include <string.h>

static void surf_attach_tree(struct wui_tk_widget *w, struct wui_tk_surface *s) {
    if (!w) return;
    w->surface = s;
    w->style_valid = 0u;
    for (struct wui_tk_widget *c = w->first_child; c; c = c->next_sibling) {
        surf_attach_tree(c, s);
    }
}

struct wui_tk_surface *wui_tk_surface_create(const wui_tk_surface_host *host) {
    struct wui_tk_surface *s = (struct wui_tk_surface *)calloc(1u, sizeof(*s));
    if (!s) {
        return NULL;
    }
    if (host) {
        s->host = *host;
    }
    s->palette = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    s->metrics = wui_tk_metrics_default(1.0f);
    s->viewport = wui_tk_vec2i_make(800, 600);
    wui_tk_style_ctx_init(&s->style_ctx);
    return s;
}

void wui_tk_surface_destroy(struct wui_tk_surface *surface) {
    if (!surface) {
        return;
    }
    if (surface->root) {
        surf_attach_tree(surface->root, NULL);
        surface->root = NULL;
    }
    wui_tk_style_ctx_destroy(&surface->style_ctx);
    free(surface);
}

bool wui_tk_surface_set_root(struct wui_tk_surface *surface, struct wui_tk_widget *root) {
    if (!surface) {
        return false;
    }
    if (surface->root == root) {
        return true;
    }
    if (surface->root) {
        surf_attach_tree(surface->root, NULL);
    }
    surface->focused = NULL;
    surface->hovered = NULL;
    surface->captured = NULL;
    surface->root = root;
    if (root) {
        surf_attach_tree(root, surface);
        wui_tk_widget_invalidate_layout(root);
    }
    return true;
}

struct wui_tk_widget *wui_tk_surface_root(const struct wui_tk_surface *surface) {
    return surface ? surface->root : NULL;
}

void wui_tk_surface_set_sheet(struct wui_tk_surface *surface, const wui_tk_css_sheet *sheet) {
    if (!surface) {
        return;
    }
    wui_tk_style_ctx_set_sheet(&surface->style_ctx, sheet);
}

void wui_tk_surface_set_overlay_sheet(struct wui_tk_surface *surface, const wui_tk_css_sheet *sheet) {
    if (!surface) {
        return;
    }
    wui_tk_style_ctx_set_overlay(&surface->style_ctx, sheet);
}

void wui_tk_surface_set_theme(
    struct wui_tk_surface *surface,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_font_system *fonts) {
    if (!surface) {
        return;
    }
    surface->palette = palette ? *palette : wui_tk_palette_preset(WUI_TK_THEME_DARK);
    surface->metrics = (metrics && metrics->scale > 0.0f && metrics->body_size > 0.0f)
        ? *metrics
        : wui_tk_metrics_default(metrics ? metrics->scale : 1.0f);
    surface->fonts = fonts;
    wui_tk_css_scale_ctx sc = surface->style_ctx.scale;
    sc.dpi_scale = surface->metrics.scale;
    wui_tk_style_ctx_set_scale(&surface->style_ctx, sc);
    if (surface->root) {
        wui_tk_widget_invalidate_layout(surface->root);
    }
}

void wui_tk_surface_set_scale(struct wui_tk_surface *surface, wui_tk_css_scale_ctx scale) {
    if (!surface) {
        return;
    }
    wui_tk_style_ctx_set_scale(&surface->style_ctx, scale);
    if (scale.dpi_scale > 0.0f) {
        surface->metrics = wui_tk_metrics_default(scale.dpi_scale);
    }
    if (surface->root) {
        wui_tk_widget_invalidate_layout(surface->root);
    }
}

void wui_tk_surface_resize(struct wui_tk_surface *surface, wui_tk_vec2i viewport) {
    if (!surface) {
        return;
    }
    if (viewport.x < 0) viewport.x = 0;
    if (viewport.y < 0) viewport.y = 0;
    if (!wui_tk_vec2i_eq(surface->viewport, viewport)) {
        surface->viewport = viewport;
        if (surface->root) {
            wui_tk_widget_invalidate_layout(surface->root);
        }
    }
}

wui_tk_vec2i wui_tk_surface_viewport(const struct wui_tk_surface *surface) {
    return surface ? surface->viewport : wui_tk_vec2i_make(0, 0);
}

static struct wui_tk_widget *surf_hit_recursive(struct wui_tk_widget *w, wui_tk_vec2i pos) {
    if (!w || w->hidden || w->destroyed) {
        return NULL;
    }
    if (!wui_tk_rect2i_contains(w->bounds, pos)) {
        return NULL;
    }
    for (struct wui_tk_widget *c = w->last_child; c; c = c->prev_sibling) {
        struct wui_tk_widget *hit = surf_hit_recursive(c, pos);
        if (hit) {
            return hit;
        }
    }
    return w;
}

struct wui_tk_widget *wui_tk_surface_hit_test(struct wui_tk_surface *surface, wui_tk_vec2i pos) {
    if (!surface || !surface->root) {
        return NULL;
    }
    wui_tk_surface_prepare(surface);
    return surf_hit_recursive(surface->root, pos);
}

static void surf_set_hover(struct wui_tk_surface *s, struct wui_tk_widget *next) {
    if (s->hovered == next) {
        return;
    }
    if (s->hovered) {
        wui_tk_widget_set_pseudo(s->hovered, WUI_TK_CSS_PSEUDO_HOVER, false);
        wui_tk_ui_event leave;
        memset(&leave, 0, sizeof(leave));
        leave.kind = WUI_TK_EVENT_POINTER;
        leave.time_ms = s->now_ms;
        leave.data.pointer.kind = WUI_TK_POINTER_LEAVE;
        (void)wui_tk_widget_dispatch_event(s->hovered, &leave);
    }
    s->hovered = next;
    if (s->hovered) {
        wui_tk_widget_set_pseudo(s->hovered, WUI_TK_CSS_PSEUDO_HOVER, true);
    }
}

static bool surf_bubble_event(struct wui_tk_widget *target, const wui_tk_ui_event *ev) {
    for (struct wui_tk_widget *w = target; w; w = w->parent) {
        if (wui_tk_widget_dispatch_event(w, ev)) {
            return true;
        }
    }
    return false;
}

bool wui_tk_surface_dispatch(struct wui_tk_surface *surface, const wui_tk_ui_event *event) {
    if (!surface || !event || !surface->root) {
        return false;
    }
    surface->now_ms = event->time_ms;
    wui_tk_surface_prepare(surface);

    if (event->kind == WUI_TK_EVENT_POINTER) {
        const wui_tk_pointer_event *p = &event->data.pointer;
        if (p->kind == WUI_TK_POINTER_LEAVE) {
            surf_set_hover(surface, NULL);
            return true;
        }

        struct wui_tk_widget *hit = surf_hit_recursive(surface->root, p->pos);
        surf_set_hover(surface, hit);

        struct wui_tk_widget *target = surface->captured ? surface->captured : hit;
        if (p->kind == WUI_TK_POINTER_PRESS && p->button == WUI_TK_MOUSE_LEFT) {
            if (hit && hit->focusable && !hit->disabled) {
                wui_tk_surface_focus(surface, hit);
            } else if (!hit) {
                wui_tk_surface_focus(surface, NULL);
            }
            surface->captured = hit;
            if (surface->captured) {
                wui_tk_widget_set_pseudo(surface->captured, WUI_TK_CSS_PSEUDO_ACTIVE, true);
            }
            target = surface->captured;
        } else if (p->kind == WUI_TK_POINTER_RELEASE && p->button == WUI_TK_MOUSE_LEFT) {
            struct wui_tk_widget *cap = surface->captured;
            if (cap) {
                wui_tk_widget_set_pseudo(cap, WUI_TK_CSS_PSEUDO_ACTIVE, false);
                surface->captured = NULL;
                target = cap;
            }
        }
        return target ? surf_bubble_event(target, event) : false;
    }

    if (event->kind == WUI_TK_EVENT_KEY || event->kind == WUI_TK_EVENT_TEXT) {
        struct wui_tk_widget *target = surface->focused ? surface->focused : surface->root;
        return surf_bubble_event(target, event);
    }

    return surf_bubble_event(surface->root, event);
}

bool wui_tk_surface_tick(struct wui_tk_surface *surface, uint64_t now_ms) {
    if (!surface) {
        return false;
    }
    surface->now_ms = now_ms;
    return false;
}

void wui_tk_surface_prepare(struct wui_tk_surface *surface) {
    if (!surface || !surface->root) {
        return;
    }
    wui_tk_style_ctx_apply(&surface->style_ctx, surface->root, surface->now_ms);
    wui_tk_layout_run(surface->root, surface->viewport);
}

static void surf_paint_recursive(struct wui_tk_widget *w, wui_tk_scene *scene) {
    if (!w || w->hidden || w->destroyed) {
        return;
    }
    bool clip = (w->ops && w->ops->clip_children) ||
                ((w->style.has_flags & WUI_TK_CSS_HAS_OVERFLOW) != 0u &&
                 w->style.overflow != WUI_TK_CSS_OVERFLOW_VISIBLE);
    bool pushed_clip = false;
    if (clip && !wui_tk_rect2i_is_empty(w->bounds)) {
        wui_tk_rect2f cb = wui_tk_rect2f_make(
            (float)w->bounds.x, (float)w->bounds.y,
            (float)w->bounds.width, (float)w->bounds.height);
        if (wui_tk_scene_push_clip(scene, cb, true) == WUI_TK_OK) {
            pushed_clip = true;
        }
    }

    if (w->ops && w->ops->paint) {
        w->ops->paint(w, scene);
    }
    for (struct wui_tk_widget *c = w->first_child; c; c = c->next_sibling) {
        surf_paint_recursive(c, scene);
    }

    if (pushed_clip) {
        (void)wui_tk_scene_pop_clip(scene);
    }
}

wui_tk_status wui_tk_surface_build_scene(struct wui_tk_surface *surface, wui_tk_scene *scene) {
    if (!surface || !scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_surface_prepare(surface);
    wui_tk_rect2f vp = wui_tk_rect2f_make(
        0.0f, 0.0f, (float)surface->viewport.x, (float)surface->viewport.y);
    wui_tk_status st = wui_tk_scene_reset(scene, vp);
    if (st != WUI_TK_OK) {
        return st;
    }
    if (surface->root) {
        surf_paint_recursive(surface->root, scene);
    }
    return scene->overflow ? WUI_TK_ERR_OVERFLOW : WUI_TK_OK;
}

wui_tk_cursor wui_tk_surface_cursor(const struct wui_tk_surface *surface) {
    if (!surface) {
        return WUI_TK_CURSOR_ARROW;
    }
    const struct wui_tk_widget *w = surface->captured ? surface->captured : surface->hovered;
    if (w && (w->style.has_flags & WUI_TK_CSS_HAS_CURSOR) != 0u) {
        return (wui_tk_cursor)w->style.cursor;
    }
    if (w && w->kind == WUI_TK_NODE_INPUT) {
        return WUI_TK_CURSOR_TEXT_INPUT;
    }
    if (w && (w->kind == WUI_TK_NODE_BUTTON || w->kind == WUI_TK_NODE_CHECKBOX || w->kind == WUI_TK_NODE_DROPDOWN)) {
        return WUI_TK_CURSOR_HAND;
    }
    return WUI_TK_CURSOR_ARROW;
}

struct wui_tk_widget *wui_tk_surface_focused(const struct wui_tk_surface *surface) {
    return surface ? surface->focused : NULL;
}

void wui_tk_surface_focus(struct wui_tk_surface *surface, struct wui_tk_widget *widget) {
    if (!surface) {
        return;
    }
    if (widget && widget->surface != surface) {
        return;
    }
    if (surface->focused == widget) {
        return;
    }
    if (surface->focused) {
        wui_tk_widget_set_pseudo(surface->focused, WUI_TK_CSS_PSEUDO_FOCUS, false);
        wui_tk_ui_event fout;
        memset(&fout, 0, sizeof(fout));
        fout.kind = WUI_TK_EVENT_FOCUS_OUT;
        fout.time_ms = surface->now_ms;
        (void)wui_tk_widget_dispatch_event(surface->focused, &fout);
    }
    surface->focused = widget;
    if (surface->focused) {
        wui_tk_widget_set_pseudo(surface->focused, WUI_TK_CSS_PSEUDO_FOCUS, true);
        wui_tk_ui_event fin;
        memset(&fin, 0, sizeof(fin));
        fin.kind = WUI_TK_EVENT_FOCUS_IN;
        fin.time_ms = surface->now_ms;
        (void)wui_tk_widget_dispatch_event(surface->focused, &fin);
    }
}
