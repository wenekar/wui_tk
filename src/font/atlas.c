/* Shelf-packed R8 and RGBA8 glyph atlas management and bitmap utilities. */

#include "font/internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static uint32_t next_pow2_u32(uint32_t v) {
    if (v <= 64u) {
        return 64u;
    }
    if (v >= 16384u) {
        return 16384u;
    }
    v--;
    v |= v >> 1;
    v |= v >> 2;
    v |= v >> 4;
    v |= v >> 8;
    v |= v >> 16;
    return v + 1u;
}

bool wui_tk_raster_bitmap_alloc(wui_tk_raster_bitmap *bm, uint32_t width, uint32_t height, bool color) {
    if (!bm) {
        return false;
    }
    bm->width = 0u;
    bm->height = 0u;
    bm->is_color = color;
    bm->is_subpx = false;
    if (width == 0u || height == 0u) {
        return true;
    }
    if (width > UINT32_MAX / height) {
        return false;
    }
    uint32_t pixels = width * height;
    if (pixels > bm->alpha_cap) {
        uint8_t *next = (uint8_t *)realloc(bm->alpha, pixels);
        if (!next) {
            return false;
        }
        bm->alpha = next;
        bm->alpha_cap = pixels;
    }
    memset(bm->alpha, 0, pixels);

    if (color) {
        if (pixels > UINT32_MAX / 4u) {
            return false;
        }
        uint32_t rgba_bytes = pixels * 4u;
        if (rgba_bytes > bm->rgba8_cap) {
            uint8_t *next_rgba = (uint8_t *)realloc(bm->rgba8, rgba_bytes);
            if (!next_rgba) {
                return false;
            }
            bm->rgba8 = next_rgba;
            bm->rgba8_cap = rgba_bytes;
        }
        memset(bm->rgba8, 0, rgba_bytes);
    }
    bm->width = width;
    bm->height = height;
    return true;
}

void wui_tk_raster_bitmap_destroy(wui_tk_raster_bitmap *bm) {
    if (!bm) {
        return;
    }
    free(bm->alpha);
    free(bm->rgba8);
    memset(bm, 0, sizeof(*bm));
}

bool wui_tk_atlas_init(wui_tk_atlas_storage *atlas, uint32_t initial_size, uint32_t max_size, bool enable_rgba8) {
    if (!atlas) {
        return false;
    }
    memset(atlas, 0, sizeof(*atlas));

    uint32_t init_dim = initial_size > 0u ? next_pow2_u32(initial_size) : WUI_TK_FONT_ATLAS_DEFAULT_INIT;
    uint32_t max_dim = max_size > 0u ? next_pow2_u32(max_size) : WUI_TK_FONT_ATLAS_DEFAULT_MAX;
    if (max_dim < init_dim) {
        max_dim = init_dim;
    }
    if (init_dim > 16384u) {
        init_dim = 16384u;
    }
    if (max_dim > 16384u) {
        max_dim = 16384u;
    }

    size_t r8_bytes = (size_t)init_dim * (size_t)init_dim;
    uint8_t *r8 = (uint8_t *)calloc(r8_bytes, 1u);
    if (!r8) {
        return false;
    }

    /* Defer RGBA8 allocation until a color or subpixel glyph actually requires it. */
    atlas->r8_pixels = r8;
    atlas->rgba8_pixels = NULL;
    atlas->width = init_dim;
    atlas->height = init_dim;
    atlas->initial_size = init_dim;
    atlas->max_size = max_dim;
    atlas->shelf_x = 1u;
    atlas->shelf_y = 1u;
    atlas->shelf_height = 0u;
    atlas->upload_serial = 1u;
    atlas->dirty_base_serial = 0u;
    atlas->dirty_rect = wui_tk_rect2i_make(0, 0, 0, 0);
    atlas->dirty_flags = WUI_TK_ATLAS_DIRTY_NONE;
    atlas->rgba8_upload_serial = 0u;
    atlas->rgba8_dirty_base_serial = 0u;
    atlas->rgba8_dirty_rect = wui_tk_rect2i_make(0, 0, 0, 0);
    atlas->rgba8_dirty_flags = WUI_TK_ATLAS_DIRTY_NONE;
    atlas->enable_rgba8 = enable_rgba8;
    return true;
}

void wui_tk_atlas_destroy(wui_tk_atlas_storage *atlas) {
    if (!atlas) {
        return;
    }
    free(atlas->r8_pixels);
    free(atlas->rgba8_pixels);
    memset(atlas, 0, sizeof(*atlas));
}

bool wui_tk_atlas_reset(wui_tk_atlas_storage *atlas) {
    if (!atlas) {
        return false;
    }
    uint32_t dim = atlas->initial_size > 0u ? atlas->initial_size : WUI_TK_FONT_ATLAS_DEFAULT_INIT;
    size_t r8_bytes = (size_t)dim * (size_t)dim;

    if (atlas->width != dim || atlas->height != dim || !atlas->r8_pixels) {
        uint8_t *r8 = (uint8_t *)calloc(r8_bytes, 1u);
        if (r8) {
            free(atlas->r8_pixels);
            atlas->r8_pixels = r8;
            atlas->width = dim;
            atlas->height = dim;
        } else if (atlas->r8_pixels) {
            /* Emptying the larger plane in place still frees its space for new glyphs. */
            memset(atlas->r8_pixels, 0, (size_t)atlas->width * (size_t)atlas->height);
        } else {
            return false;
        }
    } else {
        memset(atlas->r8_pixels, 0, r8_bytes);
    }

    free(atlas->rgba8_pixels);
    atlas->rgba8_pixels = NULL;

    wui_tk_rect2i full = wui_tk_rect2i_make(0, 0, (int32_t)atlas->width, (int32_t)atlas->height);
    atlas->shelf_x = 1u;
    atlas->shelf_y = 1u;
    atlas->shelf_height = 0u;
    atlas->upload_serial++;
    atlas->dirty_base_serial = 0u;
    atlas->dirty_rect = full;
    atlas->dirty_flags = WUI_TK_ATLAS_DIRTY_FULL;
    atlas->rgba8_upload_serial++;
    atlas->rgba8_dirty_base_serial = 0u;
    atlas->rgba8_dirty_rect = full;
    atlas->rgba8_dirty_flags = WUI_TK_ATLAS_DIRTY_FULL;
    /* An empty atlas has space again; frame_reclaimed stays, because it describes the frame. */
    atlas->overflowed = false;
    atlas->frame_saturated = false;
    atlas->saturated = false;
    atlas->frame_new_drop = false;
    atlas->frame_drop_count = 0u;
    atlas->frame_drop_sum = 0u;
    if (atlas->drop_key_count > 0u) {
        memset(atlas->drop_keys, 0, sizeof(atlas->drop_keys));
        atlas->drop_key_count = 0u;
    }
    return true;
}

void wui_tk_atlas_fill_uv(const wui_tk_atlas_storage *atlas, int16_t x, int16_t y,
                          uint16_t w, uint16_t h, wui_tk_shaped_glyph *out_glyph) {
    if (!atlas || !out_glyph || atlas->width == 0u || atlas->height == 0u) {
        return;
    }
    float inv_w = 1.0f / (float)atlas->width;
    float inv_h = 1.0f / (float)atlas->height;
    out_glyph->uv_min_x = wui_tk_to_unorm16((float)x * inv_w);
    out_glyph->uv_min_y = wui_tk_to_unorm16((float)y * inv_h);
    out_glyph->uv_max_x = wui_tk_to_unorm16((float)(x + (int32_t)w) * inv_w);
    out_glyph->uv_max_y = wui_tk_to_unorm16((float)(y + (int32_t)h) * inv_h);
}

static void atlas_refresh_chain_uvs(wui_tk_font_system *sys, wui_tk_role_chain *chain) {
    for (uint32_t b = 0u; b < chain->bucket_count; b++) {
        wui_tk_size_bucket *bucket = &chain->buckets[b];
        for (uint32_t i = 0u; i < bucket->glyph_cap; i++) {
            wui_tk_baked_glyph *g = &bucket->glyphs[i];
            if (!g->occupied || (g->shaped.flags & WUI_TK_GLYPH_VISIBLE) == 0u) {
                continue;
            }
            wui_tk_atlas_fill_uv(&sys->atlas, g->shaped.atlas_x, g->shaped.atlas_y,
                                 g->shaped.atlas_width, g->shaped.atlas_height, &g->shaped);
        }
    }
}

static void atlas_refresh_all_uvs(wui_tk_font_system *sys) {
    for (uint32_t r = 0u; r < WUI_TK_FONT_ROLE_COUNT; r++) {
        atlas_refresh_chain_uvs(sys, &sys->roles[r]);
    }
    if (sys->dyn_chains) {
        for (uint32_t i = 0u; i < WUI_TK_FONT_DYN_CHAIN_MAX; i++) {
            atlas_refresh_chain_uvs(sys, &sys->dyn_chains[i].chain);
        }
    }
    wui_tk_grid_cache_refresh_uvs(sys);
}

static bool atlas_grow(wui_tk_font_system *sys, uint32_t required_w, uint32_t required_h) {
    wui_tk_atlas_storage *atlas = &sys->atlas;
    if (atlas->width >= atlas->max_size || required_w > atlas->max_size ||
        required_h > atlas->max_size) {
        return false;
    }
    uint32_t next_dim = atlas->width * 2u;
    while (next_dim < atlas->max_size &&
           (required_w > next_dim ||
            atlas->shelf_y > next_dim ||
            atlas->shelf_height > next_dim - atlas->shelf_y ||
            required_h > next_dim - atlas->shelf_y - atlas->shelf_height)) {
        next_dim *= 2u;
    }
    if (next_dim > atlas->max_size || required_w > next_dim ||
        atlas->shelf_y > next_dim ||
        atlas->shelf_height > next_dim - atlas->shelf_y ||
        required_h > next_dim - atlas->shelf_y - atlas->shelf_height) {
        return false;
    }

    size_t next_pixels = (size_t)next_dim * (size_t)next_dim;
    uint8_t *next_r8 = (uint8_t *)calloc(next_pixels, 1u);
    if (!next_r8) {
        return false;
    }
    uint8_t *next_rgba8 = NULL;
    if (atlas->rgba8_pixels) {
        next_rgba8 = (uint8_t *)calloc(next_pixels * 4u, 1u);
        if (!next_rgba8) {
            free(next_r8);
            return false;
        }
    }

    for (uint32_t y = 0u; y < atlas->height; y++) {
        memcpy(next_r8 + (size_t)y * (size_t)next_dim,
               atlas->r8_pixels + (size_t)y * (size_t)atlas->width,
               (size_t)atlas->width);
        if (next_rgba8) {
            memcpy(next_rgba8 + (size_t)y * (size_t)next_dim * 4u,
                   atlas->rgba8_pixels + (size_t)y * (size_t)atlas->width * 4u,
                   (size_t)atlas->width * 4u);
        }
    }

    free(atlas->r8_pixels);
    free(atlas->rgba8_pixels);
    atlas->r8_pixels = next_r8;
    atlas->rgba8_pixels = next_rgba8;
    atlas->width = next_dim;
    atlas->height = next_dim;

    wui_tk_rect2i full = wui_tk_rect2i_make(0, 0, (int32_t)next_dim, (int32_t)next_dim);
    atlas->upload_serial++;
    atlas->dirty_base_serial = 0u;
    atlas->dirty_rect = full;
    atlas->dirty_flags = WUI_TK_ATLAS_DIRTY_FULL;
    if (atlas->rgba8_pixels) {
        atlas->rgba8_upload_serial++;
        atlas->rgba8_dirty_base_serial = 0u;
        atlas->rgba8_dirty_rect = full;
        atlas->rgba8_dirty_flags = WUI_TK_ATLAS_DIRTY_FULL;
    }

    atlas_refresh_all_uvs(sys);
    /* Growing the atlas rescales normalized UVs for every previously packed glyph, so bump
     * the font epoch to invalidate retained slices that baked old UV coordinates. */
    sys->epoch++;
    return true;
}

bool wui_tk_atlas_can_hold(const wui_tk_atlas_storage *atlas, uint32_t width, uint32_t height) {
    return atlas->max_size >= 3u && width <= atlas->max_size - 3u && height <= atlas->max_size - 3u;
}

bool wui_tk_atlas_pack(wui_tk_font_system *sys, const wui_tk_raster_bitmap *bm,
                       int16_t *out_x, int16_t *out_y) {
    if (!sys || !bm || !out_x || !out_y) {
        return false;
    }
    if (bm->width == 0u || bm->height == 0u || !bm->alpha) {
        *out_x = 0;
        *out_y = 0;
        return false;
    }

    wui_tk_atlas_storage *atlas = &sys->atlas;
    if (!wui_tk_atlas_can_hold(atlas, bm->width, bm->height)) {
        return false;
    }
    uint32_t padded_w = bm->width + 2u;
    uint32_t padded_h = bm->height + 2u;

    if (atlas->shelf_x + padded_w > atlas->width) {
        atlas->shelf_x = 1u;
        atlas->shelf_y += atlas->shelf_height;
        atlas->shelf_height = 0u;
    }
    if (atlas->shelf_x + padded_w > atlas->width ||
        atlas->shelf_y + padded_h > atlas->height) {
        if (!atlas_grow(sys, 1u + padded_w, padded_h)) {
            return false;
        }
        if (atlas->shelf_x + padded_w > atlas->width) {
            atlas->shelf_x = 1u;
            atlas->shelf_y += atlas->shelf_height;
            atlas->shelf_height = 0u;
        }
        if (atlas->shelf_x + padded_w > atlas->width ||
            atlas->shelf_y + padded_h > atlas->height) {
            return false;
        }
    }

    bool needs_rgba8 = (bm->is_color || bm->is_subpx) && bm->rgba8 != NULL;
    bool allocated_rgba8 = false;
    if (needs_rgba8 && atlas->enable_rgba8 && !atlas->rgba8_pixels) {
        size_t rgba_bytes = (size_t)atlas->width * (size_t)atlas->height * 4u;
        atlas->rgba8_pixels = (uint8_t *)calloc(rgba_bytes, 1u);
        if (!atlas->rgba8_pixels) {
            return false;
        }
        allocated_rgba8 = true;
    }

    uint32_t dst_x = atlas->shelf_x + 1u;
    uint32_t dst_y = atlas->shelf_y + 1u;
    atlas->shelf_x += padded_w;
    if (padded_h > atlas->shelf_height) {
        atlas->shelf_height = padded_h;
    }

    for (uint32_t row = 0u; row < bm->height; row++) {
        uint8_t *r8_dst = atlas->r8_pixels + (size_t)(dst_y + row) * (size_t)atlas->width + dst_x;
        const uint8_t *alpha_src = bm->alpha + (size_t)row * (size_t)bm->width;
        memcpy(r8_dst, alpha_src, bm->width);

        if (needs_rgba8 && atlas->rgba8_pixels) {
            uint8_t *rgba_dst = atlas->rgba8_pixels +
                ((size_t)(dst_y + row) * (size_t)atlas->width + dst_x) * 4u;
            const uint8_t *rgba_src = bm->rgba8 + (size_t)row * (size_t)bm->width * 4u;
            memcpy(rgba_dst, rgba_src, (size_t)bm->width * 4u);
        }
    }

    wui_tk_rect2i region = wui_tk_rect2i_make(
        (int32_t)dst_x, (int32_t)dst_y, (int32_t)bm->width, (int32_t)bm->height);
    atlas->dirty_rect = wui_tk_rect2i_union(atlas->dirty_rect, region);
    atlas->dirty_flags |= WUI_TK_ATLAS_DIRTY_REGION;
    atlas->upload_serial++;

    if (needs_rgba8 && atlas->rgba8_pixels) {
        if (allocated_rgba8) {
            atlas->rgba8_dirty_rect = wui_tk_rect2i_make(
                0, 0, (int32_t)atlas->width, (int32_t)atlas->height);
            atlas->rgba8_dirty_flags = WUI_TK_ATLAS_DIRTY_FULL;
            atlas->rgba8_dirty_base_serial = 0u;
        } else {
            atlas->rgba8_dirty_rect = wui_tk_rect2i_union(atlas->rgba8_dirty_rect, region);
            atlas->rgba8_dirty_flags |= WUI_TK_ATLAS_DIRTY_REGION;
        }
        atlas->rgba8_upload_serial++;
    }

    *out_x = (int16_t)dst_x;
    *out_y = (int16_t)dst_y;
    return true;
}

wui_tk_rect2f wui_tk_atlas_measure_local_ink(const wui_tk_raster_bitmap *bm,
                                             float logical_w, float logical_h) {
    if (!bm || bm->width == 0u || bm->height == 0u || !bm->alpha ||
        !(logical_w > 0.0f) || !(logical_h > 0.0f)) {
        return wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f);
    }

    int32_t top = (int32_t)bm->height;
    int32_t bottom = -1;
    int32_t left = (int32_t)bm->width;
    int32_t right = -1;
    uint8_t top_max = 0u;
    uint8_t bottom_max = 0u;
    uint8_t left_max = 0u;
    uint8_t right_max = 0u;

    for (uint32_t y = 0u; y < bm->height; y++) {
        const uint8_t *row = bm->alpha + (size_t)y * (size_t)bm->width;
        for (uint32_t x = 0u; x < bm->width; x++) {
            uint8_t a = row[x];
            if (a == 0u) {
                continue;
            }
            int32_t iy = (int32_t)y;
            int32_t ix = (int32_t)x;
            if (iy < top) {
                top = iy;
                top_max = a;
            } else if (iy == top && a > top_max) {
                top_max = a;
            }
            if (iy > bottom) {
                bottom = iy;
                bottom_max = a;
            } else if (iy == bottom && a > bottom_max) {
                bottom_max = a;
            }
            if (ix < left) {
                left = ix;
                left_max = a;
            } else if (ix == left && a > left_max) {
                left_max = a;
            }
            if (ix > right) {
                right = ix;
                right_max = a;
            } else if (ix == right && a > right_max) {
                right_max = a;
            }
        }
    }

    if (bottom < top || right < left) {
        return wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f);
    }

    float unit_x = logical_w / (float)bm->width;
    float unit_y = logical_h / (float)bm->height;

    float min_x = ((float)left + 1.0f - (float)left_max / 255.0f) * unit_x;
    float max_x = ((float)right + (float)right_max / 255.0f) * unit_x;
    float min_y = ((float)top + 1.0f - (float)top_max / 255.0f) * unit_y;
    float max_y = ((float)bottom + (float)bottom_max / 255.0f) * unit_y;
    if (max_x < min_x) {
        float mid_x = (min_x + max_x) * 0.5f;
        float half_w = ((float)left_max / 255.0f) * 0.5f * unit_x;
        min_x = mid_x - half_w;
        max_x = mid_x + half_w;
    }
    if (max_y < min_y) {
        float mid_y = (min_y + max_y) * 0.5f;
        float half_h = ((float)top_max / 255.0f) * 0.5f * unit_y;
        min_y = mid_y - half_h;
        max_y = mid_y + half_h;
    }
    return wui_tk_rect2f_from_minmax(min_x, min_y, max_x, max_y);
}

wui_tk_status wui_tk_font_get_atlas(const wui_tk_font_system *sys, wui_tk_glyph_atlas *out_atlas) {
    if (!sys || !out_atlas) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_font_system *mut = (wui_tk_font_system *)sys;
    wui_tk_font_mutex_lock(&mut->mutex);
    out_atlas->r8_pixels = sys->atlas.r8_pixels;
    out_atlas->rgba8_pixels = sys->atlas.rgba8_pixels;
    out_atlas->width = sys->atlas.width;
    out_atlas->height = sys->atlas.height;
    out_atlas->r8_stride = sys->atlas.width;
    out_atlas->rgba8_stride = sys->atlas.rgba8_pixels ? sys->atlas.width * 4u : 0u;
    out_atlas->upload_serial = sys->atlas.upload_serial;
    out_atlas->dirty_base_serial = sys->atlas.dirty_base_serial;
    out_atlas->dirty_rect = sys->atlas.dirty_rect;
    out_atlas->dirty_flags = sys->atlas.dirty_flags;
    out_atlas->rgba8_upload_serial = sys->atlas.rgba8_upload_serial;
    out_atlas->rgba8_dirty_base_serial = sys->atlas.rgba8_dirty_base_serial;
    out_atlas->rgba8_dirty_rect = sys->atlas.rgba8_dirty_rect;
    out_atlas->rgba8_dirty_flags = sys->atlas.rgba8_dirty_flags;
    wui_tk_font_mutex_unlock(&mut->mutex);
    return WUI_TK_OK;
}

void wui_tk_font_atlas_mark_uploaded(wui_tk_font_system *sys, uint64_t upload_serial) {
    if (!sys) {
        return;
    }
    wui_tk_font_mutex_lock(&sys->mutex);
    if (upload_serial == sys->atlas.upload_serial) {
        sys->atlas.dirty_rect = wui_tk_rect2i_make(0, 0, 0, 0);
        sys->atlas.dirty_flags = WUI_TK_ATLAS_DIRTY_NONE;
        sys->atlas.dirty_base_serial = upload_serial;
        sys->atlas.rgba8_dirty_rect = wui_tk_rect2i_make(0, 0, 0, 0);
        sys->atlas.rgba8_dirty_flags = WUI_TK_ATLAS_DIRTY_NONE;
        sys->atlas.rgba8_dirty_base_serial = sys->atlas.rgba8_upload_serial;
    }
    wui_tk_font_mutex_unlock(&sys->mutex);
}

uint8_t wui_tk_font_atlas_sample(const wui_tk_font_system *sys, int32_t x, int32_t y) {
    if (!sys || !sys->atlas.r8_pixels || x < 0 || y < 0 ||
        (uint32_t)x >= sys->atlas.width || (uint32_t)y >= sys->atlas.height) {
        return 0u;
    }
    return sys->atlas.r8_pixels[(size_t)y * (size_t)sys->atlas.width + (size_t)x];
}

wui_tk_color wui_tk_font_atlas_sample_rgba(const wui_tk_font_system *sys, int32_t x, int32_t y) {
    wui_tk_color zero = {0};
    if (!sys || x < 0 || y < 0 ||
        (uint32_t)x >= sys->atlas.width || (uint32_t)y >= sys->atlas.height) {
        return zero;
    }
    size_t idx = (size_t)y * (size_t)sys->atlas.width + (size_t)x;
    if (sys->atlas.rgba8_pixels) {
        const uint8_t *p = sys->atlas.rgba8_pixels + idx * 4u;
        if ((p[0] | p[1] | p[2] | p[3]) != 0u) {
            return wui_tk_rgba(p[0], p[1], p[2], p[3]);
        }
    }
    if (sys->atlas.r8_pixels) {
        uint8_t a = sys->atlas.r8_pixels[idx];
        return a > 0u ? wui_tk_rgba(255u, 255u, 255u, a) : zero;
    }
    return zero;
}

static uint16_t rescale_uv_coord(uint16_t uv, uint32_t old_dim, uint32_t new_dim) {
    float px = floorf(((float)uv * (float)old_dim) / 65535.0f + 0.5f);
    return wui_tk_to_unorm16(px / (float)new_dim);
}

void wui_tk_font_rescale_glyph_uvs(
    wui_tk_instance *instances,
    uint32_t count,
    uint32_t old_w,
    uint32_t old_h,
    uint32_t new_w,
    uint32_t new_h) {
    if (!instances || count == 0u || old_w == 0u || old_h == 0u ||
        new_w == 0u || new_h == 0u || (old_w == new_w && old_h == new_h)) {
        return;
    }
    for (uint32_t i = 0u; i < count; i++) {
        wui_tk_instance *inst = &instances[i];
        if (wui_tk_unpack_primitive_kind(inst->kind_and_corners) != WUI_TK_PRIM_GLYPH ||
            wui_tk_unpack_texture_slot(inst->easing_and_texture) != WUI_TK_TEX_SLOT_GLYPH_ATLAS) {
            continue;
        }
        inst->uv_min_x = rescale_uv_coord(inst->uv_min_x, old_w, new_w);
        inst->uv_min_y = rescale_uv_coord(inst->uv_min_y, old_h, new_h);
        inst->uv_max_x = rescale_uv_coord(inst->uv_max_x, old_w, new_w);
        inst->uv_max_y = rescale_uv_coord(inst->uv_max_y, old_h, new_h);
    }
}
