/* Unit tests for wui_tk font, icon, shaping, grid cache, and atlas layers under ASan/UBSan. */

#include "wui_tk/arena.h"
#include "wui_tk/font.h"
#include "wui_tk/icons.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *resolve_test_font_path(const char *env_name, const char *fallback) {
    const char *v = getenv(env_name);
    return (v != NULL && v[0] != '\0') ? v : fallback;
}

static const char *inter_regular_path(void) {
    return resolve_test_font_path(
        "WUI_TK_TEST_INTER_TTF",
        "/mnt/HDD/GitHub/autoedit/src/AutoEdit/Text/Fonts/Inter-Regular.ttf");
}

static const char *inter_bold_path(void) {
    return resolve_test_font_path(
        "WUI_TK_TEST_INTER_BOLD_TTF",
        "/mnt/HDD/GitHub/autoedit/src/AutoEdit/Text/Fonts/Inter-Bold.ttf");
}

static const char *lucide_path(void) {
    return resolve_test_font_path(
        "WUI_TK_TEST_LUCIDE_TTF",
        "/mnt/HDD/GitHub/autoedit/src/AutoEdit/UI/Toolkit/Fonts/Lucide.ttf");
}

static uint8_t *read_entire_file(const char *path, size_t *out_len) {
    *out_len = 0u;
    FILE *fp = fopen(path, "rb");
    assert(fp != NULL);
    assert(fseek(fp, 0, SEEK_END) == 0);
    long sz = ftell(fp);
    assert(sz > 0);
    assert(fseek(fp, 0, SEEK_SET) == 0);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    assert(buf != NULL);
    size_t got = fread(buf, 1u, (size_t)sz, fp);
    fclose(fp);
    assert(got == (size_t)sz);
    *out_len = got;
    return buf;
}

static bool atlas_region_has_nonzero(const wui_tk_font_system *sys, const wui_tk_shaped_glyph *g) {
    if ((g->flags & WUI_TK_GLYPH_VISIBLE) == 0u || g->atlas_width == 0u || g->atlas_height == 0u) {
        return false;
    }
    for (uint16_t y = 0u; y < g->atlas_height; y++) {
        for (uint16_t x = 0u; x < g->atlas_width; x++) {
            if (wui_tk_font_atlas_sample(sys, g->atlas_x + (int32_t)x, g->atlas_y + (int32_t)y) > 0u) {
                return true;
            }
        }
    }
    return false;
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

    /* Verify R8 + RGBA8 atlas dirty tracking and upload acknowledgement. */
    wui_tk_glyph_atlas atlas = {0};
    assert(wui_tk_font_get_atlas(sys, &atlas) == WUI_TK_OK);
    assert(atlas.r8_pixels != NULL && atlas.rgba8_pixels != NULL);
    assert(atlas.width >= 1024u && atlas.height >= 1024u);
    assert((atlas.dirty_flags & WUI_TK_ATLAS_DIRTY_REGION) != 0u);
    assert(!wui_tk_rect2i_is_empty(atlas.dirty_rect));

    wui_tk_color c = wui_tk_font_atlas_sample_rgba(
        sys, glyphs[0].atlas_x, glyphs[0].atlas_y);
    assert(c.r == 255u && c.g == 255u && c.b == 255u && c.a > 0u);

    wui_tk_font_atlas_mark_uploaded(sys, atlas.upload_serial);
    assert(wui_tk_font_get_atlas(sys, &atlas) == WUI_TK_OK);
    assert(atlas.dirty_flags == WUI_TK_ATLAS_DIRTY_NONE);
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
    wui_tk_font_system *sys = wui_tk_font_system_create(NULL);
    assert(sys != NULL);

    /* Load Inter-Regular.ttf via copied bytes and immediately free the caller buffer. */
    size_t inter_len = 0u;
    uint8_t *inter_buf = read_entire_file(inter_regular_path(), &inter_len);
    wui_tk_font_face inter_face = wui_tk_font_face_nil();
    assert(wui_tk_font_add_bytes(
        sys, WUI_TK_FONT_REGULAR, wui_tk_bytes_from(inter_buf, inter_len), NULL, &inter_face) == WUI_TK_OK);
    free(inter_buf);
    assert(!wui_tk_font_face_is_nil(inter_face));
    assert(wui_tk_font_face_is_valid(sys, inter_face));
    assert(wui_tk_font_has_face(sys, WUI_TK_FONT_REGULAR));

    /* Load Inter-Bold.ttf via wui_tk_font_add_file. */
    wui_tk_font_face bold_face = wui_tk_font_face_nil();
    assert(wui_tk_font_add_file(
        sys, WUI_TK_FONT_BOLD, wui_tk_cstr(inter_bold_path()), NULL, &bold_face) == WUI_TK_OK);
    assert(!wui_tk_font_face_is_nil(bold_face));

    /* Load Lucide.ttf via borrowed bytes kept alive until system destroy. */
    size_t lucide_len = 0u;
    uint8_t *lucide_buf = read_entire_file(lucide_path(), &lucide_len);
    wui_tk_font_source_desc icon_desc = {0};
    icon_desc.base_size_px = 14.0f;
    icon_desc.flags = WUI_TK_FONT_SOURCE_CENTER_ON_LINE | WUI_TK_FONT_SOURCE_BORROW_BYTES;
    wui_tk_font_face icon_face = wui_tk_font_face_nil();
    assert(wui_tk_font_add_bytes(
        sys, WUI_TK_FONT_ICON, wui_tk_bytes_from(lucide_buf, lucide_len), &icon_desc, &icon_face) == WUI_TK_OK);
    assert(!wui_tk_font_face_is_nil(icon_face));

    /* Check cap_center_px centering metrics against rendered 'H' ink bounds. */
    wui_tk_font_metrics metrics = {0};
    assert(wui_tk_font_get_metrics(sys, WUI_TK_FONT_REGULAR, 14.0f, &metrics) == WUI_TK_OK);
    float cap_center = wui_tk_font_cap_center(sys, WUI_TK_FONT_REGULAR, 14.0f);
    assert(fabsf(cap_center - metrics.cap_center_px) < 1e-5f);
    assert(fabsf(cap_center - 7.0f) < 1.0f);

    wui_tk_shaped_glyph h_glyph = {0};
    uint32_t h_count = 0u;
    assert(wui_tk_font_shape_run(
        sys, WUI_TK_FONT_REGULAR, 14.0f, wui_tk_vec2f_make(0.0f, 0.0f),
        WUI_TK_LIT("H"), 0.0f, &h_glyph, 1u, &h_count, NULL) == WUI_TK_OK);
    assert(h_count == 1u);
    float h_ink_mid_y = h_glyph.quad.y + h_glyph.local_ink.y + h_glyph.local_ink.height * 0.5f;
    assert(fabsf(h_ink_mid_y - cap_center) < 0.25f);

    /* Check HarfBuzz kerning ("AV") and Lucide PUA fallback (WUI_TK_ICON_PLAY " Play"). */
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
    assert(av_glyphs[0].advance_x < a_only.advance_x);

    wui_tk_arena arena = {0};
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

    /* Now load Inter-Regular under MONO and test parallel cache mode + grid run shaping. */
    assert(wui_tk_font_add_file(
        sys, WUI_TK_FONT_MONO, wui_tk_cstr(inter_regular_path()), NULL, NULL) == WUI_TK_OK);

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
    wui_tk_font_system_desc desc = {0};
    desc.initial_atlas_size = 64u;
    desc.max_atlas_size = 512u;
    wui_tk_font_system *sys = wui_tk_font_system_create(&desc);
    assert(sys != NULL);
    assert(wui_tk_font_add_file(
        sys, WUI_TK_FONT_REGULAR, wui_tk_cstr(inter_regular_path()), NULL, NULL) == WUI_TK_OK);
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

int main(void) {
    test_font5x7_zero_ttf_fallback();
    test_poisoned_empty_slices();
    test_inter_and_lucide_shaping_and_metrics();
    test_grid_shaping_phases_and_parallel_cache();
    test_atlas_growth_and_system_fallback();
    printf("test_font: all assertions passed\n");
    return 0;
}
