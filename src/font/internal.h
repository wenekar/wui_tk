/* Internal structures, backend interface, and helpers for wui_tk font module. */

#ifndef WUI_TK_FONT_INTERNAL_H
#define WUI_TK_FONT_INTERNAL_H

#include "font/internal/cell_font.h"
#include "font/internal/font_system.h"
#include "wui_tk/icons.h"
#include "wui_tk/scene.h"

#include "base/grow.h"
#include "base/hash.h"
#include "base/unicode.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
typedef CRITICAL_SECTION wui_tk_font_mutex;
static inline void wui_tk_font_mutex_init(wui_tk_font_mutex *m) { InitializeCriticalSection(m); }
static inline void wui_tk_font_mutex_destroy(wui_tk_font_mutex *m) { DeleteCriticalSection(m); }
static inline void wui_tk_font_mutex_lock(wui_tk_font_mutex *m) { EnterCriticalSection(m); }
static inline void wui_tk_font_mutex_unlock(wui_tk_font_mutex *m) { LeaveCriticalSection(m); }
#else
#  include <pthread.h>
typedef pthread_mutex_t wui_tk_font_mutex;
static inline void wui_tk_font_mutex_init(wui_tk_font_mutex *m) { pthread_mutex_init(m, NULL); }
static inline void wui_tk_font_mutex_destroy(wui_tk_font_mutex *m) { pthread_mutex_destroy(m); }
static inline void wui_tk_font_mutex_lock(wui_tk_font_mutex *m) { pthread_mutex_lock(m); }
static inline void wui_tk_font_mutex_unlock(wui_tk_font_mutex *m) { pthread_mutex_unlock(m); }
#endif

#define WUI_TK_FONT_REF_SIZE_PX 64
#define WUI_TK_FONT_ATLAS_DEFAULT_INIT 1024u
#define WUI_TK_FONT_ATLAS_DEFAULT_MAX 4096u
#define WUI_TK_FONT_GRID_SLOTS 4096u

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

/* Registered font source slot inside wui_tk_font_system (slot 0 is reserved for font5x7). */
typedef struct wui_tk_font_source {
    uint32_t slot_index;
    uint32_t generation;
    uint32_t role;
    uint32_t flags;
    float base_size_px;
    wui_tk_vec2f glyph_offset;
    wui_tk_codepoint_range *exclude_ranges;
    uint32_t exclude_range_count;
    uint8_t *owned_bytes;
    const uint8_t *bytes;
    size_t bytes_len;
    uint32_t face_index;
    void *be_face;
    int32_t units_per_em;
    int32_t hhea_ascender;
    int32_t hhea_descender;
    uint32_t weight;
    float cap_height_units;
    bool is_italic;
    bool is_system_fallback;
    bool live;
} wui_tk_font_source;

/* Open-addressed baked glyph entry inside a size bucket. */
typedef struct wui_tk_baked_glyph {
    uint64_t hash;
    uint32_t source_idx;
    uint32_t glyph_index;
    uint32_t style_bits;
    uint32_t codepoint;
    uint8_t phase;
    bool occupied;
    wui_tk_shaped_glyph shaped;
} wui_tk_baked_glyph;

/* Per-role, per-quantized-size cached metrics and baked glyph table. */
typedef struct wui_tk_size_bucket {
    int32_t size_key;
    float scaled_size_px;
    float primary_baseline;
    float cap_top_offset;
    float cap_bottom_offset;
    float cap_center;
    wui_tk_font_metrics metrics;
    bool cap_metrics_ready;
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

/* Shelf-packed R8 + RGBA8 glyph atlas backing storage. */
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
    wui_tk_rect2i dirty_rect;
    uint32_t dirty_flags;
    bool enable_rgba8;
} wui_tk_atlas_storage;

/* Platform font backend vtable. */
typedef struct wui_tk_font_backend {
    const char *name;
    bool (*init)(wui_tk_font_system *sys);
    void (*destroy)(wui_tk_font_system *sys);
    void *(*open_memory_face)(wui_tk_font_system *sys, const uint8_t *bytes, size_t len,
                              uint32_t face_index, wui_tk_font_source *out_meta);
    void (*close_face)(wui_tk_font_system *sys, void *be_face);
    uint32_t (*nominal_glyph)(void *be_face, uint32_t cp);
    bool (*shape_run)(wui_tk_font_system *sys, void *be_face, const uint32_t *cps,
                      uint32_t count, uint32_t style_flags, bool grid_mode,
                      wui_tk_be_shaped_glyph *out_glyphs, uint32_t out_cap,
                      uint32_t *out_count);
    bool (*rasterize_glyph)(wui_tk_font_system *sys, void *be_face, uint32_t glyph_index,
                            float scale_x, float scale_y, uint8_t phase,
                            uint32_t style_flags, wui_tk_raster_bitmap *out_bm);
    bool (*find_system_font)(wui_tk_font_system *sys, uint32_t cp, uint32_t weight,
                             bool italic, uint8_t **out_bytes, size_t *out_len,
                             uint32_t *out_face_index);
    void (*free_system_font_bytes)(uint8_t *bytes);
    uint32_t (*detect_aa_mode)(wui_tk_font_system *sys);
    bool (*warmup_system_fonts)(wui_tk_font_system *sys);
} wui_tk_font_backend;

/* Concrete font system structure backing opaque wui_tk_font_system handle. */
struct wui_tk_font_system {
    wui_tk_font_mutex mutex;
    const wui_tk_font_backend *backend;
    void *backend_state;

    float dpr;
    uint32_t sys_flags;
    uint32_t hint_style;
    uint32_t aa_mode;
    uint64_t epoch;
    _Atomic uint64_t fallback_epoch;
    bool has_missing_glyphs;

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

    wui_tk_font_source *sources;
    uint32_t source_count;
    uint32_t source_cap;
    uint32_t next_generation;

    wui_tk_role_chain roles[WUI_TK_FONT_ROLE_COUNT];
    wui_tk_atlas_storage atlas;
    wui_tk_raster_bitmap scratch_bm;

    _Atomic(wui_tk_grid_entry *) grid_slots[WUI_TK_FONT_GRID_SLOTS];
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
};

/* Atlas storage helpers (src/font/atlas.c). */
bool wui_tk_atlas_init(wui_tk_atlas_storage *atlas, uint32_t initial_size, uint32_t max_size, bool enable_rgba8);
void wui_tk_atlas_destroy(wui_tk_atlas_storage *atlas);
bool wui_tk_atlas_reset(wui_tk_atlas_storage *atlas);
bool wui_tk_atlas_pack(wui_tk_font_system *sys, const wui_tk_raster_bitmap *bm,
                       int16_t *out_x, int16_t *out_y);
void wui_tk_atlas_fill_uv(const wui_tk_atlas_storage *atlas, int16_t x, int16_t y,
                          uint16_t w, uint16_t h, wui_tk_shaped_glyph *out_glyph);
wui_tk_rect2f wui_tk_atlas_measure_local_ink(const wui_tk_raster_bitmap *bm,
                                             float logical_w, float logical_h);

/* Raster bitmap scratch helpers (src/font/atlas.c). */
bool wui_tk_raster_bitmap_alloc(wui_tk_raster_bitmap *bm, uint32_t width, uint32_t height, bool color);
void wui_tk_raster_bitmap_destroy(wui_tk_raster_bitmap *bm);

/* Grid cache helpers (src/font/grid_cache.c). */
void wui_tk_grid_cache_clear(wui_tk_font_system *sys);
void wui_tk_grid_cache_refresh_uvs(wui_tk_font_system *sys);

/* Font5x7 fallback rasterizer & metrics (src/font/font.c). */
void wui_tk_font5x7_metrics(float size_px, float dpr, wui_tk_font_metrics *out_metrics);
bool wui_tk_font5x7_rasterize(uint32_t cp, float size_px, float dpr, uint8_t phase,
                              wui_tk_raster_bitmap *out_bm, float *out_advance_x,
                              float *out_offset_y);

/* Shared internal bucket & glyph lookup helpers (src/font/font.c). */
wui_tk_size_bucket *wui_tk_font_ensure_bucket_locked(wui_tk_font_system *sys, uint32_t role, float size_px);
const wui_tk_baked_glyph *wui_tk_font_bake_glyph_locked(
    wui_tk_font_system *sys, uint32_t role, wui_tk_size_bucket *bucket,
    uint32_t source_idx, uint32_t glyph_index, uint32_t codepoint,
    uint32_t style_bits, uint8_t phase, bool center_on_line);
uint32_t wui_tk_font_resolve_source_locked(wui_tk_font_system *sys, uint32_t role,
                                           uint32_t cp, uint32_t style_flags);
float wui_tk_font_unit_scale(const wui_tk_font_system *sys, uint32_t role,
                             const wui_tk_font_source *src, float scaled_size_px);

/* Platform backends. */
const wui_tk_font_backend *wui_tk_font_freetype_backend(void);
const wui_tk_font_backend *wui_tk_font_dwrite_backend(void);
#ifdef __APPLE__
const wui_tk_font_backend *wui_tk_font_coretext_backend(void);
#endif

#endif /* WUI_TK_FONT_INTERNAL_H */
