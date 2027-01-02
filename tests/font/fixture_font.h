/* In-memory TrueType fixture for font tests. fixture_font_build() writes a minimal font whose
 * family name the caller chooses, so a test can attach a face of a family that no platform
 * installs and know that only the attachment can resolve that family. The face maps
 * U+0020-U+007E at 1000 units per em: the space to an empty glyph FIXTURE_FONT_SPACE_ADVANCE
 * units wide and every other code point to a box FIXTURE_FONT_GLYPH_ADVANCE units wide.
 * fixture_font_build_features() adds tables for color glyphs and variable weights. */

#ifndef WUI_TK_TESTS_FONT_FIXTURE_FONT_H
#define WUI_TK_TESTS_FONT_FIXTURE_FONT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define FIXTURE_FONT_MAX_BYTES 4096u
#define FIXTURE_FONT_UPEM 1000
#define FIXTURE_FONT_SPACE_ADVANCE 300
#define FIXTURE_FONT_GLYPH_ADVANCE 600

typedef struct fixture_font_buf {
    uint8_t *data;
    size_t len;
    size_t cap;
    bool ok;
} fixture_font_buf;

static inline void fixture_font_u8(fixture_font_buf *b, uint32_t v) {
    if (b->len >= b->cap) {
        b->ok = false;
        return;
    }
    b->data[b->len++] = (uint8_t)(v & 0xFFu);
}

static inline void fixture_font_u16(fixture_font_buf *b, uint32_t v) {
    fixture_font_u8(b, v >> 8);
    fixture_font_u8(b, v);
}

static inline void fixture_font_i16(fixture_font_buf *b, int32_t v) {
    fixture_font_u16(b, (uint32_t)v & 0xFFFFu);
}

static inline void fixture_font_u32(fixture_font_buf *b, uint32_t v) {
    fixture_font_u16(b, v >> 16);
    fixture_font_u16(b, v);
}

static inline void fixture_font_pad4(fixture_font_buf *b) {
    while ((b->len & 3u) != 0u) {
        fixture_font_u8(b, 0u);
    }
}

static inline uint32_t fixture_font_checksum(const uint8_t *data, size_t len) {
    uint32_t sum = 0u;
    for (size_t i = 0u; i < len; i += 4u) {
        uint32_t word = 0u;
        for (size_t k = 0u; k < 4u; k++) {
            word = (word << 8) | (i + k < len ? data[i + k] : 0u);
        }
        sum += word;
    }
    return sum;
}

/* Writes a closed rectangular contour from (x0, 0) to (x1, 700) as a simple glyph. */
static inline void fixture_font_box_glyph(fixture_font_buf *b, int32_t x0, int32_t x1) {
    fixture_font_i16(b, 1);
    fixture_font_i16(b, x0);
    fixture_font_i16(b, 0);
    fixture_font_i16(b, x1);
    fixture_font_i16(b, 700);
    fixture_font_u16(b, 3u);
    fixture_font_u16(b, 0u);
    for (int i = 0; i < 4; i++) {
        fixture_font_u8(b, 0x01u);
    }
    static const int32_t dx[4] = { 0, 0, 1, 0 };
    static const int32_t dy[4] = { 0, 700, 0, -700 };
    for (int i = 0; i < 4; i++) {
        fixture_font_i16(b, i == 0 ? x0 : dx[i] * (x1 - x0));
    }
    for (int i = 0; i < 4; i++) {
        fixture_font_i16(b, dy[i]);
    }
    fixture_font_pad4(b);
}

static inline void fixture_font_name_string(fixture_font_buf *b, const char *s, bool utf16) {
    for (const char *p = s; *p; p++) {
        if (utf16) {
            fixture_font_u8(b, 0u);
        }
        fixture_font_u8(b, (uint8_t)*p);
    }
}

enum {
    FIXTURE_FONT_COLOR = 1u,    /* Draws the box glyph as one red layer (COLR and CPAL). */
    FIXTURE_FONT_VARIABLE = 2u, /* Adds a weight axis with named instances at 400 and 900. */
};

/* Builds the font of family (printable ASCII, at most 63 bytes) into out and returns its byte
 * length, or 0 when family fails validation or the font does not fit out_cap bytes. When
 * extra_lo > 0x007E and extra_lo <= extra_hi < 0xFFFF (at most 64 code points), also maps
 * [extra_lo, extra_hi] to the box glyph. features combines FIXTURE_FONT_COLOR and
 * FIXTURE_FONT_VARIABLE. */
static inline size_t fixture_font_build_features(const char *family, uint32_t extra_lo,
                                                 uint32_t extra_hi, uint32_t features,
                                                 uint8_t *out, size_t out_cap) {
    bool has_extra = extra_lo > 0x007Eu && extra_lo <= extra_hi && extra_hi < 0xFFFFu;
    uint32_t extra_count = has_extra ? (extra_hi - extra_lo + 1u) : 0u;
    if (extra_count > 64u) {
        return 0u;
    }
    size_t family_len = family ? strlen(family) : 0u;
    if (family_len == 0u || family_len > 63u) {
        return 0u;
    }
    char ps_name[64];
    size_t ps_len = 0u;
    for (size_t i = 0u; i < family_len; i++) {
        if (family[i] < 0x20 || family[i] > 0x7E) {
            return 0u;
        }
        if (family[i] != ' ') {
            ps_name[ps_len++] = family[i];
        }
    }
    ps_name[ps_len] = '\0';

    enum { T_COLR, T_CPAL, T_OS2, T_CMAP, T_FVAR, T_GLYF, T_HEAD, T_HHEA, T_HMTX, T_LOCA, T_MAXP, T_NAME, T_POST, T_COUNT };
    /* The table directory lists tags in ascending byte order. */
    static const char *const tags[T_COUNT] = {
        "COLR", "CPAL", "OS/2", "cmap", "fvar", "glyf", "head", "hhea", "hmtx", "loca", "maxp", "name", "post"
    };
    uint8_t tables[T_COUNT][512];
    size_t lens[T_COUNT] = { 0 };
    fixture_font_buf t;

    t = (fixture_font_buf){ tables[T_OS2], 0u, sizeof(tables[0]), true };
    fixture_font_u16(&t, 4u);
    fixture_font_i16(&t, FIXTURE_FONT_GLYPH_ADVANCE);
    fixture_font_u16(&t, 400u);
    fixture_font_u16(&t, 5u);
    fixture_font_u16(&t, 0u);
    static const int32_t sub_sup_strike[] = { 650, 600, 0, 75, 650, 600, 0, 350, 50, 300, 0 };
    for (size_t i = 0u; i < sizeof(sub_sup_strike) / sizeof(sub_sup_strike[0]); i++) {
        fixture_font_i16(&t, sub_sup_strike[i]);
    }
    for (int i = 0; i < 10; i++) {
        fixture_font_u8(&t, 0u);
    }
    fixture_font_u32(&t, 1u);
    fixture_font_u32(&t, 0u);
    fixture_font_u32(&t, 0u);
    fixture_font_u32(&t, 0u);
    fixture_font_name_string(&t, "NONE", false);
    fixture_font_u16(&t, 0x0040u);
    fixture_font_u16(&t, 0x0020u);
    fixture_font_u16(&t, has_extra ? extra_hi : 0x007Eu);
    fixture_font_i16(&t, 800);
    fixture_font_i16(&t, -200);
    fixture_font_i16(&t, 0);
    fixture_font_u16(&t, 800u);
    fixture_font_u16(&t, 200u);
    fixture_font_u32(&t, 1u);
    fixture_font_u32(&t, 0u);
    fixture_font_i16(&t, 500);
    fixture_font_i16(&t, 700);
    fixture_font_u16(&t, 0u);
    fixture_font_u16(&t, 0x0020u);
    fixture_font_u16(&t, 1u);
    lens[T_OS2] = t.len;
    bool ok = t.ok;

    /* A format 4 subtable maps U+0020-U+007E (and optional [extra_lo, extra_hi]) through a
     * glyph ID array: the space to glyph 1 and every other code point to glyph 2. */
    uint32_t seg_count = has_extra ? 3u : 2u;
    uint32_t seg_count_x2 = 2u * seg_count;
    t = (fixture_font_buf){ tables[T_CMAP], 0u, sizeof(tables[0]), true };
    fixture_font_u16(&t, 0u);
    fixture_font_u16(&t, 1u);
    fixture_font_u16(&t, 3u);
    fixture_font_u16(&t, 1u);
    fixture_font_u32(&t, 12u);
    fixture_font_u16(&t, 4u);
    fixture_font_u16(&t, 14u + 2u * seg_count + 2u + 2u * seg_count * 3u +
                         2u * (95u + extra_count));
    fixture_font_u16(&t, 0u);
    fixture_font_u16(&t, seg_count_x2);
    fixture_font_u16(&t, 4u);
    fixture_font_u16(&t, 1u);
    fixture_font_u16(&t, seg_count_x2 - 4u);
    fixture_font_u16(&t, 0x007Eu);
    if (has_extra) {
        fixture_font_u16(&t, extra_hi);
    }
    fixture_font_u16(&t, 0xFFFFu);
    fixture_font_u16(&t, 0u);
    fixture_font_u16(&t, 0x0020u);
    if (has_extra) {
        fixture_font_u16(&t, extra_lo);
    }
    fixture_font_u16(&t, 0xFFFFu);
    fixture_font_u16(&t, 0u);
    if (has_extra) {
        fixture_font_u16(&t, 0u);
    }
    fixture_font_u16(&t, 1u);
    fixture_font_u16(&t, seg_count_x2);
    if (has_extra) {
        fixture_font_u16(&t, 2u * (seg_count - 1u) + 2u * 95u);
    }
    fixture_font_u16(&t, 0u);
    for (uint32_t cp = 0x20u; cp <= 0x7Eu; cp++) {
        fixture_font_u16(&t, cp == 0x20u ? 1u : 2u);
    }
    for (uint32_t i = 0u; i < extra_count; i++) {
        fixture_font_u16(&t, 2u);
    }
    lens[T_CMAP] = t.len;
    ok = ok && t.ok;

    t = (fixture_font_buf){ tables[T_GLYF], 0u, sizeof(tables[0]), true };
    fixture_font_box_glyph(&t, 50, 450);
    size_t notdef_end = t.len;
    fixture_font_box_glyph(&t, 50, 550);
    lens[T_GLYF] = t.len;
    ok = ok && t.ok;

    t = (fixture_font_buf){ tables[T_LOCA], 0u, sizeof(tables[0]), true };
    fixture_font_u32(&t, 0u);
    fixture_font_u32(&t, (uint32_t)notdef_end);
    fixture_font_u32(&t, (uint32_t)notdef_end);
    fixture_font_u32(&t, (uint32_t)lens[T_GLYF]);
    lens[T_LOCA] = t.len;
    ok = ok && t.ok;

    /* checkSumAdjustment stays 0 until the whole font is assembled. */
    t = (fixture_font_buf){ tables[T_HEAD], 0u, sizeof(tables[0]), true };
    fixture_font_u32(&t, 0x00010000u);
    fixture_font_u32(&t, 0x00010000u);
    fixture_font_u32(&t, 0u);
    fixture_font_u32(&t, 0x5F0F3CF5u);
    fixture_font_u16(&t, 0x0003u);
    fixture_font_u16(&t, (uint32_t)FIXTURE_FONT_UPEM);
    for (int i = 0; i < 4; i++) {
        fixture_font_u32(&t, 0u);
    }
    fixture_font_i16(&t, 0);
    fixture_font_i16(&t, 0);
    fixture_font_i16(&t, 550);
    fixture_font_i16(&t, 700);
    fixture_font_u16(&t, 0u);
    fixture_font_u16(&t, 8u);
    fixture_font_i16(&t, 2);
    fixture_font_i16(&t, 1);
    fixture_font_i16(&t, 0);
    lens[T_HEAD] = t.len;
    ok = ok && t.ok;

    t = (fixture_font_buf){ tables[T_HHEA], 0u, sizeof(tables[0]), true };
    fixture_font_u32(&t, 0x00010000u);
    fixture_font_i16(&t, 800);
    fixture_font_i16(&t, -200);
    fixture_font_i16(&t, 0);
    fixture_font_u16(&t, (uint32_t)FIXTURE_FONT_GLYPH_ADVANCE);
    fixture_font_i16(&t, 0);
    fixture_font_i16(&t, 50);
    fixture_font_i16(&t, 550);
    fixture_font_i16(&t, 1);
    fixture_font_i16(&t, 0);
    fixture_font_i16(&t, 0);
    for (int i = 0; i < 5; i++) {
        fixture_font_i16(&t, 0);
    }
    fixture_font_u16(&t, 3u);
    lens[T_HHEA] = t.len;
    ok = ok && t.ok;

    t = (fixture_font_buf){ tables[T_HMTX], 0u, sizeof(tables[0]), true };
    fixture_font_u16(&t, 500u);
    fixture_font_i16(&t, 50);
    fixture_font_u16(&t, (uint32_t)FIXTURE_FONT_SPACE_ADVANCE);
    fixture_font_i16(&t, 0);
    fixture_font_u16(&t, (uint32_t)FIXTURE_FONT_GLYPH_ADVANCE);
    fixture_font_i16(&t, 50);
    lens[T_HMTX] = t.len;
    ok = ok && t.ok;

    t = (fixture_font_buf){ tables[T_MAXP], 0u, sizeof(tables[0]), true };
    fixture_font_u32(&t, 0x00010000u);
    fixture_font_u16(&t, 3u);
    fixture_font_u16(&t, 4u);
    fixture_font_u16(&t, 1u);
    fixture_font_u16(&t, 0u);
    fixture_font_u16(&t, 0u);
    fixture_font_u16(&t, 2u);
    for (int i = 0; i < 8; i++) {
        fixture_font_u16(&t, 0u);
    }
    lens[T_MAXP] = t.len;
    ok = ok && t.ok;

    /* Macintosh Roman and Windows Unicode records, sorted by platform and then name ID. */
    t = (fixture_font_buf){ tables[T_NAME], 0u, sizeof(tables[0]), true };
    const char *strings[5] = { family, "Regular", family, family, ps_name };
    static const uint32_t name_ids[5] = { 1u, 2u, 3u, 4u, 6u };
    fixture_font_u16(&t, 0u);
    fixture_font_u16(&t, 10u);
    fixture_font_u16(&t, 6u + 12u * 10u);
    uint32_t str_off = 0u;
    for (int platform = 0; platform < 2; platform++) {
        bool utf16 = platform == 1;
        for (int i = 0; i < 5; i++) {
            uint32_t len = (uint32_t)strlen(strings[i]) * (utf16 ? 2u : 1u);
            fixture_font_u16(&t, utf16 ? 3u : 1u);
            fixture_font_u16(&t, utf16 ? 1u : 0u);
            fixture_font_u16(&t, utf16 ? 0x0409u : 0u);
            fixture_font_u16(&t, name_ids[i]);
            fixture_font_u16(&t, len);
            fixture_font_u16(&t, str_off);
            str_off += len;
        }
    }
    for (int platform = 0; platform < 2; platform++) {
        for (int i = 0; i < 5; i++) {
            fixture_font_name_string(&t, strings[i], platform == 1);
        }
    }
    lens[T_NAME] = t.len;
    ok = ok && t.ok;

    t = (fixture_font_buf){ tables[T_POST], 0u, sizeof(tables[0]), true };
    fixture_font_u32(&t, 0x00030000u);
    fixture_font_u32(&t, 0u);
    fixture_font_i16(&t, -100);
    fixture_font_i16(&t, 50);
    for (int i = 0; i < 5; i++) {
        fixture_font_u32(&t, 0u);
    }
    lens[T_POST] = t.len;
    ok = ok && t.ok;
    if (!ok) {
        return 0u;
    }

    if ((features & FIXTURE_FONT_COLOR) != 0u) {
        t = (fixture_font_buf){ tables[T_COLR], 0u, sizeof(tables[0]), true };
        fixture_font_u16(&t, 0u);
        fixture_font_u16(&t, 1u);
        fixture_font_u32(&t, 14u);
        fixture_font_u32(&t, 20u);
        fixture_font_u16(&t, 1u);
        fixture_font_u16(&t, 2u);
        fixture_font_u16(&t, 0u);
        fixture_font_u16(&t, 1u);
        fixture_font_u16(&t, 2u);
        fixture_font_u16(&t, 0u);
        lens[T_COLR] = t.len;

        t = (fixture_font_buf){ tables[T_CPAL], 0u, sizeof(tables[0]), true };
        fixture_font_u16(&t, 0u);
        fixture_font_u16(&t, 1u);
        fixture_font_u16(&t, 1u);
        fixture_font_u16(&t, 1u);
        fixture_font_u32(&t, 14u);
        fixture_font_u16(&t, 0u);
        fixture_font_u32(&t, 0x0000FFFFu); /* Blue, green, red, and alpha. */
        lens[T_CPAL] = t.len;
    }
    if ((features & FIXTURE_FONT_VARIABLE) != 0u) {
        t = (fixture_font_buf){ tables[T_FVAR], 0u, sizeof(tables[0]), true };
        fixture_font_u32(&t, 0x00010000u);
        fixture_font_u16(&t, 16u);
        fixture_font_u16(&t, 2u);
        fixture_font_u16(&t, 1u);
        fixture_font_u16(&t, 20u);
        fixture_font_u16(&t, 2u);
        fixture_font_u16(&t, 8u);
        fixture_font_name_string(&t, "wght", false);
        fixture_font_u32(&t, 400u << 16);
        fixture_font_u32(&t, 400u << 16);
        fixture_font_u32(&t, 900u << 16);
        fixture_font_u16(&t, 0u);
        fixture_font_u16(&t, 2u);
        for (uint32_t weight = 400u; weight <= 900u; weight += 500u) {
            fixture_font_u16(&t, 2u);
            fixture_font_u16(&t, 0u);
            fixture_font_u32(&t, weight << 16);
        }
        lens[T_FVAR] = t.len;
    }

    uint32_t table_count = 0u;
    for (int i = 0; i < T_COUNT; i++) {
        table_count += lens[i] != 0u ? 1u : 0u;
    }
    /* 10 to 13 tables, so the binary search range stays at 8 entries. */
    fixture_font_buf f = { out, 0u, out_cap, true };
    fixture_font_u32(&f, 0x00010000u);
    fixture_font_u16(&f, table_count);
    fixture_font_u16(&f, 128u);
    fixture_font_u16(&f, 3u);
    fixture_font_u16(&f, table_count * 16u - 128u);
    uint32_t offset = 12u + 16u * table_count;
    for (int i = 0; i < T_COUNT; i++) {
        if (lens[i] == 0u) {
            continue;
        }
        for (int k = 0; k < 4; k++) {
            fixture_font_u8(&f, (uint8_t)tags[i][k]);
        }
        fixture_font_u32(&f, fixture_font_checksum(tables[i], lens[i]));
        fixture_font_u32(&f, offset);
        fixture_font_u32(&f, (uint32_t)lens[i]);
        offset += ((uint32_t)lens[i] + 3u) & ~3u;
    }
    size_t head_offset = 0u;
    for (int i = 0; i < T_COUNT; i++) {
        if (i == T_HEAD) {
            head_offset = f.len;
        }
        for (size_t k = 0u; k < lens[i]; k++) {
            fixture_font_u8(&f, tables[i][k]);
        }
        fixture_font_pad4(&f);
    }
    if (!f.ok) {
        return 0u;
    }
    uint32_t adjust = 0xB1B0AFBAu - fixture_font_checksum(out, f.len);
    out[head_offset + 8u] = (uint8_t)(adjust >> 24);
    out[head_offset + 9u] = (uint8_t)(adjust >> 16);
    out[head_offset + 10u] = (uint8_t)(adjust >> 8);
    out[head_offset + 11u] = (uint8_t)adjust;
    return f.len;
}

static inline size_t fixture_font_build_extra_range(const char *family, uint32_t extra_lo,
                                                    uint32_t extra_hi, uint8_t *out,
                                                    size_t out_cap) {
    return fixture_font_build_features(family, extra_lo, extra_hi, 0u, out, out_cap);
}

static inline size_t fixture_font_build(const char *family, uint8_t *out, size_t out_cap) {
    return fixture_font_build_extra_range(family, 0u, 0u, out, out_cap);
}

#endif /* WUI_TK_TESTS_FONT_FIXTURE_FONT_H */
