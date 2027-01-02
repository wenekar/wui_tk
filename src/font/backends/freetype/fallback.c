/* FreeType per-session system font fallback index, coverage bitsets, and embedded
 * playing-cards font. */

#define _GNU_SOURCE
#include <stdatomic.h>
#include "font/internal/freetype.h"
#include "font/backends/freetype/cards_font.inc"
#ifdef _WIN32
#  include "font/internal.h"
#  include "font/internal/shared.h"
#endif

#include <wui_tk/str.h>

#include <stdlib.h>
#include <string.h>
#if defined(__AVX2__)
#  include <immintrin.h>
#endif

#define CP_KNOWN (UINT64_C(1) << 63)
#define CP_COVERABLE (UINT64_C(1) << 62)
#define CP_CFG_MASK (CP_COVERABLE - 1u)
#define CP_CFG_FACES 62

/* Platforms that can list the fonts installed on the system. */
#if defined(WUI_TK_HAVE_FC_DLOPEN) || defined(_WIN32)
#  define HAVE_SYSTEM_FALLBACK 1
#endif

static const uint64_t *page_row(const struct wui_tk_ft_session *ft, uint32_t cp) {
    return ft->fallback_page_rows +
           (size_t)ft->fallback_page_map[cp >> 8] * (size_t)ft->fallback_words;
}

static int bitset_next(const uint64_t *set, int from, int n) {
    int words = (n + 63) >> 6;
    int w = from >> 6;
    if (w < 0 || w >= words) {
        return -1;
    }
    uint64_t v = set[w] & (~UINT64_C(0) << (from & 63));
    for (;;) {
        if (v) {
            int i = (w << 6) + wui_tk_trailing_zeros64(v);
            return i < n ? i : -1;
        }
        if (++w >= words) {
            return -1;
        }
        v = set[w];
    }
}

static bool bitset_any(const uint64_t *set, int words) {
    if (!set) {
        return false;
    }
    uint64_t acc = 0u;
    for (int w = 0; w < words; w++) {
        acc |= set[w];
    }
    return acc != 0u;
}

static void bitset_and(uint64_t *dst, const uint64_t *src, int words) {
#if defined(__AVX2__)
    int w = 0;
    for (; w + 4 <= words; w += 4) {
        _mm256_storeu_si256((__m256i *)(dst + w),
            _mm256_and_si256(_mm256_loadu_si256((const __m256i *)(dst + w)),
                             _mm256_loadu_si256((const __m256i *)(src + w))));
    }
    for (; w < words; w++) {
        dst[w] &= src[w];
    }
#else
    for (int w = 0; w < words; w++) {
        dst[w] &= src[w];
    }
#endif
}

hb_unicode_funcs_t *wui_tk_ft_hb_ufuncs(void) {
    return hb_unicode_funcs_get_default();
}

static bool cp_is_space_separator(uint32_t cp) {
    return hb_unicode_general_category(wui_tk_ft_hb_ufuncs(), cp) ==
           HB_UNICODE_GENERAL_CATEGORY_SPACE_SEPARATOR;
}

static bool decompose_cover_alternates(uint32_t cp, int depth, hb_codepoint_t *a,
                                       hb_codepoint_t *b, bool *space) {
    *a = 0u;
    *b = 0u;
    *space = cp_is_space_separator(cp);
    bool dec = hb_unicode_decompose(wui_tk_ft_hb_ufuncs(), cp, a, b) != 0;
    return depth < 8 && (dec || *space);
}

static bool has_cover_alternates(uint32_t cp) {
    hb_codepoint_t a, b;
    bool space;
    return decompose_cover_alternates(cp, 0, &a, &b, &space);
}

typedef bool (*has_char_fn)(const void *ctx, uint32_t cp);

static bool ft_has_char(const void *font, uint32_t cp) {
    return FT_Get_Char_Index((FT_Face)(uintptr_t)font, cp) != 0u;
}

struct fb_cand_ctx {
    const struct wui_tk_ft_session *ft;
    const struct wui_tk_ft_fallback_candidate *c;
};

static bool candidate_has_char(const struct wui_tk_ft_session *ft,
                               const struct wui_tk_ft_fallback_candidate *c, uint32_t cp) {
    if (!c->leaves || !c->n_leaves) {
        return false;
    }
    uint16_t page = (uint16_t)(cp >> 8);
    int lo = 0, hi = (int)c->n_leaves - 1;
    while (lo <= hi) {
        int mid = lo + ((hi - lo) >> 1);
        uint16_t p = c->leaves[mid].page;
        if (p < page) {
            lo = mid + 1;
        } else if (p > page) {
            hi = mid - 1;
        } else {
            const struct wui_tk_ft_fallback_leaf *leaf =
                &ft->fallback_leaves[c->leaves[mid].leaf];
            unsigned bit = cp & 255u;
            return ((leaf->words[bit >> 6] >> (bit & 63u)) & 1u) != 0u;
        }
    }
    return false;
}

static bool fb_has_char(const void *ctx, uint32_t cp) {
    const struct fb_cand_ctx *fc = (const struct fb_cand_ctx *)ctx;
    return candidate_has_char(fc->ft, fc->c, cp);
}

static bool font_covers(has_char_fn has, const void *ctx, uint32_t cp, int depth) {
    if (has(ctx, cp)) {
        return true;
    }
    hb_codepoint_t a, b;
    bool space;
    if (!decompose_cover_alternates(cp, depth, &a, &b, &space)) {
        return false;
    }
    if (space && has(ctx, ' ')) {
        return true;
    }
    return a && font_covers(has, ctx, a, depth + 1) &&
           (!b || font_covers(has, ctx, b, depth + 1));
}

static bool candidate_covers_run(const struct wui_tk_ft_session *ft,
                                 const struct wui_tk_ft_fallback_candidate *c,
                                 const uint32_t *cps, int len) {
    if (!c->path || !candidate_has_char(ft, c, cps[0])) {
        return false;
    }
    struct fb_cand_ctx ctx = { .ft = ft, .c = c };
    for (int k = 1; k < len; k++) {
        if (wui_tk_ft_needs_coverage(k, cps[k]) &&
            !font_covers(fb_has_char, &ctx, cps[k], 0)) {
            return false;
        }
    }
    return true;
}

static bool fallback_covers(const struct wui_tk_ft_session *ft, uint32_t cp) {
    if (!ft->fallback_page_rows || !ft->fallback_page_map || !ft->fallback_candidates) {
        return false;
    }
    const uint64_t *row = has_cover_alternates(cp) ? NULL : page_row(ft, cp);
    for (int i = 0; i < ft->fallback_total; i++) {
        if (row && (i = bitset_next(row, i, ft->fallback_total)) < 0) {
            break;
        }
        const struct wui_tk_ft_fallback_candidate *c = &ft->fallback_candidates[i];
        struct fb_cand_ctx ctx = { .ft = ft, .c = c };
        if (c->path && font_covers(fb_has_char, &ctx, cp, 0)) {
            return true;
        }
    }
    return false;
}

bool wui_tk_ft_fallback_ready(const struct wui_tk_ft_session *ft) {
    return ft && atomic_load_explicit(&ft->fallback_ready_flag, memory_order_acquire);
}

static void fallback_destroy_locked(struct wui_tk_ft_session *ft) {
    atomic_store_explicit(&ft->fallback_ready_flag, false, memory_order_release);
    atomic_fetch_add_explicit(&ft->fallback_gen, 1u, memory_order_release);
    free(ft->fallback_candidates);
    ft->fallback_candidates = NULL;
    free(ft->fallback_leaves);
    ft->fallback_leaves = NULL;
    free(ft->fallback_page_leaves);
    ft->fallback_page_leaves = NULL;
    free(ft->fallback_paths);
    ft->fallback_paths = NULL;
    free(ft->fallback_page_map);
    ft->fallback_page_map = NULL;
    free(ft->fallback_page_rows);
    ft->fallback_page_rows = NULL;
    ft->fallback_words = 0;
    ft->fallback_total = 0;
}

void wui_tk_ft_fallback_destroy(struct wui_tk_ft_session *ft) {
    if (!ft) {
        return;
    }
    wui_tk_font_mutex_lock(&ft->fallback_mu);
    fallback_destroy_locked(ft);
    wui_tk_font_mutex_unlock(&ft->fallback_mu);
}

void wui_tk_ft_fallback_slot_reset(wui_tk_ft_tls_slot *ts) {
    if (!ts) {
        return;
    }
    ts->cfg_usable_bits = 0u;
    free(ts->run_set);
    ts->run_set = NULL;
    ts->run_set_words = 0;
    free(ts->cand_slots);
    ts->cand_slots = NULL;
    ts->cand_slots_cap = 0;
    ts->cand_slots_gen = 0u;
    ts->cover_version = 1u;
}

void wui_tk_ft_fallback_coverage_reset(struct wui_tk_ft_session *ft, wui_tk_ft_tls_slot *ts) {
    if (ft) {
        for (size_t i = 0u; i < WUI_TK_FT_FALLBACK_PAGES; i++) {
            if (atomic_load_explicit(&ft->cp_pages[i], memory_order_relaxed)) {
                free((void *)atomic_exchange_explicit(&ft->cp_pages[i], NULL,
                                                      memory_order_relaxed));
            }
        }
    }
    if (ts) {
        ts->cfg_usable_bits = 0u;
    }
}

struct fb_slice {
    uint32_t off;
    uint16_t count;
};

struct fb_path_ref {
    uint32_t off;
    uint32_t len;
};

struct fb_builder {
    struct wui_tk_ft_fallback_leaf *leaves;
    size_t n_leaves, cap_leaves;
    uint32_t *leaf_tab;
    size_t leaf_tab_cap;

    struct wui_tk_ft_fallback_page_leaf *pl_buf;
    size_t n_pl, cap_pl;
    struct fb_slice *slices;
    size_t n_slices, cap_slices;
    uint32_t *slice_tab;
    size_t slice_tab_cap;

    char *paths;
    size_t n_paths, cap_paths;
    struct fb_path_ref *path_refs;
    size_t n_path_refs, cap_path_refs;
    uint32_t *path_tab;
    size_t path_tab_cap;

    struct wui_tk_ft_fallback_page_leaf *tmp_pages;
    uint16_t *page_map;
    uint16_t nonempty_pages;
};

#ifdef HAVE_SYSTEM_FALLBACK
static uint64_t bytes_hash(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h = WUI_TK_HASH64_BASIS;
    size_t i = 0u;
    for (; i + 4u <= len; i += 4u) {
        uint32_t v;
        memcpy(&v, p + i, sizeof(v));
        h = wui_tk_hash64_step(h, v);
    }
    for (; i < len; i++) {
        h = wui_tk_hash64_step(h, p[i]);
    }
    return wui_tk_hash64_finish(h);
}

static bool grow_array(void **ptr, size_t *cap, size_t elem_size, size_t min_cap) {
    size_t new_cap = *cap ? *cap * 2u : 64u;
    if (new_cap < min_cap) {
        new_cap = min_cap;
    }
    void *next = realloc(*ptr, new_cap * elem_size);
    if (!next) {
        return false;
    }
    *ptr = next;
    *cap = new_cap;
    return true;
}

static uint64_t leaf_hash(const struct wui_tk_ft_fallback_leaf *leaf) {
    return bytes_hash(leaf->words, sizeof(leaf->words));
}

static bool leaf_rehash(struct fb_builder *b, size_t new_cap) {
    uint32_t *tab = (uint32_t *)calloc(new_cap, sizeof(*tab));
    if (!tab) {
        return false;
    }
    size_t mask = new_cap - 1u;
    for (size_t i = 0u; i < b->n_leaves; i++) {
        size_t pos = (size_t)leaf_hash(&b->leaves[i]) & mask;
        while (tab[pos]) {
            pos = (pos + 1u) & mask;
        }
        tab[pos] = (uint32_t)i + 1u;
    }
    free(b->leaf_tab);
    b->leaf_tab = tab;
    b->leaf_tab_cap = new_cap;
    return true;
}

static bool intern_leaf(struct fb_builder *b, const struct wui_tk_ft_fallback_leaf *leaf,
                        uint16_t *out_id) {
    if (!b->leaf_tab_cap && !leaf_rehash(b, 1024u)) {
        return false;
    }
    size_t mask = b->leaf_tab_cap - 1u;
    uint64_t h = leaf_hash(leaf);
    size_t pos = (size_t)h & mask;
    while (b->leaf_tab[pos]) {
        uint32_t idx = b->leaf_tab[pos] - 1u;
        if (memcmp(&b->leaves[idx], leaf, sizeof(*leaf)) == 0) {
            *out_id = (uint16_t)idx;
            return true;
        }
        pos = (pos + 1u) & mask;
    }
    if (b->n_leaves >= UINT16_MAX) {
        return false;
    }
    if (b->n_leaves == b->cap_leaves &&
        !grow_array((void **)&b->leaves, &b->cap_leaves, sizeof(*b->leaves), 512u)) {
        return false;
    }
    if ((b->n_leaves + 1u) * 2u > b->leaf_tab_cap) {
        if (!leaf_rehash(b, b->leaf_tab_cap * 2u)) {
            return false;
        }
        mask = b->leaf_tab_cap - 1u;
        pos = (size_t)h & mask;
        while (b->leaf_tab[pos]) {
            pos = (pos + 1u) & mask;
        }
    }
    uint16_t id = (uint16_t)b->n_leaves++;
    b->leaves[id] = *leaf;
    b->leaf_tab[pos] = (uint32_t)id + 1u;
    *out_id = id;
    return true;
}

static bool slice_rehash(struct fb_builder *b, size_t new_cap) {
    uint32_t *tab = (uint32_t *)calloc(new_cap, sizeof(*tab));
    if (!tab) {
        return false;
    }
    size_t mask = new_cap - 1u;
    for (size_t i = 0u; i < b->n_slices; i++) {
        const struct fb_slice *s = &b->slices[i];
        size_t pos = (size_t)bytes_hash(b->pl_buf + s->off,
                                        (size_t)s->count * sizeof(*b->pl_buf)) & mask;
        while (tab[pos]) {
            pos = (pos + 1u) & mask;
        }
        tab[pos] = (uint32_t)i + 1u;
    }
    free(b->slice_tab);
    b->slice_tab = tab;
    b->slice_tab_cap = new_cap;
    return true;
}

static bool intern_slice(struct fb_builder *b,
                         const struct wui_tk_ft_fallback_page_leaf *pages,
                         uint16_t count, uint32_t *out_off) {
    if (!count) {
        *out_off = 0u;
        return true;
    }
    if (!b->slice_tab_cap && !slice_rehash(b, 512u)) {
        return false;
    }
    size_t bytes = (size_t)count * sizeof(*pages);
    uint64_t h = bytes_hash(pages, bytes);
    size_t mask = b->slice_tab_cap - 1u;
    size_t pos = (size_t)h & mask;
    while (b->slice_tab[pos]) {
        const struct fb_slice *s = &b->slices[b->slice_tab[pos] - 1u];
        if (s->count == count && memcmp(b->pl_buf + s->off, pages, bytes) == 0) {
            *out_off = s->off;
            return true;
        }
        pos = (pos + 1u) & mask;
    }
    while (b->n_pl + count > b->cap_pl) {
        if (!grow_array((void **)&b->pl_buf, &b->cap_pl, sizeof(*b->pl_buf),
                        b->n_pl + count)) {
            return false;
        }
    }
    if (b->n_slices == b->cap_slices &&
        !grow_array((void **)&b->slices, &b->cap_slices, sizeof(*b->slices), 256u)) {
        return false;
    }
    if ((b->n_slices + 1u) * 2u > b->slice_tab_cap) {
        if (!slice_rehash(b, b->slice_tab_cap * 2u)) {
            return false;
        }
        mask = b->slice_tab_cap - 1u;
        pos = (size_t)h & mask;
        while (b->slice_tab[pos]) {
            pos = (pos + 1u) & mask;
        }
    }
    uint32_t off = (uint32_t)b->n_pl;
    memcpy(b->pl_buf + off, pages, bytes);
    b->n_pl += count;
    uint32_t sid = (uint32_t)b->n_slices++;
    b->slices[sid] = (struct fb_slice){ .off = off, .count = count };
    b->slice_tab[pos] = sid + 1u;
    *out_off = off;
    return true;
}

static bool path_rehash(struct fb_builder *b, size_t new_cap) {
    uint32_t *tab = (uint32_t *)calloc(new_cap, sizeof(*tab));
    if (!tab) {
        return false;
    }
    size_t mask = new_cap - 1u;
    for (size_t i = 0u; i < b->n_path_refs; i++) {
        const struct fb_path_ref *r = &b->path_refs[i];
        size_t pos = (size_t)bytes_hash(b->paths + r->off, r->len) & mask;
        while (tab[pos]) {
            pos = (pos + 1u) & mask;
        }
        tab[pos] = (uint32_t)i + 1u;
    }
    free(b->path_tab);
    b->path_tab = tab;
    b->path_tab_cap = new_cap;
    return true;
}

static bool intern_path(struct fb_builder *b, const char *path, uint32_t *out_off) {
    if (!b->path_tab_cap && !path_rehash(b, 512u)) {
        return false;
    }
    size_t len = strlen(path);
    uint64_t h = bytes_hash(path, len);
    size_t mask = b->path_tab_cap - 1u;
    size_t pos = (size_t)h & mask;
    while (b->path_tab[pos]) {
        const struct fb_path_ref *r = &b->path_refs[b->path_tab[pos] - 1u];
        if (r->len == len && memcmp(b->paths + r->off, path, len) == 0) {
            *out_off = r->off;
            return true;
        }
        pos = (pos + 1u) & mask;
    }
    while (b->n_paths + len + 1u > b->cap_paths) {
        if (!grow_array((void **)&b->paths, &b->cap_paths, sizeof(*b->paths),
                        b->n_paths + len + 1u)) {
            return false;
        }
    }
    if (b->n_path_refs == b->cap_path_refs &&
        !grow_array((void **)&b->path_refs, &b->cap_path_refs,
                    sizeof(*b->path_refs), 256u)) {
        return false;
    }
    if ((b->n_path_refs + 1u) * 2u > b->path_tab_cap) {
        if (!path_rehash(b, b->path_tab_cap * 2u)) {
            return false;
        }
        mask = b->path_tab_cap - 1u;
        pos = (size_t)h & mask;
        while (b->path_tab[pos]) {
            pos = (pos + 1u) & mask;
        }
    }
    uint32_t off = (uint32_t)b->n_paths;
    memcpy(b->paths + off, path, len + 1u);
    b->n_paths += len + 1u;
    uint32_t rid = (uint32_t)b->n_path_refs++;
    b->path_refs[rid] = (struct fb_path_ref){ .off = off, .len = (uint32_t)len };
    b->path_tab[pos] = rid + 1u;
    *out_off = off;
    return true;
}

static void record_page_nonempty(struct fb_builder *b, uint16_t page) {
    if (!b->page_map[page]) {
        b->page_map[page] = ++b->nonempty_pages;
    }
}

#ifdef WUI_TK_HAVE_FC_DLOPEN
static int cmp_page_leaf(const void *a, const void *b) {
    const struct wui_tk_ft_fallback_page_leaf *pa = (const struct wui_tk_ft_fallback_page_leaf *)a;
    const struct wui_tk_ft_fallback_page_leaf *pb = (const struct wui_tk_ft_fallback_page_leaf *)b;
    return (pa->page > pb->page) - (pa->page < pb->page);
}

static bool collect_fc_charset(struct fb_builder *b, const wui_tk_fc_api *fc,
                               const FcCharSet *cs, uint32_t *out_off, uint16_t *out_count) {
    uint16_t count = 0u;
    bool unsorted = false;
    FcChar32 map[WUI_TK_FC_CHARSET_MAP_SIZE], next;
    for (FcChar32 base = fc->FcCharSetFirstPage(cs, map, &next);
         base != WUI_TK_FC_CHARSET_DONE;
         base = fc->FcCharSetNextPage(cs, map, &next)) {
        unsigned page = base >> 8;
        if (page >= WUI_TK_FT_FALLBACK_PAGES) {
            continue;
        }
        struct wui_tk_ft_fallback_leaf leaf;
        for (int w = 0; w < 4; w++) {
            leaf.words[w] = (uint64_t)map[2 * w] | ((uint64_t)map[2 * w + 1] << 32);
        }
        uint16_t leaf_id = 0u;
        if (!intern_leaf(b, &leaf, &leaf_id)) {
            return false;
        }
        record_page_nonempty(b, (uint16_t)page);
        if (count > 0u && (uint16_t)page <= b->tmp_pages[count - 1u].page) {
            unsorted = true;
        }
        b->tmp_pages[count++] = (struct wui_tk_ft_fallback_page_leaf){
            .page = (uint16_t)page, .leaf = leaf_id
        };
    }
    if (unsorted) {
        qsort(b->tmp_pages, count, sizeof(*b->tmp_pages), cmp_page_leaf);
    }
    *out_count = count;
    return intern_slice(b, b->tmp_pages, count, out_off);
}
#endif

static bool collect_face_charset(struct fb_builder *b, FT_Face face,
                                 uint32_t *out_off, uint16_t *out_count) {
    *out_off = 0u;
    *out_count = 0u;
    uint16_t count = 0u;
    unsigned cur_page = WUI_TK_FT_FALLBACK_PAGES;
    struct wui_tk_ft_fallback_leaf cur_leaf = {0};
    bool ok = true;
    FT_UInt gid = 0u;
    for (FT_ULong cp = FT_Get_First_Char(face, &gid); gid;
         cp = FT_Get_Next_Char(face, cp, &gid)) {
        unsigned page = (unsigned)(cp >> 8);
        if (page >= WUI_TK_FT_FALLBACK_PAGES) {
            continue;
        }
        if (page != cur_page) {
            if (cur_page < WUI_TK_FT_FALLBACK_PAGES) {
                uint16_t leaf_id = 0u;
                if (!intern_leaf(b, &cur_leaf, &leaf_id)) {
                    ok = false;
                    break;
                }
                record_page_nonempty(b, (uint16_t)cur_page);
                b->tmp_pages[count++] = (struct wui_tk_ft_fallback_page_leaf){
                    .page = (uint16_t)cur_page, .leaf = leaf_id
                };
            }
            cur_page = page;
            cur_leaf = (struct wui_tk_ft_fallback_leaf){0};
        }
        unsigned bit = (unsigned)(cp & 255u);
        cur_leaf.words[bit >> 6] |= UINT64_C(1) << (bit & 63u);
    }
    if (ok && cur_page < WUI_TK_FT_FALLBACK_PAGES) {
        uint16_t leaf_id = 0u;
        if (intern_leaf(b, &cur_leaf, &leaf_id)) {
            record_page_nonempty(b, (uint16_t)cur_page);
            b->tmp_pages[count++] = (struct wui_tk_ft_fallback_page_leaf){
                .page = (uint16_t)cur_page, .leaf = leaf_id
            };
        } else {
            ok = false;
        }
    }
    if (!ok) {
        return false;
    }
    *out_count = count;
    return intern_slice(b, b->tmp_pages, count, out_off);
}

static bool collect_embedded_charset(struct fb_builder *b, wui_tk_ft_tls_slot *ts,
                                     uint32_t *out_off, uint16_t *out_count) {
    FT_Face probe = NULL;
    if (!ts || !ts->ft_lib ||
        FT_New_Memory_Face(ts->ft_lib, embedded_cards_font,
                           (FT_Long)sizeof(embedded_cards_font), 0, &probe)) {
        return false;
    }
    bool ok = collect_face_charset(b, probe, out_off, out_count);
    FT_Done_Face(probe);
    return ok;
}

static void builder_free_scratch(struct fb_builder *b) {
    free(b->leaf_tab);
    free(b->slices);
    free(b->slice_tab);
    free(b->path_refs);
    free(b->path_tab);
    free(b->tmp_pages);
}

static void builder_free_all(struct fb_builder *b) {
    builder_free_scratch(b);
    free(b->leaves);
    free(b->pl_buf);
    free(b->paths);
    free(b->page_map);
}

static void shrink_allocation(void **ptr, size_t used_bytes) {
    if (!used_bytes) {
        free(*ptr);
        *ptr = NULL;
        return;
    }
    void *shrunk = realloc(*ptr, used_bytes);
    if (shrunk) {
        *ptr = shrunk;
    }
}

/* Indexes the candidates by character page and hands them to ft together with the storage of b.
 * Returns false when memory runs out, which leaves everything with the caller. */
static bool publish_candidates(struct wui_tk_ft_session *ft, struct fb_builder *b,
                               struct wui_tk_ft_fallback_candidate *cands,
                               const uint32_t *slice_offs, const uint32_t *path_offs, int total) {
    int words = (total + 63) / 64;
    uint64_t *page_rows = (uint64_t *)calloc((size_t)(1u + b->nonempty_pages) * (size_t)words,
                                             sizeof(*page_rows));
    if (!page_rows) {
        return false;
    }

    shrink_allocation((void **)&b->leaves, b->n_leaves * sizeof(*b->leaves));
    shrink_allocation((void **)&b->pl_buf, b->n_pl * sizeof(*b->pl_buf));
    shrink_allocation((void **)&b->paths, b->n_paths * sizeof(*b->paths));

    for (int i = 0; i < total; i++) {
        if (path_offs[i] != UINT32_MAX) {
            cands[i].path = b->paths + path_offs[i];
        }
        if (cands[i].n_leaves) {
            cands[i].leaves = b->pl_buf + slice_offs[i];
            for (uint16_t k = 0u; k < cands[i].n_leaves; k++) {
                uint16_t r = b->page_map[cands[i].leaves[k].page];
                page_rows[(size_t)r * (size_t)words + (size_t)(i >> 6)] |= UINT64_C(1) << (i & 63);
            }
        }
    }

    builder_free_scratch(b);

    ft->fallback_candidates = cands;
    ft->fallback_leaves = b->leaves;
    ft->fallback_page_leaves = b->pl_buf;
    ft->fallback_paths = b->paths;
    ft->fallback_page_map = b->page_map;
    ft->fallback_page_rows = page_rows;
    ft->fallback_total = total;
    ft->fallback_words = words;
    atomic_fetch_add_explicit(&ft->fallback_gen, 1u, memory_order_release);
    atomic_store_explicit(&ft->fallback_ready_flag, true, memory_order_release);
    return true;
}
#endif /* HAVE_SYSTEM_FALLBACK */

static bool fallback_init_locked(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                                 wui_tk_ft_tls_slot *ts) {
#ifdef WUI_TK_HAVE_FC_DLOPEN
    if (!wui_tk_ft_fc_pin(session)) {
        return false;
    }
    const wui_tk_fc_api *fc = wui_tk_fc_get();
    FcConfig *cfg = wui_tk_ft_fc_config(session);
    if (!fc || !cfg) {
        wui_tk_ft_fc_unpin(session);
        return false;
    }
    wui_tk_ft_fc_query_lock();

    FcPattern *pat = fc->FcPatternCreate();
    if (!pat) {
        wui_tk_ft_fc_query_unlock();
        wui_tk_ft_fc_unpin(session);
        return false;
    }
    fc->FcPatternAddString(pat, "family", (const FcChar8 *)"monospace");
    fc->FcConfigSubstitute(cfg, pat, WUI_TK_FC_MATCH_PATTERN);
    fc->FcDefaultSubstitute(pat);
    FcResult result = WUI_TK_FC_RESULT_NO_MATCH;
    FcFontSet *fonts = fc->FcFontSort(cfg, pat, WUI_TK_FC_FALSE, NULL, &result);
    fc->FcPatternDestroy(pat);

    if (!fonts || result != WUI_TK_FC_RESULT_MATCH) {
        if (fonts) {
            fc->FcFontSetDestroy(fonts);
        }
        wui_tk_ft_fc_query_unlock();
        wui_tk_ft_fc_unpin(session);
        return false;
    }

    int nfont = fonts->nfont;
    struct fb_builder b = {0};
    b.page_map = (uint16_t *)calloc(WUI_TK_FT_FALLBACK_PAGES, sizeof(*b.page_map));
    b.tmp_pages = (struct wui_tk_ft_fallback_page_leaf *)malloc(
        WUI_TK_FT_FALLBACK_PAGES * sizeof(*b.tmp_pages));
    uint32_t embedded_off = 0u;
    uint16_t embedded_cnt = 0u;
    int embedded = (wui_tk_ft_cell_mode(ft) && b.page_map && b.tmp_pages &&
                    collect_embedded_charset(&b, ts, &embedded_off, &embedded_cnt)) ? 1 : 0;
    int total = nfont + embedded;

    struct wui_tk_ft_fallback_candidate *cands =
        (struct wui_tk_ft_fallback_candidate *)calloc((size_t)total + 1u, sizeof(*cands));
    uint32_t *slice_offs = (uint32_t *)calloc((size_t)total + 1u, sizeof(*slice_offs));
    uint32_t *path_offs = (uint32_t *)malloc(((size_t)total + 1u) * sizeof(*path_offs));
    if (!b.page_map || !b.tmp_pages || !cands || !slice_offs || !path_offs) {
        goto fail;
    }
    for (int i = 0; i <= total; i++) {
        path_offs[i] = UINT32_MAX;
    }

    if (embedded) {
        cands[0].path = wui_tk_embedded_cards_path;
        cands[0].mem = embedded_cards_font;
        cands[0].mem_len = sizeof(embedded_cards_font);
        cands[0].n_leaves = embedded_cnt;
        slice_offs[0] = embedded_off;
    }

    for (int i = embedded; i < total; i++) {
        FcPattern *match = fonts->fonts[i - embedded];
        FcCharSet *cs = NULL;
        FcChar8 *path = NULL;
        FcBool color = WUI_TK_FC_FALSE;
        if (fc->FcPatternGetCharSet(match, "charset", 0, &cs) != WUI_TK_FC_RESULT_MATCH ||
            fc->FcPatternGetString(match, "file", 0, &path) != WUI_TK_FC_RESULT_MATCH) {
            continue;
        }
        if (strstr((const char *)path, "LastResort")) {
            continue;
        }
        if (!intern_path(&b, (const char *)path, &path_offs[i]) ||
            !collect_fc_charset(&b, fc, cs, &slice_offs[i], &cands[i].n_leaves)) {
            goto fail;
        }
        fc->FcPatternGetInteger(match, "index", 0, &cands[i].index);
        if (fc->FcPatternGetBool) {
            fc->FcPatternGetBool(match, "color", 0, &color);
        }
        cands[i].color = color != WUI_TK_FC_FALSE;
        cands[i].is_emoji = wui_tk_ft_pattern_is_emoji(match);
    }

    fc->FcFontSetDestroy(fonts);
    fonts = NULL;

    if (!publish_candidates(ft, &b, cands, slice_offs, path_offs, total)) {
        goto fail;
    }
    free(slice_offs);
    free(path_offs);

    wui_tk_ft_fc_query_unlock();
    wui_tk_ft_fc_unpin(session);
    return true;

fail:
    if (fonts) {
        fc->FcFontSetDestroy(fonts);
    }
    wui_tk_ft_fc_query_unlock();
    builder_free_all(&b);
    free(cands);
    free(slice_offs);
    free(path_offs);
    wui_tk_ft_fc_unpin(session);
    fallback_destroy_locked(ft);
    return false;
#elif defined(_WIN32)
    wui_tk_font_system *sys = wui_tk_font_shared_system_peek(session);
    if (!sys || !ts || !ts->ft_lib) {
        return false;
    }
    int nfont = (int)wui_tk_font_dw_fallback_count();
    int total = 1 + nfont;
    struct fb_builder b = {0};
    b.page_map = (uint16_t *)calloc(WUI_TK_FT_FALLBACK_PAGES, sizeof(*b.page_map));
    b.tmp_pages = (struct wui_tk_ft_fallback_page_leaf *)malloc(
        WUI_TK_FT_FALLBACK_PAGES * sizeof(*b.tmp_pages));
    struct wui_tk_ft_fallback_candidate *cands =
        (struct wui_tk_ft_fallback_candidate *)calloc((size_t)total, sizeof(*cands));
    uint32_t *slice_offs = (uint32_t *)calloc((size_t)total, sizeof(*slice_offs));
    uint32_t *path_offs = (uint32_t *)malloc((size_t)total * sizeof(*path_offs));
    bool ok = b.page_map && b.tmp_pages && cands && slice_offs && path_offs;
    for (int i = 0; ok && i < total; i++) {
        path_offs[i] = UINT32_MAX;
    }
    if (ok && wui_tk_ft_cell_mode(ft) &&
        collect_embedded_charset(&b, ts, &slice_offs[0], &cands[0].n_leaves)) {
        cands[0].path = wui_tk_embedded_cards_path;
        cands[0].mem = embedded_cards_font;
        cands[0].mem_len = sizeof(embedded_cards_font);
    }
    for (int i = 1; ok && i < total; i++) {
        char path[4096];
        uint32_t index = 0u;
        bool is_emoji = false;
        FT_Face face = NULL;
        struct wui_tk_font_blob *blob = NULL;
        wui_tk_font_mutex_lock(&sys->mutex);
        bool found = wui_tk_font_dw_fallback_face(sys, (size_t)(i - 1), path, sizeof(path),
                                                  &index, &is_emoji);
        wui_tk_font_mutex_unlock(&sys->mutex);
        if (!found || !wui_tk_ft_new_face_cached(ts, path, (int)index, &face, &blob)) {
            continue;
        }
        cands[i].index = (int)index;
        cands[i].is_emoji = is_emoji;
        cands[i].color = FT_HAS_COLOR(face) != 0;
        ok = intern_path(&b, path, &path_offs[i]) &&
             collect_face_charset(&b, face, &slice_offs[i], &cands[i].n_leaves);
        FT_Done_Face(face);
        wui_tk_font_blob_free_storage(blob);
    }
    ok = ok && publish_candidates(ft, &b, cands, slice_offs, path_offs, total);
    free(slice_offs);
    free(path_offs);
    if (!ok) {
        builder_free_all(&b);
        free(cands);
        fallback_destroy_locked(ft);
    }
    return ok;
#else
    (void)session;
    (void)ft;
    (void)ts;
    return false;
#endif
}

bool wui_tk_ft_fallback_init(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                             wui_tk_ft_tls_slot *ts) {
    if (!ft) {
        return false;
    }
    wui_tk_font_mutex_lock(&ft->fallback_mu);
    bool ok = wui_tk_ft_fallback_ready(ft) ? true : fallback_init_locked(session, ft, ts);
    wui_tk_font_mutex_unlock(&ft->fallback_mu);
    return ok;
}

static bool candidate_in_slot(const wui_tk_ft_tls_slot *ts,
                              const struct wui_tk_ft_fallback_candidate *candidate, int slot) {
    return candidate && candidate->path && ts->faces && slot >= 0 &&
           slot < ts->num_faces && ts->faces[slot].path &&
           ts->faces[slot].index == candidate->index &&
           strcmp(ts->faces[slot].path, candidate->path) == 0;
}

static int candidate_face_slot(const struct wui_tk_ft_session *ft, wui_tk_ft_tls_slot *ts,
                               const struct wui_tk_ft_fallback_candidate *candidate) {
    if (!candidate || !ft->fallback_candidates || ft->fallback_total <= 0) {
        return -1;
    }
    int ci = (int)(candidate - ft->fallback_candidates);
    if (ci < 0 || ci >= ft->fallback_total) {
        return -1;
    }
    uint64_t fb_gen = atomic_load_explicit(&ft->fallback_gen, memory_order_acquire);
    if (!ts->cand_slots || ts->cand_slots_cap < ft->fallback_total ||
        ts->cand_slots_gen != fb_gen) {
        if (!ts->cand_slots || ts->cand_slots_cap < ft->fallback_total) {
            int *grown = (int *)realloc(ts->cand_slots,
                                        (size_t)ft->fallback_total * sizeof(*grown));
            if (grown) {
                ts->cand_slots = grown;
                ts->cand_slots_cap = ft->fallback_total;
            }
        }
        if (ts->cand_slots && ts->cand_slots_cap >= ft->fallback_total) {
            for (int i = 0; i < ft->fallback_total; i++) {
                ts->cand_slots[i] = -1;
            }
            ts->cand_slots_gen = fb_gen;
        }
    }
    bool have_memo = ts->cand_slots && ts->cand_slots_cap >= ft->fallback_total &&
                     ts->cand_slots_gen == fb_gen;
    int memo = have_memo ? ts->cand_slots[ci] : -1;
    if (candidate_in_slot(ts, candidate, memo)) {
        return memo;
    }
    for (int j = 0; j < ts->num_faces; j++) {
        if (candidate_in_slot(ts, candidate, j)) {
            if (have_memo) {
                ts->cand_slots[ci] = j;
            }
            return j;
        }
    }
    int slot = candidate->mem
        ? wui_tk_ft_load_embedded_face(ft, ts, candidate->mem, candidate->mem_len, candidate->is_emoji)
        : wui_tk_ft_load_face(ft, ts, candidate->path, candidate->index, candidate->is_emoji);
    if (have_memo) {
        ts->cand_slots[ci] = slot;
    }
    return slot;
}

bool wui_tk_ft_fallback_coverage_exempt(uint32_t cp) {
    return cp == 0x00ADu || cp == 0x034Fu || cp == 0x061Cu ||
           (cp >= 0x115Fu && cp <= 0x1160u) ||
           (cp >= 0x17B4u && cp <= 0x17B5u) ||
           (cp >= 0x180Bu && cp <= 0x180Fu) ||
           (cp >= 0x200Bu && cp <= 0x200Fu) ||
           (cp >= 0x2028u && cp <= 0x202Eu) ||
           (cp >= 0x2060u && cp <= 0x206Fu) ||
           cp == 0x3164u || cp == 0xFEFFu || cp == 0xFFA0u ||
           (cp >= 0xFE00u && cp <= 0xFE0Fu) ||
           (cp >= 0xFFF0u && cp <= 0xFFF8u) ||
           (cp >= 0x1BCA0u && cp <= 0x1BCA3u) ||
           (cp >= 0x1D173u && cp <= 0x1D17Au) ||
           (cp >= 0xE0000u && cp <= 0xE0FFFu);
}

static void compute_covering_set(const struct wui_tk_ft_session *ft, wui_tk_ft_tls_slot *ts,
                                 const uint32_t *cps, int len) {
    ts->cover_version++;
    if (ft->fallback_words <= 0) {
        return;
    }
    if (!ts->run_set || ts->run_set_words < ft->fallback_words) {
        uint64_t *grown = (uint64_t *)realloc(ts->run_set,
                                              ((size_t)ft->fallback_words + 1u) * sizeof(*grown));
        if (!grown) {
            return;
        }
        ts->run_set = grown;
        ts->run_set_words = ft->fallback_words;
    }
    memset(ts->run_set, 0xFF, (size_t)ft->fallback_words * sizeof(*ts->run_set));
    for (int k = 0; k < len; k++) {
        if (k > 0 && (!wui_tk_ft_needs_coverage(k, cps[k]) || has_cover_alternates(cps[k]))) {
            continue;
        }
        if (cps[k] >= WUI_TK_UNICODE_LIMIT) {
            memset(ts->run_set, 0, (size_t)ft->fallback_words * sizeof(*ts->run_set));
            return;
        }
        bitset_and(ts->run_set, page_row(ft, cps[k]), ft->fallback_words);
        if (!bitset_any(ts->run_set, ft->fallback_words)) {
            return;
        }
    }
}

static int first_candidate_covering(const struct wui_tk_ft_session *ft, wui_tk_ft_tls_slot *ts,
                                    const uint32_t *cps, int len) {
    compute_covering_set(ft, ts, cps, len);
    if (!ts->run_set || ts->run_set_words < ft->fallback_words) {
        return -1;
    }
    for (int i = bitset_next(ts->run_set, 0, ft->fallback_total); i >= 0;
         i = bitset_next(ts->run_set, i + 1, ft->fallback_total)) {
        if (candidate_covers_run(ft, &ft->fallback_candidates[i], cps, len)) {
            return i;
        }
    }
    return -1;
}

bool wui_tk_ft_fallback_run_covered(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                                    wui_tk_ft_tls_slot *ts, const uint32_t *cps, int len) {
    if (!wui_tk_ft_fallback_ready(ft) && !wui_tk_ft_fallback_init(session, ft, ts)) {
        return false;
    }
    return first_candidate_covering(ft, ts, cps, len) >= 0;
}

struct face_iter_ops {
    bool (*accept_configured)(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                              wui_tk_ft_tls_slot *ts, wui_tk_font_face_query *q, int i,
                              const uint32_t *cps, int len, void *ctx);
    const uint64_t *(*fallback_set)(const struct wui_tk_ft_session *ft, wui_tk_ft_tls_slot *ts,
                                    wui_tk_font_face_query *q, const uint32_t *cps, int len);
    int (*accept_fallback)(const struct wui_tk_ft_session *ft, wui_tk_ft_tls_slot *ts,
                           wui_tk_font_face_query *q, int i,
                           const struct wui_tk_ft_fallback_candidate *c,
                           const uint32_t *cps, int len, void *ctx);
};

static inline bool is_cfg_phase(const wui_tk_font_face_query *q) {
    return q->prefer_emoji ? (q->phase < 2) : (q->phase == 0 || q->phase == 3);
}

static inline bool phase_emoji(const wui_tk_font_face_query *q) {
    return q->prefer_emoji ? (q->phase != 1) : (q->phase >= 2);
}

static inline int next_phase(const wui_tk_font_face_query *q) {
    return (q->prefer_emoji && q->phase == 2) ? 4 : (q->phase + 1);
}

static inline int cfg_face_count(const struct wui_tk_ft_session *ft, const wui_tk_ft_tls_slot *ts) {
    if (!ts || !ts->faces) {
        return 0;
    }
    int cfg = wui_tk_ft_configured_faces_count(ft);
    int n = cfg < ts->num_faces ? cfg : ts->num_faces;
    return n > 0 ? n : 0;
}

static int face_iter_next(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                          wui_tk_ft_tls_slot *ts, wui_tk_font_face_query *q,
                          const uint32_t *cps, int len,
                          const struct face_iter_ops *ops, void *ctx) {
    if (!q || !ts || !ts->ft_lib || q->cp >= WUI_TK_UNICODE_LIMIT || len < 1) {
        return -1;
    }
    while (q->phase < 4) {
        if (is_cfg_phase(q)) {
            int n_cfg = cfg_face_count(ft, ts);
            while (q->idx < n_cfg) {
                int i = q->idx++;
                if (ops->accept_configured(session, ft, ts, q, i, cps, len, ctx)) {
                    return i;
                }
            }
        } else {
            if (!wui_tk_ft_fallback_ready(ft) && !wui_tk_ft_fallback_init(session, ft, ts)) {
                return -1;
            }
            const uint64_t *set = ops->fallback_set(ft, ts, q, cps, len);
            while (q->idx < ft->fallback_total) {
                int i = set ? bitset_next(set, q->idx, ft->fallback_total) : -1;
                if (i < 0) {
                    break;
                }
                q->idx = i + 1;
                int slot = ops->accept_fallback(ft, ts, q, i, &ft->fallback_candidates[i],
                                                cps, len, ctx);
                if (slot == -2) {
                    return -1;
                }
                if (slot >= 0) {
                    return slot;
                }
            }
        }
        q->phase = next_phase(q);
        q->idx = 0;
    }
    return -1;
}

static bool covering_accept_cfg(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                                wui_tk_ft_tls_slot *ts, wui_tk_font_face_query *q, int i,
                                const uint32_t *cps, int len, void *ctx) {
    (void)session;
    (void)ft;
    (void)cps;
    (void)len;
    (void)ctx;
    if (!ts->faces || i < 0 || i >= ts->num_faces) {
        return false;
    }
    if (ts->faces[i].is_emoji != phase_emoji(q)) {
        return false;
    }
    wui_tk_ft_ensure_primary_face(ts, i);
    return ts->faces[i].styles[0] != NULL;
}

static const uint64_t *covering_fb_set(const struct wui_tk_ft_session *ft, wui_tk_ft_tls_slot *ts,
                                       wui_tk_font_face_query *q, const uint32_t *cps, int len) {
    if (q->cover_seen != ts->cover_version) {
        compute_covering_set(ft, ts, cps, len);
        q->cover_seen = ts->cover_version;
    }
    return (ts->run_set && ts->run_set_words >= ft->fallback_words) ? ts->run_set : NULL;
}

static int covering_accept_fb(const struct wui_tk_ft_session *ft, wui_tk_ft_tls_slot *ts,
                              wui_tk_font_face_query *q, int i,
                              const struct wui_tk_ft_fallback_candidate *c,
                              const uint32_t *cps, int len, void *ctx) {
    (void)i;
    (void)ctx;
    bool any_color = q->prefer_emoji && q->phase == 2;
    if (!any_color && c->color != phase_emoji(q)) {
        return -1;
    }
    if (!candidate_covers_run(ft, c, cps, len)) {
        return -1;
    }
    return candidate_face_slot(ft, ts, c);
}

int wui_tk_ft_next_face_covering(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                                 wui_tk_ft_tls_slot *ts, wui_tk_font_face_query *q,
                                 const uint32_t *cps, int len) {
    static const struct face_iter_ops ops = {
        covering_accept_cfg, covering_fb_set, covering_accept_fb
    };
    return face_iter_next(session, ft, ts, q, cps, len, &ops, NULL);
}

static bool run_accept_cfg(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                           wui_tk_ft_tls_slot *ts, wui_tk_font_face_query *q, int i,
                           const uint32_t *cps, int len, void *vctx) {
    if (!ts->faces || i < 0 || i >= ts->num_faces) {
        return false;
    }
    uint16_t flags = (uint16_t)(uintptr_t)vctx;
    if (ts->faces[i].is_emoji != phase_emoji(q)) {
        return false;
    }
    wui_tk_ft_ensure_primary_face(ts, i);
    if (!ts->faces[i].styles[0]) {
        return false;
    }
    if (q->phase == 3) {
        return true;
    }

    for (int j = 0; j < i; j++) {
        if (!ts->faces[j].is_emoji) {
            wui_tk_ft_ensure_primary_face(ts, j);
            if (ts->faces[j].styles[0]) {
                q->vfail = true;
                break;
            }
        }
    }
    bool ok = (i < 64 && ((q->cfg_mask >> i) & 1u) != 0u);
    if (!ok) {
        wui_tk_font_variant want = wui_tk_font_variant_of(flags);
        if (want && wui_tk_ft_pick_face_style(session, ft, ts, i, cps, len, want)) {
            ok = true;
        }
    }
    if (ok) {
        return true;
    }
    q->vfail = true;
    return false;
}

static const uint64_t *run_fb_set(const struct wui_tk_ft_session *ft, wui_tk_ft_tls_slot *ts,
                                  wui_tk_font_face_query *q, const uint32_t *cps, int len) {
    (void)ts;
    (void)q;
    (void)len;
    return (cps[0] < WUI_TK_UNICODE_LIMIT && ft->fallback_page_rows && ft->fallback_page_map)
        ? page_row(ft, cps[0]) : NULL;
}

static int run_accept_fb(const struct wui_tk_ft_session *ft, wui_tk_ft_tls_slot *ts,
                         wui_tk_font_face_query *q, int i,
                         const struct wui_tk_ft_fallback_candidate *c,
                         const uint32_t *cps, int len, void *vctx) {
    (void)i;
    (void)vctx;
    if (!c->path || c->color != phase_emoji(q) ||
        !candidate_has_char(ft, c, cps[0])) {
        return -1;
    }
    int slot = candidate_face_slot(ft, ts, c);
    if (!ts->faces || slot < 0 || slot >= ts->num_faces ||
        ts->faces[slot].is_emoji || slot < cfg_face_count(ft, ts)) {
        return -1;
    }
    if (candidate_covers_run(ft, c, cps, len)) {
        return slot;
    }
    q->vfail = true;
    return -1;
}

int wui_tk_ft_next_face_for_run(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                                wui_tk_ft_tls_slot *ts, wui_tk_font_face_query *q,
                                const uint32_t *cps, int len, uint16_t flags) {
    static const struct face_iter_ops ops = {
        run_accept_cfg, run_fb_set, run_accept_fb
    };
    return face_iter_next(session, ft, ts, q, cps, len, &ops, (void *)(uintptr_t)flags);
}

static _Atomic uint64_t *cp_page(struct wui_tk_ft_session *ft, uint32_t cp) {
    _Atomic(_Atomic uint64_t *) *slot = &ft->cp_pages[cp >> 8];
    _Atomic uint64_t *page = atomic_load_explicit(slot, memory_order_acquire);
    if (page) {
        return page;
    }
    page = (_Atomic uint64_t *)calloc(256u, sizeof(*page));
    if (!page) {
        return NULL;
    }
    _Atomic uint64_t *expected = NULL;
    if (atomic_compare_exchange_strong_explicit(slot, &expected, page,
            memory_order_acq_rel, memory_order_acquire)) {
        return page;
    }
    free((void *)page);
    return expected;
}

static uint64_t cp_info_compute(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                                wui_tk_ft_tls_slot *ts, uint32_t cp) {
    int n_cfg = cfg_face_count(ft, ts);
    uint64_t cfg = UINT64_MAX;
    if (n_cfg <= CP_CFG_FACES) {
        cfg = 0u;
        for (int i = 0; i < n_cfg; i++) {
            if (ts->faces[i].is_emoji) {
                continue;
            }
            wui_tk_ft_ensure_primary_face(ts, i);
            if (ts->faces[i].styles[0] &&
                font_covers(ft_has_char, ts->faces[i].styles[0], cp, 0)) {
                cfg |= UINT64_C(1) << i;
            }
        }
    }
    wui_tk_ft_build_cfg_usable(ft, ts);
    bool coverable = ((cfg & ts->cfg_usable_bits) != 0u) ||
                     ((wui_tk_ft_fallback_ready(ft) || wui_tk_ft_fallback_init(session, ft, ts)) &&
                      fallback_covers(ft, cp));
    return CP_KNOWN | (coverable ? CP_COVERABLE : 0u) | (cfg & CP_CFG_MASK);
}

static uint64_t cp_info(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                        wui_tk_ft_tls_slot *ts, uint32_t cp) {
    if (cp >= WUI_TK_UNICODE_LIMIT) {
        return 0u;
    }
    _Atomic uint64_t *page = cp_page(ft, cp);
    uint64_t v = page ? atomic_load_explicit(&page[cp & 255u], memory_order_relaxed) : 0u;
    if (!v) {
        v = cp_info_compute(session, ft, ts, cp);
        if (page) {
            atomic_store_explicit(&page[cp & 255u], v, memory_order_relaxed);
        }
    }
    return v;
}

static uint64_t cfg_cover_mask(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                               wui_tk_ft_tls_slot *ts, uint32_t cp) {
    if (cp >= WUI_TK_UNICODE_LIMIT) {
        return 0u;
    }
    if (wui_tk_ft_configured_faces_count(ft) > CP_CFG_FACES) {
        return UINT64_MAX;
    }
    return cp_info(session, ft, ts, cp) & CP_CFG_MASK;
}

void wui_tk_ft_build_cfg_usable(const struct wui_tk_ft_session *ft, wui_tk_ft_tls_slot *ts) {
    if (ts && !ts->cfg_usable_bits) {
        int n_cfg = cfg_face_count(ft, ts);
        for (int i = 0; i < n_cfg && i < 64; i++) {
            if (!ts->faces[i].is_emoji) {
                wui_tk_ft_ensure_primary_face(ts, i);
                if (ts->faces[i].styles[0]) {
                    ts->cfg_usable_bits |= UINT64_C(1) << i;
                }
            }
        }
    }
}

static uint64_t scan_run_coverage(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                                  wui_tk_ft_tls_slot *ts, const uint32_t *cps, int len,
                                  uint64_t *hash, int *dead_at) {
    if (dead_at) {
        *dead_at = -1;
    }
    if (!cps && len > 0) {
        if (dead_at) {
            *dead_at = 0;
        }
        return 0u;
    }
    wui_tk_ft_build_cfg_usable(ft, ts);
    uint64_t cfg_and = ts->cfg_usable_bits;
    int n_cfg = wui_tk_ft_configured_faces_count(ft);
    for (int k = 0; k < len; k++) {
        *hash = wui_tk_hash64_step(*hash, cps[k]);
        if (!wui_tk_ft_needs_coverage(k, cps[k])) {
            continue;
        }
        uint64_t info = cp_info(session, ft, ts, cps[k]);
        if (!(info & CP_COVERABLE)) {
            if (dead_at) {
                *dead_at = k;
            }
            return 0u;
        }
        if (n_cfg <= CP_CFG_FACES) {
            cfg_and &= info & CP_CFG_MASK;
        }
    }
    return cfg_and;
}

uint64_t wui_tk_ft_scan_run(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                            wui_tk_ft_tls_slot *ts, const uint32_t *cps, int len,
                            uint16_t style, uint64_t *hash, int *dead_at) {
    uint64_t h = wui_tk_hash64_step(WUI_TK_HASH64_BASIS, style);
    uint64_t cfg_and = scan_run_coverage(session, ft, ts, cps, len, &h, dead_at);
    if (hash) {
        *hash = h;
    }
    return cfg_and;
}

bool wui_tk_ft_run_coverable(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                             wui_tk_ft_tls_slot *ts, const uint32_t *cps, int len) {
    uint64_t cfg_and = ~UINT64_C(0);
    if (wui_tk_ft_configured_faces_count(ft) <= 64) {
        for (int k = 0; k < len && cfg_and; k++) {
            if (wui_tk_ft_needs_coverage(k, cps[k])) {
                cfg_and &= cfg_cover_mask(session, ft, ts, cps[k]);
            }
        }
        if (cfg_and) {
            return true;
        }
    }
    if (!wui_tk_ft_fallback_ready(ft) && !wui_tk_ft_fallback_init(session, ft, ts)) {
        return cfg_and != 0u;
    }
    return first_candidate_covering(ft, ts, cps, len) >= 0;
}
