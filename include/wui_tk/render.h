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

/* Optional forward declaration for font rasterization fallback. */
struct wui_tk_font_system;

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

/* Returns the resolved wui_tk_render_isa level selected for r (never WUI_TK_ISA_AUTO). */
WUI_TK_EXPORT int wui_tk_renderer_isa(const wui_tk_renderer *r);

/* Synchronizes glyph atlas pixels into the underlying GPU context when active. */
WUI_TK_EXPORT wui_tk_status wui_tk_renderer_sync_glyph_atlas(
    wui_tk_renderer *r, const wui_tk_glyph_atlas_view *atlas);

/* Synchronizes both R8 and RGBA8 glyph atlases from fonts into r and marks upload_serial uploaded. */
WUI_TK_EXPORT wui_tk_status wui_tk_renderer_sync_font_atlas(
    wui_tk_renderer *r, struct wui_tk_font_system *fonts);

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
 * pixels with row stride stride_pixels. Clamps drawing to paint_clip when non-empty.
 * Optional atlas and fonts may be NULL when no text or glyph instances appear. */
WUI_TK_EXPORT wui_tk_status wui_tk_render_scene_cpu(
    const wui_tk_scene *scene,
    const wui_tk_glyph_atlas_view *atlas,
    struct wui_tk_font_system *fonts,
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
    struct wui_tk_font_system *fonts,
    uint8_t *out_rgba8,
    int32_t width,
    int32_t height,
    int32_t stride_bytes,
    wui_tk_rect2i paint_clip,
    wui_tk_color clear,
    float dpr,
    uint32_t frame_time_ms);

#endif /* WUI_TK_ENABLE_CPU_RENDER */

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_RENDER_H */
