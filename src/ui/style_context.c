/* Cascading style context resolution and CSS color/opacity transition tracking. */

#include "ui/ui_internal.h"

#include <stdlib.h>
#include <string.h>

void wui_tk_style_ctx_init(wui_tk_style_context *ctx) {
    if (!ctx) {
        return;
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->generation = 1u;
    ctx->scale = wui_tk_css_scale_default();
}

void wui_tk_style_ctx_destroy(wui_tk_style_context *ctx) {
    if (!ctx) {
        return;
    }
    wui_tk_css_sheet_destroy(&ctx->merged_sheet);
    free(ctx->path);
    memset(ctx, 0, sizeof(*ctx));
}

void wui_tk_style_ctx_set_sheet(wui_tk_style_context *ctx, const wui_tk_css_sheet *sheet) {
    if (!ctx) {
        return;
    }
    ctx->host_sheet = sheet;
    ctx->merged_valid = 0u;
    ctx->generation++;
}

void wui_tk_style_ctx_set_overlay(wui_tk_style_context *ctx, const wui_tk_css_sheet *overlay) {
    if (!ctx) {
        return;
    }
    ctx->overlay_sheet = overlay;
    ctx->merged_valid = 0u;
    ctx->generation++;
}

void wui_tk_style_ctx_set_scale(wui_tk_style_context *ctx, wui_tk_css_scale_ctx scale) {
    if (!ctx) {
        return;
    }
    if (scale.dpi_scale > 0.0f) ctx->scale.dpi_scale = scale.dpi_scale;
    if (scale.cell_w > 0.0f) ctx->scale.cell_w = scale.cell_w;
    if (scale.cell_h > 0.0f) ctx->scale.cell_h = scale.cell_h;
    ctx->generation++;
}

static const wui_tk_css_sheet *style_ctx_effective_sheet(wui_tk_style_context *ctx) {
    if (!ctx->host_sheet && !ctx->overlay_sheet) {
        return NULL;
    }
    if (ctx->host_sheet && !ctx->overlay_sheet) {
        return ctx->host_sheet;
    }
    if (!ctx->host_sheet && ctx->overlay_sheet) {
        return ctx->overlay_sheet;
    }
    if (!ctx->merged_valid) {
        wui_tk_css_sheet_clear(&ctx->merged_sheet);
        (void)wui_tk_css_sheet_append(&ctx->merged_sheet, ctx->host_sheet);
        (void)wui_tk_css_sheet_append(&ctx->merged_sheet, ctx->overlay_sheet);
        ctx->merged_valid = 1u;
    }
    return &ctx->merged_sheet;
}

static wui_tk_css_element style_element_for(const struct wui_tk_widget *w) {
    wui_tk_css_element el;
    el.class_name = w->class_name ? wui_tk_cstr(w->class_name) : wui_tk_cstr(w->ops ? w->ops->default_class : NULL);
    el.id_name = wui_tk_cstr(w->id_name);
    el.tag_name = w->tag_name ? wui_tk_cstr(w->tag_name) : wui_tk_cstr(w->ops ? w->ops->default_tag : NULL);
    return el;
}

static void style_apply_recursive(
    wui_tk_style_context *ctx,
    const wui_tk_css_sheet *sheet,
    struct wui_tk_widget *w,
    size_t depth,
    uint64_t now_ms) {
    if (!w || w->destroyed) {
        return;
    }

    if (depth >= ctx->path_cap) {
        size_t next_cap = ctx->path_cap > 0u ? ctx->path_cap * 2u : 32u;
        wui_tk_css_element *next = (wui_tk_css_element *)realloc(
            ctx->path, next_cap * sizeof(wui_tk_css_element));
        if (next) {
            ctx->path = next;
            ctx->path_cap = next_cap;
        }
    }

    bool need_resolve = !w->style_valid || w->style_generation != ctx->generation;
    if (need_resolve) {
        wui_tk_css_style prev = w->style;
        wui_tk_css_element el = style_element_for(w);
        size_t anc_count = depth < ctx->path_cap ? depth : ctx->path_cap;
        wui_tk_css_style_resolve_node(
            sheet, &el, w->pseudo_flags, ctx->path, anc_count, &w->style);
        w->style_scale = ctx->scale;
        w->style_generation = ctx->generation;
        w->style_valid = 1u;

        if (!wui_tk_css_style_layout_eq(&prev, &w->style)) {
            w->invalidation |= (WUI_TK_INV_MEASURE | WUI_TK_INV_LAYOUT);
        }

        uint16_t dur_ms = 0u;
        if ((w->style.has_flags & WUI_TK_CSS_HAS_TRANSITION_DURATION) != 0u &&
            w->style.transition_duration > 0.0f) {
            float ms = w->style.transition_duration * 1000.0f;
            dur_ms = ms > 65535.0f ? 65535u : (uint16_t)(ms + 0.5f);
        }
        wui_tk_color_anim_retarget(
            &w->anim.bg, w->style.bg_color, (uint32_t)now_ms, dur_ms, WUI_TK_EASING_EASE_OUT_CUBIC);
        wui_tk_color_anim_retarget(
            &w->anim.border, w->style.border_color, (uint32_t)now_ms, dur_ms, WUI_TK_EASING_EASE_OUT_CUBIC);
        wui_tk_color_anim_retarget(
            &w->anim.text, w->style.text_color, (uint32_t)now_ms, dur_ms, WUI_TK_EASING_EASE_OUT_CUBIC);
        wui_tk_scalar_anim_retarget(
            &w->anim.opacity, wui_tk_css_effective_opacity(&w->style),
            (uint32_t)now_ms, dur_ms, WUI_TK_EASING_EASE_OUT_CUBIC);
    }

    if (depth < ctx->path_cap) {
        ctx->path[depth] = style_element_for(w);
    }
    for (struct wui_tk_widget *c = w->first_child; c; c = c->next_sibling) {
        style_apply_recursive(ctx, sheet, c, depth + 1u, now_ms);
    }
}

void wui_tk_style_ctx_apply(wui_tk_style_context *ctx, struct wui_tk_widget *root, uint64_t now_ms) {
    if (!ctx || !root) {
        return;
    }
    const wui_tk_css_sheet *sheet = style_ctx_effective_sheet(ctx);
    style_apply_recursive(ctx, sheet, root, 0u, now_ms);
}
