/* FreeType + HarfBuzz run shaping, per-slot raster cache, and cell fitting. */

#define _GNU_SOURCE
#include "font/internal/freetype.h"
#include "font/internal/ft_bitmap.h"
#include "font/internal/shaping.h"

#include FT_SYNTHESIS_H

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define RASTER_CACHE_INIT 256u

static unsigned raster_hash(int slot, uint32_t gid, unsigned style, unsigned cap) {
    uint64_t h = (uint64_t)gid * UINT64_C(0x9e3779b97f4a7c15);
    h ^= (uint64_t)(slot + 1) * UINT64_C(0xbf58476d1ce4e5b9);
    h ^= (uint64_t)(style + 1) * UINT64_C(0x94d049bb133111eb);
    h ^= h >> 29;
    return (unsigned)h & (cap - 1u);
}

static bool raster_cache_rehash(wui_tk_ft_tls_slot *ts, unsigned new_cap) {
    struct wui_tk_ft_raster_entry *next =
        (struct wui_tk_ft_raster_entry *)calloc(new_cap, sizeof(*next));
    if (!next) {
        return false;
    }
    unsigned mask = new_cap - 1u;
    unsigned live = 0u;
    for (unsigned i = 0u; i < ts->raster_cap; i++) {
        struct wui_tk_ft_raster_entry *src = &ts->raster_cache[i];
        if (!src->valid) {
            if (src->glyph) {
                FT_Done_Glyph((FT_Glyph)src->glyph);
            }
            continue;
        }
        unsigned key = (unsigned)src->style ^ ((unsigned)src->px << 5) ^
                       ((unsigned)src->phase << 24);
        unsigned idx = raster_hash(src->slot, src->gid, key, new_cap);
        while (next[idx].valid) {
            idx = (idx + 1u) & mask;
        }
        next[idx] = *src;
        live++;
    }
    free(ts->raster_cache);
    ts->raster_cache = next;
    ts->raster_cap = new_cap;
    ts->raster_count = live;
    return true;
}

static bool raster_cache_ensure(wui_tk_ft_tls_slot *ts, unsigned extra) {
    if (!ts->raster_cache) {
        unsigned cap = RASTER_CACHE_INIT;
        while ((uint64_t)extra * 10u > (uint64_t)cap * 7u && cap <= UINT_MAX / 2u) {
            cap *= 2u;
        }
        ts->raster_cache = (struct wui_tk_ft_raster_entry *)calloc(cap, sizeof(*ts->raster_cache));
        if (!ts->raster_cache) {
            return false;
        }
        ts->raster_cap = cap;
        ts->raster_count = 0u;
        return true;
    }
    unsigned new_cap = ts->raster_cap;
    while ((uint64_t)(ts->raster_count + extra) * 10u > (uint64_t)new_cap * 7u &&
           new_cap <= UINT_MAX / 2u) {
        new_cap *= 2u;
    }
    if (new_cap == ts->raster_cap) {
        return true;
    }
    return raster_cache_rehash(ts, new_cap);
}

void wui_tk_ft_raster_cache_clear(wui_tk_ft_tls_slot *ts) {
    if (!ts || !ts->raster_cache) {
        return;
    }
    for (unsigned i = 0u; i < ts->raster_cap; i++) {
        if (ts->raster_cache[i].glyph) {
            FT_Done_Glyph((FT_Glyph)ts->raster_cache[i].glyph);
        }
        ts->raster_cache[i].valid = false;
        ts->raster_cache[i].glyph = NULL;
    }
    ts->raster_count = 0u;
}

void wui_tk_ft_shape_slot_reset(wui_tk_ft_tls_slot *ts) {
    if (!ts) {
        return;
    }
    if (ts->shape_buffer) {
        hb_buffer_destroy(ts->shape_buffer);
        ts->shape_buffer = NULL;
    }
    wui_tk_ft_raster_cache_clear(ts);
    free(ts->raster_cache);
    ts->raster_cache = NULL;
    ts->raster_cap = 0u;
    ts->raster_count = 0u;
}

enum { RASTER_OBLIQUE = 4, RASTER_EMBOLDEN = 8, RASTER_NO_SUBPX = 16 };
_Static_assert(((unsigned)WUI_TK_FONT_STYLE_VARIANT_MASK &
                (RASTER_OBLIQUE | RASTER_EMBOLDEN | RASTER_NO_SUBPX)) == 0,
               "the synthesis bits sit above the variant bits");

static const struct wui_tk_ft_raster_entry *raster_fetch(const wui_tk_font_session *session,
                                                         wui_tk_ft_tls_slot *ts, int slot,
                                                         wui_tk_font_variant variant,
                                                         uint32_t gid, bool oblique,
                                                         bool embolden, bool no_subpx,
                                                         uint8_t phase) {
    if (!ts || slot < 0 || slot >= ts->num_faces ||
        (unsigned)variant >= WUI_TK_FONT_VARIANT_COUNT || !gid) {
        return NULL;
    }
    if (!ts->raster_cache && !raster_cache_ensure(ts, 1u)) {
        return NULL;
    }
    FT_Face face = ts->faces[slot].styles[variant];
    if (!face) {
        return NULL;
    }

    unsigned bits = (unsigned)variant | (oblique ? RASTER_OBLIQUE : 0u) |
                    (embolden ? RASTER_EMBOLDEN : 0u) |
                    (no_subpx ? RASTER_NO_SUBPX : 0u);
    unsigned px = (unsigned)ts->faces[slot].applied_px;
    unsigned mask = ts->raster_cap - 1u;
    unsigned key = bits ^ (px << 5) ^ ((unsigned)phase << 24);
    unsigned idx = raster_hash(slot, gid, key, ts->raster_cap);
    uint8_t hint_key = wui_tk_raster_hint_key(session);
    struct wui_tk_ft_raster_entry *e = &ts->raster_cache[idx];
    for (unsigned p = 0u; p < ts->raster_cap; p++) {
        if (e->valid && e->slot == (uint16_t)slot &&
            e->slot_reuse == ts->faces[slot].slot_reuse &&
            e->gid == gid && e->style == (uint8_t)bits && e->px == (uint16_t)px &&
            e->phase == phase && e->hinting == hint_key) {
            e->fit_pass = ts->fit_pass;
            return e;
        }
        if (!e->valid || e->fit_pass != ts->fit_pass) {
            break;
        }
        idx = (idx + 1u) & mask;
        e = &ts->raster_cache[idx];
    }
    if (e->valid && e->fit_pass == ts->fit_pass) {
        return NULL;
    }

    FT_Int32 load_flags = (FT_Int32)wui_tk_font_ft_load_flags(session);
    FT_Render_Mode render_mode = ft_render_mode(session->hinting.current_aa);
    /* Powerline joins need flush cell edges on either LCD axis. */
    if (no_subpx && ft_lcd_mode(session->hinting.current_aa)) {
        if (FT_LOAD_TARGET_MODE(load_flags) == render_mode) {
            load_flags &= ~FT_LOAD_TARGET_(15);
        }
        render_mode = FT_RENDER_MODE_NORMAL;
    }

    const uint8_t *curve = no_subpx ? NULL :
        wui_tk_ft_noto_curve(face, session->applied_hinting, render_mode);
    FT_Pos phase_x = (FT_Pos)phase * 16;
    FT_Vector delta = { .x = curve ? 0 : phase_x, .y = 0 };
    FT_Set_Transform(face, NULL, &delta);

    if (oblique || embolden || curve) {
        if (curve) load_flags = FT_LOAD_TARGET_LIGHT;
        if (FT_Load_Glyph(face, gid, load_flags | FT_LOAD_NO_BITMAP) != 0) {
            return NULL;
        }
        if (face->glyph->format == FT_GLYPH_FORMAT_OUTLINE) {
            if (oblique) FT_GlyphSlot_Oblique(face->glyph);
            if (embolden) FT_GlyphSlot_Embolden(face->glyph);
            float advance = oblique ? 0.0f : (float)face->glyph->linearHoriAdvance / 65536.0f;
            if (wui_tk_ft_render_outline(face->glyph, render_mode, curve ? phase_x : 0,
                                         advance, curve)) return NULL;
        } else if (FT_Render_Glyph(face->glyph, render_mode) != 0) {
            return NULL;
        }
    } else {
        bool match = (FT_LOAD_TARGET_MODE(load_flags) == render_mode);
        if (match) {
            if (FT_Load_Glyph(face, gid, load_flags | FT_LOAD_RENDER | FT_LOAD_COLOR) != 0 &&
                (FT_Load_Glyph(face, gid, load_flags | FT_LOAD_COLOR) != 0 ||
                 FT_Render_Glyph(face->glyph, render_mode) != 0)) {
                return NULL;
            }
        } else {
            if (FT_Load_Glyph(face, gid, load_flags | FT_LOAD_COLOR) != 0 ||
                FT_Render_Glyph(face->glyph, render_mode) != 0) {
                return NULL;
            }
        }
    }

    FT_Glyph owned = NULL;
    if (FT_Get_Glyph(face->glyph, &owned) != 0 || !owned) {
        return NULL;
    }
    if (owned->format != FT_GLYPH_FORMAT_BITMAP &&
        FT_Glyph_To_Bitmap(&owned, render_mode, NULL, true) != 0) {
        FT_Done_Glyph(owned);
        return NULL;
    }
    if (!owned || owned->format != FT_GLYPH_FORMAT_BITMAP) {
        if (owned) FT_Done_Glyph(owned);
        return NULL;
    }

    if (!e->valid) {
        ts->raster_count++;
    }
    if (e->glyph) {
        FT_Done_Glyph((FT_Glyph)e->glyph);
    }
    e->glyph = (FT_BitmapGlyph)owned;
    e->advance_px = wui_tk_ft_px_round(face->glyph->advance.x);
    e->px = (uint16_t)px;
    e->slot = (uint16_t)slot;
    e->slot_reuse = ts->faces[slot].slot_reuse;
    e->gid = gid;
    e->style = (uint8_t)bits;
    e->phase = phase;
    e->hinting = hint_key;
    e->fit_pass = ts->fit_pass;
    e->valid = true;
    return e;
}

wui_tk_font_shape_result wui_tk_ft_shape(wui_tk_font_session *session,
                                         struct wui_tk_ft_session *ft,
                                         wui_tk_ft_tls_slot *ts, int slot,
                                         const uint32_t *cps, int len,
                                         uint16_t flags, uint32_t script,
                                         wui_tk_ft_shaped_run *out) {
    if (!ts || !out || !cps || len < 1 || len > WUI_TK_FONT_RUN_MAX) {
        return WUI_TK_FONT_SHAPE_UNAVAILABLE;
    }
    if (slot < 0 || slot >= ts->num_faces) {
        return WUI_TK_FONT_SHAPE_UNAVAILABLE;
    }
    wui_tk_ft_ensure_primary_face(ts, slot);
    if (!ts->faces[slot].styles[0]) {
        return WUI_TK_FONT_SHAPE_UNAVAILABLE;
    }
    ts->faces[slot].last_used = ++ts->face_stamp;

    bool italic = (flags & WUI_TK_FONT_STYLE_ITALIC) != 0u;
    bool emoji = ts->faces[slot].is_emoji;
    bool bold = (flags & WUI_TK_FONT_STYLE_BOLD) != 0u && !emoji;

    wui_tk_font_variant variant = WUI_TK_FONT_VARIANT_REGULAR;
    wui_tk_font_variant want = emoji ? WUI_TK_FONT_VARIANT_REGULAR : wui_tk_font_variant_of(flags);
    if (want) {
        variant = wui_tk_ft_pick_face_style(session, ft, ts, slot, cps, len, want);
    }
    bool oblique = italic && !emoji && !(variant & WUI_TK_FONT_VARIANT_ITALIC);
    bool embolden = bold && !(variant & WUI_TK_FONT_VARIANT_BOLD);
    FT_Face ft_face = ts->faces[slot].styles[variant];

    hb_font_t *hb = wui_tk_ft_face_hb_font(session, ft, ts, slot, variant);
    if (!hb) {
        return WUI_TK_FONT_SHAPE_UNAVAILABLE;
    }

    if (!ts->shape_buffer) {
        ts->shape_buffer = hb_buffer_create();
        if (!ts->shape_buffer) {
            return WUI_TK_FONT_SHAPE_UNAVAILABLE;
        }
    }
    hb_buffer_t *buf = ts->shape_buffer;
    hb_buffer_clear_contents(buf);
    hb_buffer_add_codepoints(buf, cps, len, 0u, len);
    if (script) {
        hb_buffer_set_script(buf, (hb_script_t)script);
        hb_buffer_set_direction(buf, hb_script_get_horizontal_direction((hb_script_t)script));
    }
    hb_buffer_guess_segment_properties(buf);
    wui_tk_cell_shape_text(hb, buf, cps, len);

    unsigned count = 0u;
    const hb_glyph_info_t *info = hb_buffer_get_glyph_infos(buf, &count);
    const hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(buf, &count);

    bool ok = count > 0u && count <= WUI_TK_FONT_RUN_MAX;
    for (unsigned k = 0u; ok && k < count; k++) {
        if (!info[k].codepoint) {
            ok = false;
        }
    }

    if (!ok) {
        return WUI_TK_FONT_SHAPE_UNAVAILABLE;
    }

    bool substituted = (count != (unsigned)len);
    if (!substituted) {
        const uint32_t *ascii_gid = NULL;
        for (unsigned k = 0u; k < count; k++) {
            uint32_t cp = cps[k];
            uint32_t gid;
            if (WUI_TK_EXPECT(cp < 128u, 1)) {
                if (WUI_TK_EXPECT(!ascii_gid, 0)) {
                    ascii_gid = wui_tk_ft_ascii_gids(ts, slot, variant, ft_face);
                }
                gid = ascii_gid[cp];
            } else {
                gid = (uint32_t)FT_Get_Char_Index(ft_face, cp);
            }
            if (info[k].codepoint != gid) {
                substituted = true;
                break;
            }
        }
    }

    out->slot = slot;
    out->variant = (uint8_t)variant;
    out->oblique = oblique;
    out->embolden = embolden;
    out->count = (int)count;
    for (unsigned k = 0u; k < count; k++) {
        uint32_t cluster = info[k].cluster;
        uint32_t cp = cluster < (unsigned)len ? cps[cluster] : 0u;
        out->glyphs[k].gid = info[k].codepoint;
        out->glyphs[k].cluster = (uint16_t)cluster;
        out->glyphs[k].no_subpx =
            (wui_tk_ft_cell_aligned && cp >= 0xE0B0u && cp <= 0xE0D7u) ? 1u : 0u;
        out->glyphs[k].x_off = pos[k].x_offset;
        out->glyphs[k].y_off = pos[k].y_offset;
        out->glyphs[k].x_adv = pos[k].x_advance;
        out->glyphs[k].y_adv = pos[k].y_advance;
    }

    return substituted ? WUI_TK_FONT_SHAPE_SHAPED : WUI_TK_FONT_SHAPE_NO_SUBST;
}

static void ink_add_box(wui_tk_font_box *ink, const struct wui_tk_ft_raster_entry **ras,
                        const struct wui_tk_ft_raster_entry *e, wui_tk_font_box b,
                        int *left, int *top, int *right, int *bottom,
                        int *drawn) {
    if (!*drawn) {
        *left = b.x;
        *top = b.y;
        *right = b.x + b.w;
        *bottom = b.y + b.h;
    } else {
        if (b.x < *left) *left = b.x;
        if (b.y < *top) *top = b.y;
        if (b.x + b.w > *right) *right = b.x + b.w;
        if (b.y + b.h > *bottom) *bottom = b.y + b.h;
    }
    ras[*drawn] = e;
    ink[*drawn] = b;
    (*drawn)++;
}

static wui_tk_font_box scale_box(const wui_tk_font_box *b, wui_tk_font_box box,
                                 int left, int top, int run_w, int run_h) {
    wui_tk_font_box dst = {
        (int)((int64_t)box.x + ((int64_t)b->x - left) * (int64_t)box.w / run_w),
        (int)((int64_t)box.y + ((int64_t)b->y - top) * (int64_t)box.h / run_h),
        (int)((int64_t)b->w * (int64_t)box.w / run_w),
        (int)((int64_t)b->h * (int64_t)box.h / run_h)
    };
    if (dst.w < 1) dst.w = 1;
    if (dst.h < 1) dst.h = 1;
    return dst;
}

struct run_ink {
    const struct wui_tk_ft_raster_entry *ras[WUI_TK_FONT_RUN_MAX];
    wui_tk_font_box boxes[WUI_TK_FONT_RUN_MAX];
    int left, top, right, bottom, drawn;
    int advance;
    bool color, bgr;
};

static int clamp_ink_coord(int64_t v) {
    if (v < -(INT64_C(1) << 24)) return -(1 << 24);
    if (v > (INT64_C(1) << 24)) return 1 << 24;
    return (int)v;
}

static bool collect_run_ink(const wui_tk_font_session *session, wui_tk_ft_tls_slot *ts,
                            const wui_tk_ft_shaped_run *run, bool by_cluster,
                            uint8_t phase, struct run_ink *out) {
    int64_t pen_x = 0, pen_y = 0, advance = 0;
    if (!raster_cache_ensure(ts, (unsigned)run->count)) {
        return false;
    }
    out->bgr = ft_lcd_bgr(session->hinting.current_aa);
    ts->fit_pass++;
    for (int i = 0; i < run->count; i++) {
        const wui_tk_ft_shaped_glyph *sg = &run->glyphs[i];
        const struct wui_tk_ft_raster_entry *e = raster_fetch(
            session, ts, run->slot, (wui_tk_font_variant)run->variant,
            sg->gid, run->oblique, run->embolden, sg->no_subpx != 0u, phase);
        if (!e || !wui_tk_ft_supported_pixel_mode(&e->glyph->bitmap)) {
            return false;
        }
        const FT_Bitmap *bm = &e->glyph->bitmap;
        if (bm->pixel_mode == FT_PIXEL_MODE_BGRA) {
            if (by_cluster) {
                return false;
            }
            out->color = true;
        }
        int64_t dx, dy;
        if (by_cluster) {
            dx = (int64_t)sg->cluster * wui_tk_font_thread_metrics.cell_w + (sg->x_off >> 6);
            dy = -((pen_y + sg->y_off) >> 6);
            pen_y += sg->y_adv;
        } else {
            advance += e->advance_px;
            dx = (pen_x + sg->x_off) >> 6;
            dy = -((pen_y + sg->y_off) >> 6);
            pen_x += sg->x_adv;
            pen_y += sg->y_adv;
        }
        int bw = wui_tk_ft_bitmap_width(bm), bh = wui_tk_ft_bitmap_height(bm);
        out->advance = clamp_ink_coord(advance);
        if (bw <= 0 || bh <= 0) {
            continue;
        }
        wui_tk_font_box b = {
            clamp_ink_coord(dx + e->glyph->left),
            clamp_ink_coord(dy - e->glyph->top),
            clamp_ink_coord(bw),
            clamp_ink_coord(bh)
        };
        ink_add_box(out->boxes, out->ras, e, b, &out->left, &out->top,
                    &out->right, &out->bottom, &out->drawn);
    }
    return true;
}

static bool draw_run_ink(wui_tk_glyph *g, const struct run_ink *ri,
                         wui_tk_font_box box, int run_w, int run_h,
                         const wui_tk_font_box *inked) {
    if (!wui_tk_ft_prepare_canvas(g, &box, inked)) {
        return false;
    }
    g->has_color = ri->color ? 1u : 0u;
    if (ri->color && !g->color && !wui_tk_glyph_color_plane(g)) {
        return false;
    }

    for (int i = 0; i < ri->drawn; i++) {
        wui_tk_font_box dst = scale_box(&ri->boxes[i], box, ri->left, ri->top,
                                        run_w, run_h);
        wui_tk_ft_blit_bitmap(g, &ri->ras[i]->glyph->bitmap, &dst, ri->bgr);
    }
    return true;
}

bool wui_tk_ft_fit_single(const wui_tk_font_session *session, wui_tk_ft_tls_slot *ts,
                          const wui_tk_ft_shaped_run *run, uint8_t phase, wui_tk_glyph *g) {
    if (!ts || !run || !g || run->count < 1 || run->count > WUI_TK_FONT_RUN_MAX) {
        return false;
    }
    if (run->slot < 0 || run->slot >= ts->num_faces) {
        return false;
    }

    struct run_ink ri = {0};
    if (!collect_run_ink(session, ts, run, false, phase, &ri)) {
        return false;
    }
    if (ri.color && ri.drawn > 1) {
        return false;
    }
    if (!ri.drawn) {
        return true;
    }

    int run_w = ri.right - ri.left, run_h = ri.bottom - ri.top;
    if (run_w <= 0 || run_h <= 0) {
        return false;
    }
    int cols = (int)g->width;
    wui_tk_font_box box = wui_tk_ft_place_ink(
        ri.left, -ri.top, run_w, run_h, ri.advance, cols,
        ri.color ? wui_tk_font_thread_metrics.ink_rows
                 : wui_tk_font_thread_metrics.cell_h,
        ri.color);
    if (!draw_run_ink(g, &ri, box, run_w, run_h, NULL)) {
        return false;
    }
    g->y_offset = (int16_t)box.y;
    g->advance = (int16_t)ri.advance;

    wui_tk_font_box inked;
    if (!wui_tk_ft_blank_overhang(g, cols, &inked)) {
        return true;
    }
    if (!wui_tk_glyph_reset(g, (unsigned)cols, (unsigned)wui_tk_font_thread_metrics.cell_h) ||
        !draw_run_ink(g, &ri, box, run_w, run_h, &inked)) {
        return false;
    }
    g->y_offset = (int16_t)box.y;
    g->advance = (int16_t)ri.advance;
    return true;
}

bool wui_tk_ft_fit_cells(const wui_tk_font_session *session, wui_tk_ft_tls_slot *ts,
                         const wui_tk_ft_shaped_run *run, int n_cells, wui_tk_glyph *cells) {
    if (!ts || !run || !cells || n_cells < 1 || n_cells > WUI_TK_FONT_RUN_MAX ||
        run->count < 1 || run->count > WUI_TK_FONT_RUN_MAX) {
        return false;
    }
    if (run->slot < 0 || run->slot >= ts->num_faces) {
        return false;
    }

    struct run_ink ri = {0};
    if (!collect_run_ink(session, ts, run, true, 0u, &ri)) {
        return false;
    }
    if (!ri.drawn) {
        return false;
    }

    const int cw = wui_tk_font_thread_metrics.cell_w;
    const int ch = wui_tk_font_thread_metrics.cell_h;
    for (int i = 0; i < n_cells; i++) {
        if (!wui_tk_glyph_reset(&cells[i], (unsigned)cw, (unsigned)ch)) {
            return false;
        }
        cells[i].advance = (int16_t)cw;
    }

    int run_w = ri.right - ri.left, run_h = ri.bottom - ri.top;
    if (run_w <= 0 || run_h <= 0) {
        return false;
    }
    wui_tk_font_box fitted = wui_tk_ft_place_ink(ri.left, -ri.top, run_w, run_h,
                                                 ri.advance, n_cells * cw, ch, false);
    uint8_t covered[WUI_TK_FONT_RUN_MAX];
    memset(covered, 0, sizeof(covered[0]) * (size_t)n_cells);
    for (int i = 0; i < ri.drawn; i++) {
        wui_tk_font_box dst = scale_box(&ri.boxes[i], fitted, ri.left, ri.top,
                                        run_w, run_h);
        if (dst.x < 0) {
            dst.x = 0;
        }
        int first = dst.x / cw;
        int last = (dst.x + dst.w - 1) / cw;
        if (first < 0) first = 0;
        if (last >= n_cells) last = n_cells - 1;
        for (int cell = first; cell <= last; cell++) {
            wui_tk_font_box slice = dst;
            slice.x -= cell * cw;
            wui_tk_ft_blit_bitmap(&cells[cell], &ri.ras[i]->glyph->bitmap, &slice, ri.bgr);
            covered[cell] = 1u;
        }
    }
    for (int i = 0; i < n_cells; i++) {
        if (!covered[i]) {
            continue;
        }
        int rows = wui_tk_glyph_rows(&cells[i]);
        for (int y = 0; y < rows; y++) {
            if (wui_tk_glyph_row_inked(&cells[i], y)) {
                break;
            }
            if (y == rows - 1) {
                return false;
            }
        }
    }
    return true;
}
