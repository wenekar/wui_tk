/* Token ring that matches YASL presentation events of tagged CPU frames to present hook requests. */

#include "host/yasl/present.h"

#include "wui_tk/platform.h"
#include "wui_tk/types.h"

WUI_TK_STATIC_ASSERT((unsigned)YASL_PRESENT_VSYNC == WUI_TK_HOST_PRESENT_VSYNC &&
                     (unsigned)YASL_PRESENT_HW_CLOCK == WUI_TK_HOST_PRESENT_HW_CLOCK &&
                     (unsigned)YASL_PRESENT_HW_COMPLETION == WUI_TK_HOST_PRESENT_HW_COMPLETION &&
                     (unsigned)YASL_PRESENT_ZERO_COPY == WUI_TK_HOST_PRESENT_ZERO_COPY &&
                     (unsigned)YASL_PRESENT_FIXED_RATE == WUI_TK_HOST_PRESENT_FIXED_RATE &&
                     (unsigned)YASL_PRESENT_VARIABLE_RATE == WUI_TK_HOST_PRESENT_VARIABLE_RATE,
                     "the YASL presentation kinds match the low wui_tk presentation flags");

/* The flags that YASL presentation kinds share with WUI_TK_HOST_PRESENT_*. */
#define SHARED_FLAGS 0x3Fu

static uint32_t clamp_u32(uint64_t value)
{
    return value > UINT32_MAX ? UINT32_MAX : (uint32_t)value;
}

static void report(wui_tk_yasl_present_ring *ring, wui_tk_yasl_present_slot *slot,
                   uint64_t presented_ns, uint64_t received_ns, uint64_t refresh_ns,
                   uint32_t flags)
{
    wui_tk_yasl_present_slot done = *slot;
    *slot = (wui_tk_yasl_present_slot){0};
    wui_tk_gpu_present_report r = {
        .info = {
            .token = done.request.token,
            .presented_ns = presented_ns,
            .received_ns = received_ns,
            .refresh_ns = clamp_u32(refresh_ns),
            .flags = flags,
            .discarded = presented_ns == 0u,
        },
        .cookie = done.request.cookie,
        .frame_start_ns = done.request.frame_start_ns,
        .target_ns = done.request.target_ns,
        .submit_ns = done.submit_ns,
    };
    const wui_tk_gpu_present_hook *hook = ring->hook;
    if (hook && hook->report) {
        hook->report(hook->userdata, &r);
    }
}

static void report_untracked(wui_tk_yasl_present_ring *ring, wui_tk_yasl_present_slot *slot)
{
    report(ring, slot, 0u, wui_tk_time_now_ns(), slot->request.refresh_hint_ns,
           WUI_TK_HOST_PRESENT_UNTRACKED);
}

uint64_t wui_tk_yasl_present_mark(wui_tk_yasl_present_ring *ring,
                                  const wui_tk_gpu_present_hook *hook,
                                  struct yasl_surface *surface, uint64_t frame_start_ns)
{
    if (!ring || !hook || !hook->prepare) {
        return 0u;
    }
    wui_tk_gpu_present_info info = {
        .refresh_ns = clamp_u32(yasl_surface_frame_interval_ns(surface)),
        .rate = ring->rate,
        .caps = WUI_TK_GPU_PRESENT_CAP_FEEDBACK,
    };
    wui_tk_gpu_present_request request = {0};
    hook->prepare(hook->userdata, &info, &request);
    if (!(request.flags & WUI_TK_GPU_PRESENT_TRACK)) {
        return 0u;
    }
    if (request.frame_start_ns == 0u) {
        request.frame_start_ns = frame_start_ns;
    }
    uint64_t token = ++ring->next_token;
    if (token == 0u) {
        token = ++ring->next_token;
    }
    wui_tk_yasl_present_slot *slot = &ring->slots[token % WUI_TK_YASL_PRESENT_SLOTS];
    if (slot->yasl_token != 0u) {
        report_untracked(ring, slot);
    }
    ring->hook = hook;
    *slot = (wui_tk_yasl_present_slot){ .yasl_token = token, .request = request };
    return token;
}

void wui_tk_yasl_present_settle(wui_tk_yasl_present_ring *ring, uint64_t token, int status,
                                uint64_t submit_ns)
{
    if (!ring || token == 0u) {
        return;
    }
    wui_tk_yasl_present_slot *slot = &ring->slots[token % WUI_TK_YASL_PRESENT_SLOTS];
    if (slot->yasl_token != token) {
        return;
    }
    if (status != 0) {
        report_untracked(ring, slot);
        return;
    }
    slot->submit_ns = submit_ns;
}

void wui_tk_yasl_present_complete(wui_tk_yasl_present_ring *ring, const struct yasl_event *ev)
{
    if (!ring || !ev || ev->type != YASL_EVENT_PRESENTED || ev->present.token == 0u) {
        return;
    }
    wui_tk_yasl_present_slot *slot =
        &ring->slots[ev->present.token % WUI_TK_YASL_PRESENT_SLOTS];
    if (slot->yasl_token != ev->present.token) {
        return;
    }
    uint32_t flags = ev->present.flags & SHARED_FLAGS;
    if (ev->present.flags & YASL_PRESENT_ESTIMATED) {
        flags |= WUI_TK_HOST_PRESENT_ESTIMATED;
    }
    uint64_t presented_ns = 0u;
    if (ev->action == YASL_PRESENTED_SHOWN) {
        presented_ns = ev->present.presented_ns;
        ring->rate = flags & (WUI_TK_HOST_PRESENT_FIXED_RATE | WUI_TK_HOST_PRESENT_VARIABLE_RATE);
    } else if (ev->action == YASL_PRESENTED_UNTRACKED) {
        flags |= WUI_TK_HOST_PRESENT_UNTRACKED;
    }
    report(ring, slot, presented_ns, ev->time_ns, ev->present.refresh_ns, flags);
}

void wui_tk_yasl_present_flush(wui_tk_yasl_present_ring *ring)
{
    if (!ring) {
        return;
    }
    for (unsigned i = 0u; i < WUI_TK_YASL_PRESENT_SLOTS; i++) {
        if (ring->slots[i].yasl_token != 0u) {
            report_untracked(ring, &ring->slots[i]);
        }
    }
}
