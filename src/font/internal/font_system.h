/* Internal scene font system: font faces, HarfBuzz shaping, text measurement, monospace
 * grid caching, and the R8/RGBA8 glyph atlas behind the shared role-based fonts.
 *
 * Contract: All descriptors, handles, and metric structures support zero-initialization
 * ({0}) as a valid neutral default. String and byte slices with len == 0 are empty
 * regardless of data pointer values; no function reads data when len == 0. */

#ifndef WUI_TK_FONT_INTERNAL_FONT_SYSTEM_H
#define WUI_TK_FONT_INTERNAL_FONT_SYSTEM_H

#include "font/spi/atlas.h"
#include "font/spi/text.h"
#include "wui_tk/arena.h"
#include "wui_tk/color.h"
#include "wui_tk/font.h"
#include "wui_tk/geom.h"
#include "wui_tk/scene.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Quarter-pixel subpixel phase count for grid-aligned glyph placement [0, 3]. */
#define WUI_TK_FONT_PHASE_COUNT 4u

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

/* Bit flags describing monospace grid shaping styles. */
typedef enum wui_tk_grid_style_flag {
    WUI_TK_GRID_PLAIN = 0,
    WUI_TK_GRID_BOLD = 1 << 0,
    WUI_TK_GRID_ITALIC = 1 << 1,
    WUI_TK_GRID_EMOJI = 1 << 6,
    WUI_TK_GRID_TEXT = 1 << 7,
    WUI_TK_GRID_WIDE = 1 << 8
} wui_tk_grid_style_flag;

/* Configuration descriptor for wui_tk_font_system_create().
 * Zero-initialized {0} uses DPR 1.0, 512 px initial atlas, 4096 px max atlas, and auto hinting. */
typedef struct wui_tk_font_system_desc {
    float device_pixel_ratio;
    uint32_t initial_atlas_size;
    uint32_t max_atlas_size;
    uint32_t flags;
    uint32_t hint_style;
    uint32_t aa_mode;
    wui_tk_str default_mono_family;
    /* Optional owning font session whose per-session Fontconfig state should be shared. */
    wui_tk_font_session *session;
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

/* Font query descriptor for wui_tk_font_get_metrics_desc() and the other _desc functions.
 * Zero-initialized {0} selects WUI_TK_FONT_REGULAR at 13 px with weight 400 at the device
 * pixel ratio of the font system. A nonempty family_list (a CSS font-family list) or
 * WUI_TK_FONT_DESC_ITALIC selects a family chain that resolves the listed families through
 * attached faces and the platform family lookup and falls back to role for code points that
 * no listed family covers. A weight of 600 or more selects the bold variant of role
 * (WUI_TK_FONT_BOLD or WUI_TK_FONT_MONO_BOLD). */
typedef struct wui_tk_font_desc {
    uint32_t role;
    uint32_t weight;
    uint32_t flags;
    float size_px;
    /* Device pixel ratio, clamped to [0.5, 8], whose device pixels the measurement functions
     * snap metrics to, regardless of the ratio of the font system
     * (wui_tk_font_system_set_dpr()); 0 or less selects the ratio of the font system.
     * wui_tk_font_shape_run_arena_desc() ignores it. */
    float device_pixel_ratio;
    wui_tk_str family_list;
} wui_tk_font_desc;

/* Vertical and cell metrics for one font role and logical pixel size. ascender_px and
 * baseline_px are the distance from the line top to the baseline; face_ascender_px and
 * descender_px are non-negative distances from the baseline to the ascender and descender
 * lines of the primary face. */
typedef struct wui_tk_font_metrics {
    float ascender_px;
    float face_ascender_px;
    float descender_px;
    float line_height_px;
    float cap_height_px;
    float cap_center_px;
    float cell_width_px;
    float cell_height_px;
    float baseline_px;
} wui_tk_font_metrics;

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
wui_tk_font_system *wui_tk_font_system_create(const wui_tk_font_system_desc *desc);

/* Releases all faces, atlas pixel buffers, and backend state owned by sys.
 * Accepts NULL as a no-op. */
void wui_tk_font_system_destroy(wui_tk_font_system *sys);

/* Discards all registered faces, cached glyphs, and atlas pixels while keeping sys alive. */
void wui_tk_font_system_clear(wui_tk_font_system *sys);

/* Updates the device pixel ratio (clamped to [0.5, 8.0]) that sys rasterizes glyphs at. A
 * change empties the glyph atlas, drops the cached metrics of every ratio, and increments the
 * epoch; measurement at a fixed ratio returns the same results afterward. */
void wui_tk_font_system_set_dpr(wui_tk_font_system *sys, float dpr);

/* Returns the active device pixel ratio of sys, or 1.0 when sys is NULL. */
float wui_tk_font_system_get_dpr(const wui_tk_font_system *sys);

/* Returns a monotonic epoch counter incremented whenever faces, DPR, or raster settings change. */
uint64_t wui_tk_font_system_epoch(const wui_tk_font_system *sys);

/* Returns a monotonic counter incremented whenever a change of faces, family chains, system
 * fallback, hinting, or antialiasing can change text measurement at a fixed device pixel
 * ratio. Device pixel ratio switches and atlas growth and reclaims leave it unchanged,
 * because measurement at a ratio does not depend on the ratio of sys. */
uint64_t wui_tk_font_system_layout_epoch(const wui_tk_font_system *sys);

/* Updates the rasterizer hinting policy and invalidates cached glyphs when the policy changes. */
void wui_tk_font_set_hint_style(wui_tk_font_system *sys, wui_tk_font_hint_style hint);

/* Updates the rasterizer antialiasing mode and invalidates cached glyphs when the mode changes. */
void wui_tk_font_set_aa_mode(wui_tk_font_system *sys, wui_tk_font_aa_mode aa);

/* Registers an OpenType or TrueType font from ttf_bytes under role (< WUI_TK_FONT_ROLE_COUNT).
 * Copies ttf_bytes internally by default so the caller may free ttf_bytes.data immediately.
 * When desc sets WUI_TK_FONT_SOURCE_BORROW_BYTES, borrows ttf_bytes.data without copying,
 * requiring the caller to keep ttf_bytes.data valid until clear or destroy.
 * Writes the new face handle to out_face when non-NULL; writes nil on failure. */
wui_tk_status wui_tk_font_add_bytes(
    wui_tk_font_system *sys,
    uint32_t role,
    wui_tk_bytes ttf_bytes,
    const wui_tk_font_source_desc *desc,
    wui_tk_font_face *out_face);

/* Reads an OpenType or TrueType font file at UTF-8 path and registers it under role.
 * Never reads path.data when path.len == 0. Writes the face handle to out_face when non-NULL. */
wui_tk_status wui_tk_font_add_file(
    wui_tk_font_system *sys,
    uint32_t role,
    wui_tk_str path,
    const wui_tk_font_source_desc *desc,
    wui_tk_font_face *out_face);

/* Appends system font fallback (Fontconfig on Linux, CoreText on macOS, DirectWrite on Windows)
 * to role with preferred CSS weight (0 defaults to 400). Excludes PUA icon range [0xE000, 0xF8FF]. */
wui_tk_status wui_tk_font_enable_system_fallback(
    wui_tk_font_system *sys,
    uint32_t role,
    uint32_t weight);

/* Returns true when at least one external font face is registered for role. */
bool wui_tk_font_has_face(const wui_tk_font_system *sys, uint32_t role);

/* Returns true when face identifies a live registered font face inside sys. */
bool wui_tk_font_face_is_valid(const wui_tk_font_system *sys, wui_tk_font_face face);

/* Computes vertical and cell metrics for role at size_px (0 selects WUI_TK_FONT_DEFAULT_SIZE_PX).
 * Uses the built-in 5x7 emergency bitmap font when no external font face is registered for role. */
wui_tk_status wui_tk_font_get_metrics(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    wui_tk_font_metrics *out_metrics);

/* Computes vertical and cell metrics for font descriptor desc at desc->device_pixel_ratio. */
wui_tk_status wui_tk_font_get_metrics_desc(
    wui_tk_font_system *sys,
    const wui_tk_font_desc *desc,
    wui_tk_font_metrics *out_metrics);

/* Measures UTF-8 text bounds for font descriptor desc like wui_tk_font_measure_text(), at
 * desc->device_pixel_ratio. */
wui_tk_status wui_tk_font_measure_text_desc(
    wui_tk_font_system *sys,
    const wui_tk_font_desc *desc,
    wui_tk_str utf8,
    float wrap_width_px,
    wui_tk_text_bounds *out_bounds);

/* Maps x_px (logical pixels from the line start) to the nearest grapheme boundary of the
 * first line of utf8 (the bytes before the first line feed, without trailing carriage
 * returns). Writes the boundary byte offset to *out_byte_offset and its caret X to
 * *out_caret_x when non-NULL. Caret positions accumulate advances in logical order, and a
 * ligature shares its advance among the grapheme clusters it covers. */
wui_tk_status wui_tk_font_hit_test_desc(
    wui_tk_font_system *sys,
    const wui_tk_font_desc *desc,
    wui_tk_str utf8,
    float x_px,
    size_t *out_byte_offset,
    float *out_caret_x);

/* Writes the caret X in logical pixels of the last grapheme boundary at or before
 * byte_offset on the first line of utf8, with offsets past the line clamped to its end. */
wui_tk_status wui_tk_font_caret_x_desc(
    wui_tk_font_system *sys,
    const wui_tk_font_desc *desc,
    wui_tk_str utf8,
    size_t byte_offset,
    float *out_caret_x);

/* Writes the byte length of the longest grapheme-aligned prefix of the first line of utf8
 * whose width fits max_width_px, and that width to *out_width when non-NULL. */
wui_tk_status wui_tk_font_fit_text_desc(
    wui_tk_font_system *sys,
    const wui_tk_font_desc *desc,
    wui_tk_str utf8,
    float max_width_px,
    size_t *out_byte_len,
    float *out_width);

/* Shapes and places UTF-8 text with font descriptor desc into storage allocated from arena,
 * like wui_tk_font_shape_run_arena() for a role, at the device pixel ratio of sys, because
 * the glyph atlas holds bitmaps of that ratio only. A nonempty desc->family_list or
 * WUI_TK_FONT_DESC_ITALIC shapes through a family chain. line_height_px is the distance in
 * logical pixels between the tops of consecutive lines; 0 or less selects desc->size_px, and a
 * larger value adds half of the difference above each line. Returned *out_glyphs stays
 * valid until arena is reset, rewound, or destroyed. Never reads utf8.data when
 * utf8.len == 0. */
wui_tk_status wui_tk_font_shape_run_arena_desc(
    wui_tk_font_system *sys,
    const wui_tk_font_desc *desc,
    wui_tk_vec2f origin,
    wui_tk_str utf8,
    float wrap_width_px,
    float line_height_px,
    wui_tk_arena *arena,
    wui_tk_shaped_glyph **out_glyphs,
    uint32_t *out_count,
    wui_tk_text_bounds *out_bounds);

/* Starts a frame for the glyph atlas of sys. When a glyph found no space in the atlas at its
 * maximum size during the previous frame, empties the atlas, so that later layouts bake their
 * glyphs into a fresh atlas, and increments the epoch; glyph atlas coordinates and UVs shaped
 * before the call then become invalid. Keeps the full atlas instead when the previous frame
 * laid out no glyph that found no space, or when the glyphs of the previous frames exceed an
 * empty atlas and the previous frame dropped only glyphs that frames dropped since the atlas
 * was last emptied, so that an unchanged oversized frame, fully or partly repainted, stops
 * changing the epoch (docs/font-api.md, "Full glyph atlas"). Returns true when the atlas was
 * reclaimed. */
bool wui_tk_font_atlas_begin_frame(wui_tk_font_system *sys);

/* Returns true when the next wui_tk_font_atlas_begin_frame() call for sys empties the atlas,
 * so that glyphs that the current frame dropped find space in the next frame; see
 * wui_tk_font_needs_frame(). Returns false for a NULL sys. */
bool wui_tk_font_atlas_frame_pending(wui_tk_font_system *sys);

/* Releases every family chain of sys so that each resolves its families again on next use,
 * forgets the code points for which system fallback found no face, and increments the epoch
 * when a live chain existed. Call after the platform family set changes, such as after a font
 * directory attachment. */
void wui_tk_font_reset_family_chains(wui_tk_font_system *sys);

/* Returns the distance in logical pixels from line top to the visual center of 'H' at size_px.
 * Falls back to 5x7 cap metrics when no external font face is loaded, or size_px * 0.5 when sys is NULL. */
float wui_tk_font_cap_center(wui_tk_font_system *sys, uint32_t role, float size_px);

/* Returns the device-pixel-snapped distance in logical pixels from line top to the baseline at size_px.
 * Falls back to 5x7 baseline metrics when no external font face is loaded, or size_px * 0.8 when sys is NULL. */
float wui_tk_font_baseline(wui_tk_font_system *sys, uint32_t role, float size_px);

/* Appends WUI_TK_PRIM_GLYPH GPU instances for shaped glyphs[0..count) into scene using color.
 * Skips invisible glyphs; returns WUI_TK_ERR_INVALID_ARG when scene is NULL or count > 0 with NULL glyphs. */
wui_tk_status wui_tk_scene_add_shaped_glyphs(
    wui_tk_scene *scene,
    const wui_tk_shaped_glyph *glyphs,
    uint32_t count,
    wui_tk_color color);

/* Appends WUI_TK_PRIM_GLYPH GPU instances for shaped glyphs[0..count) into slice using color.
 * Skips invisible glyphs; returns WUI_TK_ERR_INVALID_ARG when slice is NULL or count > 0 with NULL glyphs. */
wui_tk_status wui_tk_slice_add_shaped_glyphs(
    wui_tk_slice *slice,
    const wui_tk_shaped_glyph *glyphs,
    uint32_t count,
    wui_tk_color color);

/* Measures UTF-8 text bounds with HarfBuzz shaping and optional wrapping at wrap_width_px (> 0).
 * Never reads utf8.data when utf8.len == 0. Writes bounds to out_bounds when non-NULL. */
wui_tk_status wui_tk_font_measure_text(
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
wui_tk_status wui_tk_font_shape_run(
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

/* Maps horizontal coordinate x_px (relative to line start) to the nearest caret byte offset in utf8.
 * Never reads utf8.data when utf8.len == 0. Writes byte offset and caret X when non-NULL. */
wui_tk_status wui_tk_font_hit_test_x(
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
wui_tk_status wui_tk_font_word_break(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    wui_tk_str utf8,
    float max_width_px,
    size_t *out_byte_end,
    float *out_line_width);

/* Shapes a monospace grid run of count UTF-32 code points with style_flags (wui_tk_grid_style_flag)
 * at quarter-pixel phase [0, 3]. Writes up to out_cap glyphs into out_glyphs and total count into *out_count. */
wui_tk_status wui_tk_font_shape_grid_run(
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
wui_tk_status wui_tk_font_shape_grid_run_arena(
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
wui_tk_status wui_tk_font_fetch_grid_glyph(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    uint32_t cp,
    uint32_t style_flags,
    uint8_t phase,
    wui_tk_shaped_glyph *out_glyph);

/* Enables or disables lock-free parallel grid cache mode.
 * When parallel is true, replaced cache payloads are deferred until wui_tk_font_flush_deferred(). */
void wui_tk_font_set_parallel(wui_tk_font_system *sys, bool parallel);

/* Frees deferred parallel grid cache payloads after worker threads finish a frame batch. */
void wui_tk_font_flush_deferred(wui_tk_font_system *sys);

/* Returns the R8 alpha coverage at atlas pixel (x, y), or 0 when out of bounds or sys is NULL. */
uint8_t wui_tk_font_atlas_sample(const wui_tk_font_system *sys, int32_t x, int32_t y);

/* Returns the straight-alpha RGBA8 texel at atlas pixel (x, y), or {0} when out of bounds. */
wui_tk_color wui_tk_font_atlas_sample_rgba(const wui_tk_font_system *sys, int32_t x, int32_t y);

/* Rescales glyph-atlas UNORM16 UVs on WUI_TK_PRIM_GLYPH instances after an atlas resize from
 * (old_w, old_h) to (new_w, new_h). Skips non-glyph instances and non-atlas texture slots. */
void wui_tk_font_rescale_glyph_uvs(
    wui_tk_instance *instances,
    uint32_t count,
    uint32_t old_w,
    uint32_t old_h,
    uint32_t new_w,
    uint32_t new_h);

/* Completion notification callback invoked on the background system font scanner thread. */
typedef void (*wui_tk_font_scan_wake_fn)(void *userdata);

/* Shapes and bakes a single Unicode codepoint for role at size_px.
 * When allow_fallback is false, returns WUI_TK_ERR_NOT_FOUND unless codepoint maps to
 * an explicit source registered in role (excluding 5x7 and system-font fallbacks). */
wui_tk_status wui_tk_font_find_glyph(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    uint32_t codepoint,
    bool allow_fallback,
    wui_tk_shaped_glyph *out_glyph);

/* Discards cached placeholder/5x7 fallback glyphs across all role size buckets so missing glyphs
 * re-resolve cleanly after new fallback fonts arrive, and forgets the code points for which
 * system fallback found no face. Returns true if any glyph entry was discarded. */
bool wui_tk_font_discard_missing_glyphs(wui_tk_font_system *sys);

/* Sets the default completion callback used if wui_tk_font_start_system_scan() is later called
 * with a NULL on_ready callback. No-op once a scan has started. */
void wui_tk_font_set_scan_wake(
    wui_tk_font_system *sys,
    wui_tk_font_scan_wake_fn on_ready,
    void *userdata);

/* Launches asynchronous system-font discovery once on a background worker thread and invokes
 * on_ready(userdata) (or the default wake callback when on_ready is NULL) upon completion.
 * Safe to call repeatedly; subsequent calls are no-ops. */
void wui_tk_font_start_system_scan(
    wui_tk_font_system *sys,
    wui_tk_font_scan_wake_fn on_ready,
    void *userdata);

/* Discards the cached missing-glyph placeholders on the first poll after background system-font
 * discovery finishes, incrementing wui_tk_font_fallback_epoch() when any were cleared. Later polls
 * do nothing. Returns true if placeholders cleared. Main thread only. */
bool wui_tk_font_poll_system_scan(wui_tk_font_system *sys);

/* Returns true when wui_tk_font_start_system_scan() has been invoked on sys. */
bool wui_tk_font_system_scan_is_started(const wui_tk_font_system *sys);

/* Returns true when the system-font discovery scan has completed. */
bool wui_tk_font_system_scan_is_ready(const wui_tk_font_system *sys);

/* Returns the monotonic counter incremented whenever system-font fallback discards cached placeholders. */
uint64_t wui_tk_font_fallback_epoch(const wui_tk_font_system *sys);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_FONT_INTERNAL_FONT_SYSTEM_H */
