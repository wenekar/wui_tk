#ifndef YASL_PRIVATE_X11_PRESENT_H
#define YASL_PRIVATE_X11_PRESENT_H

#include <stdbool.h>
#include <stdint.h>

/* The most tokens that a tracker contains, the present between note and settle included,
 * and the most resolutions that one tracker call writes. */
#define X11_PRESENT_RING 16
/* Count of tagged presents without any completion, together with a minimum elapsed time,
 * after which a surface counts as having no Present feedback. */
#define X11_PRESENT_UNANSWERED 8

/* A tagged present that waits for its completion. synced: the present waited for a refresh,
 * so a Flip completion shows it without tearing. */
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

/* Matching state of a single drawable whose presents are numbered 1, 2, 3, ... as Present
 * serials (Mesa DRI3 GL swaps or YASL CPU PresentPixmap commits); a new drawable requires a
 * new tracker. GL swaps run on the presenting thread and completions on the loop thread, so
 * callers serialize every call on a tracker with one lock. Only present.c writes the fields;
 * a zeroed tracker is ready for the first present of a new drawable. */
struct x11_present_track {
    struct x11_present_entry ring[X11_PRESENT_RING];
    /* The present between x11_present_note() and x11_present_settle(). A completion that
     * arrives first stores its resolution in result, which the settle delivers only when
     * the present succeeded. */
    struct x11_present_entry swap;
    struct x11_present_resolution result;
    uint8_t head, count, unanswered;
    /* swapping: a present is noted and not settled. swap_tagged: its token entered the
     * tracker. result_ready: result contains its resolution. */
    bool swapping, swap_tagged, result_ready;
    /* seen: a completion arrived. none: X11_PRESENT_UNANSWERED tagged presents passed for at
     * least no_feedback_ns before any completion arrived, so notes do not accept tokens until
     * a completion arrives. */
    bool seen, none;
    uint32_t sent;        /* successful presents since the drawable was created */
    uint32_t last_serial; /* newest completion serial, or 0 before the first */
    /* Start of the current wait for a completion: the later of the first successful present
     * without a completion and the newest completion. */
    uint64_t wait_ns;
    /* Timestamp of the first unanswered tagged present while seen is false. */
    uint64_t oldest_ns;
};

/* One Present CompleteNotify of kind Pixmap. ust_us is the server's CLOCK_MONOTONIC time in
 * microseconds; mode is a PresentCompleteMode. */
struct x11_present_complete {
    uint32_t serial;
    uint64_t ust_us;
    uint8_t mode;
};

/* Notes the next present of the drawable before the present is sent. Pass a nonzero token
 * only when completions can reach the tracker, and token 0 for a present that only counts
 * toward the serials. synced: the present waits for a refresh. now_ns and no_feedback_ns
 * gate the no-feedback fallback: none becomes true only once X11_PRESENT_UNANSWERED tagged
 * presents have gone unanswered and at least no_feedback_ns have elapsed since oldest_ns.
 * Sets *tagged when the token entered the tracker; a tagged note into a full tracker pushes
 * the oldest token out UNTRACKED. Writes the resolutions of tokens that the note pushed out
 * to out, which must have room for X11_PRESENT_RING entries, and returns their count. Every
 * call requires a later x11_present_settle(). */
int x11_present_note(struct x11_present_track *t, uint64_t token, bool synced, uint64_t now_ns,
                     uint64_t no_feedback_ns, bool *tagged,
                     struct x11_present_resolution *out);

/* Settles the noted present after the present returned. sent: the present succeeded, so the
 * drawable sent it; a failed present retracts the note and does not yield a resolution for
 * its token. Sets *claimed when a tagged present succeeded: its resolution is then in out or
 * follows from a later call. now_ns starts the wait for a completion and records oldest_ns
 * for the first unanswered tagged present. out must have room for one entry; returns the
 * count of resolutions written, 0 or 1. */
int x11_present_settle(struct x11_present_track *t, bool sent, uint64_t now_ns, bool *claimed,
                       struct x11_present_resolution *out);

/* Marks the tracker as having no feedback and resolves every waiting token UNTRACKED once
 * X11_PRESENT_UNANSWERED tagged presents have gone unanswered for at least no_feedback_ns
 * since oldest_ns. out must have room for X11_PRESENT_RING entries; returns the count of
 * resolutions written. */
int x11_present_check_no_feedback(struct x11_present_track *t, uint64_t now_ns,
                                  uint64_t no_feedback_ns,
                                  struct x11_present_resolution *out);

/* Marks a tracker that has not yet received a completion as having no feedback and resolves
 * every waiting token UNTRACKED, used when a double-buffered CPU surface hits its in-flight
 * buffer cap before X11_PRESENT_UNANSWERED commits can occur. out must have room for
 * X11_PRESENT_RING entries; returns the count of resolutions written. */
int x11_present_mark_no_feedback(struct x11_present_track *t,
                                 struct x11_present_resolution *out);

/* Recovers a tracker whose completions stopped arriving after seen became true: resolves
 * every waiting token UNTRACKED, advances last_serial past all sent presents so late
 * completions for abandoned serials are ignored, and restarts wait_ns to now_ns. out must
 * have room for X11_PRESENT_RING entries; returns the count of resolutions written. */
int x11_present_reset_hung(struct x11_present_track *t, uint64_t now_ns,
                           struct x11_present_resolution *out);

/* Matches one completion to the noted presents; estimated_only marks every shown frame
 * ESTIMATED (Xwayland and X11 CPU shared pixmaps). now_ns restarts the wait for a
 * completion. Sets *late, writes nothing, and leaves the tracker unchanged for a completion
 * whose serial is at or below the newest completion serial: completions can arrive out of
 * order, and the newer completion already resolved the token of the late present UNTRACKED.
 * out must have room for X11_PRESENT_RING entries; returns the count of resolutions written. */
int x11_present_complete(struct x11_present_track *t, const struct x11_present_complete *c,
                         bool estimated_only, uint64_t now_ns, bool *late,
                         struct x11_present_resolution *out);

/* Resolves every token in the tracker with outcome, as on display loss. A present between
 * its note and settle retains the resolution for its settle. out must have room for
 * X11_PRESENT_RING entries; returns the count of resolutions written. */
int x11_present_drain(struct x11_present_track *t, uint8_t outcome,
                      struct x11_present_resolution *out);

/* Returns the count of successful presents that lack a completion while completions are
 * known to arrive, or 0 before the first completion and while the tracker counts the surface
 * as having no feedback. */
uint32_t x11_present_outstanding(const struct x11_present_track *t);

#endif
