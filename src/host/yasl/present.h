/* Token ring that matches YASL presentation events of tagged CPU frames to present hook requests. */

#ifndef WUI_TK_HOST_YASL_PRESENT_H
#define WUI_TK_HOST_YASL_PRESENT_H

#include <stdint.h>

#include <yasl/yasl.h>
#include "wui_tk/gpu.h"

/* At least the size of YASL's Wayland feedback pool and X11 present ring, so that YASL
 * resolves a frame before its ring slot is reused. */
#define WUI_TK_YASL_PRESENT_SLOTS 16u

typedef struct wui_tk_yasl_present_slot {
    /* YASL token of the frame, or 0 when the slot is free. */
    uint64_t yasl_token;
    wui_tk_gpu_present_request request;
    uint64_t submit_ns;
} wui_tk_yasl_present_slot;

/* Presentation tracking state of a single surface. The UI thread owns the ring, so ring calls
 * take no lock. */
typedef struct wui_tk_yasl_present_ring {
    const wui_tk_gpu_present_hook *hook;
    uint64_t next_token;
    /* WUI_TK_HOST_PRESENT_FIXED_RATE or VARIABLE_RATE of the newest shown frame, or 0. */
    uint32_t rate;
    wui_tk_yasl_present_slot slots[WUI_TK_YASL_PRESENT_SLOTS];
} wui_tk_yasl_present_ring;

/* Calls hook->prepare for a CPU or GL frame of surface and returns the YASL token for the
 * yasl_cpu_commit() or yasl_gl_present() call of the frame, or 0 when hook does not track the
 * frame. frame_start_ns fills a request whose prepare call left frame_start_ns 0. A tracked
 * frame that finds its slot taken first reports the earlier frame UNTRACKED. UI thread. */
uint64_t wui_tk_yasl_present_mark(wui_tk_yasl_present_ring *ring,
                                  const wui_tk_gpu_present_hook *hook,
                                  struct yasl_surface *surface, uint64_t frame_start_ns);

/* Records the status of the yasl_cpu_commit() or yasl_gl_present() call that carried token. A
 * failed call, which yields no YASL event, reports the frame UNTRACKED at once. Ignores token
 * 0. UI thread. */
void wui_tk_yasl_present_settle(wui_tk_yasl_present_ring *ring, uint64_t token, int status,
                                uint64_t submit_ns);

/* Reports the frame of a YASL_EVENT_PRESENTED event through the ring's hook. Ignores an event
 * whose token the ring does not track, as after a flush. UI thread. */
void wui_tk_yasl_present_complete(wui_tk_yasl_present_ring *ring, const struct yasl_event *ev);

/* Reports every tracked frame without a report UNTRACKED. Call it before
 * yasl_surface_destroy() and on YASL_EVENT_DISPLAY_LOST. UI thread. */
void wui_tk_yasl_present_flush(wui_tk_yasl_present_ring *ring);

#endif /* WUI_TK_HOST_YASL_PRESENT_H */
