/* Shared ABI macros, status codes, identifiers, and base enums for wui_tk. */

#ifndef WUI_TK_TYPES_H
#define WUI_TK_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Symbol visibility attribute for shared and static builds. */
#ifndef WUI_TK_EXPORT
#  if defined(_WIN32) || defined(__CYGWIN__)
#    ifdef WUI_TK_BUILD_SHARED
#      define WUI_TK_EXPORT __declspec(dllexport)
#    elif defined(WUI_TK_USE_SHARED)
#      define WUI_TK_EXPORT __declspec(dllimport)
#    else
#      define WUI_TK_EXPORT
#    endif
#  elif defined(__GNUC__) && __GNUC__ >= 4
#    define WUI_TK_EXPORT __attribute__((visibility("default")))
#  else
#    define WUI_TK_EXPORT
#  endif
#endif

/* Portable compile-time assertion macro across C11/C17/C23 and C++20. */
#ifdef __cplusplus
#  define WUI_TK_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#else
#  define WUI_TK_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Status codes returned by fallible wui_tk operations. Zero indicates success. */
typedef enum wui_tk_status {
    WUI_TK_OK = 0,
    WUI_TK_ERR_INVALID_ARG = 1,
    WUI_TK_ERR_OUT_OF_MEMORY = 2,
    WUI_TK_ERR_OVERFLOW = 3,
    WUI_TK_ERR_NOT_FOUND = 4,
    WUI_TK_ERR_VALIDATION = 5,
    WUI_TK_ERR_IO = 6,
    WUI_TK_ERR_UNSUPPORTED = 7
} wui_tk_status;

/* Stable 64-bit widget identifier; zero represents no widget. */
typedef uint64_t wui_tk_id;

/* Mouse button identifiers indexed in pointer input arrays. */
typedef enum wui_tk_mouse_button {
    WUI_TK_MOUSE_LEFT = 0,
    WUI_TK_MOUSE_RIGHT = 1,
    WUI_TK_MOUSE_MIDDLE = 2,
    WUI_TK_MOUSE_COUNT = 3
} wui_tk_mouse_button;

/* Logical cursor shapes requested by interactive hit regions. */
typedef enum wui_tk_cursor {
    WUI_TK_CURSOR_ARROW = 0,
    WUI_TK_CURSOR_TEXT_INPUT = 1,
    WUI_TK_CURSOR_RESIZE_ALL = 2,
    WUI_TK_CURSOR_RESIZE_NS = 3,
    WUI_TK_CURSOR_RESIZE_EW = 4,
    WUI_TK_CURSOR_RESIZE_NESW = 5,
    WUI_TK_CURSOR_RESIZE_NWSE = 6,
    WUI_TK_CURSOR_HAND = 7,
    WUI_TK_CURSOR_NOT_ALLOWED = 8,
    WUI_TK_CURSOR_NONE = 9,
    WUI_TK_CURSOR_CROSSHAIR = 10,
    WUI_TK_CURSOR_GRAB = 11,
    WUI_TK_CURSOR_AUTO = 12
} wui_tk_cursor;

/* Keyboard modifier bit flags combined in input masks. */
typedef enum wui_tk_mod_flag {
    WUI_TK_MOD_NONE = 0,
    WUI_TK_MOD_CTRL = 1 << 0,
    WUI_TK_MOD_SHIFT = 1 << 1,
    WUI_TK_MOD_ALT = 1 << 2,
    WUI_TK_MOD_SUPER = 1 << 3
} wui_tk_mod_flag;

/* Compositing blend modes defined on 8-bit sRGB channels. */
typedef enum wui_tk_blend {
    WUI_TK_BLEND_PREMUL = 0,
    WUI_TK_BLEND_ALPHA = 1,
    WUI_TK_BLEND_ADDITIVE = 2,
    WUI_TK_BLEND_MULTIPLY = 3,
    WUI_TK_BLEND_NONE = 4
} wui_tk_blend;

/* Font face role selectors for scene text runs. WUI_TK_FONT_ROLE_COUNT bounds
 * every role array; attach calls reject roles at or above it. */
typedef enum wui_tk_font_role {
    WUI_TK_FONT_REGULAR = 0,
    WUI_TK_FONT_BOLD = 1,
    WUI_TK_FONT_MONO = 2,
    WUI_TK_FONT_MONO_BOLD = 3,
    WUI_TK_FONT_ICON = 4,
    WUI_TK_FONT_ROLE_COUNT = 5
} wui_tk_font_role;

/* One accepted name of an enum value. Option tables and the raster mode tables
 * list the canonical name of each value first; later entries with the same
 * value are accepted aliases. */
typedef struct wui_tk_enum_name {
    const char *name;
    int value;
} wui_tk_enum_name;

/* Font descriptor for cell-grid and pixel-space scene text. */
typedef struct wui_tk_grid_font {
    /* Point size. Values at or below 0 select the current configured default.
     * The resolved size is clamped to the supported point-size range. */
    int32_t size_pt;
    /* Display scale in 1/120 units (120 = 1.0x). 0 selects 120. */
    uint32_t scale_120;
} wui_tk_grid_font;

/* Forward declarations for core scene and memory types. */
struct wui_tk_arena;
struct wui_tk_damage;
struct wui_tk_palette;
struct wui_tk_metrics;
struct wui_tk_scene;
struct wui_tk_slice;

/* Returns a static null-terminated ASCII label for a status code.
 * The returned string has static storage duration and must not be freed or modified. */
WUI_TK_EXPORT const char *wui_tk_status_string(wui_tk_status status);

#define WUI_TK_MS_TO_NS(ms) ((uint64_t)(ms) * UINT64_C(1000000))
#define WUI_TK_US_TO_NS(us) ((uint64_t)(us) * UINT64_C(1000))

/* Returns monotonic clock time in nanoseconds. */
WUI_TK_EXPORT uint64_t wui_tk_time_now_ns(void);

/* Returns monotonic clock time in milliseconds. */
WUI_TK_EXPORT uint32_t wui_tk_time_now_ms(void);

/* Expands buffer *buf to hold at least need elements of elem bytes and updates *cap.
 * Returns false when allocation fails or capacity overflows uint32_t / size_t. */
WUI_TK_EXPORT bool wui_tk_grow(void *buf, uint32_t *cap, uint32_t need, size_t elem);

/* Expands buffer *buf to hold at least need elements of elem bytes and updates *cap.
 * Returns false when need is negative, allocation fails, or capacity overflows int / size_t. */
WUI_TK_EXPORT bool wui_tk_grow_i32(void *buf, int *cap, int need, size_t elem);

/* Returns true immediately when *cap is at least need; otherwise calls wui_tk_grow(). */
static inline bool wui_tk_grow_fast(void *buf, uint32_t *cap, uint32_t need, size_t elem) {
    if (buf && cap && need <= *cap) {
        return true;
    }
    return wui_tk_grow(buf, cap, need, elem);
}

/* Returns true immediately when need is non-negative and at most *cap;
 * otherwise calls wui_tk_grow_i32(). */
static inline bool wui_tk_grow_i32_fast(void *buf, int *cap, int need, size_t elem) {
    if (buf && cap && need >= 0 && need <= *cap) {
        return true;
    }
    return wui_tk_grow_i32(buf, cap, need, elem);
}

#define WUI_TK_GROW(arr, cap, need) \
    wui_tk_grow_fast(&(arr), &(cap), (need), sizeof(*(arr)))

#define WUI_TK_GROW_I32(arr, cap, need) \
    wui_tk_grow_i32_fast(&(arr), &(cap), (need), sizeof(*(arr)))

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_TYPES_H */
