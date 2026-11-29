/* Generational handles and zero-initialized slot pools for safe resource addressing. */

#ifndef WUI_TK_HANDLE_H
#define WUI_TK_HANDLE_H

#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Generational handle identifying a texture or image slot.
 * Zero-initialized {0, 0} is the invalid/fallback nil sentinel. */
typedef struct wui_tk_image_handle {
    uint32_t index;
    uint32_t generation;
} wui_tk_image_handle;

/* Generic generational handle into a wui_tk_slot_pool.
 * Zero-initialized {0, 0} is the invalid/fallback nil sentinel. */
typedef struct wui_tk_slot_handle {
    uint32_t index;
    uint32_t generation;
} wui_tk_slot_handle;

WUI_TK_STATIC_ASSERT(sizeof(wui_tk_image_handle) == 8, "wui_tk_image_handle must be 8 bytes");
WUI_TK_STATIC_ASSERT(sizeof(wui_tk_slot_handle) == 8, "wui_tk_slot_handle must be 8 bytes");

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
} wui_tk_slot_pool;

/* Alias for callers referring to the generic generational slot allocator as handle_pool. */
typedef wui_tk_slot_pool wui_tk_handle_pool;

/* Returns the nil slot handle {0, 0}. */
static inline wui_tk_slot_handle wui_tk_slot_handle_nil(void) {
    wui_tk_slot_handle h;
    h.index = 0u;
    h.generation = 0u;
    return h;
}

/* Returns true when h is the nil sentinel (index == 0 or generation == 0). */
static inline bool wui_tk_slot_handle_is_nil(wui_tk_slot_handle h) {
    return h.index == 0u || h.generation == 0u;
}

/* Returns true when a and b refer to the exact same slot index and generation. */
static inline bool wui_tk_slot_handle_eq(wui_tk_slot_handle a, wui_tk_slot_handle b) {
    return a.index == b.index && a.generation == b.generation;
}

/* Returns the nil image handle {0, 0}. */
static inline wui_tk_image_handle wui_tk_image_handle_nil(void) {
    wui_tk_image_handle h;
    h.index = 0u;
    h.generation = 0u;
    return h;
}

/* Returns true when h is the nil image sentinel (index == 0 or generation == 0). */
static inline bool wui_tk_image_handle_is_nil(wui_tk_image_handle h) {
    return h.index == 0u || h.generation == 0u;
}

/* Returns true when a and b refer to the exact same image index and generation. */
static inline bool wui_tk_image_handle_eq(wui_tk_image_handle a, wui_tk_image_handle b) {
    return a.index == b.index && a.generation == b.generation;
}

/* Converts a generic slot handle to an image handle. */
static inline wui_tk_image_handle wui_tk_image_handle_from_slot(wui_tk_slot_handle h) {
    wui_tk_image_handle out;
    out.index = h.index;
    out.generation = h.generation;
    return out;
}

/* Converts an image handle to a generic slot handle. */
static inline wui_tk_slot_handle wui_tk_slot_handle_from_image(wui_tk_image_handle h) {
    wui_tk_slot_handle out;
    out.index = h.index;
    out.generation = h.generation;
    return out;
}

/* Initializes pool with space for initial_capacity entries (including slot 0 nil sentinel).
 * Caller must pass a zero-initialized or previously destroyed pool. */
WUI_TK_EXPORT wui_tk_status wui_tk_slot_pool_init(wui_tk_slot_pool *pool, uint32_t initial_capacity);

/* Releases all heap memory owned by pool and resets *pool to zero. */
WUI_TK_EXPORT void wui_tk_slot_pool_destroy(wui_tk_slot_pool *pool);

/* Frees every active slot and advances generations so existing handles become stale. */
WUI_TK_EXPORT void wui_tk_slot_pool_clear(wui_tk_slot_pool *pool);

/* Allocates a slot from pool and returns its generational handle.
 * Returns {0, 0} when pool is NULL or memory allocation fails. */
WUI_TK_EXPORT wui_tk_slot_handle wui_tk_slot_pool_alloc(wui_tk_slot_pool *pool);

/* Releases handle back to pool and bumps the slot generation.
 * Returns false when pool is NULL, handle is nil, or handle is stale. */
WUI_TK_EXPORT bool wui_tk_slot_pool_free(wui_tk_slot_pool *pool, wui_tk_slot_handle handle);

/* Returns true when handle is non-nil and matches a live slot in pool. */
WUI_TK_EXPORT bool wui_tk_slot_pool_is_valid(const wui_tk_slot_pool *pool, wui_tk_slot_handle handle);

/* Resolves handle to its slot index (>= 1) when valid, or 0 (the nil fallback slot)
 * when handle is nil, stale, or pool is NULL. */
WUI_TK_EXPORT uint32_t wui_tk_slot_pool_lookup(const wui_tk_slot_pool *pool, wui_tk_slot_handle handle);

/* Returns the count of currently live slots in pool (excluding nil slot 0). */
WUI_TK_EXPORT uint32_t wui_tk_slot_pool_count(const wui_tk_slot_pool *pool);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_HANDLE_H */
