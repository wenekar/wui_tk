/* Internal generational slot pool backing image handle ownership. */

#ifndef WUI_TK_BASE_SPI_HANDLE_H
#define WUI_TK_BASE_SPI_HANDLE_H

#include "wui_tk/handle.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The renderer tags its own images to distinguish them from GPU context images. */
#define WUI_TK_RENDERER_IMAGE_TAG UINT32_C(0x80000000)

/* Internal per-slot bookkeeping entry inside wui_tk_slot_pool. */
typedef struct wui_tk_slot_meta {
    uint32_t generation;
    uint32_t next_free;
    uint8_t occupied;
    uint8_t reserved[3];
} wui_tk_slot_meta;

/* Generational slot allocator that reserves slot 0 as the permanent nil sentinel.
 * Zero-initialized {0} is a valid empty pool that allocates lazily on first alloc. */
typedef struct wui_tk_slot_pool {
    wui_tk_slot_meta *slots;
    uint32_t capacity;
    uint32_t count;
    uint32_t free_head;
    uint32_t high_water;
    uint32_t generation;
} wui_tk_slot_pool;

/* Initializes pool with space for initial_capacity entries (including slot 0 nil sentinel).
 * Caller must pass a zero-initialized or previously destroyed pool. */
wui_tk_status wui_tk_slot_pool_init(wui_tk_slot_pool *pool, uint32_t initial_capacity);

/* Releases all heap memory owned by pool and resets *pool to zero. */
void wui_tk_slot_pool_destroy(wui_tk_slot_pool *pool);

/* Frees every active slot and invalidates its handle. */
void wui_tk_slot_pool_clear(wui_tk_slot_pool *pool);

/* Allocates a slot from pool and returns its generational handle.
 * Returns {0, 0} when pool is NULL or memory allocation fails. */
wui_tk_image_handle wui_tk_slot_pool_alloc(wui_tk_slot_pool *pool);

/* Releases handle back to pool. Reusing its slot assigns a new generation.
 * Returns false when pool is NULL, handle is nil, or handle is stale. */
bool wui_tk_slot_pool_free(wui_tk_slot_pool *pool, wui_tk_image_handle handle);

/* Returns true when handle is non-nil and matches a live slot in pool. */
bool wui_tk_slot_pool_is_valid(const wui_tk_slot_pool *pool, wui_tk_image_handle handle);

/* Resolves handle to its slot index (>= 1) when valid, or 0 (the nil fallback slot)
 * when handle is nil, stale, or pool is NULL. */
uint32_t wui_tk_slot_pool_lookup(const wui_tk_slot_pool *pool, wui_tk_image_handle handle);

/* Returns the count of currently live slots in pool (excluding nil slot 0). */
uint32_t wui_tk_slot_pool_count(const wui_tk_slot_pool *pool);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_BASE_SPI_HANDLE_H */
