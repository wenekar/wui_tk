/* Internal structures, backend interface, and helpers for wui_tk font module. */

#ifndef WUI_TK_FONT_INTERNAL_H
#define WUI_TK_FONT_INTERNAL_H

#include "font/internal/cell_font.h"
#include "font/internal/font_system.h"
#include "font/internal/mutex.h"
#include "wui_tk/icons.h"
#include "wui_tk/scene.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"
#include "wui_tk/unicode.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WUI_TK_FONT_REF_SIZE_PX 64
/* Internal rasterizer flag: suppress subpixel LCD antialiasing for icon and symbol faces
 * so thin geometric strokes never exhibit RGB color fringing on dark or colored backgrounds. */
#define WUI_TK_FONT_RASTER_NO_SUBPX (1u << 17)
#define WUI_TK_FONT_ATLAS_DEFAULT_INIT 512u
#define WUI_TK_FONT_ATLAS_DEFAULT_MAX 4096u
/* Slots of the set of dropped glyph keys in wui_tk_atlas_storage (a power of two). The set
 * stops accepting keys at three quarters of its slots, so it records at most 192 glyphs. */
#define WUI_TK_ATLAS_DROP_KEY_SLOTS 256u
#define WUI_TK_FONT_GRID_SLOTS 4096u

#define WUI_TK_WORD_CACHE_SETS 2048u
#define WUI_TK_WORD_CACHE_WAYS 2u
#define WUI_TK_WORD_CACHE_SLOTS (WUI_TK_WORD_CACHE_SETS * WUI_TK_WORD_CACHE_WAYS)
#define WUI_TK_WORD_CACHE_KEY_POOL 65536u
#define WUI_TK_WORD_CACHE_GLYPH_POOL 49152u
#define WUI_TK_WORD_CACHE_MAX_KEY_LEN 128u
#define WUI_TK_WORD_CACHE_MAX_CPS 96u
#define WUI_TK_WORD_CACHE_MAX_GLYPHS 96u
#define WUI_TK_WORD_CACHE_SEEN_SLOTS 4096u
#define WUI_TK_FONT_FAMILY_FAST_SLOTS 16u

WUI_TK_STATIC_ASSERT(WUI_TK_WORD_CACHE_KEY_POOL <= 65536u &&
                     WUI_TK_WORD_CACHE_GLYPH_POOL <= 65536u,
                     "word cache pool offsets must fit uint16_t");
WUI_TK_STATIC_ASSERT(WUI_TK_WORD_CACHE_MAX_CPS <= 127u &&
                     WUI_TK_WORD_CACHE_MAX_GLYPHS <= 255u &&
                     WUI_TK_WORD_CACHE_MAX_KEY_LEN <= 255u,
                     "word cache limits must fit compact slot fields");

#define WUI_TK_FONT_DYN_CHAIN_MAX 16u
#define WUI_TK_FONT_DYN_FACE_MAX 8u
#define WUI_TK_FONT_DYN_FAMILY_TRIES 16u
#define WUI_TK_FONT_CHAIN_COUNT (WUI_TK_FONT_ROLE_COUNT + WUI_TK_FONT_DYN_CHAIN_MAX)
#define WUI_TK_FONT_FAMILY_KEY_MAX 256u
#define WUI_TK_FONT_FAMILY_NAME_MAX 128u

/* The word cache stores chain IDs and source slots in 8-bit fields, so both stay below 256. */
#define WUI_TK_FONT_SOURCE_SLOT_MAX 255u

/* Slots of the direct-mapped system fallback miss cache; a power of two. */
#define WUI_TK_FONT_FALLBACK_MISS_SLOTS 128u
WUI_TK_STATIC_ASSERT((WUI_TK_FONT_FALLBACK_MISS_SLOTS & (WUI_TK_FONT_FALLBACK_MISS_SLOTS - 1u)) == 0u,
                     "the fallback miss cache indexes slots with a mask");
WUI_TK_STATIC_ASSERT(WUI_TK_FONT_CHAIN_COUNT <= 255u,
                     "font chain IDs must fit wui_tk_word_cache_slot.role");

/* Rasterized bitmap returned by a font backend before atlas packing. */
typedef struct wui_tk_raster_bitmap {
    uint8_t *alpha;
    uint8_t *rgba8;
    int32_t left;
    int32_t top;
    uint32_t width;
    uint32_t height;
    float advance_x_px;
    bool is_color;
    bool is_subpx;
    uint32_t alpha_cap;
    uint32_t rgba8_cap;
} wui_tk_raster_bitmap;

/* Shaped glyph output from a backend HarfBuzz/CoreText/DirectWrite shaper. */
typedef struct wui_tk_be_shaped_glyph {
    uint32_t glyph_index;
    uint32_t cluster;
    int32_t x_advance_26;
    int32_t x_offset_26;
    int32_t y_offset_26;
} wui_tk_be_shaped_glyph;

/* Backing storage mode for a reference-counted font data blob. */
typedef enum wui_tk_font_blob_kind {
    WUI_TK_FONT_BLOB_BORROWED = 0,
    WUI_TK_FONT_BLOB_HEAP = 1,
    WUI_TK_FONT_BLOB_MMAP = 2
} wui_tk_font_blob_kind;

/* Reference-counted font byte buffer deduplicated by file identity or borrowed address. */
typedef struct wui_tk_font_blob {
    wui_tk_font_blob_kind kind;
    const uint8_t *bytes;
    size_t len;
    uint32_t refcount;
    bool has_file_id;
    char *path;
#ifdef _WIN32
    uint32_t vol_serial;
    uint32_t file_index_hi;
    uint32_t file_index_lo;
    uint64_t write_time;
#else
    struct wui_tk_font_mapping *mapping;
#endif
    struct wui_tk_font_blob *next;
} wui_tk_font_blob;

/* Opens a UTF-8 path, reading nonregular files only if allow_stream is true.
 * Returns WUI_TK_ERR_IO for unusable files and WUI_TK_ERR_OUT_OF_MEMORY on allocation
 * failure. The caller owns *out on success. On failure *out is NULL. */
wui_tk_status wui_tk_font_blob_open_file(const char *path, bool allow_stream, wui_tk_font_blob **out);
/* Releases the sole remaining reference to a private font blob. */
void wui_tk_font_blob_free_storage(wui_tk_font_blob *blob);

/* Reference-counted backend face handle and cached table metrics shared across roles. */
typedef struct wui_tk_font_shared_face {
    wui_tk_font_blob *blob;
    uint32_t face_index;
    void *be_face;
    int32_t units_per_em;
    int32_t hhea_ascender;
    int32_t hhea_descender;
    uint32_t weight;
    float cap_height_units;
    uint64_t family_hash;
    bool is_italic;
    bool has_color;
    uint32_t refcount;
    struct wui_tk_font_shared_face *next;
} wui_tk_font_shared_face;

/* Registered font source slot inside wui_tk_font_system (slot 0 is reserved for font5x7).
 * A dead slot (live == false) is reused by the next registration. A dynamic source serves the
 * family chains in dyn_refs and never joins a role chain. */
typedef struct wui_tk_font_source {
    uint32_t slot_index;
    uint32_t generation;
    uint32_t role;
    uint32_t flags;
    float base_size_px;
    wui_tk_vec2f glyph_offset;
    wui_tk_codepoint_range *exclude_ranges;
    uint32_t exclude_range_count;
    wui_tk_font_blob *blob;
    wui_tk_font_shared_face *shared_face;
    const uint8_t *bytes;
    size_t bytes_len;
    uint32_t face_index;
    void *be_face;
    int32_t units_per_em;
    int32_t hhea_ascender;
    int32_t hhea_descender;
    uint32_t weight;
    float cap_height_units;
    uint64_t family_hash;
    uint32_t dyn_refs;
    bool is_italic;
    bool has_color; /* The face has color glyphs. */
    bool is_sfnt;   /* The face is OpenType or TrueType, the formats that HarfBuzz shapes. */
    bool is_system_fallback;
    bool is_dynamic;
    bool live;
} wui_tk_font_source;

/* Open-addressed baked glyph entry inside a size bucket. */
typedef struct wui_tk_baked_glyph {
    uint64_t hash;
    uint32_t source_idx;
    uint32_t style_bits;
    wui_tk_shaped_glyph shaped;
    bool occupied;
} wui_tk_baked_glyph;

/* Per-role, per-quantized-size, per-device-pixel-ratio cached metrics and baked glyph table. */
typedef struct wui_tk_size_bucket {
    int32_t size_key;
    /* Device pixel ratio, clamped to [0.5, 8], that the metrics snap to and the glyphs
     * rasterize at. Only a bucket at the ratio of the font system bakes glyphs. */
    float dpr;
    float scaled_size_px;
    float primary_baseline;
    float cap_top_offset;
    float cap_bottom_offset;
    float cap_center;
    float space_advance_px;
    uint32_t space_source_idx;
    uint32_t space_glyph_index;
    wui_tk_font_face space_face;
    wui_tk_font_metrics metrics;
    bool cap_metrics_ready;
    bool space_advance_ready;
    wui_tk_baked_glyph *glyphs;
    uint32_t glyph_cap;
    uint32_t glyph_count;
} wui_tk_size_bucket;

/* Per-role chain of primary, merged, and system fallback sources plus size buckets. */
typedef struct wui_tk_role_chain {
    uint32_t *source_indices;
    uint32_t source_count;
    uint32_t source_cap;
    uint32_t *sys_indices;
    uint32_t sys_count;
    uint32_t sys_cap;
    bool system_fallback_enabled;
    uint32_t system_fallback_weight;
    wui_tk_size_bucket *buckets;
    uint32_t bucket_count;
    uint32_t bucket_cap;
} wui_tk_role_chain;

/* Family chain resolved from a CSS family list, weight, and slant. chain.source_indices lists
 * the dynamic sources of the resolved families in list order; code points that none of them
 * covers resolve through the chain of fallback_role. The chain owns its size buckets. */
typedef struct wui_tk_font_dyn_chain {
    wui_tk_role_chain chain;
    uint64_t key_hash;
    uint64_t last_use;
    uint32_t key_len;
    uint32_t fallback_role;
    uint32_t weight;
    bool italic;
    bool live;
    char key[WUI_TK_FONT_FAMILY_KEY_MAX];
} wui_tk_font_dyn_chain;

/* Advance and glyph count accumulated for one code point by the caret helpers. */
typedef struct wui_tk_font_caret_tmp {
    float advance;
    uint32_t glyphs;
    bool grapheme_start;
} wui_tk_font_caret_tmp;

/* Lock-free atomic slot payload for monospace grid caching. */
typedef struct wui_tk_grid_entry {
    uint64_t key;
    uint32_t role;
    int32_t size_key;
    uint32_t cp;
    uint32_t style_flags;
    uint8_t phase;
    wui_tk_shaped_glyph glyph;
    struct wui_tk_grid_entry *next_deferred;
} wui_tk_grid_entry;

/* Atomic grid slot wrapper for portable C17 dynamic allocation across GCC, Clang, and MSVC. */
typedef struct wui_tk_grid_slot {
    _Atomic(wui_tk_grid_entry *) entry;
} wui_tk_grid_slot;

/* Scratch entry for one shaped glyph inside a word during proportional layout. */
typedef struct wui_tk_word_glyph_tmp {
    uint32_t source_idx;
    uint32_t glyph_index;
    uint32_t codepoint;
    uint32_t byte_offset;
    uint32_t cluster;
    float advance_x;
    float x_offset;
    float y_offset;
    bool center_on_line;
} wui_tk_word_glyph_tmp;

/* One 16-byte set-associative descriptor inside wui_tk_word_shape_cache. */
typedef struct wui_tk_word_cache_slot {
    uint64_t hash;
    uint16_t key_off;
    uint16_t glyph_off;
    uint8_t role;
    uint8_t key_len;
    uint8_t glyph_count;
    uint8_t cp_count;
} wui_tk_word_cache_slot;

WUI_TK_STATIC_ASSERT(sizeof(wui_tk_word_cache_slot) == 16,
                     "wui_tk_word_cache_slot must be 16 bytes");

/* Compact 10-byte reference-size shaped glyph payload stored in the word cache pool.
 * rel_and_flags packs the relative codepoint index in bits 0..6 and center_on_line in bit 7. */
typedef struct wui_tk_word_cache_glyph {
    uint16_t glyph_index;
    uint8_t source_idx;
    uint8_t rel_and_flags;
    int16_t x_advance_26;
    int16_t x_offset_26;
    int16_t y_offset_26;
} wui_tk_word_cache_glyph;

WUI_TK_STATIC_ASSERT(sizeof(wui_tk_word_cache_glyph) == 10,
                     "wui_tk_word_cache_glyph must be 10 bytes");

/* Single-allocation lazily allocated proportional word shaping cache. */
typedef struct wui_tk_word_shape_cache {
    uint64_t shape_epoch;
    uint32_t key_used;
    uint32_t glyph_used;
    uint32_t hit_count;
    wui_tk_word_cache_slot slots[WUI_TK_WORD_CACHE_SLOTS];
    uint16_t seen_tag[WUI_TK_WORD_CACHE_SEEN_SLOTS];
    uint8_t lru_bits[WUI_TK_WORD_CACHE_SETS];
    uint8_t key_pool[WUI_TK_WORD_CACHE_KEY_POOL];
    wui_tk_word_cache_glyph glyph_pool[WUI_TK_WORD_CACHE_GLYPH_POOL];
} wui_tk_word_shape_cache;

struct wui_tk_run_shape_cache;
struct wui_tk_measure_cache;

/* Fast lookup entry mapping a raw CSS family list + weight/slant to its live dyn chain. */
typedef struct wui_tk_font_family_fast {
    uint32_t chain;
    uint32_t weight;
    uint32_t fallback_role;
    uint16_t raw_len;
    bool italic;
    bool valid;
    char raw[WUI_TK_FONT_FAMILY_KEY_MAX];
} wui_tk_font_family_fast;

/* Shelf-packed R8 + lazy RGBA8 glyph atlas backing storage. */
typedef struct wui_tk_atlas_storage {
    uint8_t *r8_pixels;
    uint8_t *rgba8_pixels;
    uint32_t width;
    uint32_t height;
    uint32_t initial_size;
    uint32_t max_size;
    uint32_t shelf_x;
    uint32_t shelf_y;
    uint32_t shelf_height;
    uint64_t upload_serial;
    uint64_t dirty_base_serial;
    wui_tk_rect2i dirty_rect;
    uint32_t dirty_flags;
    uint64_t rgba8_upload_serial;
    uint64_t rgba8_dirty_base_serial;
    wui_tk_rect2i rgba8_dirty_rect;
    uint32_t rgba8_dirty_flags;
    bool enable_rgba8;
    /* A glyph that fits the maximum atlas size found no space, so the atlas holds no bitmap
     * for it; wui_tk_font_reclaim_atlas_locked() empties the atlas and clears the flag. The
     * fields below hold the full-atlas policy of wui_tk_font_atlas_begin_frame() and
     * wui_tk_font_shape_text_run_px() (docs/font-api.md, "Full glyph atlas"); a frame starts
     * at each wui_tk_font_atlas_begin_frame() call. */
    bool overflowed;
    /* The atlas was reclaimed during the current frame. */
    bool frame_reclaimed;
    /* A glyph found no space after the reclaim of the current frame, so the glyphs that the
     * frame draws exceed an empty atlas. */
    bool frame_saturated;
    /* wui_tk_font_atlas_begin_frame() keeps the full atlas because the glyphs of the frames
     * since saturation exceed an empty atlas and each frame drops only glyphs that found no
     * space before. */
    bool saturated;
    /* During the current frame, a glyph whose key was not in drop_keys found no space, such
     * as a glyph of new text. */
    bool frame_new_drop;
    /* Number and order-independent sum of keys of the glyphs that found no space since the
     * current frame started or the atlas was last reclaimed. */
    uint32_t frame_drop_count;
    uint64_t frame_drop_sum;
    /* frame_drop_count and frame_drop_sum of the previous frame while saturated. */
    uint32_t saturated_drop_count;
    uint64_t saturated_drop_sum;
    /* Open-addressed set of the nonzero keys of the glyphs that found no space since the atlas
     * was last emptied; 0 marks a free slot. A frame that drops only keys of this set, such
     * as a partial repaint of saturated content, does not end saturation. Keys that arrive
     * when the set is full stay out of it and count as new each time they drop. */
    uint64_t drop_keys[WUI_TK_ATLAS_DROP_KEY_SLOTS];
    uint32_t drop_key_count;
} wui_tk_atlas_storage;

/* Platform font backend vtable. */
typedef struct wui_tk_font_backend {
    const char *name;
    bool (*init)(wui_tk_font_system *sys);
    void (*destroy)(wui_tk_font_system *sys);
    /* Opens a face of the font in bytes, which outlive the face. path is the file that bytes
     * come from, or NULL. */
    void *(*open_memory_face)(wui_tk_font_system *sys, const uint8_t *bytes, size_t len,
                              const char *path, uint32_t face_index, wui_tk_font_source *out_meta);
    void (*close_face)(wui_tk_font_system *sys, void *be_face);
    uint32_t (*nominal_glyph)(void *be_face, uint32_t cp);
    bool (*shape_run)(wui_tk_font_system *sys, void *be_face, const uint32_t *cps,
                      uint32_t count, uint32_t style_flags, bool grid_mode,
                      wui_tk_be_shaped_glyph *out_glyphs, uint32_t out_cap,
                      uint32_t *out_count);
    /* Rasterizes glyph_index at scale_x and scale_y, which already include dpr. dpr is the
     * device pixel ratio of the size bucket that requests the bitmap, which can differ from
     * sys->dpr when a measurement calibrates the bucket; a backend that chooses its
     * antialiasing by ratio reads dpr instead of sys->dpr. */
    bool (*rasterize_glyph)(wui_tk_font_system *sys, void *be_face, uint32_t glyph_index,
                            float scale_x, float scale_y, float dpr, uint8_t phase,
                            uint32_t style_flags, wui_tk_raster_bitmap *out_bm);
    bool (*find_system_font)(wui_tk_font_system *sys, uint32_t cp, uint32_t weight,
                             bool italic, char *out_path, size_t out_path_cap,
                             uint32_t *out_face_index);
    uint32_t (*detect_aa_mode)(wui_tk_font_system *sys);
    bool (*warmup_system_fonts)(wui_tk_font_system *sys);
    /* Resolves an installed face of the CSS family name (original letter case; generic
     * families included) at a CSS weight and slant to a file path and face index. Returns
     * false when the platform has no face of that family. NULL disables family lookup. */
    bool (*find_family_font)(wui_tk_font_system *sys, const char *family, uint32_t weight,
                             bool italic, char *out_path, size_t out_path_cap,
                             uint32_t *out_face_index);
    /* Optional paired hooks bracketing multi-family chain resolution so the backend can
     * reuse its platform resolver across entries and release it on lookup_end(). */
    void (*lookup_begin)(wui_tk_font_system *sys);
    void (*lookup_end)(wui_tk_font_system *sys);
} wui_tk_font_backend;

/* Concrete font system structure backing opaque wui_tk_font_system handle. */
struct wui_tk_font_system {
    wui_tk_font_mutex mutex;
    wui_tk_font_session *session;
    const wui_tk_font_backend *backend;
    void *backend_state;

    float dpr;
    uint32_t sys_flags;
    uint32_t hint_style;
    uint32_t aa_mode;
    uint64_t epoch;
    uint64_t shape_epoch;
    /* Counts the changes that can change text measurement at a fixed device pixel ratio.
     * Measurement at a ratio reads size buckets of that ratio, whose metrics do not depend on
     * dpr, so ratio switches, atlas growth, and atlas reclaims, which epoch counts, leave
     * measurements unchanged. Retained surfaces that share a session across ratios therefore
     * do not measure their text again on every switch. */
    uint64_t layout_epoch;
    _Atomic uint64_t fallback_epoch;
    bool has_missing_glyphs;
    struct wui_tk_word_shape_cache *word_cache;
    struct wui_tk_run_shape_cache *run_cache;
    struct wui_tk_measure_cache *measure_cache;
    wui_tk_font_family_fast family_fast[WUI_TK_FONT_FAMILY_FAST_SLOTS];
    uint32_t family_fast_next;
    uint32_t family_fast_mru;

    wui_tk_font_scan_wake_fn scan_wake_fn;
    void *scan_wake_user;
    _Atomic bool scan_started;
    _Atomic bool scan_ready;
    bool scan_applied;
    _Atomic bool scan_cancel;
#ifdef _WIN32
    HANDLE scan_thread;
#else
    pthread_t scan_thread;
    bool scan_thread_created;
#endif

    wui_tk_font_blob *blobs_head;
    wui_tk_font_shared_face *shared_faces_head;

    wui_tk_font_source *sources;
    uint32_t source_count;
    uint32_t source_cap;
    uint32_t next_generation;

    wui_tk_role_chain roles[WUI_TK_FONT_ROLE_COUNT];
    /* Lazily allocated array of WUI_TK_FONT_DYN_CHAIN_MAX family chains, evicted in least
     * recently used order; chain ID WUI_TK_FONT_ROLE_COUNT + i names dyn_chains[i]. */
    wui_tk_font_dyn_chain *dyn_chains;
    uint64_t dyn_clock;
    /* System fallback lookups that found no face, keyed by code point, weight, and slant, so
     * text with an uncovered code point does not repeat the platform lookup on every layout.
     * A zero key marks an empty slot. Registration, clearing, the family chain reset, and the
     * missing-glyph discard that precedes a fallback epoch increment empty the cache. */
    uint64_t fallback_misses[WUI_TK_FONT_FALLBACK_MISS_SLOTS];
    uint32_t fallback_miss_count;
    wui_tk_atlas_storage atlas;
    wui_tk_raster_bitmap scratch_bm;

    _Atomic(wui_tk_grid_slot *) grid_slots;
    _Atomic bool parallel_mode;
    wui_tk_grid_entry *deferred_head;

    /* Scratch arrays reused under sys->mutex to avoid per-call heap churn. */
    wui_tk_be_shaped_glyph *scratch_shaped;
    uint32_t scratch_shaped_cap;
    uint32_t *scratch_cps;
    uint32_t scratch_cps_cap;
    uint32_t *scratch_bytes;
    uint32_t scratch_bytes_cap;
    uint32_t *scratch_faces;
    uint32_t scratch_faces_cap;
    wui_tk_word_glyph_tmp *scratch_word;
    uint32_t scratch_word_cap;
    wui_tk_shaped_glyph *scratch_glyphs;
    uint32_t scratch_glyphs_cap;
    wui_tk_font_caret_tmp *scratch_caret;
    uint32_t scratch_caret_cap;
    /* Glyphs of the last wui_tk_font_shape_text_run_px() call, borrowed by its caller. */
    wui_tk_font_run_glyph *scratch_run;
    uint32_t scratch_run_cap;
    /* Uncached entry that wui_tk_font_bake_glyph_locked() returns for a glyph that found no
     * space in the full atlas, so the glyph bakes again after the atlas is reclaimed. */
    wui_tk_baked_glyph scratch_baked;
    /* Number of atlas reclaims since creation. */
    uint32_t atlas_reclaim_count;
};

/* Atlas storage helpers (src/font/atlas.c). */
bool wui_tk_atlas_init(wui_tk_atlas_storage *atlas, uint32_t initial_size, uint32_t max_size, bool enable_rgba8);
void wui_tk_atlas_destroy(wui_tk_atlas_storage *atlas);
bool wui_tk_atlas_reset(wui_tk_atlas_storage *atlas);
/* Returns true when an atlas at its maximum size can hold a bitmap of this size with padding. */
bool wui_tk_atlas_can_hold(const wui_tk_atlas_storage *atlas, uint32_t width, uint32_t height);
bool wui_tk_atlas_pack(wui_tk_font_system *sys, const wui_tk_raster_bitmap *bm,
                       int16_t *out_x, int16_t *out_y);
void wui_tk_atlas_fill_uv(const wui_tk_atlas_storage *atlas, int16_t x, int16_t y,
                          uint16_t w, uint16_t h, wui_tk_shaped_glyph *out_glyph);
wui_tk_rect2f wui_tk_atlas_measure_local_ink(const wui_tk_raster_bitmap *bm,
                                             float logical_w, float logical_h);

/* Raster bitmap scratch helpers (src/font/atlas.c). */
bool wui_tk_raster_bitmap_alloc(wui_tk_raster_bitmap *bm, uint32_t width, uint32_t height, bool color);
void wui_tk_raster_bitmap_destroy(wui_tk_raster_bitmap *bm);

/* Empties the glyph atlas and every baked glyph and grid cache entry that references it,
 * keeping size bucket metrics and glyph table capacity, clears atlas.overflowed and the
 * atlas's saturation state, marks the current frame reclaimed, and increments the epoch.
 * Caller holds sys->mutex and holds no bucket or glyph pointer across the call
 * (src/font/font.c). */
void wui_tk_font_reclaim_atlas_locked(wui_tk_font_system *sys);

/* Grid cache helpers (src/font/grid_cache.c). */
void wui_tk_grid_cache_clear(wui_tk_font_system *sys);
void wui_tk_grid_cache_refresh_uvs(wui_tk_font_system *sys);

/* Font5x7 fallback rasterizer & metrics (src/font/font.c). */
void wui_tk_font5x7_metrics(float size_px, float dpr, wui_tk_font_metrics *out_metrics);
bool wui_tk_font5x7_rasterize(uint32_t cp, float size_px, float dpr, uint8_t phase,
                              wui_tk_raster_bitmap *out_bm, float *out_advance_x,
                              float *out_offset_y);

/* Shared internal bucket & glyph lookup helpers (src/font/font.c). The role parameters accept
 * any chain ID: a role below WUI_TK_FONT_ROLE_COUNT or a live family chain above it.
 * wui_tk_font_ensure_bucket_locked() returns the bucket of role at size_px and the device
 * pixel ratio dpr (clamped to [0.5, 8]), computing its metrics at dpr on first use, so the
 * metrics do not depend on sys->dpr. wui_tk_font_bake_glyph_locked() requires a bucket at
 * sys->dpr, because the atlas holds bitmaps of that ratio only. */
wui_tk_size_bucket *wui_tk_font_ensure_bucket_locked(wui_tk_font_system *sys, uint32_t role,
                                                     float size_px, float dpr);
const wui_tk_baked_glyph *wui_tk_font_bake_glyph_locked(
    wui_tk_font_system *sys, uint32_t role, wui_tk_size_bucket *bucket,
    uint32_t source_idx, uint32_t glyph_index, uint32_t codepoint,
    uint32_t style_bits, uint8_t phase, bool center_on_line);
uint32_t wui_tk_font_resolve_source_locked(wui_tk_font_system *sys, uint32_t role,
                                           uint32_t cp, uint32_t style_flags);
float wui_tk_font_unit_scale(const wui_tk_font_system *sys, uint32_t role,
                             const wui_tk_font_source *src, float scaled_size_px);

/* CSS generic font family keyword that a platform family lookup maps to an installed family. */
typedef enum wui_tk_font_generic {
    WUI_TK_FONT_GENERIC_NONE = 0,
    WUI_TK_FONT_GENERIC_SERIF,
    WUI_TK_FONT_GENERIC_SANS_SERIF,
    WUI_TK_FONT_GENERIC_MONOSPACE,
    WUI_TK_FONT_GENERIC_CURSIVE,
    WUI_TK_FONT_GENERIC_FANTASY,
    WUI_TK_FONT_GENERIC_SYSTEM_UI,
    WUI_TK_FONT_GENERIC_EMOJI,
    WUI_TK_FONT_GENERIC_MATH
} wui_tk_font_generic;

/* Returns the generic family that the ASCII case-insensitive keyword family names
 * (system-ui, ui-sans-serif, and ui-rounded select WUI_TK_FONT_GENERIC_SYSTEM_UI), or
 * WUI_TK_FONT_GENERIC_NONE for a named family. */
wui_tk_font_generic wui_tk_font_css_generic(const char *family);

/* Returns the 64-bit hash of a family name after trimming, collapsing whitespace runs to
 * one space, and lowercasing ASCII letters, so names that differ in those respects hash
 * equally. Returns 0 for an empty name. */
uint64_t wui_tk_font_family_hash(const char *name, size_t len);

/* Platform backends. */
const wui_tk_font_backend *wui_tk_font_freetype_backend(void);
#ifdef __APPLE__
const wui_tk_font_backend *wui_tk_font_coretext_backend(void);
#endif

#endif /* WUI_TK_FONT_INTERNAL_H */
