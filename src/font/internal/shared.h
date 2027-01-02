/* Session-scoped role-based font system owned by wui_tk_font_session. */

#ifndef WUI_TK_FONT_INTERNAL_SHARED_H
#define WUI_TK_FONT_INTERNAL_SHARED_H

#include "font/internal/font_system.h"
#include "font/internal/session.h"

/* Returns the role-based font system that serves scene text for session and creates it on
 * the first call, with system fallback enabled for the regular, bold, and monospace roles and
 * the session's hinting and antialiasing settings. Creation does not start a background
 * system-font scan; fallback glyphs resolve lazily on first miss unless a caller explicitly
 * invokes wui_tk_font_start_system_scan(). Returns NULL when session is NULL or creation
 * fails. Main thread only. */
wui_tk_font_system *wui_tk_font_shared_system(wui_tk_font_session *session);

/* Sets the function that the scan worker thread calls when the system-font scan of session's
 * role-based font system finishes. NULL disables the wake-up; the next frame then observes
 * the finished scan. */
void wui_tk_font_shared_set_wake(wui_tk_font_session *session, wui_tk_font_wake_fn wake);

/* Destroys the role-based font system owned by session and every face attached to it.
 * The next wui_tk_font_shared_system(session) call creates a new one. */
void wui_tk_font_shared_system_destroy(wui_tk_font_session *session);

#ifdef _WIN32
/* Returns the number of script families that font fallback searches on Windows. */
size_t wui_tk_font_dw_fallback_count(void);

/* Writes the file and index of the regular face of script family i, in order of preference, and
 * whether it is the emoji family. Returns false when the family is not installed. Call with
 * sys->mutex held. */
bool wui_tk_font_dw_fallback_face(wui_tk_font_system *sys, size_t i, char *out_path,
                                  size_t out_path_cap, uint32_t *out_face_index,
                                  bool *out_is_emoji);
#endif

#endif /* WUI_TK_FONT_INTERNAL_SHARED_H */
