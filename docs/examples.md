# Single-window applications and examples

This guide covers the single-window `wui_tk_app_run()` runner, example executables, and runtime launch overrides.

## Single-window runner

Include `wui_tk/app.h` and link `dependency('wui_tk-app', fallback: ['wui_tk', 'wui_tk_app_dep'])` in Meson or `wui_tk::app` in CMake. The runner links enabled host adapters and opens a window through `wui_tk_app_run()`. Applications that manage their own windows can link the core modules and host adapter directly.

A retained node constructor appends the node to its parent and transfers ownership to that parent. Pass `NULL` for a detached node, then pass the detached root widget in `.root` to transfer ownership to the runner. Call `wui_tk_app_request_quit(NULL)` on the UI thread to quit from a retained callback.

## Example applications

Enable `-Dexamples=true` in Meson or `-DWUI_TK_BUILD_EXAMPLES=ON` in CMake. Meson places the built executables in `build/examples/`.

| Target | Source | Demonstrates |
|---|---|---|
| `wui_tk_example_counter` | [`examples/counter.c`](../examples/counter.c) | Parent-owned widget tree and typed callbacks |
| `wui_tk_example_widgets` | [`examples/widgets_demo.c`](../examples/widgets_demo.c) | Theme switching, radio groups, collapsible sliders, editable single-line and selectable multiline text, and split-pane pointer capture |

The widget gallery replaces the former immediate-mode demo. Its divider, sample tile, and drag pad implement pointer capture in example-local retained widgets. Pass `--cpu` (`build/examples/wui_tk_example_widgets --cpu`) to select CPU rendering unless `WUI_TK_RENDERER` overrides the backend.

## Widget gallery timing

The gallery header displays the previous frame render time from `wui_tk_app_info.render_ms` alongside the elapsed time from frame start to display presentation. Presentation latency displays `n/a` until the host delivers a `wui_tk_host_observer.on_presented` report with a timestamp, and labels estimated timestamps as estimates.

**Status:** As of 2026-12-06, YASL reports CPU and OpenGL frames on Wayland and X11 (with X11 CPU frames, copied X11 OpenGL frames, and Xwayland OpenGL frames marked as estimates), Vulkan reports frames on drivers supporting `VK_EXT_present_timing` (with X11 and Xwayland reports marked as fixed-rate estimates), and Metal reports its frames. [Presentation feedback](presentation-feedback.md) details every report source.

On macOS with Metal, the app runner waits for a drawable on a worker while the UI thread handles input; the frame is built once the drawable is available. Neither gallery timer includes that earlier wait.

## Launch environment variables

The runner reads launch overrides at startup and tries compatible host and renderer combinations. An explicit renderer selection requires that backend to initialize and present on the selected host.

| Variable | Values | Default |
|---|---|---|
| `WUI_TK_SURFACE` | `auto`, `yasl`, `sdl3` | Try YASL, then SDL3, when built |
| `WUI_TK_RENDERER` | `auto`, `cpu`, `vulkan`, `metal` | Platform GPU backend, then CPU, when built |
| `WUI_TK_PRESENT` | `sync`, `immediate` | `sync` (vsync-paced) |

Unimplemented renderer names (`opengl`, `d3d12`, and `dx12`) return `WUI_TK_ERR_UNSUPPORTED`. Setting `WUI_TK_PRESENT=immediate` allows tearing on Vulkan and disables display sync on Metal.
