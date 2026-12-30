#ifndef WUI_TK_FONT_SPI_SCENE_TEXT_H
#define WUI_TK_FONT_SPI_SCENE_TEXT_H

#include "font/spi/text.h"
#include "scene/spi/text_run.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Shapes a recorded run with the same placement for damage, CPU, and GPU rendering.
 * The session owns the layout until the next call that shapes text. */
static inline wui_tk_status wui_tk_font_shape_scene_text(
    wui_tk_font_session *fonts, const wui_tk_scene_text_run_info *info,
    wui_tk_font_text_run_layout *layout) {
    const wui_tk_font_text_run_desc desc = {
        .family = info->family,
        .role = info->role,
        .weight = info->weight,
        .italic = info->italic,
        .size_px = info->size_px,
        .line_height_px = info->line_height_px,
        .wrap_width_px = info->wrap_width_px,
        .center_y_offset_px = info->center_y_offset_px,
    };
    return wui_tk_font_shape_text_run_px(fonts, &desc, info->text, layout);
}

/* Records optional text damage hints for a UI scene built with fonts. The
 * tracker checks every hint against its previous frame before using it.
 * Run on the thread that builds and renders the surface. */
void wui_tk_font_prepare_text_damage(wui_tk_font_session *fonts, wui_tk_scene *scene);

#ifdef __cplusplus
}
#endif

#endif
