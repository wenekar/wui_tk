/* Pixel-space proportional text run tests (WUI_TK_OP_TEXT_RUN with WUI_TK_OP_FLAG_PIXEL_COORDS):
 * CPU pixels against the session text helpers, clipping, wrapping, line height, device pixel
 * ratio, synthetic styles, color and subpixel glyph conversion on the CPU and in GPU staging,
 * atlas behavior under measurement and drawing churn and when a frame's glyphs exceed the
 * atlas, frame requests after dropped glyphs, retained CPU repaint after a font epoch change or
 * an atlas reclaim and partial repaint of a saturated frame, GPU frame building and atlas
 * caching per session and across reclaims, and CPU and Vulkan parity. The in-memory fixture
 * font (tests/font/fixture_font.h) draws every printable ASCII character except the space as a
 * box from 0.05 to 0.55 em horizontally and from the baseline to 0.7 em above it, with a 0.6 em
 * advance, so expected pixels follow from the font size. Each case runs as a separate test
 * process selected by its name; a case that needs an unavailable feature exits with 77. */

/* The CPU kernels come first: on Windows, the font internals include <windows.h>, whose
 * "far" macro would break the kernel declarations. */
#include "render/cpu/kernels.h"
#include "font/spi/scene_text.h"

#include "font/internal.h"
#include "font/internal/session.h"
#include "font/internal/shared.h"
#include "font/spi/text.h"
#include "scene/spi/text_run.h"
#include "wui_tk/font.h"
#include "wui_tk/render.h"
#include "wui_tk/scene.h"

#ifdef WUI_TK_ENABLE_CELL_GRID
#include "render/gpu/grid_build.h"
#include "wui_tk/gpu.h"
#include "wui_tk/grid.h"
#endif

#include "../font/fixture_font.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SKIP 77
#define CANVAS_W 320
#define CANVAS_H 160
#define BG 0xFF000000u
#define FG 0xFFFFFFFFu

static uint8_t g_fixture[FIXTURE_FONT_MAX_BYTES];
static size_t g_fixture_len;
static uint8_t g_second[FIXTURE_FONT_MAX_BYTES];
static size_t g_second_len;

static wui_tk_color argb(uint32_t v) {
    return wui_tk_color_from_argb32(v);
}

static void build_fixtures(void) {
    g_fixture_len = fixture_font_build("WUI TK RUN FIXTURE", g_fixture, sizeof(g_fixture));
    g_second_len = fixture_font_build("WUI TK RUN SECOND", g_second, sizeof(g_second));
    assert(g_fixture_len > 0u && g_second_len > 0u);
}

/* Creates a session whose regular role uses the fixture font, with grayscale antialiasing and
 * no hinting so that box edges on pixel boundaries rasterize to full coverage. */
static wui_tk_font_session *new_session(float dpr, wui_tk_font_aa_mode aa) {
    wui_tk_font_session *s = NULL;
    assert(wui_tk_font_new_session(&s) == WUI_TK_OK);
    const wui_tk_font_settings settings = {
        .hinting = WUI_TK_FONT_HINT_NONE,
        .antialias = aa,
    };
    assert(wui_tk_font_set_settings(s, &settings) == WUI_TK_OK);
    const wui_tk_font_attach_args args = { .role = WUI_TK_FONT_REGULAR };
    assert(wui_tk_font_attach_memory(s, g_fixture, g_fixture_len, &args) == WUI_TK_OK);
    wui_tk_font_begin_frame(s, dpr);
    return s;
}

/* Replaces the role-based font system of s with one whose glyph atlas grows from
 * initial_atlas to at most max_atlas pixels square and that holds the fixture font as its
 * regular face. */
static wui_tk_font_system *use_small_atlas(wui_tk_font_session *s, uint32_t initial_atlas,
                                           uint32_t max_atlas) {
    wui_tk_font_shared_system_destroy(s);
    const wui_tk_font_system_desc desc = {
        .device_pixel_ratio = 1.0f,
        .initial_atlas_size = initial_atlas,
        .max_atlas_size = max_atlas,
        .flags = WUI_TK_FONT_SYS_DISABLE_SYSTEM_FONTS,
        .hint_style = (uint32_t)WUI_TK_FONT_HINT_NONE,
        .aa_mode = (uint32_t)WUI_TK_FONT_AA_GRAYSCALE,
        .session = s,
    };
    s->role_system = wui_tk_font_system_create(&desc);
    assert(s->role_system != NULL);
    assert(wui_tk_font_add_bytes(s->role_system, WUI_TK_FONT_REGULAR,
                                 wui_tk_bytes_from(g_fixture, g_fixture_len), NULL, NULL) ==
           WUI_TK_OK);
    return s->role_system;
}

#ifdef WUI_TK_ENABLE_CELL_GRID
/* Fills the glyph atlas of s, which must start at its maximum size, with logical layouts of
 * growing sizes until a glyph finds no space, then starts a frame, which empties the atlas.
 * An atlas at its maximum size cannot grow, so filling it changes no epoch, and an epoch
 * change after the call comes from the reclaim alone. */
static void force_reclaim(wui_tk_font_session *s) {
    wui_tk_font_system *sys = wui_tk_font_shared_system_peek(s);
    assert(sys->atlas.width == sys->atlas.max_size && !sys->atlas.overflowed);
    const uint32_t reclaims = sys->atlas_reclaim_count;
    uint64_t before = 0u;
    uint64_t filled = 0u;
    assert(wui_tk_font_get_epoch(s, &before) == WUI_TK_OK);
    wui_tk_arena arena = {0};
    for (int k = 0; !sys->atlas.overflowed; k++) {
        assert(k < 64);
        wui_tk_shaped_glyph *glyphs = NULL;
        uint32_t count = 0u;
        assert(wui_tk_font_shape_run_arena(sys, WUI_TK_FONT_REGULAR, 30.0f + 2.0f * (float)k,
                                           wui_tk_vec2f_make(0.0f, 0.0f), WUI_TK_LIT("H"), 0.0f,
                                           &arena, &glyphs, &count, NULL) == WUI_TK_OK);
        wui_tk_arena_reset(&arena);
    }
    wui_tk_arena_destroy(&arena);
    assert(wui_tk_font_get_epoch(s, &filled) == WUI_TK_OK && filled == before);
    wui_tk_font_begin_frame(s, 1.0f);
    assert(sys->atlas_reclaim_count == reclaims + 1u && !sys->atlas.overflowed);
}
#endif

static void fill(uint32_t *px, size_t n, uint32_t v) {
    for (size_t i = 0u; i < n; i++) {
        px[i] = v;
    }
}

static void render_cpu(wui_tk_font_session *s, const wui_tk_scene *scene, uint32_t *px) {
    fill(px, (size_t)CANVAS_W * CANVAS_H, BG);
    wui_tk_render_scene_cpu_clipped(scene, s, NULL, px, CANVAS_W, CANVAS_H, CANVAS_W,
                                    wui_tk_rect2i_make(0, 0, CANVAS_W, CANVAS_H));
}

/* Returns the bounding box of the pixels that differ from bg inside r. */
static wui_tk_rect2i ink_box(const uint32_t *px, wui_tk_rect2i r, uint32_t bg) {
    int x0 = INT32_MAX, y0 = INT32_MAX, x1 = INT32_MIN, y1 = INT32_MIN;
    for (int y = r.y; y < r.y + r.height; y++) {
        for (int x = r.x; x < r.x + r.width; x++) {
            if (px[(size_t)y * CANVAS_W + (size_t)x] != bg) {
                x0 = x < x0 ? x : x0;
                y0 = y < y0 ? y : y0;
                x1 = x + 1 > x1 ? x + 1 : x1;
                y1 = y + 1 > y1 ? y + 1 : y1;
            }
        }
    }
    if (x0 == INT32_MAX) {
        return wui_tk_rect2i_make(0, 0, 0, 0);
    }
    return wui_tk_rect2i_make(x0, y0, x1 - x0, y1 - y0);
}

static wui_tk_rect2i whole_canvas(void) {
    return wui_tk_rect2i_make(0, 0, CANVAS_W, CANVAS_H);
}

static uint32_t px_at(const uint32_t *px, int x, int y) {
    return px[(size_t)y * CANVAS_W + (size_t)x];
}

static wui_tk_scene_text_style run_style(float size_px) {
    return (wui_tk_scene_text_style){ .size_px = size_px, .color = argb(FG) };
}

static wui_tk_font_text_style helper_style(float size_px, float dpr) {
    return (wui_tk_font_text_style){ .size_px = size_px, .device_pixel_ratio = dpr };
}

/* Asserts that glyph box i of text (a printable non-space character) is fully covered with
 * FG and that the pixels just outside its left and right edges at mid height are BG. */
static void expect_box(const uint32_t *px, wui_tk_font_session *s, const char *text, size_t i,
                       wui_tk_vec2i origin, float size, float dpr) {
    const wui_tk_font_text_style hs = helper_style(size, dpr);
    float caret = 0.0f;
    assert(wui_tk_font_get_caret_x(s, &hs, wui_tk_cstr(text), i, &caret) == WUI_TK_OK);
    wui_tk_font_text_metrics m;
    assert(wui_tk_font_get_text_metrics(s, &hs, &m) == WUI_TK_OK);
    int left = origin.x + (int)lroundf(caret + 0.05f * size);
    int right = origin.x + (int)lroundf(caret + 0.55f * size);
    int bottom = origin.y + (int)lroundf(m.baseline_px);
    int top = bottom - (int)lroundf(0.7f * size);
    int mid = (top + bottom) / 2;
    for (int x = left; x < right; x++) {
        assert(px_at(px, x, mid) == FG);
    }
    for (int y = top; y < bottom; y++) {
        assert(px_at(px, (left + right) / 2, y) == FG);
    }
    assert(px_at(px, left - 1, mid) == BG);
    assert(px_at(px, right, mid) == BG);
    assert(px_at(px, (left + right) / 2, top - 1) == BG);
    assert(px_at(px, (left + right) / 2, bottom) == BG);
}

static int case_cpu_pixels(void) {
    static uint32_t px[CANVAS_W * CANVAS_H];
    wui_tk_font_session *s = new_session(1.0f, WUI_TK_FONT_AA_GRAYSCALE);
    const char *text = "HI HH";
    const float size = 20.0f;
    const wui_tk_vec2i origin = { 10, 20 };
    wui_tk_scene scene = {0};
    const wui_tk_scene_text_style st = run_style(size);
    assert(wui_tk_scene_add_text_run_px(&scene, wui_tk_rect2i_make(origin.x, origin.y, 200, 40),
                                        wui_tk_cstr(text), &st) == WUI_TK_OK);
    render_cpu(s, &scene, px);

    const size_t glyphs[] = { 0u, 1u, 3u, 4u };
    for (size_t g = 0u; g < sizeof(glyphs) / sizeof(glyphs[0]); g++) {
        expect_box(px, s, text, glyphs[g], origin, size, 1.0f);
    }
    /* The ink spans the measured extent minus the side bearings of the first and last box. */
    const wui_tk_font_text_style hs = helper_style(size, 1.0f);
    wui_tk_font_text_extent ext;
    assert(wui_tk_font_measure_text_px(s, &hs, wui_tk_cstr(text), 0.0f, &ext) == WUI_TK_OK);
    wui_tk_rect2i ink = ink_box(px, whole_canvas(), BG);
    assert(ink.x == origin.x + (int)lroundf(0.05f * size));
    assert(ink.x + ink.width == origin.x + (int)lroundf(ext.width_px - 0.05f * size));
    assert(ink.height == (int)lroundf(0.7f * size));

    /* Without a font session the run draws nothing. */
    static uint32_t full[CANVAS_W * CANVAS_H];
    fill(full, (size_t)CANVAS_W * CANVAS_H, BG);
    wui_tk_render_scene_cpu_clipped(&scene, NULL, NULL, full, CANVAS_W, CANVAS_H, CANVAS_W,
                                    whole_canvas());
    assert(wui_tk_rect2i_is_empty(ink_box(full, whole_canvas(), BG)));

    /* Without the session's role-based font system the run draws nothing either. */
    wui_tk_font_session *bare = NULL;
    assert(wui_tk_font_new_session(&bare) == WUI_TK_OK);
    render_cpu(bare, &scene, full);
    assert(wui_tk_rect2i_is_empty(ink_box(full, whole_canvas(), BG)));
    assert(wui_tk_font_shared_system_peek(bare) == NULL);
    wui_tk_font_done_session(bare);

    /* Half-transparent text blends with the background. */
    wui_tk_scene_text_style half = st;
    half.color = argb(0x80FFFFFFu);
    assert(wui_tk_scene_reset(&scene, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_add_text_run_px(&scene, wui_tk_rect2i_make(origin.x, origin.y, 200, 40),
                                        wui_tk_cstr(text), &half) == WUI_TK_OK);
    render_cpu(s, &scene, px);
    wui_tk_font_text_metrics m;
    assert(wui_tk_font_get_text_metrics(s, &hs, &m) == WUI_TK_OK);
    uint32_t c = px_at(px, origin.x + 6, origin.y + (int)m.baseline_px - 5);
    assert(c != BG && c != FG && (c & 0xFFu) > 0x20u && (c & 0xFFu) < 0xF0u);

    wui_tk_scene_destroy(&scene);
    wui_tk_font_done_session(s);
    puts("PASS: CPU text run pixels match the session text helpers");
    return 0;
}

static int case_clip(void) {
    static uint32_t px[CANVAS_W * CANVAS_H];
    static uint32_t ref[CANVAS_W * CANVAS_H];
    wui_tk_font_session *s = new_session(1.0f, WUI_TK_FONT_AA_GRAYSCALE);
    const wui_tk_scene_text_style st = run_style(20.0f);
    const wui_tk_rect2i box = wui_tk_rect2i_make(10, 20, 200, 40);
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_add_text_run_px(&scene, box, WUI_TK_LIT("HHHHHHHH"), &st) == WUI_TK_OK);
    render_cpu(s, &scene, ref);

    /* A pixel clip keeps exactly the unclipped pixels inside it. */
    const wui_tk_rect2i clip = wui_tk_rect2i_make(30, 25, 37, 9);
    assert(wui_tk_scene_reset(&scene, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_push_clip_px(&scene, clip) == WUI_TK_OK);
    assert(wui_tk_scene_add_text_run_px(&scene, box, WUI_TK_LIT("HHHHHHHH"), &st) == WUI_TK_OK);
    assert(wui_tk_scene_pop_clip_px(&scene) == WUI_TK_OK);
    render_cpu(s, &scene, px);
    bool inside_ink = false;
    for (int y = 0; y < CANVAS_H; y++) {
        for (int x = 0; x < CANVAS_W; x++) {
            bool in = wui_tk_rect2i_contains(clip, wui_tk_vec2i_make(x, y));
            uint32_t want = in ? px_at(ref, x, y) : BG;
            assert(px_at(px, x, y) == want);
            inside_ink = inside_ink || (in && want != BG);
        }
    }
    assert(inside_ink);

    /* The paint clip of the CPU entry point clips the run the same way. */
    fill(px, (size_t)CANVAS_W * CANVAS_H, BG);
    assert(wui_tk_scene_reset(&scene, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_add_text_run_px(&scene, box, WUI_TK_LIT("HHHHHHHH"), &st) == WUI_TK_OK);
    wui_tk_render_scene_cpu_clipped(&scene, s, NULL, px, CANVAS_W, CANVAS_H, CANVAS_W, clip);
    for (int y = 0; y < CANVAS_H; y++) {
        for (int x = 0; x < CANVAS_W; x++) {
            bool in = wui_tk_rect2i_contains(clip, wui_tk_vec2i_make(x, y));
            assert(px_at(px, x, y) == (in ? px_at(ref, x, y) : BG));
        }
    }

    /* Glyphs beyond the ink box (bounds extended by the font size) are clipped: the run's
     * bounds here end 8 pixels after their start, so ink stops at 8 + 20 pixels, inside the
     * third box (pixels 25 to 35 after the start). */
    assert(wui_tk_scene_reset(&scene, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_add_text_run_px(&scene, wui_tk_rect2i_make(10, 20, 8, 1),
                                        WUI_TK_LIT("HHHHHHHH"), &st) == WUI_TK_OK);
    render_cpu(s, &scene, px);
    wui_tk_rect2i ink = ink_box(px, whole_canvas(), BG);
    assert(!wui_tk_rect2i_is_empty(ink) && ink.x + ink.width == 10 + 8 + 20);
    assert(ink.y + ink.height <= 20 + 1 + 20);

    wui_tk_scene_destroy(&scene);
    wui_tk_font_done_session(s);
    puts("PASS: text runs honor pixel clips, paint clips, and their ink box");
    return 0;
}

/* Replay only the damage. Changes to clips, color, wrap, and bounds can
 * affect glyphs whose text and positions remain unchanged. */
static int case_damage(void) {
    static uint32_t px[CANVAS_W * CANVAS_H], ref[CANVAS_W * CANVAS_H];
    static const char *const words[] = {
        "alphabet", "alphabeti", "alphabetic", "alphabet", "alpha bet",
        "     ", "two lines of text", "one line", "repaint", "repaint",
    };
    wui_tk_font_session *s = new_session(2.0f, WUI_TK_FONT_AA_GRAYSCALE);
    wui_tk_scene scene = {0};
    wui_tk_damage_tracker tracker = {0};
    wui_tk_damage damage;
    for (unsigned i = 0; i < 240; ++i) {
        const char *text = words[i % (sizeof(words) / sizeof(words[0]))];
        wui_tk_scene_text_style style = run_style(i < 10 ? 20.0f : 12.0f + (float)(i / 15));
        style.wrap_width_px = i % 10 == 6 ? 68.0f : 0.0f;
        if (i % 10 == 9) style.color = argb(0x80CCBBAAu);
        int x = i < 20 ? 12 : (int)(i / 5 % 7) * 20 - 25;
        int width = i < 20 ? (int)strlen(text) * 12 : (int)(i / 8 % 6) * 39 + 1;
        const wui_tk_rect2i box = wui_tk_rect2i_make(x, 24, width, 48);
        const wui_tk_rect2i clip = wui_tk_rect2i_make(15, 26, 196, 64);
        assert(wui_tk_scene_reset(&scene, (wui_tk_rect2f){0}) == WUI_TK_OK);
        assert(wui_tk_scene_add_rect_px(&scene, whole_canvas(), argb(BG)) == WUI_TK_OK);
        int radius = i < 10 ? 0 : (int)(i / 3 % 4) * 6;
        assert(wui_tk_scene_push_rounded_clip_px(&scene, clip, radius) == WUI_TK_OK);
        assert(wui_tk_scene_add_text_run_px(&scene, box, wui_tk_str_from(text, strlen(text)),
                                            &style) == WUI_TK_OK);
        assert(wui_tk_scene_pop_clip_px(&scene) == WUI_TK_OK);
        assert(scene.ops[2].kind == WUI_TK_OP_TEXT_RUN && scene.ops[2].text_change_from == 0u);
        wui_tk_font_prepare_text_damage(s, &scene);
        wui_tk_damage_track(&tracker, &scene, &damage);
        render_cpu(s, &scene, ref);
        if (i == 0) {
            assert(wui_tk_damage_is_all(&damage));
            memcpy(px, ref, sizeof(px));
            continue;
        }
        assert(!wui_tk_damage_is_all(&damage));
        if (i == 2) {
            assert(damage.count == 1 && damage.rects[0].height <= 20);
            assert(damage.rects[0].x >= x + 9 * 12 && damage.rects[0].width <= 12);
        }
        for (int j = 0; j < damage.count; ++j) {
            wui_tk_render_scene_cpu_clipped(&scene, s, NULL, px, CANVAS_W, CANVAS_H,
                                            CANVAS_W, damage.rects[j]);
        }
        assert(memcmp(px, ref, sizeof(px)) == 0);
    }
    wui_tk_damage_tracker_destroy(&tracker);
    wui_tk_scene_destroy(&scene);
    wui_tk_font_done_session(s);
    puts("PASS: glyph damage preserves the pixels of a full repaint");
    return 0;
}

static int case_layout(void) {
    static uint32_t px[CANVAS_W * CANVAS_H];
    wui_tk_font_session *s = new_session(1.0f, WUI_TK_FONT_AA_GRAYSCALE);
    const float size = 20.0f;
    const wui_tk_vec2i origin = { 10, 10 };

    /* Two words of 24 pixels wrap at 30 pixels onto lines 30 pixels apart; the 10-pixel
     * difference to the font size adds 5 pixels above each line. */
    wui_tk_scene_text_style st = run_style(size);
    st.wrap_width_px = 30.0f;
    st.line_height_px = 30.0f;
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_add_text_run_px(&scene, wui_tk_rect2i_make(origin.x, origin.y, 40, 60),
                                        WUI_TK_LIT("HH HH"), &st) == WUI_TK_OK);
    render_cpu(s, &scene, px);
    const wui_tk_font_text_style hs = helper_style(size, 1.0f);
    wui_tk_font_text_extent ext;
    assert(wui_tk_font_measure_text_px(s, &hs, WUI_TK_LIT("HH HH"), 30.0f, &ext) == WUI_TK_OK);
    assert(ext.line_count == 2u);
    expect_box(px, s, "HH", 0u, wui_tk_vec2i_make(origin.x, origin.y + 5), size, 1.0f);
    expect_box(px, s, "HH", 1u, wui_tk_vec2i_make(origin.x, origin.y + 5), size, 1.0f);
    expect_box(px, s, "HH", 0u, wui_tk_vec2i_make(origin.x, origin.y + 35), size, 1.0f);
    wui_tk_rect2i ink = ink_box(px, whole_canvas(), BG);
    assert(ink.width == (int)lroundf(24.0f - 0.05f * size - 0.05f * size));

    /* A line feed starts a line; without a line height the lines are the font size apart. */
    st = run_style(size);
    assert(wui_tk_scene_reset(&scene, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_add_text_run_px(&scene, wui_tk_rect2i_make(origin.x, origin.y, 40, 60),
                                        WUI_TK_LIT("H\nH"), &st) == WUI_TK_OK);
    render_cpu(s, &scene, px);
    expect_box(px, s, "H", 0u, origin, size, 1.0f);
    expect_box(px, s, "H", 0u, wui_tk_vec2i_make(origin.x, origin.y + 20), size, 1.0f);

    /* A family resolves through a family chain, whose synthetic oblique slants an upright
     * face and whose synthetic bold widens it. */
    const wui_tk_font_attach_args args = {
        .role = WUI_TK_FONT_ICON, .flags = WUI_TK_FONT_ATTACH_MERGE
    };
    assert(wui_tk_font_attach_memory(s, g_second, g_second_len, &args) == WUI_TK_OK);
    wui_tk_rect2i boxes[3];
    for (int k = 0; k < 3; k++) {
        st = run_style(40.0f);
        st.family = "WUI TK RUN SECOND";
        st.italic = (k == 1);
        st.weight = (k == 2) ? 700u : 400u;
        assert(wui_tk_scene_reset(&scene, (wui_tk_rect2f){0}) == WUI_TK_OK);
        assert(wui_tk_scene_add_text_run_px(&scene, wui_tk_rect2i_make(40, 40, 100, 40),
                                            WUI_TK_LIT("H"), &st) == WUI_TK_OK);
        render_cpu(s, &scene, px);
        boxes[k] = ink_box(px, whole_canvas(), BG);
        assert(!wui_tk_rect2i_is_empty(boxes[k]));
    }
    assert(boxes[0].width == 20 && boxes[0].height == 28);
    assert(boxes[1].width > boxes[0].width);
    assert(boxes[2].width > boxes[0].width);

    wui_tk_scene_destroy(&scene);
    wui_tk_font_done_session(s);
    puts("PASS: text runs wrap, apply line height, and use family chains");
    return 0;
}

static int case_dpr(void) {
    static uint32_t px[CANVAS_W * CANVAS_H];
    /* At a ratio of 2, a 40-pixel run is a 20-logical-pixel run rasterized at 40 pixels, so its
     * boxes are 20 pixels wide and the helpers measure it at the same physical positions. */
    wui_tk_font_session *s = new_session(2.0f, WUI_TK_FONT_AA_GRAYSCALE);
    assert(wui_tk_font_system_get_dpr(wui_tk_font_shared_system_peek(s)) == 2.0f);
    const float size = 40.0f;
    wui_tk_scene scene = {0};
    const wui_tk_scene_text_style st = run_style(size);
    assert(wui_tk_scene_add_text_run_px(&scene, wui_tk_rect2i_make(8, 30, 200, 60),
                                        WUI_TK_LIT("HH H"), &st) == WUI_TK_OK);
    render_cpu(s, &scene, px);
    expect_box(px, s, "HH H", 0u, wui_tk_vec2i_make(8, 30), size, 2.0f);
    expect_box(px, s, "HH H", 1u, wui_tk_vec2i_make(8, 30), size, 2.0f);
    expect_box(px, s, "HH H", 3u, wui_tk_vec2i_make(8, 30), size, 2.0f);
    /* The font system keeps the ratio that the frame applied. */
    assert(wui_tk_font_system_get_dpr(wui_tk_font_shared_system_peek(s)) == 2.0f);
    wui_tk_scene_destroy(&scene);
    wui_tk_font_done_session(s);
    puts("PASS: text runs at a device pixel ratio of 2 match the helpers in physical pixels");
    return 0;
}

/* Packs a synthetic w x h bitmap into the atlas of sys and points every visible baked glyph of
 * every role chain at it. Grayscale bitmaps use the alpha byte of each RGBA texel.
 * Returns the atlas rectangle. */
static wui_tk_rect2i inject_glyph(wui_tk_font_system *sys, uint16_t kind, uint32_t w, uint32_t h,
                                  const uint8_t *rgba) {
    wui_tk_raster_bitmap bm = {0};
    assert(wui_tk_raster_bitmap_alloc(&bm, w, h, kind != 0u));
    for (uint32_t i = 0u; i < w * h; i++) {
        bm.alpha[i] = rgba[4u * i + 3u];
    }
    if (kind) {
        memcpy(bm.rgba8, rgba, (size_t)w * h * 4u);
    }
    bm.is_color = kind == WUI_TK_GLYPH_COLOR;
    bm.is_subpx = kind == WUI_TK_GLYPH_SUBPX;
    int16_t ax = 0;
    int16_t ay = 0;
    wui_tk_font_mutex_lock(&sys->mutex);
    assert(wui_tk_atlas_pack(sys, &bm, &ax, &ay));
    uint32_t replaced = 0u;
    for (uint32_t r = 0u; r < WUI_TK_FONT_ROLE_COUNT; r++) {
        const wui_tk_role_chain *chain = &sys->roles[r];
        for (uint32_t b = 0u; b < chain->bucket_count; b++) {
            wui_tk_size_bucket *bucket = &chain->buckets[b];
            for (uint32_t i = 0u; i < bucket->glyph_cap; i++) {
                wui_tk_baked_glyph *g = &bucket->glyphs[i];
                if (!g->occupied || (g->shaped.flags & WUI_TK_GLYPH_VISIBLE) == 0u) {
                    continue;
                }
                g->shaped.flags = (uint16_t)(WUI_TK_GLYPH_VISIBLE | kind);
                g->shaped.atlas_x = ax;
                g->shaped.atlas_y = ay;
                g->shaped.atlas_width = (uint16_t)w;
                g->shaped.atlas_height = (uint16_t)h;
                replaced++;
            }
        }
    }
    /* Unlike a normal atlas append, this fixture redirects existing glyphs.
     * Invalidate their cached runs without simulating an atlas reclaim. */
    sys->shape_epoch++;
    wui_tk_font_mutex_unlock(&sys->mutex);
    wui_tk_raster_bitmap_destroy(&bm);
    assert(replaced > 0u);
    return wui_tk_rect2i_make(ax, ay, (int32_t)w, (int32_t)h);
}

/* Returns the top-left corner of the first glyph bitmap of a one-run scene. */
static wui_tk_vec2i first_glyph_origin(wui_tk_font_session *s, const wui_tk_scene *scene) {
    const wui_tk_scene_op *op = &scene->ops[0];
    wui_tk_font_text_run_layout layout;
    const wui_tk_font_text_run_desc desc = { .size_px = op->param0 };
    assert(wui_tk_font_shape_text_run_px(s, &desc, wui_tk_scene_op_text(scene, op), &layout) ==
           WUI_TK_OK);
    assert(layout.glyph_count > 0u);
    return wui_tk_vec2i_make(op->bounds_px.x + layout.glyphs[0].x,
                             op->bounds_px.y + layout.glyphs[0].y);
}

#ifdef WUI_TK_ENABLE_CELL_GRID
/* Returns the premultiplied 0xAARRGGBB word of a straight-alpha [R, G, B, A] texel, which a
 * B8G8R8A8_UNORM texture reads as premultiplied [B, G, R, A] bytes. */
static uint32_t premul_word(const uint8_t *t) {
    uint32_t a = t[3];
    return (a << 24) | ((((uint32_t)t[0] * a + 127u) / 255u) << 16) |
           ((((uint32_t)t[1] * a + 127u) / 255u) << 8) | (((uint32_t)t[2] * a + 127u) / 255u);
}

enum { PAIR_W = 6, PAIR_H = 4 };

/* Fills a PAIR_W x PAIR_H straight-alpha color bitmap of opaque and transparent texels whose
 * colors and coverage pattern depend on seed. */
static void pair_bitmap(uint8_t *rgba, int seed) {
    for (int i = 0; i < PAIR_W * PAIR_H; i++) {
        rgba[4 * i + 0] = (uint8_t)(40 + 8 * i + 90 * seed);
        rgba[4 * i + 1] = (uint8_t)(200 - 5 * i - 60 * seed);
        rgba[4 * i + 2] = (uint8_t)(17 * (i % 7) + 30 * seed);
        rgba[4 * i + 3] = ((i + seed) % 3) != 0 ? 255u : 0u;
    }
}

/* Creates a session that has drawn scene once and whose visible glyphs show the color bitmap
 * rgba. Sessions prepared from the same scene follow the same steps, so their atlases hold
 * their bitmaps at the same rectangle and epoch, which the function writes to arect and
 * aepoch. */
static wui_tk_font_session *pair_session(const wui_tk_scene *scene, const uint8_t *rgba,
                                         wui_tk_rect2i *arect, uint64_t *aepoch) {
    static uint32_t px[CANVAS_W * CANVAS_H];
    wui_tk_font_session *s = new_session(1.0f, WUI_TK_FONT_AA_GRAYSCALE);
    render_cpu(s, scene, px);
    *arect = inject_glyph(wui_tk_font_shared_system_peek(s), WUI_TK_GLYPH_COLOR,
                          PAIR_W, PAIR_H, rgba);
    assert(wui_tk_font_get_epoch(s, aepoch) == WUI_TK_OK);
    return s;
}

/* Builds a GPU frame for scene and returns the staged texels of its only upload. */
static const uint32_t *staged_glyph(struct wui_tk_gpu_build *b, wui_tk_font_session *s,
                                    const wui_tk_scene *scene, uint32_t w, uint32_t h) {
    assert(wui_tk_gpu_build_init(b));
    const wui_tk_gpu_grid_frame frame = { .fonts = s, .ui = scene };
    assert(wui_tk_gpu_build_frame(b, &frame, wui_tk_vec2i_make(CANVAS_W, CANVAS_H)));
    assert(b->atlas.n_uploads == 1u);
    assert(b->atlas.uploads[0].w == w && b->atlas.uploads[0].h == h);
    return (const uint32_t *)(const void *)(b->atlas.stage + b->atlas.uploads[0].offset);
}

static void expect_staged_pair(const struct wui_tk_gpu_build *b, const uint8_t *rgba) {
    const uint32_t *texels =
        (const uint32_t *)(const void *)(b->atlas.stage + b->atlas.uploads[0].offset);
    for (int i = 0; i < PAIR_W * PAIR_H; i++) {
        assert(texels[i] == premul_word(&rgba[4 * i]));
    }
}
#endif

static void check_gray_rows(wui_tk_font_session *s, const wui_tk_scene *scene, uint32_t *px) {
    enum { W = 18, H = 6 };
    uint8_t bitmap[W * H * 4] = {0};
    for (int i = 0; i < W * H; i++) {
        bitmap[4 * i + 3] = (uint8_t)(i * 37);
    }
    inject_glyph(wui_tk_font_shared_system_peek(s), 0, W, H, bitmap);
    const wui_tk_vec2i o = first_glyph_origin(s, scene);
    const uint32_t other = 0xFF395472u;
    for (int w = 1; w < W; w++) {
        wui_tk_rect2i clip = wui_tk_rect2i_make(o.x + 1, o.y + 1, w, H - 1);
        for (int mark = 1; mark <= w; mark++) {
            fill(px, (size_t)CANVAS_W * CANVAS_H, BG);
            px[(o.y + 3) * CANVAS_W + o.x + mark] = other;
            fill(px + (o.y + 4) * CANVAS_W + o.x + 1, (size_t)w, other);
            wui_tk_render_scene_cpu_clipped(scene, s, NULL, px, CANVAS_W, CANVAS_H, CANVAS_W, clip);
            for (int y = 0; y <= H; y++) {
                for (int x = 0; x <= W; x++) {
                    uint32_t want = BG;
                    if (y > 0 && y < H && x > 0 && x <= w) {
                        uint32_t bg = (y == 3 && x == mark) || y == 4 ? other : BG;
                        want = wui_tk_blend_px(FG, bg, bitmap[4 * (y * W + x) + 3]);
                    }
                    assert(px_at(px, o.x + x, o.y + y) == want);
                }
            }
        }
    }
}

static int case_color_lcd(void) {
    static uint32_t px[CANVAS_W * CANVAS_H];
    enum { GW = 6, GH = 4 };
    wui_tk_font_session *s = new_session(1.0f, WUI_TK_FONT_AA_GRAYSCALE);
    wui_tk_font_system *sys = wui_tk_font_shared_system_peek(s);
    wui_tk_scene scene = {0};
    const wui_tk_scene_text_style st = run_style(20.0f);
    assert(wui_tk_scene_add_text_run_px(&scene, wui_tk_rect2i_make(10, 20, 100, 30),
                                        WUI_TK_LIT("H"), &st) == WUI_TK_OK);
    render_cpu(s, &scene, px);

    check_gray_rows(s, &scene, px);

    /* An opaque color texel preserves its color during composition. */
    uint8_t color[GW * GH * 4];
    for (int i = 0; i < GW * GH; i++) {
        uint8_t a = (i % 3 == 0) ? 255u : (i % 3 == 1) ? 128u : 0u;
        color[4 * i + 0] = (uint8_t)(40 + 8 * i);
        color[4 * i + 1] = (uint8_t)(200 - 5 * i);
        color[4 * i + 2] = (uint8_t)(17 * (i % 7));
        color[4 * i + 3] = a;
    }
    inject_glyph(sys, WUI_TK_GLYPH_COLOR, GW, GH, color);
    render_cpu(s, &scene, px);
    wui_tk_vec2i o = first_glyph_origin(s, &scene);
    for (int y = 0; y < GH; y++) {
        for (int x = 0; x < GW; x++) {
            const uint8_t *t = &color[4 * (y * GW + x)];
            uint32_t a = t[3];
            uint32_t premul = (a << 24) | (((t[0] * a + 127u) / 255u) << 16) |
                              (((t[1] * a + 127u) / 255u) << 8) | ((t[2] * a + 127u) / 255u);
            uint32_t want = wui_tk_blend_premul_px(premul, BG, false);
            assert(px_at(px, o.x + x, o.y + y) == want);
            if (a == 255u) {
                assert(want == (0xFF000000u | ((uint32_t)t[0] << 16) | ((uint32_t)t[1] << 8) | t[2]));
            }
        }
    }
#ifdef WUI_TK_ENABLE_CELL_GRID
    /* GPU staging premultiplies and stores 0xAARRGGBB words, which a B8G8R8A8_UNORM texture
     * reads as [B, G, R, A] bytes. */
    struct wui_tk_gpu_build b = {0};
    const uint32_t *texels = staged_glyph(&b, s, &scene, GW, GH);
    for (int i = 0; i < GW * GH; i++) {
        const uint8_t *t = &color[4 * i];
        uint32_t a = t[3];
        uint32_t want = (a << 24) | (((t[0] * a + 127u) / 255u) << 16) |
                        (((t[1] * a + 127u) / 255u) << 8) | ((t[2] * a + 127u) / 255u);
        assert(texels[i] == want);
        uint8_t bytes[4];
        memcpy(bytes, &texels[i], sizeof(bytes));
        assert(bytes[3] == a && bytes[2] == (uint8_t)((t[0] * a + 127u) / 255u));
    }
    const struct wui_tk_gpu_glyph_inst *in =
        (const struct wui_tk_gpu_glyph_inst *)(const void *)b.streams[WUI_TK_GPU_ST_UI].data;
    assert(b.streams[WUI_TK_GPU_ST_UI].n == 1u && in->mode == WUI_TK_GPU_MODE_COLOR);
    assert(in->rect[0] == (float)o.x && in->rect[1] == (float)o.y);
    wui_tk_gpu_build_release(&b);
#endif

    /* Subpixel: [R, G, B, luma] texels with a 4-byte stride; the luma byte never reaches the
     * output, so alternating red and blue coverage with zero luma still draws. */
    uint8_t lcd[GW * GH * 4];
    for (int i = 0; i < GW * GH; i++) {
        bool red = (i % 2) == 0;
        lcd[4 * i + 0] = red ? 255u : 0u;
        lcd[4 * i + 1] = 0u;
        lcd[4 * i + 2] = red ? 0u : 255u;
        lcd[4 * i + 3] = 0u;
    }
    inject_glyph(sys, WUI_TK_GLYPH_SUBPX, GW, GH, lcd);
    render_cpu(s, &scene, px);
    o = first_glyph_origin(s, &scene);
    for (int y = 0; y < GH; y++) {
        for (int x = 0; x < GW; x++) {
            bool red = ((y * GW + x) % 2) == 0;
            assert(px_at(px, o.x + x, o.y + y) == (red ? 0xFFFF0000u : 0xFF0000FFu));
        }
    }
#ifdef WUI_TK_ENABLE_CELL_GRID
    texels = staged_glyph(&b, s, &scene, GW, GH);
    for (int i = 0; i < GW * GH; i++) {
        const uint8_t *t = &lcd[4 * i];
        assert(texels[i] == (0xFF000000u | ((uint32_t)t[0] << 16) | ((uint32_t)t[1] << 8) | t[2]));
    }
    in = (const struct wui_tk_gpu_glyph_inst *)(const void *)b.streams[WUI_TK_GPU_ST_UI].data;
    assert(in->mode == WUI_TK_GPU_MODE_SUBPX);
    assert(b.n_cmds >= 1u && b.cmds[b.n_cmds - 1u].kind == WUI_TK_GPU_CMD_SUBPX);
    wui_tk_gpu_build_release(&b);
#endif
    wui_tk_scene_destroy(&scene);
    wui_tk_font_done_session(s);

    /* At 20 px both edges of the fixture align to whole pixels, so an unfiltered
     * LCD rasterizer produces equal channels. At 19 px the right edge is at 10.45 px. */
    const wui_tk_scene_text_style lcd_style = run_style(19.0f);
    s = new_session(1.0f, WUI_TK_FONT_AA_RGB);
    assert(wui_tk_scene_add_text_run_px(&scene, wui_tk_rect2i_make(10, 20, 100, 30),
                                        WUI_TK_LIT("H"), &lcd_style) == WUI_TK_OK);
    wui_tk_font_text_run_layout layout;
    const wui_tk_font_text_run_desc desc = { .size_px = lcd_style.size_px };
    assert(wui_tk_font_shape_text_run_px(s, &desc, WUI_TK_LIT("H"), &layout) == WUI_TK_OK);
    if (layout.glyph_count == 1u && (layout.glyphs[0].flags & WUI_TK_GLYPH_SUBPX) != 0u) {
        const wui_tk_font_run_glyph g = layout.glyphs[0];
        render_cpu(s, &scene, px);
        bool fringe = false;
        for (int y = 0; y < g.height; y++) {
            for (int x = 0; x < g.width; x++) {
                uint32_t c = px_at(px, 10 + g.x + x, 20 + g.y + y);
                fringe = fringe || ((c >> 16) & 0xFFu) != (c & 0xFFu);
            }
        }
        assert(fringe);
#ifdef WUI_TK_ENABLE_CELL_GRID
        wui_tk_glyph_atlas atlas = layout.atlas;
        uint8_t src[4096];
        assert((size_t)g.width * g.height * 4u <= sizeof(src));
        for (int y = 0; y < g.height; y++) {
            memcpy(src + (size_t)y * g.width * 4u,
                   atlas.rgba8_pixels + (size_t)(g.atlas_y + y) * atlas.rgba8_stride +
                       (size_t)g.atlas_x * 4u,
                   (size_t)g.width * 4u);
        }
        texels = staged_glyph(&b, s, &scene, g.width, g.height);
        for (int i = 0; i < g.width * g.height; i++) {
            const uint8_t *t = &src[4 * i];
            assert(texels[i] ==
                   (0xFF000000u | ((uint32_t)t[0] << 16) | ((uint32_t)t[1] << 8) | t[2]));
        }
        wui_tk_gpu_build_release(&b);
#endif
        puts("PASS: rasterized subpixel glyphs blend per channel and stage swizzled");
    } else {
        puts("SKIP: the rasterizer produced no subpixel glyph; synthetic subpixel checks ran");
    }
    wui_tk_scene_destroy(&scene);
    wui_tk_font_done_session(s);
    puts("PASS: color and subpixel glyphs convert on the CPU and in GPU staging");
    return 0;
}

static uint64_t atlas_serial(wui_tk_font_system *sys) {
    wui_tk_glyph_atlas a;
    assert(wui_tk_font_get_atlas(sys, &a) == WUI_TK_OK);
    return a.upload_serial;
}

static int case_atlas_churn(void) {
    static uint32_t px[CANVAS_W * CANVAS_H];
    /* Measurement with new families and sizes never packs glyphs into the atlas. Using an
     * offline font system keeps the LRU churn focused on calibration and chain eviction
     * without repeated platform font lookups. */
    wui_tk_font_session *s = new_session(1.0f, WUI_TK_FONT_AA_GRAYSCALE);
    wui_tk_font_system *sys = use_small_atlas(s, 512u, 4096u);
    const uint64_t serial = atlas_serial(sys);
    const uint32_t width = sys->atlas.width;
    char family[64];
    for (int f = 0; f < 20; f++) {
        snprintf(family, sizeof(family), "Missing Churn %d, WUI TK RUN FIXTURE", f);
        for (int k = 0; k < 18; k++) {
            wui_tk_font_text_style hs = {
                .family = family,
                .size_px = 8.0f + 3.0f * (float)k,
                .weight = (uint32_t)(100 * (1 + k % 9)),
                .italic = (k % 2) == 1,
            };
            wui_tk_font_text_metrics m;
            wui_tk_font_text_extent ext;
            assert(wui_tk_font_get_text_metrics(s, &hs, &m) == WUI_TK_OK);
            assert(m.cap_center_px > 0.0f && m.cap_center_px < m.baseline_px);
            assert(wui_tk_font_measure_text_px(s, &hs, WUI_TK_LIT("Churn HH"), 0.0f, &ext) ==
                   WUI_TK_OK);
        }
    }
    assert(atlas_serial(sys) == serial && sys->atlas.width == width && !sys->atlas.overflowed);
    wui_tk_font_done_session(s);

    /* Drawing runs at sizes that together exceed a 128-pixel atlas, one run per frame,
     * reclaims the atlas before a run that finds no space, so every run draws completely. */
    s = new_session(1.0f, WUI_TK_FONT_AA_GRAYSCALE);
    sys = use_small_atlas(s, 64u, 128u);
    wui_tk_scene scene = {0};
    uint64_t epoch0 = 0u;
    assert(wui_tk_font_get_epoch(s, &epoch0) == WUI_TK_OK);
    const float sizes[] = { 60.0f, 80.0f, 100.0f, 120.0f, 60.0f, 100.0f };
    for (size_t i = 0u; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        wui_tk_font_begin_frame(s, 1.0f);
        wui_tk_scene_text_style st = run_style(sizes[i]);
        assert(wui_tk_scene_reset(&scene, (wui_tk_rect2f){0}) == WUI_TK_OK);
        assert(wui_tk_scene_add_text_run_px(&scene, wui_tk_rect2i_make(10, 10, 120, 80),
                                            WUI_TK_LIT("H"), &st) == WUI_TK_OK);
        render_cpu(s, &scene, px);
        wui_tk_rect2i ink = ink_box(px, whole_canvas(), BG);
        assert(ink.width == (int)lroundf(0.5f * sizes[i]));
        assert(ink.height == (int)lroundf(0.7f * sizes[i]));
        assert(sys->atlas.width <= 128u && !sys->atlas.overflowed);
    }
    assert(sys->atlas_reclaim_count > 0u);
    uint64_t epoch1 = 0u;
    assert(wui_tk_font_get_epoch(s, &epoch1) == WUI_TK_OK);
    assert(epoch1 > epoch0);

    /* A glyph larger than the maximum atlas size is dropped and reported: the run draws the
     * glyphs that fit. */
    wui_tk_font_text_run_layout layout;
    const wui_tk_font_text_run_desc big = { .size_px = 400.0f };
    assert(wui_tk_font_shape_text_run_px(s, &big, WUI_TK_LIT("HH"), &layout) == WUI_TK_OK);
    assert(layout.glyph_count == 0u && layout.dropped_count == 2u);
    /* No atlas can hold them, so they request no frame. */
    assert(!wui_tk_font_needs_frame(s));
    wui_tk_scene_text_style st = run_style(400.0f);
    assert(wui_tk_scene_reset(&scene, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_add_text_run_px(&scene, wui_tk_rect2i_make(0, 0, 300, 100),
                                        WUI_TK_LIT("HH"), &st) == WUI_TK_OK);
    render_cpu(s, &scene, px);
    assert(wui_tk_rect2i_is_empty(ink_box(px, whole_canvas(), BG)));
    /* Advances still measure, so a dropped glyph does not shift the glyphs after it. */
    const wui_tk_font_text_run_desc mixed = { .size_px = 60.0f };
    assert(wui_tk_font_shape_text_run_px(s, &mixed, WUI_TK_LIT("H H"), &layout) == WUI_TK_OK);
    assert(layout.glyph_count == 2u && layout.dropped_count == 0u);
    assert(layout.glyphs[1].x - layout.glyphs[0].x == (int32_t)lroundf(1.5f * 0.6f * 60.0f));

    /* Logical shaping that fills the atlas leaves it overflowed until the next frame begins,
     * which reclaims it. */
    wui_tk_font_begin_frame(s, 1.0f);
    wui_tk_arena arena = {0};
    bool overflowed = false;
    for (int k = 0; k < 64 && !overflowed; k++) {
        wui_tk_shaped_glyph *glyphs = NULL;
        uint32_t count = 0u;
        assert(wui_tk_font_shape_run_arena(sys, WUI_TK_FONT_REGULAR, 40.0f + (float)k,
                                           wui_tk_vec2f_make(0.0f, 0.0f), WUI_TK_LIT("H"), 0.0f,
                                           &arena, &glyphs, &count, NULL) == WUI_TK_OK);
        overflowed = sys->atlas.overflowed;
        if (overflowed) {
            /* The glyph that found no space carries no atlas rectangle and is not cached. */
            assert(count == 1u && (glyphs[0].flags & WUI_TK_GLYPH_DROPPED) != 0u);
            assert((glyphs[0].flags & WUI_TK_GLYPH_VISIBLE) == 0u);
        }
        wui_tk_arena_reset(&arena);
    }
    assert(overflowed);
    /* A pixel run that finds the atlas already full leaves it full, so its glyph, larger than
     * the one that found no space, is missing in this frame. The frame requests another
     * frame, whose start empties the atlas, and the reclaim changes the epoch. */
    assert(wui_tk_font_needs_frame(s));
    const wui_tk_font_text_run_desc late = { .size_px = 120.0f };
    assert(wui_tk_font_shape_text_run_px(s, &late, WUI_TK_LIT("H"), &layout) == WUI_TK_OK);
    assert(layout.glyph_count == 0u && layout.dropped_count == 1u);
    assert(wui_tk_font_needs_frame(s));
    uint32_t reclaims = sys->atlas_reclaim_count;
    uint64_t before_reclaim = 0u;
    assert(wui_tk_font_get_epoch(s, &before_reclaim) == WUI_TK_OK);
    wui_tk_font_begin_frame(s, 1.0f);
    assert(!sys->atlas.overflowed && sys->atlas_reclaim_count == reclaims + 1u);
    uint64_t after_reclaim = 0u;
    assert(wui_tk_font_get_epoch(s, &after_reclaim) == WUI_TK_OK);
    assert(after_reclaim > before_reclaim);
    assert(!wui_tk_font_needs_frame(s));
    assert(wui_tk_font_shape_text_run_px(s, &late, WUI_TK_LIT("H"), &layout) == WUI_TK_OK);
    assert(layout.glyph_count == 1u && layout.dropped_count == 0u);
    assert(!wui_tk_font_needs_frame(s));
    wui_tk_font_begin_frame(s, 1.0f);
    assert(sys->atlas_reclaim_count == reclaims + 1u);
    wui_tk_arena_destroy(&arena);

    wui_tk_scene_destroy(&scene);
    wui_tk_font_done_session(s);
    puts("PASS: measurement leaves the atlas alone, and drawing reclaims a full atlas");
    return 0;
}

/* Draws scene in one frame of s: starts the frame, renders scene on the CPU into px, and, with
 * the cell grid, builds a GPU frame of scene with the wui_tk_gpu_build gpu after the CPU pass.
 * Returns the number of glyph bitmaps that the GPU frame staged, or 0 without the cell grid. */
static uint32_t draw_frame(wui_tk_font_session *s, const wui_tk_scene *scene, uint32_t *px,
                           void *gpu) {
    wui_tk_font_begin_frame(s, 1.0f);
    render_cpu(s, scene, px);
#ifdef WUI_TK_ENABLE_CELL_GRID
    struct wui_tk_gpu_build *b = (struct wui_tk_gpu_build *)gpu;
    const wui_tk_gpu_grid_frame frame = { .fonts = s, .ui = scene };
    assert(wui_tk_gpu_build_frame(b, &frame, wui_tk_vec2i_make(CANVAS_W, CANVAS_H)));
    uint32_t uploads = b->atlas.n_uploads;
    wui_tk_gpu_build_commit(b);
    return uploads;
#else
    (void)gpu;
    return 0u;
#endif
}

/* Draws scene in a number of frames given by frames and asserts that the session epoch, the
 * CPU pixels, and the GPU atlas no longer change after the frame with index settle, and that
 * no frame from settle on requests another frame. */
static void expect_settles(wui_tk_font_session *s, const wui_tk_scene *scene, void *gpu,
                           int frames, int settle) {
    static uint32_t px[CANVAS_W * CANVAS_H];
    static uint32_t settled[CANVAS_W * CANVAS_H];
    const wui_tk_font_system *sys = wui_tk_font_shared_system_peek(s);
    uint64_t epoch = 0u;
    uint32_t reclaims = 0u;
    for (int f = 0; f < frames; f++) {
        uint32_t uploads = draw_frame(s, scene, px, gpu);
        uint64_t now = 0u;
        assert(wui_tk_font_get_epoch(s, &now) == WUI_TK_OK);
        assert(f < settle || !wui_tk_font_needs_frame(s));
        if (f == settle) {
            epoch = now;
            reclaims = sys->atlas_reclaim_count;
            memcpy(settled, px, sizeof(settled));
            assert(!wui_tk_rect2i_is_empty(ink_box(px, whole_canvas(), BG)));
        } else if (f > settle) {
            assert(now == epoch && sys->atlas_reclaim_count == reclaims);
            assert(memcmp(px, settled, sizeof(settled)) == 0);
            assert(uploads == 0u);
        }
    }
}

static int case_atlas_saturation(void) {
    static uint32_t px[CANVAS_W * CANVAS_H];
#ifdef WUI_TK_ENABLE_CELL_GRID
    struct wui_tk_gpu_build gpu_build = {0};
    assert(wui_tk_gpu_build_init(&gpu_build));
    void *gpu = &gpu_build;
#else
    void *gpu = NULL;
#endif
    /* The fixture font draws every character with one box glyph, so distinct bitmaps come from
     * distinct sizes and subpixel phases. At 100.25 pixels, a box is about 51 x 71 pixels, an
     * empty 128-pixel atlas holds two of them, and the 60.15-pixel advance places eight boxes
     * at four quarter-pixel phases, so the run exceeds the empty atlas. The first frame
     * reclaims the atlas once for the run, which still finds no space for some glyphs; later
     * frames keep the full atlas, so the epoch stops changing, a retained CPU surface stops
     * repainting, and the GPU stops staging glyphs. */
    wui_tk_font_session *s = new_session(1.0f, WUI_TK_FONT_AA_GRAYSCALE);
    wui_tk_font_system *sys = use_small_atlas(s, 64u, 128u);
    wui_tk_scene scene = {0};
    wui_tk_scene_text_style st = run_style(100.25f);
    assert(wui_tk_scene_add_text_run_px(&scene, wui_tk_rect2i_make(10, 0, 600, 140),
                                        WUI_TK_LIT("HHHHHHHH"), &st) == WUI_TK_OK);
    expect_settles(s, &scene, gpu, 8, 0);
    assert(sys->atlas_reclaim_count == 1u && sys->atlas.overflowed && sys->atlas.saturated);
    /* The session records the glyphs that found no space since the reclaim. */
    assert(sys->atlas.drop_key_count > 0u);
    /* Frames that drop no glyph, such as frames that draw nothing, keep the state. */
    for (int f = 0; f < 3; f++) {
        wui_tk_font_begin_frame(s, 1.0f);
    }
    expect_settles(s, &scene, gpu, 3, 0);
    assert(sys->atlas_reclaim_count == 1u);

    /* New text that finds no space in the full atlas is missing in its first frame, which
     * therefore requests another frame; that frame reclaims the atlas, so the text draws
     * completely from then on. An 80-pixel box (40 x 56 pixels) does not fit below the two
     * large boxes. */
    assert(wui_tk_scene_reset(&scene, (wui_tk_rect2f){0}) == WUI_TK_OK);
    st = run_style(80.0f);
    assert(wui_tk_scene_add_text_run_px(&scene, wui_tk_rect2i_make(10, 10, 300, 100),
                                        WUI_TK_LIT("HH"), &st) == WUI_TK_OK);
    (void)draw_frame(s, &scene, px, gpu);
    assert(wui_tk_rect2i_is_empty(ink_box(px, whole_canvas(), BG)));
    assert(sys->atlas_reclaim_count == 1u);
    assert(wui_tk_font_needs_frame(s));
    (void)draw_frame(s, &scene, px, gpu);
    assert(sys->atlas_reclaim_count == 2u && !sys->atlas.overflowed);
    assert(!wui_tk_font_needs_frame(s));
    /* The reclaim forgot the dropped glyphs, which can find space in the emptied atlas. */
    assert(sys->atlas.drop_key_count == 0u);
    wui_tk_rect2i ink = ink_box(px, whole_canvas(), BG);
    assert(ink.x == 10 + 4 && ink.x + ink.width == 10 + 48 + 44 && ink.height == 56);
    expect_settles(s, &scene, gpu, 4, 0);

    /* A run whose own glyphs fill the atlas reclaims it and shapes again once; in the same
     * frame, a run that finds the atlas full leaves it, so a frame reclaims at most once. */
    wui_tk_font_begin_frame(s, 1.0f);
    const wui_tk_font_text_run_desc desc = { .size_px = 100.25f };
    wui_tk_font_text_run_layout layout;
    assert(wui_tk_font_shape_text_run_px(s, &desc, WUI_TK_LIT("HHHHHHHH"), &layout) ==
           WUI_TK_OK);
    assert(sys->atlas_reclaim_count == 3u);
    const uint32_t drawn = layout.glyph_count;
    assert(drawn > 0u && layout.dropped_count > 0u && drawn + layout.dropped_count == 8u);
    const uint64_t epoch = layout.epoch;
    assert(wui_tk_font_shape_text_run_px(s, &desc, WUI_TK_LIT("HHHHHHHH"), &layout) ==
           WUI_TK_OK);
    assert(sys->atlas_reclaim_count == 3u && layout.epoch == epoch);
    assert(layout.glyph_count == drawn && layout.dropped_count == 8u - drawn);
    /* The glyphs found no space after the frame's reclaim, so another frame would not draw
     * them either. */
    assert(!wui_tk_font_needs_frame(s));
    wui_tk_font_done_session(s);

    /* Three runs that each fit an empty atlas but not together settle as well: a second
     * reclaim in one frame would evict the glyphs of an earlier run, which the next frame
     * needs again. */
    s = new_session(1.0f, WUI_TK_FONT_AA_GRAYSCALE);
    sys = use_small_atlas(s, 64u, 128u);
#ifdef WUI_TK_ENABLE_CELL_GRID
    wui_tk_gpu_build_release(&gpu_build);
    assert(wui_tk_gpu_build_init(&gpu_build));
#endif
    assert(wui_tk_scene_reset(&scene, (wui_tk_rect2f){0}) == WUI_TK_OK);
    const float sizes[] = { 100.0f, 96.0f, 92.0f };
    for (int i = 0; i < 3; i++) {
        st = run_style(sizes[i]);
        assert(wui_tk_scene_add_text_run_px(&scene, wui_tk_rect2i_make(10 + 100 * i, 10, 90, 100),
                                            WUI_TK_LIT("H"), &st) == WUI_TK_OK);
    }
    expect_settles(s, &scene, gpu, 10, 3);
    assert(sys->atlas_reclaim_count <= 3u && sys->atlas.saturated);

#ifdef WUI_TK_ENABLE_CELL_GRID
    wui_tk_gpu_build_release(&gpu_build);
#endif
    wui_tk_scene_destroy(&scene);
    wui_tk_font_done_session(s);
    puts("PASS: frames whose glyphs exceed the atlas stop reclaiming it and changing the epoch");
    return 0;
}

#ifdef WUI_TK_ENABLE_CELL_GRID
static uint32_t *acquire_pixels(void *ud, wui_tk_vec2i size) {
    (void)size;
    return (uint32_t *)ud;
}

static int case_epoch_repaint(void) {
    static uint32_t px[CANVAS_W * CANVAS_H];
    wui_tk_font_session *s = new_session(1.0f, WUI_TK_FONT_AA_GRAYSCALE);
    (void)use_small_atlas(s, 128u, 128u);
    wui_tk_renderer *r = wui_tk_renderer_create(&(wui_tk_renderer_desc){
        .disable_gpu = true,
        .fonts = s,
    });
    assert(r != NULL);
    wui_tk_scene ui = {0};
    static int owner;
    const wui_tk_scene_text_style st = run_style(20.0f);
    assert(wui_tk_scene_begin_node(&ui, &owner, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
    assert(wui_tk_scene_add_text_run_px(&ui, wui_tk_rect2i_make(20, 20, 100, 30),
                                        WUI_TK_LIT("HHH"), &st) == WUI_TK_OK);
    assert(wui_tk_scene_end_scope(&ui) == WUI_TK_OK);

    wui_tk_framebuffer_history hist = {0};
    wui_tk_framebuffer fb = {
        .pixels = px,
        .history = &hist,
        .acquire_pixels = acquire_pixels,
        .acquire_pixels_ud = px,
        .size = { CANVAS_W, CANVAS_H },
        .fresh = true,
    };
    wui_tk_damage_tracker tracker = {0};
    wui_tk_damage dmg = {0};
    wui_tk_damage_track(&tracker, &ui, &dmg);
    wui_tk_grid_frame frame = {
        .ui = &ui,
        .ui_damage = &dmg,
        .base = BG,
        .repaint = true,
        .cpu_only = true,
    };
    (void)wui_tk_renderer_draw_grid(r, &fb, &frame);
    fb.fresh = false;
    const wui_tk_rect2i area = wui_tk_rect2i_make(0, 0, 160, 80);
    wui_tk_rect2i ink = ink_box(px, area, BG);
    assert(!wui_tk_rect2i_is_empty(ink));

    /* An unchanged frame keeps the retained pixels: overwrite them and check that they stay. */
    const uint32_t poison = 0xFFFF00FFu;
    for (int y = ink.y; y < ink.y + ink.height; y++) {
        for (int x = ink.x; x < ink.x + ink.width; x++) {
            px[(size_t)y * CANVAS_W + (size_t)x] = poison;
        }
    }
    wui_tk_damage_track(&tracker, &ui, &dmg);
    assert(wui_tk_damage_is_empty(&dmg));
    frame.repaint = false;
    (void)wui_tk_renderer_draw_grid(r, &fb, &frame);
    assert(px_at(px, ink.x, ink.y) == poison);

    /* Attaching a face changes only the role-based font system, not the cell font, yet the next
     * frame repaints the UI scene with the same empty scene damage. */
    uint64_t before = 0u;
    uint64_t after = 0u;
    assert(wui_tk_font_get_epoch(s, &before) == WUI_TK_OK);
    const wui_tk_font_attach_args args = {
        .role = WUI_TK_FONT_ICON, .flags = WUI_TK_FONT_ATTACH_MERGE
    };
    assert(wui_tk_font_attach_memory(s, g_second, g_second_len, &args) == WUI_TK_OK);
    assert(wui_tk_font_get_epoch(s, &after) == WUI_TK_OK && after != before);
    wui_tk_damage_track(&tracker, &ui, &dmg);
    assert(wui_tk_damage_is_empty(&dmg));
    (void)wui_tk_renderer_draw_grid(r, &fb, &frame);
    assert(px_at(px, ink.x, ink.y) != poison);
    assert(wui_tk_rect2i_eq(ink_box(px, area, BG), ink));

    /* A frame start that empties a full atlas changes the epoch as well, so the next frame
     * repaints the UI scene with the same empty scene damage. */
    for (int y = ink.y; y < ink.y + ink.height; y++) {
        for (int x = ink.x; x < ink.x + ink.width; x++) {
            px[(size_t)y * CANVAS_W + (size_t)x] = poison;
        }
    }
    force_reclaim(s);
    wui_tk_damage_track(&tracker, &ui, &dmg);
    assert(wui_tk_damage_is_empty(&dmg));
    (void)wui_tk_renderer_draw_grid(r, &fb, &frame);
    assert(px_at(px, ink.x, ink.y) != poison);
    assert(wui_tk_rect2i_eq(ink_box(px, area, BG), ink));

    wui_tk_damage_tracker_destroy(&tracker);
    wui_tk_framebuffer_history_release(&hist);
    wui_tk_scene_destroy(&ui);
    wui_tk_renderer_destroy(r);
    wui_tk_font_done_session(s);
    puts("PASS: a retained CPU surface repaints text runs after a font epoch change");
    return 0;
}

/* Records the scene of case_atlas_partial_repaint() into ui: two runs whose glyphs together
 * exceed a 128-pixel atlas, each in its own scope, and a 4 x 4 rectangle inside the ink box of
 * the second run only, whose color follows toggle. */
static void partial_repaint_scene(wui_tk_scene *ui, uint32_t toggle) {
    static int owner_a, owner_b, owner_rect;
    assert(wui_tk_scene_reset(ui, (wui_tk_rect2f){0}) == WUI_TK_OK);
    wui_tk_scene_text_style st = run_style(100.25f);
    assert(wui_tk_scene_begin_node(ui, &owner_a, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
    assert(wui_tk_scene_add_text_run_px(ui, wui_tk_rect2i_make(0, 0, 60, 60),
                                        WUI_TK_LIT("HHHH"), &st) == WUI_TK_OK);
    assert(wui_tk_scene_end_scope(ui) == WUI_TK_OK);
    st = run_style(90.0f);
    assert(wui_tk_scene_begin_node(ui, &owner_b, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
    assert(wui_tk_scene_add_text_run_px(ui, wui_tk_rect2i_make(250, 0, 60, 60),
                                        WUI_TK_LIT("HHHH"), &st) == WUI_TK_OK);
    assert(wui_tk_scene_end_scope(ui) == WUI_TK_OK);
    assert(wui_tk_scene_begin_node(ui, &owner_rect, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(ui, wui_tk_rect2i_make(300, 100, 4, 4),
                                    argb(toggle ? 0xFF00FF00u : 0xFF0000FFu)) == WUI_TK_OK);
    assert(wui_tk_scene_end_scope(ui) == WUI_TK_OK);
}

static int case_atlas_partial_repaint(void) {
    static uint32_t px[CANVAS_W * CANVAS_H];
    static uint32_t full[CANVAS_W * CANVAS_H];
    /* A retained CPU surface repaints only its damage. When a rectangle inside the ink box of
     * one run of a saturated frame changes, the surface shapes that run alone, which drops a
     * subset of the glyphs that the full frames dropped. The atlas stays saturated: no
     * reclaim, no epoch change, and therefore no repaint of the whole surface, and no frame
     * request. */
    wui_tk_font_session *s = new_session(1.0f, WUI_TK_FONT_AA_GRAYSCALE);
    wui_tk_font_system *sys = use_small_atlas(s, 64u, 128u);
    wui_tk_renderer *r = wui_tk_renderer_create(&(wui_tk_renderer_desc){
        .disable_gpu = true,
        .fonts = s,
    });
    assert(r != NULL);
    wui_tk_scene ui = {0};
    wui_tk_framebuffer_history hist = {0};
    wui_tk_framebuffer fb = {
        .pixels = px,
        .history = &hist,
        .acquire_pixels = acquire_pixels,
        .acquire_pixels_ud = px,
        .size = { CANVAS_W, CANVAS_H },
        .fresh = true,
    };
    wui_tk_damage_tracker tracker = {0};
    wui_tk_damage dmg = {0};
    uint64_t epoch = 0u;
    uint32_t reclaims = 0u;
    /* The ink box of the first run: its bounds extended by the rounded-up font size. */
    const wui_tk_rect2i first_ink = wui_tk_rect2i_make(-101, -101, 60 + 202, 60 + 202);
    for (int f = 0; f < 16; f++) {
        const uint32_t toggle = f >= 6 ? (uint32_t)(f & 1) : 0u;
        wui_tk_font_begin_frame(s, 1.0f);
        partial_repaint_scene(&ui, toggle);
        wui_tk_damage_track(&tracker, &ui, &dmg);
        wui_tk_grid_frame frame = {
            .ui = &ui,
            .ui_damage = &dmg,
            .base = BG,
            .repaint = (f == 0),
            .cpu_only = true,
        };
        (void)wui_tk_renderer_draw_grid(r, &fb, &frame);
        fb.fresh = false;
        uint64_t now = 0u;
        assert(wui_tk_font_get_epoch(s, &now) == WUI_TK_OK);
        assert(sys->atlas.overflowed && !wui_tk_font_needs_frame(s));
        if (f == 1) {
            assert(sys->atlas.saturated);
            epoch = now;
            reclaims = sys->atlas_reclaim_count;
            /* The first run keeps its glyphs on the surface while later frames leave it. */
            for (int y = 0; y < 60; y++) {
                for (int x = 0; x < 120; x++) {
                    px[(size_t)y * CANVAS_W + (size_t)x] ^= 0x00010101u;
                }
            }
        } else if (f > 1) {
            assert(now == epoch && sys->atlas_reclaim_count == reclaims && sys->atlas.saturated);
        }
        if (f > 6) {
            /* Only the rectangle changed, so the damage misses the first run. */
            assert(!wui_tk_damage_is_empty(&dmg));
            for (int i = 0; i < dmg.count; i++) {
                assert(wui_tk_rect2i_is_empty(wui_tk_rect2i_intersect(dmg.rects[i], first_ink)));
            }
        }
    }
    /* No frame repainted the first run, and the second run and the rectangle show what a
     * full repaint of the last scene shows. */
    fill(full, (size_t)CANVAS_W * CANVAS_H, BG);
    wui_tk_render_scene_cpu_clipped(&ui, s, NULL, full, CANVAS_W, CANVAS_H, CANVAS_W,
                                    whole_canvas());
    for (int y = 0; y < CANVAS_H; y++) {
        for (int x = 0; x < CANVAS_W; x++) {
            uint32_t want = px_at(full, x, y);
            if (x < 120 && y < 60) {
                want ^= 0x00010101u;
            }
            assert(px_at(px, x, y) == want);
        }
    }
    uint64_t now = 0u;
    assert(wui_tk_font_get_epoch(s, &now) == WUI_TK_OK && now == epoch);

    wui_tk_damage_tracker_destroy(&tracker);
    wui_tk_framebuffer_history_release(&hist);
    wui_tk_scene_destroy(&ui);
    wui_tk_renderer_destroy(r);
    wui_tk_font_done_session(s);
    puts("PASS: partial repaints of a saturated frame keep the atlas and the epoch");
    return 0;
}

static int case_gpu_build(void) {
    wui_tk_font_session *s = new_session(1.0f, WUI_TK_FONT_AA_GRAYSCALE);
    wui_tk_scene scene = {0};
    const wui_tk_scene_text_style st = run_style(20.0f);
    const wui_tk_rect2i box = wui_tk_rect2i_make(12, 16, 200, 40);
    assert(wui_tk_scene_add_text_run_px(&scene, box, WUI_TK_LIT("HI HH"), &st) == WUI_TK_OK);

    struct wui_tk_gpu_build b = {0};
    assert(wui_tk_gpu_build_init(&b));
    const wui_tk_gpu_grid_frame frame = { .fonts = s, .ui = &scene };
    assert(wui_tk_gpu_build_frame(&b, &frame, wui_tk_vec2i_make(CANVAS_W, CANVAS_H)));

    /* Every visible glyph becomes an alpha glyph instance at its CPU position, and the four
     * boxes share a single staged bitmap. */
    wui_tk_font_text_run_layout layout;
    const wui_tk_font_text_run_desc desc = { .size_px = 20.0f };
    assert(wui_tk_font_shape_text_run_px(s, &desc, WUI_TK_LIT("HI HH"), &layout) == WUI_TK_OK);
    assert(layout.glyph_count == 4u);
    assert(b.streams[WUI_TK_GPU_ST_UI].n == 4u);
    assert(b.atlas.n_uploads == 1u);
    const struct wui_tk_gpu_glyph_inst *in =
        (const struct wui_tk_gpu_glyph_inst *)(const void *)b.streams[WUI_TK_GPU_ST_UI].data;
    for (uint32_t i = 0u; i < 4u; i++) {
        assert(in[i].mode == WUI_TK_GPU_MODE_ALPHA);
        assert(in[i].rect[0] == (float)(box.x + layout.glyphs[i].x));
        assert(in[i].rect[1] == (float)(box.y + layout.glyphs[i].y));
        assert(in[i].rect[2] == (float)layout.glyphs[i].width);
        assert(in[i].color[3] == 1.0f);
    }
    const int first = (int)in[1].rect[0], last = (int)in[3].rect[0];
    wui_tk_gpu_build_commit(&b);

    /* An unchanged scene reuses the GPU atlas entries. */
    assert(wui_tk_gpu_build_frame(&b, &frame, wui_tk_vec2i_make(CANVAS_W, CANVAS_H)));
    assert(b.atlas.n_uploads == 0u && b.streams[WUI_TK_GPU_ST_UI].n == 4u);
    wui_tk_gpu_build_commit(&b);

    /* The first rectangle misses the run. The second clips just one glyph.
     * A second hit at the other end must keep both ends of the run. */
    const wui_tk_vec2i size = wui_tk_vec2i_make(CANVAS_W, CANVAS_H);
    wui_tk_damage repaint = {
        .rects = { { CANVAS_W - 1, 0, 1, 1 }, { first, 0, 1, 80 }, { last, 0, 1, 80 } },
        .count = 2
    };
    b.region = &repaint;
    assert(wui_tk_gpu_build_frame(&b, &frame, size));
    assert(b.streams[WUI_TK_GPU_ST_UI].n == 1u);
    in = (const struct wui_tk_gpu_glyph_inst *)(const void *)b.streams[WUI_TK_GPU_ST_UI].data;
    assert(in[0].rect[0] == (float)first);
    wui_tk_gpu_build_commit(&b);
    repaint.count = 3;
    assert(wui_tk_gpu_build_frame(&b, &frame, size));
    uint32_t n = b.streams[WUI_TK_GPU_ST_UI].n;
    assert(n >= 2u);
    in = (const struct wui_tk_gpu_glyph_inst *)(const void *)b.streams[WUI_TK_GPU_ST_UI].data;
    assert(in[0].rect[0] == (float)first && in[n - 1u].rect[0] == (float)last);
    wui_tk_gpu_build_commit(&b);
    b.region = NULL;

    /* A font epoch change stages the glyph again. */
    const wui_tk_font_attach_args args = {
        .role = WUI_TK_FONT_ICON, .flags = WUI_TK_FONT_ATTACH_MERGE
    };
    assert(wui_tk_font_attach_memory(s, g_second, g_second_len, &args) == WUI_TK_OK);
    assert(wui_tk_gpu_build_frame(&b, &frame, wui_tk_vec2i_make(CANVAS_W, CANVAS_H)));
    assert(b.atlas.n_uploads == 1u);
    wui_tk_gpu_build_commit(&b);

    /* A clip limits the instances to the glyphs it intersects, through the command scissor. */
    wui_tk_scene clipped = {0};
    assert(wui_tk_scene_push_clip_px(&clipped, wui_tk_rect2i_make(0, 0, 20, 100)) == WUI_TK_OK);
    assert(wui_tk_scene_add_text_run_px(&clipped, box, WUI_TK_LIT("HI HH"), &st) == WUI_TK_OK);
    assert(wui_tk_scene_pop_clip_px(&clipped) == WUI_TK_OK);
    const wui_tk_gpu_grid_frame clipped_frame = { .fonts = s, .ui = &clipped };
    assert(wui_tk_gpu_build_frame(&b, &clipped_frame, wui_tk_vec2i_make(CANVAS_W, CANVAS_H)));
    assert(b.streams[WUI_TK_GPU_ST_UI].n == 1u);
    assert(b.n_cmds == 1u && b.cmds[0].scissor.x + b.cmds[0].scissor.width <= 20);
    wui_tk_gpu_build_commit(&b);

    /* Glyphs beyond the ink box (bounds extended by the font size) are clipped through the
     * command scissor: the bounds end 8 pixels after their start, so ink stops at 10 + 8 + 20
     * pixels, inside the third 10-pixel box (pixels 25 to 35 after the start). */
    wui_tk_scene narrow = {0};
    assert(wui_tk_scene_add_text_run_px(&narrow, wui_tk_rect2i_make(10, 20, 8, 1),
                                        WUI_TK_LIT("HHHHHHHH"), &st) == WUI_TK_OK);
    const wui_tk_gpu_grid_frame narrow_frame = { .fonts = s, .ui = &narrow };
    assert(wui_tk_gpu_build_frame(&b, &narrow_frame, wui_tk_vec2i_make(CANVAS_W, CANVAS_H)));
    assert(b.streams[WUI_TK_GPU_ST_UI].n == 3u);
    for (uint32_t i = 0u; i < b.n_cmds; i++) {
        assert(b.cmds[i].scissor.x + b.cmds[i].scissor.width == 10 + 8 + 20);
    }
    wui_tk_gpu_build_commit(&b);

    /* A run can grow the instance stream while the previous command is
     * still open. Both runs must remain in order in that command. */
    char long_run[600];
    memset(long_run, 'H', sizeof(long_run));
    assert(wui_tk_scene_add_text_run_px(&scene, wui_tk_rect2i_make(0, 80, 8192, 40),
                                        wui_tk_str_from(long_run, sizeof(long_run)), &st) == WUI_TK_OK);
    assert(wui_tk_gpu_build_frame(&b, &frame, wui_tk_vec2i_make(8192, CANVAS_H)));
    assert(b.n_cmds == 1u && b.cmds[0].start == 0u && b.cmds[0].count == 604u);
    assert(b.cmds[0].mode_mask == WUI_TK_GPU_CMD_MODE_ALPHA);
    assert(b.streams[WUI_TK_GPU_ST_UI].n == b.cmds[0].count);
    in = (const struct wui_tk_gpu_glyph_inst *)(const void *)b.streams[WUI_TK_GPU_ST_UI].data;
    assert(in[3].rect[1] < in[4].rect[1]);
    for (uint32_t i = 5; i < b.cmds[0].count; i++) {
        assert(in[i - 1].rect[0] < in[i].rect[0]);
    }
    wui_tk_gpu_build_commit(&b);

    wui_tk_gpu_build_release(&b);
    wui_tk_scene_destroy(&narrow);
    wui_tk_scene_destroy(&clipped);
    wui_tk_scene_destroy(&scene);
    wui_tk_font_done_session(s);

    /* Sessions keep separate atlases, whose rectangles hold different bitmaps at equal epochs.
     * One build state that draws frames of two sessions keys their glyphs apart, so the
     * second session's frame stages its own bitmap instead of reusing the first one's. */
    uint8_t bitmaps[2][PAIR_W * PAIR_H * 4];
    wui_tk_scene one = {0};
    assert(wui_tk_scene_add_text_run_px(&one, wui_tk_rect2i_make(30, 30, 100, 30),
                                        WUI_TK_LIT("H"), &st) == WUI_TK_OK);
    wui_tk_font_session *pair[2];
    wui_tk_rect2i rects[2];
    uint64_t epochs[2];
    for (int k = 0; k < 2; k++) {
        pair_bitmap(bitmaps[k], k);
        pair[k] = pair_session(&one, bitmaps[k], &rects[k], &epochs[k]);
    }
    assert(wui_tk_rect2i_eq(rects[0], rects[1]) && epochs[0] == epochs[1]);
    assert(memcmp(bitmaps[0], bitmaps[1], sizeof(bitmaps[0])) != 0);
    assert(wui_tk_gpu_build_init(&b));
    for (int round = 0; round < 2; round++) {
        for (int k = 0; k < 2; k++) {
            const wui_tk_gpu_grid_frame f = { .fonts = pair[k], .ui = &one };
            assert(wui_tk_gpu_build_frame(&b, &f, wui_tk_vec2i_make(CANVAS_W, CANVAS_H)));
            assert(b.streams[WUI_TK_GPU_ST_UI].n == 1u);
            /* The first round stages each session's bitmap; the second reuses both. */
            assert(b.atlas.n_uploads == (round == 0 ? 1u : 0u));
            if (round == 0) {
                expect_staged_pair(&b, bitmaps[k]);
            }
            wui_tk_gpu_build_commit(&b);
        }
    }
    wui_tk_gpu_build_release(&b);
    wui_tk_font_done_session(pair[0]);
    wui_tk_font_done_session(pair[1]);

    /* A reclaim empties the atlas, so a rectangle can hold a different bitmap afterwards. The
     * epoch change of the reclaim makes a build state that keeps its entries stage the glyph
     * again instead of reusing the old texels. The atlas starts at its maximum size, so only
     * the reclaim changes the epoch. */
    static uint32_t px[CANVAS_W * CANVAS_H];
    wui_tk_font_session *rs = new_session(1.0f, WUI_TK_FONT_AA_GRAYSCALE);
    wui_tk_font_system *rsys = use_small_atlas(rs, 128u, 128u);
    const wui_tk_gpu_grid_frame rframe = { .fonts = rs, .ui = &one };
    wui_tk_rect2i reclaimed[2];
    assert(wui_tk_gpu_build_init(&b));
    for (int k = 0; k < 2; k++) {
        if (k == 1) {
            assert(wui_tk_gpu_build_frame(&b, &rframe, wui_tk_vec2i_make(CANVAS_W, CANVAS_H)));
            assert(b.atlas.n_uploads == 0u);
            wui_tk_gpu_build_commit(&b);
            force_reclaim(rs);
        }
        render_cpu(rs, &one, px);
        reclaimed[k] = inject_glyph(rsys, WUI_TK_GLYPH_COLOR, PAIR_W, PAIR_H, bitmaps[k]);
        assert(wui_tk_gpu_build_frame(&b, &rframe, wui_tk_vec2i_make(CANVAS_W, CANVAS_H)));
        assert(b.atlas.n_uploads == 1u && b.streams[WUI_TK_GPU_ST_UI].n == 1u);
        expect_staged_pair(&b, bitmaps[k]);
        wui_tk_gpu_build_commit(&b);
    }
    assert(wui_tk_rect2i_eq(reclaimed[0], reclaimed[1]));
    wui_tk_gpu_build_release(&b);
    wui_tk_scene_destroy(&one);
    wui_tk_font_done_session(rs);
    puts("PASS: GPU frames build text runs and cache their glyphs per session and font epoch");
    return 0;
}
#endif

#if defined(WUI_TK_ENABLE_CELL_GRID) && defined(WUI_TK_ENABLE_VULKAN)
/* Compares GPU and CPU frames. Inside exact, which holds text whose box edges fall on pixel
 * boundaries, every pixel matches. Elsewhere, antialiased edge pixels, which the GPU blends in
 * gamma space and the CPU in linear light, stay close, and the ink boxes agree within a pixel. */
static void expect_parity(const uint32_t *gpu, const uint32_t *cpu, wui_tk_rect2i exact,
                          const char *what) {
    int differing = 0;
    int max_diff = 0;
    int ink = 0;
    for (int y = 0; y < CANVAS_H; y++) {
        for (int x = 0; x < CANVAS_W; x++) {
            size_t i = (size_t)y * CANVAS_W + (size_t)x;
            uint32_t g = gpu[i] | 0xFF000000u;
            uint32_t c = cpu[i] | 0xFF000000u;
            ink += (c != BG);
            if (wui_tk_rect2i_contains(exact, wui_tk_vec2i_make(x, y))) {
                if (g != c) {
                    fprintf(stderr, "%s: pixel (%d, %d): gpu %08x cpu %08x\n", what, x, y, g, c);
                }
                assert(g == c);
                continue;
            }
            int d = 0;
            for (int sh = 0; sh <= 16; sh += 8) {
                int cd = abs((int)((g >> sh) & 0xFFu) - (int)((c >> sh) & 0xFFu));
                d = cd > d ? cd : d;
            }
            differing += (d > 16);
            max_diff = d > max_diff ? d : max_diff;
        }
    }
    printf("%s: %d ink pixels, %d differ by more than 16, max channel difference %d\n", what,
           ink, differing, max_diff);
    assert(max_diff <= 96 && differing * 5 <= ink);
    wui_tk_rect2i gi = ink_box(gpu, whole_canvas(), BG);
    wui_tk_rect2i ci = ink_box(cpu, whole_canvas(), BG);
    assert(abs(gi.x - ci.x) <= 1 && abs(gi.y - ci.y) <= 1);
    assert(abs((gi.x + gi.width) - (ci.x + ci.width)) <= 1);
    assert(abs((gi.y + gi.height) - (ci.y + ci.height)) <= 1);
}

static void expect_gpu_eq_cpu(const uint32_t *gpu, const uint32_t *cpu, const char *label,
                              int index) {
    for (size_t i = 0u; i < (size_t)CANVAS_W * CANVAS_H; i++) {
        if ((gpu[i] | 0xFF000000u) != (cpu[i] | 0xFF000000u)) {
            fprintf(stderr, "%s %d pixel %zu: gpu %08x cpu %08x\n", label, index, i,
                    gpu[i], cpu[i]);
        }
        assert((gpu[i] | 0xFF000000u) == (cpu[i] | 0xFF000000u));
    }
}

static int case_vulkan_parity(void) {
    static uint32_t cpu[CANVAS_W * CANVAS_H];
    static uint32_t gpu[CANVAS_W * CANVAS_H];
    wui_tk_gpu_context *ctx = wui_tk_gpu_create(&(wui_tk_gpu_desc){ .allow_software_vulkan = true });
    if (!ctx || wui_tk_gpu_backend(ctx) != WUI_TK_GPU_BACKEND_VULKAN) {
        wui_tk_gpu_destroy(ctx);
        puts("SKIP: no Vulkan device");
        return SKIP;
    }
    wui_tk_font_session *s = new_session(1.0f, WUI_TK_FONT_AA_GRAYSCALE);
    wui_tk_scene scene = {0};
    wui_tk_scene_text_style st = run_style(20.0f);
    assert(wui_tk_scene_add_text_run_px(&scene, wui_tk_rect2i_make(10, 10, 300, 30),
                                        WUI_TK_LIT("HI HH HHH"), &st) == WUI_TK_OK);
    st.size_px = 33.0f;
    st.wrap_width_px = 90.0f;
    st.line_height_px = 40.0f;
    assert(wui_tk_scene_push_clip_px(&scene, wui_tk_rect2i_make(10, 50, 200, 70)) == WUI_TK_OK);
    assert(wui_tk_scene_add_text_run_px(&scene, wui_tk_rect2i_make(13, 47, 120, 100),
                                        WUI_TK_LIT("HHH HH H"), &st) == WUI_TK_OK);
    assert(wui_tk_scene_pop_clip_px(&scene) == WUI_TK_OK);
    st = run_style(17.5f);
    st.italic = true;
    st.family = "WUI TK RUN FIXTURE";
    assert(wui_tk_scene_add_text_run_px(&scene, wui_tk_rect2i_make(200, 10, 100, 30),
                                        WUI_TK_LIT("HH"), &st) == WUI_TK_OK);
    const wui_tk_font_attach_args icon_args = {
        .role = WUI_TK_FONT_ICON,
        .flags = WUI_TK_FONT_ATTACH_CENTER_ON_LINE,
    };
    assert(wui_tk_font_attach_memory(s, g_fixture, g_fixture_len, &icon_args) == WUI_TK_OK);
    wui_tk_scene_text_style icon_st = run_style(20.0f);
    icon_st.role = WUI_TK_FONT_ICON;
    assert(wui_tk_scene_add_text_run_px_aligned(&scene, wui_tk_rect2i_make(200, 60, 40, 20),
                                                WUI_TK_LIT("A"), &icon_st, 1.0f) == WUI_TK_OK);

    const wui_tk_gpu_grid_frame frame = { .fonts = s, .ui = &scene, .base = BG };
    wui_tk_status vst = wui_tk_gpu_grid_render_offscreen(
        ctx, &frame, wui_tk_vec2i_make(CANVAS_W, CANVAS_H), gpu, sizeof(gpu));
    if (vst == WUI_TK_ERR_UNSUPPORTED) {
        wui_tk_scene_destroy(&scene);
        wui_tk_font_done_session(s);
        wui_tk_gpu_destroy(ctx);
        puts("SKIP: no Vulkan grid pipeline");
        return SKIP;
    }
    assert(vst == WUI_TK_OK);
    render_cpu(s, &scene, cpu);
    assert(!wui_tk_rect2i_is_empty(ink_box(cpu, whole_canvas(), BG)));
    expect_parity(gpu, cpu, wui_tk_rect2i_make(0, 0, 180, 42), "alpha runs");
    expect_parity(gpu, cpu, wui_tk_rect2i_make(195, 50, 40, 40), "offset icon run");

    /* The GPU clips glyphs to the ink box like the CPU: the bounds end 8 pixels after their
     * start, so ink stops at 10 + 8 + 20 pixels. */
    wui_tk_scene narrow = {0};
    st = run_style(20.0f);
    assert(wui_tk_scene_add_text_run_px(&narrow, wui_tk_rect2i_make(10, 20, 8, 1),
                                        WUI_TK_LIT("HHHHHHHH"), &st) == WUI_TK_OK);
    const wui_tk_gpu_grid_frame narrow_frame = { .fonts = s, .ui = &narrow, .base = BG };
    assert(wui_tk_gpu_grid_render_offscreen(ctx, &narrow_frame,
                                            wui_tk_vec2i_make(CANVAS_W, CANVAS_H), gpu,
                                            sizeof(gpu)) == WUI_TK_OK);
    render_cpu(s, &narrow, cpu);
    wui_tk_rect2i ink = ink_box(gpu, whole_canvas(), BG);
    assert(!wui_tk_rect2i_is_empty(ink) && ink.x + ink.width == 10 + 8 + 20);
    expect_parity(gpu, cpu, whole_canvas(), "ink box clip");
    wui_tk_scene_destroy(&narrow);

    /* Synthetic color and subpixel bitmaps with full or zero coverage match exactly. */
    enum { GW = 6, GH = 4 };
    wui_tk_font_system *sys = wui_tk_font_shared_system_peek(s);
    uint8_t color[GW * GH * 4];
    uint8_t lcd[GW * GH * 4];
    for (int i = 0; i < GW * GH; i++) {
        color[4 * i + 0] = (uint8_t)(40 + 8 * i);
        color[4 * i + 1] = (uint8_t)(200 - 5 * i);
        color[4 * i + 2] = (uint8_t)(17 * (i % 7));
        color[4 * i + 3] = (i % 2) ? 255u : 0u;
        lcd[4 * i + 0] = (i % 2) ? 255u : 0u;
        lcd[4 * i + 1] = (i % 3) ? 0u : 255u;
        lcd[4 * i + 2] = (i % 2) ? 0u : 255u;
        lcd[4 * i + 3] = 0u;
    }
    for (int k = 0; k < 2; k++) {
        wui_tk_scene one = {0};
        wui_tk_scene_text_style ost = run_style(20.0f);
        assert(wui_tk_scene_add_text_run_px(&one, wui_tk_rect2i_make(30, 30, 100, 30),
                                            WUI_TK_LIT("HH"), &ost) == WUI_TK_OK);
        render_cpu(s, &one, cpu);
        inject_glyph(sys, k == 0 ? WUI_TK_GLYPH_COLOR : WUI_TK_GLYPH_SUBPX,
                     GW, GH, k == 0 ? color : lcd);
        render_cpu(s, &one, cpu);
        const wui_tk_gpu_grid_frame f = { .fonts = s, .ui = &one, .base = BG };
        assert(wui_tk_gpu_grid_render_offscreen(ctx, &f, wui_tk_vec2i_make(CANVAS_W, CANVAS_H),
                                                gpu, sizeof(gpu)) == WUI_TK_OK);
        expect_gpu_eq_cpu(gpu, cpu, k == 0 ? "color" : "subpixel", k);
        wui_tk_scene_destroy(&one);
    }

    /* Partial-alpha color texels, mid-range subpixel coverage, and a translucent run color
     * over a colored background. The GPU result matches a gamma-space model of premultiplied
     * source-over blending within 2 levels per channel. Subpixel glyphs match the CPU within 2
     * levels; color glyphs differ from the CPU more, because the CPU composes them in linear
     * light. */
    const uint32_t mid_bg = 0xFF507090u;
    const unsigned run_alpha = 0xB0u;
    for (int i = 0; i < GW * GH; i++) {
        color[4 * i + 0] = (uint8_t)(40 + 8 * i);
        color[4 * i + 1] = (uint8_t)(200 - 5 * i);
        color[4 * i + 2] = (uint8_t)(17 * (i % 7));
        color[4 * i + 3] = (uint8_t)(i * 255 / (GW * GH - 1));
        lcd[4 * i + 0] = (uint8_t)((i * 37) % 256);
        lcd[4 * i + 1] = (uint8_t)((i * 91 + 64) % 256);
        lcd[4 * i + 2] = (uint8_t)((i * 53 + 128) % 256);
        lcd[4 * i + 3] = 0u;
    }
    static uint32_t model[CANVAS_W * CANVAS_H];
    for (int k = 0; k < 2; k++) {
        wui_tk_scene one = {0};
        wui_tk_scene_text_style ost = run_style(20.0f);
        ost.color = argb((run_alpha << 24) | 0xE0C0A0u);
        assert(wui_tk_scene_add_text_run_px(&one, wui_tk_rect2i_make(30, 30, 100, 30),
                                            WUI_TK_LIT("HH"), &ost) == WUI_TK_OK);
        fill(cpu, (size_t)CANVAS_W * CANVAS_H, mid_bg);
        wui_tk_render_scene_cpu_clipped(&one, s, NULL, cpu, CANVAS_W, CANVAS_H, CANVAS_W,
                                        whole_canvas());
        const uint8_t *texels = k == 0 ? color : lcd;
        inject_glyph(sys, k == 0 ? WUI_TK_GLYPH_COLOR : WUI_TK_GLYPH_SUBPX,
                     GW, GH, texels);
        fill(cpu, (size_t)CANVAS_W * CANVAS_H, mid_bg);
        wui_tk_render_scene_cpu_clipped(&one, s, NULL, cpu, CANVAS_W, CANVAS_H, CANVAS_W,
                                        whole_canvas());
        const wui_tk_gpu_grid_frame f = { .fonts = s, .ui = &one, .base = mid_bg };
        assert(wui_tk_gpu_grid_render_offscreen(ctx, &f, wui_tk_vec2i_make(CANVAS_W, CANVAS_H),
                                                gpu, sizeof(gpu)) == WUI_TK_OK);

        /* Model: source channel c is the premultiplied texel (color) or the run color times
         * the subpixel coverage of c (subpixel), scaled by the run alpha. */
        fill(model, (size_t)CANVAS_W * CANVAS_H, mid_bg);
        wui_tk_font_text_run_layout layout;
        const wui_tk_font_text_run_desc desc = { .size_px = 20.0f };
        assert(wui_tk_font_shape_text_run_px(s, &desc, WUI_TK_LIT("HH"), &layout) == WUI_TK_OK);
        assert(layout.glyph_count == 2u);
        for (uint32_t g = 0u; g < layout.glyph_count; g++) {
            for (int i = 0; i < GW * GH; i++) {
                const uint8_t *t = &texels[4 * i];
                const uint32_t premul = premul_word(t);
                uint32_t out = 0xFF000000u;
                for (int c = 0; c < 3; c++) {
                    const int sh = 16 - 8 * c;
                    const double ka = (double)run_alpha / 255.0;
                    double src;
                    double src_a;
                    if (k == 0) {
                        src = (double)((premul >> sh) & 0xFFu) / 255.0 * ka;
                        src_a = (double)t[3] / 255.0 * ka;
                    } else {
                        src_a = (double)t[c] / 255.0 * ka;
                        src = (double)((0xE0C0A0u >> sh) & 0xFFu) / 255.0 * src_a;
                    }
                    double dst = (double)((mid_bg >> sh) & 0xFFu) / 255.0;
                    out |= (uint32_t)lround((src + dst * (1.0 - src_a)) * 255.0) << sh;
                }
                int x = 30 + layout.glyphs[g].x + i % GW;
                int y = 30 + layout.glyphs[g].y + i / GW;
                model[(size_t)y * CANVAS_W + (size_t)x] = out;
            }
        }
        int model_diff = 0;
        int cpu_diff = 0;
        int ink_pixels = 0;
        for (size_t i = 0u; i < (size_t)CANVAS_W * CANVAS_H; i++) {
            uint32_t g = gpu[i] | 0xFF000000u;
            uint32_t c = cpu[i] | 0xFF000000u;
            ink_pixels += (model[i] != mid_bg);
            for (int sh = 0; sh <= 16; sh += 8) {
                int dm = abs((int)((g >> sh) & 0xFFu) - (int)((model[i] >> sh) & 0xFFu));
                int dc = abs((int)((g >> sh) & 0xFFu) - (int)((c >> sh) & 0xFFu));
                model_diff = dm > model_diff ? dm : model_diff;
                cpu_diff = dc > cpu_diff ? dc : cpu_diff;
            }
        }
        printf("%s partial coverage: %d ink pixels, max channel difference %d to the model, "
               "%d to the CPU\n", k == 0 ? "color" : "subpixel", ink_pixels, model_diff, cpu_diff);
        assert(ink_pixels >= GW * GH && model_diff <= 2);
        assert(cpu_diff <= (k == 0 ? 48 : 2));
        wui_tk_scene_destroy(&one);
    }

    wui_tk_scene_destroy(&scene);
    wui_tk_font_done_session(s);

    /* One context that renders frames of two sessions shows each session's own bitmaps,
     * although both sessions hold them at the same atlas rectangle and epoch. */
    uint8_t bitmaps[2][PAIR_W * PAIR_H * 4];
    wui_tk_scene one = {0};
    st = run_style(20.0f);
    assert(wui_tk_scene_add_text_run_px(&one, wui_tk_rect2i_make(30, 30, 100, 30),
                                        WUI_TK_LIT("HH"), &st) == WUI_TK_OK);
    wui_tk_font_session *pair[2];
    wui_tk_rect2i rects[2];
    uint64_t epochs[2];
    for (int k = 0; k < 2; k++) {
        pair_bitmap(bitmaps[k], k);
        pair[k] = pair_session(&one, bitmaps[k], &rects[k], &epochs[k]);
    }
    assert(wui_tk_rect2i_eq(rects[0], rects[1]) && epochs[0] == epochs[1]);
    for (int k = 0; k < 2; k++) {
        const wui_tk_gpu_grid_frame f = { .fonts = pair[k], .ui = &one, .base = BG };
        assert(wui_tk_gpu_grid_render_offscreen(ctx, &f, wui_tk_vec2i_make(CANVAS_W, CANVAS_H),
                                                gpu, sizeof(gpu)) == WUI_TK_OK);
        render_cpu(pair[k], &one, cpu);
        assert(!wui_tk_rect2i_is_empty(ink_box(cpu, whole_canvas(), BG)));
        expect_gpu_eq_cpu(gpu, cpu, "session", k);
    }
    wui_tk_font_done_session(pair[0]);
    wui_tk_font_done_session(pair[1]);

    /* After a reclaim, a rectangle of the atlas holds a different bitmap. The epoch change of
     * the reclaim makes the context stage it again, so the GPU frame still matches the CPU.
     * The atlas starts at its maximum size, so only the reclaim changes the epoch. */
    wui_tk_font_session *rs = new_session(1.0f, WUI_TK_FONT_AA_GRAYSCALE);
    wui_tk_font_system *rsys = use_small_atlas(rs, 128u, 128u);
    wui_tk_rect2i reclaimed[2];
    for (int k = 0; k < 2; k++) {
        if (k == 1) {
            force_reclaim(rs);
        }
        render_cpu(rs, &one, cpu);
        reclaimed[k] = inject_glyph(rsys, WUI_TK_GLYPH_COLOR, PAIR_W, PAIR_H, bitmaps[k]);
        render_cpu(rs, &one, cpu);
        assert(!wui_tk_rect2i_is_empty(ink_box(cpu, whole_canvas(), BG)));
        const wui_tk_gpu_grid_frame f = { .fonts = rs, .ui = &one, .base = BG };
        assert(wui_tk_gpu_grid_render_offscreen(ctx, &f, wui_tk_vec2i_make(CANVAS_W, CANVAS_H),
                                                gpu, sizeof(gpu)) == WUI_TK_OK);
        expect_gpu_eq_cpu(gpu, cpu, "reclaim", k);
    }
    assert(wui_tk_rect2i_eq(reclaimed[0], reclaimed[1]));
    wui_tk_font_done_session(rs);
    wui_tk_scene_destroy(&one);
    wui_tk_gpu_destroy(ctx);
    puts("PASS: Vulkan text runs match the CPU renderer");
    return 0;
}
#endif

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <case>\n", argv[0]);
        return 2;
    }
    wui_tk_srgb_build_luts();
    build_fixtures();
    const char *name = argv[1];
    if (strcmp(name, "cpu-pixels") == 0) {
        return case_cpu_pixels();
    }
    if (strcmp(name, "clip") == 0) {
        return case_clip();
    }
    if (strcmp(name, "damage") == 0) {
        return case_damage();
    }
    if (strcmp(name, "layout") == 0) {
        return case_layout();
    }
    if (strcmp(name, "dpr") == 0) {
        return case_dpr();
    }
    if (strcmp(name, "color-lcd") == 0) {
        return case_color_lcd();
    }
    if (strcmp(name, "atlas-churn") == 0) {
        return case_atlas_churn();
    }
    if (strcmp(name, "atlas-saturation") == 0) {
        return case_atlas_saturation();
    }
    if (strcmp(name, "epoch-repaint") == 0) {
#ifdef WUI_TK_ENABLE_CELL_GRID
        return case_epoch_repaint();
#else
        return SKIP;
#endif
    }
    if (strcmp(name, "atlas-partial-repaint") == 0) {
#ifdef WUI_TK_ENABLE_CELL_GRID
        return case_atlas_partial_repaint();
#else
        return SKIP;
#endif
    }
    if (strcmp(name, "gpu-build") == 0) {
#ifdef WUI_TK_ENABLE_CELL_GRID
        return case_gpu_build();
#else
        return SKIP;
#endif
    }
    if (strcmp(name, "vulkan-parity") == 0) {
#if defined(WUI_TK_ENABLE_CELL_GRID) && defined(WUI_TK_ENABLE_VULKAN)
        return case_vulkan_parity();
#else
        return SKIP;
#endif
    }
    fprintf(stderr, "unknown case %s\n", name);
    return 2;
}
