# wui_tk

`wui_tk` is a zero-initialized C17 GPU and CPU user interface toolkit with a strict C ABI, an optional C++20 header facade, and bindings for Rust and Zig consumers.

**Breaking change:** Custom widget callbacks default to widget-local logical pixels, and `wui_tk_widget_set_fixed_size()` interprets its `wui_tk_vec2i` size as logical pixels. [Migrate existing widgets](docs/ui-library-state.md#migrate-device-pixel-widgets) or [build a custom widget](docs/ui-screen-guide.md#custom-widgets-in-a-view).

## Build and test

```sh
meson setup build-meson -Dtests=true
meson compile -C build-meson
meson test -C build-meson --print-errorlogs
```

## Documentation

| Guide | Contents |
|---|---|
| [Architecture](docs/architecture.md) | Module dependencies, lifetime guarantees, scene tracking, and dynamic runtime libraries |
| [Build and verification](docs/build.md) | Meson and CMake options, renderer selection, and test commands |
| [Integration and bindings](docs/integration.md) | Meson wrap, CMake FetchContent and packages, and C17, C++20, Zig, and Rust examples |
| [Single-window applications and examples](docs/examples.md) | `wui_tk_app_run()`, example targets, and launch variables |
| [UI library](docs/ui-library-state.md) | Widgets, actions, layout, scrolling, CSS properties, and ownership |
| [Build a window screen](docs/ui-screen-guide.md) | Screen creation, mounting, SVG buttons, client-side decorations, custom widgets, and debugging |
| [Font API](docs/font-api.md) | Glyph ownership, caches, shaping, and thread rules |
| [Recording a timing session](docs/session-recording.md) | Capture, save, and replay input, frame, rendering, stall, and presentation timings |
| [Presentation feedback](docs/presentation-feedback.md) | Presentation timestamps, report sources, frame pacing, and D3D12 plug-in point |
| [YASL](subprojects/yasl/README.md) | Vendored native windowing library and platform backends |

## License

[MIT](LICENSE). Third-party notices: [LICENSES/NOTICE.md](LICENSES/NOTICE.md).
