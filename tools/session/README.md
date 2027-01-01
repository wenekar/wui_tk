# wui_tk session viewer

Open [viewer.html](viewer.html) in a browser with JavaScript enabled. Choose a JSON file saved by [`wui_tk_session_save()`](../../include/wui_tk/session.h), or drop the file onto the page. The viewer runs offline in a single HTML file. You can send someone the viewer and a recording without installing the application or running a server.

Playback moves a cursor through recorded timing events, including idle gaps. The recording contains no screen images or input text. The viewer keeps the recording in memory until you open another file or close the tab.

See [Recording a timing session](../../docs/session-recording.md) for a C example, stall thresholds, and the file format.

## Inspect a frame

Click a percentile or “Longest stall” to select the corresponding event. Press `F` to zoom to the events with the same window and frame IDs. In the inspector, select a render call or a presentation report to see exact times in microseconds. The Display and Stall lanes each show up to four rows of overlapping events. Use the event list to select any event covered by another. A late timer can overlap the callback that delayed it, so adding both durations would count part of the delay twice.

| Action | Control |
|---|---|
| Play or pause | Play button or `Space` outside a control |
| Step through events in start-time order | Previous and next buttons or left and right arrow keys |
| Seek | Drag the slider or click the timeline |
| Zoom in or out | `+` and `-`, or `Ctrl` + mouse wheel over the timeline |
| Pan | Drag the timeline horizontally |
| Zoom to a frame or an individual event | Inspector zoom button or `F` |
| Show the full recording | “Fit” or `0` |
| Filter the event list | Select a lane label or category, or search event names, renderers, and reasons |
| Find a frame ID across windows | Enter the ID with a leading `#`, such as `#10` |

## Interpret the timing

“Input → present” measures the time from dispatch of the first input that requested a redraw until submission. “Input → screen” uses [presentation feedback](../../docs/presentation-feedback.md) for that frame. The viewer lists estimates separately. A frame can have a submission time without a display sample.

“Planned start” and “Start” are timestamps relative to the beginning of the recording. “Duration” includes time spent waiting. “UI thread CPU time” measures the processor time that the UI thread spent on the frame.

When the recording has frame CPU samples, “UI thread CPU” and “Frame elapsed” rank the same frames independently, so the P95 buttons can select different frames. Without frame CPU samples, “Frame elapsed” covers all retained frames with a recorded duration.

The summary uses all retained samples, including those outside the visible interval. P50 and P95 select the first sample at or above the 50th and 95th percentile ranks. “Max” selects the largest sample. A long gap between inputs alone does not indicate a stall. Check the stall events and the refresh interval in the inspector. Search for “No redraw requested” to identify inputs that did not start a latency sample.

The viewer reads version 1 recordings up to 512 MiB and 1,048,576 events. A drop count means that the recorder evicted older events. The viewer reports invalid or unsupported events separately and keeps the previous recording open if a new file fails to load.

## Browser tests

The tests use Python and Playwright with Chromium. Run `python3 tools/session/test_viewer.py` from the repository root. Set `PLAYWRIGHT_BROWSER=firefox` to run the same tests with Playwright’s Firefox build.
