/* C++20 FFI smoke tests for wui_tk/cxx.hpp and wui_tk/wui_tk.h. */

#include "wui_tk/cxx.hpp"
#include "wui_tk/icons.h"
#include "wui_tk/wui_tk.h"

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
    Theme::LoadFonts();
    assert(Theme::GetCapCenter(UiFontRole::Regular, 14.0f) > 0.0f);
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
    int menu_clicked_count = 0;
    bool escape_block = false;
    MenuPopup popup("##dsl_menu");

    OpenDialog("DslModal");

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

        const ButtonSizeAudit b_audit = FinishButtonSizeAudit(1.0f);
        assert(b_audit.mismatched_count() == 0u);
        ctx.EndSlice();
        ctx.EndFrame();
        EndScriptTargetsFrame();
    }

    assert(menu_clicked_count == 0);
    assert(!IsDialogOpen("DslModal"));
    assert(FindScriptTarget("dsl.apply").has_value());
    assert(!ListScriptTargets().empty());
    const CenteringAudit c_audit = AuditUiScene(ctx, 1.0f);
    assert(c_audit.items().size() >= 1u);
    const UiWindowSceneView scene_view = ctx.BuildWindowSceneView(Theme::Background());
    assert(!scene_view.Instances.empty());
    assert(!scene_view.WaveformPeaks.empty());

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

    /* Chrome & WaylandResize C++ constructors on null SDL_Window in headless test */
    WindowChrome headless_chrome(nullptr, false);
    assert(!headless_chrome.IsCustom());
    WaylandResize headless_wr(nullptr, false);
    assert(!headless_wr.IsActive());
    const WindowDecorationLayout mac_layout = ResolveWindowDecorationLayout(HostPlatform::MacOS, {});
    assert(mac_layout.Style == WindowDecorationStyle::MacOS && mac_layout.OnLeft);

    tex.Release();
    AcknowledgeDestroyedImageTextures();
    ShutdownDialogs();
    wui_tk_script_targets_clear();
    EnableScriptTargets(false);
    SetCurrentUiContext(prev_ctx);
}

int main(void) {
    test_slice_conversions();
    test_raii_arena_and_pool();
    test_scene_slice_and_c_umbrella();
    test_v002_cxx_bindings();
    test_imm_dsl_full_ergonomics();
    return 0;
}
