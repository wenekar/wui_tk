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
    if (off + 2u > a->t.len) {
        a->bad = true;
        return 0u;
    }
    return ((unsigned)a->t.data[off] << 8) | a->t.data[off + 1u];
}

static unsigned u32(struct analysis *a, unsigned off) {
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
            st += u32(a, st + 4u);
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
    }
    hb_blob_destroy(blob);
    return !a->bad;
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

static void make_opaque(wui_tk_font_layout *l) {
    l->opaque = true;
    memset(l->pairs, 0xFF, sizeof(l->pairs));
    memset(l->chain_pairs, 0xFF, sizeof(l->chain_pairs));
    memset(l->trigger, 0xFF, sizeof(l->trigger));
    for (uint32_t cp = 0u; cp < 128u; cp++) {
        l->ascii[cp] = make_entry(WUI_TK_LAYOUT_COMPLEX, cp);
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
    hb_font_destroy(font);
    a.sig = (uint64_t *)calloc(a.glyphs ? a.glyphs : 1u, sizeof(*a.sig));
    a.input = (uint64_t *)calloc(a.glyphs / 64u + 1u, sizeof(*a.input));
    bool ok = a.sig && a.input;
    if (ok && (face_has_table(face, HB_OT_TAG_GSUB) ||
               face_has_table(face, HB_OT_TAG_GPOS))) {
        a.seen_sets = hb_set_create();
        a.lookups = hb_set_create();
        a.pending = hb_set_create();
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
    }
    if (a.seen_sets) {
        hb_set_destroy(a.seen_sets);
        hb_set_destroy(a.lookups);
        hb_set_destroy(a.pending);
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
    memset(l->trigger, 0xFF, sizeof(l->trigger));
    for (uint32_t cp = 0u; cp < 128u; cp++) {
        l->ascii[cp] = ((uint32_t)WUI_TK_LAYOUT_COMPLEX << WUI_TK_LAYOUT_ROLE_SHIFT) | cp;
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
