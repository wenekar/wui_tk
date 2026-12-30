/* Core-to-core scene SPI for reading pixel-space proportional text runs
 * (WUI_TK_OP_TEXT_RUN with WUI_TK_OP_FLAG_PIXEL_COORDS) back from a scene. */

#ifndef WUI_TK_SCENE_SPI_TEXT_RUN_H
#define WUI_TK_SCENE_SPI_TEXT_RUN_H

#include "wui_tk/scene.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Style record of a pixel-space text run. The text and the family list live in the scene's
 * text buffer. */
struct wui_tk_scene_text_run {
    uint32_t text_offset;
    uint32_t text_len;
    uint32_t family_offset;
    uint32_t family_len;
    uint32_t role;
    uint16_t weight;
    bool italic;
    float size_px;
    float line_height_px;
    float wrap_width_px;
    float center_y_offset_px;
    wui_tk_color color;
    /* The operation and its position among clip shapes and child scopes. */
    uint32_t op_index;
    uint64_t paint_key;
    /* If nonzero, change covers all differences from this previous op hash.
     * The general ink bounds remain valid for other frames and renderers. */
    uint64_t change_from;
    wui_tk_rect2i change;
};

/* Style and text of a pixel-space text run. text and family borrow the scene's text buffer
 * until the next call that records into or resets the scene. Every length is in physical
 * pixels, and size_px is positive. */
typedef struct wui_tk_scene_text_run_info {
    wui_tk_str text;
    wui_tk_str family;
    uint32_t role;
    uint32_t weight;
    bool italic;
    float size_px;
    float line_height_px;
    float wrap_width_px;
    float center_y_offset_px;
    wui_tk_color color;
} wui_tk_scene_text_run_info;

/* Records a pixel-space text run like wui_tk_scene_add_text_run_px() with an optional
 * center_y_offset_px residual for line-centered icon glyphs. */
wui_tk_status wui_tk_scene_add_text_run_px_aligned(
    wui_tk_scene *scene, wui_tk_rect2i bounds, wui_tk_str utf8,
    const wui_tk_scene_text_style *style, float center_y_offset_px);

/* Returns true when op is a pixel-space text run of scene. */
bool wui_tk_scene_op_is_text_run_px(const wui_tk_scene_op *op);

/* Writes the style and text of the pixel-space text run op of scene to ainfo. Returns false
 * and zeroes ainfo when op is not a pixel-space text run of scene. */
bool wui_tk_scene_text_run_get(
    const wui_tk_scene *scene, const wui_tk_scene_op *op, wui_tk_scene_text_run_info *ainfo);

/* Returns the ink box of the pixel-space text run op: its bounds extended by the font size,
 * rounded up, on every side. Renderers clip the run's glyphs to this box, so scene damage
 * tracking covers every drawn pixel. Returns an empty rectangle for any other op. */
wui_tk_rect2i wui_tk_scene_text_run_ink(const wui_tk_scene_op *op);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_SCENE_SPI_TEXT_RUN_H */
