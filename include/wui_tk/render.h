/* Unified GPU and optional SIMD CPU scene renderer interface. */

#ifndef WUI_TK_RENDER_H
#define WUI_TK_RENDER_H

#include "wui_tk/color.h"
#include "wui_tk/font.h"
#include "wui_tk/geom.h"
#include "wui_tk/gpu.h"
#include "wui_tk/scene.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque unified renderer coordinating GPU context and optional CPU rasterization. */
typedef struct wui_tk_renderer wui_tk_renderer;

/* Runtime CPU SIMD dispatch level selectors. Zero selects the best supported ISA. */
typedef enum wui_tk_render_isa {
    WUI_TK_ISA_AUTO = 0,
    WUI_TK_ISA_SCALAR = 1,
    WUI_TK_ISA_AVX2 = 2,
    WUI_TK_ISA_AVX512 = 3,
    WUI_TK_ISA_NEON = 4
} wui_tk_render_isa;

/* Explicit disable sentinel for thread and cache counts in wui_tk_renderer_desc. */
#define WUI_TK_RENDER_NONE (-1)

/* Default cell cache byte budget (4 MiB) when cache_bytes is zero. */
#define WUI_TK_RENDER_CACHE_DEFAULT_BYTES ((ptrdiff_t)4 << 20)

/* Unified renderer creation descriptor. Zero-initialized {0} selects default GPU and CPU
 * settings with no attached font session. Keep fonts alive until wui_tk_renderer_destroy()
 * releases the created renderer. */
typedef struct wui_tk_renderer_desc {
    wui_tk_gpu_desc gpu;
    /* Borrowed font session used for glyph atlas synchronization, cell-grid rendering, and
     * pixel-space UI text. NULL disables font-session lookups while allowing non-text
     * rendering and explicit glyph atlas views. */
    wui_tk_font_session *fonts;
    int32_t cpu_isa;
    int32_t cpu_threads;
    ptrdiff_t cache_bytes;
    bool disable_gpu;
    uint8_t reserved[7];
} wui_tk_renderer_desc;

/* Creates a unified renderer from desc (NULL uses zero-initialized defaults). Borrows
 * desc->fonts without taking ownership; destroy the renderer with wui_tk_renderer_destroy()
 * before calling wui_tk_font_done_session(desc->fonts). Falls back to CPU rendering when
 * disable_gpu is true or GPU initialization fails. Returns NULL when memory allocation
 * fails. */
WUI_TK_EXPORT wui_tk_renderer *wui_tk_renderer_create(const wui_tk_renderer_desc *desc);

/* Releases GPU context, CPU caches, and renderer state. Ignores NULL. */
WUI_TK_EXPORT void wui_tk_renderer_destroy(wui_tk_renderer *r);

/* Returns the borrowed GPU context owned by r, or NULL when GPU rendering is disabled. */
WUI_TK_EXPORT wui_tk_gpu_context *wui_tk_renderer_gpu(wui_tk_renderer *r);

/* Initializes the GPU backend on r when not disabled and not already attempted.
 * Returns true if an active GPU context exists on r. */
WUI_TK_EXPORT bool wui_tk_renderer_start_gpu(wui_tk_renderer *r);

/* Releases the GPU context and allows the renderer to start it again. Release all
 * targets and native surfaces that use the context first. Ignores NULL. */
WUI_TK_EXPORT void wui_tk_renderer_drop_gpu(wui_tk_renderer *r);

/* Releases idle GPU resources when no GPU submissions are in flight.
 * Returns true when idle or without GPU; false when work is still in flight. */
WUI_TK_EXPORT bool wui_tk_renderer_idle_gpu(wui_tk_renderer *r);

/* Starts the GPU backend if needed and populates out with its native Vulkan/Metal handles.
 * Returns false if the GPU is disabled or initialization failed. After
 * wui_tk_renderer_drop_gpu(), a host can retry this call after a failed restart.
 * The handles remain valid until the renderer drops the context or is destroyed. */
WUI_TK_EXPORT bool wui_tk_renderer_native_gpu_device(
    wui_tk_renderer *r, wui_tk_gpu_native_handles *out);

/* Creates an image owned by r from desc, which must use WUI_TK_IMAGE_FORMAT_RGBA8 or
 * WUI_TK_IMAGE_FORMAT_BGRA8 with straight alpha, zero flags, and stride_bytes of zero (tightly
 * packed) or at least width * 4. Copies the pixels, so desc can be released after the call.
 * Pass the handle to wui_tk_scene_add_image() or wui_tk_slice_add_image(): every render call on r
 * draws it on the CPU and on the GPU, and the handle stays valid across
 * wui_tk_renderer_start_gpu() and wui_tk_renderer_drop_gpu(). Other renderers, GPU contexts used
 * directly, and wui_tk_render_scene_cpu() draw the handle as a stale image, which samples a 1x1
 * white texture so the draw shows its tint.
 * Returns {0, 0} when r is NULL, desc fails validation, or allocation fails. */
WUI_TK_EXPORT wui_tk_image_handle wui_tk_renderer_create_image(
    wui_tk_renderer *r, const wui_tk_image_desc *desc);

/* Replaces the pixels of image, which r created, with a copy of desc under the rules of
 * wui_tk_renderer_create_image(); desc can change the size. Renders on r after the call draw the
 * new pixels.
 * Errors: WUI_TK_ERR_INVALID_ARG when image is not a live image of r or desc fails validation;
 * WUI_TK_ERR_OUT_OF_MEMORY when copying the pixels fails, which leaves image unchanged. */
WUI_TK_EXPORT wui_tk_status wui_tk_renderer_update_image(
    wui_tk_renderer *r, wui_tk_image_handle image, const wui_tk_image_desc *desc);

/* Releases image, which r created. Scenes that still reference the handle draw it as a stale
 * image. Ignores NULL r, the nil handle, and handles that are not live images of r. */
WUI_TK_EXPORT void wui_tk_renderer_retire_image(wui_tk_renderer *r, wui_tk_image_handle image);

/* Returns the resolved wui_tk_render_isa level selected for r (never WUI_TK_ISA_AUTO). */
WUI_TK_EXPORT int wui_tk_renderer_isa(const wui_tk_renderer *r);

/* Synchronizes glyph atlas pixels into the underlying GPU context when active, and borrows atlas
 * for CPU rendering on r. Keep the pixels that atlas references alive and unchanged until the
 * next call to this function or wui_tk_renderer_sync_font_atlas() on r. Passing NULL detaches
 * the atlas. */
WUI_TK_EXPORT wui_tk_status wui_tk_renderer_sync_glyph_atlas(
    wui_tk_renderer *r, const wui_tk_glyph_atlas_view *atlas);

/* Synchronizes both R8 and RGBA8 glyph atlases of the font session attached to r into r and
 * marks upload_serial uploaded. After the first call, every render call on r uses the
 * current atlas of that session: CPU renders read it directly, and GPU renders synchronize
 * it first, so glyphs added after this call render without another call. Returns WUI_TK_OK
 * without work when r has no font session or the session has no created role-based font
 * system.
 * Errors: WUI_TK_ERR_INVALID_ARG when r is NULL. */
WUI_TK_EXPORT wui_tk_status wui_tk_renderer_sync_font_atlas(wui_tk_renderer *r);

/* Renders scene offscreen to straight-alpha sRGB RGBA8 bytes using GPU when available,
 * or CPU scene rasterization when compiled with WUI_TK_ENABLE_CPU_RENDER. */
WUI_TK_EXPORT wui_tk_status wui_tk_renderer_render_offscreen(
    wui_tk_renderer *r, const wui_tk_scene *scene,
    uint32_t width, uint32_t height, float dpr, wui_tk_color clear,
    uint32_t frame_time_ms, uint8_t *out_rgba8, size_t out_bytes);

/* Renders and presents scene into target through wui_tk_gpu_target_present() when a GPU
 * context is active, synchronizing the role-based font atlas first when bound.
 * Errors include WUI_TK_ERR_UNSUPPORTED when r is NULL or has no active GPU context,
 * font-atlas synchronization failures, and the errors of wui_tk_gpu_target_present(),
 * including WUI_TK_ERR_IO when the presentation engine did not show the frame, as when the
 * surface is out of date, and the next call rebuilds the swapchain. */
WUI_TK_EXPORT wui_tk_status wui_tk_renderer_present_target(
    wui_tk_renderer *r, wui_tk_gpu_target *target,
    const wui_tk_scene *scene, float dpr, wui_tk_color clear, uint32_t frame_time_ms);

/* Renders, captures, and presents scene on target through wui_tk_gpu_target_capture() when a
 * GPU context is active, synchronizing the role-based font atlas first when bound. Writes 0
 * to out_width and out_height on failure, and the contents of out_rgba8 are unspecified on
 * failure.
 * Errors include WUI_TK_ERR_UNSUPPORTED when r is NULL or has no active GPU context,
 * font-atlas synchronization failures, and the errors of wui_tk_gpu_target_present() and
 * wui_tk_gpu_target_capture(), including WUI_TK_ERR_IO when the copy fails or the
 * presentation engine did not show the frame, as when the surface is out of date, and the
 * next call rebuilds the swapchain. */
WUI_TK_EXPORT wui_tk_status wui_tk_renderer_capture_target(
    wui_tk_renderer *r, wui_tk_gpu_target *target,
    const wui_tk_scene *scene, float dpr, wui_tk_color clear, uint32_t frame_time_ms,
    uint8_t *out_rgba8, size_t out_bytes, uint32_t *out_width, uint32_t *out_height);

#ifdef WUI_TK_ENABLE_CPU_RENDER

/* Returns the highest SIMD ISA level supported by the current CPU. */
WUI_TK_EXPORT int wui_tk_render_isa_best(void);

/* Resolves requested ISA level against host CPU capabilities; clamps unsupported levels down. */
WUI_TK_EXPORT int wui_tk_render_isa_resolve(int requested);

/* Returns a static lowercase ASCII name for isa (borrowed static storage). */
WUI_TK_EXPORT wui_tk_str wui_tk_render_isa_name(int isa);

/* Rasterizes scene on the CPU into a packed 0xAARRGGBB XRGB pixel buffer of width x height
 * pixels with row stride stride_pixels, using the glyph atlas synchronized on r when present.
 * Clamps drawing to paint_clip when non-empty.
 * Errors: WUI_TK_ERR_INVALID_ARG when r, scene, or out_xrgb is NULL, width or height is not
 * positive, or stride_pixels is less than width; WUI_TK_ERR_VALIDATION when scene fails
 * validation. */
WUI_TK_EXPORT wui_tk_status wui_tk_renderer_render_xrgb(
    wui_tk_renderer *r,
    const wui_tk_scene *scene,
    uint32_t *out_xrgb,
    int32_t width,
    int32_t height,
    int32_t stride_pixels,
    wui_tk_rect2i paint_clip,
    wui_tk_color clear,
    float dpr,
    uint32_t frame_time_ms);

/* Rasterizes scene on the CPU into a packed 0xAARRGGBB XRGB pixel buffer of width x height
 * pixels with row stride stride_pixels. Clamps drawing to paint_clip when non-empty.
 * Optional atlas may be NULL when no glyph instances appear. */
WUI_TK_EXPORT wui_tk_status wui_tk_render_scene_cpu(
    const wui_tk_scene *scene,
    const wui_tk_glyph_atlas_view *atlas,
    uint32_t *out_xrgb,
    int32_t width,
    int32_t height,
    int32_t stride_pixels,
    wui_tk_rect2i paint_clip,
    wui_tk_color clear,
    float dpr,
    uint32_t frame_time_ms);

/* Rasterizes scene on the CPU into a straight-alpha sRGB RGBA8 byte buffer of width x height
 * pixels with row stride stride_bytes. Clamps drawing to paint_clip when non-empty. */
WUI_TK_EXPORT wui_tk_status wui_tk_render_scene_cpu_rgba8(
    const wui_tk_scene *scene,
    const wui_tk_glyph_atlas_view *atlas,
    uint8_t *out_rgba8,
    int32_t width,
    int32_t height,
    int32_t stride_bytes,
    wui_tk_rect2i paint_clip,
    wui_tk_color clear,
    float dpr,
    uint32_t frame_time_ms);

/* Paints pixel-space scene ops onto an existing 0xAARRGGBB pixel buffer without clearing,
 * clipped to clip (intersected with buffer bounds). Draws cell text with fonts and ui_font,
 * or with the default cell font of fonts when ui_font is NULL, and proportional text runs
 * (wui_tk_scene_add_text_run_px()) with the role-based font system of fonts, which must
 * already exist (wui_tk_font_begin_frame() creates it). When fonts is NULL, skips text ops
 * while painting non-text primitives. Drawing a text run can bake glyphs into the session's
 * glyph atlas, so call from the thread that renders frames. */
WUI_TK_EXPORT void wui_tk_render_scene_cpu_clipped(
    const wui_tk_scene *scene,
    wui_tk_font_session *fonts,
    const wui_tk_grid_font *ui_font,
    uint32_t *out_xrgb,
    int32_t width,
    int32_t height,
    int32_t stride_pixels,
    wui_tk_rect2i clip);

#endif /* WUI_TK_ENABLE_CPU_RENDER */

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_RENDER_H */
