/* Core-to-core font SPI for proportional text shaping, pixel-space text run layout, and
 * cap-metric prewarming. */

#ifndef WUI_TK_FONT_SPI_TEXT_H
#define WUI_TK_FONT_SPI_TEXT_H

#include "font/spi/atlas.h"
#include "wui_tk/arena.h"
#include "wui_tk/geom.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Default base UI font size in logical pixels when a caller passes 0. */
#define WUI_TK_FONT_DEFAULT_SIZE_PX 13.0f

/* Generational handle identifying a registered font source inside a font system.
 * Zero-initialized {0, 0} represents the nil font face sentinel. */
typedef struct wui_tk_font_face {
    uint32_t index;
    uint32_t generation;
} wui_tk_font_face;

WUI_TK_STATIC_ASSERT(sizeof(wui_tk_font_face) == 8, "wui_tk_font_face must be 8 bytes");

/* Bit flags describing shaped or rasterized glyphs in wui_tk_shaped_glyph.flags. */
typedef enum wui_tk_glyph_flag {
    WUI_TK_GLYPH_NONE = 0,
    WUI_TK_GLYPH_VISIBLE = 1 << 0,
    WUI_TK_GLYPH_MISSING = 1 << 1,
    WUI_TK_GLYPH_COLOR = 1 << 2,
    WUI_TK_GLYPH_SUBPX = 1 << 3,
    WUI_TK_GLYPH_FALLBACK_5X7 = 1 << 4,
    /* The glyph has ink, but its bitmap is not in the glyph atlas: the bitmap exceeds the
     * maximum atlas size, or the atlas at its maximum size had no space left. */
    WUI_TK_GLYPH_DROPPED = 1 << 5
} wui_tk_glyph_flag;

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

/* Prewarms cap-center and baseline metrics for standard UI sizes (Small, Body, Title, Hero)
 * scaled by scale across all roles that have registered explicit font sources. */
void wui_tk_font_prepare_cap_metrics(wui_tk_font_system *sys, float scale);

/* Shapes and places UTF-8 text into storage allocated from arena.
 * Returned *out_glyphs stays valid until arena is reset, rewound, or destroyed.
 * Never reads utf8.data when utf8.len == 0. */
wui_tk_status wui_tk_font_shape_run_arena(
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

/* Writes to aepoch a counter that changes whenever text measurement with the session text
 * helpers of wui_tk/font.h can change at a fixed device pixel ratio: a change of settings,
 * attached faces, family chains, or system fallback faces. Unlike wui_tk_font_get_epoch(),
 * the counter ignores device pixel ratio switches and glyph atlas growth and reclaims, which
 * leave measurements at each ratio unchanged, because the helpers measure at the ratio of
 * their style rather than at the ratio that wui_tk_font_begin_frame() applied. Compare a
 * stored value against the current one to detect stale measurements.
 * Errors: WUI_TK_ERR_INVALID_ARG when session or aepoch is NULL. */
wui_tk_status wui_tk_font_get_layout_epoch(const wui_tk_font_session *session, uint64_t *aepoch);

/* Largest font size in physical pixels that wui_tk_font_shape_text_run_px() accepts, so that
 * the glyphs of common scripts fit the largest glyph atlas (4096 pixels square). */
#define WUI_TK_FONT_TEXT_RUN_MAX_SIZE_PX 2048.0f

/* Maximum UTF-8 byte length that the session caches across shaping calls. */
#define WUI_TK_RUN_CACHE_MAX_KEY_LEN 256u

/* Pixel-space proportional text run that a renderer lays out with
 * wui_tk_font_shape_text_run_px(). Every length is in physical pixels. Zero-initialized {0}
 * selects the faces of WUI_TK_FONT_REGULAR at weight 400, upright, without wrapping, and is
 * rejected for its zero size. */
typedef struct wui_tk_font_text_run_desc {
    /* Comma-separated CSS font-family list resolved like wui_tk_font_text_style.family; an
     * empty slice selects the faces of role. */
    wui_tk_str family;
    /* Role whose faces serve the code points that no listed family covers. */
    uint32_t role;
    /* CSS font weight in [0, 1000]; 0 selects 400. */
    uint32_t weight;
    /* Selects italic faces of the listed families. */
    bool italic;
    /* Font size (em height) in (0, WUI_TK_FONT_TEXT_RUN_MAX_SIZE_PX]. */
    float size_px;
    /* Distance between the tops of consecutive lines; 0 selects size_px. A line height
     * larger than size_px adds half of the difference above each line (CSS half-leading). */
    float line_height_px;
    /* Wrap width; 0 or less disables wrapping. */
    float wrap_width_px;
    /* Vertical residual (ideal unrounded line top minus the run's integer top) for single-line
     * centered runs, so line-centered icon glyphs snap once to the box center instead of
     * inheriting the line top's rounding error. */
    float center_y_offset_px;
} wui_tk_font_text_run_desc;

/* Visible glyph of a laid-out pixel-space text run: the position of its bitmap in physical
 * pixels relative to the run origin (the top-left corner of the first line box) and the
 * rectangle that the bitmap occupies in the glyph atlas. */
typedef struct wui_tk_font_run_glyph {
    int32_t x;
    int32_t y;
    uint16_t atlas_x;
    uint16_t atlas_y;
    uint16_t width;
    uint16_t height;
    /* WUI_TK_GLYPH_COLOR for a straight-alpha RGBA8 color bitmap, WUI_TK_GLYPH_SUBPX for an
     * [R, G, B, luma] subpixel bitmap in the RGBA8 plane, or neither for R8 coverage. */
    uint16_t flags;
    uint16_t reserved;
} wui_tk_font_run_glyph;

/* Result of wui_tk_font_shape_text_run_px(). glyphs borrows storage of the session's
 * role-based font system that stays valid until the next wui_tk_font_shape_text_run_px() call
 * on the same session; atlas stays valid until the next shaping or atlas-mutating call on
 * that font system. */
typedef struct wui_tk_font_text_run_layout {
    const wui_tk_font_run_glyph *glyphs;
    uint32_t glyph_count;
    /* Visible glyphs whose bitmaps are not in the atlas (WUI_TK_GLYPH_DROPPED). */
    uint32_t dropped_count;
    /* Session text epoch (wui_tk_font_get_epoch()) after shaping. Within the session, the
     * atlas rectangle of a glyph identifies its bitmap until the epoch changes. */
    uint64_t epoch;
    /* Key that, with the atlas rectangle of a glyph, identifies the glyph's bitmap across
     * sessions: the process-unique session ID shifted into the upper 32 bits, XORed with
     * epoch. Each session has its own atlas, whose rectangles hold different bitmaps at equal
     * epochs, so a renderer that caches glyphs of several sessions keys them with this value.
     * Keys of different sessions or epochs differ while session IDs and epochs stay below
     * 2^32. */
    uint64_t cache_key;
    /* Glyph atlas snapshot taken after shaping. */
    wui_tk_glyph_atlas atlas;
} wui_tk_font_text_run_layout;

/* Shapes the UTF-8 text run utf8 with desc through the role-based font system of session,
 * which must already exist (wui_tk_font_begin_frame() creates it), and writes the visible
 * glyphs and an atlas snapshot to alayout. Physical lengths convert to the logical pixels of
 * the font system with its device pixel ratio, so the glyph bitmaps match the physical size.
 * When one of the run's glyphs finds no space in the atlas at its maximum size, and the atlas
 * had space when the call started and has not been emptied since the current frame started
 * (wui_tk_font_begin_frame()), the call empties the atlas, which increments the epoch, and
 * shapes the run again once. Glyphs that do not fit are counted in alayout->dropped_count
 * (docs/font-api.md, "Full glyph atlas"). Call from the thread that renders frames.
 * Errors: WUI_TK_ERR_INVALID_ARG when session, desc, or alayout is NULL, utf8.data is NULL
 * with a nonzero utf8.len, or desc fails validation (role out of range, weight above 1000, or
 * a size, line height, or wrap width that is not finite or out of range);
 * WUI_TK_ERR_NOT_FOUND when the role-based font system of session does not exist;
 * WUI_TK_ERR_OUT_OF_MEMORY when allocation fails. */
wui_tk_status wui_tk_font_shape_text_run_px(
    wui_tk_font_session *session,
    const wui_tk_font_text_run_desc *desc,
    wui_tk_str utf8,
    wui_tk_font_text_run_layout *alayout);

/* Shapes the pixel-space text run utf8 with desc through sys, like
 * wui_tk_font_shape_text_run_px() but into storage allocated from arena and with every shaped
 * glyph, so that audits can measure the ink and cap boxes of a run. The glyphs are placed
 * relative to the run origin in the logical pixels of sys; *out_scale receives the device
 * pixel ratio of sys, which converts their lengths to the physical pixels of desc. Never
 * empties a full atlas. *out_glyphs stays valid until arena is reset, rewound, or destroyed.
 * Errors: WUI_TK_ERR_INVALID_ARG when an argument is NULL, utf8.data is NULL with a nonzero
 * utf8.len, or desc fails the validation of wui_tk_font_shape_text_run_px();
 * WUI_TK_ERR_OUT_OF_MEMORY or WUI_TK_ERR_OVERFLOW when the glyphs cannot be stored. */
wui_tk_status wui_tk_font_shape_text_run_arena(
    wui_tk_font_system *sys,
    const wui_tk_font_text_run_desc *desc,
    wui_tk_str utf8,
    wui_tk_arena *arena,
    wui_tk_shaped_glyph **out_glyphs,
    uint32_t *out_count,
    float *out_scale);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_FONT_SPI_TEXT_H */
