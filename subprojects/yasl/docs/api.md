# API and platform backends

This guide covers YASL public headers, rendering surface types, client-side window move and resize rules, and platform backends.

## Public headers

| Header | Contents |
|---|---|
| `include/yasl/yasl.h` | Windows, surfaces, popups, events, loop, CPU rendering, GL calls, native handles, monitors, and appearance queries |
| `include/yasl/keycodes.h` | Physical US keyboard positions independent of layout (`enum yasl_key`) |
| `include/yasl/vulkan.h` | Vulkan window surfaces for applications managing their own devices and swapchains |

Meson installs `yasl.h` and `keycodes.h` when `install` is enabled, and installs `vulkan.h` only when the `vulkan` dependency is found at configure time.

## Surface types

| Type | Drawing route |
|---|---|
| `YASL_SURFACE_CPU` | Software surface drawn with `yasl_cpu_acquire()` and `yasl_cpu_commit()` |
| `YASL_SURFACE_GL` | OpenGL through EGL on Linux |
| `YASL_SURFACE_NATIVE` | Vulkan, Metal, or native platform handles |

## Client-decorated move and resize

Set `yasl_surface_options.undecorated` to request a window without a system frame, and check `YASL_STATE_CSD` in `yasl_surface_get_info(surface).state` before drawing custom window controls. On Wayland and X11, call `yasl_surface_begin_move_resize(surface, edges)` synchronously while processing the primary pointer press on a top-level window so the window system drives the interaction; do not defer the request to a timer or a later frame. On macOS, use the title bar overlay and native window controls instead.

| `edges` | Operation |
|---|---|
| `0` | Move the window |
| One `YASL_EDGE_*` bit | Resize from that edge |
| Two adjacent edge bits (for example `YASL_EDGE_BOTTOM \| YASL_EDGE_RIGHT`) | Resize from the corner |

`yasl_surface_begin_move_resize()` returns `0` on success, `-EINVAL` for invalid edges or popups, `-ESTALE` when no active press is available, and `-ENOTSUP` for an unsupported backend or window manager.

## Platforms and backends

Meson configuration supports Linux and macOS, requires at least one available window backend, and sets a minimum macOS deployment target of macOS 14.

| Backend | Directory | Availability |
|---|---|---|
| `YASL_BACKEND_WAYLAND` | `src/platform/wayland/` | Linux with Wayland dependencies |
| `YASL_BACKEND_X11` | `src/platform/x11/` | Linux with X11 dependencies |
| `YASL_BACKEND_COCOA` | `src/platform/cocoa/` | macOS |
| `YASL_BACKEND_AUTO` | — | Default in `struct yasl_options` |

| Shared platform directory | Included on |
|---|---|
| `src/platform/posix/` | Linux and macOS |
| `src/platform/freedesktop/` | Linux |
| `src/platform/linux/` | Linux |
