/* Zero-initialized 2D integer and floating-point geometry types and helpers. */

#ifndef WUI_TK_GEOM_H
#define WUI_TK_GEOM_H

#include "wui_tk/types.h"

#include <limits.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 2D signed 32-bit integer vector or size. Zero-initialized {0} is (0, 0). */
typedef struct wui_tk_vec2i {
    int32_t x;
    int32_t y;
} wui_tk_vec2i;

/* 2D single-precision floating-point vector or size. Zero-initialized {0} is (0, 0). */
typedef struct wui_tk_vec2f {
    float x;
    float y;
} wui_tk_vec2f;

/* Axis-aligned integer rectangle with origin (x, y) and extent (width, height).
 * Rectangles with width <= 0 or height <= 0 are empty. */
typedef struct wui_tk_rect2i {
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
} wui_tk_rect2i;

/* Axis-aligned floating-point rectangle with origin (x, y) and extent (width, height).
 * Rectangles with width <= 0 or height <= 0 are empty. */
typedef struct wui_tk_rect2f {
    float x;
    float y;
    float width;
    float height;
} wui_tk_rect2f;

/* Integer edge insets ordered clockwise from top: top, right, bottom, left. */
typedef struct wui_tk_insets2i {
    int32_t top;
    int32_t right;
    int32_t bottom;
    int32_t left;
} wui_tk_insets2i;

/* Floating-point edge insets ordered clockwise from top: top, right, bottom, left. */
typedef struct wui_tk_insets2f {
    float top;
    float right;
    float bottom;
    float left;
} wui_tk_insets2f;

/* Returns the smaller of two int32_t values. */
static inline int32_t wui_tk_min_i32(int32_t a, int32_t b) {
    return a < b ? a : b;
}

/* Returns the larger of two int32_t values. */
static inline int32_t wui_tk_max_i32(int32_t a, int32_t b) {
    return a > b ? a : b;
}

/* Clamps v to [lo, hi]. */
static inline int32_t wui_tk_clamp_i32(int32_t v, int32_t lo, int32_t hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

/* Saturates a 64-bit signed integer to the int32_t range. */
static inline int32_t wui_tk_sat_i32(int64_t v) {
    return v > INT32_MAX ? INT32_MAX : (v < INT32_MIN ? INT32_MIN : (int32_t)v);
}

/* Returns the smaller of two floats. */
static inline float wui_tk_min_f(float a, float b) {
    return a < b ? a : b;
}

/* Returns the larger of two floats. */
static inline float wui_tk_max_f(float a, float b) {
    return a > b ? a : b;
}

/* Clamps v to [lo, hi]. */
static inline float wui_tk_clamp_f(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

/* Constructs a wui_tk_vec2i from x and y. */
static inline wui_tk_vec2i wui_tk_vec2i_make(int32_t x, int32_t y) {
    wui_tk_vec2i v;
    v.x = x;
    v.y = y;
    return v;
}

/* Constructs a wui_tk_vec2i with both components set to val. */
static inline wui_tk_vec2i wui_tk_vec2i_splat(int32_t val) {
    return wui_tk_vec2i_make(val, val);
}

/* Returns true when a and b have equal components. */
static inline bool wui_tk_vec2i_eq(wui_tk_vec2i a, wui_tk_vec2i b) {
    return a.x == b.x && a.y == b.y;
}

/* Adds a and b with int32_t saturation. */
static inline wui_tk_vec2i wui_tk_vec2i_add(wui_tk_vec2i a, wui_tk_vec2i b) {
    return wui_tk_vec2i_make(wui_tk_sat_i32((int64_t)a.x + b.x),
                             wui_tk_sat_i32((int64_t)a.y + b.y));
}

/* Subtracts b from a with int32_t saturation. */
static inline wui_tk_vec2i wui_tk_vec2i_sub(wui_tk_vec2i a, wui_tk_vec2i b) {
    return wui_tk_vec2i_make(wui_tk_sat_i32((int64_t)a.x - b.x),
                             wui_tk_sat_i32((int64_t)a.y - b.y));
}

/* Returns component-wise minimum of a and b. */
static inline wui_tk_vec2i wui_tk_vec2i_min(wui_tk_vec2i a, wui_tk_vec2i b) {
    return wui_tk_vec2i_make(wui_tk_min_i32(a.x, b.x), wui_tk_min_i32(a.y, b.y));
}

/* Returns component-wise maximum of a and b. */
static inline wui_tk_vec2i wui_tk_vec2i_max(wui_tk_vec2i a, wui_tk_vec2i b) {
    return wui_tk_vec2i_make(wui_tk_max_i32(a.x, b.x), wui_tk_max_i32(a.y, b.y));
}

/* Clamps v component-wise to [lo, hi]. */
static inline wui_tk_vec2i wui_tk_vec2i_clamp(wui_tk_vec2i v, wui_tk_vec2i lo, wui_tk_vec2i hi) {
    return wui_tk_vec2i_make(wui_tk_clamp_i32(v.x, lo.x, hi.x),
                             wui_tk_clamp_i32(v.y, lo.y, hi.y));
}

/* Constructs a wui_tk_vec2f from x and y. */
static inline wui_tk_vec2f wui_tk_vec2f_make(float x, float y) {
    wui_tk_vec2f v;
    v.x = x;
    v.y = y;
    return v;
}

/* Constructs a wui_tk_vec2f with both components set to val. */
static inline wui_tk_vec2f wui_tk_vec2f_splat(float val) {
    return wui_tk_vec2f_make(val, val);
}

/* Returns true when a and b have exact equal components. */
static inline bool wui_tk_vec2f_eq(wui_tk_vec2f a, wui_tk_vec2f b) {
    return a.x == b.x && a.y == b.y;
}

/* Returns a + b. */
static inline wui_tk_vec2f wui_tk_vec2f_add(wui_tk_vec2f a, wui_tk_vec2f b) {
    return wui_tk_vec2f_make(a.x + b.x, a.y + b.y);
}

/* Returns a - b. */
static inline wui_tk_vec2f wui_tk_vec2f_sub(wui_tk_vec2f a, wui_tk_vec2f b) {
    return wui_tk_vec2f_make(a.x - b.x, a.y - b.y);
}

/* Returns v scaled by s. */
static inline wui_tk_vec2f wui_tk_vec2f_scale(wui_tk_vec2f v, float s) {
    return wui_tk_vec2f_make(v.x * s, v.y * s);
}

/* Returns component-wise minimum of a and b. */
static inline wui_tk_vec2f wui_tk_vec2f_min(wui_tk_vec2f a, wui_tk_vec2f b) {
    return wui_tk_vec2f_make(wui_tk_min_f(a.x, b.x), wui_tk_min_f(a.y, b.y));
}

/* Returns component-wise maximum of a and b. */
static inline wui_tk_vec2f wui_tk_vec2f_max(wui_tk_vec2f a, wui_tk_vec2f b) {
    return wui_tk_vec2f_make(wui_tk_max_f(a.x, b.x), wui_tk_max_f(a.y, b.y));
}

/* Clamps v component-wise to [lo, hi]. */
static inline wui_tk_vec2f wui_tk_vec2f_clamp(wui_tk_vec2f v, wui_tk_vec2f lo, wui_tk_vec2f hi) {
    return wui_tk_vec2f_make(wui_tk_clamp_f(v.x, lo.x, hi.x),
                             wui_tk_clamp_f(v.y, lo.y, hi.y));
}

/* Constructs a wui_tk_rect2i from origin and extent. */
static inline wui_tk_rect2i wui_tk_rect2i_make(int32_t x, int32_t y, int32_t width, int32_t height) {
    wui_tk_rect2i r;
    r.x = x;
    r.y = y;
    r.width = width;
    r.height = height;
    return r;
}

/* Constructs a wui_tk_rect2i from position and size vectors. */
static inline wui_tk_rect2i wui_tk_rect2i_from_pos_size(wui_tk_vec2i pos, wui_tk_vec2i size) {
    return wui_tk_rect2i_make(pos.x, pos.y, size.x, size.y);
}

/* Constructs a wui_tk_rect2i from two corners and clamps negative dimensions to zero. */
static inline wui_tk_rect2i wui_tk_rect2i_from_corners(wui_tk_vec2i start, wui_tk_vec2i end) {
    wui_tk_vec2i diff = wui_tk_vec2i_sub(end, start);
    return wui_tk_rect2i_make(start.x, start.y,
                              wui_tk_max_i32(diff.x, 0),
                              wui_tk_max_i32(diff.y, 0));
}

/* Returns the top-left origin of r. */
static inline wui_tk_vec2i wui_tk_rect2i_pos(wui_tk_rect2i r) {
    return wui_tk_vec2i_make(r.x, r.y);
}

/* Returns the extent of r. */
static inline wui_tk_vec2i wui_tk_rect2i_size(wui_tk_rect2i r) {
    return wui_tk_vec2i_make(r.width, r.height);
}

/* Returns the bottom-right exclusive corner (x + width, y + height) with saturation. */
static inline wui_tk_vec2i wui_tk_rect2i_end(wui_tk_rect2i r) {
    return wui_tk_vec2i_add(wui_tk_rect2i_pos(r), wui_tk_rect2i_size(r));
}

/* Returns true when a and b have identical fields. */
static inline bool wui_tk_rect2i_eq(wui_tk_rect2i a, wui_tk_rect2i b) {
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

/* Returns true when r has zero or negative width or height. */
static inline bool wui_tk_rect2i_is_empty(wui_tk_rect2i r) {
    return r.width <= 0 || r.height <= 0;
}

/* Tests half-open containment [x, x + width) x [y, y + height). */
static inline bool wui_tk_rect2i_contains(wui_tk_rect2i r, wui_tk_vec2i p) {
    if (wui_tk_rect2i_is_empty(r)) {
        return false;
    }
    wui_tk_vec2i end = wui_tk_rect2i_end(r);
    return p.x >= r.x && p.x < end.x && p.y >= r.y && p.y < end.y;
}

/* Returns the center point of r; odd dimensions round down. */
static inline wui_tk_vec2i wui_tk_rect2i_center(wui_tk_rect2i r) {
    return wui_tk_vec2i_make(wui_tk_sat_i32((int64_t)r.x + r.width / 2),
                             wui_tk_sat_i32((int64_t)r.y + r.height / 2));
}

/* Returns true when a and b overlap or share an edge or corner. */
static inline bool wui_tk_rect2i_touches(wui_tk_rect2i a, wui_tk_rect2i b) {
    wui_tk_vec2i ae = wui_tk_rect2i_end(a);
    wui_tk_vec2i be = wui_tk_rect2i_end(b);
    return a.x <= be.x && b.x <= ae.x && a.y <= be.y && b.y <= ae.y;
}

/* Returns true when a and b share a non-empty intersection area. */
static inline bool wui_tk_rect2i_overlaps(wui_tk_rect2i a, wui_tk_rect2i b) {
    if (wui_tk_rect2i_is_empty(a) || wui_tk_rect2i_is_empty(b)) {
        return false;
    }
    wui_tk_vec2i ae = wui_tk_rect2i_end(a);
    wui_tk_vec2i be = wui_tk_rect2i_end(b);
    return a.x < be.x && b.x < ae.x && a.y < be.y && b.y < ae.y;
}

/* Shifts r by delta with int32_t saturation. */
static inline wui_tk_rect2i wui_tk_rect2i_translate(wui_tk_rect2i r, wui_tk_vec2i delta) {
    wui_tk_vec2i pos = wui_tk_vec2i_add(wui_tk_rect2i_pos(r), delta);
    r.x = pos.x;
    r.y = pos.y;
    return r;
}

/* Returns the intersection of a and b, or an empty rectangle when disjoint. */
static inline wui_tk_rect2i wui_tk_rect2i_intersect(wui_tk_rect2i a, wui_tk_rect2i b) {
    if (wui_tk_rect2i_is_empty(a) || wui_tk_rect2i_is_empty(b)) {
        return wui_tk_rect2i_make(0, 0, 0, 0);
    }
    return wui_tk_rect2i_from_corners(
        wui_tk_vec2i_max(wui_tk_rect2i_pos(a), wui_tk_rect2i_pos(b)),
        wui_tk_vec2i_min(wui_tk_rect2i_end(a), wui_tk_rect2i_end(b)));
}

/* Returns the bounding rectangle of a and b. Ignores an empty input rectangle. */
static inline wui_tk_rect2i wui_tk_rect2i_union(wui_tk_rect2i a, wui_tk_rect2i b) {
    if (wui_tk_rect2i_is_empty(a)) {
        return b;
    }
    if (wui_tk_rect2i_is_empty(b)) {
        return a;
    }
    int32_t x0 = wui_tk_min_i32(a.x, b.x);
    int32_t y0 = wui_tk_min_i32(a.y, b.y);
    int64_t a_end_x = (int64_t)a.x + a.width;
    int64_t a_end_y = (int64_t)a.y + a.height;
    int64_t b_end_x = (int64_t)b.x + b.width;
    int64_t b_end_y = (int64_t)b.y + b.height;
    int64_t x1 = a_end_x > b_end_x ? a_end_x : b_end_x;
    int64_t y1 = a_end_y > b_end_y ? a_end_y : b_end_y;
    return wui_tk_rect2i_make(x0, y0, wui_tk_sat_i32(x1 - x0), wui_tk_sat_i32(y1 - y0));
}

/* Clips *r to [0, limit.x) x [0, limit.y).
 * Returns false and leaves *r unchanged when r is NULL or empty. */
static inline bool wui_tk_rect2i_clip(wui_tk_rect2i *r, wui_tk_vec2i limit) {
    if (!r || wui_tk_rect2i_is_empty(*r)) {
        return false;
    }
    *r = wui_tk_rect2i_intersect(*r, wui_tk_rect2i_make(0, 0, limit.x, limit.y));
    return !wui_tk_rect2i_is_empty(*r);
}

/* Shrinks r on all four sides by inset (or expands when negative), clamping size to >= 0. */
static inline wui_tk_rect2i wui_tk_rect2i_inset(wui_tk_rect2i r, int32_t inset) {
    int64_t twice = (int64_t)inset * 2;
    r.x = wui_tk_sat_i32((int64_t)r.x + inset);
    r.y = wui_tk_sat_i32((int64_t)r.y + inset);
    r.width = twice >= r.width ? 0 : wui_tk_sat_i32((int64_t)r.width - twice);
    r.height = twice >= r.height ? 0 : wui_tk_sat_i32((int64_t)r.height - twice);
    return r;
}

/* Constructs integer edge insets. */
static inline wui_tk_insets2i wui_tk_insets2i_make(int32_t top, int32_t right, int32_t bottom, int32_t left) {
    wui_tk_insets2i i;
    i.top = top;
    i.right = right;
    i.bottom = bottom;
    i.left = left;
    return i;
}

/* Constructs uniform integer edge insets. */
static inline wui_tk_insets2i wui_tk_insets2i_splat(int32_t v) {
    return wui_tk_insets2i_make(v, v, v, v);
}

/* Constructs symmetric vertical/horizontal integer edge insets. */
static inline wui_tk_insets2i wui_tk_insets2i_sym(int32_t vert, int32_t horiz) {
    return wui_tk_insets2i_make(vert, horiz, vert, horiz);
}

/* Returns true when a and b have identical edge insets. */
static inline bool wui_tk_insets2i_eq(wui_tk_insets2i a, wui_tk_insets2i b) {
    return a.top == b.top && a.right == b.right && a.bottom == b.bottom && a.left == b.left;
}

/* Returns (left, top) lead offset for integer insets. */
static inline wui_tk_vec2i wui_tk_insets2i_lead(wui_tk_insets2i i) {
    return wui_tk_vec2i_make(i.left, i.top);
}

/* Returns (left + right, top + bottom) total extent reduction for integer insets. */
static inline wui_tk_vec2i wui_tk_insets2i_extent(wui_tk_insets2i i) {
    return wui_tk_vec2i_make(wui_tk_sat_i32((int64_t)i.left + i.right),
                             wui_tk_sat_i32((int64_t)i.top + i.bottom));
}

/* Shifts r by insets.lead and shrinks size by insets.extent, clamping size to >= 0. */
static inline wui_tk_rect2i wui_tk_rect2i_apply_insets(wui_tk_rect2i r, wui_tk_insets2i insets) {
    wui_tk_vec2i extent = wui_tk_insets2i_extent(insets);
    int64_t w = (int64_t)r.width - extent.x;
    int64_t h = (int64_t)r.height - extent.y;
    r = wui_tk_rect2i_translate(r, wui_tk_insets2i_lead(insets));
    r.width = w <= 0 ? 0 : wui_tk_sat_i32(w);
    r.height = h <= 0 ? 0 : wui_tk_sat_i32(h);
    return r;
}

/* Constructs a wui_tk_rect2f from origin and extent. */
static inline wui_tk_rect2f wui_tk_rect2f_make(float x, float y, float width, float height) {
    wui_tk_rect2f r;
    r.x = x;
    r.y = y;
    r.width = width;
    r.height = height;
    return r;
}

/* Constructs a wui_tk_rect2f from position and size vectors. */
static inline wui_tk_rect2f wui_tk_rect2f_from_pos_size(wui_tk_vec2f pos, wui_tk_vec2f size) {
    return wui_tk_rect2f_make(pos.x, pos.y, size.x, size.y);
}

/* Constructs a wui_tk_rect2f from min/max coordinates, clamping negative extent to zero. */
static inline wui_tk_rect2f wui_tk_rect2f_from_minmax(float min_x, float min_y, float max_x, float max_y) {
    return wui_tk_rect2f_make(min_x, min_y,
                              wui_tk_max_f(max_x - min_x, 0.0f),
                              wui_tk_max_f(max_y - min_y, 0.0f));
}

/* Returns the top-left origin of r. */
static inline wui_tk_vec2f wui_tk_rect2f_pos(wui_tk_rect2f r) {
    return wui_tk_vec2f_make(r.x, r.y);
}

/* Returns the extent of r. */
static inline wui_tk_vec2f wui_tk_rect2f_size(wui_tk_rect2f r) {
    return wui_tk_vec2f_make(r.width, r.height);
}

/* Returns the right edge (x + width) of r. */
static inline float wui_tk_rect2f_max_x(wui_tk_rect2f r) {
    return r.x + r.width;
}

/* Returns the bottom edge (y + height) of r. */
static inline float wui_tk_rect2f_max_y(wui_tk_rect2f r) {
    return r.y + r.height;
}

/* Returns the center point of r. */
static inline wui_tk_vec2f wui_tk_rect2f_center(wui_tk_rect2f r) {
    return wui_tk_vec2f_make(r.x + r.width * 0.5f, r.y + r.height * 0.5f);
}

/* Returns true when a and b have exact equal fields. */
static inline bool wui_tk_rect2f_eq(wui_tk_rect2f a, wui_tk_rect2f b) {
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

/* Returns true when r has zero or negative width or height, or NaN dimensions. */
static inline bool wui_tk_rect2f_is_empty(wui_tk_rect2f r) {
    return !(r.width > 0.0f) || !(r.height > 0.0f);
}

/* Tests inclusive floating-point containment [x, x + width] x [y, y + height]. */
static inline bool wui_tk_rect2f_contains(wui_tk_rect2f r, wui_tk_vec2f p) {
    if (wui_tk_rect2f_is_empty(r)) {
        return false;
    }
    return p.x >= r.x && p.x <= r.x + r.width && p.y >= r.y && p.y <= r.y + r.height;
}

/* Returns true when a and b have non-empty interior overlap. */
static inline bool wui_tk_rect2f_overlaps(wui_tk_rect2f a, wui_tk_rect2f b) {
    if (wui_tk_rect2f_is_empty(a) || wui_tk_rect2f_is_empty(b)) {
        return false;
    }
    return a.x < b.x + b.width && a.x + a.width > b.x &&
           a.y < b.y + b.height && a.y + a.height > b.y;
}

/* Shifts r by delta. */
static inline wui_tk_rect2f wui_tk_rect2f_translate(wui_tk_rect2f r, wui_tk_vec2f delta) {
    r.x += delta.x;
    r.y += delta.y;
    return r;
}

/* Returns the intersection of a and b, or an empty rectangle when disjoint. */
static inline wui_tk_rect2f wui_tk_rect2f_intersect(wui_tk_rect2f a, wui_tk_rect2f b) {
    if (wui_tk_rect2f_is_empty(a) || wui_tk_rect2f_is_empty(b)) {
        return wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f);
    }
    float x0 = wui_tk_max_f(a.x, b.x);
    float y0 = wui_tk_max_f(a.y, b.y);
    float x1 = wui_tk_min_f(a.x + a.width, b.x + b.width);
    float y1 = wui_tk_min_f(a.y + a.height, b.y + b.height);
    return wui_tk_rect2f_from_minmax(x0, y0, x1, y1);
}

/* Returns the bounding rectangle of a and b. Ignores an empty input rectangle. */
static inline wui_tk_rect2f wui_tk_rect2f_union(wui_tk_rect2f a, wui_tk_rect2f b) {
    if (wui_tk_rect2f_is_empty(a)) {
        return b;
    }
    if (wui_tk_rect2f_is_empty(b)) {
        return a;
    }
    float x0 = wui_tk_min_f(a.x, b.x);
    float y0 = wui_tk_min_f(a.y, b.y);
    float x1 = wui_tk_max_f(a.x + a.width, b.x + b.width);
    float y1 = wui_tk_max_f(a.y + a.height, b.y + b.height);
    return wui_tk_rect2f_from_minmax(x0, y0, x1, y1);
}

/* Shrinks r on all four sides by inset (or expands when negative), clamping size to >= 0. */
static inline wui_tk_rect2f wui_tk_rect2f_inset(wui_tk_rect2f r, float inset) {
    float twice = inset * 2.0f;
    r.x += inset;
    r.y += inset;
    r.width = twice >= r.width ? 0.0f : (r.width - twice);
    r.height = twice >= r.height ? 0.0f : (r.height - twice);
    return r;
}

/* Constructs floating-point edge insets. */
static inline wui_tk_insets2f wui_tk_insets2f_make(float top, float right, float bottom, float left) {
    wui_tk_insets2f i;
    i.top = top;
    i.right = right;
    i.bottom = bottom;
    i.left = left;
    return i;
}

/* Constructs uniform floating-point edge insets. */
static inline wui_tk_insets2f wui_tk_insets2f_splat(float v) {
    return wui_tk_insets2f_make(v, v, v, v);
}

/* Constructs symmetric vertical/horizontal floating-point edge insets. */
static inline wui_tk_insets2f wui_tk_insets2f_sym(float vert, float horiz) {
    return wui_tk_insets2f_make(vert, horiz, vert, horiz);
}

/* Returns true when a and b have exact equal edge insets. */
static inline bool wui_tk_insets2f_eq(wui_tk_insets2f a, wui_tk_insets2f b) {
    return a.top == b.top && a.right == b.right && a.bottom == b.bottom && a.left == b.left;
}

/* Returns (left, top) lead offset for floating-point insets. */
static inline wui_tk_vec2f wui_tk_insets2f_lead(wui_tk_insets2f i) {
    return wui_tk_vec2f_make(i.left, i.top);
}

/* Returns (left + right, top + bottom) total extent reduction for floating-point insets. */
static inline wui_tk_vec2f wui_tk_insets2f_extent(wui_tk_insets2f i) {
    return wui_tk_vec2f_make(i.left + i.right, i.top + i.bottom);
}

/* Shifts r by insets.lead and shrinks size by insets.extent, clamping size to >= 0. */
static inline wui_tk_rect2f wui_tk_rect2f_apply_insets(wui_tk_rect2f r, wui_tk_insets2f insets) {
    wui_tk_vec2f extent = wui_tk_insets2f_extent(insets);
    float w = r.width - extent.x;
    float h = r.height - extent.y;
    r = wui_tk_rect2f_translate(r, wui_tk_insets2f_lead(insets));
    r.width = w <= 0.0f ? 0.0f : w;
    r.height = h <= 0.0f ? 0.0f : h;
    return r;
}

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_GEOM_H */
