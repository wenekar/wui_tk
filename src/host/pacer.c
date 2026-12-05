/* Frame pacer shared by the window hosts: a bounded multi-producer sample ring, the work time
 * and latch allowance estimators, and the frame plan. */

#include "host/pacer.h"

#include <string.h>

_Static_assert(sizeof(wui_tk_pacer_state) <= sizeof(wui_tk_host_pacer),
               "the pacer state fits the public storage");
_Static_assert(_Alignof(wui_tk_pacer_state) <= _Alignof(wui_tk_host_pacer),
               "the public storage aligns the pacer state");
_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "noting a sample never blocks");
_Static_assert((WUI_TK_PACER_RING & (WUI_TK_PACER_RING - 1u)) == 0u,
               "the ring size is a power of two");

#define NS_PER_US INT64_C(1000)
#define NS_PER_MS INT64_C(1000000)
#define NS_PER_S INT64_C(1000000000)

#define DEFAULT_REFRESH_NS UINT64_C(16666667)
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
 * two refreshes. Such a lead often lasts only seconds, and display times on the refresh grid
 * cannot show an excess below one refresh. So while the allowance exceeds one refresh, probes
 * start 128 hits and 2 s after the last miss and repeat every 16 hits, and each lowers the
 * allowance by one miss margin: for a host that waits for each report, a probe below the
 * latch costs a single miss, whose raise restores the allowance, so these misses stay below
 * 1 % of the frames and below one per 2 s. */
#define ALLOW_MAX_REFRESHES 2
#define PROBE_FAST_HITS 128u
#define PROBE_FAST_EVERY 16u
#define PROBE_FAST_QUIET_NS ((uint64_t)(2 * NS_PER_S))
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

static void note_work(wui_tk_pacer_state *st, uint64_t work_ns) {
    int64_t w = work_ns > (uint64_t)WORK_MAX_NS ? WORK_MAX_NS : (int64_t)work_ns;
    if (!st->work_known) {
        st->work_mean_ns = w;
        st->work_dev_ns = w / 2;
        st->work_known = true;
        return;
    }
    int64_t err = w - st->work_mean_ns;
    st->work_mean_ns += err / 8;
    st->work_dev_ns += ((err < 0 ? -err : err) - st->work_dev_ns) / 4;
}

static uint64_t work_estimate(const wui_tk_pacer_state *st) {
    if (!st->work_known) {
        return 0u;
    }
    int64_t est = st->work_mean_ns + 3 * st->work_dev_ns;
    return est > 0 ? (uint64_t)est : 0u;
}

/* Two 1 s buckets retain the smallest presented - end latency of the last 1 to 2 s. */
static uint64_t note_latch(wui_tk_pacer_state *st, uint64_t at_ns, uint64_t latency_ns) {
    if (st->latch_start_ns == 0u || at_ns >= st->latch_start_ns + LATCH_BUCKET_NS) {
        bool adjacent = st->latch_start_ns != 0u && at_ns < st->latch_start_ns + 2u * LATCH_BUCKET_NS;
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
    if (end_ns != 0u && s->presented_ns >= end_ns) {
        /* A frame never shows earlier than the allowance after it finished, held or not. */
        uint64_t bound = note_latch(st, s->presented_ns, s->presented_ns - end_ns);
        if (bound < (uint64_t)st->allow_ns) {
            st->allow_ns = min_i64(st->allow_ns, (int64_t)bound + LATCH_SLACK_NS);
        }
    }
    if (s->target_ns == 0u) {
        return;
    }
    int64_t late_ns = variable ? max_i64(VARIABLE_LATE_MIN_NS, refresh_ns / 8) : refresh_ns / 2;
    if ((int64_t)s->presented_ns - (int64_t)s->target_ns > late_ns) {
        if (end_ns != 0u) {
            /* Under a fixed rate the frame missed the refresh at its target, so the allowance
             * exceeds target - end; under a variable rate the display refreshed when the frame
             * was ready, so it exceeds presented - end. */
            int64_t exceeded = variable ? (int64_t)s->presented_ns - (int64_t)end_ns
                                        : (int64_t)s->target_ns - (int64_t)end_ns;
            st->allow_ns = min_i64(max_i64(st->allow_ns, exceeded + miss_margin(refresh_ns)),
                                   ALLOW_MAX_REFRESHES * refresh_ns);
        }
        st->last_miss_ns = s->presented_ns;
        st->hits = 0u;
        return;
    }
    st->hits++;
    /* A fast probe leaves hits counting from the last miss, so a later probe below the latch
     * still follows at least PROBE_FAST_HITS hits after the miss of the previous one. */
    bool fast = st->allow_ns > refresh_ns;
    bool due = fast ? st->hits >= PROBE_FAST_HITS && st->hits % PROBE_FAST_EVERY == 0u
                    : st->hits >= PROBE_HITS;
    uint64_t quiet_ns = fast ? PROBE_FAST_QUIET_NS : PROBE_QUIET_NS;
    if (due && (st->last_miss_ns == 0u || s->presented_ns >= st->last_miss_ns + quiet_ns)) {
        if (fast) {
            st->allow_ns -= miss_margin(refresh_ns);
        } else {
            if (st->allow_ns > ALLOW_FLOOR_NS) {
                int64_t step = max_i64(st->allow_ns / 16, PROBE_STEP_MIN_NS);
                st->allow_ns = max_i64(st->allow_ns - step, ALLOW_FLOOR_NS);
            }
            st->hits = 0u;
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
    return phase_ns + ((at_ns - phase_ns + refresh_ns - 1u) / refresh_ns) * refresh_ns;
}

/* The host loops wait in whole milliseconds, so a shorter wait starts the frame at once. */
static uint64_t start_or_now(uint64_t start_ns, uint64_t now_ns) {
    return start_ns < now_ns + START_NOW_NS ? now_ns : start_ns;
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

    if (st->phase_ns == 0u || now_ns > st->phase_ns + PHASE_MAX_AGE_NS) {
        uint64_t refresh_ns = st->hint_ns;
        if (refresh_ns == 0u) {
            refresh_ns = st->refresh_ns != 0u ? st->refresh_ns : DEFAULT_REFRESH_NS;
        }
        uint64_t start_ns = now_ns;
        if (st->last_start_ns != 0u) {
            start_ns = max_u64(start_ns, st->last_start_ns + refresh_ns);
        }
        start_ns = start_or_now(start_ns, now_ns);
        st->last_start_ns = start_ns;
        aplan->start_ns = start_ns;
        return;
    }

    uint64_t refresh_ns = st->phase_refresh_ns;
    /* The allowance is known here, because the sample that set the phase also fed it. A
     * shorter refresh interval than the one that raised the allowance lowers the bound. */
    int64_t allow_ns = min_i64(st->allow_ns, ALLOW_MAX_REFRESHES * (int64_t)refresh_ns);
    uint64_t lead_ns = work_estimate(st) + (allow_ns > 0 ? (uint64_t)allow_ns : 0u);
    uint64_t target_ns = now_ns + lead_ns;
    if (!st->variable) {
        /* Half a refresh after the previous target selects the next grid point even when a
         * newer phase sample moved the grid slightly. */
        if (st->last_target_ns != 0u) {
            target_ns = max_u64(target_ns, st->last_target_ns + refresh_ns / 2u);
        }
        target_ns = grid_at_or_after(st->phase_ns, refresh_ns, target_ns);
        if (caps & WUI_TK_GPU_PRESENT_CAP_TARGET) {
            aplan->flags = WUI_TK_GPU_PRESENT_NEAREST;
        }
    } else {
        target_ns = max_u64(target_ns, st->phase_ns + refresh_ns);
        if (st->last_target_ns != 0u) {
            target_ns = max_u64(target_ns, st->last_target_ns + refresh_ns);
        }
    }
    uint64_t start_ns = start_or_now(target_ns - lead_ns, now_ns);
    st->last_target_ns = target_ns;
    st->last_start_ns = start_ns;
    aplan->start_ns = start_ns;
    aplan->target_ns = target_ns;
}
