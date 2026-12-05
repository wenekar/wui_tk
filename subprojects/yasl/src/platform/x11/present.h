#ifndef YASL_PRIVATE_X11_PRESENT_H
#define YASL_PRIVATE_X11_PRESENT_H

#include <stdbool.h>
#include <stdint.h>

/* The most tokens that a tracker holds, the swap between note and settle included, and the
 * most resolutions that one tracker call writes. */
#define X11_PRESENT_RING 16
/* Count of tagged swaps without any completion after which a surface counts as having no
 * Present feedback. */
#define X11_PRESENT_UNANSWERED 8

/* A tagged swap that waits for its completion. synced: the swap waited for a refresh, so a
 * Flip completion shows it without tearing. */
struct x11_present_entry {
    uint64_t token;
    uint32_t serial;
    bool synced;
};

/* A token resolution: outcome is a yasl_presented, flags are yasl_present_flag bits, and
 * presented_ns is 0 unless the outcome is SHOWN. */
struct x11_present_resolution {
    uint64_t token;
    uint64_t presented_ns;
    uint32_t flags;
    uint8_t outcome;
};

/* Matching state of one EGL drawable whose swaps Mesa numbers 1, 2, 3, ... as Present
 * serials; a new drawable requires a new tracker. Swaps run on the presenting thread and
 * completions on the loop thread, so callers serialize every call on a tracker with one
 * lock. Only present.c writes the fields; a zeroed tracker is ready for the first swap of
 * a new drawable. */
struct x11_present_track {
    struct x11_present_entry ring[X11_PRESENT_RING];
    /* The swap between x11_present_note() and x11_present_settle(). A completion that
     * arrives first stores its resolution in result, which the settle delivers only when
     * the swap succeeded. */
    struct x11_present_entry swap;
    struct x11_present_resolution result;
    uint8_t head, count, unanswered;
    /* swapping: a swap is noted and not settled. swap_tagged: its token entered the tracker.
     * result_ready: result contains its resolution. */
    bool swapping, swap_tagged, result_ready;
    /* seen: a completion arrived. none: X11_PRESENT_UNANSWERED tagged swaps passed before
     * any completion arrived, so notes do not accept tokens until a completion arrives. */
    bool seen, none;
    uint32_t sent;        /* successful swaps since the drawable was created */
    uint32_t last_serial; /* newest completion serial, or 0 before the first */
    /* Start of the current wait for a completion: the later of the first successful swap
     * without a completion and the newest completion. */
    uint64_t wait_ns;
};

/* One Present CompleteNotify of kind Pixmap. ust_us is the server's CLOCK_MONOTONIC time in
 * microseconds; mode is a PresentCompleteMode. */
struct x11_present_complete {
    uint32_t serial;
    uint64_t ust_us;
    uint8_t mode;
};

/* Notes the next swap of the drawable before the swap is sent. Pass a nonzero token only
 * when completions can reach the tracker, and token 0 for a swap that only counts toward
 * the serials. synced: the swap waits for a refresh. Sets *tagged when the token entered
 * the tracker; a tagged note into a full tracker pushes the oldest token out UNTRACKED.
 * Writes the resolutions of tokens that the note pushed out to out, which must have room
 * for X11_PRESENT_RING entries, and returns their count. Every call requires a later
 * x11_present_settle(). */
int x11_present_note(struct x11_present_track *t, uint64_t token, bool synced, bool *tagged,
                     struct x11_present_resolution *out);

/* Settles the noted swap after the swap returned. sent: the swap succeeded, so the drawable
 * sent it; a failed swap retracts the note and does not yield a resolution for its token.
 * Sets *claimed when a tagged swap succeeded: its resolution is then in out or follows from
 * a later call. now_ns starts the wait for a completion. out must have room for one entry;
 * returns the count of resolutions written, 0 or 1. */
int x11_present_settle(struct x11_present_track *t, bool sent, uint64_t now_ns, bool *claimed,
                       struct x11_present_resolution *out);

/* Matches one completion to the noted swaps; xwayland marks every shown frame ESTIMATED.
 * now_ns restarts the wait for a completion. Sets *late, writes nothing, and leaves the
 * tracker unchanged for a completion whose serial is at or below the newest completion
 * serial: completions can arrive out of order, and the newer completion already resolved
 * the token of the late swap UNTRACKED. out must have room for X11_PRESENT_RING entries;
 * returns the count of resolutions written. */
int x11_present_complete(struct x11_present_track *t, const struct x11_present_complete *c,
                         bool xwayland, uint64_t now_ns, bool *late,
                         struct x11_present_resolution *out);

/* Resolves every token in the tracker with outcome, as on display loss. A swap between its
 * note and settle retains the resolution for its settle. out must have room for
 * X11_PRESENT_RING entries; returns the count of resolutions written. */
int x11_present_drain(struct x11_present_track *t, uint8_t outcome,
                      struct x11_present_resolution *out);

/* Returns the count of successful swaps that lack a completion while completions are known
 * to arrive, or 0 before the first completion and while the tracker counts the surface as
 * having no feedback. */
uint32_t x11_present_outstanding(const struct x11_present_track *t);

#endif
