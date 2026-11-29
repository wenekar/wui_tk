/* Font loading, HarfBuzz shaping, monospace grid caching, and R8/RGBA8 glyph atlas API.
 *
 * Contract: All descriptors, handles, and metric structures support zero-initialization
 * ({0}) as a valid neutral default. String and byte slices with len == 0 are empty
 * regardless of data pointer values; no function reads data when len == 0. */

#ifndef WUI_TK_FONT_H
#define WUI_TK_FONT_H

#include "wui_tk/arena.h"
#include "wui_tk/color.h"
#include "wui_tk/geom.h"
#include "wui_tk/scene.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Extended font role selectors complementing wui_tk_font_role in types.h. */
enum {
    WUI_TK_FONT_MONO_BOLD = 3,
    WUI_TK_FONT_ICON = 4,
    WUI_TK_FONT_ROLE_COUNT = 5
};

/* Default base UI font size in logical pixels when a caller passes 0. */
#define WUI_TK_FONT_DEFAULT_SIZE_PX 13.0f

/* Quarter-pixel subpixel phase count for grid-aligned glyph placement [0, 3]. */
#define WUI_TK_FONT_PHASE_COUNT 4u

/* Opaque handle owning font faces, shaping state, and the GPU-uploadable glyph atlas. */
typedef struct wui_tk_font_system wui_tk_font_system;

/* Generational handle identifying a registered font source inside a font system.
 * Zero-initialized {0, 0} represents the nil font face sentinel. */
typedef struct wui_tk_font_face {
    uint32_t index;
    uint32_t generation;
} wui_tk_font_face;

WUI_TK_STATIC_ASSERT(sizeof(wui_tk_font_face) == 8, "wui_tk_font_face must be 8 bytes");

/* Outline hinting policy applied during FreeType glyph rasterization. */
typedef enum wui_tk_font_hint_style {
    WUI_TK_FONT_HINT_AUTO = 0,
    WUI_TK_FONT_HINT_NONE = 1,
    WUI_TK_FONT_HINT_SLIGHT = 2,
    WUI_TK_FONT_HINT_MEDIUM = 3,
    WUI_TK_FONT_HINT_FULL = 4
} wui_tk_font_hint_style;

/* Antialiasing mode applied during glyph rasterization. */
typedef enum wui_tk_font_aa_mode {
    WUI_TK_FONT_AA_AUTO = 0,
    WUI_TK_FONT_AA_GRAYSCALE = 1,
    WUI_TK_FONT_AA_RGB = 2,
    WUI_TK_FONT_AA_BGR = 3,
    WUI_TK_FONT_AA_VRGB = 4,
    WUI_TK_FONT_AA_VBGR = 5,
    WUI_TK_FONT_AA_MONO = 6
} wui_tk_font_aa_mode;

/* Bit flags controlling font system creation in wui_tk_font_system_desc.flags. */
typedef enum wui_tk_font_system_flag {
    WUI_TK_FONT_SYS_NONE = 0,
    WUI_TK_FONT_SYS_DISABLE_SYSTEM_FONTS = 1 << 0,
    WUI_TK_FONT_SYS_DISABLE_RGBA8_ATLAS = 1 << 1
} wui_tk_font_system_flag;

/* Bit flags controlling font source registration in wui_tk_font_source_desc.flags. */
typedef enum wui_tk_font_source_flag {
    WUI_TK_FONT_SOURCE_NONE = 0,
    WUI_TK_FONT_SOURCE_MERGE = 1 << 0,
    WUI_TK_FONT_SOURCE_CENTER_ON_LINE = 1 << 1,
    WUI_TK_FONT_SOURCE_BORROW_BYTES = 1 << 2
} wui_tk_font_source_flag;

/* Bit flags controlling font descriptor requests in wui_tk_font_desc.flags. */
typedef enum wui_tk_font_desc_flag {
    WUI_TK_FONT_DESC_NONE = 0,
    WUI_TK_FONT_DESC_ITALIC = 1 << 0,
    WUI_TK_FONT_DESC_MONOSPACE = 1 << 1
} wui_tk_font_desc_flag;

/* Bit flags describing shaped or rasterized glyphs in wui_tk_shaped_glyph.flags. */
typedef enum wui_tk_glyph_flag {
    WUI_TK_GLYPH_NONE = 0,
    WUI_TK_GLYPH_VISIBLE = 1 << 0,
    WUI_TK_GLYPH_MISSING = 1 << 1,
    WUI_TK_GLYPH_COLOR = 1 << 2,
    WUI_TK_GLYPH_SUBPX = 1 << 3,
    WUI_TK_GLYPH_FALLBACK_5X7 = 1 << 4
} wui_tk_glyph_flag;

/* Bit flags describing monospace grid shaping styles. */
typedef enum wui_tk_grid_style_flag {
    WUI_TK_GRID_PLAIN = 0,
    WUI_TK_GRID_BOLD = 1 << 0,
    WUI_TK_GRID_ITALIC = 1 << 1,
    WUI_TK_GRID_EMOJI = 1 << 6,
    WUI_TK_GRID_TEXT = 1 << 7,
    WUI_TK_GRID_WIDE = 1 << 8
} wui_tk_grid_style_flag;

/* Dirty state flags reported by wui_tk_glyph_atlas.dirty_flags. */
typedef enum wui_tk_atlas_dirty_flag {
    WUI_TK_ATLAS_DIRTY_NONE = 0,
    WUI_TK_ATLAS_DIRTY_REGION = 1 << 0,
    WUI_TK_ATLAS_DIRTY_FULL = 1 << 1
} wui_tk_atlas_dirty_flag;

/* Inclusive [first, last] Unicode code point interval excluded from a font source. */
typedef struct wui_tk_codepoint_range {
    uint32_t first;
    uint32_t last;
} wui_tk_codepoint_range;

/* Configuration descriptor for wui_tk_font_system_create().
 * Zero-initialized {0} uses DPR 1.0, 1024 px initial atlas, 4096 px max atlas, and auto hinting. */
typedef struct wui_tk_font_system_desc {
    float device_pixel_ratio;
    uint32_t initial_atlas_size;
    uint32_t max_atlas_size;
    uint32_t flags;
    uint32_t hint_style;
    uint32_t aa_mode;
    wui_tk_str default_mono_family;
} wui_tk_font_system_desc;

/* Optional descriptor for wui_tk_font_add_bytes() and wui_tk_font_add_file().
 * Zero-initialized {0} creates a primary face at 13 px that copies input bytes. */
typedef struct wui_tk_font_source_desc {
    wui_tk_str name;
    float base_size_px;
    wui_tk_vec2f glyph_offset;
    const wui_tk_codepoint_range *exclude_ranges;
    uint32_t exclude_range_count;
    uint32_t face_index;
    uint32_t flags;
} wui_tk_font_source_desc;

/* Font query descriptor for wui_tk_font_get_metrics_desc().
 * Zero-initialized {0} selects WUI_TK_FONT_REGULAR at 13 px with weight 400. */
typedef struct wui_tk_font_desc {
    uint32_t role;
    uint32_t weight;
    uint32_t flags;
    float size_px;
    float device_pixel_ratio;
    wui_tk_str family_list;
} wui_tk_font_desc;

/* Vertical and cell metrics for one font role and logical pixel size.
 * Distances ascender_px and descender_px are non-negative distances from the baseline. */
typedef struct wui_tk_font_metrics {
    float ascender_px;
    float descender_px;
    float line_height_px;
    float cap_height_px;
    float cap_center_px;
    float cell_width_px;
    float cell_height_px;
    float baseline_px;
} wui_tk_font_metrics;

/* Bounding box and line statistics computed by proportional measurement and shaping. */
typedef struct wui_tk_text_bounds {
    float width;
    float height;
    float ink_min_x;
    float ink_min_y;
    float ink_max_x;
    float ink_max_y;
    float cap_center_y;
    uint32_t line_count;
    uint32_t glyph_count;
} wui_tk_text_bounds;

/* Placed and atlas-backed shaped glyph produced by proportional or grid shaping.
 * Zero-initialized {0} represents an empty invisible glyph. */
typedef struct wui_tk_shaped_glyph {
    uint32_t codepoint;
    uint32_t glyph_index;
    uint32_t byte_offset;
    uint32_t cluster;
    wui_tk_font_face face;
    wui_tk_rect2f quad;
    wui_tk_rect2f local_ink;
    float advance_x;
    float offset_x;
    float offset_y;
    float cap_top_offset;
    float cap_bottom_offset;
    int16_t atlas_x;
    int16_t atlas_y;
    uint16_t atlas_width;
    uint16_t atlas_height;
    uint16_t uv_min_x;
    uint16_t uv_min_y;
    uint16_t uv_max_x;
    uint16_t uv_max_y;
    uint16_t flags;
    uint8_t source_index;
    uint8_t phase;
} wui_tk_shaped_glyph;

/* Snapshot view of the R8 and RGBA8 glyph atlas pixel buffers and dirty upload state.
 * Pointers stay valid until the next shaping or atlas-mutating call on the owning font system. */
typedef struct wui_tk_glyph_atlas {
    const uint8_t *r8_pixels;
    const uint8_t *rgba8_pixels;
    uint32_t width;
    uint32_t height;
    uint32_t r8_stride;
    uint32_t rgba8_stride;
    uint64_t upload_serial;
    wui_tk_rect2i dirty_rect;
    uint32_t dirty_flags;
} wui_tk_glyph_atlas;

/* Returns the nil font face handle {0, 0}. */
static inline wui_tk_font_face wui_tk_font_face_nil(void) {
    wui_tk_font_face f;
    f.index = 0u;
    f.generation = 0u;
    return f;
}

/* Returns true when face is the nil sentinel (index == 0 or generation == 0). */
static inline bool wui_tk_font_face_is_nil(wui_tk_font_face face) {
    return face.index == 0u || face.generation == 0u;
}

/* Returns true when a and b match in both index and generation. */
static inline bool wui_tk_font_face_eq(wui_tk_font_face a, wui_tk_font_face b) {
    return a.index == b.index && a.generation == b.generation;
}

/* Creates a font system configured by desc (NULL applies default settings).
 * Returns NULL when memory allocation or backend initialization fails. */
WUI_TK_EXPORT wui_tk_font_system *wui_tk_font_system_create(const wui_tk_font_system_desc *desc);

/* Releases all faces, atlas pixel buffers, and backend state owned by sys.
 * Accepts NULL as a no-op. */
WUI_TK_EXPORT void wui_tk_font_system_destroy(wui_tk_font_system *sys);

/* Discards all registered faces, cached glyphs, and atlas pixels while keeping sys alive. */
WUI_TK_EXPORT void wui_tk_font_system_clear(wui_tk_font_system *sys);

/* Updates the device pixel ratio (clamped to [0.5, 8.0]) and resets cached atlas buckets on change. */
WUI_TK_EXPORT void wui_tk_font_system_set_dpr(wui_tk_font_system *sys, float dpr);

/* Returns the active device pixel ratio of sys, or 1.0 when sys is NULL. */
WUI_TK_EXPORT float wui_tk_font_system_get_dpr(const wui_tk_font_system *sys);

/* Returns a monotonic epoch counter incremented whenever faces, DPR, or raster settings change. */
WUI_TK_EXPORT uint64_t wui_tk_font_system_epoch(const wui_tk_font_system *sys);

/* Updates the rasterizer hinting policy and invalidates cached glyphs when the policy changes. */
WUI_TK_EXPORT void wui_tk_font_set_hint_style(wui_tk_font_system *sys, wui_tk_font_hint_style hint);

/* Updates the rasterizer antialiasing mode and invalidates cached glyphs when the mode changes. */
WUI_TK_EXPORT void wui_tk_font_set_aa_mode(wui_tk_font_system *sys, wui_tk_font_aa_mode aa);

/* Registers an OpenType or TrueType font from ttf_bytes under role (< WUI_TK_FONT_ROLE_COUNT).
 * Copies ttf_bytes internally by default so the caller may free ttf_bytes.data immediately.
 * When desc sets WUI_TK_FONT_SOURCE_BORROW_BYTES, borrows ttf_bytes.data without copying,
 * requiring the caller to keep ttf_bytes.data valid until clear or destroy.
 * Writes the new face handle to out_face when non-NULL; writes nil on failure. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_add_bytes(
    wui_tk_font_system *sys,
    uint32_t role,
    wui_tk_bytes ttf_bytes,
    const wui_tk_font_source_desc *desc,
    wui_tk_font_face *out_face);

/* Reads an OpenType or TrueType font file at UTF-8 path and registers it under role.
 * Never reads path.data when path.len == 0. Writes the face handle to out_face when non-NULL. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_add_file(
    wui_tk_font_system *sys,
    uint32_t role,
    wui_tk_str path,
    const wui_tk_font_source_desc *desc,
    wui_tk_font_face *out_face);

/* Appends system font fallback (Fontconfig on Linux, CoreText on macOS, DirectWrite on Windows)
 * to role with preferred CSS weight (0 defaults to 400). Excludes PUA icon range [0xE000, 0xF8FF]. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_enable_system_fallback(
    wui_tk_font_system *sys,
    uint32_t role,
    uint32_t weight);

/* Returns true when at least one external font face is registered for role. */
WUI_TK_EXPORT bool wui_tk_font_has_face(const wui_tk_font_system *sys, uint32_t role);

/* Returns true when face identifies a live registered font face inside sys. */
WUI_TK_EXPORT bool wui_tk_font_face_is_valid(const wui_tk_font_system *sys, wui_tk_font_face face);

/* Computes vertical and cell metrics for role at size_px (0 selects WUI_TK_FONT_DEFAULT_SIZE_PX).
 * Uses the built-in 5x7 emergency bitmap font when no external font face is registered for role. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_get_metrics(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    wui_tk_font_metrics *out_metrics);

/* Computes vertical and cell metrics for font descriptor desc. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_get_metrics_desc(
    wui_tk_font_system *sys,
    const wui_tk_font_desc *desc,
    wui_tk_font_metrics *out_metrics);

/* Returns the distance in logical pixels from line top to the visual center of 'H' at size_px.
 * Falls back to 5x7 cap metrics when no external font face is loaded, or size_px * 0.5 when sys is NULL. */
WUI_TK_EXPORT float wui_tk_font_cap_center(wui_tk_font_system *sys, uint32_t role, float size_px);

/* Returns the device-pixel-snapped distance in logical pixels from line top to the baseline at size_px.
 * Falls back to 5x7 baseline metrics when no external font face is loaded, or size_px * 0.8 when sys is NULL. */
WUI_TK_EXPORT float wui_tk_font_baseline(wui_tk_font_system *sys, uint32_t role, float size_px);

/* Appends WUI_TK_PRIM_GLYPH GPU instances for shaped glyphs[0..count) into scene using color.
 * Skips invisible glyphs; returns WUI_TK_ERR_INVALID_ARG when scene is NULL or count > 0 with NULL glyphs. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_shaped_glyphs(
    wui_tk_scene *scene,
    const wui_tk_shaped_glyph *glyphs,
    uint32_t count,
    wui_tk_color color);

/* Appends WUI_TK_PRIM_GLYPH GPU instances for shaped glyphs[0..count) into slice using color.
 * Skips invisible glyphs; returns WUI_TK_ERR_INVALID_ARG when slice is NULL or count > 0 with NULL glyphs. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_add_shaped_glyphs(
    wui_tk_slice *slice,
    const wui_tk_shaped_glyph *glyphs,
    uint32_t count,
    wui_tk_color color);

/* Measures UTF-8 text bounds with HarfBuzz shaping and optional wrapping at wrap_width_px (> 0).
 * Never reads utf8.data when utf8.len == 0. Writes bounds to out_bounds when non-NULL. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_measure_text(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    wui_tk_str utf8,
    float wrap_width_px,
    wui_tk_text_bounds *out_bounds);

/* Shapes and places UTF-8 text into caller-provided buffer out_glyphs[0..out_cap).
 * Never reads utf8.data when utf8.len == 0. Always writes total shaped glyph count to *out_count
 * when out_count is non-NULL; returns WUI_TK_ERR_OVERFLOW if out_cap is smaller than total glyphs
 * while filling up to out_cap entries. Writes bounds to out_bounds when non-NULL. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_shape_run(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    wui_tk_vec2f origin,
    wui_tk_str utf8,
    float wrap_width_px,
    wui_tk_shaped_glyph *out_glyphs,
    uint32_t out_cap,
    uint32_t *out_count,
    wui_tk_text_bounds *out_bounds);

/* Shapes and places UTF-8 text into storage allocated from arena.
 * Returned *out_glyphs stays valid until arena is reset, rewound, or destroyed.
 * Never reads utf8.data when utf8.len == 0. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_shape_run_arena(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    wui_tk_vec2f origin,
    wui_tk_str utf8,
    float wrap_width_px,
    wui_tk_arena *arena,
    wui_tk_shaped_glyph **out_glyphs,
    uint32_t *out_count,
    wui_tk_text_bounds *out_bounds);

/* Maps horizontal coordinate x_px (relative to line start) to the nearest caret byte offset in utf8.
 * Never reads utf8.data when utf8.len == 0. Writes byte offset and caret X when non-NULL. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_hit_test_x(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    wui_tk_str utf8,
    float x_px,
    size_t *out_byte_offset,
    float *out_caret_x);

/* Computes one wrapped line break inside utf8 fitting within max_width_px (> 0).
 * Writes the exclusive end byte offset of the line to *out_byte_end and line width to *out_line_width.
 * Advances by at least one code point on non-empty utf8 so iteration always terminates.
 * Never reads utf8.data when utf8.len == 0. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_word_break(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    wui_tk_str utf8,
    float max_width_px,
    size_t *out_byte_end,
    float *out_line_width);

/* Shapes a monospace grid run of count UTF-32 code points with style_flags (wui_tk_grid_style_flag)
 * at quarter-pixel phase [0, 3]. Writes up to out_cap glyphs into out_glyphs and total count into *out_count. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_shape_grid_run(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    const uint32_t *cps,
    uint32_t count,
    uint32_t style_flags,
    uint8_t phase,
    wui_tk_shaped_glyph *out_glyphs,
    uint32_t out_cap,
    uint32_t *out_count);

/* Shapes a monospace grid run into storage allocated from arena. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_shape_grid_run_arena(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    const uint32_t *cps,
    uint32_t count,
    uint32_t style_flags,
    uint8_t phase,
    wui_tk_arena *arena,
    wui_tk_shaped_glyph **out_glyphs,
    uint32_t *out_count);

/* Fetches or rasterizes one monospace grid glyph for code point cp at quarter-pixel phase [0, 3].
 * Safe for concurrent reads and lock-free slot publication when parallel mode is enabled. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_fetch_grid_glyph(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    uint32_t cp,
    uint32_t style_flags,
    uint8_t phase,
    wui_tk_shaped_glyph *out_glyph);

/* Enables or disables lock-free parallel grid cache mode.
 * When parallel is true, replaced cache payloads are deferred until wui_tk_font_flush_deferred(). */
WUI_TK_EXPORT void wui_tk_font_set_parallel(wui_tk_font_system *sys, bool parallel);

/* Frees deferred parallel grid cache payloads after worker threads finish a frame batch. */
WUI_TK_EXPORT void wui_tk_font_flush_deferred(wui_tk_font_system *sys);

/* Fills *out_atlas with current R8/RGBA8 glyph atlas dimensions, pixel pointers, and dirty rect. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_get_atlas(
    const wui_tk_font_system *sys,
    wui_tk_glyph_atlas *out_atlas);

/* Marks atlas pixels up through upload_serial as uploaded, clearing dirty state when serial matches. */
WUI_TK_EXPORT void wui_tk_font_atlas_mark_uploaded(wui_tk_font_system *sys, uint64_t upload_serial);

/* Returns the R8 alpha coverage at atlas pixel (x, y), or 0 when out of bounds or sys is NULL. */
WUI_TK_EXPORT uint8_t wui_tk_font_atlas_sample(const wui_tk_font_system *sys, int32_t x, int32_t y);

/* Returns the straight-alpha RGBA8 texel at atlas pixel (x, y), or {0} when out of bounds. */
WUI_TK_EXPORT wui_tk_color wui_tk_font_atlas_sample_rgba(const wui_tk_font_system *sys, int32_t x, int32_t y);

/* Completion notification callback invoked on the background system font scanner thread. */
typedef void (*wui_tk_font_scan_wake_fn)(void *userdata);

/* Shapes and bakes a single Unicode codepoint for role at size_px.
 * When allow_fallback is false, returns WUI_TK_ERR_NOT_FOUND unless codepoint maps to
 * an explicit source registered in role (excluding 5x7 and system-font fallbacks). */
WUI_TK_EXPORT wui_tk_status wui_tk_font_find_glyph(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    uint32_t codepoint,
    bool allow_fallback,
    wui_tk_shaped_glyph *out_glyph);

/* Prewarms cap-center and baseline metrics for standard UI sizes (Small, Body, Title, Hero)
 * scaled by scale across all roles that have registered explicit font sources. */
WUI_TK_EXPORT void wui_tk_font_prepare_cap_metrics(wui_tk_font_system *sys, float scale);

/* Discards cached placeholder/5x7 fallback glyphs across all role size buckets so missing glyphs
 * re-resolve cleanly after new fallback fonts arrive. Returns true if any entry was discarded. */
WUI_TK_EXPORT bool wui_tk_font_discard_missing_glyphs(wui_tk_font_system *sys);

/* Launches asynchronous system-font discovery once on a background worker thread and invokes
 * on_ready(userdata) upon completion. Safe to call repeatedly; subsequent calls are no-ops. */
WUI_TK_EXPORT void wui_tk_font_start_system_scan(
    wui_tk_font_system *sys,
    wui_tk_font_scan_wake_fn on_ready,
    void *userdata);

/* Polls background system-font discovery status and discards cached missing placeholders
 * once ready, incrementing wui_tk_font_fallback_epoch(). Returns true if placeholders cleared. */
WUI_TK_EXPORT bool wui_tk_font_poll_system_scan(wui_tk_font_system *sys);

/* Returns true when the system-font discovery scan has completed. */
WUI_TK_EXPORT bool wui_tk_font_system_scan_is_ready(const wui_tk_font_system *sys);

/* Returns the monotonic counter incremented whenever system-font fallback discards cached placeholders. */
WUI_TK_EXPORT uint64_t wui_tk_font_fallback_epoch(const wui_tk_font_system *sys);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_FONT_H */
