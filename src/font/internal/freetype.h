/* Internal declarations for the FreeType cell-font backend. */

#ifndef WUI_TK_FONT_INTERNAL_FREETYPE_H
#define WUI_TK_FONT_INTERNAL_FREETYPE_H

#include "base/spi/compiler.h"
#include "font/internal/cell_font.h"
#include "font/internal/fc_dl.h"
#include "font/internal/mutex.h"
#include "font/internal/session.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_GLYPH_H
#include <hb.h>

#include <string.h>

#ifndef WUI_TK_MAX_FACES
#  define WUI_TK_MAX_FACES 256
#endif
#define WUI_TK_UNICODE_LIMIT 0x110000u
#define WUI_TK_FT_FALLBACK_PAGES (WUI_TK_UNICODE_LIMIT >> 8)
#define WUI_TK_FT_TLS_SLOTS 4

struct wui_tk_ft_font_blob;

typedef struct wui_tk_ft_face_slot {
    FT_Face styles[WUI_TK_FONT_VARIANT_COUNT];
    hb_font_t *hb[WUI_TK_FONT_VARIANT_COUNT];
    struct wui_tk_ft_font_blob *blobs[WUI_TK_FONT_VARIANT_COUNT];
    char *path;
    uint64_t last_used;
    /* Pixel size of the faces of this slot. Zero means not sized yet. */
    int applied_px;
    int index;
    unsigned slot_reuse;
    uint8_t styles_checked;
    bool is_emoji;
    bool deferred;
} wui_tk_ft_face_slot;

_Static_assert(sizeof(wui_tk_ft_face_slot) <= 128,
               "wui_tk_ft_face_slot should fit in two 64-byte cache lines");

#define WUI_TK_FT_ASCII_GID_ENTRIES 8u

typedef struct wui_tk_ft_ascii_gid_entry {
    FT_Face face;
    int slot;
    unsigned slot_reuse;
    uint32_t gid[128];
} wui_tk_ft_ascii_gid_entry;

enum wui_tk_ft_cfg_style_state {
    WUI_TK_CFG_STYLE_UNPROBED = 0,
    WUI_TK_CFG_STYLE_FOUND = 1,
    WUI_TK_CFG_STYLE_NONE = 2
};

struct wui_tk_ft_cfg_style_spec {
    char *path;
    int index;
    uint8_t state;
};

struct wui_tk_ft_cfg_face_spec {
    char *path;
    int index;
    bool is_emoji;
    bool deferred;
    struct wui_tk_ft_cfg_style_spec styles[WUI_TK_FONT_VARIANT_COUNT];
};

struct wui_tk_ft_fallback_leaf {
    uint64_t words[4];
};

struct wui_tk_ft_fallback_page_leaf {
    uint16_t page;
    uint16_t leaf;
};

struct wui_tk_ft_fallback_candidate {
    const struct wui_tk_ft_fallback_page_leaf *leaves;
    const char *path;
    const unsigned char *mem;
    size_t mem_len;
    int index;
    uint16_t n_leaves;
    bool color : 1;
    bool is_emoji : 1;
};

/* Per-session FreeType cell-font state, lazily heap-allocated on session->ft. */
struct wui_tk_ft_session {
    /* Configured face snapshot shared across worker threads. */
    wui_tk_font_mutex cfg_style_mu;
    wui_tk_font_mutex style_probe_mu;
    struct wui_tk_ft_cfg_face_spec cfg_specs[WUI_TK_MAX_FACES];
    _Atomic int configured_faces;
    _Atomic unsigned sync_epoch;

    /* Per-session Fontconfig state. */
    wui_tk_font_mutex fc_mu;
#ifdef WUI_TK_HAVE_FC_DLOPEN
    FcConfig *fc_cfg;
#endif
    int fc_pins;
    _Atomic bool fc_ready;
    char **app_font_files;
    size_t app_font_count;
    size_t app_font_cap;
    char **app_font_dirs;
    size_t app_font_dir_count;
    size_t app_font_dir_cap;

    /* Active cell-font family and mode. */
    char *active_family;
    bool cell_mode;
    bool initialized;

    /* Per-session fallback coverage index. */
    wui_tk_font_mutex fallback_mu;
    _Atomic bool fallback_ready_flag;
    _Atomic uint64_t fallback_gen;
    struct wui_tk_ft_fallback_candidate *fallback_candidates;
    struct wui_tk_ft_fallback_leaf *fallback_leaves;
    struct wui_tk_ft_fallback_page_leaf *fallback_page_leaves;
    char *fallback_paths;
    int fallback_total;
    uint16_t *fallback_page_map;
    uint64_t *fallback_page_rows;
    int fallback_words;
    _Atomic(_Atomic uint64_t *) cp_pages[WUI_TK_FT_FALLBACK_PAGES];
};

struct wui_tk_ft_raster_entry {
    FT_BitmapGlyph glyph;
    int advance_px;
    unsigned slot_reuse;
    uint32_t gid;
    unsigned fit_pass;
    uint16_t slot;
    uint16_t px;
    uint8_t style;
    uint8_t hinting;
    uint8_t phase;
    bool valid;
};

_Static_assert(sizeof(struct wui_tk_ft_raster_entry) == 32, "raster_entry grew");
_Static_assert(WUI_TK_MAX_FACES <= UINT16_MAX + 1, "face slots fit in 16 bits");

typedef struct wui_tk_ft_last_scan {
    const uint32_t *cps;
    uint64_t cfg_and;
    int len;
    uint16_t style;
    unsigned epoch;
} wui_tk_ft_last_scan;

/* Per-thread, per-session FreeType worker slot keyed by monotonic session_id.
 * Must NEVER hold a raw pointer to wui_tk_font_session so teardown and thread exit
 * stay free of use-after-free hazards. */
typedef struct wui_tk_ft_tls_slot {
    uint64_t session_id;
    uint64_t lru_stamp;
    FT_Library ft_lib;
    wui_tk_ft_face_slot *faces;
    int faces_cap;
    int num_faces;
    uint64_t face_stamp;
    wui_tk_ft_ascii_gid_entry ascii_gid_cache[WUI_TK_FT_ASCII_GID_ENTRIES];
    unsigned synced_epoch;
    wui_tk_ft_last_scan last_scan;
    uint64_t *run_set;
    int run_set_words;
    int *cand_slots;
    int cand_slots_cap;
    uint64_t cand_slots_gen;
    unsigned cover_version;
    uint64_t cfg_usable_bits;
    hb_buffer_t *shape_buffer;
    struct wui_tk_ft_raster_entry *raster_cache;
    unsigned raster_cap;
    unsigned raster_count;
    unsigned fit_pass;
} wui_tk_ft_tls_slot;

extern _Thread_local bool wui_tk_ft_cell_aligned;

/* Lazy per-session FreeType backend state accessors. */
struct wui_tk_ft_session *wui_tk_ft_session_get(const wui_tk_font_session *session);
struct wui_tk_ft_session *wui_tk_ft_session_ensure(wui_tk_font_session *session);
void wui_tk_ft_session_free(wui_tk_font_session *session);

/* Per-thread 4-slot FreeType TLS table management. */
wui_tk_ft_tls_slot *wui_tk_ft_tls_find(uint64_t session_id);
wui_tk_ft_tls_slot *wui_tk_ft_tls_get(uint64_t session_id);
void wui_tk_ft_tls_evict(uint64_t session_id);
void wui_tk_ft_tls_detach_all(void);

void wui_tk_ft_ascii_gid_fill(wui_tk_ft_ascii_gid_entry *e, int slot,
                              unsigned slot_reuse, FT_Face ft);

static inline const uint32_t *wui_tk_ft_ascii_gids(wui_tk_ft_tls_slot *ts, int slot,
                                                   wui_tk_font_variant variant,
                                                   FT_Face ft) {
    unsigned idx = (((unsigned)slot << 2) | (unsigned)variant) &
                   (WUI_TK_FT_ASCII_GID_ENTRIES - 1u);
    wui_tk_ft_ascii_gid_entry *e = &ts->ascii_gid_cache[idx];
    unsigned reuse = ts->faces[slot].slot_reuse;
    if (WUI_TK_EXPECT(e->face != ft || e->slot != slot ||
                         e->slot_reuse != reuse, 0)) {
        wui_tk_ft_ascii_gid_fill(e, slot, reuse, ft);
    }
    return e->gid;
}

static inline int wui_tk_ft_configured_faces_count(const struct wui_tk_ft_session *ft) {
    return ft ? atomic_load_explicit(&ft->configured_faces, memory_order_acquire) : 0;
}

extern const char wui_tk_embedded_cards_path[];

int wui_tk_ft_face_px(const wui_tk_ft_tls_slot *ts);
bool wui_tk_ft_cell_mode(const struct wui_tk_ft_session *ft);
void wui_tk_ft_ensure_primary_face(wui_tk_ft_tls_slot *ts, int i);
void wui_tk_ft_ensure_styled_face(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                                  wui_tk_ft_tls_slot *ts, int i, wui_tk_font_variant variant);
hb_font_t *wui_tk_ft_face_hb_font(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                                  wui_tk_ft_tls_slot *ts, int i, wui_tk_font_variant variant);
int wui_tk_ft_load_face(const struct wui_tk_ft_session *ft, wui_tk_ft_tls_slot *ts,
                        const char *path, int index, bool is_emoji);
int wui_tk_ft_load_embedded_face(const struct wui_tk_ft_session *ft, wui_tk_ft_tls_slot *ts,
                                 const unsigned char *data, size_t len, bool is_emoji);
void wui_tk_ft_load_named_face(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                               wui_tk_ft_tls_slot *ts, const char *name);
void wui_tk_ft_defer_named_face(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                                wui_tk_ft_tls_slot *ts, const char *name);
bool wui_tk_ft_size_face(FT_Face face, int px);
void wui_tk_ft_size_faces(wui_tk_ft_tls_slot *ts, int px);
wui_tk_cell_metrics wui_tk_ft_measure_cell(const wui_tk_font_session *session, FT_Face face,
                                           int px, bool monospace);
void wui_tk_ft_face_snapshot_configured(struct wui_tk_ft_session *ft,
                                        const wui_tk_ft_tls_slot *ts);
void wui_tk_ft_face_reload_configured(struct wui_tk_ft_session *ft, wui_tk_ft_tls_slot *ts);
void wui_tk_ft_reload_family(wui_tk_font_session *session, const char *family_list);
bool wui_tk_ft_family_ensure(wui_tk_font_session *session, const char *family_list);

int wui_tk_font_ft_load_flags(const wui_tk_font_session *session);
uint8_t wui_tk_raster_hint_key(const wui_tk_font_session *session);
void wui_tk_ft_apply_hinting(wui_tk_font_session *session);
void wui_tk_font_hinting_init_library(const wui_tk_font_session *session, FT_Library lib);
bool wui_tk_font_hinting_needs_preferences(const wui_tk_font_session *session);

bool wui_tk_ft_supported_pixel_mode(const FT_Bitmap *bitmap);
wui_tk_font_box wui_tk_ft_place_ink(int left, int above_baseline, int w, int h,
                                    int advance, int cols, int max_rows, bool color);
bool wui_tk_ft_prepare_canvas(wui_tk_glyph *g, wui_tk_font_box *ink, const wui_tk_font_box *inked);
bool wui_tk_ft_blank_overhang(const wui_tk_glyph *g, int cols, wui_tk_font_box *inked);
/* Composite bm into dst. bgr reverses the outer LCD samples before storing RGB. */
void wui_tk_ft_blit_bitmap(wui_tk_glyph *g, const FT_Bitmap *bm,
                           const wui_tk_font_box *dst, bool bgr);

static inline int wui_tk_ft_bitmap_width(const FT_Bitmap *bm) {
    return bm->pixel_mode == FT_PIXEL_MODE_LCD ? (int)bm->width / 3 : (int)bm->width;
}

static inline int wui_tk_ft_bitmap_height(const FT_Bitmap *bm) {
    return bm->pixel_mode == FT_PIXEL_MODE_LCD_V ? (int)bm->rows / 3 : (int)bm->rows;
}

extern const wui_tk_font_variant wui_tk_font_style_order[3];
wui_tk_font_variant wui_tk_ft_pick_face_style(wui_tk_font_session *session,
                                              struct wui_tk_ft_session *ft,
                                              wui_tk_ft_tls_slot *ts, int i,
                                              const uint32_t *cps, int len,
                                              wui_tk_font_variant want);

#ifdef WUI_TK_HAVE_FC_DLOPEN
static inline bool wui_tk_ft_pattern_is_emoji(FcPattern *p) {
    const wui_tk_fc_api *fc = wui_tk_fc_get();
    if (!fc || !p) {
        return false;
    }
    FcBool color = WUI_TK_FC_FALSE;
    FcChar8 *family = NULL;
    if (fc->FcPatternGetBool) {
        fc->FcPatternGetBool(p, "color", 0, &color);
    }
    if (color != WUI_TK_FC_FALSE) {
        return true;
    }
    return fc->FcPatternGetString(p, "family", 0, &family) == WUI_TK_FC_RESULT_MATCH &&
           family && strstr((const char *)family, "Emoji") != NULL;
}
FcConfig *wui_tk_ft_fc_config(const wui_tk_font_session *session);
FcPattern *wui_tk_ft_fc_font_match(FcConfig *cfg, FcPattern *pat);
FcConfig *wui_tk_ft_fc_acquire_for_session(wui_tk_font_session *session);
void wui_tk_ft_fc_release_for_session(wui_tk_font_session *session, FcConfig *cfg);
#endif

static inline int wui_tk_ft_px_round(FT_Pos v) {
    return (int)((v + 32) >> 6);
}

bool wui_tk_ft_fc_pin(wui_tk_font_session *session);
void wui_tk_ft_fc_unpin(wui_tk_font_session *session);
void wui_tk_ft_fc_fini(struct wui_tk_ft_session *ft);
void wui_tk_ft_fc_query_lock(void);
void wui_tk_ft_fc_query_unlock(void);
bool wui_tk_ft_app_font_add(wui_tk_font_session *session, const char *path);
wui_tk_status wui_tk_ft_app_dir_add(wui_tk_font_session *session, const char *path, bool *changed);
void wui_tk_ft_release_all_faces(wui_tk_ft_tls_slot *ts);
void wui_tk_ft_faces_release_table(wui_tk_ft_tls_slot *ts);
void wui_tk_ft_face_cfg_specs_destroy(struct wui_tk_ft_session *ft);

typedef struct wui_tk_font_face_query {
    uint64_t cfg_mask;
    uint32_t cp;
    int phase;
    int idx;
    unsigned cover_seen;
    bool prefer_emoji : 1;
    bool vfail : 1;
} wui_tk_font_face_query;

#define WUI_TK_FONT_FACE_QUERY(codepoint, emoji) \
    ((wui_tk_font_face_query){ .cfg_mask = UINT64_MAX, .cp = (codepoint), \
                               .prefer_emoji = (emoji) })

hb_unicode_funcs_t *wui_tk_ft_hb_ufuncs(void);
/* Opens face index of the font file at path for the thread of ts. Release the face with
 * FT_Done_Face() before its data with wui_tk_ft_blob_release(). */
bool wui_tk_ft_new_face_cached(wui_tk_ft_tls_slot *ts, const char *path, int index,
                               FT_Face *out_face, struct wui_tk_ft_font_blob **out_blob);
void wui_tk_ft_blob_release(struct wui_tk_ft_font_blob *blob);
bool wui_tk_ft_fallback_coverage_exempt(uint32_t cp);
bool wui_tk_ft_fallback_ready(const struct wui_tk_ft_session *ft);
bool wui_tk_ft_fallback_init(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                             wui_tk_ft_tls_slot *ts);
void wui_tk_ft_fallback_destroy(struct wui_tk_ft_session *ft);
void wui_tk_ft_fallback_slot_reset(wui_tk_ft_tls_slot *ts);
void wui_tk_ft_fallback_coverage_reset(struct wui_tk_ft_session *ft, wui_tk_ft_tls_slot *ts);
void wui_tk_ft_build_cfg_usable(const struct wui_tk_ft_session *ft, wui_tk_ft_tls_slot *ts);
bool wui_tk_ft_fallback_run_covered(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                                    wui_tk_ft_tls_slot *ts, const uint32_t *cps, int len);
bool wui_tk_ft_run_coverable(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                             wui_tk_ft_tls_slot *ts, const uint32_t *cps, int len);
uint64_t wui_tk_ft_scan_run(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                            wui_tk_ft_tls_slot *ts, const uint32_t *cps, int len,
                            uint16_t style, uint64_t *hash, int *dead_at);
int wui_tk_ft_next_face_covering(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                                 wui_tk_ft_tls_slot *ts, wui_tk_font_face_query *q,
                                 const uint32_t *cps, int len);
int wui_tk_ft_next_face_for_run(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                                wui_tk_ft_tls_slot *ts, wui_tk_font_face_query *q,
                                const uint32_t *cps, int len, uint16_t flags);

static inline bool wui_tk_ft_needs_coverage(int k, uint32_t cp) {
    return k == 0 || !wui_tk_ft_fallback_coverage_exempt(cp);
}

typedef struct wui_tk_ft_shaped_glyph {
    uint32_t gid;
    int32_t x_off;
    int32_t y_off;
    int32_t x_adv;
    int32_t y_adv;
    uint16_t cluster;
    uint8_t no_subpx;
} wui_tk_ft_shaped_glyph;

_Static_assert(WUI_TK_FONT_RUN_MAX <= UINT16_MAX, "cluster index truncation");

typedef struct wui_tk_ft_shaped_run {
    int slot;
    int count;
    uint8_t variant;
    bool oblique : 1;
    bool embolden : 1;
    _Alignas(16) wui_tk_ft_shaped_glyph glyphs[WUI_TK_FONT_RUN_MAX];
} wui_tk_ft_shaped_run;

wui_tk_font_shape_result wui_tk_ft_shape(wui_tk_font_session *session,
                                         struct wui_tk_ft_session *ft,
                                         wui_tk_ft_tls_slot *ts, int slot,
                                         const uint32_t *cps, int len,
                                         uint16_t flags, uint32_t script,
                                         wui_tk_ft_shaped_run *out);

bool wui_tk_ft_fit_single(const wui_tk_font_session *session, wui_tk_ft_tls_slot *ts,
                          const wui_tk_ft_shaped_run *run, uint8_t phase, wui_tk_glyph *g);
bool wui_tk_ft_fit_cells(const wui_tk_font_session *session, wui_tk_ft_tls_slot *ts,
                         const wui_tk_ft_shaped_run *run, int n_cells, wui_tk_glyph *cells);

void wui_tk_ft_raster_cache_clear(wui_tk_ft_tls_slot *ts);
void wui_tk_ft_shape_slot_reset(wui_tk_ft_tls_slot *ts);

#endif /* WUI_TK_FONT_INTERNAL_FREETYPE_H */
