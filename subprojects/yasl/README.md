# YASL

YASL provides desktop windows, input, and an event loop for application-owned rendering on Linux (Wayland and X11) and macOS (Cocoa).

## Build and test

```sh
meson setup build --backend=ninja --buildtype=debug
meson compile -C build
meson test -C build --print-errorlogs
```

## Documentation

See the [documentation index](docs/README.md) for the [public API and windowing model](docs/api.md) and [build options, dependencies, and examples](docs/build.md).

## License

[MIT](LICENSE)
