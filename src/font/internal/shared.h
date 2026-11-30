/* Process-wide role-based font system owned by wui_tk. */

#ifndef WUI_TK_FONT_INTERNAL_SHARED_H
#define WUI_TK_FONT_INTERNAL_SHARED_H

#include "wui_tk/font.h"

/* Returns the role-based font system that serves scene text for the process and creates it on
 * the first call, with system fallback enabled for the regular, bold, and monospace roles and
 * the current hinting and antialiasing settings. Returns NULL when creation fails. Main thread
 * only. */
wui_tk_font_system *wui_tk_font_shared_system(void);

/* Destroys the shared font system and every face attached to it. The next
 * wui_tk_font_shared_system() call creates a new one. */
void wui_tk_font_shared_system_destroy(void);

#endif /* WUI_TK_FONT_INTERNAL_SHARED_H */
