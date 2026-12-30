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

See the [documentation index](docs/README.md) for [architecture](docs/architecture.md), [build options](docs/build.md), [integration and bindings](docs/integration.md), [examples](docs/examples.md), the [UI library](docs/ui-library-state.md), the [screen guide](docs/ui-screen-guide.md), the [font API](docs/font-api.md), and [presentation feedback](docs/presentation-feedback.md).

## License

[MIT](LICENSE). See [third-party notices](LICENSES/NOTICE.md).
