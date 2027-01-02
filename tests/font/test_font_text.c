/* Family chain and session text helper tests: role behavior, family resolution, family chain
 * keys, the family chain LRU and source slot recycling, per-chain cache keying, the system
 * fallback miss cache, device pixel ratio conversion, measurement that does not depend on the
 * session's device pixel ratio, grapheme-aligned caret helpers on multi-byte UTF-8, and
 * session isolation. Fixture fonts built in memory (fixture_font.h) give attached-family
 * checks a family that no platform installs; checks that need an installed family or a font
 * file skip when the platform does not provide it. */

#include "fc_pin.h"
#include "fixture_font.h"
#include "font_test_helpers.h"
#include "font/internal.h"
#include "font/internal/shared.h"
#include "wui_tk/font.h"
#include "wui_tk/str.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#  include <pthread.h>
#  include <strings.h>
#endif

static bool pin_session_fc(wui_tk_font_session *s) {
    return wui_tk_test_fc_pin(s);
}

static void unpin_session_fc(wui_tk_font_session *s, bool pinned) {
    wui_tk_test_fc_unpin(s, pinned);
}

/* A sans-serif face and a serif face from the same foundry, with their family names. */
typedef struct face_pair {
    const char *sans_path;
    const char *serif_path;
    const char *sans_family;
    const char *serif_family;
} face_pair;

static bool find_face_pair(face_pair *out) {
    static const char *const dejavu_sans[] = {
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
        "/usr/share/fonts/dejavu/DejaVuSans.ttf",
    };
    static const char *const dejavu_serif[] = {
        "/usr/share/fonts/TTF/DejaVuSerif.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSerif.ttf",
        "/usr/share/fonts/dejavu-serif-fonts/DejaVuSerif.ttf",
        "/usr/share/fonts/dejavu/DejaVuSerif.ttf",
    };
    static const char *const liberation_sans[] = {
        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/liberation-sans/LiberationSans-Regular.ttf",
    };
    static const char *const liberation_serif[] = {
        "/usr/share/fonts/liberation/LiberationSerif-Regular.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSerif-Regular.ttf",
        "/usr/share/fonts/liberation-serif/LiberationSerif-Regular.ttf",
    };
    static const char *const win_sans[] = { "C:/Windows/Fonts/arial.ttf" };
    static const char *const win_serif[] = { "C:/Windows/Fonts/times.ttf" };
    const char *sans = wui_tk_test_first_existing(dejavu_sans, sizeof(dejavu_sans) / sizeof(dejavu_sans[0]));
    const char *serif = wui_tk_test_first_existing(dejavu_serif, sizeof(dejavu_serif) / sizeof(dejavu_serif[0]));
    if (sans && serif) {
        *out = (face_pair){ sans, serif, "DejaVu Sans", "DejaVu Serif" };
        return true;
    }
    sans = wui_tk_test_first_existing(liberation_sans, sizeof(liberation_sans) / sizeof(liberation_sans[0]));
    serif = wui_tk_test_first_existing(liberation_serif, sizeof(liberation_serif) / sizeof(liberation_serif[0]));
    if (sans && serif) {
        *out = (face_pair){ sans, serif, "Liberation Sans", "Liberation Serif" };
        return true;
    }
    sans = wui_tk_test_first_existing(win_sans, 1u);
    serif = wui_tk_test_first_existing(win_serif, 1u);
    if (sans && serif) {
        *out = (face_pair){ sans, serif, "Arial", "Times New Roman" };
        return true;
    }
    return false;
}

static wui_tk_font_system *new_offline_system(void) {
    wui_tk_font_system_desc desc = {0};
    desc.flags = WUI_TK_FONT_SYS_DISABLE_SYSTEM_FONTS;
    wui_tk_font_system *sys = wui_tk_font_system_create(&desc);
    assert(sys != NULL);
    return sys;
}

/* Returns source slot idx of sys. Tests look a source up again after every call that can
 * register a source, because registration can reallocate sys->sources. */
static const wui_tk_font_source *source_at(const wui_tk_font_system *sys, uint32_t idx) {
    assert(idx > 0u && idx <= sys->source_count);
    return &sys->sources[idx - 1u];
}

static float desc_width(wui_tk_font_system *sys, const char *family, uint32_t role,
                        uint32_t weight, bool italic, float size, const char *text) {
    wui_tk_font_desc desc = {
        .role = role,
        .weight = weight,
        .flags = italic ? (uint32_t)WUI_TK_FONT_DESC_ITALIC : 0u,
        .size_px = size,
        .family_list = wui_tk_cstr(family),
    };
    wui_tk_text_bounds b;
    assert(wui_tk_font_measure_text_desc(sys, &desc, wui_tk_cstr(text), 0.0f, &b) == WUI_TK_OK);
    return b.width;
}

static float role_width(wui_tk_font_system *sys, uint32_t role, float size, const char *text) {
    wui_tk_text_bounds b;
    assert(wui_tk_font_measure_text(sys, role, size, wui_tk_cstr(text), 0.0f, &b) == WUI_TK_OK);
    return b.width;
}

/* Returns the index of the most recently used family chain, or -1 without one. */
static int last_used_chain(const wui_tk_font_system *sys) {
    if (!sys->dyn_chains) {
        return -1;
    }
    int best = -1;
    uint64_t best_use = 0u;
    for (uint32_t i = 0u; i < WUI_TK_FONT_DYN_CHAIN_MAX; i++) {
        const wui_tk_font_dyn_chain *d = &sys->dyn_chains[i];
        if (d->live && d->last_use > best_use) {
            best_use = d->last_use;
            best = (int)i;
        }
    }
    return best;
}

static uint32_t live_chain_count(const wui_tk_font_system *sys) {
    uint32_t n = 0u;
    for (uint32_t i = 0u; sys->dyn_chains && i < WUI_TK_FONT_DYN_CHAIN_MAX; i++) {
        n += sys->dyn_chains[i].live ? 1u : 0u;
    }
    return n;
}

static uint32_t live_dynamic_sources(const wui_tk_font_system *sys) {
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < sys->source_count; i++) {
        n += (sys->sources[i].live && sys->sources[i].is_dynamic) ? 1u : 0u;
    }
    return n;
}

static uint32_t word_cache_entries(const wui_tk_font_system *sys, uint32_t chain) {
    if (!sys->word_cache) {
        return 0u;
    }
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < WUI_TK_WORD_CACHE_SLOTS; i++) {
        const wui_tk_word_cache_slot *sl = &sys->word_cache->slots[i];
        n += (sl->glyph_count > 0u && sl->role == (uint8_t)chain) ? 1u : 0u;
    }
    return n;
}

static bool approx_eq(float a, float b, float tol) {
    return fabsf(a - b) <= tol;
}

static void ascii_case_copy(char *dst, size_t cap, const char *src, bool upper) {
    size_t i = 0u;
    for (; src[i] != '\0' && i + 1u < cap; i++) {
        char c = src[i];
        if (upper && c >= 'a' && c <= 'z') {
            c = (char)(c - 'a' + 'A');
        } else if (!upper && c >= 'A' && c <= 'Z') {
            c = (char)(c - 'A' + 'a');
        }
        dst[i] = c;
    }
    dst[i] = '\0';
}

#define FIXTURE_FAMILY "Wui Tk Fixture"

static size_t build_fixture(const char *family, uint8_t *buf) {
    size_t len = fixture_font_build(family, buf, FIXTURE_FONT_MAX_BYTES);
    assert(len > 0u);
    return len;
}

/* Returns the advance width of text (printable ASCII) in a fixture font at size_px. */
static float fixture_width(const char *text, float size_px) {
    float units = 0.0f;
    for (const char *p = text; *p; p++) {
        units += (float)(*p == ' ' ? FIXTURE_FONT_SPACE_ADVANCE : FIXTURE_FONT_GLYPH_ADVANCE);
    }
    return units * size_px / (float)FIXTURE_FONT_UPEM;
}

static uint32_t live_fixed_sources(const wui_tk_font_system *sys) {
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < sys->source_count; i++) {
        n += (sys->sources[i].live && !sys->sources[i].is_dynamic) ? 1u : 0u;
    }
    return n;
}

/* Returns the slot of the last live attached (non-dynamic, non-fallback) source of role, or 0
 * without one. */
static uint32_t attached_source(const wui_tk_font_system *sys, uint32_t role) {
    uint32_t found = 0u;
    for (uint32_t i = 0u; i < sys->source_count; i++) {
        const wui_tk_font_source *src = &sys->sources[i];
        if (src->live && src->role == role && !src->is_dynamic && !src->is_system_fallback) {
            found = i + 1u;
        }
    }
    return found;
}

/* An empty family list selects the role chain, and family chains leave role measurement,
 * role metrics, and role word cache entries untouched. */
static void test_role_behavior_unchanged(const face_pair *fp) {
    wui_tk_font_system *sys = new_offline_system();
    assert(wui_tk_font_add_file(sys, WUI_TK_FONT_REGULAR, wui_tk_cstr(fp->sans_path), NULL, NULL) ==
           WUI_TK_OK);
    const char *text = "Hamburgefonstiv quick brown fox";
    float base = role_width(sys, WUI_TK_FONT_REGULAR, 13.0f, text);
    assert(base > 0.0f);
    assert(desc_width(sys, NULL, WUI_TK_FONT_REGULAR, 0u, false, 13.0f, text) == base);
    assert(desc_width(sys, "", WUI_TK_FONT_REGULAR, 400u, false, 13.0f, text) == base);
    assert(sys->dyn_chains == NULL);

    wui_tk_font_metrics rm;
    wui_tk_font_metrics dm;
    wui_tk_font_desc empty = { .size_px = 13.0f };
    assert(wui_tk_font_get_metrics(sys, WUI_TK_FONT_REGULAR, 13.0f, &rm) == WUI_TK_OK);
    assert(wui_tk_font_get_metrics_desc(sys, &empty, &dm) == WUI_TK_OK);
    assert(memcmp(&rm, &dm, sizeof(rm)) == 0);

    uint64_t epoch = wui_tk_font_system_epoch(sys);
    uint32_t role_entries = word_cache_entries(sys, WUI_TK_FONT_REGULAR);
    /* Unresolvable families fall back to the role, and churning them evicts chains. */
    char family[64];
    for (int i = 0; i < 64; i++) {
        snprintf(family, sizeof(family), "No Such Family %d", i);
        assert(desc_width(sys, family, WUI_TK_FONT_REGULAR, 400u, false, 13.0f, text) == base);
    }
    assert(live_chain_count(sys) == WUI_TK_FONT_DYN_CHAIN_MAX);
    assert(role_width(sys, WUI_TK_FONT_REGULAR, 13.0f, text) == base);
    assert(word_cache_entries(sys, WUI_TK_FONT_REGULAR) >= role_entries);
    assert(wui_tk_font_get_metrics(sys, WUI_TK_FONT_REGULAR, 13.0f, &dm) == WUI_TK_OK);
    assert(memcmp(&rm, &dm, sizeof(rm)) == 0);
    /* Family chains never change faces, the device pixel ratio, or raster settings. */
    assert(wui_tk_font_system_epoch(sys) == epoch);
    wui_tk_font_system_destroy(sys);
    printf("test_font_text: role behavior unchanged OK\n");
}

/* A family attached to the font system resolves without a platform lookup, and the family
 * chain measures exactly like a role whose primary face is that family. */
static void test_attached_family_resolution(const face_pair *fp) {
    wui_tk_font_system *sys = new_offline_system();
    assert(wui_tk_font_add_file(sys, WUI_TK_FONT_REGULAR, wui_tk_cstr(fp->sans_path), NULL, NULL) ==
           WUI_TK_OK);
    wui_tk_font_source_desc merge = { .flags = WUI_TK_FONT_SOURCE_MERGE };
    assert(wui_tk_font_add_file(sys, WUI_TK_FONT_REGULAR, wui_tk_cstr(fp->serif_path), &merge, NULL) ==
           WUI_TK_OK);

    wui_tk_font_system *ref = new_offline_system();
    assert(wui_tk_font_add_file(ref, WUI_TK_FONT_REGULAR, wui_tk_cstr(fp->serif_path), NULL, NULL) ==
           WUI_TK_OK);

    const char *text = "Hamburgefonstiv";
    float sans = role_width(sys, WUI_TK_FONT_REGULAR, 16.0f, text);
    float serif_ref = role_width(ref, WUI_TK_FONT_REGULAR, 16.0f, text);
    assert(sans != serif_ref);

    char quoted[160];
    snprintf(quoted, sizeof(quoted), "  'No Such Family' , \"%s\" ,sans-serif", fp->serif_family);
    float serif = desc_width(sys, quoted, WUI_TK_FONT_REGULAR, 0u, false, 16.0f, text);
    assert(serif == serif_ref);
    int idx = last_used_chain(sys);
    assert(idx >= 0);
    const wui_tk_font_dyn_chain *d = &sys->dyn_chains[idx];
    /* The generic family does not resolve with system fonts disabled. */
    assert(d->chain.source_count == 1u);
    const uint32_t src_idx = d->chain.source_indices[0];
    const wui_tk_font_source *src = source_at(sys, src_idx);
    assert(src->live && src->is_dynamic && src->dyn_refs == 1u);
    assert(src->family_hash == wui_tk_font_family_hash(fp->serif_family, strlen(fp->serif_family)));
    /* The dynamic source shares the attached face instead of opening the file again. */
    assert(src->shared_face == source_at(sys, 2u)->shared_face);

    /* Case and whitespace differences select the same cached chain. */
    char raw_upper[96];
    char upper[96];
    snprintf(raw_upper, sizeof(raw_upper), "no such family,%s ,  SANS-SERIF", fp->serif_family);
    ascii_case_copy(upper, sizeof(upper), raw_upper, true);
    assert(desc_width(sys, upper, WUI_TK_FONT_REGULAR, 0u, false, 16.0f, text) == serif_ref);
    assert(last_used_chain(sys) == idx);
    assert(live_chain_count(sys) == 1u);

    /* A different weight or slant is a separate chain that reuses the same dynamic source. */
    (void)desc_width(sys, fp->serif_family, WUI_TK_FONT_REGULAR, 700u, false, 16.0f, text);
    (void)desc_width(sys, fp->serif_family, WUI_TK_FONT_REGULAR, 400u, true, 16.0f, text);
    assert(live_chain_count(sys) == 3u);
    assert(live_dynamic_sources(sys) == 1u);
    assert(source_at(sys, src_idx)->dyn_refs == 3u);
    /* An italic request on an upright face synthesizes the slant only when rasterizing. */
    assert(desc_width(sys, fp->serif_family, WUI_TK_FONT_REGULAR, 400u, true, 16.0f, text) ==
           serif_ref);

    /* Registering a face resets every family chain and releases its dynamic sources. */
    assert(wui_tk_font_add_file(sys, WUI_TK_FONT_ICON, wui_tk_cstr(fp->sans_path), NULL, NULL) ==
           WUI_TK_OK);
    assert(live_chain_count(sys) == 0u);
    assert(live_dynamic_sources(sys) == 0u);
    assert(desc_width(sys, fp->serif_family, WUI_TK_FONT_REGULAR, 0u, false, 16.0f, text) ==
           serif_ref);

    wui_tk_font_system_destroy(ref);
    wui_tk_font_system_destroy(sys);
    printf("test_font_text: attached family resolution OK\n");
}

/* Two chains measure the same word with their own faces, cache it under their own chain IDs,
 * and an evicted chain leaves no word cache entries behind. */
static void test_per_chain_cache_keying(const face_pair *fp) {
    wui_tk_font_system *sys = new_offline_system();
    assert(wui_tk_font_add_file(sys, WUI_TK_FONT_REGULAR, wui_tk_cstr(fp->sans_path), NULL, NULL) ==
           WUI_TK_OK);
    wui_tk_font_source_desc merge = { .flags = WUI_TK_FONT_SOURCE_MERGE };
    assert(wui_tk_font_add_file(sys, WUI_TK_FONT_ICON, wui_tk_cstr(fp->serif_path), &merge, NULL) ==
           WUI_TK_OK);

    const char *word = "Hamburg";
    float w_sans = 0.0f;
    float w_serif = 0.0f;
    int chain_sans = -1;
    int chain_serif = -1;
    /* Distinct sizes miss the measurement cache but share reference-size word shapes.
     * The first two sizes promote each word, the third hits it, and the repeat hits only
     * the measurement cache. */
    const float sizes[] = { 12.0f, 13.0f, 14.0f, 14.0f };
    for (size_t round = 0u; round < sizeof(sizes) / sizeof(sizes[0]); round++) {
        float size = sizes[round];
        float a = desc_width(sys, fp->sans_family, WUI_TK_FONT_REGULAR, 0u, false, size, word);
        chain_sans = last_used_chain(sys);
        float b = desc_width(sys, fp->serif_family, WUI_TK_FONT_REGULAR, 0u, false, size, word);
        chain_serif = last_used_chain(sys);
        assert(sys->word_cache != NULL);
        if (round < 2u) {
            assert(sys->word_cache->hit_count == 0u);
            continue;
        }
        assert(sys->word_cache->hit_count == 2u);
        if (round == 2u) {
            w_sans = a;
            w_serif = b;
            assert(w_sans != w_serif);
        } else {
            assert(a == w_sans);
            assert(b == w_serif);
        }
    }
    assert(chain_sans >= 0 && chain_serif >= 0 && chain_sans != chain_serif);
    uint32_t id_sans = WUI_TK_FONT_ROLE_COUNT + (uint32_t)chain_sans;
    uint32_t id_serif = WUI_TK_FONT_ROLE_COUNT + (uint32_t)chain_serif;
    assert(word_cache_entries(sys, id_sans) == 1u);
    assert(word_cache_entries(sys, id_serif) == 1u);

    /* Evicting the serif chain purges its entries; the sans chain stays live and cached. */
    char family[64];
    for (int i = 0; i < (int)WUI_TK_FONT_DYN_CHAIN_MAX; i++) {
        (void)desc_width(sys, fp->sans_family, WUI_TK_FONT_REGULAR, 0u, false, 14.0f, word);
        snprintf(family, sizeof(family), "Churn %d", i);
        (void)desc_width(sys, family, WUI_TK_FONT_REGULAR, 0u, false, 14.0f, word);
    }
    char sans_key[64];
    ascii_case_copy(sans_key, sizeof(sans_key), fp->sans_family, false);
    assert(sys->dyn_chains[chain_sans].live);
    assert(strcmp(sys->dyn_chains[chain_sans].key, sans_key) == 0);
    assert(word_cache_entries(sys, id_sans) == 1u);
    bool serif_live = false;
    for (uint32_t i = 0u; i < WUI_TK_FONT_DYN_CHAIN_MAX; i++) {
        const wui_tk_font_dyn_chain *d = &sys->dyn_chains[i];
        if (d->live && d->chain.source_count > 0u && (int)i != chain_sans) {
            const wui_tk_font_source *src = &sys->sources[d->chain.source_indices[0] - 1u];
            serif_live = serif_live || src->family_hash == wui_tk_font_family_hash(
                fp->serif_family, strlen(fp->serif_family));
        }
    }
    assert(!serif_live);
    /* The serif chain's slot now serves a churn chain that falls back to the sans role face.
     * Its word cache entries under the reused ID hold its own shapes, not stale serif ones. */
    assert(sys->dyn_chains[chain_serif].live);
    char reused_family[WUI_TK_FONT_FAMILY_KEY_MAX];
    snprintf(reused_family, sizeof(reused_family), "%s", sys->dyn_chains[chain_serif].key);
    assert(strncmp(reused_family, "churn ", 6u) == 0);
    for (size_t i = 0u; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        assert(desc_width(sys, reused_family, WUI_TK_FONT_REGULAR, 0u, false, sizes[i], word) ==
               role_width(sys, WUI_TK_FONT_REGULAR, sizes[i], word));
    }
    assert(word_cache_entries(sys, id_serif) == 1u);
    assert(desc_width(sys, fp->serif_family, WUI_TK_FONT_REGULAR, 0u, false, 14.0f, word) == w_serif);
    assert(desc_width(sys, fp->sans_family, WUI_TK_FONT_REGULAR, 0u, false, 14.0f, word) == w_sans);
    wui_tk_font_system_destroy(sys);
    printf("test_font_text: per-chain cache keying OK\n");
}

/* A quoted family name that contains a comma and the list that the comma would separate are
 * different family lists, so each selects its own chain. */
static void test_family_key_quoting(void) {
    uint8_t bytes[FIXTURE_FONT_MAX_BYTES];
    size_t len = build_fixture("Fixture,Comma", bytes);
    wui_tk_font_system *sys = new_offline_system();
    assert(wui_tk_font_add_bytes(sys, WUI_TK_FONT_ICON, wui_tk_bytes_from(bytes, len), NULL, NULL) ==
           WUI_TK_OK);
    const char *text = "Quoting";
    float role = role_width(sys, WUI_TK_FONT_REGULAR, 14.0f, text);

    float quoted = desc_width(sys, "\"Fixture,Comma\"", WUI_TK_FONT_REGULAR, 0u, false, 14.0f, text);
    int quoted_chain = last_used_chain(sys);
    assert(quoted_chain >= 0 && sys->dyn_chains[quoted_chain].chain.source_count == 1u);
    assert(approx_eq(quoted, fixture_width(text, 14.0f), 0.5f));

    float listed = desc_width(sys, "Fixture,Comma", WUI_TK_FONT_REGULAR, 0u, false, 14.0f, text);
    int listed_chain = last_used_chain(sys);
    assert(listed_chain >= 0 && listed_chain != quoted_chain);
    assert(sys->dyn_chains[listed_chain].chain.source_count == 0u);
    assert(listed == role);
    assert(live_chain_count(sys) == 2u);

    /* Other spellings of each list find that list's chain. */
    (void)desc_width(sys, " fixture ,  COMMA", WUI_TK_FONT_REGULAR, 0u, false, 14.0f, text);
    assert(last_used_chain(sys) == listed_chain);
    (void)desc_width(sys, "'FIXTURE,COMMA'", WUI_TK_FONT_REGULAR, 0u, false, 14.0f, text);
    assert(last_used_chain(sys) == quoted_chain);
    /* An entry that contains the key separator byte is skipped. */
    (void)desc_width(sys, "Bad\x1fName, 'Fixture,Comma'", WUI_TK_FONT_REGULAR, 0u, false, 14.0f,
                     text);
    assert(last_used_chain(sys) == quoted_chain);
    assert(live_chain_count(sys) == 2u);
    wui_tk_font_system_destroy(sys);
    printf("test_font_text: family key quoting OK\n");
}

/* Churning more family faces than the 8-bit word cache source field can number recycles dead
 * source slots: every family keeps resolving, the slot count stays bounded, and the family
 * that resolved first still resolves after the churn. */
static void test_slot_recycling_with_fixtures(void) {
    enum { FAMILIES = 20 };
    wui_tk_font_system *sys = new_offline_system();
    wui_tk_font_source_desc merge = { .flags = WUI_TK_FONT_SOURCE_MERGE };
    char family[32];
    for (int i = 0; i < FAMILIES; i++) {
        uint8_t bytes[FIXTURE_FONT_MAX_BYTES];
        snprintf(family, sizeof(family), FIXTURE_FAMILY " %02d", i);
        size_t len = build_fixture(family, bytes);
        assert(wui_tk_font_add_bytes(sys, WUI_TK_FONT_ICON, wui_tk_bytes_from(bytes, len), &merge,
                                     NULL) == WUI_TK_OK);
    }
    const uint32_t fixed = live_fixed_sources(sys);
    assert(fixed == (uint32_t)FAMILIES);
    const uint32_t bound = fixed + WUI_TK_FONT_DYN_CHAIN_MAX * WUI_TK_FONT_DYN_FACE_MAX;
    assert(bound < WUI_TK_FONT_SOURCE_SLOT_MAX);

    const char *text = "Recycle";
    const float expected = fixture_width(text, 12.0f);
    const uint32_t gen0 = sys->next_generation;
    uint32_t created = 0u;
    uint32_t peak = 0u;
    /* Twenty families cycle through sixteen chains, so every request evicts the least
     * recently used chain, releases its face, and opens a face in a recycled slot. */
    for (int i = 0; created <= 2u * WUI_TK_FONT_SOURCE_SLOT_MAX; i++) {
        assert(i < 4000);
        snprintf(family, sizeof(family), FIXTURE_FAMILY " %02d", i % FAMILIES);
        float w = desc_width(sys, family, WUI_TK_FONT_REGULAR, 0u, false, 12.0f, text);
        int idx = last_used_chain(sys);
        assert(idx >= 0 && sys->dyn_chains[idx].chain.source_count == 1u);
        assert(approx_eq(w, expected, 0.5f));
        assert(sys->source_count <= bound);
        /* Each chain holds a single face here, so the bound is tighter still. */
        assert(sys->source_count <= fixed + WUI_TK_FONT_DYN_CHAIN_MAX);
        peak = sys->source_count > peak ? sys->source_count : peak;
        created = sys->next_generation - gen0;
    }
    snprintf(family, sizeof(family), FIXTURE_FAMILY " %02d", 0);
    (void)desc_width(sys, family, WUI_TK_FONT_REGULAR, 0u, false, 12.0f, text);
    int idx = last_used_chain(sys);
    assert(idx >= 0 && sys->dyn_chains[idx].chain.source_count == 1u);
    const wui_tk_font_source *src = source_at(sys, sys->dyn_chains[idx].chain.source_indices[0]);
    assert(src->family_hash == wui_tk_font_family_hash(family, strlen(family)));
    wui_tk_font_system_destroy(sys);
    printf("test_font_text: slot recycling OK (%u faces opened, peak %u source slots)\n", created,
           peak);
}

static uint32_t g_find_system_calls;

static bool counting_find_system_font(wui_tk_font_system *sys, uint32_t cp, uint32_t weight,
                                      bool italic, char *out_path, size_t out_path_cap,
                                      uint32_t *out_face_index) {
    (void)sys;
    (void)cp;
    (void)weight;
    (void)italic;
    (void)out_path;
    (void)out_path_cap;
    (void)out_face_index;
    g_find_system_calls++;
    return false;
}

/* System fallback records the code points that no platform face covers, so repeated layouts
 * do not repeat the platform lookup until registration, clearing, a family chain reset, or a
 * missing-glyph discard forgets the record. */
static void test_fallback_miss_cache(void) {
    wui_tk_font_system_desc desc = {0};
    wui_tk_font_system *sys = wui_tk_font_system_create(&desc);
    assert(sys != NULL);
    /* The backend copy replaces only the platform lookup with one that counts its calls and
     * never finds a face. */
    static wui_tk_font_backend counting;
    counting = *sys->backend;
    counting.find_system_font = counting_find_system_font;
    sys->backend = &counting;
    assert(wui_tk_font_enable_system_fallback(sys, WUI_TK_FONT_REGULAR, 400u) == WUI_TK_OK);
    assert(wui_tk_font_enable_system_fallback(sys, WUI_TK_FONT_BOLD, 700u) == WUI_TK_OK);

    const char *text = "miss cache";
    float w = role_width(sys, WUI_TK_FONT_REGULAR, 13.0f, text);
    uint32_t calls = g_find_system_calls;
    assert(calls > 0u && sys->fallback_miss_count > 0u);
    for (int i = 0; i < 3; i++) {
        assert(role_width(sys, WUI_TK_FONT_REGULAR, 13.0f, text) == w);
        assert(desc_width(sys, NULL, WUI_TK_FONT_REGULAR, 0u, true, 13.0f, text) == w);
    }
    assert(g_find_system_calls == calls);

    /* A different weight is a separate lookup, recorded on its first miss. */
    (void)role_width(sys, WUI_TK_FONT_BOLD, 13.0f, text);
    assert(g_find_system_calls > calls);
    calls = g_find_system_calls;
    (void)role_width(sys, WUI_TK_FONT_BOLD, 13.0f, text);
    assert(g_find_system_calls == calls);

    (void)wui_tk_font_discard_missing_glyphs(sys);
    assert(sys->fallback_miss_count == 0u);
    (void)role_width(sys, WUI_TK_FONT_REGULAR, 13.0f, text);
    assert(g_find_system_calls > calls);
    calls = g_find_system_calls;

    wui_tk_font_reset_family_chains(sys);
    assert(sys->fallback_miss_count == 0u);
    (void)role_width(sys, WUI_TK_FONT_REGULAR, 13.0f, text);
    assert(g_find_system_calls > calls);
    calls = g_find_system_calls;

    uint8_t bytes[FIXTURE_FONT_MAX_BYTES];
    size_t len = build_fixture(FIXTURE_FAMILY, bytes);
    assert(wui_tk_font_add_bytes(sys, WUI_TK_FONT_ICON, wui_tk_bytes_from(bytes, len), NULL, NULL) ==
           WUI_TK_OK);
    assert(sys->fallback_miss_count == 0u);
    (void)role_width(sys, WUI_TK_FONT_REGULAR, 13.0f, text);
    assert(g_find_system_calls > calls);
    assert(sys->fallback_miss_count > 0u &&
           sys->fallback_miss_count <= WUI_TK_FONT_FALLBACK_MISS_SLOTS);

    wui_tk_font_system_clear(sys);
    assert(sys->fallback_miss_count == 0u);
    wui_tk_font_system_destroy(sys);
    printf("test_font_text: fallback miss cache OK\n");
}

static wui_tk_font_text_metrics role_metrics(wui_tk_font_session *s, uint32_t role) {
    const wui_tk_font_text_style style = { .role = role, .size_px = 20.0f };
    wui_tk_font_text_metrics m;
    assert(wui_tk_font_get_text_metrics(s, &style, &m) == WUI_TK_OK);
    return m;
}

static bool same_metrics(const wui_tk_font_text_metrics *a, const wui_tk_font_text_metrics *b) {
    return a->ascent_px == b->ascent_px && a->descent_px == b->descent_px &&
           a->line_height_px == b->line_height_px && a->baseline_px == b->baseline_px &&
           a->cap_center_px == b->cap_center_px;
}

/* The first system face of a role sets the metrics of that role. It has to be the face for Latin
 * text, whichever character another family first sends to the role. */
static void test_first_character_keeps_role_metrics(void) {
    static const char *const first[] = { NULL, "\xE2\x9C\x93", "\xE6\xBC\xA2\xE5\xAD\x97" };
    static const uint32_t roles[] = { WUI_TK_FONT_REGULAR, WUI_TK_FONT_BOLD };
    uint8_t bytes[FIXTURE_FONT_MAX_BYTES];
    size_t len = build_fixture(FIXTURE_FAMILY, bytes);
    for (size_t r = 0u; r < 2u; r++) {
        wui_tk_font_text_metrics want = {0};
        for (size_t i = 0u; i < sizeof(first) / sizeof(first[0]); i++) {
            wui_tk_font_session *s = NULL;
            assert(wui_tk_font_new_session(&s) == WUI_TK_OK);
            wui_tk_font_begin_frame(s, 1.0f);
            const wui_tk_font_attach_args args = { .role = WUI_TK_FONT_ICON };
            assert(wui_tk_font_attach_memory(s, bytes, len, &args) == WUI_TK_OK);
            if (first[i]) {
                (void)desc_width(wui_tk_font_shared_system(s), FIXTURE_FAMILY, roles[r], 0u, false,
                                 20.0f, first[i]);
            }
            wui_tk_font_text_metrics m = role_metrics(s, roles[r]);
            if (i == 0u) {
                want = m;
            }
            assert(same_metrics(&m, &want));
            wui_tk_font_done_session(s);
        }
    }
    printf("test_font_text: role metrics ignore the first character OK\n");
}

/* Attaching a regular face gives the bold role, which has no faces of its own here, the metrics
 * of that face at once. */
static void test_attach_updates_dependent_roles(void) {
    uint8_t bytes[FIXTURE_FONT_MAX_BYTES];
    size_t len = build_fixture(FIXTURE_FAMILY, bytes);
    wui_tk_font_text_metrics got[2];
    for (int measured_before = 0; measured_before < 2; measured_before++) {
        wui_tk_font_session *s = NULL;
        assert(wui_tk_font_new_session(&s) == WUI_TK_OK);
        wui_tk_font_begin_frame(s, 1.0f);
        if (measured_before) {
            (void)role_metrics(s, WUI_TK_FONT_BOLD);
        }
        const wui_tk_font_attach_args args = { .role = WUI_TK_FONT_REGULAR };
        assert(wui_tk_font_attach_memory(s, bytes, len, &args) == WUI_TK_OK);
        got[measured_before] = role_metrics(s, WUI_TK_FONT_BOLD);
        wui_tk_font_done_session(s);
    }
    assert(same_metrics(&got[0], &got[1]));
    printf("test_font_text: attaching updates dependent roles OK\n");
}

static char g_fallback_path[4096];
static uint32_t g_fallback_face;

/* Claims that one real face serves every character, as a platform with wrong coverage data does. */
static bool claiming_find_system_font(wui_tk_font_system *sys, uint32_t cp, uint32_t weight,
                                      bool italic, char *out_path, size_t out_path_cap,
                                      uint32_t *out_face_index) {
    (void)sys;
    (void)cp;
    (void)weight;
    (void)italic;
    g_find_system_calls++;
    size_t len = strlen(g_fallback_path);
    if (len == 0u || len >= out_path_cap) {
        return false;
    }
    memcpy(out_path, g_fallback_path, len + 1u);
    *out_face_index = g_fallback_face;
    return true;
}

/* A system face that lacks the character it was found for counts as a miss. It must not join the
 * role again on every lookup. */
static void test_fallback_face_without_character(void) {
    wui_tk_font_system_desc desc = {0};
    wui_tk_font_system *sys = wui_tk_font_system_create(&desc);
    assert(sys != NULL);
    g_fallback_path[0] = '\0';
    if (!sys->backend->find_system_font(sys, (uint32_t)'H', 400u, false, g_fallback_path,
                                        sizeof(g_fallback_path), &g_fallback_face)) {
        printf("test_font_text: no system face serves 'H'; skipping the wrong coverage test\n");
        wui_tk_font_system_destroy(sys);
        return;
    }
    static wui_tk_font_backend claiming;
    claiming = *sys->backend;
    claiming.find_system_font = claiming_find_system_font;
    sys->backend = &claiming;
    assert(wui_tk_font_enable_system_fallback(sys, WUI_TK_FONT_REGULAR, 400u) == WUI_TK_OK);
    (void)role_width(sys, WUI_TK_FONT_REGULAR, 13.0f, "Hamburg");
    assert(sys->roles[WUI_TK_FONT_REGULAR].sys_count == 1u);
    /* U+10FFFD is private use and has no glyph in any text face. */
    (void)role_width(sys, WUI_TK_FONT_REGULAR, 13.0f, "\xF4\x8F\xBF\xBD");
    uint32_t calls = g_find_system_calls;
    for (int i = 0; i < 4; i++) {
        (void)role_width(sys, WUI_TK_FONT_REGULAR, 14.0f + (float)i, "\xF4\x8F\xBF\xBD");
    }
    assert(sys->roles[WUI_TK_FONT_REGULAR].sys_count == 1u);
    assert(g_find_system_calls == calls);
    wui_tk_font_system_destroy(sys);
    printf("test_font_text: fallback face without the character OK\n");
}

static size_t session_family_count(wui_tk_font_session *session) {
    wui_tk_font_family_list *list = NULL;
    assert(wui_tk_font_new_family_list(session, &list) == WUI_TK_OK);
    size_t count = list->count;
    for (size_t i = 0u; i < count; ++i) {
        const char *name = list->names[i];
        assert(name && *name);
        if (i == 0u) continue;
        const char *previous = list->names[i - 1u];
#ifdef _WIN32
        int order = _stricmp(previous, name);
#else
        int order = strcasecmp(previous, name);
#endif
        assert(order < 0 || (order == 0 && strcmp(previous, name) < 0));
    }
    wui_tk_font_done_family_list(list);
    return count;
}

static float style_width(wui_tk_font_session *s, const char *family, float size, float dpr,
                         const char *text) {
    wui_tk_font_text_style style = {
        .family = family,
        .size_px = size,
        .device_pixel_ratio = dpr,
    };
    wui_tk_font_text_extent ext;
    assert(wui_tk_font_measure_text_px(s, &style, wui_tk_cstr(text), 0.0f, &ext) == WUI_TK_OK);
    assert(ext.line_count == 1u);
    return ext.width_px;
}

/* Returns true when family resolves to a face that carries its family name. */
static bool family_resolves(wui_tk_font_session *s, wui_tk_font_system *sys, const char *family) {
    (void)style_width(s, family, 16.0f, 1.0f, "Hamburgefonstiv");
    int idx = last_used_chain(sys);
    assert(idx >= 0);
    const wui_tk_font_dyn_chain *d = &sys->dyn_chains[idx];
    if (d->chain.source_count == 0u) {
        return false;
    }
    const wui_tk_font_source *src = &sys->sources[d->chain.source_indices[0] - 1u];
    return src->family_hash == wui_tk_font_family_hash(family, strlen(family));
}

/* Installed families and the generic CSS families resolve through the platform lookup. */
static void test_platform_family_resolution(void) {
    wui_tk_font_session *s = NULL;
    assert(wui_tk_font_new_session(&s) == WUI_TK_OK);
    bool pinned = pin_session_fc(s);
    bool platform_lookup = session_family_count(s) > 0u;
#ifdef _WIN32
    /* All supported Windows versions provide the DirectWrite system collection. */
    assert(platform_lookup);
#endif
    if (!platform_lookup) {
        printf("test_font_text: no platform family list; skipping platform family lookup\n");
        unpin_session_fc(s, pinned);
        wui_tk_font_done_session(s);
        return;
    }
    wui_tk_font_system *sys = wui_tk_font_shared_system(s);
    assert(sys != NULL);
    static const char *const generics[] = {
        "sans-serif", "serif", "monospace", "system-ui", "ui-monospace"
    };
    for (size_t i = 0u; i < sizeof(generics) / sizeof(generics[0]); i++) {
        float w = style_width(s, generics[i], 16.0f, 1.0f, "Hamburgefonstiv");
        assert(w > 0.0f);
        int idx = last_used_chain(sys);
        assert(idx >= 0);
        assert(sys->dyn_chains[idx].chain.source_count == 1u);
    }
    /* A monospace family gives every ASCII letter the same advance. */
    assert(approx_eq(style_width(s, "monospace", 16.0f, 1.0f, "iiiiiiii"),
                style_width(s, "monospace", 16.0f, 1.0f, "MMMMMMMM"), 0.01f));

    static const char *const pairs[][2] = {
        { "DejaVu Sans", "DejaVu Serif" },
        { "Liberation Sans", "Liberation Serif" },
        { "Arial", "Times New Roman" },
        { "Helvetica", "Times" },
    };
    const char *sans = NULL;
    const char *serif = NULL;
    for (size_t i = 0u; i < sizeof(pairs) / sizeof(pairs[0]) && !sans; i++) {
        if (family_resolves(s, sys, pairs[i][0]) && family_resolves(s, sys, pairs[i][1])) {
            sans = pairs[i][0];
            serif = pairs[i][1];
        }
    }
    if (serif && sans) {
        float w_serif = style_width(s, serif, 16.0f, 1.0f, "Hamburgefonstiv");
        float w_sans = style_width(s, sans, 16.0f, 1.0f, "Hamburgefonstiv");
        assert(w_serif != w_sans);
        int idx = last_used_chain(sys);
        const wui_tk_font_source *src =
            &sys->sources[sys->dyn_chains[idx].chain.source_indices[0] - 1u];
        assert(src->family_hash == wui_tk_font_family_hash(sans, strlen(sans)));
        /* An unresolved family is skipped in favor of the next listed family. */
        char list[128];
        snprintf(list, sizeof(list), "Wui Tk Missing Family, %s", serif);
        assert(style_width(s, list, 16.0f, 1.0f, "Hamburgefonstiv") == w_serif);
        /* A bold request resolves the bold face of the family where one is installed. */
        wui_tk_font_text_style bold = { .family = sans, .weight = 700u, .size_px = 16.0f };
        wui_tk_font_text_extent ext;
        assert(wui_tk_font_measure_text_px(s, &bold, wui_tk_cstr("Hamburgefonstiv"), 0.0f, &ext) ==
               WUI_TK_OK);
        idx = last_used_chain(sys);
        src = &sys->sources[sys->dyn_chains[idx].chain.source_indices[0] - 1u];
        assert(src->family_hash == wui_tk_font_family_hash(sans, strlen(sans)));
        if (src->weight >= 600u) {
            assert(ext.width_px > w_sans);
        }
    } else {
        printf("test_font_text: no known sans and serif family pair installed; skipping named lookup\n");
    }

    /* A family that resolves nowhere falls back to the role chain. */
    float role = style_width(s, NULL, 16.0f, 1.0f, "Hamburgefonstiv");
    assert(style_width(s, "Wui Tk Missing Family", 16.0f, 1.0f, "Hamburgefonstiv") == role);
    int idx = last_used_chain(sys);
    assert(idx >= 0 && sys->dyn_chains[idx].chain.source_count == 0u);

    /* An uninstalled font file, attached by path, adds its family to the session's family
     * list, and the family resolves to the attached face. test_attached_fixture_resolution()
     * runs the same family check by default with a fixture font in memory; this file variant
     * runs only when WUI_TK_TEST_UNINSTALLED_TTF names a font file. */
    const char *fixture = getenv("WUI_TK_TEST_UNINSTALLED_TTF");
    if (fixture && fixture[0] != '\0') {
        wui_tk_font_family_list *before = NULL;
        wui_tk_font_family_list *after = NULL;
        assert(wui_tk_font_new_family_list(s, &before) == WUI_TK_OK);
        wui_tk_font_attach_args args = { .role = WUI_TK_FONT_ICON };
        assert(wui_tk_font_attach_file(s, fixture, &args) == WUI_TK_OK);
        assert(wui_tk_font_new_family_list(s, &after) == WUI_TK_OK);
        const char *added = NULL;
        for (size_t i = 0u; i < after->count && !added; i++) {
            bool known = false;
            for (size_t j = 0u; j < before->count && !known; j++) {
                known = strcmp(after->names[i], before->names[j]) == 0;
            }
            added = known ? NULL : after->names[i];
        }
        uint32_t attached_idx = 0u;
        for (uint32_t i = 0u; i < sys->source_count; i++) {
            if (sys->sources[i].live && sys->sources[i].role == WUI_TK_FONT_ICON &&
                !sys->sources[i].is_system_fallback && !sys->sources[i].is_dynamic) {
                attached_idx = i + 1u;
            }
        }
        assert(attached_idx != 0u);
        if (added) {
            (void)style_width(s, added, 16.0f, 1.0f, "Hamburgefonstiv");
            idx = last_used_chain(sys);
            assert(idx >= 0 && sys->dyn_chains[idx].chain.source_count == 1u);
            const wui_tk_font_source *src = source_at(sys, sys->dyn_chains[idx].chain.source_indices[0]);
            assert(src->shared_face == source_at(sys, attached_idx)->shared_face);
            printf("test_font_text: fixture family \"%s\" resolves to the attached face\n", added);
        } else {
            printf("test_font_text: fixture family already installed; skipping fixture lookup\n");
        }
        wui_tk_font_done_family_list(after);
        wui_tk_font_done_family_list(before);
    }
    unpin_session_fc(s, pinned);
    wui_tk_font_done_session(s);
    printf("test_font_text: platform family resolution OK\n");
}

/* With the platform family lookup enabled, a family that no platform installs resolves to the
 * face that the session attached from memory, and the family chain measures with that face. */
static void test_attached_fixture_resolution(void) {
    uint8_t bytes[FIXTURE_FONT_MAX_BYTES];
    size_t len = build_fixture(FIXTURE_FAMILY, bytes);
    wui_tk_font_session *s = NULL;
    assert(wui_tk_font_new_session(&s) == WUI_TK_OK);
    bool pinned = pin_session_fc(s);
    wui_tk_font_system *sys = wui_tk_font_shared_system(s);
    assert(sys != NULL);
    const char *text = "Hamburgefonstiv";

    float role = style_width(s, NULL, 16.0f, 1.0f, text);
    assert(style_width(s, FIXTURE_FAMILY, 16.0f, 1.0f, text) == role);
    int idx = last_used_chain(sys);
    assert(idx >= 0 && sys->dyn_chains[idx].chain.source_count == 0u);

    wui_tk_font_attach_args args = { .role = WUI_TK_FONT_ICON };
    assert(wui_tk_font_attach_memory(s, bytes, len, &args) == WUI_TK_OK);
    const uint32_t attached = attached_source(sys, WUI_TK_FONT_ICON);
    assert(attached != 0u);
    assert(source_at(sys, attached)->family_hash ==
           wui_tk_font_family_hash(FIXTURE_FAMILY, strlen(FIXTURE_FAMILY)));

    float w = style_width(s, "Wui Tk Missing Family, 'WUI TK FIXTURE', sans-serif", 16.0f, 1.0f,
                          text);
    assert(approx_eq(w, fixture_width(text, 16.0f), 0.5f));
    idx = last_used_chain(sys);
    assert(idx >= 0 && sys->dyn_chains[idx].chain.source_count >= 1u);
    const wui_tk_font_source *src = source_at(sys, sys->dyn_chains[idx].chain.source_indices[0]);
    assert(src->is_dynamic);
    assert(src->shared_face == source_at(sys, attached)->shared_face);
    /* Physical sizes scale with the ratio. */
    assert(approx_eq(style_width(s, FIXTURE_FAMILY, 32.0f, 2.0f, text), 2.0f * w, 0.5f));
    unpin_session_fc(s, pinned);
    wui_tk_font_done_session(s);
    printf("test_font_text: attached fixture family resolution OK\n");
}

/* Churning many families keeps at most WUI_TK_FONT_DYN_CHAIN_MAX chains, bounds the source
 * slots, and recycles dead source slots, so a family resolves after more cumulative family
 * faces than 8-bit slot indexes can number. */
static void test_lru_bound_and_recycling(void) {
    wui_tk_font_session *s = NULL;
    assert(wui_tk_font_new_session(&s) == WUI_TK_OK);
    /* Pin Fontconfig for this session so hundreds of family lookups reuse one configuration
     * instead of reloading and unmapping libfontconfig per query. */
    bool pinned = pin_session_fc(s);
    wui_tk_font_system *sys = wui_tk_font_shared_system(s);
    assert(sys != NULL);

    wui_tk_font_family_list *list = NULL;
    assert(wui_tk_font_new_family_list(s, &list) == WUI_TK_OK);
    size_t real = list->count;
    char family[300];
    uint32_t max_sources = 0u;
    const uint32_t gen0 = sys->next_generation;
    char early[300] = "";
    wui_tk_font_text_style early_style = {0};
    const bool must_recycle = real >= 7u * (WUI_TK_FONT_DYN_CHAIN_MAX + 1u);
    for (size_t i = 0u; i < 600u; i++) {
        if (i >= 64u && early[0] != '\0' &&
            (!must_recycle || sys->next_generation - gen0 > WUI_TK_FONT_SOURCE_SLOT_MAX)) {
            break;
        }
        /* Mix multi-entry missing lists early without spending 200+ extra Fontconfig lookups. */
        if (real > 0u && !(i < 24u && (i % 3u) == 2u)) {
            snprintf(family, sizeof(family), "%s", list->names[(i * 7u) % real]);
        } else {
            snprintf(family, sizeof(family), "Missing %zu, Missing %zu b", i, i);
        }
        wui_tk_font_text_style style = {
            .family = family,
            .weight = (uint32_t)(100u * (1u + i % 9u)),
            .italic = (i % 4u) == 0u,
            .size_px = 12.0f + (float)(i % 3u),
        };
        wui_tk_font_text_metrics m;
        assert(wui_tk_font_get_text_metrics(s, &style, &m) == WUI_TK_OK);
        assert(m.line_height_px > 0.0f);
        assert(live_chain_count(sys) <= WUI_TK_FONT_DYN_CHAIN_MAX);
        assert(live_dynamic_sources(sys) <= WUI_TK_FONT_DYN_CHAIN_MAX * WUI_TK_FONT_DYN_FACE_MAX);
        /* Family faces reuse dead slots, so they never occupy more slots than the chains can
         * hold at once, next to the role and system fallback faces. */
        const uint32_t bound =
            live_fixed_sources(sys) + WUI_TK_FONT_DYN_CHAIN_MAX * WUI_TK_FONT_DYN_FACE_MAX;
        assert(bound < WUI_TK_FONT_SOURCE_SLOT_MAX);
        assert(sys->source_count <= bound);
        if (sys->source_count > max_sources) {
            max_sources = sys->source_count;
        }
        int idx = last_used_chain(sys);
        if (early[0] == '\0' && idx >= 0 && sys->dyn_chains[idx].chain.source_count == 1u) {
            snprintf(early, sizeof(early), "%s", family);
            early_style = style;
            early_style.family = early;
        }
    }

    /* A request for an installed family opens a face unless a cached chain still holds it.
     * With stride 7 through at least 7 * (WUI_TK_FONT_DYN_CHAIN_MAX + 1) families, a family
     * repeats only after its chain has been evicted, so further requests keep opening faces
     * while dead source slots are recycled. Broken recycling stalls the count at the slot
     * limit, and the request cap below fails the test instead of skipping the check. */
    for (size_t i = 0u; must_recycle && sys->next_generation - gen0 <= WUI_TK_FONT_SOURCE_SLOT_MAX;
         i++) {
        assert(i < 4u * WUI_TK_FONT_SOURCE_SLOT_MAX);
        snprintf(family, sizeof(family), "%s", list->names[(i * 7u) % real]);
        wui_tk_font_text_style style = {
            .family = family,
            .weight = (uint32_t)(100u * (1u + i % 9u)),
            .italic = (i % 4u) == 0u,
            .size_px = 12.0f + (float)(i % 3u),
        };
        wui_tk_font_text_metrics m;
        assert(wui_tk_font_get_text_metrics(s, &style, &m) == WUI_TK_OK);
        assert(sys->source_count < WUI_TK_FONT_SOURCE_SLOT_MAX);
    }
    wui_tk_font_done_family_list(list);

    /* After more cumulative family faces than slot indexes below 256, the family that
     * resolved first resolves again once its chain has been evicted. */
    const uint32_t opened = sys->next_generation - gen0;
    if (must_recycle) {
        assert(early[0] != '\0' && opened > WUI_TK_FONT_SOURCE_SLOT_MAX);
    }
    if (early[0] != '\0' && opened > WUI_TK_FONT_SOURCE_SLOT_MAX) {
        wui_tk_font_text_metrics m;
        for (int i = 0; i < (int)WUI_TK_FONT_DYN_CHAIN_MAX; i++) {
            snprintf(family, sizeof(family), "Evict Early %d", i);
            wui_tk_font_text_style churn = { .family = family, .size_px = 13.0f };
            assert(wui_tk_font_get_text_metrics(s, &churn, &m) == WUI_TK_OK);
        }
        assert(wui_tk_font_get_text_metrics(s, &early_style, &m) == WUI_TK_OK);
        int idx = last_used_chain(sys);
        assert(idx >= 0 && sys->dyn_chains[idx].chain.source_count == 1u);
    } else {
        printf("test_font_text: %zu installed families and %u family faces opened; skipping "
               "late resolution of an early family (test_slot_recycling_with_fixtures covers "
               "it)\n", real, opened);
    }

    /* A chain touched between churn steps survives; one left untouched is evicted. */
    wui_tk_font_text_style keep = { .family = "Keep Me, Also Missing", .size_px = 13.0f };
    wui_tk_font_text_metrics m;
    assert(wui_tk_font_get_text_metrics(s, &keep, &m) == WUI_TK_OK);
    int kept = last_used_chain(sys);
    assert(kept >= 0);
    assert(strcmp(sys->dyn_chains[kept].key, "keep me\x1f" "also missing") == 0);
    for (int i = 0; i < (int)WUI_TK_FONT_DYN_CHAIN_MAX + 4; i++) {
        snprintf(family, sizeof(family), "Evictor %d", i);
        wui_tk_font_text_style churn = { .family = family, .size_px = 13.0f };
        assert(wui_tk_font_get_text_metrics(s, &churn, &m) == WUI_TK_OK);
        assert(wui_tk_font_get_text_metrics(s, &keep, &m) == WUI_TK_OK);
        assert(last_used_chain(sys) == kept);
    }
    for (int i = 0; i < (int)WUI_TK_FONT_DYN_CHAIN_MAX; i++) {
        snprintf(family, sizeof(family), "Final %d", i);
        wui_tk_font_text_style churn = { .family = family, .size_px = 13.0f };
        assert(wui_tk_font_get_text_metrics(s, &churn, &m) == WUI_TK_OK);
    }
    for (uint32_t i = 0u; i < WUI_TK_FONT_DYN_CHAIN_MAX; i++) {
        assert(!sys->dyn_chains[i].live ||
               strcmp(sys->dyn_chains[i].key, "keep me\x1f" "also missing") != 0);
    }
    printf("test_font_text: LRU bound OK (%zu installed families, %u family faces opened, peak "
           "%u source slots)\n", real, opened, max_sources);
    unpin_session_fc(s, pinned);
    wui_tk_font_done_session(s);
}

/* Physical inputs convert to logical units and back without touching the font system's
 * device pixel ratio. */
static void test_dpr_conversion(void) {
    wui_tk_font_session *s = NULL;
    assert(wui_tk_font_new_session(&s) == WUI_TK_OK);
    bool pinned = pin_session_fc(s);
    wui_tk_font_system *sys = wui_tk_font_shared_system(s);
    assert(sys != NULL);
    const char *text = "Device pixel ratio 123";
    const char *family = "sans-serif";

    /* Shaped advances do not depend on the ratio, so widths and caret positions scale with the
     * size. The built-in 5x7 font snaps its cell width to the device pixels of the style's
     * ratio, so a fontless platform skips the checks that compare them across ratios. */
    const bool shaped = session_family_count(s) > 0u;
    float w1 = style_width(s, family, 13.0f, 1.0f, text);
    float w2 = style_width(s, family, 26.0f, 2.0f, text);
    float w15 = style_width(s, family, 19.5f, 1.5f, text);
    assert(w1 > 0.0f && w2 > 0.0f && w15 > 0.0f);
    if (shaped) {
        assert(approx_eq(w2, 2.0f * w1, 0.5f));
        assert(approx_eq(w15, 1.5f * w1, 0.5f));
    }
    assert(wui_tk_font_system_get_dpr(sys) == 1.0f);

    wui_tk_font_text_style s1 = { .family = family, .size_px = 13.0f, .device_pixel_ratio = 1.0f };
    wui_tk_font_text_style s2 = { .family = family, .size_px = 26.0f, .device_pixel_ratio = 2.0f };
    wui_tk_font_text_metrics m1;
    wui_tk_font_text_metrics m2;
    assert(wui_tk_font_get_text_metrics(s, &s1, &m1) == WUI_TK_OK);
    assert(wui_tk_font_get_text_metrics(s, &s2, &m2) == WUI_TK_OK);
    assert(approx_eq(m2.line_height_px, 2.0f * m1.line_height_px, 0.01f));
    /* Each style snaps its baseline and ascent to the device pixels of its own ratio, so the
     * 2x values are whole physical pixels within one pixel of twice the 1x values. */
    assert(m2.baseline_px == roundf(m2.baseline_px) && m2.ascent_px == roundf(m2.ascent_px));
    assert(approx_eq(m2.baseline_px, 2.0f * m1.baseline_px, 1.0f));
    assert(approx_eq(m2.ascent_px, 2.0f * m1.ascent_px, 1.0f));
    assert(wui_tk_font_system_get_dpr(sys) == 1.0f);

    /* With the frames at 2x, a style measures the same width as with the frames at 1x,
     * because measurement uses the style's ratio. The 5x7 font follows the same rule, so
     * this check also runs on a fontless platform. */
    wui_tk_font_begin_frame(s, 2.0f);
    assert(wui_tk_font_system_get_dpr(sys) == 2.0f);
    assert(style_width(s, family, 26.0f, 2.0f, text) == w2);
    float x1 = 0.0f;
    float x2 = 0.0f;
    assert(wui_tk_font_get_caret_x(s, &s1, wui_tk_cstr(text), 6u, &x1) == WUI_TK_OK);
    assert(wui_tk_font_get_caret_x(s, &s2, wui_tk_cstr(text), 6u, &x2) == WUI_TK_OK);
    assert(x1 > 0.0f && x2 > 0.0f);
    if (shaped) {
        assert(approx_eq(x2, 2.0f * x1, 0.5f));
    }
    size_t off = 0u;
    assert(wui_tk_font_hit_test_text(s, &s2, wui_tk_cstr(text), x2 + 0.1f, &off, NULL) == WUI_TK_OK);
    assert(off == 6u);
    assert(wui_tk_font_system_get_dpr(sys) == 2.0f);

    /* Zero size and ratio select 13 logical pixels at ratio 1. */
    wui_tk_font_text_style zero = {0};
    wui_tk_font_text_metrics mz;
    assert(wui_tk_font_get_text_metrics(s, &zero, &mz) == WUI_TK_OK);
    assert(mz.line_height_px == 13.0f);
    assert(wui_tk_font_get_text_metrics(s, NULL, &mz) == WUI_TK_OK);
    assert(mz.line_height_px == 13.0f);
    unpin_session_fc(s, pinned);
    wui_tk_font_done_session(s);
    printf("test_font_text: DPR conversion OK\n");
}

static bool is_boundary(size_t off, const size_t *bounds, size_t count) {
    for (size_t i = 0u; i < count; i++) {
        if (bounds[i] == off) {
            return true;
        }
    }
    return false;
}

/* Caret, hit-test, and fit results land on grapheme boundaries of multi-byte UTF-8. */
static void test_caret_helpers_multibyte(void) {
    wui_tk_font_session *s = NULL;
    assert(wui_tk_font_new_session(&s) == WUI_TK_OK);
    bool pinned = pin_session_fc(s);
    /* a, e-acute (2 bytes), euro sign (3), U+1F600 (4), e + combining acute (1 + 2), x. */
    static const char text[] = "a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80" "e\xCC\x81" "x";
    static const size_t bounds[] = { 0u, 1u, 3u, 6u, 10u, 13u, 14u };
    const size_t nb = sizeof(bounds) / sizeof(bounds[0]);
    wui_tk_str str = wui_tk_str_from(text, sizeof(text) - 1u);
    assert(str.len == 14u);
    wui_tk_font_text_style style = { .family = "sans-serif", .size_px = 18.0f };

    float xs[sizeof(bounds) / sizeof(bounds[0])];
    for (size_t i = 0u; i < nb; i++) {
        assert(wui_tk_font_get_caret_x(s, &style, str, bounds[i], &xs[i]) == WUI_TK_OK);
        if (i > 0u) {
            assert(xs[i] >= xs[i - 1u]);
        }
    }
    assert(xs[0] == 0.0f && xs[nb - 1u] > 0.0f);
    wui_tk_font_text_extent ext;
    assert(wui_tk_font_measure_text_px(s, &style, str, 0.0f, &ext) == WUI_TK_OK);
    assert(approx_eq(ext.width_px, xs[nb - 1u], 0.01f));

    /* An offset inside a UTF-8 sequence or a grapheme cluster selects the cluster start. */
    float x = 0.0f;
    assert(wui_tk_font_get_caret_x(s, &style, str, 2u, &x) == WUI_TK_OK && x == xs[1]);
    assert(wui_tk_font_get_caret_x(s, &style, str, 8u, &x) == WUI_TK_OK && x == xs[3]);
    assert(wui_tk_font_get_caret_x(s, &style, str, 11u, &x) == WUI_TK_OK && x == xs[4]);
    assert(wui_tk_font_get_caret_x(s, &style, str, 12u, &x) == WUI_TK_OK && x == xs[4]);
    assert(wui_tk_font_get_caret_x(s, &style, str, 999u, &x) == WUI_TK_OK && x == xs[nb - 1u]);

    for (float px = -5.0f; px < xs[nb - 1u] + 20.0f; px += 0.75f) {
        size_t off = 99u;
        float cx = -1.0f;
        assert(wui_tk_font_hit_test_text(s, &style, str, px, &off, &cx) == WUI_TK_OK);
        assert(is_boundary(off, bounds, nb));
        size_t len = 99u;
        float fw = -1.0f;
        assert(wui_tk_font_fit_text(s, &style, str, px, &len, &fw) == WUI_TK_OK);
        assert(is_boundary(len, bounds, nb));
        assert(fw <= (px > 0.0f ? px : 0.0f) + 0.01f);
        /* The fitted prefix is the longest: the next boundary does not fit. */
        for (size_t i = 0u; i + 1u < nb; i++) {
            if (bounds[i] == len) {
                assert(xs[i + 1u] > px || px <= 0.0f);
                assert(approx_eq(fw, xs[i], 0.01f));
            }
        }
    }
    for (size_t i = 0u; i < nb; i++) {
        size_t off = 0u;
        assert(wui_tk_font_hit_test_text(s, &style, str, xs[i], &off, NULL) == WUI_TK_OK);
        bool tie = (i > 0u && xs[i] == xs[i - 1u]) || (i + 1u < nb && xs[i] == xs[i + 1u]);
        if (!tie) {
            assert(off == bounds[i]);
        }
    }

    /* A new complete line should fit just as it does after its metrics
     * are cached. A smaller limit must still stop at a grapheme boundary. */
    const char *lines[] = { "Ln 55, Col 101", "office", "a\xCC\x81xy", "x\tX" };
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); ++i) {
        wui_tk_str sample = wui_tk_cstr(lines[i]);
        size_t n;
        float w, again;
        assert(wui_tk_font_fit_text(s, &style, sample, 10000.0f, &n, &w) == WUI_TK_OK);
        assert(n == sample.len && w > 0.0f);
        assert(wui_tk_font_fit_text(s, &style, sample, w, &n, &again) == WUI_TK_OK);
        assert(n == sample.len && approx_eq(w, again, 0.01f));
        assert(wui_tk_font_fit_text(s, &style, sample, w / 2, &n, &again) == WUI_TK_OK);
        assert(n < sample.len && again <= w / 2 + 0.01f);
        if (i == 2u) assert(n == 0u || n >= 3u);
    }

    /* The helpers measure the first line; a CRLF ending stays outside the line. */
    wui_tk_str two = wui_tk_cstr("ab\r\ncd");
    size_t len = 0u;
    assert(wui_tk_font_fit_text(s, &style, two, 1000.0f, &len, NULL) == WUI_TK_OK && len == 2u);
    size_t off = 0u;
    assert(wui_tk_font_hit_test_text(s, &style, two, 1000.0f, &off, NULL) == WUI_TK_OK && off == 2u);
    float x_ab = 0.0f;
    float x_far = 0.0f;
    assert(wui_tk_font_get_caret_x(s, &style, two, 2u, &x_ab) == WUI_TK_OK);
    assert(wui_tk_font_get_caret_x(s, &style, two, 5u, &x_far) == WUI_TK_OK);
    assert(x_ab > 0.0f && x_ab == x_far);
    assert(wui_tk_font_measure_text_px(s, &style, two, 0.0f, &ext) == WUI_TK_OK);
    assert(ext.line_count == 2u);

    /* Wrapping splits at spaces. */
    wui_tk_str words = wui_tk_cstr("alpha beta gamma delta");
    assert(wui_tk_font_measure_text_px(s, &style, words, 0.0f, &ext) == WUI_TK_OK);
    float full = ext.width_px;
    assert(wui_tk_font_measure_text_px(s, &style, words, full * 0.6f, &ext) == WUI_TK_OK);
    assert(ext.line_count >= 2u && ext.width_px <= full * 0.6f + 0.01f);

    /* Empty text measures one empty line and every caret helper returns offset 0. */
    wui_tk_str empty = wui_tk_str_from(NULL, 0u);
    assert(wui_tk_font_measure_text_px(s, &style, empty, 0.0f, &ext) == WUI_TK_OK);
    assert(ext.width_px == 0.0f && ext.line_count == 1u && ext.height_px > 0.0f);
    assert(wui_tk_font_hit_test_text(s, &style, empty, 50.0f, &off, NULL) == WUI_TK_OK && off == 0u);
    assert(wui_tk_font_fit_text(s, &style, empty, 50.0f, &len, NULL) == WUI_TK_OK && len == 0u);
    assert(wui_tk_font_get_caret_x(s, &style, empty, 3u, &x) == WUI_TK_OK && x == 0.0f);
    unpin_session_fc(s, pinned);
    wui_tk_font_done_session(s);
    printf("test_font_text: caret helpers on multi-byte UTF-8 OK\n");
}

static void test_validation(void) {
    wui_tk_font_session *s = NULL;
    assert(wui_tk_font_new_session(&s) == WUI_TK_OK);
    wui_tk_font_text_metrics m;
    wui_tk_font_text_extent ext;
    size_t off = 0u;
    float x = 0.0f;
    wui_tk_str text = wui_tk_cstr("abc");
    assert(wui_tk_font_get_text_metrics(NULL, NULL, &m) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_get_text_metrics(s, NULL, NULL) == WUI_TK_ERR_INVALID_ARG);
    wui_tk_font_text_style bad = { .role = WUI_TK_FONT_ROLE_COUNT };
    assert(wui_tk_font_get_text_metrics(s, &bad, &m) == WUI_TK_ERR_INVALID_ARG);
    bad = (wui_tk_font_text_style){ .weight = 1001u };
    assert(wui_tk_font_measure_text_px(s, &bad, text, 0.0f, &ext) == WUI_TK_ERR_INVALID_ARG);
    bad = (wui_tk_font_text_style){ .size_px = -1.0f };
    assert(wui_tk_font_hit_test_text(s, &bad, text, 1.0f, &off, NULL) == WUI_TK_ERR_INVALID_ARG);
    bad = (wui_tk_font_text_style){ .device_pixel_ratio = NAN };
    assert(wui_tk_font_get_caret_x(s, &bad, text, 1u, &x) == WUI_TK_ERR_INVALID_ARG);
    bad = (wui_tk_font_text_style){ .size_px = 9000.0f };
    assert(wui_tk_font_fit_text(s, &bad, text, 10.0f, &off, NULL) == WUI_TK_ERR_INVALID_ARG);
    wui_tk_str broken = wui_tk_str_from(NULL, 3u);
    assert(wui_tk_font_measure_text_px(s, NULL, broken, 0.0f, &ext) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_hit_test_text(s, NULL, text, INFINITY, &off, NULL) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_fit_text(s, NULL, text, NAN, &off, NULL) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_fit_text(s, NULL, text, 10.0f, NULL, NULL) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_get_caret_x(s, NULL, text, 1u, NULL) == WUI_TK_ERR_INVALID_ARG);
    wui_tk_font_done_session(s);
    printf("test_font_text: validation OK\n");
}

typedef struct isolation_job {
    wui_tk_font_session *session;
    const char *family;
    float expected;
    int iterations;
} isolation_job;

static void *isolation_worker(void *arg) {
    isolation_job *job = (isolation_job *)arg;
    char churn[64];
    for (int i = 0; i < job->iterations; i++) {
        float w = style_width(job->session, job->family, 15.0f, 1.0f, "Isolation");
        assert(w == job->expected);
        snprintf(churn, sizeof(churn), "Churn %d", i);
        (void)style_width(job->session, churn, 15.0f, 1.0f, "Isolation");
    }
    return NULL;
}

/* Sessions keep separate family chains: an attachment or churn in one session never reaches
 * the other, and both measure concurrently. */
static void test_session_isolation(const face_pair *fp) {
    wui_tk_font_session *a = NULL;
    wui_tk_font_session *b = NULL;
    assert(wui_tk_font_new_session(&a) == WUI_TK_OK);
    assert(wui_tk_font_new_session(&b) == WUI_TK_OK);
    bool pin_a = pin_session_fc(a);
    bool pin_b = pin_session_fc(b);
    wui_tk_font_attach_args args = { .role = WUI_TK_FONT_REGULAR };
    assert(wui_tk_font_attach_file(a, fp->sans_path, &args) == WUI_TK_OK);
    assert(wui_tk_font_attach_file(b, fp->serif_path, &args) == WUI_TK_OK);

    float a_role = style_width(a, NULL, 15.0f, 1.0f, "Isolation");
    float b_role = style_width(b, NULL, 15.0f, 1.0f, "Isolation");
    assert(a_role != b_role);
    /* Each session resolves the family attached to it without a platform lookup winning. */
    float a_sans = style_width(a, fp->sans_family, 15.0f, 1.0f, "Isolation");
    float b_serif = style_width(b, fp->serif_family, 15.0f, 1.0f, "Isolation");
    assert(a_sans == a_role);
    assert(b_serif == b_role);

    wui_tk_font_system *sa = wui_tk_font_shared_system_peek(a);
    wui_tk_font_system *sb = wui_tk_font_shared_system_peek(b);
    assert(sa && sb && sa != sb && sa->dyn_chains != sb->dyn_chains);
    int b_chain = last_used_chain(sb);
    assert(b_chain >= 0);
    uint64_t b_use = sb->dyn_chains[b_chain].last_use;
    char family[64];
    for (int i = 0; i < (int)WUI_TK_FONT_DYN_CHAIN_MAX + 4; i++) {
        snprintf(family, sizeof(family), "A Churn %d", i);
        (void)style_width(a, family, 15.0f, 1.0f, "Isolation");
    }
    assert(sb->dyn_chains[b_chain].live && sb->dyn_chains[b_chain].last_use == b_use);

#ifndef _WIN32
    isolation_job ja = { a, fp->sans_family, a_sans, (int)WUI_TK_FONT_DYN_CHAIN_MAX + 4 };
    isolation_job jb = { b, fp->serif_family, b_serif, (int)WUI_TK_FONT_DYN_CHAIN_MAX + 4 };
    pthread_t ta;
    pthread_t tb;
    assert(pthread_create(&ta, NULL, isolation_worker, &ja) == 0);
    assert(pthread_create(&tb, NULL, isolation_worker, &jb) == 0);
    assert(pthread_join(ta, NULL) == 0);
    assert(pthread_join(tb, NULL) == 0);
#else
    (void)isolation_worker;
#endif
    unpin_session_fc(a, pin_a);
    wui_tk_font_done_session(a);
    assert(style_width(b, fp->serif_family, 15.0f, 1.0f, "Isolation") == b_serif);
    unpin_session_fc(b, pin_b);
    wui_tk_font_done_session(b);
    printf("test_font_text: session isolation OK\n");
}

/* wui_tk_font_shape_run_arena_desc() shapes through a family chain with a line height, and
 * measuring new chains and sizes calibrates cap metrics without packing glyphs into the atlas. */
static void test_shape_arena_desc_and_calibration(void) {
    wui_tk_font_system *sys = new_offline_system();
    uint8_t bytes[FIXTURE_FONT_MAX_BYTES];
    size_t len = build_fixture(FIXTURE_FAMILY, bytes);
    wui_tk_font_source_desc merge = { .flags = WUI_TK_FONT_SOURCE_MERGE };
    assert(wui_tk_font_add_bytes(sys, WUI_TK_FONT_ICON, wui_tk_bytes_from(bytes, len), &merge,
                                 NULL) == WUI_TK_OK);

    wui_tk_glyph_atlas atlas;
    assert(wui_tk_font_get_atlas(sys, &atlas) == WUI_TK_OK);
    const uint64_t serial = atlas.upload_serial;
    for (int k = 0; k < 64; k++) {
        float size = 9.0f + 1.5f * (float)k;
        wui_tk_font_desc desc = {
            .size_px = size,
            .weight = (k % 2) ? 700u : 400u,
            .flags = (k % 3) ? 0u : (uint32_t)WUI_TK_FONT_DESC_ITALIC,
            .family_list = wui_tk_cstr(FIXTURE_FAMILY),
        };
        wui_tk_font_metrics m;
        assert(wui_tk_font_get_metrics_desc(sys, &desc, &m) == WUI_TK_OK);
        /* The fixture's capital box spans 0.7 em above the baseline. */
        assert(fabsf(m.cap_height_px - 0.7f * size) < 1.01f);
        assert(wui_tk_font_measure_text_desc(sys, &desc, wui_tk_cstr("Hi there"), 0.0f, NULL) ==
               WUI_TK_OK);
    }
    assert(wui_tk_font_get_atlas(sys, &atlas) == WUI_TK_OK);
    assert(atlas.upload_serial == serial && !sys->atlas.overflowed);

    wui_tk_arena arena = {0};
    wui_tk_font_desc desc = { .size_px = 20.0f, .family_list = wui_tk_cstr(FIXTURE_FAMILY) };
    wui_tk_shaped_glyph *glyphs = NULL;
    uint32_t count = 0u;
    wui_tk_text_bounds b;
    assert(wui_tk_font_shape_run_arena_desc(sys, &desc, wui_tk_vec2f_make(5.0f, 7.0f),
                                            wui_tk_cstr("HH HH"), 40.0f, 30.0f, &arena, &glyphs,
                                            &count, &b) == WUI_TK_OK);
    assert(count == 5u && glyphs != NULL && b.line_count == 2u);
    assert(approx_eq(b.height, 60.0f, 0.01f));
    int idx = last_used_chain(sys);
    assert(idx >= 0 && sys->dyn_chains[idx].chain.source_count == 1u);
    /* The second line starts 30 pixels below the first, both lines start at the origin, and
     * a line height above the font size adds half of the difference above each line. */
    wui_tk_shaped_glyph *ref = NULL;
    uint32_t ref_count = 0u;
    assert(wui_tk_font_shape_run_arena_desc(sys, &desc, wui_tk_vec2f_make(5.0f, 7.0f),
                                            wui_tk_cstr("HH"), 0.0f, 0.0f, &arena, &ref,
                                            &ref_count, NULL) == WUI_TK_OK);
    assert(ref_count == 2u);
    assert(approx_eq(glyphs[0].quad.x, ref[0].quad.x, 0.01f));
    assert(approx_eq(glyphs[3].quad.x, ref[0].quad.x, 0.01f));
    assert(approx_eq(glyphs[3].quad.y - glyphs[0].quad.y, 30.0f, 0.01f));
    assert(approx_eq(glyphs[0].quad.y, ref[0].quad.y + 5.0f, 0.01f));
    assert(wui_tk_font_get_atlas(sys, &atlas) == WUI_TK_OK);
    assert(atlas.upload_serial != serial);

    /* NULL text data with a length fails validation. */
    assert(wui_tk_font_shape_run_arena_desc(sys, &desc, wui_tk_vec2f_make(0.0f, 0.0f),
                                            wui_tk_str_from(NULL, 4u), 0.0f, 0.0f, &arena,
                                            &glyphs, &count, NULL) == WUI_TK_ERR_INVALID_ARG);
    wui_tk_arena_destroy(&arena);
    wui_tk_font_system_destroy(sys);
    printf("test_font_text: desc shaping with line height and atlas-free calibration OK\n");
}

/* A role without attached faces takes its line metrics from the system fallback face that
 * draws the capital H, which equal the metrics of that face attached to the role, instead of
 * the shorter built-in 5x7 metrics. Skips when no system face serves the letter. */
static void test_empty_role_fallback_metrics(void) {
    wui_tk_font_session *bare = NULL;
    assert(wui_tk_font_new_session(&bare) == WUI_TK_OK);
    wui_tk_font_begin_frame(bare, 1.0f);
    const wui_tk_font_text_style style = { .size_px = 13.0f };
    wui_tk_font_text_metrics fallback;
    assert(wui_tk_font_get_text_metrics(bare, &style, &fallback) == WUI_TK_OK);

    wui_tk_font_system *sys = wui_tk_font_shared_system(bare);
    assert(sys != NULL);
    char path[4096] = {0};
    long face_index = 0;
    wui_tk_font_mutex_lock(&sys->mutex);
    uint32_t idx = wui_tk_font_resolve_source_locked(sys, WUI_TK_FONT_REGULAR, (uint32_t)'H', 0u);
    if (idx > 0u) {
        const wui_tk_font_source *src = source_at(sys, idx);
        if (src->blob && src->blob->path && strlen(src->blob->path) < sizeof(path)) {
            memcpy(path, src->blob->path, strlen(src->blob->path) + 1u);
            face_index = (long)src->face_index;
        }
    }
    wui_tk_font_mutex_unlock(&sys->mutex);
    if (path[0] == '\0') {
        printf("test_font_text: no system face serves 'H'; skipping empty role metrics\n");
        wui_tk_font_done_session(bare);
        return;
    }

    wui_tk_font_session *attached = NULL;
    assert(wui_tk_font_new_session(&attached) == WUI_TK_OK);
    const wui_tk_font_attach_args args = { .face_index = face_index, .role = WUI_TK_FONT_REGULAR };
    assert(wui_tk_font_attach_file(attached, path, &args) == WUI_TK_OK);
    wui_tk_font_begin_frame(attached, 1.0f);
    wui_tk_font_text_metrics face;
    assert(wui_tk_font_get_text_metrics(attached, &style, &face) == WUI_TK_OK);
    assert(fabsf(fallback.ascent_px - face.ascent_px) < 1e-3f);
    assert(fabsf(fallback.descent_px - face.descent_px) < 1e-3f);
    assert(fabsf(fallback.line_height_px - face.line_height_px) < 1e-3f);
    assert(fabsf(fallback.baseline_px - face.baseline_px) < 1e-3f);
    assert(fabsf(fallback.cap_center_px - face.cap_center_px) < 1e-3f);
    wui_tk_font_done_session(attached);
    wui_tk_font_done_session(bare);
}

/* Every result of the session text helpers for a single style and string. */
typedef struct helper_results {
    wui_tk_font_text_metrics metrics;
    wui_tk_font_text_extent extent;
    wui_tk_font_text_extent wrapped;
    float caret_x;
    size_t hit_offset;
    float hit_caret_x;
    size_t fit_len;
    float fit_width;
} helper_results;

static const char k_ratio_text[] = "Hamburgefonstiv quick fox";

static void measure_helpers(wui_tk_font_session *s, const wui_tk_font_text_style *style,
                            helper_results *out) {
    const wui_tk_str text = wui_tk_cstr(k_ratio_text);
    const float em = style->size_px;
    assert(wui_tk_font_get_text_metrics(s, style, &out->metrics) == WUI_TK_OK);
    assert(wui_tk_font_measure_text_px(s, style, text, 0.0f, &out->extent) == WUI_TK_OK);
    assert(wui_tk_font_measure_text_px(s, style, text, 6.0f * em, &out->wrapped) == WUI_TK_OK);
    assert(wui_tk_font_get_caret_x(s, style, text, 9u, &out->caret_x) == WUI_TK_OK);
    assert(wui_tk_font_hit_test_text(s, style, text, 0.37f * out->extent.width_px,
                                     &out->hit_offset, &out->hit_caret_x) == WUI_TK_OK);
    assert(wui_tk_font_fit_text(s, style, text, 0.6f * out->extent.width_px, &out->fit_len,
                                &out->fit_width) == WUI_TK_OK);
}

static bool helper_results_eq(const helper_results *a, const helper_results *b) {
    const wui_tk_font_text_metrics *ma = &a->metrics;
    const wui_tk_font_text_metrics *mb = &b->metrics;
    return ma->ascent_px == mb->ascent_px && ma->descent_px == mb->descent_px &&
           ma->line_height_px == mb->line_height_px && ma->cap_center_px == mb->cap_center_px &&
           ma->baseline_px == mb->baseline_px && a->extent.width_px == b->extent.width_px &&
           a->extent.height_px == b->extent.height_px &&
           a->extent.line_count == b->extent.line_count &&
           a->wrapped.width_px == b->wrapped.width_px &&
           a->wrapped.height_px == b->wrapped.height_px &&
           a->wrapped.line_count == b->wrapped.line_count && a->caret_x == b->caret_x &&
           a->hit_offset == b->hit_offset && a->hit_caret_x == b->hit_caret_x &&
           a->fit_len == b->fit_len && a->fit_width == b->fit_width;
}

#define RATIO_COUNT 4u
#define RATIO_SIZE_COUNT 4u
static const float k_ratios[RATIO_COUNT] = { 1.0f, 1.25f, 1.5f, 2.0f };
/* Logical font sizes that the ratio test measures at every listed ratio. */
static const float k_ratio_sizes[RATIO_SIZE_COUNT] = { 11.0f, 13.0f, 13.3f, 15.0f };

static wui_tk_font_session *new_ratio_session(const uint8_t *fixture, size_t fixture_len) {
    wui_tk_font_session *s = NULL;
    assert(wui_tk_font_new_session(&s) == WUI_TK_OK);
    if (fixture) {
        const wui_tk_font_attach_args args = { .role = WUI_TK_FONT_REGULAR };
        assert(wui_tk_font_attach_memory(s, fixture, fixture_len, &args) == WUI_TK_OK);
    }
    return s;
}

static wui_tk_font_text_style ratio_style(const char *family, size_t si, size_t ri) {
    return (wui_tk_font_text_style){
        .family = family,
        .size_px = k_ratio_sizes[si] * k_ratios[ri],
        .device_pixel_ratio = k_ratios[ri],
    };
}

/* Measures every listed size at every listed ratio in s and asserts that each result equals
 * the result in ref for that size and ratio. */
static void expect_ratio_results(wui_tk_font_session *s, const char *family,
                                 helper_results ref[RATIO_COUNT][RATIO_SIZE_COUNT]) {
    for (size_t ri = 0u; ri < RATIO_COUNT; ri++) {
        for (size_t si = 0u; si < RATIO_SIZE_COUNT; si++) {
            const wui_tk_font_text_style style = ratio_style(family, si, ri);
            helper_results got;
            memset(&got, 0, sizeof(got));
            measure_helpers(s, &style, &got);
            assert(helper_results_eq(&got, &ref[ri][si]));
        }
    }
}

/* The session text helpers measure a style at the style's own device pixel ratio, so the
 * results do not depend on the ratio that the last wui_tk_font_begin_frame() call applied to
 * the session: two windows at different ratios that share a session measure exactly what a
 * session at their own ratio measures, before the first frame and between frames of the other
 * window. Ratio switches change the font epoch but not the layout epoch. Covers an attached
 * face with automatic antialiasing, which selects LCD antialiasing for the cap-height
 * calibration glyph at a ratio of 1 when the platform prefers it, a family chain, and the
 * platform faces of the role. */
static void test_measurement_ignores_session_ratio(void) {
    uint8_t bytes[FIXTURE_FONT_MAX_BYTES];
    size_t len = build_fixture(FIXTURE_FAMILY, bytes);
    struct {
        const uint8_t *fixture;
        const char *family;
    } cases[] = {
        { bytes, NULL },
        { bytes, FIXTURE_FAMILY },
        { NULL, NULL },
    };
    static const float k_switches[] = { 2.0f, 1.0f, 1.5f, 1.25f };
    wui_tk_font_session *fixture_own[RATIO_COUNT] = {0};
    bool fixture_own_pin[RATIO_COUNT] = {0};
    for (size_t c = 0u; c < sizeof(cases) / sizeof(cases[0]); c++) {
        helper_results ref[RATIO_COUNT][RATIO_SIZE_COUNT];
        memset(ref, 0, sizeof(ref));
        for (size_t ri = 0u; ri < RATIO_COUNT; ri++) {
            wui_tk_font_session *own = NULL;
            bool own_pin = false;
            if (cases[c].fixture) {
                if (!fixture_own[ri]) {
                    fixture_own[ri] = new_ratio_session(cases[c].fixture, len);
                    fixture_own_pin[ri] = pin_session_fc(fixture_own[ri]);
                    wui_tk_font_begin_frame(fixture_own[ri], k_ratios[ri]);
                }
                own = fixture_own[ri];
            } else {
                own = new_ratio_session(NULL, 0u);
                own_pin = pin_session_fc(own);
                wui_tk_font_begin_frame(own, k_ratios[ri]);
            }
            for (size_t si = 0u; si < RATIO_SIZE_COUNT; si++) {
                const wui_tk_font_text_style style = ratio_style(cases[c].family, si, ri);
                measure_helpers(own, &style, &ref[ri][si]);
            }
            if (!cases[c].fixture) {
                unpin_session_fc(own, own_pin);
                wui_tk_font_done_session(own);
            }
        }

        /* Before any frame, the role-based font system that the helpers create keeps a
         * ratio of 1. */
        wui_tk_font_session *shared = new_ratio_session(cases[c].fixture, len);
        bool shared_pin = pin_session_fc(shared);
        expect_ratio_results(shared, cases[c].family, ref);
        uint64_t layout = 0u;
        uint64_t epoch = 0u;
        assert(wui_tk_font_get_layout_epoch(shared, &layout) == WUI_TK_OK);
        assert(wui_tk_font_get_epoch(shared, &epoch) == WUI_TK_OK);
        for (size_t k = 0u; k < sizeof(k_switches) / sizeof(k_switches[0]); k++) {
            wui_tk_font_begin_frame(shared, k_switches[k]);
            expect_ratio_results(shared, cases[c].family, ref);
            uint64_t now = 0u;
            assert(wui_tk_font_get_layout_epoch(shared, &now) == WUI_TK_OK && now == layout);
        }
        uint64_t after = 0u;
        assert(wui_tk_font_get_epoch(shared, &after) == WUI_TK_OK && after != epoch);
        unpin_session_fc(shared, shared_pin);
        wui_tk_font_done_session(shared);
    }
    for (size_t ri = 0u; ri < RATIO_COUNT; ri++) {
        if (fixture_own[ri]) {
            unpin_session_fc(fixture_own[ri], fixture_own_pin[ri]);
            wui_tk_font_done_session(fixture_own[ri]);
        }
    }
    printf("test_font_text: measurement independent of the session ratio OK\n");
}

#ifndef WUI_TK_USE_CORETEXT
static void check_atlas_lcd_order(wui_tk_font_aa_mode rgb, wui_tk_font_aa_mode bgr,
                                  wui_tk_font_hint_style hint) {
    uint8_t bytes[FIXTURE_FONT_MAX_BYTES];
    size_t len = build_fixture("Noto Sans", bytes);
    wui_tk_font_session *s = new_ratio_session(bytes, len);
    const wui_tk_font_text_run_desc desc = { .size_px = 13.25f };
    uint8_t first[32][32][3];
    unsigned width = 0, height = 0;
    bool colored_edge = false;
    for (int pass = 0; pass < 2; pass++) {
        const wui_tk_font_settings settings = {
            .hinting = hint, .antialias = pass ? bgr : rgb,
        };
        assert(wui_tk_font_set_settings(s, &settings) == WUI_TK_OK);
        wui_tk_font_begin_frame(s, 1.0f);
        wui_tk_font_text_run_layout layout;
        assert(wui_tk_font_shape_text_run_px(s, &desc, WUI_TK_LIT("H"), &layout) == WUI_TK_OK);
        assert(layout.glyph_count == 1u);
        const wui_tk_font_run_glyph *g = layout.glyphs;
        assert(g->flags & WUI_TK_GLYPH_SUBPX);
        assert(g->width <= 32u && g->height <= 32u);
        if (pass) assert(width == g->width && height == g->height);
        width = g->width;
        height = g->height;
        for (unsigned y = 0; y < height; y++) {
            const uint8_t *p = layout.atlas.rgba8_pixels +
                (g->atlas_y + y) * layout.atlas.rgba8_stride + 4u * g->atlas_x;
            for (unsigned x = 0; x < width; x++, p += 4) {
                if (pass) {
                    assert(first[y][x][0] == p[2] && first[y][x][1] == p[1] && first[y][x][2] == p[0]);
                    colored_edge |= p[0] != p[2];
                } else {
                    memcpy(first[y][x], p, 3u);
                }
            }
        }
    }
    assert(colored_edge);
    wui_tk_font_done_session(s);
}
#endif

static void test_run_cache_atlas_updates(void) {
    uint8_t bytes[FIXTURE_FONT_MAX_BYTES];
    size_t len = build_fixture(FIXTURE_FAMILY, bytes);
    wui_tk_font_session *s = new_ratio_session(bytes, len);
    wui_tk_font_begin_frame(s, 1.0f);
    wui_tk_font_system *sys = wui_tk_font_shared_system_peek(s);
    assert(sys != NULL);
    wui_tk_font_set_aa_mode(sys, WUI_TK_FONT_AA_GRAYSCALE);

    /* Repeating the word promotes it, so a second layout would increase the hit count. */
    const wui_tk_str text = WUI_TK_LIT("H H H");
    wui_tk_font_text_run_desc desc = { .size_px = 20.0f };
    wui_tk_font_text_run_layout layout;
    assert(wui_tk_font_shape_text_run_px(s, &desc, text, &layout) == WUI_TK_OK);
    assert(layout.glyph_count == 3u && layout.dropped_count == 0u);
    wui_tk_font_run_glyph glyphs[3];
    memcpy(glyphs, layout.glyphs, sizeof(glyphs));
    const uint64_t epoch = layout.epoch;
    assert(sys->word_cache != NULL);
    const uint32_t hits = sys->word_cache->hit_count;
    assert(hits > 0u);

    /* Pack color bitmaps directly so the test does not require an installed emoji font. */
    uint8_t alpha = 255u;
    uint8_t rgba[4] = { 255u, 0u, 0u, 255u };
    const wui_tk_raster_bitmap bm = {
        .alpha = &alpha, .rgba8 = rgba, .width = 1u, .height = 1u, .is_color = true,
    };
    for (int i = 0; i < 2; i++) {
        const uint64_t serial = layout.atlas.rgba8_upload_serial;
        int16_t x, y;
        wui_tk_font_mutex_lock(&sys->mutex);
        assert(wui_tk_atlas_pack(sys, &bm, &x, &y));
        wui_tk_font_mutex_unlock(&sys->mutex);
        assert(wui_tk_font_shape_text_run_px(s, &desc, text, &layout) == WUI_TK_OK);
        assert(layout.epoch == epoch && layout.atlas.rgba8_upload_serial == serial + 1u);
        assert(layout.atlas.rgba8_pixels == sys->atlas.rgba8_pixels);
        assert(layout.glyph_count == 3u && memcmp(layout.glyphs, glyphs, sizeof(glyphs)) == 0);
        assert(sys->word_cache->hit_count == hits);
    }

    /* The same logical size at a new ratio needs new bitmaps. */
    wui_tk_font_begin_frame(s, 2.0f);
    desc.size_px *= 2.0f;
    assert(wui_tk_font_shape_text_run_px(s, &desc, text, &layout) == WUI_TK_OK);
    assert(layout.epoch != epoch && sys->word_cache->hit_count > hits);
    assert(layout.glyph_count == 3u && layout.glyphs[0].height > glyphs[0].height);
    wui_tk_font_done_session(s);
    printf("test_font_text: run cache atlas updates OK\n");
}

/* Returns the advances of the glyph of cp at size_px from the shaper and from the rasterizer. */
static void glyph_advances(wui_tk_font_system *sys, const wui_tk_font_source *src, uint32_t cp,
                           float size_px, float *shaped, float *rastered) {
    wui_tk_be_shaped_glyph glyph;
    uint32_t count = 0u;
    void *face = src->shared_face->be_face;
    assert(sys->backend->shape_run(sys, face, &cp, 1u, 0u, false, &glyph, 1u, &count) && count == 1u);
    float scale = size_px / (float)WUI_TK_FONT_REF_SIZE_PX;
    *shaped = (float)glyph.x_advance_26 / 64.0f * scale;
    wui_tk_raster_bitmap bm = {0};
    assert(sys->backend->rasterize_glyph(sys, face, glyph.glyph_index, scale, scale, 1.0f, 0u, 0u, &bm));
    *rastered = bm.advance_x_px;
    wui_tk_raster_bitmap_destroy(&bm);
}

/* Returns whether the bitmaps of glyph 'H' at the subpixel phases 0 and 2 hold the same ink. */
static bool phases_share_ink(wui_tk_font_system *sys, const wui_tk_font_source *src, float size_px, float dpr) {
    void *face = src->shared_face->be_face;
    uint32_t glyph = sys->backend->nominal_glyph(face, 'H');
    assert(glyph != 0u);
    float scale = size_px * dpr / (float)WUI_TK_FONT_REF_SIZE_PX;
    wui_tk_raster_bitmap bm[2] = {0};
    for (uint8_t i = 0u; i < 2u; i++) {
        assert(sys->backend->rasterize_glyph(sys, face, glyph, scale, scale, dpr, (uint8_t)(i * 2u), 0u, &bm[i]));
        assert(bm[i].width > 0u && bm[i].height > 0u);
    }
    bool same = bm[0].width == bm[1].width && bm[0].height == bm[1].height &&
                memcmp(bm[0].alpha, bm[1].alpha, (size_t)bm[0].width * bm[0].height) == 0;
    wui_tk_raster_bitmap_destroy(&bm[0]);
    wui_tk_raster_bitmap_destroy(&bm[1]);
    return same;
}

#ifndef WUI_TK_USE_CORETEXT
/* At 10 px the fixture has two edges at half pixels and an integer width.
 * Only the two selected family names should bring both phases onto the grid. */
static void test_freetype_stems(void) {
    const char *families[] = { "Noto Sans", "Noto Sans Mono", "Noto Sans Symbols" };
    for (unsigned i = 0; i < 3; i++) {
        uint8_t bytes[FIXTURE_FONT_MAX_BYTES];
        size_t len = build_fixture(families[i], bytes);
        wui_tk_font_system *sys = new_offline_system();
        assert(wui_tk_font_add_bytes(sys, WUI_TK_FONT_REGULAR, wui_tk_bytes_from(bytes, len),
                                     NULL, NULL) == WUI_TK_OK);
        const wui_tk_font_source *src = source_at(sys, 1u);
        sys->aa_mode = WUI_TK_FONT_AA_GRAYSCALE;
        assert(phases_share_ink(sys, src, 10.0f, 1.0f) == (i < 2));
        assert(phases_share_ink(sys, src, 10.0f, 2.0f) == (i < 2));
        assert(!phases_share_ink(sys, src, 24.0f, 1.0f));
        float shaped, rastered;
        glyph_advances(sys, src, 'W', 10.0f, &shaped, &rastered);
        assert(shaped == rastered);
        sys->hint_style = WUI_TK_FONT_HINT_NONE;
        assert(!phases_share_ink(sys, src, 10.0f, 1.0f));
        sys->hint_style = WUI_TK_FONT_HINT_SLIGHT;
        assert(!phases_share_ink(sys, src, 10.0f, 2.0f));
        wui_tk_font_system_destroy(sys);
    }
}
#endif

/* At 1x, full hinting puts the stems of a Core Text glyph at the same place within a device pixel
 * for every subpixel phase. The default leaves them where the text places them. */
static void test_core_text_stems(void) {
    wui_tk_font_session *s = NULL;
    assert(wui_tk_font_new_session(&s) == WUI_TK_OK);
    wui_tk_font_system *sys = wui_tk_font_shared_system(s);
    assert(sys != NULL);
    if (strcmp(sys->backend->name, "coretext") != 0) {
        wui_tk_font_done_session(s);
        return;
    }
    (void)desc_width(sys, NULL, WUI_TK_FONT_REGULAR, 0u, false, 13.0f, "H");
    const wui_tk_font_source *src = &sys->sources[sys->roles[WUI_TK_FONT_REGULAR].sys_indices[0] - 1u];
    /* At 17 px, the stems are about 1.5 device pixels wide. Their two edges then call for
     * opposing shifts, and the glyph keeps its phase. */
    for (float size_px = 11.0f; size_px <= 16.0f; size_px += 1.0f) {
        sys->hint_style = WUI_TK_FONT_HINT_FULL;
        assert(phases_share_ink(sys, src, size_px, 1.0f));
        assert(!phases_share_ink(sys, src, size_px, 2.0f));
        sys->hint_style = WUI_TK_FONT_HINT_AUTO;
        assert(!phases_share_ink(sys, src, size_px, 1.0f));
    }
    wui_tk_font_done_session(s);
    printf("test_font_text: Core Text stems OK\n");
}

/* Rasterizes cp at 1x or 2x and returns the glyph advance. */
static float core_text_bitmap(wui_tk_font_system *sys, void *face, uint32_t cp, float size_px, float dpr,
                              wui_tk_font_hint_style hint, wui_tk_raster_bitmap *bm) {
    uint32_t glyph = sys->backend->nominal_glyph(face, cp);
    float scale = size_px * dpr / (float)WUI_TK_FONT_REF_SIZE_PX;
    sys->hint_style = hint;
    *bm = (wui_tk_raster_bitmap){0};
    assert(glyph != 0u);
    assert(sys->backend->rasterize_glyph(sys, face, glyph, scale, scale, dpr, 0u, 0u, bm));
    assert(bm->width > 0u && bm->height > 0u);
    return bm->advance_x_px;
}

/* Returns whether hinting changes the bitmap of cp. */
static bool core_text_hint_changes(wui_tk_font_system *sys, void *face, uint32_t cp, float size_px, float dpr) {
    wui_tk_raster_bitmap plain, fitted;
    float a = core_text_bitmap(sys, face, cp, size_px, dpr, WUI_TK_FONT_HINT_NONE, &plain);
    float b = core_text_bitmap(sys, face, cp, size_px, dpr, WUI_TK_FONT_HINT_AUTO, &fitted);
    assert(a == b);
    bool same = plain.left == fitted.left && plain.top == fitted.top &&
                plain.width == fitted.width && plain.height == fitted.height &&
                memcmp(plain.alpha, fitted.alpha, (size_t)plain.width * plain.height) == 0;
    wui_tk_raster_bitmap_destroy(&plain);
    wui_tk_raster_bitmap_destroy(&fitted);
    return !same;
}

static uint8_t row_peak(const wui_tk_raster_bitmap *bm, uint32_t y) {
    uint8_t peak = 0u;
    for (uint32_t x = 0u; x < bm->width; x++) {
        uint8_t a = bm->alpha[(size_t)y * bm->width + x];
        if (a > peak) peak = a;
    }
    return peak;
}

/* At 1x, Core Text fills whole pixel rows with the horizontal strokes of a glyph, and letters of
 * one height stay equally tall. Box drawing characters keep the outline that meets the next one. */
static void check_core_text_rows(wui_tk_font_hint_style hint) {
    static const char *const paths[] = { "/System/Library/Fonts/Menlo.ttc" };
    const char *path = wui_tk_test_first_existing(paths, 1u);
    wui_tk_font_system *sys = new_offline_system();
    if (!path || strcmp(sys->backend->name, "coretext") != 0) {
        wui_tk_font_system_destroy(sys);
        return;
    }
    size_t len = 0u;
    uint8_t *bytes = wui_tk_test_read_file(path, &len);
    assert(bytes != NULL);
    assert(wui_tk_font_add_bytes(sys, WUI_TK_FONT_REGULAR, wui_tk_bytes_from(bytes, len), NULL, NULL) == WUI_TK_OK);
    void *face = source_at(sys, 1u)->shared_face->be_face;
    sys->aa_mode = WUI_TK_FONT_AA_GRAYSCALE;

    for (float size_px = 11.0f; size_px <= 18.0f; size_px += 1.0f) {
        static const struct { const char *letters; bool solid; } groups[] = {
            { "EZTFHIKLMNPRUVWXY", false }, { "EZ", true }, { "zxvuwnmrsaceo", false }, { "z", true },
        };
        for (size_t i = 0u; i < sizeof(groups) / sizeof(groups[0]); i++) {
            int32_t top = 0;
            for (const char *p = groups[i].letters; *p; p++) {
                wui_tk_raster_bitmap bm;
                (void)core_text_bitmap(sys, face, (uint32_t)*p, size_px, 1.0f, hint, &bm);
                if (p == groups[i].letters) top = bm.top;
                assert(bm.top == top && bm.height == (uint32_t)abs(top));
                if (groups[i].solid) {
                    assert(row_peak(&bm, 0u) == 255u && row_peak(&bm, bm.height - 1u) == 255u);
                }
                wui_tk_raster_bitmap_destroy(&bm);
            }
        }
        /* Each bar of the equals sign fills one row, or two once the stems are two pixels thick. A
         * bar between these leaves a faint second row. */
        wui_tk_raster_bitmap bm;
        (void)core_text_bitmap(sys, face, '=', size_px, 1.0f, hint, &bm);
        uint32_t solid = 0u;
        for (uint32_t y = 0u; y < bm.height; y++) {
            uint8_t peak = row_peak(&bm, y);
            assert(peak == 255u || peak < 128u);
            solid += peak == 255u;
        }
        assert(solid == (size_px < 18.0f ? 2u : 4u));
        wui_tk_raster_bitmap_destroy(&bm);

        /* The letters keep the height that macOS draws, which can differ from the outline by most
         * of a pixel. */
        for (const char *p = "Ez"; *p; p++) {
            (void)core_text_bitmap(sys, face, (uint32_t)*p, size_px, 1.0f, WUI_TK_FONT_HINT_NONE, &bm);
            float drawn = (float)bm.top - 1.0f + (float)row_peak(&bm, 0u) / 255.0f;
            int32_t left = bm.left;
            uint32_t width = bm.width;
            wui_tk_raster_bitmap_destroy(&bm);
            (void)core_text_bitmap(sys, face, (uint32_t)*p, size_px, 1.0f, hint, &bm);
            assert(fabsf((float)bm.top - drawn) < 0.51f);
            /* Only full hinting moves the sides of a letter. */
            assert(hint == WUI_TK_FONT_HINT_FULL || (bm.left == left && bm.width == width));
            wui_tk_raster_bitmap_destroy(&bm);
        }

        assert(core_text_hint_changes(sys, face, 'E', size_px, 1.0f));
        assert(!core_text_hint_changes(sys, face, 'E', size_px, 2.0f));
        assert(!core_text_hint_changes(sys, face, 0x2500u, size_px, 1.0f));
    }
    wui_tk_font_system_destroy(sys);
    free(bytes);
}

static void test_core_text_rows(void) {
    check_core_text_rows(WUI_TK_FONT_HINT_AUTO);
    check_core_text_rows(WUI_TK_FONT_HINT_FULL);
    printf("test_font_text: Core Text rows OK\n");
}

/* With full hinting at 1x, the outermost columns of letters with stems or bars are solid at every
 * subpixel phase, so they leave no gray fringe, and no letter loses a whole column. */
static void test_core_text_columns(void) {
    static const char *const paths[] = { "/System/Library/Fonts/Menlo.ttc" };
    const char *path = wui_tk_test_first_existing(paths, 1u);
    wui_tk_font_system *sys = new_offline_system();
    if (!path || strcmp(sys->backend->name, "coretext") != 0) {
        wui_tk_font_system_destroy(sys);
        return;
    }
    size_t len = 0u;
    uint8_t *bytes = wui_tk_test_read_file(path, &len);
    assert(bytes != NULL);
    assert(wui_tk_font_add_bytes(sys, WUI_TK_FONT_REGULAR, wui_tk_bytes_from(bytes, len), NULL, NULL) == WUI_TK_OK);
    void *face = source_at(sys, 1u)->shared_face->be_face;
    sys->aa_mode = WUI_TK_FONT_AA_GRAYSCALE;
    sys->hint_style = WUI_TK_FONT_HINT_FULL;
    for (float size_px = 12.0f; size_px <= 15.0f; size_px += 1.0f) {
        float scale = size_px / (float)WUI_TK_FONT_REF_SIZE_PX;
        for (const char *p = "[]=-HEFLnue"; *p; p++) {
            uint32_t glyph = sys->backend->nominal_glyph(face, (uint32_t)*p), width = 0u;
            wui_tk_raster_bitmap large;
            (void)core_text_bitmap(sys, face, (uint32_t)*p, size_px, 16.0f, WUI_TK_FONT_HINT_FULL, &large);
            float outline_width = (float)large.width / 16.0f;
            wui_tk_raster_bitmap_destroy(&large);
            for (uint8_t phase = 0u; phase < 4u; phase++) {
                wui_tk_raster_bitmap bm = {0};
                assert(sys->backend->rasterize_glyph(sys, face, glyph, scale, scale, 1.0f, phase, 0u, &bm));
                uint8_t first = 0u, last = 0u;
                for (uint32_t y = 0u; y < bm.height; y++) {
                    const uint8_t *row = bm.alpha + (size_t)y * bm.width;
                    if (row[0] > first) first = row[0];
                    if (row[bm.width - 1u] > last) last = row[bm.width - 1u];
                }
                /* The sides of an e curve within the row. */
                uint8_t solid = *p == 'e' ? 200u : 255u;
                assert(first >= solid && last >= solid);
                /* A letter does not change its width with its position. */
                if (phase == 0u) width = bm.width;
                assert(bm.width == width);
                assert(fabsf((float)width - outline_width) < 1.0f);
                wui_tk_raster_bitmap_destroy(&bm);
            }
        }
    }
    wui_tk_font_system_destroy(sys);
    free(bytes);
    printf("test_font_text: Core Text columns OK\n");
}

/* Core Text finds a face for every script, and its glyphs come from the face that shapes the text.
 * These scripts use collections of variable faces, and PingFang has hvgl outlines. */
static void test_core_text_scripts(void) {
    static const struct { const char *name; uint32_t cp; bool square; } scripts[] = {
        { "Simplified Chinese", 0x6D4Bu, true }, { "Traditional Chinese", 0x9AD4u, true },
        { "Kana", 0x304Bu, true }, { "Hangul", 0xD55Cu, true },
        { "Tamil", 0x0BAEu, false }, { "Thai", 0x0E29u, false },
    };
    wui_tk_font_session *s = NULL;
    assert(wui_tk_font_new_session(&s) == WUI_TK_OK);
    wui_tk_font_system *sys = wui_tk_font_shared_system(s);
    assert(sys != NULL);
    bool core_text = strcmp(sys->backend->name, "coretext") == 0;
    for (size_t i = 0u; core_text && i < sizeof(scripts) / sizeof(scripts[0]); i++) {
        for (uint32_t role = WUI_TK_FONT_REGULAR; role <= WUI_TK_FONT_BOLD; role++) {
            uint32_t idx = wui_tk_font_resolve_source_locked(sys, role, scripts[i].cp, 0u);
            if (idx == 0u) {
                fprintf(stderr, "no face for %s\n", scripts[i].name);
            }
            assert(idx != 0u);
            const wui_tk_font_source *src = source_at(sys, idx);
            float shaped = 0.0f, rastered = 0.0f;
            /* Core Text adds tracking to its system fonts, up to 0.02 em. */
            glyph_advances(sys, src, scripts[i].cp, 64.0f, &shaped, &rastered);
            if (fabsf(shaped - rastered) >= 1.5f) {
                fprintf(stderr, "%s: shaped %.2f, drawn %.2f\n", scripts[i].name, (double)shaped, (double)rastered);
            }
            assert(fabsf(shaped - rastered) < 1.5f);
            /* Characters that fill a square keep their outlines, so that a line of them is even. */
            assert(!scripts[i].square ||
                   !core_text_hint_changes(sys, src->shared_face->be_face, scripts[i].cp, 16.0f, 1.0f));
        }
    }
    wui_tk_font_done_session(s);
    printf("test_font_text: Core Text scripts OK\n");
}

/* A session without attached faces draws each role with a system face of that role's style. */
static void test_role_system_faces(void) {
    static const char *const samples[] = { "iiii", "WWWW", "\xE6\xBC\xA2" };
    /* A script that the monospace family lacks must not decide the face of later text, so
     * each sample gets to be the first text of a session. */
    for (size_t first = 0u; first < sizeof(samples) / sizeof(samples[0]); first++) {
        wui_tk_font_session *s = NULL;
        assert(wui_tk_font_new_session(&s) == WUI_TK_OK);
        wui_tk_font_system *sys = wui_tk_font_shared_system(s);
        assert(sys != NULL);
        (void)desc_width(sys, NULL, WUI_TK_FONT_MONO, 0u, false, 20.0f, samples[first]);
        (void)desc_width(sys, NULL, WUI_TK_FONT_MONO, 700u, false, 20.0f, samples[first]);
        for (size_t i = 0u; i < 2u; i++) {
            for (uint32_t weight = 400u; weight <= 700u; weight += 300u) {
                assert(desc_width(sys, NULL, WUI_TK_FONT_MONO, weight, false, 20.0f, samples[i]) ==
                       desc_width(sys, "monospace", WUI_TK_FONT_REGULAR, weight, false, 20.0f, samples[i]));
            }
        }
        if (strcmp(sys->backend->name, "coretext") == 0) {
            float narrow = desc_width(sys, NULL, WUI_TK_FONT_MONO, 0u, false, 20.0f, "iiii");
            float wide = desc_width(sys, NULL, WUI_TK_FONT_MONO, 0u, false, 20.0f, "WWWW");
            assert(narrow == wide);

            /* The bold system UI font is a named instance in the file of the regular one. */
            float regular = desc_width(sys, NULL, WUI_TK_FONT_REGULAR, 0u, false, 20.0f, "Heading");
            float bold = desc_width(sys, NULL, WUI_TK_FONT_REGULAR, 700u, false, 20.0f, "Heading");
            assert(bold > regular);
            assert(bold == desc_width(sys, "system-ui", WUI_TK_FONT_REGULAR, 700u, false, 20.0f, "Heading"));
            static const uint32_t roles[] = { WUI_TK_FONT_REGULAR, WUI_TK_FONT_BOLD };
            float advance[2];
            for (size_t i = 0u; i < 2u; i++) {
                const wui_tk_font_source *src = &sys->sources[sys->roles[roles[i]].sys_indices[0] - 1u];
                float rastered = 0.0f;
                glyph_advances(sys, src, 'W', 64.0f, &advance[i], &rastered);
                /* Core Text adds tracking to the system font. Two different instances would
                 * differ by several times this tolerance. */
                assert(fabsf(rastered - advance[i]) < 0.5f);
                assert((src->weight >= 600u) == (i == 1u));
            }
            assert(advance[1] > advance[0]);
        }
        wui_tk_font_done_session(s);
    }
    printf("test_font_text: role system faces OK\n");
}

int main(void) {
    /* Keep libfontconfig mapped across subtests to avoid repeated dlopen/FcFini churn. */
    bool fc_retained = wui_tk_test_fc_retain();
    test_validation();
    test_empty_role_fallback_metrics();
    test_shape_arena_desc_and_calibration();
    test_family_key_quoting();
    test_slot_recycling_with_fixtures();
    test_fallback_miss_cache();
    test_fallback_face_without_character();
    test_first_character_keeps_role_metrics();
    test_attach_updates_dependent_roles();
    test_dpr_conversion();
    test_measurement_ignores_session_ratio();
#ifndef WUI_TK_USE_CORETEXT
    check_atlas_lcd_order(WUI_TK_FONT_AA_RGB, WUI_TK_FONT_AA_BGR, WUI_TK_FONT_HINT_NONE);
    check_atlas_lcd_order(WUI_TK_FONT_AA_VRGB, WUI_TK_FONT_AA_VBGR, WUI_TK_FONT_HINT_NONE);
    check_atlas_lcd_order(WUI_TK_FONT_AA_RGB, WUI_TK_FONT_AA_BGR, WUI_TK_FONT_HINT_AUTO);
    check_atlas_lcd_order(WUI_TK_FONT_AA_VRGB, WUI_TK_FONT_AA_VBGR, WUI_TK_FONT_HINT_AUTO);
#endif
    test_run_cache_atlas_updates();
    test_caret_helpers_multibyte();
    test_attached_fixture_resolution();
    test_platform_family_resolution();
    test_role_system_faces();
    test_core_text_stems();
    test_core_text_rows();
    test_core_text_columns();
    test_core_text_scripts();
#ifndef WUI_TK_USE_CORETEXT
    test_freetype_stems();
#endif
    test_lru_bound_and_recycling();
    face_pair fp;
    if (find_face_pair(&fp)) {
        test_role_behavior_unchanged(&fp);
        test_attached_family_resolution(&fp);
        test_per_chain_cache_keying(&fp);
        test_session_isolation(&fp);
    } else {
        printf("test_font_text: no sans and serif font files found; skipping attached-face tests\n");
    }
    wui_tk_test_fc_release(fc_retained);
    printf("test_font_text: all tests passed\n");
    return 0;
}
