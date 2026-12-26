#define _DEFAULT_SOURCE
#include "render/cpu/blend.h"
#include "render/cpu/isa.h"
#include "render/cpu/kernels.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS MAP_ANON
#endif

#define CHECK(cond, ...)                                                         \
    do {                                                                         \
        if (!(cond)) {                                                           \
            fprintf(stderr, "%s:%d: check failed: %s: ", __FILE__, __LINE__,     \
                    #cond);                                                      \
            fprintf(stderr, __VA_ARGS__);                                        \
            fputc('\n', stderr);                                                 \
            exit(1);                                                             \
        }                                                                        \
    } while (0)

static int levels[4];
static int level_count;

static void find_levels(void) {
    static const int all[] = {
        WUI_TK_ISA_SCALAR, WUI_TK_ISA_AVX2, WUI_TK_ISA_AVX512, WUI_TK_ISA_NEON,
    };
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
        if (wui_tk_render_isa_resolve(all[i]) == all[i]) {
            levels[level_count++] = all[i];
        }
    }
}

static uint64_t rng_state = UINT64_C(0x5EED5EED12345678);

static uint64_t rnd(void) {
    uint64_t z = (rng_state += UINT64_C(0x9E3779B97F4A7C15));
    z = (z ^ (z >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94D049BB133111EB);
    return z ^ (z >> 31);
}

static uint32_t rnd32(void) {
    return (uint32_t)rnd();
}

static int rnd_below(int n) {
    return (int)(rnd() % (uint64_t)n);
}

static uint32_t ref_premul(uint32_t premul, uint32_t bg, bool faint) {
    unsigned a = premul >> 24;
    if (!a) {
        return bg;
    }
    unsigned coverage = faint ? (a + 1u) / 2u : a;
    uint32_t result = 0xFF000000u;
    for (int shift = 0; shift <= 16; shift += 8) {
        unsigned channel = (((premul >> shift) & 255u) * 255u + a / 2u) / a;
        if (channel > 255u) {
            channel = 255u;
        }
        result |= wui_tk_blend_channel(channel, (bg >> shift) & 255u, coverage) << shift;
    }
    return result;
}

struct guarded {
    uint8_t *mem;
    size_t len;
};

static struct guarded guarded_new(size_t len) {
    size_t page = (size_t)sysconf(_SC_PAGESIZE);
    size_t body = (len + page - 1u) / page * page;
    uint8_t *p = mmap(NULL, body + page, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(p != MAP_FAILED, "mmap of %zu bytes", body + page);
    CHECK(!mprotect(p + body, page, PROT_NONE), "mprotect");
    return (struct guarded){ .mem = p + body - len, .len = len };
}

#define DST_WORDS 12288
#define GUARD_WORDS 40
#define IN_BYTES (DST_WORDS * 4)

static struct guarded dst_mem, cov_mem, src_mem;
static uint32_t snap[DST_WORDS];
static uint32_t *win_lo, *win_hi;

static uint32_t *dst_place_ex(size_t words, bool at_end, bool fill_body) {
    uint32_t *base = (uint32_t *)(void *)dst_mem.mem;
    size_t total = dst_mem.len / 4u;
    CHECK(words + 2u * GUARD_WORDS + 16u <= total, "case too large: %zu", words);
    uint32_t *dst = at_end ? base + total - words
                           : base + GUARD_WORDS + (size_t)rnd_below(16);
    win_lo = dst - GUARD_WORDS;
    win_hi = dst + words + GUARD_WORDS;
    if (win_hi > base + total) {
        win_hi = base + total;
    }
    if (fill_body) {
        for (uint32_t *p = win_lo; p < win_hi; p++) {
            *p = rnd32();
        }
    } else {
        for (uint32_t *p = win_lo; p < dst; p++) {
            *p = rnd32();
        }
        for (uint32_t *p = dst + words; p < win_hi; p++) {
            *p = rnd32();
        }
    }
    return dst;
}

static uint32_t *dst_place(size_t words, bool at_end) {
    return dst_place_ex(words, at_end, true);
}

static void dst_snapshot_guards(const uint32_t *dst, size_t span) {
    size_t pre = (size_t)(dst - win_lo);
    memcpy(snap, win_lo, pre * 4u);
    const uint32_t *after = dst + span;
    if (after < win_hi) {
        memcpy(snap + (after - win_lo), after, (size_t)(win_hi - after) * 4u);
    }
}

static void dst_snapshot(void) {
    memcpy(snap, win_lo, (size_t)(win_hi - win_lo) * 4u);
}

static void dst_check_range(const char *what, int isa, const uint32_t *dst,
                            const uint32_t *lo, const uint32_t *hi) {
    for (const uint32_t *p = lo; p < hi; p++) {
        CHECK(*p == snap[p - win_lo], "%s [%s]: word at offset %td changed",
              what, wui_tk_render_isa_name(isa).data, p - dst);
    }
}

static void dst_check_guards(const char *what, int isa, const uint32_t *dst, size_t stride,
                             int cw, int ch) {
    if (cw <= 0 || ch <= 0 || stride == 0u) {
        dst_check_range(what, isa, dst, win_lo, win_hi);
        return;
    }
    dst_check_range(what, isa, dst, win_lo, dst);
    if (stride > (size_t)cw) {
        for (int y = 0; y < ch - 1; y++) {
            const uint32_t *gap = dst + (size_t)y * stride + (size_t)cw;
            dst_check_range(what, isa, dst, gap, gap + (stride - (size_t)cw));
        }
    }
    size_t span = stride * (size_t)(ch - 1) + (size_t)cw;
    if (dst + span < win_hi) {
        dst_check_range(what, isa, dst, dst + span, win_hi);
    }
}

static const uint8_t *in_place(struct guarded *g, const void *src, size_t bytes, bool at_end,
                               size_t align) {
    size_t max_off = g->len - bytes;
    CHECK(bytes + 128u <= g->len, "input too large: %zu", bytes);
    size_t off = at_end ? max_off : (64u + (size_t)rnd_below(64)) / align * align;
    uint8_t *p = g->mem + off;
    if (bytes) {
        memcpy(p, src, bytes);
    }
    return p;
}

enum { COV_ZERO, COV_FULL, COV_RANDOM, COV_RAMP, COV_MIXED, COV_RUNS, COV_EDGE, COV_KINDS };

static void gen_cov(uint8_t *c, int len, int kind) {
    int run = 0;
    uint8_t val = 0;
    for (int i = 0; i < len; i++) {
        switch (kind) {
        case COV_ZERO: c[i] = 0; break;
        case COV_FULL: c[i] = 255; break;
        case COV_RANDOM: c[i] = (uint8_t)rnd(); break;
        case COV_RAMP: c[i] = (uint8_t)(len > 1 ? i * 255 / (len - 1) : 128); break;
        case COV_MIXED: {
            int r = rnd_below(4);
            c[i] = r == 0 ? 0 : r == 1 ? 255 : (uint8_t)rnd();
            break;
        }
        case COV_RUNS:
            if (!run) {
                run = 1 + rnd_below(12);
                int r = rnd_below(3);
                val = r == 0 ? 0 : r == 1 ? 255 : (uint8_t)rnd();
            }
            c[i] = val;
            run--;
            break;
        default: {
            static const uint8_t edge[] = { 0, 1, 2, 127, 128, 129, 253, 254, 255 };
            c[i] = edge[rnd_below((int)sizeof(edge))];
            break;
        }
        }
    }
}

static uint32_t gen_color(void) {
    switch (rnd_below(8)) {
    case 0: return 0xFF000000u;
    case 1: return 0xFFFFFFFFu;
    case 2: {
        uint32_t g = (uint32_t)rnd_below(256);
        return 0xFF000000u | g * 0x010101u;
    }
    case 3: return rnd32();
    default: return 0xFF000000u | (rnd32() & 0xFFFFFFu);
    }
}

static void gen_pair(uint32_t *fg, uint32_t *bg) {
    *fg = gen_color();
    switch (rnd_below(6)) {
    case 0: *bg = *fg; break;
    case 1: *bg = *fg ^ (1u << rnd_below(24)); break;
    case 2: *fg = 0xFF000000u; *bg = 0xFFFFFFFFu; break;
    case 3: *fg = 0xFFFFFFFFu; *bg = 0xFF000000u; break;
    default: *bg = gen_color(); break;
    }
}

static uint32_t with_alpha(uint32_t c, int kind) {
    switch (kind) {
    case 0: return c | 0xFF000000u;
    case 1: return c & 0x00FFFFFFu;
    case 2: return (c & 0x00FFFFFFu) | ((uint32_t)rnd_below(256) << 24);
    default: return c;
    }
}

static void gen_dst(uint32_t *d, int n, uint32_t bg, bool any_alpha) {
    int kind = rnd_below(any_alpha ? 6 : 4);
    for (int i = 0; i < n; i++) {
        switch (kind) {
        case 0:
        case 1: d[i] = bg; break;
        case 2: d[i] = rnd_below(4) ? bg : (0xFF000000u | rnd32()); break;
        case 3: d[i] = 0xFF000000u | rnd32(); break;
        case 4: d[i] = rnd32(); break;
        default: d[i] = with_alpha(bg, 1 + rnd_below(2)); break;
        }
    }
}

static int gen_len(int trial) {
    static const int large[] = { 127, 128, 129, 255, 256, 257, 1000, 1280, 4099 };
    if (trial <= 80) {
        return trial;
    }
    return large[(trial - 81) % (int)(sizeof(large) / sizeof(large[0]))];
}

#define TRIALS (81 + 9)
#define REPEATS 8

static uint32_t init_px[DST_WORDS], want_px[DST_WORDS], src_px[DST_WORDS];
static uint8_t cov_buf[DST_WORDS * 3];

static void check_row(const char *what, int isa, const uint32_t *dst, int n) {
    for (int i = 0; i < n; i++) {
        CHECK(dst[i] == want_px[i],
              "%s [%s] n=%d i=%d: got %08x want %08x (dst was %08x)",
              what, wui_tk_render_isa_name(isa).data, n, i, dst[i], want_px[i], init_px[i]);
    }
}

static void corpus_fill(void) {
    for (int t = 0; t < TRIALS; t++) {
        for (int r = 0; r < REPEATS; r++) {
            int n = gen_len(t);
            uint32_t color = rnd32();
            for (int i = 0; i < n; i++) {
                want_px[i] = color;
            }
            bool at_end = (r & 1) != 0;
            for (int l = 0; l < level_count; l++) {
                uint32_t *dst = dst_place((size_t)n, at_end);
                dst_snapshot_guards(dst, (size_t)n);
                wui_tk_render_kernels_for(levels[l])->fill(dst, n, color);
                check_row("fill", levels[l], dst, n);
                dst_check_guards("fill", levels[l], dst, (size_t)n, n, 1);
            }
        }
    }
}

static void corpus_blit_tile(void) {
    for (int cw = 1; cw <= 40; cw++) {
        for (int r = 0; r < 6; r++) {
            int ch = 1 + rnd_below(r < 3 ? 24 : 40);
            size_t stride = (size_t)cw + (size_t)rnd_below(24);
            size_t words = (size_t)cw * (size_t)ch;
            for (size_t i = 0; i < words; i++) {
                src_px[i] = rnd32();
            }
            bool at_end = (r & 1) != 0;
            const uint32_t *tile = (const uint32_t *)(const void *)in_place(
                &src_mem, src_px, words * 4u, rnd_below(2) != 0, 4u);
            size_t span = stride * (size_t)(ch - 1) + (size_t)cw;
            for (int l = 0; l < level_count; l++) {
                uint32_t *dst = dst_place(span, at_end);
                dst_snapshot();
                wui_tk_render_kernels_for(levels[l])->blit_tile(dst, stride, tile, cw, ch);
                for (size_t y = 0; y < (size_t)ch; y++) {
                    for (size_t x = 0; x < (size_t)cw; x++) {
                        CHECK(dst[y * stride + x] == src_px[y * (size_t)cw + x],
                              "blit_tile [%s] cw=%d ch=%d x=%zu y=%zu",
                              wui_tk_render_isa_name(levels[l]).data, cw, ch, x, y);
                    }
                }
                dst_check_guards("blit_tile", levels[l], dst, stride, cw, ch);
                CHECK(!memcmp(tile, src_px, words * 4u), "blit_tile changed its tile");
            }
        }
    }
    for (int l = 0; l < level_count; l++) {
        uint32_t *dst = dst_place(64u, false);
        dst_snapshot();
        wui_tk_render_kernels_for(levels[l])->blit_tile(dst, 8u, src_px, 0, 4);
        wui_tk_render_kernels_for(levels[l])->blit_tile(dst, 8u, src_px, 8, 0);
        dst_check_guards("blit_tile zero", levels[l], dst, 8u, 0, 0);
    }
}

static void corpus_alpha_lut(void) {
    uint32_t lut[256];
    for (int t = 0; t < TRIALS; t++) {
        for (int r = 0; r < REPEATS; r++) {
            int n = gen_len(t);
            uint32_t fg, bg;
            gen_pair(&fg, &bg);
            bg |= 0xFF000000u;
            if (rnd_below(3)) {
                for (int a = 0; a < 256; a++) {
                    lut[a] = wui_tk_blend_px(fg, bg, (uint8_t)a);
                }
            } else {
                for (int a = 0; a < 256; a++) {
                    lut[a] = rnd32();
                }
            }
            gen_cov(cov_buf, n, r % COV_KINDS);
            for (int i = 0; i < n; i++) {
                want_px[i] = lut[cov_buf[i]];
            }
            const uint8_t *cov = in_place(&cov_mem, cov_buf, (size_t)n, (r & 2) != 0, 1u);
            for (int l = 0; l < level_count; l++) {
                uint32_t *dst = dst_place_ex((size_t)n, (r & 1) != 0, false);
                for (int i = 0; i < n; i++) {
                    dst[i] = init_px[i] = rnd32();
                }
                dst_snapshot_guards(dst, (size_t)n);
                wui_tk_render_kernels_for(levels[l])->compose_alpha_lut(dst, cov, n, lut);
                check_row("compose_alpha_lut", levels[l], dst, n);
                dst_check_guards("compose_alpha_lut", levels[l], dst, (size_t)n, n, 1);
                CHECK(!memcmp(cov, cov_buf, (size_t)n), "compose_alpha_lut changed cov");
            }
        }
    }
}

static void gen_subpx_cov(uint8_t *c, int n, int kind) {
    if (kind == COV_KINDS) {
        gen_cov(c, n, COV_MIXED);
        for (int i = n - 1; i >= 0; i--) {
            c[3 * i] = c[3 * i + 1] = c[3 * i + 2] = c[i];
        }
        return;
    }
    gen_cov(c, 3 * n, kind);
}

static void corpus_subpx_lut(void) {
    static struct wui_tk_subpx_lut lut;
    for (int t = 0; t < TRIALS; t++) {
        for (int r = 0; r < REPEATS; r++) {
            int n = gen_len(t);
            uint32_t fg, bg;
            gen_pair(&fg, &bg);
            bg = with_alpha(bg, rnd_below(2) ? 0 : 3);
            if (rnd_below(4)) {
                wui_tk_blend_build_subpx_lut(&lut, fg, bg);
            } else {
                for (int i = 0; i < 256; i++) {
                    lut.r[i] = rnd32();
                    lut.g[i] = rnd32();
                    lut.b[i] = rnd32();
                }
            }
            gen_subpx_cov(cov_buf, n, r % (COV_KINDS + 1));
            for (int i = 0; i < n; i++) {
                want_px[i] = wui_tk_blend_subpx_lut(
                    &lut, bg, cov_buf[3 * i], cov_buf[3 * i + 1], cov_buf[3 * i + 2]);
            }
            const uint8_t *cov = in_place(&cov_mem, cov_buf, (size_t)n * 3u, (r & 2) != 0, 1u);
            for (int l = 0; l < level_count; l++) {
                uint32_t *dst = dst_place_ex((size_t)n, (r & 1) != 0, false);
                for (int i = 0; i < n; i++) {
                    dst[i] = init_px[i] = rnd32();
                }
                dst_snapshot_guards(dst, (size_t)n);
                wui_tk_render_kernels_for(levels[l])->compose_subpx_lut(dst, cov, n, &lut, bg);
                check_row("compose_subpx_lut", levels[l], dst, n);
                dst_check_guards("compose_subpx_lut", levels[l], dst, (size_t)n, n, 1);
                CHECK(!memcmp(cov, cov_buf, (size_t)n * 3u), "compose_subpx_lut changed cov");
            }
        }
    }
}

static uint32_t gen_premul(int kind) {
    unsigned a = (unsigned)rnd_below(256);
    switch (kind) {
    case 0: {
        unsigned r = a ? (unsigned)rnd_below((int)a + 1) : 0u;
        unsigned g = a ? (unsigned)rnd_below((int)a + 1) : 0u;
        unsigned b = a ? (unsigned)rnd_below((int)a + 1) : 0u;
        return (a << 24) | (r << 16) | (g << 8) | b;
    }
    case 1: return rnd32();
    case 2: return rnd_below(2) ? 0u : (rnd32() & 0x00FFFFFFu);
    default: return 0xFF000000u | rnd32();
    }
}

static void corpus_color(void) {
    for (int t = 0; t < TRIALS; t++) {
        for (int r = 0; r < REPEATS; r++) {
            int n = gen_len(t);
            bool faint = (r & 4) != 0;
            int kind = rnd_below(5);
            for (int i = 0; i < n; i++) {
                src_px[i] = gen_premul(kind == 4 ? rnd_below(4) : kind);
            }
            uint32_t bg = gen_color();
            gen_dst(init_px, n, bg, true);
            for (int i = 0; i < n; i++) {
                want_px[i] = ref_premul(src_px[i], init_px[i], faint);
            }
            const uint32_t *premul = (const uint32_t *)(const void *)in_place(
                &src_mem, src_px, (size_t)n * 4u, (r & 2) != 0, 4u);
            for (int l = 0; l < level_count; l++) {
                uint32_t *dst = dst_place_ex((size_t)n, (r & 1) != 0, false);
                memcpy(dst, init_px, (size_t)n * 4u);
                dst_snapshot_guards(dst, (size_t)n);
                wui_tk_render_kernels_for(levels[l])->compose_color(dst, premul, n, faint);
                check_row("compose_color", levels[l], dst, n);
                dst_check_guards("compose_color", levels[l], dst, (size_t)n, n, 1);
                CHECK(!memcmp(premul, src_px, (size_t)n * 4u), "compose_color changed input");
            }
        }
    }
}

static void corpus_blend_any(bool subpx) {
    const char *what = subpx ? "blend_any_subpx" : "blend_any";
    for (int t = 0; t < TRIALS; t++) {
        for (int r = 0; r < REPEATS; r++) {
            int n = gen_len(t);
            uint32_t fg, bg;
            gen_pair(&fg, &bg);
            gen_dst(init_px, n, bg, true);
            size_t bytes = (size_t)n * (subpx ? 3u : 1u);
            if (subpx) {
                gen_subpx_cov(cov_buf, n, r % (COV_KINDS + 1));
            } else {
                gen_cov(cov_buf, n, r % COV_KINDS);
            }
            for (int i = 0; i < n; i++) {
                want_px[i] = subpx
                    ? wui_tk_blend_subpx(fg, init_px[i], cov_buf[3 * i],
                                         cov_buf[3 * i + 1], cov_buf[3 * i + 2])
                    : wui_tk_blend_px(fg, init_px[i], cov_buf[i]);
            }
            const uint8_t *cov = in_place(&cov_mem, cov_buf, bytes, (r & 2) != 0, 1u);
            for (int l = 0; l < level_count; l++) {
                uint32_t *dst = dst_place_ex((size_t)n, (r & 1) != 0, false);
                memcpy(dst, init_px, (size_t)n * 4u);
                dst_snapshot_guards(dst, (size_t)n);
                const struct wui_tk_render_kernels *k = wui_tk_render_kernels_for(levels[l]);
                if (subpx) {
                    k->blend_any_subpx(dst, cov, n, fg);
                } else {
                    k->blend_any(dst, cov, n, fg);
                }
                check_row(what, levels[l], dst, n);
                dst_check_guards(what, levels[l], dst, (size_t)n, n, 1);
                CHECK(!memcmp(cov, cov_buf, bytes), "%s changed cov", what);
            }
        }
    }
}

static void corpus_blend_rect(void) {
    static const uint8_t edge_a[] = { 0, 1, 2, 127, 128, 254, 255 };
    for (int t = 0; t < TRIALS; t++) {
        for (int r = 0; r < REPEATS; r++) {
            int n = gen_len(t);
            uint32_t color, bg;
            gen_pair(&color, &bg);
            uint8_t a = rnd_below(2) ? edge_a[rnd_below((int)sizeof(edge_a))]
                                     : (uint8_t)rnd();
            gen_dst(init_px, n, bg, true);
            for (int i = 0; i < n; i++) {
                want_px[i] = wui_tk_blend_px(color, init_px[i], a);
            }
            for (int l = 0; l < level_count; l++) {
                uint32_t *dst = dst_place_ex((size_t)n, (r & 1) != 0, false);
                memcpy(dst, init_px, (size_t)n * 4u);
                dst_snapshot_guards(dst, (size_t)n);
                wui_tk_render_kernels_for(levels[l])->blend_rect(dst, n, color, a);
                check_row("blend_rect", levels[l], dst, n);
                dst_check_guards("blend_rect", levels[l], dst, (size_t)n, n, 1);
            }
        }
    }
}

static void exhaustive_lane_forms(void) {
    for (uint32_t x = 0; x < 65535u; x++) {
        CHECK(wui_tk_div255_narrow(x) == x / 255u, "div255_narrow(%u)", x);
    }
    for (uint32_t t = 0; t < (1u << 16); t++) {
        uint32_t v = t * 255u;
        CHECK(wui_tk_div255_wide(v) == v / 255u, "div255_wide(%u)", v);
    }
    for (int a = 1; a < 256; a++) {
        for (int x = 0; x < 65536; x += 17) {
            CHECK(wui_tk_div_f32(x, a) == x / a, "div_f32(%d, %d)", x, a);
        }
    }
    for (int fg_s = 0; fg_s < 256; fg_s += 7) {
        for (int bg_s = 0; bg_s < 256; bg_s += 7) {
            for (int a = 0; a < 256; a += 5) {
                CHECK(wui_tk_srgb_coverage_lanes(fg_s, bg_s, (uint8_t)a) ==
                      wui_tk_srgb_coverage(fg_s, bg_s, (uint8_t)a),
                      "srgb_coverage(%d, %d, %d)", fg_s, bg_s, a);
            }
        }
    }
}

static uint32_t sweep_init[512], sweep_want[512], sweep_dst[512];
static uint8_t sweep_cov[512 * 3];

static void sweep_check(const char *what, int isa, int n, uint32_t fg) {
    for (int i = 0; i < n; i++) {
        CHECK(sweep_dst[i] == sweep_want[i],
              "%s [%s] i=%d fg=%08x dst=%08x: got %08x want %08x", what,
              wui_tk_render_isa_name(isa).data, i, fg, sweep_init[i],
              sweep_dst[i], sweep_want[i]);
    }
}

static void exhaustive_pairs(void) {
    enum { PAIRS = 250 };
    for (int p = 0; p < PAIRS; p++) {
        uint32_t fg, bg;
        gen_pair(&fg, &bg);
        bg = with_alpha(bg, p % 4);
        uint32_t bg2 = with_alpha(gen_color(), rnd_below(4));

        for (int mode = 0; mode < 2; mode++) {
            for (int c = 0; c < 256; c++) {
                sweep_init[c] = (mode && (c & 1)) ? bg2 : bg;
                sweep_cov[c] = (uint8_t)c;
                sweep_want[c] = wui_tk_blend_px(fg, sweep_init[c], (uint8_t)c);
            }
            for (int l = 0; l < level_count; l++) {
                memcpy(sweep_dst, sweep_init, sizeof(uint32_t) * 256u);
                wui_tk_render_kernels_for(levels[l])->blend_any(sweep_dst, sweep_cov, 256, fg);
                sweep_check("blend_any pairs", levels[l], 256, fg);
            }
        }

        for (int mode = 0; mode < 4; mode++) {
            for (int c = 0; c < 256; c++) {
                uint8_t r = (uint8_t)c, g = (uint8_t)c, b = (uint8_t)c;
                if (mode == 1) { g = 0u; b = 0u; }
                if (mode == 2) { r = 0u; g = (uint8_t)c; b = (uint8_t)(255 - c); }
                if (mode == 3) { g = (uint8_t)(c + 85); b = (uint8_t)(c + 170); }
                sweep_init[c] = (mode == 3 && (c & 1)) ? bg2 : bg;
                sweep_cov[3 * c] = r;
                sweep_cov[3 * c + 1] = g;
                sweep_cov[3 * c + 2] = b;
                sweep_want[c] = wui_tk_blend_subpx(fg, sweep_init[c], r, g, b);
            }
            for (int l = 0; l < level_count; l++) {
                memcpy(sweep_dst, sweep_init, sizeof(uint32_t) * 256u);
                wui_tk_render_kernels_for(levels[l])->blend_any_subpx(
                    sweep_dst, sweep_cov, 256, fg);
                sweep_check("blend_any_subpx pairs", levels[l], 256, fg);
            }
        }

        enum { RECT_N = 41 };
        for (int a = 0; a < 256; a += 3) {
            for (int mode = 0; mode < 2; mode++) {
                for (int i = 0; i < RECT_N; i++) {
                    sweep_init[i] = (mode && i % 3 == 1) ? bg2 : bg;
                    sweep_want[i] = wui_tk_blend_px(fg, sweep_init[i], (uint8_t)a);
                }
                for (int l = 0; l < level_count; l++) {
                    memcpy(sweep_dst, sweep_init, sizeof(uint32_t) * RECT_N);
                    wui_tk_render_kernels_for(levels[l])->blend_rect(
                        sweep_dst, RECT_N, fg, (uint8_t)a);
                    sweep_check("blend_rect pairs", levels[l], RECT_N, fg);
                }
            }
        }
    }
}

static void check_resolve(void) {
    int best = wui_tk_render_isa_best();

    CHECK(best != WUI_TK_ISA_AUTO, "best level is auto");
    CHECK(wui_tk_render_isa_resolve(WUI_TK_ISA_SCALAR) == WUI_TK_ISA_SCALAR, "scalar");
    CHECK(wui_tk_render_isa_resolve(best) == best, "best resolves to itself");
    CHECK(wui_tk_render_isa_resolve(WUI_TK_ISA_AUTO) == best, "auto resolves to best");

    static const int requests[] = {
        WUI_TK_ISA_SCALAR, WUI_TK_ISA_AVX2, WUI_TK_ISA_AVX512, WUI_TK_ISA_NEON, 99, -1,
    };
    for (size_t i = 0; i < sizeof(requests) / sizeof(requests[0]); i++) {
        int want = requests[i];
        int got = wui_tk_render_isa_resolve(want);
        CHECK(wui_tk_render_isa_resolve(got) == got, "%d resolves to a runnable level", want);
#if defined(WUI_TK_KERNEL_X86)
        if (want == WUI_TK_ISA_AVX2 || want == WUI_TK_ISA_AVX512) {
            CHECK(got == (want <= best ? want : best), "x86 request %s gives %s",
                  wui_tk_render_isa_name(want).data, wui_tk_render_isa_name(got).data);
        }
        CHECK(got <= best, "request %d gives %s above best %s", want,
              wui_tk_render_isa_name(got).data, wui_tk_render_isa_name(best).data);
#elif defined(WUI_TK_KERNEL_NEON)
        CHECK(got == (want == WUI_TK_ISA_SCALAR ? WUI_TK_ISA_SCALAR : WUI_TK_ISA_NEON),
              "aarch64 request %d gives %s", want, wui_tk_render_isa_name(got).data);
#else
        CHECK(got == WUI_TK_ISA_SCALAR, "request %d gives %s", want,
              wui_tk_render_isa_name(got).data);
#endif
    }

    CHECK(!strcmp(wui_tk_render_isa_name(WUI_TK_ISA_SCALAR).data, "scalar"), "name");
    CHECK(!strcmp(wui_tk_render_isa_name(WUI_TK_ISA_AVX2).data, "avx2"), "name");
    CHECK(!strcmp(wui_tk_render_isa_name(WUI_TK_ISA_AVX512).data, "avx512"), "name");
    CHECK(!strcmp(wui_tk_render_isa_name(WUI_TK_ISA_NEON).data, "neon"), "name");
    CHECK(!strcmp(wui_tk_render_isa_name(77).data, "unknown"), "name");
    for (int i = 0; i < level_count; i++) {
        CHECK(wui_tk_render_kernels_for(levels[i])->isa == levels[i], "table for %s",
              wui_tk_render_isa_name(levels[i]).data);
    }
    CHECK(wui_tk_render_kernels_for(WUI_TK_ISA_AUTO)->isa == WUI_TK_ISA_SCALAR, "auto table");
}

int main(void) {
    wui_tk_srgb_ensure_luts();
    find_levels();
    printf("wui-tk-kernels-test: auto=%s best=%s levels:",
           wui_tk_render_isa_name(wui_tk_render_isa_resolve(WUI_TK_ISA_AUTO)).data,
           wui_tk_render_isa_name(wui_tk_render_isa_best()).data);
    for (int i = 0; i < level_count; i++) {
        printf(" %s", wui_tk_render_isa_name(levels[i]).data);
    }
    putchar('\n');

    dst_mem = guarded_new(DST_WORDS * 4u);
    cov_mem = guarded_new(IN_BYTES);
    src_mem = guarded_new(IN_BYTES);

    check_resolve();
    corpus_fill();
    corpus_blit_tile();
    corpus_alpha_lut();
    corpus_subpx_lut();
    corpus_color();
    corpus_blend_any(false);
    corpus_blend_any(true);
    corpus_blend_rect();
    exhaustive_lane_forms();
    exhaustive_pairs();
    puts("PASS: render cpu kernels");
    return 0;
}
