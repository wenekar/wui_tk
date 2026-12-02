/* Unit tests for wui_tk scene/palette/anim/shadow layer under ASan and UBSan. */

#include "wui_tk/anim.h"
#include "wui_tk/palette.h"
#include "wui_tk/scene.h"

#include "scene/internal.h"
#include "scene/shadow.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static void test_xform_zero_init(void) {
    wui_tk_xform xf = {0};
    assert(fabsf(wui_tk_xform_opacity(xf) - 1.0f) < 1e-6f);

    wui_tk_vec2f p = wui_tk_vec2f_make(42.5f, -17.25f);
    wui_tk_vec2f q = wui_tk_xform_apply(xf, p);
    assert(fabsf(q.x - p.x) < 1e-6f && fabsf(q.y - p.y) < 1e-6f);

    wui_tk_vec2f inv = wui_tk_xform_inverse_apply(xf, q);
    assert(fabsf(inv.x - p.x) < 1e-6f && fabsf(inv.y - p.y) < 1e-6f);

    wui_tk_xform tr = wui_tk_xform_translate(10.0f, -5.0f);
    wui_tk_xform sc = wui_tk_xform_scale(2.0f, 3.0f);
    wui_tk_xform comp = wui_tk_xform_compose(tr, sc);
    wui_tk_vec2f r = wui_tk_xform_apply(comp, wui_tk_vec2f_make(4.0f, 5.0f));
    assert(fabsf(r.x - 18.0f) < 1e-5f);
    assert(fabsf(r.y - 10.0f) < 1e-5f);
    wui_tk_vec2f back = wui_tk_xform_inverse_apply(comp, r);
    assert(fabsf(back.x - 4.0f) < 1e-4f && fabsf(back.y - 5.0f) < 1e-4f);
}

static void test_palette_presets_and_validation(void) {
    const wui_tk_theme_preset presets[4] = {
        WUI_TK_THEME_DARK,
        WUI_TK_THEME_MIDNIGHT,
        WUI_TK_THEME_HIGH_CONTRAST,
        WUI_TK_THEME_LIGHT
    };
    for (int i = 0; i < 4; i++) {
        wui_tk_palette p = wui_tk_palette_preset(presets[i]);
        wui_tk_str err = {0};
        wui_tk_status st = wui_tk_palette_validate(&p, &err);
        assert(st == WUI_TK_OK);
        assert(wui_tk_str_is_empty(err));
    }

    /* Preset name round-trip & poisoned empty parse */
    wui_tk_theme_preset parsed = WUI_TK_THEME_DARK;
    assert(wui_tk_theme_preset_parse(WUI_TK_LIT("  LIGHT "), &parsed));
    assert(parsed == WUI_TK_THEME_LIGHT);
    assert(wui_tk_theme_preset_parse(WUI_TK_LIT("high_contrast"), &parsed));
    assert(parsed == WUI_TK_THEME_HIGH_CONTRAST);
    assert(!wui_tk_theme_preset_parse(wui_tk_str_from((const char *)(uintptr_t)0x1u, 0u), &parsed));

    /* Reject low-contrast text_muted */
    wui_tk_palette bad = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    bad.text_muted = wui_tk_rgb(55, 55, 58);
    wui_tk_str reason = {0};
    assert(wui_tk_palette_validate(&bad, &reason) == WUI_TK_ERR_VALIDATION);
    assert(!wui_tk_str_is_empty(reason));

    /* Reject low-contrast border_strong */
    bad = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    bad.border_strong = wui_tk_rgb(52, 52, 55);
    assert(wui_tk_palette_validate(&bad, &reason) == WUI_TK_ERR_VALIDATION);

    /* Reject non-monotonic surface elevation */
    bad = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    bad.surface = bad.background;
    assert(wui_tk_palette_validate(&bad, &reason) == WUI_TK_ERR_VALIDATION);

    /* Reject low-contrast clip color */
    bad = wui_tk_palette_preset(WUI_TK_THEME_LIGHT);
    bad.clip_full = wui_tk_rgb(230, 230, 230);
    assert(wui_tk_palette_validate(&bad, &reason) == WUI_TK_ERR_VALIDATION);

    /* Metrics */
    wui_tk_metrics m1 = wui_tk_metrics_default(1.0f);
    assert(fabsf(m1.small_size - 12.0f) < 1e-5f);
    assert(fabsf(m1.body_size - 13.0f) < 1e-5f);
    assert(fabsf(m1.title_size - 16.0f) < 1e-5f);
    assert(fabsf(m1.hero_size - 24.0f) < 1e-5f);
    assert(fabsf(wui_tk_metrics_frame_height(&m1) - 23.0f) < 1e-5f);
    wui_tk_metrics m2 = wui_tk_metrics_default(2.0f);
    assert(fabsf(wui_tk_metrics_frame_height(&m2) - 46.0f) < 1e-5f);
}

static void test_animations_and_springs(void) {
    assert(fabsf(wui_tk_easing_eval(WUI_TK_EASING_LINEAR, 0.25f) - 0.25f) < 1e-5f);
    assert(fabsf(wui_tk_easing_eval(WUI_TK_EASING_EASE_OUT_CUBIC, 1.0f) - 1.0f) < 1e-5f);
    assert(wui_tk_easing_eval(WUI_TK_EASING_SPRING_BOUNCY, 0.5f) > 0.9f);

    wui_tk_spring_state s = {0};
    wui_tk_spring_snap(&s, 0.0f);
    wui_tk_spring_set_target(&s, 100.0f);
    assert(!wui_tk_spring_is_settled(&s, 0.25f));

    for (int step = 0; step < 120; step++) {
        wui_tk_spring_step_preset(&s, WUI_TK_MOTION_SNAPPY, false, 1.0f / 60.0f, 0.1f);
    }
    assert(wui_tk_spring_is_settled(&s, 0.1f));
    assert(fabsf(s.position - 100.0f) < 1e-4f);

    wui_tk_spring_set_target(&s, 200.0f);
    assert(!wui_tk_spring_step_preset(&s, WUI_TK_MOTION_OFF, false, 1.0f / 60.0f, 0.1f));
    assert(fabsf(s.position - 200.0f) < 1e-4f);

    wui_tk_color_anim ca = {0};
    wui_tk_color_anim_retarget(&ca, wui_tk_rgb(0, 0, 0), 100u, 0u, WUI_TK_EASING_LINEAR);
    wui_tk_color_anim_retarget(&ca, wui_tk_rgb(200, 100, 50), 100u, 100u, WUI_TK_EASING_LINEAR);
    assert(wui_tk_color_anim_is_active(&ca, 150u));
    wui_tk_color mid = wui_tk_color_anim_sample(&ca, 150u);
    assert(mid.r >= 99 && mid.r <= 101 && mid.g >= 49 && mid.g <= 51);
    assert(!wui_tk_color_anim_is_active(&ca, 200u));
}

static void test_scene_and_slice_commit_translated(void) {
    assert(sizeof(wui_tk_instance) == 64u);

    wui_tk_slice slice = {0};
    assert(wui_tk_slice_reset(&slice, wui_tk_rect2f_make(0.0f, 0.0f, 300.0f, 400.0f)) == WUI_TK_OK);

    /* Push clip and transform inside slice */
    assert(wui_tk_slice_push_clip(&slice, wui_tk_rect2f_make(10.0f, 10.0f, 200.0f, 150.0f), true) == WUI_TK_OK);
    assert(wui_tk_slice_push_xform(&slice, wui_tk_xform_translate(5.0f, 8.0f), true) == WUI_TK_OK);

    const float radii[4] = { 6.0f, 6.0f, 2.0f, 2.0f };
    assert(wui_tk_slice_add_rounded_rect_radii(
        &slice, wui_tk_rect2f_make(20.0f, 30.0f, 100.0f, 40.0f),
        wui_tk_rgb(40, 80, 160), radii, wui_tk_rgb(200, 200, 200), 1.0f) == WUI_TK_OK);
    assert(wui_tk_slice_add_circle(
        &slice, wui_tk_vec2f_make(50.0f, 50.0f), 12.0f, wui_tk_rgb(255, 0, 0)) == WUI_TK_OK);
    assert(wui_tk_slice_add_shadow(
        &slice, wui_tk_rect2f_make(20.0f, 30.0f, 100.0f, 40.0f), 6.0f, 8.0f, wui_tk_rgba(0, 0, 0, 128)) == WUI_TK_OK);
    assert(wui_tk_slice_add_chevron(
        &slice, wui_tk_vec2f_make(12.0f, 12.0f), 10.0f, 90.0f, wui_tk_rgb(255, 255, 255), 1.5f) == WUI_TK_OK);
    assert(wui_tk_slice_add_spinner(
        &slice, wui_tk_vec2f_make(80.0f, 80.0f), 10.0f, 2.0f, wui_tk_rgb(89, 159, 255)) == WUI_TK_OK);
    assert(wui_tk_slice_add_playhead_cap(
        &slice, wui_tk_vec2f_make(100.0f, 0.0f), 12.0f, 14.0f, wui_tk_rgb(255, 96, 96)) == WUI_TK_OK);
    assert(wui_tk_slice_add_linear_gradient(
        &slice, wui_tk_rect2f_make(0.0f, 0.0f, 50.0f, 20.0f),
        wui_tk_vec2f_make(0.0f, 0.0f), wui_tk_vec2f_make(50.0f, 0.0f),
        wui_tk_rgb(0, 0, 0), wui_tk_rgb(255, 255, 255)) == WUI_TK_OK);
    assert(wui_tk_slice_add_radial_gradient(
        &slice, wui_tk_rect2f_make(0.0f, 0.0f, 50.0f, 50.0f),
        wui_tk_vec2f_make(25.0f, 25.0f), 25.0f,
        wui_tk_rgb(255, 255, 0), wui_tk_rgba(255, 255, 0, 0)) == WUI_TK_OK);

    const wui_tk_vec2f poly[3] = {
        { 0.0f, 0.0f }, { 20.0f, 0.0f }, { 10.0f, 20.0f }
    };
    assert(wui_tk_slice_add_path(&slice, poly, 3u, true, true, 1.0f, wui_tk_rgb(0, 255, 0)) == WUI_TK_OK);

    wui_tk_waveform_draw wf = { 100u, 512u, 0.0f, 4.0f };
    assert(wui_tk_slice_add_waveform(
        &slice, wui_tk_rect2f_make(0.0f, 100.0f, 120.0f, 30.0f),
        wf, wui_tk_rgb(122, 192, 161), 1.0f) == WUI_TK_OK);

    assert(wui_tk_slice_add_text_run(
        &slice, wui_tk_rect2f_make(10.0f, 10.0f, 100.0f, 20.0f),
        WUI_TK_LIT("Timeline"), WUI_TK_FONT_BOLD, 14.0f, 0.0f, wui_tk_rgb(232, 233, 235)) == WUI_TK_OK);

    /* Poisoned empty text run must be ignored safely */
    assert(wui_tk_slice_add_text_run(
        &slice, wui_tk_rect2f_make(0, 0, 10, 10),
        wui_tk_str_from((const char *)(uintptr_t)0x1u, 0u),
        WUI_TK_FONT_REGULAR, 14.0f, 0.0f, wui_tk_rgb(255, 255, 255)) == WUI_TK_OK);

    wui_tk_image_handle img_h = { 3u, 1u };
    assert(wui_tk_slice_add_image(
        &slice, wui_tk_rect2f_make(0, 0, 32, 32), img_h,
        wui_tk_rect2f_make(0, 0, 1, 1), wui_tk_rgb(255, 255, 255), 4.0f, true) == WUI_TK_OK);
    assert(wui_tk_slice_add_external_image(
        &slice, wui_tk_rect2f_make(32, 0, 32, 32), WUI_TK_TEX_SLOT_PROGRAM_MONITOR, 0u,
        wui_tk_rect2f_make(0, 0, 1, 1), wui_tk_rgb(255, 255, 255), 0.0f, false) == WUI_TK_OK);
    /* An image draw names its image index; an external draw names only its slot. */
    const wui_tk_instance *img_inst = &slice.instances[slice.instance_count - 2u];
    const wui_tk_instance *ext_inst = &slice.instances[slice.instance_count - 1u];
    assert(img_inst->anim_start_ms == img_h.index);
    assert(ext_inst->anim_start_ms == 0u);
    assert(wui_tk_unpack_texture_slot(ext_inst->easing_and_texture) == WUI_TK_TEX_SLOT_PROGRAM_MONITOR);

    assert(wui_tk_slice_pop_xform(&slice) == WUI_TK_OK);
    assert(wui_tk_slice_pop_clip(&slice) == WUI_TK_OK);
    assert(wui_tk_slice_is_valid(&slice));

    /* Commit translated into scene twice at different offsets without modifying slice */
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, 1280.0f, 800.0f)) == WUI_TK_OK);
    assert(wui_tk_slice_commit_translated(
        &scene, &slice, wui_tk_vec2f_make(100.0f, 200.0f),
        wui_tk_rect2f_make(100.0f, 200.0f, 300.0f, 400.0f)) == WUI_TK_OK);
    assert(wui_tk_scene_is_valid(&scene));
    assert(scene.op_count == slice.op_count);
    assert(scene.instance_count == slice.instance_count);

    /* Verify translated clip and composed transform offsets */
    uint16_t rect_xform_slot = scene.ops[2].xform_slot;
    uint16_t rect_clip_slot = scene.ops[2].clip_slot;
    assert(rect_xform_slot > 0u && rect_xform_slot < scene.xform_count);
    assert(rect_clip_slot > 0u && rect_clip_slot < scene.clip_count);
    /* Slice pushed translate(5, 8) and commit translated by (100, 200) -> (105, 208) */
    assert(fabsf(scene.xforms[rect_xform_slot].dx - 105.0f) < 1e-5f);
    assert(fabsf(scene.xforms[rect_xform_slot].dy - 208.0f) < 1e-5f);
    /* Slice pushed clip(10, 10, 200, 150) intersected with slice bounds and translated by (100, 200) */
    assert(fabsf(scene.clips[rect_clip_slot].min_x - 110.0f) < 1e-5f);
    assert(fabsf(scene.clips[rect_clip_slot].min_y - 210.0f) < 1e-5f);
    assert(fabsf(scene.clips[rect_clip_slot].max_x - 310.0f) < 1e-5f);
    assert(fabsf(scene.clips[rect_clip_slot].max_y - 360.0f) < 1e-5f);

    /* Verify text lookup in committed scene */
    bool found_text = false;
    for (uint32_t i = 0; i < scene.op_count; i++) {
        if (scene.ops[i].kind == WUI_TK_OP_TEXT_RUN) {
            wui_tk_str t = wui_tk_scene_op_text(&scene, &scene.ops[i]);
            assert(wui_tk_str_eq(t, WUI_TK_LIT("Timeline")));
            found_text = true;
        }
    }
    assert(found_text);

    /* Second translated commit tests waveform/text/point offset rebasing */
    assert(wui_tk_slice_commit_translated(
        &scene, &slice, wui_tk_vec2f_make(0.0f, -50.0f),
        wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f)) == WUI_TK_OK);
    assert(scene.waveform_count == 2u);
    assert(scene.instances[scene.instance_count - 3u].uv_min_x == 1u);

    /* Verify shadow mask cache and scalar shadow box alpha evaluator. */
    const wui_tk_shadow_mask *sm = wui_tk_shadow_mask_shape(6, 12);
    assert(sm != NULL && sm->extent == wui_tk_shadow_extent(12));
    assert(wui_tk_shadow_coverage(sm, wui_tk_rect2i_make(0, 0, 100, 60), wui_tk_vec2i_make(50, 30)) > 200u);
    assert(wui_tk_shadow_box_alpha(wui_tk_rect2i_make(10, 10, 80, 40), 6, 12, wui_tk_vec2i_make(50, 30)) > 200u);
    assert(wui_tk_shadow_box_alpha(wui_tk_rect2i_make(10, 10, 80, 40), 6, 12, wui_tk_vec2i_make(200, 200)) < 5u);
    wui_tk_shadow_cache_destroy();

    /* Stack underflow marks scene invalid */
    assert(wui_tk_scene_pop_clip(&scene) == WUI_TK_ERR_INVALID_ARG);
    assert(!wui_tk_scene_is_valid(&scene));

    wui_tk_scene_destroy(&scene);
    wui_tk_slice_destroy(&slice);
}

static void test_palette_builder_and_theme_state(void) {
    /* Default builder must match Dark preset field by field. */
    wui_tk_palette_builder b = {0};
    wui_tk_palette_builder_init(&b, NULL);
    wui_tk_palette built = {0};
    wui_tk_str err = {0};
    assert(wui_tk_palette_builder_build(&b, &built, &err) == WUI_TK_OK);
    wui_tk_palette expected_dark = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    assert(memcmp(&built, &expected_dark, sizeof(wui_tk_palette)) == 0);

    /* Accent derives hover, soft, and marked_range unless overridden explicitly. */
    wui_tk_color custom_accent = wui_tk_rgba(96, 188, 132, 255);
    wui_tk_palette_builder_init(&b, NULL);
    wui_tk_palette_builder_accent(&b, custom_accent);
    wui_tk_palette derived = {0};
    assert(wui_tk_palette_builder_build(&b, &derived, &err) == WUI_TK_OK);
    assert(wui_tk_color_eq(derived.accent, custom_accent));
    assert(!wui_tk_color_eq(derived.accent_hover, expected_dark.accent_hover));
    assert(derived.accent_soft.a < 255u);
    assert(derived.marked_range.a < 255u);

    wui_tk_color explicit_hover = wui_tk_rgba(148, 224, 176, 255);
    wui_tk_color explicit_soft = wui_tk_rgba(96, 188, 132, 42);
    wui_tk_color explicit_marked = wui_tk_rgba(96, 188, 132, 76);
    wui_tk_palette_builder_accent_derived(&b, explicit_hover, explicit_soft, explicit_marked);
    wui_tk_palette overridden = {0};
    assert(wui_tk_palette_builder_build(&b, &overridden, NULL) == WUI_TK_OK);
    assert(wui_tk_color_eq(overridden.accent_hover, explicit_hover));
    assert(wui_tk_color_eq(overridden.accent_soft, explicit_soft));
    assert(wui_tk_color_eq(overridden.marked_range, explicit_marked));

    /* Reject inverted surfaces, bright field, weak borders, and pastel clip/label colors. */
    wui_tk_palette_builder_init(&b, NULL);
    wui_tk_palette_builder_surfaces(&b, wui_tk_rgb(35, 35, 37), wui_tk_rgb(24, 24, 26), wui_tk_rgb(39, 39, 41));
    assert(wui_tk_palette_builder_build(&b, &built, &err) == WUI_TK_ERR_VALIDATION);

    wui_tk_palette_builder_init(&b, NULL);
    wui_tk_palette_builder_field(&b, expected_dark.surface);
    assert(wui_tk_palette_builder_build(&b, &built, &err) == WUI_TK_ERR_VALIDATION);

    wui_tk_palette_builder_init(&b, NULL);
    wui_tk_palette_builder_clip_colors(&b, wui_tk_rgb(220, 228, 235),
        expected_dark.clip_split, expected_dark.clip_material, expected_dark.clip_sequence, expected_dark.clip_audio);
    assert(wui_tk_palette_builder_build(&b, &built, &err) == WUI_TK_ERR_VALIDATION);

    wui_tk_palette_builder_init(&b, NULL);
    wui_tk_palette_builder_color_label(&b, 4u, wui_tk_rgb(220, 228, 235));
    assert(wui_tk_palette_builder_build(&b, &built, &err) == WUI_TK_ERR_VALIDATION);

    /* Active process-wide theme state and monotonic epochs. */
    uint64_t e0 = wui_tk_theme_epoch();
    wui_tk_theme_apply_preset(WUI_TK_THEME_MIDNIGHT);
    uint64_t e1 = wui_tk_theme_epoch();
    assert(e1 > e0);
    assert(wui_tk_theme_apply_palette(&overridden, &err) == WUI_TK_OK);
    uint64_t e2 = wui_tk_theme_epoch();
    assert(e2 > e1);
    wui_tk_palette cur = wui_tk_theme_get();
    assert(wui_tk_color_eq(cur.accent, custom_accent));

    wui_tk_theme_set_scale(1.5f);
    assert(fabsf(wui_tk_theme_scale() - 1.5f) < 1e-5f);
    assert(fabsf(wui_tk_theme_px(10.0f) - 15.0f) < 1e-5f);
    /* round(13 * 1.5) + 2 * round(5 * 1.5) = 20 + 16 = 36. */
    assert(fabsf(wui_tk_theme_frame_height() - 36.0f) < 0.5f);
    assert(fabsf(wui_tk_theme_metrics().scale - 1.5f) < 1e-5f);

    /* Restore default global theme state for subsequent tests. */
    wui_tk_theme_apply_preset(WUI_TK_THEME_DARK);
    wui_tk_theme_set_scale(1.0f);
}

static void test_anim_table_and_meter_ballistics(void) {
    wui_tk_anim_table table = {0};
    wui_tk_anim_table_init(&table);

    wui_tk_anim_table_begin_frame(&table, 1u, 100u, WUI_TK_MOTION_SNAPPY);
    wui_tk_id box_id = 42u;
    wui_tk_instance inst = {0};
    wui_tk_anim_table_apply_box_colors(
        &table, box_id, wui_tk_rgb(20, 40, 60), wui_tk_rgb(100, 120, 140),
        120u, 200u, WUI_TK_EASING_EASE_OUT_CUBIC, 0u, &inst);

    /* First frame snaps immediately; second frame with a new target starts active transition. */
    wui_tk_anim_table_begin_frame(&table, 2u, 116u, WUI_TK_MOTION_SNAPPY);
    wui_tk_anim_table_apply_box_colors(
        &table, box_id, wui_tk_rgb(200, 220, 240), wui_tk_rgb(255, 255, 255),
        120u, 200u, WUI_TK_EASING_EASE_OUT_CUBIC, 0u, &inst);
    assert(wui_tk_anim_table_has_active_transitions(&table, 150u));
    assert(wui_tk_anim_table_latest_end_ms(&table) >= 236u);

    wui_tk_anim_table_apply_spatial_glide(
        &table, box_id, 50.0f, 80.0f, 120u, 200u, false, 0u, &inst);
    wui_tk_anim_table_apply_rotation(
        &table, box_id, 90.0f, 120u, 200u, &inst);
    wui_tk_color txt_col = wui_tk_anim_table_animate_text_color(
        &table, box_id, wui_tk_rgb(240, 240, 240), 120u, 200u);
    assert(txt_col.a == 255u);

    /* Advance past transition completion and prune stale slots cleanly. */
    wui_tk_anim_table_begin_frame(&table, 20u, 600u, WUI_TK_MOTION_SNAPPY);
    assert(!wui_tk_anim_table_has_active_transitions(&table, 600u));
    wui_tk_anim_table_prune_stale(&table, 4u);
    wui_tk_anim_table_clear(&table);
    wui_tk_anim_table_destroy(&table);

    /* Audio meter ballistics: spike, clip latch, hold decay, and clip reset. */
    wui_tk_meter_ballistics meter = {0};
    wui_tk_meter_ballistics_update(&meter, 1.25f, 1.0f / 60.0f);
    assert(meter.clipped != 0u);
    assert(meter.peak_hold_linear > 0.5f);
    assert(wui_tk_meter_ballistics_is_animating(&meter, 0.0f));
    for (int i = 0; i < 20; i++) {
        wui_tk_meter_ballistics_update(&meter, 0.0f, 0.1f);
    }
    assert(meter.peak_hold_linear < 0.5f);
    wui_tk_meter_ballistics_reset_clip(&meter);
    assert(meter.clipped == 0u);
}

static void test_textured_tracking_fast_commit_and_batch_instances(void) {
    wui_tk_rect2f bounds = wui_tk_rect2f_make(0.0f, 0.0f, 640.0f, 480.0f);
    wui_tk_scene scene = {0};
    wui_tk_slice slice = {0};
    assert(wui_tk_scene_reset(&scene, bounds) == WUI_TK_OK);
    assert(wui_tk_slice_reset(&slice, bounds) == WUI_TK_OK);
    assert((scene.scene_flags & WUI_TK_SCENE_FLAG_TEX_COUNT_VALID) != 0u);
    assert(scene.textured_instance_count == 0u);
    assert((slice.scene_flags & WUI_TK_SCENE_FLAG_TEX_COUNT_VALID) != 0u);
    assert(slice.textured_instance_count == 0u);

    /* Solid rects do not increment textured_instance_count; images do. */
    assert(wui_tk_slice_add_rect(
               &slice, wui_tk_rect2f_make(10.0f, 10.0f, 80.0f, 40.0f),
               wui_tk_rgb(40, 50, 60), 4.0f, wui_tk_rgba(0, 0, 0, 0), 0.0f,
               WUI_TK_CORNER_ALL) == WUI_TK_OK);
    assert(slice.textured_instance_count == 0u);

    wui_tk_image_handle img = { .index = 7u, .generation = 1u };
    assert(wui_tk_slice_add_image(
               &slice, wui_tk_rect2f_make(20.0f, 60.0f, 32.0f, 32.0f),
               img, wui_tk_rect2f_make(0.0f, 0.0f, 1.0f, 1.0f),
               wui_tk_rgb(255, 255, 255), 0.0f, true) == WUI_TK_OK);
    assert(wui_tk_slice_add_external_image(
               &slice, wui_tk_rect2f_make(60.0f, 60.0f, 32.0f, 32.0f),
               3u, 0u, wui_tk_rect2f_make(0.0f, 0.0f, 1.0f, 1.0f),
               wui_tk_rgb(255, 255, 255), 0.0f, true) == WUI_TK_OK);
    assert(slice.textured_instance_count == 2u);

    /* Fast memcpy commit path (clip_count <= 1, xform_count <= 1, dst roots == 0). */
    assert(slice.clip_count <= 1u && slice.xform_count <= 1u);
    assert(wui_tk_slice_commit(&scene, &slice) == WUI_TK_OK);
    assert((scene.scene_flags & WUI_TK_SCENE_FLAG_TEX_COUNT_VALID) != 0u);
    assert(scene.textured_instance_count == 2u);
    assert(scene.op_count == slice.op_count);
    assert(scene.instance_count == slice.instance_count);
    assert(memcmp(scene.instances, slice.instances,
                  (size_t)slice.instance_count * sizeof(wui_tk_instance)) == 0);

    /* Slow remap commit path (non-zero translation offset + clip bounds). */
    assert(wui_tk_slice_commit_translated(
               &scene, &slice, wui_tk_vec2f_make(12.0f, 8.0f),
               wui_tk_rect2f_make(0.0f, 0.0f, 300.0f, 300.0f)) == WUI_TK_OK);
    assert(scene.textured_instance_count == 4u);

    /* Hand-crafted raw slice with scene_flags == 0 falls back to scanning on commit. */
    wui_tk_instance raw_inst = {0};
    raw_inst.x = 5.0f;
    raw_inst.y = 5.0f;
    raw_inst.width = 16.0f;
    raw_inst.height = 16.0f;
    raw_inst.fill_from = wui_tk_rgb(255, 255, 255);
    raw_inst.fill_to = wui_tk_rgb(255, 255, 255);
    raw_inst.kind_and_corners = wui_tk_pack_kind_and_corners(WUI_TK_PRIM_TEXTURED, WUI_TK_CORNER_NONE);
    wui_tk_slice raw_slice = {0};
    raw_slice.instances = &raw_inst;
    raw_slice.instance_count = 1u;
    raw_slice.instance_cap = 1u;
    assert(raw_slice.scene_flags == 0u);
    assert(wui_tk_slice_commit(&scene, &raw_slice) == WUI_TK_OK);
    assert(scene.textured_instance_count == 5u);
    assert((scene.scene_flags & WUI_TK_SCENE_FLAG_TEX_COUNT_VALID) != 0u);

    /* Scene copy preserves textured count and flags. */
    wui_tk_scene copy = {0};
    assert(wui_tk_scene_copy(&copy, &scene) == WUI_TK_OK);
    assert(copy.textured_instance_count == 5u);
    assert((copy.scene_flags & WUI_TK_SCENE_FLAG_TEX_COUNT_VALID) != 0u);

    /* Batched instance insertion records a single combined damage rect and accurate count. */
    assert(wui_tk_slice_reset(&slice, bounds) == WUI_TK_OK);
    wui_tk_instance batch[6];
    memset(batch, 0, sizeof(batch));
    for (uint32_t i = 0u; i < 6u; i++) {
        batch[i].x = 10.0f + (float)i * 20.0f;
        batch[i].y = 15.0f + (float)i * 5.0f;
        batch[i].width = 10.0f;
        batch[i].height = 12.0f;
        batch[i].fill_from = wui_tk_rgb(200, 210, 220);
        batch[i].fill_to = batch[i].fill_from;
        wui_tk_primitive_kind k = (i == 1u || i == 4u) ? WUI_TK_PRIM_TEXTURED : WUI_TK_PRIM_GLYPH;
        batch[i].kind_and_corners = wui_tk_pack_kind_and_corners(k, WUI_TK_CORNER_NONE);
    }
    assert(wui_tk_slice_add_instances(&slice, batch, 6u) == WUI_TK_OK);
    assert(slice.instance_count == 6u);
    assert(slice.textured_instance_count == 2u);
    assert(slice.damage.count == 1u);
    assert(slice.damage.rects[0].x <= 10 && slice.damage.rects[0].y <= 15);
    assert(slice.damage.rects[0].x + slice.damage.rects[0].width >= 120);
    assert(slice.damage.rects[0].y + slice.damage.rects[0].height >= 52);

    wui_tk_scene_destroy(&copy);
    wui_tk_slice_destroy(&slice);
    wui_tk_scene_destroy(&scene);
}

static void test_damage_containment_fast_path(void) {
    wui_tk_damage dmg;
    wui_tk_damage_reset(&dmg);

    wui_tk_rect2i r0 = wui_tk_rect2i_make(10, 10, 100, 100);
    wui_tk_rect2i r1 = wui_tk_rect2i_make(200, 10, 100, 100);
    wui_tk_damage_add(&dmg, r0);
    wui_tk_damage_add(&dmg, r1);
    assert(dmg.count == 2);

    /* Enclosed, duplicate, and edge-aligned sub-rectangles leave damage unchanged. */
    wui_tk_damage_add(&dmg, wui_tk_rect2i_make(20, 20, 30, 30));
    wui_tk_damage_add(&dmg, r0);
    wui_tk_damage_add(&dmg, wui_tk_rect2i_make(10, 10, 100, 1));
    wui_tk_damage_add(&dmg, wui_tk_rect2i_make(250, 50, 50, 60));
    assert(dmg.count == 2);
    assert(wui_tk_rect2i_eq(dmg.rects[0], r0));
    assert(wui_tk_rect2i_eq(dmg.rects[1], r1));

    /* A bridging rectangle still merges both disjoint entries cleanly. */
    wui_tk_damage_add(&dmg, wui_tk_rect2i_make(110, 50, 90, 10));
    assert(dmg.count == 1);
    assert(wui_tk_rect2i_eq(dmg.rects[0], wui_tk_rect2i_make(10, 10, 290, 100)));

    /* Large coordinates near INT32_MAX must not overflow during containment checks. */
    wui_tk_damage_reset(&dmg);
    wui_tk_rect2i hi = wui_tk_rect2i_make(INT32_MAX - 20, 0, 20, 20);
    wui_tk_damage_add(&dmg, hi);
    wui_tk_damage_add(&dmg, wui_tk_rect2i_make(INT32_MAX - 10, 5, 5, 5));
    assert(dmg.count == 1);
    assert(wui_tk_rect2i_eq(dmg.rects[0], hi));

    /* WUI_TK_DAMAGE_ALL short-circuits stream_record_damage while preserving instances. */
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, 400.0f, 300.0f)) == WUI_TK_OK);
    wui_tk_damage_add_all(&scene.damage);
    assert(wui_tk_scene_add_rect(
               &scene, wui_tk_rect2f_make(12.0f, 16.0f, 40.0f, 20.0f),
               wui_tk_rgb(255, 255, 255), 0.0f, wui_tk_rgba(0, 0, 0, 0), 0.0f,
               WUI_TK_CORNER_NONE) == WUI_TK_OK);
    assert(scene.instance_count == 1u);
    assert(wui_tk_damage_is_all(&scene.damage));
    assert(scene.damage.count == 0);

    /* Translate-only fast path and scaled general path in stream_record_damage. */
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, 400.0f, 300.0f)) == WUI_TK_OK);
    assert(wui_tk_scene_push_xform(&scene, wui_tk_xform_translate(25.0f, 15.0f), true) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect(
               &scene, wui_tk_rect2f_make(5.0f, 10.0f, 20.0f, 30.0f),
               wui_tk_rgb(255, 255, 255), 0.0f, wui_tk_rgba(0, 0, 0, 0), 0.0f,
               WUI_TK_CORNER_NONE) == WUI_TK_OK);
    assert(wui_tk_scene_pop_xform(&scene) == WUI_TK_OK);
    assert(scene.damage.count == 1);
    assert(wui_tk_rect2i_eq(scene.damage.rects[0], wui_tk_rect2i_make(30, 25, 20, 30)));

    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, 400.0f, 300.0f)) == WUI_TK_OK);
    assert(wui_tk_scene_push_xform(&scene, wui_tk_xform_scale(2.0f, 2.0f), true) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect(
               &scene, wui_tk_rect2f_make(10.0f, 10.0f, 20.0f, 15.0f),
               wui_tk_rgb(255, 255, 255), 0.0f, wui_tk_rgba(0, 0, 0, 0), 0.0f,
               WUI_TK_CORNER_NONE) == WUI_TK_OK);
    assert(wui_tk_scene_pop_xform(&scene) == WUI_TK_OK);
    assert(scene.damage.count == 1);
    assert(wui_tk_rect2i_eq(scene.damage.rects[0], wui_tk_rect2i_make(20, 20, 40, 30)));

    wui_tk_scene_destroy(&scene);
}

int main(void) {
    test_xform_zero_init();
    test_palette_presets_and_validation();
    test_palette_builder_and_theme_state();
    test_animations_and_springs();
    test_anim_table_and_meter_ballistics();
    test_scene_and_slice_commit_translated();
    test_textured_tracking_fast_commit_and_batch_instances();
    test_damage_containment_fast_path();
    printf("test_scene: all assertions passed\n");
    return 0;
}
