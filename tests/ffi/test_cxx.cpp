/* C++20 FFI smoke tests for wui_tk/cxx.hpp and wui_tk/wui_tk.h. */

#include "wui_tk/cxx.hpp"
#include "wui_tk/host_yasl.h"
#include "wui_tk/host_yasl_inspector.h"
#include "wui_tk/host_yasl_testing.h"
#include "wui_tk/icons.h"
#include "wui_tk/wui_tk.h"

#if WUI_TK_DSL_HAS_SDL3 && defined(__has_include)
#  if __has_include(<SDL3/SDL.h>)
#    include <SDL3/SDL.h>
#    define WUI_TK_TEST_CXX_SDL3 1
#  endif
#endif
#ifndef WUI_TK_TEST_CXX_SDL3
#  define WUI_TK_TEST_CXX_SDL3 0
#endif

#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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
#if WUI_TK_DSL_HAS_SDL3
    wui_tk::dialog::open("CxxModal");
#endif
    std::string field_text = "abc";

    assert(imm.begin_frame(ui_scene, wui_tk_rect2f_make(0.0f, 0.0f, 640.0f, 480.0f), &inp) == WUI_TK_OK);
    assert(imm.begin_named_slice("##cxx", wui_tk_rect2f_make(0.0f, 0.0f, 640.0f, 480.0f), true) != nullptr);
    (void)imm.primary_button("Apply");
    (void)imm.input_text("##fld", field_text);
#if WUI_TK_DSL_HAS_SDL3
    if (wui_tk::DialogScope dlg{ imm, "CxxModal", "Modal Title" }) {
        imm.text("Hello Cxx Modal");
    }
#endif
    assert(imm.end_slice() == WUI_TK_OK);
    assert(imm.end_frame() == WUI_TK_OK);

    wui_tk::CenteringAudit ca;
    assert(wui_tk::audit::centering_imm(imm, 1.0f, ca) == WUI_TK_OK);
    wui_tk::ButtonSizeAudit ba;
    assert(wui_tk::audit::buttons(imm, 1.0f, ba) == WUI_TK_OK);
#if WUI_TK_DSL_HAS_SDL3
    wui_tk::dialog::close();
    wui_tk::dialog::shutdown();
#endif
    wui_tk_imm_set_current(nullptr);

    const auto win_layout = wui_tk::chrome::resolve_layout(WUI_TK_PLATFORM_WINDOWS);
    assert(win_layout.style == WUI_TK_DECOR_WINDOWS);

    wui_tk::Script script;
    assert(script.parse("wait 0.0\nquit\n") == WUI_TK_OK);
    wui_tk::ScriptRunner runner(script);
    wui_tk_imm_input script_inp{};
    assert(runner.step(0.0, true, nullptr, script_inp) == WUI_TK_SCRIPT_RUNNING);
    assert(runner.step(0.0, true, nullptr, script_inp) == WUI_TK_SCRIPT_DONE);

#if WUI_TK_DSL_HAS_SDL3
    wui_tk::ResizePacer pacer;
    assert(pacer.can_schedule());
    wui_tk::HostSdl3 host;
    assert(host.raw()->window_focused == 0u);
    wui_tk::MenuPopup menu("##cxx_menu");
    assert(!menu.is_native() || menu.is_native());
#endif
}

static void test_imm_dsl_full_ergonomics(void) {
    using namespace wui_tk;

    /* Geometry, color, label splitting, primitives */
    const Vec2 a{ 3.0f, 4.0f };
    const Vec2 b{ 7.0f, 8.0f };
    const RectF r{ a, b };
    assert(r.GetWidth() == 4.0f && r.GetHeight() == 4.0f);
    assert(r.Contains(5.0f, 6.0f));
    const UiParsedLabel parsed = SplitUiLabel("Preset###preset_id");
    assert(parsed.Display == "Preset" && parsed.IdText == "preset_id" && parsed.GlobalScope);

    /* Theme, ThemeBuilder, Font helpers */
    const ThemePalette def_pal{};
    assert(def_pal == MakeThemePreset(ThemePresetId::Dark));
    std::string build_err;
    const auto custom = ThemeBuilder().Accent(PackRgba(96, 188, 132)).Build(&build_err);
    assert(custom.has_value() && build_err.empty());
    const uint64_t ep0 = Theme::GetEpoch();
    Theme::Set(*custom);
    assert(Theme::GetEpoch() > ep0);
    Theme::Apply(1.25f);
    assert(Theme::GetScale() == 1.25f);
    assert(Theme::GetFrameHeight() > 23.0f);
    ImmContext font_owner;
    assert(font_owner.init() == WUI_TK_OK);
    assert(Theme::GetCapCenter(UiFontRole::Regular, 14.0f) > 0.0f);
    assert(GetCapCenter(UiFontRole::Regular, 14.0f) == Theme::GetCapCenter(UiFontRole::Regular, 14.0f));
    Theme::Set(def_pal);
    Theme::Apply(1.0f);

    /* UiContext, UiSliceBuilder, Widgets, ScriptTargets, Audits, ImageTexture */
    UiContext ctx;
    UiContext *prev_ctx = GetCurrentUiContext();
    SetCurrentUiContext(&ctx);
    ctx.SetDisplaySize({ 960.0f, 640.0f }, 1.0f);
    ctx.SetMotionPreset(UiMotionPreset::Off);

    ImageTexture tex;
    const std::array<uint8_t, 16> rgba = {
        255, 0, 0, 255,  0, 255, 0, 255,
        0, 0, 255, 255,  255, 255, 255, 255
    };
    SetImageTextureRendererActive(false);
    assert(tex.Update(rgba.data(), 2, 2, 1u));
    assert(tex.GetWidth() == 2 && tex.GetHeight() == 2 && tex.GetTextureId() != 0u);

    EnableScriptTargets(true);

    std::string text_val = "hello";
    std::string hint_val;
    std::string multi_val = "line1";
    std::filesystem::path path_val = "/tmp/demo";
    float scrub_f = 12.0f;
    float scrub_f2[2] = { 1.0f, 2.0f };
    int scrub_i = 4;
    bool chk = false;
    bool section_open = true;
    int seg_idx = 0;
    float split_sz = 200.0f;
    ZoomScrollState zoom_st{};
    double v0 = 0.0;
    double v1 = 100.0;
#if WUI_TK_DSL_HAS_SDL3
    int menu_clicked_count = 0;
    bool escape_block = false;
    MenuPopup popup("##dsl_menu");

    OpenDialog("DslModal");
#endif

    for (int f = 0; f < 4; f++) {
        BeginScriptTargetsFrame();
        ctx.AddMousePosEvent(40.0f, 40.0f);
        if (f == 1) {
            ctx.AddKeyEvent(WUI_TK_KEY_ESCAPE, true);
        }
        ctx.BeginFrame(1.0f / 60.0f, static_cast<uint32_t>(100 + f * 16));

        StartButtonSizeAudit();
        UiSliceBuilder &builder = ctx.BeginSlice("##Root", RectF(0.0f, 0.0f, 960.0f, 640.0f), true);
        assert(&RequireActiveBuilder() == &builder);
        builder.AddSolidRect(RectF(8.0f, 8.0f, 120.0f, 32.0f), Theme::Surface(), 4.0f);
        builder.AddImage(tex, RectF(10.0f, 10.0f, 26.0f, 26.0f));
        const std::array<float, 4> peaks = { 0.2f, 0.8f, 0.4f, 0.1f };
        const uint32_t pk_off = ctx.UploadWaveformPeaks(&peaks, peaks);
        builder.AddWaveformRect(
            RectF(10.0f, 40.0f, 110.0f, 64.0f),
            UiWaveformDraw{ pk_off, 4u, 0.0f, 1.0f }, Theme::Waveform());

        if (Button("Apply##btn")) {
        }
        MarkScriptTarget("dsl.apply");
        SameLine();
        (void)PrimaryButton("Save");
        MarkScriptTarget("dsl", "save");
        SameLine();
        (void)IconButton("##ic", WUI_TK_ICON_CHECK, "Check");

        (void)Checkbox("Enabled", chk);
        (void)InputString("Name", text_val);
        (void)InputStringWithHint("##Filter", "Search", hint_val);
        (void)InputStringMultiline("##Multi", multi_val, { 200.0f, 50.0f });
        (void)InputPath("Path", path_val);
        (void)ScrubFloat("##W", "Width", scrub_f, 1.0f, 0.0f, 500.0f);
        (void)ScrubFloat2("##Pos", "Pos", scrub_f2, 1.0f, -100.0f, 100.0f);
        (void)ScrubInt("##Count", "Count", scrub_i, 1.0f, 0, 10);
        (void)HorizontalZoomScrollbar("##Zoom", builder, { 10.0f, 200.0f }, { 310.0f, 216.0f }, 100.0, 5.0, v0, v1, zoom_st);
        if (BeginLabeledCombo("##Cmb", "Mode##id", "Fast")) {
            (void)Selectable("Fast", true);
            EndCombo();
        }
        if (TreeFolderRow("##Dir", "Media", true)) {
        }
        (void)CollapsibleSection("##Sec", "Inspector", section_open);
        const std::array<const char *, 2> seg_labels = { "A", "B" };
        (void)SegmentedControl("##Seg", seg_labels, seg_idx, 120.0f);
        (void)Splitter("##Split", SplitterEdge{ SplitterAxis::X, 200.0f, 0.0f, 300.0f, 4.0f }, true, split_sz, 100.0f, 400.0f);
        if (BeginCard("##Card")) {
            TextUnformatted("Card text");
            EndCard();
        }
        const std::array<DialogButton, 2> dbtns = { {
            { "Cancel", false, true },
            { "OK", true, true }
        } };
        const std::array<const char *, 2> dtargets = { "dlg.cancel", "dlg.ok" };
        (void)DialogButtons(dbtns, 90.0f, nullptr, dtargets);

#if WUI_TK_DSL_HAS_SDL3
        /* Exercise lambda MenuPopup + submenu cleanup cleanly under LSan. */
        if (popup.BeginAt(f == 0)) {
            popup.Item("First", [&]() { menu_clicked_count++; }, "Ctrl+1");
            popup.Submenu("More", [&](MenuPopup &sub) {
                sub.Item("SubItem", [&]() { menu_clicked_count += 10; });
                sub.Separator();
                sub.Label("Section");
            });
            popup.Info("Read-only hint");
            popup.End();
        }
        if (f == 0) {
            ctx.CloseCurrentPopup();
        }

        if (f == 0 || f == 1) {
            DialogOptions opt{};
            opt.EscapeHandled = [&]() { return escape_block; };
            if (BeginDialog("DslModal", "DSL Modal", opt)) {
                UiContext *inside = GetCurrentUiContext();
                assert(inside != nullptr && inside->GetRawContext() != nullptr);
                BoldText("Dialog content");
                EndDialog();
            }
        }
#endif

        const ButtonSizeAudit b_audit = FinishButtonSizeAudit(1.0f);
        assert(b_audit.mismatched_count() == 0u);
        ctx.EndSlice();
        ctx.EndFrame();
        EndScriptTargetsFrame();
    }

#if WUI_TK_DSL_HAS_SDL3
    assert(menu_clicked_count == 0);
    assert(!IsDialogOpen("DslModal"));
#endif
    assert(FindScriptTarget("dsl.apply").has_value());
    assert(!ListScriptTargets().empty());
    const CenteringAudit c_audit = AuditUiScene(ctx, 1.0f);
    assert(c_audit.items().size() >= 1u);
    const UiWindowSceneView scene_view = ctx.BuildWindowSceneView(Theme::Background());
    assert(!scene_view.Instances.empty());
    assert(!scene_view.WaveformPeaks.empty());

#if WUI_TK_DSL_HAS_SDL3
    /* Exercise lambda MenuPopup (both clicked and unselected closures) cleanly under LSan. */
    MenuPopup click_menu("##click_menu");
    int clicked_a = 0;
    int unclicked_b = 0;
    Vec2 item_pos{ 0.0f, 0.0f };
    for (int f = 0; f < 3; f++) {
        if (f == 1) {
            ctx.AddMousePosEvent(item_pos.X, item_pos.Y);
            ctx.AddMouseButtonEvent(UiMouseButton::Left, true);
        } else if (f == 2) {
            ctx.AddMousePosEvent(item_pos.X, item_pos.Y);
            ctx.AddMouseButtonEvent(UiMouseButton::Left, false);
        }
        ctx.BeginFrame(1.0f / 60.0f, static_cast<uint32_t>(300 + f * 16));
        ctx.BeginSlice("##ClickSlice", RectF(0.0f, 0.0f, 400.0f, 300.0f), true);
        if (click_menu.BeginAt(f == 0)) {
            click_menu.Item("TriggerA", [&]() { clicked_a++; }, "Ctrl+A");
            const RectF r_item = GetLastItemRect();
            item_pos = r_item.GetCenter();
            click_menu.Item("UnusedB", [&]() { unclicked_b++; });
            click_menu.Submenu("Nested", [&](MenuPopup &sub) {
                sub.Item("NestedUnused", [&]() { unclicked_b++; });
            });
            click_menu.End();
        }
        ctx.EndSlice();
        ctx.EndFrame();
    }
    assert(clicked_a == 1);
    assert(unclicked_b == 0);
#endif

    /* Switch active C context to another context and verify GetCurrentUiContext() follows it. */
    ImmContext raw_alt;
    assert(raw_alt.init() == WUI_TK_OK);
    wui_tk_imm_set_current(raw_alt.raw());
    UiContext *alt_facade = GetCurrentUiContext();
    assert(alt_facade != nullptr && alt_facade->GetRawContext() == raw_alt.raw());
    wui_tk_imm_set_current(prev_ctx ? prev_ctx->GetRawContext() : nullptr);

    /* Motion/DSL animation classes smoke check */
    UiSpring2D s2d;
    s2d.Snap({ 0.0f, 0.0f });
    s2d.SetTarget({ 10.0f, 20.0f });
    assert(s2d.Step(1.0f / 60.0f, UiMotionPreset::Snappy));
    UiWidgetAnimTable tbl;
    tbl.BeginFrame(1u, 100u, UiMotionPreset::Snappy);
    UiInstance dsl_inst{};
    tbl.ApplyBoxColors(1u, Theme::Surface(), Theme::Border(), 100u, 180u, UiEasing::Linear, 0u, dsl_inst);
    tbl.BeginFrame(2u, 116u, UiMotionPreset::Snappy);
    tbl.ApplyBoxColors(1u, Theme::Accent(), Theme::BorderStrong(), 100u, 180u, UiEasing::Linear, 0u, dsl_inst);
    assert(tbl.HasActiveTransitions(140u));

#if WUI_TK_DSL_HAS_SDL3
    /* Chrome & WaylandResize C++ constructors on null SDL_Window in headless test */
    WindowChrome headless_chrome(nullptr, false);
    assert(!headless_chrome.IsCustom());
    WaylandResize headless_wr(nullptr, false);
    assert(!headless_wr.IsActive());
#endif
    const WindowDecorationLayout mac_layout = ResolveWindowDecorationLayout(HostPlatform::MacOS, {});
    assert(mac_layout.Style == WindowDecorationStyle::MacOS && mac_layout.OnLeft);

    tex.Release();
    AcknowledgeDestroyedImageTextures();
#if WUI_TK_DSL_HAS_SDL3
    ShutdownDialogs();
#endif
    wui_tk_script_targets_clear();
    EnableScriptTargets(false);
    SetCurrentUiContext(prev_ctx);
}

static void test_v002_autoedit_parity(void) {
    using namespace wui_tk;

    UiContext *prev_ctx = GetCurrentUiContext();
    UiContext ui;
    ui.SetDisplaySize({ 1280.0f, 800.0f }, 1.0f);
    const uint64_t font_epoch = GetFontFallbackEpoch();
    ui.SetDisplaySize({ 1280.0f, 800.0f }, 2.0f);
    assert(std::abs(ui.GetDevicePixelRatio() - 2.0f) < 1e-4f);
    assert(Theme::GetFontFallbackEpoch() > font_epoch);
    const Vec2 measured = Theme::MeasureText(UiFontRole::Regular, 13.0f, "Hello");
    assert(measured.X > 0.0f && measured.Y > 0.0f);
    assert(MeasureText(UiFontRole::Regular, 13.0f, "Hello").X == measured.X);
    /* Empty bytes fail attachment, which leaves the roles unchanged. */
    assert(AddEngineFont(UiFontRole::Bold, {}, 13.0f) == Theme::GetBoldFont());
    assert(AddEngineFont(UiFontRole::Icon, {}, 13.0f, UiFontSourceSettings{ true, true, {}, {} }) ==
           Theme::GetRegularFont());
    ui.SetDisplaySize({ 1280.0f, 800.0f }, 1.0f);
    ui.SetMotionPreset(UiMotionPreset::Snappy);
    SetCurrentUiContext(&ui);

    /* Theme::Set synchronizes active wui_tk_imm_current() immediately. */
    const ThemePalette high_contrast = MakeThemePreset(ThemePresetId::HighContrast);
    Theme::Set(high_contrast);
    assert(wui_tk_color_to_rgba32_le(wui_tk_imm_palette(ui.GetRawContext()).accent) ==
           Theme::Accent());

    /* Cached slice GlobalTransformBase, active transform lookup, ScrollState, and TextFieldState. */
    std::string field_val = "hello";
    UiId fld_id = 0;
    UiId child_id = 0;
    int playhead_local = -1;
    UiTransform active_xf_check{};

    for (int f = 0; f < 3; f++) {
        if (f == 2) {
            ui.AddTextInput("!");
        }
        ui.BeginFrame(1.0f / 60.0f, static_cast<uint32_t>(100 + f * 16));

        /* Frame 0..1 push 2 transforms in workspace.tools; Frame 2 pushes 3 transforms. */
        {
            UiSliceBuilder &tools = ui.BeginSlice("workspace.tools", RectF(0.0f, 0.0f, 240.0f, 800.0f), true);
            const int xcount = (f == 2) ? 3 : 2;
            for (int i = 0; i < xcount; i++) {
                UiTransform xf{};
                xf.TranslateX = static_cast<float>((i + 1) * 15);
                tools.PushTransform(xf);
                if (f == 0 && i == 0) {
                    active_xf_check = ui.GetTransformSlot(tools.GetCurrentTransformSlot());
                }
                tools.AddSolidRect(RectF(4.0f, 4.0f, 20.0f, 20.0f), Theme::Surface());
                tools.PopTransform();
            }
            ui.EndSlice();
        }
        assert(std::abs(active_xf_check.TranslateX - 15.0f) < 1e-3f);

        /* Cached workspace.timeline slice on Frame 1..2 preserves playhead transform at its shifted global offset. */
        {
            UiSliceBuilder &tl = ui.BeginSlice("workspace.timeline", RectF(240.0f, 0.0f, 1040.0f, 800.0f), f == 0);
            if (f == 0) {
                UiTransform ph{};
                ph.TranslateX = 222.0f;
                const uint8_t slot = tl.PushTransform(ph);
                playhead_local = static_cast<int>(slot) - static_cast<int>(tl.GetSliceTransformBase());
                assert(playhead_local == 0);
                tl.AddPlayheadCap({ 0.0f, 10.0f }, 10.0f, 12.0f, Theme::Accent());
                assert(tl.GetSlice().Bounds.GetWidth() == 800.0f);
                tl.PopTransform();
            } else {
                assert(tl.GetRawSlice()->dirty == 0u);
            }
            ui.EndSlice();
        }

        /* Third dynamic slice exercising ScrollState & TextFieldState write-through proxies. */
        {
            UiSliceBuilder &inspector = ui.BeginSlice("workspace.inspector", RectF(900.0f, 0.0f, 380.0f, 400.0f), true);
            fld_id = inspector.ResolveId("##SlotValue");
            child_id = inspector.ResolveId("##BrowserFiles");

            if (f == 2) {
                ui.SetFocusedFieldId(fld_id);
                UiTextFieldState &tstate = ui.GetTextFieldState(fld_id);
                tstate.CursorByte = field_val.size();
                tstate.SelectionAnchorByte = field_val.size();
                tstate.LastBlinkResetMs = 777u;
                ui.FlushPendingStateSync();
                assert(ui.GetTextFieldState(fld_id).LastBlinkResetMs == 777u);
                tstate.LastBlinkResetMs = ui.GetNowMs();
            }
            (void)InputString("##SlotValue", field_val);

            if (f == 1) {
                UiScrollState &scroll = ui.GetScrollState(child_id);
                scroll.ScrollY.SetTarget(90.0f);
                assert(ui.NeedsAnimationFrame());
            }
            if (ui.BeginChild("##BrowserFiles", { 200.0f, 50.0f }, false, true)) {
                inspector.Dummy({ 100.0f, 300.0f });
            }
            ui.EndChild();
            if (f == 2) {
                UiScrollState &scroll = ui.GetScrollState(child_id);
                scroll.ScrollX.Snap(0.0f);
                scroll.ScrollY.Snap(0.0f);
            }
            ui.EndSlice();
        }

        ui.EndFrame();

        const UiPanelSlice *tl_slice = ui.FindSlice("workspace.timeline");
        assert(tl_slice != nullptr);
        assert(tl_slice->Name == "workspace.timeline");
        const uint32_t expected_base = (f == 2) ? 4u : 3u;
        assert(tl_slice->GlobalTransformBase == expected_base);

        const UiWindowSceneView view = ui.BuildWindowSceneView(Theme::Background());
        const size_t resolved_playhead = static_cast<size_t>(tl_slice->GlobalTransformBase) +
            static_cast<size_t>(playhead_local);
        assert(resolved_playhead < view.Transforms.size());
        assert(std::abs(view.Transforms[resolved_playhead].TranslateX - 222.0f) < 1e-3f);
        assert(std::abs(ui.GetTransformSlot(static_cast<uint8_t>(resolved_playhead)).TranslateX - 222.0f) < 1e-3f);

        bool saw_timeline = false;
        bool saw_tools = false;
        for (const UiPanelSlice &s : ui.GetSlices()) {
            if (s.Name == "workspace.timeline") {
                saw_timeline = true;
                for (const UiInstance &inst : s.Instances) {
                    assert(inst.ClipSlot < view.ClipRects.size());
                    assert(inst.TransformSlot < view.Transforms.size());
                }
            }
            if (s.Name == "workspace.tools") {
                saw_tools = true;
            }
        }
        assert(saw_timeline && saw_tools);
    }

    assert(field_val == "hello!");
    const UiTextFieldState final_tstate = ui.GetTextFieldState(fld_id);
    assert(final_tstate.CursorByte == 6u);
    assert(final_tstate.SelectionAnchorByte == 6u);
    assert(final_tstate.LastBlinkResetMs == 132u);
    assert(std::abs(ui.GetScrollState(child_id).ScrollY.Position) < 1e-4f);

    /* SnapshotPendingImageTextures record wrapper & retirement lifecycle. */
    const bool prev_active = IsImageTextureRendererActive();
    SetImageTextureRendererActive(true);
    ImageTexture record_tex;
    const uint8_t white_px[4] = { 255u, 255u, 255u, 255u };
    assert(record_tex.Update(white_px, 1, 1, 9u));
    auto pending = SnapshotPendingImageTextures();
    bool saw_record = false;
    for (const UiTextureRecord &rec : pending) {
        if (rec.Get() == record_tex.Get()) {
            saw_record = true;
            assert(rec.Status() == UiTextureStatus::WantCreate);
            assert(rec.Width() == 1 && rec.Height() == 1);
            rec->id = 777u;
            rec->status = WUI_TK_UI_TEX_READY;
        }
    }
    assert(saw_record);
    assert(record_tex.GetTextureId() == 777u);
    record_tex.Release();
    auto pending_destroy = SnapshotPendingImageTextures();
    for (const UiTextureRecord &rec : pending_destroy) {
        if (rec.Id() == 777u && rec.Status() == UiTextureStatus::WantDestroy) {
            rec->id = 0u;
            rec->status = WUI_TK_UI_TEX_DESTROYED;
        }
    }
    pending.clear();
    pending_destroy.clear();
    AcknowledgeDestroyedImageTextures();
    SetImageTextureRendererActive(prev_active);

    Theme::Set(MakeThemePreset(ThemePresetId::Dark));
    SetCurrentUiContext(prev_ctx);
}

static void test_v002_popup_keys_and_double_click_regressions(void) {
    using namespace wui_tk;

    UiContext *prev_ctx = GetCurrentUiContext();
    UiContext ui;
    ui.SetDisplaySize({ 1280.0f, 800.0f }, 1.0f);
    ui.SetMotionPreset(UiMotionPreset::Off);
    SetCurrentUiContext(&ui);

    /* 1. Opening-frame popup click persistence at (131, 23) -> (131, 46). */
    for (int f = 0; f < 3; f++) {
        if (f == 1) {
            ui.AddMousePosEvent(131.0f, 23.0f);
            ui.AddMouseButtonEvent(UiMouseButton::Left, true);
        } else if (f == 2) {
            ui.AddMousePosEvent(131.0f, 23.0f);
            ui.AddMouseButtonEvent(UiMouseButton::Left, false);
        }
        ui.BeginFrame(1.0f / 60.0f, static_cast<uint32_t>(100 + f * 16));
        UiSliceBuilder &b = ui.BeginSlice("regression.titlebar", RectF(0.0f, 0.0f, 800.0f, 600.0f), true);
        const UiId btn_id = b.ResolveId("##menu.file.btn");
        b.SubmitItem(RectF(110.0f, 8.0f, 160.0f, 38.0f), btn_id, UiCursor::Hand);
        if (b.IsItemClicked(UiMouseButton::Left)) {
            ui.OpenPopup("menu.file", Vec2{ 131.0f, 46.0f });
        }
        if (BeginMenuPopup("menu.file")) {
            (void)MenuItemWidget("New Project", "Ctrl+N", false, true);
            EndMenuPopup();
        }
        ui.EndSlice();
        ui.EndFrame();

        if (f >= 1) {
            assert(ui.IsPopupOpen("menu.file"));
        }
    }

    /* 2. Synthetic Backspace (8u), Escape (27u), and KP_Enter (0x40000058u) translation & isolation. */
    std::string edit_text = "abc";
    UiId edit_id = 0;
    for (int f = 0; f < 4; f++) {
        if (f == 1) {
            ui.AddKeyEvent(8u, true); /* SDLK_BACKSPACE */
        } else if (f == 2) {
            ui.AddKeyEvent(0x40000058u, true); /* SDLK_KP_ENTER */
        } else if (f == 3) {
            ui.AddKeyEvent(27u, true); /* SDLK_ESCAPE */
        }
        ui.BeginFrame(1.0f / 60.0f, static_cast<uint32_t>(200 + f * 16));
        UiSliceBuilder &b = ui.BeginSlice("regression.keys", RectF(0.0f, 0.0f, 800.0f, 600.0f), true);
        edit_id = b.ResolveId("##BackBox");
        if (f == 1) {
            ui.SetFocusedFieldId(edit_id);
            UiTextFieldState &ts = ui.GetTextFieldState(edit_id);
            ts.CursorByte = edit_text.size();
            ts.SelectionAnchorByte = edit_text.size();
        }
        if (BeginMenuPopup("menu.file")) {
            (void)MenuItemWidget("KeepAlive", nullptr, false, true);
            EndMenuPopup();
        }
        (void)InputString("##BackBox", edit_text);
        ui.EndSlice();

        if (f == 1) {
            assert(ui.IsKeyPressed(8u));
            assert(!ui.IsKeyPressed(27u));
        } else if (f == 2) {
            assert(ui.IsKeyPressed(13u));
            assert(ui.IsKeyPressed(0x40000058u));
            assert(!ui.IsKeyPressed(8u));
        } else if (f == 3) {
            assert(ui.IsKeyPressed(27u));
            assert(!ui.IsKeyPressed(8u));
        }

        ui.EndFrame();
        if (f == 1 || f == 2) {
            assert(ui.IsPopupOpen("menu.file"));
        } else if (f == 3) {
            assert(!ui.IsPopupOpen("menu.file"));
        }
    }
    assert(edit_text == "ab");

    /* 3. Deferred double-click evaluation in BeginFrame(dtSeconds, nowMs). */
    ui.AddMousePosEvent(240.0f, 240.0f);
    ui.AddMouseButtonEvent(UiMouseButton::Left, true);
    ui.BeginFrame(1.0f / 60.0f, 1000u);
    assert(!ui.IsMouseDoubleClicked(UiMouseButton::Left));
    ui.EndFrame();

    ui.AddMouseButtonEvent(UiMouseButton::Left, false);
    ui.BeginFrame(1.0f / 60.0f, 1020u);
    assert(!ui.IsMouseDoubleClicked(UiMouseButton::Left));
    ui.EndFrame();

    /* +600 ms gap before next BeginFrame must NOT trigger double-click. */
    ui.AddMousePosEvent(240.0f, 240.0f);
    ui.AddMouseButtonEvent(UiMouseButton::Left, true);
    ui.BeginFrame(1.0f / 60.0f, 1620u);
    assert(ui.IsMouseClicked(UiMouseButton::Left));
    assert(!ui.IsMouseDoubleClicked(UiMouseButton::Left));
    ui.EndFrame();

    ui.AddMouseButtonEvent(UiMouseButton::Left, false);
    ui.BeginFrame(1.0f / 60.0f, 1640u);
    assert(!ui.IsMouseDoubleClicked(UiMouseButton::Left));
    ui.EndFrame();

    /* +40 ms after prior press (1660 - 1620 == 40 ms) MUST trigger double-click. */
    ui.AddMousePosEvent(240.0f, 240.0f);
    ui.AddMouseButtonEvent(UiMouseButton::Left, true);
    ui.BeginFrame(1.0f / 60.0f, 1660u);
    assert(ui.IsMouseDoubleClicked(UiMouseButton::Left));
    ui.EndFrame();

    SetCurrentUiContext(prev_ctx);
}

/* Named slices that begin while another slice is open grow the slice cache.
 * The open slice's builder must keep writing to its own slice afterward, and the
 * slice must still reach the frame scene. ASan reports a use-after-free here
 * when cache growth moves the open slice. */
static void test_open_slice_survives_slice_cache_growth(void) {
    using namespace wui_tk;
    UiContext *prev_ctx = GetCurrentUiContext();
    UiContext ui;
    ui.SetDisplaySize({400.0f, 300.0f}, 1.0f);
    SetCurrentUiContext(&ui);

    const RectF bounds{0.0f, 0.0f, 400.0f, 300.0f};
    const ColorRgba8 outer_color = PackRgba(30, 140, 200);
    ui.BeginFrame(1.0f / 60.0f, 100u);
    ui.BeginSlice("outer", bounds);
    for (int i = 0; i < 32; i++) {
        ui.BeginSlice("inner-" + std::to_string(i), bounds);
        ui.EndSlice();
    }
    RequireActiveBuilder().AddSolidRect(RectF{10.0f, 10.0f, 50.0f, 50.0f}, outer_color);
    ui.EndSlice();
    ui.EndFrame();

    const UiWindowSceneView scene = ui.BuildWindowSceneView(Theme::Background());
    size_t outer_rects = 0u;
    for (const UiInstance &instance : scene.Instances) {
        if (instance.FillTo == outer_color) {
            outer_rects++;
        }
    }
    assert(outer_rects == 1u);
    SetCurrentUiContext(prev_ctx);
}

/* Mirrors the autoedit contract "Popup slices draw above workspace slices in
 * submenu order": the window scene places workspace slice instances first,
 * then popup instances in open order, so painter's-algorithm rendering shows a
 * menu above the workspace and a submenu above the menu. */
static void test_popup_slices_draw_above_workspace_slices_in_submenu_order(void) {
    using namespace wui_tk;
    UiContext *prev_ctx = GetCurrentUiContext();
    UiContext ui;
    ui.SetDisplaySize({400.0f, 300.0f}, 1.0f);
    SetCurrentUiContext(&ui);

    const RectF bounds{0.0f, 0.0f, 400.0f, 300.0f};
    const RectF marker{100.0f, 100.0f, 120.0f, 120.0f};
    const ColorRgba8 workspace_color = PackRgba(50, 90, 150);
    const ColorRgba8 menu_color = PackRgba(110, 40, 30);
    const ColorRgba8 submenu_color = PackRgba(70, 180, 90);

    ui.BeginFrame(1.0f / 60.0f, 100u);
    for (int panel = 0; panel < 7; panel++) {
        ui.BeginSlice("panel-" + std::to_string(panel), bounds);
        ui.EndSlice();
    }
    ui.BeginSlice("toolbar", bounds);
    ui.OpenPopup("menu", Vec2{60.0f, 60.0f});
    assert(ui.BeginPopup("menu"));
    RequireActiveBuilder().AddSolidRect(marker, menu_color);
    ui.OpenPopup("submenu", Vec2{80.0f, 80.0f});
    assert(ui.BeginPopup("submenu"));
    RequireActiveBuilder().AddSolidRect(marker, submenu_color);
    ui.EndPopup();
    ui.EndPopup();
    ui.EndSlice();
    ui.BeginSlice("workspace", bounds).AddSolidRect(bounds, workspace_color);
    ui.EndSlice();
    ui.EndFrame();

    const UiWindowSceneView scene = ui.BuildWindowSceneView(Theme::Background());
    std::vector<ColorRgba8> colors;
    for (const UiInstance &instance : scene.Instances) {
        if (instance.FillTo == workspace_color || instance.FillTo == menu_color ||
            instance.FillTo == submenu_color) {
            colors.push_back(instance.FillTo);
        }
    }
    const std::vector<ColorRgba8> expected{workspace_color, menu_color, submenu_color};
    assert(colors == expected);

    /* A frame tooltip commits after the popup overlays and stays on top. */
    ui.BeginFrame(1.0f / 60.0f, 116u);
    ui.BeginSlice("workspace", bounds).AddSolidRect(bounds, workspace_color);
    ui.EndSlice();
    ui.OpenPopup("menu", Vec2{60.0f, 60.0f});
    assert(ui.BeginPopup("menu"));
    RequireActiveBuilder().AddSolidRect(marker, menu_color);
    ui.EndPopup();
    ui.SetTooltip("tip");
    ui.EndFrame();
    const UiWindowSceneView with_tip = ui.BuildWindowSceneView(Theme::Background());
    size_t last_menu = 0u;
    for (size_t i = 0u; i < with_tip.Instances.size(); i++) {
        if (with_tip.Instances[i].FillTo == menu_color) {
            last_menu = i;
        }
    }
    assert(last_menu != 0u);
    assert(with_tip.Instances.size() > last_menu + 1u);
    SetCurrentUiContext(prev_ctx);
}

/* Mirrors the autoedit contract "Dragging from empty workspace space leaves
 * button hover clear until release": after a press that lands on empty space
 * keeps the active id clear, moving the pointer over a button does not hover
 * it while the button is held, and releasing restores hover. */
static void
    test_dragging_from_empty_workspace_space_leaves_button_hover_clear_until_release(void) {
    using namespace wui_tk;
    UiContext *prev_ctx = GetCurrentUiContext();
    UiContext ui;
    ui.SetDisplaySize({400.0f, 300.0f}, 1.0f);
    SetCurrentUiContext(&ui);
    uint32_t now_ms = 100u;
    auto draw = [&]() {
        ui.BeginFrame(1.0f / 60.0f, now_ms);
        now_ms += 16u;
        auto &builder = ui.BeginSlice("workspace", {0.0f, 0.0f, 400.0f, 300.0f});
        builder.SetCursorScreenPos({80.0f, 80.0f});
        Button("Button", {100.0f, 28.0f});
        ui.EndSlice();
        ui.EndFrame();
    };

    ui.AddMousePosEvent(20.0f, 20.0f);
    draw();
    ui.AddMouseButtonEvent(UiMouseButton::Left, true);
    draw();
    assert(ui.GetActiveId() == 0);
    ui.AddMousePosEvent(100.0f, 90.0f);
    draw();
    assert(ui.GetHoveredId() == 0);
    ui.AddMouseButtonEvent(UiMouseButton::Left, false);
    draw();
    assert(ui.GetHoveredId() != 0);
    SetCurrentUiContext(prev_ctx);
}

#if WUI_TK_TEST_CXX_SDL3
/* SDL3 events must retain pointer position and held buttons on frames where no
 * new SDL event arrives, such as hover-animation or active-item redraw frames. */
static void test_sdl3_events_persist_hover_and_drag_across_idle_frames(void) {
    using namespace wui_tk;
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        return;
    }
    SDL_Window *window = SDL_CreateWindow("wui_tk_sdl3_test", 400, 300, SDL_WINDOW_HIDDEN);
    assert(window != nullptr);

    UiContext *prev_ctx = GetCurrentUiContext();
    {
        UiContext ui;
        ui.SetWindow(window, 1u);
        ui.SetDisplaySize({400.0f, 300.0f}, 1.0f);
        SetCurrentUiContext(&ui);

        float scrub_val = 10.0f;
        RectF btn_rect{};
        RectF scrub_rect{};
        uint32_t now_ms = 100u;

        auto draw = [&]() {
            ui.BeginFrame(1.0f / 60.0f, now_ms);
            now_ms += 16u;
            auto &builder = ui.BeginSlice("workspace", {0.0f, 0.0f, 400.0f, 300.0f});
            builder.SetCursorScreenPos({80.0f, 40.0f});
            (void)Button("Action", {100.0f, 28.0f});
            btn_rect = builder.GetLastItemRect();

            builder.SetCursorScreenPos({80.0f, 100.0f});
            builder.SetNextItemWidth(120.0f);
            (void)ScrubFloat("##Value", "", scrub_val, 1.0f, 0.0f, 200.0f, "%.1f");
            scrub_rect = builder.GetLastItemRect();
            ui.EndSlice();
            ui.EndFrame();
        };

        auto push_motion = [&](float x, float y) {
            SDL_Event ev{};
            ev.type = SDL_EVENT_MOUSE_MOTION;
            ev.motion.x = x;
            ev.motion.y = y;
            ui.ProcessSdlEvent(ev);
        };
        auto push_button = [&](bool down, float x, float y) {
            SDL_Event ev{};
            ev.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
            ev.button.button = SDL_BUTTON_LEFT;
            ev.button.clicks = 1u;
            ev.button.x = x;
            ev.button.y = y;
            ui.ProcessSdlEvent(ev);
        };

        /* Populate hit boxes. */
        draw();

        /* Hover the button, then render an idle frame with zero new SDL events. */
        const float bx = (btn_rect.MinX + btn_rect.MaxX) * 0.5f;
        const float by = (btn_rect.MinY + btn_rect.MaxY) * 0.5f;
        push_motion(bx, by);
        draw();
        const UiId btn_hover_id = ui.GetHoveredId();
        assert(btn_hover_id != 0u);
        assert(std::fabs(ui.GetInput().MousePos.X - bx) < 0.5f);
        assert(std::fabs(ui.GetInput().MousePos.Y - by) < 0.5f);

        draw();
        assert(std::fabs(ui.GetInput().MousePos.X - bx) < 0.5f);
        assert(std::fabs(ui.GetInput().MousePos.Y - by) < 0.5f);
        assert(ui.GetHoveredId() == btn_hover_id);

        /* Press the scrub box, render an idle redraw frame, then drag right. */
        const float sx = (scrub_rect.MinX + scrub_rect.MaxX) * 0.5f;
        const float sy = (scrub_rect.MinY + scrub_rect.MaxY) * 0.5f;
        push_motion(sx, sy);
        draw();
        push_button(true, sx, sy);
        draw();
        const UiId scrub_active_id = ui.GetActiveId();
        assert(scrub_active_id != 0u);
        assert(ui.IsMouseDown(UiMouseButton::Left));

        draw();
        assert(ui.IsMouseDown(UiMouseButton::Left));
        assert(ui.GetActiveId() == scrub_active_id);

        push_motion(sx + 40.0f, sy);
        draw();
        assert(ui.IsMouseDown(UiMouseButton::Left));
        assert(ui.IsMouseDragging(UiMouseButton::Left, 2.0f));
        assert(ui.GetActiveId() == scrub_active_id);
        assert(scrub_val > 10.0f);

        /* Release ends the drag cleanly. */
        push_button(false, sx + 40.0f, sy);
        draw();
        assert(!ui.IsMouseDown(UiMouseButton::Left));
        assert(ui.GetActiveId() == 0u);
    }
    SetCurrentUiContext(prev_ctx);
    SDL_DestroyWindow(window);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}
#endif

int main(void) {
    test_slice_conversions();
    test_raii_arena_and_pool();
    test_scene_slice_and_c_umbrella();
    test_v002_cxx_bindings();
    test_imm_dsl_full_ergonomics();
    test_v002_autoedit_parity();
    test_v002_popup_keys_and_double_click_regressions();
    test_open_slice_survives_slice_cache_growth();
    test_popup_slices_draw_above_workspace_slices_in_submenu_order();
    test_dragging_from_empty_workspace_space_leaves_button_hover_clear_until_release();
#if WUI_TK_TEST_CXX_SDL3
    test_sdl3_events_persist_hover_and_drag_across_idle_frames();
#endif
    /* Immediate-mode contexts create the shared font system; the font session ends
     * here and releases it and its fontconfig reference before exit. */
    wui_tk_font_done();
    return 0;
}
