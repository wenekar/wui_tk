"""Exercise the standalone viewer in an offline browser tab with Playwright."""

import json
import os
import unittest
from pathlib import Path

from playwright.sync_api import expect, sync_playwright

VIEWER = Path(__file__).with_name("viewer.html").resolve().as_uri()


def event(category, name, start, duration=None, **args):
    record = {"cat": category, "name": name, "ts": start, "ph": "i", "pid": 1, "tid": 1, "args": args}
    if duration is not None:
        record.update(ph="X", dur=duration)
    return record


def recording(events, **metadata):
    header = {"version": 1, "duration_us": 2_000_000, "capacity": 65536, "dropped": 0}
    header.update(metadata)
    return json.dumps({"wui_tk": header, "traceEvents": events}).encode()


def example():
    frame = {"window": 1, "frame": 2}
    return recording([
        {"ph": "M", "name": "thread_name"},
        event("present", "Submit", 150, input_us=0, input_to_present_us=150, **frame),
        event("display", "Presented", 150, 50, input_to_screen_us=200, estimated=False, **frame),
        event("input", "Pointer press", 0, 8.123, **frame),
        event("frame", "Frame", 20, 80, **frame),
        event("render", "Render scene", 42, 52, renderer="Vulkan", **frame),
        event("skip", "Render skipped", 300, reason="No damage", window=2, frame=2),
        event("input", "Pointer motion", 500, 0, reason="No redraw requested", window=1),
        event("stall", "Late dispatch", 500_000, 81_000, window=1),
        event("marker", "Mark", 800_000),
        event("display", "Presented", 1_000_000, 70, window=1, frame=3,
              input_to_screen_us=2400, estimated=True),
    ], dropped=3)


class ViewerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        playwright = sync_playwright().start()
        cls.addClassCleanup(playwright.stop)
        engine = os.environ.get("PLAYWRIGHT_BROWSER", "chromium")
        cls.browser = playwright[engine].launch()
        cls.addClassCleanup(cls.browser.close)

    def setUp(self):
        page = self.browser.new_page(offline=True, device_scale_factor=2)
        self.addCleanup(page.close)
        self.page = page
        self.errors = []
        page.on("pageerror", lambda error: self.errors.append(str(error)))
        page.on("request", lambda request: self.errors.append(request.url) if request.url != VIEWER else None)
        page.goto(VIEWER)

    def tearDown(self):
        self.assertEqual(self.errors, [])

    def load(self, data, name="session.json", *, drop=False, chooser=False):
        page = self.page
        file = {"name": name, "mimeType": "application/json", "buffer": data}
        if drop:
            page.evaluate("""([text, name]) => {
              const dataTransfer = new DataTransfer();
              dataTransfer.items.add(new File([text], name, {type: 'application/json'}));
              document.dispatchEvent(new DragEvent('drop', {dataTransfer}));
            }""", [data.decode(), name])
        elif chooser:
            with page.expect_file_chooser() as dialog:
                page.locator("#open").click()
            dialog.value.set_files(file)
        else:
            page.locator("#file").set_input_files(file)
        page.wait_for_function("""() => {
          const notice = document.querySelector('#notice');
          return notice.hidden || notice.getAttribute('role') === 'alert';
        }""")

    def test_out_of_order_events_window_identity_and_latency(self):
        self.load(example(), chooser=True)
        page = self.page
        expect(page.locator("#summary")).to_contain_text("10 events")
        expect(page.locator("#warning")).to_contain_text("dropped 3")
        expect(page.locator("#details")).to_contain_text("8.123 µs")
        expect(page.locator("#related button")).to_have_count(5)
        expect(page.locator("#related button").first).to_contain_text("Pointer press")
        expect(page.locator("#related button").last).to_contain_text("Presented")
        expect(page.locator("#latency")).to_contain_text("Input → screen (1)")
        expect(page.locator("#latency")).to_contain_text("Estimated input → screen (1)")
        expect(page.locator("#costs")).to_contain_text("Frame elapsed (1)")
        expect(page.locator("#costs")).not_to_contain_text("UI thread CPU")
        page.get_by_role("button", name="Max 200 µs", exact=True).click()
        expect(page.locator("#identity")).to_have_text("Window 1 · Frame #2")
        expect(page.locator("#details")).to_contain_text("Presented")
        expect(page.locator("#details")).to_contain_text("Measured")
        page.locator("#focus").click()
        expect(page.locator("#scope")).to_contain_text("250 µs visible")
        page.locator("#related button").nth(3).click()
        expect(page.locator("#details")).to_contain_text("150 µs")
        expect(page.locator("#details dd")).to_contain_text(["0 µs"])
        page.locator("#longest").click()
        expect(page.locator("#details")).to_contain_text("Late dispatch")
        expect(page.locator("#seek")).to_have_value("500000")
        page.locator("#category").select_option("skip")
        expect(page.locator("#rows tr")).to_have_count(1)
        page.locator("#rows button").click()
        expect(page.locator("#details")).to_contain_text("No damage")
        expect(page.locator("#identity")).to_have_text("Window 2 · Frame #2")
        expect(page.locator("#related")).to_be_hidden()
        page.get_by_role("button", name="Max 2.4 ms", exact=True).click()
        expect(page.locator("#details")).to_contain_text("Estimated")
        page.locator("#labels button", has_text="Input").click()
        page.locator("#query").fill("REDRAW")
        expect(page.locator("#rows tr")).to_have_count(1)
        page.locator("#rows button").click()
        expect(page.locator("#details")).to_contain_text("No redraw requested")
        expect(page.locator("#identity")).to_have_text("Window 1")

    def test_transport_pan_zoom_and_hover(self):
        self.load(example(), drop=True)
        page = self.page
        box = page.locator("#timeline").bounding_box()
        x = box["x"] + box["width"] * .26
        y = box["y"] + box["height"] * 7.5 / 9
        page.mouse.move(x, y)
        expect(page.locator("#tip")).to_contain_text("Late dispatch")
        page.mouse.click(x, y)
        expect(page.locator("#details")).to_contain_text("Late dispatch")
        page.keyboard.press("ArrowRight")
        expect(page.locator("#details")).to_contain_text("Mark")
        page.keyboard.press("ArrowLeft")
        page.locator("#in").click()
        expect(page.locator("#scope")).to_contain_text("1 s visible")
        old = page.locator("#scope").text_content()
        page.mouse.move(x, y)
        page.mouse.down()
        page.mouse.move(x - 60, y, steps=3)
        page.mouse.up()
        self.assertNotEqual(page.locator("#scope").text_content(), old)
        page.locator("#fit").click()
        expect(page.locator("#scope")).to_contain_text("2 s visible")
        page.locator("#seek").press("Home")
        expect(page.locator("#seek")).to_have_value("0")
        page.locator("#rate").select_option("0.1")
        page.get_by_role("button", name="Play", exact=True).click()
        page.wait_for_function("() => +document.querySelector('#seek').value > 0")
        page.get_by_role("button", name="Pause").click()
        self.assertGreater(float(page.locator("#seek").input_value()), 0)
        page.locator("#rate").select_option("10")
        page.get_by_role("button", name="Play", exact=True).click()
        expect(page.locator("#seek")).to_have_value("2000000")
        expect(page.locator("#play")).to_have_attribute("aria-label", "Play")
        expect(page.locator("#details")).to_contain_text("Presented")

    def test_present_without_feedback_and_zero_latency(self):
        events = [event("present", "Submitted without feedback", 1_000_000 + i, 0,
                        input_to_present_us=i, window=1, frame=i + 1) for i in range(20)]
        self.load(recording(events))
        page = self.page
        expect(page.locator("#latency")).to_contain_text("Input → present (20)")
        expect(page.locator("#latency")).to_contain_text("No input-to-screen samples")
        expect(page.locator("#latency")).to_contain_text("P50 9 µs")
        page.get_by_role("button", name="P95 18 µs", exact=True).click()
        expect(page.locator("#identity")).to_have_text("Window 1 · Frame #19")
        expect(page.locator("#seek")).to_have_value("1000018")
        expect(page.locator("#readout")).to_contain_text("1.000018 s")

    def test_frame_search_and_timing_context(self):
        frame = {"window": 1, "frame": 10}
        self.load(recording([
            event("frame", "Frame", 0, 1, window=1, frame=1),
            event("skip", "Frame deferred", 100.001, reason="Waiting for compositor", **frame),
            event("frame", "Frame", 1_000_000, 900.333, cpu_us=25.123,
                  planned_start_us=999_000.789, refresh_us=16666.667, **frame),
            event("render", "Render grid", 1_000_030, 70, renderer="CPU", reason="No damage", **frame),
            event("frame", "Frame", 1_000_050, 10, cpu_us=0, window=2, frame=10,
                  planned_start_us=1_000_050.125),
            event("frame", "Frame", 1_000_150, 20, window=1, frame=101),
        ]))
        page = self.page
        page.locator("#query").fill("#10")
        expect(page.locator("#rows tr")).to_have_count(4)
        page.locator("#rows button").nth(1).click()
        expect(page.locator("#identity")).to_have_text("Window 1 · Frame #10")
        fields = dict(zip(page.locator("#details dt").all_inner_texts(),
                          page.locator("#details dd").all_inner_texts()))
        self.assertEqual(fields["Start"], "1000000 µs")
        self.assertEqual(fields["Planned start"], "999000.789 µs")
        self.assertEqual(fields["Start vs. plan"], "999.211 µs late")
        self.assertEqual(fields["UI thread CPU time"], "25.123 µs")
        self.assertEqual(fields["Refresh interval"], "16666.667 µs")
        expect(page.locator("#related button").first).to_contain_text("Waiting for compositor")
        expect(page.locator("#related button").last).to_contain_text("CPU · No damage")
        page.locator("#rows button").last.click()
        expect(page.locator("#details")).to_contain_text("0.125 µs early")
        page.locator("#query").fill("cpu")
        expect(page.locator("#rows tr")).to_have_count(1)

    def test_elapsed_frame_percentiles_without_cpu_samples(self):
        frames = [event("frame", "Frame", 100 * i, 19 - i, window=1, frame=i + 1)
                  for i in reversed(range(20))]
        self.load(recording(frames + [
            event("input", "Key press", 0, 500, cpu_us=2, window=1),
            event("frame", "Instant", 10, window=1, frame=21),
            event("frame", "Invalid", 30, -1, window=1, frame=22),
        ]))
        page = self.page
        expect(page.locator("#costs")).to_contain_text("Frame elapsed (20)")
        expect(page.locator("#costs")).not_to_contain_text("UI thread CPU")
        for label, frame in [("P50 9 µs", 11), ("P95 18 µs", 2), ("Max 19 µs", 1)]:
            page.get_by_role("button", name=label, exact=True).click()
            expect(page.locator("#identity")).to_have_text(f"Window 1 · Frame #{frame}")
        page.locator("#category").select_option("frame")
        expect(page.locator("#rows tr:first-child td:nth-child(3)")).to_have_text("#1")
        self.load(recording([event("input", "Pointer move", 0, 3, cpu_us=2)]))
        expect(page.locator("#costs")).to_be_hidden()

    def test_frame_percentiles_use_matching_samples(self):
        self.load(recording([
            event("frame", "Frame", 0, 500, cpu_us=0, window=1, frame=1),
            event("frame", "Frame", 1_000, 80, cpu_us=60, window=1, frame=2),
            event("frame", "Frame", 2_000, 100, cpu_us=30, window=1, frame=3),
            event("frame", "Frame", 3_000, 1_000, window=1, frame=4),
            event("present", "Submit", 3_050, window=1, frame=4, input_to_present_us=75),
        ]))
        page = self.page
        expect(page.locator("#costs")).to_contain_text("UI thread CPU (3)")
        expect(page.locator("#costs")).to_contain_text("Frame elapsed (3)")
        for label, frame in [("P50 30 µs", 3), ("P95 60 µs", 2), ("Max 60 µs", 2),
                             ("P50 100 µs", 3), ("P95 500 µs", 1), ("Max 500 µs", 1)]:
            page.get_by_role("button", name=label, exact=True).click()
            expect(page.locator("#identity")).to_have_text(f"Window 1 · Frame #{frame}")
        for width in [1280, 900, 360]:
            page.set_viewport_size({"width": width, "height": 800})
            self.assertTrue(page.evaluate("document.documentElement.scrollWidth <= innerWidth"))
        self.load(recording([]))
        expect(page.locator("#costs")).to_be_hidden()

    def test_invalid_and_untrusted_files(self):
        attack = '<img src=x onerror="window.executed=true">'
        self.load(recording([
            event("render", attack, 0, 0, reason=attack, **{attack: attack, "__proto__": "value"}),
            event("display", "Presented", 1, -1),
            event("input", "Bad argument", 1, 0, frame=[1]),
            event("marker", "Excess fields", 1, **{str(i): i for i in range(65)}),
            event("marker", "Excess text", 1, reason="a" * 4097),
            event("unknown", "Unsupported", 1),
            {"ph": "B"},
        ]), "untrusted.json", drop=True)
        page = self.page
        expect(page.locator("#warning")).to_contain_text("invalid events (4)")
        expect(page.locator("#warning")).to_contain_text("unsupported categories or phases (2)")
        expect(page.locator("#details h2")).to_have_text(attack)
        expect(page.locator("img")).to_have_count(0)
        self.assertFalse(page.evaluate("Boolean(window.executed)"))
        expect(page.locator("#latency")).to_contain_text("No input-to-screen samples")
        for data, message in [
            (b'{"wui_tk":', "Invalid JSON"),
            (b'{"traceEvents":[]}', "Choose a wui_tk"),
            (recording([], version=2), "Unsupported"),
            (recording([], duration_us=-1), "Invalid recording"),
        ]:
            self.load(data)
            expect(page.locator("#notice")).to_contain_text(message)
            expect(page.locator("#name")).to_have_text("untrusted.json")
            expect(page.locator("#details h2")).to_have_text(attack)
        self.load(recording([], duration_us=0))
        expect(page.locator("#notice")).to_be_hidden()
        expect(page.locator("#play")).to_be_disabled()
        expect(page.locator("#details")).to_have_text("No events to inspect.")

    def test_highlight_tracks_the_plot_during_resize(self):
        self.load(recording([event("stall", "Redraw wait", 200_000, 1_600_000)]))
        page = self.page
        page.locator("#focus").click()
        page.evaluate("""() => {
          window.addEventListener('resize', () => {
            const plot = document.getElementById('timeline').getBoundingClientRect();
            const mark = document.getElementById('highlight').getBoundingClientRect();
            window.selectionFits = mark.left >= plot.left && mark.right <= plot.right;
          }, {once: true});
        }""")
        page.set_viewport_size({"width": 375, "height": 800})
        page.wait_for_function("() => 'selectionFits' in window")
        self.assertTrue(page.evaluate("selectionFits"))

    def test_overlapping_display_and_stall_intervals(self):
        page = self.page
        self.load(recording([
            event("display", "Presented", 10_000, 400_000, window=1, frame=1),
            event("display", "Presented", 20_000, 500_000, window=1, frame=2),
            event("stall", "Input dispatch", 100_000, 350_000),
            event("stall", "Timer overdue", 200_000, 280_000),
            event("stall", "I/O poll", 480_000, 80_000),
            event("marker", "Feedback received", 800_000),
        ], duration_us=1_000_000))
        expect(page.locator("#labels button")).to_have_count(3)
        expect(page.locator("#category option")).to_have_count(4)
        box = page.locator("#timeline").bounding_box()
        height = page.locator("#labels button", has_text="Marker").bounding_box()["height"]
        self.assertAlmostEqual(box["height"], 6 * height, delta=1)
        for row, label, frame in [(1, "Presented", 1), (2, "Presented", 2),
                                  (3, "Input dispatch", 0), (4, "Timer overdue", 0)]:
            x, y = box["x"] + box["width"] * .3, box["y"] + height * (row + .5)
            page.mouse.click(x, y)
            expect(page.locator("#details h2")).to_have_text(label)
            if frame:
                expect(page.locator("#identity")).to_contain_text(f"Frame #{frame}")
            mark = page.locator("#highlight").bounding_box()
            self.assertLess(mark["y"], y)
            self.assertGreater(mark["y"] + mark["height"], y)
        page.locator("#labels button", has_text="Stall").click()
        expect(page.locator("#rows tr")).to_have_count(3)
        page.locator("#rows button").last.click()
        expect(page.locator("#details h2")).to_have_text("I/O poll")
        self.assertLess(page.locator("#highlight").bounding_box()["y"], box["y"] + height * 4)

    def test_adjacent_stalls_at_fractional_microseconds(self):
        page = self.page
        page.evaluate("""() => {
          const ctx = document.querySelector('#timeline').getContext('2d');
          const draw = ctx.fillText.bind(ctx);
          window.labelsDrawn = [];
          ctx.fillText = (label, ...args) => {
            window.labelsDrawn.push(label);
            draw(label, ...args);
          };
        }""")
        self.load(recording([
            event("stall", "Input dispatch", 870731.057, 53091.633),
            event("stall", "Redraw wait", 923822.690, 61119.886),
        ], duration_us=1_000_000))
        page.locator("#rows button").first.click()
        page.keyboard.press("f")
        page.wait_for_function("() => labelsDrawn.some(text => text.startsWith('Input dispatch'))")
        height = page.locator("#labels button").bounding_box()["height"]
        self.assertAlmostEqual(page.locator("#timeline").bounding_box()["height"], 2 * height, delta=1)

    def test_dense_stalls_keep_the_list_accessible(self):
        page = self.page
        self.load(recording([
            event("stall", f"Timer {i}", i, 20_000) for i in range(1000)
        ] + [event("marker", "Finished", 100_000)]))
        height = page.locator("#labels button", has_text="Marker").bounding_box()["height"]
        self.assertAlmostEqual(page.locator("#timeline").bounding_box()["height"], 6 * height, delta=1)
        page.locator("#query").fill("Timer 905")
        page.locator("#rows button").click()
        expect(page.locator("#details h2")).to_have_text("Timer 905")

    def test_rewind_before_first_retained_event(self):
        page = self.page
        self.load(recording([event("input", "Pointer move", 10_000 + i, 1)
                             for i in range(32)], dropped=12))
        page.locator("#seek").press("End")
        expect(page.locator("#count")).to_have_text("17–32 of 32")
        page.locator("#seek").press("Home")
        expect(page.locator("#count")).to_have_text("1–16 of 32")
        expect(page.locator("#details")).to_have_text("Choose an event to see its details.")
        page.locator("#next").click()
        expect(page.locator("#details")).to_contain_text("10000 µs")

    def test_pagination_and_narrow_layout(self):
        page = self.page
        page.set_viewport_size({"width": 360, "height": 800})
        self.load(recording([event("render", "Render scene", i, 1, window=1, frame=1) for i in range(32)]))
        expect(page.locator("#rows tr")).to_have_count(16)
        page.locator("#more").click()
        expect(page.locator("#count")).to_have_text("17–32 of 32")
        page.locator("#rows button").last.click()
        expect(page.locator("#details")).to_contain_text("31 µs")
        expect(page.locator("#related button").last).to_have_text("Previous frame events")
        expect(page.locator("#next")).to_be_disabled()
        self.assertTrue(page.evaluate("document.documentElement.scrollWidth <= innerWidth"))


if __name__ == "__main__":
    unittest.main()
