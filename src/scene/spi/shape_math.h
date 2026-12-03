/* Internal shape and Gaussian shadow coverage math adapted from wsap-framework. */

#ifndef WUI_TK_SCENE_SHAPE_MATH_H
#define WUI_TK_SCENE_SHAPE_MATH_H

#ifndef WUI_TK_SHAPE_FN
#define WUI_TK_SHAPE_FN static inline
#endif

#ifndef WUI_TK_SHAPE_SQRT
#include <math.h>
#define WUI_TK_SHAPE_SQRT(x) sqrtf(x)
#define WUI_TK_SHAPE_EXP(x) expf(x)
#endif

WUI_TK_SHAPE_FN int wui_tk_shape_quantize(float v) {
    if (!(v > 0.0f)) {
        return 0;
    }
    if (v >= 1.0f) {
        return 255;
    }
    return (int)(v * 255.0f + 0.5f);
}

WUI_TK_SHAPE_FN int wui_tk_shape_corner_cov(float dx, float dy, float r) {
    float d2 = dx * dx + dy * dy;
    float in = r - 1.0f;
    float out = r + 1.0f;
    if (in > 0.0f && d2 <= in * in) {
        return 255;
    }
    if (d2 >= out * out) {
        return 0;
    }
    return wui_tk_shape_quantize(r + 0.5f - WUI_TK_SHAPE_SQRT(d2));
}

WUI_TK_SHAPE_FN int wui_tk_shape_rrect_cov(float x, float y, float x0, float y0,
                                           float w, float h, float r) {
    float ctl_x = x0 + r;
    float ctl_y = y0 + r;
    float ctr_x = x0 + w - r - 1.0f;
    float cbl_y = y0 + h - r - 1.0f;
    float lo_x = ctl_x <= ctr_x ? ctl_x : ctr_x;
    float hi_x = ctl_x <= ctr_x ? ctr_x : ctl_x;
    float lo_y = ctl_y <= cbl_y ? ctl_y : cbl_y;
    float hi_y = ctl_y <= cbl_y ? cbl_y : ctl_y;
    if ((y >= lo_y && y <= hi_y) || (x >= lo_x && x <= hi_x)) {
        return 255;
    }
    float cx = x < lo_x ? lo_x : hi_x;
    float cy = y < lo_y ? lo_y : hi_y;
    return wui_tk_shape_corner_cov(x - cx, y - cy, r);
}

WUI_TK_SHAPE_FN int wui_tk_shape_circle_cov(float x, float y, float cx, float cy, float r) {
    return wui_tk_shape_corner_cov(x - cx, y - cy, r);
}

WUI_TK_SHAPE_FN float wui_tk_shape_phi(float z) {
    float x = (z < 0.0f ? -z : z) * 0.70710678f;
    float t = 1.0f / (1.0f + 0.3275911f * x);
    float poly = ((((1.061405429f * t - 1.453152027f) * t + 1.421413741f) * t -
                   0.284496736f) * t + 0.254829592f) * t;
    float half_erfc = 0.5f * poly * WUI_TK_SHAPE_EXP(-x * x);
    return z < 0.0f ? half_erfc : 1.0f - half_erfc;
}

WUI_TK_SHAPE_FN int wui_tk_shape_shadow_edge(int p, float sigma) {
    return wui_tk_shape_quantize(wui_tk_shape_phi(((float)p + 0.5f) / sigma));
}

WUI_TK_SHAPE_FN float wui_tk_shape_shadow_slice(float r, int k, int n) {
    return ((float)k + 0.5f) * (r / (float)n);
}

WUI_TK_SHAPE_FN float wui_tk_shape_shadow_row_term(float p, float v, float r, int n, float sigma) {
    float t = (p - v) / sigma;
    float norm = 1.0f / (sigma * WUI_TK_SHAPE_SQRT(6.28318530717958647692f));
    return norm * WUI_TK_SHAPE_EXP(-0.5f * t * t) * (r / (float)n);
}

WUI_TK_SHAPE_FN float wui_tk_shape_shadow_col_term(float p, float v, float r, float sigma) {
    float l = r - WUI_TK_SHAPE_SQRT(v * (2.0f * r - v));
    return wui_tk_shape_phi((p - l) / sigma);
}

WUI_TK_SHAPE_FN int wui_tk_shape_shadow_tile(float sum, float x, float y, float r, float sigma) {
    float tail = wui_tk_shape_phi((y - r) / sigma);
    return wui_tk_shape_quantize(sum + wui_tk_shape_phi(x / sigma) * tail);
}

#endif /* WUI_TK_SCENE_SHAPE_MATH_H */
