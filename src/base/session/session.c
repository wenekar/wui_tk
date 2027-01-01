/* UI-thread recording control and frame scopes shared by the hosts. */

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "base/session/internal.h"

#include <stdlib.h>
#include <time.h>

#define SESSION_DEFAULT_CAPACITY 65536u
#define SESSION_MAX_CAPACITY 1048576u
#define SESSION_DEFAULT_PERIOD_NS UINT32_C(16666667)

static _Thread_local wui_tk_session *current;

static uint64_t thread_time_ns(void) {
#ifdef CLOCK_THREAD_CPUTIME_ID
    struct timespec t;
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t) == 0) {
        return (uint64_t)t.tv_sec * UINT64_C(1000000000) + (uint64_t)t.tv_nsec;
    }
#endif
    return 0;
}

static uint64_t thread_elapsed_ns(uint64_t start_ns) {
    uint64_t end = start_ns ? thread_time_ns() : 0;
    return end > start_ns ? end - start_ns : 0;
}

wui_tk_session *wui_tk_session_create(void) {
    wui_tk_session *s = calloc(1u, sizeof(*s));
    if (s && !wui_tk_mutex_init(&s->lock)) {
        free(s);
        return NULL;
    }
    if (s) {
        wui_tk_session_init_observer(s);
    }
    return s;
}

void wui_tk_session_destroy(wui_tk_session *s) {
    if (s) {
        wui_tk_mutex_destroy(&s->lock);
        free(s->recording.events);
        free(s);
    }
}

const wui_tk_host_observer *wui_tk_session_observer(wui_tk_session *s) {
    return s ? &s->observer : NULL;
}

wui_tk_status wui_tk_session_start(wui_tk_session *s, size_t capacity) {
    if (!s || s->recording.running || capacity > SESSION_MAX_CAPACITY) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (!capacity) {
        capacity = SESSION_DEFAULT_CAPACITY;
    }
    struct session_event *events = malloc(capacity * sizeof(*events));
    if (!events) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    struct session_event *previous = s->recording.events;
    wui_tk_mutex_lock(&s->lock);
    s->recording = (struct session_recording){
        .events = events,
        .capacity = capacity,
        .token_at_start = s->next_token,
        .start_ns = wui_tk_time_now_ns(),
        .running = true,
    };
    wui_tk_mutex_unlock(&s->lock);
    free(previous);
    return WUI_TK_OK;
}

void wui_tk_session_stop(wui_tk_session *s) {
    if (s && s->recording.running) {
        wui_tk_mutex_lock(&s->lock);
        s->recording.running = false;
        s->recording.duration_ns = wui_tk_time_now_ns() - s->recording.start_ns;
        wui_tk_mutex_unlock(&s->lock);
    }
}

void wui_tk_session_clear(wui_tk_session *s) {
    if (s) {
        struct session_event *events = s->recording.events;
        wui_tk_mutex_lock(&s->lock);
        s->recording = (struct session_recording){0};
        wui_tk_mutex_unlock(&s->lock);
        free(events);
    }
}

wui_tk_session_stats wui_tk_session_get_stats(wui_tk_session *s) {
    if (!s) {
        return (wui_tk_session_stats){0};
    }
    wui_tk_mutex_lock(&s->lock);
    const struct session_recording *r = &s->recording;
    wui_tk_session_stats stats = {
        .count = r->count,
        .capacity = r->capacity,
        .dropped = r->dropped,
        .duration_ns = r->running ? wui_tk_time_now_ns() - r->start_ns : r->duration_ns,
        .recording = r->running,
    };
    wui_tk_mutex_unlock(&s->lock);
    return stats;
}

void wui_tk_session_set_live(wui_tk_session *s, bool enabled) {
    if (s && enabled != (s->live_start_ns != 0)) {
        wui_tk_mutex_lock(&s->lock);
        s->live_start_ns = enabled ? wui_tk_time_now_ns() : 0;
        /* Adjacent clock samples can have the same value on some hosts. */
        s->last_input_token = s->next_token;
        s->last_display_token = s->next_token;
        s->timing = (wui_tk_session_timing){0};
        wui_tk_mutex_unlock(&s->lock);
    }
}

wui_tk_session_timing wui_tk_session_get_timing(wui_tk_session *s) {
    if (!s || !s->live_start_ns) {
        return (wui_tk_session_timing){0};
    }
    wui_tk_mutex_lock(&s->lock);
    wui_tk_session_timing timing = s->timing;
    wui_tk_mutex_unlock(&s->lock);
    return timing;
}

void wui_tk_session_append_locked(wui_tk_session *s, struct session_event event) {
    struct session_recording *r = &s->recording;
    if (!r->running || event.start_ns < r->start_ns) {
        return;
    }
    size_t index = r->first + r->count;
    if (index >= r->capacity) {
        index -= r->capacity;
    }
    r->events[index] = event;
    if (r->count < r->capacity) {
        ++r->count;
    } else {
        ++r->dropped;
        if (++r->first == r->capacity) {
            r->first = 0;
        }
    }
}

void wui_tk_session_stall_locked(wui_tk_session *s, struct session_id id, const char *name,
                                 uint64_t start_ns, uint64_t duration_ns, uint64_t cpu_ns,
                                 uint32_t refresh_ns, unsigned periods) {
    uint32_t period = refresh_ns;
    if (!period && id.window == s->refresh_window) {
        period = s->refresh_ns;
    }
    if (!period) {
        period = SESSION_DEFAULT_PERIOD_NS;
    }
    if (duration_ns > (uint64_t)period * periods) {
        wui_tk_session_append_locked(s, (struct session_event){
            .category = SESSION_STALL, .name = name, .id = id,
            .start_ns = start_ns, .duration_ns = duration_ns,
            .cpu_ns = cpu_ns, .refresh_ns = period,
        });
    }
}

bool wui_tk_session_task_begin(wui_tk_session *s, wui_tk_session_task *task) {
    if (!s || !task || !s->recording.running) {
        return false;
    }
    task->start_ns = wui_tk_time_now_ns();
    task->cpu_start_ns = thread_time_ns();
    return true;
}

void wui_tk_session_task_end(wui_tk_session *s, const wui_tk_session_task *task,
                             wui_tk_session_task_kind kind, uint64_t due_ns) {
    if (!s || !task || !s->recording.running || task->start_ns < s->recording.start_ns) {
        return;
    }
    static const char *const names[] = {"UI task", "Host service", "I/O poll"};
    const char *name = (unsigned)kind < sizeof(names) / sizeof(*names) ? names[kind] : names[0];
    uint64_t cpu_ns = thread_elapsed_ns(task->cpu_start_ns);
    uint64_t end_ns = wui_tk_time_now_ns();
    wui_tk_mutex_lock(&s->lock);
    /* Host callbacks can serve several windows. Use the latest refresh
     * period without attributing their work to a particular frame. */
    struct session_id id = {0};
    if (due_ns && due_ns < task->start_ns) {
        wui_tk_session_stall_locked(s, id, "Timer overdue", due_ns,
                                     task->start_ns - due_ns, 0, s->refresh_ns, 1);
    }
    if (end_ns > task->start_ns) {
        wui_tk_session_stall_locked(s, id, name, task->start_ns,
                                     end_ns - task->start_ns, cpu_ns, s->refresh_ns, 1);
    }
    wui_tk_mutex_unlock(&s->lock);
}

static bool active(const wui_tk_session *s) {
    return s && (s->recording.running || s->live_start_ns);
}

static bool in_scope(const wui_tk_session *s, uint64_t time_ns) {
    return time_ns && ((s->live_start_ns && time_ns >= s->live_start_ns) ||
                       (s->recording.running && time_ns >= s->recording.start_ns));
}

bool wui_tk_session_input_begin(wui_tk_session_track *track, wui_tk_session_input *input) {
    if (!active(track->session)) {
        return false;
    }
    *input = (wui_tk_session_input){
        .outer = track->dispatch, .start_ns = wui_tk_time_now_ns(),
        .cpu_start_ns = track->session->recording.running ? thread_time_ns() : 0,
    };
    track->dispatch = input;
    return true;
}

void wui_tk_session_note_redraw(wui_tk_session_track *track) {
    wui_tk_session_input *input = track->dispatch;
    if (input) {
        /* A nested handler can cancel or complete this frame before
         * dispatch returns. Keep the ID of the original request. */
        if (!input->frame) {
            input->frame = track->frame + 1u;
        }
        if (!in_scope(track->session, track->input_ns) || input->start_ns < track->input_ns) {
            track->input_ns = input->start_ns;
            track->dispatch_end_ns = 0;
        }
    }
}

void wui_tk_session_input_end(wui_tk_session_track *track, wui_tk_session_input *input,
                              wui_tk_session_input_kind kind) {
    static const char *const names[] = {
        "Other input", "Pointer move", "Pointer press", "Pointer release", "Pointer leave",
        "Scroll", "Key press", "Key repeat", "Key release", "Text input", "Composition",
        "Command", "Paste", "Drag", "Drop",
    };
    if (track->dispatch != input) {
        return; /* An input handler replaced the observer. */
    }
    track->dispatch = input->outer;
    wui_tk_session *s = track->session;
    if (s->recording.running) {
        const char *name = (unsigned)kind < sizeof(names) / sizeof(*names) ? names[kind] : names[0];
        struct session_id id = {track->window, input->frame};
        uint64_t cpu_ns = thread_elapsed_ns(input->cpu_start_ns);
        uint64_t end = wui_tk_time_now_ns();
        uint64_t duration_ns = end - input->start_ns;
        if (input->frame && track->input_ns == input->start_ns) {
            track->dispatch_end_ns = end;
        }
        wui_tk_mutex_lock(&s->lock);
        wui_tk_session_append_locked(s, (struct session_event){
            .category = SESSION_INPUT, .name = name, .id = id,
            .reason = input->frame ? NULL : "No redraw requested",
            .start_ns = input->start_ns, .duration_ns = duration_ns, .cpu_ns = cpu_ns,
        });
        wui_tk_session_stall_locked(s, id, "Input dispatch", input->start_ns,
                                     duration_ns, cpu_ns, track->refresh_ns, 1);
        wui_tk_mutex_unlock(&s->lock);
    }
}

static const char *skip_reason_name(wui_tk_session_skip_reason reason) {
    static const char *const names[] = {
        "No damage", "Waiting for compositor", "Window suspended", "Display lost",
        "No drawable", "No CPU buffer", "Invalid CPU buffer", "Scene build failed",
        "Presentation failed", "Window closing",
    };
    return (unsigned)reason < sizeof(names) / sizeof(*names) ? names[reason] : "Unknown";
}

void wui_tk_session_defer(wui_tk_session_track *track, wui_tk_session_skip_reason reason,
                          bool resume) {
    wui_tk_session *s = track->session;
    if (s && s->recording.running) {
        wui_tk_mutex_lock(&s->lock);
        wui_tk_session_append_locked(s, (struct session_event){
            .category = SESSION_SKIP, .name = resume ? "Frame deferred" : "Frame canceled",
            .reason = skip_reason_name(reason), .id = {track->window, track->frame + 1u},
            .start_ns = wui_tk_time_now_ns(), .instant = true,
        });
        wui_tk_mutex_unlock(&s->lock);
    }
    if (!resume) {
        ++track->frame;
        track->input_ns = 0;
        track->dispatch_end_ns = 0;
    }
}

wui_tk_session *wui_tk_session_track_begin(wui_tk_session_track *track) {
    wui_tk_session *s = track->session;
    if (!wui_tk_session_frame_begin(s, track->window, track->frame + 1u, track->input_ns)) {
        return NULL;
    }
    ++track->frame;
    s->frame.dispatch_end_ns = track->dispatch_end_ns;
    track->input_ns = 0;
    track->dispatch_end_ns = 0;
    return s;
}

bool wui_tk_session_frame_begin(wui_tk_session *s, uint32_t window, uint32_t frame,
                                uint64_t input_ns) {
    if (!active(s) || s->frame.start_ns) {
        return false;
    }
    uint64_t now = wui_tk_time_now_ns();
    s->frame = (struct session_frame){
        .id = {window, frame}, .start_ns = now, .previous = current,
        .cpu_start_ns = thread_time_ns(),
        .input_ns = input_ns <= now && in_scope(s, input_ns) ? input_ns : 0,
    };
    current = s;
    return true;
}

void wui_tk_session_frame_plan(wui_tk_session_track *track, uint64_t planned_start_ns,
                               uint64_t refresh_ns) {
    wui_tk_session *s = track ? track->session : NULL;
    if (s && s == current && track->window == s->frame.id.window) {
        track->refresh_ns = refresh_ns <= UINT32_MAX ? (uint32_t)refresh_ns : 0;
        s->frame.planned_start_ns = planned_start_ns;
        s->frame.refresh_ns = track->refresh_ns;
    }
}

wui_tk_session *wui_tk_session_current(void) {
    return current && current->recording.running ? current : NULL;
}

void wui_tk_session_submission_begin(void) {
    if (current) {
        current->frame.submit_ns = wui_tk_time_now_ns();
    }
}

void wui_tk_session_skip(wui_tk_session *s, const char *reason) {
    if (s && s->recording.running) {
        s->frame.skipped = true;
        wui_tk_mutex_lock(&s->lock);
        wui_tk_session_append_locked(s, (struct session_event){
            .category = SESSION_SKIP, .name = "Render skipped", .reason = reason,
            .id = s->frame.id, .start_ns = wui_tk_time_now_ns(), .instant = true,
        });
        wui_tk_mutex_unlock(&s->lock);
    }
}

void wui_tk_session_frame_skip(wui_tk_session *s, wui_tk_session_skip_reason reason) {
    if (s && s == current && !s->frame.skipped) {
        wui_tk_session_skip(s, skip_reason_name(reason));
    }
}

void wui_tk_session_render(wui_tk_session *s, const char *name, uint64_t start_ns,
                           const char *renderer, const char *skip_reason) {
    if (!s || !s->recording.running) {
        return;
    }
    uint64_t now = wui_tk_time_now_ns();
    wui_tk_mutex_lock(&s->lock);
    wui_tk_session_append_locked(s, (struct session_event){
        .category = SESSION_RENDER, .name = name, .id = s->frame.id,
        .start_ns = start_ns, .duration_ns = now - start_ns,
        .detail.renderer = renderer, .reason = skip_reason,
    });
    wui_tk_mutex_unlock(&s->lock);
    if (skip_reason) {
        wui_tk_session_skip(s, skip_reason);
    }
}

void wui_tk_session_frame_retry(wui_tk_session_track *track) {
    wui_tk_session *s = track ? track->session : NULL;
    if (!s || s != current || track->window != s->frame.id.window ||
        track->frame != s->frame.id.frame) {
        return;
    }
    uint64_t now = s->recording.running ? wui_tk_time_now_ns() : 0;
    if (s->frame.input_ns && (!track->input_ns || s->frame.input_ns < track->input_ns)) {
        /* Each attempt has its own wait. The submit and display metrics
         * cover all attempts since the first redraw request. */
        track->input_ns = s->frame.input_ns;
        track->dispatch_end_ns = now;
    }
    if (s->recording.running) {
        wui_tk_mutex_lock(&s->lock);
        wui_tk_session_append_locked(s, (struct session_event){
            .category = SESSION_MARKER, .name = "Retry scheduled", .id = s->frame.id,
            .start_ns = now, .instant = true,
        });
        wui_tk_mutex_unlock(&s->lock);
    }
}

void wui_tk_session_frame_end(wui_tk_session *s, bool submitted) {
    if (!s || s != current) {
        return;
    }
    const struct session_frame *f = &s->frame;
    uint64_t cpu_ns = thread_elapsed_ns(f->cpu_start_ns);
    uint64_t now = wui_tk_time_now_ns();
    if (s->recording.running && !submitted && !f->skipped) {
        wui_tk_session_skip(s, s->attempt.token ? "Presentation failed" : "No frame submitted");
    }
    wui_tk_mutex_lock(&s->lock);
    /* Timers and service callbacks can stall even on a host without
     * presentation reports. A report for this frame takes precedence. */
    if (f->refresh_ns) {
        s->refresh_ns = f->refresh_ns;
        s->refresh_window = f->id.window;
    }
    wui_tk_session_finish_present_locked(s, submitted, now);
    if (submitted && s->live_start_ns && f->start_ns >= s->live_start_ns) {
        s->timing.frame_elapsed_ns = now - f->start_ns;
        s->timing.frame_cpu_ns = cpu_ns;
    }
    if (s->recording.running) {
        wui_tk_session_append_locked(s, (struct session_event){
            .category = SESSION_FRAME, .name = "Frame", .id = f->id,
            .start_ns = f->start_ns, .duration_ns = now - f->start_ns,
            .detail.input_ns = f->input_ns, .refresh_ns = f->refresh_ns,
            .planned_start_ns = f->planned_start_ns, .cpu_ns = cpu_ns,
        });
        wui_tk_session_stall_locked(s, f->id, "Frame work", f->start_ns,
                                     now - f->start_ns, cpu_ns, f->refresh_ns, 1);
        /* A slow dispatch already has its own stall. Measure only the wait
         * between its return and the start of frame work. */
        if (f->input_ns && f->dispatch_end_ns && f->dispatch_end_ns <= f->start_ns) {
            wui_tk_session_stall_locked(s, f->id, "Redraw wait", f->dispatch_end_ns,
                                         f->start_ns - f->dispatch_end_ns, 0, f->refresh_ns, 1);
        }
    }
    wui_tk_mutex_unlock(&s->lock);
    current = f->previous;
    s->frame = (struct session_frame){0};
}
