/* Unified GPU and optional SIMD CPU scene renderer interface. */

#ifndef WUI_TK_RENDER_H
#define WUI_TK_RENDER_H

#include "wui_tk/color.h"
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

/* Unified renderer creation descriptor. Zero-initialized {0} selects default GPU and CPU settings. */
typedef struct wui_tk_renderer_desc {
    wui_tk_gpu_desc gpu;
    int32_t cpu_isa;
    int32_t cpu_threads;
    ptrdiff_t cache_bytes;
    bool disable_gpu;
    uint8_t reserved[7];
} wui_tk_renderer_desc;

/* Creates a unified renderer from desc (NULL uses zero-initialized defaults).
 * Falls back to CPU rendering when disable_gpu is true or GPU initialization fails.
 * Returns NULL when memory allocation fails. */
WUI_TK_EXPORT wui_tk_renderer *wui_tk_renderer_create(const wui_tk_renderer_desc *desc);

/* Releases GPU context, CPU caches, and renderer state. Ignores NULL. */
WUI_TK_EXPORT void wui_tk_renderer_destroy(wui_tk_renderer *r);

/* Returns the borrowed GPU context owned by r, or NULL when GPU rendering is disabled. */
WUI_TK_EXPORT wui_tk_gpu_context *wui_tk_renderer_gpu(wui_tk_renderer *r);

/* Initializes the GPU backend on r when not disabled and not already attempted.
 * Returns true if an active GPU context exists on r. */
WUI_TK_EXPORT bool wui_tk_renderer_start_gpu(wui_tk_renderer *r);

/* Releases the GPU context owned by r and frees GPU resources. Ignores NULL. */
WUI_TK_EXPORT void wui_tk_renderer_drop_gpu(wui_tk_renderer *r);

/* Releases idle GPU resources when no GPU submissions are in flight.
 * Returns true when idle or without GPU; false when work is still in flight. */
WUI_TK_EXPORT bool wui_tk_renderer_idle_gpu(wui_tk_renderer *r);

/* Starts the GPU backend if needed and populates out with its native Vulkan/Metal handles.
 * Returns true when a GPU context is active, false on CPU-only or GPU init failure. */
WUI_TK_EXPORT bool wui_tk_renderer_native_gpu_device(
    wui_tk_renderer *r, wui_tk_gpu_native_handles *out);

/* Returns the resolved wui_tk_render_isa level selected for r (never WUI_TK_ISA_AUTO). */
WUI_TK_EXPORT int wui_tk_renderer_isa(const wui_tk_renderer *r);

/* Synchronizes glyph atlas pixels into the underlying GPU context when active. */
WUI_TK_EXPORT wui_tk_status wui_tk_renderer_sync_glyph_atlas(
    wui_tk_renderer *r, const wui_tk_glyph_atlas_view *atlas);

/* Synchronizes both R8 and RGBA8 glyph atlases of the shared font system into r and marks
 * upload_serial uploaded. Returns WUI_TK_OK without work when no shared font system exists.
 * Errors: WUI_TK_ERR_INVALID_ARG when r is NULL. */
WUI_TK_EXPORT wui_tk_status wui_tk_renderer_sync_font_atlas(wui_tk_renderer *r);

/* Renders scene offscreen to straight-alpha sRGB RGBA8 bytes using GPU when available,
 * or CPU scene rasterization when compiled with WUI_TK_ENABLE_CPU_RENDER. */
WUI_TK_EXPORT wui_tk_status wui_tk_renderer_render_offscreen(
    wui_tk_renderer *r, const wui_tk_scene *scene,
    uint32_t width, uint32_t height, float dpr, wui_tk_color clear,
    uint32_t frame_time_ms, uint8_t *out_rgba8, size_t out_bytes);

/* Renders and presents scene into target when a GPU context is active. */
WUI_TK_EXPORT wui_tk_status wui_tk_renderer_present_target(
    wui_tk_renderer *r, wui_tk_gpu_target *target,
    const wui_tk_scene *scene, float dpr, wui_tk_color clear, uint32_t frame_time_ms);

/* Renders, captures, and presents scene on target when a GPU context is active. */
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
 * clipped to clip (intersected with buffer bounds). Draws cell text with ui_font, or with
 * the default cell font when ui_font is NULL. */
WUI_TK_EXPORT void wui_tk_render_scene_cpu_clipped(
    const wui_tk_scene *scene,
    const wui_tk_grid_font *ui_font,
    uint32_t *out_xrgb,
    int32_t width,
    int32_t height,
    int32_t stride_pixels,
    wui_tk_rect2i clip);

/* ---- Shared CPU sRGB & pair-LUT caches (wsap-framework) ---- */

#define WUI_TK_PAIR_LUT_SLOTS 16

typedef struct wui_tk_subpx_lut {
    uint32_t r[256];
    uint32_t g[256];
    uint32_t b[256];
} wui_tk_subpx_lut;

typedef struct wui_tk_pair_lut_tag {
    uint32_t fg;
    uint32_t bg;
    bool faint;
    bool used;
} wui_tk_pair_lut_tag;

typedef struct wui_tk_pair_lut {
    uint32_t alpha[WUI_TK_PAIR_LUT_SLOTS][256];
    wui_tk_subpx_lut *subpx;
    wui_tk_pair_lut_tag alpha_tags[WUI_TK_PAIR_LUT_SLOTS];
    wui_tk_pair_lut_tag alpha_pending[WUI_TK_PAIR_LUT_SLOTS];
    wui_tk_pair_lut_tag subpx_tags[WUI_TK_PAIR_LUT_SLOTS];
    wui_tk_pair_lut_tag subpx_pending[WUI_TK_PAIR_LUT_SLOTS];
} wui_tk_pair_lut;

/* Looks up or builds a 256-entry alpha blend lookup table for (fg, bg, faint) after 2 hits. */
WUI_TK_EXPORT const uint32_t *wui_tk_pair_lut_alpha(
    wui_tk_pair_lut *c, uint32_t fg, uint32_t bg, bool faint);

/* Looks up or builds an RGB subpixel blend lookup table for (fg, bg, faint) after 2 hits. */
WUI_TK_EXPORT const wui_tk_subpx_lut *wui_tk_pair_lut_subpx(
    wui_tk_pair_lut *c, uint32_t fg, uint32_t bg, bool faint);

/* Releases dynamically allocated subpixel caches held in c. */
WUI_TK_EXPORT void wui_tk_pair_lut_destroy(wui_tk_pair_lut *c);

#endif /* WUI_TK_ENABLE_CPU_RENDER */

/* ---- Presented-frame synchronization primitive ---- */

/* Thread-safe monotonically increasing serial waiter for render-thread frame completion.
 * Zero-initialized {0} is valid; explicit wui_tk_frame_wait_init() initializes eagerly. */
typedef struct wui_tk_frame_wait {
    void *impl;
} wui_tk_frame_wait;

/* Explicitly allocates and initializes synchronization state on fw.
 * Must be paired with wui_tk_frame_wait_destroy(). */
WUI_TK_EXPORT bool wui_tk_frame_wait_init(wui_tk_frame_wait *fw);

/* Releases synchronization primitives owned by fw. Safe on NULL or uninitialized fw. */
WUI_TK_EXPORT void wui_tk_frame_wait_destroy(wui_tk_frame_wait *fw);

/* Marks all submissions up through serial as processed and wakes waiting threads. */
WUI_TK_EXPORT void wui_tk_frame_wait_complete(wui_tk_frame_wait *fw, uint64_t serial);

/* Waits up to timeout_ms milliseconds for serial completion (or stop()).
 * Returns true if completed >= serial or stopped; false on timeout or invalid arg. */
WUI_TK_EXPORT bool wui_tk_frame_wait_for(
    wui_tk_frame_wait *fw,
    uint64_t serial,
    uint64_t timeout_ms);

/* Waits up to timeout_ns nanoseconds for serial completion (or stop()). */
WUI_TK_EXPORT bool wui_tk_frame_wait_for_ns(
    wui_tk_frame_wait *fw,
    uint64_t serial,
    uint64_t timeout_ns);

/* Sets the stopped flag so all current and future waits return true immediately. */
WUI_TK_EXPORT void wui_tk_frame_wait_stop(wui_tk_frame_wait *fw);

/* ---- Thread-safe UI texture registry ---- */

typedef enum wui_tk_ui_texture_status {
    WUI_TK_UI_TEX_WANT_CREATE = 0,
    WUI_TK_UI_TEX_WANT_UPDATE = 1,
    WUI_TK_UI_TEX_READY = 2,
    WUI_TK_UI_TEX_WANT_DESTROY = 3,
    WUI_TK_UI_TEX_DESTROYED = 4
} wui_tk_ui_texture_status;

typedef struct wui_tk_ui_texture_data {
    uint64_t id;
    int32_t width;
    int32_t height;
    uint64_t serial;
    int32_t array_layer;
    wui_tk_ui_texture_status status;
    uint8_t *pixels;
    size_t pixels_size;
    size_t pixels_cap;
    wui_tk_image_handle gpu_handle;
    void *internal_owner;
} wui_tk_ui_texture_data;

typedef struct wui_tk_ui_texture {
    wui_tk_ui_texture_data *data;
    uint64_t serial;
    bool has_serial;
} wui_tk_ui_texture;

WUI_TK_EXPORT void wui_tk_ui_texture_init(wui_tk_ui_texture *tex);

WUI_TK_EXPORT bool wui_tk_ui_texture_update_rgba(
    wui_tk_ui_texture *tex,
    const uint8_t *rgba,
    int32_t width,
    int32_t height,
    uint64_t serial);

WUI_TK_EXPORT void wui_tk_ui_texture_retire(wui_tk_ui_texture *tex);

WUI_TK_EXPORT void wui_tk_ui_texture_release(wui_tk_ui_texture *tex);

WUI_TK_EXPORT void wui_tk_ui_texture_data_retain(wui_tk_ui_texture_data *data);

WUI_TK_EXPORT void wui_tk_ui_texture_data_release(wui_tk_ui_texture_data *data);

WUI_TK_EXPORT void wui_tk_ui_texture_set_renderer_active(bool active);

WUI_TK_EXPORT bool wui_tk_ui_texture_is_renderer_active(void);

WUI_TK_EXPORT bool wui_tk_ui_texture_snapshot_pending(
    wui_tk_ui_texture_data ***out_items,
    size_t *out_count);

WUI_TK_EXPORT void wui_tk_ui_texture_snapshot_free(
    wui_tk_ui_texture_data **items,
    size_t count);

WUI_TK_EXPORT void wui_tk_ui_texture_acknowledge_destroyed(void);

/* Uploads pending UI texture creates/updates onto ctx and retires destroyed handles cleanly. */
WUI_TK_EXPORT wui_tk_status wui_tk_gpu_sync_ui_textures(wui_tk_gpu_context *ctx);

/* Looks up the GPU image handle synchronized onto ctx for ui_texture_id, or nil if unknown. */
WUI_TK_EXPORT wui_tk_image_handle wui_tk_gpu_lookup_ui_texture(
    const wui_tk_gpu_context *ctx,
    uint64_t ui_texture_id);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_RENDER_H */
