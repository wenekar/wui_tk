/* Pre-blended ARGB cell tile cache using wui_tk/color.h sRGB/linear LUTs. */

#define _GNU_SOURCE
#include "font/internal/glyph.h"

#include <wui_tk/color.h>
#include <wui_tk/str.h>

#include <stdlib.h>

static _Thread_local uint32_t *tile_scratch;
static _Thread_local size_t tile_scratch_cap;

static inline void build_subpx_channel(uint32_t *out, int shift,
                                       uint32_t fg_c, uint32_t bg_c) {
    uint32_t bg_s = bg_c << shift;
    if (fg_c == bg_c) {
        for (int c = 0; c < 256; c++) {
            out[c] = bg_s;
        }
        return;
    }
    out[0] = bg_s;
    for (int c = 1; c < 255; c++) {
        uint8_t a = wui_tk_blend_correct_channel_u8((int32_t)fg_c, (int32_t)bg_c, (uint8_t)c);
        out[c] = (uint32_t)wui_tk_blend_channel_lut((uint8_t)fg_c, (uint8_t)bg_c, a) << shift;
    }
    out[255] = fg_c << shift;
}

static inline void build_subpx_lut(wui_tk_font_tile_lut *lut, uint32_t fg, uint32_t bg) {
    build_subpx_channel(lut->r, 16, (fg >> 16) & 0xFFu, (bg >> 16) & 0xFFu);
    build_subpx_channel(lut->g, 8, (fg >> 8) & 0xFFu, (bg >> 8) & 0xFFu);
    build_subpx_channel(lut->b, 0, fg & 0xFFu, bg & 0xFFu);
}

static inline uint32_t blend_subpx_lut(const wui_tk_font_tile_lut *lut, uint32_t bg,
                                       uint8_t subpx_r, uint8_t subpx_g, uint8_t subpx_b) {
    if (!subpx_r && !subpx_g && !subpx_b) {
        return bg;
    }
    uint32_t bg_a = bg >> 24;
    uint32_t rgb = lut->r[subpx_r] | lut->g[subpx_g] | lut->b[subpx_b];
    if (bg_a == 255u) {
        return 0xFF000000u | rgb;
    }
    uint32_t out_a = wui_tk_blend_out_alpha(
        bg_a, wui_tk_blend_max3(subpx_r, subpx_g, subpx_b));
    return (out_a << 24) | rgb;
}

void wui_tk_glyph_tile_set_colors(wui_tk_font_session *session, uint32_t fg, uint32_t bg) {
    if (!session) {
        return;
    }
    wui_tk_font_mutex_lock(&session->tile.mu);
    uint32_t cur_fg = atomic_load_explicit(&session->tile.tile_fg, memory_order_relaxed);
    uint32_t cur_bg = atomic_load_explicit(&session->tile.tile_bg, memory_order_relaxed);
    if (cur_fg != fg || cur_bg != bg) {
        atomic_store_explicit(&session->tile.tile_fg, fg, memory_order_relaxed);
        atomic_store_explicit(&session->tile.tile_bg, bg, memory_order_relaxed);
        atomic_store_explicit(&session->tile.default_lut_ready, false, memory_order_release);
    }
    wui_tk_font_mutex_unlock(&session->tile.mu);
}

uint32_t wui_tk_glyph_tile_fg(const wui_tk_font_session *session) {
    return session ? atomic_load_explicit(&session->tile.tile_fg, memory_order_relaxed)
                   : 0xFFFFFFFFu;
}

uint32_t wui_tk_glyph_tile_bg(const wui_tk_font_session *session) {
    return session ? atomic_load_explicit(&session->tile.tile_bg, memory_order_relaxed)
                   : 0xFF1E1E2Eu;
}

void wui_tk_build_default_lut(wui_tk_font_session *session) {
    if (!session) {
        return;
    }
    uint32_t fg = wui_tk_glyph_tile_fg(session);
    uint32_t bg = wui_tk_glyph_tile_bg(session);
    if (atomic_load_explicit(&session->tile.default_lut_ready, memory_order_acquire) &&
        atomic_load_explicit(&session->tile.default_lut_fg, memory_order_acquire) == fg &&
        atomic_load_explicit(&session->tile.default_lut_bg, memory_order_acquire) == bg) {
        return;
    }
    wui_tk_font_mutex_lock(&session->tile.mu);
    fg = wui_tk_glyph_tile_fg(session);
    bg = wui_tk_glyph_tile_bg(session);
    if (!atomic_load_explicit(&session->tile.default_lut_ready, memory_order_relaxed) ||
        atomic_load_explicit(&session->tile.default_lut_fg, memory_order_relaxed) != fg ||
        atomic_load_explicit(&session->tile.default_lut_bg, memory_order_relaxed) != bg) {
        wui_tk_srgb_build_luts();
        for (int a = 0; a < 256; a++) {
            session->tile.default_lut[a] = wui_tk_blend_px_u32(fg, bg, (uint8_t)a);
        }
        build_subpx_lut(&session->tile.default_subpx_lut, fg, bg);
        atomic_store_explicit(&session->tile.default_lut_fg, fg, memory_order_release);
        atomic_store_explicit(&session->tile.default_lut_bg, bg, memory_order_release);
        atomic_store_explicit(&session->tile.default_lut_ready, true, memory_order_release);
    }
    wui_tk_font_mutex_unlock(&session->tile.mu);
}

bool wui_tk_glyph_tile_eligible(const wui_tk_font_instance *fi, const wui_tk_glyph *g) {
    return g && !g->has_color && g->x_offset == 0 &&
           g->width == fi->m.cell_w && g->alpha;
}

void wui_tk_fill_tile(const wui_tk_font_instance *fi, uint32_t *px, const wui_tk_glyph *g) {
    const wui_tk_font_session *session = fi->session;
    int cw = fi->m.cell_w;
    int ch = fi->m.cell_h;
    uint32_t bg = wui_tk_glyph_tile_bg(session);
    if (g->has_subpx_ink && g->subpx) {
        for (int y = 0; y < ch; y++) {
            uint32_t *row = px + (size_t)y * (size_t)cw;
            if (g->row_masks && !wui_tk_glyph_row_inked(g, y)) {
                for (int x = 0; x < cw; x++) {
                    row[x] = bg;
                }
                continue;
            }
            const uint8_t *subpx = g->subpx[y];
            for (int x = 0; x < cw; x++) {
                uint8_t sr = subpx[x * 3 + 0];
                uint8_t sg = subpx[x * 3 + 1];
                uint8_t sb = subpx[x * 3 + 2];
                row[x] = blend_subpx_lut(&session->tile.default_subpx_lut, bg, sr, sg, sb);
            }
        }
    } else {
        for (int y = 0; y < ch; y++) {
            uint32_t *row = px + (size_t)y * (size_t)cw;
            if (g->row_masks && !wui_tk_glyph_row_inked(g, y)) {
                for (int x = 0; x < cw; x++) {
                    row[x] = bg;
                }
                continue;
            }
            const uint8_t *alpha = g->alpha[y];
            for (int x = 0; x < cw; x++) {
                row[x] = session->tile.default_lut[alpha[x]];
            }
        }
    }
}

bool wui_tk_fill_run_tiles(const wui_tk_font_instance *fi, uint32_t *tiles,
                           const wui_tk_glyph *cells, int count) {
    if (!fi || !fi->session) {
        return false;
    }
    for (int i = 0; i < count; i++) {
        if (!wui_tk_glyph_tile_eligible(fi, &cells[i])) {
            return false;
        }
    }
    wui_tk_build_default_lut(fi->session);
    for (int i = 0; i < count; i++) {
        wui_tk_fill_tile(fi, tiles + (size_t)i * wui_tk_tile_pixels(fi), &cells[i]);
    }
    return true;
}

static const wui_tk_glyph *glyph_tile_prepare(wui_tk_font_instance *fi, uint32_t cp,
                                              uint16_t flags, size_t *out_count) {
    const wui_tk_glyph *g = wui_tk_glyph_cache_fetch(fi, cp, flags);
    if (!wui_tk_glyph_tile_eligible(fi, g)) {
        return NULL;
    }
    wui_tk_build_default_lut(fi->session);
    *out_count = wui_tk_tile_pixels(fi);
    return g;
}

static void *tile_slot_produce(uint32_t cp, uint16_t flags, void *old, void *ctx) {
    wui_tk_font_instance *fi = (wui_tk_font_instance *)ctx;
    size_t count = 0u;
    const wui_tk_glyph *g = glyph_tile_prepare(fi, cp, flags, &count);
    if (!g) {
        return NULL;
    }
    uint32_t *pixels = old
        ? (uint32_t *)old
        : (uint32_t *)wui_tk_buf_new(fi->session, WUI_TK_BK_PIX, (uint32_t)count,
                                     count * sizeof(*pixels));
    if (pixels) {
        wui_tk_fill_tile(fi, pixels, g);
    }
    return pixels;
}

static void *tile_slot_slow(uint32_t cp, uint16_t flags, void *ctx) {
    wui_tk_font_instance *fi = (wui_tk_font_instance *)ctx;
    size_t count = 0u;
    const wui_tk_glyph *g = glyph_tile_prepare(fi, cp, flags, &count);
    if (!g) {
        return NULL;
    }
    if (count > tile_scratch_cap) {
        uint32_t *p = (uint32_t *)realloc(tile_scratch, count * sizeof(*p));
        if (!p) {
            return NULL;
        }
        tile_scratch = p;
        tile_scratch_cap = count;
        wui_tk_glyph_cache_tls_register();
    }
    wui_tk_fill_tile(fi, tile_scratch, g);
    return tile_scratch;
}

const uint32_t *wui_tk_glyph_cache_fetch_tile(wui_tk_font_instance *fi, uint32_t cp,
                                              uint16_t style) {
    if (!fi || !fi->session) {
        return NULL;
    }
    style = wui_tk_instance_style(fi, style);
    if (WUI_TK_EXPECT(cp > WUI_TK_GLYPH_KEY_CP_MAX, 0)) {
        return NULL;
    }

    wui_tk_cache_slot *tiles = wui_tk_slot_cache_ensure(&fi->tiles, WUI_TK_TILE_CACHE_SIZE);
    if (!tiles) {
        return (const uint32_t *)tile_slot_slow(cp, style, fi);
    }

    uint32_t key = wui_tk_glyph_key(cp, style);
    uint32_t idx = (cp < WUI_TK_TILE_CACHE_SIZE && !style)
        ? cp
        : (key * WUI_TK_KNUTH_HASH_MULT) >> (32u - WUI_TK_TILE_CACHE_BITS);
    void *p = wui_tk_cache_slot_lookup(&tiles[idx], key);
    if (WUI_TK_EXPECT(p != NULL, 1)) {
        return (const uint32_t *)p;
    }

    const wui_tk_slot_fill_ops ops = { tile_slot_produce, tile_slot_slow, fi };
    return (const uint32_t *)wui_tk_cache_slot_fill(fi->session, &tiles[idx], key, cp, style, &ops);
}

void wui_tk_tile_worker_cleanup(void) {
    free(tile_scratch);
    tile_scratch = NULL;
    tile_scratch_cap = 0u;
}
