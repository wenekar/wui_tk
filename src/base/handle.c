/* Generational slot pool allocator implementation. */

#include "base/spi/handle.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#define WUI_TK_SLOT_POOL_DEFAULT_CAP 16u

/* Independent pools use the same slot indices. Share a generation sequence so
 * an image from a different renderer cannot refer to a local slot. */
static uint32_t next_generation(uint32_t previous) {
    static _Atomic uint32_t sequence = 0u;
    uint32_t generation;
    do {
        generation = (atomic_fetch_add_explicit(&sequence, 1u, memory_order_relaxed) + 1u) &
                     ~WUI_TK_RENDERER_IMAGE_TAG;
    } while (!generation || generation == previous);
    return generation;
}

static bool slot_pool_ensure_capacity(wui_tk_slot_pool *pool, uint32_t min_cap) {
    if (pool->capacity >= min_cap && pool->slots != NULL) {
        return true;
    }
    uint32_t new_cap = pool->capacity > 0u ? pool->capacity : WUI_TK_SLOT_POOL_DEFAULT_CAP;
    while (new_cap < min_cap) {
        if (new_cap > UINT32_MAX / 2u) {
            new_cap = min_cap;
            break;
        }
        new_cap *= 2u;
    }
    const size_t max_slots = SIZE_MAX / sizeof(wui_tk_slot_meta);
    if ((size_t)new_cap > max_slots) {
        return false;
    }
    wui_tk_slot_meta *grown = (wui_tk_slot_meta *)realloc(
        pool->slots, (size_t)new_cap * sizeof(wui_tk_slot_meta));
    if (!grown) {
        return false;
    }
    uint32_t old_cap = pool->capacity;
    memset(grown + old_cap, 0, (size_t)(new_cap - old_cap) * sizeof(wui_tk_slot_meta));
    pool->slots = grown;
    pool->capacity = new_cap;
    if (pool->high_water == 0u) {
        /* Slot 0 is permanently reserved as the nil fallback sentinel. */
        pool->high_water = 1u;
    }
    return true;
}

wui_tk_status wui_tk_slot_pool_init(wui_tk_slot_pool *pool, uint32_t initial_capacity) {
    if (!pool) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    memset(pool, 0, sizeof(*pool));
    uint32_t cap = initial_capacity < 2u ? WUI_TK_SLOT_POOL_DEFAULT_CAP : initial_capacity;
    if (!slot_pool_ensure_capacity(pool, cap)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    return WUI_TK_OK;
}

void wui_tk_slot_pool_destroy(wui_tk_slot_pool *pool) {
    if (!pool) {
        return;
    }
    free(pool->slots);
    memset(pool, 0, sizeof(*pool));
}

void wui_tk_slot_pool_clear(wui_tk_slot_pool *pool) {
    if (!pool || !pool->slots || pool->high_water <= 1u) {
        if (pool) {
            pool->count = 0u;
            pool->free_head = 0u;
        }
        return;
    }
    pool->free_head = 0u;
    for (uint32_t i = pool->high_water - 1u; i >= 1u; i--) {
        pool->slots[i].occupied = 0u;
        pool->slots[i].next_free = pool->free_head;
        pool->free_head = i;
    }
    pool->count = 0u;
}

wui_tk_image_handle wui_tk_slot_pool_alloc(wui_tk_slot_pool *pool) {
    if (!pool) {
        return wui_tk_image_handle_nil();
    }
    uint32_t idx = 0u;
    if (pool->free_head != 0u) {
        idx = pool->free_head;
        pool->free_head = pool->slots[idx].next_free;
        pool->slots[idx].next_free = 0u;
    } else {
        uint32_t next_hw = pool->high_water == 0u ? 1u : pool->high_water;
        if (next_hw == UINT32_MAX) {
            return wui_tk_image_handle_nil();
        }
        if (!slot_pool_ensure_capacity(pool, next_hw + 1u)) {
            return wui_tk_image_handle_nil();
        }
        idx = pool->high_water;
        pool->high_water += 1u;
    }

    /* Different indices can share the pool generation until an index repeats. */
    if (pool->slots[idx].generation == pool->generation) {
        pool->generation = next_generation(pool->generation);
    }
    pool->slots[idx].generation = pool->generation;
    pool->slots[idx].occupied = 1u;
    pool->count += 1u;

    wui_tk_image_handle h;
    h.index = idx;
    h.generation = pool->slots[idx].generation;
    return h;
}

bool wui_tk_slot_pool_free(wui_tk_slot_pool *pool, wui_tk_image_handle handle) {
    if (!wui_tk_slot_pool_is_valid(pool, handle)) {
        return false;
    }
    wui_tk_slot_meta *meta = &pool->slots[handle.index];
    meta->occupied = 0u;
    meta->next_free = pool->free_head;
    pool->free_head = handle.index;
    pool->count -= 1u;
    return true;
}

bool wui_tk_slot_pool_is_valid(const wui_tk_slot_pool *pool, wui_tk_image_handle handle) {
    if (!pool || !pool->slots) {
        return false;
    }
    if (handle.index == 0u || handle.generation == 0u || handle.index >= pool->high_water) {
        return false;
    }
    const wui_tk_slot_meta *meta = &pool->slots[handle.index];
    return meta->occupied != 0u && meta->generation == handle.generation;
}

uint32_t wui_tk_slot_pool_lookup(const wui_tk_slot_pool *pool, wui_tk_image_handle handle) {
    return wui_tk_slot_pool_is_valid(pool, handle) ? handle.index : 0u;
}

uint32_t wui_tk_slot_pool_count(const wui_tk_slot_pool *pool) {
    return pool ? pool->count : 0u;
}
