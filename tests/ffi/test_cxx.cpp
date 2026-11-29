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
    assert(std::strcmp(wui_tk_version_string(), "0.0.2") == 0);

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

static void test_v002_cxx_bindings(void) {
    /* base: PNG encoding + UAX#29 Unicode steppers */
    const std::array<uint8_t, 16> px = {
        255, 0, 0, 255,  0, 255, 0, 255,
        0, 0, 255, 255,  255, 255, 255, 255
    };
    const std::vector<uint8_t> png = wui_tk::encode_png_rgba8(px, 2, 2, 8);
    assert(png.size() > 33u && png[0] == 0x89u && png[1] == 'P');
    assert(wui_tk::unicode::next_word("alpha beta", 0u) == 6u);
    assert(wui_tk::unicode::next_grapheme("e\xCC\x81x", 0u) == 3u);

    /* scene: PaletteBuilder, theme state, Spring1D, MeterBallistics, AnimTable */
    wui_tk_palette pal{};
    wui_tk::PaletteBuilder builder;
    builder.accent(wui_tk_rgb(90, 170, 140));
    assert(builder.build(pal) == WUI_TK_OK);
    const uint64_t ep0 = wui_tk::theme::epoch();
    assert(wui_tk::theme::apply_palette(pal) == WUI_TK_OK);
    assert(wui_tk::theme::epoch() > ep0);
    wui_tk::theme::apply_preset(WUI_TK_THEME_DARK);
    wui_tk::theme::set_scale(1.0f);

    wui_tk::Spring1D spring;
    spring.snap(0.0f);
    spring.set_target(50.0f);
    assert(spring.step(1.0f / 60.0f, WUI_TK_MOTION_SNAPPY));

    wui_tk::MeterBallistics meter;
    meter.update(1.5f, 1.0f / 60.0f);
    assert(meter.clipped());
    meter.reset_clip();
    assert(!meter.clipped());

    wui_tk::AnimTable anims;
    anims.begin_frame(1u, 100u, WUI_TK_MOTION_SNAPPY);
    wui_tk_instance inst{};
    anims.apply_box_colors(1u, pal.surface, pal.border, 120u, 200u, WUI_TK_EASING_LINEAR, 0u, inst);
    anims.begin_frame(2u, 116u, WUI_TK_MOTION_SNAPPY);
    anims.apply_box_colors(1u, pal.accent, pal.border_strong, 120u, 200u, WUI_TK_EASING_LINEAR, 0u, inst);
    assert(anims.has_active_transitions(150u));

    /* render: FrameWait & UiTexture */
    wui_tk::FrameWait fw;
    assert(!fw.wait_for(1u, 1u));
    fw.complete(1u);
    assert(fw.wait_for(1u, 1u));
    fw.stop();

    {
        wui_tk::UiTexture tex;
        assert(tex.update_rgba(px, 2, 2, 1u));
        assert(tex.id() != 0u);
        tex.retire();
    }
    wui_tk_ui_texture_acknowledge_destroyed();

    /* ui: CssSheet, Look, flex_distribute_space, ImmContext, ScopedTextBuf, Script, Audits */
    std::array<wui_tk_flex_item, 2> flex = { {
        { 10.0f, 5.0f, 50.0f, 1.0f, 1.0f, 1u, 1u, { 0, 0 } },
        { 10.0f, 5.0f, 50.0f, 1.0f, 1.0f, 1u, 1u, { 0, 0 } }
    } };
    assert(wui_tk::flex_distribute_space(flex, 20.0f) == 0.0f);
    assert(flex[0].size == 20.0f && flex[1].size == 20.0f);

    wui_tk::CssSheet sheet;
    assert(sheet.parse(".ok { width: 80px; background: #123456; }") == WUI_TK_OK);
    const wui_tk_css_style ok_style = sheet.resolve("ok");
    assert((ok_style.has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u && ok_style.width.val == 80.0f);

    wui_tk::Look look;
    assert(look.init(WUI_TK_THEME_DARK) == WUI_TK_OK);
    assert(look.theme_count() >= 4u);

    wui_tk::ImmContext imm;
    assert(imm.init(&pal) == WUI_TK_OK);
    imm.set_display_size(wui_tk_vec2f_make(640.0f, 480.0f), 1.0f);
    wui_tk::Scene ui_scene;
    wui_tk_imm_input inp{};
    inp.now_ms = 100u;
    inp.dt_seconds = 1.0f / 60.0f;
    inp.text_input = wui_tk::to_str("LongerThanSixteenCharactersString");
    wui_tk_imm_set_current(imm.raw());
    wui_tk::dialog::open("CxxModal");
    std::string field_text = "abc";

    assert(imm.begin_frame(ui_scene, wui_tk_rect2f_make(0.0f, 0.0f, 640.0f, 480.0f), &inp) == WUI_TK_OK);
    assert(imm.begin_named_slice("##cxx", wui_tk_rect2f_make(0.0f, 0.0f, 640.0f, 480.0f), true) != nullptr);
    (void)imm.primary_button("Apply");
    (void)imm.input_text("##fld", field_text);
    if (wui_tk::DialogScope dlg{ imm, "CxxModal", "Modal Title" }) {
        imm.text("Hello Cxx Modal");
    }
    assert(imm.end_slice() == WUI_TK_OK);
    assert(imm.end_frame() == WUI_TK_OK);

    wui_tk::CenteringAudit ca;
    assert(wui_tk::audit::centering_imm(imm, 1.0f, ca) == WUI_TK_OK);
    wui_tk::ButtonSizeAudit ba;
    assert(wui_tk::audit::buttons(imm, 1.0f, ba) == WUI_TK_OK);
    wui_tk::dialog::close();
    wui_tk::dialog::shutdown();
    wui_tk_imm_set_current(nullptr);

    const auto win_layout = wui_tk::chrome::resolve_layout(WUI_TK_PLATFORM_WINDOWS);
    assert(win_layout.style == WUI_TK_DECOR_WINDOWS);

    wui_tk::Script script;
    assert(script.parse("wait 0.0\nquit\n") == WUI_TK_OK);
    wui_tk::ScriptRunner runner(script);
    wui_tk_imm_input script_inp{};
    assert(runner.step(0.0, true, nullptr, script_inp) == WUI_TK_SCRIPT_RUNNING);
    assert(runner.step(0.0, true, nullptr, script_inp) == WUI_TK_SCRIPT_DONE);

    wui_tk::ResizePacer pacer;
    assert(pacer.can_schedule());
    wui_tk::HostSdl3 host;
    assert(host.raw()->window_focused == 0u);
    wui_tk::MenuPopup menu("##cxx_menu");
    assert(!menu.is_native() || menu.is_native());
}

int main(void) {
    test_slice_conversions();
    test_raii_arena_and_pool();
    test_scene_slice_and_c_umbrella();
    test_v002_cxx_bindings();
    return 0;
}
