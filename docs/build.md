# Build and verification

Use Meson to develop and test `wui_tk`. The CMake project exposes library targets to CMake consumers and can install a CMake package.

## Meson options

| Option | Type | Default | Effect |
|---|---|---|---|
| `enabled_renderers` | array | `auto` | Comma-separated list of `auto`, `cpu`, `metal`, and `vulkan` |
| `cell_grid` | feature | `auto` | Incremental row-diff planning and persistent grid surface tracking |
| `host_sdl3` | feature | `auto` | `wui_tk_host_sdl3` using system SDL3 (`sdl3` or `SDL3`) or `subprojects/sdl3.wrap` |
| `host_yasl` | feature | `auto` | `wui_tk_host_yasl` using the bundled `yasl` subproject |
| `font_backend` | combo | `auto` | Font backend selection: `freetype`, `coretext`, or `directwrite` |
| `json` | feature | `auto` | Built-in RFC 8259 JSON writer for debug output, look export, and inspection |
| `accessibility` | feature | `auto` | AccessKit integration when `host_yasl` is enabled |
| `accessibility_static` | boolean | `false` | Static AccessKit link on Linux instead of lazy `dlopen()` |
| `tests` | boolean | `false` | Unit and FFI tests |
| `benchmarks` | boolean | `false` | Benchmarks, including the FreeType-only [font fallback benchmark](../benchmarks/font-fallback-bench.md) |
| `examples` | boolean | `false` | Retained counter and widget gallery when a host adapter is enabled |

On Linux, `accessibility` loads `libaccesskit-c-0.23.so.0` lazily via `dlopen()` unless `accessibility_static=true` is set. Runtime-dispatched SIMD CPU rasterization (Scalar, AVX2, AVX-512, and NEON) is always enabled.

## Renderer selection

`enabled_renderers` selects the renderers compiled into `wui_tk`. The option yields to a parent project option with the same array name, and `meson configure -Denabled_renderers=...` updates the selection and summary on reconfigure.

| `enabled_renderers` | Host | Effective renderers | Summary (`CPU render`, `Vulkan`, `Metal`) |
|---|---|---|---|
| `auto` (default) | macOS | Metal and CPU | `YES`, `NO`, `YES` |
| `auto` (default) | Non-macOS | CPU, plus Vulkan when Vulkan headers 1.4.353+ and `glslc` are available | `YES`, `YES` if available, `NO` |
| `cpu` | Any | CPU | `YES`, `NO`, `NO` |
| `metal` or `metal,cpu` | macOS | Metal and CPU | `YES`, `NO`, `YES` |
| `vulkan` or `vulkan,cpu` | Non-macOS with Vulkan headers 1.4.353+ and `glslc` | Vulkan and CPU | `YES`, `YES`, `NO` |

The Meson summary reports the requested value as `Renderer option`. Every configuration compiles the CPU rasterizer, including an explicit GPU name on its own. Under `auto`, Meson probes Vulkan non-fatally on non-macOS hosts; explicit `metal` and `vulkan` requests require the matching platform and dependencies. The build rejects an empty list, `auto` combined with another value, more than one GPU renderer, `metal` on a non-macOS host, `vulkan` on macOS, and an explicit `vulkan` request whose dependencies are missing. Subprojects expose `enabled_renderers`, `has_cpu_render`, `has_metal`, and `has_vulkan` through `subproject.get_variable()`; the boolean variables report the effective build values.

## CMake options

| Option | Default | Effect |
|---|---|---|
| `WUI_TK_ENABLE_VULKAN` | `ON` (Linux and Windows), `OFF` (macOS) | Vulkan 1.3 GPU backend and embedded SPIR-V via `tools/embed_spirv.py` |
| `WUI_TK_ENABLE_CPU_RENDER` | `ON` | SIMD CPU scene rasterizer |
| `WUI_TK_ENABLE_CELL_GRID` | `ON` | Incremental cell-grid planner |
| `WUI_TK_ENABLE_HOST_SDL3` | `ON` | `wui_tk::host_sdl3` target |
| `WUI_TK_ENABLE_HOST_YASL` | `OFF` | Full YASL adapter (`OFF` builds `ENOSYS` stubs for loop workers and file watches) |
| `WUI_TK_ENABLE_JSON` | `ON` | Built-in RFC 8259 JSON writer (`WUI_TK_ENABLE_JSON=1`), without an external dependency |
| `WUI_TK_ENABLE_ACCESSIBILITY` | `OFF` | AccessKit integration when `WUI_TK_ENABLE_HOST_YASL=ON` |
| `WUI_TK_ACCESSIBILITY_STATIC` | `OFF` | Static AccessKit link on Linux instead of lazy `dlopen()` |
| `WUI_TK_FONT_BACKEND` | `auto` | `auto`, `freetype`, `coretext`, or `directwrite` |
| `WUI_TK_BUILD_TESTS` | `OFF` | CTest unit and FFI executables |
| `WUI_TK_BUILD_EXAMPLES` | `OFF` | Retained counter and widget gallery when a host adapter is enabled |
| `WUI_TK_INSTALL` | `ON` when top-level | Headers, static libraries, and CMake package installation |
| `WUI_TK_WERROR` | `ON` when top-level | Compiler warnings as errors |

Enabling `WUI_TK_ENABLE_VULKAN` requires Vulkan headers 1.4.353 or later. Enabling `WUI_TK_ENABLE_HOST_YASL` requires an installed YASL package providing `yasl_surface_begin_move_resize()`; build and install the matching `subprojects/yasl` sources first. Enabling `WUI_TK_ENABLE_ACCESSIBILITY` requires an installed `accesskit-c-0.23` package or an existing target and uses lazy `dlopen()` on Linux unless `WUI_TK_ACCESSIBILITY_STATIC=ON`.

On Windows, the `directwrite` font backend uses DirectWrite to find font files, and FreeType and HarfBuzz to shape and rasterize both role fonts and cell fonts. Cell fonts synthesize bold and italic from the regular face, because the backend does not look up the other faces of a family.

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
