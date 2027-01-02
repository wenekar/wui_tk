/* Unit tests for wui_tk font, icon, shaping, grid cache, and atlas layers under ASan/UBSan. */

#define _GNU_SOURCE

#include "wui_tk/arena.h"
#include "wui_tk/cell_font.h"
#include "font/internal.h"
#include "font/internal/cell_font.h"
#include "fc_pin.h"
#include "fixture_font.h"
#include "font_test_helpers.h"
#include "wui_tk/icons.h"
#include "wui_tk/unicode.h"

#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>
#if !defined(_WIN32)
#  include <sys/stat.h>
#  include <unistd.h>
#endif

static const char *resolve_system_ttf(bool bold) {
    return wui_tk_test_system_ttf(bold);
}

static const char *inter_regular_path(bool *out_is_inter) {
    return wui_tk_test_resolve_ttf_env("WUI_TK_TEST_INTER_TTF", false, out_is_inter);
}

static const char *inter_bold_path(bool *out_is_inter) {
    return wui_tk_test_resolve_ttf_env("WUI_TK_TEST_INTER_BOLD_TTF", true, out_is_inter);
}

static const char *lucide_path(void) {
    const char *env = getenv("WUI_TK_TEST_LUCIDE_TTF");
    if (env == NULL || env[0] == '\0') {
        return NULL;
    }
    return wui_tk_test_first_existing(&env, 1u);
}

static uint8_t *read_entire_file(const char *path, size_t *out_len) {
    return wui_tk_test_read_file(path, out_len);
}

static uint8_t glyph_max_alpha(const wui_tk_font_system *sys, const wui_tk_shaped_glyph *g) {
    uint8_t max_cov = 0u;
    for (uint16_t py = 0u; py < g->atlas_height; py++) {
        for (uint16_t px = 0u; px < g->atlas_width; px++) {
            uint8_t a = wui_tk_font_atlas_sample(sys, g->atlas_x + (int32_t)px,
                                                 g->atlas_y + (int32_t)py);
            if (a > max_cov) {
                max_cov = a;
            }
        }
    }
    return max_cov;
}

static bool atlas_region_has_nonzero(const wui_tk_font_system *sys, const wui_tk_shaped_glyph *g) {
    if ((g->flags & WUI_TK_GLYPH_VISIBLE) == 0u || g->atlas_width == 0u || g->atlas_height == 0u) {
        return false;
    }
    return glyph_max_alpha(sys, g) > 0u;
}

static void test_font5x7_zero_ttf_fallback(void) {
    wui_tk_font_system_desc desc = {0};
    desc.flags = WUI_TK_FONT_SYS_DISABLE_SYSTEM_FONTS;
    wui_tk_font_system *sys = wui_tk_font_system_create(&desc);
    assert(sys != NULL);
    assert(!wui_tk_font_has_face(sys, WUI_TK_FONT_REGULAR));

    wui_tk_font_metrics m = {0};
    assert(wui_tk_font_get_metrics(sys, WUI_TK_FONT_REGULAR, 14.0f, &m) == WUI_TK_OK);
    assert(m.line_height_px > 10.0f);
    assert(m.cap_height_px >= 7.0f);
    assert(m.cap_center_px > 0.0f && m.cap_center_px < m.line_height_px);

    wui_tk_text_bounds bounds = {0};
    assert(wui_tk_font_measure_text(
        sys, WUI_TK_FONT_REGULAR, 14.0f, WUI_TK_LIT("Hello 5x7!"), 0.0f, &bounds) == WUI_TK_OK);
    assert(bounds.width > 20.0f);
    assert(bounds.height >= 14.0f);
    assert(bounds.line_count == 1u);
    assert(bounds.glyph_count == 10u);

    wui_tk_shaped_glyph glyphs[16];
    uint32_t count = 0u;
    assert(wui_tk_font_shape_run(
        sys, WUI_TK_FONT_REGULAR, 14.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        WUI_TK_LIT("H!"), 0.0f, glyphs, 16u, &count, &bounds) == WUI_TK_OK);
    assert(count == 2u);
    assert((glyphs[0].flags & WUI_TK_GLYPH_FALLBACK_5X7) != 0u);
    assert((glyphs[0].flags & WUI_TK_GLYPH_VISIBLE) != 0u);
    assert(wui_tk_font_face_is_nil(glyphs[0].face));
    assert(atlas_region_has_nonzero(sys, &glyphs[0]));
    assert(atlas_region_has_nonzero(sys, &glyphs[1]));

    /* Verify 512x512 R8 default atlas, lazy RGBA8 allocation, and dirty tracking. */
    wui_tk_glyph_atlas atlas = {0};
    assert(wui_tk_font_get_atlas(sys, &atlas) == WUI_TK_OK);
    assert(atlas.r8_pixels != NULL && atlas.rgba8_pixels == NULL);
    assert(atlas.rgba8_stride == 0u);
    assert(atlas.width == 512u && atlas.height == 512u);
    assert((atlas.dirty_flags & WUI_TK_ATLAS_DIRTY_REGION) != 0u);
    assert(!wui_tk_rect2i_is_empty(atlas.dirty_rect));
    assert(atlas.rgba8_dirty_flags == WUI_TK_ATLAS_DIRTY_NONE);
    assert(atlas.rgba8_upload_serial == 0u);

    wui_tk_color c = wui_tk_font_atlas_sample_rgba(
        sys, glyphs[0].atlas_x, glyphs[0].atlas_y);
    assert(c.r == 255u && c.g == 255u && c.b == 255u && c.a > 0u);

    wui_tk_font_atlas_mark_uploaded(sys, atlas.upload_serial);
    assert(wui_tk_font_get_atlas(sys, &atlas) == WUI_TK_OK);
    assert(atlas.dirty_flags == WUI_TK_ATLAS_DIRTY_NONE);
    assert(atlas.dirty_base_serial == atlas.upload_serial);
    assert(wui_tk_rect2i_is_empty(atlas.dirty_rect));

    /* Overflow query must still report exact needed count. */
    uint32_t needed = 0u;
    assert(wui_tk_font_shape_run(
        sys, WUI_TK_FONT_REGULAR, 14.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        WUI_TK_LIT("ABC"), 0.0f, glyphs, 2u, &needed, NULL) == WUI_TK_ERR_OVERFLOW);
    assert(needed == 3u);

    wui_tk_font_system_destroy(sys);
}

static void test_poisoned_empty_slices(void) {
    const char *poison_c = (const char *)(uintptr_t)0x1u;
    const uint8_t *poison_b = (const uint8_t *)(uintptr_t)0x1u;
    wui_tk_str empty_str = wui_tk_str_from(poison_c, 0u);
    wui_tk_bytes empty_bytes = wui_tk_bytes_from(poison_b, 0u);

    wui_tk_font_system *sys = wui_tk_font_system_create(NULL);
    assert(sys != NULL);

    wui_tk_font_face face = wui_tk_font_face_nil();
    assert(wui_tk_font_add_bytes(sys, WUI_TK_FONT_REGULAR, empty_bytes, NULL, &face) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_face_is_nil(face));
    assert(wui_tk_font_add_file(sys, WUI_TK_FONT_REGULAR, empty_str, NULL, &face) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_face_is_nil(face));

    wui_tk_text_bounds bounds = {0};
    assert(wui_tk_font_measure_text(sys, WUI_TK_FONT_REGULAR, 14.0f, empty_str, 100.0f, &bounds) == WUI_TK_OK);
    assert(bounds.width == 0.0f);
    assert(bounds.glyph_count == 0u);
    assert(bounds.line_count == 1u);

    wui_tk_shaped_glyph dummy = {0};
    uint32_t out_count = 99u;
    assert(wui_tk_font_shape_run(
        sys, WUI_TK_FONT_REGULAR, 14.0f, wui_tk_vec2f_make(10.0f, 20.0f),
        empty_str, 0.0f, &dummy, 1u, &out_count, &bounds) == WUI_TK_OK);
    assert(out_count == 0u);
    assert(fabsf(bounds.cap_center_y - (20.0f + wui_tk_font_cap_center(sys, WUI_TK_FONT_REGULAR, 14.0f))) < 1e-5f);

    wui_tk_arena arena = {0};
    wui_tk_shaped_glyph *arena_glyphs = (wui_tk_shaped_glyph *)(uintptr_t)0x1u;
    assert(wui_tk_font_shape_run_arena(
        sys, WUI_TK_FONT_REGULAR, 14.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        empty_str, 0.0f, &arena, &arena_glyphs, &out_count, &bounds) == WUI_TK_OK);
    assert(arena_glyphs == NULL);
    assert(out_count == 0u);
    wui_tk_arena_destroy(&arena);

    size_t byte_off = 123u;
    float caret_x = 99.0f;
    assert(wui_tk_font_hit_test_x(sys, WUI_TK_FONT_REGULAR, 14.0f, empty_str, 25.0f, &byte_off, &caret_x) == WUI_TK_OK);
    assert(byte_off == 0u && caret_x == 0.0f);

    size_t break_end = 123u;
    float line_w = 99.0f;
    assert(wui_tk_font_word_break(sys, WUI_TK_FONT_REGULAR, 14.0f, empty_str, 50.0f, &break_end, &line_w) == WUI_TK_OK);
    assert(break_end == 0u && line_w == 0.0f);

    wui_tk_font_system_destroy(sys);
}

static void test_inter_and_lucide_shaping_and_metrics(void) {
    bool reg_is_inter = false;
    bool bold_is_inter = false;
    const char *reg_path = inter_regular_path(&reg_is_inter);
    const char *bold_path = inter_bold_path(&bold_is_inter);
    const char *icon_path = lucide_path();
    (void)bold_is_inter;
    if (!reg_path || !bold_path) {
        printf("test_font: skipping TTF shaping test (no system TTF found)\n");
        return;
    }

    wui_tk_font_system *sys = wui_tk_font_system_create(NULL);
    assert(sys != NULL);

    /* Load regular font via copied bytes and immediately free the caller buffer. */
    size_t inter_len = 0u;
    uint8_t *inter_buf = read_entire_file(reg_path, &inter_len);
    wui_tk_font_face inter_face = wui_tk_font_face_nil();
    assert(wui_tk_font_add_bytes(
        sys, WUI_TK_FONT_REGULAR, wui_tk_bytes_from(inter_buf, inter_len), NULL, &inter_face) == WUI_TK_OK);
    free(inter_buf);
    assert(!wui_tk_font_face_is_nil(inter_face));
    assert(wui_tk_font_face_is_valid(sys, inter_face));
    assert(wui_tk_font_has_face(sys, WUI_TK_FONT_REGULAR));

    /* Load bold font via wui_tk_font_add_file. */
    wui_tk_font_face bold_face = wui_tk_font_face_nil();
    assert(wui_tk_font_add_file(
        sys, WUI_TK_FONT_BOLD, wui_tk_cstr(bold_path), NULL, &bold_face) == WUI_TK_OK);
    assert(!wui_tk_font_face_is_nil(bold_face));

    /* Optionally load Lucide.ttf via borrowed bytes when WUI_TK_TEST_LUCIDE_TTF is provided. */
    uint8_t *lucide_buf = NULL;
    wui_tk_font_face icon_face = wui_tk_font_face_nil();
    if (icon_path != NULL) {
        size_t lucide_len = 0u;
        lucide_buf = read_entire_file(icon_path, &lucide_len);
        wui_tk_font_source_desc icon_desc = {0};
        icon_desc.base_size_px = 14.0f;
        icon_desc.flags = WUI_TK_FONT_SOURCE_CENTER_ON_LINE | WUI_TK_FONT_SOURCE_BORROW_BYTES;
        assert(wui_tk_font_add_bytes(
            sys, WUI_TK_FONT_ICON, wui_tk_bytes_from(lucide_buf, lucide_len), &icon_desc, &icon_face) == WUI_TK_OK);
        assert(!wui_tk_font_face_is_nil(icon_face));
    }

    /* Check cap_center_px centering metrics against rendered 'H' ink bounds. */
    wui_tk_font_metrics metrics = {0};
    assert(wui_tk_font_get_metrics(sys, WUI_TK_FONT_REGULAR, 14.0f, &metrics) == WUI_TK_OK);
    float cap_center = wui_tk_font_cap_center(sys, WUI_TK_FONT_REGULAR, 14.0f);
    assert(fabsf(cap_center - metrics.cap_center_px) < 1e-5f);
    assert(fabsf(cap_center - 7.0f) < 1.5f);

    wui_tk_shaped_glyph h_glyph = {0};
    uint32_t h_count = 0u;
    assert(wui_tk_font_shape_run(
        sys, WUI_TK_FONT_REGULAR, 14.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        WUI_TK_LIT("H"), 0.0f, &h_glyph, 1u, &h_count, NULL) == WUI_TK_OK);
    assert(h_count == 1u);
    float h_ink_mid_y = h_glyph.quad.y + h_glyph.local_ink.y + h_glyph.local_ink.height * 0.5f;
    assert(fabsf(h_ink_mid_y - cap_center) < 0.35f);

    /* Check HarfBuzz shaping ("AV") and optional Lucide PUA fallback (WUI_TK_ICON_PLAY " Play"). */
    wui_tk_shaped_glyph av_glyphs[4];
    uint32_t av_count = 0u;
    assert(wui_tk_font_shape_run(
        sys, WUI_TK_FONT_REGULAR, 24.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        WUI_TK_LIT("AV"), 0.0f, av_glyphs, 4u, &av_count, NULL) == WUI_TK_OK);
    assert(av_count == 2u);
    wui_tk_shaped_glyph a_only = {0};
    uint32_t a_count = 0u;
    assert(wui_tk_font_shape_run(
        sys, WUI_TK_FONT_REGULAR, 24.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        WUI_TK_LIT("A"), 0.0f, &a_only, 1u, &a_count, NULL) == WUI_TK_OK);
    if (reg_is_inter) {
        assert(av_glyphs[0].advance_x < a_only.advance_x);
    } else {
        assert(av_glyphs[0].advance_x <= a_only.advance_x + 1e-4f);
    }

    wui_tk_arena arena = {0};
    if (icon_path != NULL) {
        wui_tk_shaped_glyph *play_glyphs = NULL;
        uint32_t play_count = 0u;
        wui_tk_text_bounds play_bounds = {0};
        wui_tk_str play_label = WUI_TK_LIT(WUI_TK_ICON_PLAY " Play");
        assert(wui_tk_font_shape_run_arena(
            sys, WUI_TK_FONT_REGULAR, 14.0f, wui_tk_vec2f_make(10.0f, 20.0f),
            play_label, 0.0f, &arena, &play_glyphs, &play_count, &play_bounds) == WUI_TK_OK);
        assert(play_count == 6u);
        assert(wui_tk_font_face_eq(play_glyphs[0].face, icon_face));
        assert((play_glyphs[0].flags & WUI_TK_GLYPH_VISIBLE) != 0u);
        assert(atlas_region_has_nonzero(sys, &play_glyphs[0]));
        assert(wui_tk_font_face_eq(play_glyphs[2].face, inter_face));
        assert(play_glyphs[0].byte_offset == 0u);
        assert(play_glyphs[1].byte_offset == 3u); /* WUI_TK_ICON_PLAY is a 3-byte UTF-8 PUA sequence. */
        /* Play icon centers near line cap center (20 + cap_center). */
        float icon_mid_y = play_glyphs[0].quad.y + play_glyphs[0].local_ink.y +
                           play_glyphs[0].local_ink.height * 0.5f;
        assert(fabsf(icon_mid_y - (20.0f + cap_center)) < 1.5f);
    }

    /* Hit test & word break & wrapping. */
    size_t caret_byte = 0u;
    float caret_x = 0.0f;
    assert(wui_tk_font_hit_test_x(
        sys, WUI_TK_FONT_REGULAR, 14.0f, WUI_TK_LIT("Timeline"), 22.0f, &caret_byte, &caret_x) == WUI_TK_OK);
    assert(caret_byte > 0u && caret_byte < 8u);
    assert(caret_x > 0.0f);

    size_t break_end = 0u;
    float line_w = 0.0f;
    assert(wui_tk_font_word_break(
        sys, WUI_TK_FONT_REGULAR, 14.0f, WUI_TK_LIT("AutoEdit Timeline Panel"),
        90.0f, &break_end, &line_w) == WUI_TK_OK);
    assert(break_end > 0u && break_end < 23u);
    assert(line_w <= 90.0f);

    wui_tk_text_bounds wrap_bounds = {0};
    assert(wui_tk_font_measure_text(
        sys, WUI_TK_FONT_BOLD, 14.0f, WUI_TK_LIT("AutoEdit Timeline Panel"),
        90.0f, &wrap_bounds) == WUI_TK_OK);
    assert(wrap_bounds.line_count >= 2u);
    assert(wrap_bounds.width <= 90.0f);

    /* DPR scaling updates metrics and resets atlas cleanly. */
    uint64_t epoch_before = wui_tk_font_system_epoch(sys);
    wui_tk_font_system_set_dpr(sys, 2.0f);
    assert(wui_tk_font_system_epoch(sys) > epoch_before);
    assert(fabsf(wui_tk_font_system_get_dpr(sys) - 2.0f) < 1e-5f);
    assert(fabsf(wui_tk_font_cap_center(sys, WUI_TK_FONT_REGULAR, 28.0f) - 14.0f) < 1.5f);

    wui_tk_arena_destroy(&arena);
    wui_tk_font_system_destroy(sys);
    free(lucide_buf);
}

static void test_grid_shaping_phases_and_parallel_cache(void) {
    wui_tk_font_system *sys = wui_tk_font_system_create(NULL);
    assert(sys != NULL);

    /* First test grid shaping on 5x7 fallback with quarter-pixel phases 0..3. */
    wui_tk_shaped_glyph g0 = {0}, g1 = {0}, g2 = {0}, g3 = {0};
    assert(wui_tk_font_fetch_grid_glyph(sys, WUI_TK_FONT_MONO, 14.0f, 'A', WUI_TK_GRID_PLAIN, 0u, &g0) == WUI_TK_OK);
    assert(wui_tk_font_fetch_grid_glyph(sys, WUI_TK_FONT_MONO, 14.0f, 'A', WUI_TK_GRID_PLAIN, 1u, &g1) == WUI_TK_OK);
    assert(wui_tk_font_fetch_grid_glyph(sys, WUI_TK_FONT_MONO, 14.0f, 'A', WUI_TK_GRID_PLAIN, 2u, &g2) == WUI_TK_OK);
    assert(wui_tk_font_fetch_grid_glyph(sys, WUI_TK_FONT_MONO, 14.0f, 'A', WUI_TK_GRID_PLAIN, 3u, &g3) == WUI_TK_OK);
    assert(g0.phase == 0u && g1.phase == 1u && g2.phase == 2u && g3.phase == 3u);
    assert(g0.atlas_x != g1.atlas_x || g0.atlas_y != g1.atlas_y);

    /* Now load regular TTF under MONO and test parallel cache mode + grid run shaping. */
    const char *reg_path = inter_regular_path(NULL);
    if (reg_path == NULL) {
        wui_tk_font_system_destroy(sys);
        return;
    }
    assert(wui_tk_font_add_file(
        sys, WUI_TK_FONT_MONO, wui_tk_cstr(reg_path), NULL, NULL) == WUI_TK_OK);

    wui_tk_font_set_parallel(sys, true);
    const uint32_t cps[6] = { 'A', '=', '=', '=', '=', 'B' };
    wui_tk_arena arena = {0};
    wui_tk_shaped_glyph *grid_out = NULL;
    uint32_t grid_count = 0u;
    assert(wui_tk_font_shape_grid_run_arena(
        sys, WUI_TK_FONT_MONO, 16.0f, cps, 6u, WUI_TK_GRID_PLAIN, 2u,
        &arena, &grid_out, &grid_count) == WUI_TK_OK);
    assert(grid_count == 6u);
    assert(grid_out[0].phase == 2u);
    assert(atlas_region_has_nonzero(sys, &grid_out[0]));

    wui_tk_shaped_glyph p0 = {0}, p2 = {0};
    assert(wui_tk_font_fetch_grid_glyph(sys, WUI_TK_FONT_MONO, 16.0f, 'g', WUI_TK_GRID_PLAIN, 0u, &p0) == WUI_TK_OK);
    assert(wui_tk_font_fetch_grid_glyph(sys, WUI_TK_FONT_MONO, 16.0f, 'g', WUI_TK_GRID_PLAIN, 2u, &p2) == WUI_TK_OK);
    assert(p0.phase == 0u && p2.phase == 2u);
    assert(p0.atlas_x != p2.atlas_x || p0.atlas_y != p2.atlas_y);

    wui_tk_font_set_parallel(sys, false);
    wui_tk_font_flush_deferred(sys);
    wui_tk_arena_destroy(&arena);
    wui_tk_font_system_destroy(sys);
}

static void test_atlas_growth_and_system_fallback(void) {
    const char *reg_path = inter_regular_path(NULL);
    if (reg_path == NULL) {
        return;
    }
    wui_tk_font_system_desc desc = {0};
    desc.initial_atlas_size = 64u;
    desc.max_atlas_size = 512u;
    wui_tk_font_system *sys = wui_tk_font_system_create(&desc);
    assert(sys != NULL);
    assert(wui_tk_font_add_file(
        sys, WUI_TK_FONT_REGULAR, wui_tk_cstr(reg_path), NULL, NULL) == WUI_TK_OK);
    assert(wui_tk_font_enable_system_fallback(sys, WUI_TK_FONT_REGULAR, 400u) == WUI_TK_OK);

    wui_tk_arena arena = {0};
    wui_tk_shaped_glyph *glyphs = NULL;
    uint32_t count = 0u;
    wui_tk_str alpha = WUI_TK_LIT("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789");
    assert(wui_tk_font_shape_run_arena(
        sys, WUI_TK_FONT_REGULAR, 24.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        alpha, 0.0f, &arena, &glyphs, &count, NULL) == WUI_TK_OK);
    assert(count == alpha.len);

    wui_tk_glyph_atlas atlas = {0};
    assert(wui_tk_font_get_atlas(sys, &atlas) == WUI_TK_OK);
    assert(atlas.width > 64u && atlas.width <= 512u);
    assert((atlas.dirty_flags & WUI_TK_ATLAS_DIRTY_FULL) != 0u);
    assert(atlas_region_has_nonzero(sys, &glyphs[0]));
    assert(glyphs[0].uv_max_x > glyphs[0].uv_min_x);
    assert(glyphs[0].uv_max_y > glyphs[0].uv_min_y);

    /* Exercise system fallback on a non-ASCII script character and clear(). */
    wui_tk_text_bounds sys_bounds = {0};
    assert(wui_tk_font_measure_text(
        sys, WUI_TK_FONT_REGULAR, 14.0f, WUI_TK_LIT("\xD8\xB3\xD9\x84\xD8\xA7\xD9\x85"),
        0.0f, &sys_bounds) == WUI_TK_OK);
    assert(sys_bounds.glyph_count > 0u);

    wui_tk_font_system_clear(sys);
    assert(!wui_tk_font_has_face(sys, WUI_TK_FONT_REGULAR));

    wui_tk_arena_destroy(&arena);
    wui_tk_font_system_destroy(sys);
}

static void test_sequence1_bold_12px_crispness_and_subpx(void) {
    bool reg_is_inter = false;
    const char *reg_path = inter_regular_path(&reg_is_inter);
    const char *bold_path = inter_bold_path(NULL);
    if (reg_path == NULL || bold_path == NULL) {
        return;
    }
    /* Verify units_per_em scale, baseline snapping, exact integer texels, GPOS kerning, and subpx. */
    wui_tk_font_system_desc desc = {
        .device_pixel_ratio = 1.0f,
        .aa_mode = WUI_TK_FONT_AA_AUTO
    };
    wui_tk_font_system *sys = wui_tk_font_system_create(&desc);
    assert(sys != NULL);
    assert(wui_tk_font_add_file(
        sys, WUI_TK_FONT_REGULAR, wui_tk_cstr(reg_path), NULL, NULL) == WUI_TK_OK);
    assert(wui_tk_font_add_file(
        sys, WUI_TK_FONT_BOLD, wui_tk_cstr(bold_path), NULL, NULL) == WUI_TK_OK);

    wui_tk_font_metrics bold_m = {0};
    assert(wui_tk_font_get_metrics(sys, WUI_TK_FONT_BOLD, 12.0f, &bold_m) == WUI_TK_OK);
    float baseline_12 = wui_tk_font_baseline(sys, WUI_TK_FONT_BOLD, 12.0f);
    assert(fabsf(baseline_12 - bold_m.baseline_px) < 1e-4f);
    assert(fabsf(baseline_12 - floorf(baseline_12 + 0.5f)) < 1e-4f);
    assert(baseline_12 > 7.0f && baseline_12 < 12.0f);

    wui_tk_arena arena = {0};
    wui_tk_shaped_glyph *glyphs = NULL;
    uint32_t count = 0u;
    wui_tk_text_bounds bounds = {0};
    assert(wui_tk_font_shape_run_arena(
        sys, WUI_TK_FONT_BOLD, 12.0f, wui_tk_vec2f_make(10.3f, 5.2f),
        WUI_TK_LIT("Sequence 1"), 0.0f, &arena, &glyphs, &count, &bounds) == WUI_TK_OK);
    assert(count == 10u);

    uint32_t visible = 0u;
    uint8_t max_cov = 0u;
    float e_top_min = 1e6f, e_top_max = -1e6f;
    for (uint32_t i = 0u; i < count; i++) {
        const wui_tk_shaped_glyph *g = &glyphs[i];
        if ((g->flags & WUI_TK_GLYPH_VISIBLE) == 0u) {
            continue;
        }
        visible++;
        /* Exact integer texel bounds at 1x DPR. */
        assert(fabsf(g->quad.x - roundf(g->quad.x)) < 1e-4f);
        assert(fabsf(g->quad.y - roundf(g->quad.y)) < 1e-4f);
        assert(fabsf(g->quad.width - (float)g->atlas_width) < 1e-4f);
        assert(fabsf(g->quad.height - (float)g->atlas_height) < 1e-4f);
        if (g->codepoint == (uint32_t)'e') {
            if (g->quad.y < e_top_min) e_top_min = g->quad.y;
            if (g->quad.y > e_top_max) e_top_max = g->quad.y;
        }
        uint8_t cov = glyph_max_alpha(sys, g);
        if (cov > max_cov) max_cov = cov;
    }
    assert(visible == 9u);
    assert(max_cov >= 200u);
    assert((e_top_max - e_top_min) <= 1.0f);

    /* Verify wui_tk_scene_add_shaped_glyphs emits WUI_TK_PRIM_GLYPH instances. */
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, 200.0f, 40.0f)) == WUI_TK_OK);
    assert(wui_tk_scene_add_shaped_glyphs(&scene, glyphs, count, wui_tk_rgb(230, 232, 236)) == WUI_TK_OK);
    assert(scene.instance_count == 9u);
    assert(wui_tk_unpack_primitive_kind(scene.instances[0].kind_and_corners) == WUI_TK_PRIM_GLYPH);
    wui_tk_scene_destroy(&scene);

    /* FreeType supplies LCD coverage at 1x. Core Text supplies grayscale coverage. */
#ifdef WUI_TK_USE_CORETEXT
    const bool expect_subpx = false;
#else
    const bool expect_subpx = true;
#endif
    wui_tk_font_set_aa_mode(sys, WUI_TK_FONT_AA_RGB);
    wui_tk_shaped_glyph *rgb_glyphs = NULL;
    uint32_t rgb_count = 0u;
    wui_tk_arena_reset(&arena);
    assert(wui_tk_font_shape_run_arena(
        sys, WUI_TK_FONT_BOLD, 12.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        WUI_TK_LIT("Sequence 1"), 0.0f, &arena, &rgb_glyphs, &rgb_count, NULL) == WUI_TK_OK);
    assert(rgb_count == 10u);
    assert((rgb_glyphs[0].flags & WUI_TK_GLYPH_VISIBLE) != 0u);
    assert(((rgb_glyphs[0].flags & WUI_TK_GLYPH_SUBPX) != 0u) == expect_subpx);
    bool has_subpx_fringe = false;
    bool has_ink = false;
    for (uint16_t py = 0u; py < rgb_glyphs[0].atlas_height; py++) {
        for (uint16_t px = 0u; px < rgb_glyphs[0].atlas_width; px++) {
            wui_tk_color c = wui_tk_font_atlas_sample_rgba(
                sys, rgb_glyphs[0].atlas_x + (int32_t)px, rgb_glyphs[0].atlas_y + (int32_t)py);
            has_ink |= c.a != 0u;
            if (c.r != c.g || c.g != c.b) {
                has_subpx_fringe = true;
            }
        }
    }
    assert(has_ink);
    assert(has_subpx_fringe == expect_subpx);

    /* HiDPI DPR 2.0 under WUI_TK_FONT_AA_AUTO automatically falls back to grayscale. */
    wui_tk_font_set_aa_mode(sys, WUI_TK_FONT_AA_AUTO);
    wui_tk_font_system_set_dpr(sys, 2.0f);
    wui_tk_shaped_glyph *hidpi_glyphs = NULL;
    uint32_t hidpi_count = 0u;
    wui_tk_arena_reset(&arena);
    assert(wui_tk_font_shape_run_arena(
        sys, WUI_TK_FONT_BOLD, 12.0f, wui_tk_vec2f_make(4.15f, 3.3f),
        WUI_TK_LIT("Sequence 1"), 0.0f, &arena, &hidpi_glyphs, &hidpi_count, NULL) == WUI_TK_OK);
    assert(hidpi_count == 10u);
    for (uint32_t i = 0u; i < hidpi_count; i++) {
        const wui_tk_shaped_glyph *g = &hidpi_glyphs[i];
        if ((g->flags & WUI_TK_GLYPH_VISIBLE) == 0u) {
            continue;
        }
        assert((g->flags & WUI_TK_GLYPH_SUBPX) == 0u);
        assert(fabsf(g->quad.x * 2.0f - roundf(g->quad.x * 2.0f)) < 1e-3f);
        assert(fabsf(g->quad.y * 2.0f - roundf(g->quad.y * 2.0f)) < 1e-3f);
        assert(fabsf(g->quad.width * 2.0f - (float)g->atlas_width) < 1e-3f);
        assert(fabsf(g->quad.height * 2.0f - (float)g->atlas_height) < 1e-3f);
    }

    /* HarfBuzz GPOS kerning pair ("AV") shrinks total advance compared to isolated 'A' + 'V'. */
    wui_tk_text_bounds a_b = {0}, v_b = {0}, av_b = {0};
    assert(wui_tk_font_measure_text(sys, WUI_TK_FONT_REGULAR, 24.0f, WUI_TK_LIT("A"), 0.0f, &a_b) == WUI_TK_OK);
    assert(wui_tk_font_measure_text(sys, WUI_TK_FONT_REGULAR, 24.0f, WUI_TK_LIT("V"), 0.0f, &v_b) == WUI_TK_OK);
    assert(wui_tk_font_measure_text(sys, WUI_TK_FONT_REGULAR, 24.0f, WUI_TK_LIT("AV"), 0.0f, &av_b) == WUI_TK_OK);
    if (reg_is_inter) {
        assert(av_b.width < (a_b.width + v_b.width) - 0.5f);
    } else {
        assert(av_b.width <= (a_b.width + v_b.width) + 1e-3f);
    }

    /* Switching hint styles increments epoch and preserves sharp Sequence 1 metrics. */
    wui_tk_font_system_set_dpr(sys, 1.0f);
    wui_tk_font_set_aa_mode(sys, WUI_TK_FONT_AA_AUTO);
    wui_tk_font_hint_style styles[2] = { WUI_TK_FONT_HINT_NONE, WUI_TK_FONT_HINT_SLIGHT };
    for (size_t si = 0u; si < 2u; si++) {
        uint64_t prev_ep = wui_tk_font_system_epoch(sys);
        wui_tk_font_set_hint_style(sys, styles[si]);
        assert(wui_tk_font_system_epoch(sys) > prev_ep);
        wui_tk_shaped_glyph *h_glyphs = NULL;
        uint32_t h_count = 0u;
        wui_tk_arena_reset(&arena);
        assert(wui_tk_font_shape_run_arena(
            sys, WUI_TK_FONT_BOLD, 12.0f, wui_tk_vec2f_make(10.0f, 5.0f),
            WUI_TK_LIT("Sequence 1"), 0.0f, &arena, &h_glyphs, &h_count, NULL) == WUI_TK_OK);
        assert(h_count == 10u);
        uint8_t h_max = 0u;
        float h_emin = 1e6f, h_emax = -1e6f;
        for (uint32_t i = 0u; i < h_count; i++) {
            const wui_tk_shaped_glyph *g = &h_glyphs[i];
            if ((g->flags & WUI_TK_GLYPH_VISIBLE) == 0u) {
                continue;
            }
            if (g->codepoint == (uint32_t)'e') {
                if (g->quad.y < h_emin) h_emin = g->quad.y;
                if (g->quad.y > h_emax) h_emax = g->quad.y;
            }
            uint8_t cov = glyph_max_alpha(sys, g);
            if (cov > h_max) h_max = cov;
        }
        assert(h_max >= 200u);
        assert((h_emax - h_emin) <= 1.0f);
    }

    wui_tk_arena_destroy(&arena);
    wui_tk_font_system_destroy(sys);
}

typedef struct font_scan_wake_state {
    atomic_uint calls;
} font_scan_wake_state;

static void on_font_scan_wake(void *userdata) {
    font_scan_wake_state *st = (font_scan_wake_state *)userdata;
    if (st) {
        atomic_fetch_add(&st->calls, 1u);
    }
}

static void test_find_glyph_prepare_and_async_scan(void) {
    const char *reg_path = inter_regular_path(NULL);
    wui_tk_font_system_desc disabled_desc = { .flags = WUI_TK_FONT_SYS_DISABLE_SYSTEM_FONTS };
    wui_tk_font_system *sys = wui_tk_font_system_create(&disabled_desc);
    assert(sys != NULL);

    if (reg_path != NULL) {
        wui_tk_font_face inter_face = wui_tk_font_face_nil();
        assert(wui_tk_font_add_file(
            sys, WUI_TK_FONT_REGULAR, wui_tk_cstr(reg_path), NULL, &inter_face) == WUI_TK_OK);
        wui_tk_font_prepare_cap_metrics(sys, 1.5f);

        wui_tk_shaped_glyph g = {0};
        assert(wui_tk_font_find_glyph(sys, WUI_TK_FONT_REGULAR, 14.0f, (uint32_t)'A', false, &g) == WUI_TK_OK);
        assert((g.flags & WUI_TK_GLYPH_VISIBLE) != 0u);
        assert((g.flags & WUI_TK_GLYPH_FALLBACK_5X7) == 0u);

        /* Unmapped PUA glyph rejects when allow_fallback is false and falls back when true. */
        wui_tk_shaped_glyph missing = {0};
        assert(wui_tk_font_find_glyph(
            sys, WUI_TK_FONT_REGULAR, 14.0f, 0xE999u, false, &missing) == WUI_TK_ERR_NOT_FOUND);
        assert(wui_tk_font_find_glyph(
            sys, WUI_TK_FONT_REGULAR, 14.0f, 0xE999u, true, &missing) == WUI_TK_OK);
        (void)wui_tk_font_discard_missing_glyphs(sys);
    }
    wui_tk_font_system_destroy(sys);

    /* Async system-font scan completes and discards placeholder glyphs. */
    wui_tk_font_system *async_sys = wui_tk_font_system_create(NULL);
    assert(async_sys != NULL);
    if (reg_path != NULL) {
        wui_tk_font_face reg_face = wui_tk_font_face_nil();
        assert(wui_tk_font_add_file(
            async_sys, WUI_TK_FONT_REGULAR, wui_tk_cstr(reg_path), NULL, &reg_face) == WUI_TK_OK);
    }
    wui_tk_shaped_glyph ph = {0};
    assert(wui_tk_font_find_glyph(async_sys, WUI_TK_FONT_REGULAR, 14.0f, 0x1F600u, true, &ph) == WUI_TK_OK);

    font_scan_wake_state wake = {0};
    uint64_t ep_before = wui_tk_font_fallback_epoch(async_sys);
    wui_tk_font_start_system_scan(async_sys, on_font_scan_wake, &wake);
    struct timespec ts = { .tv_sec = 0, .tv_nsec = 500000L };
    for (int spin = 0; spin < 4000 && !wui_tk_font_system_scan_is_ready(async_sys); spin++) {
        (void)thrd_sleep(&ts, NULL);
    }
    assert(wui_tk_font_system_scan_is_ready(async_sys));
    assert(atomic_load(&wake.calls) >= 1u);
    (void)wui_tk_font_poll_system_scan(async_sys);
    assert(wui_tk_font_fallback_epoch(async_sys) >= ep_before);
    wui_tk_font_system_destroy(async_sys);
}

/* Loads text_path as the primary REGULAR face without the code point excluded,
 * merges merge_path into the same role, and checks through source_index that
 * the text face serves kept while the merged face serves excluded. */
static void check_merged_face_serves_excluded_range(
    const char *text_path,
    const char *merge_path,
    uint32_t kept,
    uint32_t excluded) {
    wui_tk_font_system_desc sys_desc = { .flags = WUI_TK_FONT_SYS_DISABLE_SYSTEM_FONTS };
    wui_tk_font_system *sys = wui_tk_font_system_create(&sys_desc);
    assert(sys != NULL);

    const wui_tk_codepoint_range range = { excluded, excluded };
    wui_tk_font_source_desc text_desc = {0};
    text_desc.base_size_px = 14.0f;
    text_desc.exclude_ranges = &range;
    text_desc.exclude_range_count = 1u;
    wui_tk_font_face text_face = wui_tk_font_face_nil();
    assert(wui_tk_font_add_file(
        sys, WUI_TK_FONT_REGULAR, wui_tk_cstr(text_path), &text_desc, &text_face) == WUI_TK_OK);

    wui_tk_font_source_desc merge_desc = {0};
    merge_desc.base_size_px = 14.0f;
    merge_desc.flags = WUI_TK_FONT_SOURCE_MERGE;
    wui_tk_font_face merge_face = wui_tk_font_face_nil();
    assert(wui_tk_font_add_file(
        sys, WUI_TK_FONT_REGULAR, wui_tk_cstr(merge_path), &merge_desc, &merge_face) == WUI_TK_OK);
    assert(text_face.index != merge_face.index);

    const uint32_t points[2] = { kept, excluded };
    for (size_t i = 0u; i < 2u; i++) {
        wui_tk_shaped_glyph g = {0};
        assert(wui_tk_font_find_glyph(sys, WUI_TK_FONT_REGULAR, 14.0f, points[i], false, &g) == WUI_TK_OK);
        assert((g.flags & (WUI_TK_GLYPH_MISSING | WUI_TK_GLYPH_FALLBACK_5X7)) == 0u);
        assert(g.codepoint == points[i]);
        assert(g.source_index == (points[i] == excluded ? merge_face.index : text_face.index));
        assert(g.advance_x > 0.0f);
    }
    wui_tk_font_system_destroy(sys);
}

/* A primary face's exclude_ranges hand those code points to a face merged into
 * the same role. The system-font case always runs; the Lucide case reproduces
 * the autoedit desktop atlas (text face excludes U+E13C, merged Lucide serves
 * it) when WUI_TK_TEST_LUCIDE_TTF names the font. */
static void test_merged_face_serves_excluded_range(void) {
    const char *reg_path = resolve_system_ttf(false);
    const char *bold_path = resolve_system_ttf(true);
    if (reg_path == NULL || bold_path == NULL) {
        printf("test_font: skipping merged-face source test (no system TTF found)\n");
        return;
    }
    /* Both faces map 'B', so only the exclusion routes it to the merged face. */
    check_merged_face_serves_excluded_range(reg_path, bold_path, (uint32_t)'A', (uint32_t)'B');

    const char *icon_path = lucide_path();
    if (icon_path != NULL) {
        check_merged_face_serves_excluded_range(inter_regular_path(NULL), icon_path, (uint32_t)'A', 0xE13Cu);
    }
}

static void test_glyph_intern_expand_and_epoch(void) {
    wui_tk_font_session *session = NULL;
    assert(wui_tk_font_new_session(&session) == WUI_TK_OK);
    uint32_t out[4] = { 0xdeadbeefu, 0, 0, 0 };
    assert(wui_tk_glyph_intern_expand(session, 'a', out, 0) == 0);
    assert(out[0] == 0xdeadbeefu);
    assert(wui_tk_glyph_intern_expand(session, 'a', out, 4) == 1);
    assert(out[0] == 'a');

    uint32_t cps[2] = { 'x', 0x0301u };
    uint32_t h = wui_tk_glyph_intern(session, cps, 2);
    assert(wui_tk_grapheme_is_handle(h));
    assert(wui_tk_glyph_intern_expand(session, h, out, 0) == 0);
    assert(wui_tk_glyph_intern_expand(session, h, out, 4) == 2);
    assert(out[0] == 'x' && out[1] == 0x0301u);
    assert(wui_tk_glyph_intern_expand(session, WUI_TK_GRAPHEME_HANDLE_BASE + 0xffffu, out, 0) == 0);

    uint32_t before = wui_tk_glyph_intern_epoch(session);
    uint32_t same[2] = { 'q', 0x0302u };
    (void)wui_tk_glyph_intern(session, same, 2);
    (void)wui_tk_glyph_intern(session, same, 2);
    assert(wui_tk_glyph_intern_epoch(session) == before);

    for (uint32_t i = 0; i < 70000u; i++) {
        uint32_t seq[2] = { 0x41u + (i % 26u), 0x0300u + (i / 26u) };
        (void)wui_tk_glyph_intern(session, seq, 2);
    }
    assert(wui_tk_glyph_intern_epoch(session) == before + 1u);
    wui_tk_font_done_session(session);
}

static void test_cell_font_settings_and_size(void) {
    wui_tk_font_session *session = NULL;
    assert(wui_tk_font_new_session(&session) == WUI_TK_OK);
    wui_tk_font_set_configured_size(session, 12);
    assert(wui_tk_font_configured_size(session) == 12);
    wui_tk_font_size resolved = wui_tk_font_size_resolve(session, (wui_tk_font_size){0});
    assert(resolved.pt == 12 && resolved.scale_120 == 120u);
    assert(wui_tk_font_size_px(session, resolved) == WUI_TK_FONT_PT_TO_PX(12));
    wui_tk_font_set_configured_size(session, WUI_TK_FONT_DEFAULT_SIZE_PT);

    wui_tk_font_settings next = {
        .cell_family = "monospace",
        .cell_size_pt = 11,
        .hinting = WUI_TK_FONT_HINT_SLIGHT,
        .antialias = WUI_TK_FONT_AA_GRAYSCALE,
        .smoothing = true
    };
    assert(wui_tk_font_set_settings(session, &next) == WUI_TK_OK);
    assert(strcmp(wui_tk_font_get_family(session), "monospace") == 0);
    assert(wui_tk_font_configured_size(session) == 11);
    wui_tk_font_settings applied = {0};
    assert(wui_tk_font_get_settings(session, &applied) == WUI_TK_OK);
    assert(strcmp(applied.cell_family, "monospace") == 0);
    assert(applied.cell_size_pt == 11);
    assert(applied.hinting == WUI_TK_FONT_HINT_SLIGHT);
    assert(applied.antialias == WUI_TK_FONT_AA_GRAYSCALE);
    assert(applied.smoothing);

    assert(wui_tk_font_set_settings(session, NULL) == WUI_TK_OK);
    assert(strcmp(wui_tk_font_get_family(session), WUI_TK_FONT_DEFAULT_FAMILY) == 0);
    assert(wui_tk_font_configured_size(session) == WUI_TK_FONT_DEFAULT_SIZE_PT);
    wui_tk_font_done_session(session);
}

typedef struct {
    int total_cells;
    int spans;
} cell_span_accum;

static void accum_span(void *ctx, const wui_tk_glyph_span *span) {
    cell_span_accum *a = (cell_span_accum *)ctx;
    assert(span && span->count > 0 && span->cells && span->tiles);
    a->spans++;
    a->total_cells += span->count;
}

static void test_cell_font_instance_cache_and_draw(void) {
    wui_tk_font_session *session = NULL;
    assert(wui_tk_font_new_session(&session) == WUI_TK_OK);
    /* Tiles need grayscale cell glyphs; subpixel coverage can widen a glyph past its cell. */
    wui_tk_font_global_set_aa_mode(session, WUI_TK_FONT_AA_GRAYSCALE);
#if defined(__APPLE__) && !defined(WUI_TK_USE_CORETEXT)
    /* Use a bundled face so this fixture also works without Fontconfig. */
    wui_tk_font_set_family(session, "/System/Library/Fonts/Menlo.ttc");
#else
    wui_tk_font_set_family(session, "DejaVu Sans Mono,Liberation Mono,monospace");
#endif
    assert(wui_tk_cell_font_init(session));

    wui_tk_font_instance *def = wui_tk_font_instance_default(session);
    assert(def != NULL);
    const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(def);
    assert(m->cell_w > 0 && m->cell_h > 0 && m->baseline > 0);
    assert(wui_tk_font_instance_size_pt(def) > 0);
    assert(wui_tk_font_instance_scale_120(def) == 120u);
    assert(wui_tk_font_instance_weight(def) == WUI_TK_FONT_WEIGHT_REGULAR);
    assert(wui_tk_font_instance_monospace(def));

    wui_tk_font_bind_thread(def);
    wui_tk_cell_metrics tm = wui_tk_font_thread_cell_metrics();
    assert(tm.cell_w == m->cell_w && tm.cell_h == m->cell_h);

    /* Box-drawing and Powerline cell-aligned symbols + 5x7 fallback + unknown box. */
    assert(wui_tk_is_cell_aligned_symbol(0x2500u));
    wui_tk_glyph sym = {0};
    assert(wui_tk_draw_cell_aligned_symbol(0x2500u, &sym));
    assert(sym.width == (uint16_t)m->cell_w && sym.height == (uint16_t)m->cell_h);
    wui_tk_glyph_release(&sym);

    assert(wui_tk_is_cell_aligned_symbol(0xE0B4u));
    assert(wui_tk_is_cell_aligned_symbol(0xE0B6u));
    wui_tk_glyph pl_sym = {0};
    assert(wui_tk_draw_cell_aligned_symbol(0xE0B4u, &pl_sym));
    assert(pl_sym.width == (uint16_t)m->cell_w && pl_sym.height == (uint16_t)m->cell_h);
    assert(!pl_sym.has_subpx_ink);
    wui_tk_glyph_release(&pl_sym);

    wui_tk_glyph g5x7 = {0};
    assert(wui_tk_glyph_prepare(&g5x7, (unsigned)m->cell_w, (unsigned)m->cell_h));
    wui_tk_glyph_render_5x7('A', &g5x7);
    bool g5x7_inked = false;
    for (int y = 0; y < wui_tk_glyph_rows(&g5x7); y++) {
        if (wui_tk_glyph_row_inked(&g5x7, y)) {
            g5x7_inked = true;
            break;
        }
    }
    assert(g5x7_inked);
    wui_tk_glyph_release(&g5x7);

    wui_tk_glyph gbox = {0};
    wui_tk_glyph_render_unknown_box(&gbox);
    assert(gbox.width > 0 && gbox.height > 0);
    wui_tk_glyph_release(&gbox);

    /* Glyph cache fetch, tile, parallel toggle, and segment shaping. */
    wui_tk_glyph_cache_set_parallel(session, true);
    wui_tk_glyph_cache_begin_frame(def, 0xFFFFFFFFu, 0xFF000000u);

    const wui_tk_glyph *gA = wui_tk_glyph_cache_fetch(def, 'A', WUI_TK_FONT_STYLE_NONE);
    assert(gA != NULL);
    const wui_tk_glyph *gA_bold_ph = wui_tk_glyph_cache_fetch_at(def, 'A', WUI_TK_FONT_STYLE_BOLD, 1u);
    assert(gA_bold_ph != NULL);
    /* Use a glyph with vertical stems. A slanted stroke may extend past the cell. */
    const uint32_t *tile = wui_tk_glyph_cache_fetch_tile(def, 'H', WUI_TK_FONT_STYLE_NONE);
    assert(tile != NULL);

    uint32_t seg[5] = { 'h', 'e', 'l', 'l', 'o' };
    cell_span_accum acc = {0};
    assert(wui_tk_glyph_cache_reserve_segment(5));
    wui_tk_glyph_cache_shape_segment(def, seg, 5, WUI_TK_FONT_STYLE_NONE, accum_span, &acc);
    assert(acc.total_cells >= 0 && acc.total_cells <= 5);

    uint32_t seg_comb[4] = { 'e', 0x0301u, '-', '>' };
    cell_span_accum acc_comb = {0};
    wui_tk_glyph_cache_shape_segment(def, seg_comb, 4, WUI_TK_FONT_STYLE_NONE, accum_span, &acc_comb);
    assert(acc_comb.total_cells >= 0 && acc_comb.total_cells <= 4);

    /* Secondary font instance acquisition & ref/unref. */
#if defined(__APPLE__) && !defined(WUI_TK_USE_CORETEXT)
    const char *prop_family = resolve_system_ttf(false);
#else
    const char *prop_family = "DejaVu Sans,sans-serif";
#endif
    wui_tk_font_instance_desc prop_desc = {
        .size = { .pt = 12, .scale_120 = 120u },
        .weight = WUI_TK_FONT_WEIGHT_BOLD_MIN,
        .slant = WUI_TK_FONT_SLANT_ITALIC,
        .proportional = true
    };

    /* Acquiring must not switch the session's configured family, even when the descriptor
     * names another family list. */
    char family_before[256];
    snprintf(family_before, sizeof family_before, "%s", wui_tk_font_get_family(session));
    wui_tk_font_instance_desc foreign_desc = prop_desc;
    foreign_desc.family_list = "DejaVu Sans,sans-serif";
    assert(strcmp(family_before, foreign_desc.family_list) != 0);
    wui_tk_font_instance *foreign = wui_tk_font_instance_acquire(session, &foreign_desc);
    assert(foreign != NULL);
    assert(strcmp(wui_tk_font_get_family(session), family_before) == 0);
    wui_tk_font_instance_unref(foreign);

    wui_tk_font_set_family(session, prop_family);
    wui_tk_font_instance *prop = wui_tk_font_instance_acquire(session, &prop_desc);
    assert(prop != NULL);
    assert(wui_tk_font_instance_weight(prop) == WUI_TK_FONT_WEIGHT_BOLD_MIN);
    assert(!wui_tk_font_instance_monospace(prop));
    wui_tk_font_instance_ref(prop);
    wui_tk_font_instance_unref(prop);
    wui_tk_font_instance_unref(prop);

    wui_tk_glyph_cache_flush_frame(session);
    wui_tk_glyph_cache_flush_deferred();
    wui_tk_font_done_session(session);
}

static void test_lazy_rgba8_and_per_plane_dirty(void) {
    wui_tk_font_system_desc desc = {
        .device_pixel_ratio = 1.0f,
        .flags = WUI_TK_FONT_SYS_DISABLE_SYSTEM_FONTS,
        .aa_mode = WUI_TK_FONT_AA_GRAYSCALE,
    };
    wui_tk_font_system *sys = wui_tk_font_system_create(&desc);
    assert(sys != NULL);
    assert(atomic_load(&sys->grid_slots) == NULL);

    wui_tk_glyph_atlas atlas = {0};
    assert(wui_tk_font_get_atlas(sys, &atlas) == WUI_TK_OK);
    assert(atlas.width == 512u && atlas.height == 512u);
    assert(atlas.r8_pixels != NULL && atlas.rgba8_pixels == NULL);
    assert(atlas.rgba8_stride == 0u);
    assert(atlas.rgba8_upload_serial == 0u);
    assert(atlas.rgba8_dirty_flags == WUI_TK_ATLAS_DIRTY_NONE);

    /* Packing 5x7 grayscale glyphs keeps rgba8_pixels NULL. */
    wui_tk_shaped_glyph g5[8];
    uint32_t g5_n = 0u;
    assert(wui_tk_font_shape_run(
        sys, WUI_TK_FONT_REGULAR, 14.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        WUI_TK_LIT("Gray"), 0.0f, g5, 8u, &g5_n, NULL) == WUI_TK_OK);
    assert(g5_n == 4u);
    assert(wui_tk_font_get_atlas(sys, &atlas) == WUI_TK_OK);
    assert(atlas.rgba8_pixels == NULL);
    assert((atlas.dirty_flags & WUI_TK_ATLAS_DIRTY_REGION) != 0u);
    assert(atlas.rgba8_dirty_flags == WUI_TK_ATLAS_DIRTY_NONE);
    assert(atlas.rgba8_upload_serial == 0u);

    const char *reg_path = inter_regular_path(NULL);
    if (reg_path != NULL) {
        assert(wui_tk_font_add_file(
            sys, WUI_TK_FONT_REGULAR, wui_tk_cstr(reg_path), NULL, NULL) == WUI_TK_OK);

        /* Grayscale TTF glyphs also keep rgba8_pixels NULL. */
        wui_tk_shaped_glyph gray_g[8];
        uint32_t gray_n = 0u;
        assert(wui_tk_font_shape_run(
            sys, WUI_TK_FONT_REGULAR, 14.0f, wui_tk_vec2f_make(0.0f, 0.0f),
            WUI_TK_LIT("Abc"), 0.0f, gray_g, 8u, &gray_n, NULL) == WUI_TK_OK);
        assert(gray_n == 3u);
        assert(wui_tk_font_get_atlas(sys, &atlas) == WUI_TK_OK);
        assert(atlas.rgba8_pixels == NULL);
        assert(atlas.rgba8_upload_serial == 0u);
        assert(atlas.rgba8_dirty_flags == WUI_TK_ATLAS_DIRTY_NONE);

#ifndef WUI_TK_USE_CORETEXT
        /* Subpixel LCD glyphs lazily allocate rgba8_pixels and mark RGBA8 full-dirty. */
        wui_tk_font_set_aa_mode(sys, WUI_TK_FONT_AA_RGB);
        assert(wui_tk_font_get_atlas(sys, &atlas) == WUI_TK_OK);
        assert(atlas.rgba8_pixels == NULL);

        wui_tk_shaped_glyph sub_g[8];
        uint32_t sub_n = 0u;
        assert(wui_tk_font_shape_run(
            sys, WUI_TK_FONT_REGULAR, 14.0f, wui_tk_vec2f_make(0.0f, 0.0f),
            WUI_TK_LIT("Sub"), 0.0f, sub_g, 8u, &sub_n, NULL) == WUI_TK_OK);
        assert(sub_n == 3u);
        assert((sub_g[0].flags & WUI_TK_GLYPH_SUBPX) != 0u);
        assert(wui_tk_font_get_atlas(sys, &atlas) == WUI_TK_OK);
        assert(atlas.rgba8_pixels != NULL);
        assert(atlas.rgba8_stride == atlas.width * 4u);
        assert((atlas.rgba8_dirty_flags & WUI_TK_ATLAS_DIRTY_FULL) != 0u);
        assert(atlas.rgba8_upload_serial > 0u);

        wui_tk_font_atlas_mark_uploaded(sys, atlas.upload_serial);
        assert(wui_tk_font_get_atlas(sys, &atlas) == WUI_TK_OK);
        assert(atlas.dirty_flags == WUI_TK_ATLAS_DIRTY_NONE);
        assert(atlas.rgba8_dirty_flags == WUI_TK_ATLAS_DIRTY_NONE);
        assert(atlas.dirty_base_serial == atlas.upload_serial);
        assert(atlas.rgba8_dirty_base_serial == atlas.rgba8_upload_serial);

        /* Packing a grayscale 5x7 fallback glyph after RGBA8 allocation leaves RGBA8 clean
         * and sample_rgba still falls back to R8 alpha coverage. */
        uint64_t r8_serial = atlas.upload_serial;
        uint64_t rgba_serial = atlas.rgba8_upload_serial;
        wui_tk_shaped_glyph fallback_g = {0};
        assert(wui_tk_font_find_glyph(
            sys, WUI_TK_FONT_REGULAR, 14.0f, 0xE999u, true, &fallback_g) == WUI_TK_OK);
        assert((fallback_g.flags & WUI_TK_GLYPH_FALLBACK_5X7) != 0u);
        assert((fallback_g.flags & WUI_TK_GLYPH_VISIBLE) != 0u);
        assert(wui_tk_font_get_atlas(sys, &atlas) == WUI_TK_OK);
        assert(atlas.upload_serial > r8_serial);
        assert(atlas.rgba8_upload_serial == rgba_serial);
        assert(atlas.rgba8_dirty_flags == WUI_TK_ATLAS_DIRTY_NONE);

        bool found_r8_fallback_ink = false;
        for (uint16_t py = 0u; py < fallback_g.atlas_height && !found_r8_fallback_ink; py++) {
            for (uint16_t px = 0u; px < fallback_g.atlas_width; px++) {
                uint8_t a = wui_tk_font_atlas_sample(
                    sys, fallback_g.atlas_x + (int32_t)px, fallback_g.atlas_y + (int32_t)py);
                if (a > 0u) {
                    wui_tk_color sc = wui_tk_font_atlas_sample_rgba(
                        sys, fallback_g.atlas_x + (int32_t)px, fallback_g.atlas_y + (int32_t)py);
                    assert(sc.r == 255u && sc.g == 255u && sc.b == 255u && sc.a == a);
                    found_r8_fallback_ink = true;
                    break;
                }
            }
        }
        assert(found_r8_fallback_ink);

        /* Atlas reset frees rgba8_pixels back to NULL. */
        wui_tk_font_set_aa_mode(sys, WUI_TK_FONT_AA_GRAYSCALE);
        assert(wui_tk_font_get_atlas(sys, &atlas) == WUI_TK_OK);
        assert(atlas.rgba8_pixels == NULL);
        assert(atlas.rgba8_stride == 0u);
        assert(atlas.dirty_base_serial == 0u);
        assert(atlas.rgba8_dirty_base_serial == 0u);
        assert((atlas.rgba8_dirty_flags & WUI_TK_ATLAS_DIRTY_FULL) != 0u);
#endif
    }

    wui_tk_font_system_destroy(sys);
}

static void test_atlas_grow_epoch_and_uv_rescale(void) {
    const char *reg_path = inter_regular_path(NULL);
    if (reg_path == NULL) {
        return;
    }
    wui_tk_font_system_desc desc = {
        .initial_atlas_size = 64u,
        .max_atlas_size = 512u,
        .flags = WUI_TK_FONT_SYS_DISABLE_SYSTEM_FONTS,
        .aa_mode = WUI_TK_FONT_AA_GRAYSCALE,
    };
    wui_tk_font_system *sys = wui_tk_font_system_create(&desc);
    assert(sys != NULL);
    assert(wui_tk_font_add_file(
        sys, WUI_TK_FONT_REGULAR, wui_tk_cstr(reg_path), NULL, NULL) == WUI_TK_OK);

    wui_tk_shaped_glyph initial_g = {0};
    uint32_t initial_n = 0u;
    assert(wui_tk_font_shape_run(
        sys, WUI_TK_FONT_REGULAR, 14.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        WUI_TK_LIT("A"), 0.0f, &initial_g, 1u, &initial_n, NULL) == WUI_TK_OK);
    assert(initial_n == 1u && (initial_g.flags & WUI_TK_GLYPH_VISIBLE) != 0u);

    wui_tk_glyph_atlas before_atlas = {0};
    assert(wui_tk_font_get_atlas(sys, &before_atlas) == WUI_TK_OK);
    assert(before_atlas.width == 64u && before_atlas.height == 64u);

    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, 200.0f, 40.0f)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect(
        &scene, wui_tk_rect2f_make(0.0f, 0.0f, 20.0f, 20.0f),
        wui_tk_rgb(10, 20, 30), 0.0f, wui_tk_rgba(0, 0, 0, 0), 0.0f, WUI_TK_CORNER_NONE) == WUI_TK_OK);
    assert(wui_tk_scene_add_shaped_glyphs(&scene, &initial_g, 1u, wui_tk_rgb(255, 255, 255)) == WUI_TK_OK);
    assert(scene.instance_count == 2u);
    wui_tk_instance rect_before = scene.instances[0];

    uint64_t epoch_before = wui_tk_font_system_epoch(sys);
    wui_tk_arena arena = {0};
    wui_tk_shaped_glyph *grown_glyphs = NULL;
    uint32_t grown_n = 0u;
    wui_tk_str alpha = WUI_TK_LIT("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789");
    assert(wui_tk_font_shape_run_arena(
        sys, WUI_TK_FONT_REGULAR, 24.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        alpha, 0.0f, &arena, &grown_glyphs, &grown_n, NULL) == WUI_TK_OK);
    assert(grown_n == alpha.len);

    wui_tk_glyph_atlas after_atlas = {0};
    assert(wui_tk_font_get_atlas(sys, &after_atlas) == WUI_TK_OK);
    assert(after_atlas.width > before_atlas.width);
    assert(after_atlas.height > before_atlas.height);
    assert(wui_tk_font_system_epoch(sys) > epoch_before);
    assert(after_atlas.dirty_base_serial == 0u);

    wui_tk_font_rescale_glyph_uvs(
        scene.instances, scene.instance_count,
        before_atlas.width, before_atlas.height,
        after_atlas.width, after_atlas.height);

    /* Non-glyph rect instance stays untouched. */
    assert(memcmp(&scene.instances[0], &rect_before, sizeof(rect_before)) == 0);

    /* Glyph instance recovers exact pixel coordinates in the grown atlas. */
    const wui_tk_instance *gi = &scene.instances[1];
    assert(gi->uv_min_x == wui_tk_to_unorm16((float)initial_g.atlas_x / (float)after_atlas.width));
    assert(gi->uv_min_y == wui_tk_to_unorm16((float)initial_g.atlas_y / (float)after_atlas.height));
    assert(gi->uv_max_x == wui_tk_to_unorm16(
        (float)(initial_g.atlas_x + (int32_t)initial_g.atlas_width) / (float)after_atlas.width));
    assert(gi->uv_max_y == wui_tk_to_unorm16(
        (float)(initial_g.atlas_y + (int32_t)initial_g.atlas_height) / (float)after_atlas.height));

    wui_tk_scene_destroy(&scene);
    wui_tk_arena_destroy(&arena);
    wui_tk_font_system_destroy(sys);
}

#ifdef __linux__
static void test_font_file_versions(void) {
    uint8_t first[FIXTURE_FONT_MAX_BYTES], second[FIXTURE_FONT_MAX_BYTES];
    size_t len = fixture_font_build("First", first, sizeof first);
    assert(len && fixture_font_build("Other", second, sizeof second) == len);
    char path[] = "./wui-font-version-XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0);
    assert(write(fd, first, len) == (ssize_t)len);

    wui_tk_font_system_desc desc = { .flags = WUI_TK_FONT_SYS_DISABLE_SYSTEM_FONTS };
    wui_tk_font_system *a = wui_tk_font_system_create(&desc);
    wui_tk_font_system *b = wui_tk_font_system_create(&desc);
    assert(a && b);
    wui_tk_font_face old, other;
    assert(wui_tk_font_add_file(a, WUI_TK_FONT_REGULAR, wui_tk_cstr(path), NULL, &old) == WUI_TK_OK);
    assert(wui_tk_font_add_file(b, WUI_TK_FONT_REGULAR, wui_tk_cstr(path), NULL, &other) == WUI_TK_OK);
    const wui_tk_font_blob *original = a->sources[old.index - 1u].blob;
    assert(original->len == len);

    /* Change the bytes without changing the path, inode, or length. Set an
     * explicit modification time so the test also works on coarse clocks. */
    assert(pwrite(fd, second, len, 0) == (ssize_t)len);
    const struct timespec times[2] = {{0, UTIME_OMIT}, {1234567890, 0}};
    assert(futimens(fd, times) == 0);
    assert(close(fd) == 0);
    assert(memcmp(original->bytes, first, len) == 0);
    assert(original->bytes == b->sources[other.index - 1u].blob->bytes);
    assert(wui_tk_font_add_file(b, WUI_TK_FONT_REGULAR, wui_tk_cstr(path), NULL, &other) == WUI_TK_OK);
    assert(unlink(path) == 0);
    const wui_tk_font_blob *replacement = b->sources[other.index - 1u].blob;
    assert(replacement->len == len && memcmp(replacement->bytes, second, len) == 0);
    wui_tk_font_system_destroy(b);
    assert(memcmp(original->bytes, first, len) == 0);
    wui_tk_font_system_destroy(a);
}
#endif

static void test_mmap_and_face_deduplication(void) {
    const char *reg_path = inter_regular_path(NULL);
    const char *bold_path = inter_bold_path(NULL);
    if (reg_path == NULL) {
        return;
    }

    wui_tk_font_system_desc desc = { .flags = WUI_TK_FONT_SYS_DISABLE_SYSTEM_FONTS };
    wui_tk_font_system *sys = wui_tk_font_system_create(&desc);
    assert(sys != NULL);

    /* Attaching the same file to REGULAR and BOLD deduplicates both mmap blob and be_face. */
    wui_tk_font_face reg_face = wui_tk_font_face_nil();
    wui_tk_font_face bold_face = wui_tk_font_face_nil();
    assert(wui_tk_font_add_file(
        sys, WUI_TK_FONT_REGULAR, wui_tk_cstr(reg_path), NULL, &reg_face) == WUI_TK_OK);
    assert(wui_tk_font_add_file(
        sys, WUI_TK_FONT_BOLD, wui_tk_cstr(reg_path), NULL, &bold_face) == WUI_TK_OK);
    assert(!wui_tk_font_face_eq(reg_face, bold_face));
    assert(wui_tk_font_face_is_valid(sys, reg_face));
    assert(wui_tk_font_face_is_valid(sys, bold_face));

    const wui_tk_font_source *reg_src = &sys->sources[reg_face.index - 1u];
    const wui_tk_font_source *bold_src = &sys->sources[bold_face.index - 1u];
    assert(reg_src->blob != NULL && reg_src->blob == bold_src->blob);
    assert(reg_src->blob->kind == WUI_TK_FONT_BLOB_MMAP);
    assert(reg_src->shared_face != NULL && reg_src->shared_face == bold_src->shared_face);
    assert(reg_src->be_face == bold_src->be_face);
    assert(reg_src->shared_face->refcount == 2u);
    assert(reg_src->blob->refcount == 3u); /* 1 from shared_face + 2 from sources. */

    /* Borrowed bytes with identical (bytes, len, face_index) also deduplicate blob and be_face. */
    size_t buf_len = 0u;
    uint8_t *buf = read_entire_file(reg_path, &buf_len);
    wui_tk_font_source_desc borrow_desc = { .flags = WUI_TK_FONT_SOURCE_BORROW_BYTES };
    wui_tk_font_face mono_face = wui_tk_font_face_nil();
    wui_tk_font_face mono_bold_face = wui_tk_font_face_nil();
    assert(wui_tk_font_add_bytes(
        sys, WUI_TK_FONT_MONO, wui_tk_bytes_from(buf, buf_len), &borrow_desc, &mono_face) == WUI_TK_OK);
    assert(wui_tk_font_add_bytes(
        sys, WUI_TK_FONT_MONO_BOLD, wui_tk_bytes_from(buf, buf_len), &borrow_desc, &mono_bold_face) == WUI_TK_OK);

    const wui_tk_font_source *mono_src = &sys->sources[mono_face.index - 1u];
    const wui_tk_font_source *mb_src = &sys->sources[mono_bold_face.index - 1u];
    assert(mono_src->blob == mb_src->blob);
    assert(mono_src->blob->kind == WUI_TK_FONT_BLOB_BORROWED);
    assert(mono_src->shared_face == mb_src->shared_face);
    assert(mono_src->shared_face->refcount == 2u);

    /* Both roles report identical metrics and shape cleanly. */
    wui_tk_font_metrics m_reg = {0}, m_bold = {0};
    assert(wui_tk_font_get_metrics(sys, WUI_TK_FONT_REGULAR, 16.0f, &m_reg) == WUI_TK_OK);
    assert(wui_tk_font_get_metrics(sys, WUI_TK_FONT_BOLD, 16.0f, &m_bold) == WUI_TK_OK);
    assert(fabsf(m_reg.baseline_px - m_bold.baseline_px) < 1e-5f);
    assert(fabsf(m_reg.cap_center_px - m_bold.cap_center_px) < 1e-5f);

    /* Replacing REGULAR keeps BOLD valid and drops shared_face refcount to 1. */
    if (bold_path != NULL && strcmp(bold_path, reg_path) != 0) {
        assert(wui_tk_font_add_file(
            sys, WUI_TK_FONT_REGULAR, wui_tk_cstr(bold_path), NULL, NULL) == WUI_TK_OK);
        assert(!wui_tk_font_face_is_valid(sys, reg_face));
        assert(wui_tk_font_face_is_valid(sys, bold_face));
        assert(sys->sources[bold_face.index - 1u].shared_face->refcount == 1u);
        wui_tk_shaped_glyph bg[8];
        uint32_t bn = 0u;
        assert(wui_tk_font_shape_run(
            sys, WUI_TK_FONT_BOLD, 14.0f, wui_tk_vec2f_make(0.0f, 0.0f),
            WUI_TK_LIT("Bold"), 0.0f, bg, 8u, &bn, NULL) == WUI_TK_OK);
        assert(bn == 4u);
    }

    wui_tk_font_system_clear(sys);
    assert(sys->shared_faces_head == NULL);
    assert(sys->blobs_head == NULL);

    wui_tk_font_system_destroy(sys);
    free(buf);
}

static void test_measure_text_does_not_pack_atlas(void) {
    /* 1. 5x7 fallback path: measure_text, hit_test_x, and word_break do not touch the atlas. */
    wui_tk_font_system_desc desc = {
        .flags = WUI_TK_FONT_SYS_DISABLE_SYSTEM_FONTS,
        .aa_mode = WUI_TK_FONT_AA_GRAYSCALE,
    };
    wui_tk_font_system *sys = wui_tk_font_system_create(&desc);
    assert(sys != NULL);

    wui_tk_font_metrics m5 = {0};
    assert(wui_tk_font_get_metrics(sys, WUI_TK_FONT_REGULAR, 16.0f, &m5) == WUI_TK_OK);
    wui_tk_glyph_atlas atlas = {0};
    assert(wui_tk_font_get_atlas(sys, &atlas) == WUI_TK_OK);
    wui_tk_font_atlas_mark_uploaded(sys, atlas.upload_serial);
    uint64_t serial_before = atlas.upload_serial;

    wui_tk_str sample = WUI_TK_LIT("Sphinx of black quartz, judge my vow!\t0123456789\nNext line");
    wui_tk_text_bounds mb = {0};
    assert(wui_tk_font_measure_text(sys, WUI_TK_FONT_REGULAR, 16.0f, sample, 140.0f, &mb) == WUI_TK_OK);
    assert(mb.width > 0.0f && mb.line_count >= 2u && mb.glyph_count > 0u);

    size_t hit_byte = 0u;
    float hit_x = 0.0f;
    assert(wui_tk_font_hit_test_x(
        sys, WUI_TK_FONT_REGULAR, 16.0f, WUI_TK_LIT("Unbaked 5x7"), 30.0f, &hit_byte, &hit_x) == WUI_TK_OK);
    size_t brk_end = 0u;
    float brk_w = 0.0f;
    assert(wui_tk_font_word_break(
        sys, WUI_TK_FONT_REGULAR, 16.0f, WUI_TK_LIT("Unbaked 5x7 wrap test"), 60.0f, &brk_end, &brk_w) == WUI_TK_OK);
    assert(brk_end > 0u);

    assert(wui_tk_font_get_atlas(sys, &atlas) == WUI_TK_OK);
    assert(atlas.upload_serial == serial_before);
    assert(atlas.dirty_flags == WUI_TK_ATLAS_DIRTY_NONE);

    wui_tk_arena arena = {0};
    wui_tk_shaped_glyph *shaped = NULL;
    uint32_t shaped_n = 0u;
    wui_tk_text_bounds sb = {0};
    assert(wui_tk_font_shape_run_arena(
        sys, WUI_TK_FONT_REGULAR, 16.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        sample, 140.0f, &arena, &shaped, &shaped_n, &sb) == WUI_TK_OK);
    assert(fabsf(mb.width - sb.width) < 1e-4f);
    assert(fabsf(mb.height - sb.height) < 1e-4f);
    assert(mb.line_count == sb.line_count);
    assert(mb.glyph_count == sb.glyph_count);
    assert(shaped_n == sb.glyph_count);

    /* 2. TTF path: measure_text, hit_test_x, and word_break leave upload_serial unchanged. */
    const char *reg_path = inter_regular_path(NULL);
    if (reg_path != NULL) {
        assert(wui_tk_font_add_file(
            sys, WUI_TK_FONT_REGULAR, wui_tk_cstr(reg_path), NULL, NULL) == WUI_TK_OK);
        wui_tk_font_metrics mt = {0};
        assert(wui_tk_font_get_metrics(sys, WUI_TK_FONT_REGULAR, 16.0f, &mt) == WUI_TK_OK);
        assert(wui_tk_font_get_atlas(sys, &atlas) == WUI_TK_OK);
        wui_tk_font_atlas_mark_uploaded(sys, atlas.upload_serial);
        serial_before = atlas.upload_serial;

        wui_tk_text_bounds mb_ttf = {0};
        assert(wui_tk_font_measure_text(
            sys, WUI_TK_FONT_REGULAR, 16.0f, sample, 160.0f, &mb_ttf) == WUI_TK_OK);
        assert(mb_ttf.width > 0.0f && mb_ttf.line_count >= 2u && mb_ttf.glyph_count > 0u);
        assert(wui_tk_font_hit_test_x(
            sys, WUI_TK_FONT_REGULAR, 16.0f, WUI_TK_LIT("ZyXwVuTsRqPoNmLkJi"), 45.0f,
            &hit_byte, &hit_x) == WUI_TK_OK);
        assert(hit_byte > 0u && hit_x > 0.0f);
        assert(wui_tk_font_word_break(
            sys, WUI_TK_FONT_REGULAR, 16.0f, WUI_TK_LIT("Pack my box with five dozen liquor jugs"),
            80.0f, &brk_end, &brk_w) == WUI_TK_OK);
        assert(brk_end > 0u && brk_w <= 80.0f);

        assert(wui_tk_font_get_atlas(sys, &atlas) == WUI_TK_OK);
        assert(atlas.upload_serial == serial_before);
        assert(atlas.dirty_flags == WUI_TK_ATLAS_DIRTY_NONE);

        wui_tk_arena_reset(&arena);
        wui_tk_text_bounds sb_ttf = {0};
        assert(wui_tk_font_shape_run_arena(
            sys, WUI_TK_FONT_REGULAR, 16.0f, wui_tk_vec2f_make(0.0f, 0.0f),
            sample, 160.0f, &arena, &shaped, &shaped_n, &sb_ttf) == WUI_TK_OK);
        assert(fabsf(mb_ttf.width - sb_ttf.width) < 1e-4f);
        assert(fabsf(mb_ttf.height - sb_ttf.height) < 1e-4f);
        assert(mb_ttf.line_count == sb_ttf.line_count);
        assert(mb_ttf.glyph_count == sb_ttf.glyph_count);

        assert(wui_tk_font_get_atlas(sys, &atlas) == WUI_TK_OK);
        assert(atlas.upload_serial > serial_before);
    }

    wui_tk_arena_destroy(&arena);
    wui_tk_font_system_destroy(sys);
}

static void test_word_shape_cache_hit_invalidation_and_filter(void) {
    wui_tk_font_system_desc desc = {
        .flags = WUI_TK_FONT_SYS_DISABLE_SYSTEM_FONTS,
        .aa_mode = WUI_TK_FONT_AA_GRAYSCALE,
    };
    wui_tk_font_system *sys = wui_tk_font_system_create(&desc);
    assert(sys != NULL);
    assert(sys->word_cache == NULL);

    /* Fallback 5x7 shaping (no TTF attached) must never populate the word cache. */
    wui_tk_shaped_glyph fb[32];
    uint32_t fb_n = 0u;
    for (int i = 0; i < 4; i++) {
        assert(wui_tk_font_shape_run(
            sys, WUI_TK_FONT_REGULAR, 16.0f, wui_tk_vec2f_make(0.0f, 0.0f),
            WUI_TK_LIT("Fallback5x7"), 0.0f, fb, 32u, &fb_n, NULL) == WUI_TK_OK);
        assert(fb_n == 11u);
    }
    assert(sys->word_cache != NULL);
    assert(sys->word_cache->glyph_used == 0u);
    assert(sys->word_cache->key_used == 0u);
    assert(sys->word_cache->hit_count == 0u);

    const char *reg_path = inter_regular_path(NULL);
    if (reg_path == NULL) {
        wui_tk_font_system_destroy(sys);
        return;
    }

    uint64_t se_before_add = sys->shape_epoch;
    assert(wui_tk_font_add_file(
        sys, WUI_TK_FONT_REGULAR, wui_tk_cstr(reg_path), NULL, NULL) == WUI_TK_OK);
    assert(sys->shape_epoch == se_before_add + 1u);

    /* (a) 2-hit promotion filter + bit-exact ASCII/kerning/UTF-8 shaping hits. */
    wui_tk_str sample = WUI_TK_LIT("AVATAR To Wave caf\xC3\xA9 na\xC3\xAFve");
    wui_tk_shaped_glyph g1[64], g2[64], g3[64];
    uint32_t n1 = 0u, n2 = 0u, n3 = 0u;
    wui_tk_text_bounds b1 = {0}, b2 = {0}, b3 = {0};

    /* 1st encounter: records seen tags only; does not pollute pools. */
    assert(wui_tk_font_shape_run(
        sys, WUI_TK_FONT_REGULAR, 16.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        sample, 0.0f, g1, 64u, &n1, &b1) == WUI_TK_OK);
    assert(n1 > 0u);
    assert(sys->word_cache->hit_count == 0u);
    assert(sys->word_cache->glyph_used == 0u);
    assert(sys->word_cache->key_used == 0u);

    /* Transient 1-shot words ("101", "102", "103") never enter key_pool, while repeated "Frame" does. */
    const char *frames[3] = { "Frame 101", "Frame 102", "Frame 103" };
    for (int f = 0; f < 3; f++) {
        wui_tk_shaped_glyph fg[16];
        uint32_t fn = 0u;
        assert(wui_tk_font_shape_run(
            sys, WUI_TK_FONT_REGULAR, 16.0f, wui_tk_vec2f_make(0.0f, 0.0f),
            wui_tk_cstr(frames[f]), 0.0f, fg, 16u, &fn, NULL) == WUI_TK_OK);
        assert(fn == 9u);
    }
    assert(sys->word_cache->hit_count == 1u);
    assert(sys->word_cache->key_used == 5u);

    /* 2nd encounter of sample: promotes all 5 words without hitting yet. */
    assert(wui_tk_font_shape_run(
        sys, WUI_TK_FONT_REGULAR, 16.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        sample, 0.0f, g2, 64u, &n2, &b2) == WUI_TK_OK);
    assert(n2 == n1);
    assert(memcmp(g2, g1, (size_t)n1 * sizeof(g1[0])) == 0);
    assert(memcmp(&b2, &b1, sizeof(b1)) == 0);
    assert(sys->word_cache->hit_count == 1u);
    assert(sys->word_cache->glyph_used > 5u);
    assert(sys->word_cache->key_used > 5u);

    /* 3rd encounter of sample: hits all 5 cached words bit-for-bit identically. */
    assert(wui_tk_font_shape_run(
        sys, WUI_TK_FONT_REGULAR, 16.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        sample, 0.0f, g3, 64u, &n3, &b3) == WUI_TK_OK);
    assert(n3 == n1);
    assert(memcmp(g3, g1, (size_t)n1 * sizeof(g1[0])) == 0);
    assert(memcmp(&b3, &b1, sizeof(b1)) == 0);
    assert(sys->word_cache->hit_count == 6u);

    /* Size invariance: shaping sample at 20px hits the same reference-size entries bit-identically. */
    wui_tk_shaped_glyph g20[64], g20_ref[64];
    uint32_t n20 = 0u, n20_ref = 0u;
    wui_tk_text_bounds b20 = {0}, b20_ref = {0};
    assert(wui_tk_font_shape_run(
        sys, WUI_TK_FONT_REGULAR, 20.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        sample, 0.0f, g20, 64u, &n20, &b20) == WUI_TK_OK);
    assert(sys->word_cache->hit_count == 11u);

    wui_tk_font_system *ref_sys = wui_tk_font_system_create(&desc);
    assert(ref_sys != NULL);
    assert(wui_tk_font_add_file(
        ref_sys, WUI_TK_FONT_REGULAR, wui_tk_cstr(reg_path), NULL, NULL) == WUI_TK_OK);
    assert(wui_tk_font_shape_run(
        ref_sys, WUI_TK_FONT_REGULAR, 20.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        sample, 0.0f, g20_ref, 64u, &n20_ref, &b20_ref) == WUI_TK_OK);
    assert(n20 == n20_ref);
    assert(memcmp(&b20, &b20_ref, sizeof(b20)) == 0);
    for (uint32_t i = 0u; i < n20; i++) {
        assert(g20[i].glyph_index == g20_ref[i].glyph_index);
        assert(g20[i].codepoint == g20_ref[i].codepoint);
        assert(g20[i].byte_offset == g20_ref[i].byte_offset);
        assert(g20[i].cluster == g20_ref[i].cluster);
        assert(g20[i].advance_x == g20_ref[i].advance_x);
        assert(g20[i].offset_x == g20_ref[i].offset_x);
        assert(g20[i].offset_y == g20_ref[i].offset_y);
        assert(g20[i].quad.x == g20_ref[i].quad.x);
        assert(g20[i].quad.y == g20_ref[i].quad.y);
        assert(g20[i].quad.width == g20_ref[i].quad.width);
        assert(g20[i].quad.height == g20_ref[i].quad.height);
    }
    wui_tk_font_system_destroy(ref_sys);

    /* CRLF handling: words adjacent to '\r' skip cache cleanly without corruption. */
    wui_tk_shaped_glyph cr_g[32];
    uint32_t cr_n = 0u;
    for (int i = 0; i < 3; i++) {
        assert(wui_tk_font_shape_run(
            sys, WUI_TK_FONT_REGULAR, 16.0f, wui_tk_vec2f_make(0.0f, 0.0f),
            WUI_TK_LIT("AVATAR\r\nWave"), 0.0f, cr_g, 32u, &cr_n, NULL) == WUI_TK_OK);
        assert(cr_n == 10u);
    }

    /* (c) DPR, hinting, and AA mode changes must not invalidate shape_epoch or cached words. */
    uint64_t se_stable = sys->shape_epoch;
    uint32_t hits_before_cfg = sys->word_cache->hit_count;
    wui_tk_font_system_set_dpr(sys, 2.0f);
    wui_tk_font_set_hint_style(sys, WUI_TK_FONT_HINT_SLIGHT);
    wui_tk_font_set_aa_mode(sys, WUI_TK_FONT_AA_RGB);
    assert(sys->shape_epoch == se_stable);
    assert(wui_tk_font_shape_run(
        sys, WUI_TK_FONT_REGULAR, 16.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        sample, 0.0f, g3, 64u, &n3, &b3) == WUI_TK_OK);
    assert(sys->word_cache->hit_count == hits_before_cfg + 5u);
    wui_tk_font_system_set_dpr(sys, 1.0f);
    wui_tk_font_set_aa_mode(sys, WUI_TK_FONT_AA_GRAYSCALE);

    /* (b) Invalidation on enable_system_fallback, add_file, and clear. */
    uint64_t se = sys->shape_epoch;
    uint32_t hits = sys->word_cache->hit_count;
    assert(wui_tk_font_enable_system_fallback(sys, WUI_TK_FONT_REGULAR, 400u) == WUI_TK_OK);
    assert(sys->shape_epoch == se + 1u);
    assert(wui_tk_font_shape_run(
        sys, WUI_TK_FONT_REGULAR, 16.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        sample, 0.0f, g3, 64u, &n3, &b3) == WUI_TK_OK);
    assert(sys->word_cache->shape_epoch == sys->shape_epoch);
    assert(sys->word_cache->hit_count == hits);
    assert(sys->word_cache->glyph_used == 0u);
    assert(wui_tk_font_shape_run(
        sys, WUI_TK_FONT_REGULAR, 16.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        sample, 0.0f, g3, 64u, &n3, &b3) == WUI_TK_OK);
    assert(wui_tk_font_shape_run(
        sys, WUI_TK_FONT_REGULAR, 16.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        sample, 0.0f, g3, 64u, &n3, &b3) == WUI_TK_OK);
    assert(sys->word_cache->hit_count == hits + 5u);

    se = sys->shape_epoch;
    hits = sys->word_cache->hit_count;
    assert(wui_tk_font_add_file(
        sys, WUI_TK_FONT_REGULAR, wui_tk_cstr(reg_path), NULL, NULL) == WUI_TK_OK);
    assert(sys->shape_epoch == se + 1u);
    assert(wui_tk_font_shape_run(
        sys, WUI_TK_FONT_REGULAR, 16.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        sample, 0.0f, g3, 64u, &n3, &b3) == WUI_TK_OK);
    assert(sys->word_cache->hit_count == hits);
    assert(sys->word_cache->glyph_used == 0u);

    se = sys->shape_epoch;
    wui_tk_font_system_clear(sys);
    assert(sys->shape_epoch == se + 1u);

    /* (d) Missing / unmapped glyphs in a TTF-backed role must never enter the cache,
     * and discarding missing glyphs advances shape_epoch. */
    assert(wui_tk_font_add_file(
        sys, WUI_TK_FONT_REGULAR, wui_tk_cstr(reg_path), NULL, NULL) == WUI_TK_OK);
    for (int i = 0; i < 4; i++) {
        wui_tk_shaped_glyph mg[16];
        uint32_t mn = 0u;
        assert(wui_tk_font_shape_run(
            sys, WUI_TK_FONT_REGULAR, 16.0f, wui_tk_vec2f_make(0.0f, 0.0f),
            WUI_TK_LIT("Hi\xF3\xBF\xBF\xBD"), 0.0f, mg, 16u, &mn, NULL) == WUI_TK_OK);
        assert(mn == 3u);
    }
    assert(sys->word_cache->glyph_used == 0u);
    assert(sys->word_cache->key_used == 0u);

    se = sys->shape_epoch;
    assert(wui_tk_font_discard_missing_glyphs(sys));
    assert(sys->shape_epoch == se + 1u);

    wui_tk_font_system_destroy(sys);
}

static void test_icon_font_forces_grayscale_aa(void) {
    bool is_inter = false;
    const char *reg_path = inter_regular_path(&is_inter);
    if (!reg_path) {
        return;
    }

    wui_tk_font_system *sys = wui_tk_font_system_create(NULL);
    assert(sys != NULL);
    wui_tk_font_set_aa_mode(sys, WUI_TK_FONT_AA_RGB);

    assert(wui_tk_font_add_file(
        sys, WUI_TK_FONT_REGULAR, wui_tk_cstr(reg_path), NULL, NULL) == WUI_TK_OK);
    assert(wui_tk_font_add_file(
        sys, WUI_TK_FONT_ICON, wui_tk_cstr(reg_path), NULL, NULL) == WUI_TK_OK);

    wui_tk_font_source_desc centered = {0};
    centered.flags = WUI_TK_FONT_SOURCE_CENTER_ON_LINE;
    assert(wui_tk_font_add_file(
        sys, WUI_TK_FONT_BOLD, wui_tk_cstr(reg_path), &centered, NULL) == WUI_TK_OK);

    wui_tk_shaped_glyph g_reg = {0}, g_icon = {0}, g_center = {0};
    uint32_t n = 0u;
    assert(wui_tk_font_shape_run(
        sys, WUI_TK_FONT_REGULAR, 16.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        WUI_TK_LIT("A"), 0.0f, &g_reg, 1u, &n, NULL) == WUI_TK_OK && n == 1u);
    assert((g_reg.flags & WUI_TK_GLYPH_VISIBLE) != 0u);
#ifndef __APPLE__
    assert((g_reg.flags & WUI_TK_GLYPH_SUBPX) != 0u);
#endif

    assert(wui_tk_font_shape_run(
        sys, WUI_TK_FONT_ICON, 16.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        WUI_TK_LIT("A"), 0.0f, &g_icon, 1u, &n, NULL) == WUI_TK_OK && n == 1u);
    assert((g_icon.flags & WUI_TK_GLYPH_VISIBLE) != 0u);
    assert((g_icon.flags & WUI_TK_GLYPH_SUBPX) == 0u);

    assert(wui_tk_font_shape_run(
        sys, WUI_TK_FONT_BOLD, 16.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        WUI_TK_LIT("A"), 0.0f, &g_center, 1u, &n, NULL) == WUI_TK_OK && n == 1u);
    assert((g_center.flags & WUI_TK_GLYPH_VISIBLE) != 0u);
    assert((g_center.flags & WUI_TK_GLYPH_SUBPX) == 0u);

    wui_tk_font_system_destroy(sys);
}

static void test_atlas_wide_glyph_and_ub_guards(void) {
    /* Extreme initial_atlas_size / max_atlas_size clamp safely without pow2 wrap to 0. */
    wui_tk_font_system_desc huge_desc = {
        .initial_atlas_size = 64u,
        .max_atlas_size = UINT32_MAX,
        .flags = WUI_TK_FONT_SYS_DISABLE_SYSTEM_FONTS,
        .aa_mode = WUI_TK_FONT_AA_GRAYSCALE,
    };
    wui_tk_font_system *sys = wui_tk_font_system_create(&huge_desc);
    assert(sys != NULL);
    assert(sys->atlas.width == 64u && sys->atlas.max_size == 16384u);

    /* Packing a glyph wider than the current atlas width grows the atlas instead of overflowing. */
    wui_tk_raster_bitmap wide_bm = {0};
    assert(wui_tk_raster_bitmap_alloc(&wide_bm, 100u, 10u, false));
    memset(wide_bm.alpha, 0xAB, 100u * 10u);
    int16_t gx = 0, gy = 0;
    assert(wui_tk_atlas_pack(sys, &wide_bm, &gx, &gy));
    assert(sys->atlas.width >= 128u && gx >= 0 && gy >= 0);
    assert(wui_tk_font_atlas_sample(sys, gx + 99, gy + 9) == 0xABu);
    wui_tk_raster_bitmap_destroy(&wide_bm);

    /* shape_grid_run rejects NULL output buffer when out_cap > 0. */
    uint32_t cp = 'A';
    uint32_t out_n = 0u;
    assert(wui_tk_font_shape_grid_run(
        sys, WUI_TK_FONT_MONO, 14.0f, &cp, 1u, 0u, 0u, NULL, 4u, &out_n) ==
           WUI_TK_ERR_INVALID_ARG);

    /* Non-finite / huge size_px and {NULL, >0} italic family_list must not trigger UB. */
    wui_tk_font_metrics m = {0};
    wui_tk_font5x7_metrics(INFINITY, 1.0f, &m);
    assert(isfinite(m.line_height_px) && m.line_height_px > 0.0f);
    assert(wui_tk_font_get_metrics(sys, WUI_TK_FONT_REGULAR, 1e30f, &m) == WUI_TK_OK);
    assert(isfinite(m.line_height_px) && m.line_height_px > 0.0f);

    wui_tk_font_desc bad_fam = {
        .role = WUI_TK_FONT_REGULAR,
        .flags = WUI_TK_FONT_DESC_ITALIC,
        .size_px = 14.0f,
        .device_pixel_ratio = 1.0f,
        .family_list = wui_tk_str_from(NULL, 5u),
    };
    wui_tk_text_bounds tb = {0};
    assert(wui_tk_font_measure_text_desc(sys, &bad_fam, WUI_TK_LIT("Hi"), 0.0f, &tb) == WUI_TK_OK);

    /* Zero-sized glyphs reject color/subpx planes without memset(NULL, 0, 0) or NULL+0 UB. */
    wui_tk_glyph zero_g = {0};
    assert(!wui_tk_glyph_color_plane(&zero_g));
    assert(!wui_tk_glyph_subpx_plane(&zero_g));
    zero_g.width = 4u;
    assert(!wui_tk_glyph_subpx_plane(&zero_g));

    /* Huge cell point size saturates cleanly in wui_tk_font_size_px without signed overflow. */
    wui_tk_font_size big_sz = { .pt = INT_MAX, .scale_120 = 120u };
    int big_px = wui_tk_font_size_px(NULL, big_sz);
    assert(big_px > 0 && big_px <= UINT16_MAX / 4);

    wui_tk_font_system_destroy(sys);
}

/* Four solid rows and four checkerboard rows make coverage and bearing
 * regressions visible without depending on the host's emoji fonts. */
static const char test_bdf[] =
    "STARTFONT 2.1\nFONT -WUITK-Test-Medium-R-Normal--8-80-72-72-C-80-ISO10646-1\n"
    "SIZE 8 72 72\nFONTBOUNDINGBOX 8 8 0 -2\nSTARTPROPERTIES 5\n"
    "FONT_ASCENT 6\nFONT_DESCENT 2\nPIXEL_SIZE 8\n"
    "CHARSET_REGISTRY \"ISO10646\"\nCHARSET_ENCODING \"1\"\nENDPROPERTIES\n"
    "CHARS 1\nSTARTCHAR X\nENCODING 88\nSWIDTH 1000 0\nDWIDTH 8 0\n"
    "BBX 8 8 0 -2\nBITMAP\nF0\nF0\nF0\nF0\nAA\n55\nAA\n55\nENDCHAR\nENDFONT\n";

#ifndef _WIN32
static void test_fixed_strike_cell(void) {
    char path[PATH_MAX];
    const char *tmp = getenv("TMPDIR");
    int n = snprintf(path, sizeof path, "%s/wui-tk-cell-XXXXXX", tmp && *tmp ? tmp : ".");
    assert(n > 0 && (size_t)n < sizeof path);
    int fd = mkstemp(path);
    assert(fd >= 0);
    assert(write(fd, test_bdf, sizeof test_bdf - 1) == (ssize_t)(sizeof test_bdf - 1));
    assert(close(fd) == 0);

    wui_tk_font_session *session = NULL;
    assert(wui_tk_font_new_session(&session) == WUI_TK_OK);
    assert(wui_tk_font_set_settings(session, &(wui_tk_font_settings){
               .cell_family = path, .cell_size_pt = 6,
           }) == WUI_TK_OK);
    wui_tk_grid_cell_metrics native, nearest;
    assert(wui_tk_grid_get_cell_metrics(session, (wui_tk_grid_font){0}, &native) == WUI_TK_OK);
    assert(wui_tk_grid_get_cell_metrics(session, (wui_tk_grid_font){ .scale_120 = 240 },
                                        &nearest) == WUI_TK_OK);
    wui_tk_font_done_session(session);
    assert(unlink(path) == 0);

    assert(native.pixel_size == 8 && nearest.pixel_size == 16);
    assert(native.cell_w == 8 && native.cell_h == 8 && native.baseline == 6);
    assert(nearest.cell_w == 8 && nearest.cell_h == 8 && nearest.baseline == 6);
}
#endif

static void test_fixed_strike_size(void) {
    wui_tk_font_system_desc desc = { .flags = WUI_TK_FONT_SYS_DISABLE_SYSTEM_FONTS };
    wui_tk_font_system *sys = wui_tk_font_system_create(&desc);
    assert(sys);
    const wui_tk_font_backend *be = sys->backend;
    if (!be || strcmp(be->name, "freetype")) {
        wui_tk_font_system_destroy(sys);
        return;
    }
    wui_tk_raster_bitmap bm = {0};
    void *face = be->open_memory_face(sys, (const uint8_t *)test_bdf, sizeof(test_bdf) - 1u, NULL, 0, NULL);
    /* FreeType can be built without the BDF driver. */
    if (face) {
#ifndef _WIN32
        test_fixed_strike_cell();
#endif
        uint32_t glyph = be->nominal_glyph(face, 'X');
        assert(glyph);
        for (unsigned px = 4; px <= 16; px *= 2) {
            float scale = (float)px / WUI_TK_FONT_REF_SIZE_PX;
            assert(be->rasterize_glyph(sys, face, glyph, scale, scale, px == 16 ? 2.0f : 1.0f, 0, 0, &bm));
            assert(!bm.is_color && bm.width == px && bm.height == px);
            assert(bm.top == (int32_t)(px * 3u / 4u) && bm.left == 0);
            assert(bm.alpha[0] == 255 && bm.alpha[px - 1] == 0);
            if (px == 4) assert(bm.alpha[8] == 127 || bm.alpha[8] == 128);
        }
        be->close_face(sys, face);
    }
    static const char *const paths[] = {
        "/usr/share/fonts/noto/NotoColorEmoji.ttf",
        "/usr/share/fonts/truetype/noto/NotoColorEmoji.ttf",
        "/usr/share/fonts/google-noto-color-emoji-fonts/NotoColorEmoji.ttf",
    };
    const char *path = wui_tk_test_first_existing(paths, sizeof(paths) / sizeof(paths[0]));
    if (path) {
        size_t len;
        uint8_t *bytes = read_entire_file(path, &len);
        assert(bytes);
        face = be->open_memory_face(sys, bytes, len, NULL, 0, NULL);
        assert(face);
        uint32_t glyph = be->nominal_glyph(face, 0x1F355u);
        assert(glyph);
        for (unsigned dpr = 1; dpr <= 2; dpr++) {
            float scale = (16.0f * dpr) / WUI_TK_FONT_REF_SIZE_PX;
            assert(be->rasterize_glyph(sys, face, glyph, scale, scale, (float)dpr, 0, 0, &bm));
            assert(bm.is_color && !bm.is_subpx && bm.height >= 14 * dpr && bm.height <= 22 * dpr);
            assert(bm.top >= (int32_t)(12 * dpr) && bm.top <= (int32_t)(18 * dpr));
            assert(fabsf((float)bm.width - bm.advance_x_px) <= 1);
            bool translucent = false, colored = false;
            for (uint32_t i = 0; i < bm.width * bm.height; i++) {
                const uint8_t *c = &bm.rgba8[4 * i];
                assert(c[3] == bm.alpha[i]);
                if (c[3] && c[3] < 255) translucent = true;
                if (c[3] && c[0] > c[2]) colored = true;
            }
            assert(translucent && colored);
        }
        be->close_face(sys, face);
        free(bytes);
    }
    wui_tk_raster_bitmap_destroy(&bm);
    wui_tk_font_system_destroy(sys);
}

/* A named instance reports its own weight, not the one of the default instance in the OS/2 table.
 * Otherwise a bold instance would get synthetic bold on top. */
static void test_named_instance_weight(void) {
    wui_tk_font_system_desc desc = { .flags = WUI_TK_FONT_SYS_DISABLE_SYSTEM_FONTS };
    wui_tk_font_system *sys = wui_tk_font_system_create(&desc);
    assert(sys);
    if (sys->backend && strcmp(sys->backend->name, "freetype") == 0) {
        uint8_t bytes[FIXTURE_FONT_MAX_BYTES];
        size_t len = fixture_font_build_features("Wui Tk Variable", 0u, 0u, FIXTURE_FONT_VARIABLE,
                                                 bytes, sizeof(bytes));
        assert(len > 0u);
        static const uint32_t want[] = { 400u, 400u, 900u };
        for (uint32_t instance = 0u; instance < 3u; instance++) {
            wui_tk_font_source meta = {0};
            void *face = sys->backend->open_memory_face(sys, bytes, len, NULL, instance << 16, &meta);
            assert(face);
            assert(meta.weight == want[instance] && !meta.is_italic);
            sys->backend->close_face(sys, face);
        }
    }
    wui_tk_font_system_destroy(sys);
}

/* A scalable glyph with color layers rasterizes in color, although it also has an outline. */
static void test_layered_color_glyph(void) {
    wui_tk_font_system_desc desc = { .flags = WUI_TK_FONT_SYS_DISABLE_SYSTEM_FONTS };
    wui_tk_font_system *sys = wui_tk_font_system_create(&desc);
    assert(sys);
    if (sys->backend && strcmp(sys->backend->name, "freetype") == 0) {
        uint8_t bytes[FIXTURE_FONT_MAX_BYTES];
        size_t len = fixture_font_build_features("Wui Tk Color", 0u, 0u, FIXTURE_FONT_COLOR, bytes,
                                                 sizeof(bytes));
        assert(len > 0u);
        wui_tk_font_source meta = {0};
        void *face = sys->backend->open_memory_face(sys, bytes, len, NULL, 0u, &meta);
        assert(face && meta.has_color);
        wui_tk_raster_bitmap bm = {0};
        const float scale = 20.0f / WUI_TK_FONT_REF_SIZE_PX;
        assert(sys->backend->rasterize_glyph(sys, face, sys->backend->nominal_glyph(face, 'A'), scale,
                                             scale, 1.0f, 0u, 0u, &bm));
        assert(bm.is_color && bm.width > 0u && bm.height > 0u);
        const uint8_t *c = &bm.rgba8[4u * (bm.height / 2u * bm.width + bm.width / 2u)];
        assert(c[0] == 255u && c[1] == 0u && c[2] == 0u && c[3] == 255u);
        wui_tk_raster_bitmap_destroy(&bm);
        sys->backend->close_face(sys, face);
    }
    wui_tk_font_system_destroy(sys);
}

#if !defined(_WIN32) && !defined(WUI_TK_USE_CORETEXT)
static wui_tk_cell_metrics family_metrics(const char *family) {
    wui_tk_font_session *session = NULL;
    assert(wui_tk_font_new_session(&session) == WUI_TK_OK);
    wui_tk_font_set_family(session, family);
    wui_tk_cell_metrics m = {0};
    if (wui_tk_cell_font_init(session)) {
        m = *wui_tk_font_instance_metrics(wui_tk_font_instance_default(session));
    }
    wui_tk_font_done_session(session);
    return m;
}

/* A file or directory in the working directory must not shadow a family of the same name. */
static void test_family_name_is_not_a_path(void) {
    wui_tk_cell_metrics want = family_metrics("monospace");
    char old[PATH_MAX];
    const char *tmp = getenv("TMPDIR");
    char dir[PATH_MAX];
    int n = snprintf(dir, sizeof(dir), "%s/wui-tk-font-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    assert(n > 0 && (size_t)n < sizeof(dir) && getcwd(old, sizeof(old)));
    assert(mkdtemp(dir) && chdir(dir) == 0 && mkdir("monospace", 0700) == 0);
    wui_tk_cell_metrics got = family_metrics("monospace");
    assert(rmdir("monospace") == 0 && chdir(old) == 0 && rmdir(dir) == 0);
    assert(got.cell_w == want.cell_w && got.cell_h == want.cell_h && got.baseline == want.baseline);
}
#endif

int main(void) {
    bool fc_retained = wui_tk_test_fc_retain();
    test_font5x7_zero_ttf_fallback();
    test_fixed_strike_size();
    test_named_instance_weight();
    test_layered_color_glyph();
#if !defined(_WIN32) && !defined(WUI_TK_USE_CORETEXT)
    test_family_name_is_not_a_path();
#endif
    test_poisoned_empty_slices();
    test_inter_and_lucide_shaping_and_metrics();
    test_grid_shaping_phases_and_parallel_cache();
    test_atlas_growth_and_system_fallback();
    test_sequence1_bold_12px_crispness_and_subpx();
    test_find_glyph_prepare_and_async_scan();
    test_merged_face_serves_excluded_range();
    test_lazy_rgba8_and_per_plane_dirty();
    test_atlas_grow_epoch_and_uv_rescale();
#ifdef __linux__
    test_font_file_versions();
#endif
    test_mmap_and_face_deduplication();
    test_measure_text_does_not_pack_atlas();
    test_word_shape_cache_hit_invalidation_and_filter();
    test_icon_font_forces_grayscale_aa();
    test_glyph_intern_expand_and_epoch();
    test_cell_font_settings_and_size();
    test_cell_font_instance_cache_and_draw();
    test_atlas_wide_glyph_and_ub_guards();
    wui_tk_test_fc_release(fc_retained);
    printf("test_font: all assertions passed\n");
    return 0;
}
