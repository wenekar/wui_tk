#include "present.h"

#include "yasl/yasl.h"

#include <X11/extensions/presenttokens.h>

static struct x11_present_resolution without_time(const struct x11_present_entry *e, uint8_t outcome)
{
    return (struct x11_present_resolution){.token = e->token, .outcome = outcome};
}

static struct x11_present_resolution resolve(const struct x11_present_entry *e,
                                             const struct x11_present_complete *c, bool xwayland)
{
    struct x11_present_resolution r = without_time(e, YASL_PRESENTED_UNTRACKED);
    if (c->mode == PresentCompleteModeSkip) {
        r.outcome = YASL_PRESENTED_DISCARDED;
        return r;
    }
    if (!c->ust_us)
        return r;
    r.outcome = YASL_PRESENTED_SHOWN;
    r.presented_ns = c->ust_us * 1000u;
    /* A Copy completes when the server schedules the copy, which can precede the GPU
     * work, and a compositing manager shows the copy a frame later; Xwayland reports the
     * time of its own frame step. Only a Flip on Xorg carries the scanout time. */
    if (!xwayland && c->mode == PresentCompleteModeFlip)
        r.flags = YASL_PRESENT_HW_CLOCK | YASL_PRESENT_HW_COMPLETION | YASL_PRESENT_ZERO_COPY |
                  (e->synced ? YASL_PRESENT_VSYNC : 0u);
    else
        r.flags = YASL_PRESENT_ESTIMATED;
    return r;
}

static void pop(struct x11_present_track *t)
{
    t->head = (uint8_t)((t->head + 1) % X11_PRESENT_RING);
    t->count--;
}

static int drain_ring(struct x11_present_track *t, uint8_t outcome, struct x11_present_resolution *out)
{
    int n = 0;
    for (; t->count; pop(t))
        out[n++] = without_time(&t->ring[t->head], outcome);
    return n;
}

int x11_present_note(struct x11_present_track *t, uint64_t token, bool synced, bool *tagged,
                     struct x11_present_resolution *out)
{
    *tagged = false;
    t->swapping = true;
    t->swap_tagged = false;
    t->result_ready = false;
    t->swap = (struct x11_present_entry){.serial = t->sent + 1, .synced = synced};
    if (!token)
        return 0;
    int n = 0;
    /* Without completions (no DRI3 on the server, or a driver that presents with
     * PutImage), waiting tokens would never resolve, so they resolve now and later
     * notes refuse tokens until a completion arrives. */
    if (!t->seen && t->unanswered < X11_PRESENT_UNANSWERED &&
        ++t->unanswered == X11_PRESENT_UNANSWERED) {
        t->none = true;
        n = drain_ring(t, YASL_PRESENTED_UNTRACKED, out);
    }
    if (t->none)
        return n;
    /* The oldest waiting token leaves before the new one enters, so the ring and the swap
     * slot together never hold more than X11_PRESENT_RING tokens. */
    if (t->count == X11_PRESENT_RING) {
        out[n++] = without_time(&t->ring[t->head], YASL_PRESENTED_UNTRACKED);
        pop(t);
    }
    t->swap.token = token;
    t->swap_tagged = true;
    *tagged = true;
    return n;
}

int x11_present_settle(struct x11_present_track *t, bool sent, uint64_t now_ns, bool *claimed,
                       struct x11_present_resolution *out)
{
    *claimed = false;
    if (!t->swapping)
        return 0;
    t->swapping = false;
    bool tagged = t->swap_tagged;
    t->swap_tagged = false;
    if (!sent) {
        t->result_ready = false;
        return 0;
    }
    if ((int32_t)(t->sent - t->last_serial) <= 0)
        t->wait_ns = now_ns;
    t->sent++;
    if (!tagged)
        return 0;
    *claimed = true;
    if (t->result_ready) {
        t->result_ready = false;
        *out = t->result;
        return 1;
    }
    t->ring[(t->head + t->count) % X11_PRESENT_RING] = t->swap;
    t->count++;
    return 0;
}

int x11_present_complete(struct x11_present_track *t, const struct x11_present_complete *c,
                         bool xwayland, uint64_t now_ns, bool *late,
                         struct x11_present_resolution *out)
{
    uint32_t serial = c->serial;
    /* Xorg executes a Copy at its target MSC even while the Flip of the previous swap waits
     * for its vblank, so that Flip completes after the Copy. Serials restart only with a
     * new drawable, which gets a new tracker, so a serial at or below the newest one
     * belongs to such a late completion. */
    *late = t->seen && (int32_t)(serial - t->last_serial) <= 0;
    if (*late)
        return 0;
    t->seen = true;
    t->none = false;
    t->unanswered = 0;
    t->wait_ns = now_ns;
    t->last_serial = serial;
    int n = 0;
    /* Each sent swap yields exactly one completion, so a waiting entry with a lower serial
     * either lost its completion or completes late, and the tracker can no longer match
     * it. */
    while (t->count && (int32_t)(t->ring[t->head].serial - serial) < 0) {
        out[n++] = without_time(&t->ring[t->head], YASL_PRESENTED_UNTRACKED);
        pop(t);
    }
    if (t->count) {
        if (t->ring[t->head].serial == serial) {
            out[n++] = resolve(&t->ring[t->head], c, xwayland);
            pop(t);
        }
    } else if (t->swap_tagged && !t->result_ready && (int32_t)(t->swap.serial - serial) <= 0) {
        /* The completion can overtake the return of the swap that sent it; the settle
         * delivers the result only when that swap succeeded. */
        t->result = t->swap.serial == serial ? resolve(&t->swap, c, xwayland)
                                             : without_time(&t->swap, YASL_PRESENTED_UNTRACKED);
        t->result_ready = true;
    }
    return n;
}

int x11_present_drain(struct x11_present_track *t, uint8_t outcome,
                      struct x11_present_resolution *out)
{
    int n = drain_ring(t, outcome, out);
    if (t->swap_tagged && !t->result_ready) {
        t->result = without_time(&t->swap, outcome);
        t->result_ready = true;
    }
    return n;
}

uint32_t x11_present_outstanding(const struct x11_present_track *t)
{
    int32_t pending = (int32_t)(t->sent - t->last_serial);
    return t->seen && !t->none && pending > 0 ? (uint32_t)pending : 0;
}
