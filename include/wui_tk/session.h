/* Bounded timing recordings for the application runner and the YASL host. */

#ifndef WUI_TK_SESSION_H
#define WUI_TK_SESSION_H

#include "wui_tk/platform.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A timing session belongs to one UI thread. It can follow multiple windows
 * of the same host. All calls run on that thread unless stated otherwise. */
typedef struct wui_tk_session wui_tk_session;

/* Buffer occupancy and elapsed monotonic time since the last successful start.
 * count includes retained events. dropped counts events evicted by the ring. */
typedef struct wui_tk_session_stats {
    size_t count;
    size_t capacity;
    uint64_t dropped;
    uint64_t duration_ns;
    bool recording;
} wui_tk_session_stats;

/* The latest input sample and the latest display sample. Input times start
 * at dispatch of the first input that requested a redraw. They share a frame.
 * Display times can advance on frames without input. Frame elapsed time
 * and UI thread CPU time describe the last accepted frame, which can still
 * await display feedback. A zero frame or refresh time means the sample is
 * unavailable. Check the flags before using input and display times. */
typedef struct wui_tk_session_timing {
    uint64_t frame_elapsed_ns;
    uint64_t frame_cpu_ns;
    uint64_t input_to_present_ns;
    uint64_t input_to_screen_ns;
    uint64_t present_to_screen_ns;
    uint32_t refresh_ns;
    bool has_input_present;
    bool has_input_screen;
    bool has_present_screen;
    bool input_screen_estimated;
    bool present_screen_estimated;
} wui_tk_session_timing;

/* Creates an inactive session without an event buffer. Returns NULL on failure. */
WUI_TK_EXPORT wui_tk_session *wui_tk_session_create(void);

/* Frees a session or accepts NULL. Detach its observer, finish any active
 * frame, input, or task callback, and join any save worker first. */
WUI_TK_EXPORT void wui_tk_session_destroy(wui_tk_session *session);

/* Returns the borrowed observer for wui_tk_app_desc.observer or
 * wui_tk_yasl_host_set_observer(). Keep session alive through detachment
 * or the end of the run. Returns NULL for NULL. */
WUI_TK_EXPORT const wui_tk_host_observer *wui_tk_session_observer(
    wui_tk_session *session);

/* Starts a fresh recording. A capacity of zero selects 65,536 events.
 * The maximum is 1,048,576. The oldest events expire first. Returns
 * WUI_TK_ERR_INVALID_ARG for NULL, an active recording, or excessive capacity,
 * and WUI_TK_ERR_OUT_OF_MEMORY on allocation failure. Failure preserves the
 * previous recording. Finish any save before starting another recording. */
WUI_TK_EXPORT wui_tk_status wui_tk_session_start(
    wui_tk_session *session, size_t capacity);

/* Freezes completed events and excludes subsequent feedback. Safe to repeat.
 * Does nothing for NULL. */
WUI_TK_EXPORT void wui_tk_session_stop(wui_tk_session *session);

/* Stops and frees the recording, leaving live timing enabled if requested.
 * Finish any save first. Does nothing for NULL. */
WUI_TK_EXPORT void wui_tk_session_clear(wui_tk_session *session);

/* Returns recording statistics or zeros for NULL. */
WUI_TK_EXPORT wui_tk_session_stats wui_tk_session_get_stats(
    wui_tk_session *session);

/* Writes a stopped recording to a new UTF-8 path as Chrome Trace Event JSON.
 * The caller can save on a worker while the UI reads stats and collects live
 * timing. The recording survives success and failure. Returns WUI_TK_ERR_IO
 * for an existing file or I/O failure and WUI_TK_ERR_INVALID_ARG for an
 * empty or NULL path, a NULL session, or no stopped recording. */
WUI_TK_EXPORT wui_tk_status wui_tk_session_save(
    const wui_tk_session *session, const char *path);

/* Fixed labels for work outside input dispatch and frame rendering. */
typedef enum wui_tk_session_task_kind {
    WUI_TK_SESSION_UI_TASK,
    WUI_TK_SESSION_HOST_SERVICE,
    WUI_TK_SESSION_IO_POLL,
} wui_tk_session_task_kind;

/* Caller-owned storage for one UI callback. Treat the fields as private. */
typedef struct wui_tk_session_task {
    uint64_t start_ns;
    uint64_t cpu_start_ns;
} wui_tk_session_task;

/* Starts timing a UI callback only while recording. Returns false for
 * NULL arguments or an inactive recording. Pair true with task_end. */
WUI_TK_EXPORT bool wui_tk_session_task_begin(
    wui_tk_session *session, wui_tk_session_task *task);

/* Records stalls longer than one refresh interval. For timers, pass the
 * scheduled start in wui_tk_time_now_ns() units to distinguish a late start
 * from slow work. Pass zero for other callbacks. Accepts NULL. */
WUI_TK_EXPORT void wui_tk_session_task_end(
    wui_tk_session *session, const wui_tk_session_task *task,
    wui_tk_session_task_kind kind, uint64_t due_ns);

/* Enables live timing without requiring a recording. A change resets live
 * samples. Recording continues independently. Does nothing for NULL. */
WUI_TK_EXPORT void wui_tk_session_set_live(wui_tk_session *session, bool enabled);

/* Returns the latest live timing or zeros when disabled or session is NULL. */
WUI_TK_EXPORT wui_tk_session_timing wui_tk_session_get_timing(
    wui_tk_session *session);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_SESSION_H */
