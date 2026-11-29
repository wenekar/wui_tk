/* Popup and submenu placement helpers clamped/flipped inside viewport bounds. */

#include "wui_tk/view.h"

static int32_t fit_axis(int32_t v, int32_t size, int32_t lo, int32_t end) {
    if ((int64_t)v + size > end) {
        v = wui_tk_sat_i32((int64_t)end - size);
    }
    return v < lo ? lo : v;
}

wui_tk_rect2i wui_tk_anchor_place_below(
    wui_tk_vec2i anchor,
    wui_tk_vec2i size,
    int32_t gap,
    int32_t flip_to,
    wui_tk_rect2i extent) {
    wui_tk_vec2i pos = wui_tk_vec2i_make(anchor.x, wui_tk_sat_i32((int64_t)anchor.y + gap));
    if (wui_tk_rect2i_is_empty(extent)) {
        return wui_tk_rect2i_from_pos_size(pos, size);
    }
    wui_tk_vec2i end = wui_tk_rect2i_end(extent);
    pos.x = fit_axis(pos.x, size.x, extent.x, end.x);
    if ((int64_t)pos.y + size.y > end.y) {
        pos.y = wui_tk_sat_i32((int64_t)flip_to - size.y);
    }
    if (pos.y < extent.y) {
        pos.y = extent.y;
    }
    return wui_tk_rect2i_from_pos_size(pos, size);
}

wui_tk_rect2i wui_tk_anchor_place_right(
    wui_tk_vec2i anchor,
    wui_tk_vec2i size,
    int32_t gap,
    int32_t flip_to,
    wui_tk_vec2i extent) {
    wui_tk_vec2i pos = wui_tk_vec2i_make(wui_tk_sat_i32((int64_t)anchor.x + gap), anchor.y);
    if (flip_to >= 0 && (int64_t)pos.x + size.x > extent.x) {
        pos.x = wui_tk_sat_i32((int64_t)flip_to - size.x);
    }
    pos.x = fit_axis(pos.x, size.x, 0, extent.x);
    pos.y = fit_axis(pos.y, size.y, 0, extent.y);
    return wui_tk_rect2i_from_pos_size(pos, size);
}
