# YASL

YASL provides desktop windows, input, and events for application-owned rendering.

| Item | Value |
|---|---|
| Version | 0.2.0 |
| Meson requirement | `>=1.6.0` |

## Public headers

| Header | Contents |
|---|---|
| `include/yasl/yasl.h` | Windows, surfaces, popups, events, loop, CPU rendering, GL calls, native handles, monitors, and appearance queries |
| `include/yasl/keycodes.h` | Physical keys by position on a US keyboard regardless of layout, in `enum yasl_key` |
| `include/yasl/vulkan.h` | Vulkan window surfaces for applications that own devices and swapchains |

Meson installs `yasl.h` and `keycodes.h` when the `install` option is enabled and installs `vulkan.h` only when the `vulkan` dependency is found at configure time.

### Surface types

| Type | Drawing route |
|---|---|
| `YASL_SURFACE_CPU` | Software surface drawn with `yasl_cpu_acquire()` and `yasl_cpu_commit()` |
| `YASL_SURFACE_GL` | OpenGL through EGL on Linux |
| `YASL_SURFACE_NATIVE` | Vulkan, Metal, or the native handles |

## Moving and resizing a client-decorated window

Set `yasl_surface_options.undecorated` to request a window without a system frame. Check `YASL_STATE_CSD` in `yasl_surface_get_info(surface).state` before drawing controls. On Wayland and X11, call `yasl_surface_begin_move_resize(surface, edges)` synchronously while processing the primary pointer press on a top-level window. The window system performs the interaction. Do not defer the request to a timer or the next frame.

| `edges` | Operation |
|---|---|
| `0` | Move the window |
| One `YASL_EDGE_*` bit | Resize from that edge |
| Two adjacent edge bits, such as `YASL_EDGE_BOTTOM \| YASL_EDGE_RIGHT` | Resize from the corner |

The call returns zero on success. Invalid edges and popups produce `-EINVAL`. A missing active press can produce `-ESTALE`. An unsupported backend or window manager returns `-ENOTSUP`. On macOS, use the title bar overlay and native controls instead.

## Platforms and backends

Meson configuration supports Linux and macOS.

| Backend | Directory | Availability |
|---|---|---|
| `YASL_BACKEND_WAYLAND` | `src/platform/wayland/` | Linux, when the Wayland dependencies are found |
| `YASL_BACKEND_X11` | `src/platform/x11/` | Linux, when the X11 dependencies are found |
| `YASL_BACKEND_COCOA` | `src/platform/cocoa/` | macOS |
| `YASL_BACKEND_AUTO` | — | Default in `struct yasl_options` |

| Directory | Included when |
|---|---|
| `src/platform/posix/` | Linux or macOS |
| `src/platform/freedesktop/` | Linux |
| `src/platform/linux/` | Linux |

Meson configuration requires at least one available window backend and, on macOS, a deployment target of macOS 14 or newer.

## Build

Configure and compile with Meson:

```
meson setup build --backend=ninja --buildtype=debug
meson compile -C build
```

Project options from `meson.options`:

| Name | Default | Description |
|---|---|---|
| `wayland` | `auto` | Build the Wayland backend |
| `tests` | `true` | Build and register tests |
| `examples` | `true` | Build example applications |
| `benchmarks` | `false` | Build and register benchmarks |
| `x11` | `auto` | Build the X11 backend |
| `dbus` | `auto` | Use the D-Bus session bus on Linux for the XDG Settings portal (appearance, double-click interval) |
| `integration_tests` | `false` | Test windows with Linux display servers or the native macOS display |
| `x11_tablet_tests` | `false` | Test native pressure drawing with Xorg dummy and inputtest drivers (no tablet hardware required) |
| `install` | `true` | Install the library, the headers, and the pkg-config file |
| `cocoa_picker_test` | `false` | Run the native accent picker integration test in a macOS desktop session with a Turkish Q keyboard layout |

### Build dependencies

| Area | Meson lookups |
|---|---|
| Linux Wayland backend (all required) | `wayland-client`, `wayland-cursor`, `xkbcommon`, `wayland-scanner` |
| Linux X11 backend (all required) | `x11`, `xi`, `xkbcommon`, `xext`, `presentproto` |
| Linux X11 RandR (optional) | `xrandr` |
| Linux EGL (optional) | `egl` |
| Linux Wayland EGL (with Wayland and EGL) | `wayland-egl` |
| Linux D-Bus | `dbus-1` |
| Linux and macOS Vulkan headers (optional) | `vulkan` |
| Linux system libraries (optional) | `m`, `rt`, `dl` |
| macOS frameworks | `AppKit`, `Carbon`, `IOSurface`, `Metal`, `QuartzCore` |

## Tests

Run the registered tests with Meson:

```
meson test -C build --print-errorlogs
```

| Executable | Meson test name |
|---|---|
| `yasl-static-api-test` | `static-api` |
| `yasl-shared-api-test` | `shared-api` |

## Examples

| Executable | Source |
|---|---|
| `yasl-hello` | `examples/hello.c` |
| `yasl-example` | `examples/simple_window.c` |
| `yasl-tablet` | `examples/tablet.c` |
| `yasl-notepad` | `examples/notepad.c` |
| `yasl-game` | `examples/game.c` with GL surfaces available for every built backend |

## License

The MIT License text is in `LICENSE`.
