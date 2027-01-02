/* Application font API: font session lifecycle, per-session settings, raster mode tables,
 * installed family enumeration, application font attachment, the text epoch, frame
 * preparation, and text measurement. Every other font declaration is internal to wui_tk.
 *
 * Contract: wui_tk_font_settings, wui_tk_font_attach_args, and wui_tk_font_text_style
 * support zero-initialization ({0}) as the documented default. */

#ifndef WUI_TK_FONT_H
#define WUI_TK_FONT_H

#include "wui_tk/geom.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque font session owning per-session font configuration, attached fonts,
 * role-based font system state, and cell-font glyph caches. Create with
 * wui_tk_font_new_session() and release with wui_tk_font_done_session(). */
typedef struct wui_tk_font_session wui_tk_font_session;

/* Default, minimum, and maximum cell-font point sizes. wui_tk_font_settings.cell_size_pt
 * at or below 0 selects WUI_TK_FONT_DEFAULT_SIZE_PT, and text renders sizes outside
 * [WUI_TK_FONT_MIN_SIZE_PT, WUI_TK_FONT_MAX_SIZE_PT] at the nearest bound. */
#define WUI_TK_FONT_DEFAULT_SIZE_PT 10
#define WUI_TK_FONT_MIN_SIZE_PT 6
#define WUI_TK_FONT_MAX_SIZE_PT 1000

/* Outline hinting policy. At 8 through 20 device pixels per em, FreeType AUTO
 * uses light vertical hinting and higher contrast for Noto Sans and Noto Sans
 * Mono. It can shift upright glyphs up to half a device pixel horizontally.
 * At a device pixel ratio of 1 or less, every Core Text style except NONE moves
 * horizontal strokes to whole device pixels and rounds their thickness. MEDIUM and
 * FULL do the same with vertical strokes. None of these changes affects advances. */
typedef enum wui_tk_font_hint_style {
    WUI_TK_FONT_HINT_AUTO = 0,
    WUI_TK_FONT_HINT_NONE = 1,
    WUI_TK_FONT_HINT_SLIGHT = 2,
    WUI_TK_FONT_HINT_MEDIUM = 3,
    WUI_TK_FONT_HINT_FULL = 4
} wui_tk_font_hint_style;

/* Requested antialiasing mode. RGB and BGR specify the horizontal order of
 * LCD subpixels. VRGB and VBGR specify the vertical order. The Core Text atlas
 * uses grayscale coverage for non-color glyphs, even in an LCD mode. */
typedef enum wui_tk_font_aa_mode {
    WUI_TK_FONT_AA_AUTO = 0,
    WUI_TK_FONT_AA_GRAYSCALE = 1,
    WUI_TK_FONT_AA_RGB = 2,
    WUI_TK_FONT_AA_BGR = 3,
    WUI_TK_FONT_AA_VRGB = 4,
    WUI_TK_FONT_AA_VBGR = 5,
    WUI_TK_FONT_AA_MONO = 6
} wui_tk_font_aa_mode;

/* Inclusive [first, last] Unicode code point interval excluded from a font source. */
typedef struct wui_tk_codepoint_range {
    uint32_t first;
    uint32_t last;
} wui_tk_codepoint_range;

/* Per-session font configuration that wui_tk_font_set_settings() applies and
 * wui_tk_font_get_settings() reports. Zero-initialized {0} selects the default family list,
 * the default point size, automatic hinting, automatic antialiasing, and disabled smoothing. */
typedef struct wui_tk_font_settings {
    /* Comma-separated family list for cell-font text. NULL or an empty string selects
     * the built-in monospace family list of the platform. On FreeType builds, an entry that
     * contains a path separator can name a font file; an entry without one is always a
     * family name, even when the working directory has a file with that name. */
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

/* Text style that the session text helpers (wui_tk_font_get_text_metrics(),
 * wui_tk_font_measure_text_px(), wui_tk_font_hit_test_text(), wui_tk_font_get_caret_x(), and
 * wui_tk_font_fit_text()) measure with. Zero-initialized {0} selects the faces of
 * WUI_TK_FONT_REGULAR at 13 logical pixels, weight 400, upright, at a device pixel ratio of 1.
 * Every length that a helper takes or writes is in physical pixels. */
typedef struct wui_tk_font_text_style {
    /* Comma-separated CSS font-family list, such as "Inter, system-ui, sans-serif". Each
     * family resolves to a face that the session attached (matched by family name) or to an
     * installed face of the platform; generic families (serif, sans-serif, monospace,
     * system-ui, and the other CSS generic keywords) resolve to platform defaults. A family
     * that does not resolve is skipped. NULL or an empty string selects the faces of role.
     * The helpers read the string during the call and do not retain it. */
    const char *family;
    /* Role whose faces serve the code points that no listed family covers. A weight of 600
     * or more selects WUI_TK_FONT_BOLD for WUI_TK_FONT_REGULAR and WUI_TK_FONT_MONO_BOLD for
     * WUI_TK_FONT_MONO. */
    wui_tk_font_role role;
    /* CSS font weight in [0, 1000]; 0 selects 400. On Windows, a variable font of an
     * installed family opens at its default instance, so weight does not change that font's
     * advances (docs/font-api.md, "Variable fonts"). */
    uint32_t weight;
    /* Selects italic faces of the listed families. A family without an italic face
     * measures with its upright face. */
    bool italic;
    /* Font size (em height) in physical pixels. 0 selects 13 logical pixels. */
    float size_px;
    /* Physical pixels per logical pixel. 0 selects 1. Metrics snap to the physical pixels of
     * this ratio, regardless of the ratio that the last wui_tk_font_begin_frame() call for
     * the session applied, so pass the ratio of the window that draws the text. */
    float device_pixel_ratio;
} wui_tk_font_text_style;

/* Vertical metrics of a text style in physical pixels. The primary face of a style is the
 * face of its first resolved family, or the first face of its role when no family resolves. */
typedef struct wui_tk_font_text_metrics {
    /* Distance from the baseline up to the ascender line of the primary face. */
    float ascent_px;
    /* Distance from the baseline down to the descender line of the primary face. */
    float descent_px;
    /* Line advance that measurement and wrapping use: the font size. */
    float line_height_px;
    /* Distance from the line top to the vertical center of capital letters. */
    float cap_center_px;
    /* Distance from the line top to the baseline. */
    float baseline_px;
} wui_tk_font_text_metrics;

/* Extent of measured text in physical pixels. */
typedef struct wui_tk_font_text_extent {
    /* Advance width of the widest line. */
    float width_px;
    /* Line count times the line height. */
    float height_px;
    /* Number of lines after line feeds and wrapping; 1 for an empty string. */
    uint32_t line_count;
} wui_tk_font_text_extent;

/* Allocates an independent font session with default settings and writes it to asession.
 * Release the session with wui_tk_font_done_session() after every wui_tk_renderer, window,
 * and host borrowing the session has been destroyed.
 * Errors: WUI_TK_ERR_INVALID_ARG when asession is NULL; WUI_TK_ERR_OUT_OF_MEMORY when
 * allocation fails, in which case *asession is NULL. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_new_session(wui_tk_font_session **asession);

/* Ends session, releasing its cell-font stack, grapheme table, role-based font system, and
 * registered application fonts. Accepts NULL as a no-op. Destroy every wui_tk_renderer and
 * host borrowing session before calling this function, and do not use session afterward.
 * Callers can release borrowed memory-font buffers attached to session when the call returns. */
WUI_TK_EXPORT void wui_tk_font_done_session(wui_tk_font_session *session);

/* Applies settings to session and copies settings->cell_family, so the caller can reuse or
 * free the struct and its string when the call returns. NULL settings restores the defaults
 * of a zero-initialized wui_tk_font_settings. Only fields that differ from the current
 * settings of session take effect; a family change reloads the cell-font family set, and a
 * hinting or antialiasing change invalidates the cached glyphs of both font stacks in
 * session. When the call fails, the previous settings and epoch remain in place. Call from
 * the main thread between frames.
 * Errors: WUI_TK_ERR_INVALID_ARG when session is NULL, or hinting or antialias is not a
 * declared enum value; WUI_TK_ERR_OUT_OF_MEMORY when preparing the family update fails. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_set_settings(
    wui_tk_font_session *session, const wui_tk_font_settings *settings);

/* Writes the current font settings of session to asettings. asettings->cell_family is
 * borrowed and remains valid until the next wui_tk_font_set_settings() or
 * wui_tk_font_done_session() call on session.
 * Errors: WUI_TK_ERR_INVALID_ARG when session or asettings is NULL. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_get_settings(
    const wui_tk_font_session *session, wui_tk_font_settings *asettings);

/* Writes the static raster mode tables of the active font backend to amodes: the
 * hinting styles and antialiasing modes as null-terminated wui_tk_enum_name arrays
 * whose first entry per enum value is the canonical name and whose later entries with
 * the same value are accepted aliases, compatible with WUI_TK_OPT_TYPE_ENUM. The
 * tables require no release and stay valid for the process lifetime.
 * Errors: WUI_TK_ERR_INVALID_ARG when amodes is NULL. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_get_raster_modes(wui_tk_font_raster_modes *amodes);

/* Allocates a snapshot of the installed font families visible to session and writes it to
 * alist. Except on Windows, which lists only the system collection, the snapshot includes
 * the families of font files and directories attached to session. The list is empty when the
 * platform cannot enumerate families. Release the list with wui_tk_font_done_family_list().
 * Errors: WUI_TK_ERR_INVALID_ARG when session or alist is NULL; WUI_TK_ERR_OUT_OF_MEMORY
 * when allocation fails, in which case *alist is NULL. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_new_family_list(
    wui_tk_font_session *session, wui_tk_font_family_list **alist);

/* Releases list and every string in it. Accepts NULL as a no-op. */
WUI_TK_EXPORT void wui_tk_font_done_family_list(wui_tk_font_family_list *list);

/* Registers the OpenType or TrueType file at UTF-8 path for scene text of args->role in
 * session until wui_tk_font_done_session(session). NULL args applies the defaults of a
 * zero-initialized wui_tk_font_attach_args. Without WUI_TK_FONT_ATTACH_MERGE, the face
 * replaces every face previously attached to the role in session. On Linux, the attached
 * scene face retains its bytes if the file changes. Attach the file again to load a new
 * version. If the platform resolver supports single-file registration (Fontconfig
 * or Core Text), the session also lists the file's families in the font settings.
 * Call from the main thread between frames.
 * Errors: WUI_TK_ERR_INVALID_ARG when session is NULL, path is NULL or empty, or args fails
 * validation (role out of range, negative face_index, unknown flags, or exclude ranges
 * without an array); WUI_TK_ERR_IO when the file cannot be read; WUI_TK_ERR_VALIDATION when
 * the file is not a usable font; WUI_TK_ERR_OUT_OF_MEMORY when allocation fails. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_attach_file(
    wui_tk_font_session *session, const char *path, const wui_tk_font_attach_args *args);

/* Registers an in-memory OpenType or TrueType font for scene text of args->role in session,
 * like wui_tk_font_attach_file(). Borrows base without copying: keep the size bytes at base
 * valid and unchanged until wui_tk_font_done_session(session). Cell-font text cannot use
 * memory fonts.
 * Errors: WUI_TK_ERR_INVALID_ARG when session or base is NULL, size is 0, or args fails
 * validation; WUI_TK_ERR_VALIDATION when the bytes are not a usable font;
 * WUI_TK_ERR_OUT_OF_MEMORY when allocation fails. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_attach_memory(
    wui_tk_font_session *session, const void *base, size_t size,
    const wui_tk_font_attach_args *args);

/* Registers the supported font files of the directory at path for cell-font family
 * resolution in session until wui_tk_font_done_session(session), so a configured family
 * provided by the directory can resolve after the call. Copies path, so the caller can reuse
 * or free it when the call returns. Families of accepted files are visible to
 * wui_tk_font_new_family_list(session, ...) when the call returns. Fontconfig isolates
 * attached directories per session, whereas Core Text registers font URLs at process scope
 * until the last referencing session closes. A repeated attachment of the same path changes
 * nothing. The call never creates the role-based font system. Call from the main thread
 * between frames.
 * Errors: WUI_TK_ERR_INVALID_ARG when session is NULL or path is NULL or empty;
 * WUI_TK_ERR_IO when the directory cannot be read or the backend rejects registration;
 * WUI_TK_ERR_OUT_OF_MEMORY when allocation fails; WUI_TK_ERR_UNSUPPORTED when directory
 * registration is unavailable. Files registered before an error remain registered until
 * teardown. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_attach_dir(
    wui_tk_font_session *session, const char *path);

/* Writes a counter for session that increases whenever a change can alter text measurement
 * or rendering in session: a settings change, an attached font, a system fallback face that
 * becomes available, a display scale change, or a glyph atlas that grows or is emptied after
 * running out of space. Compare a stored value against the current one to detect stale cached
 * text layout or rendered text.
 * Errors: WUI_TK_ERR_INVALID_ARG when session or aepoch is NULL. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_get_epoch(
    const wui_tk_font_session *session, uint64_t *aepoch);

/* Prepares the role-based font system of session before measuring or rendering a frame.
 * Creates the role-based system on demand, applies dpr when positive as the device pixel ratio
 * that text runs rasterize at (the text helpers measure at the ratio of their style instead),
 * polls background system-font scan completion so stale fallback placeholders are discarded,
 * and starts a new frame for the glyph atlas: empties an atlas that ran out of space during
 * the previous frame, which increments the epoch (wui_tk_font_get_epoch()), unless even an
 * empty atlas could not hold the glyphs of the previous frames and the previous frame dropped
 * only glyphs that frames dropped before (docs/font-api.md, "Full glyph atlas"). Call once per
 * frame on the main thread before frame layout and text measurement. Ignores a NULL session. */
WUI_TK_EXPORT void wui_tk_font_begin_frame(wui_tk_font_session *session, float dpr);

/* Returns true when text drawn since the last wui_tk_font_begin_frame() call for session
 * omitted glyphs because the glyph atlas was full, and the next wui_tk_font_begin_frame() call
 * empties the atlas so that the glyphs can draw. Call on the main thread after rendering a
 * frame, and render another frame when the function returns true, even without other
 * changes; otherwise the text stays incomplete until the next frame. wui_tk_app_run() renders
 * that frame. Returns false for a NULL session and for a session without a role-based font
 * system. */
WUI_TK_EXPORT bool wui_tk_font_needs_frame(const wui_tk_font_session *session);

/* Writes the vertical metrics of style (NULL selects the defaults of a zero-initialized
 * wui_tk_font_text_style) in session to ametrics. Creates the role-based font system of
 * session on first use, so call from the main thread. A family list resolves once and stays
 * cached among the most recently used styles of session, so repeated calls with the same
 * style do not allocate.
 * Errors: WUI_TK_ERR_INVALID_ARG when session or ametrics is NULL, or style fails validation
 * (role out of range, weight above 1000, a negative or non-finite size or ratio, or a size
 * above 2048 logical pixels); WUI_TK_ERR_OUT_OF_MEMORY when allocation fails. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_get_text_metrics(
    wui_tk_font_session *session, const wui_tk_font_text_style *style,
    wui_tk_font_text_metrics *ametrics);

/* Measures text (UTF-8) with style in session and writes its extent to aextent. Line feeds
 * start new lines, and a positive wrap_width_px wraps lines at spaces, or inside a word that
 * is wider than wrap_width_px; 0 or less disables wrapping. The calling rules of
 * wui_tk_font_get_text_metrics() apply.
 * Errors: WUI_TK_ERR_INVALID_ARG when session or aextent is NULL, text.data is NULL with a
 * nonzero text.len, or style fails validation; WUI_TK_ERR_OUT_OF_MEMORY when allocation
 * fails. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_measure_text_px(
    wui_tk_font_session *session, const wui_tk_font_text_style *style, wui_tk_str text,
    float wrap_width_px, wui_tk_font_text_extent *aextent);

/* Maps x_px, measured from the start of the first line of text (the bytes before the first
 * line feed), to the nearest caret position and writes its byte offset to aoffset and its x
 * to acaret_x_px when acaret_x_px is non-NULL. Caret positions lie on grapheme cluster
 * boundaries and accumulate advances in logical order; a ligature shares its advance among
 * the grapheme clusters it covers. x_px at or below 0 selects offset 0, and x_px past the
 * line end selects the line end. The calling rules of wui_tk_font_get_text_metrics() apply.
 * Errors: WUI_TK_ERR_INVALID_ARG when session or aoffset is NULL, text.data is NULL with a
 * nonzero text.len, x_px is not finite, or style fails validation;
 * WUI_TK_ERR_OUT_OF_MEMORY when allocation fails. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_hit_test_text(
    wui_tk_font_session *session, const wui_tk_font_text_style *style, wui_tk_str text,
    float x_px, size_t *aoffset, float *acaret_x_px);

/* Writes to ax_px the caret x of byte offset on the first line of text, measured from the
 * line start. An offset inside a grapheme cluster selects the start of that cluster, and an
 * offset past the line end selects the line end. Caret positions follow the rules of
 * wui_tk_font_hit_test_text(), and the calling rules of wui_tk_font_get_text_metrics() apply.
 * Errors: WUI_TK_ERR_INVALID_ARG when session or ax_px is NULL, text.data is NULL with a
 * nonzero text.len, or style fails validation; WUI_TK_ERR_OUT_OF_MEMORY when allocation
 * fails. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_get_caret_x(
    wui_tk_font_session *session, const wui_tk_font_text_style *style, wui_tk_str text,
    size_t offset, float *ax_px);

/* Writes to alen the byte length of the longest prefix of the first line of text that ends
 * on a grapheme cluster boundary and whose width fits max_width_px, and that width to
 * awidth_px when awidth_px is non-NULL. The prefix never ends inside a UTF-8 sequence or a
 * grapheme cluster; it is empty when the first grapheme cluster is wider than max_width_px
 * or max_width_px is 0 or less. The calling rules of wui_tk_font_get_text_metrics() apply.
 * Errors: WUI_TK_ERR_INVALID_ARG when session or alen is NULL, text.data is NULL with a
 * nonzero text.len, max_width_px is not finite, or style fails validation;
 * WUI_TK_ERR_OUT_OF_MEMORY when allocation fails. */
WUI_TK_EXPORT wui_tk_status wui_tk_font_fit_text(
    wui_tk_font_session *session, const wui_tk_font_text_style *style, wui_tk_str text,
    float max_width_px, size_t *alen, float *awidth_px);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_FONT_H */
