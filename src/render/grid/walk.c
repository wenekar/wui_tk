/* Row walk over resolved grid cells: shaping segments, blank runs, and the
 * batched cell, run, text, and span emissions, adapted from the terminal walk. */

#define _GNU_SOURCE
#include "render/internal/grid_walk.h"

#ifdef WUI_TK_ENABLE_CELL_GRID

#include "base/spi/compiler.h"

#include "wui_tk/unicode.h"

#include <limits.h>
#include <stddef.h>
#include <string.h>

bool wui_tk_grid_walk_reserve(int32_t cols) {
    if (cols < 1) {
        return true;
    }
    if (!wui_tk_grid_thread_row_reserve(cols)) {
        return false;
    }
    if (cols < 2) {
        return true;
    }
    return wui_tk_grid_thread_scratch_reserve(cols) &&
           wui_tk_glyph_cache_reserve_segment(cols);
}

/* The glyph half of a resolved cell: everything except the colors. */
struct look {
    uint64_t id;
    uint32_t text;
    uint16_t style;
    uint16_t flags;
};

struct walk {
    wui_tk_font_instance *fi;
    wui_tk_font_session *fonts;
    const wui_tk_grid_cell *cells;
    wui_tk_grid_cell_fn cell;
    wui_tk_grid_run_fn run;
    wui_tk_grid_text_fn text;
    wui_tk_grid_span_fn span;
    void *ctx;
    int cols, c0, c1;
    /* The shaped segment [base, seg_end); columns before next are emitted. */
    int base, next, seg_end;
    uint32_t l0_fg;
    uint32_t l0_bg;
    /* Intern epoch captured before read_row. Verified lazily on the first
     * grapheme handle so handles from a reset table stay out of the caches
     * while session epoch 0 remains cacheable. */
    uint32_t epoch;
    bool epoch_checked;
    bool epoch_valid;
    bool l0_only;
    bool peek;
};

static inline struct look blank_look(uint16_t flags) {
    return (struct look){
        .id = WUI_TK_GLYPH_ID_BLANK,
        .text = ' ',
        .flags = (uint16_t)(flags | WUI_TK_CELL_BLANK),
    };
}

/*
 * A shapeable cell can join a segment: text above ' ', no cluster handle, one
 * column, and no cell-aligned symbol. The font draws those symbols itself. A
 * cell marked blank keeps its underlying text, so it still supplies shaping
 * context.
 */
static inline bool shapeable(const wui_tk_grid_cell *c) {
    return c->text > ' ' && c->text < WUI_TK_GRAPHEME_HANDLE_BASE &&
           !(c->flags & (WUI_TK_CELL_WIDE | WUI_TK_CELL_WIDE_TAIL)) &&
           (c->text < 0x2500u || !wui_tk_is_cell_aligned_symbol(c->text));
}

static inline bool same_segment(const wui_tk_grid_cell *a, const wui_tk_grid_cell *b) {
    return !((a->style ^ b->style) & WUI_TK_FONT_STYLE_VARIANT_MASK);
}

static inline bool l0_match(const struct walk *w, uint32_t fg, uint32_t bg) {
    return !w->l0_only || (fg == w->l0_fg && bg == w->l0_bg);
}

static inline void read_slice(const wui_tk_grid_view *grid, wui_tk_font_session *fonts,
                              int32_t row, int32_t a, int32_t b, wui_tk_grid_cell *cells) {
    /* wui_tk_grid_ops.read_row guarantees every cell in [a, b) is written. */
    grid->ops->read_row(grid->source, fonts, row, a, b, cells + a);
}

/* Expands leftward from c0 in doubling chunks to find the first column of the
 * shaping segment containing c0, including a leading SHAPE_BREAK cell. */
static int find_segment_start(const wui_tk_grid_view *grid, wui_tk_font_session *fonts,
                              int32_t row, int c0, wui_tk_grid_cell *cells) {
    const wui_tk_grid_cell *first = &cells[c0];
    int lo = c0;
    int chunk = 16;
    while (lo > 0) {
        int next_lo = lo > chunk ? lo - chunk : 0;
        read_slice(grid, fonts, row, next_lo, lo, cells);
        for (int k = lo - 1; k >= next_lo; k--) {
            if (!shapeable(&cells[k]) || !same_segment(&cells[k], first)) {
                return k + 1;
            }
            if (cells[k].flags & WUI_TK_CELL_SHAPE_BREAK) {
                return k;
            }
        }
        lo = next_lo;
        if (chunk < lo && chunk <= INT32_MAX / 2) {
            chunk *= 2;
        }
    }
    return 0;
}

/* Expands rightward from c1 in doubling chunks until the shaping segment
 * containing c1 - 1 terminates, returning the exclusive end column. */
static int find_segment_limit(const wui_tk_grid_view *grid, wui_tk_font_session *fonts,
                              int32_t row, int32_t cols, int c1, wui_tk_grid_cell *cells) {
    const wui_tk_grid_cell *last = &cells[c1 - 1];
    int hi = c1;
    int chunk = 16;
    while (hi < cols) {
        int next_hi = cols - hi > chunk ? hi + chunk : cols;
        read_slice(grid, fonts, row, hi, next_hi, cells);
        for (int k = hi; k < next_hi; k++) {
            if (!shapeable(&cells[k]) || (cells[k].flags & WUI_TK_CELL_SHAPE_BREAK) ||
                !same_segment(&cells[k], last)) {
                return k;
            }
        }
        hi = next_hi;
        if (chunk < cols - hi && chunk <= INT32_MAX / 2) {
            chunk *= 2;
        }
    }
    return cols;
}

static int segment_end(const wui_tk_grid_cell *cells, int c, int cols) {
    const wui_tk_grid_cell *first = &cells[c];
    if (!shapeable(first)) {
        return c + 1;
    }
    int end = c + 1;
    while (end < cols && shapeable(&cells[end]) &&
           !(cells[end].flags & WUI_TK_CELL_SHAPE_BREAK) &&
           same_segment(&cells[end], first)) {
        end++;
    }
    return end;
}

/* The look of a resolved cell: id, text, and style for the glyph cache. */
static inline struct look cell_look(struct walk *w, const wui_tk_grid_cell *c) {
    if (c->flags & WUI_TK_CELL_BLANK) {
        return blank_look(c->flags);
    }
    /* A grapheme handle keeps the intern epoch in its id so a table reset
     * cannot reuse a cached tile of a retired handle. When the epoch changed
     * during the read, handles in this row stay out of the caches. */
    uint64_t id;
    if (WUI_TK_EXPECT(c->text > 0x10FFFFu, 0)) {
        if (!w->epoch_checked) {
            w->epoch_valid = (wui_tk_glyph_intern_epoch(w->fonts) == w->epoch);
            w->epoch_checked = true;
        }
        id = w->epoch_valid
            ? wui_tk_grid_glyph_id_unshaped(c->text, c->style, w->epoch)
            : 0u;
    } else {
        id = wui_tk_grid_glyph_id_unshaped(c->text, c->style, 0u);
    }
    return (struct look){
        .id = id,
        .text = c->text,
        .style = c->style,
        .flags = c->flags,
    };
}

static void emit(const struct walk *w, int col, const wui_tk_grid_cell *rc,
                 const struct look *l, const wui_tk_glyph *g) {
    const wui_tk_grid_glyph_ref ref = {
        .g = g,
        .id = l->id,
        .font_ = w->fi,
        .text_ = rc->text,
        .style_ = rc->style,
        .blank_ = (rc->flags & WUI_TK_CELL_BLANK) != 0,
    };
    w->cell(w->ctx, col, rc, &ref);
}

/* One cell outside a shaped span. The glyph fetch comes right before cell. */
static void walk_cell(struct walk *w, int col) {
    const wui_tk_grid_cell *c = &w->cells[col];
    const wui_tk_grid_cell *rc = c;
    wui_tk_grid_cell tail;
    struct look l;
    if (WUI_TK_EXPECT((c->flags & WUI_TK_CELL_WIDE_TAIL) != 0, 0) && col > 0 &&
        (w->cells[col - 1].flags & WUI_TK_CELL_WIDE)) {
        /* The tail renders the head's glyph half, so its look comes from the
         * head cell while the colors and cursor/underline-color flags stay the
         * tail's own. */
        tail = *c;
        l = cell_look(w, &w->cells[col - 1]);
        l.flags = (uint16_t)((l.flags & ~WUI_TK_CELL_WIDE) | WUI_TK_CELL_WIDE_TAIL);
        tail.text = l.text;
        tail.style = l.style;
        tail.flags = (uint16_t)((l.flags & ~(WUI_TK_CELL_CURSOR_MASK | WUI_TK_CELL_UL_COLOR)) |
                                (tail.flags & (WUI_TK_CELL_CURSOR_MASK | WUI_TK_CELL_UL_COLOR)));
        rc = &tail;
    } else {
        l = cell_look(w, c);
    }
    const wui_tk_glyph *g = NULL;
    if (!w->peek && !(l.flags & WUI_TK_CELL_BLANK)) {
        g = wui_tk_glyph_cache_fetch(w->fi, l.text, l.style);
    }
    emit(w, col, rc, &l, g);
}

/*
 * A cell that a text run can hold: printable ASCII, one column, and no cell
 * flag other than SHAPE_BREAK or style bit beyond the variant.
 */
static inline bool text_cell(const wui_tk_grid_cell *c) {
    return c->text - 0x21u < 0x5Eu &&
           (c->flags & ~(uint16_t)WUI_TK_CELL_SHAPE_BREAK) == 0u &&
           (c->style & ~(uint16_t)WUI_TK_FONT_STYLE_VARIANT_MASK) == 0u;
}

static inline bool same_text_run(const wui_tk_grid_cell *a, const wui_tk_grid_cell *b) {
    return text_cell(a) && a->fg == b->fg && a->bg == b->bg &&
           !((a->style ^ b->style) & WUI_TK_FONT_STYLE_VARIANT_MASK);
}

static bool emit_text_run(struct walk *w, int col, int end, uint32_t fg, uint32_t bg,
                          uint16_t style, const uint32_t *text, int stride) {
    const int base = col;
    while (col < end) {
        int done = w->text(w->ctx, col, end, fg, bg, style,
                           text + (ptrdiff_t)(col - base) * (ptrdiff_t)stride, stride);
        if (done < 0) {
            for (; col < end; col++) {
                walk_cell(w, col);
            }
            return false;
        }
        if (done < col) {
            done = col;
        }
        if (done >= end) {
            return true;
        }
        walk_cell(w, done);
        col = done + 1;
    }
    return true;
}

/* Dense chunk size for walk_text() so text callbacks never step across
 * wui_tk_grid_cell subobjects via out-of-bounds member pointers. */
#define TEXT_RUN_MAX 64

/*
 * Sends the cells [from, to) of the row. Runs of text cells go to the text
 * function. A column that it does not draw goes to the cell function, and the
 * run goes on after it unless the callback returns a negative abort value.
 */
static void walk_text(struct walk *w, int from, int to) {
    const wui_tk_grid_cell *cells = w->cells;
    uint32_t buf[TEXT_RUN_MAX];
    for (int col = from; col < to;) {
        const wui_tk_grid_cell *c = &cells[col];
        if (!text_cell(c) || !l0_match(w, c->fg, c->bg)) {
            walk_cell(w, col);
            col++;
            continue;
        }
        int end = col + 1;
        while (end < to && same_text_run(&cells[end], c)) {
            end++;
        }
        uint32_t fg = c->fg;
        uint32_t bg = c->bg;
        uint16_t style = c->style;
        for (int pos = col; pos < end;) {
            int chunk_end = end - pos > TEXT_RUN_MAX ? pos + TEXT_RUN_MAX : end;
            for (int k = pos; k < chunk_end; k++) {
                buf[k - pos] = cells[k].text;
            }
            if (!emit_text_run(w, pos, chunk_end, fg, bg, style, buf, 1)) {
                for (int k = chunk_end; k < end; k++) {
                    walk_cell(w, k);
                }
                break;
            }
            pos = chunk_end;
        }
        col = end;
    }
}

static void walk_cells(struct walk *w, int from, int to) {
    if (from < w->c0) {
        from = w->c0;
    }
    if (to > w->c1) {
        to = w->c1;
    }
    if (from >= to) {
        return;
    }
    if (w->text) {
        walk_text(w, from, to);
        return;
    }
    for (int col = from; col < to; col++) {
        walk_cell(w, col);
    }
}

/* One cell of a shaped span, at column col. The span starts at first. */
static void walk_span_cell(const struct walk *w, const wui_tk_glyph_span *span,
                           int first, int col) {
    const wui_tk_grid_cell *c = &w->cells[col];
    bool blank = (c->flags & WUI_TK_CELL_BLANK) != 0;
    struct look l;
    if (blank) {
        l = blank_look(c->flags);
    } else {
        l = (struct look){
            .id = wui_tk_grid_glyph_id_shaped(span->id, col - first),
            .text = c->text,
            .style = c->style,
            .flags = c->flags,
        };
    }
    emit(w, col, c, &l, blank ? NULL : &span->cells[col - first]);
}

/* A run of shaped cells holds at most this many columns. */
#define SPAN_RUN_MAX 64

/*
 * Sends the shaped cells [from, end) of one span. Runs of cells with no blank
 * or pixel flags and uniform colors go to the span function, at most
 * SPAN_RUN_MAX at a time. A column that the span function does not draw goes to
 * the cell function.
 */
static void walk_span_runs(struct walk *w, const wui_tk_glyph_span *span,
                           int first, int from, int end) {
    const wui_tk_grid_cell *cells = w->cells;
    uint64_t ids[SPAN_RUN_MAX];
    for (int col = from; col < end;) {
        const wui_tk_grid_cell *c = &cells[col];
        if ((c->flags & (WUI_TK_CELL_BLANK | WUI_TK_CELL_PIXEL_MASK)) != 0 ||
            !l0_match(w, c->fg, c->bg)) {
            walk_span_cell(w, span, first, col);
            col++;
            continue;
        }
        int stop = end - col > SPAN_RUN_MAX ? col + SPAN_RUN_MAX : end;
        int e = col + 1;
        while (e < stop && (cells[e].flags & (WUI_TK_CELL_BLANK | WUI_TK_CELL_PIXEL_MASK)) == 0 &&
               cells[e].fg == c->fg && cells[e].bg == c->bg) {
            e++;
        }
        for (int k = col; k < e; k++) {
            ids[k - col] = wui_tk_grid_glyph_id_shaped(span->id, k - first);
        }
        const int base = col;
        uint32_t fg = c->fg;
        uint32_t bg = c->bg;
        while (col < e) {
            int done = w->span(w->ctx, col, e, fg, bg, ids + (col - base));
            if (done < 0) {
                for (; col < e; col++) {
                    walk_span_cell(w, span, first, col);
                }
                break;
            }
            if (done < col) {
                done = col;
            }
            if (done >= e) {
                break;
            }
            walk_span_cell(w, span, first, done);
            col = done + 1;
        }
        col = e;
    }
}

/*
 * The emit callback of glyph_cache_shape_segment(). It walks the unshaped
 * cells before the span, then the span cells, inside the callback. So each
 * span glyph is used before the callback returns.
 */
static void walk_span(struct walk *w, const wui_tk_glyph_span *span) {
    int first = w->base + span->start;
    int from = first > w->next ? first : w->next;
    int end = first + span->count;
    if (end > w->seg_end) {
        end = w->seg_end;
    }
    if (from >= end) {
        return;
    }
    walk_cells(w, w->next, from);
    w->next = end;
    if (from < w->c0) {
        from = w->c0;
    }
    if (end > w->c1) {
        end = w->c1;
    }
    if (from >= end) {
        return;
    }
    if (w->span) {
        walk_span_runs(w, span, first, from, end);
        return;
    }
    for (int col = from; col < end; col++) {
        walk_span_cell(w, span, first, col);
    }
}

static void walk_span_emit(void *ctx, const wui_tk_glyph_span *span) {
    walk_span((struct walk *)ctx, span);
}

/*
 * A cell that draws only its background: a BLANK cell with no pixel effect and
 * no underlying shaping text. Returns false for any other cell.
 */
static inline bool blank_only(const wui_tk_grid_cell *c, uint32_t *bg) {
    if (!((c->flags & (WUI_TK_CELL_BLANK | WUI_TK_CELL_PIXEL_MASK)) == WUI_TK_CELL_BLANK) ||
        c->text > ' ') {
        return false;
    }
    *bg = c->bg;
    return true;
}

/*
 * The end of the blank run that starts at c with bg bg, at most end. A cell
 * with the same blank-only look and background continues the run.
 */
static inline int blank_run_end(const wui_tk_grid_cell *cells, int c, int end, uint32_t bg) {
    int e = c + 1;
    for (; e < end; e++) {
        uint32_t b;
        if (!blank_only(&cells[e], &b) || b != bg) {
            break;
        }
    }
    return e;
}

/* Sends the blank run [a, b) of bg bg to the run function. */
static void walk_run(struct walk *w, int a, int b, uint32_t bg) {
    if (a < w->c0) {
        a = w->c0;
    }
    if (b > w->c1) {
        b = w->c1;
    }
    if (a < b) {
        w->run(w->ctx, a, b, bg);
    }
}

static void walk_row(struct walk *w, int seg0, uint32_t *cps) {
    const wui_tk_grid_cell *cells = w->cells;
    for (int c = seg0; c < w->c1;) {
        const wui_tk_grid_cell *first = &cells[c];
        uint32_t bg;
        if (w->run && blank_only(first, &bg)) {
            int end = blank_run_end(cells, c, w->c1, bg);
            walk_run(w, c, end, bg);
            c = end;
            continue;
        }
        if (!shapeable(first)) {
            if (c >= w->c0) {
                walk_cell(w, c);
            }
            c++;
            continue;
        }
        if (cps) {
            uint32_t fg0 = first->fg;
            uint32_t bg0 = first->bg;
            bool all_text = text_cell(first);
            cps[0] = first->text;
            int end = c + 1;
            while (end < w->cols) {
                const wui_tk_grid_cell *cell = &cells[end];
                if (!shapeable(cell) || (cell->flags & WUI_TK_CELL_SHAPE_BREAK) ||
                    !same_segment(cell, first)) {
                    break;
                }
                cps[end - c] = cell->text;
                if (all_text) {
                    all_text = text_cell(cell) && cell->fg == fg0 && cell->bg == bg0;
                }
                end++;
            }
            if (end - c > 1) {
                w->base = w->next = c;
                w->seg_end = end;
                wui_tk_glyph_cache_shape_segment_notiles(
                    w->fi, cps, end - c,
                    (uint16_t)(first->style & WUI_TK_FONT_STYLE_VARIANT_MASK),
                    walk_span_emit, w);
                if (w->next == c) {
                    int from = c < w->c0 ? w->c0 : c;
                    int to = end > w->c1 ? w->c1 : end;
                    if (from < to) {
                        if (all_text) {
                            if (w->text && l0_match(w, fg0, bg0)) {
                                /* Feed the dense code-point buffer with stride 1
                                 * to avoid a 20-byte strided rescan of cells[]. */
                                emit_text_run(w, from, to, fg0, bg0, first->style,
                                              cps + (from - c), 1);
                            } else {
                                for (int col = from; col < to; col++) {
                                    walk_cell(w, col);
                                }
                            }
                        } else {
                            walk_cells(w, from, to);
                        }
                    }
                } else {
                    walk_cells(w, w->next, end);
                }
            } else {
                int from = c < w->c0 ? w->c0 : c;
                int to = end > w->c1 ? w->c1 : end;
                if (from < to) {
                    if (all_text && w->text && l0_match(w, fg0, bg0)) {
                        emit_text_run(w, from, to, fg0, bg0, first->style, cps, 1);
                    } else {
                        walk_cell(w, from);
                    }
                }
            }
            c = end;
            continue;
        }
        int end = segment_end(cells, c, w->cols);
        walk_cells(w, c, end);
        c = end;
    }
}

bool wui_tk_grid_walk_row_cols(wui_tk_font_instance *font, const wui_tk_grid_view *grid,
                               int32_t row, int32_t cols, int32_t c0, int32_t c1,
                               uint32_t flags, const wui_tk_grid_walk_sink *sink) {
    if (!font || !grid || !grid->ops || !grid->ops->read_row || !sink || !sink->cell ||
        row < 0 || row >= grid->cells.y || cols <= 0) {
        return true;
    }
    if (c0 < 0) {
        c0 = 0;
    }
    if (c1 > cols) {
        c1 = cols;
    }
    if (c0 >= c1) {
        return true;
    }
    wui_tk_grid_cell *cells = wui_tk_grid_thread_row_cells(cols);
    if (!cells) {
        return false;
    }
    const bool no_shape = (flags & WUI_TK_GRID_WALK_NO_SHAPE) != 0;
    wui_tk_font_session *fonts = wui_tk_font_instance_session(font);
    uint32_t before = wui_tk_glyph_intern_epoch(fonts);
    int lo = c0;
    int hi = c1;
    read_slice(grid, fonts, row, lo, hi, cells);
    int seg0 = c0;
    if (lo > 0) {
        if (cells[c0].flags & WUI_TK_CELL_WIDE_TAIL) {
            read_slice(grid, fonts, row, c0 - 1, c0, cells);
        } else if (!no_shape && shapeable(&cells[c0]) &&
                   !(cells[c0].flags & WUI_TK_CELL_SHAPE_BREAK)) {
            seg0 = find_segment_start(grid, fonts, row, c0, cells);
        }
    }
    if (!no_shape && hi < cols && shapeable(&cells[c1 - 1])) {
        hi = find_segment_limit(grid, fonts, row, cols, c1, cells);
    }
    uint32_t *cps = (hi - seg0 > 1 && !no_shape)
        ? wui_tk_grid_thread_scratch(hi - seg0)
        : NULL;
    struct walk w = {
        .fi = font,
        .fonts = fonts,
        .cells = cells,
        .cell = sink->cell,
        .run = sink->run,
        .text = sink->text,
        .span = sink->span,
        .ctx = sink->ctx,
        .cols = hi,
        .c0 = c0,
        .c1 = c1,
        .l0_fg = sink->l0_fg,
        .l0_bg = sink->l0_bg,
        .epoch = before,
        .l0_only = sink->l0_only,
        .peek = (flags & WUI_TK_GRID_WALK_PEEK) != 0,
    };
    walk_row(&w, seg0, cps);
    return true;
}

bool wui_tk_grid_walk_row(wui_tk_font_instance *font, const wui_tk_grid_view *grid,
                          int32_t row, int32_t c0, int32_t c1, uint32_t flags,
                          const wui_tk_grid_walk_sink *sink) {
    if (!font || !grid || !grid->ops || !grid->ops->read_row || !sink || !sink->cell ||
        row < 0 || row >= grid->cells.y) {
        return true;
    }
    wui_tk_grid_line_size line = grid->ops->line_size
        ? grid->ops->line_size(grid->source, row)
        : WUI_TK_LINE_SINGLE;
    int32_t total = grid->cells.x;
    int32_t cols = (line != WUI_TK_LINE_SINGLE)
        ? (total / 2 > 0 ? total / 2 : (total > 0 ? 1 : 0))
        : total;
    return wui_tk_grid_walk_row_cols(font, grid, row, cols, c0, c1, flags, sink);
}

#endif /* WUI_TK_ENABLE_CELL_GRID */
