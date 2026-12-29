/* Public session text measurement helpers. Each helper converts physical pixel inputs to the
 * logical pixels of the session's role-based font system, measures through a font
 * descriptor at the style's device pixel ratio, and scales the results back, so the font
 * system keeps the device pixel ratio of the frame that its glyph atlas rasterizes for. */

#include "font/internal/font_system.h"
#include "font/internal/shared.h"

#include "wui_tk/font.h"
#include "wui_tk/str.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

/* Bounds a style's size so that its cap-height calibration glyph still fits the largest glyph
 * atlas (4096 pixels square) at a device pixel ratio of 2. */
#define TEXT_MAX_LOGICAL_SIZE_PX 2048.0f

static wui_tk_status text_prepare(wui_tk_font_session *session,
                                  const wui_tk_font_text_style *style,
                                  wui_tk_font_system **out_sys,
                                  wui_tk_font_desc *out_desc,
                                  float *out_dpr) {
    const wui_tk_font_text_style defaults = {0};
    const wui_tk_font_text_style *s = style ? style : &defaults;
    if ((uint32_t)s->role >= (uint32_t)WUI_TK_FONT_ROLE_COUNT || s->weight > 1000u ||
        !isfinite(s->size_px) || s->size_px < 0.0f ||
        !isfinite(s->device_pixel_ratio) || s->device_pixel_ratio < 0.0f) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    float dpr = s->device_pixel_ratio > 0.0f ? s->device_pixel_ratio : 1.0f;
    if (dpr < 0.5f) {
        dpr = 0.5f;
    } else if (dpr > 8.0f) {
        dpr = 8.0f;
    }
    float logical_size = s->size_px / dpr;
    if (!isfinite(logical_size) || logical_size > TEXT_MAX_LOGICAL_SIZE_PX) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_font_system *sys = wui_tk_font_shared_system(session);
    if (!sys) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    *out_desc = (wui_tk_font_desc){
        .role = (uint32_t)s->role,
        .weight = s->weight,
        .flags = s->italic ? (uint32_t)WUI_TK_FONT_DESC_ITALIC : 0u,
        .size_px = logical_size,
        .device_pixel_ratio = dpr,
        .family_list = wui_tk_cstr(s->family),
    };
    *out_sys = sys;
    *out_dpr = dpr;
    return WUI_TK_OK;
}

static bool text_valid(wui_tk_str text) {
    return text.len == 0u || text.data != NULL;
}

wui_tk_status wui_tk_font_get_text_metrics(wui_tk_font_session *session,
                                           const wui_tk_font_text_style *style,
                                           wui_tk_font_text_metrics *ametrics) {
    if (ametrics) {
        memset(ametrics, 0, sizeof(*ametrics));
    }
    if (!session || !ametrics) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_font_system *sys = NULL;
    wui_tk_font_desc desc;
    float dpr = 1.0f;
    wui_tk_status st = text_prepare(session, style, &sys, &desc, &dpr);
    if (st != WUI_TK_OK) {
        return st;
    }
    wui_tk_font_metrics m;
    st = wui_tk_font_get_metrics_desc(sys, &desc, &m);
    if (st != WUI_TK_OK) {
        return st;
    }
    ametrics->ascent_px = m.face_ascender_px * dpr;
    ametrics->descent_px = m.descender_px * dpr;
    ametrics->line_height_px = m.line_height_px * dpr;
    ametrics->cap_center_px = m.cap_center_px * dpr;
    ametrics->baseline_px = m.baseline_px * dpr;
    return WUI_TK_OK;
}

wui_tk_status wui_tk_font_measure_text_px(wui_tk_font_session *session,
                                          const wui_tk_font_text_style *style,
                                          wui_tk_str text,
                                          float wrap_width_px,
                                          wui_tk_font_text_extent *aextent) {
    if (aextent) {
        memset(aextent, 0, sizeof(*aextent));
    }
    if (!session || !aextent || !text_valid(text)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_font_system *sys = NULL;
    wui_tk_font_desc desc;
    float dpr = 1.0f;
    wui_tk_status st = text_prepare(session, style, &sys, &desc, &dpr);
    if (st != WUI_TK_OK) {
        return st;
    }
    float wrap = (isfinite(wrap_width_px) && wrap_width_px > 0.0f) ? wrap_width_px / dpr : 0.0f;
    wui_tk_text_bounds bounds;
    st = wui_tk_font_measure_text_desc(sys, &desc, text, wrap, &bounds);
    if (st != WUI_TK_OK) {
        return st;
    }
    aextent->width_px = bounds.width * dpr;
    aextent->height_px = bounds.height * dpr;
    aextent->line_count = bounds.line_count;
    return WUI_TK_OK;
}

wui_tk_status wui_tk_font_hit_test_text(wui_tk_font_session *session,
                                        const wui_tk_font_text_style *style,
                                        wui_tk_str text,
                                        float x_px,
                                        size_t *aoffset,
                                        float *acaret_x_px) {
    if (aoffset) {
        *aoffset = 0u;
    }
    if (acaret_x_px) {
        *acaret_x_px = 0.0f;
    }
    if (!session || !aoffset || !text_valid(text) || !isfinite(x_px)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_font_system *sys = NULL;
    wui_tk_font_desc desc;
    float dpr = 1.0f;
    wui_tk_status st = text_prepare(session, style, &sys, &desc, &dpr);
    if (st != WUI_TK_OK) {
        return st;
    }
    float caret_x = 0.0f;
    st = wui_tk_font_hit_test_desc(sys, &desc, text, x_px / dpr, aoffset, &caret_x);
    if (st != WUI_TK_OK) {
        return st;
    }
    if (acaret_x_px) {
        *acaret_x_px = caret_x * dpr;
    }
    return WUI_TK_OK;
}

wui_tk_status wui_tk_font_get_caret_x(wui_tk_font_session *session,
                                      const wui_tk_font_text_style *style,
                                      wui_tk_str text,
                                      size_t offset,
                                      float *ax_px) {
    if (ax_px) {
        *ax_px = 0.0f;
    }
    if (!session || !ax_px || !text_valid(text)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_font_system *sys = NULL;
    wui_tk_font_desc desc;
    float dpr = 1.0f;
    wui_tk_status st = text_prepare(session, style, &sys, &desc, &dpr);
    if (st != WUI_TK_OK) {
        return st;
    }
    float x = 0.0f;
    st = wui_tk_font_caret_x_desc(sys, &desc, text, offset, &x);
    if (st != WUI_TK_OK) {
        return st;
    }
    *ax_px = x * dpr;
    return WUI_TK_OK;
}

wui_tk_status wui_tk_font_fit_text(wui_tk_font_session *session,
                                   const wui_tk_font_text_style *style,
                                   wui_tk_str text,
                                   float max_width_px,
                                   size_t *alen,
                                   float *awidth_px) {
    if (alen) {
        *alen = 0u;
    }
    if (awidth_px) {
        *awidth_px = 0.0f;
    }
    if (!session || !alen || !text_valid(text) || !isfinite(max_width_px)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_font_system *sys = NULL;
    wui_tk_font_desc desc;
    float dpr = 1.0f;
    wui_tk_status st = text_prepare(session, style, &sys, &desc, &dpr);
    if (st != WUI_TK_OK) {
        return st;
    }
    float width = 0.0f;
    st = wui_tk_font_fit_text_desc(sys, &desc, text, max_width_px / dpr, alen, &width);
    if (st != WUI_TK_OK) {
        return st;
    }
    if (awidth_px) {
        *awidth_px = width * dpr;
    }
    return WUI_TK_OK;
}
