# wui_tk

`wui_tk` is a zero-initialized C17 GPU/CPU user interface toolkit with a strict C ABI, an optional C++20 header facade, and bindings for Rust and Zig consumers.

**Breaking change:** Custom widget callbacks default to widget-local logical pixels. `wui_tk_widget_set_fixed_size()` interprets its `wui_tk_vec2i` size as logical pixels. [Migrate existing widgets](docs/ui-library-state.md#migrate-device-pixel-widgets) or [build a custom widget](docs/ui-screen-guide.md#custom-widgets-in-a-view).

## Architecture and module dependencies

`tools/dev/dirgraph.py` enforces the module dependency DAG, public header mappings, and cross-module SPI boundaries in Meson and CMake test suites. Core modules (`base`, `scene`, `font`, `render`, `ui`) can include lower-rank core headers only through public headers or vetted `src/<module>/spi/` headers. Public-only modules (`host`, `host/*`, `app`) can include only public headers across module boundaries. Keep native window headers in their host adapter modules.

| Module | Public headers | Depends on | Responsibility |
|---|---|---|---|
| `base` | `version.h`, `types.h`, `str.h`, `color.h`, `geom.h`, `arena.h`, `handle.h`, `damage.h`, `png.h`, `unicode.h`, `platform.h`, `file_dialog.h`, `input.h` | — | Length-delimited slices, sRGB color math, chunked arenas, generational image handles, damage tracking, PNG encoding, UTF-8 and UAX #29 segmentation, built-in RFC 8259 JSON serialization, input queues and keybindings, and native file dialogs |
| `scene` | `palette.h`, `anim.h`, `scene.h` | `base` | Theme palettes, animation easing, analytical Gaussian shadows, retained slices, textured-instance tracking (`WUI_TK_SCENE_FLAG_TEX_COUNT_VALID`), and 64-byte GPU primitive instances |
| `font` | `font.h`, `cell_font.h`, `icons.h` | `scene`, `base` | Per-session (`wui_tk_font_session`) FreeType, HarfBuzz, and Core Text shaping, cell-font metrics and grapheme interning, `5x7` fallback bitmap glyphs, monospace phase caching, `512x512` R8 and lazy RGBA8 glyph atlases, and read-only memory-mapped font files |
| `render` | `gpu.h`, `render.h`, `grid.h` | `font`, `scene`, `base` | Dynamic Vulkan 1.3 and Metal GPU compositors, runtime-dispatched SIMD CPU rasterizers (including direct XRGB output via `wui_tk_renderer_render_xrgb()`), and cell-grid damage planners |
| `ui` | `ui.h`, `css.h`, `look.h`, `view.h`, `custom.h`, `dpi.h`, `widget_text.h`, `widgets.h`, `accessibility.h`, `chrome.h`, `audit.h`, `script.h` | `font`, `scene`, `base` | Retained widget trees and built-in controls, CSS stylesheets, theme catalogs with JSON export, accessibility trees, window chrome layout detection, UI audits, and retained input replay scripts |
| `host` | `host_spi.h` | `ui`, `render`, `font`, `scene`, `base` | Window host adapter operations table (`wui_tk_app_window_ops`), shared frame pacer (`wui_tk_host_common`), and Metal presentation observer bridge |
| `host/sdl3` | `host_sdl3.h` | `host`, `ui`, `render`, `font`, `scene`, `base` | SDL3 retained event translation, wake latches, resize pacing, clipboard, IME, cursor caching, and Vulkan surface creation |
| `host/yasl` | `host_yasl.h`, `host_yasl_inspector.h`, `host_yasl_testing.h` | `host`, `ui`, `render`, `font`, `scene`, `base` | YASL multi-window host, input adapter, AccessKit accessibility provider, UI inspector server, and headless test hooks |
| `app` | `app.h` | Enabled host adapters, `host`, and core toolkit modules | Single-window runner for a retained widget root |

Include `wui_tk/wui_tk.h` for the umbrella C header covering `base`, `scene`, `ui`, and (when present) `font` and `render`. Include `wui_tk/cxx.hpp` for the optional C++20 header facade, which wraps `cxx/base.hpp`, `cxx/scene.hpp`, `cxx/render.hpp`, `cxx/ui.hpp`, and (when `host_sdl3` is enabled) `cxx/sdl3.hpp`.

## Memory, handle, and GPU lifetime guarantees

1. **Zero-is-initialization (ZII):** Zero-initialized structs (`{0}` or `memset(..., 0, ...)`) represent valid empty, identity, or default states across every public descriptor, handle, transform (`wui_tk_xform`), slice (`wui_tk_str`, `wui_tk_bytes`), arena (`wui_tk_arena`), and scene (`wui_tk_scene`).
2. **Explicit-length slices:** `wui_tk_str` and `wui_tk_bytes` encode length in `.len`. Every function treats `len == 0` as empty and never reads `.data` when `len == 0`.
3. **Bulk-reset arenas:** `wui_tk_arena` allocates memory in chunks. `wui_tk_arena_reset()` invalidates all allocations and retains the blocks for reuse.
4. **Generational handles and nil sentinels:** `wui_tk_image_handle` pairs a slot index with a generation counter. The renderer backs image handles with an internal generational slot pool whose slot `0` maps to a permanent fallback sentinel (`1x1` white RGBA8 texture for invalid images), preventing null-pointer dereferences or dangling container pointers after vector growth.
5. **Timeline-semaphore GPU retirement:** `wui_tk_gpu_retire_image()` queues replaced GPU images against the current submission serial and frees Vulkan/Metal allocations only after `completed_serial >= retire_after_serial`.

## Build options

Use Meson to develop and test `wui_tk`. The CMake project exposes library targets to CMake consumers and can install a CMake package.

### Meson options

| Option | Type | Default | Effect |
|---|---|---|---|
| `enabled_renderers` | array | `auto` | Selects `auto`, `cpu`, `metal`, or `vulkan` as a comma-separated list. CPU rasterization (runtime-dispatched Scalar/AVX2/AVX-512/NEON) is always enabled; `auto` adds Metal on macOS or optional Vulkan elsewhere |
| `cell_grid` | feature | `auto` | Enables incremental row-diff planning and persistent grid surface tracking |
| `host_sdl3` | feature | `auto` | Builds `wui_tk_host_sdl3` using system SDL3 (`sdl3`/`SDL3`) or the `subprojects/sdl3.wrap` fallback |
| `host_yasl` | feature | `auto` | Builds `wui_tk_host_yasl` using the bundled `yasl` subproject |
| `font_backend` | combo | `auto` | Selects `freetype`, `coretext`, or `directwrite` |
| `json` | feature | `auto` | Enables the built-in RFC 8259 JSON writer for debug output, look export, and view inspection without an external dependency |
| `accessibility` | feature | `auto` | Enables AccessKit accessibility tree integration when `host_yasl` is enabled; on Linux, loads `libaccesskit-c-0.23.so.0` lazily via `dlopen()` by default |
| `accessibility_static` | boolean | `false` | Links AccessKit statically on Linux instead of loading `libaccesskit-c-0.23.so.0` lazily via `dlopen()` |
| `tests` | boolean | `false` | Builds and registers unit and FFI tests |
| `benchmarks` | boolean | `false` | Builds and registers benchmarks; [font fallback benchmark](benchmarks/font-fallback-bench.md) (FreeType only) |
| `examples` | boolean | `false` | Builds the retained counter and widget gallery when a host adapter is enabled |

### Renderer selection

`enabled_renderers` selects the renderers compiled into `wui_tk`. The option yields to a parent project option with the same array name, and `meson configure -Denabled_renderers=...` updates the selection and summary when the build directory reconfigures.

| `enabled_renderers` | Host | Effective renderers | Summary values (`CPU render`, `Vulkan`, `Metal`) |
|---|---|---|---|
| `auto` (default) | macOS | Metal and CPU | `YES`, `NO`, `YES` |
| `auto` (default) | other | CPU, plus Vulkan when Vulkan headers 1.4.353+ and `glslc` are available | `YES`, `YES` if available, `NO` |
| `cpu` | any | CPU | `YES`, `NO`, `NO` |
| `metal` or `metal,cpu` | macOS | Metal and CPU | `YES`, `NO`, `YES` |
| `vulkan` or `vulkan,cpu` | non-macOS with Vulkan headers 1.4.353+ and `glslc` | Vulkan and CPU | `YES`, `YES`, `NO` |

The summary also reports the requested value as `Renderer option`. Every configuration builds the CPU rasterizer, including an explicit GPU name on its own. Under `auto`, Vulkan is probed non-fatally on non-macOS hosts; explicit `metal` and `vulkan` requests require the backend's host and dependencies. The build rejects an empty list, `auto` mixed with another value, more than one GPU renderer, `metal` on a non-macOS host, `vulkan` on macOS, and an explicit Vulkan request whose dependencies are missing. Meson subprojects expose `enabled_renderers`, `has_cpu_render`, `has_metal`, and `has_vulkan` through `subproject.get_variable()`; the booleans report the effective build values.

### CMake options

| Option | Default | Effect |
|---|---|---|
| `WUI_TK_ENABLE_VULKAN` | `ON` (Linux/Windows), `OFF` (macOS) | Builds the Vulkan 1.3 GPU backend and embeds SPIR-V via `tools/embed_spirv.py`. Requires Vulkan headers 1.4.353 or later. |
| `WUI_TK_ENABLE_CPU_RENDER` | `ON` | Builds the SIMD CPU scene rasterizer |
| `WUI_TK_ENABLE_CELL_GRID` | `ON` | Builds the incremental cell-grid planner |
| `WUI_TK_ENABLE_HOST_SDL3` | `ON` | Builds `wui_tk::host_sdl3` |
| `WUI_TK_ENABLE_HOST_YASL` | `OFF` | Builds the full adapter against an installed YASL package with `yasl_surface_begin_move_resize()`. Build and install the matching `subprojects/yasl` sources first. `OFF` builds `ENOSYS` stubs for loop workers and file watches. |
| `WUI_TK_ENABLE_JSON` | `ON` | Enables the built-in RFC 8259 JSON writer (`WUI_TK_ENABLE_JSON=1`, without an external dependency) |
| `WUI_TK_ENABLE_ACCESSIBILITY` | `OFF` | Enables AccessKit accessibility tree integration when `WUI_TK_ENABLE_HOST_YASL=ON` against an installed `accesskit-c-0.23` package or existing target (uses lazy `dlopen()` on Linux unless `WUI_TK_ACCESSIBILITY_STATIC=ON`) |
| `WUI_TK_ACCESSIBILITY_STATIC` | `OFF` | Links AccessKit statically on Linux instead of loading `libaccesskit-c-0.23.so.0` lazily via `dlopen()` |
| `WUI_TK_FONT_BACKEND` | `auto` | Selects `auto`, `freetype`, `coretext`, or `directwrite` |
| `WUI_TK_BUILD_TESTS` | `OFF` | Builds CTest unit and FFI executables |
| `WUI_TK_BUILD_EXAMPLES` | `OFF` | Builds the retained counter and widget gallery when a host adapter is enabled |
| `WUI_TK_INSTALL` | `ON` when top-level | Installs headers, static libraries, and the CMake package configuration |
| `WUI_TK_WERROR` | `ON` when top-level | Treats compiler warnings as errors |

## Runtime dynamic dependencies

`wui_tk` defers loading optional platform libraries until the process uses the feature that requires them, and unloads temporary libraries once their references drop.

| Library | Subsystem | Lifecycle |
|---|---|---|
| `libaccesskit-c-0.23.so.0` | Linux `host/yasl` accessibility (`accessibility_static=false` / `WUI_TK_ACCESSIBILITY_STATIC=OFF`) | Loaded via `dlopen()` on AT-SPI activation or `WUI_TK_ACCESSIBILITY=1`; override the library path with `WUI_TK_ACCESSKIT_LIB` |
| `libdbus-1.so.3` | Linux file dialogs (`src/base/platform/linux/file_dialog.c`) and YASL desktop queries (`subprojects/yasl/src/platform/freedesktop/dbus.c`) | Loaded lazily via `dlopen()` on the first portal or desktop settings query |
| `libwayland-cursor.so.0` | Linux YASL Wayland cursor fallback (`subprojects/yasl/src/platform/wayland/cursor.c`) | Loaded via `dlopen()` only when the compositor omits `wp_cursor_shape_manager_v1` and a cursor shape is requested; unloaded via `dlclose()` on display teardown |
| `libfontconfig.so.1` (`libfontconfig.1.dylib` on macOS) | FreeType backend (`src/font/fc_dl.c`) | Loaded lazily via `dlopen()` for Fontconfig queries and unloaded via `FcFini()` and `dlclose()` (plus `malloc_trim(0)` on glibc) when the reference count returns to zero |
| `libvulkan.so.1` (`vulkan-1.dll` on Windows, `libvulkan.1.dylib` on macOS) | Vulkan renderer (`src/render/gpu/vulkan/device.c`) | Loaded lazily via `dlopen()` or `LoadLibraryA()`; pinned with `RTLD_NODELETE` only after `VkDevice` creation succeeds, so failed GPU initialization unloads the loader cleanly |
| `ole32.dll`, `shell32.dll` | Windows file dialogs (`src/base/platform/win32/file_dialog.c`) | Loaded lazily via `LoadLibraryW()` on the first file dialog request |

On Linux, the `host/yasl` accessibility provider monitors `org.a11y.Status` (`IsEnabled` and `ScreenReaderEnabled`) and `org.a11y.Bus` over a direct non-blocking `AF_UNIX` D-Bus v1 wire client without loading `libdbus-1`. On macOS, AccessKit links statically, and `subprojects/packagefiles/accesskit-c/apple-libs-guard.patch` restricts `accesskit-c`'s `-lobjc` and `-lc++` dependencies to Apple targets.

## Rendering, scene tracking, and examples

When built with `WUI_TK_ENABLE_CPU_RENDER`, `wui_tk_renderer_render_xrgb()` in `include/wui_tk/render.h` rasterizes a `wui_tk_scene` directly into a packed `0xAARRGGBB` XRGB buffer using the glyph atlas synchronized on the `wui_tk_renderer`, avoiding intermediate RGBA8 staging buffers and pixel swizzles.

`wui_tk_scene` and `wui_tk_slice` in `include/wui_tk/scene.h` maintain `textured_instance_count` alongside `WUI_TK_SCENE_FLAG_TEX_COUNT_VALID` in `scene_flags` so GPU backends skip per-frame dynamic texture scans when a scene does not contain any `WUI_TK_PRIM_TEXTURED` instances. `scene_flags` also carry `WUI_TK_SCENE_FLAG_HAS_PIXEL_OPS` for a scene that contains a pixel-space operation, and `WUI_TK_SCENE_FLAG_PIXEL_OPS_KNOWN` when that bit accurately reflects the scene contents. `wui_tk_scene_add_image_px()` appends a pixel-space image draw with a destination rectangle, an image handle, a normalized `uv` crop rectangle, a tint, a corner radius in physical pixels, and a `linear_filter` flag that selects bilinear sampling instead of nearest-texel sampling.

`wui_tk_gpu_target_capture()` in `include/wui_tk/gpu.h` renders a scene onto a swapchain target, copies the swapchain image as straight-alpha sRGB RGBA8 into a caller-supplied buffer before presenting, and writes the target pixel extent to caller-supplied outputs. `wui_tk_renderer_capture_target()` in `include/wui_tk/render.h` provides the same render, capture, and present sequence through a `wui_tk_renderer` and synchronizes the role-based font atlas first when a font session is bound. `wui_tk_gpu_render_offscreen()` and `wui_tk_gpu_render_offscreen_at()` render a scene offscreen at a caller-supplied width and height and read back straight-alpha sRGB RGBA8, requiring `out_bytes >= width * height * 4`; the `_at` variant also takes an explicit `frame_time_ms`.

### Single-window applications

Include `wui_tk/app.h` and link `dependency('wui_tk-app', fallback: ['wui_tk', 'wui_tk_app_dep'])` in Meson or `wui_tk::app` in CMake. The runner links the enabled host adapters and opens a window with `wui_tk_app_run()`. Pass a detached root widget in `.root`. Applications that manage their own windows can link the toolkit modules and host adapter directly.

Enable `-Dexamples=true` in Meson or `-DWUI_TK_BUILD_EXAMPLES=ON` in CMake. Meson places the executables in `build/examples/`.

| Target | Source | Demonstrates |
|---|---|---|
| `wui_tk_example_counter` | [`examples/counter.c`](examples/counter.c) | Parent-owned widget tree and typed callbacks |
| `wui_tk_example_widgets` | [`examples/widgets_demo.c`](examples/widgets_demo.c) | Theme switching, radio groups, collapsible sliders, editable single-line and selectable multiline text, and a split-pane drag sandbox |

The widget gallery replaces the former immediate-mode demo. Its divider, sample tile, and drag pad use pointer capture in example-local retained widgets. Its header shows the previous frame's render time from `wui_tk_app_info.render_ms` and the time from frame start to display presentation, which reads `n/a` until the host delivers a `wui_tk_host_observer.on_presented` report with a presentation time, and labels an estimated time as an estimate. As of 2026-12-06, YASL reports CPU and OpenGL frames on Wayland and X11 (where X11 CPU frames, copied X11 OpenGL frames, and Xwayland OpenGL frames carry estimates), Vulkan reports frames on drivers with `VK_EXT_present_timing` (with X11 and Xwayland reports marked as fixed-rate estimates), and Metal reports its frames. [`docs/presentation-feedback.md`](docs/presentation-feedback.md) lists the report sources. On macOS with Metal, the app runner waits for a drawable on a worker while the UI thread handles input; the frame is built once the drawable is available. Neither gallery timer includes that earlier wait. Run `build/examples/wui_tk_example_widgets --cpu` to use CPU rendering unless `WUI_TK_RENDERER` overrides it.

| Launch variable | Values | Default |
|---|---|---|
| `WUI_TK_SURFACE` | `auto`, `yasl`, `sdl3` | Try YASL, then SDL3, when built |
| `WUI_TK_RENDERER` | `auto`, `cpu`, `vulkan`, `metal` (`opengl`, `d3d12`, and `dx12` are recognized as unavailable and return `WUI_TK_ERR_UNSUPPORTED`) | Try the platform's GPU backend, then CPU, when built |
| `WUI_TK_PRESENT` | `sync`, `immediate` | `sync` (vsync-paced presentation; `immediate` allows tearing on Vulkan and disables display sync on Metal) |

The runner reads the overrides at launch and tries compatible combinations. An explicit renderer selection requires that backend to initialize and present on the selected host. A retained node constructor appends the node to its parent and transfers ownership to that parent. Pass `NULL` for a detached node, then pass the root to the runner to transfer ownership. To quit from a retained callback, call `wui_tk_app_request_quit(NULL)` on the UI thread.

## Documentation

| Document | Topic |
|---|---|
| [UI library](docs/ui-library-state.md) | Widgets, actions, layout, and ownership |
| [Build a window screen](docs/ui-screen-guide.md) | Screen creation, mounting, styling, and debugging |
| [SVG buttons](docs/ui-screen-guide.md#svg-buttons) | Icon selection, accessible labels, tooltips, and shared disabled state |
| [Client-side window decorations](docs/ui-screen-guide.md#client-side-window-decorations) | YASL decoration negotiation, draggable areas, native controls, and resizing |
| [Font API](docs/font-api.md) | Glyph ownership, caches, and thread rules |
| [Presentation feedback](docs/presentation-feedback.md) | Presentation timestamps, report sources, frame pacing, and D3D12 plug-in point |

## Language usage

### C17

```c
#include "wui_tk/wui_tk.h"

int main(void) {
    wui_tk_scene scene = {0};
    wui_tk_palette pal = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    wui_tk_rect2f vp = wui_tk_rect2f_make(0.0f, 0.0f, 800.0f, 600.0f);

    if (wui_tk_scene_reset(&scene, vp) != WUI_TK_OK) {
        return 1;
    }
    wui_tk_scene_add_rect(&scene, wui_tk_rect2f_make(16.0f, 16.0f, 160.0f, 36.0f),
                          pal.accent, 6.0f, pal.border, 1.0f, WUI_TK_CORNER_ALL);
    wui_tk_scene_destroy(&scene);
    return 0;
}
```

### C++20 (`wui_tk/cxx.hpp`)

```cpp
#include "wui_tk/cxx.hpp"

int main() {
    wui_tk::Arena arena(4096);
    wui_tk_str label = arena.dup_str("Render");

    wui_tk::Slice slice;
    slice.reset(wui_tk_rect2f_make(0.0f, 0.0f, 320.0f, 240.0f));

    wui_tk::Scene scene;
    scene.reset(wui_tk_rect2f_make(0.0f, 0.0f, 640.0f, 480.0f));
    scene.commit(slice);
    return label.len == 6 ? 0 : 1;
}
```

### Zig (`zig translate-c`)

```sh
zig translate-c -I include -I build-cmake/include include/wui_tk/wui_tk.h > wui_tk_c.zig
zig test -lc -lm build-cmake/libwui_tk_ui.a build-cmake/libwui_tk_font.a build-cmake/libwui_tk_scene.a build-cmake/libwui_tk_base.a \
  --dep wui_tk_c -Mroot=tests/ffi/test_zig.zig -Mwui_tk_c=wui_tk_c.zig
```

### Rust (`bindgen`)

```rust
// In build.rs: run bindgen::Builder::default().header("include/wui_tk/wui_tk.h")
// with clang_arg("-I<build-dir>/include") for the generated version.h,
// and link the static archives produced by CMake or Meson.
let mut scene = wui_tk_scene::default(); // Zero-initialized valid scene
unsafe {
    let vp = wui_tk_rect2f_make(0.0, 0.0, 640.0, 480.0);
    wui_tk_scene_reset(&mut scene, vp);
    wui_tk_scene_destroy(&mut scene);
}
```

## Integrating `wui_tk`

### Meson `[wrap-git]`

Place `subprojects/wui_tk.wrap` in the consuming Meson project:

```ini
[wrap-git]
url = https://github.com/wenekar/wui_tk.git
revision = v0.1.0-beta
depth = 1

[provide]
dependency_names = wui_tk, wui_tk-base, wui_tk-scene, wui_tk-font, wui_tk-render, wui_tk-ui, wui_tk-host-common, wui_tk-host-yasl, wui_tk-host-sdl3, wui_tk-app
```

`wui_tk/meson.build` registers those names through `meson.override_dependency()` (`wui_tk-host-sdl3` is registered when `host_sdl3` is enabled, and `wui_tk-app` is registered when `host_yasl` or `host_sdl3` is enabled). Reference `dependency('wui_tk')` for the umbrella library, or request individual module dependencies such as `dependency('wui_tk-ui')` or `dependency('wui_tk-app')`, in the parent `meson.build`:

```meson
wui_tk_dep = dependency('wui_tk', default_options: ['tests=false', 'host_yasl=disabled'])
executable('app', 'main.c', dependencies: [wui_tk_dep])
```

### CMake `FetchContent` and vcpkg

Use `FetchContent` to consume `wui_tk` targets directly inside a CMake build:

```cmake
include(FetchContent)
FetchContent_Declare(
    wui_tk
    GIT_REPOSITORY https://github.com/wenekar/wui_tk.git
    GIT_TAG v0.1.0-beta
)
set(WUI_TK_BUILD_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(wui_tk)

target_link_libraries(my_app PRIVATE wui_tk::wui_tk)
```

When pairing CMake with vcpkg, declare `freetype`, `harfbuzz`, `sdl3`, and `vulkan-headers` in `vcpkg.json` and pass the vcpkg toolchain file during configure; CMake resolves each dependency via `find_package` or `pkg-config`. JSON serialization is built in and does not require an external package.

### Installed CMake package

Install the library through the CMake project with `cmake --install build-cmake --prefix /path/to/sdk`. Set `CMAKE_PREFIX_PATH` to that prefix in the consuming project.

```cmake
find_package(wui_tk CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE wui_tk::wui_tk)
```

The installed package also provides the individual targets `wui_tk::base`, `wui_tk::scene`, `wui_tk::font`, `wui_tk::render`, `wui_tk::ui`, `wui_tk::host_common`, and `wui_tk::host_yasl`, plus `wui_tk::host_sdl3` and `wui_tk::app` when the build enables those targets.

On Windows, the `directwrite` setting uses FreeType and HarfBuzz for role fonts. The Windows cell-font adapter is a stub.

## Verification commands

```sh
python3 -I tools/dev/dirgraph.py
meson setup build-meson -Dtests=true -Db_sanitize=address,undefined
meson compile -C build-meson
meson test -C build-meson --print-errorlogs
cmake -S . -B build-cmake -G Ninja -DWUI_TK_BUILD_TESTS=ON
cmake --build build-cmake
ctest --test-dir build-cmake --output-on-failure
```
