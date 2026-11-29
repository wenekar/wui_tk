/* Safe UTF-8 decoding, encoding, and printable ASCII span helpers for wui_tk_str. */

#ifndef WUI_TK_BASE_UNICODE_UTF8_H
#define WUI_TK_BASE_UNICODE_UTF8_H

#include "wui_tk/str.h"

#include <stddef.h>
#include <stdint.h>

#define WUI_TK_UTF8_ACCEPT 0u
#define WUI_TK_UTF8_REJECT 1u
#define WUI_TK_UTF8_MAX_BYTES 4

/* Advances a streaming DFA UTF-8 decoder by one byte. Returns WUI_TK_UTF8_ACCEPT,
 * WUI_TK_UTF8_REJECT, or an intermediate state. */
uint32_t wui_tk_utf8_decode_step(uint32_t *state, uint32_t *codep, uint32_t byte);

/* Decodes one UTF-8 code point from s. Never reads s.data when s.len == 0.
 * Returns byte count [1, 4] on valid UTF-8, or 0 on empty/truncated/invalid input. */
int wui_tk_utf8_decode_one(wui_tk_str s, uint32_t *out_cp);

/* Encodes code point cp into out[0..3] (replacing surrogates or >0x10FFFF with U+FFFD).
 * Returns bytes written in [1, 4]. */
int wui_tk_utf8_encode(uint32_t cp, char out[WUI_TK_UTF8_MAX_BYTES]);

/* Returns the leading run length in s of bytes in [0x20, hi).
 * Never reads s.data when s.len == 0. */
size_t wui_tk_utf8_printable_span(wui_tk_str s, unsigned char hi);

/* Copies valid UTF-8 sequences from src into dst (up to cap - 1 bytes) and null-terminates.
 * Never reads src.data when src.len == 0. Returns bytes written excluding the null byte. */
size_t wui_tk_utf8_sanitize(char *dst, size_t cap, wui_tk_str src);

/* Computes total terminal cell width of s using wui_tk_unicode_width().
 * Never reads s.data when s.len == 0. */
int wui_tk_utf8_cell_width(wui_tk_str s);

#endif /* WUI_TK_BASE_UNICODE_UTF8_H */
