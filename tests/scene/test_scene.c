/* Unit tests for wui_tk scene/palette/anim/shadow layer under ASan and UBSan. */

#include "wui_tk/anim.h"
#include "wui_tk/palette.h"
#include "wui_tk/scene.h"

#include "scene/internal.h"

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
    const wui_tk_instance *img_inst = &slice.instances[slice.instance_count - 1u];
    assert(img_inst->anim_start_ms == img_h.index);
    assert(!(slice.scene_flags & WUI_TK_SCENE_FLAG_NO_GPU_IMAGES));

    assert(wui_tk_slice_pop_xform(&slice) == WUI_TK_OK);
    assert(wui_tk_slice_pop_clip(&slice) == WUI_TK_OK);
    assert(wui_tk_slice_is_valid(&slice));

    /* Commit translated into scene twice at different offsets without modifying slice */
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, 1280.0f, 800.0f)) == WUI_TK_OK);
    assert(scene.scene_flags & WUI_TK_SCENE_FLAG_NO_GPU_IMAGES);
    assert(wui_tk_slice_commit_translated(
        &scene, &slice, wui_tk_vec2f_make(100.0f, 200.0f),
        wui_tk_rect2f_make(100.0f, 200.0f, 300.0f, 400.0f)) == WUI_TK_OK);
    assert(wui_tk_scene_is_valid(&scene));
    assert(!(scene.scene_flags & WUI_TK_SCENE_FLAG_NO_GPU_IMAGES));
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

    /* A second translated commit rebases the text offsets of the appended ops. */
    assert(wui_tk_slice_commit_translated(
        &scene, &slice, wui_tk_vec2f_make(0.0f, -50.0f),
        wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f)) == WUI_TK_OK);
    uint32_t text_runs = 0u;
    for (uint32_t i = 0; i < scene.op_count; i++) {
        if (scene.ops[i].kind == WUI_TK_OP_TEXT_RUN) {
            assert(wui_tk_str_eq(wui_tk_scene_op_text(&scene, &scene.ops[i]), WUI_TK_LIT("Timeline")));
            text_runs++;
        }
    }
    assert(text_runs == 2u);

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

static void test_palette_builder(void) {
    /* Default builder must match Dark preset field by field. */
    wui_tk_palette_builder b = {0};
    wui_tk_palette_builder_init(&b, NULL);
    wui_tk_palette built = {0};
    wui_tk_str err = {0};
    assert(wui_tk_palette_builder_build(&b, &built, &err) == WUI_TK_OK);
    wui_tk_palette expected_dark = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    assert(memcmp(&built, &expected_dark, sizeof(wui_tk_palette)) == 0);

    /* Accent derives hover and soft unless overridden explicitly. */
    wui_tk_color custom_accent = wui_tk_rgba(96, 188, 132, 255);
    wui_tk_palette_builder_init(&b, NULL);
    wui_tk_palette_builder_accent(&b, custom_accent);
    wui_tk_palette derived = {0};
    assert(wui_tk_palette_builder_build(&b, &derived, &err) == WUI_TK_OK);
    assert(wui_tk_color_eq(derived.accent, custom_accent));
    assert(!wui_tk_color_eq(derived.accent_hover, expected_dark.accent_hover));
    assert(derived.accent_soft.a < 255u);

    wui_tk_color explicit_hover = wui_tk_rgba(148, 224, 176, 255);
    wui_tk_color explicit_soft = wui_tk_rgba(96, 188, 132, 42);
    wui_tk_palette_builder_accent_derived(&b, explicit_hover, explicit_soft);
    wui_tk_palette overridden = {0};
    assert(wui_tk_palette_builder_build(&b, &overridden, NULL) == WUI_TK_OK);
    assert(wui_tk_color_eq(overridden.accent_hover, explicit_hover));
    assert(wui_tk_color_eq(overridden.accent_soft, explicit_soft));

    /* Reject inverted surfaces and bright field. */
    wui_tk_palette_builder_init(&b, NULL);
    wui_tk_palette_builder_surfaces(&b, wui_tk_rgb(35, 35, 37), wui_tk_rgb(24, 24, 26), wui_tk_rgb(39, 39, 41));
    assert(wui_tk_palette_builder_build(&b, &built, &err) == WUI_TK_ERR_VALIDATION);

    wui_tk_palette_builder_init(&b, NULL);
    wui_tk_palette_builder_field(&b, expected_dark.surface);
    assert(wui_tk_palette_builder_build(&b, &built, &err) == WUI_TK_ERR_VALIDATION);
}

/* The millisecond clock wraps. A widget that kept its colors, place, and angle for weeks must not
 * start moving again. */
static void test_settled_animation_survives_clock_wrap(void) {
    wui_tk_anim_table table = {0};
    wui_tk_anim_table_init(&table);
    const wui_tk_color from = wui_tk_rgb(10, 20, 30);
    const wui_tk_color to = wui_tk_rgb(200, 100, 50);
    static const uint32_t times[] = { 1000u, 1100u, 5000u, 1100u + 0x80000000u + 10u };
    for (size_t i = 0u; i < sizeof(times) / sizeof(times[0]); i++) {
        const wui_tk_color target = i == 0u ? from : to;
        const float place = i == 0u ? 0.0f : 40.0f;
        wui_tk_instance box = {0};
        wui_tk_instance turn = {0};
        wui_tk_anim_table_begin_frame(&table, (uint32_t)i + 1u, times[i], WUI_TK_MOTION_SNAPPY);
        wui_tk_anim_table_apply_box_colors(&table, 7u, target, target, 120u, 200u,
                                           WUI_TK_EASING_EASE_OUT_CUBIC, 0u, &box);
        wui_tk_anim_table_apply_spatial_glide(&table, 7u, place, place, 120u, 200u, false, 0u, &box);
        wui_tk_anim_table_apply_rotation(&table, 7u, place, 120u, 200u, &turn);
        wui_tk_color text = wui_tk_anim_table_animate_text_color(&table, 7u, target, 120u, 200u);
        const bool moving = i == 1u;
        assert((box.anim_duration_ms != 0u) == moving);
        assert((box.delta_x != 0.0f) == moving);
        assert((turn.angle_from_deg2 != turn.angle_to_deg2) == moving);
        assert(wui_tk_color_eq(text, target) == !moving);
        assert(wui_tk_anim_table_has_active_transitions(&table, times[i]) == moving);
    }
    wui_tk_anim_table_destroy(&table);
}

static void test_anim_table(void) {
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
    assert(wui_tk_slice_add_image(
               &slice, wui_tk_rect2f_make(60.0f, 60.0f, 32.0f, 32.0f),
               img, wui_tk_rect2f_make(0.0f, 0.0f, 1.0f, 1.0f),
               wui_tk_rgb(255, 255, 255), 0.0f, false) == WUI_TK_OK);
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
        wui_tk_primitive_kind k = i == 1u ? WUI_TK_PRIM_TEXTURED
                                : i == 4u ? WUI_TK_PRIM_TEXTURED_NEAREST
                                          : WUI_TK_PRIM_GLYPH;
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

/* Checks the instance that an image draw recorded: the filter selects the primitive kind, the
 * handle travels as index and generation, and the texture slot field stays 0. */
static void check_image_instance(const wui_tk_instance *inst, wui_tk_image_handle image, bool linear) {
    assert(wui_tk_unpack_primitive_kind(inst->kind_and_corners) ==
           (linear ? WUI_TK_PRIM_TEXTURED : WUI_TK_PRIM_TEXTURED_NEAREST));
    assert(wui_tk_unpack_texture_slot(inst->easing_and_texture) == 0u);
    assert(inst->anim_start_ms == image.index);
    assert(wui_tk_color_to_rgba32_le(inst->border_to) == image.generation);
}

/* Image draws carry the filter choice in the primitive kind, because renderers read instances
 * rather than ops: linear_filter selects WUI_TK_PRIM_TEXTURED and nearest filtering selects
 * WUI_TK_PRIM_TEXTURED_NEAREST, for scenes and slices alike. */
static void test_image_filter_kinds(void) {
    const wui_tk_rect2f bounds = wui_tk_rect2f_make(0.0f, 0.0f, 128.0f, 64.0f);
    const wui_tk_rect2f uv = wui_tk_rect2f_make(0.0f, 0.0f, 1.0f, 1.0f);
    const wui_tk_image_handle image = { .index = 9u, .generation = 4u };

    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, bounds) == WUI_TK_OK);
    assert(wui_tk_scene_add_image(
        &scene, wui_tk_rect2f_make(0.0f, 0.0f, 32.0f, 32.0f), image, uv,
        wui_tk_rgb(255, 255, 255), 0.0f, true) == WUI_TK_OK);
    assert(wui_tk_scene_add_image(
        &scene, wui_tk_rect2f_make(32.0f, 0.0f, 32.0f, 32.0f), image, uv,
        wui_tk_rgb(255, 255, 255), 0.0f, false) == WUI_TK_OK);
    assert(scene.instance_count == 2u);
    check_image_instance(&scene.instances[0], image, true);
    check_image_instance(&scene.instances[1], image, false);
    assert(scene.textured_instance_count == 2u);

    wui_tk_slice slice = {0};
    assert(wui_tk_slice_reset(&slice, bounds) == WUI_TK_OK);
    assert(wui_tk_slice_add_image(
        &slice, wui_tk_rect2f_make(0.0f, 32.0f, 32.0f, 32.0f), image, uv,
        wui_tk_rgb(255, 255, 255), 0.0f, false) == WUI_TK_OK);
    assert(wui_tk_slice_add_image(
        &slice, wui_tk_rect2f_make(32.0f, 32.0f, 32.0f, 32.0f), image, uv,
        wui_tk_rgb(255, 255, 255), 0.0f, true) == WUI_TK_OK);
    assert(slice.instance_count == 2u);
    check_image_instance(&slice.instances[0], image, false);
    check_image_instance(&slice.instances[1], image, true);
    assert(slice.textured_instance_count == 2u);

    /* Committing the slice preserves the kinds. */
    assert(wui_tk_slice_commit(&scene, &slice) == WUI_TK_OK);
    assert(scene.instance_count == 4u);
    check_image_instance(&scene.instances[2], image, false);
    check_image_instance(&scene.instances[3], image, true);
    assert(scene.textured_instance_count == 4u);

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

static void test_scene_ub_and_overflow_guards(void) {
    /* Non-finite palette scale falls back safely without UB. */
    wui_tk_metrics m_inf = wui_tk_metrics_default(INFINITY);
    wui_tk_metrics m_nan = wui_tk_metrics_default(NAN);
    assert(m_inf.body_size > 0.0f && m_nan.body_size > 0.0f);
    assert(wui_tk_metrics_frame_height(&m_inf) > 0.0f);
    wui_tk_metrics bad_m = { .body_size = INFINITY, .frame_padding_y = NAN, .scale = INFINITY };
    assert(isfinite(wui_tk_metrics_frame_height(&bad_m)));

    /* Shadow box math handles INT32_MAX extents without signed overflow. */
    wui_tk_rect2i far_box = wui_tk_rect2i_make(INT32_MAX - 10, INT32_MAX - 10, 20, 20);
    (void)wui_tk_shadow_box_alpha(far_box, 4, 8, wui_tk_vec2i_make(INT32_MAX - 5, INT32_MAX - 5));
    uint8_t row_out[8] = {0};
    wui_tk_shadow_box_row(far_box, 4, 8, INT32_MAX - 8, INT32_MAX - 12, 8, row_out);

    /* Scene drawing and damage recording handle non-finite and huge coordinates safely. */
    wui_tk_scene scene = {0};
    wui_tk_scene_style style = { .color = wui_tk_rgb(255, 255, 255) };
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, 400.0f, 300.0f)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect(
        &scene, wui_tk_rect2f_make(NAN, 1e30f, INFINITY, 10.0f),
        wui_tk_rgb(255, 255, 255), 0.0f, wui_tk_rgba(0, 0, 0, 0), 0.0f,
        WUI_TK_CORNER_NONE) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_f_px(
        &scene, wui_tk_rect2f_make(NAN, 0.0f, 10.0f, 10.0f), &style) == WUI_TK_OK);
    assert(wui_tk_scene_add_linear_gradient_px(
        &scene, wui_tk_rect2f_make(0.0f, 0.0f, 20.0f, 20.0f),
        wui_tk_vec2f_make(NAN, 0.0f), wui_tk_vec2f_make(INFINITY, 20.0f),
        wui_tk_rgb(10, 20, 30), wui_tk_rgb(40, 50, 60), &style) == WUI_TK_OK);
    assert(wui_tk_scene_add_wavy_underline_px(
        &scene, wui_tk_rect2i_make(INT32_MAX - 4, 10, 20, 4),
        2, 4, 2, wui_tk_rgb(255, 0, 0)) == WUI_TK_OK);

    /* Text run ink saturates safely on huge or non-finite font sizes. */
    wui_tk_scene_text_style ts = {
        .size_px = 16.0f,
        .color = wui_tk_rgb(255, 255, 255),
    };
    assert(wui_tk_scene_add_text_run_px(
        &scene, wui_tk_rect2i_make(10, 10, 50, 20), WUI_TK_LIT("hi"), &ts) == WUI_TK_OK);
    assert(scene.op_count > 0u);
    scene.ops[scene.op_count - 1u].param0 = 1e30f;
    assert(wui_tk_scene_intersects_rect(&scene, wui_tk_rect2i_make(0, 0, 100, 100)));
    scene.ops[scene.op_count - 1u].param0 = INFINITY;
    assert(wui_tk_scene_intersects_rect(&scene, wui_tk_rect2i_make(0, 0, 100, 100)));

    /* Scene copy preserves unclosed scope state so validity matches the source. */
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, 200.0f, 200.0f)) == WUI_TK_OK);
    assert(wui_tk_scene_begin_node(&scene, &scene, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
    assert(!wui_tk_scene_is_valid(&scene));
    wui_tk_scene copy = {0};
    assert(wui_tk_scene_copy(&copy, &scene) == WUI_TK_OK);
    assert(!wui_tk_scene_is_valid(&copy));
    assert(wui_tk_scene_end_scope(&copy) == WUI_TK_OK);
    assert(wui_tk_scene_is_valid(&copy));
    assert(wui_tk_scene_end_scope(&scene) == WUI_TK_OK);
    assert(wui_tk_scene_is_valid(&scene));

    wui_tk_scene_destroy(&copy);
    wui_tk_scene_destroy(&scene);
}

int main(void) {
    test_xform_zero_init();
    test_palette_presets_and_validation();
    test_palette_builder();
    test_animations_and_springs();
    test_anim_table();
    test_settled_animation_survives_clock_wrap();
    test_scene_and_slice_commit_translated();
    test_textured_tracking_fast_commit_and_batch_instances();
    test_image_filter_kinds();
    test_damage_containment_fast_path();
    test_scene_ub_and_overflow_guards();
    printf("test_scene: all assertions passed\n");
    return 0;
}
