/* C++20 FFI smoke tests for wui_tk/cxx.hpp and wui_tk/wui_tk.h. */

#include "wui_tk/cxx.hpp"
#include "wui_tk/host_spi.h"
#include "wui_tk/host_yasl.h"
#include "wui_tk/host_yasl_inspector.h"
#include "wui_tk/host_yasl_testing.h"
#include "wui_tk/icons.h"
#include "wui_tk/wui_tk.h"

#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#include <sys/wait.h>
#include <unistd.h>
#endif

static_assert(std::is_trivially_copyable_v<wui_tk_host_pacer>);
static_assert(std::is_trivially_copyable_v<wui_tk_host_pacer_sample>);
static_assert(std::is_trivially_copyable_v<wui_tk_host_frame_plan>);
static_assert(std::is_standard_layout_v<wui_tk_app_window>);
static_assert(std::is_standard_layout_v<wui_tk_app_window_ops>);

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

    wui_tk::SlotPool pool(8u);
    const wui_tk_slot_handle h = pool.alloc();
    assert(pool.is_valid(h));
    assert(pool.count() == 1u);
    assert(pool.free(h));
    assert(!pool.is_valid(h));
}

static void test_scene_slice_and_c_umbrella(void) {
    assert(std::strcmp(wui_tk_version_string(), WUI_TK_VERSION_STRING) == 0);
    assert(wui_tk_file_dialog_show(nullptr) == WUI_TK_ERR_INVALID_ARG);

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

    /* scene: PaletteBuilder, Spring1D, AnimTable */
    wui_tk_palette pal{};
    wui_tk::PaletteBuilder builder;
    builder.accent(wui_tk_rgb(90, 170, 140));
    assert(builder.build(pal) == WUI_TK_OK);

    wui_tk::Spring1D spring;
    spring.snap(0.0f);
    spring.set_target(50.0f);
    assert(spring.step(1.0f / 60.0f, WUI_TK_MOTION_SNAPPY));

    wui_tk::AnimTable anims;
    anims.begin_frame(1u, 100u, WUI_TK_MOTION_SNAPPY);
    wui_tk_instance inst{};
    anims.apply_box_colors(1u, pal.surface, pal.border, 120u, 200u, WUI_TK_EASING_LINEAR, 0u, inst);
    anims.begin_frame(2u, 116u, WUI_TK_MOTION_SNAPPY);
    anims.apply_box_colors(1u, pal.accent, pal.border_strong, 120u, 200u, WUI_TK_EASING_LINEAR, 0u, inst);
    assert(anims.has_active_transitions(150u));

    /* ui: CssSheet, Look, View, Surface, flex_distribute_space, Script, Audits */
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

    int button_clicks = 0;
    wui_tk_node_desc btn{};
    btn.kind = WUI_TK_NODE_BUTTON;
    btn.key = wui_tk::to_str("apply_btn");
    btn.props.button.text = wui_tk::to_str("Apply");
    btn.on_action = [](wui_tk_widget *, const wui_tk_action *action, void *ud) -> bool {
        if (action->kind == WUI_TK_ACTION_ACTIVATE) {
            (*static_cast<int *>(ud))++;
            return true;
        }
        return false;
    };
    btn.action_userdata = &button_clicks;

    wui_tk_node_desc root{};
    root.kind = WUI_TK_NODE_COLUMN;
    root.key = wui_tk::to_str("root");
    root.children = &btn;
    root.child_count = 1u;

    wui_tk::View view = wui_tk::View::mount(root);
    assert(view);
    wui_tk::Surface surface(nullptr);
    assert(surface);
    surface.resize(wui_tk_vec2i_make(640, 480));
    surface.set_sheet(look.sheet());
    assert(surface.set_root(view));

    wui_tk::Scene ui_scene;
    assert(surface.build_scene(ui_scene.raw()) == WUI_TK_OK);

    wui_tk::FontSession fonts;
    assert(fonts.create() == WUI_TK_OK);
    assert(fonts);
    wui_tk::FontSession moved_fonts = std::move(fonts);
    assert(!fonts && moved_fonts);
    uint64_t font_epoch = 0u;
    assert(moved_fonts.get_epoch(font_epoch) == WUI_TK_OK && font_epoch >= 1u);
    moved_fonts.begin_frame(1.0f);
    assert(!moved_fonts.needs_frame());
    {
        wui_tk_font_text_style text_style{};
        text_style.size_px = 13.0f;
        wui_tk_font_text_metrics text_metrics{};
        assert(moved_fonts.get_text_metrics(&text_style, text_metrics) == WUI_TK_OK);
        assert(text_metrics.line_height_px == 13.0f);
        wui_tk_font_text_extent extent{};
        assert(moved_fonts.measure_text_px(&text_style, "caret", 0.0f, extent) == WUI_TK_OK);
        assert(extent.width_px > 0.0f && extent.line_count == 1u);
        size_t offset = 0u;
        assert(moved_fonts.hit_test_text(&text_style, "caret", extent.width_px + 1.0f, offset) ==
               WUI_TK_OK);
        assert(offset == 5u);
        float caret_x = 0.0f;
        assert(moved_fonts.get_caret_x(&text_style, "caret", 5u, caret_x) == WUI_TK_OK);
        assert(caret_x == extent.width_px);
        size_t fit_len = 0u;
        assert(moved_fonts.fit_text(&text_style, "caret", caret_x, fit_len) == WUI_TK_OK);
        assert(fit_len == 5u);
    }

    wui_tk::CenteringAudit ca;
    assert(wui_tk::audit::centering(ui_scene.raw(), 1.0f, ca) == WUI_TK_OK);
    assert(wui_tk::audit::centering(ui_scene.raw(), 1.0f, ca, moved_fonts.raw(), nullptr) == WUI_TK_OK);
    wui_tk::SceneLintReport lint;
    assert(wui_tk::audit::scene_lint(ui_scene.raw(), lint) == WUI_TK_OK);
    assert(wui_tk::audit::scene_lint(ui_scene.raw(), lint, moved_fonts.raw(), nullptr) == WUI_TK_OK);

    const auto win_layout = wui_tk::chrome::resolve_layout(WUI_TK_PLATFORM_WINDOWS);
    assert(win_layout.style == WUI_TK_DECOR_WINDOWS);

    wui_tk::Script script;
    assert(script.parse("mark-log\nclick-target apply_btn 1\nexpect-log clicked 1\nquit\n") == WUI_TK_OK);
    {
        wui_tk::ScriptRunner runner(script);
        assert(runner.step(surface, 0.0, true, nullptr) == WUI_TK_SCRIPT_RUNNING);
        assert(runner.step(surface, 0.02, true, nullptr) == WUI_TK_SCRIPT_RUNNING);
        assert(runner.step(surface, 0.04, true, nullptr) == WUI_TK_SCRIPT_RUNNING);
        assert(button_clicks == 1 && runner.clicks() == 1u);
        assert(runner.push_log("button clicked") == WUI_TK_OK);
        assert(runner.step(surface, 0.06, true, nullptr) == WUI_TK_SCRIPT_RUNNING);
        assert(runner.step(surface, 0.08, true, nullptr) == WUI_TK_SCRIPT_DONE);
    }

    /* Repeated Script::parse() must release the prior arena across both error and valid parses. */
    std::string parse_err;
    assert(script.parse("unknown_cmd 1 2\n", &parse_err) == WUI_TK_ERR_VALIDATION);
    assert(!parse_err.empty());
    assert(script.parse("wait 0.0\nclick-target apply_btn 1\nquit\n", &parse_err) == WUI_TK_OK);
    assert(parse_err.empty());
    assert(script.count() == 3u);
    assert(script.parse("wait 0.0\nquit\n") == WUI_TK_OK);
    assert(script.count() == 2u);

    wui_tk::Script null_script;
    assert(null_script.parse("wait 0.0\nquit\n") == WUI_TK_OK);
    wui_tk::ScriptRunner null_runner(null_script);
    assert(null_runner.step(nullptr, 0.0, true, nullptr) == WUI_TK_SCRIPT_RUNNING);
    assert(null_runner.step(nullptr, 0.0, true, nullptr) == WUI_TK_SCRIPT_DONE);

#if defined(WUI_TK_ENABLE_SDL3) && WUI_TK_ENABLE_SDL3
    wui_tk::ResizePacer pacer;
    assert(pacer.can_schedule());
    assert(pacer.wait_ms(1000000000ull) == 0);
    wui_tk_resize_timing timing{};
    timing.presented_ns = 1000000000ull;
    timing.period_ns = 16666666ull;
    assert(wui_tk::ResizePacer::timing_is_fresh(timing, 1020000000ull));
    assert(pacer.has_budget(timing.period_ns));
    uint64_t target_ns = 0u;
    assert(!pacer.begin_frame(1005000000ull, &target_ns));
    pacer.record_cost(1000000ull);
    pacer.update(1006000000ull, timing, true, true);
    pacer.reset();
    assert(pacer.can_schedule());

    wui_tk::HostSdl3 host;
    assert(host.raw()->last_cursor_applied == 0u &&
           host.raw()->active_cursor == WUI_TK_CURSOR_ARROW);
    wui_tk_ui_event translated{};
    assert(!wui_tk::HostSdl3::translate_ui_event(nullptr, translated));
    wui_tk_host_sdl3_surface_state surface_state{};
    wui_tk_surface_host sdl_host = wui_tk::HostSdl3::surface_host(surface_state, nullptr);
    assert(sdl_host.userdata == &surface_state);
    assert(!wui_tk::HostSdl3::dispatch_surface_event(surface_state, surface.raw(), nullptr));
    wui_tk::HostSdl3::observe_event(nullptr, nullptr);
    assert(!wui_tk::HostSdl3::consume_wake_event(nullptr));
    wui_tk_vec2f logical = wui_tk_vec2f_make(1.0f, 2.0f);
    float dpr = 0.0f;
    wui_tk::HostSdl3::update_display_scale(nullptr, &logical, &dpr);
    assert(logical.x == 0.0f && logical.y == 0.0f && dpr == 1.0f);
    wui_tk::HostSdl3 moved_host = std::move(host);
    assert(moved_host.raw()->last_cursor_applied == 0u &&
           moved_host.raw()->active_cursor == WUI_TK_CURSOR_ARROW);

    wui_tk::WaylandResize headless_wr(nullptr, false);
    assert(!headless_wr.is_active());
    assert(headless_wr.wait_ms() == 0);
    assert(headless_wr.update(false) == 0);
    assert(headless_wr.begin_frame(false) == nullptr);
    wui_tk::WaylandResize moved_wr = std::move(headless_wr);
    assert(!moved_wr.is_active());
#endif
}

#if defined(__unix__) || defined(__APPLE__)
static void test_busy_surface_release(bool assign) {
    const pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        std::set_terminate([] { _exit(42); });
        struct Probe {
            wui_tk::Surface owner;
            bool assign;
        } probe{{}, assign};
        wui_tk_surface_host host{};
        host.userdata = &probe;
        host.request_frame = [](void *userdata) {
            auto &p = *static_cast<Probe *>(userdata);
            assert(wui_tk_surface_busy(p.owner.raw()));
            if (p.assign) {
                p.owner = wui_tk::Surface{};
            } else {
                wui_tk::Surface moved(std::move(p.owner));
            }
        };
        probe.owner = wui_tk::Surface(&host);
        wui_tk_widget root{};
        wui_tk_widget_init(&root, nullptr, nullptr);
        assert(probe.owner.set_root(&root));
        _exit(1);
    }
    int status = 0;
    assert(waitpid(pid, &status, 0) == pid);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 42);
}
#endif

int main(void) {
#if defined(__unix__) || defined(__APPLE__)
    test_busy_surface_release(false);
    test_busy_surface_release(true);
#endif
    test_slice_conversions();
    test_raii_arena_and_pool();
    test_scene_slice_and_c_umbrella();
    test_v002_cxx_bindings();
    wui_tk_ui_shutdown();
    return 0;
}
