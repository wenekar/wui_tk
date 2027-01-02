/* Pixel fitting of Core Text outlines. macOS rounds the heights of letters at some sizes but does
 * not align their other strokes, so at a device pixel ratio of 1 the strokes of small text cover
 * parts of two pixel rows or columns and look gray. */

#include "font/internal/ct_fit.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

enum { EDGE_MAX = 64 };

/* A horizontal edge of the outline: a flat segment or the extremum of a curve. */
typedef struct ct_edge {
    double y, left, right;
    double length; /* Of all segments at this height. */
    double fitted; /* The new height, once fixed is set. */
    int side;      /* 1 for the top of a stroke, -1 for its bottom. */
    int mate;      /* The opposite edge of the same stroke, or -1. */
    bool flat;     /* Contains a straight segment. */
    bool fixed, visited;
} ct_edge;

typedef struct ct_outline {
    CGPoint start, previous;
    double area;         /* Twice the signed area of the control polygon. */
    double cosine, sine; /* Sum of the vertical edges, by position within a pixel. */
    double advance, em;
    double left_cut, right_cut; /* Length of the vertical edges at the ends of the advance. */
    ct_edge edges[EDGE_MAX];
    int count;
    bool overflow;
} ct_outline;

/* Adds the horizontal edge at y if the outline drifts from it by less than 6% between from and
 * to. An outline that runs clockwise around ink goes right along the top of a stroke. */
static void add_edge(ct_outline *o, CGPoint from, CGPoint to, double y, bool flat) {
    double length = fabs(to.x - from.x);
    if (length < 0.2 || fabs(to.y - from.y) > length * 0.06) return;
    int side = to.x > from.x ? 1 : -1;
    ct_edge *e = NULL;
    for (int i = 0; i < o->count && !e; i++) {
        if (o->edges[i].side == side && fabs(o->edges[i].y - y) < 0.05) e = &o->edges[i];
    }
    if (!e) {
        if (o->count == EDGE_MAX) {
            o->overflow = true;
            return;
        }
        e = &o->edges[o->count++];
        *e = (ct_edge){ .y = y, .left = from.x, .right = from.x, .side = side, .mate = -1 };
    }
    e->length += length;
    e->left = fmin(e->left, fmin(from.x, to.x));
    e->right = fmax(e->right, fmax(from.x, to.x));
    e->flat |= flat;
}

static void add_area(ct_outline *o, CGPoint from, CGPoint to) {
    o->area += from.x * to.y - to.x * from.y;
}

static void collect(void *context, const CGPathElement *element) {
    ct_outline *o = context;
    const CGPoint *p = element->points;
    CGPoint from = o->previous, to;
    switch (element->type) {
        case kCGPathElementMoveToPoint:
            o->start = o->previous = p[0];
            return;
        case kCGPathElementAddQuadCurveToPoint:
            add_area(o, from, p[0]);
            add_area(o, p[0], p[1]);
            add_edge(o, from, p[0], from.y, false);
            add_edge(o, p[0], p[1], p[1].y, false);
            o->previous = p[1];
            return;
        case kCGPathElementAddCurveToPoint:
            add_area(o, from, p[0]);
            add_area(o, p[0], p[1]);
            add_area(o, p[1], p[2]);
            add_edge(o, from, p[0], from.y, false);
            add_edge(o, p[1], p[2], p[2].y, false);
            o->previous = p[2];
            return;
        case kCGPathElementAddLineToPoint:
            to = p[0];
            break;
        case kCGPathElementCloseSubpath:
            to = o->start;
            break;
        default:
            return;
    }
    o->previous = to;
    add_area(o, from, to);
    add_edge(o, from, to, (from.y + to.y) * 0.5, true);

    /* A stem edge at x = 0.98 is close to one at x = 0.02. Average their positions modulo one
     * device pixel, weighting long edges more heavily. */
    double length = fabs(to.y - from.y);
    if (fabs(from.x - to.x) > 0.001) return;
    double reach = o->em * 0.25, slack = o->em * 0.005;
    if (from.x <= slack && from.x > -reach) o->left_cut += length;
    if (from.x >= o->advance - slack && from.x < o->advance + reach) o->right_cut += length;
    if (length < 1.0) return;
    double angle = from.x * (2.0 * M_PI);
    o->cosine += length * cos(angle);
    o->sine += length * sin(angle);
}

enum {
    DRAWN_MAX = 5,
    DRAWN_EM = 32, /* The largest size in device pixels per em whose heights are measured. */
    DRAWN_CELL = DRAWN_EM * 5 / 4 + 2,
    DRAWN_ROWS = DRAWN_EM * 2,
    DRAWN_BASE = DRAWN_EM * 5 / 4, /* Rows above the baseline. */
};

/* Returns how far the ink of one letter reaches from the baseline, upward for side 1 and downward
 * for side -1. The outermost row is usually covered in part. For a stem, the next row shows how
 * strong full coverage is. A horizontal bar covers as much as it is thick. */
static double drawn_height(const uint8_t *cell, int side, bool stem) {
    int step = side > 0 ? 1 : -1, first = side > 0 ? 0 : DRAWN_ROWS - 1;
    for (int y = first; y >= 0 && y < DRAWN_ROWS; y += step) {
        const uint8_t *row = cell + y * DRAWN_MAX * DRAWN_CELL;
        int at = 0;
        for (int x = 1; x < DRAWN_CELL; x++) {
            if (row[x] > row[at]) at = x;
        }
        if (row[at] < 10) continue;
        if (y + step < 0 || y + step >= DRAWN_ROWS) return 0.0;
        const uint8_t *next = row + step * DRAWN_MAX * DRAWN_CELL;
        double ink = row[at], full = ink;
        if (stem) {
            for (int x = 0; x < DRAWN_CELL; x++) full = fmax(full, next[x]);
        } else {
            full = fmin(255.0, ink + next[at]);
        }
        int rows = side > 0 ? DRAWN_BASE - y - 1 : y - DRAWN_BASE;
        return rows + ink / full;
    }
    return 0.0;
}

void wui_tk_ct_measure_heights(CTFontRef font, CGFloat scale, wui_tk_ct_heights *out) {
    enum { X, O, UPPER_H, UPPER_O, D, P, G, SEVEN, ZERO, Z, UPPER_E, LETTERS };
    static const UniChar letters[LETTERS] = { 'x', 'o', 'H', 'O', 'd', 'p', 'g', '7', '0', 'z', 'E' };
    static const struct { int flat, round, side, drawn; } sources[WUI_TK_CT_HEIGHT_MAX] = {
        { X, O, -1, -1 }, { X, O, 1, 0 }, { UPPER_H, UPPER_O, 1, 1 },
        { D, D, 1, 2 }, { P, G, -1, 3 }, { SEVEN, ZERO, 1, 4 },
    };
    static const int drawn_letters[DRAWN_MAX] = { Z, UPPER_E, D, P, SEVEN };
    CGGlyph glyphs[LETTERS] = {0};
    CGRect boxes[LETTERS];
    CTFontGetGlyphsForCharacters(font, letters, glyphs, LETTERS);
    CTFontGetBoundingRectsForGlyphs(font, kCTFontOrientationHorizontal, glyphs, boxes, LETTERS);

    uint8_t pixels[DRAWN_ROWS * DRAWN_MAX * DRAWN_CELL];
    CGContextRef ctx = NULL;
    if (CTFontGetSize(font) * scale <= DRAWN_EM) {
        memset(pixels, 0, sizeof(pixels));
        ctx = CGBitmapContextCreate(pixels, DRAWN_MAX * DRAWN_CELL, DRAWN_ROWS, 8, DRAWN_MAX * DRAWN_CELL,
                                    NULL, (CGBitmapInfo)kCGImageAlphaOnly);
    }
    if (ctx) {
        CGContextSetShouldSmoothFonts(ctx, false);
        CGContextScaleCTM(ctx, scale, scale);
        for (int i = 0; i < DRAWN_MAX; i++) {
            CGPoint at = { (i * DRAWN_CELL + 1) / scale, (DRAWN_ROWS - DRAWN_BASE) / scale };
            if (glyphs[drawn_letters[i]]) CTFontDrawGlyphs(font, &glyphs[drawn_letters[i]], &at, 1, ctx);
        }
        CGContextRelease(ctx);
    }

    out->count = 0;
    for (int i = 0; i < WUI_TK_CT_HEIGHT_MAX; i++) {
        int flat = sources[i].flat, over = sources[i].round, side = sources[i].side, drawn = sources[i].drawn;
        if (!glyphs[flat] || !glyphs[over]) continue;
        wui_tk_ct_height h = {
            .flat = scale * (side > 0 ? CGRectGetMaxY(boxes[flat]) : CGRectGetMinY(boxes[flat])),
            .round = scale * (side > 0 ? CGRectGetMaxY(boxes[over]) : CGRectGetMinY(boxes[over])),
            .side = side,
        };
        h.row = round(h.flat);
        if (ctx && drawn >= 0 && glyphs[drawn_letters[drawn]]) {
            bool stem = drawn_letters[drawn] == D || drawn_letters[drawn] == P;
            double row = side * round(drawn_height(pixels + drawn * DRAWN_CELL, side, stem));
            /* A larger difference means that the letter does not have the expected shape. */
            if (fabs(row - h.flat) < 1.0) h.row = row;
        }
        out->items[out->count++] = h;
    }
}

/* Returns the new height of y. Points between two fixed edges keep their relative position, and
 * points outside move with the nearest edge. */
static double fit_height(const ct_outline *o, double y) {
    const ct_edge *below = NULL, *above = NULL;
    for (int i = 0; i < o->count; i++) {
        const ct_edge *e = &o->edges[i];
        if (!e->fixed) continue;
        if (e->y <= y && (!below || e->y > below->y)) below = e;
        if (e->y >= y && (!above || e->y < above->y)) above = e;
    }
    if (!below && !above) return y;
    if (!below) return y + above->fitted - above->y;
    if (!above || above->y <= below->y) return y + below->fitted - below->y;
    double share = (y - below->y) / (above->y - below->y);
    return below->fitted + share * (above->fitted - below->fitted);
}

/* A stroke close to a whole number of pixels gets exactly that thickness. Others keep theirs, so
 * that light and bold faces still differ. */
static double fit_thickness(double thickness) {
    double whole = round(thickness);
    return whole >= 1.0 && fabs(thickness - whole) <= 0.25 ? whole : thickness;
}

/* Returns whether a stroke can move from [bottom, top] to [low, high] without passing a fixed
 * edge or closing a gap of up to a pixel. */
static bool has_room(const ct_outline *o, double bottom, double top, double low, double high) {
    const double slack = 1e-6;
    for (int i = 0; i < o->count; i++) {
        const ct_edge *e = &o->edges[i];
        if (!e->fixed) continue;
        if (e->y <= bottom && low - e->fitted < fmin(bottom - e->y, 1.0) - slack) return false;
        if (e->y >= top && e->fitted - high < fmin(e->y - top, 1.0) - slack) return false;
    }
    return true;
}

/* Joins the bottom and top edges of each stroke thinner than limit, the thinnest first. */
static void pair_edges(ct_outline *o, double limit) {
    for (;;) {
        ct_edge *bottom = NULL, *top = NULL;
        double best = limit;
        for (int i = 0; i < o->count; i++) {
            ct_edge *a = &o->edges[i];
            if (a->side > 0 || a->mate >= 0) continue;
            for (int j = 0; j < o->count; j++) {
                ct_edge *b = &o->edges[j];
                double thickness = b->y - a->y;
                if (b->side < 0 || b->mate >= 0 || thickness < 0.2 || thickness >= best ||
                    fmin(a->right, b->right) <= fmax(a->left, b->left)) continue;
                bottom = a;
                top = b;
                best = thickness;
            }
        }
        if (!bottom) return;
        bottom->mate = (int)(top - o->edges);
        top->mate = (int)(bottom - o->edges);
    }
}

/* Fixes the edges at shared heights, so that all letters of a line agree on them. */
static void fit_heights(ct_outline *o, const wui_tk_ct_heights *heights, double tolerance) {
    for (int i = 0; i < o->count; i++) {
        ct_edge *e = &o->edges[i];
        double nearest = INFINITY;
        for (int k = 0; k < heights->count; k++) {
            const wui_tk_ct_height *h = &heights->items[k];
            double distance = fabs(e->y - h->flat);
            if (h->side != e->side || distance >= nearest || e->y < fmin(h->flat, h->round) - tolerance ||
                e->y > fmax(h->flat, h->round) + tolerance) continue;
            nearest = distance;
            e->fitted = h->row;
            e->fixed = true;
        }
    }
    for (int i = 0; i < o->count; i++) {
        const ct_edge *e = &o->edges[i];
        ct_edge *mate = e->mate >= 0 ? &o->edges[e->mate] : NULL;
        if (!e->fixed || !mate || mate->fixed) continue;
        mate->fitted = e->fitted - e->side * fit_thickness(fabs(e->y - mate->y));
        mate->fixed = true;
    }
}

/* Puts the other strokes, such as crossbars and accents, on pixel rows from the bottom up. */
static void fit_strokes(ct_outline *o) {
    for (;;) {
        ct_edge *e = NULL;
        for (int i = 0; i < o->count; i++) {
            ct_edge *c = &o->edges[i];
            if (!c->fixed && !c->visited && (!e || c->y < e->y)) e = c;
        }
        if (!e) return;
        ct_edge *mate = e->mate >= 0 ? &o->edges[e->mate] : NULL;
        e->visited = true;
        if (mate) mate->visited = true;
        /* A single edge has to be a straight one, such as the top of a t. */
        if (!mate && (!e->flat || e->length < 1.0)) continue;

        double top = mate ? mate->y : e->y;
        double thickness = mate ? fit_thickness(top - e->y) : 0.0;
        double low = (fit_height(o, e->y) + fit_height(o, top) - thickness) * 0.5;
        /* Put the bottom or the top of the stroke on a pixel row, whichever is closer. */
        double by_bottom = round(low), by_top = round(low + thickness) - thickness;
        double target = fabs(by_bottom - low) <= fabs(by_top - low) ? by_bottom : by_top;
        if (!has_room(o, e->y, top, target, target + thickness)) {
            target += target > low ? -1.0 : 1.0;
            if (!has_room(o, e->y, top, target, target + thickness)) continue;
        }
        e->fitted = target;
        e->fixed = true;
        if (mate) {
            mate->fitted = target + thickness;
            mate->fixed = true;
        }
    }
}

typedef struct ct_rebuild {
    const ct_outline *outline;
    CGMutablePathRef path;
    double shift;
} ct_rebuild;

static CGPoint fit_point(const ct_rebuild *r, CGPoint p) {
    return CGPointMake(p.x + r->shift, fit_height(r->outline, p.y));
}

static void append_fitted(void *context, const CGPathElement *element) {
    const ct_rebuild *r = context;
    CGPoint a, b, c;
    switch (element->type) {
        case kCGPathElementMoveToPoint:
            a = fit_point(r, element->points[0]);
            CGPathMoveToPoint(r->path, NULL, a.x, a.y);
            break;
        case kCGPathElementAddLineToPoint:
            a = fit_point(r, element->points[0]);
            CGPathAddLineToPoint(r->path, NULL, a.x, a.y);
            break;
        case kCGPathElementAddQuadCurveToPoint:
            a = fit_point(r, element->points[0]);
            b = fit_point(r, element->points[1]);
            CGPathAddQuadCurveToPoint(r->path, NULL, a.x, a.y, b.x, b.y);
            break;
        case kCGPathElementAddCurveToPoint:
            a = fit_point(r, element->points[0]);
            b = fit_point(r, element->points[1]);
            c = fit_point(r, element->points[2]);
            CGPathAddCurveToPoint(r->path, NULL, a.x, a.y, b.x, b.y, c.x, c.y);
            break;
        case kCGPathElementCloseSubpath:
            CGPathCloseSubpath(r->path);
            break;
    }
}

CGPathRef wui_tk_ct_create_fitted_path(CTFontRef font, const wui_tk_ct_heights *heights, CGGlyph glyph,
                                       CGFloat scale, CGFloat phase, CGFloat width) {
    CGAffineTransform to_pixels = CGAffineTransformMakeScale(scale, scale);
    CGPathRef path = CTFontCreatePathForGlyph(font, glyph, &to_pixels);
    if (!path) return NULL;
    CGRect box = CGPathGetPathBoundingBox(path);
    CGSize advance = CGSizeZero;
    CTFontGetAdvancesForGlyphs(font, kCTFontOrientationHorizontal, &glyph, &advance, 1);
    ct_outline o = { .advance = advance.width * scale, .em = CTFontGetSize(font) * scale };
    if (!CGRectIsEmpty(box)) CGPathApply(path, &o, collect);

    /* Half a pixel of space on each side keeps the shifted ink inside. */
    double end = width > 0.0 ? width : o.advance;
    bool inside = CGRectGetMinX(box) >= 0.5 && CGRectGetMaxX(box) <= end - 0.5;
    /* A joining form or a box drawing character ends in a straight cut where the next glyph
     * continues its stroke, or fills the line to meet the glyph above or below. Cuts are at
     * least 0.06 em tall in the macOS fonts, and the ends of serifs at most 0.045 em. */
    bool joins = fmax(o.left_cut, o.right_cut) >= o.em * 0.05 ||
                 CGRectGetMaxY(box) >= CTFontGetAscent(font) * scale ||
                 CGRectGetMinY(box) <= -CTFontGetDescent(font) * scale;
    bool fit_rows = !joins && o.advance > 0.0 && !o.overflow;
    if (CGRectIsEmpty(box) || !(inside || fit_rows)) {
        CGPathRelease(path);
        return NULL;
    }

    double shift = phase;
    /* Curves and opposing edges may leave less than one pixel of signal. */
    if (inside && hypot(o.cosine, o.sine) >= 1.0) {
        double offset = atan2(o.sine, o.cosine) / (2.0 * M_PI);
        shift = round(phase + offset) - offset;
    }
    if (fit_rows) {
        /* PostScript outlines run counterclockwise around ink. */
        for (int i = 0; i < o.count && o.area > 0.0; i++) o.edges[i].side = -o.edges[i].side;
        pair_edges(&o, o.em * 0.25);
        fit_heights(&o, heights, o.em * 0.012);
        fit_strokes(&o);
    }
    ct_rebuild r = { .outline = &o, .path = CGPathCreateMutable(), .shift = shift };
    if (r.path) CGPathApply(path, &r, append_fitted);
    CGPathRelease(path);
    return r.path;
}
