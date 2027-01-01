/* Correlate submission with asynchronous presentation feedback. */

#include "base/session/internal.h"

static void live_input(wui_tk_session *s, const struct session_present *p,
                       uint64_t screen_ns, bool estimated) {
    if (!s->live_start_ns || p->input_ns < s->live_start_ns ||
        p->token <= s->last_input_token) {
        return;
    }
    s->last_input_token = p->token;
    s->timing.has_input_present = true;
    s->timing.input_to_present_ns = p->submit_ns - p->input_ns;
    s->timing.has_input_screen = screen_ns != 0;
    s->timing.input_to_screen_ns = screen_ns ? screen_ns - p->input_ns : 0;
    s->timing.input_screen_estimated = estimated;
}

static void submit_event(wui_tk_session *s, const struct session_present *p, bool tracked) {
    wui_tk_session_append_locked(s, (struct session_event){
        .category = SESSION_PRESENT, .name = tracked ? "Submit" : "Submitted without feedback",
        .id = p->id, .start_ns = p->submit_ns, .instant = true, .detail.input_ns = p->input_ns,
    });
}

static bool recorded(const wui_tk_session *s, const struct session_present *p) {
    return s->recording.running && p->token > s->recording.token_at_start &&
           p->submit_ns >= s->recording.start_ns;
}

static void lost(wui_tk_session *s, const struct session_present *p, const char *reason,
                 uint64_t now) {
    if (recorded(s, p)) {
        wui_tk_session_append_locked(s, (struct session_event){
            .category = SESSION_SKIP, .name = "No display sample", .reason = reason,
            .id = p->id, .start_ns = now, .instant = true,
        });
    }
}

static uint64_t begin_present(void *userdata) {
    wui_tk_session *s = userdata;
    if (!s->frame.start_ns || (!s->recording.running && !s->live_start_ns)) {
        return 0;
    }
    uint64_t now = wui_tk_time_now_ns();
    uint64_t token = ++s->next_token;
    wui_tk_mutex_lock(&s->lock);
    s->attempt = (struct session_present){
        .token = token, .id = s->frame.id, .submit_ns = now, .input_ns = s->frame.input_ns,
    };
    s->early.token = 0;
    wui_tk_mutex_unlock(&s->lock);
    return token;
}

static void presented(wui_tk_session *s, const struct session_present *p,
                      const wui_tk_host_presentation *info) {
    bool estimated = (info->flags & WUI_TK_HOST_PRESENT_ESTIMATED) != 0;
    uint64_t screen_ns = info->presented_ns;
    uint64_t duration_ns = screen_ns - p->submit_ns;
    if (p->token > s->last_display_token) {
        s->last_display_token = p->token;
        if (info->refresh_ns) {
            s->refresh_ns = info->refresh_ns;
            s->refresh_window = p->id.window;
        }
        if (s->live_start_ns && p->submit_ns >= s->live_start_ns) {
            s->timing.has_present_screen = true;
            s->timing.present_to_screen_ns = duration_ns;
            s->timing.present_screen_estimated = estimated;
            s->timing.refresh_ns = info->refresh_ns;
        }
    }
    live_input(s, p, screen_ns, estimated);
    if (recorded(s, p)) {
        wui_tk_session_append_locked(s, (struct session_event){
            .category = SESSION_DISPLAY, .name = "Presented", .id = p->id,
            .start_ns = p->submit_ns, .duration_ns = duration_ns,
            .detail.input_ns = p->input_ns, .refresh_ns = info->refresh_ns,
            .estimated = estimated, .lane = (uint8_t)(p->token % SESSION_IN_FLIGHT),
        });
        /* One queued refresh plus scanout is ordinary for FIFO displays. */
        if (!estimated) {
            wui_tk_session_stall_locked(s, p->id, "Display wait", p->submit_ns, duration_ns,
                                         0, info->refresh_ns, 2);
        }
        if (info->received_ns >= screen_ns) {
            wui_tk_session_append_locked(s, (struct session_event){
                .category = SESSION_MARKER, .name = "Feedback received", .id = p->id,
                .start_ns = info->received_ns, .instant = true,
            });
        }
    }
}

static void report(wui_tk_session *s, const struct session_present *p,
                   const wui_tk_host_presentation *info) {
    if (info->flags & WUI_TK_HOST_PRESENT_UNTRACKED) {
        lost(s, p, "Presentation untracked", info->received_ns);
        live_input(s, p, 0, false);
    } else if (info->discarded) {
        lost(s, p, "Frame discarded", info->received_ns);
    } else if (info->presented_ns < p->submit_ns) {
        lost(s, p, "Display time precedes submission", info->received_ns);
    } else {
        presented(s, p, info);
    }
}

void wui_tk_session_finish_present_locked(wui_tk_session *s, bool submitted, uint64_t now) {
    struct session_present p = s->attempt;
    s->attempt.token = 0;
    if (!submitted) {
        return;
    }
    /* A host can reserve its presentation token when acquiring a drawable,
     * before the renderer uploads data or encodes commands. */
    if (s->frame.submit_ns > p.submit_ns && s->frame.submit_ns <= now) {
        p.submit_ns = s->frame.submit_ns;
    }
    if (!p.token) {
        /* A host without a presentation hook can still time the accepted frame. */
        p = (struct session_present){
            .token = ++s->next_token, .id = s->frame.id,
            .submit_ns = p.submit_ns ? p.submit_ns : now, .input_ns = s->frame.input_ns,
        };
        submit_event(s, &p, false);
        live_input(s, &p, 0, false);
        return;
    }
    if (recorded(s, &p)) {
        submit_event(s, &p, true);
    }
    if (s->early.token == p.token) {
        report(s, &p, &s->early);
        return;
    }
    struct session_present *slot = &s->pending[p.token % SESSION_IN_FLIGHT];
    if (slot->token) {
        lost(s, slot, "Feedback slot reused", now);
    }
    *slot = p;
}

static void on_presented(void *userdata, const wui_tk_host_presentation *info) {
    if (!info || !info->token) {
        return;
    }
    wui_tk_session *s = userdata;
    wui_tk_mutex_lock(&s->lock);
    struct session_present *p = &s->pending[info->token % SESSION_IN_FLIGHT];
    if (p->token == info->token) {
        report(s, p, info);
        p->token = 0;
    } else if (s->attempt.token == info->token && !s->early.token) {
        /* A failed submission can synchronously report untracked feedback.
         * Only the host knows whether the presentation engine accepted it. */
        s->early = *info;
    }
    wui_tk_mutex_unlock(&s->lock);
}

void wui_tk_session_init_observer(wui_tk_session *s) {
    s->observer = (wui_tk_host_observer){
        .begin_present = begin_present, .on_presented = on_presented, .userdata = s,
    };
}

void wui_tk_session_attach(wui_tk_session_track *track, const wui_tk_host_observer *observer) {
    *track = (wui_tk_session_track){0};
    /* Hosts copy observer tables by value. Only this callback pair owns
     * session userdata, so a custom telemetry observer stays untouched. */
    if (observer && observer->begin_present == begin_present &&
        observer->on_presented == on_presented && observer->userdata) {
        track->session = observer->userdata;
        track->window = ++track->session->next_window;
    }
}
