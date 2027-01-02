/* CPU pixel source for textured scene instances that reference renderer images. */

#ifndef WUI_TK_RENDER_CPU_IMAGE_SOURCE_H
#define WUI_TK_RENDER_CPU_IMAGE_SOURCE_H

#include "wui_tk/render.h"

/* Borrowed straight-alpha RGBA8 pixels of a single image. */
typedef struct wui_tk_cpu_image {
    const uint8_t *rgba;
    uint32_t width;
    uint32_t height;
    uint32_t stride_bytes;
} wui_tk_cpu_image;

/* Resolves handle to borrowed pixels that stay valid for the rest of the render call.
 * Returns false when handle is stale or unknown. */
typedef bool (*wui_tk_cpu_image_lookup_fn)(
    void *user, wui_tk_image_handle handle, wui_tk_cpu_image *out);

typedef struct wui_tk_cpu_image_source {
    wui_tk_cpu_image_lookup_fn lookup;
    void *user;
    uint64_t revision;
} wui_tk_cpu_image_source;

/* Paints an embedded WUI_TK_OP_GRID_SLOT op clipped to clip_px onto out_xrgb. */
typedef void (*wui_tk_cpu_grid_slot_fn)(
    void *user,
    uint32_t slot,
    wui_tk_rect2i bounds_px,
    wui_tk_rect2i clip_px,
    uint32_t *out_xrgb,
    int32_t width,
    int32_t height,
    int32_t stride_pixels);

void wui_tk_render_scene_cpu_clipped_ex(
    const wui_tk_scene *scene,
    wui_tk_font_session *fonts,
    const wui_tk_grid_font *ui_font,
    const wui_tk_cpu_image_source *images,
    uint32_t *out_xrgb,
    int32_t width,
    int32_t height,
    int32_t stride_pixels,
    wui_tk_rect2i clip,
    uint32_t skip_draw_before,
    wui_tk_cpu_grid_slot_fn grid_slot_cb,
    void *grid_slot_user);

wui_tk_status wui_tk_render_scene_cpu_images(
    const wui_tk_scene *scene,
    wui_tk_font_session *fonts,
    const wui_tk_glyph_atlas_view *atlas,
    const wui_tk_cpu_image_source *images,
    uint32_t *out_xrgb,
    int32_t width,
    int32_t height,
    int32_t stride_pixels,
    wui_tk_rect2i paint_clip,
    wui_tk_color clear,
    float dpr,
    uint32_t frame_time_ms);

wui_tk_status wui_tk_render_scene_cpu_rgba8_images(
    const wui_tk_scene *scene,
    wui_tk_font_session *fonts,
    const wui_tk_glyph_atlas_view *atlas,
    const wui_tk_cpu_image_source *images,
    uint8_t *out_rgba8,
    int32_t width,
    int32_t height,
    int32_t stride_bytes,
    wui_tk_rect2i paint_clip,
    wui_tk_color clear,
    float dpr,
    uint32_t frame_time_ms);

#endif /* WUI_TK_RENDER_CPU_IMAGE_SOURCE_H */
