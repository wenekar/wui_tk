/* Application font API: process-wide font settings, raster mode tables, installed
 * family enumeration, application font attachment, the text epoch, and font session
 * teardown. Every other font declaration is internal to wui_tk.
 *
 * Contract: wui_tk_font_settings and wui_tk_font_attach_args support
 * zero-initialization ({0}) as the documented default. */

#ifndef WUI_TK_FONT_H
#define WUI_TK_FONT_H

#include "wui_tk/geom.h"
#include "wui_tk/types.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Default, minimum, and maximum cell-font point sizes. wui_tk_font_settings.cell_size_pt
 * at or below 0 selects WUI_TK_FONT_DEFAULT_SIZE_PT, and text renders sizes outside
 * [WUI_TK_FONT_MIN_SIZE_PT, WUI_TK_FONT_MAX_SIZE_PT] at the nearest bound. */
#define WUI_TK_FONT_DEFAULT_SIZE_PT 10
#define WUI_TK_FONT_MIN_SIZE_PT 6
#define WUI_TK_FONT_MAX_SIZE_PT 1000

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

/* Inclusive [first, last] Unicode code point interval excluded from a font source. */
typedef struct wui_tk_codepoint_range {
    uint32_t first;
    uint32_t last;
} wui_tk_codepoint_range;

/* Process-wide font configuration that wui_tk_font_set_settings() applies and
 * wui_tk_font_get_settings() reports. Zero-initialized {0} selects the default family list,
 * the default point size, automatic hinting, automatic antialiasing, and disabled smoothing. */
typedef struct wui_tk_font_settings {
    /* Comma-separated family list for cell-font text. NULL or an empty string selects
     * the built-in monospace family list of the platform. */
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

/* Prepares the shared role-based font system before measuring or rendering a frame.
 * Creates the shared system on demand, applies dpr when positive, and polls background
 * system-font scan completion so stale fallback placeholders are discarded. Call on the
 * main thread before frame layout and text measurement. */
WUI_TK_EXPORT void wui_tk_font_begin_frame(float dpr);

/* Ends the font session: releases the cell-font stack and the shared scene font system,
 * invalidates grapheme IDs, and unregisters the application fonts that wui_tk registered
 * for the session. Call it after windows and renderers are destroyed and no other font
 * call follows. Configured settings carry into the next session; the caller can release
 * borrowed memory-font buffers when the call returns. Safe to call when no font stack
 * was initialized and to call more than once. */
WUI_TK_EXPORT void wui_tk_font_done(void);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_FONT_H */