/* Frame pacer shared by the window hosts: a bounded multi-producer sample ring, the work time
 * and latch allowance estimators, and the frame plan. */

#include "host/pacer.h"

#include <string.h>

_Static_assert(sizeof(wui_tk_pacer_state) <= sizeof(wui_tk_host_pacer),
               "the pacer state fits the public storage");
_Static_assert(_Alignof(wui_tk_pacer_state) <= _Alignof(wui_tk_host_pacer),
               "the public storage aligns the pacer state");
#if defined(_MSC_VER) && defined(_M_X64) && ATOMIC_INT_LOCK_FREE == 1
/* MSVC reports "sometimes" for every width. Its x64 atomic_is_lock_free checks
 * the object size at runtime. The ring uses naturally aligned 32-bit counters. */
_Static_assert(sizeof(atomic_uint) == 4 && _Alignof(atomic_uint) >= 4,
               "the pacer uses lock-free 32-bit counters");
#else
_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "noting a sample never blocks");
#endif
_Static_assert((WUI_TK_PACER_RING & (WUI_TK_PACER_RING - 1u)) == 0u,
               "the ring size is a power of two");

#define NS_PER_US INT64_C(1000)
#define NS_PER_MS INT64_C(1000000)
#define NS_PER_S INT64_C(1000000000)

#define PHASE_MAX_AGE_NS ((uint64_t)(500 * NS_PER_MS))
#define START_NOW_NS ((uint64_t)NS_PER_MS)
/* A single stalled frame, such as a debugger stop, must not push targets far ahead, and frames
 * slower than 100 ms gain nothing from just-in-time starts. */
#define WORK_MAX_NS (100 * NS_PER_MS)
#define LATCH_BUCKET_NS ((uint64_t)NS_PER_S)
#define LATCH_SLACK_NS (250 * NS_PER_US)
#define MISS_MARGIN_MIN_NS (250 * NS_PER_US)
#define VARIABLE_LATE_MIN_NS NS_PER_MS
#define PROBE_HITS 240u
#define PROBE_QUIET_NS ((uint64_t)(8 * NS_PER_S))
/* A compositor that composites two refreshes ahead, as KWin does while it triple-buffers,
 * latches a frame more than one refresh before its display, so the allowance reaches up to
 * two refreshes. Such a lead can end after seconds, and display times on the refresh grid
 * cannot show an excess below one refresh. So while the allowance exceeds one refresh, probes
 * start 128 hits and 2 s after the last miss and repeat every 16 hits, and each lowers the
 * allowance by one miss margin. When a fast probe ends in a miss that raises the allowance
 * back above one refresh, the quiet period doubles up to 8 s (2 s, 4 s, 8 s) so sustained
 * triple-buffering does not miss every 2 s; three consecutive successful steps or a return at
 * or below one refresh reset the backoff. */
#define ALLOW_MAX_REFRESHES 2
#define PROBE_FAST_HITS 128u
#define PROBE_FAST_EVERY 16u
#define PROBE_FAST_QUIET_NS ((uint64_t)(2 * NS_PER_S))
#define PROBE_FAST_BACKOFF_MAX 2u
#define PROBE_FAST_RESET_STEPS 3u
#define PROBE_STEP_MIN_NS (100 * NS_PER_US)
#define ALLOW_FLOOR_NS (500 * NS_PER_US)

static wui_tk_pacer_state *pacer_state(wui_tk_host_pacer *pacer) {
    return (wui_tk_pacer_state *)(void *)pacer->opaque;
}

static int64_t min_i64(int64_t a, int64_t b) {
    return a < b ? a : b;
}

static int64_t max_i64(int64_t a, int64_t b) {
    return a > b ? a : b;
}

static uint64_t max_u64(uint64_t a, uint64_t b) {
    return a > b ? a : b;
}

static uint64_t sat_add_u64(uint64_t a, uint64_t b) {
    return a > UINT64_MAX - b ? UINT64_MAX : a + b;
}

static int64_t miss_margin(int64_t refresh_ns) {
    return max_i64(refresh_ns / 16, MISS_MARGIN_MIN_NS);
}

void wui_tk_host_reset_pacer(wui_tk_host_pacer *pacer, uint64_t refresh_hint_ns, uint32_t flags) {
    if (!pacer) {
        return;
    }
    memset(pacer, 0, sizeof(*pacer));
    wui_tk_pacer_state *st = pacer_state(pacer);
    for (unsigned int i = 0u; i < WUI_TK_PACER_RING; i++) {
        atomic_init(&st->slots[i].seq, i);
    }
    atomic_init(&st->tail, 0u);
    atomic_init(&st->dropped, 0u);
    st->flags = flags & WUI_TK_HOST_PACER_FIXED_RATE_ONLY;
    st->hint_ns = refresh_hint_ns;
    st->latch_min_ns = UINT64_MAX;
    st->latch_prev_min_ns = UINT64_MAX;
}

void wui_tk_host_note_presentation(wui_tk_host_pacer *pacer,
                                   const wui_tk_host_pacer_sample *sample) {
    if (!pacer || !sample) {
        return;
    }
    wui_tk_pacer_state *st = pacer_state(pacer);
    unsigned int pos = atomic_load_explicit(&st->tail, memory_order_relaxed);
    wui_tk_pacer_slot *slot;
    for (;;) {
        slot = &st->slots[pos % WUI_TK_PACER_RING];
        unsigned int seq = atomic_load_explicit(&slot->seq, memory_order_acquire);
        int32_t diff = (int32_t)(seq - pos);
        if (diff == 0) {
            if (atomic_compare_exchange_weak_explicit(&st->tail, &pos, pos + 1u,
                                                      memory_order_relaxed,
                                                      memory_order_relaxed)) {
                break;
            }
        } else if (diff < 0) {
            /* The slot still contains a sample from the previous lap that the UI thread has
             * not consumed, so the ring is full and the newest sample is dropped. */
            atomic_fetch_add_explicit(&st->dropped, 1u, memory_order_relaxed);
            return;
        } else {
            pos = atomic_load_explicit(&st->tail, memory_order_relaxed);
        }
    }
    slot->sample = *sample;
    atomic_store_explicit(&slot->seq, pos + 1u, memory_order_release);
}

/* Retain the last WUI_TK_PACER_WORK_WINDOW clamped work times and estimate the second largest
 * once at least half the window is full (97th percentile at 32 samples), or the maximum
 * before then. This bounds jittery workloads without mean + 3 deviations overshoot and
 * rejects a single stalled frame immediately once the window warms up. */
static void note_work(wui_tk_pacer_state *st, uint64_t work_ns) {
    uint32_t w = work_ns > (uint64_t)WORK_MAX_NS ? (uint32_t)WORK_MAX_NS : (uint32_t)work_ns;
    st->work_samples[st->work_next] = w;
    st->work_next = (uint8_t)((st->work_next + 1u) % WUI_TK_PACER_WORK_WINDOW);
    if (st->work_count < WUI_TK_PACER_WORK_WINDOW) {
        st->work_count++;
    }
}

static uint64_t work_estimate(const wui_tk_pacer_state *st) {
    uint8_t n = st->work_count;
    if (n == 0u) {
        return 0u;
    }
    uint32_t sorted[WUI_TK_PACER_WORK_WINDOW];
    for (uint8_t i = 0u; i < n; i++) {
        uint32_t v = st->work_samples[i];
        uint8_t j = i;
        while (j > 0u && sorted[j - 1u] > v) {
            sorted[j] = sorted[j - 1u];
            j--;
        }
        sorted[j] = v;
    }
    uint8_t idx = n >= (WUI_TK_PACER_WORK_WINDOW / 2u) ? (uint8_t)(n - 2u) : (uint8_t)(n - 1u);
    return sorted[idx];
}

/* Two 1 s buckets retain the smallest presented - end latency of the last 1 to 2 s. */
static uint64_t note_latch(wui_tk_pacer_state *st, uint64_t at_ns, uint64_t latency_ns) {
    if (st->latch_start_ns == 0u ||
        (at_ns >= st->latch_start_ns && at_ns - st->latch_start_ns >= LATCH_BUCKET_NS)) {
        bool adjacent = st->latch_start_ns != 0u &&
                        at_ns >= st->latch_start_ns &&
                        at_ns - st->latch_start_ns < 2u * LATCH_BUCKET_NS;
        st->latch_prev_min_ns = adjacent ? st->latch_min_ns : UINT64_MAX;
        st->latch_start_ns = at_ns;
        st->latch_min_ns = latency_ns;
    } else if (latency_ns < st->latch_min_ns) {
        st->latch_min_ns = latency_ns;
    }
    return st->latch_min_ns < st->latch_prev_min_ns ? st->latch_min_ns : st->latch_prev_min_ns;
}

/* The lead is the work estimate plus an allowance from GPU completion to the display latch.
 * A mean of presented - end would absorb the time that early frames wait for their refresh,
 * so the lead could grow by whole refreshes without a miss; instead, only a miss raises the
 * allowance, and only long runs of hits lower it. */
static void note_allowance(wui_tk_pacer_state *st, const wui_tk_host_pacer_sample *s,
                           uint64_t end_ns, int64_t refresh_ns, bool variable) {
    if (!st->allow_known) {
        st->allow_ns = refresh_ns / 2;
        st->allow_known = true;
    }
    if (s->target_ns != 0u) {
        int64_t late_ns = variable ? max_i64(VARIABLE_LATE_MIN_NS, refresh_ns / 8)
                                   : refresh_ns / 2;
        if (s->presented_ns > s->target_ns &&
            s->presented_ns - s->target_ns > (uint64_t)late_ns) {
            /* A frame already planned before an earlier miss was handled can miss simply because
             * that earlier frame occupied its FIFO slot. Let the in-flight queue drain without
             * ratcheting the allowance again or double-skipping refresh slots. */
            if (st->miss_drain_target_ns != 0u && s->target_ns <= st->miss_drain_target_ns) {
                if (!variable && s->presented_ns > st->last_target_ns) {
                    st->last_target_ns = s->presented_ns;
                }
                st->fast_probe_steps = 0u;
                st->hits = 0u;
                return;
            }
            int64_t prev_allow = st->allow_ns;
            if (end_ns != 0u) {
                /* Under a fixed rate the frame missed the refresh at its target, so the allowance
                 * exceeds target - end; under a variable rate the display refreshed when the frame
                 * was ready, so it exceeds presented - end. */
                uint64_t ref_ns = variable ? s->presented_ns : s->target_ns;
                uint64_t max_allow = (uint64_t)(ALLOW_MAX_REFRESHES * refresh_ns);
                uint64_t margin = (uint64_t)miss_margin(refresh_ns);
                int64_t cand = st->allow_ns;
                if (ref_ns >= end_ns) {
                    uint64_t exceeded = ref_ns - end_ns;
                    uint64_t raised = exceeded >= max_allow || exceeded > max_allow - margin
                        ? max_allow
                        : exceeded + margin;
                    cand = (int64_t)raised;
                } else if (end_ns - ref_ns < margin) {
                    cand = (int64_t)(margin - (end_ns - ref_ns));
                }
                st->allow_ns = min_i64(max_i64(st->allow_ns, cand), (int64_t)max_allow);
            }
            if (st->fast_probe_steps > 0u && st->allow_ns > prev_allow &&
                st->allow_ns > refresh_ns) {
                if (st->fast_probe_backoff < PROBE_FAST_BACKOFF_MAX) {
                    st->fast_probe_backoff++;
                }
            }
            if (!variable) {
                /* Frames already planned behind a missed fixed-rate frame shift forward in FIFO by
                 * the same slip; advance last_target_ns past those shifted slots so the next plan
                 * lands on an empty refresh instead of locking in a standing backlog. */
                if (st->last_target_ns > s->target_ns) {
                    st->miss_drain_target_ns = st->last_target_ns;
                    uint64_t queued_ns = st->last_target_ns - s->target_ns;
                    uint64_t cap_ns = 4u * (uint64_t)refresh_ns;
                    if (queued_ns > cap_ns) {
                        queued_ns = cap_ns;
                    }
                    uint64_t drain_end = sat_add_u64(s->presented_ns, queued_ns);
                    if (drain_end > st->last_target_ns) {
                        st->last_target_ns = drain_end;
                    }
                } else if (s->presented_ns > st->last_target_ns) {
                    st->last_target_ns = s->presented_ns;
                }
            }
            /* Discard pre-miss latch bounds so the next shown frame cannot immediately clamp the
             * raised allowance back down to the failing edge. */
            st->latch_start_ns = 0u;
            st->latch_min_ns = UINT64_MAX;
            st->latch_prev_min_ns = UINT64_MAX;
            st->fast_probe_steps = 0u;
            st->last_miss_ns = s->presented_ns;
            st->hits = 0u;
            return;
        }
    }
    if (end_ns != 0u && s->presented_ns >= end_ns) {
        /* A frame never shows earlier than the allowance after it finished, held or not. Targeted
         * frames keep one miss margin above the observed minimum so timer wakeup jitter cannot
         * walk allow_ns straight into the compositor's repaint deadline. */
        uint64_t bound = note_latch(st, s->presented_ns, s->presented_ns - end_ns);
        int64_t slack = s->target_ns != 0u ? miss_margin(refresh_ns) : LATCH_SLACK_NS;
        if (bound < (uint64_t)st->allow_ns) {
            st->allow_ns = min_i64(st->allow_ns, (int64_t)bound + slack);
            if (st->allow_ns <= refresh_ns) {
                st->fast_probe_backoff = 0u;
                st->fast_probe_steps = 0u;
            }
        }
    }
    if (s->target_ns == 0u) {
        return;
    }
    st->hits++;
    /* A fast probe leaves hits counting from the last miss, so a later probe below the latch
     * still follows at least PROBE_FAST_HITS hits after the miss of the previous one. */
    bool fast = st->allow_ns > refresh_ns;
    bool due = fast ? st->hits >= PROBE_FAST_HITS && st->hits % PROBE_FAST_EVERY == 0u
                    : st->hits >= PROBE_HITS;
    uint64_t quiet_ns = fast ? (PROBE_FAST_QUIET_NS << st->fast_probe_backoff) : PROBE_QUIET_NS;
    if (due && (st->last_miss_ns == 0u ||
                (s->presented_ns >= st->last_miss_ns &&
                 s->presented_ns - st->last_miss_ns >= quiet_ns))) {
        if (fast) {
            st->allow_ns = max_i64(st->allow_ns - miss_margin(refresh_ns), ALLOW_FLOOR_NS);
            if (st->fast_probe_steps < UINT8_MAX) {
                st->fast_probe_steps++;
                if (st->fast_probe_steps >= PROBE_FAST_RESET_STEPS) {
                    st->fast_probe_backoff = 0u;
                }
            }
        } else {
            if (st->allow_ns > ALLOW_FLOOR_NS) {
                int64_t step = max_i64(st->allow_ns / 16, PROBE_STEP_MIN_NS);
                st->allow_ns = max_i64(st->allow_ns - step, ALLOW_FLOOR_NS);
            }
            st->hits = 0u;
            st->fast_probe_backoff = 0u;
            st->fast_probe_steps = 0u;
        }
    }
}

static void consume(wui_tk_pacer_state *st, const wui_tk_host_pacer_sample *s) {
    if (s->presented_ns == 0u || (s->flags & WUI_TK_HOST_PRESENT_UNTRACKED)) {
        return;
    }
    if (s->refresh_ns != 0u) {
        st->refresh_ns = s->refresh_ns;
    }
    uint64_t end_ns = s->queue_done_ns != 0u ? s->queue_done_ns : s->submit_ns;
    /* A wait for a swapchain image means the frame started early, not that the work took
     * longer, so the wait does not count as work. */
    if (s->frame_start_ns != 0u && end_ns >= s->frame_start_ns &&
        end_ns - s->frame_start_ns >= s->acquire_wait_ns) {
        note_work(st, end_ns - s->frame_start_ns - s->acquire_wait_ns);
    }
    /* ESTIMATED times are not display times, but X11 Present times (the unadjusted system
     * time of a Copy completion, and the time of an Xwayland media stream counter update)
     * still fall on the refresh grid, so a fixed-rate-only pacer uses them for the phase, the
     * allowance, and misses. */
    bool fixed_only = (st->flags & WUI_TK_HOST_PACER_FIXED_RATE_ONLY) != 0u;
    if ((s->flags & WUI_TK_HOST_PRESENT_ESTIMATED) && !fixed_only) {
        return;
    }
    uint64_t refresh_ns = s->refresh_ns != 0u ? s->refresh_ns : st->hint_ns;
    /* An interval above 1 s is not a display refresh. The bound also limits the allowance,
     * which never exceeds two intervals, to values that int64_t arithmetic represents. */
    if (refresh_ns == 0u || refresh_ns > (uint64_t)NS_PER_S) {
        return;
    }
    bool variable = !fixed_only && (s->flags & WUI_TK_HOST_PRESENT_VARIABLE_RATE);
    if (s->presented_ns >= st->phase_ns) {
        st->phase_ns = s->presented_ns;
        st->phase_refresh_ns = refresh_ns;
        st->variable = variable;
    }
    note_allowance(st, s, end_ns, (int64_t)refresh_ns, variable);
}

static void drain(wui_tk_pacer_state *st) {
    /* The drain consumes at most one lap per plan, so producers that continue noting cannot
     * stall the UI thread. */
    for (unsigned int n = 0u; n < WUI_TK_PACER_RING; n++) {
        wui_tk_pacer_slot *slot = &st->slots[st->head % WUI_TK_PACER_RING];
        if (atomic_load_explicit(&slot->seq, memory_order_acquire) != st->head + 1u) {
            return;
        }
        wui_tk_host_pacer_sample sample = slot->sample;
        atomic_store_explicit(&slot->seq, st->head + WUI_TK_PACER_RING, memory_order_release);
        st->head++;
        consume(st, &sample);
    }
}

static uint64_t grid_at_or_after(uint64_t phase_ns, uint64_t refresh_ns, uint64_t at_ns) {
    if (at_ns <= phase_ns) {
        return phase_ns - ((phase_ns - at_ns) / refresh_ns) * refresh_ns;
    }
    uint64_t delta = at_ns - phase_ns;
    uint64_t steps = delta / refresh_ns + ((delta % refresh_ns) != 0u ? 1u : 0u);
    if (steps > (UINT64_MAX - phase_ns) / refresh_ns) {
        return UINT64_MAX;
    }
    return phase_ns + steps * refresh_ns;
}

/* The host loops wait in whole milliseconds, so a shorter wait starts the frame at once. */
static uint64_t start_or_now(uint64_t start_ns, uint64_t now_ns) {
    return start_ns >= now_ns && start_ns - now_ns >= START_NOW_NS ? start_ns : now_ns;
}

void wui_tk_host_plan_frame(wui_tk_host_pacer *pacer, uint64_t now_ns, uint32_t kind,
                            uint32_t caps, uint64_t refresh_hint_ns,
                            wui_tk_host_frame_plan *aplan) {
    if (!aplan) {
        return;
    }
    *aplan = (wui_tk_host_frame_plan){ .start_ns = now_ns };
    if (!pacer) {
        return;
    }
    wui_tk_pacer_state *st = pacer_state(pacer);
    if (refresh_hint_ns != 0u) {
        st->hint_ns = refresh_hint_ns;
    }
    drain(st);
    if (kind == WUI_TK_HOST_FRAME_UNPACED) {
        return;
    }
    if (kind != WUI_TK_HOST_FRAME_CONTINUOUS) {
        st->last_start_ns = now_ns;
        return;
    }

    if (st->phase_ns == 0u ||
        (now_ns > st->phase_ns && now_ns - st->phase_ns > PHASE_MAX_AGE_NS)) {
        uint64_t refresh_ns = st->hint_ns;
        if (refresh_ns == 0u) {
            refresh_ns = st->refresh_ns != 0u ? st->refresh_ns : WUI_TK_HOST_DEFAULT_REFRESH_NS;
        }
        uint64_t start_ns = now_ns;
        if (st->last_start_ns != 0u) {
            start_ns = max_u64(start_ns, sat_add_u64(st->last_start_ns, refresh_ns));
        }
        start_ns = start_or_now(start_ns, now_ns);
        st->prev_start_ns = st->last_start_ns;
        st->last_start_ns = start_ns;
        aplan->start_ns = start_ns;
        return;
    }

    uint64_t refresh_ns = st->phase_refresh_ns;
    /* The allowance is known here, because the sample that set the phase also fed it. A
     * shorter refresh interval than the one that raised the allowance lowers the bound. */
    int64_t allow_ns = min_i64(st->allow_ns, ALLOW_MAX_REFRESHES * (int64_t)refresh_ns);
    uint64_t lead_ns = work_estimate(st) + (allow_ns > 0 ? (uint64_t)allow_ns : 0u);
    uint64_t target_ns = sat_add_u64(now_ns, lead_ns);
    if (!st->variable) {
        /* Half a refresh after the previous target selects the next grid point even when a
         * newer phase sample moved the grid slightly. */
        if (st->last_target_ns != 0u) {
            target_ns = max_u64(target_ns, sat_add_u64(st->last_target_ns, refresh_ns / 2u));
        }
        target_ns = grid_at_or_after(st->phase_ns, refresh_ns, target_ns);
        if (caps & WUI_TK_GPU_PRESENT_CAP_TARGET) {
            aplan->flags = WUI_TK_GPU_PRESENT_NEAREST;
        }
    } else {
        target_ns = max_u64(target_ns, sat_add_u64(st->phase_ns, refresh_ns));
        if (st->last_target_ns != 0u) {
            target_ns = max_u64(target_ns, sat_add_u64(st->last_target_ns, refresh_ns));
        }
    }
    uint64_t start_ns = start_or_now(target_ns >= lead_ns ? target_ns - lead_ns : 0u, now_ns);
    st->prev_target_ns = st->last_target_ns;
    st->prev_start_ns = st->last_start_ns;
    st->last_target_ns = target_ns;
    st->last_start_ns = start_ns;
    aplan->start_ns = start_ns;
    aplan->target_ns = target_ns;
}

void wui_tk_host_cancel_frame_plan(wui_tk_host_pacer *pacer,
                                   const wui_tk_host_frame_plan *plan) {
    if (!pacer || !plan) {
        return;
    }
    wui_tk_pacer_state *st = pacer_state(pacer);
    if (plan->target_ns != 0u && st->last_target_ns == plan->target_ns) {
        st->last_target_ns = st->prev_target_ns;
    }
    if (plan->start_ns != 0u && st->last_start_ns == plan->start_ns) {
        st->last_start_ns = st->prev_start_ns;
    }
}
