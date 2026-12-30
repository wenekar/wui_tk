# YASL

YASL (`0.2.0`) is a C windowing library providing desktop windows, input, and an event loop for application-owned rendering on Linux (Wayland and X11) and macOS (Cocoa).

## Build and test

```sh
meson setup build --backend=ninja --buildtype=debug
meson compile -C build
meson test -C build --print-errorlogs
```

## Documentation

| Guide | Contents |
|---|---|
| [API and platform backends](docs/api.md) | Public headers, surface types, client-side move and resize, and platform backends |
| [Build, tests, and examples](docs/build.md) | Meson options, platform dependencies, test targets, and example programs |

## License

[MIT](LICENSE)
