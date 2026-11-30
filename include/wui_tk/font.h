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

/* Requested antialiasing mode. The Core Text atlas uses grayscale coverage
 * for non-color glyphs, including when an LCD mode is requested. */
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

/* Discards the cached missing-glyph placeholders on the first poll after background system-font
 * discovery finishes, incrementing wui_tk_font_fallback_epoch() when any were cleared. Later polls
 * do nothing. Returns true if placeholders cleared. Main thread only. */
WUI_TK_EXPORT bool wui_tk_font_poll_system_scan(wui_tk_font_system *sys);

/* Returns true when the system-font discovery scan has completed. */
WUI_TK_EXPORT bool wui_tk_font_system_scan_is_ready(const wui_tk_font_system *sys);

/* Returns the monotonic counter incremented whenever system-font fallback discards cached placeholders. */
WUI_TK_EXPORT uint64_t wui_tk_font_fallback_epoch(const wui_tk_font_system *sys);

/* ---------------------------------------------------------------------------
 * Terminal cell-font, instance, shaping, glyph cache, and cell-draw APIs
 * --------------------------------------------------------------------------- */

/* Style bitflags for monospace cell glyph caching and shaping. */
typedef enum wui_tk_font_style_flag {
    WUI_TK_FONT_STYLE_NONE = 0,
    WUI_TK_FONT_STYLE_BOLD = 1 << 0,
    WUI_TK_FONT_STYLE_ITALIC = 1 << 1,
    WUI_TK_FONT_STYLE_EMOJI = 1 << 6,
    WUI_TK_FONT_STYLE_TEXT = 1 << 7,
    WUI_TK_FONT_STYLE_WIDE = 1 << 8
} wui_tk_font_style_flag;

#define WUI_TK_FONT_STYLE_VARIANT_MASK (WUI_TK_FONT_STYLE_BOLD | WUI_TK_FONT_STYLE_ITALIC)

/* Font face style variant index matching WUI_TK_FONT_STYLE_VARIANT_MASK. */
typedef enum wui_tk_font_variant {
    WUI_TK_FONT_VARIANT_REGULAR = 0,
    WUI_TK_FONT_VARIANT_BOLD = 1,
    WUI_TK_FONT_VARIANT_ITALIC = 2,
    WUI_TK_FONT_VARIANT_BOLD_ITALIC = 3,
    WUI_TK_FONT_VARIANT_COUNT = 4
} wui_tk_font_variant;

WUI_TK_STATIC_ASSERT((unsigned)WUI_TK_FONT_VARIANT_BOLD == (unsigned)WUI_TK_FONT_STYLE_BOLD &&
                     (unsigned)WUI_TK_FONT_VARIANT_ITALIC == (unsigned)WUI_TK_FONT_STYLE_ITALIC &&
                     (unsigned)WUI_TK_FONT_VARIANT_BOLD_ITALIC == (unsigned)WUI_TK_FONT_STYLE_VARIANT_MASK &&
                     WUI_TK_FONT_VARIANT_COUNT == WUI_TK_FONT_STYLE_VARIANT_MASK + 1,
                     "wui_tk_font_variant must match wui_tk_font_style_flag variant bits");

/* Extracts the bold/italic variant index from cell style flags. */
static inline wui_tk_font_variant wui_tk_font_variant_of(uint16_t style) {
    return (wui_tk_font_variant)(style & WUI_TK_FONT_STYLE_VARIANT_MASK);
}

/* Returns true when code point cp with style prefers emoji presentation. */
WUI_TK_EXPORT bool wui_tk_font_prefers_emoji(uint32_t cp, uint16_t style);

#define WUI_TK_FONT_DEFAULT_SIZE_PT 10
#if defined(__APPLE__) && defined(WUI_TK_USE_CORETEXT)
#  define WUI_TK_FONT_DEFAULT_FAMILY "FiraCode Nerd Font Mono,SF Mono,Menlo,Monaco"
#else
#  define WUI_TK_FONT_DEFAULT_FAMILY "JetBrainsMono Nerd Font,JetBrainsMono,JetBrains Mono,FiraCode Nerd Font Mono"
#endif
#define WUI_TK_FONT_MIN_SIZE_PT 6
#define WUI_TK_FONT_MAX_SIZE_PT 1000
#define WUI_TK_FONT_PT_TO_PX(pt) ((pt) * 96 / 72)
#define WUI_TK_FONT_DEFAULT_PIXEL_SIZE WUI_TK_FONT_PT_TO_PX(WUI_TK_FONT_DEFAULT_SIZE_PT)
#define WUI_TK_FONT_RUN_MAX 32

#define WUI_TK_FONT_WEIGHT_MIN 100
#define WUI_TK_FONT_WEIGHT_REGULAR 400
#define WUI_TK_FONT_WEIGHT_BOLD_MIN 600
#define WUI_TK_FONT_WEIGHT_MAX 900

/* Base slant requested for a font instance descriptor. */
typedef enum wui_tk_font_slant {
    WUI_TK_FONT_SLANT_NORMAL = 0,
    WUI_TK_FONT_SLANT_ITALIC = 1,
    WUI_TK_FONT_SLANT_OBLIQUE = 2
} wui_tk_font_slant;

/* Point size and display scale in 1/120 units (120 = 1.0x).
 * Zero-initialized {0} resolves to configured default point size and 120 scale. */
typedef struct wui_tk_font_size {
    int pt;
    uint32_t scale_120;
} wui_tk_font_size;

/* Returns the configured default point size for cell font instances. */
WUI_TK_EXPORT int wui_tk_font_configured_size(void);

/* Sets the configured default point size for subsequently acquired font instances. */
WUI_TK_EXPORT void wui_tk_font_set_configured_size(int size_pt);

/* Resolves unset dimensions in size to configured defaults. */
static inline wui_tk_font_size wui_tk_font_size_resolve(wui_tk_font_size size) {
    wui_tk_font_size out;
    out.pt = size.pt > 0 ? size.pt : wui_tk_font_configured_size();
    out.scale_120 = size.scale_120 ? size.scale_120 : 120u;
    return out;
}

/* Converts font size to rounded pixel height. */
WUI_TK_EXPORT int wui_tk_font_size_px(wui_tk_font_size size);

/* Descriptor for acquiring a cached cell-font or proportional font instance.
 * Zero-initialized {0} uses configured family list, configured point size, 120 scale,
 * regular weight (400), normal slant, and monospace cell metrics. Every instance renders
 * with the configured family list, which wui_tk_font_set_family() changes for all instances. */
typedef struct wui_tk_font_instance_desc {
    /* Reserved for per-instance family selection. wui_tk_font_instance_acquire() ignores
     * the value; pass NULL. */
    const char *family_list;
    wui_tk_font_size size;
    uint16_t weight;
    uint8_t slant;
    bool proportional;
} wui_tk_font_instance_desc;

/* Returns clamped weight for desc (WUI_TK_FONT_WEIGHT_REGULAR when NULL or 0). */
static inline uint16_t wui_tk_font_instance_desc_weight(const wui_tk_font_instance_desc *desc) {
    if (!desc || !desc->weight) {
        return WUI_TK_FONT_WEIGHT_REGULAR;
    }
    if (desc->weight < WUI_TK_FONT_WEIGHT_MIN) {
        return WUI_TK_FONT_WEIGHT_MIN;
    }
    if (desc->weight > WUI_TK_FONT_WEIGHT_MAX) {
        return WUI_TK_FONT_WEIGHT_MAX;
    }
    return desc->weight;
}

/* Returns base WUI_TK_FONT_STYLE_{BOLD,ITALIC} flags implied by desc. */
static inline uint16_t wui_tk_font_instance_desc_base_style(const wui_tk_font_instance_desc *desc) {
    uint16_t style = 0u;
    if (!desc) {
        return 0u;
    }
    if (wui_tk_font_instance_desc_weight(desc) >= WUI_TK_FONT_WEIGHT_BOLD_MIN) {
        style |= WUI_TK_FONT_STYLE_BOLD;
    }
    if (desc->slant != WUI_TK_FONT_SLANT_NORMAL) {
        style |= WUI_TK_FONT_STYLE_ITALIC;
    }
    return style;
}

/* Cell dimensions and baseline metrics in device pixels for a font instance. */
typedef struct wui_tk_cell_metrics {
    int cell_w;
    int cell_h;
    int baseline;
    int pixel_size;
    int ink_rows;
} wui_tk_cell_metrics;

/* Opaque handle representing a reference-counted cell/text font instance with cached glyphs. */
typedef struct wui_tk_font_instance wui_tk_font_instance;

/* One 64-byte rasterized cell glyph holding alpha, optional subpixel RGB coverage, optional ARGB color,
 * and per-row 64-column ink bitmasks. Zero-initialized {0} is empty. */
typedef struct wui_tk_glyph {
    uint64_t *row_masks;
    uint8_t **alpha;
    uint8_t **subpx;
    uint32_t *color;
    void *raster;
    uint32_t raster_capacity;
    uint32_t color_capacity;
    uint32_t subpx_capacity;
    uint16_t width;
    uint16_t height;
    uint16_t mask_words : 11;
    uint16_t has_color : 1;
    uint16_t has_subpx_ink : 1;
    int16_t x_offset;
    int16_t y_offset;
    int16_t advance;
} wui_tk_glyph;

WUI_TK_STATIC_ASSERT(sizeof(wui_tk_glyph) == 64, "wui_tk_glyph must fit in one 64-byte cacheline");

/* Returns the height (row count) of glyph g. */
static inline int wui_tk_glyph_rows(const wui_tk_glyph *g) {
    return g->height;
}

/* Returns the ink mask words for row y of glyph g. */
static inline uint64_t *wui_tk_glyph_mask(const wui_tk_glyph *g, int y) {
    return g->row_masks + (size_t)y * (size_t)g->mask_words;
}

/* Sets the ink mask bit for column x in row y of glyph g. */
static inline void wui_tk_glyph_mark(wui_tk_glyph *g, int y, int x) {
    wui_tk_glyph_mask(g, y)[x >> 6] |= UINT64_C(1) << (x & 63);
}

/* Returns true when row y of glyph g has any inked pixels. */
static inline bool wui_tk_glyph_row_inked(const wui_tk_glyph *g, int y) {
    const uint64_t *m = wui_tk_glyph_mask(g, y);
    for (int i = 0; i < (int)g->mask_words; i++) {
        if (m[i]) {
            return true;
        }
    }
    return false;
}

/* Returns true when column x of row y in glyph g is inked. */
static inline bool wui_tk_glyph_inked(const wui_tk_glyph *g, int y, int x) {
    return ((wui_tk_glyph_mask(g, y)[x >> 6] >> (x & 63)) & 1u) != 0u;
}

/* Returns a pointer to the ARGB pixel at column x of row y in glyph g. */
static inline uint32_t *wui_tk_glyph_color_at(const wui_tk_glyph *g, int y, int x) {
    return g->color + (size_t)y * (size_t)g->width + (size_t)x;
}

/* Returns a pointer to the three RGB subpixel alpha bytes at column x of row y in glyph g. */
static inline const uint8_t *wui_tk_glyph_subpx_at(const wui_tk_glyph *g, int y, int x) {
    return g->subpx[y] + (size_t)x * 3u;
}

/* Allocates and clears the ARGB color plane of glyph g at its current dimensions. */
WUI_TK_EXPORT bool wui_tk_glyph_color_plane(wui_tk_glyph *g);

/* Allocates and clears the subpixel alpha plane of glyph g and marks has_subpx_ink. */
WUI_TK_EXPORT bool wui_tk_glyph_subpx_plane(wui_tk_glyph *g);

/* Prepares the raster of glyph g for width columns and rows rows and zeroes it. */
WUI_TK_EXPORT bool wui_tk_glyph_prepare(wui_tk_glyph *g, unsigned width, unsigned rows);

/* Frees the raster, color, and subpixel buffers of glyph g and resets it to {0}. */
WUI_TK_EXPORT void wui_tk_glyph_release(wui_tk_glyph *g);

/* Acquires a reference to the font instance matching desc and creates the instance when no
 * match exists. Returns NULL if desc is NULL or the backend cannot open and measure a face.
 * Never changes process-wide font configuration: the instance renders with the configured
 * family list regardless of desc->family_list. Call wui_tk_font_set_family() to switch the
 * family of every instance. Release the reference with wui_tk_font_instance_unref(). Call
 * from the main thread only. */
WUI_TK_EXPORT wui_tk_font_instance *wui_tk_font_instance_acquire(const wui_tk_font_instance_desc *desc);

/* Increments the reference count of fi and returns fi. */
WUI_TK_EXPORT wui_tk_font_instance *wui_tk_font_instance_ref(wui_tk_font_instance *fi);

/* Decrements the reference count of fi and frees it on zero. */
WUI_TK_EXPORT void wui_tk_font_instance_unref(wui_tk_font_instance *fi);

/* Returns the borrowed default font instance, or NULL before init / after shutdown. */
WUI_TK_EXPORT wui_tk_font_instance *wui_tk_font_instance_default(void);

/* Returns the cell metrics stored at the head of fi. */
static inline const wui_tk_cell_metrics *wui_tk_font_instance_metrics(const wui_tk_font_instance *fi) {
    return (const wui_tk_cell_metrics *)fi;
}

WUI_TK_EXPORT int wui_tk_font_instance_size_pt(const wui_tk_font_instance *fi);
WUI_TK_EXPORT uint32_t wui_tk_font_instance_scale_120(const wui_tk_font_instance *fi);
WUI_TK_EXPORT uint64_t wui_tk_font_instance_version(const wui_tk_font_instance *fi);
WUI_TK_EXPORT uint16_t wui_tk_font_instance_weight(const wui_tk_font_instance *fi);
WUI_TK_EXPORT bool wui_tk_font_instance_monospace(const wui_tk_font_instance *fi);

/* Renders glyph g for code point cp with style from fi (caller releases via wui_tk_glyph_release()). */
WUI_TK_EXPORT bool wui_tk_font_instance_render_glyph(
    const wui_tk_font_instance *fi,
    uint32_t cp,
    uint16_t style,
    wui_tk_glyph *g);

/* Renders glyph g for code point cp with style at quarter-pixel phase [0, 3]. */
WUI_TK_EXPORT bool wui_tk_font_instance_render_glyph_at(
    const wui_tk_font_instance *fi,
    uint32_t cp,
    uint16_t style,
    uint8_t phase,
    wui_tk_glyph *g);

/* Binds rasterization size and cell metrics of fi to the calling thread. */
WUI_TK_EXPORT void wui_tk_font_bind_thread(const wui_tk_font_instance *fi);

/* Returns the cell metrics currently bound to the calling thread. */
WUI_TK_EXPORT wui_tk_cell_metrics wui_tk_font_thread_cell_metrics(void);

/* Platform cell-font backend initialization, shutdown, and thread attach/detach. */
WUI_TK_EXPORT bool wui_tk_font_backend_init(void);
WUI_TK_EXPORT void wui_tk_font_backend_shutdown(void);
WUI_TK_EXPORT bool wui_tk_font_thread_attach(void);
WUI_TK_EXPORT void wui_tk_font_thread_detach(void);

/* Global cell-font configuration generation counter. */
WUI_TK_EXPORT uint64_t wui_tk_font_generation(void);
WUI_TK_EXPORT void wui_tk_font_bump_generation(void);

/* Global cell-font hinting, antialiasing, smoothing, family, and directory configuration. */
WUI_TK_EXPORT void wui_tk_font_global_set_hint_style(wui_tk_font_hint_style style);
WUI_TK_EXPORT void wui_tk_font_global_set_aa_mode(wui_tk_font_aa_mode aa);
WUI_TK_EXPORT void wui_tk_font_set_smoothing(bool enabled);
WUI_TK_EXPORT void wui_tk_font_set_family(const char *name);
WUI_TK_EXPORT const char *wui_tk_font_get_family(void);
WUI_TK_EXPORT void wui_tk_font_set_dev_fonts_dir(const char *dir);
WUI_TK_EXPORT char **wui_tk_font_list_families(size_t *count);

WUI_TK_EXPORT bool wui_tk_font_parse_hint_style(const char *str, wui_tk_font_hint_style *out);
WUI_TK_EXPORT bool wui_tk_font_parse_aa_mode(const char *str, wui_tk_font_aa_mode *out);
WUI_TK_EXPORT const char *wui_tk_font_hint_style_name(wui_tk_font_hint_style style);
WUI_TK_EXPORT const char *wui_tk_font_aa_mode_name(wui_tk_font_aa_mode aa);

/* Process-wide font configuration that wui_tk_font_set_settings() applies and
 * wui_tk_font_get_settings() reports. Zero-initialized {0} selects the default family list,
 * the default point size, automatic hinting, automatic antialiasing, and disabled smoothing. */
typedef struct wui_tk_font_settings {
    /* Comma-separated family list for cell-font text. NULL or an empty string selects
     * WUI_TK_FONT_DEFAULT_FAMILY. */
    const char *cell_family;
    /* Default point size for cell-font text. 0 or less selects WUI_TK_FONT_DEFAULT_SIZE_PT. */
    int cell_size_pt;
    /* Outline hinting policy for cell-font and scene text. */
    wui_tk_font_hint_style hinting;
    /* Antialiasing mode for cell-font and scene text. */
    wui_tk_font_aa_mode antialias;
    /* Core Text font smoothing. The FreeType and DirectWrite backends ignore the value. */
    bool smoothing;
} wui_tk_font_settings;

/* Raster mode tables of the active font backend. The tables are compile-time
 * static arrays filtered for the backend; callers never release them. */
typedef struct wui_tk_font_raster_modes {
    /* Null-terminated wui_tk_enum_name tables of hinting styles and antialiasing
     * modes the active backend supports. The first entry for each enum value is its
     * canonical name and later entries with the same value are accepted aliases,
     * so the tables work with WUI_TK_OPT_TYPE_ENUM. */
    const wui_tk_enum_name *hinting;
    const wui_tk_enum_name *antialias;
} wui_tk_font_raster_modes;

/* Snapshot of installed font family names allocated by wui_tk_font_new_family_list().
 * names contains count distinct strings in case-insensitive ascending order. */
typedef struct wui_tk_font_family_list {
    size_t count;
    const char *const *names;
} wui_tk_font_family_list;

/* Bit flags for wui_tk_font_attach_args.flags. */
typedef enum wui_tk_font_attach_flag {
    WUI_TK_FONT_ATTACH_NONE = 0,
    /* Appends the face to the faces already attached to its role instead of replacing them. */
    WUI_TK_FONT_ATTACH_MERGE = 1 << 0,
    /* Centers each glyph of the face vertically on the text line, as icon fonts require. */
    WUI_TK_FONT_ATTACH_CENTER_ON_LINE = 1 << 1
} wui_tk_font_attach_flag;

/* Options for wui_tk_font_attach_file() and wui_tk_font_attach_memory().
 * Zero-initialized {0} attaches face 0 as the primary face of WUI_TK_FONT_REGULAR at 13 px. */
typedef struct wui_tk_font_attach_args {
    /* Index of the face inside a font collection; 0 for a single-face file. */
    long face_index;
    /* Role whose scene text uses the face. */
    wui_tk_font_role role;
    /* Pixel size at which the face's glyphs match the role's primary face. 0 selects 13 px. */
    float base_size_px;
    /* Offset in logical pixels added to every glyph position of the face. */
    wui_tk_vec2f glyph_offset;
    /* Code point ranges that the face does not serve. Copied during the call. */
    const wui_tk_codepoint_range *exclude_ranges;
    uint32_t exclude_range_count;
    /* Combination of wui_tk_font_attach_flag values. */
    uint32_t flags;
} wui_tk_font_attach_args;

/* Applies settings process-wide and copies settings->cell_family, so the caller can reuse or free
 * the struct and its string when the call returns. NULL restores the defaults of a
 * zero-initialized wui_tk_font_settings. Only fields that differ from the current settings
 * take effect; a family change reloads the cell-font family set, and a hinting or
 * antialiasing change invalidates the cached glyphs of both font stacks. When the call
 * fails, the previous settings and epoch remain in place. Call from the main
 * thread between frames.
 * Errors: WUI_TK_ERR_INVALID_ARG when hinting or antialias is not a declared enum value;
 * WUI_TK_ERR_OUT_OF_MEMORY when preparing the family update fails. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_set_settings(const wui_tk_font_settings *settings);

/* Writes the current process-wide font settings to asettings. asettings->cell_family is
 * borrowed and remains valid until the next wui_tk_font_set_settings() or
 * wui_tk_font_done() call.
 * Errors: WUI_TK_ERR_INVALID_ARG when asettings is NULL. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_get_settings(wui_tk_font_settings *asettings);

/* Writes the static raster mode tables of the active font backend to amodes: the
 * hinting styles and antialiasing modes as null-terminated wui_tk_enum_name arrays
 * whose first entry per enum value is the canonical name and whose later entries with
 * the same value are accepted aliases, compatible with WUI_TK_OPT_TYPE_ENUM. The
 * tables need no release and stay valid for the process lifetime.
 * Errors: WUI_TK_ERR_INVALID_ARG when amodes is NULL. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_get_raster_modes(wui_tk_font_raster_modes *amodes);

/* Allocates a snapshot of the installed font families, including families of attached font
 * files, and writes it to alist. The list is empty when the platform cannot enumerate
 * families. Release the list with wui_tk_font_done_family_list().
 * Errors: WUI_TK_ERR_INVALID_ARG when alist is NULL; WUI_TK_ERR_OUT_OF_MEMORY when allocation
 * fails, in which case *alist is NULL. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_new_family_list(wui_tk_font_family_list **alist);

/* Releases list and every string in it. Accepts NULL as a no-op. */
WUI_TK_EXPORT void wui_tk_font_done_family_list(wui_tk_font_family_list *list);

/* Registers the OpenType or TrueType file at UTF-8 path for scene text of args->role until
 * wui_tk_font_done(). NULL args applies the defaults of a zero-initialized
 * wui_tk_font_attach_args. Without WUI_TK_FONT_ATTACH_MERGE, the face replaces every face
 * previously attached to the role. The file's families also become available to the
 * settings family list where the platform resolver supports single-file registration
 * (fontconfig and Core Text). Call from the main thread between frames.
 * Errors: WUI_TK_ERR_INVALID_ARG when path is NULL or empty, or args fails validation (role
 * out of range, negative face_index, unknown flags, or exclude ranges without an array);
 * WUI_TK_ERR_IO when the file cannot be read; WUI_TK_ERR_VALIDATION when the file is not a
 * usable font; WUI_TK_ERR_OUT_OF_MEMORY when allocation fails. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_attach_file(const char *path,
                                                    const wui_tk_font_attach_args *args);

/* Registers an in-memory OpenType or TrueType font for scene text of args->role, like
 * wui_tk_font_attach_file(). Borrows base without copying: keep the size bytes at base valid
 * and unchanged until wui_tk_font_done(). Cell-font text cannot use memory fonts.
 * Errors: WUI_TK_ERR_INVALID_ARG when base is NULL, size is 0, or args fails validation;
 * WUI_TK_ERR_VALIDATION when the bytes are not a usable font; WUI_TK_ERR_OUT_OF_MEMORY when
 * allocation fails. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_attach_memory(const void *base, size_t size,
                                                      const wui_tk_font_attach_args *args);

/* Registers the supported font files of the directory at path for cell-font family
 * resolution until wui_tk_font_done(), so a configured family that only the directory
 * provides can resolve after the call. Copies path, so the caller can reuse or free it
 * when the call returns. Families of accepted files are visible to
 * wui_tk_font_new_family_list() when the call returns. A repeated attachment of the
 * same path changes nothing. The call never creates the scene font system. Call from
 * the main thread between frames.
 * Errors: WUI_TK_ERR_INVALID_ARG when path is NULL or empty; WUI_TK_ERR_IO when the
 * directory cannot be read or the backend rejects registration; WUI_TK_ERR_OUT_OF_MEMORY
 * when allocation fails; WUI_TK_ERR_UNSUPPORTED when directory registration is
 * unavailable. Files registered before an error remain registered until teardown. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_attach_dir(const char *path);

/* Writes a counter that increases whenever a change can alter text measurement or rendering:
 * a settings change, an attached font, a system fallback face that becomes available, or a
 * display scale change. Compare a stored value against the current one to detect stale
 * cached text layout.
 * Errors: WUI_TK_ERR_INVALID_ARG when aepoch is NULL. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_get_epoch(uint64_t *aepoch);

/* Ends the font session: releases the cell-font stack and the shared scene font system,
 * invalidates grapheme IDs, and unregisters the application fonts that wui_tk registered
 * for the session. Call it after windows and renderers are destroyed and no other font
 * call follows. Configured settings carry into the next session; the caller can release
 * borrowed memory-font buffers when the call returns. Safe to call when no font stack
 * was initialized and to call more than once. */
WUI_TK_EXPORT void wui_tk_font_done(void);

/* Applies differences between prev and next font settings (NULL prev applies all fields). */
WUI_TK_EXPORT void wui_tk_font_apply_settings(
    const wui_tk_font_settings *prev,
    const wui_tk_font_settings *next);

/* Outcome of single-face shaping for a run. */
typedef enum wui_tk_font_shape_result {
    WUI_TK_FONT_SHAPE_UNAVAILABLE = 0,
    WUI_TK_FONT_SHAPE_NO_SUBST = 1,
    WUI_TK_FONT_SHAPE_SHAPED = 2
} wui_tk_font_shape_result;

/* Outcome of multi-column run shaping and cell fitting. */
typedef enum wui_tk_font_run_result {
    WUI_TK_FONT_RUN_UNAVAILABLE = 0,
    WUI_TK_FONT_RUN_UNCHANGED = 1,
    WUI_TK_FONT_RUN_SHAPED = 2
} wui_tk_font_run_result;

/* Borrowed shaped cell run emitted by wui_tk_glyph_cache_shape_segment(). */
typedef struct wui_tk_glyph_span {
    int start;
    int count;
    const wui_tk_glyph *cells;
    const uint32_t *tiles;
    uint64_t id;
} wui_tk_glyph_span;

typedef void (*wui_tk_glyph_span_fn)(void *ctx, const wui_tk_glyph_span *span);

/* Global cell-font and glyph-cache subsystem initialization and shutdown. */
WUI_TK_EXPORT bool wui_tk_cell_font_init(void);
WUI_TK_EXPORT void wui_tk_cell_font_shutdown(void);

WUI_TK_EXPORT void wui_tk_glyph_cache_rebuild(wui_tk_font_instance *fi);
WUI_TK_EXPORT void wui_tk_glyph_cache_begin_frame(
    wui_tk_font_instance *fi,
    uint32_t default_fg,
    uint32_t default_bg);
WUI_TK_EXPORT void wui_tk_glyph_cache_refresh(wui_tk_font_instance *fi);
WUI_TK_EXPORT void wui_tk_glyph_cache_set_parallel(bool on);
WUI_TK_EXPORT void wui_tk_glyph_cache_flush_deferred(void);
WUI_TK_EXPORT void wui_tk_glyph_cache_flush_frame(void);
WUI_TK_EXPORT void wui_tk_glyph_cache_thread_detach(void);

WUI_TK_EXPORT const wui_tk_glyph *wui_tk_glyph_cache_fetch(
    wui_tk_font_instance *fi,
    uint32_t cp,
    uint16_t style);
WUI_TK_EXPORT const wui_tk_glyph *wui_tk_glyph_cache_fetch_at(
    wui_tk_font_instance *fi,
    uint32_t cp,
    uint16_t style,
    uint8_t phase);
WUI_TK_EXPORT const uint32_t *wui_tk_glyph_cache_fetch_tile(
    wui_tk_font_instance *fi,
    uint32_t cp,
    uint16_t style);
WUI_TK_EXPORT void wui_tk_glyph_cache_shape_segment(
    wui_tk_font_instance *fi,
    const uint32_t *cps,
    int count,
    uint16_t style,
    wui_tk_glyph_span_fn emit,
    void *ctx);
WUI_TK_EXPORT bool wui_tk_glyph_cache_reserve_segment(int count);

/* Multi-codepoint grapheme cluster interning table. */
WUI_TK_EXPORT uint32_t wui_tk_glyph_intern(const uint32_t *cps, int len);
WUI_TK_EXPORT int wui_tk_glyph_intern_expand(uint32_t c, uint32_t *out, size_t out_cap);
WUI_TK_EXPORT uint32_t wui_tk_glyph_intern_epoch(void);

/* Cell-aligned box/block/legacy-computing symbol drawing and 5x7 / unknown-box fallbacks. */
WUI_TK_EXPORT bool wui_tk_is_cell_aligned_symbol(uint32_t cp);
WUI_TK_EXPORT bool wui_tk_draw_cell_aligned_symbol(uint32_t cp, wui_tk_glyph *g);
WUI_TK_EXPORT void wui_tk_glyph_render_5x7(uint32_t cp, wui_tk_glyph *g);
WUI_TK_EXPORT void wui_tk_glyph_render_unknown_box(wui_tk_glyph *g);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_FONT_H */
