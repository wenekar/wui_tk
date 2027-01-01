#ifndef WUI_TK_BASE_SESSION_INTERNAL_H
#define WUI_TK_BASE_SESSION_INTERNAL_H

#include "base/spi/mutex.h"
#include "base/spi/session.h"

enum session_category {
    SESSION_INPUT,
    SESSION_FRAME,
    SESSION_RENDER,
    SESSION_PRESENT,
    SESSION_DISPLAY,
    SESSION_SKIP,
    SESSION_STALL,
    SESSION_MARKER,
};

struct session_id {
    uint32_t window;
    uint32_t frame;
};

struct session_event {
    uint64_t start_ns;
    uint64_t duration_ns;
    const char *name;
    union {
        const char *reason;
        struct {
            uint64_t cpu_ns;
            uint64_t planned_start_ns;
        } frame;
    };
    union {
        uint64_t input_ns;
        const char *renderer;
    } detail;
    struct session_id id;
    uint32_t refresh_ns;
    uint8_t category;
    uint8_t lane;
    bool instant;
    bool estimated;
};

struct session_recording {
    struct session_event *events;
    size_t capacity;
    size_t count;
    size_t first;
    uint64_t dropped;
    uint64_t token_at_start;
    uint64_t start_ns;
    uint64_t duration_ns;
    bool running;
};

struct session_frame {
    struct session_id id;
    uint64_t start_ns;
    uint64_t input_ns;
    uint64_t dispatch_end_ns;
    uint64_t cpu_start_ns;
    uint64_t planned_start_ns;
    uint32_t refresh_ns;
    wui_tk_session *previous;
    bool skipped;
};

struct session_present {
    uint64_t token;
    uint64_t submit_ns;
    uint64_t input_ns;
    struct session_id id;
};

/* A missing platform callback must never pin the buffer or misattribute
 * the next callback that reuses its slot. */
#define SESSION_IN_FLIGHT 32u

struct wui_tk_session {
    wui_tk_host_observer observer;
    struct session_frame frame;
    uint32_t next_window;

    /* The UI thread starts and stops recording. Feedback can arrive on a
     * different thread. Lock around ring writes, timing updates, and tokens.
     * Once stopped, the ring is immutable until the next start or clear. */
    wui_tk_mutex lock;
    struct session_recording recording;
    struct session_present pending[SESSION_IN_FLIGHT];
    struct session_present attempt;
    wui_tk_host_presentation early;
    uint64_t next_token;
    uint64_t live_start_ns;
    uint64_t last_input_token;
    uint64_t last_display_token;
    uint32_t refresh_ns;
    uint32_t refresh_window;
    wui_tk_session_timing timing;
};

void wui_tk_session_append_locked(wui_tk_session *s, struct session_event event);
void wui_tk_session_stall_locked(wui_tk_session *s, struct session_id id, const char *name,
                                 uint64_t start_ns, uint64_t duration_ns, uint32_t refresh_ns,
                                 unsigned periods);
void wui_tk_session_init_observer(wui_tk_session *s);
void wui_tk_session_finish_present_locked(wui_tk_session *s, bool submitted, uint64_t now);

#endif /* WUI_TK_BASE_SESSION_INTERNAL_H */
