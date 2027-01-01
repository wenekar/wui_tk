/* Timing hooks for window hosts. Applications using the toolkit hosts
 * need only the recording API in wui_tk/session.h. */

#ifndef WUI_TK_SESSION_SPI_H
#define WUI_TK_SESSION_SPI_H

#include "wui_tk/session.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Input categories deliberately exclude key codes, text, and coordinates. */
typedef enum wui_tk_session_input_kind {
    WUI_TK_SESSION_OTHER_INPUT,
    WUI_TK_SESSION_POINTER_MOVE,
    WUI_TK_SESSION_POINTER_PRESS,
    WUI_TK_SESSION_POINTER_RELEASE,
    WUI_TK_SESSION_POINTER_LEAVE,
    WUI_TK_SESSION_SCROLL,
    WUI_TK_SESSION_KEY_PRESS,
    WUI_TK_SESSION_KEY_REPEAT,
    WUI_TK_SESSION_KEY_RELEASE,
    WUI_TK_SESSION_TEXT,
    WUI_TK_SESSION_IME,
    WUI_TK_SESSION_COMMAND,
    WUI_TK_SESSION_PASTE,
    WUI_TK_SESSION_DRAG,
    WUI_TK_SESSION_DROP,
} wui_tk_session_input_kind;

/* The reason a host deferred a frame or skipped a rendering step. */
typedef enum wui_tk_session_skip_reason {
    WUI_TK_SESSION_NO_DAMAGE,
    WUI_TK_SESSION_WAIT_COMPOSITOR,
    WUI_TK_SESSION_SUSPENDED,
    WUI_TK_SESSION_DISPLAY_LOST,
    WUI_TK_SESSION_NO_DRAWABLE,
    WUI_TK_SESSION_NO_BUFFER,
    WUI_TK_SESSION_INVALID_BUFFER,
    WUI_TK_SESSION_SCENE_FAILED,
    WUI_TK_SESSION_PRESENT_FAILED,
    WUI_TK_SESSION_CLOSING,
} wui_tk_session_skip_reason;

/* Host-owned storage for one dispatch. Treat its fields as private. */
typedef struct wui_tk_session_input {
    struct wui_tk_session_input *outer;
    uint64_t start_ns;
    uint64_t cpu_start_ns;
    uint32_t frame;
} wui_tk_session_input;

/* Zero-initialized storage per window. The host can check session and
 * dispatch for NULL to bypass inactive hooks and input_ns for a pending
 * redraw request. Other fields are private. */
typedef struct wui_tk_session_track {
    wui_tk_session *session;
    wui_tk_session_input *dispatch;
    uint64_t input_ns;
    uint64_t dispatch_end_ns;
    uint32_t window;
    uint32_t frame;
    uint32_t refresh_ns;
} wui_tk_session_track;

/* Binds a track on the UI thread when the window opens or its observer
 * changes. The track borrows the session. NULL and custom observers detach
 * the previous session and reset pending input. */
WUI_TK_EXPORT void wui_tk_session_attach(
    wui_tk_session_track *track, const wui_tk_host_observer *observer);

/* Starts timing a dispatch on the UI thread. Pair a true result with
 * input_end, keeping input on the stack until the dispatch returns. */
WUI_TK_EXPORT bool wui_tk_session_input_begin(
    wui_tk_session_track *track, wui_tk_session_input *input);

/* Records the input category and closes the innermost active dispatch. */
WUI_TK_EXPORT void wui_tk_session_input_end(
    wui_tk_session_track *track, wui_tk_session_input *input, wui_tk_session_input_kind kind);

/* Marks a redraw requested during input dispatch. Coalesced requests keep
 * the first dispatch time. Does nothing outside a dispatch. */
WUI_TK_EXPORT void wui_tk_session_note_redraw(wui_tk_session_track *track);

/* Reports a frame that could not start. Preserve pending input when the
 * same frame will resume. Pass false for a canceled frame. */
WUI_TK_EXPORT void wui_tk_session_defer(
    wui_tk_session_track *track, wui_tk_session_skip_reason reason, bool resume);

/* Starts a frame on the UI thread. Call before acquiring the drawable and
 * before observer.begin_present. Returns NULL when inactive or reentrant.
 * Pair a non-NULL result with frame_end before destroying the session. */
WUI_TK_EXPORT wui_tk_session *wui_tk_session_track_begin(wui_tk_session_track *track);

/* Supplies the planned monotonic start and refresh interval of the active
 * frame. The track retains the interval for input stall detection even
 * without display feedback. Use zero for an unknown time. Accepts NULL. */
WUI_TK_EXPORT void wui_tk_session_frame_plan(
    wui_tk_session_track *track, uint64_t planned_start_ns, uint64_t refresh_ns);

/* Explains a skipped step when the renderer has not already reported a
 * more specific reason in this frame. Accepts NULL. */
WUI_TK_EXPORT void wui_tk_session_frame_skip(
    wui_tk_session *session, wui_tk_session_skip_reason reason);

/* Reports a retry before frame_end(false). The next attempt receives
 * a new frame ID and inherits the original input time. Call only when
 * the host will retry the failed frame. Accepts NULL. */
WUI_TK_EXPORT void wui_tk_session_frame_retry(wui_tk_session_track *track);

/* Closes the frame after the host finishes the submission attempt.
 * Set submitted when the platform accepted the frame. Accepts NULL. */
WUI_TK_EXPORT void wui_tk_session_frame_end(wui_tk_session *session, bool submitted);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_SESSION_SPI_H */
