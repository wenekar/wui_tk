# wui_tk

`wui_tk` is a zero-initialized C17 GPU/CPU user interface toolkit with a strict C ABI, an optional C++20 header facade, and bindings for Rust and Zig consumers.

## Architecture and module dependencies

Every source file belongs to one layer in an acyclic dependency graph verified by `tools/dev/dirgraph.py`. Higher layers depend only on lower layers, and no layer includes another layer's private `internal.h` headers or leaks `yasl/` headers outside `src/host/yasl/`.

| Module | Public headers | Depends on | Responsibility |
|---|---|---|---|
| `base` | `version.h`, `types.h`, `str.h`, `color.h`, `geom.h`, `arena.h`, `handle.h`, `damage.h` | — | Length-delimited slices, sRGB color math, chunked and ping-pong arenas, generational slot pools, and damage tracking |
| `scene` | `palette.h`, `anim.h`, `scene.h` | `base` | Theme palettes, animation easing, analytical Gaussian shadows, retained slices, and 64-byte GPU primitive instances |
| `font` | `font.h`, `icons.h` | `scene`, `base` | FreeType, HarfBuzz, and Core Text shaping, `5x7` fallback bitmap glyphs, monospace phase caching, and R8/RGBA8 glyph atlases |
| `render` | `gpu.h`, `render.h`, `grid.h` | `font`, `scene`, `base` | Dynamic Vulkan 1.3 and Metal GPU compositors, runtime-dispatched SIMD CPU rasterizers, and cell-grid damage planners |
| `ui` | `ui.h`, `imm.h`, `css.h`, `look.h`, `view.h`, `audit.h`, `script.h` | `font`, `scene`, `base` | Retained widget trees, immediate-mode widgets, CSS stylesheets, JSON look packs, accessibility, UI audits, and input scripts |
| `host/sdl3` | `host_sdl3.h` | `ui`, `render`, `font`, `scene`, `base` | SDL3 event translation, wake latches, resize pacing, clipboard, IME, Vulkan surface creation, and menu hooks |
| `host/yasl` | `host_yasl.h` | `ui`, `render`, `font`, `scene`, `base` | Optional YASL desktop window loop and input adapter |

## Memory, handle, and GPU lifetime guarantees

1. **Zero-is-initialization (ZII):** Zero-initialized structs (`{0}` or `memset(..., 0, ...)`) represent valid empty, identity, or default states across every public descriptor, handle, transform (`wui_tk_xform`), slice (`wui_tk_str`, `wui_tk_bytes`), arena (`wui_tk_arena`), and scene (`wui_tk_scene`).
2. **Explicit-length slices:** `wui_tk_str` and `wui_tk_bytes` encode length in `.len`. Every function treats `len == 0` as empty and never reads `.data` when `len == 0`.
3. **Bulk-reset and ping-pong arenas:** `wui_tk_arena` allocates in linear chunks and reuses freed blocks across `wui_tk_arena_reset()` calls. `wui_tk_frame_arenas` alternates two arenas by frame parity (`frame_index & 1`) so per-frame scratch allocations release in bulk without per-widget heap frees.
4. **Generational handles and nil sentinels:** `wui_tk_slot_pool` and `wui_tk_image_handle` pair a slot index with a generation counter. Slot `0` maps to a permanent fallback sentinel (`1x1` white RGBA8 texture for invalid images), preventing null-pointer dereferences or dangling container pointers after vector growth.
5. **Timeline-semaphore GPU retirement:** `wui_tk_gpu_retire_image()` queues replaced GPU images against the current submission serial and frees Vulkan/Metal allocations only after `completed_serial >= retire_after_serial`.

## Build options

### Meson options

| Option | Type | Default | Effect |
|---|---|---|---|
| `vulkan_render` | feature | `auto` | Enables the dynamic Vulkan 1.3 backend and compiles GLSL shaders with `glslc` |
| `cpu_render` | feature | `auto` | Enables runtime-dispatched Scalar/AVX2/AVX-512/NEON CPU rasterization |
| `cell_grid` | feature | `auto` | Enables incremental row-diff planning and persistent grid surface tracking |
| `host_sdl3` | feature | `auto` | Builds `wui_tk_host_sdl3` using SDL3 |
| `host_yasl` | feature | `auto` | Builds `wui_tk_host_yasl` using the bundled `yasl` subproject |
| `font_backend` | combo | `auto` | Selects `freetype`, `coretext`, or `directwrite` |
| `json` | feature | `auto` | Enables `yyjson` look-pack loading and JSON scene descriptions |
| `accessibility` | feature | `auto` | Enables AccessKit C bindings via `accesskit-c` |
| `tests` | boolean | `false` | Builds and registers unit and FFI tests |
| `benchmarks` | boolean | `false` | Builds and registers benchmarks; [font fallback benchmark](benchmarks/font-fallback-bench.md) (FreeType only) |

### CMake options

| Option | Default | Effect |
|---|---|---|
| `WUI_TK_ENABLE_VULKAN` | `ON` (Linux/Windows), `OFF` (macOS) | Builds the Vulkan 1.3 GPU backend and embeds SPIR-V via `tools/embed_spirv.py` |
| `WUI_TK_ENABLE_CPU_RENDER` | `ON` | Builds the SIMD CPU scene rasterizer |
| `WUI_TK_ENABLE_CELL_GRID` | `ON` | Builds the incremental cell-grid planner |
| `WUI_TK_ENABLE_HOST_SDL3` | `ON` | Builds `wui_tk::host_sdl3` |
| `WUI_TK_ENABLE_HOST_YASL` | `OFF` | Builds the full YASL adapter (`OFF` builds the `WUI_TK_ERR_UNSUPPORTED` stub) |
| `WUI_TK_ENABLE_JSON` | `ON` | Enables `yyjson` support (`WUI_TK_ENABLE_JSON=1`) |
| `WUI_TK_ENABLE_ACCESSIBILITY` | `OFF` | Enables AccessKit support |
| `WUI_TK_FONT_BACKEND` | `auto` | Selects `auto`, `freetype`, `coretext`, or `directwrite` |
| `WUI_TK_BUILD_TESTS` | `OFF` | Builds CTest unit and FFI executables |

## Documentation

| Document | Topic |
|---|---|
| [UI library](docs/ui-library-state.md) | Widgets, actions, layout, and ownership |
| [Build a window screen](docs/ui-screen-guide.md) | Screen creation, mounting, styling, and debugging |
| [Font API](docs/font-api.md) | Glyph ownership, caches, and thread rules |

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
zig translate-c -I include -I build-cmake-unity/include include/wui_tk/wui_tk.h > wui_tk_c.zig
zig test -lc -lm build-cmake-unity/libwui_tk_scene.a build-cmake-unity/libwui_tk_base.a \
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
url = https://example.invalid/wui_tk.git
revision = main
depth = 1

[provide]
wui_tk = wui_tk_dep
```

Reference `dependency('wui_tk')` in the parent `meson.build`:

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
    GIT_REPOSITORY https://example.invalid/wui_tk.git
    GIT_TAG main
)
set(WUI_TK_BUILD_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(wui_tk)

target_link_libraries(my_app PRIVATE wui_tk::wui_tk)
```

When pairing CMake with vcpkg, declare `freetype`, `harfbuzz`, `sdl3`, `yyjson`, and `vulkan-headers` in `vcpkg.json` and pass the vcpkg toolchain file during configure; CMake resolves each dependency via `find_package` or `pkg-config`.

On Windows, the `directwrite` setting uses FreeType and HarfBuzz for role fonts. The Windows cell-font adapter is a stub.

## Verification commands

```sh
python3 -I tools/dev/dirgraph.py
meson setup build-meson -Dtests=true -Db_sanitize=address,undefined
meson compile -C build-meson
meson test -C build-meson --print-errorlogs
cmake -S . -B build-cmake-unity -G Ninja -DCMAKE_UNITY_BUILD=ON -DWUI_TK_BUILD_TESTS=ON
cmake --build build-cmake-unity
ctest --test-dir build-cmake-unity --output-on-failure
```
