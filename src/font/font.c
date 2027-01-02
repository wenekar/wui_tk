/* Font system lifecycle, HarfBuzz proportional shaping, fallback chains, and 5x7 fallback. */

#if !defined(_WIN32) && !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#  define _POSIX_C_SOURCE 200809L
#endif

#include "font/font5x7.h"
#include "font/internal.h"
#include "font/internal/session.h"

#ifndef _WIN32
#  include <errno.h>
#  include <fcntl.h>
#  include <sys/mman.h>
#  include <sys/stat.h>
#  include <unistd.h>
#endif

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WUI_TK_FONT_MAX_FILE_BYTES ((size_t)(256u * 1024u * 1024u))

static float clamp_dpr(float dpr) {
    if (!(dpr > 0.0f)) {
        return 1.0f;
    }
    if (dpr < 0.5f) {
        return 0.5f;
    }
    if (dpr > 8.0f) {
        return 8.0f;
    }
    return dpr;
}

static bool codepoint_is_excluded(const wui_tk_font_source *src, uint32_t cp) {
    if (!src || !src->exclude_ranges || src->exclude_range_count == 0u) {
        return false;
    }
    for (uint32_t i = 0u; i < src->exclude_range_count; i++) {
        if (cp >= src->exclude_ranges[i].first && cp <= src->exclude_ranges[i].last) {
            return true;
        }
    }
    return false;
}

static wui_tk_font_dyn_chain *font_dyn_at(wui_tk_font_system *sys, uint32_t chain) {
    if (!sys || !sys->dyn_chains || chain < WUI_TK_FONT_ROLE_COUNT ||
        chain >= WUI_TK_FONT_CHAIN_COUNT) {
        return NULL;
    }
    wui_tk_font_dyn_chain *d = &sys->dyn_chains[chain - WUI_TK_FONT_ROLE_COUNT];
    return d->live ? d : NULL;
}

static const wui_tk_font_dyn_chain *font_dyn_at_const(const wui_tk_font_system *sys,
                                                      uint32_t chain) {
    if (!sys || !sys->dyn_chains || chain < WUI_TK_FONT_ROLE_COUNT ||
        chain >= WUI_TK_FONT_CHAIN_COUNT) {
        return NULL;
    }
    const wui_tk_font_dyn_chain *d = &sys->dyn_chains[chain - WUI_TK_FONT_ROLE_COUNT];
    return d->live ? d : NULL;
}

static wui_tk_role_chain *font_chain_at(wui_tk_font_system *sys, uint32_t chain) {
    if (!sys) {
        return NULL;
    }
    if (chain < WUI_TK_FONT_ROLE_COUNT) {
        return &sys->roles[chain];
    }
    wui_tk_font_dyn_chain *d = font_dyn_at(sys, chain);
    return d ? &d->chain : NULL;
}

static const wui_tk_role_chain *font_chain_at_const(const wui_tk_font_system *sys,
                                                    uint32_t chain) {
    if (!sys) {
        return NULL;
    }
    if (chain < WUI_TK_FONT_ROLE_COUNT) {
        return &sys->roles[chain];
    }
    const wui_tk_font_dyn_chain *d = font_dyn_at_const(sys, chain);
    return d ? &d->chain : NULL;
}

static uint32_t role_primary_source(const wui_tk_font_system *sys, uint32_t role) {
    if (!sys || role >= WUI_TK_FONT_ROLE_COUNT) {
        return 0u;
    }
    const wui_tk_role_chain *chain = &sys->roles[role];
    if (chain->source_count > 0u) {
        return chain->source_indices[0];
    }
    if (role == WUI_TK_FONT_BOLD && sys->roles[WUI_TK_FONT_REGULAR].source_count > 0u) {
        return sys->roles[WUI_TK_FONT_REGULAR].source_indices[0];
    }
    if (role == WUI_TK_FONT_MONO_BOLD) {
        if (sys->roles[WUI_TK_FONT_MONO].source_count > 0u) {
            return sys->roles[WUI_TK_FONT_MONO].source_indices[0];
        }
        if (sys->roles[WUI_TK_FONT_REGULAR].source_count > 0u) {
            return sys->roles[WUI_TK_FONT_REGULAR].source_indices[0];
        }
    }
    if (role == WUI_TK_FONT_MONO && sys->roles[WUI_TK_FONT_REGULAR].source_count > 0u) {
        return sys->roles[WUI_TK_FONT_REGULAR].source_indices[0];
    }
    return 0u;
}

/* A family chain measures with its first resolved family face and, when no listed family
 * resolved, with the primary face of its fallback role. */
static uint32_t chain_primary_source(const wui_tk_font_system *sys, uint32_t chain) {
    if (chain < WUI_TK_FONT_ROLE_COUNT) {
        return role_primary_source(sys, chain);
    }
    const wui_tk_font_dyn_chain *d = font_dyn_at_const(sys, chain);
    if (!d) {
        return 0u;
    }
    if (d->chain.source_count > 0u) {
        return d->chain.source_indices[0];
    }
    return role_primary_source(sys, d->fallback_role);
}

/* Role faces that serve a family chain keep the size relation of their own role, so a merged
 * icon face scales against the role's primary face rather than against the family face. */
static uint32_t chain_scale_role(const wui_tk_font_system *sys, uint32_t chain,
                                 const wui_tk_font_source *src) {
    if (chain < WUI_TK_FONT_ROLE_COUNT) {
        return chain;
    }
    const wui_tk_font_dyn_chain *d = font_dyn_at_const(sys, chain);
    if (!d) {
        return (uint32_t)WUI_TK_FONT_REGULAR;
    }
    return (src && src->is_dynamic) ? chain : d->fallback_role;
}

static bool chain_has_explicit_faces(const wui_tk_font_system *sys, uint32_t chain) {
    if (chain < WUI_TK_FONT_ROLE_COUNT) {
        return sys->roles[chain].source_count > 0u;
    }
    const wui_tk_font_dyn_chain *d = font_dyn_at_const(sys, chain);
    return d && (d->chain.source_count > 0u || sys->roles[d->fallback_role].source_count > 0u);
}

/* Returns the synthetic style bits (WUI_TK_GRID_BOLD, WUI_TK_GRID_ITALIC) that a family chain
 * applies to glyphs of source_idx: an oblique slant for an italic request on an upright face,
 * and emboldening for a bold request on a family face lighter than 600. Role chains, the 5x7
 * font, and line-centered icon glyphs never synthesize. */
static uint32_t chain_synth_bits(const wui_tk_font_system *sys, uint32_t chain,
                                 uint32_t source_idx, bool center_on_line) {
    if (chain < WUI_TK_FONT_ROLE_COUNT || source_idx == 0u || center_on_line ||
        source_idx > sys->source_count) {
        return 0u;
    }
    const wui_tk_font_dyn_chain *d = font_dyn_at_const(sys, chain);
    const wui_tk_font_source *src = &sys->sources[source_idx - 1u];
    if (!d || !src->live) {
        return 0u;
    }
    uint32_t bits = 0u;
    if (d->italic && !src->is_italic) {
        bits |= (uint32_t)WUI_TK_GRID_ITALIC;
    }
    if (src->is_dynamic && d->weight >= 600u && src->weight < 600u) {
        bits |= (uint32_t)WUI_TK_GRID_BOLD;
    }
    return bits;
}

static float snap_device_px(float v, float dpr) {
    float eff_dpr = clamp_dpr(dpr);
    return rintf(v * eff_dpr) / eff_dpr;
}

float wui_tk_font_unit_scale(const wui_tk_font_system *sys, uint32_t role,
                             const wui_tk_font_source *src, float scaled_size_px) {
    if (!src || !src->live) {
        return 0.0f;
    }
    float size = scaled_size_px > 0.0f ? scaled_size_px : WUI_TK_FONT_DEFAULT_SIZE_PX;
    uint32_t primary_idx = chain_primary_source(sys, chain_scale_role(sys, role, src));
    if (primary_idx > 0u && primary_idx <= sys->source_count) {
        const wui_tk_font_source *primary = &sys->sources[primary_idx - 1u];
        if ((src->flags & WUI_TK_FONT_SOURCE_MERGE) != 0u &&
            src->base_size_px > 0.0f && primary->base_size_px > 0.0f) {
            size *= src->base_size_px / primary->base_size_px;
        }
    }
    return src->units_per_em > 0 ? (size / (float)src->units_per_em) : 0.0f;
}

static inline float clamp_size_px(float size_px) {
    if (!isfinite(size_px) || !(size_px > 0.0f)) {
        return WUI_TK_FONT_DEFAULT_SIZE_PX;
    }
    return size_px > 4096.0f ? 4096.0f : size_px;
}

void wui_tk_font5x7_metrics(float size_px, float dpr, wui_tk_font_metrics *out_metrics) {
    if (!out_metrics) {
        return;
    }
    float eff_size = clamp_size_px(size_px);
    float eff_dpr = clamp_dpr(dpr);

    int32_t cap_dev = (int32_t)lroundf(eff_size * eff_dpr * 0.72f);
    if (cap_dev < 7) {
        cap_dev = 7;
    }
    int32_t w_dev = (int32_t)lroundf((float)cap_dev * 5.0f / 7.0f);
    if (w_dev < 5) {
        w_dev = 5;
    }
    int32_t gap_dev = (int32_t)lroundf((float)w_dev * 0.25f);
    if (gap_dev < 1) {
        gap_dev = 1;
    }

    float cap_h = (float)cap_dev / eff_dpr;
    float baseline = floorf(((eff_size + cap_h) * 0.5f) * eff_dpr + 0.5f) / eff_dpr;
    float cell_w = (float)(w_dev + gap_dev) / eff_dpr;

    out_metrics->line_height_px = eff_size;
    out_metrics->cell_height_px = eff_size;
    out_metrics->cell_width_px = cell_w;
    out_metrics->cap_height_px = cap_h;
    out_metrics->baseline_px = baseline;
    out_metrics->ascender_px = baseline;
    out_metrics->face_ascender_px = baseline;
    out_metrics->descender_px = eff_size - baseline > 0.0f ? (eff_size - baseline) : 0.0f;
    out_metrics->cap_center_px = baseline - cap_h * 0.5f;
}

bool wui_tk_font5x7_rasterize(uint32_t cp, float size_px, float dpr, uint8_t phase,
                              wui_tk_raster_bitmap *out_bm, float *out_advance_x,
                              float *out_offset_y) {
    if (!out_bm) {
        return false;
    }
    wui_tk_font_metrics m;
    wui_tk_font5x7_metrics(size_px, dpr, &m);
    float eff_dpr = clamp_dpr(dpr);

    int32_t cap_dev = (int32_t)lroundf(m.cap_height_px * eff_dpr);
    if (cap_dev < 7) {
        cap_dev = 7;
    }
    int32_t w_dev = (int32_t)lroundf((float)cap_dev * 5.0f / 7.0f);
    if (w_dev < 5) {
        w_dev = 5;
    }

    if (out_advance_x) {
        *out_advance_x = m.cell_width_px;
    }
    if (out_offset_y) {
        *out_offset_y = m.baseline_px - (float)cap_dev / eff_dpr;
    }

    if (cp == (uint32_t)' ' || cp < 0x20u) {
        wui_tk_raster_bitmap_alloc(out_bm, 0u, 0u, false);
        out_bm->left = 0;
        out_bm->top = 0;
        out_bm->advance_x_px = m.cell_width_px;
        return true;
    }

    uint32_t extra_col = (phase & 3u) != 0u ? 1u : 0u;
    uint32_t bmp_w = (uint32_t)w_dev + extra_col;
    uint32_t bmp_h = (uint32_t)cap_dev;
    if (!wui_tk_raster_bitmap_alloc(out_bm, bmp_w, bmp_h, false)) {
        return false;
    }
    out_bm->left = 0;
    out_bm->top = cap_dev;
    out_bm->advance_x_px = m.cell_width_px;

    float shift = (float)(phase & 3u) * 0.25f;
    float w_left = 1.0f - shift;

    bool is_ascii = cp >= 0x20u && cp <= 0x7Eu;
    for (int32_t y = 0; y < cap_dev; y++) {
        uint32_t sy = (uint32_t)(((int64_t)y * 7) / cap_dev);
        if (sy > 6u) {
            sy = 6u;
        }
        uint8_t *row = out_bm->alpha + (size_t)y * (size_t)bmp_w;
        for (int32_t x = 0; x < w_dev; x++) {
            uint32_t sx = (uint32_t)(((int64_t)x * 5) / w_dev);
            if (sx > 4u) {
                sx = 4u;
            }
            bool lit = false;
            if (is_ascii) {
                lit = ((wui_tk_font5x7[cp - 0x20u][sx] >> sy) & 1u) != 0u;
            } else {
                lit = (x == 0 || x == w_dev - 1 || y == 0 || y == cap_dev - 1);
            }
            if (lit) {
                uint8_t a0 = (uint8_t)lroundf(255.0f * w_left);
                uint8_t a1 = (uint8_t)(255u - a0);
                if (a0 > row[x]) {
                    row[x] = a0;
                }
                if (extra_col && a1 > row[x + 1]) {
                    row[x + 1] = a1;
                }
            }
        }
    }
    return true;
}

static uint64_t baked_glyph_hash(uint32_t source_idx, uint32_t glyph_index,
                                 uint32_t style_bits, uint8_t phase) {
    uint64_t h = WUI_TK_HASH64_BASIS;
    h = wui_tk_hash64_step(h, source_idx);
    h = wui_tk_hash64_step(h, glyph_index);
    h = wui_tk_hash64_step(h, style_bits);
    h = wui_tk_hash64_step(h, (uint32_t)(phase & 3u));
    return wui_tk_hash64_finish(h);
}

static bool bucket_ensure_glyph_cap(wui_tk_size_bucket *bucket, uint32_t min_cap) {
    if (bucket->glyph_cap >= min_cap &&
        (uint64_t)(bucket->glyph_count + 1u) * 10u <= (uint64_t)bucket->glyph_cap * 7u) {
        return true;
    }
    uint32_t new_cap = bucket->glyph_cap > 0u ? bucket->glyph_cap * 2u : 16u;
    while (new_cap < min_cap || (uint64_t)(bucket->glyph_count + 1u) * 10u > (uint64_t)new_cap * 7u) {
        if (new_cap > UINT32_MAX / 2u) {
            return false;
        }
        new_cap *= 2u;
    }

    wui_tk_baked_glyph *next = (wui_tk_baked_glyph *)calloc(new_cap, sizeof(*next));
    if (!next) {
        return false;
    }
    uint32_t mask = new_cap - 1u;
    for (uint32_t i = 0u; i < bucket->glyph_cap; i++) {
        if (!bucket->glyphs[i].occupied) {
            continue;
        }
        uint32_t idx = (uint32_t)(bucket->glyphs[i].hash & mask);
        while (next[idx].occupied) {
            idx = (idx + 1u) & mask;
        }
        next[idx] = bucket->glyphs[i];
    }
    free(bucket->glyphs);
    bucket->glyphs = next;
    bucket->glyph_cap = new_cap;
    return true;
}

static const wui_tk_baked_glyph *bucket_find_glyph(const wui_tk_size_bucket *bucket,
                                                   uint32_t source_idx, uint32_t glyph_index,
                                                   uint32_t style_bits, uint8_t phase) {
    if (!bucket || bucket->glyph_cap == 0u) {
        return NULL;
    }
    uint8_t p = (uint8_t)(phase & 3u);
    uint64_t h = baked_glyph_hash(source_idx, glyph_index, style_bits, p);
    uint32_t mask = bucket->glyph_cap - 1u;
    uint32_t idx = (uint32_t)(h & mask);
    for (uint32_t probe = 0u; probe < bucket->glyph_cap; probe++) {
        const wui_tk_baked_glyph *e = &bucket->glyphs[idx];
        if (!e->occupied) {
            return NULL;
        }
        if (e->hash == h && e->source_idx == source_idx && e->shaped.glyph_index == glyph_index &&
            e->style_bits == style_bits && e->shaped.phase == p) {
            return e;
        }
        idx = (idx + 1u) & mask;
    }
    return NULL;
}

static wui_tk_baked_glyph *bucket_insert_glyph(wui_tk_size_bucket *bucket,
                                               const wui_tk_baked_glyph *entry) {
    if (!bucket_ensure_glyph_cap(bucket, 16u)) {
        return NULL;
    }
    uint32_t mask = bucket->glyph_cap - 1u;
    uint32_t idx = (uint32_t)(entry->hash & mask);
    while (bucket->glyphs[idx].occupied) {
        const wui_tk_baked_glyph *e = &bucket->glyphs[idx];
        if (e->hash == entry->hash && e->source_idx == entry->source_idx &&
            e->shaped.glyph_index == entry->shaped.glyph_index && e->style_bits == entry->style_bits &&
            e->shaped.phase == entry->shaped.phase) {
            bucket->glyphs[idx] = *entry;
            return &bucket->glyphs[idx];
        }
        idx = (idx + 1u) & mask;
    }
    bucket->glyphs[idx] = *entry;
    bucket->glyph_count++;
    return &bucket->glyphs[idx];
}

/* Copies the nonempty bitmap in sys->scratch_bm into the atlas and records its rectangle in
 * entry. A bitmap that does not fit marks entry WUI_TK_GLYPH_DROPPED; when the bitmap fits
 * the maximum atlas size but the full atlas had no space, also sets *out_no_space and
 * sys->atlas.overflowed, because reclaiming the atlas makes room for it. Returns true when
 * the bitmap is in the atlas. */
static bool font_pack_entry_locked(wui_tk_font_system *sys, wui_tk_baked_glyph *entry,
                                   bool *out_no_space) {
    const wui_tk_raster_bitmap *bm = &sys->scratch_bm;
    int16_t ax = 0;
    int16_t ay = 0;
    if (!wui_tk_atlas_pack(sys, bm, &ax, &ay)) {
        entry->shaped.flags |= WUI_TK_GLYPH_DROPPED;
        if (wui_tk_atlas_can_hold(&sys->atlas, bm->width, bm->height)) {
            sys->atlas.overflowed = true;
            *out_no_space = true;
        }
        return false;
    }
    entry->shaped.atlas_x = ax;
    entry->shaped.atlas_y = ay;
    entry->shaped.atlas_width = (uint16_t)bm->width;
    entry->shaped.atlas_height = (uint16_t)bm->height;
    wui_tk_atlas_fill_uv(&sys->atlas, ax, ay, (uint16_t)bm->width, (uint16_t)bm->height,
                         &entry->shaped);
    return true;
}

/* Rasterizes one glyph into *entry. With pack, the bitmap goes into the atlas; without pack,
 * entry receives the placement and ink box of the bitmap but no atlas rectangle, which
 * calibrates size bucket metrics without consuming atlas space. Sets *out_no_space when the
 * bitmap found no space in the full atlas (see font_pack_entry_locked()). Returns false when
 * the 5x7 bitmap cannot be allocated. */
static bool font_raster_entry_locked(
    wui_tk_font_system *sys, uint32_t role, const wui_tk_size_bucket *bucket,
    uint32_t source_idx, uint32_t glyph_index, uint32_t codepoint,
    uint32_t style_bits, uint8_t p, bool center_on_line, bool pack,
    wui_tk_baked_glyph *entry, bool *out_no_space) {
    uint32_t bake_style = style_bits | (center_on_line ? (1u << 16) : 0u);
    memset(entry, 0, sizeof(*entry));
    entry->hash = baked_glyph_hash(source_idx, glyph_index, bake_style, p);
    entry->source_idx = source_idx;
    entry->style_bits = bake_style;
    entry->occupied = true;

    entry->shaped.codepoint = codepoint;
    entry->shaped.glyph_index = glyph_index;
    entry->shaped.cap_top_offset = bucket->cap_top_offset;
    entry->shaped.cap_bottom_offset = bucket->cap_bottom_offset;
    entry->shaped.source_index = (uint8_t)(source_idx > 255u ? 255u : source_idx);
    entry->shaped.phase = p;

    const float dpr = bucket->dpr;
    wui_tk_raster_bitmap *bm = &sys->scratch_bm;
    bm->width = 0u;
    bm->height = 0u;

    if (source_idx == 0u) {
        float adv_x = 0.0f;
        float off_y = 0.0f;
        if (!wui_tk_font5x7_rasterize(codepoint, bucket->scaled_size_px, dpr, p, bm, &adv_x, &off_y)) {
            return false;
        }
        entry->shaped.face = wui_tk_font_face_nil();
        entry->shaped.advance_x = adv_x;
        entry->shaped.flags |= WUI_TK_GLYPH_FALLBACK_5X7;

        if (bm->width > 0u && bm->height > 0u &&
            (!pack || font_pack_entry_locked(sys, entry, out_no_space))) {
            float lw = (float)bm->width / dpr;
            float lh = (float)bm->height / dpr;
            entry->shaped.local_ink = wui_tk_atlas_measure_local_ink(bm, lw, lh);
            entry->shaped.flags |= WUI_TK_GLYPH_VISIBLE;
            entry->shaped.offset_x = (float)bm->left / dpr;
            entry->shaped.offset_y = center_on_line
                ? bucket->cap_center - wui_tk_rect2f_center(entry->shaped.local_ink).y
                : off_y;
            entry->shaped.quad = wui_tk_rect2f_make(entry->shaped.offset_x, entry->shaped.offset_y, lw, lh);
        }
        return true;
    }

    const wui_tk_font_source *src = &sys->sources[source_idx - 1u];
    entry->shaped.face.index = src->slot_index;
    entry->shaped.face.generation = src->generation;

    if (glyph_index == 0u) {
        entry->shaped.flags |= WUI_TK_GLYPH_MISSING;
        entry->shaped.advance_x = bucket->scaled_size_px * 0.5f;
        return true;
    }

    float unit_scale = wui_tk_font_unit_scale(sys, role, src, bucket->scaled_size_px);
    float layout_scale = unit_scale * (float)src->units_per_em / (float)WUI_TK_FONT_REF_SIZE_PX;
    float raster_scale = layout_scale * dpr;

    uint32_t raster_style = style_bits;
    if (src->role == (uint32_t)WUI_TK_FONT_ICON ||
        (src->flags & WUI_TK_FONT_SOURCE_CENTER_ON_LINE) != 0u) {
        raster_style |= WUI_TK_FONT_RASTER_NO_SUBPX;
    }

    if (!sys->backend || !sys->backend->rasterize_glyph ||
        !sys->backend->rasterize_glyph(sys, src->be_face, glyph_index, raster_scale, raster_scale,
                                       dpr, p, raster_style, bm)) {
        entry->shaped.flags |= WUI_TK_GLYPH_MISSING;
        entry->shaped.advance_x = bucket->scaled_size_px * 0.5f;
        return true;
    }

    entry->shaped.advance_x = bm->advance_x_px / dpr;
    if (bm->is_color) {
        entry->shaped.flags |= WUI_TK_GLYPH_COLOR;
    } else if (bm->is_subpx) {
        entry->shaped.flags |= WUI_TK_GLYPH_SUBPX;
    }

    if (bm->width == 0u || bm->height == 0u) {
        return true;
    }
    if (pack && !font_pack_entry_locked(sys, entry, out_no_space)) {
        return true;
    }

    uint32_t primary_idx = chain_primary_source(sys, chain_scale_role(sys, role, src));
    float primary_base = (primary_idx > 0u && primary_idx <= sys->source_count)
        ? sys->sources[primary_idx - 1u].base_size_px
        : WUI_TK_FONT_DEFAULT_SIZE_PX;
    float offset_scale = primary_base > 0.0f ? (bucket->scaled_size_px / primary_base) : 1.0f;
    float shift_x = snap_device_px(src->glyph_offset.x * offset_scale, dpr);
    float shift_y = snap_device_px(src->glyph_offset.y * offset_scale, dpr);

    float lw = (float)bm->width / dpr;
    float lh = (float)bm->height / dpr;
    wui_tk_rect2f local_ink = wui_tk_atlas_measure_local_ink(bm, lw, lh);

    entry->shaped.flags |= WUI_TK_GLYPH_VISIBLE;
    entry->shaped.offset_x = (float)bm->left / dpr + shift_x;
    if (center_on_line) {
        float ink_mid_y = !wui_tk_rect2f_is_empty(local_ink)
            ? (local_ink.y + local_ink.height * 0.5f)
            : (lh * 0.5f);
        entry->shaped.offset_y = (bucket->cap_center - ink_mid_y) + shift_y;
    } else {
        entry->shaped.offset_y = (float)(-bm->top) / dpr + shift_y + bucket->primary_baseline;
    }
    entry->shaped.quad = wui_tk_rect2f_make(entry->shaped.offset_x, entry->shaped.offset_y, lw, lh);
    entry->shaped.local_ink = local_ink;
    return true;
}

/* Adds key to the set of keys of the glyphs that found no space in atlas since it was last
 * emptied, and returns true when the set already held key. When the set is full, key stays
 * out of it, and each frame that drops key counts it as new. */
static bool font_atlas_note_drop(wui_tk_atlas_storage *atlas, uint64_t key) {
    const uint32_t mask = WUI_TK_ATLAS_DROP_KEY_SLOTS - 1u;
    key = key != 0u ? key : 1u;
    /* At most three quarters of the slots hold keys, so the probe ends at a free slot. */
    for (uint32_t i = (uint32_t)key & mask;; i = (i + 1u) & mask) {
        if (atlas->drop_keys[i] == key) {
            return true;
        }
        if (atlas->drop_keys[i] == 0u) {
            if (atlas->drop_key_count < WUI_TK_ATLAS_DROP_KEY_SLOTS / 4u * 3u) {
                atlas->drop_keys[i] = key;
                atlas->drop_key_count++;
            }
            return false;
        }
    }
}

const wui_tk_baked_glyph *wui_tk_font_bake_glyph_locked(
    wui_tk_font_system *sys, uint32_t role, wui_tk_size_bucket *bucket,
    uint32_t source_idx, uint32_t glyph_index, uint32_t codepoint,
    uint32_t style_bits, uint8_t phase, bool center_on_line) {
    uint8_t p = (uint8_t)(phase & 3u);
    uint32_t bake_style = style_bits | (center_on_line ? (1u << 16) : 0u);

    const wui_tk_baked_glyph *cached = bucket_find_glyph(bucket, source_idx, glyph_index, bake_style, p);
    if (cached) {
        return cached;
    }

    wui_tk_baked_glyph entry;
    bool no_space = false;
    if (!font_raster_entry_locked(sys, role, bucket, source_idx, glyph_index, codepoint,
                                  style_bits, p, center_on_line, true, &entry, &no_space)) {
        return NULL;
    }
    if (no_space) {
        /* Record the keys of the glyphs that find no space, so that the next frame start can
         * tell whether a full atlas drops only glyphs that it dropped before. */
        wui_tk_atlas_storage *atlas = &sys->atlas;
        const uint64_t key = wui_tk_hash64_finish(wui_tk_hash64_step(
            wui_tk_hash64_step(entry.hash, role), (uint32_t)bucket->size_key));
        atlas->frame_drop_count++;
        atlas->frame_drop_sum += key;
        if (!font_atlas_note_drop(atlas, key)) {
            atlas->frame_new_drop = true;
        }
        if (atlas->frame_reclaimed) {
            atlas->frame_saturated = true;
        }
        sys->scratch_baked = entry;
        return &sys->scratch_baked;
    }
    return bucket_insert_glyph(bucket, &entry);
}

/* Sets the cap offsets of bucket from the ink box of 'H' (source_idx 0 selects the 5x7 font)
 * rasterized without packing it into the atlas, so that measuring a new size does not
 * consume atlas space. Returns false and leaves bucket unchanged when 'H' has no ink. */
static bool font_calibrate_cap_locked(wui_tk_font_system *sys, uint32_t role,
                                      wui_tk_size_bucket *bucket, uint32_t source_idx,
                                      uint32_t glyph_index) {
    wui_tk_baked_glyph cap_h;
    bool no_space = false;
    if (!font_raster_entry_locked(sys, role, bucket, source_idx, glyph_index, (uint32_t)'H',
                                  0u, 0u, false, false, &cap_h, &no_space) ||
        (cap_h.shaped.flags & WUI_TK_GLYPH_VISIBLE) == 0u ||
        wui_tk_rect2f_is_empty(cap_h.shaped.local_ink)) {
        return false;
    }
    bucket->cap_top_offset = cap_h.shaped.offset_y + cap_h.shaped.local_ink.y;
    bucket->cap_bottom_offset = cap_h.shaped.offset_y + wui_tk_rect2f_max_y(cap_h.shaped.local_ink);
    bucket->cap_center = (bucket->cap_top_offset + bucket->cap_bottom_offset) * 0.5f;
    return true;
}

wui_tk_size_bucket *wui_tk_font_ensure_bucket_locked(wui_tk_font_system *sys, uint32_t role,
                                                     float size_px, float dpr) {
    wui_tk_role_chain *chain = font_chain_at(sys, role);
    if (!chain) {
        return NULL;
    }
    float eff_size = clamp_size_px(size_px);
    int32_t size_key = (int32_t)lroundf(eff_size * 16.0f);
    if (size_key < 16) {
        size_key = 16;
    }
    const float eff_dpr = clamp_dpr(dpr);

    for (uint32_t i = 0u; i < chain->bucket_count; i++) {
        if (chain->buckets[i].size_key == size_key && chain->buckets[i].dpr == eff_dpr) {
            return &chain->buckets[i];
        }
    }

    if (!WUI_TK_GROW(chain->buckets, chain->bucket_cap, chain->bucket_count + 1u)) {
        return NULL;
    }
    wui_tk_size_bucket *bucket = &chain->buckets[chain->bucket_count++];
    memset(bucket, 0, sizeof(*bucket));
    bucket->size_key = size_key;
    bucket->dpr = eff_dpr;
    bucket->scaled_size_px = (float)size_key / 16.0f;

    uint32_t primary_idx = chain_primary_source(sys, role);
    if (primary_idx == 0u || primary_idx > sys->source_count) {
        /* A chain without faces draws its text with system fallback faces, so the face that
         * serves the capital H supplies the vertical metrics. The built-in 5x7 metrics
         * would give lines that are shorter than the glyphs of that face. Resolving the face
         * can add a source but leaves the buckets of every chain in place. */
        primary_idx = wui_tk_font_resolve_source_locked(sys, role, (uint32_t)'H', 0u);
    }
    if (primary_idx == 0u || primary_idx > sys->source_count) {
        wui_tk_font5x7_metrics(bucket->scaled_size_px, eff_dpr, &bucket->metrics);
        bucket->primary_baseline = bucket->metrics.baseline_px;
        bucket->cap_top_offset = bucket->metrics.baseline_px - bucket->metrics.cap_height_px;
        bucket->cap_bottom_offset = bucket->metrics.baseline_px;
        bucket->cap_center = bucket->metrics.cap_center_px;
        bucket->cap_metrics_ready = true;
        if (font_calibrate_cap_locked(sys, role, bucket, 0u, (uint32_t)'H')) {
            bucket->metrics.cap_height_px = bucket->cap_bottom_offset - bucket->cap_top_offset;
            bucket->metrics.cap_center_px = bucket->cap_center;
        }
        return bucket;
    }

    const wui_tk_font_source *primary = &sys->sources[primary_idx - 1u];
    float unit_scale = wui_tk_font_unit_scale(sys, role, primary, bucket->scaled_size_px);
    float ascent = ceilf((float)primary->hhea_ascender * unit_scale * eff_dpr) / eff_dpr;
    float face_ascent = ascent;
    float cap_px = primary->cap_height_units * unit_scale;
    if (cap_px > 0.0f) {
        ascent = floorf(((bucket->scaled_size_px + cap_px) * 0.5f) * eff_dpr + 0.5f) / eff_dpr;
    }

    bucket->primary_baseline = ascent;
    bucket->cap_top_offset = cap_px > 0.0f ? (bucket->primary_baseline - cap_px) : 0.0f;
    bucket->cap_bottom_offset = bucket->primary_baseline;
    bucket->cap_center = (bucket->cap_top_offset + bucket->cap_bottom_offset) * 0.5f;
    bucket->cap_metrics_ready = true;

    /* Calibrate cap_center from rendered 'H' subpixel ink bounds (UiGlyphAtlas parity). */
    if (!codepoint_is_excluded(primary, (uint32_t)'H') &&
        sys->backend && sys->backend->nominal_glyph) {
        uint32_t h_gid = sys->backend->nominal_glyph(primary->be_face, (uint32_t)'H');
        if (h_gid != 0u) {
            font_calibrate_cap_locked(sys, role, bucket, primary_idx, h_gid);
        }
    }

    float desc_px = -(float)primary->hhea_descender * unit_scale;
    if (desc_px < 0.0f) {
        desc_px = 0.0f;
    }
    float cell_w = bucket->scaled_size_px * 0.6f;
    if (sys->backend && sys->backend->nominal_glyph && sys->backend->shape_run) {
        uint32_t sample_cp = (uint32_t)'M';
        wui_tk_be_shaped_glyph sg = {0};
        uint32_t sc = 0u;
        if (sys->backend->shape_run(sys, primary->be_face, &sample_cp, 1u, 0u, true, &sg, 1u, &sc) && sc > 0u) {
            float layout_scale = unit_scale * (float)primary->units_per_em / (float)WUI_TK_FONT_REF_SIZE_PX;
            float adv = ((float)sg.x_advance_26 / 64.0f) * layout_scale;
            if (adv > 0.0f) {
                cell_w = ceilf(adv * eff_dpr) / eff_dpr;
            }
        }
    }

    bucket->metrics.ascender_px = bucket->primary_baseline;
    bucket->metrics.face_ascender_px = face_ascent;
    bucket->metrics.descender_px = desc_px;
    bucket->metrics.line_height_px = bucket->scaled_size_px;
    bucket->metrics.cap_height_px = bucket->cap_bottom_offset - bucket->cap_top_offset;
    bucket->metrics.cap_center_px = bucket->cap_center;
    bucket->metrics.cell_width_px = cell_w;
    bucket->metrics.cell_height_px = bucket->scaled_size_px;
    bucket->metrics.baseline_px = bucket->primary_baseline;
    return bucket;
}

static char *font_dup_cstr(const char *s) {
    if (!s) {
        return NULL;
    }
    size_t len = strlen(s);
    char *copy = (char *)malloc(len + 1u);
    if (!copy) {
        return NULL;
    }
    memcpy(copy, s, len + 1u);
    return copy;
}

void wui_tk_font_blob_free_storage(wui_tk_font_blob *b) {
    if (!b) {
        return;
    }
    if (b->kind == WUI_TK_FONT_BLOB_MMAP && b->bytes) {
#ifdef _WIN32
        UnmapViewOfFile((LPCVOID)b->bytes);
#else
        munmap((void *)(uintptr_t)b->bytes, b->len);
#endif
    } else if (b->kind == WUI_TK_FONT_BLOB_HEAP && b->bytes) {
        free((void *)(uintptr_t)b->bytes);
    }
    free(b->path);
    free(b);
}

static void font_blob_release_locked(wui_tk_font_system *sys, wui_tk_font_blob *b) {
    if (!sys || !b) {
        return;
    }
    if (b->refcount > 1u) {
        b->refcount--;
        return;
    }
    wui_tk_font_blob **pp = &sys->blobs_head;
    while (*pp && *pp != b) {
        pp = &(*pp)->next;
    }
    if (*pp == b) {
        *pp = b->next;
    }
    wui_tk_font_blob_free_storage(b);
}

static void font_shared_face_release_locked(wui_tk_font_system *sys, wui_tk_font_shared_face *sf) {
    if (!sys || !sf) {
        return;
    }
    if (sf->refcount > 1u) {
        sf->refcount--;
        return;
    }
    wui_tk_font_shared_face **pp = &sys->shared_faces_head;
    while (*pp && *pp != sf) {
        pp = &(*pp)->next;
    }
    if (*pp == sf) {
        *pp = sf->next;
    }
    /* Close the backend face before releasing its backing blob because FreeType and
     * HarfBuzz may read font memory during face teardown. */
    if (sf->be_face && sys->backend && sys->backend->close_face) {
        sys->backend->close_face(sys, sf->be_face);
    }
    wui_tk_font_blob *blob = sf->blob;
    free(sf);
    font_blob_release_locked(sys, blob);
}

static void font_source_release_locked(wui_tk_font_system *sys, wui_tk_font_source *src) {
    if (!sys || !src) {
        return;
    }
    wui_tk_font_shared_face *sf = src->shared_face;
    wui_tk_font_blob *blob = src->blob;
    wui_tk_codepoint_range *excl = src->exclude_ranges;
    memset(src, 0, sizeof(*src));
    font_shared_face_release_locked(sys, sf);
    font_blob_release_locked(sys, blob);
    free(excl);
}

static bool font_blob_matches_file_id(const wui_tk_font_blob *a, const wui_tk_font_blob *b) {
    if (!a || !b || !a->has_file_id || !b->has_file_id || a->len != b->len ||
        !a->path || !b->path || strcmp(a->path, b->path) != 0) {
        return false;
    }
#ifdef _WIN32
    return a->vol_serial == b->vol_serial &&
           a->file_index_hi == b->file_index_hi &&
           a->file_index_lo == b->file_index_lo &&
           a->write_time == b->write_time;
#else
    return a->dev == b->dev &&
           a->ino == b->ino &&
           a->mtime_sec == b->mtime_sec &&
           a->mtime_nsec == b->mtime_nsec;
#endif
}

#ifndef _WIN32
static void font_stat_mtime(const struct stat *st, int64_t *out_sec, int64_t *out_nsec) {
#  ifdef __APPLE__
    *out_sec = (int64_t)st->st_mtimespec.tv_sec;
    *out_nsec = (int64_t)st->st_mtimespec.tv_nsec;
#  else
    *out_sec = (int64_t)st->st_mtim.tv_sec;
    *out_nsec = (int64_t)st->st_mtim.tv_nsec;
#  endif
}

static wui_tk_status font_read_fd_exact(int fd, size_t sz, uint8_t **out_buf) {
    *out_buf = NULL;
    uint8_t *buf = (uint8_t *)malloc(sz);
    if (!buf) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    size_t total = 0u;
    while (total < sz) {
        ssize_t n = read(fd, buf + total, sz - total);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            free(buf);
            return WUI_TK_ERR_IO;
        }
        if (n == 0) {
            free(buf);
            return WUI_TK_ERR_IO;
        }
        total += (size_t)n;
    }
    *out_buf = buf;
    return WUI_TK_OK;
}

static wui_tk_status font_read_fd_bounded(int fd, uint8_t **out_buf, size_t *out_len) {
    *out_buf = NULL;
    *out_len = 0u;
    size_t cap = 65536u;
    size_t len = 0u;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    for (;;) {
        if (len == cap) {
            if (cap >= WUI_TK_FONT_MAX_FILE_BYTES) {
                free(buf);
                return WUI_TK_ERR_IO;
            }
            size_t next_cap = cap <= WUI_TK_FONT_MAX_FILE_BYTES / 2u
                ? cap * 2u
                : WUI_TK_FONT_MAX_FILE_BYTES;
            uint8_t *grown = (uint8_t *)realloc(buf, next_cap);
            if (!grown) {
                free(buf);
                return WUI_TK_ERR_OUT_OF_MEMORY;
            }
            buf = grown;
            cap = next_cap;
        }
        ssize_t n = read(fd, buf + len, cap - len);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            free(buf);
            return WUI_TK_ERR_IO;
        }
        if (n == 0) {
            break;
        }
        len += (size_t)n;
    }
    if (len == 0u) {
        free(buf);
        return WUI_TK_ERR_IO;
    }
    *out_buf = buf;
    *out_len = len;
    return WUI_TK_OK;
}

wui_tk_status wui_tk_font_blob_open_file(const char *cpath, wui_tk_font_blob **out_blob) {
    *out_blob = NULL;
    int open_flags = O_RDONLY;
#  ifdef O_CLOEXEC
    open_flags |= O_CLOEXEC;
#  endif
    int fd = open(cpath, open_flags);
    if (fd < 0) {
        return WUI_TK_ERR_IO;
    }

    struct stat st;
    if (fstat(fd, &st) != 0) {
        close(fd);
        return WUI_TK_ERR_IO;
    }

    wui_tk_font_blob *b = (wui_tk_font_blob *)calloc(1u, sizeof(*b));
    if (!b) {
        close(fd);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    if (S_ISREG(st.st_mode)) {
        if (st.st_size <= 0 || (uint64_t)st.st_size > (uint64_t)WUI_TK_FONT_MAX_FILE_BYTES) {
            close(fd);
            free(b);
            return WUI_TK_ERR_IO;
        }
        size_t sz = (size_t)st.st_size;
        char *path_copy = font_dup_cstr(cpath);
        if (!path_copy) {
            close(fd);
            free(b);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }

        void *map = mmap(NULL, sz, PROT_READ, MAP_PRIVATE, fd, 0);
        if (map != MAP_FAILED) {
            close(fd);
            b->kind = WUI_TK_FONT_BLOB_MMAP;
            b->bytes = (const uint8_t *)map;
            b->len = sz;
        } else {
            uint8_t *heap_buf = NULL;
            wui_tk_status rst = font_read_fd_exact(fd, sz, &heap_buf);
            close(fd);
            if (rst != WUI_TK_OK) {
                free(path_copy);
                free(b);
                return rst;
            }
            b->kind = WUI_TK_FONT_BLOB_HEAP;
            b->bytes = heap_buf;
            b->len = sz;
        }
        b->refcount = 1u;
        b->has_file_id = true;
        b->path = path_copy;
        b->dev = (uint64_t)st.st_dev;
        b->ino = (uint64_t)st.st_ino;
        font_stat_mtime(&st, &b->mtime_sec, &b->mtime_nsec);
        *out_blob = b;
        return WUI_TK_OK;
    }

    /* Non-regular file (pipe, FIFO, or character stream): stream into a bounded heap buffer. */
    uint8_t *heap_buf = NULL;
    size_t got = 0u;
    wui_tk_status rst = font_read_fd_bounded(fd, &heap_buf, &got);
    close(fd);
    if (rst != WUI_TK_OK) {
        free(b);
        return rst;
    }
    b->kind = WUI_TK_FONT_BLOB_HEAP;
    b->bytes = heap_buf;
    b->len = got;
    b->refcount = 1u;
    b->has_file_id = false;
    *out_blob = b;
    return WUI_TK_OK;
}
#else
static wui_tk_status font_read_handle_exact(HANDLE hfile, size_t sz, uint8_t **out_buf) {
    *out_buf = NULL;
    uint8_t *buf = (uint8_t *)malloc(sz);
    if (!buf) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    size_t total = 0u;
    while (total < sz) {
        size_t rem = sz - total;
        DWORD chunk = rem > 0x40000000u ? 0x40000000u : (DWORD)rem;
        DWORD got = 0u;
        if (!ReadFile(hfile, buf + total, chunk, &got, NULL) || got == 0u) {
            free(buf);
            return WUI_TK_ERR_IO;
        }
        total += (size_t)got;
    }
    *out_buf = buf;
    return WUI_TK_OK;
}

static wui_tk_status font_read_handle_bounded(HANDLE hfile, uint8_t **out_buf, size_t *out_len) {
    *out_buf = NULL;
    *out_len = 0u;
    size_t cap = 65536u;
    size_t len = 0u;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    for (;;) {
        if (len == cap) {
            if (cap >= WUI_TK_FONT_MAX_FILE_BYTES) {
                free(buf);
                return WUI_TK_ERR_IO;
            }
            size_t next_cap = cap <= WUI_TK_FONT_MAX_FILE_BYTES / 2u
                ? cap * 2u
                : WUI_TK_FONT_MAX_FILE_BYTES;
            uint8_t *grown = (uint8_t *)realloc(buf, next_cap);
            if (!grown) {
                free(buf);
                return WUI_TK_ERR_OUT_OF_MEMORY;
            }
            buf = grown;
            cap = next_cap;
        }
        size_t rem = cap - len;
        DWORD chunk = rem > 0x40000000u ? 0x40000000u : (DWORD)rem;
        DWORD got = 0u;
        if (!ReadFile(hfile, buf + len, chunk, &got, NULL)) {
            DWORD err = GetLastError();
            if (err == ERROR_BROKEN_PIPE) {
                break;
            }
            free(buf);
            return WUI_TK_ERR_IO;
        }
        if (got == 0u) {
            break;
        }
        len += (size_t)got;
    }
    if (len == 0u) {
        free(buf);
        return WUI_TK_ERR_IO;
    }
    *out_buf = buf;
    *out_len = len;
    return WUI_TK_OK;
}

wui_tk_status wui_tk_font_blob_open_file(const char *cpath, wui_tk_font_blob **out_blob) {
    *out_blob = NULL;
    int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, cpath, -1, NULL, 0);
    if (wlen <= 0) {
        return WUI_TK_ERR_IO;
    }
    wchar_t *wpath = (wchar_t *)malloc((size_t)wlen * sizeof(wchar_t));
    if (!wpath) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, cpath, -1, wpath, wlen) <= 0) {
        free(wpath);
        return WUI_TK_ERR_IO;
    }

    HANDLE hfile = CreateFileW(
        wpath, GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    free(wpath);
    if (hfile == INVALID_HANDLE_VALUE) {
        return WUI_TK_ERR_IO;
    }

    wui_tk_font_blob *b = (wui_tk_font_blob *)calloc(1u, sizeof(*b));
    if (!b) {
        CloseHandle(hfile);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    BY_HANDLE_FILE_INFORMATION fi;
    if (GetFileType(hfile) == FILE_TYPE_DISK && GetFileInformationByHandle(hfile, &fi)) {
        uint64_t sz64 = ((uint64_t)fi.nFileSizeHigh << 32) | (uint64_t)fi.nFileSizeLow;
        if (sz64 == 0u || sz64 > (uint64_t)WUI_TK_FONT_MAX_FILE_BYTES) {
            CloseHandle(hfile);
            free(b);
            return WUI_TK_ERR_IO;
        }
        size_t sz = (size_t)sz64;
        char *path_copy = font_dup_cstr(cpath);
        if (!path_copy) {
            CloseHandle(hfile);
            free(b);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }

        void *view = NULL;
        HANDLE hmap = CreateFileMappingW(hfile, NULL, PAGE_READONLY, 0u, 0u, NULL);
        if (hmap != NULL) {
            view = MapViewOfFile(hmap, FILE_MAP_READ, 0u, 0u, 0u);
            CloseHandle(hmap);
        }
        if (view != NULL) {
            CloseHandle(hfile);
            b->kind = WUI_TK_FONT_BLOB_MMAP;
            b->bytes = (const uint8_t *)view;
            b->len = sz;
        } else {
            uint8_t *heap_buf = NULL;
            wui_tk_status rst = font_read_handle_exact(hfile, sz, &heap_buf);
            CloseHandle(hfile);
            if (rst != WUI_TK_OK) {
                free(path_copy);
                free(b);
                return rst;
            }
            b->kind = WUI_TK_FONT_BLOB_HEAP;
            b->bytes = heap_buf;
            b->len = sz;
        }
        b->refcount = 1u;
        b->has_file_id = true;
        b->path = path_copy;
        b->vol_serial = (uint32_t)fi.dwVolumeSerialNumber;
        b->file_index_hi = (uint32_t)fi.nFileIndexHigh;
        b->file_index_lo = (uint32_t)fi.nFileIndexLow;
        b->write_time = ((uint64_t)fi.ftLastWriteTime.dwHighDateTime << 32) |
                        (uint64_t)fi.ftLastWriteTime.dwLowDateTime;
        *out_blob = b;
        return WUI_TK_OK;
    }

    uint8_t *heap_buf = NULL;
    size_t got = 0u;
    wui_tk_status rst = font_read_handle_bounded(hfile, &heap_buf, &got);
    CloseHandle(hfile);
    if (rst != WUI_TK_OK) {
        free(b);
        return rst;
    }
    b->kind = WUI_TK_FONT_BLOB_HEAP;
    b->bytes = heap_buf;
    b->len = got;
    b->refcount = 1u;
    b->has_file_id = false;
    *out_blob = b;
    return WUI_TK_OK;
}
#endif

static wui_tk_status font_acquire_file_blob_locked(
    wui_tk_font_system *sys, const char *cpath, wui_tk_font_blob **out_blob) {
    *out_blob = NULL;
    if (!sys || !cpath || cpath[0] == '\0') {
        return WUI_TK_ERR_INVALID_ARG;
    }

#ifndef _WIN32
    /* Check stat identity first to avoid an extra open()/mmap() when already mapped. */
    struct stat st;
    if (stat(cpath, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 &&
        (uint64_t)st.st_size <= (uint64_t)WUI_TK_FONT_MAX_FILE_BYTES) {
        int64_t mt_sec = 0;
        int64_t mt_nsec = 0;
        font_stat_mtime(&st, &mt_sec, &mt_nsec);
        for (wui_tk_font_blob *cur = sys->blobs_head; cur; cur = cur->next) {
            if (cur->has_file_id && cur->len == (size_t)st.st_size &&
                cur->dev == (uint64_t)st.st_dev && cur->ino == (uint64_t)st.st_ino &&
                cur->mtime_sec == mt_sec && cur->mtime_nsec == mt_nsec &&
                cur->path && strcmp(cur->path, cpath) == 0) {
                cur->refcount++;
                *out_blob = cur;
                return WUI_TK_OK;
            }
        }
    }
#endif

    wui_tk_font_blob *fresh = NULL;
    wui_tk_status st_open = wui_tk_font_blob_open_file(cpath, &fresh);
    if (st_open != WUI_TK_OK) {
        return st_open;
    }

    if (fresh->has_file_id) {
        for (wui_tk_font_blob *cur = sys->blobs_head; cur; cur = cur->next) {
            if (font_blob_matches_file_id(cur, fresh)) {
                cur->refcount++;
                wui_tk_font_blob_free_storage(fresh);
                *out_blob = cur;
                return WUI_TK_OK;
            }
        }
    }

    fresh->next = sys->blobs_head;
    sys->blobs_head = fresh;
    *out_blob = fresh;
    return WUI_TK_OK;
}

static wui_tk_status font_acquire_borrowed_blob_locked(
    wui_tk_font_system *sys, const uint8_t *bytes, size_t len, wui_tk_font_blob **out_blob) {
    *out_blob = NULL;
    for (wui_tk_font_blob *cur = sys->blobs_head; cur; cur = cur->next) {
        if (cur->kind == WUI_TK_FONT_BLOB_BORROWED && cur->bytes == bytes && cur->len == len) {
            cur->refcount++;
            *out_blob = cur;
            return WUI_TK_OK;
        }
    }
    wui_tk_font_blob *b = (wui_tk_font_blob *)calloc(1u, sizeof(*b));
    if (!b) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    b->kind = WUI_TK_FONT_BLOB_BORROWED;
    b->bytes = bytes;
    b->len = len;
    b->refcount = 1u;
    b->next = sys->blobs_head;
    sys->blobs_head = b;
    *out_blob = b;
    return WUI_TK_OK;
}

static wui_tk_status font_acquire_heap_blob_locked(
    wui_tk_font_system *sys, uint8_t *owned_buf, size_t len, wui_tk_font_blob **out_blob) {
    *out_blob = NULL;
    wui_tk_font_blob *b = (wui_tk_font_blob *)calloc(1u, sizeof(*b));
    if (!b) {
        free(owned_buf);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    b->kind = WUI_TK_FONT_BLOB_HEAP;
    b->bytes = owned_buf;
    b->len = len;
    b->refcount = 1u;
    b->next = sys->blobs_head;
    sys->blobs_head = b;
    *out_blob = b;
    return WUI_TK_OK;
}

static wui_tk_status font_acquire_shared_face_locked(
    wui_tk_font_system *sys, wui_tk_font_blob *blob, uint32_t face_index,
    wui_tk_font_shared_face **out_sface) {
    *out_sface = NULL;
    if (!sys || !blob || !sys->backend || !sys->backend->open_memory_face) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    for (wui_tk_font_shared_face *cur = sys->shared_faces_head; cur; cur = cur->next) {
        if (cur->blob == blob && cur->face_index == face_index) {
            cur->refcount++;
            *out_sface = cur;
            return WUI_TK_OK;
        }
    }

    wui_tk_font_source meta;
    memset(&meta, 0, sizeof(meta));
    void *be_face = sys->backend->open_memory_face(sys, blob->bytes, blob->len, face_index, &meta);
    if (!be_face) {
        return WUI_TK_ERR_VALIDATION;
    }
    if (!meta.is_sfnt) {
        /* Text in this face would measure and draw as empty. */
        if (sys->backend->close_face) {
            sys->backend->close_face(sys, be_face);
        }
        return WUI_TK_ERR_VALIDATION;
    }

    wui_tk_font_shared_face *sf = (wui_tk_font_shared_face *)calloc(1u, sizeof(*sf));
    if (!sf) {
        if (sys->backend->close_face) {
            sys->backend->close_face(sys, be_face);
        }
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    sf->blob = blob;
    blob->refcount++;
    sf->face_index = face_index;
    sf->be_face = be_face;
    sf->units_per_em = meta.units_per_em;
    sf->hhea_ascender = meta.hhea_ascender;
    sf->hhea_descender = meta.hhea_descender;
    sf->weight = meta.weight;
    sf->cap_height_units = meta.cap_height_units;
    sf->family_hash = meta.family_hash;
    sf->is_italic = meta.is_italic;
    sf->has_color = meta.has_color;
    sf->refcount = 1u;
    sf->next = sys->shared_faces_head;
    sys->shared_faces_head = sf;
    *out_sface = sf;
    return WUI_TK_OK;
}

static void font_source_bind_face(wui_tk_font_source *src, wui_tk_font_blob *blob,
                                  wui_tk_font_shared_face *sf) {
    src->blob = blob;
    src->shared_face = sf;
    src->bytes = blob->bytes;
    src->bytes_len = blob->len;
    src->face_index = sf->face_index;
    src->be_face = sf->be_face;
    src->units_per_em = sf->units_per_em;
    src->hhea_ascender = sf->hhea_ascender;
    src->hhea_descender = sf->hhea_descender;
    src->weight = sf->weight;
    src->cap_height_units = sf->cap_height_units;
    src->family_hash = sf->family_hash;
    src->is_italic = sf->is_italic;
    src->has_color = sf->has_color;
}

static bool add_source_to_chain(wui_tk_role_chain *chain, uint32_t source_idx, bool is_sys) {
    if (is_sys) {
        if (!WUI_TK_GROW(chain->sys_indices, chain->sys_cap, chain->sys_count + 1u)) {
            return false;
        }
        chain->sys_indices[chain->sys_count++] = source_idx;
        return true;
    }
    if (!WUI_TK_GROW(chain->source_indices, chain->source_cap, chain->source_count + 1u)) {
        return false;
    }
    chain->source_indices[chain->source_count++] = source_idx;
    return true;
}

static uint64_t font_fallback_miss_key(uint32_t cp, uint32_t weight, bool italic) {
    uint64_t w = weight > 0xFFFFu ? 0xFFFFu : weight;
    return (UINT64_C(1) << 63) | ((uint64_t)cp << 17) | (w << 1) | (italic ? 1u : 0u);
}

static uint64_t *font_fallback_miss_slot(wui_tk_font_system *sys, uint64_t key) {
    uint32_t idx = (uint32_t)((key * WUI_TK_HASH64_BASIS) >> 32) &
                   (WUI_TK_FONT_FALLBACK_MISS_SLOTS - 1u);
    return &sys->fallback_misses[idx];
}

/* Records a failed system fallback lookup, so that later layouts skip the platform query for
 * the same code point, weight, and slant until the miss table is cleared. A failure with
 * reason WUI_TK_ERR_OUT_OF_MEMORY (mapping the face file or opening the face) is not recorded,
 * so a later layout retries it. A backend find_system_font() call that returns false is
 * recorded as WUI_TK_ERR_NOT_FOUND regardless of its cause, including a failed allocation
 * inside Fontconfig, because the backend does not report the cause. */
static void font_record_fallback_miss_locked(wui_tk_font_system *sys, uint64_t key,
                                             wui_tk_status reason) {
    if (reason == WUI_TK_ERR_OUT_OF_MEMORY) {
        return;
    }
    uint64_t *slot = font_fallback_miss_slot(sys, key);
    if (*slot == 0u) {
        sys->fallback_miss_count++;
    }
    *slot = key;
}

static void font_clear_fallback_misses_locked(wui_tk_font_system *sys) {
    if (sys->fallback_miss_count > 0u) {
        memset(sys->fallback_misses, 0, sizeof(sys->fallback_misses));
        sys->fallback_miss_count = 0u;
    }
}

/* Opens a face that a platform lookup found and appends it to the system fallback faces of
 * role, unless role already has it. Returns its source index, or 0 on failure. Records a miss
 * under miss_key when the face is unusable or does not map cp. A cp of 0 accepts every face. */
static uint32_t add_system_fallback_face_locked(wui_tk_font_system *sys, uint32_t role,
                                                const char *path_buf, uint32_t face_index,
                                                uint32_t cp, uint64_t miss_key) {
    wui_tk_font_blob *blob = NULL;
    wui_tk_status st = font_acquire_file_blob_locked(sys, path_buf, &blob);
    if (st != WUI_TK_OK) {
        font_record_fallback_miss_locked(sys, miss_key, st);
        return 0u;
    }

    wui_tk_font_shared_face *sf = NULL;
    st = font_acquire_shared_face_locked(sys, blob, face_index, &sf);
    if (st != WUI_TK_OK) {
        font_blob_release_locked(sys, blob);
        font_record_fallback_miss_locked(sys, miss_key, st);
        return 0u;
    }

    /* The platform can claim a character that the face does not map. Without this check every
     * later lookup of that character would append the face once more. */
    const wui_tk_role_chain *chain = &sys->roles[role];
    uint32_t known = 0u;
    bool usable = cp == 0u || !sys->backend->nominal_glyph ||
                  sys->backend->nominal_glyph(sf->be_face, cp) != 0u;
    for (uint32_t i = 0u; usable && i < chain->sys_count && known == 0u; i++) {
        uint32_t idx = chain->sys_indices[i];
        if (idx != 0u && idx <= sys->source_count && sys->sources[idx - 1u].live &&
            sys->sources[idx - 1u].shared_face == sf) {
            known = idx;
        }
    }
    if (!usable || known != 0u) {
        font_shared_face_release_locked(sys, sf);
        font_blob_release_locked(sys, blob);
        if (!usable) {
            font_record_fallback_miss_locked(sys, miss_key, WUI_TK_ERR_NOT_FOUND);
        }
        return known;
    }

    if (!WUI_TK_GROW(sys->sources, sys->source_cap, sys->source_count + 1u)) {
        font_shared_face_release_locked(sys, sf);
        font_blob_release_locked(sys, blob);
        return 0u;
    }

    uint32_t slot_idx = sys->source_count + 1u;
    wui_tk_font_source *src = &sys->sources[sys->source_count];
    memset(src, 0, sizeof(*src));
    src->slot_index = slot_idx;
    src->generation = sys->next_generation++;
    if (sys->next_generation == 0u) {
        sys->next_generation = 1u;
    }
    src->role = role;
    src->flags = WUI_TK_FONT_SOURCE_MERGE;
    src->base_size_px = WUI_TK_FONT_DEFAULT_SIZE_PX;
    src->is_system_fallback = true;
    src->live = true;
    font_source_bind_face(src, blob, sf);

    if (!add_source_to_chain(&sys->roles[role], slot_idx, true)) {
        font_source_release_locked(sys, src);
        return 0u;
    }
    sys->source_count++;
    sys->shape_epoch++;
    return slot_idx;
}

static uint32_t open_system_fallback_source_locked(wui_tk_font_system *sys, uint32_t role,
                                                  uint32_t cp, uint32_t weight, bool italic) {
    if ((sys->sys_flags & WUI_TK_FONT_SYS_DISABLE_SYSTEM_FONTS) != 0u) {
        return 0u;
    }
    if (!sys->backend || !sys->backend->find_system_font || !sys->backend->open_memory_face) {
        return 0u;
    }
    uint64_t miss_key = font_fallback_miss_key(cp, weight, italic);
    if (*font_fallback_miss_slot(sys, miss_key) == miss_key) {
        return 0u;
    }

    char path_buf[4096];
    uint32_t face_index = 0u;
    if (!sys->backend->find_system_font(sys, cp, weight, italic, path_buf, sizeof(path_buf), &face_index)) {
        font_record_fallback_miss_locked(sys, miss_key, WUI_TK_ERR_NOT_FOUND);
        return 0u;
    }
    uint32_t idx = add_system_fallback_face_locked(sys, role, path_buf, face_index, cp, miss_key);
    if (idx != 0u && wui_tk_unicode_emoji_presentation(cp) && !sys->sources[idx - 1u].has_color) {
        /* The platform has no color face for this emoji, so later lookups accept any face. */
        font_record_fallback_miss_locked(sys, miss_key, WUI_TK_ERR_NOT_FOUND);
    }
    return idx;
}

/* Makes the platform's monospace family the first system fallback face of a monospace role.
 * find_system_font() receives only a code point and a style, so it returns the proportional
 * system font for the text that most needs a fixed pitch. */
static void open_monospace_fallback_source_locked(wui_tk_font_system *sys, uint32_t role,
                                                  uint32_t weight) {
    if ((sys->sys_flags & WUI_TK_FONT_SYS_DISABLE_SYSTEM_FONTS) != 0u ||
        !sys->backend || !sys->backend->find_family_font || !sys->backend->open_memory_face) {
        return;
    }
    /* UINT32_C(0x1FFFFF) fits the key but is not a code point, so no text records it. */
    uint64_t miss_key = font_fallback_miss_key(UINT32_C(0x1FFFFF), weight, false);
    if (*font_fallback_miss_slot(sys, miss_key) == miss_key) {
        return;
    }
    char path_buf[4096];
    uint32_t face_index = 0u;
    if (!sys->backend->find_family_font(sys, "monospace", weight, false, path_buf, sizeof(path_buf),
                                        &face_index)) {
        font_record_fallback_miss_locked(sys, miss_key, WUI_TK_ERR_NOT_FOUND);
        return;
    }
    (void)add_system_fallback_face_locked(sys, role, path_buf, face_index, 0u, miss_key);
}

enum chain_faces {
    CHAIN_EXPLICIT,     /* Attached faces and the faces of a family chain. */
    CHAIN_SYSTEM,       /* System fallback faces. */
    CHAIN_SYSTEM_COLOR, /* System fallback faces with color glyphs. */
};

static uint32_t check_chain_for_cp(const wui_tk_font_system *sys, uint32_t role, uint32_t cp,
                                   enum chain_faces faces) {
    const wui_tk_role_chain *chain = font_chain_at_const(sys, role);
    if (!chain || !sys->backend || !sys->backend->nominal_glyph) {
        return 0u;
    }
    const uint32_t *list = faces == CHAIN_EXPLICIT ? chain->source_indices : chain->sys_indices;
    uint32_t count = faces == CHAIN_EXPLICIT ? chain->source_count : chain->sys_count;

    for (uint32_t i = 0u; i < count; i++) {
        uint32_t idx = list[i];
        if (idx == 0u || idx > sys->source_count) {
            continue;
        }
        const wui_tk_font_source *src = &sys->sources[idx - 1u];
        if (!src->live || !src->be_face || (faces == CHAIN_SYSTEM_COLOR && !src->has_color)) {
            continue;
        }
        if (codepoint_is_excluded(src, cp)) {
            continue;
        }
        if (sys->backend->nominal_glyph(src->be_face, cp) != 0u) {
            return idx;
        }
    }
    return 0u;
}

uint32_t wui_tk_font_resolve_source_locked(wui_tk_font_system *sys, uint32_t role,
                                           uint32_t cp, uint32_t style_flags) {
    if (!sys) {
        return 0u;
    }
    if (role >= WUI_TK_FONT_ROLE_COUNT) {
        const wui_tk_font_dyn_chain *d = font_dyn_at_const(sys, role);
        if (!d) {
            return 0u;
        }
        if (wui_tk_icon_is_pua(cp)) {
            uint32_t icon_found = check_chain_for_cp(sys, WUI_TK_FONT_ICON, cp, CHAIN_EXPLICIT);
            if (icon_found != 0u) {
                return icon_found;
            }
        }
        uint32_t family_found = check_chain_for_cp(sys, role, cp, CHAIN_EXPLICIT);
        if (family_found != 0u) {
            return family_found;
        }
        return wui_tk_font_resolve_source_locked(sys, d->fallback_role, cp, style_flags);
    }

    /* Route Private Use Area icon code points to WUI_TK_FONT_ICON first so primary UI fonts
     * with overlapping PUA slots (such as Inter) never shadow Lucide icons. */
    if (wui_tk_icon_is_pua(cp)) {
        uint32_t icon_found = check_chain_for_cp(sys, WUI_TK_FONT_ICON, cp, CHAIN_EXPLICIT);
        if (icon_found != 0u) {
            return icon_found;
        }
    }

    uint32_t found = check_chain_for_cp(sys, role, cp, CHAIN_EXPLICIT);
    if (found != 0u) {
        return found;
    }

    /* Cross-role fallback chain for bold/mono roles without dedicated faces. */
    if (role == WUI_TK_FONT_BOLD) {
        found = check_chain_for_cp(sys, WUI_TK_FONT_REGULAR, cp, CHAIN_EXPLICIT);
        if (found != 0u) {
            return found;
        }
    } else if (role == WUI_TK_FONT_MONO_BOLD) {
        found = check_chain_for_cp(sys, WUI_TK_FONT_MONO, cp, CHAIN_EXPLICIT);
        if (found != 0u) {
            return found;
        }
        found = check_chain_for_cp(sys, WUI_TK_FONT_REGULAR, cp, CHAIN_EXPLICIT);
        if (found != 0u) {
            return found;
        }
    } else if (role == WUI_TK_FONT_MONO) {
        found = check_chain_for_cp(sys, WUI_TK_FONT_REGULAR, cp, CHAIN_EXPLICIT);
        if (found != 0u) {
            return found;
        }
    }

    /* System font fallback excludes Lucide PUA icons and whitespace/replacement chars. */
    if (!wui_tk_icon_is_pua(cp) && cp != (uint32_t)'\t' && cp != (uint32_t)'\n' &&
        cp != 0xFFFDu && sys->roles[role].system_fallback_enabled) {
        uint32_t weight = sys->roles[role].system_fallback_weight > 0u
            ? sys->roles[role].system_fallback_weight
            : ((role == WUI_TK_FONT_BOLD || role == WUI_TK_FONT_MONO_BOLD ||
                (style_flags & WUI_TK_GRID_BOLD) != 0u) ? 700u : 400u);
        if ((role == WUI_TK_FONT_MONO || role == WUI_TK_FONT_MONO_BOLD) &&
            sys->roles[role].sys_count == 0u) {
            open_monospace_fallback_source_locked(sys, role, weight);
        } else if ((role == WUI_TK_FONT_REGULAR || role == WUI_TK_FONT_BOLD) &&
                   sys->roles[role].sys_count == 0u && cp != (uint32_t)'H' &&
                   check_chain_for_cp(sys, role, (uint32_t)'H', CHAIN_EXPLICIT) == 0u &&
                   check_chain_for_cp(sys, WUI_TK_FONT_REGULAR, (uint32_t)'H', CHAIN_EXPLICIT) == 0u) {
            /* The first system face sets the metrics of a role without faces of its own. Take the
             * one for Latin text, so that they do not depend on which character came first. */
            (void)open_system_fallback_source_locked(sys, role, (uint32_t)'H', weight, false);
        }
        bool italic = (style_flags & WUI_TK_GRID_ITALIC) != 0u;
        if (wui_tk_unicode_emoji_presentation(cp)) {
            found = check_chain_for_cp(sys, role, cp, CHAIN_SYSTEM_COLOR);
            if (found == 0u) {
                found = open_system_fallback_source_locked(sys, role, cp, weight, italic);
            }
            if (found != 0u) {
                return found;
            }
        }
        found = check_chain_for_cp(sys, role, cp, CHAIN_SYSTEM);
        if (found != 0u) {
            return found;
        }
        found = open_system_fallback_source_locked(sys, role, cp, weight, italic);
        if (found != 0u) {
            return found;
        }
    }

    return 0u;
}

static void role_chain_clear_buckets(wui_tk_role_chain *chain) {
    for (uint32_t i = 0u; i < chain->bucket_count; i++) {
        free(chain->buckets[i].glyphs);
    }
    chain->bucket_count = 0u;
}

static void role_chain_destroy(wui_tk_role_chain *chain) {
    role_chain_clear_buckets(chain);
    free(chain->buckets);
    free(chain->source_indices);
    free(chain->sys_indices);
    memset(chain, 0, sizeof(*chain));
}

static void font_clear_all_buckets_locked(wui_tk_font_system *sys) {
    for (uint32_t r = 0u; r < WUI_TK_FONT_ROLE_COUNT; r++) {
        role_chain_clear_buckets(&sys->roles[r]);
    }
    if (sys->dyn_chains) {
        for (uint32_t i = 0u; i < WUI_TK_FONT_DYN_CHAIN_MAX; i++) {
            role_chain_clear_buckets(&sys->dyn_chains[i].chain);
        }
    }
}

static bool font_is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

static char font_ascii_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static bool font_ascii_ieq(const char *a, const char *b) {
    for (;; a++, b++) {
        if (font_ascii_lower(*a) != font_ascii_lower(*b)) {
            return false;
        }
        if (*a == '\0') {
            return true;
        }
    }
}

uint64_t wui_tk_font_family_hash(const char *name, size_t len) {
    if (!name) {
        return 0u;
    }
    size_t b = 0u;
    size_t e = len;
    while (b < e && font_is_space(name[b])) {
        b++;
    }
    while (e > b && font_is_space(name[e - 1u])) {
        e--;
    }
    if (b == e) {
        return 0u;
    }
    uint64_t h = WUI_TK_FNV1A64_BASIS;
    bool pending_space = false;
    for (size_t i = b; i < e; i++) {
        char c = name[i];
        if (font_is_space(c)) {
            pending_space = true;
            continue;
        }
        if (pending_space) {
            h ^= (uint64_t)(unsigned char)' ';
            h *= WUI_TK_FNV1A64_PRIME;
            pending_space = false;
        }
        h ^= (uint64_t)(unsigned char)font_ascii_lower(c);
        h *= WUI_TK_FNV1A64_PRIME;
    }
    return h != 0u ? h : 1u;
}

wui_tk_font_generic wui_tk_font_css_generic(const char *family) {
    static const struct {
        const char *name;
        wui_tk_font_generic generic;
    } k_generics[] = {
        { "serif", WUI_TK_FONT_GENERIC_SERIF },
        { "sans-serif", WUI_TK_FONT_GENERIC_SANS_SERIF },
        { "monospace", WUI_TK_FONT_GENERIC_MONOSPACE },
        { "cursive", WUI_TK_FONT_GENERIC_CURSIVE },
        { "fantasy", WUI_TK_FONT_GENERIC_FANTASY },
        { "system-ui", WUI_TK_FONT_GENERIC_SYSTEM_UI },
        { "ui-sans-serif", WUI_TK_FONT_GENERIC_SYSTEM_UI },
        { "ui-rounded", WUI_TK_FONT_GENERIC_SYSTEM_UI },
        { "ui-serif", WUI_TK_FONT_GENERIC_SERIF },
        { "ui-monospace", WUI_TK_FONT_GENERIC_MONOSPACE },
        { "fangsong", WUI_TK_FONT_GENERIC_SERIF },
        { "emoji", WUI_TK_FONT_GENERIC_EMOJI },
        { "math", WUI_TK_FONT_GENERIC_MATH },
    };
    if (!family) {
        return WUI_TK_FONT_GENERIC_NONE;
    }
    for (size_t i = 0u; i < sizeof(k_generics) / sizeof(k_generics[0]); i++) {
        if (font_ascii_ieq(family, k_generics[i].name)) {
            return k_generics[i].generic;
        }
    }
    return WUI_TK_FONT_GENERIC_NONE;
}

/* Separates the entries of a family chain key. A comma cannot serve: a quoted family name can
 * contain one, so the quoted name "Foo,Bar" and the two-entry list Foo,Bar would share a key.
 * font_family_list_next() rejects entries that contain this byte. */
#define FONT_FAMILY_KEY_SEP '\x1f'

/* Copies the next nonempty entry of the comma-separated CSS family list into name, removing
 * quotes, trimming surrounding whitespace, and collapsing interior whitespace runs to one
 * space, and advances *pos past the entry. Returns the entry length, 0 at the end of the
 * list, or SIZE_MAX for an entry that does not fit name_cap - 1 bytes or that contains
 * FONT_FAMILY_KEY_SEP. */
static size_t font_family_list_next(wui_tk_str list, size_t *pos, char *name, size_t name_cap) {
    const char *d = list.data;
    size_t n = list.len;
    if (!d || n == 0u) {
        *pos = n;
        return 0u;
    }
    size_t p = *pos;
    while (p < n) {
        while (p < n && (d[p] == ',' || font_is_space(d[p]))) {
            p++;
        }
        if (p >= n) {
            break;
        }
        char quote = '\0';
        if (d[p] == '"' || d[p] == '\'') {
            quote = d[p++];
        }
        size_t out = 0u;
        bool rejected = false;
        bool pending_space = false;
        while (p < n && (quote != '\0' ? d[p] != quote : d[p] != ',')) {
            char c = d[p++];
            if (c == FONT_FAMILY_KEY_SEP) {
                rejected = true;
                continue;
            }
            if (font_is_space(c)) {
                pending_space = out > 0u;
                continue;
            }
            size_t need = pending_space ? 2u : 1u;
            if (out + need >= name_cap) {
                rejected = true;
                continue;
            }
            if (pending_space) {
                name[out++] = ' ';
                pending_space = false;
            }
            name[out++] = c;
        }
        if (quote != '\0') {
            while (p < n && d[p] != ',') {
                p++;
            }
        }
        if (rejected) {
            *pos = p;
            return SIZE_MAX;
        }
        if (out > 0u) {
            name[out] = '\0';
            *pos = p;
            return out;
        }
    }
    *pos = p;
    return 0u;
}

/* Writes the normalized lookup key of a family list (lowercased entries joined by
 * FONT_FAMILY_KEY_SEP) to key and the number of entries that the key covers to *out_entries.
 * Entries past key_cap and entries that font_family_list_next() rejects are left out of both
 * the key and the family resolution. */
static size_t font_family_key(wui_tk_str list, char *key, size_t key_cap, uint32_t *out_entries) {
    char name[WUI_TK_FONT_FAMILY_NAME_MAX];
    size_t pos = 0u;
    size_t used = 0u;
    uint32_t entries = 0u;
    for (;;) {
        size_t len = font_family_list_next(list, &pos, name, sizeof(name));
        if (len == 0u) {
            break;
        }
        if (len == SIZE_MAX) {
            continue;
        }
        size_t need = len + (used > 0u ? 1u : 0u);
        if (used + need >= key_cap) {
            break;
        }
        if (used > 0u) {
            key[used++] = FONT_FAMILY_KEY_SEP;
        }
        for (size_t i = 0u; i < len; i++) {
            key[used++] = font_ascii_lower(name[i]);
        }
        entries++;
    }
    if (key_cap > 0u) {
        key[used] = '\0';
    }
    *out_entries = entries;
    return used;
}

static inline uint64_t font_hash_bytes_fast(uint64_t h, const uint8_t *bytes, uint32_t len) {
    uint32_t i = 0u;
    while (i + 8u <= len) {
        uint64_t v = 0u;
        memcpy(&v, bytes + i, 8u);
        h ^= v;
        h *= UINT64_C(0xBF58476D1CE4E5B9);
        h ^= h >> 31;
        i += 8u;
    }
    if (i + 4u <= len) {
        uint32_t v = 0u;
        memcpy(&v, bytes + i, 4u);
        h ^= (uint64_t)v;
        h *= UINT64_C(0x94D049BB133111EB);
        i += 4u;
    }
    while (i < len) {
        h ^= (uint64_t)bytes[i++];
        h *= WUI_TK_FNV1A64_PRIME;
    }
    return h;
}

static inline uint8_t cache_hash_tag(uint64_t h) {
    return (uint8_t)((h >> 56) | 1u);
}

static inline uint8_t plru4_touch(uint8_t bits, uint32_t way) {
    static const uint8_t clear_mask[4] = { 0x00u, 0x02u, 0x01u, 0x05u };
    static const uint8_t set_mask[4]   = { 0x03u, 0x01u, 0x04u, 0x00u };
    return (uint8_t)((bits & (uint8_t)~clear_mask[way]) | set_mask[way]);
}

static inline uint32_t plru4_victim(uint8_t bits) {
    if ((bits & 1u) == 0u) {
        return (bits & 2u) != 0u ? 1u : 0u;
    }
    return (bits & 4u) != 0u ? 3u : 2u;
}

#define WUI_TK_RUN_CACHE_SETS 2048u
#define WUI_TK_RUN_CACHE_WAYS 4u
#define WUI_TK_RUN_CACHE_SLOTS (WUI_TK_RUN_CACHE_SETS * WUI_TK_RUN_CACHE_WAYS)
#define WUI_TK_RUN_CACHE_KEY_POOL 262144u
#define WUI_TK_RUN_CACHE_GLYPH_POOL 131072u
#define WUI_TK_RUN_CACHE_MAX_GLYPHS 256u

typedef struct wui_tk_run_cache_slot {
    uint64_t hash;
    uint32_t key_off;
    uint32_t glyph_off;
    float size_px;
    float wrap_width;
    float line_height;
    float icon_y_offset;
    uint16_t key_len;
    uint16_t glyph_count;
    uint8_t chain;
} wui_tk_run_cache_slot;

/* Appending an R8 or RGBA8 bitmap leaves existing rectangles intact. Atlas resets
 * advance epoch, and each hit returns the current atlas and upload serials. */
typedef struct wui_tk_run_shape_cache {
    uint64_t epoch;
    uint64_t shape_epoch;
    uint32_t key_used;
    uint32_t glyph_used;
    uint8_t tags[WUI_TK_RUN_CACHE_SETS][WUI_TK_RUN_CACHE_WAYS];
    uint8_t lru_bits[WUI_TK_RUN_CACHE_SETS];
    wui_tk_run_cache_slot slots[WUI_TK_RUN_CACHE_SLOTS];
    uint8_t key_pool[WUI_TK_RUN_CACHE_KEY_POOL];
    wui_tk_font_run_glyph glyph_pool[WUI_TK_RUN_CACHE_GLYPH_POOL];
} wui_tk_run_shape_cache;

static inline uint32_t run_cache_f32_bits(float v) {
    if (v == 0.0f) {
        v = 0.0f;
    }
    uint32_t u = 0u;
    memcpy(&u, &v, sizeof(u));
    return u;
}

static uint64_t run_cache_hash(
    uint32_t chain, float size_px, float wrap_width, float line_height,
    float icon_y_offset, const uint8_t *bytes, uint32_t len) {
    uint64_t h = WUI_TK_FNV1A64_BASIS;
    h = wui_tk_hash64_step(h, chain);
    h = wui_tk_hash64_step(h, run_cache_f32_bits(size_px));
    h = wui_tk_hash64_step(h, run_cache_f32_bits(wrap_width));
    h = wui_tk_hash64_step(h, run_cache_f32_bits(line_height));
    h = wui_tk_hash64_step(h, run_cache_f32_bits(icon_y_offset));
    h = font_hash_bytes_fast(h, bytes, len);
    h ^= h >> 33;
    h *= UINT64_C(0xFF51AFD7ED558CCD);
    h ^= h >> 33;
    return h;
}

static void run_cache_reset(
    wui_tk_run_shape_cache *cache, uint64_t epoch, uint64_t shape_epoch) {
    cache->epoch = epoch;
    cache->shape_epoch = shape_epoch;
    cache->key_used = 0u;
    cache->glyph_used = 0u;
    memset(cache->tags, 0, sizeof(cache->tags));
    memset(cache->lru_bits, 0, sizeof(cache->lru_bits));
}

static void run_cache_purge_chain(wui_tk_run_shape_cache *cache, uint32_t chain) {
    if (!cache) {
        return;
    }
    for (uint32_t s = 0u; s < WUI_TK_RUN_CACHE_SETS; s++) {
        for (uint32_t w = 0u; w < WUI_TK_RUN_CACHE_WAYS; w++) {
            if (cache->tags[s][w] != 0u &&
                cache->slots[s * WUI_TK_RUN_CACHE_WAYS + w].chain == (uint8_t)chain) {
                cache->tags[s][w] = 0u;
            }
        }
    }
}

#define WUI_TK_MEASURE_CACHE_SETS 2048u
#define WUI_TK_MEASURE_CACHE_WAYS 4u
#define WUI_TK_MEASURE_CACHE_SLOTS (WUI_TK_MEASURE_CACHE_SETS * WUI_TK_MEASURE_CACHE_WAYS)
#define WUI_TK_MEASURE_CACHE_KEY_POOL 262144u
#define WUI_TK_MEASURE_CACHE_MAX_KEY_LEN 256u
#define WUI_TK_MEASURE_FLAG_SIMPLE_FIT    1u
#define WUI_TK_MEASURE_FLAG_MONOTONIC_FIT 2u

typedef struct wui_tk_measure_cache_slot {
    uint64_t hash;
    uint32_t key_off;
    int32_t size_key;
    float dpr;
    float wrap_width;
    float width;
    float height;
    float cap_center_y;
    uint32_t line_count;
    uint32_t glyph_count;
    uint16_t key_len;
    uint8_t chain;
    uint8_t flags;
} wui_tk_measure_cache_slot;

typedef struct wui_tk_measure_cache {
    uint64_t layout_epoch;
    uint64_t shape_epoch;
    uint32_t key_used;
    uint8_t tags[WUI_TK_MEASURE_CACHE_SETS][WUI_TK_MEASURE_CACHE_WAYS];
    uint8_t lru_bits[WUI_TK_MEASURE_CACHE_SETS];
    wui_tk_measure_cache_slot slots[WUI_TK_MEASURE_CACHE_SLOTS];
    uint8_t key_pool[WUI_TK_MEASURE_CACHE_KEY_POOL];
} wui_tk_measure_cache;

static inline int32_t font_size_key_of(float size_px) {
    float eff_size = clamp_size_px(size_px);
    int32_t size_key = (int32_t)lroundf(eff_size * 16.0f);
    return size_key < 16 ? 16 : size_key;
}

static uint64_t measure_cache_hash(
    uint32_t chain, int32_t size_key, float dpr, float wrap_width,
    const uint8_t *bytes, uint32_t len) {
    uint64_t h = WUI_TK_FNV1A64_BASIS;
    h = wui_tk_hash64_step(h, chain);
    h = wui_tk_hash64_step(h, (uint32_t)size_key);
    h = wui_tk_hash64_step(h, run_cache_f32_bits(dpr));
    h = wui_tk_hash64_step(h, run_cache_f32_bits(wrap_width));
    h = font_hash_bytes_fast(h, bytes, len);
    h ^= h >> 33;
    h *= UINT64_C(0xFF51AFD7ED558CCD);
    h ^= h >> 33;
    return h;
}

static void measure_cache_reset(
    wui_tk_measure_cache *cache, uint64_t layout_epoch, uint64_t shape_epoch) {
    cache->layout_epoch = layout_epoch;
    cache->shape_epoch = shape_epoch;
    cache->key_used = 0u;
    memset(cache->tags, 0, sizeof(cache->tags));
    memset(cache->lru_bits, 0, sizeof(cache->lru_bits));
}

static void measure_cache_purge_chain(wui_tk_measure_cache *cache, uint32_t chain) {
    if (!cache) {
        return;
    }
    for (uint32_t s = 0u; s < WUI_TK_MEASURE_CACHE_SETS; s++) {
        for (uint32_t w = 0u; w < WUI_TK_MEASURE_CACHE_WAYS; w++) {
            if (cache->tags[s][w] != 0u &&
                cache->slots[s * WUI_TK_MEASURE_CACHE_WAYS + w].chain == (uint8_t)chain) {
                cache->tags[s][w] = 0u;
            }
        }
    }
}

static const wui_tk_measure_cache_slot *measure_cache_lookup_locked(
    wui_tk_font_system *sys,
    uint32_t chain,
    int32_t size_key,
    float eff_dpr,
    float eff_wrap,
    wui_tk_str utf8,
    uint64_t *out_hash,
    uint32_t *out_set,
    uint8_t *out_tag) {
    wui_tk_measure_cache *cache = sys->measure_cache;
    if (!cache) {
        cache = (wui_tk_measure_cache *)calloc(1u, sizeof(*cache));
        if (!cache) {
            return NULL;
        }
        cache->layout_epoch = sys->layout_epoch;
        cache->shape_epoch = sys->shape_epoch;
        sys->measure_cache = cache;
    } else if (cache->layout_epoch != sys->layout_epoch ||
               cache->shape_epoch != sys->shape_epoch) {
        measure_cache_reset(cache, sys->layout_epoch, sys->shape_epoch);
    }
    uint64_t hash = measure_cache_hash(
        chain, size_key, eff_dpr, eff_wrap, (const uint8_t *)utf8.data, (uint32_t)utf8.len);
    uint32_t set = (uint32_t)(hash & (WUI_TK_MEASURE_CACHE_SETS - 1u));
    uint8_t tag = cache_hash_tag(hash);
    *out_hash = hash;
    *out_set = set;
    *out_tag = tag;
    const uint8_t *tags = cache->tags[set];
    uint32_t base = set * WUI_TK_MEASURE_CACHE_WAYS;
    for (uint32_t way = 0u; way < WUI_TK_MEASURE_CACHE_WAYS; way++) {
        if (tags[way] != tag) {
            continue;
        }
        const wui_tk_measure_cache_slot *sl = &cache->slots[base + way];
        if (sl->hash == hash &&
            sl->chain == (uint8_t)chain &&
            sl->size_key == size_key &&
            sl->key_len == (uint16_t)utf8.len &&
            sl->dpr == eff_dpr &&
            sl->wrap_width == eff_wrap &&
            memcmp(cache->key_pool + sl->key_off, utf8.data, utf8.len) == 0) {
            cache->lru_bits[set] = plru4_touch(cache->lru_bits[set], way);
            return sl;
        }
    }
    return NULL;
}

static void measure_cache_insert_locked(
    wui_tk_font_system *sys,
    uint32_t chain,
    int32_t size_key,
    float eff_dpr,
    float eff_wrap,
    wui_tk_str utf8,
    uint64_t hash,
    uint32_t set,
    uint8_t tag,
    const wui_tk_text_bounds *bounds,
    uint8_t fit_flags) {
    wui_tk_measure_cache *cache = sys->measure_cache;
    if (!cache) {
        return;
    }
    if (cache->layout_epoch != sys->layout_epoch || cache->shape_epoch != sys->shape_epoch) {
        measure_cache_reset(cache, sys->layout_epoch, sys->shape_epoch);
    }
    if (cache->key_used + (uint32_t)utf8.len > WUI_TK_MEASURE_CACHE_KEY_POOL) {
        measure_cache_reset(cache, sys->layout_epoch, sys->shape_epoch);
    }
    uint32_t way = WUI_TK_MEASURE_CACHE_WAYS;
    for (uint32_t w = 0u; w < WUI_TK_MEASURE_CACHE_WAYS; w++) {
        if (cache->tags[set][w] == 0u) {
            way = w;
            break;
        }
    }
    if (way == WUI_TK_MEASURE_CACHE_WAYS) {
        way = plru4_victim(cache->lru_bits[set]);
    }
    uint32_t key_off = cache->key_used;
    memcpy(cache->key_pool + key_off, utf8.data, utf8.len);
    cache->key_used = key_off + (uint32_t)utf8.len;

    wui_tk_measure_cache_slot *sl = &cache->slots[set * WUI_TK_MEASURE_CACHE_WAYS + way];
    sl->hash = hash;
    sl->key_off = key_off;
    sl->size_key = size_key;
    sl->dpr = eff_dpr;
    sl->wrap_width = eff_wrap;
    sl->width = bounds->width;
    sl->height = bounds->height;
    sl->cap_center_y = bounds->cap_center_y;
    sl->line_count = bounds->line_count;
    sl->glyph_count = bounds->glyph_count;
    sl->key_len = (uint16_t)utf8.len;
    sl->chain = (uint8_t)chain;
    sl->flags = fit_flags;
    cache->tags[set][way] = tag;
    cache->lru_bits[set] = plru4_touch(cache->lru_bits[set], way);
}

static void family_fast_purge_chain(wui_tk_font_system *sys, uint32_t chain) {
    for (uint32_t i = 0u; i < WUI_TK_FONT_FAMILY_FAST_SLOTS; i++) {
        if (sys->family_fast[i].valid && sys->family_fast[i].chain == chain) {
            sys->family_fast[i].valid = false;
        }
    }
}

static void family_fast_record(
    wui_tk_font_system *sys, wui_tk_str raw, uint32_t weight, bool italic,
    uint32_t fallback_role, uint32_t chain) {
    if (raw.len >= WUI_TK_FONT_FAMILY_KEY_MAX || (raw.len > 0u && !raw.data)) {
        return;
    }
    uint32_t slot = WUI_TK_FONT_FAMILY_FAST_SLOTS;
    for (uint32_t i = 0u; i < WUI_TK_FONT_FAMILY_FAST_SLOTS; i++) {
        if (!sys->family_fast[i].valid) {
            slot = i;
            break;
        }
    }
    if (slot == WUI_TK_FONT_FAMILY_FAST_SLOTS) {
        slot = sys->family_fast_next++ & (WUI_TK_FONT_FAMILY_FAST_SLOTS - 1u);
    }
    wui_tk_font_family_fast *e = &sys->family_fast[slot];
    e->chain = chain;
    e->weight = weight;
    e->fallback_role = fallback_role;
    e->raw_len = (uint16_t)raw.len;
    e->italic = italic;
    if (raw.len > 0u) {
        memcpy(e->raw, raw.data, raw.len);
    }
    e->raw[raw.len] = '\0';
    e->valid = true;
    sys->family_fast_mru = slot;
}

static void word_cache_purge_chain(wui_tk_word_shape_cache *cache, uint32_t chain) {
    if (!cache) {
        return;
    }
    for (uint32_t i = 0u; i < WUI_TK_WORD_CACHE_SLOTS; i++) {
        if (cache->slots[i].glyph_count > 0u && cache->slots[i].role == (uint8_t)chain) {
            memset(&cache->slots[i], 0, sizeof(cache->slots[i]));
        }
    }
}

static void font_dyn_source_unref_locked(wui_tk_font_system *sys, uint32_t idx) {
    if (idx == 0u || idx > sys->source_count) {
        return;
    }
    wui_tk_font_source *src = &sys->sources[idx - 1u];
    if (!src->live || !src->is_dynamic) {
        return;
    }
    if (src->dyn_refs > 1u) {
        src->dyn_refs--;
    } else {
        font_source_release_locked(sys, src);
    }
}

/* Dynamic sources reuse any dead slot. Role chains never resolve to a dynamic source and
 * every chain that stored a dead slot index either released it or was reset, so no cache
 * still keys an entry by the reused index. Appending stops at WUI_TK_FONT_SOURCE_SLOT_MAX so
 * dynamic slot indices fit the 8-bit word cache field. */
static wui_tk_font_source *font_alloc_dyn_source_locked(wui_tk_font_system *sys,
                                                        uint32_t *out_slot) {
    for (uint32_t i = 0u; i < sys->source_count; i++) {
        if (!sys->sources[i].live) {
            memset(&sys->sources[i], 0, sizeof(sys->sources[i]));
            *out_slot = i + 1u;
            return &sys->sources[i];
        }
    }
    if (sys->source_count >= WUI_TK_FONT_SOURCE_SLOT_MAX ||
        !WUI_TK_GROW(sys->sources, sys->source_cap, sys->source_count + 1u)) {
        return NULL;
    }
    wui_tk_font_source *src = &sys->sources[sys->source_count];
    memset(src, 0, sizeof(*src));
    *out_slot = sys->source_count + 1u;
    return src;
}

/* Returns the dynamic source of shared face sf, creating it on first use, and consumes one
 * caller reference on blob and on sf. Returns 0 when no slot is available. */
static uint32_t font_dyn_source_for_face_locked(wui_tk_font_system *sys, wui_tk_font_blob *blob,
                                                wui_tk_font_shared_face *sf) {
    for (uint32_t i = 0u; i < sys->source_count; i++) {
        wui_tk_font_source *src = &sys->sources[i];
        if (src->live && src->is_dynamic && src->shared_face == sf) {
            src->dyn_refs++;
            font_shared_face_release_locked(sys, sf);
            font_blob_release_locked(sys, blob);
            return i + 1u;
        }
    }
    uint32_t slot = 0u;
    wui_tk_font_source *src = font_alloc_dyn_source_locked(sys, &slot);
    if (!src) {
        font_shared_face_release_locked(sys, sf);
        font_blob_release_locked(sys, blob);
        return 0u;
    }
    src->slot_index = slot;
    src->generation = sys->next_generation++;
    if (sys->next_generation == 0u) {
        sys->next_generation = 1u;
    }
    src->role = (uint32_t)WUI_TK_FONT_REGULAR;
    src->base_size_px = WUI_TK_FONT_DEFAULT_SIZE_PX;
    src->is_dynamic = true;
    src->dyn_refs = 1u;
    src->live = true;
    font_source_bind_face(src, blob, sf);
    if (slot > sys->source_count) {
        sys->source_count = slot;
    }
    return slot;
}

/* Resolves one family name of a CSS list to a dynamic source: first among the faces that the
 * application attached (matched by family name, then by slant and nearest weight), then
 * through the platform family lookup. Generic families skip the attached faces. */
static uint32_t font_dyn_source_for_family_locked(wui_tk_font_system *sys, const char *name,
                                                  size_t len, uint32_t weight, bool italic) {
    if (wui_tk_font_css_generic(name) == WUI_TK_FONT_GENERIC_NONE) {
        uint64_t want = wui_tk_font_family_hash(name, len);
        const wui_tk_font_source *best = NULL;
        uint32_t best_score = UINT32_MAX;
        for (uint32_t i = 0u; i < sys->source_count; i++) {
            const wui_tk_font_source *src = &sys->sources[i];
            if (!src->live || src->is_dynamic || src->is_system_fallback || !src->shared_face ||
                src->family_hash != want) {
                continue;
            }
            uint32_t wdist = src->weight > weight ? src->weight - weight : weight - src->weight;
            uint32_t score = wdist + (src->is_italic != italic ? 10000u : 0u);
            if (score < best_score) {
                best_score = score;
                best = src;
            }
        }
        if (best) {
            wui_tk_font_shared_face *sf = best->shared_face;
            wui_tk_font_blob *blob = sf->blob;
            sf->refcount++;
            blob->refcount++;
            return font_dyn_source_for_face_locked(sys, blob, sf);
        }
    }
    if ((sys->sys_flags & WUI_TK_FONT_SYS_DISABLE_SYSTEM_FONTS) != 0u ||
        !sys->backend || !sys->backend->find_family_font || !sys->backend->open_memory_face) {
        return 0u;
    }
    char path_buf[4096];
    uint32_t face_index = 0u;
    if (!sys->backend->find_family_font(sys, name, weight, italic, path_buf, sizeof(path_buf),
                                        &face_index)) {
        return 0u;
    }
    wui_tk_font_blob *blob = NULL;
    if (font_acquire_file_blob_locked(sys, path_buf, &blob) != WUI_TK_OK) {
        return 0u;
    }
    wui_tk_font_shared_face *sf = NULL;
    if (font_acquire_shared_face_locked(sys, blob, face_index, &sf) != WUI_TK_OK) {
        font_blob_release_locked(sys, blob);
        return 0u;
    }
    return font_dyn_source_for_face_locked(sys, blob, sf);
}

static void font_dyn_chain_release_locked(wui_tk_font_system *sys, uint32_t dyn_index) {
    wui_tk_font_dyn_chain *d = &sys->dyn_chains[dyn_index];
    if (!d->live) {
        return;
    }
    uint32_t chain_id = WUI_TK_FONT_ROLE_COUNT + dyn_index;
    word_cache_purge_chain(sys->word_cache, chain_id);
    run_cache_purge_chain(sys->run_cache, chain_id);
    measure_cache_purge_chain(sys->measure_cache, chain_id);
    family_fast_purge_chain(sys, chain_id);
    for (uint32_t k = 0u; k < d->chain.source_count; k++) {
        font_dyn_source_unref_locked(sys, d->chain.source_indices[k]);
    }
    /* The chain keeps its index and bucket arrays so that a recycled chain does not
     * reallocate them. */
    role_chain_clear_buckets(&d->chain);
    d->chain.source_count = 0u;
    d->chain.sys_count = 0u;
    d->key_hash = 0u;
    d->key_len = 0u;
    d->key[0] = '\0';
    d->last_use = 0u;
    d->live = false;
}

static void font_dyn_chains_reset_locked(wui_tk_font_system *sys) {
    if (!sys->dyn_chains) {
        return;
    }
    for (uint32_t i = 0u; i < WUI_TK_FONT_DYN_CHAIN_MAX; i++) {
        font_dyn_chain_release_locked(sys, i);
    }
}

static void font_dyn_chain_resolve_locked(wui_tk_font_system *sys, wui_tk_font_dyn_chain *d,
                                          wui_tk_str list, uint32_t entries) {
    bool batched = (sys->sys_flags & WUI_TK_FONT_SYS_DISABLE_SYSTEM_FONTS) == 0u &&
                   entries > 0u && sys->backend &&
                   sys->backend->lookup_begin && sys->backend->lookup_end;
    if (batched) {
        sys->backend->lookup_begin(sys);
    }
    char name[WUI_TK_FONT_FAMILY_NAME_MAX];
    size_t pos = 0u;
    uint32_t seen = 0u;
    while (seen < entries && seen < WUI_TK_FONT_DYN_FAMILY_TRIES &&
           d->chain.source_count < WUI_TK_FONT_DYN_FACE_MAX) {
        size_t len = font_family_list_next(list, &pos, name, sizeof(name));
        if (len == 0u) {
            break;
        }
        if (len == SIZE_MAX) {
            continue;
        }
        seen++;
        uint32_t idx = font_dyn_source_for_family_locked(sys, name, len, d->weight, d->italic);
        if (idx == 0u) {
            continue;
        }
        bool dup = false;
        for (uint32_t k = 0u; k < d->chain.source_count; k++) {
            if (d->chain.source_indices[k] == idx) {
                dup = true;
                break;
            }
        }
        if (dup || !add_source_to_chain(&d->chain, idx, false)) {
            font_dyn_source_unref_locked(sys, idx);
        }
    }
    if (batched) {
        sys->backend->lookup_end(sys);
    }
}

static uint32_t font_role_for_desc(const wui_tk_font_desc *desc, uint32_t weight) {
    uint32_t role = desc->role < WUI_TK_FONT_ROLE_COUNT ? desc->role : (uint32_t)WUI_TK_FONT_REGULAR;
    if ((desc->flags & WUI_TK_FONT_DESC_MONOSPACE) != 0u && role == WUI_TK_FONT_REGULAR) {
        return weight >= 600u ? (uint32_t)WUI_TK_FONT_MONO_BOLD : (uint32_t)WUI_TK_FONT_MONO;
    }
    if (weight >= 600u && role == WUI_TK_FONT_REGULAR) {
        return (uint32_t)WUI_TK_FONT_BOLD;
    }
    if (weight >= 600u && role == WUI_TK_FONT_MONO) {
        return (uint32_t)WUI_TK_FONT_MONO_BOLD;
    }
    return role;
}

/* Returns the chain ID that serves desc: the role chain when desc names no family and no
 * italic slant, or else a cached family chain, creating it and evicting the least recently
 * used family chain on a miss. Falls back to the role chain when the chain table cannot be
 * allocated. A hit performs no allocation. */
static uint32_t font_chain_for_desc_locked(wui_tk_font_system *sys, const wui_tk_font_desc *desc) {
    if (!desc) {
        return (uint32_t)WUI_TK_FONT_REGULAR;
    }
    uint32_t weight = desc->weight > 0u ? (desc->weight > 1000u ? 1000u : desc->weight) : 400u;
    bool italic = (desc->flags & WUI_TK_FONT_DESC_ITALIC) != 0u;
    uint32_t role = font_role_for_desc(desc, weight);

    wui_tk_str family_list = wui_tk_str_is_empty(desc->family_list)
        ? wui_tk_str_from(NULL, 0u)
        : desc->family_list;
    if (family_list.len == 0u && !italic) {
        return role;
    }
    if (sys->dyn_chains && family_list.len < WUI_TK_FONT_FAMILY_KEY_MAX) {
        uint32_t mru = sys->family_fast_mru & (WUI_TK_FONT_FAMILY_FAST_SLOTS - 1u);
        const wui_tk_font_family_fast *first = &sys->family_fast[mru];
        if (first->valid && first->weight == weight && first->italic == italic &&
            first->fallback_role == role && first->raw_len == (uint16_t)family_list.len &&
            (first->raw_len == 0u || memcmp(first->raw, family_list.data, first->raw_len) == 0)) {
            wui_tk_font_dyn_chain *d = &sys->dyn_chains[first->chain - WUI_TK_FONT_ROLE_COUNT];
            if (d->live) {
                d->last_use = ++sys->dyn_clock;
                return first->chain;
            }
        }
        for (uint32_t i = 0u; i < WUI_TK_FONT_FAMILY_FAST_SLOTS; i++) {
            if (i == mru) {
                continue;
            }
            const wui_tk_font_family_fast *e = &sys->family_fast[i];
            if (e->valid && e->weight == weight && e->italic == italic &&
                e->fallback_role == role && e->raw_len == (uint16_t)family_list.len &&
                (e->raw_len == 0u || memcmp(e->raw, family_list.data, e->raw_len) == 0)) {
                wui_tk_font_dyn_chain *d = &sys->dyn_chains[e->chain - WUI_TK_FONT_ROLE_COUNT];
                if (d->live) {
                    d->last_use = ++sys->dyn_clock;
                    sys->family_fast_mru = i;
                    return e->chain;
                }
            }
        }
    }

    char key[WUI_TK_FONT_FAMILY_KEY_MAX];
    uint32_t entries = 0u;
    size_t key_len = font_family_key(family_list, key, sizeof(key), &entries);
    if (key_len == 0u && !italic) {
        return role;
    }
    uint64_t hash = WUI_TK_FNV1A64_BASIS;
    for (size_t i = 0u; i < key_len; i++) {
        hash ^= (uint64_t)(unsigned char)key[i];
        hash *= WUI_TK_FNV1A64_PRIME;
    }
    hash = wui_tk_hash64_step(hash, weight);
    hash = wui_tk_hash64_step(hash, italic ? 1u : 0u);
    hash = wui_tk_hash64_step(hash, role);

    if (sys->dyn_chains) {
        for (uint32_t i = 0u; i < WUI_TK_FONT_DYN_CHAIN_MAX; i++) {
            wui_tk_font_dyn_chain *d = &sys->dyn_chains[i];
            if (d->live && d->key_hash == hash && d->key_len == (uint32_t)key_len &&
                d->weight == weight && d->italic == italic && d->fallback_role == role &&
                memcmp(d->key, key, key_len) == 0) {
                d->last_use = ++sys->dyn_clock;
                uint32_t chain = WUI_TK_FONT_ROLE_COUNT + i;
                family_fast_record(sys, desc->family_list, weight, italic, role, chain);
                return chain;
            }
        }
    } else {
        sys->dyn_chains = (wui_tk_font_dyn_chain *)calloc(WUI_TK_FONT_DYN_CHAIN_MAX,
                                                         sizeof(*sys->dyn_chains));
        if (!sys->dyn_chains) {
            return role;
        }
    }

    uint32_t victim = 0u;
    for (uint32_t i = 0u; i < WUI_TK_FONT_DYN_CHAIN_MAX; i++) {
        const wui_tk_font_dyn_chain *d = &sys->dyn_chains[i];
        if (!d->live) {
            victim = i;
            break;
        }
        if (d->last_use < sys->dyn_chains[victim].last_use) {
            victim = i;
        }
    }
    font_dyn_chain_release_locked(sys, victim);

    wui_tk_font_dyn_chain *d = &sys->dyn_chains[victim];
    memcpy(d->key, key, key_len + 1u);
    d->key_len = (uint32_t)key_len;
    d->key_hash = hash;
    d->weight = weight;
    d->italic = italic;
    d->fallback_role = role;
    d->last_use = ++sys->dyn_clock;
    d->live = true;
    font_dyn_chain_resolve_locked(sys, d, desc->family_list, entries);
    uint32_t chain = WUI_TK_FONT_ROLE_COUNT + victim;
    family_fast_record(sys, desc->family_list, weight, italic, role, chain);
    return chain;
}

/* Returns the device pixel ratio that the measurement functions use for desc: its own ratio
 * when positive, or the ratio of sys otherwise. */
static float font_desc_dpr(const wui_tk_font_system *sys, const wui_tk_font_desc *desc) {
    return desc->device_pixel_ratio > 0.0f ? clamp_dpr(desc->device_pixel_ratio) : sys->dpr;
}

static void clear_all_sources_locked(wui_tk_font_system *sys) {
    font_dyn_chains_reset_locked(sys);
    font_clear_fallback_misses_locked(sys);
    wui_tk_grid_cache_clear(sys);
    for (uint32_t r = 0u; r < WUI_TK_FONT_ROLE_COUNT; r++) {
        role_chain_clear_buckets(&sys->roles[r]);
        sys->roles[r].source_count = 0u;
        sys->roles[r].sys_count = 0u;
        sys->roles[r].system_fallback_enabled = false;
    }
    for (uint32_t i = 0u; i < sys->source_count; i++) {
        font_source_release_locked(sys, &sys->sources[i]);
    }
    sys->source_count = 0u;
}

wui_tk_font_system *wui_tk_font_system_create(const wui_tk_font_system_desc *desc) {
    wui_tk_font_system *sys = (wui_tk_font_system *)calloc(1u, sizeof(*sys));
    if (!sys) {
        return NULL;
    }
    wui_tk_font_mutex_init(&sys->mutex);
    sys->session = desc ? desc->session : NULL;

#if defined(__APPLE__) && defined(WUI_TK_USE_CORETEXT)
    const wui_tk_font_backend *be = wui_tk_font_coretext_backend();
#else
    const wui_tk_font_backend *be = wui_tk_font_freetype_backend();
#endif
    if (!be || !be->init || !be->init(sys)) {
        wui_tk_font_mutex_destroy(&sys->mutex);
        free(sys);
        return NULL;
    }
    sys->backend = be;

    sys->dpr = clamp_dpr(desc ? desc->device_pixel_ratio : 1.0f);
    sys->sys_flags = desc ? desc->flags : 0u;
    sys->hint_style = desc ? desc->hint_style : (uint32_t)WUI_TK_FONT_HINT_AUTO;
    sys->aa_mode = desc ? desc->aa_mode : (uint32_t)WUI_TK_FONT_AA_AUTO;
    sys->epoch = 1u;
    sys->shape_epoch = 1u;
    sys->next_generation = 1u;
    atomic_init(&sys->grid_slots, NULL);
    atomic_init(&sys->parallel_mode, false);
    atomic_init(&sys->fallback_epoch, 0u);
    atomic_init(&sys->scan_started, false);
    atomic_init(&sys->scan_ready, false);
    atomic_init(&sys->scan_cancel, false);

    uint32_t init_sz = desc ? desc->initial_atlas_size : 0u;
    uint32_t max_sz = desc ? desc->max_atlas_size : 0u;
    bool enable_rgba8 = (sys->sys_flags & WUI_TK_FONT_SYS_DISABLE_RGBA8_ATLAS) == 0u;
    if (!wui_tk_atlas_init(&sys->atlas, init_sz, max_sz, enable_rgba8)) {
        be->destroy(sys);
        wui_tk_font_mutex_destroy(&sys->mutex);
        free(sys);
        return NULL;
    }
    return sys;
}

static void font_join_scan_thread(wui_tk_font_system *sys) {
    if (!sys) {
        return;
    }
    atomic_store_explicit(&sys->scan_cancel, true, memory_order_release);
#ifdef _WIN32
    if (sys->scan_thread != NULL) {
        WaitForSingleObject(sys->scan_thread, INFINITE);
        CloseHandle(sys->scan_thread);
        sys->scan_thread = NULL;
    }
#else
    if (sys->scan_thread_created) {
        (void)pthread_join(sys->scan_thread, NULL);
        sys->scan_thread_created = false;
    }
#endif
}

void wui_tk_font_system_destroy(wui_tk_font_system *sys) {
    if (!sys) {
        return;
    }
    font_join_scan_thread(sys);
    wui_tk_font_mutex_lock(&sys->mutex);
    clear_all_sources_locked(sys);
    wui_tk_grid_slot *grid_slots = atomic_exchange_explicit(
        &sys->grid_slots, NULL, memory_order_acq_rel);
    free(grid_slots);
    for (uint32_t r = 0u; r < WUI_TK_FONT_ROLE_COUNT; r++) {
        role_chain_destroy(&sys->roles[r]);
    }
    if (sys->dyn_chains) {
        for (uint32_t i = 0u; i < WUI_TK_FONT_DYN_CHAIN_MAX; i++) {
            role_chain_destroy(&sys->dyn_chains[i].chain);
        }
        free(sys->dyn_chains);
        sys->dyn_chains = NULL;
    }
    free(sys->sources);
    sys->sources = NULL;
    sys->source_cap = 0u;

    free(sys->scratch_shaped);
    free(sys->scratch_cps);
    free(sys->scratch_bytes);
    free(sys->scratch_faces);
    free(sys->scratch_word);
    free(sys->scratch_glyphs);
    free(sys->scratch_caret);
    free(sys->scratch_run);
    free(sys->word_cache);
    sys->word_cache = NULL;
    free(sys->run_cache);
    sys->run_cache = NULL;
    free(sys->measure_cache);
    sys->measure_cache = NULL;
    wui_tk_raster_bitmap_destroy(&sys->scratch_bm);
    wui_tk_atlas_destroy(&sys->atlas);

    if (sys->backend && sys->backend->destroy) {
        sys->backend->destroy(sys);
    }
    wui_tk_font_mutex_unlock(&sys->mutex);
    wui_tk_font_mutex_destroy(&sys->mutex);
    free(sys);
}

void wui_tk_font_system_clear(wui_tk_font_system *sys) {
    if (!sys) {
        return;
    }
    wui_tk_font_mutex_lock(&sys->mutex);
    clear_all_sources_locked(sys);
    wui_tk_atlas_reset(&sys->atlas);
    sys->epoch++;
    sys->shape_epoch++;
    sys->layout_epoch++;
    wui_tk_font_mutex_unlock(&sys->mutex);
}

void wui_tk_font_system_set_dpr(wui_tk_font_system *sys, float dpr) {
    if (!sys) {
        return;
    }
    float clamped = clamp_dpr(dpr);
    wui_tk_font_mutex_lock(&sys->mutex);
    if (fabsf(clamped - sys->dpr) > 1e-4f) {
        sys->dpr = clamped;
        wui_tk_grid_cache_clear(sys);
        /* Resetting the atlas invalidates every baked glyph. Dropping the buckets of every
         * ratio also bounds the cached metrics to the ratios used since the last switch, and
         * measurement does not change, because a dropped bucket computes the same metrics
         * again from its own ratio. */
        font_clear_all_buckets_locked(sys);
        wui_tk_atlas_reset(&sys->atlas);
        sys->epoch++;
    }
    wui_tk_font_mutex_unlock(&sys->mutex);
}

float wui_tk_font_system_get_dpr(const wui_tk_font_system *sys) {
    return sys ? sys->dpr : 1.0f;
}

uint64_t wui_tk_font_system_epoch(const wui_tk_font_system *sys) {
    return sys ? sys->epoch : 0u;
}

uint64_t wui_tk_font_system_layout_epoch(const wui_tk_font_system *sys) {
    return sys ? sys->layout_epoch : 0u;
}

void wui_tk_font_set_hint_style(wui_tk_font_system *sys, wui_tk_font_hint_style hint) {
    if (!sys) {
        return;
    }
    wui_tk_font_mutex_lock(&sys->mutex);
    if (sys->hint_style != (uint32_t)hint) {
        sys->hint_style = (uint32_t)hint;
        wui_tk_grid_cache_clear(sys);
        font_clear_all_buckets_locked(sys);
        wui_tk_atlas_reset(&sys->atlas);
        sys->epoch++;
        /* Hinting rounds glyph advances, which text measurement sums. */
        sys->layout_epoch++;
    }
    wui_tk_font_mutex_unlock(&sys->mutex);
}

void wui_tk_font_set_aa_mode(wui_tk_font_system *sys, wui_tk_font_aa_mode aa) {
    if (!sys) {
        return;
    }
    wui_tk_font_mutex_lock(&sys->mutex);
    if (sys->aa_mode != (uint32_t)aa) {
        sys->aa_mode = (uint32_t)aa;
        wui_tk_grid_cache_clear(sys);
        font_clear_all_buckets_locked(sys);
        wui_tk_atlas_reset(&sys->atlas);
        sys->epoch++;
        /* The antialiasing mode selects the hinting target, which can round advances. */
        sys->layout_epoch++;
    }
    wui_tk_font_mutex_unlock(&sys->mutex);
}

/* Registers blob (consuming one caller reference on blob) as a source under role.
 * Caller holds sys->mutex. */
static wui_tk_status font_register_blob_locked(
    wui_tk_font_system *sys,
    uint32_t role,
    wui_tk_font_blob *blob,
    const wui_tk_font_source_desc *desc,
    wui_tk_font_face *out_face) {
    if (out_face) {
        *out_face = wui_tk_font_face_nil();
    }
    if (!sys || role >= WUI_TK_FONT_ROLE_COUNT || !blob) {
        font_blob_release_locked(sys, blob);
        return WUI_TK_ERR_INVALID_ARG;
    }

    uint32_t flags = desc ? desc->flags : 0u;
    uint32_t face_index = desc ? desc->face_index : 0u;
    wui_tk_codepoint_range *excl_copy = NULL;
    uint32_t excl_count = 0u;
    if (desc && desc->exclude_ranges && desc->exclude_range_count > 0u) {
        if (desc->exclude_range_count > 0x7FFFFFFFu / (uint32_t)sizeof(wui_tk_codepoint_range)) {
            font_blob_release_locked(sys, blob);
            return WUI_TK_ERR_OVERFLOW;
        }
        excl_copy = (wui_tk_codepoint_range *)malloc(
            (size_t)desc->exclude_range_count * sizeof(wui_tk_codepoint_range));
        if (!excl_copy) {
            font_blob_release_locked(sys, blob);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        memcpy(excl_copy, desc->exclude_ranges,
               (size_t)desc->exclude_range_count * sizeof(wui_tk_codepoint_range));
        excl_count = desc->exclude_range_count;
    }

    wui_tk_font_shared_face *sf = NULL;
    wui_tk_status fst = font_acquire_shared_face_locked(sys, blob, face_index, &sf);
    if (fst != WUI_TK_OK) {
        free(excl_copy);
        font_blob_release_locked(sys, blob);
        return fst;
    }

    if (!WUI_TK_GROW(sys->sources, sys->source_cap, sys->source_count + 1u)) {
        free(excl_copy);
        font_shared_face_release_locked(sys, sf);
        font_blob_release_locked(sys, blob);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    wui_tk_role_chain *chain = &sys->roles[role];
    bool is_primary = (flags & WUI_TK_FONT_SOURCE_MERGE) == 0u || chain->source_count == 0u;
    uint32_t need_chain_cap = is_primary ? 1u : (chain->source_count + 1u);
    if (!WUI_TK_GROW(chain->source_indices, chain->source_cap, need_chain_cap)) {
        free(excl_copy);
        font_shared_face_release_locked(sys, sf);
        font_blob_release_locked(sys, blob);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    uint32_t slot_idx = sys->source_count + 1u;
    wui_tk_font_source *src = &sys->sources[sys->source_count];
    memset(src, 0, sizeof(*src));
    src->slot_index = slot_idx;
    src->generation = sys->next_generation++;
    if (sys->next_generation == 0u) {
        sys->next_generation = 1u;
    }
    src->role = role;
    src->flags = flags;
    src->base_size_px = (desc && desc->base_size_px > 0.0f)
        ? desc->base_size_px
        : WUI_TK_FONT_DEFAULT_SIZE_PX;
    src->glyph_offset = desc ? desc->glyph_offset : wui_tk_vec2f_make(0.0f, 0.0f);
    src->exclude_ranges = excl_copy;
    src->exclude_range_count = excl_count;
    src->live = true;
    font_source_bind_face(src, blob, sf);

    if (is_primary) {
        src->flags &= ~(uint32_t)WUI_TK_FONT_SOURCE_MERGE;
        for (uint32_t i = 0u; i < chain->source_count; i++) {
            uint32_t old_idx = chain->source_indices[i];
            if (old_idx > 0u && old_idx <= sys->source_count) {
                font_source_release_locked(sys, &sys->sources[old_idx - 1u]);
            }
        }
        chain->source_count = 0u;
    }

    chain->source_indices[chain->source_count++] = slot_idx;
    sys->source_count++;
    /* Other roles fall back to this one for their primary face and its metrics. */
    font_clear_all_buckets_locked(sys);
    wui_tk_grid_cache_clear(sys);
    /* A new face can satisfy a family that a cached family chain resolved elsewhere, and a
     * replaced role face can serve as a family chain's fallback, so family chains resolve
     * again on next use. */
    font_dyn_chains_reset_locked(sys);
    font_clear_fallback_misses_locked(sys);
    sys->epoch++;
    sys->shape_epoch++;
    sys->layout_epoch++;

    if (out_face) {
        out_face->index = src->slot_index;
        out_face->generation = src->generation;
    }
    return WUI_TK_OK;
}

wui_tk_status wui_tk_font_add_bytes(
    wui_tk_font_system *sys,
    uint32_t role,
    wui_tk_bytes ttf_bytes,
    const wui_tk_font_source_desc *desc,
    wui_tk_font_face *out_face) {
    if (out_face) {
        *out_face = wui_tk_font_face_nil();
    }
    if (!sys || role >= WUI_TK_FONT_ROLE_COUNT || wui_tk_bytes_is_empty(ttf_bytes)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    bool borrow = desc != NULL && (desc->flags & WUI_TK_FONT_SOURCE_BORROW_BYTES) != 0u;
    uint8_t *copy = NULL;
    if (!borrow) {
        copy = (uint8_t *)malloc(ttf_bytes.len);
        if (!copy) {
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        memcpy(copy, ttf_bytes.data, ttf_bytes.len);
    }

    wui_tk_font_mutex_lock(&sys->mutex);
    wui_tk_font_blob *blob = NULL;
    wui_tk_status st = borrow
        ? font_acquire_borrowed_blob_locked(sys, ttf_bytes.data, ttf_bytes.len, &blob)
        : font_acquire_heap_blob_locked(sys, copy, ttf_bytes.len, &blob);
    if (st == WUI_TK_OK) {
        st = font_register_blob_locked(sys, role, blob, desc, out_face);
    }
    wui_tk_font_mutex_unlock(&sys->mutex);
    return st;
}

wui_tk_status wui_tk_font_add_file(
    wui_tk_font_system *sys,
    uint32_t role,
    wui_tk_str path,
    const wui_tk_font_source_desc *desc,
    wui_tk_font_face *out_face) {
    if (out_face) {
        *out_face = wui_tk_font_face_nil();
    }
    if (!sys || role >= WUI_TK_FONT_ROLE_COUNT || wui_tk_str_is_empty(path)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (path.len > SIZE_MAX - 1u) {
        return WUI_TK_ERR_OVERFLOW;
    }
    char *cpath = (char *)malloc(path.len + 1u);
    if (!cpath) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    memcpy(cpath, path.data, path.len);
    cpath[path.len] = '\0';

    wui_tk_font_mutex_lock(&sys->mutex);
    wui_tk_font_blob *blob = NULL;
    wui_tk_status st = font_acquire_file_blob_locked(sys, cpath, &blob);
    if (st == WUI_TK_OK) {
        st = font_register_blob_locked(sys, role, blob, desc, out_face);
    }
    wui_tk_font_mutex_unlock(&sys->mutex);
    free(cpath);
    return st;
}

wui_tk_status wui_tk_font_enable_system_fallback(wui_tk_font_system *sys, uint32_t role, uint32_t weight) {
    if (!sys || role >= WUI_TK_FONT_ROLE_COUNT) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_font_mutex_lock(&sys->mutex);
    sys->roles[role].system_fallback_enabled = true;
    sys->roles[role].system_fallback_weight = weight > 0u ? weight : 400u;
    sys->epoch++;
    sys->shape_epoch++;
    sys->layout_epoch++;
    wui_tk_font_mutex_unlock(&sys->mutex);
    return WUI_TK_OK;
}

bool wui_tk_font_has_face(const wui_tk_font_system *sys, uint32_t role) {
    if (!sys || role >= WUI_TK_FONT_ROLE_COUNT) {
        return false;
    }
    return sys->roles[role].source_count > 0u;
}

bool wui_tk_font_face_is_valid(const wui_tk_font_system *sys, wui_tk_font_face face) {
    if (!sys || wui_tk_font_face_is_nil(face) || face.index > sys->source_count) {
        return false;
    }
    const wui_tk_font_source *src = &sys->sources[face.index - 1u];
    return src->live && src->generation == face.generation;
}

wui_tk_status wui_tk_font_get_metrics(wui_tk_font_system *sys, uint32_t role, float size_px,
                                      wui_tk_font_metrics *out_metrics) {
    if (!sys || !out_metrics || role >= WUI_TK_FONT_ROLE_COUNT) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_font_mutex_lock(&sys->mutex);
    wui_tk_size_bucket *bucket = wui_tk_font_ensure_bucket_locked(sys, role, size_px, sys->dpr);
    if (!bucket) {
        wui_tk_font_mutex_unlock(&sys->mutex);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    *out_metrics = bucket->metrics;
    wui_tk_font_mutex_unlock(&sys->mutex);
    return WUI_TK_OK;
}

wui_tk_status wui_tk_font_get_metrics_desc(wui_tk_font_system *sys, const wui_tk_font_desc *desc,
                                           wui_tk_font_metrics *out_metrics) {
    if (!sys || !desc || !out_metrics) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_font_mutex_lock(&sys->mutex);
    uint32_t chain = font_chain_for_desc_locked(sys, desc);
    wui_tk_size_bucket *bucket = wui_tk_font_ensure_bucket_locked(sys, chain, desc->size_px,
                                                                  font_desc_dpr(sys, desc));
    if (!bucket) {
        wui_tk_font_mutex_unlock(&sys->mutex);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    *out_metrics = bucket->metrics;
    wui_tk_font_mutex_unlock(&sys->mutex);
    return WUI_TK_OK;
}

void wui_tk_font_reset_family_chains(wui_tk_font_system *sys) {
    if (!sys) {
        return;
    }
    wui_tk_font_mutex_lock(&sys->mutex);
    bool any_live = false;
    for (uint32_t i = 0u; sys->dyn_chains && i < WUI_TK_FONT_DYN_CHAIN_MAX; i++) {
        any_live = any_live || sys->dyn_chains[i].live;
    }
    if (any_live) {
        font_dyn_chains_reset_locked(sys);
        sys->epoch++;
        sys->layout_epoch++;
    }
    /* The platform family set that a recorded system fallback miss queried has changed. */
    font_clear_fallback_misses_locked(sys);
    wui_tk_font_mutex_unlock(&sys->mutex);
}

float wui_tk_font_cap_center(wui_tk_font_system *sys, uint32_t role, float size_px) {
    float eff_size = size_px > 0.0f ? size_px : WUI_TK_FONT_DEFAULT_SIZE_PX;
    if (!sys || role >= WUI_TK_FONT_ROLE_COUNT) {
        return eff_size * 0.5f;
    }
    wui_tk_font_mutex_lock(&sys->mutex);
    wui_tk_size_bucket *bucket = wui_tk_font_ensure_bucket_locked(sys, role, eff_size, sys->dpr);
    float center = bucket ? bucket->cap_center : (eff_size * 0.5f);
    wui_tk_font_mutex_unlock(&sys->mutex);
    return center;
}

float wui_tk_font_baseline(wui_tk_font_system *sys, uint32_t role, float size_px) {
    float eff_size = size_px > 0.0f ? size_px : WUI_TK_FONT_DEFAULT_SIZE_PX;
    if (!sys || role >= WUI_TK_FONT_ROLE_COUNT) {
        return floorf(eff_size * 0.8f + 0.5f);
    }
    wui_tk_font_mutex_lock(&sys->mutex);
    wui_tk_size_bucket *bucket = wui_tk_font_ensure_bucket_locked(sys, role, eff_size, sys->dpr);
    float base = bucket ? bucket->primary_baseline : floorf(eff_size * 0.8f + 0.5f);
    wui_tk_font_mutex_unlock(&sys->mutex);
    return base;
}

static uint32_t decode_utf8_stream_locked(
    wui_tk_font_system *sys, wui_tk_str utf8, bool *out_has_cr) {
    if (out_has_cr) {
        *out_has_cr = false;
    }
    if (wui_tk_str_is_empty(utf8)) {
        return 0u;
    }
    if (utf8.len >= (size_t)UINT32_MAX) {
        return UINT32_MAX;
    }
    uint32_t max_cps = (uint32_t)utf8.len;
    if (!WUI_TK_GROW(sys->scratch_cps, sys->scratch_cps_cap, max_cps) ||
        !WUI_TK_GROW(sys->scratch_bytes, sys->scratch_bytes_cap, max_cps) ||
        !WUI_TK_GROW(sys->scratch_faces, sys->scratch_faces_cap, max_cps)) {
        return UINT32_MAX;
    }
    uint32_t *cps = sys->scratch_cps;
    uint32_t *bytes = sys->scratch_bytes;
    uint32_t *faces = sys->scratch_faces;
    const uint8_t *data = (const uint8_t *)utf8.data;
    size_t len = utf8.len;
    bool has_cr = false;
    uint32_t count = 0u;
    size_t pos = 0u;
    while (pos < len) {
        uint8_t b = data[pos];
        if (b < 0x80u) {
            if (b != (uint8_t)'\r') {
                cps[count] = (uint32_t)b;
                bytes[count] = (uint32_t)pos;
                faces[count] = 0u;
                count++;
            } else {
                has_cr = true;
            }
            pos++;
            continue;
        }
        uint32_t cp = 0u;
        int n = wui_tk_utf8_decode_one(wui_tk_str_slice(utf8, pos, len), &cp);
        if (n <= 0) {
            cp = 0xFFFDu;
            n = 1;
        }
        if (cp != (uint32_t)'\r') {
            cps[count] = cp;
            bytes[count] = (uint32_t)pos;
            faces[count] = 0u;
            count++;
        } else {
            has_cr = true;
        }
        pos += (size_t)n;
    }
    if (out_has_cr) {
        *out_has_cr = has_cr;
    }
    return count;
}

static bool cp_joins_previous(uint32_t cp) {
    return cp == 0x200Du || (cp >= 0xFE00u && cp <= 0xFE0Fu) ||
           wui_tk_unicode_width(cp) == 0;
}

typedef enum font_layout_mode {
    LAYOUT_MEASURE_ONLY = 0,
    LAYOUT_SCRATCH_METRICS = 1,
    LAYOUT_SCRATCH_BAKED = 2,
    LAYOUT_OUT_BUFFER = 3
} font_layout_mode;

typedef struct layout_emit_ctx {
    wui_tk_font_system *sys;
    font_layout_mode mode;
    wui_tk_shaped_glyph *out_glyphs;
    uint32_t out_cap;
    uint32_t total_count;
    float ink_min_x;
    float ink_min_y;
    float ink_max_x;
    float ink_max_y;
    bool has_ink;
} layout_emit_ctx;

static bool layout_emit_glyph(layout_emit_ctx *ctx, const wui_tk_shaped_glyph *g) {
    if (ctx->mode == LAYOUT_SCRATCH_BAKED || ctx->mode == LAYOUT_SCRATCH_METRICS) {
        wui_tk_font_system *sys = ctx->sys;
        if (!WUI_TK_GROW(sys->scratch_glyphs, sys->scratch_glyphs_cap, ctx->total_count + 1u)) {
            return false;
        }
        sys->scratch_glyphs[ctx->total_count] = *g;
    } else if (ctx->mode == LAYOUT_OUT_BUFFER && ctx->out_glyphs && ctx->total_count < ctx->out_cap) {
        ctx->out_glyphs[ctx->total_count] = *g;
    }
    ctx->total_count++;

    if (ctx->mode != LAYOUT_MEASURE_ONLY && ctx->mode != LAYOUT_SCRATCH_METRICS &&
        (g->flags & WUI_TK_GLYPH_VISIBLE) != 0u && !wui_tk_rect2f_is_empty(g->local_ink)) {
        float iminx = g->quad.x + g->local_ink.x;
        float iminy = g->quad.y + g->local_ink.y;
        float imaxx = iminx + g->local_ink.width;
        float imaxy = iminy + g->local_ink.height;
        if (!ctx->has_ink) {
            ctx->ink_min_x = iminx;
            ctx->ink_min_y = iminy;
            ctx->ink_max_x = imaxx;
            ctx->ink_max_y = imaxy;
            ctx->has_ink = true;
        } else {
            if (iminx < ctx->ink_min_x) ctx->ink_min_x = iminx;
            if (iminy < ctx->ink_min_y) ctx->ink_min_y = iminy;
            if (imaxx > ctx->ink_max_x) ctx->ink_max_x = imaxx;
            if (imaxy > ctx->ink_max_y) ctx->ink_max_y = imaxy;
        }
    }
    return true;
}

static void bucket_ensure_space_locked(
    wui_tk_font_system *sys, uint32_t role, wui_tk_size_bucket *bucket) {
    if (bucket->space_advance_ready) {
        return;
    }
    float space_adv = bucket->scaled_size_px * 0.28f;
    uint32_t space_src = wui_tk_font_resolve_source_locked(sys, role, (uint32_t)' ', 0u);
    uint32_t space_gid = (uint32_t)' ';
    wui_tk_font_face space_face = wui_tk_font_face_nil();

    if (space_src > 0u && space_src <= sys->source_count) {
        const wui_tk_font_source *src = &sys->sources[space_src - 1u];
        space_face.index = src->slot_index;
        space_face.generation = src->generation;
        if (sys->backend && sys->backend->nominal_glyph) {
            space_gid = sys->backend->nominal_glyph(src->be_face, (uint32_t)' ');
        }
        if (space_gid != 0u && sys->backend && sys->backend->shape_run) {
            uint32_t sp_cp = (uint32_t)' ';
            wui_tk_be_shaped_glyph sg = {0};
            uint32_t sc = 0u;
            if (sys->backend->shape_run(sys, src->be_face, &sp_cp, 1u, 0u, false, &sg, 1u, &sc) &&
                sc > 0u) {
                float unit_scale = wui_tk_font_unit_scale(sys, role, src, bucket->scaled_size_px);
                float layout_scale = unit_scale * (float)src->units_per_em /
                                     (float)WUI_TK_FONT_REF_SIZE_PX;
                float adv = ((float)sg.x_advance_26 / 64.0f) * layout_scale;
                if (adv > 0.0f) {
                    space_adv = adv;
                }
            }
        } else if (space_gid == 0u) {
            space_adv = bucket->scaled_size_px * 0.5f;
        }
    } else {
        wui_tk_font_metrics m5x7;
        wui_tk_font5x7_metrics(bucket->scaled_size_px, bucket->dpr, &m5x7);
        if (m5x7.cell_width_px > 0.0f) {
            space_adv = m5x7.cell_width_px;
        }
    }

    bucket->space_advance_px = space_adv;
    bucket->space_source_idx = space_src;
    bucket->space_glyph_index = space_gid;
    bucket->space_face = space_face;
    bucket->space_advance_ready = true;
}

static uint64_t word_cache_hash(uint32_t role, const uint8_t *bytes, uint32_t len) {
    uint64_t h = WUI_TK_FNV1A64_BASIS ^ (uint64_t)role;
    h *= WUI_TK_FNV1A64_PRIME;
    h = font_hash_bytes_fast(h, bytes, len);
    h ^= h >> 33;
    h *= UINT64_C(0xFF51AFD7ED558CCD);
    h ^= h >> 33;
    return h;
}

static void word_cache_reset(wui_tk_word_shape_cache *cache, uint64_t shape_epoch, bool clear_seen) {
    cache->shape_epoch = shape_epoch;
    cache->key_used = 0u;
    cache->glyph_used = 0u;
    memset(cache->slots, 0, sizeof(cache->slots));
    memset(cache->lru_bits, 0, sizeof(cache->lru_bits));
    if (clear_seen) {
        memset(cache->seen_tag, 0, sizeof(cache->seen_tag));
    }
}

static bool shape_word_range_locked(
    wui_tk_font_system *sys, uint32_t role, wui_tk_size_bucket *bucket,
    wui_tk_str utf8, uint32_t total_cp_count, bool has_cr,
    uint32_t start, uint32_t end, uint32_t *out_tmp_count) {
    uint32_t tmp_count = 0u;
    *out_tmp_count = 0u;

    uint32_t cp_count = end - start;
    uint32_t byte_start = sys->scratch_bytes[start];
    uint32_t byte_end = (end < total_cp_count) ? sys->scratch_bytes[end] : (uint32_t)utf8.len;
    uint32_t key_len = byte_end > byte_start ? (byte_end - byte_start) : 0u;
    const uint8_t *word_bytes = (const uint8_t *)utf8.data + byte_start;
    bool cache_eligible = cp_count > 0u && cp_count <= WUI_TK_WORD_CACHE_MAX_CPS &&
                          key_len > 0u && key_len <= WUI_TK_WORD_CACHE_MAX_KEY_LEN &&
                          role < WUI_TK_FONT_CHAIN_COUNT;
    if (cache_eligible && has_cr && memchr(word_bytes, '\r', key_len) != NULL) {
        cache_eligible = false;
    }

    wui_tk_word_shape_cache *cache = NULL;
    uint64_t hash = 0u;
    uint32_t set_idx = 0u;
    uint32_t slot_base = 0u;

    if (cache_eligible) {
        cache = sys->word_cache;
        if (!cache) {
            cache = (wui_tk_word_shape_cache *)calloc(1u, sizeof(*cache));
            if (cache) {
                cache->shape_epoch = sys->shape_epoch;
                sys->word_cache = cache;
            }
        }
        if (cache) {
            if (cache->shape_epoch != sys->shape_epoch) {
                word_cache_reset(cache, sys->shape_epoch, true);
            }
            hash = word_cache_hash(role, word_bytes, key_len);
            set_idx = (uint32_t)(hash & (WUI_TK_WORD_CACHE_SETS - 1u));
            slot_base = set_idx * WUI_TK_WORD_CACHE_WAYS;
            for (uint32_t way = 0u; way < WUI_TK_WORD_CACHE_WAYS; way++) {
                const wui_tk_word_cache_slot *sl = &cache->slots[slot_base + way];
                if (sl->glyph_count > 0u &&
                    sl->hash == hash &&
                    sl->role == (uint8_t)role &&
                    sl->key_len == (uint8_t)key_len &&
                    sl->cp_count == (uint8_t)cp_count &&
                    memcmp(cache->key_pool + sl->key_off, word_bytes, key_len) == 0) {
                    uint32_t gn = (uint32_t)sl->glyph_count;
                    if (!WUI_TK_GROW(sys->scratch_word, sys->scratch_word_cap, gn)) {
                        return false;
                    }
                    cache->lru_bits[set_idx] = (uint8_t)(way ^ 1u);
                    cache->hit_count++;
                    const wui_tk_word_cache_glyph *cg = cache->glyph_pool + sl->glyph_off;
                    wui_tk_word_glyph_tmp *dst = sys->scratch_word;
                    uint32_t last_src_idx = 0u;
                    float layout_scale = 0.0f;
                    for (uint32_t k = 0u; k < gn; k++) {
                        uint32_t src_idx = (uint32_t)cg[k].source_idx;
                        if (src_idx != last_src_idx) {
                            const wui_tk_font_source *src = &sys->sources[src_idx - 1u];
                            float unit_scale = wui_tk_font_unit_scale(
                                sys, role, src, bucket->scaled_size_px);
                            layout_scale = unit_scale * (float)src->units_per_em /
                                           (float)WUI_TK_FONT_REF_SIZE_PX;
                            last_src_idx = src_idx;
                        }
                        uint32_t cp_rel = (uint32_t)(cg[k].rel_and_flags & 0x7Fu);
                        uint32_t cp_idx = start + (cp_rel < cp_count ? cp_rel : 0u);
                        wui_tk_word_glyph_tmp *wt = &dst[k];
                        wt->source_idx = src_idx;
                        wt->glyph_index = (uint32_t)cg[k].glyph_index;
                        wt->codepoint = sys->scratch_cps[cp_idx];
                        wt->byte_offset = sys->scratch_bytes[cp_idx];
                        wt->cluster = cp_idx;
                        wt->advance_x = ((float)cg[k].x_advance_26 / 64.0f) * layout_scale;
                        wt->x_offset = ((float)cg[k].x_offset_26 / 64.0f) * layout_scale;
                        wt->y_offset = ((float)cg[k].y_offset_26 / 64.0f) * layout_scale;
                        wt->center_on_line = (cg[k].rel_and_flags & 0x80u) != 0u;
                    }
                    *out_tmp_count = gn;
                    return true;
                }
            }
        }
    }

    wui_tk_word_cache_glyph stage[WUI_TK_WORD_CACHE_MAX_GLYPHS];
    bool can_cache_result = cache != NULL;

    for (uint32_t i = start; i < end; i++) {
        uint32_t cp = sys->scratch_cps[i];
        uint32_t src_idx = 0u;
        if (i > start && cp_joins_previous(cp) && sys->scratch_faces[i - 1u] > 0u) {
            uint32_t prev_src = sys->scratch_faces[i - 1u];
            const wui_tk_font_source *ps = &sys->sources[prev_src - 1u];
            if (ps->live && ps->be_face && sys->backend && sys->backend->nominal_glyph &&
                sys->backend->nominal_glyph(ps->be_face, cp) != 0u) {
                src_idx = prev_src;
            }
        }
        if (src_idx == 0u) {
            src_idx = wui_tk_font_resolve_source_locked(sys, role, cp, 0u);
        }
        sys->scratch_faces[i] = src_idx;
    }

    uint32_t run_start = start;
    while (run_start < end) {
        uint32_t src_idx = sys->scratch_faces[run_start];
        uint32_t run_end = run_start + 1u;
        while (run_end < end && sys->scratch_faces[run_end] == src_idx) {
            run_end++;
        }
        uint32_t run_len = run_end - run_start;

        if (src_idx > 0u && src_idx <= sys->source_count &&
            sys->backend && sys->backend->shape_run) {
            const wui_tk_font_source *src = &sys->sources[src_idx - 1u];
            if (!WUI_TK_GROW(sys->scratch_shaped, sys->scratch_shaped_cap, run_len * 2u)) {
                return false;
            }
            uint32_t shaped_n = 0u;
            if (sys->backend->shape_run(sys, src->be_face, sys->scratch_cps + run_start, run_len,
                                        0u, false, sys->scratch_shaped, sys->scratch_shaped_cap, &shaped_n)) {
                if (shaped_n > sys->scratch_shaped_cap) {
                    if (!WUI_TK_GROW(sys->scratch_shaped, sys->scratch_shaped_cap, shaped_n)) {
                        return false;
                    }
                    sys->backend->shape_run(sys, src->be_face, sys->scratch_cps + run_start, run_len,
                                            0u, false, sys->scratch_shaped, sys->scratch_shaped_cap, &shaped_n);
                }

                float unit_scale = wui_tk_font_unit_scale(sys, role, src, bucket->scaled_size_px);
                float layout_scale = unit_scale * (float)src->units_per_em / (float)WUI_TK_FONT_REF_SIZE_PX;
                bool center_on_line = (src->flags & WUI_TK_FONT_SOURCE_CENTER_ON_LINE) != 0u ||
                                      src->role == WUI_TK_FONT_ICON;

                if (!WUI_TK_GROW(sys->scratch_word, sys->scratch_word_cap, tmp_count + shaped_n)) {
                    return false;
                }
                for (uint32_t k = 0u; k < shaped_n; k++) {
                    const wui_tk_be_shaped_glyph *sg = &sys->scratch_shaped[k];
                    uint32_t cp_idx = run_start + (sg->cluster < run_len ? sg->cluster : 0u);
                    uint32_t cp = sys->scratch_cps[cp_idx];
                    bool col = center_on_line || wui_tk_icon_is_pua(cp);

                    if (can_cache_result) {
                        uint32_t cp_rel = cp_idx - start;
                        if (tmp_count < WUI_TK_WORD_CACHE_MAX_GLYPHS &&
                            src_idx <= 255u &&
                            sg->glyph_index > 0u && sg->glyph_index <= 65535u &&
                            cp_rel < 128u &&
                            sg->x_advance_26 >= INT16_MIN && sg->x_advance_26 <= INT16_MAX &&
                            sg->x_offset_26 >= INT16_MIN && sg->x_offset_26 <= INT16_MAX &&
                            sg->y_offset_26 >= INT16_MIN && sg->y_offset_26 <= INT16_MAX) {
                            wui_tk_word_cache_glyph *cg = &stage[tmp_count];
                            cg->glyph_index = (uint16_t)sg->glyph_index;
                            cg->source_idx = (uint8_t)src_idx;
                            cg->rel_and_flags = (uint8_t)(cp_rel | (col ? 0x80u : 0u));
                            cg->x_advance_26 = (int16_t)sg->x_advance_26;
                            cg->x_offset_26 = (int16_t)sg->x_offset_26;
                            cg->y_offset_26 = (int16_t)sg->y_offset_26;
                        } else {
                            can_cache_result = false;
                        }
                    }

                    wui_tk_word_glyph_tmp *wt = &sys->scratch_word[tmp_count++];
                    wt->source_idx = src_idx;
                    wt->glyph_index = sg->glyph_index;
                    wt->codepoint = cp;
                    wt->byte_offset = sys->scratch_bytes[cp_idx];
                    wt->cluster = cp_idx;
                    wt->advance_x = ((float)sg->x_advance_26 / 64.0f) * layout_scale;
                    wt->x_offset = ((float)sg->x_offset_26 / 64.0f) * layout_scale;
                    wt->y_offset = ((float)sg->y_offset_26 / 64.0f) * layout_scale;
                    wt->center_on_line = col;
                }
                run_start = run_end;
                continue;
            }
        }

        /* Emergency 5x7 fallback path (source_idx == 0); never cached so fallback re-probes. */
        can_cache_result = false;
        if (!WUI_TK_GROW(sys->scratch_word, sys->scratch_word_cap, tmp_count + run_len)) {
            return false;
        }
        wui_tk_font_metrics m5x7;
        wui_tk_font5x7_metrics(bucket->scaled_size_px, bucket->dpr, &m5x7);
        for (uint32_t k = run_start; k < run_end; k++) {
            uint32_t cp = sys->scratch_cps[k];
            wui_tk_word_glyph_tmp *wt = &sys->scratch_word[tmp_count++];
            wt->source_idx = 0u;
            wt->glyph_index = cp;
            wt->codepoint = cp;
            wt->byte_offset = sys->scratch_bytes[k];
            wt->cluster = k;
            wt->advance_x = m5x7.cell_width_px;
            wt->x_offset = 0.0f;
            wt->y_offset = 0.0f;
            wt->center_on_line = wui_tk_icon_is_pua(cp);
        }
        run_start = run_end;
    }

    if (can_cache_result && tmp_count > 0u) {
        /* Resolving a system fallback source during the miss loop advances shape_epoch,
         * so purge stale entries before applying the 2-hit promotion filter. */
        if (cache->shape_epoch != sys->shape_epoch) {
            word_cache_reset(cache, sys->shape_epoch, true);
        }
        uint32_t seen_idx = (uint32_t)((hash >> 16) & (WUI_TK_WORD_CACHE_SEEN_SLOTS - 1u));
        uint16_t tag = (uint16_t)(hash >> 32);
        if (tag == 0u) {
            tag = 1u;
        }
        if (cache->seen_tag[seen_idx] != tag) {
            cache->seen_tag[seen_idx] = tag;
        } else {
            if ((uint32_t)cache->key_used + key_len > WUI_TK_WORD_CACHE_KEY_POOL ||
                (uint32_t)cache->glyph_used + tmp_count > WUI_TK_WORD_CACHE_GLYPH_POOL) {
                word_cache_reset(cache, sys->shape_epoch, false);
            }
            uint32_t way = 0u;
            if (cache->slots[slot_base].glyph_count == 0u) {
                way = 0u;
            } else if (cache->slots[slot_base + 1u].glyph_count == 0u) {
                way = 1u;
            } else {
                way = (uint32_t)(cache->lru_bits[set_idx] & 1u);
            }
            uint16_t key_off = (uint16_t)cache->key_used;
            uint16_t glyph_off = (uint16_t)cache->glyph_used;
            memcpy(cache->key_pool + key_off, word_bytes, key_len);
            memcpy(cache->glyph_pool + glyph_off, stage,
                   (size_t)tmp_count * sizeof(wui_tk_word_cache_glyph));
            cache->key_used = (uint32_t)key_off + key_len;
            cache->glyph_used = (uint32_t)glyph_off + tmp_count;

            wui_tk_word_cache_slot *sl = &cache->slots[slot_base + way];
            sl->hash = hash;
            sl->key_off = key_off;
            sl->glyph_off = glyph_off;
            sl->role = (uint8_t)role;
            sl->key_len = (uint8_t)key_len;
            sl->glyph_count = (uint8_t)tmp_count;
            sl->cp_count = (uint8_t)cp_count;
            cache->lru_bits[set_idx] = (uint8_t)(way ^ 1u);
        }
    }

    *out_tmp_count = tmp_count;
    return true;
}

/* Lays out utf8 with chain role at size_px. line_height_px is the distance between the tops of
 * consecutive lines; 0 or less selects the font size, and a different value shifts every line
 * by half of the difference (CSS half-leading). The measuring modes (LAYOUT_MEASURE_ONLY and
 * LAYOUT_SCRATCH_METRICS) read the size bucket at the device pixel ratio dpr; the modes that
 * bake glyphs read the bucket at sys->dpr instead, because the atlas holds bitmaps of that
 * ratio only. */
static wui_tk_status font_layout_lh_locked(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    float dpr,
    wui_tk_vec2f origin,
    wui_tk_str utf8,
    float wrap_width_px,
    float line_height_px,
    float icon_y_offset,
    font_layout_mode mode,
    wui_tk_shaped_glyph *out_glyphs,
    uint32_t out_cap,
    uint32_t *out_count,
    wui_tk_text_bounds *out_bounds,
    bool *out_had_missing,
    uint8_t *out_fit_flags) {
    if (out_count) {
        *out_count = 0u;
    }
    if (out_bounds) {
        memset(out_bounds, 0, sizeof(*out_bounds));
    }
    if (out_had_missing) {
        *out_had_missing = false;
    }
    if (out_fit_flags) {
        *out_fit_flags = 0u;
    }

    bool skip_bake = (mode == LAYOUT_MEASURE_ONLY || mode == LAYOUT_SCRATCH_METRICS);
    wui_tk_size_bucket *bucket = wui_tk_font_ensure_bucket_locked(
        sys, role, size_px, skip_bake ? dpr : sys->dpr);
    if (!bucket) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    float line_h = bucket->scaled_size_px;
    float line_adv = (isfinite(line_height_px) && line_height_px > 0.0f) ? line_height_px : line_h;
    origin.y += (line_adv - line_h) * 0.5f;

    if (wui_tk_str_is_empty(utf8)) {
        if (out_bounds) {
            out_bounds->width = 0.0f;
            out_bounds->height = line_adv;
            out_bounds->cap_center_y = origin.y + bucket->cap_center;
            out_bounds->line_count = 1u;
            out_bounds->glyph_count = 0u;
        }
        return WUI_TK_OK;
    }

    bool has_cr = false;
    uint32_t cp_count = decode_utf8_stream_locked(sys, utf8, &has_cr);
    if (cp_count == UINT32_MAX) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (cp_count == 0u) {
        if (out_bounds) {
            out_bounds->width = 0.0f;
            out_bounds->height = line_adv;
            out_bounds->cap_center_y = origin.y + bucket->cap_center;
            out_bounds->line_count = 1u;
            out_bounds->glyph_count = 0u;
        }
        return WUI_TK_OK;
    }

    uint32_t start_atlas_w = sys->atlas.width;
    uint32_t start_atlas_h = sys->atlas.height;

    layout_emit_ctx emit;
    memset(&emit, 0, sizeof(emit));
    emit.sys = sys;
    emit.mode = mode;
    emit.out_glyphs = out_glyphs;
    emit.out_cap = out_cap;

    const float bucket_dpr = bucket->dpr;
    const float inv_bucket_dpr = 1.0f / bucket_dpr;
    const bool is_dyn_chain = role >= WUI_TK_FONT_ROLE_COUNT;
    const bool has_explicit = chain_has_explicit_faces(sys, role);
    uint32_t cached_line_idx = UINT32_MAX;
    float cached_line_top = 0.0f;

    bool had_missing = false;
    bool monotonic_fit = !has_cr;
    bool simple_fit = !has_cr;
    uint32_t expected_cluster = 0u;

    float cursor_x = 0.0f;
    float max_line_w = 0.0f;
    uint32_t line_idx = 0u;
    bool line_has_content = false;

    uint32_t i = 0u;
    while (i < cp_count) {
        uint32_t cp = sys->scratch_cps[i];
        if (cp == (uint32_t)'\n') {
            monotonic_fit = false;
            simple_fit = false;
            if (cursor_x > max_line_w) {
                max_line_w = cursor_x;
            }
            cursor_x = 0.0f;
            line_idx++;
            line_has_content = false;
            i++;
            continue;
        }

        if (cp == (uint32_t)' ' || cp == (uint32_t)'\t') {
            bucket_ensure_space_locked(sys, role, bucket);
            if (bucket->space_source_idx == 0u || bucket->space_glyph_index == 0u) {
                had_missing = true;
            }
            float space_adv = bucket->space_advance_px;
            float tab_stop = space_adv * 4.0f > 1.0f ? space_adv * 4.0f : 1.0f;
            float adv = space_adv;
            if (cp == (uint32_t)'\t') {
                float next_tab = (floorf(cursor_x / tab_stop) + 1.0f) * tab_stop;
                adv = next_tab - cursor_x;
                if (adv < space_adv) {
                    adv = space_adv;
                }
            }
            if (wrap_width_px > 0.0f && line_has_content && cursor_x + adv > wrap_width_px) {
                monotonic_fit = false;
                simple_fit = false;
                if (cursor_x > max_line_w) {
                    max_line_w = cursor_x;
                }
                cursor_x = 0.0f;
                line_idx++;
                line_has_content = false;
                i++;
                continue;
            }
            if (adv < 0.0f) {
                monotonic_fit = false;
                simple_fit = false;
            } else if (i != expected_cluster) {
                simple_fit = false;
            } else {
                expected_cluster++;
            }

            if (mode == LAYOUT_MEASURE_ONLY) {
                emit.total_count++;
            } else {
                wui_tk_shaped_glyph sg;
                memset(&sg, 0, sizeof(sg));
                sg.codepoint = cp;
                sg.glyph_index = bucket->space_glyph_index;
                sg.byte_offset = sys->scratch_bytes[i];
                sg.cluster = i;
                sg.face = bucket->space_face;
                sg.advance_x = adv;
                sg.cap_top_offset = bucket->cap_top_offset;
                sg.cap_bottom_offset = bucket->cap_bottom_offset;
                sg.source_index = (uint8_t)(bucket->space_source_idx > 255u
                    ? 255u
                    : bucket->space_source_idx);
                if (bucket->space_source_idx == 0u) {
                    sg.flags = WUI_TK_GLYPH_FALLBACK_5X7;
                } else if (bucket->space_glyph_index == 0u) {
                    sg.flags = WUI_TK_GLYPH_MISSING;
                }
                sg.quad = wui_tk_rect2f_make(
                    origin.x + cursor_x,
                    origin.y + (float)line_idx * line_adv,
                    adv,
                    line_h);
                if (!layout_emit_glyph(&emit, &sg)) {
                    return WUI_TK_ERR_OUT_OF_MEMORY;
                }
            }

            cursor_x += adv;
            line_has_content = true;
            i++;
            continue;
        }

        uint32_t word_end = i;
        while (word_end < cp_count &&
               sys->scratch_cps[word_end] != (uint32_t)'\n' &&
               sys->scratch_cps[word_end] != (uint32_t)' ' &&
               sys->scratch_cps[word_end] != (uint32_t)'\t') {
            word_end++;
        }

        uint32_t word_glyph_count = 0u;
        if (!shape_word_range_locked(sys, role, bucket, utf8, cp_count, has_cr,
                                     i, word_end, &word_glyph_count)) {
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }

        if (wrap_width_px > 0.0f && line_has_content) {
            float word_w = 0.0f;
            for (uint32_t k = 0u; k < word_glyph_count; k++) {
                word_w += sys->scratch_word[k].advance_x;
            }
            if (cursor_x + word_w > wrap_width_px) {
                monotonic_fit = false;
                simple_fit = false;
                if (cursor_x > max_line_w) {
                    max_line_w = cursor_x;
                }
                cursor_x = 0.0f;
                line_idx++;
                line_has_content = false;
            }
        }

        for (uint32_t k = 0u; k < word_glyph_count; k++) {
            const wui_tk_word_glyph_tmp *wt = &sys->scratch_word[k];
            if (wrap_width_px > 0.0f && line_has_content && cursor_x + wt->advance_x > wrap_width_px) {
                monotonic_fit = false;
                simple_fit = false;
                if (cursor_x > max_line_w) {
                    max_line_w = cursor_x;
                }
                cursor_x = 0.0f;
                line_idx++;
                line_has_content = false;
            }
            if (wt->advance_x < 0.0f) {
                monotonic_fit = false;
                simple_fit = false;
            } else if (wt->cluster != expected_cluster) {
                simple_fit = false;
            } else {
                expected_cluster++;
            }

            if (skip_bake) {
                if (wt->source_idx == 0u || wt->glyph_index == 0u) {
                    had_missing = true;
                    if (has_explicit) {
                        sys->has_missing_glyphs = true;
                    }
                }
                if (mode == LAYOUT_MEASURE_ONLY) {
                    emit.total_count++;
                } else {
                    wui_tk_shaped_glyph sg;
                    memset(&sg, 0, sizeof(sg));
                    sg.codepoint = wt->codepoint;
                    sg.glyph_index = wt->glyph_index;
                    sg.byte_offset = wt->byte_offset;
                    sg.cluster = wt->cluster;
                    sg.advance_x = wt->advance_x;
                    if (!layout_emit_glyph(&emit, &sg)) {
                        return WUI_TK_ERR_OUT_OF_MEMORY;
                    }
                }
                cursor_x += wt->advance_x;
                line_has_content = true;
                continue;
            }

            float pen_x = origin.x + cursor_x + wt->x_offset;
            float base_line_y = origin.y + (float)line_idx * line_adv;
            float raw_line_y = base_line_y - wt->y_offset;
            float line_top;
            if (wt->y_offset == 0.0f) {
                if (cached_line_idx != line_idx) {
                    cached_line_idx = line_idx;
                    cached_line_top = rintf(base_line_y * bucket_dpr) * inv_bucket_dpr;
                }
                line_top = cached_line_top;
            } else {
                line_top = rintf(raw_line_y * bucket_dpr) * inv_bucket_dpr;
            }
            double dev_x = (double)pen_x * (double)bucket_dpr;
            double q_scaled = dev_x * 4.0;
            if (!isfinite(q_scaled)) {
                q_scaled = 0.0;
            } else if (q_scaled > 1e15) {
                q_scaled = 1e15;
            } else if (q_scaled < -1e15) {
                q_scaled = -1e15;
            }
            int64_t q_step = q_scaled >= 0.0
                ? (int64_t)(q_scaled + 0.5)
                : -(int64_t)(-q_scaled + 0.5);
            int64_t dev_int = (q_step >= 0) ? (q_step / 4) : -((-q_step + 3) / 4);
            uint8_t phase = (uint8_t)(q_step - dev_int * 4);
            float aligned_pen_x = (float)dev_int * inv_bucket_dpr;

            uint32_t synth = is_dyn_chain
                ? chain_synth_bits(sys, role, wt->source_idx, wt->center_on_line)
                : 0u;
            const wui_tk_baked_glyph *baked = wui_tk_font_bake_glyph_locked(
                sys, role, bucket, wt->source_idx, wt->glyph_index, wt->codepoint,
                synth, phase, wt->center_on_line);
            if (!baked) {
                return WUI_TK_ERR_OUT_OF_MEMORY;
            }

            wui_tk_shaped_glyph sg = baked->shaped;
            if ((sg.flags & (WUI_TK_GLYPH_MISSING | WUI_TK_GLYPH_FALLBACK_5X7)) != 0u) {
                had_missing = true;
                if (has_explicit) {
                    sys->has_missing_glyphs = true;
                }
            }
            sg.codepoint = wt->codepoint;
            sg.byte_offset = wt->byte_offset;
            sg.cluster = wt->cluster;
            sg.advance_x = wt->advance_x;
            sg.cap_top_offset = bucket->cap_top_offset;
            sg.cap_bottom_offset = bucket->cap_bottom_offset;

            if ((sg.flags & WUI_TK_GLYPH_VISIBLE) != 0u) {
                float quad_y = wt->center_on_line
                    ? (rintf((raw_line_y + sg.offset_y + icon_y_offset) * bucket_dpr) * inv_bucket_dpr)
                    : (line_top + sg.offset_y);
                sg.quad = wui_tk_rect2f_make(
                    aligned_pen_x + sg.offset_x,
                    quad_y,
                    sg.quad.width,
                    sg.quad.height);
            } else {
                sg.quad = wui_tk_rect2f_make(aligned_pen_x, line_top, wt->advance_x, line_h);
            }
            if (!layout_emit_glyph(&emit, &sg)) {
                return WUI_TK_ERR_OUT_OF_MEMORY;
            }

            cursor_x += wt->advance_x;
            line_has_content = true;
        }

        i = word_end;
    }

    if (cursor_x > max_line_w) {
        max_line_w = cursor_x;
    }
    if (line_idx != 0u) {
        monotonic_fit = false;
        simple_fit = false;
    } else if (expected_cluster != cp_count) {
        simple_fit = false;
    }
    if (out_had_missing) {
        *out_had_missing = had_missing;
    }
    if (out_fit_flags) {
        *out_fit_flags = (uint8_t)((simple_fit ? WUI_TK_MEASURE_FLAG_SIMPLE_FIT : 0u) |
                                   (monotonic_fit ? WUI_TK_MEASURE_FLAG_MONOTONIC_FIT : 0u));
    }

    if (!skip_bake && (sys->atlas.width != start_atlas_w || sys->atlas.height != start_atlas_h)) {
        wui_tk_shaped_glyph *dst = (mode == LAYOUT_SCRATCH_BAKED) ? sys->scratch_glyphs : out_glyphs;
        uint32_t written = (mode == LAYOUT_SCRATCH_BAKED)
            ? emit.total_count
            : (emit.total_count < out_cap ? emit.total_count : out_cap);
        if (dst) {
            for (uint32_t gi = 0u; gi < written; gi++) {
                if ((dst[gi].flags & WUI_TK_GLYPH_VISIBLE) != 0u) {
                    wui_tk_atlas_fill_uv(&sys->atlas, dst[gi].atlas_x, dst[gi].atlas_y,
                                         dst[gi].atlas_width, dst[gi].atlas_height, &dst[gi]);
                }
            }
        }
    }

    if (out_count) {
        *out_count = emit.total_count;
    }
    if (out_bounds) {
        out_bounds->width = max_line_w;
        out_bounds->height = (float)(line_idx + 1u) * line_adv;
        out_bounds->ink_min_x = emit.has_ink ? emit.ink_min_x : 0.0f;
        out_bounds->ink_min_y = emit.has_ink ? emit.ink_min_y : 0.0f;
        out_bounds->ink_max_x = emit.has_ink ? emit.ink_max_x : 0.0f;
        out_bounds->ink_max_y = emit.has_ink ? emit.ink_max_y : 0.0f;
        out_bounds->cap_center_y = origin.y + bucket->cap_center;
        out_bounds->line_count = line_idx + 1u;
        out_bounds->glyph_count = emit.total_count;
    }

    if (mode == LAYOUT_OUT_BUFFER && out_glyphs && out_cap < emit.total_count) {
        return WUI_TK_ERR_OVERFLOW;
    }
    return WUI_TK_OK;
}

static wui_tk_status font_layout_locked(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    float dpr,
    wui_tk_vec2f origin,
    wui_tk_str utf8,
    float wrap_width_px,
    font_layout_mode mode,
    wui_tk_shaped_glyph *out_glyphs,
    uint32_t out_cap,
    uint32_t *out_count,
    wui_tk_text_bounds *out_bounds) {
    return font_layout_lh_locked(sys, role, size_px, dpr, origin, utf8, wrap_width_px, 0.0f, 0.0f,
                                 mode, out_glyphs, out_cap, out_count, out_bounds, NULL, NULL);
}

static wui_tk_status font_measure_cached_locked(
    wui_tk_font_system *sys,
    uint32_t chain,
    float size_px,
    float dpr,
    wui_tk_str utf8,
    float wrap_width_px,
    wui_tk_text_bounds *out_bounds) {
    bool cacheable = utf8.data != NULL && utf8.len > 0u &&
                     utf8.len <= WUI_TK_MEASURE_CACHE_MAX_KEY_LEN &&
                     chain < WUI_TK_FONT_CHAIN_COUNT;
    int32_t size_key = 0;
    float eff_dpr = 0.0f;
    float eff_wrap = 0.0f;
    uint64_t hash = 0u;
    uint32_t set = 0u;
    uint8_t tag = 0u;
    if (cacheable) {
        size_key = font_size_key_of(size_px);
        eff_dpr = clamp_dpr(dpr);
        eff_wrap = wrap_width_px > 0.0f ? wrap_width_px : 0.0f;
        const wui_tk_measure_cache_slot *sl = measure_cache_lookup_locked(
            sys, chain, size_key, eff_dpr, eff_wrap, utf8, &hash, &set, &tag);
        if (sl) {
            if (out_bounds) {
                out_bounds->width = sl->width;
                out_bounds->height = sl->height;
                out_bounds->ink_min_x = 0.0f;
                out_bounds->ink_min_y = 0.0f;
                out_bounds->ink_max_x = 0.0f;
                out_bounds->ink_max_y = 0.0f;
                out_bounds->cap_center_y = sl->cap_center_y;
                out_bounds->line_count = sl->line_count;
                out_bounds->glyph_count = sl->glyph_count;
            }
            return WUI_TK_OK;
        }
    }

    wui_tk_text_bounds bounds;
    bool had_missing = false;
    uint8_t fit_flags = 0u;
    wui_tk_status st = font_layout_lh_locked(
        sys, chain, size_px, dpr, wui_tk_vec2f_make(0.0f, 0.0f),
        utf8, wrap_width_px, 0.0f, 0.0f, LAYOUT_MEASURE_ONLY,
        NULL, 0u, NULL, &bounds, &had_missing, &fit_flags);
    if (st != WUI_TK_OK) {
        if (out_bounds) {
            memset(out_bounds, 0, sizeof(*out_bounds));
        }
        return st;
    }
    if (cacheable && !had_missing) {
        measure_cache_insert_locked(
            sys, chain, size_key, eff_dpr, eff_wrap, utf8, hash, set, tag, &bounds, fit_flags);
    }
    if (out_bounds) {
        *out_bounds = bounds;
    }
    return WUI_TK_OK;
}

wui_tk_status wui_tk_font_measure_text(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    wui_tk_str utf8,
    float wrap_width_px,
    wui_tk_text_bounds *out_bounds) {
    if (!sys || role >= WUI_TK_FONT_ROLE_COUNT) {
        if (out_bounds) {
            memset(out_bounds, 0, sizeof(*out_bounds));
        }
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_font_mutex_lock(&sys->mutex);
    wui_tk_status st = font_measure_cached_locked(
        sys, role, size_px, sys->dpr, utf8, wrap_width_px, out_bounds);
    wui_tk_font_mutex_unlock(&sys->mutex);
    return st;
}

wui_tk_status wui_tk_font_shape_run(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    wui_tk_vec2f origin,
    wui_tk_str utf8,
    float wrap_width_px,
    wui_tk_shaped_glyph *out_glyphs,
    uint32_t out_cap,
    uint32_t *out_count,
    wui_tk_text_bounds *out_bounds) {
    if (out_count) {
        *out_count = 0u;
    }
    if (out_bounds) {
        memset(out_bounds, 0, sizeof(*out_bounds));
    }
    if (!sys || role >= WUI_TK_FONT_ROLE_COUNT) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (out_cap > 0u && !out_glyphs) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_font_mutex_lock(&sys->mutex);
    font_layout_mode mode = out_glyphs ? LAYOUT_OUT_BUFFER : LAYOUT_MEASURE_ONLY;
    wui_tk_status st = font_layout_locked(
        sys, role, size_px, sys->dpr, origin, utf8, wrap_width_px,
        mode, out_glyphs, out_cap, out_count, out_bounds);
    wui_tk_font_mutex_unlock(&sys->mutex);
    return st;
}

/* Lays out utf8 with chain into the scratch glyph array and copies the glyphs into storage
 * allocated from arena. Caller holds sys->mutex. */
static wui_tk_status font_shape_arena_locked(
    wui_tk_font_system *sys,
    uint32_t chain,
    float size_px,
    wui_tk_vec2f origin,
    wui_tk_str utf8,
    float wrap_width_px,
    float line_height_px,
    float icon_y_offset,
    wui_tk_arena *arena,
    wui_tk_shaped_glyph **out_glyphs,
    uint32_t *out_count,
    wui_tk_text_bounds *out_bounds) {
    wui_tk_text_bounds bounds;
    memset(&bounds, 0, sizeof(bounds));
    uint32_t count = 0u;
    wui_tk_status st = font_layout_lh_locked(
        sys, chain, size_px, sys->dpr, origin, utf8, wrap_width_px, line_height_px, icon_y_offset,
        LAYOUT_SCRATCH_BAKED, NULL, 0u, &count, &bounds, NULL, NULL);
    if (st != WUI_TK_OK) {
        return st;
    }
    if (count > 0u) {
        if (count > 0x7FFFFFFFu / (uint32_t)sizeof(wui_tk_shaped_glyph)) {
            return WUI_TK_ERR_OVERFLOW;
        }
        wui_tk_shaped_glyph *buf = (wui_tk_shaped_glyph *)wui_tk_arena_alloc(
            arena, (size_t)count * sizeof(wui_tk_shaped_glyph), _Alignof(wui_tk_shaped_glyph));
        if (!buf) {
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        memcpy(buf, sys->scratch_glyphs, (size_t)count * sizeof(wui_tk_shaped_glyph));
        *out_glyphs = buf;
    }
    if (out_count) {
        *out_count = count;
    }
    if (out_bounds) {
        *out_bounds = bounds;
    }
    return WUI_TK_OK;
}

wui_tk_status wui_tk_font_shape_run_arena(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    wui_tk_vec2f origin,
    wui_tk_str utf8,
    float wrap_width_px,
    wui_tk_arena *arena,
    wui_tk_shaped_glyph **out_glyphs,
    uint32_t *out_count,
    wui_tk_text_bounds *out_bounds) {
    if (out_glyphs) {
        *out_glyphs = NULL;
    }
    if (out_count) {
        *out_count = 0u;
    }
    if (out_bounds) {
        memset(out_bounds, 0, sizeof(*out_bounds));
    }
    if (!sys || !arena || !out_glyphs || role >= WUI_TK_FONT_ROLE_COUNT) {
        return WUI_TK_ERR_INVALID_ARG;
    }

    wui_tk_font_mutex_lock(&sys->mutex);
    wui_tk_status st = font_shape_arena_locked(sys, role, size_px, origin, utf8, wrap_width_px,
                                               0.0f, 0.0f, arena, out_glyphs, out_count, out_bounds);
    wui_tk_font_mutex_unlock(&sys->mutex);
    return st;
}

wui_tk_status wui_tk_font_shape_run_arena_desc(
    wui_tk_font_system *sys,
    const wui_tk_font_desc *desc,
    wui_tk_vec2f origin,
    wui_tk_str utf8,
    float wrap_width_px,
    float line_height_px,
    wui_tk_arena *arena,
    wui_tk_shaped_glyph **out_glyphs,
    uint32_t *out_count,
    wui_tk_text_bounds *out_bounds) {
    if (out_glyphs) {
        *out_glyphs = NULL;
    }
    if (out_count) {
        *out_count = 0u;
    }
    if (out_bounds) {
        memset(out_bounds, 0, sizeof(*out_bounds));
    }
    if (!sys || !desc || !arena || !out_glyphs || (utf8.len > 0u && !utf8.data)) {
        return WUI_TK_ERR_INVALID_ARG;
    }

    wui_tk_font_mutex_lock(&sys->mutex);
    uint32_t chain = font_chain_for_desc_locked(sys, desc);
    wui_tk_status st = font_shape_arena_locked(sys, chain, desc->size_px, origin, utf8,
                                               wrap_width_px, line_height_px, 0.0f, arena,
                                               out_glyphs, out_count, out_bounds);
    wui_tk_font_mutex_unlock(&sys->mutex);
    return st;
}

void wui_tk_font_reclaim_atlas_locked(wui_tk_font_system *sys) {
    wui_tk_grid_cache_clear(sys);
    for (uint32_t c = 0u; c < WUI_TK_FONT_CHAIN_COUNT; c++) {
        wui_tk_role_chain *chain = font_chain_at(sys, c);
        if (!chain) {
            continue;
        }
        for (uint32_t bi = 0u; bi < chain->bucket_count; bi++) {
            wui_tk_size_bucket *b = &chain->buckets[bi];
            if (b->glyphs && b->glyph_cap > 0u) {
                memset(b->glyphs, 0, (size_t)b->glyph_cap * sizeof(*b->glyphs));
            }
            b->glyph_count = 0u;
        }
    }
    (void)wui_tk_atlas_reset(&sys->atlas);
    sys->atlas.overflowed = false;
    sys->atlas.frame_reclaimed = true;
    sys->atlas_reclaim_count++;
    sys->epoch++;
}

/* Returns true when the glyphs that found no space in the full atlas a during the current
 * frame make the next wui_tk_font_atlas_begin_frame() call empty it. Caller holds the mutex
 * of the font system that owns a. */
static bool font_atlas_reclaim_due(const wui_tk_atlas_storage *a) {
    /* A frame that dropped no glyph, such as one that laid out nothing or only cached glyphs,
     * keeps the state: it does not show whether the content that filled the atlas is still
     * there. A glyph that found no space after the frame's own reclaim shows that the frame's
     * glyphs exceed an empty atlas. */
    if (!a->overflowed || a->frame_drop_count == 0u || a->frame_saturated) {
        return false;
    }
    /* While saturated, a reclaim would re-rasterize the glyphs that fit, change the epoch, and
     * drop the same glyphs once more, unless the frame dropped a glyph that no frame dropped
     * since the atlas was emptied. A frame that drops a subset of the known glyphs, such as a
     * retained partial repaint, keeps the atlas. So does a frame that drops the same glyphs
     * as the previous frame by count and sum, which covers keys that a full set omits. */
    return !a->saturated ||
           (a->frame_new_drop && (a->frame_drop_count != a->saturated_drop_count ||
                                  a->frame_drop_sum != a->saturated_drop_sum));
}

bool wui_tk_font_atlas_frame_pending(wui_tk_font_system *sys) {
    if (!sys) {
        return false;
    }
    wui_tk_font_mutex_lock(&sys->mutex);
    const bool due = font_atlas_reclaim_due(&sys->atlas);
    wui_tk_font_mutex_unlock(&sys->mutex);
    return due;
}

bool wui_tk_font_atlas_begin_frame(wui_tk_font_system *sys) {
    if (!sys) {
        return false;
    }
    wui_tk_font_mutex_lock(&sys->mutex);
    wui_tk_atlas_storage *a = &sys->atlas;
    bool reclaim = false;
    if (a->overflowed && a->frame_drop_count > 0u) {
        if (font_atlas_reclaim_due(a)) {
            reclaim = true;
        } else {
            a->saturated = true;
            a->saturated_drop_count = a->frame_drop_count;
            a->saturated_drop_sum = a->frame_drop_sum;
        }
    }
    a->frame_reclaimed = false;
    a->frame_saturated = false;
    a->frame_new_drop = false;
    a->frame_drop_count = 0u;
    a->frame_drop_sum = 0u;
    if (reclaim) {
        wui_tk_font_reclaim_atlas_locked(sys);
    }
    wui_tk_font_mutex_unlock(&sys->mutex);
    return reclaim;
}

/* Rounds a logical coordinate scaled by dpr to the nearest physical pixel, clamped to the
 * int32_t range. */
static int32_t font_physical_px(float logical, float dpr) {
    double v = floor((double)logical * (double)dpr + 0.5);
    if (!(v > (double)INT32_MIN)) {
        return INT32_MIN;
    }
    if (v >= (double)INT32_MAX) {
        return INT32_MAX;
    }
    return (int32_t)v;
}

static bool font_text_run_desc_valid(const wui_tk_font_text_run_desc *desc) {
    return desc->role < (uint32_t)WUI_TK_FONT_ROLE_COUNT && desc->weight <= 1000u &&
           (desc->family.len == 0u || desc->family.data != NULL) &&
           isfinite(desc->size_px) && desc->size_px > 0.0f &&
           desc->size_px <= WUI_TK_FONT_TEXT_RUN_MAX_SIZE_PX &&
           isfinite(desc->line_height_px) && desc->line_height_px >= 0.0f &&
           desc->line_height_px <= 16.0f * WUI_TK_FONT_TEXT_RUN_MAX_SIZE_PX &&
           isfinite(desc->wrap_width_px) &&
           isfinite(desc->center_y_offset_px);
}

/* Logical layout parameters of a pixel-space text run: desc with its physical lengths divided
 * by the device pixel ratio of the font system. */
typedef struct font_run_params {
    wui_tk_font_desc desc;
    float wrap_width;
    float line_height;
    float icon_y_offset;
} font_run_params;

/* Converts desc with the device pixel ratio of sys, which stays unchanged. Caller holds
 * sys->mutex. */
static inline font_run_params font_run_params_of(const wui_tk_font_system *sys,
                                                 const wui_tk_font_text_run_desc *desc) {
    const float dpr = sys->dpr;
    if (dpr == 1.0f) {
        return (font_run_params){
            .desc = {
                .role = desc->role,
                .weight = desc->weight,
                .flags = desc->italic ? (uint32_t)WUI_TK_FONT_DESC_ITALIC : 0u,
                .size_px = desc->size_px,
                .device_pixel_ratio = 1.0f,
                .family_list = desc->family,
            },
            .wrap_width = desc->wrap_width_px > 0.0f ? desc->wrap_width_px : 0.0f,
            .line_height = desc->line_height_px,
            .icon_y_offset = desc->center_y_offset_px,
        };
    }
    if (dpr == 2.0f) {
        return (font_run_params){
            .desc = {
                .role = desc->role,
                .weight = desc->weight,
                .flags = desc->italic ? (uint32_t)WUI_TK_FONT_DESC_ITALIC : 0u,
                .size_px = desc->size_px * 0.5f,
                .device_pixel_ratio = 2.0f,
                .family_list = desc->family,
            },
            .wrap_width = desc->wrap_width_px > 0.0f ? desc->wrap_width_px * 0.5f : 0.0f,
            .line_height = desc->line_height_px * 0.5f,
            .icon_y_offset = desc->center_y_offset_px * 0.5f,
        };
    }
    return (font_run_params){
        .desc = {
            .role = desc->role,
            .weight = desc->weight,
            .flags = desc->italic ? (uint32_t)WUI_TK_FONT_DESC_ITALIC : 0u,
            .size_px = desc->size_px / dpr,
            .device_pixel_ratio = dpr,
            .family_list = desc->family,
        },
        .wrap_width = desc->wrap_width_px > 0.0f ? desc->wrap_width_px / dpr : 0.0f,
        .line_height = desc->line_height_px / dpr,
        .icon_y_offset = desc->center_y_offset_px / dpr,
    };
}

wui_tk_status wui_tk_font_shape_text_run_arena(
    wui_tk_font_system *sys,
    const wui_tk_font_text_run_desc *desc,
    wui_tk_str utf8,
    wui_tk_arena *arena,
    wui_tk_shaped_glyph **out_glyphs,
    uint32_t *out_count,
    float *out_scale) {
    if (out_glyphs) {
        *out_glyphs = NULL;
    }
    if (out_count) {
        *out_count = 0u;
    }
    if (out_scale) {
        *out_scale = 1.0f;
    }
    if (!sys || !desc || !arena || !out_glyphs || !out_count || !out_scale ||
        (utf8.len > 0u && !utf8.data) || !font_text_run_desc_valid(desc)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_font_mutex_lock(&sys->mutex);
    const font_run_params rp = font_run_params_of(sys, desc);
    const uint32_t chain = font_chain_for_desc_locked(sys, &rp.desc);
    wui_tk_status st = font_shape_arena_locked(
        sys, chain, rp.desc.size_px, wui_tk_vec2f_make(0.0f, 0.0f), utf8, rp.wrap_width,
        rp.line_height, rp.icon_y_offset, arena, out_glyphs, out_count, NULL);
    *out_scale = sys->dpr;
    wui_tk_font_mutex_unlock(&sys->mutex);
    return st;
}

static inline void font_fill_run_layout_atlas_locked(
    const wui_tk_font_system *sys,
    wui_tk_font_session *session,
    wui_tk_font_text_run_layout *alayout) {
    wui_tk_glyph_atlas *a = &alayout->atlas;
    a->r8_pixels = sys->atlas.r8_pixels;
    a->rgba8_pixels = sys->atlas.rgba8_pixels;
    a->width = sys->atlas.width;
    a->height = sys->atlas.height;
    a->r8_stride = sys->atlas.width;
    a->rgba8_stride = sys->atlas.rgba8_pixels ? sys->atlas.width * 4u : 0u;
    a->upload_serial = sys->atlas.upload_serial;
    a->dirty_base_serial = sys->atlas.dirty_base_serial;
    a->dirty_rect = sys->atlas.dirty_rect;
    a->dirty_flags = sys->atlas.dirty_flags;
    a->rgba8_upload_serial = sys->atlas.rgba8_upload_serial;
    a->rgba8_dirty_base_serial = sys->atlas.rgba8_dirty_base_serial;
    a->rgba8_dirty_rect = sys->atlas.rgba8_dirty_rect;
    a->rgba8_dirty_flags = sys->atlas.rgba8_dirty_flags;
    uint64_t epoch = session->retired_epoch +
                     atomic_load_explicit(&session->generation, memory_order_acquire) +
                     sys->epoch +
                     atomic_load_explicit(&sys->fallback_epoch, memory_order_acquire);
    alayout->epoch = epoch;
    /* Sessions have separate atlases whose rectangles hold different bitmaps at equal epochs,
     * so the key carries the process-unique session ID. */
    alayout->cache_key = (session->id << 32) ^ epoch;
}

wui_tk_status wui_tk_font_shape_text_run_px(
    wui_tk_font_session *session,
    const wui_tk_font_text_run_desc *desc,
    wui_tk_str utf8,
    wui_tk_font_text_run_layout *alayout) {
    if (!session || !desc || !alayout || (utf8.len > 0u && !utf8.data) ||
        !font_text_run_desc_valid(desc)) {
        if (alayout) {
            memset(alayout, 0, sizeof(*alayout));
        }
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_font_system *sys = wui_tk_font_shared_system_peek(session);
    if (!sys) {
        memset(alayout, 0, sizeof(*alayout));
        return WUI_TK_ERR_NOT_FOUND;
    }

    wui_tk_font_mutex_lock(&sys->mutex);
    const float dpr = sys->dpr;
    const font_run_params rp = font_run_params_of(sys, desc);
    const uint32_t chain = font_chain_for_desc_locked(sys, &rp.desc);

    const bool full_before = sys->atlas.overflowed;
    const bool run_cacheable = !full_before && utf8.len > 0u &&
                               utf8.len <= WUI_TK_RUN_CACHE_MAX_KEY_LEN &&
                               chain < WUI_TK_FONT_CHAIN_COUNT;
    wui_tk_run_shape_cache *rcache = NULL;
    uint64_t rhash = 0u;
    uint32_t rset = 0u;
    uint32_t rbase = 0u;
    uint8_t rtag = 0u;
    if (run_cacheable) {
        rcache = sys->run_cache;
        if (!rcache) {
            rcache = (wui_tk_run_shape_cache *)calloc(1u, sizeof(*rcache));
            if (rcache) {
                rcache->epoch = sys->epoch;
                rcache->shape_epoch = sys->shape_epoch;
                sys->run_cache = rcache;
            }
        }
        if (rcache) {
            if (rcache->epoch != sys->epoch || rcache->shape_epoch != sys->shape_epoch) {
                run_cache_reset(rcache, sys->epoch, sys->shape_epoch);
            }
            rhash = run_cache_hash(chain, rp.desc.size_px, rp.wrap_width, rp.line_height,
                                   rp.icon_y_offset, (const uint8_t *)utf8.data,
                                   (uint32_t)utf8.len);
            rset = (uint32_t)(rhash & (WUI_TK_RUN_CACHE_SETS - 1u));
            rbase = rset * WUI_TK_RUN_CACHE_WAYS;
            rtag = cache_hash_tag(rhash);
            const uint8_t *rtags = rcache->tags[rset];
            for (uint32_t way = 0u; way < WUI_TK_RUN_CACHE_WAYS; way++) {
                if (rtags[way] != rtag) {
                    continue;
                }
                const wui_tk_run_cache_slot *sl = &rcache->slots[rbase + way];
                if (sl->hash == rhash &&
                    sl->chain == (uint8_t)chain &&
                    sl->key_len == (uint16_t)utf8.len &&
                    sl->size_px == rp.desc.size_px &&
                    sl->wrap_width == rp.wrap_width &&
                    sl->line_height == rp.line_height &&
                    sl->icon_y_offset == rp.icon_y_offset &&
                    memcmp(rcache->key_pool + sl->key_off, utf8.data, utf8.len) == 0) {
                    rcache->lru_bits[rset] = plru4_touch(rcache->lru_bits[rset], way);
                    alayout->glyphs = sl->glyph_count > 0u
                        ? (rcache->glyph_pool + sl->glyph_off)
                        : NULL;
                    alayout->glyph_count = sl->glyph_count;
                    alayout->dropped_count = 0u;
                    font_fill_run_layout_atlas_locked(sys, session, alayout);
                    wui_tk_font_mutex_unlock(&sys->mutex);
                    return WUI_TK_OK;
                }
            }
        }
    }

    uint32_t count = 0u;
    /* Only a run whose own glyphs filled the atlas reclaims it, at most once per frame: an
     * atlas that was already full stays full until the next frame starts, and a second reclaim
     * in one frame would evict the glyphs of the earlier runs, which they need again in the
     * next frame (wui_tk_font_atlas_begin_frame()). */
    wui_tk_status st = font_layout_lh_locked(sys, chain, rp.desc.size_px, dpr,
                                             wui_tk_vec2f_make(0.0f, 0.0f), utf8, rp.wrap_width,
                                             rp.line_height, rp.icon_y_offset,
                                             LAYOUT_SCRATCH_BAKED, NULL, 0u, &count, NULL,
                                             NULL, NULL);
    if (st == WUI_TK_OK && !full_before && sys->atlas.overflowed &&
        !sys->atlas.frame_reclaimed) {
        /* The run has not been drawn yet, so emptying the atlas here loses no bitmap that
         * this run needs. */
        wui_tk_font_reclaim_atlas_locked(sys);
        st = font_layout_lh_locked(sys, chain, rp.desc.size_px, dpr,
                                   wui_tk_vec2f_make(0.0f, 0.0f), utf8, rp.wrap_width,
                                   rp.line_height, rp.icon_y_offset, LAYOUT_SCRATCH_BAKED,
                                   NULL, 0u, &count, NULL, NULL, NULL);
    }
    if (st == WUI_TK_OK && count > 0u &&
        !WUI_TK_GROW(sys->scratch_run, sys->scratch_run_cap, count)) {
        st = WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (st != WUI_TK_OK) {
        memset(alayout, 0, sizeof(*alayout));
        wui_tk_font_mutex_unlock(&sys->mutex);
        return st;
    }

    const bool has_rgba8 = sys->atlas.rgba8_pixels != NULL;
    uint32_t n = 0u;
    uint32_t dropped = 0u;
    bool had_missing_or_fallback = false;
    for (uint32_t i = 0u; i < count; i++) {
        const wui_tk_shaped_glyph *g = &sys->scratch_glyphs[i];
        if ((g->flags & (WUI_TK_GLYPH_MISSING | WUI_TK_GLYPH_FALLBACK_5X7)) != 0u) {
            had_missing_or_fallback = true;
        }
        if ((g->flags & WUI_TK_GLYPH_DROPPED) != 0u) {
            dropped++;
            continue;
        }
        if ((g->flags & WUI_TK_GLYPH_VISIBLE) == 0u || g->atlas_width == 0u ||
            g->atlas_height == 0u) {
            continue;
        }
        uint16_t kind = has_rgba8
            ? (uint16_t)(g->flags & (WUI_TK_GLYPH_COLOR | WUI_TK_GLYPH_SUBPX))
            : 0u;
        sys->scratch_run[n++] = (wui_tk_font_run_glyph){
            .x = font_physical_px(g->quad.x, dpr),
            .y = font_physical_px(g->quad.y, dpr),
            .atlas_x = (uint16_t)g->atlas_x,
            .atlas_y = (uint16_t)g->atlas_y,
            .width = g->atlas_width,
            .height = g->atlas_height,
            .flags = kind,
        };
    }

    if (rcache && dropped == 0u && !sys->atlas.overflowed && !had_missing_or_fallback &&
        n <= WUI_TK_RUN_CACHE_MAX_GLYPHS) {
        if (rcache->epoch != sys->epoch || rcache->shape_epoch != sys->shape_epoch ||
            rcache->key_used + (uint32_t)utf8.len > WUI_TK_RUN_CACHE_KEY_POOL ||
            rcache->glyph_used + n > WUI_TK_RUN_CACHE_GLYPH_POOL) {
            run_cache_reset(rcache, sys->epoch, sys->shape_epoch);
        }
        uint32_t way = WUI_TK_RUN_CACHE_WAYS;
        for (uint32_t w = 0u; w < WUI_TK_RUN_CACHE_WAYS; w++) {
            if (rcache->tags[rset][w] == 0u) {
                way = w;
                break;
            }
        }
        if (way == WUI_TK_RUN_CACHE_WAYS) {
            way = plru4_victim(rcache->lru_bits[rset]);
        }
        uint32_t key_off = rcache->key_used;
        uint32_t glyph_off = rcache->glyph_used;
        memcpy(rcache->key_pool + key_off, utf8.data, utf8.len);
        if (n > 0u) {
            memcpy(rcache->glyph_pool + glyph_off, sys->scratch_run,
                   (size_t)n * sizeof(wui_tk_font_run_glyph));
        }
        rcache->key_used = key_off + (uint32_t)utf8.len;
        rcache->glyph_used = glyph_off + n;
        wui_tk_run_cache_slot *sl = &rcache->slots[rbase + way];
        sl->hash = rhash;
        sl->key_off = key_off;
        sl->glyph_off = glyph_off;
        sl->size_px = rp.desc.size_px;
        sl->wrap_width = rp.wrap_width;
        sl->line_height = rp.line_height;
        sl->icon_y_offset = rp.icon_y_offset;
        sl->key_len = (uint16_t)utf8.len;
        sl->glyph_count = (uint16_t)n;
        sl->chain = (uint8_t)chain;
        rcache->tags[rset][way] = rtag;
        rcache->lru_bits[rset] = plru4_touch(rcache->lru_bits[rset], way);
    }

    alayout->glyphs = sys->scratch_run;
    alayout->glyph_count = n;
    alayout->dropped_count = dropped;
    font_fill_run_layout_atlas_locked(sys, session, alayout);
    wui_tk_font_mutex_unlock(&sys->mutex);
    return WUI_TK_OK;
}

wui_tk_status wui_tk_font_hit_test_x(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    wui_tk_str utf8,
    float x_px,
    size_t *out_byte_offset,
    float *out_caret_x) {
    if (out_byte_offset) {
        *out_byte_offset = 0u;
    }
    if (out_caret_x) {
        *out_caret_x = 0.0f;
    }
    if (!sys || role >= WUI_TK_FONT_ROLE_COUNT) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (wui_tk_str_is_empty(utf8) || !(x_px > 0.0f)) {
        return WUI_TK_OK;
    }

    wui_tk_font_mutex_lock(&sys->mutex);
    uint32_t count = 0u;
    wui_tk_status st = font_layout_locked(
        sys, role, size_px, sys->dpr, wui_tk_vec2f_make(0.0f, 0.0f),
        utf8, 0.0f, LAYOUT_SCRATCH_METRICS, NULL, 0u, &count, NULL);
    if (st != WUI_TK_OK || count == 0u) {
        wui_tk_font_mutex_unlock(&sys->mutex);
        return st;
    }

    const wui_tk_shaped_glyph *glyphs = sys->scratch_glyphs;
    float pen_x = 0.0f;
    size_t hit_byte = utf8.len;
    float hit_x = 0.0f;
    bool snapped = false;

    for (uint32_t i = 0u; i < count; i++) {
        float adv = glyphs[i].advance_x;
        if (x_px < pen_x + adv * 0.5f) {
            hit_byte = (size_t)glyphs[i].byte_offset;
            hit_x = pen_x;
            snapped = true;
            break;
        }
        pen_x += adv;
    }
    wui_tk_font_mutex_unlock(&sys->mutex);

    if (!snapped) {
        hit_byte = utf8.len;
        hit_x = pen_x;
    }
    if (out_byte_offset) {
        *out_byte_offset = hit_byte;
    }
    if (out_caret_x) {
        *out_caret_x = hit_x;
    }
    return WUI_TK_OK;
}

wui_tk_status wui_tk_font_word_break(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    wui_tk_str utf8,
    float max_width_px,
    size_t *out_byte_end,
    float *out_line_width) {
    if (out_byte_end) {
        *out_byte_end = 0u;
    }
    if (out_line_width) {
        *out_line_width = 0.0f;
    }
    if (!sys || role >= WUI_TK_FONT_ROLE_COUNT) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (wui_tk_str_is_empty(utf8)) {
        return WUI_TK_OK;
    }

    /* Stop at the first newline so word_break inspects at most one paragraph. */
    size_t nl_pos = utf8.len;
    bool has_nl = wui_tk_str_find_char(utf8, '\n', &nl_pos);
    wui_tk_str para = wui_tk_str_slice(utf8, 0u, has_nl ? nl_pos : utf8.len);
    if (wui_tk_str_is_empty(para)) {
        if (out_byte_end) {
            *out_byte_end = has_nl ? (nl_pos + 1u) : 0u;
        }
        return WUI_TK_OK;
    }

    wui_tk_font_mutex_lock(&sys->mutex);
    uint32_t count = 0u;
    wui_tk_status st = font_layout_locked(
        sys, role, size_px, sys->dpr, wui_tk_vec2f_make(0.0f, 0.0f),
        para, 0.0f, LAYOUT_SCRATCH_METRICS, NULL, 0u, &count, NULL);
    if (st != WUI_TK_OK || count == 0u) {
        wui_tk_font_mutex_unlock(&sys->mutex);
        return st;
    }

    const wui_tk_shaped_glyph *glyphs = sys->scratch_glyphs;
    float acc_w = 0.0f;
    size_t last_break_end = 0u;
    float last_break_w = 0.0f;
    size_t fit_end = para.len;
    float fit_w = 0.0f;
    bool exceeded = false;

    for (uint32_t i = 0u; i < count; i++) {
        float next_w = acc_w + glyphs[i].advance_x;
        if (max_width_px > 0.0f && i > 0u && next_w > max_width_px) {
            exceeded = true;
            if (last_break_end > 0u) {
                fit_end = last_break_end;
                fit_w = last_break_w;
            } else {
                fit_end = (size_t)glyphs[i].byte_offset;
                fit_w = acc_w;
            }
            break;
        }
        acc_w = next_w;
        fit_w = acc_w;
        if (glyphs[i].codepoint == (uint32_t)' ' || glyphs[i].codepoint == (uint32_t)'\t') {
            last_break_end = (i + 1u < count) ? (size_t)glyphs[i + 1u].byte_offset : para.len;
            last_break_w = acc_w;
        }
    }
    wui_tk_font_mutex_unlock(&sys->mutex);

    if (!exceeded && has_nl) {
        fit_end = nl_pos + 1u;
    }
    if (fit_end == 0u && para.len > 0u) {
        uint32_t dummy = 0u;
        int n = wui_tk_utf8_decode_one(para, &dummy);
        fit_end = n > 0 ? (size_t)n : 1u;
    }

    if (out_byte_end) {
        *out_byte_end = fit_end;
    }
    if (out_line_width) {
        *out_line_width = fit_w;
    }
    return WUI_TK_OK;
}

wui_tk_status wui_tk_font_measure_text_desc(
    wui_tk_font_system *sys,
    const wui_tk_font_desc *desc,
    wui_tk_str utf8,
    float wrap_width_px,
    wui_tk_text_bounds *out_bounds) {
    if (!sys || !desc) {
        if (out_bounds) {
            memset(out_bounds, 0, sizeof(*out_bounds));
        }
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_font_mutex_lock(&sys->mutex);
    uint32_t chain = font_chain_for_desc_locked(sys, desc);
    wui_tk_status st = font_measure_cached_locked(
        sys, chain, desc->size_px, font_desc_dpr(sys, desc), utf8, wrap_width_px, out_bounds);
    wui_tk_font_mutex_unlock(&sys->mutex);
    return st;
}

/* Returns the bytes of utf8 before the first line feed, without trailing carriage returns. */
static wui_tk_str font_first_line(wui_tk_str utf8) {
    size_t nl_pos = utf8.len;
    if (!wui_tk_str_find_char(utf8, '\n', &nl_pos)) {
        nl_pos = utf8.len;
    }
    wui_tk_str line = wui_tk_str_slice(utf8, 0u, nl_pos);
    while (line.len > 0u && line.data[line.len - 1u] == '\r') {
        line.len--;
    }
    return line;
}

/* Distribute glyph advances over grapheme starts in logical order. A
 * ligature can span several possible caret positions. */
static wui_tk_status font_collect_carets_locked(wui_tk_font_system *sys, wui_tk_str line,
                                               uint32_t glyph_count, uint32_t *out_cp_count) {
    *out_cp_count = 0u;
    /* Decoding again restores the code point and byte arrays that the layout used, because
     * glyph clusters index them. */
    uint32_t cp_count = decode_utf8_stream_locked(sys, line, NULL);
    if (cp_count == UINT32_MAX) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (cp_count == 0u) {
        return WUI_TK_OK;
    }
    if (!WUI_TK_GROW(sys->scratch_caret, sys->scratch_caret_cap, cp_count)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    wui_tk_font_caret_tmp *ct = sys->scratch_caret;
    memset(ct, 0, (size_t)cp_count * sizeof(*ct));
    for (uint32_t g = 0u; g < glyph_count; g++) {
        uint32_t k = sys->scratch_glyphs[g].cluster;
        if (k < cp_count) {
            ct[k].advance += sys->scratch_glyphs[g].advance_x;
            ct[k].glyphs++;
        }
    }

    wui_tk_uax29_grapheme_state gs;
    wui_tk_uax29_grapheme_reset(&gs, wui_tk_uax29_prop_for(sys->scratch_cps[0]));
    ct[0].grapheme_start = true;
    for (uint32_t k = 1u; k < cp_count; k++) {
        wui_tk_uax29_prop cur = wui_tk_uax29_prop_for(sys->scratch_cps[k]);
        if (wui_tk_uax29_grapheme_should_break(&gs, cur)) {
            ct[k].grapheme_start = true;
            wui_tk_uax29_grapheme_reset(&gs, cur);
        } else {
            wui_tk_uax29_grapheme_advance(&gs, cur);
        }
    }

    uint32_t k = 0u;
    while (k < cp_count) {
        if (ct[k].glyphs == 0u) {
            k++;
            continue;
        }
        uint32_t end = k + 1u;
        uint32_t starts = 1u;
        while (end < cp_count && ct[end].glyphs == 0u) {
            if (ct[end].grapheme_start) {
                starts++;
            }
            end++;
        }
        if (starts > 1u) {
            float share = ct[k].advance / (float)starts;
            ct[k].advance = share;
            for (uint32_t j = k + 1u; j < end; j++) {
                if (ct[j].grapheme_start) {
                    ct[j].advance = share;
                }
            }
        }
        k = end;
    }
    *out_cp_count = cp_count;
    return WUI_TK_OK;
}

static wui_tk_status font_caret_layout_locked(wui_tk_font_system *sys, uint32_t chain,
                                              float size_px, float dpr, wui_tk_str line,
                                              uint32_t *out_cp_count) {
    *out_cp_count = 0u;
    if (wui_tk_str_is_empty(line)) {
        return WUI_TK_OK;
    }
    uint32_t glyph_count = 0u;
    wui_tk_status st = font_layout_lh_locked(
        sys, chain, size_px, dpr, wui_tk_vec2f_make(0.0f, 0.0f),
        line, 0.0f, 0.0f, 0.0f, LAYOUT_SCRATCH_METRICS, NULL, 0u, &glyph_count, NULL, NULL, NULL);
    return st == WUI_TK_OK ? font_collect_carets_locked(sys, line, glyph_count, out_cp_count) : st;
}

wui_tk_status wui_tk_font_caret_x_desc(
    wui_tk_font_system *sys,
    const wui_tk_font_desc *desc,
    wui_tk_str utf8,
    size_t byte_offset,
    float *out_caret_x) {
    if (out_caret_x) {
        *out_caret_x = 0.0f;
    }
    if (!sys || !desc || !out_caret_x) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_str line = font_first_line(utf8);
    size_t target = byte_offset < line.len ? byte_offset : line.len;

    wui_tk_font_mutex_lock(&sys->mutex);
    uint32_t chain = font_chain_for_desc_locked(sys, desc);
    uint32_t cp_count = 0u;
    wui_tk_status st = font_caret_layout_locked(sys, chain, desc->size_px,
                                                font_desc_dpr(sys, desc), line, &cp_count);
    if (st != WUI_TK_OK) {
        wui_tk_font_mutex_unlock(&sys->mutex);
        return st;
    }
    const wui_tk_font_caret_tmp *ct = sys->scratch_caret;
    float pen = 0.0f;
    float x = 0.0f;
    uint32_t k = 0u;
    for (; k < cp_count; k++) {
        if (ct[k].grapheme_start) {
            if ((size_t)sys->scratch_bytes[k] > target) {
                break;
            }
            x = pen;
        }
        pen += ct[k].advance;
    }
    if (k == cp_count && target >= line.len) {
        x = pen;
    }
    wui_tk_font_mutex_unlock(&sys->mutex);
    *out_caret_x = x;
    return WUI_TK_OK;
}

wui_tk_status wui_tk_font_hit_test_desc(
    wui_tk_font_system *sys,
    const wui_tk_font_desc *desc,
    wui_tk_str utf8,
    float x_px,
    size_t *out_byte_offset,
    float *out_caret_x) {
    if (out_byte_offset) {
        *out_byte_offset = 0u;
    }
    if (out_caret_x) {
        *out_caret_x = 0.0f;
    }
    if (!sys || !desc || !out_byte_offset) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_str line = font_first_line(utf8);
    if (wui_tk_str_is_empty(line) || !(x_px > 0.0f)) {
        return WUI_TK_OK;
    }

    wui_tk_font_mutex_lock(&sys->mutex);
    uint32_t chain = font_chain_for_desc_locked(sys, desc);
    uint32_t cp_count = 0u;
    wui_tk_status st = font_caret_layout_locked(sys, chain, desc->size_px,
                                                font_desc_dpr(sys, desc), line, &cp_count);
    if (st != WUI_TK_OK) {
        wui_tk_font_mutex_unlock(&sys->mutex);
        return st;
    }
    const wui_tk_font_caret_tmp *ct = sys->scratch_caret;
    float pen = 0.0f;
    float prev_x = 0.0f;
    size_t prev_byte = 0u;
    bool have_prev = false;
    bool hit = false;
    size_t hit_byte = line.len;
    float hit_x = 0.0f;
    for (uint32_t k = 0u; k < cp_count; k++) {
        if (ct[k].grapheme_start) {
            if (have_prev && x_px < (prev_x + pen) * 0.5f) {
                hit = true;
                hit_byte = prev_byte;
                hit_x = prev_x;
                break;
            }
            prev_x = pen;
            prev_byte = (size_t)sys->scratch_bytes[k];
            have_prev = true;
        }
        pen += ct[k].advance;
    }
    if (!hit) {
        if (have_prev && x_px < (prev_x + pen) * 0.5f) {
            hit_byte = prev_byte;
            hit_x = prev_x;
        } else {
            hit_byte = line.len;
            hit_x = pen;
        }
    }
    wui_tk_font_mutex_unlock(&sys->mutex);
    *out_byte_offset = hit_byte;
    if (out_caret_x) {
        *out_caret_x = hit_x;
    }
    return WUI_TK_OK;
}

static bool font_line_fits(uint8_t flags, float width, float limit) {
    return ((flags & WUI_TK_MEASURE_FLAG_SIMPLE_FIT) && width <= limit + 1e-3f) ||
           ((flags & WUI_TK_MEASURE_FLAG_MONOTONIC_FIT) && width <= limit + 0.5e-3f);
}

wui_tk_status wui_tk_font_fit_text_desc(
    wui_tk_font_system *sys,
    const wui_tk_font_desc *desc,
    wui_tk_str utf8,
    float max_width_px,
    size_t *out_byte_len,
    float *out_width) {
    if (out_byte_len) {
        *out_byte_len = 0u;
    }
    if (out_width) {
        *out_width = 0.0f;
    }
    if (!sys || !desc || !out_byte_len) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_str line = font_first_line(utf8);
    if (wui_tk_str_is_empty(line) || !(max_width_px > 0.0f)) {
        return WUI_TK_OK;
    }

    wui_tk_font_mutex_lock(&sys->mutex);
    uint32_t chain = font_chain_for_desc_locked(sys, desc);
    float eff_dpr = font_desc_dpr(sys, desc);
    bool cacheable = line.data != NULL && line.len > 0u &&
                     line.len <= WUI_TK_MEASURE_CACHE_MAX_KEY_LEN &&
                     chain < WUI_TK_FONT_CHAIN_COUNT;
    int32_t size_key = 0;
    uint64_t mhash = 0u;
    uint32_t mset = 0u;
    uint8_t mtag = 0u;
    bool already_cached = false;
    if (cacheable) {
        size_key = font_size_key_of(desc->size_px);
        const wui_tk_measure_cache_slot *sl = measure_cache_lookup_locked(
            sys, chain, size_key, eff_dpr, 0.0f, line, &mhash, &mset, &mtag);
        if (sl) {
            already_cached = true;
            if (font_line_fits(sl->flags, sl->width, max_width_px)) {
                float w = sl->width;
                wui_tk_font_mutex_unlock(&sys->mutex);
                *out_byte_len = line.len;
                if (out_width) {
                    *out_width = w;
                }
                return WUI_TK_OK;
            }
        }
    }
    uint32_t glyph_count = 0u;
    wui_tk_text_bounds bounds;
    bool had_missing = false;
    uint8_t fit_flags = 0u;
    bool want_cache = cacheable && !already_cached;
    wui_tk_status st = font_layout_lh_locked(
        sys, chain, desc->size_px, eff_dpr, wui_tk_vec2f_make(0.0f, 0.0f), line,
        0.0f, 0.0f, 0.0f, LAYOUT_SCRATCH_METRICS, NULL, 0u, &glyph_count,
        &bounds, &had_missing, &fit_flags);
    if (st != WUI_TK_OK) {
        wui_tk_font_mutex_unlock(&sys->mutex);
        return st;
    }
    if (want_cache && !had_missing) {
        measure_cache_insert_locked(
            sys, chain, size_key, eff_dpr, 0.0f, line, mhash, mset, mtag, &bounds, fit_flags);
    }
    /* Nonnegative advances guarantee that every prefix fits when the
     * complete line fits. Only a partial fit needs individual carets. */
    if (font_line_fits(fit_flags, bounds.width, max_width_px)) {
        wui_tk_font_mutex_unlock(&sys->mutex);
        *out_byte_len = line.len;
        if (out_width) {
            *out_width = bounds.width;
        }
        return WUI_TK_OK;
    }
    uint32_t cp_count = 0u;
    st = font_collect_carets_locked(sys, line, glyph_count, &cp_count);
    if (st != WUI_TK_OK) {
        wui_tk_font_mutex_unlock(&sys->mutex);
        return st;
    }
    /* The tolerance absorbs float rounding, so a width that a measurement returned fits the
     * same string again. */
    float limit = max_width_px + 1e-3f;
    const wui_tk_font_caret_tmp *ct = sys->scratch_caret;
    float pen = 0.0f;
    size_t fit_byte = 0u;
    float fit_w = 0.0f;
    bool exceeded = false;
    for (uint32_t k = 0u; k < cp_count; k++) {
        if (ct[k].grapheme_start) {
            if (pen > limit) {
                exceeded = true;
                break;
            }
            fit_byte = (size_t)sys->scratch_bytes[k];
            fit_w = pen;
        }
        pen += ct[k].advance;
    }
    if (!exceeded && pen <= limit) {
        fit_byte = line.len;
        fit_w = pen;
    }
    wui_tk_font_mutex_unlock(&sys->mutex);
    *out_byte_len = fit_byte;
    if (out_width) {
        *out_width = fit_w;
    }
    return WUI_TK_OK;
}

static int32_t font_clamp_double_to_i32(double d) {
    if (!isfinite(d)) {
        return 0;
    }
    if (d <= (double)INT32_MIN) {
        return INT32_MIN;
    }
    if (d >= (double)INT32_MAX) {
        return INT32_MAX;
    }
    return (int32_t)d;
}

static int32_t font_floor_i32(float v) {
    return font_clamp_double_to_i32(floor((double)v));
}

static int32_t font_ceil_i32(float v) {
    return font_clamp_double_to_i32(ceil((double)v));
}

static void font_record_glyph_damage(
    wui_tk_damage *damage,
    const wui_tk_xform *xforms, uint32_t xform_count, uint32_t current_xform_slot,
    const wui_tk_clip_rect *clips, uint32_t clip_count, uint32_t current_clip_slot,
    wui_tk_rect2f local_rect) {
    if ((damage->flags & WUI_TK_DAMAGE_ALL) != 0u || wui_tk_rect2f_is_empty(local_rect)) {
        return;
    }
    wui_tk_xform xf = (current_xform_slot < xform_count)
        ? xforms[current_xform_slot]
        : wui_tk_xform_identity();
    wui_tk_rect2f world;
    if (xf.xx == 0.0f && xf.xy == 0.0f && xf.yx == 0.0f && xf.yy == 0.0f) {
        world = wui_tk_rect2f_from_minmax(
            local_rect.x + xf.dx,
            local_rect.y + xf.dy,
            (local_rect.x + local_rect.width) + xf.dx,
            (local_rect.y + local_rect.height) + xf.dy);
    } else {
        wui_tk_vec2f corners[4] = {
            wui_tk_xform_apply(xf, wui_tk_vec2f_make(local_rect.x, local_rect.y)),
            wui_tk_xform_apply(xf, wui_tk_vec2f_make(local_rect.x + local_rect.width, local_rect.y)),
            wui_tk_xform_apply(xf, wui_tk_vec2f_make(local_rect.x + local_rect.width, local_rect.y + local_rect.height)),
            wui_tk_xform_apply(xf, wui_tk_vec2f_make(local_rect.x, local_rect.y + local_rect.height))
        };
        float min_x = corners[0].x;
        float max_x = corners[0].x;
        float min_y = corners[0].y;
        float max_y = corners[0].y;
        for (int i = 1; i < 4; i++) {
            if (corners[i].x < min_x) min_x = corners[i].x;
            if (corners[i].x > max_x) max_x = corners[i].x;
            if (corners[i].y < min_y) min_y = corners[i].y;
            if (corners[i].y > max_y) max_y = corners[i].y;
        }
        world = wui_tk_rect2f_from_minmax(min_x, min_y, max_x, max_y);
    }
    if (current_clip_slot < clip_count) {
        wui_tk_rect2f clip = wui_tk_clip_rect_to_rect2f(clips[current_clip_slot]);
        world = wui_tk_rect2f_intersect(world, clip);
    }
    if (wui_tk_rect2f_is_empty(world)) {
        return;
    }
    int32_t x0 = font_floor_i32(world.x);
    int32_t y0 = font_floor_i32(world.y);
    int32_t x1 = font_ceil_i32(world.x + world.width);
    int32_t y1 = font_ceil_i32(world.y + world.height);
    wui_tk_damage_add(damage, wui_tk_rect2i_make(
        x0, y0, wui_tk_sat_i32((int64_t)x1 - x0), wui_tk_sat_i32((int64_t)y1 - y0)));
}

static wui_tk_status font_emit_shaped_glyphs_direct(
    wui_tk_rect2f default_bounds,
    wui_tk_instance **instances, uint32_t *instance_count, uint32_t *instance_cap,
    wui_tk_clip_rect **clips, uint32_t *clip_count, uint32_t *clip_cap, uint32_t current_clip_slot,
    wui_tk_xform **xforms, uint32_t *xform_count, uint32_t *xform_cap, uint32_t current_xform_slot,
    wui_tk_damage *damage, uint32_t *textured_instance_count, uint32_t *scene_flags, uint8_t *overflow,
    const wui_tk_shaped_glyph *glyphs, uint32_t count, wui_tk_color color) {
    uint32_t vis_count = 0u;
    for (uint32_t i = 0u; i < count; i++) {
        const wui_tk_shaped_glyph *g = &glyphs[i];
        if ((g->flags & WUI_TK_GLYPH_VISIBLE) != 0u &&
            g->quad.width > 0.0f && g->quad.height > 0.0f) {
            vis_count++;
        }
    }
    if (vis_count == 0u) {
        return WUI_TK_OK;
    }
    if (*overflow) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    /* Glyphs are never WUI_TK_PRIM_TEXTURED, so adding them preserves TEX_COUNT_VALID. */
    if ((*scene_flags & WUI_TK_SCENE_FLAG_TEX_COUNT_VALID) == 0u && *instance_count == 0u) {
        *textured_instance_count = 0u;
        *scene_flags |= WUI_TK_SCENE_FLAG_TEX_COUNT_VALID;
    }
    if (*clip_count == 0u) {
        if (!WUI_TK_GROW(*clips, *clip_cap, 1u)) {
            *overflow = 1u;
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        wui_tk_rect2f root_bounds = wui_tk_rect2f_is_empty(default_bounds)
            ? wui_tk_rect2f_make(0.0f, 0.0f, 32768.0f, 32768.0f)
            : default_bounds;
        (*clips)[0] = wui_tk_clip_rect_from_rect2f(root_bounds);
        *clip_count = 1u;
    }
    if (*xform_count == 0u) {
        if (!WUI_TK_GROW(*xforms, *xform_cap, 1u)) {
            *overflow = 1u;
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        (*xforms)[0] = wui_tk_xform_identity();
        *xform_count = 1u;
    }
    if (vis_count > UINT32_MAX - *instance_count ||
        !WUI_TK_GROW(*instances, *instance_cap, *instance_count + vis_count)) {
        *overflow = 1u;
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    uint8_t cur_clip = current_clip_slot > 255u ? 255u : (uint8_t)current_clip_slot;
    uint8_t cur_xform = current_xform_slot > 255u ? 255u : (uint8_t)current_xform_slot;
    uint8_t easing_tex = wui_tk_pack_easing_and_texture(
        WUI_TK_EASING_LINEAR, (uint8_t)WUI_TK_TEX_SLOT_GLYPH_ATLAS);
    wui_tk_color zero_color = wui_tk_rgba(0u, 0u, 0u, 0u);
    bool track_damage = (damage->flags & WUI_TK_DAMAGE_ALL) == 0u;

    wui_tk_instance *dst = *instances + *instance_count;
    uint32_t written = 0u;
    float min_x = 0.0f;
    float min_y = 0.0f;
    float max_x = 0.0f;
    float max_y = 0.0f;

    for (uint32_t i = 0u; i < count; i++) {
        const wui_tk_shaped_glyph *g = &glyphs[i];
        if ((g->flags & WUI_TK_GLYPH_VISIBLE) == 0u ||
            g->quad.width <= 0.0f || g->quad.height <= 0.0f) {
            continue;
        }
        uint8_t corner_mode = 0u;
        if ((g->flags & WUI_TK_GLYPH_COLOR) != 0u) {
            corner_mode = 1u;
        } else if ((g->flags & WUI_TK_GLYPH_SUBPX) != 0u) {
            corner_mode = 2u;
        }
        wui_tk_instance *inst = &dst[written++];
        inst->x = g->quad.x;
        inst->y = g->quad.y;
        inst->width = g->quad.width;
        inst->height = g->quad.height;
        inst->delta_x = 0.0f;
        inst->delta_y = 0.0f;
        inst->uv_min_x = g->uv_min_x;
        inst->uv_min_y = g->uv_min_y;
        inst->uv_max_x = g->uv_max_x;
        inst->uv_max_y = g->uv_max_y;
        inst->fill_from = color;
        inst->fill_to = color;
        inst->border_from = zero_color;
        inst->border_to = zero_color;
        inst->anim_start_ms = 0u;
        inst->anim_duration_ms = 0u;
        inst->radius_q4 = 0u;
        inst->border_width_q4 = 0u;
        inst->angle_from_deg2 = 0;
        inst->angle_to_deg2 = 0;
        inst->transform_slot = cur_xform;
        inst->clip_slot = cur_clip;
        inst->kind_and_corners = wui_tk_pack_kind_and_corners(WUI_TK_PRIM_GLYPH, corner_mode);
        inst->easing_and_texture = easing_tex;

        if (track_damage) {
            float x0 = g->quad.x;
            float y0 = g->quad.y;
            float x1 = x0 + g->quad.width;
            float y1 = y0 + g->quad.height;
            if (written == 1u) {
                min_x = x0;
                min_y = y0;
                max_x = x1;
                max_y = y1;
            } else {
                if (x0 < min_x) min_x = x0;
                if (y0 < min_y) min_y = y0;
                if (x1 > max_x) max_x = x1;
                if (y1 > max_y) max_y = y1;
            }
        }
    }

    *instance_count += written;
    if (track_damage && written > 0u) {
        font_record_glyph_damage(
            damage, *xforms, *xform_count, current_xform_slot,
            *clips, *clip_count, current_clip_slot,
            wui_tk_rect2f_from_minmax(min_x, min_y, max_x, max_y));
    }
    return WUI_TK_OK;
}

wui_tk_status wui_tk_scene_add_shaped_glyphs(
    wui_tk_scene *scene,
    const wui_tk_shaped_glyph *glyphs,
    uint32_t count,
    wui_tk_color color) {
    if (!scene || (count > 0u && !glyphs)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return font_emit_shaped_glyphs_direct(
        scene->viewport,
        &scene->instances, &scene->instance_count, &scene->instance_cap,
        &scene->clips, &scene->clip_count, &scene->clip_cap, scene->current_clip_slot,
        &scene->xforms, &scene->xform_count, &scene->xform_cap, scene->current_xform_slot,
        &scene->damage, &scene->textured_instance_count, &scene->scene_flags, &scene->overflow,
        glyphs, count, color);
}

wui_tk_status wui_tk_slice_add_shaped_glyphs(
    wui_tk_slice *slice,
    const wui_tk_shaped_glyph *glyphs,
    uint32_t count,
    wui_tk_color color) {
    if (!slice || (count > 0u && !glyphs)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return font_emit_shaped_glyphs_direct(
        slice->bounds,
        &slice->instances, &slice->instance_count, &slice->instance_cap,
        &slice->clips, &slice->clip_count, &slice->clip_cap, slice->current_clip_slot,
        &slice->xforms, &slice->xform_count, &slice->xform_cap, slice->current_xform_slot,
        &slice->damage, &slice->textured_instance_count, &slice->scene_flags, &slice->overflow,
        glyphs, count, color);
}

static bool font_glyph_is_explicit_source_locked(
    const wui_tk_font_system *sys,
    uint32_t role,
    const wui_tk_shaped_glyph *sg) {
    if (!sys || !sg || role >= WUI_TK_FONT_ROLE_COUNT || sg->face.index == 0u) {
        return false;
    }
    const wui_tk_role_chain *chain = &sys->roles[role];
    for (uint32_t i = 0u; i < chain->source_count; i++) {
        if (chain->source_indices[i] == sg->face.index) {
            return true;
        }
    }
    if (role == WUI_TK_FONT_BOLD) {
        const wui_tk_role_chain *reg = &sys->roles[WUI_TK_FONT_REGULAR];
        for (uint32_t i = 0u; i < reg->source_count; i++) {
            if (reg->source_indices[i] == sg->face.index) {
                return true;
            }
        }
    }
    return false;
}

wui_tk_status wui_tk_font_find_glyph(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    uint32_t codepoint,
    bool allow_fallback,
    wui_tk_shaped_glyph *out_glyph) {
    if (out_glyph) {
        memset(out_glyph, 0, sizeof(*out_glyph));
    }
    if (!sys || !out_glyph || role >= WUI_TK_FONT_ROLE_COUNT || codepoint == 0u) {
        return WUI_TK_ERR_INVALID_ARG;
    }

    char utf8_buf[WUI_TK_UTF8_MAX_BYTES];
    int utf8_len = wui_tk_utf8_encode(codepoint, utf8_buf);
    if (utf8_len <= 0) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_str utf8 = wui_tk_str_from(utf8_buf, (size_t)utf8_len);

    wui_tk_font_mutex_lock(&sys->mutex);
    wui_tk_shaped_glyph sg = {0};
    uint32_t count = 0u;
    wui_tk_status st = font_layout_locked(
        sys, role, size_px, sys->dpr, wui_tk_vec2f_make(0.0f, 0.0f),
        utf8, 0.0f, LAYOUT_OUT_BUFFER, &sg, 1u, &count, NULL);
    if (st != WUI_TK_OK || count == 0u) {
        wui_tk_font_mutex_unlock(&sys->mutex);
        return st != WUI_TK_OK ? st : WUI_TK_ERR_NOT_FOUND;
    }

    if ((sg.flags & (WUI_TK_GLYPH_MISSING | WUI_TK_GLYPH_FALLBACK_5X7)) != 0u &&
        sys->roles[role].source_count > 0u) {
        sys->has_missing_glyphs = true;
    }

    if (!allow_fallback && !font_glyph_is_explicit_source_locked(sys, role, &sg)) {
        wui_tk_font_mutex_unlock(&sys->mutex);
        memset(out_glyph, 0, sizeof(*out_glyph));
        return WUI_TK_ERR_NOT_FOUND;
    }
    *out_glyph = sg;
    wui_tk_font_mutex_unlock(&sys->mutex);
    return WUI_TK_OK;
}

void wui_tk_font_prepare_cap_metrics(wui_tk_font_system *sys, float scale) {
    if (!sys) {
        return;
    }
    float eff_scale = (scale > 0.0f && isfinite(scale)) ? scale : 1.0f;
    static const float standard_sizes[4] = { 12.0f, 13.0f, 16.0f, 24.0f };
    wui_tk_font_mutex_lock(&sys->mutex);
    for (uint32_t r = 0u; r < WUI_TK_FONT_ROLE_COUNT; r++) {
        if (sys->roles[r].source_count == 0u) {
            continue;
        }
        for (size_t s = 0u; s < 4u; s++) {
            wui_tk_size_bucket *b = wui_tk_font_ensure_bucket_locked(
                sys, r, standard_sizes[s] * eff_scale, sys->dpr);
            (void)b;
        }
    }
    wui_tk_font_mutex_unlock(&sys->mutex);
}

bool wui_tk_font_discard_missing_glyphs(wui_tk_font_system *sys) {
    if (!sys) {
        return false;
    }
    wui_tk_font_mutex_lock(&sys->mutex);
    bool discarded = sys->has_missing_glyphs;
    sys->has_missing_glyphs = false;
    /* Discarded placeholders re-resolve their code points on the next layout, which must
     * query the platform again instead of replaying a recorded miss. */
    font_clear_fallback_misses_locked(sys);

    for (uint32_t r = 0u; r < WUI_TK_FONT_CHAIN_COUNT; r++) {
        wui_tk_role_chain *chain = font_chain_at(sys, r);
        if (!chain) {
            continue;
        }
        for (uint32_t bi = 0u; bi < chain->bucket_count; bi++) {
            wui_tk_size_bucket *b = &chain->buckets[bi];
            if (!b->glyphs || b->glyph_count == 0u) {
                continue;
            }
            bool bucket_has_missing = false;
            for (uint32_t gi = 0u; gi < b->glyph_cap; gi++) {
                const wui_tk_baked_glyph *e = &b->glyphs[gi];
                if (e->occupied &&
                    (e->shaped.flags & (WUI_TK_GLYPH_MISSING | WUI_TK_GLYPH_FALLBACK_5X7)) != 0u) {
                    bucket_has_missing = true;
                    break;
                }
            }
            if (!bucket_has_missing) {
                continue;
            }
            discarded = true;
            wui_tk_baked_glyph *kept = (wui_tk_baked_glyph *)malloc(
                (size_t)b->glyph_count * sizeof(*kept));
            if (!kept) {
                continue;
            }
            uint32_t kept_count = 0u;
            for (uint32_t gi = 0u; gi < b->glyph_cap; gi++) {
                const wui_tk_baked_glyph *e = &b->glyphs[gi];
                if (!e->occupied) {
                    continue;
                }
                if ((e->shaped.flags & (WUI_TK_GLYPH_MISSING | WUI_TK_GLYPH_FALLBACK_5X7)) != 0u) {
                    continue;
                }
                kept[kept_count++] = *e;
            }
            memset(b->glyphs, 0, (size_t)b->glyph_cap * sizeof(*b->glyphs));
            b->glyph_count = 0u;
            uint32_t mask = b->glyph_cap - 1u;
            for (uint32_t ki = 0u; ki < kept_count; ki++) {
                uint32_t slot = (uint32_t)(kept[ki].hash & mask);
                while (b->glyphs[slot].occupied) {
                    slot = (slot + 1u) & mask;
                }
                b->glyphs[slot] = kept[ki];
                b->glyph_count++;
            }
            free(kept);
        }
    }
    if (discarded) {
        sys->epoch++;
        sys->shape_epoch++;
        sys->layout_epoch++;
    }
    wui_tk_font_mutex_unlock(&sys->mutex);
    return discarded;
}

#ifdef _WIN32
static DWORD WINAPI font_scan_worker_proc(LPVOID param) {
#else
static void *font_scan_worker_proc(void *param) {
#endif
    wui_tk_font_system *sys = (wui_tk_font_system *)param;
    if (sys && !atomic_load_explicit(&sys->scan_cancel, memory_order_acquire) &&
        (sys->sys_flags & WUI_TK_FONT_SYS_DISABLE_SYSTEM_FONTS) == 0u &&
        sys->backend && sys->backend->warmup_system_fonts) {
        (void)sys->backend->warmup_system_fonts(sys);
    }
    if (sys) {
        atomic_store_explicit(&sys->scan_ready, true, memory_order_release);
        if (!atomic_load_explicit(&sys->scan_cancel, memory_order_acquire) &&
            sys->scan_wake_fn) {
            sys->scan_wake_fn(sys->scan_wake_user);
        }
    }
#ifdef _WIN32
    return 0u;
#else
    return NULL;
#endif
}

void wui_tk_font_set_scan_wake(
    wui_tk_font_system *sys,
    wui_tk_font_scan_wake_fn on_ready,
    void *userdata) {
    if (!sys || atomic_load_explicit(&sys->scan_started, memory_order_acquire)) {
        return;
    }
    sys->scan_wake_fn = on_ready;
    sys->scan_wake_user = userdata;
}

void wui_tk_font_start_system_scan(
    wui_tk_font_system *sys,
    wui_tk_font_scan_wake_fn on_ready,
    void *userdata) {
    if (!sys) {
        return;
    }
    bool expected = false;
    if (!atomic_compare_exchange_strong_explicit(
            &sys->scan_started, &expected, true,
            memory_order_acq_rel, memory_order_acquire)) {
        return;
    }
    if (on_ready) {
        sys->scan_wake_fn = on_ready;
        sys->scan_wake_user = userdata;
    }
    wui_tk_font_scan_wake_fn wake = sys->scan_wake_fn;
    void *wake_user = sys->scan_wake_user;
    if ((sys->sys_flags & WUI_TK_FONT_SYS_DISABLE_SYSTEM_FONTS) != 0u ||
        !sys->backend || !sys->backend->warmup_system_fonts) {
        atomic_store_explicit(&sys->scan_ready, true, memory_order_release);
        if (wake) {
            wake(wake_user);
        }
        return;
    }
#ifdef _WIN32
    sys->scan_thread = CreateThread(NULL, 0u, font_scan_worker_proc, sys, 0u, NULL);
    if (!sys->scan_thread) {
        atomic_store_explicit(&sys->scan_ready, true, memory_order_release);
        if (wake) {
            wake(wake_user);
        }
    }
#else
    if (pthread_create(&sys->scan_thread, NULL, font_scan_worker_proc, sys) == 0) {
        sys->scan_thread_created = true;
    } else {
        atomic_store_explicit(&sys->scan_ready, true, memory_order_release);
        if (wake) {
            wake(wake_user);
        }
    }
#endif
}

bool wui_tk_font_poll_system_scan(wui_tk_font_system *sys) {
    if (!sys || sys->scan_applied ||
        !atomic_load_explicit(&sys->scan_ready, memory_order_acquire)) {
        return false;
    }
    /* Placeholders cached after the scan finished record glyphs that no face covers, and
     * discarding them on every poll would advance the epoch each frame such a glyph is shown. */
    sys->scan_applied = true;
    if (wui_tk_font_discard_missing_glyphs(sys)) {
        atomic_fetch_add_explicit(&sys->fallback_epoch, 1u, memory_order_release);
        return true;
    }
    return false;
}

bool wui_tk_font_system_scan_is_started(const wui_tk_font_system *sys) {
    return sys != NULL && atomic_load_explicit(&sys->scan_started, memory_order_acquire);
}

bool wui_tk_font_system_scan_is_ready(const wui_tk_font_system *sys) {
    return sys != NULL && atomic_load_explicit(&sys->scan_ready, memory_order_acquire);
}

uint64_t wui_tk_font_fallback_epoch(const wui_tk_font_system *sys) {
    return sys ? (uint64_t)atomic_load_explicit(&sys->fallback_epoch, memory_order_acquire) : 0u;
}
