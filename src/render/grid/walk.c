/* Row walk over resolved grid cells: shaping segments, blank runs, and the
 * batched cell, run, text, and span emissions, adapted from the terminal walk. */

#define _GNU_SOURCE
#include "render/internal/grid_walk.h"

#ifdef WUI_TK_ENABLE_CELL_GRID

#include "wui_tk/unicode.h"

#include <string.h>

/* The walk takes scratch only for a segment of two or more columns, so a
 * narrower row needs no reservation. */
bool wui_tk_grid_walk_reserve(int32_t cols) {
    if (cols < 2) {
        return true;
    }
    return wui_tk_grid_thread_row_reserve(cols) &&
           wui_tk_grid_thread_scratch_reserve(cols) &&
           wui_tk_glyph_cache_reserve_segment(cols);
}

WUI_TK_STATIC_ASSERT((unsigned)WUI_TK_CELL_STYLE_BOLD == (unsigned)WUI_TK_FONT_STYLE_BOLD &&
                     (unsigned)WUI_TK_CELL_STYLE_ITALIC == (unsigned)WUI_TK_FONT_STYLE_ITALIC &&
                     (unsigned)WUI_TK_CELL_STYLE_EMOJI == (unsigned)WUI_TK_FONT_STYLE_EMOJI &&
                     (unsigned)WUI_TK_CELL_STYLE_TEXT == (unsigned)WUI_TK_FONT_STYLE_TEXT &&
                     (unsigned)WUI_TK_CELL_STYLE_WIDE == (unsigned)WUI_TK_FONT_STYLE_WIDE,
                     "cell style flags must match the font style bit layout");

/* The glyph half of a resolved cell: everything except the colors. */
struct look {
    uint64_t id;
    uint32_t text;
    uint16_t style;
    uint16_t flags;
};

struct walk {
    wui_tk_font_instance *fi;
    const wui_tk_grid_cell *cells;
    wui_tk_grid_cell_fn cell;
    wui_tk_grid_run_fn run;
    wui_tk_grid_text_fn text;
    wui_tk_grid_span_fn span;
    void *ctx;
    int cols, c0, c1;
    /* The shaped segment [base, seg_end); columns before next are done. */
    int base, next, seg_end;
    /* Intern epoch captured around read_row. A reset during the read leaves the
     * row's handles unverifiable, so 0 keeps their glyphs out of the caches. */
    uint32_t epoch;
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

/*
 * The start of the segment that holds column c. A cell that is not shapeable is
 * a segment of its own. Each column is in exactly one segment, so the segment
 * of a column does not depend on where the walk starts.
 */
static int segment_start(const wui_tk_grid_cell *cells, int c) {
    const wui_tk_grid_cell *first = &cells[c];
    if (!shapeable(first) || (first->flags & WUI_TK_CELL_SHAPE_BREAK)) {
        return c;
    }
    while (c > 0 && shapeable(&cells[c - 1]) &&
           !(cells[c - 1].flags & WUI_TK_CELL_SHAPE_BREAK) &&
           same_segment(&cells[c - 1], first)) {
        c--;
    }
    return c;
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
static inline struct look cell_look(uint32_t epoch, const wui_tk_grid_cell *c) {
    if (c->flags & WUI_TK_CELL_BLANK) {
        return blank_look(c->flags);
    }
    /* A grapheme handle keeps the intern epoch in its id, so a table reset
     * cannot reuse a cached tile of a retired handle. When the epoch changed
     * during the read, the row's handles are unverifiable and stay out of the
     * caches entirely. */
    uint64_t id = wui_tk_grid_glyph_id_unshaped(c->text, c->style, epoch);
    if (c->text > 0x10FFFFu && !epoch) {
        id = 0u;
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
    wui_tk_grid_cell rc = *c;
    struct look l;
    if ((c->flags & WUI_TK_CELL_WIDE_TAIL) && col > 0 &&
        (w->cells[col - 1].flags & WUI_TK_CELL_WIDE)) {
        /* The tail renders the head's glyph half, so its look comes from the
         * head cell of the full row while the colors and the underline color
         * stay the tail's own. */
        l = cell_look(w->epoch, &w->cells[col - 1]);
        l.flags = (uint16_t)((l.flags & ~WUI_TK_CELL_WIDE) | WUI_TK_CELL_WIDE_TAIL);
        rc.text = l.text;
        rc.style = l.style;
        rc.flags = (uint16_t)((l.flags & ~(WUI_TK_CELL_CURSOR_MASK | WUI_TK_CELL_UL_COLOR)) |
                              (rc.flags & (WUI_TK_CELL_CURSOR_MASK | WUI_TK_CELL_UL_COLOR)));
    } else {
        l = cell_look(w->epoch, c);
    }
    const wui_tk_glyph *g = NULL;
    if (!w->peek && !(l.flags & WUI_TK_CELL_BLANK)) {
        g = wui_tk_glyph_cache_fetch(w->fi, l.text, l.style);
    }
    emit(w, col, &rc, &l, g);
}

/*
 * A cell that a text run can hold: printable ASCII, one column, and no cell
 * flag or style bit beyond the variant.
 */
static inline bool text_cell(const wui_tk_grid_cell *c) {
    return c->text - 0x21u < 0x5Eu && c->flags == 0u &&
           (c->style & ~(uint16_t)WUI_TK_FONT_STYLE_VARIANT_MASK) == 0u;
}

static inline bool same_text_run(const wui_tk_grid_cell *a, const wui_tk_grid_cell *b) {
    return text_cell(a) && a->fg == b->fg && a->bg == b->bg &&
           !((a->style ^ b->style) & WUI_TK_FONT_STYLE_VARIANT_MASK);
}

/*
 * Sends the cells [from, to) of the row. Runs of text cells go to the text
 * function. A column that it does not draw goes to the cell function, and the
 * run goes on after it.
 */
static void walk_text(struct walk *w, int from, int to) {
    const wui_tk_grid_cell *cells = w->cells;
    const int stride = (int)(sizeof(*cells) / sizeof(cells->text));
    for (int col = from; col < to;) {
        const wui_tk_grid_cell *c = &cells[col];
        if (!text_cell(c)) {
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
        while (col < end) {
            int done = w->text(w->ctx, col, end, fg, bg, style, &cells[col].text, stride);
            if (done < col) {
                done = col;
            }
            if (done >= end) {
                break;
            }
            walk_cell(w, done);
            col = done + 1;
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
    wui_tk_grid_cell rc = *c;
    bool blank = (rc.flags & WUI_TK_CELL_BLANK) != 0;
    struct look l;
    if (blank) {
        l = blank_look(rc.flags);
    } else {
        l = (struct look){
            .id = wui_tk_grid_glyph_id_shaped(span->id, col - first),
            .text = c->text,
            .style = c->style,
            .flags = rc.flags,
        };
    }
    emit(w, col, &rc, &l, blank ? NULL : &span->cells[col - first]);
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
        if ((c->flags & (WUI_TK_CELL_BLANK | WUI_TK_CELL_PIXEL_MASK)) != 0) {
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

static void walk_row(struct walk *w) {
    for (int c = segment_start(w->cells, w->c0); c < w->c1;) {
        uint32_t bg;
        if (w->run && blank_only(&w->cells[c], &bg)) {
            int end = blank_run_end(w->cells, c, w->c1, bg);
            walk_run(w, c, end, bg);
            c = end;
            continue;
        }
        int end = segment_end(w->cells, c, w->cols);
        uint32_t *cps = end - c > 1 ? wui_tk_grid_thread_scratch(end - c) : NULL;
        if (cps) {
            for (int i = c; i < end; i++) {
                cps[i - c] = w->cells[i].text;
            }
            w->base = w->next = c;
            w->seg_end = end;
            wui_tk_glyph_cache_shape_segment(
                w->fi, cps, end - c,
                (uint16_t)(w->cells[c].style & WUI_TK_FONT_STYLE_VARIANT_MASK),
                walk_span_emit, w);
            walk_cells(w, w->next, end);
        } else {
            walk_cells(w, c, end);
        }
        c = end;
    }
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
    int cols = (line != WUI_TK_LINE_SINGLE)
        ? (total / 2 > 0 ? total / 2 : (total > 0 ? 1 : 0))
        : total;
    if (cols <= 0) {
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
    /* A conforming adapter fills the whole range; zeroed cells keep a short row
     * harmless. */
    memset(cells, 0, (size_t)cols * sizeof(*cells));
    uint32_t before = wui_tk_glyph_intern_epoch();
    grid->ops->read_row(grid->source, row, 0, cols, cells);
    uint32_t after = wui_tk_glyph_intern_epoch();
    struct walk w = {
        .fi = font,
        .cells = cells,
        .cell = sink->cell,
        .run = sink->run,
        .text = sink->text,
        .span = sink->span,
        .ctx = sink->ctx,
        .cols = cols,
        .c0 = c0,
        .c1 = c1,
        .epoch = before == after ? after : 0u,
        .peek = (flags & WUI_TK_GRID_WALK_PEEK) != 0,
    };
    walk_row(&w);
    return true;
}

#endif /* WUI_TK_ENABLE_CELL_GRID */
