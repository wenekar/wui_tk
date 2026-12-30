# Integration and language bindings

This guide covers integrating `wui_tk` into Meson and CMake projects and calling the toolkit from C17, C++20, Zig, and Rust.

## Meson wrap integration

Place `subprojects/wui_tk.wrap` in the consuming Meson project:

```ini
[wrap-git]
url = https://github.com/wenekar/wui_tk.git
revision = v0.1.0-beta
depth = 1

[provide]
dependency_names = wui_tk, wui_tk-base, wui_tk-scene, wui_tk-font, wui_tk-render, wui_tk-ui, wui_tk-host-common, wui_tk-host-yasl, wui_tk-host-sdl3, wui_tk-app
```

`wui_tk/meson.build` registers those names through `meson.override_dependency()`. Meson registers `wui_tk-host-sdl3` when `host_sdl3` is enabled and `wui_tk-app` when `host_yasl` or `host_sdl3` is enabled. Reference `dependency('wui_tk')` for the umbrella library, or request individual module dependencies such as `dependency('wui_tk-ui')` or `dependency('wui_tk-app')`, in the parent `meson.build`:

```meson
wui_tk_dep = dependency('wui_tk', default_options: ['tests=false', 'host_yasl=disabled'])
executable('app', 'main.c', dependencies: [wui_tk_dep])
```

## CMake FetchContent and vcpkg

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

## Installed CMake package

Install the library through the CMake project with `cmake --install build-cmake --prefix /path/to/sdk`. Set `CMAKE_PREFIX_PATH` to that prefix in the consuming project:

```cmake
find_package(wui_tk CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE wui_tk::wui_tk)
```

The installed package also provides the individual targets `wui_tk::base`, `wui_tk::scene`, `wui_tk::font`, `wui_tk::render`, `wui_tk::ui`, `wui_tk::host_common`, and `wui_tk::host_yasl`, plus `wui_tk::host_sdl3` and `wui_tk::app` when the build enables those targets.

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
