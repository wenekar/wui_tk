# Architecture and runtime model

## Module dependencies

`tools/dev/dirgraph.py` enforces the module dependency DAG, public header mappings, and cross-module SPI boundaries in Meson and CMake test suites. Core modules (`base`, `scene`, `font`, `render`, and `ui`) can include lower-rank core headers only through public headers or vetted `src/<module>/spi/` headers. Public-only modules (`host`, `host/*`, and `app`) can include only public headers across module boundaries. Native window headers remain confined to their host adapter modules.

| Module | Public headers | Depends on | Responsibility |
|---|---|---|---|
| `base` | `version.h`, `types.h`, `str.h`, `color.h`, `geom.h`, `arena.h`, `handle.h`, `damage.h`, `png.h`, `unicode.h`, `platform.h`, `file_dialog.h`, `input.h` | — | Slices, sRGB math, arenas, generational handles, damage tracking, PNG encoding, UTF-8 and UAX #29, built-in JSON, input queues, keybindings, and native file dialogs |
| `scene` | `palette.h`, `anim.h`, `scene.h` | `base` | Theme palettes, easing, analytical Gaussian shadows, retained slices, and 64-byte GPU primitive instances |
| `font` | `font.h`, `cell_font.h`, `icons.h` | `scene`, `base` | Per-session shaping, cell-font metrics, `5x7` fallback bitmaps, glyph atlases, and [font file storage](font-api.md#font-file-lifetime) |
| `render` | `gpu.h`, `render.h`, `grid.h` | `font`, `scene`, `base` | Vulkan 1.3 and Metal GPU compositors, SIMD CPU rasterizers, and cell-grid damage planners |
| `ui` | `ui.h`, `css.h`, `look.h`, `view.h`, `custom.h`, `dpi.h`, `widget_text.h`, `widgets.h`, `accessibility.h`, `chrome.h`, `audit.h`, `script.h` | `font`, `scene`, `base` | Retained widgets, CSS stylesheets, theme catalogs with JSON export, accessibility trees, window chrome detection, UI audits, and input replay scripts |
| `host` | `host_spi.h` | `ui`, `render`, `font`, `scene`, `base` | Host adapter operations table (`wui_tk_app_window_ops`), shared frame pacer (`wui_tk_host_common`), and Metal presentation observer bridge |
| `host/sdl3` | `host_sdl3.h` | `host`, `ui`, `render`, `font`, `scene`, `base` | SDL3 event translation, wake latches, resize pacing, clipboard, IME, cursor caching, and Vulkan surfaces |
| `host/yasl` | `host_yasl.h`, `host_yasl_inspector.h`, `host_yasl_testing.h` | `host`, `ui`, `render`, `font`, `scene`, `base` | YASL multi-window host, input adapter, AccessKit provider, UI inspector server, and headless test hooks |
| `app` | `app.h` | Enabled host adapters, `host`, core modules | Single-window runner for a retained widget root |

Include `wui_tk/wui_tk.h` for the umbrella C header covering `base`, `scene`, `ui`, and (when built) `font` and `render`. Include `wui_tk/cxx.hpp` for the optional C++20 header facade, which wraps `cxx/base.hpp`, `cxx/scene.hpp`, `cxx/render.hpp`, `cxx/ui.hpp`, and (when `host_sdl3` is enabled) `cxx/sdl3.hpp`.

The `font` module isolates state per `wui_tk_font_session`, runs FreeType, HarfBuzz, or Core Text shaping, caches monospace subpixel phases, interns cell graphemes, and manages `512x512` R8 and lazy RGBA8 glyph atlases. On Linux, scene and cell faces share read-only snapshots of open font files. The `base` JSON writer implements RFC 8259 without external dependencies.

## Memory, handle, and GPU lifetime guarantees

- **Zero-is-initialization (ZII):** Zero-initialized structs (`{0}` or `memset(..., 0, ...)`) represent valid empty, identity, or default states across every public descriptor, handle, transform (`wui_tk_xform`), slice (`wui_tk_str`, `wui_tk_bytes`), arena (`wui_tk_arena`), and scene (`wui_tk_scene`).
- **Explicit-length slices:** `wui_tk_str` and `wui_tk_bytes` store their byte length in `.len`. Every function treats `len == 0` as empty and never reads `.data` when `len == 0`.
- **Bulk-reset arenas:** `wui_tk_arena` allocates memory in chunks. `wui_tk_arena_reset()` invalidates all allocations while retaining blocks for reuse.
- **Generational handles and nil sentinels:** `wui_tk_image_handle` pairs a slot index with a generation counter backed by an internal generational slot pool. Slot `0` maps to a permanent `1x1` white RGBA8 fallback texture, preventing null dereferences or dangling container pointers after vector growth.
- **GPU recovery.** On Linux and Windows, `wui_tk_app_run()` can replace a lost Vulkan surface or device on the existing YASL or SDL3 window. The runner keeps processing events between attempts and repaints the entire window after recovery.
- **Shared devices.** The YASL window host detaches every surface that uses a lost device before calling the owners’ `release_device` callbacks. A window needs an `acquire_device` callback to resume drawing. This callback must supply a working replacement or return `NULL` to retry later. A window with only a fixed device stays detached. GPU windows cannot switch to CPU drawing in place.
- **Timeline-semaphore GPU retirement:** `wui_tk_gpu_retire_image()` queues replaced GPU images against the active submission serial and releases Vulkan or Metal allocations only after `completed_serial >= retire_after_serial`.

## Rendering, scene tracking, and capture

When `WUI_TK_ENABLE_CPU_RENDER` is enabled, `wui_tk_renderer_render_xrgb()` in `include/wui_tk/render.h` rasterizes a `wui_tk_scene` directly into a packed `0xAARRGGBB` XRGB buffer using the synchronized glyph atlas on the `wui_tk_renderer`, avoiding intermediate RGBA8 staging buffers and pixel swizzles.

`wui_tk_scene` and `wui_tk_slice` in `include/wui_tk/scene.h` track `textured_instance_count` alongside `WUI_TK_SCENE_FLAG_TEX_COUNT_VALID` in `scene_flags`, allowing GPU backends to skip dynamic texture scans when a scene does not contain any `WUI_TK_PRIM_TEXTURED` instances. `scene_flags` also include `WUI_TK_SCENE_FLAG_HAS_PIXEL_OPS` when a scene contains pixel-space operations and `WUI_TK_SCENE_FLAG_PIXEL_OPS_KNOWN` when that bit is authoritative. `wui_tk_scene_add_image_px()` appends a pixel-space image draw with a destination rectangle, an image handle, a normalized `uv` crop rectangle, a tint, a corner radius in device pixels, and a `linear_filter` flag selecting bilinear sampling over nearest-texel sampling.

`wui_tk_gpu_target_capture()` in `include/wui_tk/gpu.h` renders a scene onto a swapchain target, copies the swapchain image as straight-alpha sRGB RGBA8 into a caller-supplied buffer before presenting, and writes the target pixel extent to caller outputs. `wui_tk_renderer_capture_target()` in `include/wui_tk/render.h` runs the same render, capture, and present sequence through a `wui_tk_renderer`, synchronizing the role-based font atlas first when a font session is bound. `wui_tk_gpu_render_offscreen()` and `wui_tk_gpu_render_offscreen_at()` render a scene offscreen at a caller-supplied width and height and read back straight-alpha sRGB RGBA8, requiring `out_bytes >= width * height * 4`; the `_at` variant also accepts an explicit `frame_time_ms`.

## Runtime dynamic dependencies

`wui_tk` defers loading optional platform libraries until the process exercises the feature that requires them, and unloads temporary libraries once reference counts drop to zero.

| Library | Subsystem | Load and unload rule |
|---|---|---|
| `libaccesskit-c-0.23.so.0` | Linux `host/yasl` accessibility | Loaded via `dlopen()` on AT-SPI activation or `WUI_TK_ACCESSIBILITY=1`; override path with `WUI_TK_ACCESSKIT_LIB` |
| `libdbus-1.so.3` | Linux file dialogs and YASL desktop queries | Loaded lazily via `dlopen()` on the first portal or desktop settings query |
| `libwayland-cursor.so.0` | Linux YASL Wayland cursor fallback (`subprojects/yasl/src/platform/wayland/cursor.c`) | Loaded via `dlopen()` when the compositor omits `wp_cursor_shape_manager_v1` and a cursor shape is requested; unloaded via `dlclose()` on display teardown |
| `libfontconfig.so.1` (`libfontconfig.1.dylib` on macOS) | FreeType backend (`src/font/fc_dl.c`) | Loaded lazily via `dlopen()` for queries; unloaded via `FcFini()` and `dlclose()` (plus `malloc_trim(0)` on glibc) at zero references |
| `libvulkan.so.1` (`vulkan-1.dll` on Windows, `libvulkan.1.dylib` on macOS) | Vulkan renderer (`src/render/gpu/vulkan/device.c`) | Loaded lazily via `dlopen()` or `LoadLibraryA()`; pinned with `RTLD_NODELETE` only after `VkDevice` creation succeeds |
| `ole32.dll`, `shell32.dll` | Windows file dialogs (`src/base/platform/win32/file_dialog.c`) | Loaded lazily via `LoadLibraryW()` on the first file dialog request |

The Linux `host/yasl` accessibility provider monitors `org.a11y.Status` (`IsEnabled` and `ScreenReaderEnabled`) and `org.a11y.Bus` over a direct non-blocking `AF_UNIX` D-Bus v1 wire client without loading `libdbus-1`. On Linux, `accessibility_static=false` (`WUI_TK_ACCESSIBILITY_STATIC=OFF` in CMake) keeps `libaccesskit-c-0.23.so.0` dynamic. On macOS, AccessKit links statically, and `subprojects/packagefiles/accesskit-c/apple-libs-guard.patch` restricts `-lobjc` and `-lc++` in `accesskit-c` to Apple targets. Because the Vulkan loader pins with `RTLD_NODELETE` only after `VkDevice` creation succeeds, failed GPU initialization unloads the loader cleanly.
