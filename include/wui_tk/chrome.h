/* Portable window decoration layout resolution, desktop environment detection, and hit testing. */

#ifndef WUI_TK_CHROME_H
#define WUI_TK_CHROME_H

#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Host operating system family for platform window chrome defaults. */
typedef enum wui_tk_host_platform {
    WUI_TK_PLATFORM_WINDOWS = 0,
    WUI_TK_PLATFORM_MACOS = 1,
    WUI_TK_PLATFORM_LINUX = 2
} wui_tk_host_platform;

/* Window title bar button visual theme matching desktop conventions. */
typedef enum wui_tk_window_decoration_style {
    WUI_TK_DECOR_WINDOWS = 0,
    WUI_TK_DECOR_MACOS = 1,
    WUI_TK_DECOR_GTK = 2,
    WUI_TK_DECOR_QT = 3
} wui_tk_window_decoration_style;

/* Standard window control button role in layout order. */
typedef enum wui_tk_window_control {
    WUI_TK_WIN_CTRL_MINIMIZE = 0,
    WUI_TK_WIN_CTRL_MAXIMIZE = 1,
    WUI_TK_WIN_CTRL_CLOSE = 2
} wui_tk_window_control;

/* Platform-agnostic result matching SDL hit-test regions. */
typedef enum wui_tk_window_hit_area {
    WUI_TK_HIT_NORMAL = 0,
    WUI_TK_HIT_DRAGGABLE = 1,
    WUI_TK_HIT_RESIZE_TOP_LEFT = 2,
    WUI_TK_HIT_RESIZE_TOP = 3,
    WUI_TK_HIT_RESIZE_TOP_RIGHT = 4,
    WUI_TK_HIT_RESIZE_RIGHT = 5,
    WUI_TK_HIT_RESIZE_BOTTOM_RIGHT = 6,
    WUI_TK_HIT_RESIZE_BOTTOM = 7,
    WUI_TK_HIT_RESIZE_BOTTOM_LEFT = 8,
    WUI_TK_HIT_RESIZE_LEFT = 9
} wui_tk_window_hit_area;

/* Axis-aligned min/max rectangle in logical window coordinates. */
typedef struct wui_tk_chrome_rect {
    float min_x;
    float min_y;
    float max_x;
    float max_y;
} wui_tk_chrome_rect;

/* Resolved button style, side placement, order, and unscaled logical width. */
typedef struct wui_tk_window_decoration_layout {
    uint32_t style;
    uint8_t on_left;
    uint8_t order[3];
    float width;
} wui_tk_window_decoration_layout;

/* Geometry and interactive exclusion rectangles passed to wui_tk_chrome_compute_hit_area(). */
typedef struct wui_tk_window_hit_test_input {
    float width;
    float height;
    float title_bar_height;
    float resize_border;
    uint8_t title_bar_draggable;
    uint8_t reserved[3];
    const wui_tk_chrome_rect *interactive;
    size_t interactive_count;
} wui_tk_window_hit_test_input;

/* Returns the compile-time host OS platform identifier. */
WUI_TK_EXPORT wui_tk_host_platform wui_tk_chrome_current_platform(void);

/* Returns the native button style, side, order, and logical width. On Linux, reads
 * the desktop environment and GTK or KWin settings, using defaults for missing values. */
WUI_TK_EXPORT wui_tk_window_decoration_layout wui_tk_chrome_detect_layout(void);

/* Classifies window coordinates (x, y) into normal client area, draggable title bar, or resize edge/corner. */
WUI_TK_EXPORT wui_tk_window_hit_area wui_tk_chrome_compute_hit_area(
    const wui_tk_window_hit_test_input *input,
    float x,
    float y);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_CHROME_H */
