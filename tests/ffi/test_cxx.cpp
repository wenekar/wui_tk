/* C++20 FFI smoke tests for wui_tk/cxx.hpp and wui_tk/wui_tk.h. */

#include "wui_tk/cxx.hpp"
#include "wui_tk/wui_tk.h"

#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <utility>

static void test_slice_conversions(void) {
    const char *poison = reinterpret_cast<const char *>(static_cast<uintptr_t>(0x1u));
    const wui_tk_str empty_poison{poison, 0u};
    assert(wui_tk::to_sv(empty_poison).empty());
    assert(wui_tk_str_is_empty(empty_poison));

    constexpr wui_tk_str lit = wui_tk::to_str("AutoEdit");
    static_assert(lit.len == 8u);
    assert(wui_tk::to_sv(lit) == "AutoEdit");

    const std::array<uint8_t, 4> raw_bytes{1u, 2u, 3u, 4u};
    const wui_tk_bytes bytes = wui_tk::to_bytes(raw_bytes);
    const auto roundtrip = wui_tk::to_span(bytes);
    assert(roundtrip.size() == 4u && roundtrip[2] == 3u);
}

static void test_raii_arena_and_pool(void) {
    wui_tk::Arena arena(4096u);
    int *values = arena.alloc_array<int>(4u);
    assert(values != nullptr);
    assert(values[0] == 0 && values[3] == 0);
    values[2] = 42;

    const wui_tk_str copied = arena.dup_str("Timeline");
    assert(wui_tk::to_sv(copied) == "Timeline");

    wui_tk::Arena moved = std::move(arena);
    assert(moved.raw()->current != nullptr);

    wui_tk::FrameArenas frames(2048u);
    wui_tk_arena *f0 = frames.begin(0u);
    wui_tk_arena *f1 = frames.begin(1u);
    assert(f0 != nullptr && f1 != nullptr && f0 != f1);

    wui_tk::SlotPool pool(8u);
    const wui_tk_slot_handle h = pool.alloc();
    assert(pool.is_valid(h));
    assert(pool.count() == 1u);
    assert(pool.free(h));
    assert(!pool.is_valid(h));
}

static void test_scene_slice_and_c_umbrella(void) {
    assert(std::strcmp(wui_tk_version_string(), "0.0.1") == 0);

    const wui_tk_palette pal = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    assert(pal.background.a == 255u);

    wui_tk_xform xf{};
    assert(wui_tk_xform_opacity(xf) == 1.0f);
    const wui_tk_vec2f pt = wui_tk_xform_apply(xf, wui_tk_vec2f_make(3.0f, 4.0f));
    assert(pt.x == 3.0f && pt.y == 4.0f);

    wui_tk::Slice slice;
    assert(slice.reset(wui_tk_rect2f_make(0.0f, 0.0f, 320.0f, 240.0f)) == WUI_TK_OK);
    assert(wui_tk_slice_add_rect(
               slice.raw(),
               wui_tk_rect2f_make(10.0f, 10.0f, 100.0f, 30.0f),
               pal.accent,
               4.0f,
               pal.border,
               1.0f,
               WUI_TK_CORNER_ALL) == WUI_TK_OK);
    assert(slice.ops().size() == 1u);
    assert(slice.instances().size() == 1u);

    wui_tk::Scene scene;
    assert(scene.reset(wui_tk_rect2f_make(0.0f, 0.0f, 640.0f, 480.0f)) == WUI_TK_OK);
    assert(scene.commit(slice) == WUI_TK_OK);
    assert(scene.commit_translated(slice, wui_tk_vec2f_make(20.0f, 12.0f)) == WUI_TK_OK);
    assert(scene.ops().size() >= 2u);
    assert(scene.instances().size() == 2u);
}

int main(void) {
    test_slice_conversions();
    test_raii_arena_and_pool();
    test_scene_slice_and_c_umbrella();
    return 0;
}
