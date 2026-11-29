/* Thread-safe reference-counted UI texture registry and GPU sync bridge. */

#include "wui_tk/render.h"
#include "base/grow.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
static SRWLOCK g_uitex_mu = SRWLOCK_INIT;
static void uitex_lock(void) { AcquireSRWLockExclusive(&g_uitex_mu); }
static void uitex_unlock(void) { ReleaseSRWLockExclusive(&g_uitex_mu); }
#else
#  include <pthread.h>
static pthread_mutex_t g_uitex_mu = PTHREAD_MUTEX_INITIALIZER;
static void uitex_lock(void) { pthread_mutex_lock(&g_uitex_mu); }
static void uitex_unlock(void) { pthread_mutex_unlock(&g_uitex_mu); }
#endif

typedef struct wui_tk_ui_tex_block {
    _Atomic uint32_t ref_count;
    wui_tk_ui_texture_data data;
} wui_tk_ui_tex_block;

typedef struct wui_tk_ui_tex_map_entry {
    const wui_tk_gpu_context *ctx;
    uint64_t id;
    wui_tk_image_handle handle;
} wui_tk_ui_tex_map_entry;

static bool g_uitex_renderer_active = false;
static uint64_t g_uitex_next_id = 1u;
static wui_tk_ui_tex_block **g_uitex_live = NULL;
static uint32_t g_uitex_live_count = 0u;
static uint32_t g_uitex_live_cap = 0u;
static wui_tk_ui_tex_block **g_uitex_pending_destroy = NULL;
static uint32_t g_uitex_pending_destroy_count = 0u;
static uint32_t g_uitex_pending_destroy_cap = 0u;
static wui_tk_ui_tex_map_entry *g_uitex_gpu_map = NULL;
static uint32_t g_uitex_gpu_map_count = 0u;
static uint32_t g_uitex_gpu_map_cap = 0u;

static wui_tk_ui_tex_block *uitex_block_from_data(wui_tk_ui_texture_data *data) {
    if (!data) {
        return NULL;
    }
    return (wui_tk_ui_tex_block *)data->internal_owner;
}

static void uitex_block_retain(wui_tk_ui_tex_block *blk) {
    if (blk) {
        atomic_fetch_add_explicit(&blk->ref_count, 1u, memory_order_relaxed);
    }
}

static void uitex_block_release(wui_tk_ui_tex_block *blk) {
    if (!blk) {
        return;
    }
    if (atomic_fetch_sub_explicit(&blk->ref_count, 1u, memory_order_acq_rel) == 1u) {
        free(blk->data.pixels);
        blk->data.pixels = NULL;
        free(blk);
    }
}

static void uitex_gpu_map_set_locked(
    const wui_tk_gpu_context *ctx, uint64_t id, wui_tk_image_handle handle) {
    for (size_t i = 0u; i < g_uitex_gpu_map_count; i++) {
        if (g_uitex_gpu_map[i].ctx == ctx && g_uitex_gpu_map[i].id == id) {
            g_uitex_gpu_map[i].handle = handle;
            return;
        }
    }
    if (!WUI_TK_GROW(g_uitex_gpu_map, g_uitex_gpu_map_cap, g_uitex_gpu_map_count + 1u)) {
        return;
    }
    g_uitex_gpu_map[g_uitex_gpu_map_count++] = (wui_tk_ui_tex_map_entry){
        .ctx = ctx,
        .id = id,
        .handle = handle,
    };
}

static void uitex_gpu_map_erase_locked(const wui_tk_gpu_context *ctx, uint64_t id) {
    for (size_t i = 0u; i < g_uitex_gpu_map_count; i++) {
        if (g_uitex_gpu_map[i].ctx == ctx && g_uitex_gpu_map[i].id == id) {
            g_uitex_gpu_map[i] = g_uitex_gpu_map[--g_uitex_gpu_map_count];
            return;
        }
    }
}

void wui_tk_ui_texture_data_retain(wui_tk_ui_texture_data *data) {
    uitex_block_retain(uitex_block_from_data(data));
}

void wui_tk_ui_texture_data_release(wui_tk_ui_texture_data *data) {
    uitex_block_release(uitex_block_from_data(data));
}

void wui_tk_ui_texture_init(wui_tk_ui_texture *tex) {
    if (!tex) {
        return;
    }
    memset(tex, 0, sizeof(*tex));
    tex->serial = UINT64_MAX;
}

static void uitex_retire_locked(wui_tk_ui_texture *tex) {
    if (!tex || !tex->data) {
        return;
    }
    wui_tk_ui_tex_block *blk = uitex_block_from_data(tex->data);
    tex->data = NULL;
    if (!blk) {
        return;
    }

    for (size_t i = 0u; i < g_uitex_live_count; i++) {
        if (g_uitex_live[i] == blk) {
            g_uitex_live[i] = g_uitex_live[--g_uitex_live_count];
            break;
        }
    }

    if (g_uitex_renderer_active) {
        blk->data.status = WUI_TK_UI_TEX_WANT_DESTROY;
        if (WUI_TK_GROW(g_uitex_pending_destroy, g_uitex_pending_destroy_cap,
                        g_uitex_pending_destroy_count + 1u)) {
            uitex_block_retain(blk);
            g_uitex_pending_destroy[g_uitex_pending_destroy_count++] = blk;
        }
    } else {
        blk->data.status = WUI_TK_UI_TEX_DESTROYED;
        free(blk->data.pixels);
        blk->data.pixels = NULL;
        blk->data.pixels_size = 0u;
        blk->data.pixels_cap = 0u;
    }

    uitex_block_release(blk);
}

void wui_tk_ui_texture_retire(wui_tk_ui_texture *tex) {
    if (!tex || !tex->data) {
        return;
    }
    uitex_lock();
    uitex_retire_locked(tex);
    uitex_unlock();
}

void wui_tk_ui_texture_release(wui_tk_ui_texture *tex) {
    if (!tex) {
        return;
    }
    uitex_lock();
    uitex_retire_locked(tex);
    uitex_unlock();
    tex->serial = UINT64_MAX;
    tex->has_serial = false;
}

bool wui_tk_ui_texture_update_rgba(
    wui_tk_ui_texture *tex,
    const uint8_t *rgba,
    int32_t width,
    int32_t height,
    uint64_t serial) {
    if (!tex) {
        return false;
    }
    if (tex->has_serial && tex->serial == serial) {
        return true;
    }
    tex->serial = serial;
    tex->has_serial = true;

    if (!rgba || width <= 0 || height <= 0) {
        wui_tk_ui_texture_retire(tex);
        return true;
    }
    uint64_t px_count = (uint64_t)width * (uint64_t)height;
    if (px_count > (uint64_t)(SIZE_MAX / 4u)) {
        return false;
    }
    size_t byte_count = (size_t)px_count * 4u;

    uitex_lock();
    if (tex->data && (tex->data->width != width || tex->data->height != height)) {
        uitex_retire_locked(tex);
    }

    if (!tex->data) {
        wui_tk_ui_tex_block *blk = (wui_tk_ui_tex_block *)calloc(1u, sizeof(*blk));
        if (!blk) {
            uitex_unlock();
            return false;
        }
        uint8_t *buf = (uint8_t *)malloc(byte_count);
        if (!buf) {
            free(blk);
            uitex_unlock();
            return false;
        }
        if (!WUI_TK_GROW(g_uitex_live, g_uitex_live_cap, g_uitex_live_count + 1u)) {
            free(buf);
            free(blk);
            uitex_unlock();
            return false;
        }
        memcpy(buf, rgba, byte_count);
        atomic_init(&blk->ref_count, 1u);
        blk->data.id = g_uitex_next_id++;
        blk->data.width = width;
        blk->data.height = height;
        blk->data.serial = serial;
        blk->data.array_layer = -1;
        blk->data.status = g_uitex_renderer_active ? WUI_TK_UI_TEX_WANT_CREATE : WUI_TK_UI_TEX_READY;
        blk->data.pixels = buf;
        blk->data.pixels_size = byte_count;
        blk->data.pixels_cap = byte_count;
        blk->data.internal_owner = blk;
        g_uitex_live[g_uitex_live_count++] = blk;
        tex->data = &blk->data;
        uitex_unlock();
        return true;
    }

    wui_tk_ui_texture_data *d = tex->data;
    if (byte_count > d->pixels_cap) {
        uint8_t *grown = (uint8_t *)realloc(d->pixels, byte_count);
        if (!grown) {
            uitex_unlock();
            return false;
        }
        d->pixels = grown;
        d->pixels_cap = byte_count;
    }
    memcpy(d->pixels, rgba, byte_count);
    d->pixels_size = byte_count;
    d->serial = serial;
    if (!g_uitex_renderer_active) {
        d->status = WUI_TK_UI_TEX_READY;
    } else if (d->status != WUI_TK_UI_TEX_WANT_CREATE) {
        d->status = WUI_TK_UI_TEX_WANT_UPDATE;
    }
    uitex_unlock();
    return true;
}

void wui_tk_ui_texture_set_renderer_active(bool active) {
    uitex_lock();
    g_uitex_renderer_active = active;
    if (active) {
        for (size_t i = 0u; i < g_uitex_live_count; i++) {
            wui_tk_ui_tex_block *blk = g_uitex_live[i];
            if (blk->data.status == WUI_TK_UI_TEX_READY && blk->data.pixels_size > 0u) {
                blk->data.status = WUI_TK_UI_TEX_WANT_CREATE;
            }
        }
    } else {
        for (size_t i = 0u; i < g_uitex_pending_destroy_count; i++) {
            wui_tk_ui_tex_block *blk = g_uitex_pending_destroy[i];
            blk->data.status = WUI_TK_UI_TEX_DESTROYED;
            free(blk->data.pixels);
            blk->data.pixels = NULL;
            blk->data.pixels_size = 0u;
            blk->data.pixels_cap = 0u;
            uitex_block_release(blk);
        }
        g_uitex_pending_destroy_count = 0u;
        free(g_uitex_pending_destroy);
        g_uitex_pending_destroy = NULL;
        g_uitex_pending_destroy_cap = 0u;

        free(g_uitex_gpu_map);
        g_uitex_gpu_map = NULL;
        g_uitex_gpu_map_count = 0u;
        g_uitex_gpu_map_cap = 0u;

        for (size_t i = 0u; i < g_uitex_live_count; i++) {
            g_uitex_live[i]->data.status = WUI_TK_UI_TEX_READY;
        }
        if (g_uitex_live_count == 0u) {
            free(g_uitex_live);
            g_uitex_live = NULL;
            g_uitex_live_cap = 0u;
        }
    }
    uitex_unlock();
}

bool wui_tk_ui_texture_is_renderer_active(void) {
    uitex_lock();
    bool active = g_uitex_renderer_active;
    uitex_unlock();
    return active;
}

bool wui_tk_ui_texture_snapshot_pending(
    wui_tk_ui_texture_data ***out_items,
    size_t *out_count) {
    if (out_items) {
        *out_items = NULL;
    }
    if (out_count) {
        *out_count = 0u;
    }
    if (!out_items || !out_count) {
        return false;
    }

    uitex_lock();
    size_t max_n = g_uitex_live_count + g_uitex_pending_destroy_count;
    if (max_n == 0u) {
        uitex_unlock();
        return true;
    }
    wui_tk_ui_texture_data **arr = (wui_tk_ui_texture_data **)calloc(max_n, sizeof(*arr));
    if (!arr) {
        uitex_unlock();
        return false;
    }
    size_t n = 0u;
    for (size_t i = 0u; i < g_uitex_live_count; i++) {
        wui_tk_ui_tex_block *blk = g_uitex_live[i];
        if (blk->data.status == WUI_TK_UI_TEX_WANT_CREATE ||
            blk->data.status == WUI_TK_UI_TEX_WANT_UPDATE) {
            uitex_block_retain(blk);
            arr[n++] = &blk->data;
        }
    }
    for (size_t i = 0u; i < g_uitex_pending_destroy_count; i++) {
        wui_tk_ui_tex_block *blk = g_uitex_pending_destroy[i];
        uitex_block_retain(blk);
        arr[n++] = &blk->data;
    }
    uitex_unlock();

    if (n == 0u) {
        free(arr);
        arr = NULL;
    }
    *out_items = arr;
    *out_count = n;
    return true;
}

void wui_tk_ui_texture_snapshot_free(wui_tk_ui_texture_data **items, size_t count) {
    if (!items) {
        return;
    }
    for (size_t i = 0u; i < count; i++) {
        wui_tk_ui_texture_data_release(items[i]);
    }
    free(items);
}

void wui_tk_ui_texture_acknowledge_destroyed(void) {
    uitex_lock();
    for (size_t i = 0u; i < g_uitex_pending_destroy_count; i++) {
        wui_tk_ui_tex_block *blk = g_uitex_pending_destroy[i];
        blk->data.status = WUI_TK_UI_TEX_DESTROYED;
        free(blk->data.pixels);
        blk->data.pixels = NULL;
        blk->data.pixels_size = 0u;
        blk->data.pixels_cap = 0u;
        uitex_block_release(blk);
    }
    g_uitex_pending_destroy_count = 0u;
    free(g_uitex_pending_destroy);
    g_uitex_pending_destroy = NULL;
    g_uitex_pending_destroy_cap = 0u;
    if (g_uitex_live_count == 0u) {
        free(g_uitex_live);
        g_uitex_live = NULL;
        g_uitex_live_cap = 0u;
        free(g_uitex_gpu_map);
        g_uitex_gpu_map = NULL;
        g_uitex_gpu_map_count = 0u;
        g_uitex_gpu_map_cap = 0u;
    }
    uitex_unlock();
}

wui_tk_status wui_tk_gpu_sync_ui_textures(wui_tk_gpu_context *ctx) {
    if (!ctx) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_ui_texture_data **items = NULL;
    size_t count = 0u;
    if (!wui_tk_ui_texture_snapshot_pending(&items, &count)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    bool saw_destroy = false;
    wui_tk_status res = WUI_TK_OK;

    for (size_t i = 0u; i < count; i++) {
        wui_tk_ui_texture_data *tex = items[i];
        if (!tex || tex->id == 0u) {
            continue;
        }
        if (tex->status == WUI_TK_UI_TEX_WANT_DESTROY) {
            saw_destroy = true;
            uitex_lock();
            wui_tk_image_handle handle = tex->gpu_handle;
            for (size_t m = 0u; m < g_uitex_gpu_map_count; m++) {
                if (g_uitex_gpu_map[m].ctx == ctx && g_uitex_gpu_map[m].id == tex->id) {
                    handle = g_uitex_gpu_map[m].handle;
                    break;
                }
            }
            uitex_gpu_map_erase_locked(ctx, tex->id);
            uitex_unlock();
            if (!wui_tk_image_handle_is_nil(handle)) {
                wui_tk_gpu_retire_image(ctx, handle);
            }
            tex->gpu_handle = wui_tk_image_handle_nil();
            continue;
        }

        if (tex->width <= 0 || tex->height <= 0 || !tex->pixels) {
            continue;
        }
        uint32_t w = (uint32_t)tex->width;
        uint32_t h = (uint32_t)tex->height;
        size_t expected = (size_t)w * (size_t)h * 4u;
        if (tex->pixels_size < expected) {
            continue;
        }
        wui_tk_image_desc desc = {
            .width = w,
            .height = h,
            .stride_bytes = w * 4u,
            .format = WUI_TK_IMAGE_FORMAT_RGBA8,
            .pixels = wui_tk_bytes_from(tex->pixels, expected),
        };
        uitex_lock();
        wui_tk_image_handle existing = wui_tk_image_handle_nil();
        for (size_t m = 0u; m < g_uitex_gpu_map_count; m++) {
            if (g_uitex_gpu_map[m].ctx == ctx && g_uitex_gpu_map[m].id == tex->id) {
                existing = g_uitex_gpu_map[m].handle;
                break;
            }
        }
        uitex_unlock();
        if (!wui_tk_image_handle_is_nil(existing) &&
            wui_tk_gpu_is_image_valid(ctx, existing)) {
            wui_tk_status st = wui_tk_gpu_update_image(ctx, existing, &desc);
            if (st != WUI_TK_OK) {
                res = st;
                break;
            }
            tex->gpu_handle = existing;
        } else {
            wui_tk_image_handle created = wui_tk_gpu_create_image(ctx, &desc);
            if (wui_tk_image_handle_is_nil(created)) {
                res = WUI_TK_ERR_IO;
                break;
            }
            tex->gpu_handle = created;
            uitex_lock();
            uitex_gpu_map_set_locked(ctx, tex->id, created);
            uitex_unlock();
        }
        tex->status = WUI_TK_UI_TEX_READY;
    }

    wui_tk_ui_texture_snapshot_free(items, count);
    if (saw_destroy) {
        wui_tk_ui_texture_acknowledge_destroyed();
    }
    return res;
}

wui_tk_image_handle wui_tk_gpu_lookup_ui_texture(
    const wui_tk_gpu_context *ctx,
    uint64_t ui_texture_id) {
    if (!ctx || ui_texture_id == 0u) {
        return wui_tk_image_handle_nil();
    }
    uitex_lock();
    wui_tk_image_handle out = wui_tk_image_handle_nil();
    for (size_t i = 0u; i < g_uitex_gpu_map_count; i++) {
        if (g_uitex_gpu_map[i].ctx == ctx && g_uitex_gpu_map[i].id == ui_texture_id) {
            out = g_uitex_gpu_map[i].handle;
            break;
        }
    }
    uitex_unlock();
    return out;
}
