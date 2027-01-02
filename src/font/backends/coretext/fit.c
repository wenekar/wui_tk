/* Pixel fitting of Core Text outlines. macOS draws strokes where the outline has them, so at a
 * device pixel ratio of 1 the strokes of small text cover parts of two pixel rows or columns and
 * look gray. The fit finds the edges of the strokes, moves them to whole pixels, and moves the
 * points between them in proportion. Slight hinting fits only the rows, which keeps the width and the
 * spacing of letters. */

#include "font/internal/ct_fit.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>

enum { EDGE_MAX = 64 };

/* A part of the outline that runs along a pixel row or column. */
typedef struct ct_edge {
    double at, from, to; /* Its position, and its extent along the row or column. */
    double length;       /* Of all segments at this position. */
    double fitted;       /* The new position, if fixed is set. */
    int side;            /* 1 if the ink lies below or to the left, otherwise -1. */
    int mate;            /* The opposite edge of the same stroke, or -1. */
    bool flat;           /* Contains a straight segment, not only the extremum of a curve. */
    bool stem;           /* Belongs to a long stroke. */
    bool fixed;
} ct_edge;

typedef struct ct_edges {
    ct_edge items[EDGE_MAX];
    int count;
} ct_edges;

typedef struct ct_outline {
    CGPoint start, previous;
    double area; /* Twice the signed area of the control polygon. */
    ct_edges rows, columns;
} ct_outline;

/* Adds a segment that runs along the first coordinate and drifts by less than 6%. */
static void add_edge(ct_edges *edges, CGPoint from, CGPoint to, double at, int side, bool flat) {
    double length = fabs(to.x - from.x);
    if (length < 0.2 || fabs(to.y - from.y) > length * 0.06) return;
    int i = 0;
    while (i < edges->count && (edges->items[i].side != side || fabs(edges->items[i].at - at) >= 0.05)) i++;
    if (i == EDGE_MAX) return;
    ct_edge *e = &edges->items[i];
    if (i == edges->count) {
        edges->count++;
        *e = (ct_edge){ .at = at, .from = from.x, .to = from.x, .side = side, .mate = -1 };
    }
    e->length += length;
    e->from = fmin(e->from, fmin(from.x, to.x));
    e->to = fmax(e->to, fmax(from.x, to.x));
    e->flat |= flat;
}

/* An outline that runs clockwise around ink goes right along the top of a stroke and down along
 * its right side. on is the point of the segment that lies on the outline. */
static void add_segment(ct_outline *o, CGPoint from, CGPoint to, CGPoint on, bool flat) {
    o->area += from.x * to.y - to.x * from.y;
    add_edge(&o->rows, from, to, on.y, to.x > from.x ? 1 : -1, flat);
    add_edge(&o->columns, CGPointMake(from.y, from.x), CGPointMake(to.y, to.x), on.x, to.y < from.y ? 1 : -1, flat);
}

static void collect(void *context, const CGPathElement *element) {
    ct_outline *o = context;
    const CGPoint *p = element->points;
    CGPoint from = o->previous;
    switch (element->type) {
        case kCGPathElementMoveToPoint:
            o->start = o->previous = p[0];
            break;
        case kCGPathElementAddLineToPoint:
            add_segment(o, from, p[0], p[0], true);
            o->previous = p[0];
            break;
        case kCGPathElementAddQuadCurveToPoint:
            add_segment(o, from, p[0], from, false);
            add_segment(o, p[0], p[1], p[1], false);
            o->previous = p[1];
            break;
        case kCGPathElementAddCurveToPoint:
            add_segment(o, from, p[0], from, false);
            o->area += p[0].x * p[1].y - p[1].x * p[0].y;
            add_segment(o, p[1], p[2], p[2], false);
            o->previous = p[2];
            break;
        case kCGPathElementCloseSubpath:
            add_segment(o, from, o->start, from, true);
            o->previous = o->start;
            break;
    }
}

static int compare_edges(const void *a, const void *b) {
    double x = ((const ct_edge *)a)->at, y = ((const ct_edge *)b)->at;
    return (x > y) - (x < y);
}

static void sort_edges(ct_edges *edges, double area) {
    qsort(edges->items, (size_t)edges->count, sizeof(edges->items[0]), compare_edges);
    /* PostScript outlines run counterclockwise around ink. */
    for (int i = 0; i < edges->count && area > 0.0; i++) edges->items[i].side *= -1;
}

/* Joins the two edges of each stroke thinner than limit, the thinnest first. Skips edges shorter
 * than length. */
static void pair_edges(ct_edges *edges, double limit, double length, bool stem) {
    for (;;) {
        ct_edge *low = NULL, *high = NULL;
        double best = limit;
        for (int i = 0; i < edges->count; i++) {
            ct_edge *a = &edges->items[i];
            if (a->side > 0 || a->mate >= 0 || a->length < length) continue;
            for (int j = i + 1; j < edges->count; j++) {
                ct_edge *b = &edges->items[j];
                double thickness = b->at - a->at;
                if (b->side < 0 || b->mate >= 0 || b->length < length || thickness < 0.2 || thickness >= best ||
                    fmin(a->to, b->to) <= fmax(a->from, b->from)) continue;
                low = a;
                high = b;
                best = thickness;
            }
        }
        if (!low) return;
        low->mate = (int)(high - edges->items);
        high->mate = (int)(low - edges->items);
        low->stem = high->stem = stem;
    }
}

/* Returns the outline of glyph in device pixels and finds its edges. */
static CGPathRef load_outline(CTFontRef font, CGGlyph glyph, double scale, ct_outline *o) {
    CGAffineTransform to_pixels = CGAffineTransformMakeScale(scale, scale);
    CGPathRef path = CTFontCreatePathForGlyph(font, glyph, &to_pixels);
    double em = CTFontGetSize(font) * scale;
    *o = (ct_outline){0};
    if (!path) return NULL;
    CGPathApply(path, o, collect);
    sort_edges(&o->rows, o->area);
    sort_edges(&o->columns, o->area);
    pair_edges(&o->rows, em * 0.25, 0.0, false);
    /* Stems, including the sides of an o, belong together even if a shorter edge lies between. */
    pair_edges(&o->columns, em * 0.25, em * 0.15, true);
    pair_edges(&o->columns, em * 0.25, 0.0, false);
    return path;
}

/* Returns the new position of at. Points between two fixed edges keep their relative position, and
 * points outside move with the nearest edge. */
static double fit_position(const ct_edges *edges, double at) {
    const ct_edge *low = NULL, *high = NULL;
    for (int i = 0; i < edges->count; i++) {
        const ct_edge *e = &edges->items[i];
        if (e->fixed && e->at <= at) low = e;
        if (e->fixed && e->at >= at && !high) high = e;
    }
    if (!low && !high) return at;
    if (!low) return at + high->fitted - high->at;
    if (!high || high->at <= low->at) return at + low->fitted - low->at;
    return low->fitted + (at - low->at) / (high->at - low->at) * (high->fitted - low->fitted);
}

/* Returns whether a single edge is straight and long enough to be the end of a stroke. */
static bool is_end(const ct_edge *e) {
    return e->flat && e->length >= 0.6;
}

static void fix_edge(ct_edge *e, double fitted) {
    e->fitted = fitted;
    e->fixed = true;
}

/* Returns the thickness that replaces that of a stroke. Strokes similar to the stems of the font
 * follow them, so that no letter looks bolder than the others. Most text at 1x has stems of up to
 * one and a half pixels, which look sharp only at exactly one. Thicker stems change less, so that
 * regular and bold faces still differ. */
static double fit_thickness(const wui_tk_ct_metrics *m, double thickness) {
    double stem = m->stem > 0.0 ? m->stem : thickness, whole = fmax(1.0, round(stem));
    bool similar = thickness > stem * 0.65 && thickness < stem * 1.2;
    return similar && fabs(stem - whole) <= (whole < 2.0 ? 0.6 : 0.25) ? whole : thickness;
}

/* Returns whether fixed edges leave room for an edge that moves to target. Edges of the same side
 * may meet, but a shape or a gap between two edges keeps up to a pixel and about two thirds of its
 * size, which an accent needs to stay recognizable. */
static bool has_room(const ct_edges *edges, const ct_edge *e, double target) {
    for (int i = 0; i < edges->count; i++) {
        const ct_edge *f = &edges->items[i];
        if (!f->fixed || f == e) continue;
        double before = e->at - f->at, after = target - f->fitted;
        double least = f->side == e->side ? 0.0 : fmax(fmin(fabs(before), 1.0), fabs(before) * 0.65) - 1e-6;
        if (before >= 0.0 ? after < least : -after < least) return false;
    }
    return true;
}

/* Completes the strokes that have one fixed edge, and then moves every other stroke and straight
 * edge to a whole pixel. Leaves a long stroke alone if it would move by more than limit. */
static void fit_strokes(ct_edges *edges, const wui_tk_ct_metrics *m, double limit) {
    for (int i = 0; i < edges->count; i++) {
        ct_edge *e = &edges->items[i], *mate = e->mate >= 0 ? &edges->items[e->mate] : e;
        if (e->fixed && !mate->fixed) fix_edge(mate, e->fitted - e->side * fit_thickness(m, fabs(e->at - mate->at)));
    }
    for (int i = 0; i < edges->count; i++) {
        ct_edge *e = &edges->items[i], *mate = e->mate >= 0 ? &edges->items[e->mate] : e;
        if (e->fixed || (mate == e && !is_end(e))) continue;
        double thickness = mate == e ? 0.0 : fit_thickness(m, mate->at - e->at);
        double exact = (fit_position(edges, e->at) + fit_position(edges, mate->at) - thickness) * 0.5;
        double low = round(exact), high = low + thickness;
        if ((e->stem && fabs(low - exact) > limit) || !has_room(edges, e, low) || !has_room(edges, mate, high)) continue;
        fix_edge(e, low);
        fix_edge(mate, high);
    }
}

/* Moves the edges at the shared heights first, so that all letters of a line agree on them. */
static void fit_rows(ct_edges *edges, const wui_tk_ct_metrics *m, double tolerance) {
    for (int i = 0; i < edges->count; i++) {
        ct_edge *e = &edges->items[i];
        double nearest = INFINITY;
        for (size_t k = 0; k < sizeof(m->heights) / sizeof(m->heights[0]); k++) {
            double flat = m->heights[k].flat, over = m->heights[k].round, distance = fabs(e->at - flat);
            if (m->heights[k].side != e->side || distance >= nearest || e->at < fmin(flat, over) - tolerance ||
                e->at > fmax(flat, over) + tolerance) continue;
            nearest = distance;
            fix_edge(e, m->heights[k].row);
        }
    }
    fit_strokes(edges, m, 0.5);
}

/* Moves the outermost stems first, or the ends of the strokes in a glyph without stems. The ink
 * reaches from ink[0] to ink[1] and has to stay between limits[0] and limits[1]. Returns the
 * horizontal offset of the outline. */
static double fit_columns(ct_edges *edges, const wui_tk_ct_metrics *m, double phase, const double ink[2],
                          const double limits[2]) {
    ct_edge *first = NULL, *last = NULL;
    int stems = 0;
    double solid = 0.0; /* Thickness of all stems. */
    for (int i = 0; i < edges->count; i++) {
        const ct_edge *e = &edges->items[i];
        if (!e->stem || e->side > 0) continue;
        stems++;
        solid += fit_thickness(m, edges->items[e->mate].at - e->at);
    }
    ct_edge *left = NULL, *right = NULL; /* The outermost strokes, which can be shorter than a stem. */
    for (int i = 0; i < edges->count; i++) {
        ct_edge *e = &edges->items[i];
        bool stroke = e->mate >= 0 || is_end(e);
        if (e->side < 0 && !left && stroke) left = e;
        if (e->side > 0 && stroke) right = e;
        if (e->side < 0 && !first && e->stem) first = e;
        if (e->side > 0 && e->stem) last = e;
    }
    /* A single stem at one side of a letter, as in e, leaves the other side to a shorter stroke. A
     * stem in the middle, as in t, decides alone. */
    if (stems == 0 || (stems == 1 && last == right)) first = left;
    if (stems == 0 || (stems == 1 && first == left)) last = right;
    if (!first || !last || last->at <= first->at) return phase;

    double size = last->at - first->at, width = fmax(1.0, round(size));
    double least = fmax(solid + stems - 1, size - 1.0);
    if (first->stem && &edges->items[first->mate] == last) width = solid;
    /* The two spaces of an m get the same whole width. */
    if (stems == 3) width = solid + 2.0 * round((size - solid) * 0.5);
    for (int tries = 0; tries < 2 && width >= least; tries++, width -= 1.0) {
        fix_edge(first, 0.0);
        fix_edge(last, width);
        fit_strokes(edges, m, 0.3);
        double low = limits[0] - fit_position(edges, ink[0]), high = limits[1] - fit_position(edges, ink[1]);
        /* With this much room there is a column for every phase, so the glyph looks the same
         * everywhere in a line. */
        if (high - low >= 0.75) {
            double start = round((first->at + last->at - width) * 0.5 + phase);
            return fmax(ceil(low + phase), fmin(start, floor(high + phase)));
        }
        for (int i = 0; i < edges->count; i++) edges->items[i].fixed = false;
    }
    /* Without room for that, only move the first edge to a column. */
    return round(first->at + phase) - first->at;
}

/* Returns the number of pixel rows that macOS fills from the baseline to the top of glyph. It
 * rounds the heights of letters at some sizes, often up, and text should keep its size. */
static double drawn_rows(CTFontRef font, CGGlyph glyph, double scale) {
    enum { SIZE = 64, ABOVE = 48 };
    uint8_t pixels[SIZE * SIZE] = {0};
    CGContextRef ctx = CGBitmapContextCreate(pixels, SIZE, SIZE, 8, SIZE, NULL, (CGBitmapInfo)kCGImageAlphaOnly);
    if (!ctx) return 0.0;
    CGContextSetShouldSmoothFonts(ctx, false);
    CGContextScaleCTM(ctx, scale, scale);
    CGPoint origin = { 8.0 / scale, (SIZE - ABOVE) / scale };
    CTFontDrawGlyphs(font, &glyph, &origin, 1, ctx);
    CGContextRelease(ctx);
    int i = 0;
    while (i < SIZE * SIZE && pixels[i] < 128) i++;
    return ABOVE - i / SIZE;
}

void wui_tk_ct_measure(CTFontRef font, CGFloat scale, wui_tk_ct_metrics *out) {
    /* Flat and round letters that end at the same height. */
    static const struct { UniChar letters[2]; int side; } sources[] = {
        { { 'z', 'o' }, -1 }, { { 'p', 'g' }, -1 }, { { 'z', 'o' }, 1 },
        { { 'E', 'O' }, 1 }, { { 'd', 'd' }, 1 }, { { '7', '0' }, 1 },
    };
    *out = (wui_tk_ct_metrics){ .measured = true };
    for (size_t i = 0; i < sizeof(sources) / sizeof(sources[0]); i++) {
        CGGlyph glyphs[2];
        CGRect boxes[2];
        if (!CTFontGetGlyphsForCharacters(font, sources[i].letters, glyphs, 2)) continue;
        CTFontGetBoundingRectsForGlyphs(font, kCTFontOrientationHorizontal, glyphs, boxes, 2);
        bool top = sources[i].side > 0;
        double flat = scale * (top ? CGRectGetMaxY(boxes[0]) : CGRectGetMinY(boxes[0]));
        double row = top ? drawn_rows(font, glyphs[0], scale) : round(flat);
        out->heights[i].side = sources[i].side;
        out->heights[i].flat = flat;
        out->heights[i].round = scale * (top ? CGRectGetMaxY(boxes[1]) : CGRectGetMinY(boxes[1]));
        /* A larger difference means that the letter was too large or too thin to measure. */
        out->heights[i].row = fabs(row - flat) < 1.0 ? row : round(flat);
    }

    static const UniChar east_asian[] = { 0x4E00, 0x3042, 0xAC00 };
    for (size_t i = 0; i < sizeof(east_asian) / sizeof(east_asian[0]); i++) {
        CGGlyph sample;
        out->east_asian |= CTFontGetGlyphsForCharacters(font, &east_asian[i], &sample, 1);
    }

    UniChar letter = 'H';
    CGGlyph glyph;
    ct_outline o;
    if (!CTFontGetGlyphsForCharacters(font, &letter, &glyph, 1)) return;
    CGPathRelease(load_outline(font, glyph, scale, &o));
    for (int i = o.columns.count - 1; i >= 0; i--) {
        const ct_edge *e = &o.columns.items[i];
        if (e->stem && e->side < 0) out->stem = o.columns.items[e->mate].at - e->at;
    }
}

typedef struct ct_rebuild {
    const ct_outline *outline;
    CGMutablePathRef path;
    double offset;
} ct_rebuild;

static void append_fitted(void *context, const CGPathElement *element) {
    const ct_rebuild *r = context;
    static const int counts[] = { 1, 1, 2, 3, 0 }; /* Points of each element type. */
    CGPoint p[3];
    for (int i = 0; i < counts[element->type]; i++) {
        p[i].x = fit_position(&r->outline->columns, element->points[i].x) + r->offset;
        p[i].y = fit_position(&r->outline->rows, element->points[i].y);
    }
    switch (element->type) {
        case kCGPathElementMoveToPoint: CGPathMoveToPoint(r->path, NULL, p[0].x, p[0].y); break;
        case kCGPathElementAddLineToPoint: CGPathAddLineToPoint(r->path, NULL, p[0].x, p[0].y); break;
        case kCGPathElementAddQuadCurveToPoint:
            CGPathAddQuadCurveToPoint(r->path, NULL, p[0].x, p[0].y, p[1].x, p[1].y);
            break;
        case kCGPathElementAddCurveToPoint:
            CGPathAddCurveToPoint(r->path, NULL, p[0].x, p[0].y, p[1].x, p[1].y, p[2].x, p[2].y);
            break;
        case kCGPathElementCloseSubpath: CGPathCloseSubpath(r->path); break;
    }
}

/* Returns how much of the space beside a glyph has to remain. About a third of a pixel on each side
 * keeps most neighbors at least one column apart. The parts of a ligature reach past the advance. */
static double least_space(double space) {
    return space < 0.0 ? space - 0.5 : fmin(space * 0.4, 0.32);
}

CGPathRef wui_tk_ct_create_fitted_path(CTFontRef font, const wui_tk_ct_metrics *metrics, CGGlyph glyph,
                                       CGFloat scale, CGFloat phase, CGFloat width, bool columns) {
    ct_outline o;
    CGPathRef path = load_outline(font, glyph, scale, &o);
    if (!path) return NULL;
    CGRect box = CGPathGetPathBoundingBox(path);
    double em = CTFontGetSize(font) * scale;
    double advance = CTFontGetAdvancesForGlyphs(font, kCTFontOrientationHorizontal, &glyph, NULL, 1) * scale;

    /* A joining form or a box drawing character ends in a straight cut where the next glyph
     * continues its stroke. Cuts are at least 0.06 em tall in the macOS fonts, and the ends of
     * serifs at most 0.045 em. */
    bool joins = CGRectIsEmpty(box) || advance <= 0.0 || o.rows.count == EDGE_MAX || o.columns.count == EDGE_MAX;
    for (int i = 0; i < o.columns.count; i++) {
        const ct_edge *e = &o.columns.items[i];
        /* How far the edge lies outside the advance. Ligatures reach further. */
        double over = fmax(-e->at, e->at - advance);
        joins |= e->flat && e->length >= em * 0.05 && over >= em * -0.005 && over < em * 0.25;
    }
    /* Chinese characters, kana, and Hangul fill a square instead of sharing heights. Each would
     * move by a different amount, and a line of them would look uneven. */
    bool square = metrics->east_asian && advance >= em * 0.8;
    if (joins || square) {
        CGPathRelease(path);
        return NULL;
    }
    /* A glyph that fills the line has to meet the ones above and below. */
    if (CGRectGetMaxY(box) < CTFontGetAscent(font) * scale && CGRectGetMinY(box) > -CTFontGetDescent(font) * scale) {
        fit_rows(&o.rows, metrics, em * 0.012);
    }
    double end = width > 0.0 ? width : advance, ink[2] = { CGRectGetMinX(box), CGRectGetMaxX(box) };
    double limits[2] = { least_space(ink[0]), end - least_space(end - ink[1]) };
    ct_rebuild r = { .outline = &o, .path = CGPathCreateMutable(), .offset = phase };
    if (columns) r.offset = fit_columns(&o.columns, metrics, phase, ink, limits);
    if (r.path) CGPathApply(path, &r, append_fitted);
    CGPathRelease(path);
    return r.path;
}
