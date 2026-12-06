# Presentation feedback

A presentation report (`wui_tk_host_presentation`) states when a frame reached the display, or that it did not. The window host or the renderer that presents a frame produces the report. The application installs a `wui_tk_host_observer` through `wui_tk_app_desc.observer` or `wui_tk_yasl_host_set_observer()`: its `begin_present` callback tags each tracked frame with a token, and its `on_presented` callback receives the report, which carries that token. Both report timestamps use the `wui_tk_time_now_ns()` clock: `CLOCK_MONOTONIC` on Linux and macOS, and `QueryPerformanceCounter` on Windows. `include/wui_tk/platform.h` documents the fields and the `WUI_TK_HOST_PRESENT_*` flags.

## Tracked frames

A tracked frame is a frame whose presentation the host follows. For each tracked frame, the host calls `begin_present` on the UI thread after the application built the frame and before the host or renderer queues it for display, and the token that `begin_present` returns comes back in the frame's report. The report arrives once, while the observer that was current at `begin_present` stays installed; replacing or detaching that observer before the report drops the report. A report without a presentation time has `discarded` set: the platform dropped the frame, or, with `WUI_TK_HOST_PRESENT_UNTRACKED`, the host stopped following it because the platform gives no feedback, the present failed, or the window or display went away.

On macOS, a drawable that Core Animation releases without running its presented handler produces no report, so a Metal frame can end without one.

`WUI_TK_HOST_PRESENT_ESTIMATED` marks a time at which the platform handled the frame rather than a display time, as for an X11 copy to the screen; VSYNC, HW_CLOCK, and HW_COMPLETION are then clear. The widget gallery labels such a time as an estimate.

## Report sources

**Status:** as of 2026-12-06. The table lists the frames that the wui_tk window hosts (`wui_tk_app_run()` and the YASL window host) track, the thread that runs `on_presented`, and what sets `WUI_TK_HOST_PRESENT_VSYNC`.

| Frames | Platform | Report | Report thread | VSYNC origin |
|---|---|---|---|---|
| YASL CPU frames | Wayland | Presentation time from `wp_presentation`, or discarded | UI thread | The compositor's presentation kind bits; headless Weston and sway set none |
| YASL CPU frames | X11 | Presentation time from X11 Present (`PresentPixmap` with shared pixmaps), marked `WUI_TK_HOST_PRESENT_ESTIMATED`, or discarded on `Skip`; `WUI_TK_HOST_PRESENT_UNTRACKED` when Present, shared pixmaps, or a 32-bit TrueColor direct format is unavailable | UI thread | Not set |
| YASL CPU frames | macOS | Not tracked | — | — |
| SDL3 CPU frames | All | Not tracked | — | — |
| Vulkan frames, YASL and SDL3 hosts | Linux, Windows | Presentation time from `VK_EXT_present_timing`, or discarded; not tracked when the driver lacks `VK_EXT_present_timing`. On X11 and Xwayland, hosts mark shown reports `ESTIMATED` and `FIXED_RATE` | The swapchain target's presentation feedback thread or the UI thread | The swapchain present mode (`FIFO`, `FIFO_LATEST_READY`, and `MAILBOX` with a non-estimated display stage; clear for `IMMEDIATE`, `FIFO_RELAXED`, and `ESTIMATED` stages) |
| Metal frames, YASL and SDL3 hosts | macOS | `presentedTime` of the drawable, or discarded when it is 0 | A Metal thread | The layer configuration (`displaySyncEnabled`) |

YASL also reports OpenGL frames that an application presents with a token through `yasl_gl_present()`, as `YASL_EVENT_PRESENTED` events on the YASL owner thread. On Wayland the compositor's presentation kind bits set VSYNC. On X11 with a Mesa DRI3 driver, the Present completion mode sets VSYNC, and copies and Xwayland presents carry `YASL_PRESENT_ESTIMATED`; under zink and other drivers the frames report untracked. As of 2026-12-05, no wui_tk window host presents OpenGL frames.

## Frame pacing

The hosts pass each report to a frame pacer through `wui_tk_host_note_presentation()`, and `wui_tk_host_plan_frame()` plans the start of the next frame from the reports (both in `include/wui_tk/host_spi.h`). A continuous frame, such as a frame of an animation or of streaming output, starts just in time for the next refresh that it can make when the reports give the pacer a refresh phase, and at most once per refresh interval otherwise; any other frame starts at once. On X11 the pacer assumes a fixed refresh rate.

The two hosts classify frames differently. In `wui_tk_app_run()`, a frame that an animation deadline or a frame request of the UI triggers within 2 refreshes of the previous frame start is continuous, even when it then waits for a report, and input counts, because the widgets request a frame for it; a frame after a window event, a redraw request of the platform, or a `wui_tk_app_request_frame()` call starts without a target. The YASL window host treats a frame as continuous when the window drew within 2 refreshes and no input or window event arrived since.

YASL commits the CPU frames of a window in order, so a frame committed while the previous frame waits for its refresh queues behind it. To prevent that queue, every vsync-paced CPU frame in `wui_tk_app_run()`, continuous or not, waits until every earlier tracked CPU frame has reported, for at most 4 refreshes or 100 ms after the newest tracked commit, whichever is longer; a frame after a longer idle time starts at once.

As of 2026-12-06, YASL CPU frames that report a presentation time and Vulkan frames in both `wui_tk_app_run()` and the YASL window host start just in time; Vulkan frames also carry `VkPresentTimingInfoEXT.targetTime` (absolute or relative) when the swapchain supports targets, while `WUI_TK_PRESENT=immediate` or a tearing configuration presents unpaced. Other animating CPU frames of `wui_tk_app_run()` start at most once per refresh interval.
