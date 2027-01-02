# Build, tests, and examples

Building YASL (`0.2.0`) requires Meson 1.6.0 or later.

## Configure and compile

```sh
meson setup build --backend=ninja --buildtype=debug
meson compile -C build
meson test -C build --print-errorlogs
```

## Meson options

| Option | Default | Effect |
|---|---|---|
| `wayland` | `auto` | Wayland backend |
| `x11` | `auto` | X11 backend |
| `dbus` | `auto` | Linux D-Bus session bus for the XDG Settings portal (appearance and double-click interval) |
| `tests` | `true` | Unit tests |
| `examples` | `true` | Example applications |
| `benchmarks` | `false` | Benchmarks |
| `integration_tests` | `false` | Display-server window tests on Linux or native macOS |
| `x11_tablet_tests` | `false` | Pressure drawing tests using Xorg dummy and inputtest drivers (without tablet hardware) |
| `cocoa_picker_test` | `false` | Native macOS desktop session accent picker integration test with a Turkish Q keyboard layout |
| `install` | `true` | Library, header, and pkg-config installation |

The examples and the Linux and macOS test suites use both the static and shared libraries. Linux integration tests build the hello, tablet, and notepad examples even when `examples` is off. To build only one library, disable tests and examples with `-Dtests=false -Dexamples=false` and set `-Ddefault_library=static` or `-Ddefault_library=shared`.

## Build dependencies

| Area | Meson lookups |
|---|---|
| Linux Wayland backend (required) | `wayland-client`, `wayland-cursor`, `xkbcommon`, `wayland-scanner` |
| Linux X11 backend (required) | `x11`, `xi`, `xkbcommon`, `xext`, `presentproto` |
| Linux X11 RandR (optional) | `xrandr` |
| Linux EGL (optional) | `egl` |
| Linux Wayland EGL (Wayland with EGL) | `wayland-egl` |
| Linux D-Bus | `dbus-1` |
| Vulkan headers (optional, Linux and macOS) | `vulkan` |
| Linux system libraries (optional) | `m`, `rt`, `dl` |
| macOS frameworks | `AppKit`, `Carbon`, `IOSurface`, `Metal`, `QuartzCore` |

## Tests and examples

| Executable | Role or Meson test name |
|---|---|
| `yasl-static-api-test` | `static-api` test |
| `yasl-shared-api-test` | `shared-api` test |
| `yasl-hello` | `examples/hello.c` |
| `yasl-example` | `examples/simple_window.c` |
| `yasl-tablet` | `examples/tablet.c` |
| `yasl-notepad` | `examples/notepad.c` |
| `yasl-game` | `examples/game.c` (built when GL surfaces are available for every enabled backend) |
