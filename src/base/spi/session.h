/* Internal timing hooks. Event names, renderers, and reasons must be
 * static literals. Never pass application or input data to a timing hook. */

#ifndef WUI_TK_BASE_SPI_SESSION_H
#define WUI_TK_BASE_SPI_SESSION_H

#include "wui_tk/session.h"

/* A dispatch is eligible for input latency only if it requested a redraw. */
typedef struct wui_tk_session_input {
    struct wui_tk_session_input *outer;
    uint64_t start_ns;
    bool requested;
} wui_tk_session_input;

/* One track per host window. The host resets it on observer replacement. */
typedef struct wui_tk_session_track {
    wui_tk_session *session;
    wui_tk_session_input *dispatch;
    uint64_t input_ns;
    uint32_t window;
    uint32_t frame;
} wui_tk_session_track;

void wui_tk_session_attach(wui_tk_session_track *track, const wui_tk_host_observer *observer);
bool wui_tk_session_input_begin(wui_tk_session_track *track, wui_tk_session_input *input);
void wui_tk_session_input_end(wui_tk_session_track *track, wui_tk_session_input *input,
                              const char *name);
void wui_tk_session_request_frame(wui_tk_session_track *track);
void wui_tk_session_reset_input(wui_tk_session_track *track, const char *reason);
void wui_tk_session_defer(wui_tk_session_track *track, const char *reason);

/* Pair a successful begin with exactly one end after the presentation call.
 * The track assigns frame IDs even to attempts that skip presentation. */
bool wui_tk_session_track_begin(wui_tk_session_track *track);
bool wui_tk_session_frame_begin(wui_tk_session *session, uint32_t window,
                                uint32_t frame, uint64_t input_ns);
void wui_tk_session_frame_end(wui_tk_session *session, bool submitted);

/* Returns NULL outside a recording frame on this thread. */
wui_tk_session *wui_tk_session_current(void);
void wui_tk_session_skip(wui_tk_session *session, const char *reason);
void wui_tk_session_render(wui_tk_session *session, const char *name, uint64_t start_ns,
                           const char *renderer, const char *skip_reason);

#endif /* WUI_TK_BASE_SPI_SESSION_H */
