/* Monospace grid shaping, quarter-pixel phase placement, and lock-free parallel glyph cache. */

#include "font/internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static uint64_t grid_cache_key(uint32_t role, int32_t size_key, uint32_t cp,
                               uint32_t style_flags, uint8_t phase) {
    uint64_t h = WUI_TK_HASH64_BASIS;
    h = wui_tk_hash64_step(h, role);
    h = wui_tk_hash64_step(h, (uint32_t)size_key);
    h = wui_tk_hash64_step(h, cp);
    h = wui_tk_hash64_step(h, style_flags);
    h = wui_tk_hash64_step(h, (uint32_t)(phase & 3u));
    return wui_tk_hash64_finish(h);
}

void wui_tk_grid_cache_clear(wui_tk_font_system *sys) {
    if (!sys) {
        return;
    }
    wui_tk_grid_slot *slots = atomic_load_explicit(&sys->grid_slots, memory_order_acquire);
    if (slots) {
        for (uint32_t i = 0u; i < WUI_TK_FONT_GRID_SLOTS; i++) {
            wui_tk_grid_entry *e = atomic_exchange_explicit(
                &slots[i].entry, NULL, memory_order_acq_rel);
            free(e);
        }
    }
    while (sys->deferred_head) {
        wui_tk_grid_entry *next = sys->deferred_head->next_deferred;
        free(sys->deferred_head);
        sys->deferred_head = next;
    }
}

static float grid_sanitize_size_px(float size_px) {
    if (!isfinite(size_px) || !(size_px > 0.0f)) {
        return WUI_TK_FONT_DEFAULT_SIZE_PX;
    }
    return size_px > 4096.0f ? 4096.0f : size_px;
}

void wui_tk_grid_cache_refresh_uvs(wui_tk_font_system *sys) {
    if (!sys) {
        return;
    }
    wui_tk_grid_slot *slots = atomic_load_explicit(&sys->grid_slots, memory_order_acquire);
    if (!slots) {
        return;
    }
    bool parallel = atomic_load_explicit(&sys->parallel_mode, memory_order_acquire);
    for (uint32_t i = 0u; i < WUI_TK_FONT_GRID_SLOTS; i++) {
        wui_tk_grid_entry *e = atomic_load_explicit(&slots[i].entry, memory_order_acquire);
        if (!e || (e->glyph.flags & WUI_TK_GLYPH_VISIBLE) == 0u) {
            continue;
        }
        if (!parallel) {
            wui_tk_atlas_fill_uv(&sys->atlas, e->glyph.atlas_x, e->glyph.atlas_y,
                                 e->glyph.atlas_width, e->glyph.atlas_height, &e->glyph);
            continue;
        }
        /* Publish a fresh copy and defer retirement so lock-free readers never see torn UVs. */
        wui_tk_grid_entry *fresh = (wui_tk_grid_entry *)malloc(sizeof(*fresh));
        if (fresh) {
            *fresh = *e;
            fresh->next_deferred = NULL;
            wui_tk_atlas_fill_uv(&sys->atlas, fresh->glyph.atlas_x, fresh->glyph.atlas_y,
                                 fresh->glyph.atlas_width, fresh->glyph.atlas_height, &fresh->glyph);
        }
        wui_tk_grid_entry *prev = atomic_exchange_explicit(
            &slots[i].entry, fresh, memory_order_acq_rel);
        if (prev) {
            prev->next_deferred = sys->deferred_head;
            sys->deferred_head = prev;
        }
    }
}

void wui_tk_font_set_parallel(wui_tk_font_system *sys, bool parallel) {
    if (!sys) {
        return;
    }
    atomic_store_explicit(&sys->parallel_mode, parallel, memory_order_release);
}

void wui_tk_font_flush_deferred(wui_tk_font_system *sys) {
    if (!sys) {
        return;
    }
    wui_tk_font_mutex_lock(&sys->mutex);
    wui_tk_grid_entry *node = sys->deferred_head;
    sys->deferred_head = NULL;
    wui_tk_font_mutex_unlock(&sys->mutex);

    while (node) {
        wui_tk_grid_entry *next = node->next_deferred;
        free(node);
        node = next;
    }
}

wui_tk_status wui_tk_font_fetch_grid_glyph(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    uint32_t cp,
    uint32_t style_flags,
    uint8_t phase,
    wui_tk_shaped_glyph *out_glyph) {
    if (!sys || !out_glyph || role >= WUI_TK_FONT_ROLE_COUNT) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    memset(out_glyph, 0, sizeof(*out_glyph));

    float eff_size = grid_sanitize_size_px(size_px);
    int32_t size_key = (int32_t)lroundf(eff_size * 16.0f);
    if (size_key < 16) {
        size_key = 16;
    }
    uint8_t masked_phase = (uint8_t)(phase & 3u);
    uint64_t key = grid_cache_key(role, size_key, cp, style_flags, masked_phase);
    uint32_t slot_idx = (uint32_t)(wui_tk_mix64(key) & (WUI_TK_FONT_GRID_SLOTS - 1u));

    /* Lock-free fast path safe during parallel worker painting. */
    wui_tk_grid_slot *slots = atomic_load_explicit(&sys->grid_slots, memory_order_acquire);
    if (slots) {
        wui_tk_grid_entry *hit = atomic_load_explicit(&slots[slot_idx].entry, memory_order_acquire);
        if (hit && hit->key == key && hit->role == role && hit->size_key == size_key &&
            hit->cp == cp && hit->style_flags == style_flags && hit->phase == masked_phase) {
            *out_glyph = hit->glyph;
            return WUI_TK_OK;
        }
    }

    wui_tk_font_mutex_lock(&sys->mutex);
    slots = atomic_load_explicit(&sys->grid_slots, memory_order_acquire);
    if (!slots) {
        slots = (wui_tk_grid_slot *)calloc(WUI_TK_FONT_GRID_SLOTS, sizeof(*slots));
        if (!slots) {
            wui_tk_font_mutex_unlock(&sys->mutex);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        for (uint32_t i = 0u; i < WUI_TK_FONT_GRID_SLOTS; i++) {
            atomic_init(&slots[i].entry, NULL);
        }
        atomic_store_explicit(&sys->grid_slots, slots, memory_order_release);
    } else {
        wui_tk_grid_entry *hit = atomic_load_explicit(&slots[slot_idx].entry, memory_order_acquire);
        if (hit && hit->key == key && hit->role == role && hit->size_key == size_key &&
            hit->cp == cp && hit->style_flags == style_flags && hit->phase == masked_phase) {
            *out_glyph = hit->glyph;
            wui_tk_font_mutex_unlock(&sys->mutex);
            return WUI_TK_OK;
        }
    }

    wui_tk_size_bucket *bucket = wui_tk_font_ensure_bucket_locked(sys, role, eff_size, sys->dpr);
    if (!bucket) {
        wui_tk_font_mutex_unlock(&sys->mutex);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    uint32_t src_idx = wui_tk_font_resolve_source_locked(sys, role, cp, style_flags);
    uint32_t gid = cp;
    bool center_on_line = false;
    if (src_idx > 0u && src_idx <= sys->source_count) {
        const wui_tk_font_source *src = &sys->sources[src_idx - 1u];
        if (src->live && src->be_face && sys->backend && sys->backend->nominal_glyph) {
            gid = sys->backend->nominal_glyph(src->be_face, cp);
        } else {
            src_idx = 0u;
        }
        center_on_line = (src->flags & WUI_TK_FONT_SOURCE_CENTER_ON_LINE) != 0u ||
                         wui_tk_icon_is_pua(cp);
    }

    const wui_tk_baked_glyph *baked = wui_tk_font_bake_glyph_locked(
        sys, role, bucket, src_idx, gid, cp, style_flags, masked_phase, center_on_line);
    if (!baked) {
        wui_tk_font_mutex_unlock(&sys->mutex);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    wui_tk_grid_entry *fresh = (wui_tk_grid_entry *)calloc(1u, sizeof(*fresh));
    if (!fresh) {
        wui_tk_font_mutex_unlock(&sys->mutex);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    fresh->key = key;
    fresh->role = role;
    fresh->size_key = size_key;
    fresh->cp = cp;
    fresh->style_flags = style_flags;
    fresh->phase = masked_phase;
    fresh->glyph = baked->shaped;
    fresh->glyph.codepoint = cp;
    fresh->glyph.phase = masked_phase;

    int wide_mult = ((style_flags & WUI_TK_GRID_WIDE) != 0u || wui_tk_unicode_width(cp) == 2) ? 2 : 1;
    float cell_adv = bucket->metrics.cell_width_px * (float)wide_mult;
    if (cell_adv > 0.0f) {
        fresh->glyph.advance_x = cell_adv;
        if ((fresh->glyph.flags & WUI_TK_GLYPH_VISIBLE) != 0u) {
            float ink_adv = baked->shaped.advance_x;
            float center_shift = 0.0f;
            if (ink_adv > 0.0f && ink_adv < cell_adv) {
                center_shift = floorf((cell_adv - ink_adv) * 0.5f + 0.5f);
            }
            fresh->glyph.offset_x += center_shift;
            fresh->glyph.quad = wui_tk_rect2f_make(
                fresh->glyph.offset_x, fresh->glyph.offset_y,
                baked->shaped.quad.width, baked->shaped.quad.height);
        } else {
            fresh->glyph.quad = wui_tk_rect2f_make(0.0f, 0.0f, cell_adv, bucket->metrics.cell_height_px);
        }
    }

    wui_tk_grid_entry *prev = atomic_exchange_explicit(
        &slots[slot_idx].entry, fresh, memory_order_acq_rel);
    if (prev) {
        if (atomic_load_explicit(&sys->parallel_mode, memory_order_acquire)) {
            prev->next_deferred = sys->deferred_head;
            sys->deferred_head = prev;
        } else {
            free(prev);
        }
    }

    *out_glyph = fresh->glyph;
    wui_tk_font_mutex_unlock(&sys->mutex);
    return WUI_TK_OK;
}

wui_tk_status wui_tk_font_shape_grid_run(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    const uint32_t *cps,
    uint32_t count,
    uint32_t style_flags,
    uint8_t phase,
    wui_tk_shaped_glyph *out_glyphs,
    uint32_t out_cap,
    uint32_t *out_count) {
    if (out_count) {
        *out_count = 0u;
    }
    if (!sys || role >= WUI_TK_FONT_ROLE_COUNT || (out_cap > 0u && !out_glyphs)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (count == 0u) {
        return WUI_TK_OK;
    }
    if (!cps) {
        return WUI_TK_ERR_INVALID_ARG;
    }

    float eff_size = grid_sanitize_size_px(size_px);
    uint8_t masked_phase = (uint8_t)(phase & 3u);

    /* Attempt single-face HarfBuzz ligature/grid shaping when >= 2 code points share one face. */
    wui_tk_font_mutex_lock(&sys->mutex);
    uint32_t start_atlas_w = sys->atlas.width;
    uint32_t start_atlas_h = sys->atlas.height;
    wui_tk_size_bucket *bucket = wui_tk_font_ensure_bucket_locked(sys, role, eff_size, sys->dpr);
    if (!bucket) {
        wui_tk_font_mutex_unlock(&sys->mutex);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    uint32_t shared_src = 0u;
    if (count >= 2u && sys->backend && sys->backend->shape_run && sys->backend->nominal_glyph) {
        uint32_t first_src = wui_tk_font_resolve_source_locked(sys, role, cps[0], style_flags);
        if (first_src > 0u && first_src <= sys->source_count) {
            const wui_tk_font_source *src = &sys->sources[first_src - 1u];
            if (src->live && src->be_face) {
                bool all_covered = true;
                for (uint32_t i = 1u; i < count; i++) {
                    if (sys->backend->nominal_glyph(src->be_face, cps[i]) == 0u) {
                        all_covered = false;
                        break;
                    }
                }
                if (all_covered) {
                    shared_src = first_src;
                }
            }
        }
    }

    if (shared_src > 0u) {
        const wui_tk_font_source *src = &sys->sources[shared_src - 1u];
        if (count > UINT32_MAX / 2u) {
            wui_tk_font_mutex_unlock(&sys->mutex);
            return WUI_TK_ERR_OVERFLOW;
        }
        if (!WUI_TK_GROW(sys->scratch_shaped, sys->scratch_shaped_cap, count * 2u)) {
            wui_tk_font_mutex_unlock(&sys->mutex);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        uint32_t shaped_count = 0u;
        bool shaped_ok = sys->backend->shape_run(
            sys, src->be_face, cps, count, style_flags, true,
            sys->scratch_shaped, sys->scratch_shaped_cap, &shaped_count);
        if (shaped_ok && shaped_count > sys->scratch_shaped_cap) {
            if (!WUI_TK_GROW(sys->scratch_shaped, sys->scratch_shaped_cap, shaped_count)) {
                wui_tk_font_mutex_unlock(&sys->mutex);
                return WUI_TK_ERR_OUT_OF_MEMORY;
            }
            shaped_ok = sys->backend->shape_run(
                sys, src->be_face, cps, count, style_flags, true,
                sys->scratch_shaped, sys->scratch_shaped_cap, &shaped_count);
        }
        if (shaped_ok && shaped_count <= sys->scratch_shaped_cap) {

            float unit_scale = wui_tk_font_unit_scale(sys, role, src, bucket->scaled_size_px);
            float layout_scale = unit_scale * (float)src->units_per_em / (float)WUI_TK_FONT_REF_SIZE_PX;
            float cell_w = bucket->metrics.cell_width_px;
            float cell_h = bucket->metrics.cell_height_px;
            bool center_on_line = (src->flags & WUI_TK_FONT_SOURCE_CENTER_ON_LINE) != 0u;

            if (out_count) {
                *out_count = shaped_count;
            }
            uint32_t to_write = shaped_count < out_cap ? shaped_count : out_cap;
            for (uint32_t i = 0u; i < to_write; i++) {
                const wui_tk_be_shaped_glyph *sg = &sys->scratch_shaped[i];
                uint32_t cp = sg->cluster < count ? cps[sg->cluster] : cps[0];
                const wui_tk_baked_glyph *baked = wui_tk_font_bake_glyph_locked(
                    sys, role, bucket, shared_src, sg->glyph_index, cp,
                    style_flags, masked_phase, center_on_line);
                if (!baked) {
                    wui_tk_font_mutex_unlock(&sys->mutex);
                    return WUI_TK_ERR_OUT_OF_MEMORY;
                }

                float pen_x = (float)sg->cluster * cell_w +
                    floorf((((float)sg->x_offset_26 / 64.0f) * layout_scale) * sys->dpr + 0.5f) / sys->dpr;
                float pen_y =
                    floorf((-((float)sg->y_offset_26 / 64.0f) * layout_scale) * sys->dpr + 0.5f) / sys->dpr;
                wui_tk_shaped_glyph g = baked->shaped;
                g.codepoint = cp;
                g.cluster = sg->cluster;
                g.byte_offset = sg->cluster * (uint32_t)sizeof(uint32_t);
                g.phase = masked_phase;
                g.advance_x = cell_w;

                if ((g.flags & WUI_TK_GLYPH_VISIBLE) != 0u) {
                    float qx = pen_x + g.offset_x;
                    float qy = pen_y + g.offset_y;
                    g.quad = wui_tk_rect2f_make(qx, qy, g.quad.width, g.quad.height);
                } else {
                    g.quad = wui_tk_rect2f_make(pen_x, 0.0f, cell_w, cell_h);
                }
                out_glyphs[i] = g;
            }
            if (out_glyphs && (sys->atlas.width != start_atlas_w || sys->atlas.height != start_atlas_h)) {
                for (uint32_t gi = 0u; gi < to_write; gi++) {
                    if ((out_glyphs[gi].flags & WUI_TK_GLYPH_VISIBLE) != 0u) {
                        wui_tk_atlas_fill_uv(&sys->atlas, out_glyphs[gi].atlas_x, out_glyphs[gi].atlas_y,
                                             out_glyphs[gi].atlas_width, out_glyphs[gi].atlas_height, &out_glyphs[gi]);
                    }
                }
            }
            wui_tk_font_mutex_unlock(&sys->mutex);
            return (out_glyphs && out_cap < shaped_count) ? WUI_TK_ERR_OVERFLOW : WUI_TK_OK;
        }
    }

    float cell_w = bucket->metrics.cell_width_px;
    float cell_h = bucket->metrics.cell_height_px;
    wui_tk_font_mutex_unlock(&sys->mutex);

    if (out_count) {
        *out_count = count;
    }

    float cursor_x = 0.0f;
    uint32_t to_write = count < out_cap ? count : out_cap;
    for (uint32_t i = 0u; i < to_write; i++) {
        wui_tk_shaped_glyph g;
        wui_tk_status st = wui_tk_font_fetch_grid_glyph(
            sys, role, eff_size, cps[i], style_flags, masked_phase, &g);
        if (st != WUI_TK_OK) {
            return st;
        }
        g.cluster = i;
        g.byte_offset = i * (uint32_t)sizeof(uint32_t);
        if ((g.flags & WUI_TK_GLYPH_VISIBLE) != 0u) {
            g.quad = wui_tk_rect2f_make(cursor_x + g.offset_x, g.offset_y,
                                        g.quad.width, g.quad.height);
        } else {
            float adv = g.advance_x > 0.0f ? g.advance_x : cell_w;
            g.quad = wui_tk_rect2f_make(cursor_x, 0.0f, adv, cell_h);
        }
        cursor_x += g.advance_x > 0.0f ? g.advance_x : cell_w;
        out_glyphs[i] = g;
    }

    return (out_glyphs && out_cap < count) ? WUI_TK_ERR_OVERFLOW : WUI_TK_OK;
}

wui_tk_status wui_tk_font_shape_grid_run_arena(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    const uint32_t *cps,
    uint32_t count,
    uint32_t style_flags,
    uint8_t phase,
    wui_tk_arena *arena,
    wui_tk_shaped_glyph **out_glyphs,
    uint32_t *out_count) {
    if (out_glyphs) {
        *out_glyphs = NULL;
    }
    if (out_count) {
        *out_count = 0u;
    }
    if (!sys || !arena || !out_glyphs) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (count == 0u) {
        return WUI_TK_OK;
    }
    if (!cps) {
        return WUI_TK_ERR_INVALID_ARG;
    }

    uint32_t needed = 0u;
    wui_tk_status probe = wui_tk_font_shape_grid_run(
        sys, role, size_px, cps, count, style_flags, phase, NULL, 0u, &needed);
    if (probe != WUI_TK_OK && probe != WUI_TK_ERR_OVERFLOW) {
        return probe;
    }
    if (needed == 0u) {
        return WUI_TK_OK;
    }

    if (needed > 0x7FFFFFFFu / (uint32_t)sizeof(wui_tk_shaped_glyph)) {
        return WUI_TK_ERR_OVERFLOW;
    }
    wui_tk_shaped_glyph *buf = (wui_tk_shaped_glyph *)wui_tk_arena_alloc_zero(
        arena, (size_t)needed * sizeof(wui_tk_shaped_glyph), _Alignof(wui_tk_shaped_glyph));
    if (!buf) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    uint32_t actual = 0u;
    wui_tk_status st = wui_tk_font_shape_grid_run(
        sys, role, size_px, cps, count, style_flags, phase, buf, needed, &actual);
    if (st != WUI_TK_OK) {
        return st;
    }
    *out_glyphs = buf;
    if (out_count) {
        *out_count = actual;
    }
    return WUI_TK_OK;
}
