/* Process-wide role-based font system owned by wui_tk. */

#ifndef WUI_TK_FONT_INTERNAL_SHARED_H
#define WUI_TK_FONT_INTERNAL_SHARED_H

#include "font/internal/font_system.h"

/* Returns the shared font system without creating it, or NULL when it does not exist. Code that
 * only renders or measures text uses this function, so an application that never creates the
 * shared font system keeps the 5x7 bitmap fallback. */
wui_tk_font_system *wui_tk_font_shared_system_peek(void);

/* Thread-safe function that wakes the host's main loop. */
typedef void (*wui_tk_font_wake_fn)(void);

/* Returns the role-based font system that serves scene text for the process and creates it on
 * the first call, with system fallback enabled for the regular, bold, and monospace roles and
 * the current hinting and antialiasing settings. Creation does not start a background
 * system-font scan; fallback glyphs resolve lazily on first miss unless a caller explicitly
 * invokes wui_tk_font_start_system_scan(). Returns NULL when creation fails. Main thread only. */
wui_tk_font_system *wui_tk_font_shared_system(void);

/* Sets the function that the scan worker thread calls when the system-font scan of the shared
 * font system finishes. NULL disables the wake-up; the next frame then observes the finished
 * scan. */
void wui_tk_font_shared_set_wake(wui_tk_font_wake_fn wake);

/* Prepares the shared font system for a frame: creates it if needed, applies dpr (ignored
 * when not positive), and discards fallback placeholders once the system-font scan has
 * finished. Main thread only, before any text of the frame is measured. */
void wui_tk_font_shared_begin_frame(float dpr);

/* Destroys the shared font system and every face attached to it. The next
 * wui_tk_font_shared_system() call creates a new one. */
void wui_tk_font_shared_system_destroy(void);

#endif /* WUI_TK_FONT_INTERNAL_SHARED_H */
