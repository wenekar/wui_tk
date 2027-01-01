/* Internal timing hooks. Event names, renderers, and reasons must be
 * static literals. Never pass application or input data to a timing hook. */

#ifndef WUI_TK_BASE_SPI_SESSION_H
#define WUI_TK_BASE_SPI_SESSION_H

#include "wui_tk/session_spi.h"

/* Starts a frame with explicit host IDs and its first redraw request. */
bool wui_tk_session_frame_begin(wui_tk_session *session, uint32_t window,
                                uint32_t frame, uint64_t input_ns);

/* Returns NULL outside a recording frame on this thread. */
wui_tk_session *wui_tk_session_current(void);
void wui_tk_session_skip(wui_tk_session *session, const char *reason);
void wui_tk_session_render(wui_tk_session *session, const char *name, uint64_t start_ns,
                           const char *renderer, const char *skip_reason);

#endif /* WUI_TK_BASE_SPI_SESSION_H */
