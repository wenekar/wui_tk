/* Runtime theme catalog, preview/commit manager, and palette-to-CSS bridge. */

#ifndef WUI_TK_LOOK_H
#define WUI_TK_LOOK_H

#include "wui_tk/arena.h"
#include "wui_tk/css.h"
#include "wui_tk/palette.h"
#include "wui_tk/platform.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Color scheme polarity declared by a catalog theme. */
typedef enum wui_tk_theme_polarity {
    WUI_TK_POLARITY_UNKNOWN = 0,
    WUI_TK_POLARITY_DARK = 1,
    WUI_TK_POLARITY_LIGHT = 2
} wui_tk_theme_polarity;

/* Metadata describing one catalog theme entry.
 * Slices stay valid until catalog modification or wui_tk_look_destroy(). */
typedef struct wui_tk_look_theme {
    wui_tk_str name;
    wui_tk_str label;
    uint32_t polarity;
    uint32_t preset;
    wui_tk_str css_path;
} wui_tk_look_theme;

/* Callback invoked after the active appearance changes on preview, cancel, or apply. */
typedef void (*wui_tk_look_changed_fn)(void *userdata);

/* Opaque internal state owned by wui_tk_look. */
struct wui_tk_look_impl;

/* Theme manager coordinating built-in presets, custom CSS overlays, and live previews.
 * Zero-initialized {0} is valid and initializes lazily on first wui_tk_look_init() or call. */
typedef struct wui_tk_look {
    struct wui_tk_look_impl *impl;
} wui_tk_look;

/* Initializes look with the four built-in wui_tk theme presets and initial_preset.
 * Returns WUI_TK_OK on success or WUI_TK_ERR_OUT_OF_MEMORY on allocation failure. */
WUI_TK_EXPORT wui_tk_status wui_tk_look_init(
    wui_tk_look *look,
    wui_tk_theme_preset initial_preset,
    const wui_tk_metrics *metrics);

/* Initializes look in directory-catalog mode loading .theme INI metadata and .css files.
 * initial_theme may be empty, a catalog theme name/label, or a .css file path. */
WUI_TK_EXPORT wui_tk_status wui_tk_look_init_catalog(
    wui_tk_look *look,
    wui_tk_str initial_theme,
    const wui_tk_metrics *metrics);

/* Overrides the application identity used by catalog mode directory discovery. */
WUI_TK_EXPORT void wui_tk_look_set_identity(
    wui_tk_look *look,
    const wui_tk_app_identity *identity);

/* Sets an optional development themes directory scanned in catalog mode. */
WUI_TK_EXPORT void wui_tk_look_set_dev_themes_dir(
    wui_tk_look *look,
    wui_tk_str dir);

/* Cancels any active preview and rescans the theme catalog, returning total entries. */
WUI_TK_EXPORT size_t wui_tk_look_rescan(wui_tk_look *look);

/* Releases all catalog entries, stylesheets, and internal storage owned by look and resets *look to zero. */
WUI_TK_EXPORT void wui_tk_look_destroy(wui_tk_look *look);

/* Registers a listener invoked after the active appearance changes; NULL removes the listener. */
WUI_TK_EXPORT void wui_tk_look_set_listener(
    wui_tk_look *look,
    wui_tk_look_changed_fn changed,
    void *userdata);

/* Registers an additional named theme with optional CSS overlay text in the catalog. */
WUI_TK_EXPORT wui_tk_status wui_tk_look_register_theme(
    wui_tk_look *look,
    wui_tk_str name,
    wui_tk_str label,
    wui_tk_theme_polarity polarity,
    const wui_tk_palette *palette,
    wui_tk_str css_overlay);

/* Updates metrics used when regenerating base stylesheet rules and notifies listener if changed. */
WUI_TK_EXPORT wui_tk_status wui_tk_look_set_metrics(
    wui_tk_look *look,
    const wui_tk_metrics *metrics);

/* Returns the number of themes in look's catalog. */
WUI_TK_EXPORT size_t wui_tk_look_theme_count(const wui_tk_look *look);

/* Copies metadata for catalog theme index into *out_theme and returns true when valid. */
WUI_TK_EXPORT bool wui_tk_look_theme_at(
    const wui_tk_look *look,
    size_t index,
    wui_tk_look_theme *out_theme);

/* Activates catalog theme index as a temporary preview without changing committed state. */
WUI_TK_EXPORT bool wui_tk_look_preview(wui_tk_look *look, size_t index);

/* Returns the active preview theme index, or -1 when no preview is active. */
WUI_TK_EXPORT int32_t wui_tk_look_previewed(const wui_tk_look *look);

/* Commits the active preview appearance as the committed appearance without notifying listeners. */
WUI_TK_EXPORT void wui_tk_look_commit(wui_tk_look *look);

/* Cancels any active preview appearance, restores the committed appearance, and notifies listeners. */
WUI_TK_EXPORT void wui_tk_look_cancel(wui_tk_look *look);

/* Applies a named catalog theme or preset string (case-insensitive) as the committed appearance. */
WUI_TK_EXPORT wui_tk_status wui_tk_look_apply_name(wui_tk_look *look, wui_tk_str name);

/* Applies preset as the committed appearance, clears any preview, and notifies listeners. */
WUI_TK_EXPORT wui_tk_status wui_tk_look_apply_preset(wui_tk_look *look, wui_tk_theme_preset preset);

/* Applies a custom palette and optional CSS overlay as the committed appearance. */
WUI_TK_EXPORT wui_tk_status wui_tk_look_apply_custom(
    wui_tk_look *look,
    const wui_tk_palette *palette,
    wui_tk_str css_overlay);

/* Returns the active CSS stylesheet (preview when active, else committed), or NULL when uninitialized.
 * Borrowed pointer stays valid until the active appearance changes or wui_tk_look_destroy(). */
WUI_TK_EXPORT const wui_tk_css_sheet *wui_tk_look_sheet(const wui_tk_look *look);

/* Returns the active palette (preview when active, else committed), or NULL when uninitialized. */
WUI_TK_EXPORT const wui_tk_palette *wui_tk_look_palette(const wui_tk_look *look);

/* Returns the monotonic theme epoch incremented on every active appearance change. */
WUI_TK_EXPORT uint64_t wui_tk_look_epoch(const wui_tk_look *look);

/* Returns the committed theme name, or empty when unnamed. */
WUI_TK_EXPORT wui_tk_str wui_tk_look_committed_name(const wui_tk_look *look);

/* Returns true when catalog theme index matches the committed theme name. */
WUI_TK_EXPORT bool wui_tk_look_is_committed(const wui_tk_look *look, size_t index);

/* Returns a borrowed metadata value for [block] key from the active .theme file, or NULL. */
WUI_TK_EXPORT const char *wui_tk_look_theme_value(
    const wui_tk_look *look,
    const char *block,
    const char *key);

#ifdef WUI_TK_ENABLE_JSON
/* Serializes the active palette and catalog metadata as JSON into scratch_arena. */
WUI_TK_EXPORT wui_tk_str wui_tk_look_export_json(
    const wui_tk_look *look,
    wui_tk_arena *scratch_arena);
#endif

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_LOOK_H */
