/* Unit tests for wui_tk base/core layer under ASan and UBSan. */

#include "wui_tk/arena.h"
#include "wui_tk/color.h"
#include "wui_tk/damage.h"
#include "wui_tk/geom.h"
#include "wui_tk/handle.h"
#include "wui_tk/png.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"
#include "wui_tk/unicode.h"
#include "wui_tk/version.h"

#include "base/png.h"
#include "base/spi/handle.h"

#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t read_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) |
           (uint32_t)p[3];
}

#ifndef WUI_TK_TEST_VERSION
#error "WUI_TK_TEST_VERSION must be defined by the build system"
#endif

static void test_version_and_status(void) {
    char formatted[32];
    int n = snprintf(formatted, sizeof(formatted), "%d.%d.%d",
                     WUI_TK_VERSION_MAJOR,
                     WUI_TK_VERSION_MINOR,
                     WUI_TK_VERSION_PATCH);
    (void)n;
    assert(n > 0 && (size_t)n < sizeof(formatted));
    assert(strcmp(formatted, WUI_TK_TEST_VERSION) == 0);
    assert(strcmp(WUI_TK_VERSION_STRING, WUI_TK_TEST_VERSION) == 0);
    assert(strcmp(wui_tk_version_string(), WUI_TK_TEST_VERSION) == 0);
    assert(strcmp(wui_tk_status_string(WUI_TK_OK), "ok") == 0);
    assert(strcmp(wui_tk_status_string(WUI_TK_ERR_VALIDATION), "validation failed") == 0);
}

static void test_poisoned_empty_slices(void) {
    const char *poison_c = (const char *)(uintptr_t)0x1u;
    const uint8_t *poison_b = (const uint8_t *)(uintptr_t)0x1u;
    wui_tk_str empty_poison = wui_tk_str_from(poison_c, 0u);
    wui_tk_str empty_null = {0};
    wui_tk_str hello = WUI_TK_LIT("hello");
    wui_tk_bytes bytes_poison = wui_tk_bytes_from(poison_b, 0u);
    wui_tk_bytes bytes_null = {0};

    assert(wui_tk_str_is_empty(empty_poison));
    assert(wui_tk_str_is_empty(empty_null));
    assert(!wui_tk_str_is_empty(hello));

    assert(wui_tk_str_eq(empty_poison, empty_null));
    assert(wui_tk_str_eq(empty_null, empty_poison));
    assert(!wui_tk_str_eq(empty_poison, hello));

    assert(wui_tk_str_eq_ignore_case(empty_poison, empty_null));
    assert(!wui_tk_str_eq_ignore_case(empty_poison, hello));

    assert(wui_tk_str_starts_with(empty_poison, empty_poison));
    assert(wui_tk_str_starts_with(hello, empty_poison));
    assert(!wui_tk_str_starts_with(empty_poison, hello));

    wui_tk_str sliced = wui_tk_str_slice(empty_poison, 0, 10);
    assert(wui_tk_str_is_empty(sliced));

    wui_tk_str trimmed = wui_tk_str_trim(empty_poison);
    assert(wui_tk_str_is_empty(trimmed));

    size_t idx = 999u;
    assert(!wui_tk_str_find_char(empty_poison, 'x', &idx));
    assert(idx == 999u);
    assert(!wui_tk_str_find(empty_poison, hello, &idx));
    assert(wui_tk_str_find(hello, empty_poison, &idx));
    assert(idx == 0u);

    assert(wui_tk_bytes_is_empty(bytes_poison));
    assert(wui_tk_bytes_is_empty(bytes_null));
    assert(wui_tk_fnv1a64_bytes(poison_b, 0u, 42u) == 42u);

    /* Unicode helpers on poisoned empty string */
    uint32_t cp = 0;
    assert(wui_tk_utf8_decode_one(empty_poison, &cp) == 0);
    assert(wui_tk_utf8_printable_span(empty_poison, 0x7Fu) == 0u);
    char buf[16];
    assert(wui_tk_utf8_sanitize(buf, sizeof(buf), empty_poison) == 0u);
    assert(buf[0] == '\0');
    assert(wui_tk_utf8_run_cells(empty_poison) == 0);

    /* Normal string operations */
    wui_tk_str padded = WUI_TK_LIT("  AbC  ");
    assert(wui_tk_str_eq_ignore_case(wui_tk_str_trim(padded), WUI_TK_LIT("abc")));
    assert(wui_tk_str_starts_with(hello, WUI_TK_LIT("he")));
    assert(wui_tk_str_eq(wui_tk_str_slice(hello, 1, 4), WUI_TK_LIT("ell")));
    assert(wui_tk_str_find(hello, WUI_TK_LIT("ll"), &idx) && idx == 2u);
    assert(wui_tk_str_eq(wui_tk_cstr("abc"), WUI_TK_LIT("abc")));
    assert(wui_tk_str_is_empty(wui_tk_cstr(NULL)));
}

static void test_color_and_wcag(void) {
    wui_tk_color zero = {0};
    assert(zero.r == 0 && zero.g == 0 && zero.b == 0 && zero.a == 0);

    wui_tk_color c = wui_tk_rgba(0x12u, 0x34u, 0x56u, 0x78u);
    assert(wui_tk_color_to_argb32(c) == 0x78123456u);
    assert(wui_tk_color_eq(wui_tk_color_from_argb32(0x78123456u), c));

    assert(wui_tk_color_to_rgba32_le(c) == 0x78563412u);
    assert(wui_tk_color_eq(wui_tk_color_from_rgba32_le(0x78563412u), c));

    assert(fabsf(wui_tk_srgb_u8_to_linear(0u)) < 1e-6f);
    assert(fabsf(wui_tk_srgb_u8_to_linear(255u) - 1.0f) < 1e-6f);
    assert(wui_tk_linear_to_srgb_u8(wui_tk_srgb_u8_to_linear(128u)) == 128u);

    wui_tk_color black = wui_tk_rgb(0, 0, 0);
    wui_tk_color white = wui_tk_rgb(255, 255, 255);
    assert(fabsf(wui_tk_relative_luminance(black)) < 1e-6f);
    assert(fabsf(wui_tk_relative_luminance(white) - 1.0f) < 1e-5f);
    assert(fabsf(wui_tk_contrast_ratio(black, white) - 21.0f) < 1e-3f);

    wui_tk_color mid = wui_tk_color_lerp(black, white, 0.5f);
    assert(mid.r >= 127 && mid.r <= 128 && mid.a == 255);
}

static void test_geom(void) {
    wui_tk_rect2i a = wui_tk_rect2i_make(10, 20, 30, 40);
    wui_tk_rect2i b = wui_tk_rect2i_make(25, 35, 20, 20);
    wui_tk_rect2i inter = wui_tk_rect2i_intersect(a, b);
    assert(wui_tk_rect2i_eq(inter, wui_tk_rect2i_make(25, 35, 15, 20)));
    assert(wui_tk_rect2i_contains(a, wui_tk_vec2i_make(10, 20)));
    assert(!wui_tk_rect2i_contains(a, wui_tk_vec2i_make(40, 20)));

    wui_tk_rect2i u = wui_tk_rect2i_union(a, b);
    assert(wui_tk_rect2i_eq(u, wui_tk_rect2i_make(10, 20, 35, 40)));

    wui_tk_rect2i ins = wui_tk_rect2i_apply_insets(a, wui_tk_insets2i_sym(5, 3));
    assert(wui_tk_rect2i_eq(ins, wui_tk_rect2i_make(13, 25, 24, 30)));
}

static void test_arena(void) {
    wui_tk_arena arena = {0};
    assert(wui_tk_arena_init(&arena, 256u) == WUI_TK_OK);

    void *p1 = wui_tk_arena_alloc(&arena, 64u, 16u);
    assert(p1 != NULL);
    assert(((uintptr_t)p1 & 15u) == 0u);

    wui_tk_arena_mark mark = wui_tk_arena_save(&arena);
    void *p2 = wui_tk_arena_alloc_zero(&arena, 512u, 32u);
    assert(p2 != NULL);
    assert(((uintptr_t)p2 & 31u) == 0u);
    for (size_t i = 0; i < 512u; i++) {
        assert(((const uint8_t *)p2)[i] == 0u);
    }

    const char *poison = (const char *)(uintptr_t)0x1u;
    wui_tk_str empty_dup = wui_tk_arena_dup_str(&arena, wui_tk_str_from(poison, 0u));
    assert(empty_dup.len == 0u);
    assert(empty_dup.data != NULL && empty_dup.data[0] == '\0');

    wui_tk_str dup = wui_tk_arena_dup_str(&arena, WUI_TK_LIT("wui_tk"));
    assert(wui_tk_str_eq(dup, WUI_TK_LIT("wui_tk")));
    assert(dup.data[dup.len] == '\0');

    wui_tk_arena_rewind(&arena, mark);
    assert(arena.total_used <= 128u);

    wui_tk_arena_reset(&arena);
    assert(arena.total_used == 0u);
    void *p3 = wui_tk_arena_alloc(&arena, 128u, 16u);
    assert(p3 != NULL);
    wui_tk_arena_destroy(&arena);
    assert(arena.current == NULL && arena.free_list == NULL && arena.total_allocated == 0u);
}

static void test_handle_pool(void) {
    wui_tk_slot_pool pool = {0};

    wui_tk_image_handle nil_h = wui_tk_image_handle_nil();
    assert(wui_tk_image_handle_is_nil(nil_h));
    assert(!wui_tk_slot_pool_is_valid(&pool, nil_h));
    assert(wui_tk_slot_pool_lookup(&pool, nil_h) == 0u);
    assert(!wui_tk_slot_pool_free(&pool, nil_h));

    wui_tk_image_handle h1 = wui_tk_slot_pool_alloc(&pool);
    wui_tk_image_handle h2 = wui_tk_slot_pool_alloc(&pool);
    assert(!wui_tk_image_handle_is_nil(h1));
    assert(!wui_tk_image_handle_is_nil(h2));
    assert(h1.index != h2.index);
    assert(wui_tk_slot_pool_count(&pool) == 2u);
    assert(wui_tk_slot_pool_lookup(&pool, h1) == h1.index);
    wui_tk_slot_pool other = {0};
    wui_tk_image_handle foreign = wui_tk_slot_pool_alloc(&other);
    assert(foreign.index == h1.index);
    assert(!wui_tk_slot_pool_is_valid(&pool, foreign));
    assert(!wui_tk_slot_pool_free(&other, h1));

    assert(wui_tk_slot_pool_free(&pool, h1));
    assert(!wui_tk_slot_pool_is_valid(&pool, h1));
    assert(wui_tk_slot_pool_lookup(&pool, h1) == 0u);
    assert(!wui_tk_slot_pool_free(&pool, h1));
    assert(wui_tk_slot_pool_count(&pool) == 1u);

    /* Reallocating should reuse h1.index with bumped generation. */
    wui_tk_image_handle h1_reused = wui_tk_slot_pool_alloc(&pool);
    assert(h1_reused.index == h1.index);
    assert(h1_reused.generation != h1.generation);
    assert(!wui_tk_slot_pool_is_valid(&pool, h1));
    assert(wui_tk_slot_pool_is_valid(&pool, h1_reused));
    assert(!wui_tk_slot_pool_is_valid(&pool, foreign));
    wui_tk_slot_pool_destroy(&other);

    /* Grow past default capacity (16) */
    wui_tk_image_handle extra[40];
    for (int i = 0; i < 40; i++) {
        extra[i] = wui_tk_slot_pool_alloc(&pool);
        assert(wui_tk_slot_pool_is_valid(&pool, extra[i]));
    }
    assert(wui_tk_slot_pool_count(&pool) == 42u);

    wui_tk_slot_pool_clear(&pool);
    assert(wui_tk_slot_pool_count(&pool) == 0u);
    assert(!wui_tk_slot_pool_is_valid(&pool, h1_reused));
    assert(!wui_tk_slot_pool_is_valid(&pool, h2));
    wui_tk_image_handle clear1 = wui_tk_slot_pool_alloc(&pool);
    wui_tk_image_handle clear2 = wui_tk_slot_pool_alloc(&pool);
    assert(clear1.index == h1.index && clear1.generation != h1_reused.generation);
    assert(clear2.index == h2.index && clear2.generation != h2.generation);
    assert(!(clear1.generation & WUI_TK_RENDERER_IMAGE_TAG));

    wui_tk_slot_pool_destroy(&pool);
}

static void test_damage(void) {
    wui_tk_damage d = {0};
    assert(wui_tk_damage_is_empty(&d));

    /* Touching rects merge */
    wui_tk_damage_add(&d, wui_tk_rect2i_make(0, 0, 10, 10));
    wui_tk_damage_add(&d, wui_tk_rect2i_make(10, 0, 10, 10));
    assert(d.count == 1);
    assert(wui_tk_rect2i_eq(d.rects[0], wui_tk_rect2i_make(0, 0, 20, 10)));

    /* Exceeding WUI_TK_DAMAGE_MAX_RECTS coalesces cleanly */
    wui_tk_damage_reset(&d);
    for (int32_t i = 0; i < WUI_TK_DAMAGE_MAX_RECTS + 10; i++) {
        wui_tk_damage_add(&d, wui_tk_rect2i_make(i * 20, 0, 10, 10));
    }
    assert(d.count <= WUI_TK_DAMAGE_MAX_RECTS);
    assert(wui_tk_damage_intersects(&d, wui_tk_rect2i_make(0, 0, 5, 5)));
    assert(!wui_tk_damage_intersects(&d, wui_tk_rect2i_make(0, 50, 5, 5)));

    wui_tk_damage_add_all(&d);
    assert(wui_tk_damage_is_all(&d));
    assert(wui_tk_damage_intersects(&d, wui_tk_rect2i_make(0, 50, 5, 5)));
}

typedef struct test_png_mem_buf {
    uint8_t data[1024];
    size_t len;
    bool overflow;
} test_png_mem_buf;

static bool test_png_write_cb(void *userdata, const void *bytes, size_t len) {
    test_png_mem_buf *b = (test_png_mem_buf *)userdata;
    if (!b || b->len + len > sizeof(b->data)) {
        if (b) b->overflow = true;
        return false;
    }
    memcpy(b->data + b->len, bytes, len);
    b->len += len;
    return true;
}

static void test_png_writer(void) {
    const char *path_rgb = "wui_tk_test_rgb.png";
    const char *path_rgba = "wui_tk_test_rgba.png";
    uint32_t px[4] = { 0x00FF0000u, 0x0000FF00u, 0x000000FFu, 0x00FFFFFFu };
    assert(wui_tk_png_write_xrgb(path_rgb, px, wui_tk_vec2i_make(2, 2), 2));

    uint8_t rgba[16] = {
        255, 0, 0, 255,  0, 255, 0, 128,
        0, 0, 255, 255,  255, 255, 255, 255
    };
    wui_tk_vec2i size = wui_tk_vec2i_make(2, 2);
    test_png_mem_buf cb_buf = {0};
    assert(!wui_tk_png_encode_rgba8(rgba, wui_tk_vec2i_make(0, 2), 8, test_png_write_cb, &cb_buf));
    assert(cb_buf.len == 0u);
    assert(wui_tk_png_encode_rgba8(rgba, size, 8, test_png_write_cb, &cb_buf));
    assert(!cb_buf.overflow);
    assert(cb_buf.len > 33u);

    assert(!wui_tk_png_write_rgba8(NULL, rgba, size, 8));
    assert(wui_tk_png_write_rgba8(path_rgba, rgba, size, 8));

    assert(!wui_tk_png_write_rgba8(path_rgba, NULL, size, 8));
    assert(!wui_tk_png_write_rgba8(path_rgba, rgba, wui_tk_vec2i_make(0, 2), 8));
    assert(!wui_tk_png_write_rgba8(path_rgba, rgba, wui_tk_vec2i_make(2, -1), 8));
    assert(!wui_tk_png_write_rgba8(path_rgba, rgba, wui_tk_vec2i_make(INT32_MAX, 1), 8));
    assert(!wui_tk_png_write_rgba8(path_rgba, rgba, wui_tk_vec2i_make(2, INT32_MAX), 8));
    assert(!wui_tk_png_write_rgba8(path_rgba, rgba, size, 7));

    FILE *f = fopen(path_rgba, "rb");
    assert(f != NULL);
    uint8_t buf[512];
    size_t n = fread(buf, 1, sizeof(buf), f);
    fclose(f);
    assert(n == cb_buf.len);
    assert(memcmp(buf, cb_buf.data, n) == 0);

    static const uint8_t png_sig[8] = { 0x89u, 'P', 'N', 'G', '\r', '\n', 0x1Au, '\n' };
    assert(memcmp(buf, png_sig, 8) == 0);

    /* Verify IHDR chunk */
    uint32_t ihdr_len = read_be32(buf + 8);
    assert(ihdr_len == 13u);
    assert(memcmp(buf + 12, "IHDR", 4) == 0);
    assert(read_be32(buf + 16) == 2u);
    assert(read_be32(buf + 20) == 2u);
    assert(buf[24] == 8u && buf[25] == 6u);

    /* Walk chunks to verify IDAT followed by IEND */
    size_t off = 8u;
    bool saw_ihdr = false;
    bool saw_idat = false;
    bool saw_iend = false;
    while (off + 12u <= n) {
        uint32_t clen = read_be32(buf + off);
        const uint8_t *ctype = buf + off + 4u;
        if (memcmp(ctype, "IHDR", 4) == 0) saw_ihdr = true;
        if (memcmp(ctype, "IDAT", 4) == 0) saw_idat = true;
        if (memcmp(ctype, "IEND", 4) == 0) {
            saw_iend = true;
            assert(clen == 0u);
        }
        off += 12u + (size_t)clen;
    }
    assert(off == n);
    assert(saw_ihdr && saw_idat && saw_iend);

    remove(path_rgb);
    remove(path_rgba);
}

static void test_unicode_and_time(void) {
    /* ASCII + CJK + combining accent */
    wui_tk_str txt = WUI_TK_LIT("A\xE4\xB8\xAD" "e\xCC\x81");
    assert(wui_tk_utf8_run_cells(txt) == 4);
    assert(wui_tk_utf8_printable_span(txt, 0x7Fu) == 1u);

    char out[4];
    assert(wui_tk_utf8_encode(0x4E2Du, out) == 3);
    uint32_t cp = 0;
    assert(wui_tk_utf8_decode_one(wui_tk_str_from(out, 3), &cp) == 3 && cp == 0x4E2Du);

    uint64_t t0 = wui_tk_time_now_ns();
    uint64_t t1 = wui_tk_time_now_ns();
    assert(t1 >= t0);
    assert(WUI_TK_MS_TO_NS(5) == UINT64_C(5000000));
    assert(wui_tk_hash64_finish(wui_tk_hash64_step(WUI_TK_HASH64_BASIS, 123u)) != 0u);
}

static bool count_graphemes_cb(size_t start, size_t end, void *userdata) {
    (void)start;
    (void)end;
    size_t *count = (size_t *)userdata;
    (*count)++;
    return true;
}

static void test_uax29_grapheme_and_word(void) {
    /* ZWJ family emoji forms one grapheme cluster. */
    wui_tk_str zwj = WUI_TK_LIT("\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7");
    size_t gc = 0u;
    wui_tk_utf8_each_grapheme(zwj, count_graphemes_cb, &gc);
    assert(gc == 1u);
    assert(wui_tk_utf8_next_grapheme(zwj, 0u) == zwj.len);
    assert(wui_tk_utf8_prev_grapheme(zwj, zwj.len) == 0u);

    /* Regional indicator pairs group into two flags (8 bytes each). */
    wui_tk_str flags = WUI_TK_LIT("\xF0\x9F\x87\xBA\xF0\x9F\x87\xB8\xF0\x9F\x87\xA8\xF0\x9F\x87\xA6");
    gc = 0u;
    wui_tk_utf8_each_grapheme(flags, count_graphemes_cb, &gc);
    assert(gc == 2u);
    assert(wui_tk_utf8_next_grapheme(flags, 0u) == 8u);
    assert(wui_tk_utf8_prev_grapheme(flags, flags.len) == 8u);

    /* CRLF stays one grapheme cluster, and clamp_boundary snaps continuation bytes back. */
    wui_tk_str crlf = WUI_TK_LIT("\r\nA");
    assert(wui_tk_utf8_next_grapheme(crlf, 0u) == 2u);
    wui_tk_str multibyte = WUI_TK_LIT("A\xE4\xB8\xAD" "B");
    assert(wui_tk_utf8_clamp_boundary(multibyte, 2u) == 1u);
    assert(wui_tk_utf8_clamp_boundary(multibyte, 3u) == 1u);
    assert(wui_tk_utf8_clamp_boundary(multibyte, 4u) == 4u);

    /* UAX#29 property and word boundary stepping. */
    wui_tk_uax29_prop p_zwj = wui_tk_uax29_prop_for(0x200Du);
    assert(p_zwj.gcb != 0u);
    wui_tk_str words = WUI_TK_LIT("hello, world_42! 3.14 don't");
    size_t ws = 0u, we = 0u;
    wui_tk_utf8_word_range(words, 1u, &ws, &we);
    assert(ws == 0u && we == 5u);
    size_t w2 = wui_tk_utf8_next_word(words, 0u);
    assert(wui_tk_str_eq(wui_tk_str_slice(words, w2, wui_tk_utf8_next_word_end(words, w2)), WUI_TK_LIT("world_42")));
    size_t w3 = wui_tk_utf8_next_word(words, w2);
    assert(wui_tk_str_eq(wui_tk_str_slice(words, w3, wui_tk_utf8_next_word_end(words, w3)), WUI_TK_LIT("3.14")));
    size_t w4 = wui_tk_utf8_next_word(words, w3);
    assert(wui_tk_str_eq(wui_tk_str_slice(words, w4, wui_tk_utf8_next_word_end(words, w4)), WUI_TK_LIT("don't")));
    assert(wui_tk_utf8_prev_word(words, words.len) == w4);
}

static bool png_noop_write(void *ud, const void *bytes, size_t n) {
    (void)ud;
    (void)bytes;
    (void)n;
    return true;
}

static void test_ub_and_boundary_guards(void) {
    /* wui_tk_grow_i32 rejects negative need and elem == 0 even when need <= *cap. */
    int *buf = NULL;
    int cap = 0;
    assert(!wui_tk_grow_i32(&buf, &cap, -1, sizeof(*buf)));
    assert(!wui_tk_grow_i32(&buf, &cap, 0, 0u));
    uint32_t ucap = 4u;
    assert(!wui_tk_grow(&buf, &ucap, 2u, 0u));
    assert(buf == NULL && cap == 0);

    /* Arena allocations with stricter alignment than header align succeed past default block size. */
    wui_tk_arena arena = {0};
    void *aligned = wui_tk_arena_alloc(&arena, 8192u, 64u);
    assert(aligned != NULL);
    assert(((uintptr_t)aligned & 63u) == 0u);
    wui_tk_arena_destroy(&arena);

    /* Damage helpers clamp out-of-range count instead of reading past rects[]. */
    wui_tk_damage dmg = {0};
    wui_tk_damage_add(&dmg, wui_tk_rect2i_make(10, 20, 30, 40));
    dmg.count = WUI_TK_DAMAGE_MAX_RECTS + 5;
    wui_tk_rect2i b = wui_tk_damage_bounds(&dmg);
    assert(b.width >= 30 && b.height >= 40);
    assert(wui_tk_damage_intersects(&dmg, wui_tk_rect2i_make(15, 25, 2, 2)));

    /* PNG encoder rejects dimensions exceeding the 31-bit IDAT limit without underflow. */
    uint8_t dummy_px[4] = { 0, 0, 0, 255 };
    wui_tk_vec2i huge = wui_tk_vec2i_make((1 << 24) / 4, 10000);
    assert(!wui_tk_png_encode_rgba8(dummy_px, huge, huge.x * 4, png_noop_write, NULL));

    /* sRGB LUT sentinels saturate at the upper endpoint. */
    wui_tk_srgb_build_luts();
    assert(wui_tk_srgb_to_linear[256] == 65535u);
    assert(wui_tk_srgb_to_linear[257] == 65535u);
    assert(wui_tk_srgb_from_linear[65536] == 255u);
    assert(wui_tk_srgb_from_linear[65539] == 255u);

    /* UTF-8 step decoder rejects NULL pointers and out-of-range states safely. */
    uint32_t st = 99u;
    uint32_t cp = 0u;
    assert(wui_tk_utf8_decode_step(NULL, &cp, 'A') == WUI_TK_UTF8_REJECT);
    assert(wui_tk_utf8_decode_step(&st, NULL, 'A') == WUI_TK_UTF8_REJECT);
    assert(wui_tk_utf8_decode_step(&st, &cp, 'A') == WUI_TK_UTF8_REJECT);
    assert(st == WUI_TK_UTF8_REJECT);

    /* Sanitize dup handles {NULL, SIZE_MAX} and {non-NULL, SIZE_MAX} without wrap. */
    char *empty = wui_tk_utf8_sanitize_dup(wui_tk_str_from(NULL, SIZE_MAX));
    assert(empty != NULL && empty[0] == '\0');
    free(empty);
    assert(wui_tk_utf8_sanitize_dup(wui_tk_str_from("a", SIZE_MAX)) == NULL);
}

#ifdef _WIN32
#include <windows.h>
#include "wui_tk/platform.h"

static void test_win32_wakeup_and_paths(void) {
    int writer = -1;
    int reader = wui_tk_platform_eventfd(&writer);
    assert(reader >= 0 && reader == writer);
    HANDLE event = LongToHandle(reader);
    assert(WaitForSingleObject(event, 0) == WAIT_TIMEOUT);
    assert(SetEvent(LongToHandle(writer)));
    assert(WaitForSingleObject(event, 0) == WAIT_OBJECT_0);
    assert(WaitForSingleObject(event, 0) == WAIT_OBJECT_0);
    assert(ResetEvent(event));
    assert(WaitForSingleObject(event, 0) == WAIT_TIMEOUT);
    wui_tk_proc_eventfd_close(reader, writer);
    char exe[4096], dir[4096];
    assert(wui_tk_platform_exe_path(exe, 1) == -1);
    assert(wui_tk_platform_exe_path(exe, sizeof(exe)) == 0 && !strchr(exe, '\\'));
    assert(wui_tk_platform_resource_dir(dir, sizeof(dir)) == 0);
    assert(*dir && !strncmp(exe, dir, strlen(dir)) && strchr(exe, '/'));
}
#endif

int main(void) {
#ifdef _WIN32
    test_win32_wakeup_and_paths();
#endif
    test_version_and_status();
    test_poisoned_empty_slices();
    test_color_and_wcag();
    test_geom();
    test_arena();
    test_handle_pool();
    test_damage();
    test_png_writer();
    test_unicode_and_time();
    test_uax29_grapheme_and_word();
    test_ub_and_boundary_guards();
    printf("test_core: all assertions passed\n");
    return 0;
}
