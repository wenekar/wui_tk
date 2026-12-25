/* Private layout of wui_tk_host_pacer, shared by pacer.c and the white-box pacer test. */

#ifndef WUI_TK_HOST_PACER_H
#define WUI_TK_HOST_PACER_H

#include "wui_tk/host_spi.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

/* A power of two, so that position % WUI_TK_PACER_RING stays continuous when the 32-bit
 * position counters wrap. */
#define WUI_TK_PACER_RING 16u
/* Rolling window size for the work-time percentile estimator. */
#define WUI_TK_PACER_WORK_WINDOW 32u

typedef struct wui_tk_pacer_slot {
    /* Equals position + 1 after a producer published the sample for position, and position +
     * WUI_TK_PACER_RING after the UI thread consumed that sample, which frees the slot for the
     * next lap. */
    atomic_uint seq;
    wui_tk_host_pacer_sample sample;
} wui_tk_pacer_slot;

typedef struct wui_tk_pacer_state {
    wui_tk_pacer_slot slots[WUI_TK_PACER_RING];
    atomic_uint tail;
    atomic_uint dropped;
    /* Only the UI thread reads and writes head and the fields after head. */
    unsigned int head;
    uint32_t flags;
    uint64_t hint_ns;
    uint64_t refresh_ns;
    uint64_t phase_ns;
    uint64_t phase_refresh_ns;
    uint32_t hits;
    uint32_t work_samples[WUI_TK_PACER_WORK_WINDOW];
    int64_t allow_ns;
    uint64_t last_miss_ns;
    uint64_t latch_start_ns;
    uint64_t latch_min_ns;
    uint64_t latch_prev_min_ns;
    uint64_t last_target_ns;
    uint64_t prev_target_ns;
    uint64_t miss_drain_target_ns;
    uint64_t last_start_ns;
    uint64_t prev_start_ns;
    uint8_t work_count;
    uint8_t work_next;
    uint8_t fast_probe_backoff;
    uint8_t fast_probe_steps;
    bool allow_known;
    bool variable;
} wui_tk_pacer_state;

#endif /* WUI_TK_HOST_PACER_H */
