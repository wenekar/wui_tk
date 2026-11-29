/* Chunked linear bump arena and ping-pong frame arena implementations. */

#include "wui_tk/arena.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define WUI_TK_ARENA_DEFAULT_BLOCK_SIZE ((size_t)64u * 1024u)
#define WUI_TK_ARENA_HEADER_ALIGN 16u

struct wui_tk_arena_block {
    struct wui_tk_arena_block *prev;
    size_t capacity;
    size_t used;
    size_t reserved;
};

static size_t arena_header_size(void) {
    size_t sz = sizeof(struct wui_tk_arena_block);
    size_t rem = sz % WUI_TK_ARENA_HEADER_ALIGN;
    return rem == 0 ? sz : (sz + (WUI_TK_ARENA_HEADER_ALIGN - rem));
}

static uint8_t *arena_block_payload(struct wui_tk_arena_block *block) {
    return (uint8_t *)block + arena_header_size();
}

static bool is_power_of_two(size_t v) {
    return v != 0 && (v & (v - 1u)) == 0;
}

static struct wui_tk_arena_block *arena_acquire_block(wui_tk_arena *arena, size_t min_capacity) {
    struct wui_tk_arena_block *prev_free = NULL;
    struct wui_tk_arena_block *it = arena->free_list;
    while (it) {
        if (it->capacity >= min_capacity) {
            if (prev_free) {
                prev_free->prev = it->prev;
            } else {
                arena->free_list = it->prev;
            }
            it->used = 0;
            it->prev = arena->current;
            arena->current = it;
            return it;
        }
        prev_free = it;
        it = it->prev;
    }

    size_t default_cap = arena->block_size != 0 ? arena->block_size : WUI_TK_ARENA_DEFAULT_BLOCK_SIZE;
    size_t cap = min_capacity > default_cap ? min_capacity : default_cap;
    size_t hdr = arena_header_size();
    if (cap > SIZE_MAX - hdr) {
        return NULL;
    }
    struct wui_tk_arena_block *block = (struct wui_tk_arena_block *)malloc(hdr + cap);
    if (!block) {
        return NULL;
    }
    block->prev = arena->current;
    block->capacity = cap;
    block->used = 0;
    block->reserved = 0;
    arena->current = block;
    arena->total_allocated += cap;
    return block;
}

static void arena_free_chain(struct wui_tk_arena_block *head) {
    while (head) {
        struct wui_tk_arena_block *next = head->prev;
        free(head);
        head = next;
    }
}

wui_tk_status wui_tk_arena_init(wui_tk_arena *arena, size_t block_size) {
    if (!arena) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    memset(arena, 0, sizeof(*arena));
    arena->block_size = block_size != 0 ? block_size : WUI_TK_ARENA_DEFAULT_BLOCK_SIZE;
    return WUI_TK_OK;
}

void wui_tk_arena_reset(wui_tk_arena *arena) {
    if (!arena) {
        return;
    }
    struct wui_tk_arena_block *b = arena->current;
    while (b) {
        struct wui_tk_arena_block *prev = b->prev;
        b->used = 0;
        b->prev = arena->free_list;
        arena->free_list = b;
        b = prev;
    }
    arena->current = NULL;
    arena->total_used = 0;
}

void wui_tk_arena_destroy(wui_tk_arena *arena) {
    if (!arena) {
        return;
    }
    arena_free_chain(arena->current);
    arena_free_chain(arena->free_list);
    memset(arena, 0, sizeof(*arena));
}

wui_tk_arena_mark wui_tk_arena_save(const wui_tk_arena *arena) {
    wui_tk_arena_mark mark;
    mark.block = NULL;
    mark.used = 0;
    if (!arena || !arena->current) {
        return mark;
    }
    mark.block = arena->current;
    mark.used = arena->current->used;
    return mark;
}

void wui_tk_arena_rewind(wui_tk_arena *arena, wui_tk_arena_mark mark) {
    if (!arena) {
        return;
    }
    if (!mark.block) {
        wui_tk_arena_reset(arena);
        return;
    }

    /* Verify mark.block belongs to arena->current before mutating links. */
    struct wui_tk_arena_block *probe = arena->current;
    while (probe && probe != mark.block) {
        probe = probe->prev;
    }
    if (!probe || mark.used > mark.block->used) {
        return;
    }

    while (arena->current && arena->current != mark.block) {
        struct wui_tk_arena_block *b = arena->current;
        arena->current = b->prev;
        arena->total_used -= b->used;
        b->used = 0;
        b->prev = arena->free_list;
        arena->free_list = b;
    }

    arena->total_used -= (mark.block->used - mark.used);
    mark.block->used = mark.used;
}

void *wui_tk_arena_alloc(wui_tk_arena *arena, size_t size, size_t align) {
    if (!arena) {
        return NULL;
    }
    if (align == 0) {
        align = sizeof(void *);
    }
    if (!is_power_of_two(align)) {
        return NULL;
    }

    struct wui_tk_arena_block *cur = arena->current;
    if (cur) {
        uintptr_t base_addr = (uintptr_t)arena_block_payload(cur);
        uintptr_t cur_addr = base_addr + cur->used;
        size_t misalign = (size_t)(cur_addr & (uintptr_t)(align - 1u));
        size_t pad = misalign == 0 ? 0u : (align - misalign);
        size_t avail = cur->capacity - cur->used;
        if (pad <= avail && size <= avail - pad) {
            size_t start_off = cur->used + pad;
            cur->used = start_off + size;
            arena->total_used += pad + size;
            return arena_block_payload(cur) + start_off;
        }
    }

    size_t extra = align > WUI_TK_ARENA_HEADER_ALIGN ? (align - 1u) : 0u;
    if (size > SIZE_MAX - extra) {
        return NULL;
    }
    struct wui_tk_arena_block *block = arena_acquire_block(arena, size + extra);
    if (!block) {
        return NULL;
    }

    uintptr_t base_addr = (uintptr_t)arena_block_payload(block);
    size_t misalign = (size_t)(base_addr & (uintptr_t)(align - 1u));
    size_t pad = misalign == 0 ? 0u : (align - misalign);
    if (pad > block->capacity || size > block->capacity - pad) {
        return NULL;
    }
    block->used = pad + size;
    arena->total_used += block->used;
    return arena_block_payload(block) + pad;
}

void *wui_tk_arena_alloc_zero(wui_tk_arena *arena, size_t size, size_t align) {
    void *ptr = wui_tk_arena_alloc(arena, size, align);
    if (ptr && size > 0) {
        memset(ptr, 0, size);
    }
    return ptr;
}

wui_tk_str wui_tk_arena_dup_str(wui_tk_arena *arena, wui_tk_str s) {
    if (!arena) {
        return wui_tk_str_from(NULL, 0);
    }
    size_t len = wui_tk_str_is_empty(s) ? 0u : s.len;
    if (len > SIZE_MAX - 1u) {
        return wui_tk_str_from(NULL, 0);
    }
    char *buf = (char *)wui_tk_arena_alloc(arena, len + 1u, 1u);
    if (!buf) {
        return wui_tk_str_from(NULL, 0);
    }
    if (len > 0) {
        memcpy(buf, s.data, len);
    }
    buf[len] = '\0';
    return wui_tk_str_from(buf, len);
}

wui_tk_bytes wui_tk_arena_dup_bytes(wui_tk_arena *arena, wui_tk_bytes b) {
    if (!arena) {
        return wui_tk_bytes_from(NULL, 0);
    }
    size_t len = wui_tk_bytes_is_empty(b) ? 0u : b.len;
    uint8_t *buf = (uint8_t *)wui_tk_arena_alloc(arena, len > 0 ? len : 1u, 1u);
    if (!buf) {
        return wui_tk_bytes_from(NULL, 0);
    }
    if (len > 0) {
        memcpy(buf, b.data, len);
    }
    return wui_tk_bytes_from(len > 0 ? buf : NULL, len);
}

wui_tk_status wui_tk_frame_arenas_init(wui_tk_frame_arenas *fa, size_t block_size) {
    if (!fa) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    memset(fa, 0, sizeof(*fa));
    wui_tk_status st0 = wui_tk_arena_init(&fa->arenas[0], block_size);
    if (st0 != WUI_TK_OK) {
        return st0;
    }
    wui_tk_status st1 = wui_tk_arena_init(&fa->arenas[1], block_size);
    if (st1 != WUI_TK_OK) {
        wui_tk_arena_destroy(&fa->arenas[0]);
        return st1;
    }
    fa->initialized = 1u;
    return WUI_TK_OK;
}

void wui_tk_frame_arenas_destroy(wui_tk_frame_arenas *fa) {
    if (!fa) {
        return;
    }
    wui_tk_arena_destroy(&fa->arenas[0]);
    wui_tk_arena_destroy(&fa->arenas[1]);
    memset(fa, 0, sizeof(*fa));
}

wui_tk_arena *wui_tk_frame_arenas_begin(wui_tk_frame_arenas *fa, uint64_t frame_index) {
    if (!fa) {
        return NULL;
    }
    if (!fa->initialized) {
        if (wui_tk_frame_arenas_init(fa, 0) != WUI_TK_OK) {
            return NULL;
        }
    }
    fa->current_index = (uint32_t)(frame_index & 1u);
    wui_tk_arena *active = &fa->arenas[fa->current_index];
    wui_tk_arena_reset(active);
    return active;
}

wui_tk_arena *wui_tk_frame_arenas_current(wui_tk_frame_arenas *fa) {
    if (!fa) {
        return NULL;
    }
    return &fa->arenas[fa->current_index & 1u];
}
