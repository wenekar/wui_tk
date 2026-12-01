/* Internal declarations for the FreeType cell-font backend. */

#ifndef WUI_TK_FONT_INTERNAL_FREETYPE_H
#define WUI_TK_FONT_INTERNAL_FREETYPE_H

#include "font/internal/cell_font.h"
#include "font/internal/fc_dl.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_GLYPH_H
#include <hb.h>

#include <string.h>

#ifndef WUI_TK_MAX_FACES
#  define WUI_TK_MAX_FACES 256
#endif
#define WUI_TK_UNICODE_LIMIT 0x110000u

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

extern _Thread_local FT_Library wui_tk_ft_lib;
extern _Thread_local wui_tk_ft_face_slot *wui_tk_ft_faces;
extern _Thread_local int wui_tk_ft_num_faces;
extern _Atomic int wui_tk_ft_configured_faces;
extern _Thread_local uint64_t wui_tk_ft_face_stamp;
extern _Atomic unsigned wui_tk_ft_sync_epoch;
extern _Atomic bool wui_tk_ft_fc_ready;
extern _Thread_local bool wui_tk_ft_cell_aligned;

#define WUI_TK_FT_ASCII_GID_ENTRIES 8u

typedef struct wui_tk_ft_ascii_gid_entry {
    FT_Face face;
    int slot;
    unsigned slot_reuse;
    uint32_t gid[128];
} wui_tk_ft_ascii_gid_entry;

extern _Thread_local wui_tk_ft_ascii_gid_entry
    wui_tk_ft_ascii_gid_cache[WUI_TK_FT_ASCII_GID_ENTRIES];

void wui_tk_ft_ascii_gid_fill(wui_tk_ft_ascii_gid_entry *e, int slot,
                              unsigned slot_reuse, FT_Face ft);

static inline const uint32_t *wui_tk_ft_ascii_gids(int slot, wui_tk_font_variant variant,
                                                   FT_Face ft) {
    unsigned idx = (((unsigned)slot << 2) | (unsigned)variant) &
                   (WUI_TK_FT_ASCII_GID_ENTRIES - 1u);
    wui_tk_ft_ascii_gid_entry *e = &wui_tk_ft_ascii_gid_cache[idx];
    unsigned reuse = wui_tk_ft_faces[slot].slot_reuse;
    if (__builtin_expect(e->face != ft || e->slot != slot ||
                         e->slot_reuse != reuse, 0)) {
        wui_tk_ft_ascii_gid_fill(e, slot, reuse, ft);
    }
    return e->gid;
}

static inline int wui_tk_ft_configured_faces_count(void) {
    return atomic_load_explicit(&wui_tk_ft_configured_faces, memory_order_acquire);
}

extern const char wui_tk_embedded_cards_path[];

int wui_tk_ft_face_px(void);
bool wui_tk_ft_cell_mode(void);
void wui_tk_ft_ensure_primary_face(int i);
void wui_tk_ft_ensure_styled_face(int i, wui_tk_font_variant variant);
hb_font_t *wui_tk_ft_face_hb_font(int i, wui_tk_font_variant variant);
int wui_tk_ft_load_face(const char *path, int index, bool is_emoji);
int wui_tk_ft_load_embedded_face(const unsigned char *data, size_t len, bool is_emoji);
void wui_tk_ft_load_named_face(const char *name);
void wui_tk_ft_defer_named_face(const char *name);
bool wui_tk_ft_size_face(FT_Face face, int px);
void wui_tk_ft_size_faces(int px);
wui_tk_cell_metrics wui_tk_ft_measure_cell(FT_Face face, int px, bool monospace);
void wui_tk_ft_face_snapshot_configured(void);
void wui_tk_ft_face_reload_configured(void);
void wui_tk_ft_reload_family(const char *family_list);
bool wui_tk_ft_family_ensure(const char *family_list);

int wui_tk_font_ft_load_flags(void);
FT_Render_Mode wui_tk_font_ft_render_mode(void);
uint8_t wui_tk_raster_hint_key(void);
void wui_tk_ft_apply_hinting(void);
void wui_tk_font_hinting_init_library(FT_Library lib);
bool wui_tk_font_hinting_has_auto_axis(void);

bool wui_tk_ft_supported_pixel_mode(const FT_Bitmap *bitmap);
wui_tk_font_box wui_tk_ft_place_ink(int left, int above_baseline, int w, int h,
                                    int advance, int cols, int max_rows, bool color);
bool wui_tk_ft_prepare_canvas(wui_tk_glyph *g, wui_tk_font_box *ink, const wui_tk_font_box *inked);
bool wui_tk_ft_blank_overhang(const wui_tk_glyph *g, int cols, wui_tk_font_box *inked);
void wui_tk_ft_blit_bitmap(wui_tk_glyph *g, const FT_Bitmap *bm, const wui_tk_font_box *dst);

static inline int wui_tk_ft_bitmap_width(const FT_Bitmap *bm) {
    return bm->pixel_mode == FT_PIXEL_MODE_LCD ? (int)bm->width / 3 : (int)bm->width;
}

static inline int wui_tk_ft_bitmap_height(const FT_Bitmap *bm) {
    return bm->pixel_mode == FT_PIXEL_MODE_LCD_V ? (int)bm->rows / 3 : (int)bm->rows;
}

extern const wui_tk_font_variant wui_tk_font_style_order[3];
wui_tk_font_variant wui_tk_ft_pick_face_style(int i, const uint32_t *cps, int len,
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
FcPattern *wui_tk_ft_fc_font_match(FcPattern *pat);
#endif

static inline int wui_tk_ft_px_round(FT_Pos v) {
    return (int)((v + 32) >> 6);
}

bool wui_tk_ft_fc_pin(void);
void wui_tk_ft_fc_unpin(void);
void wui_tk_ft_fc_fini(void);
void wui_tk_ft_fc_query_lock(void);
void wui_tk_ft_fc_query_unlock(void);
bool wui_tk_ft_app_font_add(const char *path);
wui_tk_status wui_tk_ft_app_dir_add(const char *path, bool *changed);
bool wui_tk_ft_app_fonts_retained(void);
void wui_tk_ft_release_all_faces(void);
void wui_tk_ft_faces_release_table(void);
void wui_tk_ft_face_cfg_specs_destroy(void);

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
bool wui_tk_ft_fallback_coverage_exempt(uint32_t cp);
bool wui_tk_ft_fallback_ready(void);
bool wui_tk_ft_fallback_init(void);
void wui_tk_ft_fallback_destroy(void);
void wui_tk_ft_fallback_thread_reset(void);
void wui_tk_ft_fallback_coverage_reset(void);
void wui_tk_ft_build_cfg_usable(void);
bool wui_tk_ft_fallback_run_covered(const uint32_t *cps, int len);
bool wui_tk_ft_run_coverable(const uint32_t *cps, int len);
uint64_t wui_tk_ft_scan_run(const uint32_t *cps, int len, uint16_t style,
                            uint64_t *hash, int *dead_at);
int wui_tk_ft_next_face_covering(wui_tk_font_face_query *q, const uint32_t *cps, int len);
int wui_tk_ft_next_face_for_run(wui_tk_font_face_query *q, const uint32_t *cps,
                                int len, uint16_t flags);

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

wui_tk_font_shape_result wui_tk_ft_shape(int slot, const uint32_t *cps, int len,
                                         uint16_t flags, uint32_t script,
                                         wui_tk_ft_shaped_run *out);

bool wui_tk_ft_fit_single(const wui_tk_ft_shaped_run *run, uint8_t phase, wui_tk_glyph *g);
bool wui_tk_ft_fit_cells(const wui_tk_ft_shaped_run *run, int n_cells, wui_tk_glyph *cells);

void wui_tk_ft_raster_cache_clear(void);
bool wui_tk_ft_shape_buffer_live(void);
void wui_tk_ft_shape_thread_reset(void);

#endif /* WUI_TK_FONT_INTERNAL_FREETYPE_H */
