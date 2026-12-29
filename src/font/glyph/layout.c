/* OpenType GSUB/GPOS layout reach analysis for fast shaping bypass in terminal runs. */

#include "font/internal/layout.h"

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  include <malloc.h>
static inline void *layout_alloc64(size_t sz) { return _aligned_malloc((sz + 63u) & ~(size_t)63u, 64u); }
static inline void layout_free64(void *p) { _aligned_free(p); }
#else
static inline void *layout_alloc64(size_t sz) { return aligned_alloc(64u, (sz + 63u) & ~(size_t)63u); }
static inline void layout_free64(void *p) { free(p); }
#endif

#if !defined(WUI_TK_USE_DIRECTWRITE)

#include <hb-aat.h>
#include <hb-ot.h>

#define REACH_MAX 8

struct table {
    const uint8_t *data;
    unsigned len;
    hb_tag_t tag;
};

typedef uint64_t ascii_mask[WUI_TK_LAYOUT_PAIR_CPS / 64];

struct analysis {
    struct table t;
    wui_tk_font_layout *out;
    uint64_t *sig;
    uint64_t *input;
    hb_set_t *seen_sets;
    hb_set_t *lookups;
    hb_set_t *pending;
    hb_set_t *gsub_lookups;
    hb_set_t *gpos_lookups;
    uint64_t next_id;
    unsigned ascii_gid[WUI_TK_LAYOUT_PAIR_CPS];
    ascii_mask ascii_all;
    unsigned glyphs;
    unsigned back;
    unsigned ahead;
    bool direct;
    bool bad;
};

static unsigned u16(struct analysis *a, unsigned off) {
    if (a->t.len < 2u || off > a->t.len - 2u) {
        a->bad = true;
        return 0u;
    }
    return ((unsigned)a->t.data[off] << 8) | a->t.data[off + 1u];
}

static unsigned u32(struct analysis *a, unsigned off) {
    if (a->t.len < 4u || off > a->t.len - 4u) {
        a->bad = true;
        return 0u;
    }
    return (u16(a, off) << 16) | u16(a, off + 2u);
}

static uint64_t mix64(uint64_t x) {
    x += UINT64_C(0x9E3779B97F4A7C15);
    x = (x ^ (x >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
    x = (x ^ (x >> 27)) * UINT64_C(0x94D049BB133111EB);
    return x ^ (x >> 31);
}

static void add_glyph(struct analysis *a, unsigned g, uint64_t id, bool input) {
    if (g >= a->glyphs) {
        return;
    }
    a->sig[g] += id;
    if (input) {
        a->input[g >> 6] |= UINT64_C(1) << (g & 63u);
    }
}

static void note_reach(struct analysis *a, unsigned back, unsigned ahead) {
    if (back > a->back) a->back = back;
    if (ahead > a->ahead) a->ahead = ahead;
}

static bool first_visit(struct analysis *a, unsigned off, unsigned kind) {
    hb_codepoint_t key = ((hb_codepoint_t)off << 2) | kind;
    if (hb_set_has(a->seen_sets, key)) {
        return false;
    }
    hb_set_add(a->seen_sets, key);
    return true;
}

static void visit_coverage(struct analysis *a, unsigned off, bool input) {
    if (!input && !first_visit(a, off, 0u)) {
        return;
    }
    uint64_t id = mix64(++a->next_id);
    unsigned format = u16(a, off);
    if (format == 1u) {
        unsigned n = u16(a, off + 2u);
        for (unsigned i = 0u; i < n && !a->bad; i++) {
            add_glyph(a, u16(a, off + 4u + 2u * i), id, input);
        }
    } else if (format == 2u) {
        unsigned n = u16(a, off + 2u);
        for (unsigned i = 0u; i < n && !a->bad; i++) {
            unsigned r = off + 4u + 6u * i;
            unsigned first = u16(a, r), last = u16(a, r + 2u);
            for (unsigned g = first; g <= last && g < a->glyphs; g++) {
                add_glyph(a, g, id, input);
            }
        }
    } else {
        a->bad = true;
    }
}

static void visit_classdef(struct analysis *a, unsigned off) {
    if (!off || !first_visit(a, off, 1u)) {
        return;
    }
    uint64_t base = mix64(++a->next_id);
    unsigned format = u16(a, off);
    if (format == 1u) {
        unsigned first = u16(a, off + 2u), n = u16(a, off + 4u);
        for (unsigned i = 0u; i < n && !a->bad; i++) {
            unsigned c = u16(a, off + 6u + 2u * i);
            if (c) {
                add_glyph(a, first + i, mix64(base ^ c), false);
            }
        }
    } else if (format == 2u) {
        unsigned n = u16(a, off + 2u);
        for (unsigned i = 0u; i < n && !a->bad; i++) {
            unsigned r = off + 4u + 6u * i;
            unsigned first = u16(a, r), last = u16(a, r + 2u), c = u16(a, r + 4u);
            for (unsigned g = first; c && g <= last && g < a->glyphs; g++) {
                add_glyph(a, g, mix64(base ^ c), false);
            }
        }
    } else {
        a->bad = true;
    }
}

static void visit_glyph(struct analysis *a, unsigned g) {
    add_glyph(a, g, mix64((UINT64_C(0xA5A5) << 32) | g), false);
}

static int coverage_index(struct analysis *a, unsigned off, unsigned g) {
    unsigned format = u16(a, off), n = u16(a, off + 2u);
    if (!n || a->bad) {
        return -1;
    }
    if (format == 1u) {
        unsigned first = u16(a, off + 4u);
        unsigned last = u16(a, off + 4u + 2u * (n - 1u));
        if (g < first || g > last || a->bad) {
            return -1;
        }
        unsigned lo = 0u, hi = n;
        while (lo < hi && !a->bad) {
            unsigned mid = (lo + hi) / 2u;
            unsigned v = u16(a, off + 4u + 2u * mid);
            if (v == g) return (int)mid;
            if (v < g) lo = mid + 1u;
            else hi = mid;
        }
        return -1;
    }
    if (format == 2u) {
        unsigned first = u16(a, off + 4u);
        unsigned last = u16(a, off + 4u + 6u * (n - 1u) + 2u);
        if (g < first || g > last || a->bad) {
            return -1;
        }
        unsigned lo = 0u, hi = n;
        while (lo < hi && !a->bad) {
            unsigned mid = (lo + hi) / 2u;
            unsigned r = off + 4u + 6u * mid;
            unsigned rfirst = u16(a, r), rlast = u16(a, r + 2u);
            if (g >= rfirst && g <= rlast) return (int)(u16(a, r + 4u) + g - rfirst);
            if (rlast < g) lo = mid + 1u;
            else hi = mid;
        }
        return -1;
    }
    a->bad = true;
    return -1;
}

static unsigned classdef_get(struct analysis *a, unsigned off, unsigned g) {
    if (!off) {
        return 0u;
    }
    unsigned format = u16(a, off);
    if (format == 1u) {
        unsigned first = u16(a, off + 2u), n = u16(a, off + 4u);
        return g >= first && g - first < n ? u16(a, off + 6u + 2u * (g - first)) : 0u;
    }
    if (format != 2u) {
        a->bad = true;
        return 0u;
    }
    unsigned hi = u16(a, off + 2u);
    if (!hi || a->bad) {
        return 0u;
    }
    unsigned first = u16(a, off + 4u);
    unsigned last = u16(a, off + 4u + 6u * (hi - 1u) + 2u);
    if (g < first || g > last || a->bad) {
        return 0u;
    }
    unsigned lo = 0u;
    while (lo < hi && !a->bad) {
        unsigned mid = (lo + hi) / 2u, r = off + 4u + 6u * mid;
        unsigned rfirst = u16(a, r), rlast = u16(a, r + 2u);
        if (g >= rfirst && g <= rlast) return u16(a, r + 4u);
        if (rlast < g) lo = mid + 1u;
        else hi = mid;
    }
    return 0u;
}

enum elem_kind { ELEM_COVERAGE, ELEM_CLASS, ELEM_GLYPH, ELEM_ALL };

static void elem_mask(struct analysis *a, enum elem_kind kind, unsigned off,
                      unsigned value, ascii_mask m) {
    if (kind == ELEM_ALL) {
        memcpy(m, a->ascii_all, sizeof(ascii_mask));
        return;
    }
    memset(m, 0, sizeof(ascii_mask));
    switch (kind) {
    case ELEM_COVERAGE:
        for (int w = 0; w < WUI_TK_LAYOUT_PAIR_CPS / 64; w++) {
            uint64_t bits = a->ascii_all[w];
            while (bits) {
                int bit = __builtin_ctzll(bits);
                unsigned cp = (unsigned)(w * 64 + bit);
                bits &= bits - 1u;
                if (coverage_index(a, off, a->ascii_gid[cp]) >= 0) {
                    m[w] |= UINT64_C(1) << bit;
                }
            }
        }
        break;
    case ELEM_CLASS:
        for (int w = 0; w < WUI_TK_LAYOUT_PAIR_CPS / 64; w++) {
            uint64_t bits = a->ascii_all[w];
            while (bits) {
                int bit = __builtin_ctzll(bits);
                unsigned cp = (unsigned)(w * 64 + bit);
                bits &= bits - 1u;
                if (classdef_get(a, off, a->ascii_gid[cp]) == value) {
                    m[w] |= UINT64_C(1) << bit;
                }
            }
        }
        break;
    case ELEM_GLYPH:
        for (int w = 0; w < WUI_TK_LAYOUT_PAIR_CPS / 64; w++) {
            uint64_t bits = a->ascii_all[w];
            while (bits) {
                int bit = __builtin_ctzll(bits);
                unsigned cp = (unsigned)(w * 64 + bit);
                bits &= bits - 1u;
                if (a->ascii_gid[cp] == value) {
                    m[w] |= UINT64_C(1) << bit;
                }
            }
        }
        break;
    case ELEM_ALL:
        break;
    }
}

static void note_sequence(struct analysis *a, ascii_mask *seq, int n) {
    if (!a->direct || n <= 0) {
        return;
    }
    wui_tk_font_layout *l = a->out;
    if (n == 1) {
        for (int w = 0; w < WUI_TK_LAYOUT_PAIR_CPS / 64; w++) {
            l->trigger[w] |= seq[0][w];
        }
        return;
    }
    uint64_t (*pairs)[WUI_TK_LAYOUT_PAIR_CPS / 64] = n == 2 ? l->pairs : l->chain_pairs;
    for (int k = 0; k + 1 < n; k++) {
        const uint64_t *next = seq[k + 1];
        if (!next[0] && !next[1] && !next[2] && !next[3]) {
            continue;
        }
        for (int w0 = 0; w0 < WUI_TK_LAYOUT_PAIR_CPS / 64; w0++) {
            uint64_t bits = seq[k][w0];
            while (bits) {
                int bit = __builtin_ctzll(bits);
                unsigned cp = (unsigned)(w0 * 64 + bit);
                bits &= bits - 1u;
                for (int w = 0; w < WUI_TK_LAYOUT_PAIR_CPS / 64; w++) {
                    pairs[cp][w] |= next[w];
                }
            }
        }
    }
}

#define SEQ_MAX 64

static void visit_records(struct analysis *a, unsigned off, unsigned count) {
    for (unsigned i = 0u; i < count && !a->bad; i++) {
        unsigned lookup = u16(a, off + 4u * i + 2u);
        if (!hb_set_has(a->lookups, lookup)) {
            hb_set_add(a->lookups, lookup);
            hb_set_add(a->pending, lookup);
        }
    }
}

static void visit_context(struct analysis *a, unsigned st) {
    unsigned format = u16(a, st);
    if (format == 1u || format == 2u) {
        visit_coverage(a, st + u16(a, st + 2u), true);
        unsigned head = format == 1u ? 4u : 6u;
        if (format == 2u) {
            visit_classdef(a, st + u16(a, st + 4u));
        }
        unsigned sets = u16(a, st + head);
        for (unsigned s = 0u; s < sets && !a->bad; s++) {
            unsigned so = u16(a, st + head + 2u + 2u * s);
            if (!so) continue;
            unsigned set = st + so, rules = u16(a, set);
            unsigned cov = st + u16(a, st + 2u);
            unsigned cd = format == 2u ? st + u16(a, st + 4u) : 0u;
            for (unsigned r = 0u; r < rules && !a->bad; r++) {
                unsigned rule = set + u16(a, set + 2u + 2u * r);
                unsigned glyphs = u16(a, rule), records = u16(a, rule + 2u);
                note_reach(a, 0u, glyphs ? glyphs - 1u : 0u);
                for (unsigned i = 1u; i < glyphs && format == 1u; i++) {
                    visit_glyph(a, u16(a, rule + 4u + 2u * (i - 1u)));
                }
                visit_records(a, rule + 4u + 2u * (glyphs ? glyphs - 1u : 0u), records);
                if (!records || !a->direct || glyphs > SEQ_MAX) {
                    continue;
                }
                ascii_mask seq[SEQ_MAX];
                elem_mask(a, ELEM_COVERAGE, cov, 0u, seq[0]);
                if (format == 2u) {
                    ascii_mask c;
                    elem_mask(a, ELEM_CLASS, cd, s, c);
                    for (int w = 0; w < WUI_TK_LAYOUT_PAIR_CPS / 64; w++) {
                        seq[0][w] &= c[w];
                    }
                }
                for (unsigned i = 1u; i < glyphs; i++) {
                    unsigned v = u16(a, rule + 4u + 2u * (i - 1u));
                    elem_mask(a, format == 1u ? ELEM_GLYPH : ELEM_CLASS, cd, v, seq[i]);
                }
                note_sequence(a, seq, (int)glyphs);
            }
        }
    } else if (format == 3u) {
        unsigned glyphs = u16(a, st + 2u), records = u16(a, st + 4u);
        note_reach(a, 0u, glyphs ? glyphs - 1u : 0u);
        for (unsigned i = 0u; i < glyphs && !a->bad; i++) {
            visit_coverage(a, st + u16(a, st + 6u + 2u * i), i == 0u);
        }
        visit_records(a, st + 6u + 2u * glyphs, records);
        if (records && a->direct && glyphs <= SEQ_MAX) {
            ascii_mask seq[SEQ_MAX];
            for (unsigned i = 0u; i < glyphs; i++) {
                elem_mask(a, ELEM_COVERAGE, st + u16(a, st + 6u + 2u * i), 0u, seq[i]);
            }
            note_sequence(a, seq, (int)glyphs);
        }
    } else {
        a->bad = true;
    }
}

static void visit_chain(struct analysis *a, unsigned st) {
    unsigned format = u16(a, st);
    if (format == 1u || format == 2u) {
        visit_coverage(a, st + u16(a, st + 2u), true);
        unsigned head = 4u;
        if (format == 2u) {
            for (int k = 0; k < 3; k++) {
                unsigned cd = u16(a, st + 4u + 2u * (unsigned)k);
                if (cd) {
                    visit_classdef(a, st + cd);
                }
            }
            head = 10u;
        }
        unsigned sets = u16(a, st + head);
        for (unsigned s = 0u; s < sets && !a->bad; s++) {
            unsigned so = u16(a, st + head + 2u + 2u * s);
            if (!so) continue;
            unsigned set = st + so, rules = u16(a, set);
            unsigned cov = st + u16(a, st + 2u);
            unsigned cds[3] = { 0u, 0u, 0u };
            for (int k = 0; format == 2u && k < 3; k++) {
                unsigned cd = u16(a, st + 4u + 2u * (unsigned)k);
                cds[k] = cd ? st + cd : 0u;
            }
            for (unsigned r = 0u; r < rules && !a->bad; r++) {
                unsigned p = set + u16(a, set + 2u + 2u * r);
                unsigned rule = p;
                unsigned back = u16(a, p);
                for (unsigned i = 0u; i < back && format == 1u; i++) {
                    visit_glyph(a, u16(a, p + 2u + 2u * i));
                }
                p += 2u + 2u * back;
                unsigned input = u16(a, p);
                for (unsigned i = 1u; i < input && format == 1u; i++) {
                    visit_glyph(a, u16(a, p + 2u + 2u * (i - 1u)));
                }
                p += 2u + 2u * (input ? input - 1u : 0u);
                unsigned ahead = u16(a, p);
                for (unsigned i = 0u; i < ahead && format == 1u; i++) {
                    visit_glyph(a, u16(a, p + 2u + 2u * i));
                }
                p += 2u + 2u * ahead;
                note_reach(a, back, (input ? input - 1u : 0u) + ahead);
                unsigned records = u16(a, p);
                visit_records(a, p + 2u, records);
                if (!records || !a->direct || back + input + ahead > SEQ_MAX || !input) {
                    continue;
                }
                ascii_mask seq[SEQ_MAX];
                enum elem_kind kind = format == 1u ? ELEM_GLYPH : ELEM_CLASS;
                unsigned q = rule;
                for (unsigned i = 0u; i < back; i++) {
                    elem_mask(a, kind, cds[0], u16(a, q + 2u + 2u * i), seq[back - 1u - i]);
                }
                q += 2u + 2u * back;
                elem_mask(a, ELEM_COVERAGE, cov, 0u, seq[back]);
                if (format == 2u) {
                    ascii_mask c;
                    elem_mask(a, ELEM_CLASS, cds[1], s, c);
                    for (int w = 0; w < WUI_TK_LAYOUT_PAIR_CPS / 64; w++) {
                        seq[back][w] &= c[w];
                    }
                }
                for (unsigned i = 1u; i < input; i++) {
                    elem_mask(a, kind, cds[1], u16(a, q + 2u + 2u * (i - 1u)), seq[back + i]);
                }
                q += 2u + 2u * (input - 1u);
                for (unsigned i = 0u; i < ahead; i++) {
                    elem_mask(a, kind, cds[2], u16(a, q + 2u + 2u * i), seq[back + input + i]);
                }
                note_sequence(a, seq, (int)(back + input + ahead));
            }
        }
    } else if (format == 3u) {
        unsigned p = st + 2u;
        unsigned back = u16(a, p);
        for (unsigned i = 0u; i < back && !a->bad; i++) {
            visit_coverage(a, st + u16(a, p + 2u + 2u * i), false);
        }
        p += 2u + 2u * back;
        unsigned input = u16(a, p);
        for (unsigned i = 0u; i < input && !a->bad; i++) {
            visit_coverage(a, st + u16(a, p + 2u + 2u * i), i == 0u);
        }
        p += 2u + 2u * input;
        unsigned ahead = u16(a, p);
        for (unsigned i = 0u; i < ahead && !a->bad; i++) {
            visit_coverage(a, st + u16(a, p + 2u + 2u * i), false);
        }
        p += 2u + 2u * ahead;
        note_reach(a, back, (input ? input - 1u : 0u) + ahead);
        unsigned records = u16(a, p);
        visit_records(a, p + 2u, records);
        if (records && a->direct && input && back + input + ahead <= SEQ_MAX) {
            ascii_mask seq[SEQ_MAX];
            unsigned q = st + 2u;
            for (unsigned i = 0u; i < back; i++) {
                elem_mask(a, ELEM_COVERAGE, st + u16(a, q + 2u + 2u * i), 0u, seq[back - 1u - i]);
            }
            q += 2u + 2u * back;
            for (unsigned i = 0u; i < input; i++) {
                elem_mask(a, ELEM_COVERAGE, st + u16(a, q + 2u + 2u * i), 0u, seq[back + i]);
            }
            q += 2u + 2u * input;
            for (unsigned i = 0u; i < ahead; i++) {
                elem_mask(a, ELEM_COVERAGE, st + u16(a, q + 2u + 2u * i), 0u,
                          seq[back + input + i]);
            }
            note_sequence(a, seq, (int)(back + input + ahead));
        }
    } else {
        a->bad = true;
    }
}

static unsigned value_size(unsigned format) {
    return 2u * (unsigned)__builtin_popcount(format & 0xFFu);
}

static void visit_gsub(struct analysis *a, unsigned type, unsigned st) {
    switch (type) {
    case 1u:
    case 2u:
    case 3u: {
        visit_coverage(a, st + u16(a, st + 2u), true);
        ascii_mask seq[1];
        elem_mask(a, ELEM_COVERAGE, st + u16(a, st + 2u), 0u, seq[0]);
        note_sequence(a, seq, 1);
        break;
    }
    case 4u: {
        visit_coverage(a, st + u16(a, st + 2u), true);
        unsigned sets = u16(a, st + 4u);
        ascii_mask first;
        elem_mask(a, ELEM_COVERAGE, st + u16(a, st + 2u), 0u, first);
        for (unsigned s = 0u; s < sets && !a->bad; s++) {
            unsigned set = st + u16(a, st + 6u + 2u * s), ligs = u16(a, set);
            for (unsigned l = 0u; l < ligs && !a->bad; l++) {
                unsigned lig = set + u16(a, set + 2u + 2u * l);
                unsigned comps = u16(a, lig + 2u);
                note_reach(a, 0u, comps ? comps - 1u : 0u);
                for (unsigned c = 1u; c < comps && !a->bad; c++) {
                    add_glyph(a, u16(a, lig + 4u + 2u * (c - 1u)), 0u, true);
                }
                if (!a->direct || comps > SEQ_MAX || !comps) {
                    continue;
                }
                ascii_mask seq[SEQ_MAX];
                memcpy(seq[0], first, sizeof(ascii_mask));
                for (unsigned c = 1u; c < comps; c++) {
                    elem_mask(a, ELEM_GLYPH, 0u, u16(a, lig + 4u + 2u * (c - 1u)), seq[c]);
                }
                note_sequence(a, seq, (int)comps);
            }
        }
        break;
    }
    case 5u:
        visit_context(a, st);
        break;
    case 6u:
        visit_chain(a, st);
        break;
    case 8u: {
        visit_coverage(a, st + u16(a, st + 2u), true);
        unsigned p = st + 4u, back = u16(a, p);
        for (unsigned i = 0u; i < back && !a->bad; i++) {
            visit_coverage(a, st + u16(a, p + 2u + 2u * i), false);
        }
        p += 2u + 2u * back;
        unsigned ahead = u16(a, p);
        for (unsigned i = 0u; i < ahead && !a->bad; i++) {
            visit_coverage(a, st + u16(a, p + 2u + 2u * i), false);
        }
        note_reach(a, back, ahead);
        if (a->direct && back + 1u + ahead <= SEQ_MAX) {
            ascii_mask seq[SEQ_MAX];
            unsigned q = st + 4u;
            for (unsigned i = 0u; i < back; i++) {
                elem_mask(a, ELEM_COVERAGE, st + u16(a, q + 2u + 2u * i), 0u, seq[back - 1u - i]);
            }
            elem_mask(a, ELEM_COVERAGE, st + u16(a, st + 2u), 0u, seq[back]);
            q += 2u + 2u * back;
            for (unsigned i = 0u; i < ahead; i++) {
                elem_mask(a, ELEM_COVERAGE, st + u16(a, q + 2u + 2u * i), 0u, seq[back + 1u + i]);
            }
            note_sequence(a, seq, (int)(back + 1u + ahead));
        }
        break;
    }
    default:
        a->bad = true;
        break;
    }
}

static void visit_gpos(struct analysis *a, unsigned type, unsigned st) {
    ascii_mask seq[2];
    switch (type) {
    case 1u:
        visit_coverage(a, st + u16(a, st + 2u), true);
        elem_mask(a, ELEM_COVERAGE, st + u16(a, st + 2u), 0u, seq[0]);
        note_sequence(a, seq, 1);
        break;
    case 2u: {
        unsigned format = u16(a, st);
        visit_coverage(a, st + u16(a, st + 2u), true);
        elem_mask(a, ELEM_COVERAGE, st + u16(a, st + 2u), 0u, seq[0]);
        elem_mask(a, ELEM_ALL, 0u, 0u, seq[1]);
        note_sequence(a, seq, 2);
        unsigned vf1 = u16(a, st + 4u), vf2 = u16(a, st + 6u);
        if (vf2) {
            a->bad = true;
            break;
        }
        note_reach(a, 0u, 1u);
        if (format == 1u) {
            unsigned sets = u16(a, st + 8u);
            unsigned record = 2u + value_size(vf1);
            for (unsigned s = 0u; s < sets && !a->bad; s++) {
                unsigned set = st + u16(a, st + 10u + 2u * s), n = u16(a, set);
                for (unsigned i = 0u; i < n && !a->bad; i++) {
                    visit_glyph(a, u16(a, set + 2u + record * i));
                }
            }
        } else if (format == 2u) {
            visit_classdef(a, st + u16(a, st + 10u));
        } else {
            a->bad = true;
        }
        break;
    }
    case 3u:
        visit_coverage(a, st + u16(a, st + 2u), true);
        note_reach(a, 1u, 1u);
        elem_mask(a, ELEM_COVERAGE, st + u16(a, st + 2u), 0u, seq[0]);
        memcpy(seq[1], seq[0], sizeof(ascii_mask));
        note_sequence(a, seq, 2);
        break;
    case 4u:
    case 5u:
    case 6u:
        break;
    case 7u:
        visit_context(a, st);
        break;
    case 8u:
        visit_chain(a, st);
        break;
    default:
        a->bad = true;
        break;
    }
}

static void visit_lookup(struct analysis *a, unsigned index) {
    unsigned list = u16(a, 8u);
    if (index >= u16(a, list)) {
        a->bad = true;
        return;
    }
    unsigned lookup = list + u16(a, list + 2u + 2u * index);
    unsigned type = u16(a, lookup), flags = u16(a, lookup + 2u);
    unsigned subtables = u16(a, lookup + 4u);
    if (flags & 0x0002u) {
        a->bad = true;
        return;
    }
    bool gsub = (a->t.tag == HB_OT_TAG_GSUB);
    for (unsigned s = 0u; s < subtables && !a->bad; s++) {
        unsigned st = lookup + u16(a, lookup + 6u + 2u * s);
        unsigned t = type;
        if ((gsub && type == 7u) || (!gsub && type == 9u)) {
            t = u16(a, st + 2u);
            unsigned ext = u32(a, st + 4u);
            if (a->bad || st > a->t.len || ext > a->t.len - st) {
                a->bad = true;
                break;
            }
            st += ext;
        }
        if (gsub) {
            visit_gsub(a, t, st);
        } else {
            visit_gpos(a, t, st);
        }
    }
}

static const hb_script_t simple_scripts[] = {
    HB_SCRIPT_COMMON, HB_SCRIPT_LATIN, HB_SCRIPT_GREEK, HB_SCRIPT_CYRILLIC,
    HB_SCRIPT_ARMENIAN, HB_SCRIPT_GEORGIAN, HB_SCRIPT_HAN, HB_SCRIPT_HIRAGANA,
    HB_SCRIPT_KATAKANA, HB_SCRIPT_BOPOMOFO, HB_SCRIPT_RUNIC, HB_SCRIPT_OGHAM,
    HB_SCRIPT_BRAILLE, HB_SCRIPT_YI
};

bool wui_tk_font_layout_script_simple(hb_script_t script) {
    switch (script) {
    case HB_SCRIPT_INHERITED:
    case HB_SCRIPT_UNKNOWN:
    case HB_SCRIPT_COMMON:
    case HB_SCRIPT_LATIN:
    case HB_SCRIPT_GREEK:
    case HB_SCRIPT_CYRILLIC:
    case HB_SCRIPT_ARMENIAN:
    case HB_SCRIPT_GEORGIAN:
    case HB_SCRIPT_HAN:
    case HB_SCRIPT_HIRAGANA:
    case HB_SCRIPT_KATAKANA:
    case HB_SCRIPT_BOPOMOFO:
    case HB_SCRIPT_RUNIC:
    case HB_SCRIPT_OGHAM:
    case HB_SCRIPT_BRAILLE:
    case HB_SCRIPT_YI:
        return true;
    default:
        return false;
    }
}

static bool cp_complex(hb_unicode_funcs_t *uf, uint32_t cp) {
    switch (hb_unicode_general_category(uf, cp)) {
    case HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK:
    case HB_UNICODE_GENERAL_CATEGORY_SPACING_MARK:
    case HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK:
    case HB_UNICODE_GENERAL_CATEGORY_FORMAT:
    case HB_UNICODE_GENERAL_CATEGORY_CONTROL:
    case HB_UNICODE_GENERAL_CATEGORY_SURROGATE:
    case HB_UNICODE_GENERAL_CATEGORY_LINE_SEPARATOR:
    case HB_UNICODE_GENERAL_CATEGORY_PARAGRAPH_SEPARATOR:
        return true;
    default:
        break;
    }
    return cp == 0x2044u || hb_unicode_combining_class(uf, cp) != 0 ||
           !wui_tk_font_layout_script_simple(hb_unicode_script(uf, cp));
}

static const hb_feature_t fraction_off[] = {
    { HB_TAG('f', 'r', 'a', 'c'), 0u, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END },
    { HB_TAG('n', 'u', 'm', 'r'), 0u, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END },
    { HB_TAG('d', 'n', 'o', 'm'), 0u, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END }
};

static void collect_lookups(hb_face_t *face, hb_tag_t table, hb_set_t *out) {
    for (size_t i = 0u; i < sizeof(simple_scripts) / sizeof(simple_scripts[0]); i++) {
        hb_segment_properties_t props = {
            .direction = HB_DIRECTION_LTR,
            .script = simple_scripts[i],
            .language = hb_language_get_default()
        };
        hb_shape_plan_t *plan = hb_shape_plan_create_cached(
            face, &props, fraction_off,
            (unsigned)(sizeof(fraction_off) / sizeof(fraction_off[0])), NULL);
        hb_ot_shape_plan_collect_lookups(plan, table, out);
        hb_shape_plan_destroy(plan);
    }
}

static bool analyze_table(struct analysis *a, hb_face_t *face, hb_tag_t tag) {
    hb_blob_t *blob = hb_face_reference_table(face, tag);
    a->t = (struct table){ .tag = tag };
    a->t.data = (const uint8_t *)hb_blob_get_data(blob, &a->t.len);
    hb_set_clear(a->lookups);
    hb_set_clear(a->pending);
    hb_set_clear(a->seen_sets);
    if (a->t.len) {
        collect_lookups(face, tag, a->lookups);
        hb_set_t *direct = hb_set_copy(a->lookups);
        hb_set_union(a->pending, a->lookups);
        hb_codepoint_t l;
        while (!a->bad && (l = hb_set_get_min(a->pending)) != HB_SET_VALUE_INVALID) {
            hb_set_del(a->pending, l);
            a->direct = hb_set_has(direct, l);
            visit_lookup(a, l);
        }
        hb_set_destroy(direct);
        if (!a->bad) {
            hb_set_t *save = (tag == HB_OT_TAG_GSUB) ? a->gsub_lookups : a->gpos_lookups;
            if (save) {
                hb_set_union(save, a->lookups);
            }
        }
    }
    hb_blob_destroy(blob);
    return !a->bad;
}

/* Exact GSUB/GPOS reach-closure boundary link analysis for code points < 256.
 * Computes, for every glyph g, which code points in [32, 126] U [160, 255] can
 * produce g as their leftmost (rleft) or rightmost (rright) output glyph across
 * arbitrary GSUB cascades, then marks pair_links[a][b] (and the [0..127] mirror
 * ascii_links[a][b]) for every adjacent pattern step (including OpenType ignore
 * rules) that can span across boundary (a, b). */
#define AL_WORDS (WUI_TK_LAYOUT_PAIR_CPS / 64)

struct ascii_link_ctx {
    struct table t;
    wui_tk_font_layout *out;
    uint64_t (*rleft)[AL_WORDS];
    uint64_t (*rright)[AL_WORDS];
    unsigned glyphs;
    bool changed;
    bool bad;
};

static inline bool al_mask_any(const uint64_t m[AL_WORDS]) {
    return (m[0] | m[1] | m[2] | m[3]) != 0u;
}

static inline void al_mask_zero(uint64_t m[AL_WORDS]) {
    m[0] = m[1] = m[2] = m[3] = 0u;
}

static inline void al_mask_and(uint64_t dst[AL_WORDS], const uint64_t src[AL_WORDS]) {
    for (int w = 0; w < AL_WORDS; w++) {
        dst[w] &= src[w];
    }
}

static inline void al_mask_or(uint64_t dst[AL_WORDS], const uint64_t src[AL_WORDS]) {
    for (int w = 0; w < AL_WORDS; w++) {
        dst[w] |= src[w];
    }
}

static unsigned al_u16(struct ascii_link_ctx *c, unsigned off) {
    if (c->t.len < 2u || off > c->t.len - 2u) {
        c->bad = true;
        return 0u;
    }
    return ((unsigned)c->t.data[off] << 8) | c->t.data[off + 1u];
}

static unsigned al_u32(struct ascii_link_ctx *c, unsigned off) {
    if (c->t.len < 4u || off > c->t.len - 4u) {
        c->bad = true;
        return 0u;
    }
    return (al_u16(c, off) << 16) | al_u16(c, off + 2u);
}

static int al_cov_index(struct ascii_link_ctx *c, unsigned off, unsigned g) {
    unsigned fmt = al_u16(c, off), n = al_u16(c, off + 2u);
    if (!n || c->bad) {
        return -1;
    }
    if (fmt == 1u) {
        unsigned lo = 0u, hi = n;
        while (lo < hi && !c->bad) {
            unsigned mid = (lo + hi) / 2u;
            unsigned v = al_u16(c, off + 4u + 2u * mid);
            if (v == g) return (int)mid;
            if (v < g) lo = mid + 1u;
            else hi = mid;
        }
        return -1;
    }
    if (fmt == 2u) {
        unsigned lo = 0u, hi = n;
        while (lo < hi && !c->bad) {
            unsigned mid = (lo + hi) / 2u, r = off + 4u + 6u * mid;
            unsigned first = al_u16(c, r), last = al_u16(c, r + 2u);
            if (g >= first && g <= last) return (int)(al_u16(c, r + 4u) + g - first);
            if (last < g) lo = mid + 1u;
            else hi = mid;
        }
        return -1;
    }
    c->bad = true;
    return -1;
}

static unsigned al_class_get(struct ascii_link_ctx *c, unsigned off, unsigned g) {
    if (!off) {
        return 0u;
    }
    unsigned fmt = al_u16(c, off);
    if (fmt == 1u) {
        unsigned first = al_u16(c, off + 2u), n = al_u16(c, off + 4u);
        return (g >= first && g - first < n) ? al_u16(c, off + 6u + 2u * (g - first)) : 0u;
    }
    if (fmt != 2u) {
        c->bad = true;
        return 0u;
    }
    unsigned hi = al_u16(c, off + 2u), lo = 0u;
    while (lo < hi && !c->bad) {
        unsigned mid = (lo + hi) / 2u, r = off + 4u + 6u * mid;
        unsigned first = al_u16(c, r), last = al_u16(c, r + 2u);
        if (g >= first && g <= last) return al_u16(c, r + 4u);
        if (last < g) lo = mid + 1u;
        else hi = mid;
    }
    return 0u;
}

static void al_or_mask(struct ascii_link_ctx *c, uint64_t dst[AL_WORDS],
                       const uint64_t src[AL_WORDS]) {
    for (int w = 0; w < AL_WORDS; w++) {
        uint64_t n = dst[w] | src[w];
        if (n != dst[w]) {
            dst[w] = n;
            c->changed = true;
        }
    }
}

static void al_propagate_gsub(struct ascii_link_ctx *c, unsigned type, unsigned st) {
    switch (type) {
    case 1u: {
        unsigned fmt = al_u16(c, st);
        unsigned cov = st + al_u16(c, st + 2u);
        unsigned cfmt = al_u16(c, cov), cn = al_u16(c, cov + 2u);
        if (fmt == 1u) {
            int delta = (int16_t)al_u16(c, st + 4u);
            if (cfmt == 1u) {
                for (unsigned i = 0u; i < cn && !c->bad; i++) {
                    unsigned g = al_u16(c, cov + 4u + 2u * i);
                    unsigned out = (g + (unsigned)delta) & 0xFFFFu;
                    if (g < c->glyphs && out < c->glyphs) {
                        al_or_mask(c, c->rleft[out], c->rleft[g]);
                        al_or_mask(c, c->rright[out], c->rright[g]);
                    }
                }
            } else if (cfmt == 2u) {
                for (unsigned i = 0u; i < cn && !c->bad; i++) {
                    unsigned r = cov + 4u + 6u * i;
                    unsigned first = al_u16(c, r), last = al_u16(c, r + 2u);
                    for (unsigned g = first; g <= last && g < c->glyphs; g++) {
                        unsigned out = (g + (unsigned)delta) & 0xFFFFu;
                        if (out < c->glyphs) {
                            al_or_mask(c, c->rleft[out], c->rleft[g]);
                            al_or_mask(c, c->rright[out], c->rright[g]);
                        }
                    }
                }
            } else {
                c->bad = true;
            }
        } else if (fmt == 2u) {
            unsigned cnt = al_u16(c, st + 4u);
            if (cfmt == 1u) {
                for (unsigned i = 0u; i < cn && i < cnt && !c->bad; i++) {
                    unsigned g = al_u16(c, cov + 4u + 2u * i);
                    unsigned out = al_u16(c, st + 6u + 2u * i);
                    if (g < c->glyphs && out < c->glyphs) {
                        al_or_mask(c, c->rleft[out], c->rleft[g]);
                        al_or_mask(c, c->rright[out], c->rright[g]);
                    }
                }
            } else if (cfmt == 2u) {
                for (unsigned i = 0u; i < cn && !c->bad; i++) {
                    unsigned r = cov + 4u + 6u * i;
                    unsigned first = al_u16(c, r), last = al_u16(c, r + 2u);
                    unsigned base = al_u16(c, r + 4u);
                    for (unsigned g = first; g <= last && g < c->glyphs; g++) {
                        unsigned idx = base + (g - first);
                        if (idx < cnt) {
                            unsigned out = al_u16(c, st + 6u + 2u * idx);
                            if (out < c->glyphs) {
                                al_or_mask(c, c->rleft[out], c->rleft[g]);
                                al_or_mask(c, c->rright[out], c->rright[g]);
                            }
                        }
                    }
                }
            } else {
                c->bad = true;
            }
        } else {
            c->bad = true;
        }
        break;
    }
    case 2u: {
        unsigned cov = st + al_u16(c, st + 2u);
        unsigned cnt = al_u16(c, st + 4u);
        for (unsigned g = 0u; g < c->glyphs && !c->bad; g++) {
            if (!al_mask_any(c->rleft[g]) && !al_mask_any(c->rright[g])) {
                continue;
            }
            int idx = al_cov_index(c, cov, g);
            if (idx < 0 || (unsigned)idx >= cnt) {
                continue;
            }
            unsigned seq = st + al_u16(c, st + 6u + 2u * (unsigned)idx);
            unsigned gc = al_u16(c, seq);
            if (!gc) {
                /* Deletion can bring non-adjacent neighbors together across a boundary. */
                c->bad = true;
                return;
            }
            unsigned first = al_u16(c, seq + 2u);
            unsigned last = al_u16(c, seq + 2u + 2u * (gc - 1u));
            if (first < c->glyphs) al_or_mask(c, c->rleft[first], c->rleft[g]);
            if (last < c->glyphs) al_or_mask(c, c->rright[last], c->rright[g]);
        }
        break;
    }
    case 3u: {
        unsigned cov = st + al_u16(c, st + 2u);
        unsigned cnt = al_u16(c, st + 4u);
        for (unsigned g = 0u; g < c->glyphs && !c->bad; g++) {
            if (!al_mask_any(c->rleft[g]) && !al_mask_any(c->rright[g])) {
                continue;
            }
            int idx = al_cov_index(c, cov, g);
            if (idx < 0 || (unsigned)idx >= cnt) {
                continue;
            }
            unsigned aset = st + al_u16(c, st + 6u + 2u * (unsigned)idx);
            unsigned gc = al_u16(c, aset);
            for (unsigned k = 0u; k < gc && !c->bad; k++) {
                unsigned out = al_u16(c, aset + 2u + 2u * k);
                if (out < c->glyphs) {
                    al_or_mask(c, c->rleft[out], c->rleft[g]);
                    al_or_mask(c, c->rright[out], c->rright[g]);
                }
            }
        }
        break;
    }
    case 4u: {
        unsigned cov = st + al_u16(c, st + 2u);
        unsigned sets = al_u16(c, st + 4u);
        for (unsigned g = 0u; g < c->glyphs && !c->bad; g++) {
            if (!al_mask_any(c->rleft[g])) {
                continue;
            }
            int idx = al_cov_index(c, cov, g);
            if (idx < 0 || (unsigned)idx >= sets) {
                continue;
            }
            unsigned set = st + al_u16(c, st + 6u + 2u * (unsigned)idx);
            unsigned ligs = al_u16(c, set);
            for (unsigned li = 0u; li < ligs && !c->bad; li++) {
                unsigned lig = set + al_u16(c, set + 2u + 2u * li);
                unsigned out = al_u16(c, lig);
                unsigned comps = al_u16(c, lig + 2u);
                if (out >= c->glyphs || !comps) {
                    continue;
                }
                al_or_mask(c, c->rleft[out], c->rleft[g]);
                unsigned last_g = comps == 1u ? g : al_u16(c, lig + 4u + 2u * (comps - 2u));
                if (last_g < c->glyphs) {
                    al_or_mask(c, c->rright[out], c->rright[last_g]);
                }
            }
        }
        break;
    }
    case 5u:
    case 6u:
        break;
    case 8u: {
        unsigned cov = st + al_u16(c, st + 2u);
        unsigned p = st + 4u;
        unsigned back = al_u16(c, p);
        p += 2u + 2u * back;
        unsigned ahead = al_u16(c, p);
        p += 2u + 2u * ahead;
        unsigned scnt = al_u16(c, p);
        for (unsigned g = 0u; g < c->glyphs && !c->bad; g++) {
            if (!al_mask_any(c->rleft[g]) && !al_mask_any(c->rright[g])) {
                continue;
            }
            int idx = al_cov_index(c, cov, g);
            if (idx < 0 || (unsigned)idx >= scnt) {
                continue;
            }
            unsigned out = al_u16(c, p + 2u + 2u * (unsigned)idx);
            if (out < c->glyphs) {
                al_or_mask(c, c->rleft[out], c->rleft[g]);
                al_or_mask(c, c->rright[out], c->rright[g]);
            }
        }
        break;
    }
    default:
        c->bad = true;
        break;
    }
}

static void al_match(struct ascii_link_ctx *c, enum elem_kind kind, unsigned off,
                     unsigned val, bool use_right, uint64_t out[AL_WORDS]) {
    al_mask_zero(out);
    uint64_t (*rm)[AL_WORDS] = use_right ? c->rright : c->rleft;
    switch (kind) {
    case ELEM_ALL:
        for (unsigned g = 0u; g < c->glyphs; g++) {
            al_mask_or(out, rm[g]);
        }
        break;
    case ELEM_GLYPH:
        if (val < c->glyphs) {
            memcpy(out, rm[val], sizeof(uint64_t) * AL_WORDS);
        }
        break;
    case ELEM_COVERAGE: {
        unsigned fmt = al_u16(c, off), n = al_u16(c, off + 2u);
        if (fmt == 1u) {
            for (unsigned i = 0u; i < n && !c->bad; i++) {
                unsigned g = al_u16(c, off + 4u + 2u * i);
                if (g < c->glyphs) {
                    al_mask_or(out, rm[g]);
                }
            }
        } else if (fmt == 2u) {
            for (unsigned i = 0u; i < n && !c->bad; i++) {
                unsigned r = off + 4u + 6u * i;
                unsigned first = al_u16(c, r), last = al_u16(c, r + 2u);
                for (unsigned g = first; g <= last && g < c->glyphs; g++) {
                    al_mask_or(out, rm[g]);
                }
            }
        } else {
            c->bad = true;
        }
        break;
    }
    case ELEM_CLASS:
        for (unsigned g = 0u; g < c->glyphs && !c->bad; g++) {
            if (!al_mask_any(rm[g])) {
                continue;
            }
            if (al_class_get(c, off, g) == val) {
                al_mask_or(out, rm[g]);
            }
        }
        break;
    }
}

static void al_link_pair(struct ascii_link_ctx *c, const uint64_t left_a[AL_WORDS],
                         const uint64_t right_b[AL_WORDS]) {
    if (!al_mask_any(right_b)) {
        return;
    }
    for (int w = 0; w < AL_WORDS; w++) {
        uint64_t bits = left_a[w];
        while (bits) {
            int bit = __builtin_ctzll(bits);
            bits &= bits - 1u;
            unsigned cp = (unsigned)(w * 64 + bit);
            al_mask_or(c->out->pair_links[cp], right_b);
        }
    }
}

static void al_link_seq(struct ascii_link_ctx *c, uint64_t (*seq_r)[AL_WORDS],
                        uint64_t (*seq_l)[AL_WORDS], int n) {
    for (int k = 0; k + 1 < n; k++) {
        al_link_pair(c, seq_r[k], seq_l[k + 1]);
    }
}

static void al_collect_context(struct ascii_link_ctx *c, unsigned st) {
    unsigned fmt = al_u16(c, st);
    if (fmt == 1u || fmt == 2u) {
        unsigned cov = st + al_u16(c, st + 2u);
        unsigned cd = fmt == 2u ? st + al_u16(c, st + 4u) : 0u;
        unsigned head = fmt == 1u ? 4u : 6u;
        unsigned sets = al_u16(c, st + head);
        for (unsigned s = 0u; s < sets && !c->bad; s++) {
            unsigned so = al_u16(c, st + head + 2u + 2u * s);
            if (!so) continue;
            unsigned set = st + so, rules = al_u16(c, set);
            for (unsigned r = 0u; r < rules && !c->bad; r++) {
                unsigned rule = set + al_u16(c, set + 2u + 2u * r);
                unsigned glyphs = al_u16(c, rule);
                if (glyphs > SEQ_MAX) {
                    c->bad = true;
                    return;
                }
                if (glyphs < 2u) {
                    continue;
                }
                uint64_t sr[SEQ_MAX][AL_WORDS], sl[SEQ_MAX][AL_WORDS];
                al_match(c, ELEM_COVERAGE, cov, 0u, true, sr[0]);
                al_match(c, ELEM_COVERAGE, cov, 0u, false, sl[0]);
                if (fmt == 2u) {
                    uint64_t cr[AL_WORDS], cl[AL_WORDS];
                    al_match(c, ELEM_CLASS, cd, s, true, cr);
                    al_match(c, ELEM_CLASS, cd, s, false, cl);
                    al_mask_and(sr[0], cr);
                    al_mask_and(sl[0], cl);
                }
                for (unsigned i = 1u; i < glyphs; i++) {
                    unsigned v = al_u16(c, rule + 4u + 2u * (i - 1u));
                    enum elem_kind k = fmt == 1u ? ELEM_GLYPH : ELEM_CLASS;
                    al_match(c, k, cd, v, true, sr[i]);
                    al_match(c, k, cd, v, false, sl[i]);
                }
                al_link_seq(c, sr, sl, (int)glyphs);
            }
        }
    } else if (fmt == 3u) {
        unsigned glyphs = al_u16(c, st + 2u);
        if (glyphs > SEQ_MAX) {
            c->bad = true;
            return;
        }
        if (glyphs < 2u) {
            return;
        }
        uint64_t sr[SEQ_MAX][AL_WORDS], sl[SEQ_MAX][AL_WORDS];
        for (unsigned i = 0u; i < glyphs && !c->bad; i++) {
            unsigned cov = st + al_u16(c, st + 6u + 2u * i);
            al_match(c, ELEM_COVERAGE, cov, 0u, true, sr[i]);
            al_match(c, ELEM_COVERAGE, cov, 0u, false, sl[i]);
        }
        al_link_seq(c, sr, sl, (int)glyphs);
    } else {
        c->bad = true;
    }
}

static void al_collect_chain(struct ascii_link_ctx *c, unsigned st) {
    unsigned fmt = al_u16(c, st);
    if (fmt == 1u || fmt == 2u) {
        unsigned cov = st + al_u16(c, st + 2u);
        unsigned cds[3] = { 0u, 0u, 0u };
        unsigned head = 4u;
        if (fmt == 2u) {
            for (int k = 0; k < 3; k++) {
                unsigned cd = al_u16(c, st + 4u + 2u * (unsigned)k);
                cds[k] = cd ? st + cd : 0u;
            }
            head = 10u;
        }
        unsigned sets = al_u16(c, st + head);
        for (unsigned s = 0u; s < sets && !c->bad; s++) {
            unsigned so = al_u16(c, st + head + 2u + 2u * s);
            if (!so) continue;
            unsigned set = st + so, rules = al_u16(c, set);
            for (unsigned r = 0u; r < rules && !c->bad; r++) {
                unsigned rule = set + al_u16(c, set + 2u + 2u * r);
                unsigned p = rule;
                unsigned back = al_u16(c, p);
                p += 2u + 2u * back;
                unsigned input = al_u16(c, p);
                p += 2u + 2u * (input ? input - 1u : 0u);
                unsigned ahead = al_u16(c, p);
                if (!input) {
                    continue;
                }
                unsigned total = back + input + ahead;
                if (total > SEQ_MAX) {
                    c->bad = true;
                    return;
                }
                if (total < 2u) {
                    continue;
                }
                uint64_t sr[SEQ_MAX][AL_WORDS], sl[SEQ_MAX][AL_WORDS];
                enum elem_kind kind = fmt == 1u ? ELEM_GLYPH : ELEM_CLASS;
                unsigned q = rule;
                for (unsigned i = 0u; i < back; i++) {
                    unsigned v = al_u16(c, q + 2u + 2u * i);
                    al_match(c, kind, cds[0], v, true, sr[back - 1u - i]);
                    al_match(c, kind, cds[0], v, false, sl[back - 1u - i]);
                }
                q += 2u + 2u * back;
                al_match(c, ELEM_COVERAGE, cov, 0u, true, sr[back]);
                al_match(c, ELEM_COVERAGE, cov, 0u, false, sl[back]);
                if (fmt == 2u) {
                    uint64_t cr[AL_WORDS], cl[AL_WORDS];
                    al_match(c, ELEM_CLASS, cds[1], s, true, cr);
                    al_match(c, ELEM_CLASS, cds[1], s, false, cl);
                    al_mask_and(sr[back], cr);
                    al_mask_and(sl[back], cl);
                }
                for (unsigned i = 1u; i < input; i++) {
                    unsigned v = al_u16(c, q + 2u + 2u * (i - 1u));
                    al_match(c, kind, cds[1], v, true, sr[back + i]);
                    al_match(c, kind, cds[1], v, false, sl[back + i]);
                }
                q += 2u + 2u * (input - 1u);
                for (unsigned i = 0u; i < ahead; i++) {
                    unsigned v = al_u16(c, q + 2u + 2u * i);
                    al_match(c, kind, cds[2], v, true, sr[back + input + i]);
                    al_match(c, kind, cds[2], v, false, sl[back + input + i]);
                }
                al_link_seq(c, sr, sl, (int)total);
            }
        }
    } else if (fmt == 3u) {
        unsigned p = st + 2u;
        unsigned back = al_u16(c, p);
        p += 2u + 2u * back;
        unsigned input = al_u16(c, p);
        p += 2u + 2u * input;
        unsigned ahead = al_u16(c, p);
        if (!input) {
            return;
        }
        unsigned total = back + input + ahead;
        if (total > SEQ_MAX) {
            c->bad = true;
            return;
        }
        if (total < 2u) {
            return;
        }
        uint64_t sr[SEQ_MAX][AL_WORDS], sl[SEQ_MAX][AL_WORDS];
        unsigned q = st + 2u;
        for (unsigned i = 0u; i < back && !c->bad; i++) {
            unsigned cov = st + al_u16(c, q + 2u + 2u * i);
            al_match(c, ELEM_COVERAGE, cov, 0u, true, sr[back - 1u - i]);
            al_match(c, ELEM_COVERAGE, cov, 0u, false, sl[back - 1u - i]);
        }
        q += 2u + 2u * back;
        for (unsigned i = 0u; i < input && !c->bad; i++) {
            unsigned cov = st + al_u16(c, q + 2u + 2u * i);
            al_match(c, ELEM_COVERAGE, cov, 0u, true, sr[back + i]);
            al_match(c, ELEM_COVERAGE, cov, 0u, false, sl[back + i]);
        }
        q += 2u + 2u * input;
        for (unsigned i = 0u; i < ahead && !c->bad; i++) {
            unsigned cov = st + al_u16(c, q + 2u + 2u * i);
            al_match(c, ELEM_COVERAGE, cov, 0u, true, sr[back + input + i]);
            al_match(c, ELEM_COVERAGE, cov, 0u, false, sl[back + input + i]);
        }
        al_link_seq(c, sr, sl, (int)total);
    } else {
        c->bad = true;
    }
}

static void al_walk_table(hb_face_t *face, hb_tag_t tag, const hb_set_t *lookups,
                          struct ascii_link_ctx *c, bool propagate_only) {
    if (!lookups || hb_set_is_empty(lookups)) {
        return;
    }
    hb_blob_t *blob = hb_face_reference_table(face, tag);
    c->t = (struct table){ .tag = tag };
    c->t.data = (const uint8_t *)hb_blob_get_data(blob, &c->t.len);
    if (!c->t.len) {
        hb_blob_destroy(blob);
        return;
    }
    unsigned list = al_u16(c, 8u);
    unsigned nlookups = al_u16(c, list);
    bool gsub = (tag == HB_OT_TAG_GSUB);
    hb_codepoint_t lu = HB_SET_VALUE_INVALID;
    while (!c->bad && hb_set_next(lookups, &lu)) {
        if (lu >= nlookups) {
            c->bad = true;
            break;
        }
        unsigned lookup = list + al_u16(c, list + 2u + 2u * lu);
        unsigned type = al_u16(c, lookup);
        unsigned flags = al_u16(c, lookup + 2u);
        unsigned subs = al_u16(c, lookup + 4u);
        if (flags & 0x0006u) {
            /* IgnoreBase or IgnoreLigatures can skip across a split boundary. */
            c->bad = true;
            break;
        }
        for (unsigned s = 0u; s < subs && !c->bad; s++) {
            unsigned st = lookup + al_u16(c, lookup + 6u + 2u * s);
            unsigned ty = type;
            if ((gsub && type == 7u) || (!gsub && type == 9u)) {
                ty = al_u16(c, st + 2u);
                unsigned ext = al_u32(c, st + 4u);
                if (c->bad || st > c->t.len || ext > c->t.len - st) {
                    c->bad = true;
                    break;
                }
                st += ext;
            }
            if (propagate_only) {
                if (gsub) {
                    al_propagate_gsub(c, ty, st);
                }
                continue;
            }
            if (gsub) {
                if (ty == 4u) {
                    unsigned cov = st + al_u16(c, st + 2u);
                    unsigned sets = al_u16(c, st + 4u);
                    for (unsigned g = 0u; g < c->glyphs && !c->bad; g++) {
                        if (!al_mask_any(c->rright[g])) {
                            continue;
                        }
                        int idx = al_cov_index(c, cov, g);
                        if (idx < 0 || (unsigned)idx >= sets) {
                            continue;
                        }
                        unsigned set = st + al_u16(c, st + 6u + 2u * (unsigned)idx);
                        unsigned ligs = al_u16(c, set);
                        for (unsigned li = 0u; li < ligs && !c->bad; li++) {
                            unsigned lig = set + al_u16(c, set + 2u + 2u * li);
                            unsigned comps = al_u16(c, lig + 2u);
                            if (comps > SEQ_MAX) {
                                c->bad = true;
                                break;
                            }
                            if (comps < 2u) {
                                continue;
                            }
                            uint64_t sr[SEQ_MAX][AL_WORDS], sl[SEQ_MAX][AL_WORDS];
                            memcpy(sr[0], c->rright[g], sizeof(sr[0]));
                            memcpy(sl[0], c->rleft[g], sizeof(sl[0]));
                            for (unsigned k = 1u; k < comps; k++) {
                                unsigned cg = al_u16(c, lig + 4u + 2u * (k - 1u));
                                al_match(c, ELEM_GLYPH, 0u, cg, true, sr[k]);
                                al_match(c, ELEM_GLYPH, 0u, cg, false, sl[k]);
                            }
                            al_link_seq(c, sr, sl, (int)comps);
                        }
                    }
                } else if (ty == 5u) {
                    al_collect_context(c, st);
                } else if (ty == 6u) {
                    al_collect_chain(c, st);
                } else if (ty == 8u) {
                    unsigned cov = st + al_u16(c, st + 2u);
                    unsigned p = st + 4u;
                    unsigned back = al_u16(c, p);
                    p += 2u + 2u * back;
                    unsigned ahead = al_u16(c, p);
                    unsigned total = back + 1u + ahead;
                    if (total > SEQ_MAX) {
                        c->bad = true;
                        break;
                    }
                    if (total >= 2u) {
                        uint64_t sr[SEQ_MAX][AL_WORDS], sl[SEQ_MAX][AL_WORDS];
                        unsigned q = st + 4u;
                        for (unsigned i = 0u; i < back && !c->bad; i++) {
                            unsigned bc = st + al_u16(c, q + 2u + 2u * i);
                            al_match(c, ELEM_COVERAGE, bc, 0u, true, sr[back - 1u - i]);
                            al_match(c, ELEM_COVERAGE, bc, 0u, false, sl[back - 1u - i]);
                        }
                        al_match(c, ELEM_COVERAGE, cov, 0u, true, sr[back]);
                        al_match(c, ELEM_COVERAGE, cov, 0u, false, sl[back]);
                        q += 2u + 2u * back;
                        for (unsigned i = 0u; i < ahead && !c->bad; i++) {
                            unsigned ac = st + al_u16(c, q + 2u + 2u * i);
                            al_match(c, ELEM_COVERAGE, ac, 0u, true, sr[back + 1u + i]);
                            al_match(c, ELEM_COVERAGE, ac, 0u, false, sl[back + 1u + i]);
                        }
                        al_link_seq(c, sr, sl, (int)total);
                    }
                }
            } else {
                if (ty == 2u) {
                    unsigned fmt = al_u16(c, st);
                    unsigned cov = st + al_u16(c, st + 2u);
                    unsigned vf1 = al_u16(c, st + 4u), vf2 = al_u16(c, st + 6u);
                    if (fmt == 1u) {
                        unsigned sets = al_u16(c, st + 8u);
                        unsigned rec_sz = 2u + value_size(vf1) + value_size(vf2);
                        for (unsigned g = 0u; g < c->glyphs && !c->bad; g++) {
                            if (!al_mask_any(c->rright[g])) {
                                continue;
                            }
                            int idx = al_cov_index(c, cov, g);
                            if (idx < 0 || (unsigned)idx >= sets) {
                                continue;
                            }
                            unsigned set = st + al_u16(c, st + 10u + 2u * (unsigned)idx);
                            unsigned n = al_u16(c, set);
                            for (unsigned i = 0u; i < n && !c->bad; i++) {
                                unsigned g2 = al_u16(c, set + 2u + rec_sz * i);
                                uint64_t sl[AL_WORDS];
                                al_match(c, ELEM_GLYPH, 0u, g2, false, sl);
                                al_link_pair(c, c->rright[g], sl);
                            }
                        }
                    } else if (fmt == 2u) {
                        uint64_t sr[AL_WORDS], sl[AL_WORDS];
                        al_match(c, ELEM_COVERAGE, cov, 0u, true, sr);
                        al_match(c, ELEM_ALL, 0u, 0u, false, sl);
                        al_link_pair(c, sr, sl);
                    } else {
                        c->bad = true;
                    }
                } else if (ty == 3u) {
                    unsigned cov = st + al_u16(c, st + 2u);
                    uint64_t sr[AL_WORDS], sl[AL_WORDS];
                    al_match(c, ELEM_COVERAGE, cov, 0u, true, sr);
                    al_match(c, ELEM_COVERAGE, cov, 0u, false, sl);
                    al_link_pair(c, sr, sl);
                } else if (ty == 4u || ty == 5u || ty == 6u) {
                    /* If any reachable glyph is covered as a mark, bail out. */
                    unsigned mark_cov = st + al_u16(c, st + 2u);
                    uint64_t m[AL_WORDS];
                    al_match(c, ELEM_COVERAGE, mark_cov, 0u, false, m);
                    if (al_mask_any(m)) {
                        c->bad = true;
                    }
                } else if (ty == 7u) {
                    al_collect_context(c, st);
                } else if (ty == 8u) {
                    al_collect_chain(c, st);
                }
            }
        }
    }
    hb_blob_destroy(blob);
}

static void build_ascii_links(wui_tk_font_layout *l, hb_face_t *face,
                              hb_font_t *font, const struct analysis *a) {
    l->ascii_links_valid = false;
    memset(l->ascii_links, 0, sizeof(l->ascii_links));
    memset(l->pair_links, 0, sizeof(l->pair_links));
    if (!a->glyphs) {
        return;
    }
    struct ascii_link_ctx c = {
        .out = l,
        .glyphs = a->glyphs
    };
    c.rleft = (uint64_t (*)[AL_WORDS])calloc(a->glyphs, sizeof(*c.rleft));
    c.rright = (uint64_t (*)[AL_WORDS])calloc(a->glyphs, sizeof(*c.rright));
    if (!c.rleft || !c.rright) {
        free(c.rleft);
        free(c.rright);
        return;
    }

    uint64_t mapped[AL_WORDS] = { 0u, 0u, 0u, 0u };
    for (unsigned cp = 32u; cp < WUI_TK_LAYOUT_PAIR_CPS; cp++) {
        if (cp >= 127u && cp < 160u) {
            continue;
        }
        hb_codepoint_t g = 0u;
        if (hb_font_get_nominal_glyph(font, cp, &g) && g < a->glyphs) {
            if (cp >= 128u &&
                hb_ot_layout_get_glyph_class(face, g) == HB_OT_LAYOUT_GLYPH_CLASS_MARK) {
                continue;
            }
            uint64_t bit = UINT64_C(1) << (cp & 63u);
            c.rleft[g][cp >> 6] |= bit;
            c.rright[g][cp >> 6] |= bit;
            mapped[cp >> 6] |= bit;
        }
    }

    int iters = 0;
    do {
        c.changed = false;
        al_walk_table(face, HB_OT_TAG_GSUB, a->gsub_lookups, &c, true);
        iters++;
    } while (!c.bad && c.changed && iters < 32);
    if (c.changed) {
        c.bad = true;
    }

    /* Ensure no reachable glyph is a GDEF Mark (which IgnoreMarks could skip). */
    for (unsigned g = 0u; !c.bad && g < a->glyphs; g++) {
        if ((al_mask_any(c.rleft[g]) || al_mask_any(c.rright[g])) &&
            hb_ot_layout_get_glyph_class(face, g) == HB_OT_LAYOUT_GLYPH_CLASS_MARK) {
            c.bad = true;
        }
    }

    if (!c.bad) {
        al_walk_table(face, HB_OT_TAG_GSUB, a->gsub_lookups, &c, false);
    }
    if (!c.bad) {
        al_walk_table(face, HB_OT_TAG_GPOS, a->gpos_lookups, &c, false);
    }

    if (!c.bad) {
        /* Never split across runs of '=' so wui_tk_cell_shape_text()'s 4+ '='
         * ligature suppression always sees the full contiguous run. */
        l->pair_links['=']['=' >> 6] |= UINT64_C(1) << ('=' & 63u);
        /* Conservatively link unmapped or control code points to everything
         * so boundary splitting never divides across them. */
        uint64_t unmapped[AL_WORDS];
        for (int w = 0; w < AL_WORDS; w++) {
            unmapped[w] = ~mapped[w];
        }
        for (unsigned cp = 0u; cp < WUI_TK_LAYOUT_PAIR_CPS; cp++) {
            if ((unmapped[cp >> 6] >> (cp & 63u)) & 1u) {
                for (int w = 0; w < AL_WORDS; w++) {
                    l->pair_links[cp][w] = ~UINT64_C(0);
                }
            } else {
                al_mask_or(l->pair_links[cp], unmapped);
            }
        }
        for (unsigned cp = 0u; cp < 128u; cp++) {
            l->ascii_links[cp][0] = l->pair_links[cp][0];
            l->ascii_links[cp][1] = l->pair_links[cp][1];
        }
        l->ascii_links_valid = true;
    } else {
        memset(l->pair_links, 0xFF, sizeof(l->pair_links));
        memset(l->ascii_links, 0xFF, sizeof(l->ascii_links));
    }

    free(c.rleft);
    free(c.rright);
}

static bool face_has_table(hb_face_t *face, hb_tag_t tag) {
    hb_blob_t *blob = hb_face_reference_table(face, tag);
    bool has = hb_blob_get_length(blob) > 0u;
    hb_blob_destroy(blob);
    return has;
}

struct rep_slot {
    uint64_t key;
    uint32_t cp;
};

static uint64_t rep_key(uint64_t sig, unsigned gdef, unsigned gc) {
    return mix64(sig ^ (((uint64_t)gdef << 40) | ((uint64_t)gc << 48))) | 1u;
}

static struct rep_slot *rep_find(struct rep_slot *slots, uint32_t mask, uint64_t key) {
    for (uint32_t i = (uint32_t)key & mask;; i = (i + 1u) & mask) {
        if (slots[i].key == key || !slots[i].key) {
            return &slots[i];
        }
    }
}

static void map_put(wui_tk_font_layout *l, uint32_t cp, uint32_t entry_val) {
    for (uint32_t i = (cp * 2654435761u) & l->mask;; i = (i + 1u) & l->mask) {
        if (!l->keys[i] || l->keys[i] == cp) {
            l->keys[i] = cp;
            l->values[i] = entry_val;
            return;
        }
    }
}

uint32_t wui_tk_font_layout_entry_slow(const wui_tk_font_layout *l, uint32_t cp) {
    if (l->mask) {
        for (uint32_t i = (cp * 2654435761u) & l->mask;; i = (i + 1u) & l->mask) {
            if (l->keys[i] == cp) {
                return l->values[i];
            }
            if (!l->keys[i]) {
                break;
            }
        }
    }
    return ((uint32_t)WUI_TK_LAYOUT_COMPLEX << WUI_TK_LAYOUT_ROLE_SHIFT) | (cp & WUI_TK_LAYOUT_CP_MASK);
}

static uint32_t make_entry(enum wui_tk_layout_role role, uint32_t cp) {
    return ((uint32_t)role << WUI_TK_LAYOUT_ROLE_SHIFT) | (cp & WUI_TK_LAYOUT_CP_MASK);
}

static void fill_ascii_is_input(wui_tk_font_layout *l) {
    const uint32_t input_thresh =
        (uint32_t)WUI_TK_LAYOUT_INPUT << WUI_TK_LAYOUT_ROLE_SHIFT;
    for (uint32_t cp = 0u; cp < 128u; cp++) {
        l->ascii_is_input[cp] = l->ascii[cp] >= input_thresh ? 1u : 0u;
    }
}

static void make_opaque(wui_tk_font_layout *l) {
    l->opaque = true;
    l->ascii_links_valid = false;
    memset(l->pairs, 0xFF, sizeof(l->pairs));
    memset(l->chain_pairs, 0xFF, sizeof(l->chain_pairs));
    memset(l->pair_links, 0xFF, sizeof(l->pair_links));
    memset(l->ascii_links, 0xFF, sizeof(l->ascii_links));
    memset(l->trigger, 0xFF, sizeof(l->trigger));
    for (uint32_t cp = 0u; cp < 128u; cp++) {
        l->ascii[cp] = make_entry(WUI_TK_LAYOUT_COMPLEX, cp);
        l->ascii_is_input[cp] = 1u;
    }
}

struct group_map {
    struct rep_slot *slots;
    uint32_t mask;
    unsigned used;
};

#define GROUP_MIN_SLOTS 64u

static uint32_t hash_slots(unsigned count) {
    uint32_t slots = 1u;
    while (slots <= count + (count >> 1)) {
        slots <<= 1;
    }
    return count ? slots : 0u;
}

static bool group_grow(struct group_map *g) {
    uint32_t slots = (g->mask + 1u) * 2u;
    struct rep_slot *next = (struct rep_slot *)calloc(slots, sizeof(*next));
    if (!next) {
        return false;
    }
    for (uint32_t i = 0u; i <= g->mask; i++) {
        if (!g->slots[i].key) {
            continue;
        }
        struct rep_slot *slot = rep_find(next, slots - 1u, g->slots[i].key);
        *slot = g->slots[i];
    }
    free(g->slots);
    g->slots = next;
    g->mask = slots - 1u;
    return true;
}

static bool group_add(struct group_map *g, uint64_t key, uint32_t cp) {
    if (!g->slots) {
        g->slots = (struct rep_slot *)calloc(GROUP_MIN_SLOTS, sizeof(*g->slots));
        if (!g->slots) {
            return false;
        }
        g->mask = GROUP_MIN_SLOTS - 1u;
    }
    struct rep_slot *slot = rep_find(g->slots, g->mask, key);
    if (slot->key) {
        return true;
    }
    if ((g->used + 1u) * 2u > g->mask + 1u) {
        if (!group_grow(g)) {
            return false;
        }
        slot = rep_find(g->slots, g->mask, key);
    }
    *slot = (struct rep_slot){ .key = key, .cp = cp };
    g->used++;
    return true;
}

static bool fill_map(wui_tk_font_layout *l, hb_face_t *face, const struct analysis *a) {
    hb_map_t *mapping = hb_map_create();
    hb_set_t *unicodes = hb_set_create();
    hb_face_collect_nominal_glyph_mapping(face, mapping, unicodes);
    bool ok = hb_map_allocation_successful(mapping);

    struct group_map groups = {0};
    hb_unicode_funcs_t *uf = hb_unicode_funcs_get_default();
    unsigned mapped = 0u;

    for (int pass = 0; ok && pass < 2; pass++) {
        if (pass == 1) {
            uint32_t map_slots = hash_slots(mapped);
            if (map_slots) {
                l->mask = map_slots - 1u;
                l->keys = (uint32_t *)calloc(map_slots, sizeof(*l->keys));
                l->values = (uint32_t *)calloc(map_slots, sizeof(*l->values));
                ok = l->keys && l->values;
            }
        }
        hb_codepoint_t cp = HB_SET_VALUE_INVALID;
        while (ok && hb_set_next(unicodes, &cp)) {
            if (cp > WUI_TK_LAYOUT_CP_MASK || cp <= (hb_codepoint_t)' ') {
                continue;
            }
            hb_codepoint_t g = hb_map_get(mapping, cp);
            unsigned gdef = hb_ot_layout_get_glyph_class(face, g);
            enum wui_tk_layout_role role;
            if (g >= a->glyphs || cp_complex(uf, cp) ||
                gdef == HB_OT_LAYOUT_GLYPH_CLASS_MARK ||
                gdef == HB_OT_LAYOUT_GLYPH_CLASS_LIGATURE) {
                role = WUI_TK_LAYOUT_COMPLEX;
            } else if ((a->input[g >> 6] >> (g & 63u)) & 1u) {
                role = WUI_TK_LAYOUT_INPUT;
            } else {
                role = a->sig[g] ? WUI_TK_LAYOUT_CONTEXT : WUI_TK_LAYOUT_NEUTRAL;
            }
            bool needs_group = (role == WUI_TK_LAYOUT_CONTEXT || role == WUI_TK_LAYOUT_NEUTRAL);
            if (pass == 0) {
                if (cp >= 128u && role != WUI_TK_LAYOUT_COMPLEX) {
                    mapped++;
                }
                if (needs_group &&
                    !group_add(&groups, rep_key(a->sig[g], gdef,
                                                (unsigned)hb_unicode_general_category(uf, cp)), cp)) {
                    ok = false;
                }
                continue;
            }
            if (cp >= 128u && role == WUI_TK_LAYOUT_COMPLEX) {
                continue;
            }
            uint32_t stand_in = cp;
            if (needs_group) {
                stand_in = rep_find(groups.slots, groups.mask,
                                    rep_key(a->sig[g], gdef,
                                            (unsigned)hb_unicode_general_category(uf, cp)))->cp;
            }
            if (cp < 128u) {
                l->ascii[cp] = make_entry(role, stand_in);
            } else {
                map_put(l, cp, make_entry(role, stand_in));
            }
        }
    }
    free(groups.slots);
    hb_map_destroy(mapping);
    hb_set_destroy(unicodes);
    return ok;
}

wui_tk_font_layout *wui_tk_font_layout_build(hb_face_t *face) {
    wui_tk_font_layout *l = (wui_tk_font_layout *)layout_alloc64(sizeof(*l));
    if (!l) {
        return NULL;
    }
    memset(l, 0, sizeof(*l));
    for (uint32_t cp = 0u; cp < 128u; cp++) {
        l->ascii[cp] = make_entry(WUI_TK_LAYOUT_COMPLEX, cp);
    }
    if (!face || hb_aat_layout_has_substitution(face) ||
        hb_aat_layout_has_positioning(face) || hb_aat_layout_has_tracking(face) ||
        face_has_table(face, HB_TAG('k', 'e', 'r', 'n'))) {
        make_opaque(l);
        return l;
    }

    struct analysis a = { .glyphs = hb_face_get_glyph_count(face), .out = l };
    hb_font_t *font = hb_font_create(face);
    for (unsigned cp = 33u; cp < WUI_TK_LAYOUT_PAIR_CPS; cp++) {
        hb_codepoint_t g = 0u;
        if (cp != 127u && hb_font_get_nominal_glyph(font, cp, &g)) {
            a.ascii_gid[cp] = g;
            a.ascii_all[cp >> 6] |= UINT64_C(1) << (cp & 63u);
        }
    }
    a.sig = (uint64_t *)calloc(a.glyphs ? a.glyphs : 1u, sizeof(*a.sig));
    a.input = (uint64_t *)calloc(a.glyphs / 64u + 1u, sizeof(*a.input));
    bool ok = a.sig && a.input;
    if (ok && (face_has_table(face, HB_OT_TAG_GSUB) ||
               face_has_table(face, HB_OT_TAG_GPOS))) {
        a.seen_sets = hb_set_create();
        a.lookups = hb_set_create();
        a.pending = hb_set_create();
        a.gsub_lookups = hb_set_create();
        a.gpos_lookups = hb_set_create();
        ok = analyze_table(&a, face, HB_OT_TAG_GSUB) &&
             analyze_table(&a, face, HB_OT_TAG_GPOS);
    }
    ok = ok && a.back <= REACH_MAX && a.ahead <= REACH_MAX;
    if (ok) {
        l->reach_back = (uint8_t)a.back;
        l->reach_ahead = (uint8_t)a.ahead;
        ok = fill_map(l, face, &a);
    }
    if (!ok) {
        free(l->keys);
        free(l->values);
        l->keys = NULL;
        l->values = NULL;
        l->mask = 0u;
        make_opaque(l);
    } else {
        fill_ascii_is_input(l);
        build_ascii_links(l, face, font, &a);
    }
    hb_font_destroy(font);
    if (a.seen_sets) {
        hb_set_destroy(a.seen_sets);
        hb_set_destroy(a.lookups);
        hb_set_destroy(a.pending);
        hb_set_destroy(a.gsub_lookups);
        hb_set_destroy(a.gpos_lookups);
    }
    free(a.sig);
    free(a.input);
    return l;
}

#else

bool wui_tk_font_layout_script_simple(hb_script_t script) {
    (void)script;
    return true;
}

uint32_t wui_tk_font_layout_entry_slow(const wui_tk_font_layout *l, uint32_t cp) {
    (void)l;
    return ((uint32_t)WUI_TK_LAYOUT_COMPLEX << WUI_TK_LAYOUT_ROLE_SHIFT) | (cp & WUI_TK_LAYOUT_CP_MASK);
}

wui_tk_font_layout *wui_tk_font_layout_build(hb_face_t *face) {
    (void)face;
    wui_tk_font_layout *l = (wui_tk_font_layout *)layout_alloc64(sizeof(*l));
    if (!l) {
        return NULL;
    }
    memset(l, 0, sizeof(*l));
    l->opaque = true;
    memset(l->pairs, 0xFF, sizeof(l->pairs));
    memset(l->chain_pairs, 0xFF, sizeof(l->chain_pairs));
    memset(l->pair_links, 0xFF, sizeof(l->pair_links));
    memset(l->ascii_links, 0xFF, sizeof(l->ascii_links));
    memset(l->trigger, 0xFF, sizeof(l->trigger));
    for (uint32_t cp = 0u; cp < 128u; cp++) {
        l->ascii[cp] = ((uint32_t)WUI_TK_LAYOUT_COMPLEX << WUI_TK_LAYOUT_ROLE_SHIFT) | cp;
        l->ascii_is_input[cp] = 1u;
    }
    return l;
}

#endif /* !WUI_TK_USE_DIRECTWRITE */

void wui_tk_font_layout_free(wui_tk_font_layout *l) {
    if (!l) {
        return;
    }
    free(l->keys);
    free(l->values);
    layout_free64(l);
}
