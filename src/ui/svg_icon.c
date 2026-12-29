/* Built-in SVG icons, drawn as stroked pixel-space paths. */

#include "ui_internal.h"

#include <math.h>

typedef struct svg_icon {
    /* Points of all subpaths in order, as fractions of the view box around its center. */
    const wui_tk_vec2f *points;
    const uint8_t *counts;
    uint32_t subpaths;
    float stroke;
    float half_width;
} svg_icon;

#include "wui_tk_svg_icons.h"

int32_t wui_tk_svg_icon_width(wui_tk_svg_icon_id id, int32_t size) {
    if (id <= WUI_TK_SVG_NONE || id >= WUI_TK_SVG_COUNT || size <= 0) {
        return 0;
    }
    double width = ceil(2.0 * (double)svg_icons[id].half_width * (double)size);
    if (!isfinite(width) || width <= 0.0) {
        return 0;
    }
    return width >= (double)INT32_MAX ? INT32_MAX : (int32_t)width;
}

bool wui_tk_svg_icon_draw(
    wui_tk_scene *scene,
    wui_tk_svg_icon_id id,
    wui_tk_rect2i box,
    int32_t size,
    wui_tk_color color) {
    if (id <= WUI_TK_SVG_NONE || id >= WUI_TK_SVG_COUNT || size <= 0) {
        return true;
    }
    const svg_icon *icon = &svg_icons[id];
    const wui_tk_vec2f *points = icon->points;
    float scale = (float)size;
    float cx = (float)box.x + (float)box.width * 0.5f;
    float cy = (float)box.y + (float)box.height * 0.5f;
    /* A stroke thinner than a device pixel fades instead of getting narrower. */
    float stroke = fmaxf(icon->stroke * scale, 1.0f);
    wui_tk_scene_style style = {
        .color = color,
        .blend = WUI_TK_BLEND_PREMUL,
        .xform = wui_tk_xform_identity(),
    };
    for (uint32_t i = 0u; i < icon->subpaths; i++) {
        wui_tk_vec2f path[SVG_ICON_MAX_POINTS];
        uint32_t count = icon->counts[i];
        for (uint32_t j = 0u; j < count; j++) {
            path[j] = wui_tk_vec2f_make(cx + points[j].x * scale, cy + points[j].y * scale);
        }
        points += count;
        if (wui_tk_scene_add_path_px(scene, path, count, false, false, stroke, &style) != WUI_TK_OK) {
            return false;
        }
    }
    return true;
}
