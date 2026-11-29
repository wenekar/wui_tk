/* Chunked linear bump arena and ping-pong frame arenas for transient allocations. */

#ifndef WUI_TK_ARENA_H
#define WUI_TK_ARENA_H

#include "wui_tk/str.h"
#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque internal arena block header allocated on the heap. */
struct wui_tk_arena_block;

/* Linear bump allocator backed by a linked chain of heap blocks.
 * Zero-initialized {0} is a valid empty arena using the default 64 KiB block size. */
typedef struct wui_tk_arena {
    struct wui_tk_arena_block *current;
    struct wui_tk_arena_block *free_list;
    size_t block_size;
    size_t total_allocated;
    size_t total_used;
} wui_tk_arena;

/* Saved position inside a wui_tk_arena for scoped temporary rewind. */
typedef struct wui_tk_arena_mark {
    struct wui_tk_arena_block *block;
    size_t used;
} wui_tk_arena_mark;

/* Double-buffered frame arenas for alternating per-frame scratch allocations.
 * Zero-initialized {0} is valid and initializes blocks lazily on first use. */
typedef struct wui_tk_frame_arenas {
    wui_tk_arena arenas[2];
    uint32_t current_index;
    uint32_t initialized;
} wui_tk_frame_arenas;

/* Initializes arena with block_size bytes per chunk (0 selects 64 KiB).
 * Caller must pass a zero-initialized or previously destroyed arena. */
WUI_TK_EXPORT wui_tk_status wui_tk_arena_init(wui_tk_arena *arena, size_t block_size);

/* Rewinds all active allocations and moves extra blocks to the internal free list
 * so future frames reuse memory without freeing to the OS. */
WUI_TK_EXPORT void wui_tk_arena_reset(wui_tk_arena *arena);

/* Frees all heap blocks owned by arena and resets *arena to zero. */
WUI_TK_EXPORT void wui_tk_arena_destroy(wui_tk_arena *arena);

/* Captures the current bump cursor of arena for a subsequent wui_tk_arena_rewind() call. */
WUI_TK_EXPORT wui_tk_arena_mark wui_tk_arena_save(const wui_tk_arena *arena);

/* Restores arena to mark, invalidating every allocation made after mark was captured. */
WUI_TK_EXPORT void wui_tk_arena_rewind(wui_tk_arena *arena, wui_tk_arena_mark mark);

/* Allocates size uninitialized bytes aligned to align (power of two; 0 uses pointer size).
 * Returns NULL when arena is NULL, align is not a power of two, or allocation fails.
 * Returned storage stays valid until wui_tk_arena_reset(), rewind, or destroy. */
WUI_TK_EXPORT void *wui_tk_arena_alloc(wui_tk_arena *arena, size_t size, size_t align);

/* Allocates size zero-filled bytes aligned to align.
 * Returns NULL on invalid arguments or allocation failure. */
WUI_TK_EXPORT void *wui_tk_arena_alloc_zero(wui_tk_arena *arena, size_t size, size_t align);

/* Copies s into arena with a trailing null byte and returns the copied slice.
 * Never reads s.data when s.len == 0. Returns an empty slice on allocation failure. */
WUI_TK_EXPORT wui_tk_str wui_tk_arena_dup_str(wui_tk_arena *arena, wui_tk_str s);

/* Copies b into arena and returns the copied byte slice.
 * Never reads b.data when b.len == 0. Returns an empty slice on allocation failure. */
WUI_TK_EXPORT wui_tk_bytes wui_tk_arena_dup_bytes(wui_tk_arena *arena, wui_tk_bytes b);

/* Initializes both ping-pong frame arenas with block_size bytes per chunk. */
WUI_TK_EXPORT wui_tk_status wui_tk_frame_arenas_init(wui_tk_frame_arenas *fa, size_t block_size);

/* Frees all heap memory held by both frame arenas and resets *fa to zero. */
WUI_TK_EXPORT void wui_tk_frame_arenas_destroy(wui_tk_frame_arenas *fa);

/* Selects arena (frame_index & 1), resets that arena, and returns its pointer.
 * Returns NULL when fa is NULL. */
WUI_TK_EXPORT wui_tk_arena *wui_tk_frame_arenas_begin(wui_tk_frame_arenas *fa, uint64_t frame_index);

/* Returns the active frame arena, or NULL when fa is NULL. */
WUI_TK_EXPORT wui_tk_arena *wui_tk_frame_arenas_current(wui_tk_frame_arenas *fa);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_ARENA_H */
