/* Internal cell-font stack: font instances, cell glyphs, the glyph cache, grapheme
 * interning, cell-aligned symbol drawing, and helpers shared across cell-font,
 * glyph cache, cell_draw, and the backends. */

#ifndef WUI_TK_FONT_INTERNAL_CELL_FONT_H
#define WUI_TK_FONT_INTERNAL_CELL_FONT_H

#include "font/internal/font_system.h"
#include "font/internal/style.h"
#include "wui_tk/font.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Returns true when code point cp with style prefers emoji presentation. */
bool wui_tk_font_prefers_emoji(uint32_t cp, uint16_t style);

#if defined(__APPLE__) && defined(WUI_TK_USE_CORETEXT)
#  define WUI_TK_FONT_DEFAULT_FAMILY "FiraCode Nerd Font Mono,SF Mono,Menlo,Monaco"
#else
#  define WUI_TK_FONT_DEFAULT_FAMILY "JetBrainsMono Nerd Font,JetBrainsMono,JetBrains Mono,FiraCode Nerd Font Mono"
#endif
#define WUI_TK_FONT_PT_TO_PX(pt) ((int)(((int64_t)(pt) * 96) / 72))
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

/* Returns the configured default point size for cell font instances in session. */
int wui_tk_font_configured_size(const wui_tk_font_session *session);

/* Sets the configured default point size for subsequently acquired font instances in session. */
void wui_tk_font_set_configured_size(wui_tk_font_session *session, int size_pt);

/* Resolves unset dimensions in size to session's configured defaults. */
static inline wui_tk_font_size wui_tk_font_size_resolve(
    const wui_tk_font_session *session,
    wui_tk_font_size size) {
    wui_tk_font_size out;
    int pt = size.pt > 0 ? size.pt : wui_tk_font_configured_size(session);
    if (pt < WUI_TK_FONT_MIN_SIZE_PT) {
        pt = WUI_TK_FONT_MIN_SIZE_PT;
    }
    if (pt > WUI_TK_FONT_MAX_SIZE_PT) {
        pt = WUI_TK_FONT_MAX_SIZE_PT;
    }
    out.pt = pt;
    out.scale_120 = size.scale_120 ? size.scale_120 : 120u;
    return out;
}

/* Converts font size to rounded pixel height using session's configured default size. */
int wui_tk_font_size_px(const wui_tk_font_session *session, wui_tk_font_size size);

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

/* Returns the height (row count) of glyph g. */
static inline int wui_tk_glyph_rows(const wui_tk_glyph *g) {
    return g->height;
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
bool wui_tk_glyph_color_plane(wui_tk_glyph *g);

/* Allocates and clears the subpixel alpha plane of glyph g and marks has_subpx_ink. */
bool wui_tk_glyph_subpx_plane(wui_tk_glyph *g);

/* Prepares the raster of glyph g for width columns and rows rows and zeroes it. */
bool wui_tk_glyph_prepare(wui_tk_glyph *g, unsigned width, unsigned rows);

/* Frees the raster, color, and subpixel buffers of glyph g and resets it to {0}. */
void wui_tk_glyph_release(wui_tk_glyph *g);

/* Acquires a reference to the font instance matching desc in session and creates the instance
 * when no match exists. Returns NULL if session or desc is NULL or the backend cannot open
 * and measure a face. Never changes session-wide font configuration: the instance renders
 * with session's configured family list regardless of desc->family_list. Call
 * wui_tk_font_set_family() to switch the family of every instance in session. Release the
 * reference with wui_tk_font_instance_unref(). Call from the main thread only. */
wui_tk_font_instance *wui_tk_font_instance_acquire(
    wui_tk_font_session *session,
    const wui_tk_font_instance_desc *desc);

/* Increments the reference count of fi and returns fi. */
wui_tk_font_instance *wui_tk_font_instance_ref(wui_tk_font_instance *fi);

/* Decrements the reference count of fi and frees it on zero. */
void wui_tk_font_instance_unref(wui_tk_font_instance *fi);

/* Returns the borrowed default font instance of session, or NULL before init / after teardown. */
wui_tk_font_instance *wui_tk_font_instance_default(wui_tk_font_session *session);

int wui_tk_font_instance_size_pt(const wui_tk_font_instance *fi);
uint32_t wui_tk_font_instance_scale_120(const wui_tk_font_instance *fi);
uint16_t wui_tk_font_instance_weight(const wui_tk_font_instance *fi);
bool wui_tk_font_instance_monospace(const wui_tk_font_instance *fi);

/* Renders glyph g for code point cp with style from fi (caller releases via wui_tk_glyph_release()). */
bool wui_tk_font_instance_render_glyph(
    const wui_tk_font_instance *fi,
    uint32_t cp,
    uint16_t style,
    wui_tk_glyph *g);

/* Renders glyph g for code point cp with style at quarter-pixel phase [0, 3]. */
bool wui_tk_font_instance_render_glyph_at(
    const wui_tk_font_instance *fi,
    uint32_t cp,
    uint16_t style,
    uint8_t phase,
    wui_tk_glyph *g);

/* Binds rasterization size and cell metrics of fi to the calling thread. */
void wui_tk_font_bind_thread(const wui_tk_font_instance *fi);

/* Returns the cell metrics currently bound to the calling thread. */
wui_tk_cell_metrics wui_tk_font_thread_cell_metrics(void);

/* Platform cell-font backend initialization and shutdown for session. */
bool wui_tk_font_backend_init(wui_tk_font_session *session);
void wui_tk_font_backend_shutdown(wui_tk_font_session *session);

/* Per-session cell-font configuration generation counter. */
uint64_t wui_tk_font_generation(const wui_tk_font_session *session);
void wui_tk_font_bump_generation(wui_tk_font_session *session);

/* Per-session cell-font hinting, antialiasing, smoothing, family, and directory configuration. */
void wui_tk_font_global_set_hint_style(
    wui_tk_font_session *session,
    wui_tk_font_hint_style style);
void wui_tk_font_global_set_aa_mode(
    wui_tk_font_session *session,
    wui_tk_font_aa_mode aa);
void wui_tk_font_set_smoothing(wui_tk_font_session *session, bool enabled);
void wui_tk_font_set_family(wui_tk_font_session *session, const char *name);
const char *wui_tk_font_get_family(const wui_tk_font_session *session);
/* Returns an owned array of UTF-8 names and sets count to its length.
 * A missing collection produces an empty list. */
char **wui_tk_font_list_families(wui_tk_font_session *session, size_t *count);
#ifdef _WIN32
/* Copies family names from the session's DirectWrite collection. Pass a
 * zero count. Free each name and the returned array after use. */
char **wui_tk_ft_dw_list_families(wui_tk_font_session *session, size_t *count);
#endif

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

/* Per-session cell-font and glyph-cache subsystem initialization. */
bool wui_tk_cell_font_init(wui_tk_font_session *session);

void wui_tk_glyph_cache_rebuild(wui_tk_font_instance *fi);
void wui_tk_glyph_cache_begin_frame(
    wui_tk_font_instance *fi,
    uint32_t default_fg,
    uint32_t default_bg);
void wui_tk_glyph_cache_refresh(wui_tk_font_instance *fi);

const wui_tk_glyph *wui_tk_glyph_cache_fetch_at(
    wui_tk_font_instance *fi,
    uint32_t cp,
    uint16_t style,
    uint8_t phase);
const uint32_t *wui_tk_glyph_cache_fetch_tile(
    wui_tk_font_instance *fi,
    uint32_t cp,
    uint16_t style);
void wui_tk_glyph_cache_shape_segment(
    wui_tk_font_instance *fi,
    const uint32_t *cps,
    int count,
    uint16_t style,
    wui_tk_glyph_span_fn emit,
    void *ctx);

/* Multi-codepoint grapheme cluster interning table. */
uint32_t wui_tk_glyph_intern(wui_tk_font_session *session, const uint32_t *cps, int len);
int wui_tk_glyph_intern_expand(
    wui_tk_font_session *session,
    uint32_t c,
    uint32_t *out,
    size_t out_cap);

/* Cell-aligned box, block, legacy-computing, and Powerline symbol drawing, plus 5x7 and unknown-box fallbacks. */
bool wui_tk_draw_cell_aligned_symbol(uint32_t cp, wui_tk_glyph *g);
void wui_tk_glyph_render_5x7(uint32_t cp, wui_tk_glyph *g);
void wui_tk_glyph_render_unknown_box(wui_tk_glyph *g);

/* Cell metrics of the font that the calling thread rasterizes with. */
extern _Thread_local wui_tk_cell_metrics wui_tk_font_thread_metrics;

typedef struct wui_tk_font_box {
    int x;
    int y;
    int w;
    int h;
} wui_tk_font_box;

bool wui_tk_glyph_reset(wui_tk_glyph *g, unsigned width, unsigned rows);
void wui_tk_font_thread_metrics_set(const wui_tk_cell_metrics *m);
void wui_tk_cell_face_activate(wui_tk_font_session *session, const wui_tk_cell_metrics *m);
bool wui_tk_cell_font_measure_desc(
    wui_tk_font_session *session,
    const wui_tk_font_instance_desc *desc,
    wui_tk_cell_metrics *out);
bool wui_tk_cell_font_register_file(wui_tk_font_session *session, const char *path);
wui_tk_status wui_tk_cell_font_register_dir(wui_tk_font_session *session, const char *path);

/* Stages the owned copy of the configured family list for a settings update and
 * returns it; the caller passes the copy to wui_tk_font_set_family_owned() or
 * frees it. Returns NULL when allocation fails, or when the test hook
 * wui_tk_font_test_stage_family_fail() forces the next copies to fail. */
char *wui_tk_font_stage_family(wui_tk_font_session *session, const char *name);

/* Installs the staged family list copy on session and reloads the family set, taking ownership. */
void wui_tk_font_set_family_owned(wui_tk_font_session *session, char *owned);

/* Test hook for the staged settings update: makes the next count staged family
 * copies on session fail with an allocation failure. */
void wui_tk_font_test_stage_family_fail(wui_tk_font_session *session, int count);

/* Releases the grapheme intern table of session and invalidates every ID it issued. */
void wui_tk_glyph_intern_reset(wui_tk_font_session *session);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_FONT_INTERNAL_CELL_FONT_H */
