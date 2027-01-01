# Recording a timing session

A timing session records what the toolkit did between input dispatch and display feedback. The offline viewer replays the timeline, including pauses. The recording contains event categories, timings, local window and frame numbers, renderer names, and fixed reasons for skipped work. It omits screenshots, document contents, keystroke values, pointer coordinates, file paths, and window titles. Timing and activity patterns can still reveal when someone used the application.

## Record a run

Link the [application runner](examples.md) and include [`wui_tk/session.h`](../include/wui_tk/session.h). This C17 example starts recording before the window opens and saves the trace when you close it. Run it in a writable directory with no existing `example.wui.json` file.

```c
#include <stdio.h>
#include <stdlib.h>
#include <wui_tk/app.h>
#include <wui_tk/session.h>

int main(void) {
    wui_tk_session *session = wui_tk_session_create();
    if (!session) return EXIT_FAILURE;

    wui_tk_status status = wui_tk_session_start(session, 0);
    if (status == WUI_TK_OK) {
        wui_tk_widget *root = wui_tk_column_new(NULL);
        if (root && wui_tk_button_new(root, "Click to record a frame")) {
            status = wui_tk_app_run(&(wui_tk_app_desc){
                .root = root,
                .title = "Timing example",
                .observer = wui_tk_session_observer(session),
            });
        } else {
            wui_tk_widget_destroy(root);
            status = WUI_TK_ERR_OUT_OF_MEMORY;
        }
        wui_tk_session_stop(session);
        if (status == WUI_TK_OK) {
            status = wui_tk_session_save(session, "example.wui.json");
        }
    }
    wui_tk_session_destroy(session);
    if (status == WUI_TK_OK) return EXIT_SUCCESS;
    fprintf(stderr, "Recording failed (%s)\n", wui_tk_status_string(status));
    return EXIT_FAILURE;
}
```

For interactive controls, install the observer once and call `wui_tk_session_start()` and `wui_tk_session_stop()` from UI callbacks. A session can also collect live timings independently. Enable them with `wui_tk_session_set_live(session, true)` and read `wui_tk_session_get_timing()` on the UI thread. Check the availability and estimate flags for each metric. Changing the live setting resets the live samples and preserves the recording.

For a [YASL host](../include/wui_tk/host_yasl.h), call `wui_tk_yasl_host_set_observer(host, wui_tk_session_observer(session))`. It follows the windows on that host. Pass `NULL` to detach or destroy the host before freeing the session. The observer occupies the host's single telemetry slot. Use the returned observer directly so that the host recognizes the timing callbacks.

| Operation | Contract |
|---|---|
| Create | The session belongs to one UI thread. An inactive session has no event buffer. |
| Start | The capacity counts events. Zero selects 65,536 entries, or 4 MiB on 64-bit systems. The maximum is 1,048,576 entries. A successful start replaces the previous recording. |
| Inspect | `wui_tk_session_get_stats()` reports retained events, capacity, evictions, elapsed nanoseconds, and recording state. The oldest completed events expire first. |
| Stop | The buffer freezes immediately. Later callbacks, including late display reports, cannot append events. |
| Save | Supply a new UTF-8 path in an existing directory. The writer publishes a completed file and preserves existing files. A failed save leaves the recording available for another attempt. |
| Clear or destroy | Clear releases the buffer. Destroy also releases the session. Detach its observer and allow current callbacks to finish before destroying it. |

A worker can save a stopped recording while the UI collects live timings. Keep the session and path alive until the worker returns. Join the worker before starting another recording, clearing the buffer, or destroying the session.

## Interpret the timeline

Open [`viewer.html`](../tools/session/viewer.html) locally and drop the recording onto it. Standalone toolkit installs include the viewer under `share/wui_tk/session/`. See the [viewer controls](../tools/session/README.md) for playback, filtering, and frame selection. Other trace readers can import the Chrome Trace Event JSON file.

| Event | What it measures |
|---|---|
| Input | One dispatch on the UI thread. The first dispatch that requests a redraw starts the frame's latency sample. Coalesced requests share a frame. A passive motion event carries `No redraw requested`. |
| Frame | Elapsed time for a frame attempt and UI thread CPU time when available. A planned start shows when the host intended to start work. |
| Render | Elapsed time in a renderer entry point, including any blocking inside that call. GPU execution can continue after the call returns. |
| Present | The submission point of an accepted frame. Vulkan uses the call to `vkQueuePresentKHR`. Metal uses the command buffer commit or explicit drawable presentation after encoding. A host without a submission timestamp uses the end of the accepted attempt. |
| Display | Time between submission and the [presentation timestamp](presentation-feedback.md). Estimated presentation times carry `estimated: true`. |
| Marker | When the host scheduled a retry or received presentation feedback. Feedback can arrive much later than the display timestamp. |
| Skip | Why a frame was deferred or canceled, why rendering skipped a step, or why a submission has no usable display sample. A deferred frame can resume with the same ID. Canceling it ends that input sample. |
| Stall | An interval above the refresh threshold during active work or while waiting for requested work. |

Input latency starts at dispatch. It excludes device polling, operating system delivery, and time before the toolkit routes the event. Use both the window and frame numbers to identify an attempt. A scheduled retry gets a new frame number and retains the first input timestamp. A missing or discarded report leaves the screen time unknown. A headless compositor can report its own presentation time without a physical display.

The recorder flags input dispatch, redraw waits after dispatch, frame work, UI tasks, and timer lateness over one refresh interval. A measured display wait must exceed two intervals because a queued frame can span a refresh and scanout. The fallback interval is 16.67 ms. Durations can overlap. A late timer can be a consequence of a slow callback, so adding both intervals would count some time twice. A large gap between elapsed and CPU time indicates time off the UI thread's CPU, which can include scheduling delays, locks, or blocking calls.

## Instrument a custom loop

The application runner times posted work and timers. The YASL host times application service callbacks. For an application-owned callback, call `wui_tk_session_task_begin(session, &task)` with a stack-allocated `wui_tk_session_task`. If it returns true, finish with `wui_tk_session_task_end(session, &task, WUI_TK_SESSION_IO_POLL, due_ns)` for an I/O poll or `WUI_TK_SESSION_UI_TASK` for other work. Pass the scheduled deadline on the `wui_tk_time_now_ns()` clock, or zero for unscheduled work. Use the time of the request for a newly armed immediate timer. Only slow work and overdue timers add events.

A custom window host can use [`wui_tk/session_spi.h`](../include/wui_tk/session_spi.h). Maintain one zero-initialized track per window. Attach the host observer, bracket each dispatch, and call `wui_tk_session_note_redraw()` for actual redraw requests, including coalesced requests. Bracket frame attempts with `wui_tk_session_track_begin()` and `wui_tk_session_frame_end()`. Pass the host's acceptance result to the latter. If the host schedules a retry, call `wui_tk_session_frame_retry()` before ending the failed attempt. Report a deferral before a frame starts, or a skipped step during the frame. The renderer records its calls within the active frame automatically. Detach tracks before releasing the observer.

## Read the file programmatically

| Field | Version 1 representation |
|---|---|
| `wui_tk` | Object with `version`, `duration_us`, `capacity`, and `dropped` |
| `traceEvents` | Events in completion order. Sort on `ts` for playback. Eviction can leave a partial frame. |
| `cat`, `name`, `ph` | Category, fixed event label, and phase (`X` for a duration or `i` for an instant) |
| `ts`, `dur` | Time since recording start and optional duration in microseconds, with three decimal places |
| `pid`, `tid` | Synthetic process and track numbers for trace readers. Overlapping events can occupy separate tracks. |
| `args.window`, `args.frame` | Local identifiers when the event belongs to a window or frame |
| `args.*_us` | Optional microsecond fields. `input_us` and `planned_start_us` are relative timestamps. `cpu_us`, `refresh_us`, `input_to_present_us`, and `input_to_screen_us` are intervals. |
| `args.reason`, `args.renderer`, `args.estimated` | Optional reason, renderer, and presentation estimate flag |
