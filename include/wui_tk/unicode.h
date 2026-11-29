/* Public UTF-8 codec, Unicode width predicates, and UAX#29 grapheme/word segmentation. */

#ifndef WUI_TK_UNICODE_H
#define WUI_TK_UNICODE_H

#include "wui_tk/str.h"
#include "wui_tk/types.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WUI_TK_UNICODE_DATA_VERSION "18.0.0"

#define WUI_TK_UTF8_ACCEPT 0u
#define WUI_TK_UTF8_REJECT 1u
#define WUI_TK_UTF8_MAX_BYTES 4

#define WUI_TK_GRAPHEME_MAX_LEN 20
#define WUI_TK_GRAPHEME_HANDLE_BASE 0x7F000000u

/* Returns true when cp encodes a multi-codepoint grapheme cluster handle. */
static inline bool wui_tk_grapheme_is_handle(uint32_t cp) {
    return cp >= WUI_TK_GRAPHEME_HANDLE_BASE;
}

/* Returns true when cp is a Unicode Regional_Indicator (U+1F1E6..U+1F1FF). */
static inline bool wui_tk_grapheme_regional_indicator(uint32_t cp) {
    return cp >= 0x1F1E6u && cp <= 0x1F1FFu;
}

/* Returns true when cp is an Emoji_Modifier skin-tone scalar (U+1F3FB..U+1F3FF). */
static inline bool wui_tk_grapheme_emoji_modifier(uint32_t cp) {
    return cp >= 0x1F3FBu && cp <= 0x1F3FFu;
}

/* Unicode 17.0.0 UAX#29 Grapheme_Cluster_Break classes. */
typedef enum wui_tk_uax29_gcb {
    WUI_TK_GCB_OTHER = 0,
    WUI_TK_GCB_CONTROL = 1,
    WUI_TK_GCB_CR = 2,
    WUI_TK_GCB_EXTEND = 3,
    WUI_TK_GCB_L = 4,
    WUI_TK_GCB_LF = 5,
    WUI_TK_GCB_LV = 6,
    WUI_TK_GCB_LVT = 7,
    WUI_TK_GCB_T = 8,
    WUI_TK_GCB_V = 9,
    WUI_TK_GCB_SPACING_MARK = 10,
    WUI_TK_GCB_PREPEND = 11,
    WUI_TK_GCB_RI = 12,
    WUI_TK_GCB_ZWJ = 13
} wui_tk_uax29_gcb;

/* Unicode 17.0.0 UAX#29 Word_Break classes. */
typedef enum wui_tk_uax29_wb {
    WUI_TK_WB_OTHER = 0,
    WUI_TK_WB_ALETTER = 1,
    WUI_TK_WB_FORMAT = 2,
    WUI_TK_WB_KATAKANA = 3,
    WUI_TK_WB_MIDLETTER = 4,
    WUI_TK_WB_MIDNUM = 5,
    WUI_TK_WB_NUMERIC = 6,
    WUI_TK_WB_EXTENDNUMLET = 7,
    WUI_TK_WB_CR = 8,
    WUI_TK_WB_EXTEND = 9,
    WUI_TK_WB_LF = 10,
    WUI_TK_WB_MIDNUMLET = 11,
    WUI_TK_WB_NEWLINE = 12,
    WUI_TK_WB_RI = 13,
    WUI_TK_WB_HEBREW_LETTER = 14,
    WUI_TK_WB_SINGLE_QUOTE = 15,
    WUI_TK_WB_DOUBLE_QUOTE = 16,
    WUI_TK_WB_ZWJ = 17,
    WUI_TK_WB_WSEGSPACE = 18,
    WUI_TK_WB_NONE = 255
} wui_tk_uax29_wb;

/* Unicode 17.0.0 UAX#29 Indic_Conjunct_Break classes (for GB9c). */
typedef enum wui_tk_uax29_incb {
    WUI_TK_INCB_NONE = 0,
    WUI_TK_INCB_CONSONANT = 1,
    WUI_TK_INCB_EXTEND = 2,
    WUI_TK_INCB_LINKER = 3
} wui_tk_uax29_incb;

/* Bitflags packed into wui_tk_uax29_prop.flags. */
typedef enum wui_tk_uax29_prop_flags {
    WUI_TK_UAX29_PROP_EXT_PICT = 1u << 0,
    WUI_TK_UAX29_PROP_IS_WORD = 1u << 1
} wui_tk_uax29_prop_flags;

/* Packed UAX#29 property record for a single Unicode scalar value. */
typedef struct wui_tk_uax29_prop {
    uint8_t gcb;
    uint8_t wb;
    uint8_t incb;
    uint8_t flags;
} wui_tk_uax29_prop;

/* Incremental state machine for UAX#29 extended grapheme cluster boundaries. */
typedef struct wui_tk_uax29_grapheme_state {
    uint8_t prev_gcb;
    uint8_t incb_state;
    uint8_t ep_state;
    bool ri_odd;
} wui_tk_uax29_grapheme_state;

/* Incremental state machine for UAX#29 word boundaries. */
typedef struct wui_tk_uax29_word_state {
    uint8_t raw_prev_wb;
    uint8_t eff_wb;
    uint8_t prev2_wb;
    bool has_prev2;
    bool ri_odd;
    bool has_word;
} wui_tk_uax29_word_state;

/* Visitor callback invoked for each grapheme cluster [start, end) in UTF-8 bytes.
 * Return true to continue iteration or false to stop early. */
typedef bool (*wui_tk_utf8_grapheme_fn)(size_t start, size_t end, void *userdata);

/* Visitor callback invoked for each UAX#29 word-break segment [start, end).
 * is_word is true for lexical word segments and false for whitespace/punctuation.
 * Return true to continue iteration or false to stop early. */
typedef bool (*wui_tk_utf8_word_fn)(size_t start, size_t end, bool is_word, void *userdata);

/* ---- UTF-8 codec & cell-width predicates (src/base/unicode/scan.c) ---- */

/* Advances a streaming DFA UTF-8 decoder by one byte. Returns WUI_TK_UTF8_ACCEPT,
 * WUI_TK_UTF8_REJECT, or an intermediate state. */
WUI_TK_EXPORT uint32_t wui_tk_utf8_decode_step(uint32_t *state, uint32_t *codep, uint32_t byte);

/* Decodes one UTF-8 code point from s. Never reads s.data when s.len == 0.
 * Returns byte count [1, 4] on valid UTF-8, or 0 on empty/truncated/invalid input. */
WUI_TK_EXPORT int wui_tk_utf8_decode_one(wui_tk_str s, uint32_t *out_cp);

/* Encodes code point cp into out[0..3] (replacing surrogates or >0x10FFFF with U+FFFD).
 * Returns bytes written in [1, 4]. */
WUI_TK_EXPORT int wui_tk_utf8_encode(uint32_t cp, char out[WUI_TK_UTF8_MAX_BYTES]);

/* Returns the leading run length in s of bytes in [0x20, hi).
 * Never reads s.data when s.len == 0. */
WUI_TK_EXPORT size_t wui_tk_utf8_printable_span(wui_tk_str s, unsigned char hi);

/* Copies valid UTF-8 sequences from src into dst (up to cap - 1 bytes) and null-terminates.
 * Never reads src.data when src.len == 0. Returns bytes written excluding the null byte. */
WUI_TK_EXPORT size_t wui_tk_utf8_sanitize(char *dst, size_t cap, wui_tk_str src);

/* Allocates and returns a null-terminated copy of src containing only valid UTF-8 sequences.
 * Caller owns the returned buffer and must release it with free(). Returns NULL on OOM. */
WUI_TK_EXPORT char *wui_tk_utf8_sanitize_dup(wui_tk_str src);

/* Computes total terminal cell width of s using wui_tk_unicode_width().
 * Never reads s.data when s.len == 0. */
WUI_TK_EXPORT int wui_tk_utf8_cell_width(wui_tk_str s);

/* Returns -1 for nonprintable, 0 for zero-width, 1 for narrow, or 2 for wide code points. */
WUI_TK_EXPORT int wui_tk_unicode_width(uint32_t cp);

/* Returns true when cp has the Unicode Extended_Pictographic property. */
WUI_TK_EXPORT bool wui_tk_unicode_extended_pictographic(uint32_t cp);

/* Returns true when cp has the Unicode Emoji_Presentation property. */
WUI_TK_EXPORT bool wui_tk_unicode_emoji_presentation(uint32_t cp);

/* Returns true when cp is a spacing combining mark. */
WUI_TK_EXPORT bool wui_tk_unicode_spacing_mark(uint32_t cp);

/* ---- UAX#29 property lookup & steppers (src/base/unicode/uax29.c) ---- */

/* Looks up Unicode 17.0.0 UAX#29 properties for code point cp in O(1) time. */
WUI_TK_EXPORT wui_tk_uax29_prop wui_tk_uax29_prop_for(uint32_t cp);

/* Initializes grapheme cluster state with the leading code point properties cur. */
WUI_TK_EXPORT void wui_tk_uax29_grapheme_reset(
    wui_tk_uax29_grapheme_state *st,
    wui_tk_uax29_prop cur);

/* Returns true if a UAX#29 grapheme cluster break occurs before cur. */
WUI_TK_EXPORT bool wui_tk_uax29_grapheme_should_break(
    const wui_tk_uax29_grapheme_state *st,
    wui_tk_uax29_prop cur);

/* Advances grapheme cluster state st after consuming cur without breaking. */
WUI_TK_EXPORT void wui_tk_uax29_grapheme_advance(
    wui_tk_uax29_grapheme_state *st,
    wui_tk_uax29_prop cur);

/* Initializes word break state with the leading code point properties cur. */
WUI_TK_EXPORT void wui_tk_uax29_word_reset(
    wui_tk_uax29_word_state *st,
    wui_tk_uax29_prop cur);

/* Returns true if a UAX#29 word break occurs before cur, reading optional lookahead
 * from rest (starting at the code point immediately following cur). Sets *out_merged_wb4
 * when WB4 absorbs Extend/Format/ZWJ into the preceding character. */
WUI_TK_EXPORT bool wui_tk_uax29_word_should_break(
    const wui_tk_uax29_word_state *st,
    wui_tk_uax29_prop cur,
    wui_tk_str rest,
    bool *out_merged_wb4);

/* Advances word break state st after consuming cur without breaking. */
WUI_TK_EXPORT void wui_tk_uax29_word_advance(
    wui_tk_uax29_word_state *st,
    wui_tk_uax29_prop cur,
    bool merged_wb4);

/* Clamps offset to [0, s.len] and steps back over UTF-8 continuation bytes.
 * Never reads s.data when s.len == 0. */
WUI_TK_EXPORT size_t wui_tk_utf8_clamp_boundary(wui_tk_str s, size_t offset);

/* Invokes fn for every extended grapheme cluster [start, end) in s. */
WUI_TK_EXPORT void wui_tk_utf8_each_grapheme(
    wui_tk_str s,
    wui_tk_utf8_grapheme_fn fn,
    void *userdata);

/* Invokes fn for every UAX#29 word-break segment [start, end) in s. */
WUI_TK_EXPORT void wui_tk_utf8_each_word(
    wui_tk_str s,
    wui_tk_utf8_word_fn fn,
    void *userdata);

/* Returns the end byte offset of the grapheme cluster containing or starting at pos. */
WUI_TK_EXPORT size_t wui_tk_utf8_next_grapheme(wui_tk_str s, size_t pos);

/* Returns the start byte offset of the grapheme cluster immediately before pos. */
WUI_TK_EXPORT size_t wui_tk_utf8_prev_grapheme(wui_tk_str s, size_t pos);

/* Returns the start byte offset of the next lexical word after pos (or s.len if none). */
WUI_TK_EXPORT size_t wui_tk_utf8_next_word(wui_tk_str s, size_t pos);

/* Returns the end byte offset of the lexical word at or following pos (or s.len if none). */
WUI_TK_EXPORT size_t wui_tk_utf8_next_word_end(wui_tk_str s, size_t pos);

/* Returns the start byte offset of the lexical word preceding pos (or 0 if none). */
WUI_TK_EXPORT size_t wui_tk_utf8_prev_word(wui_tk_str s, size_t pos);

/* Writes [*out_start, *out_end) for the grapheme cluster at pos. */
WUI_TK_EXPORT void wui_tk_utf8_grapheme_range(
    wui_tk_str s,
    size_t pos,
    size_t *out_start,
    size_t *out_end);

/* Writes [*out_start, *out_end) for the UAX#29 word segment covering pos. */
WUI_TK_EXPORT void wui_tk_utf8_word_range(
    wui_tk_str s,
    size_t pos,
    size_t *out_start,
    size_t *out_end);

/* Writes [*out_start, *out_end) for the newline-delimited line containing pos. */
WUI_TK_EXPORT void wui_tk_utf8_line_range(
    wui_tk_str s,
    size_t pos,
    size_t *out_start,
    size_t *out_end);

/* Returns the last soft line-wrap boundary (after tab/hyphen/WSegSpace) in (start, limit],
 * or start when no wrap opportunity exists in that range. */
WUI_TK_EXPORT size_t wui_tk_utf8_break_before(wui_tk_str s, size_t start, size_t limit);

/* Returns the end byte offset of the grapheme cluster at pos and optionally writes its cell width. */
WUI_TK_EXPORT size_t wui_tk_utf8_cluster_next(wui_tk_str s, size_t pos, int *out_cells);

/* Returns how many bytes from the start of s fit within cap_cells without splitting a cluster. */
WUI_TK_EXPORT size_t wui_tk_utf8_fit_cells(wui_tk_str s, int cap_cells);

/* Returns the byte offset nearest to rel_x pixels from the start of s given cell_advance. */
WUI_TK_EXPORT size_t wui_tk_utf8_offset_at_x(wui_tk_str s, int32_t rel_x, int32_t cell_advance);

/* Decodes one code point for painted text runs, replacing invalid/nonprintable bytes with U+FFFD (1 cell).
 * Returns byte count [1, 4], or 0 when s is empty. */
WUI_TK_EXPORT int wui_tk_utf8_run_next(wui_tk_str s, uint32_t *out_cp, int32_t *out_cells);

/* Computes total painted cell width of s using wui_tk_utf8_run_next() semantics. */
WUI_TK_EXPORT int32_t wui_tk_utf8_run_cells(wui_tk_str s);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_UNICODE_H */
