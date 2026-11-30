/* Centering, button-height, and scene-lint audits with structured C and JSON reports. */

#include "wui_tk/audit.h"

#include "base/grow.h"
#include "base/unicode.h"
#include "font/internal/shared.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AUDIT_MAX_PARENT_HEIGHT_IN_FONT_SIZES 3.5f

typedef struct audit_btn_recorder {
    wui_tk_button_size_item *items;
    char *str_pool;
    size_t count;
    uint32_t cap;
    size_t str_len;
    size_t str_cap;
    bool active;
} audit_btn_recorder;

static audit_btn_recorder g_btn_rec = {0};

void wui_tk_audit_standard_scales(float out_scales[WUI_TK_AUDIT_SCALE_COUNT]) {
    if (!out_scales) {
        return;
    }
    out_scales[0] = 1.0f;
    out_scales[1] = 1.25f;
    out_scales[2] = 1.5f;
    out_scales[3] = 2.0f;
}

wui_tk_centering_tolerance wui_tk_centering_tolerance_for_scale(float scale) {
    float s = (isfinite(scale) && scale > 0.0f) ? scale : 1.0f;
    wui_tk_centering_tolerance t;
    t.vertical = 0.5f * s;
    t.horizontal = 1.0f * s;
    return t;
}

void wui_tk_audit_prepare(float scale) {
    wui_tk_font_system *fonts = wui_tk_font_shared_system_peek();
    if (fonts) {
        wui_tk_font_prepare_cap_metrics(fonts, scale);
    }
}

static bool audit_contains_slack(wui_tk_rect2f outer, wui_tk_rect2f inner, float slack) {
    if (wui_tk_rect2f_is_empty(outer) || wui_tk_rect2f_is_empty(inner)) {
        return false;
    }
    return inner.x >= outer.x - slack &&
           inner.y >= outer.y - slack &&
           (inner.x + inner.width) <= (outer.x + outer.width + slack) &&
           (inner.y + inner.height) <= (outer.y + outer.height + slack);
}

bool wui_tk_audit_looks_centered_x(wui_tk_rect2f parent, wui_tk_rect2f visual) {
    if (wui_tk_rect2f_is_empty(parent) || wui_tk_rect2f_is_empty(visual)) {
        return false;
    }
    float left = visual.x - parent.x;
    float right = (parent.x + parent.width) - (visual.x + visual.width);
    float mx = left > right ? left : right;
    return left > 0.0f && right > 0.0f && fabsf(left - right) <= mx * 0.5f;
}

static void audit_run_bounds(
    const wui_tk_audit_text_run *run,
    wui_tk_rect2f *out_ink,
    wui_tk_rect2f *out_visual) {
    wui_tk_rect2f ink = {0};
    wui_tk_rect2f vis = {0};
    for (size_t i = 0u; i < run->glyph_count; i++) {
        ink = wui_tk_rect2f_union(ink, run->glyphs[i].ink);
        vis = wui_tk_rect2f_union(vis, run->glyphs[i].visual);
    }
    *out_ink = ink;
    *out_visual = vis;
}

wui_tk_centering_measurement wui_tk_audit_measure_centering(
    wui_tk_rect2f parent,
    const wui_tk_audit_text_run *runs,
    size_t run_count,
    bool check_x) {
    wui_tk_centering_measurement m;
    memset(&m, 0, sizeof(m));
    m.parent = parent;
    m.check_x = check_x ? 1u : 0u;
    if (!runs || run_count == 0u) {
        return m;
    }

    for (size_t r = 0u; r < run_count; r++) {
        for (size_t g = 0u; g < runs[r].glyph_count; g++) {
            const wui_tk_audit_glyph *gl = &runs[r].glyphs[g];
            m.ink = wui_tk_rect2f_union(m.ink, gl->ink);
            m.visual = wui_tk_rect2f_union(m.visual, gl->visual);
            if (gl->is_icon != 0u) {
                m.icon_visual = wui_tk_rect2f_union(m.icon_visual, gl->visual);
            } else {
                m.text_visual = wui_tk_rect2f_union(m.text_visual, gl->visual);
            }
        }
    }
    if (wui_tk_rect2f_is_empty(m.visual)) {
        return m;
    }

    wui_tk_vec2f pc = wui_tk_rect2f_center(parent);
    wui_tk_vec2f vc = wui_tk_rect2f_center(m.visual);
    m.offset_x = vc.x - pc.x;
    m.offset_y = vc.y - pc.y;
    if (!wui_tk_rect2f_is_empty(m.text_visual)) {
        m.text_offset_y = wui_tk_rect2f_center(m.text_visual).y - pc.y;
    }
    if (!wui_tk_rect2f_is_empty(m.icon_visual)) {
        m.icon_offset_y = wui_tk_rect2f_center(m.icon_visual).y - pc.y;
    }
    return m;
}

typedef struct audit_ordered_run {
    const wui_tk_audit_text_run *run;
    float min_x;
} audit_ordered_run;

static int audit_cmp_run_min_x(const void *a, const void *b) {
    const audit_ordered_run *ra = (const audit_ordered_run *)a;
    const audit_ordered_run *rb = (const audit_ordered_run *)b;
    if (ra->min_x < rb->min_x) return -1;
    if (ra->min_x > rb->min_x) return 1;
    return 0;
}

typedef struct audit_dyn_buf {
    char *data;
    size_t len;
    size_t cap;
} audit_dyn_buf;

static void db_append_bytes(audit_dyn_buf *db, const char *p, size_t n) {
    if (!p || n == 0u) return;
    if (db->len + n + 1u > db->cap) {
        size_t next_cap = db->cap > 0u ? db->cap * 2u : 256u;
        while (next_cap < db->len + n + 1u) next_cap *= 2u;
        char *next = (char *)realloc(db->data, next_cap);
        if (!next) return;
        db->data = next;
        db->cap = next_cap;
    }
    memcpy(db->data + db->len, p, n);
    db->len += n;
    db->data[db->len] = '\0';
}

static void db_appendf(audit_dyn_buf *db, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char stack_buf[512];
    int n = vsnprintf(stack_buf, sizeof(stack_buf), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if ((size_t)n < sizeof(stack_buf)) {
        db_append_bytes(db, stack_buf, (size_t)n);
        return;
    }
    char *heap_buf = (char *)malloc((size_t)n + 1u);
    if (!heap_buf) return;
    va_start(ap, fmt);
    vsnprintf(heap_buf, (size_t)n + 1u, fmt, ap);
    va_end(ap);
    db_append_bytes(db, heap_buf, (size_t)n);
    free(heap_buf);
}

wui_tk_str wui_tk_audit_describe_runs(
    const wui_tk_audit_text_run *runs,
    size_t run_count,
    wui_tk_arena *arena) {
    if (!runs || run_count == 0u || !arena) {
        return wui_tk_str_from(NULL, 0u);
    }
    audit_ordered_run *ord = (audit_ordered_run *)calloc(run_count, sizeof(*ord));
    if (!ord) {
        return wui_tk_str_from(NULL, 0u);
    }
    for (size_t i = 0u; i < run_count; i++) {
        wui_tk_rect2f ink = {0};
        wui_tk_rect2f vis = {0};
        audit_run_bounds(&runs[i], &ink, &vis);
        ord[i].run = &runs[i];
        ord[i].min_x = wui_tk_rect2f_is_empty(ink) ? 0.0f : ink.x;
    }
    if (run_count > 1u) {
        qsort(ord, run_count, sizeof(*ord), audit_cmp_run_min_x);
    }

    audit_dyn_buf db = {0};
    for (size_t i = 0u; i < run_count; i++) {
        const wui_tk_audit_text_run *r = ord[i].run;
        if (r->glyph_count == 0u && !wui_tk_str_is_empty(r->fallback_label)) {
            db_append_bytes(&db, r->fallback_label.data, r->fallback_label.len);
            continue;
        }
        for (size_t g = 0u; g < r->glyph_count; g++) {
            uint32_t cp = r->glyphs[g].codepoint;
            if (r->glyphs[g].is_icon != 0u) {
                db_appendf(&db, "<U+%04X>", (unsigned int)cp);
            } else {
                char u8[4];
                int n = wui_tk_utf8_encode(cp, u8);
                if (n > 0) {
                    db_append_bytes(&db, u8, (size_t)n);
                }
            }
        }
    }
    wui_tk_str out = wui_tk_arena_dup_str(arena, wui_tk_str_from(db.data, db.len));
    free(db.data);
    free(ord);
    return out;
}

static const char *audit_font_role_name(uint32_t role) {
    switch (role) {
    case WUI_TK_FONT_BOLD: return "Bold";
    case WUI_TK_FONT_MONO: return "Mono";
    case WUI_TK_FONT_ICON: return "Icons";
    case WUI_TK_FONT_REGULAR:
    default:
        return "Regular";
    }
}

static float audit_meas_verr(wui_tk_centering_measurement m) {
    float v = fabsf(m.offset_y);
    if (fabsf(m.text_offset_y) > v) v = fabsf(m.text_offset_y);
    if (fabsf(m.icon_offset_y) > v) v = fabsf(m.icon_offset_y);
    return v;
}

static float audit_meas_herr(wui_tk_centering_measurement m) {
    return m.check_x ? fabsf(m.offset_x) : 0.0f;
}

static int audit_cmp_rect_x(const void *a, const void *b) {
    const wui_tk_rect2f *ra = (const wui_tk_rect2f *)a;
    const wui_tk_rect2f *rb = (const wui_tk_rect2f *)b;
    if (ra->x < rb->x) return -1;
    if (ra->x > rb->x) return 1;
    return 0;
}

wui_tk_status wui_tk_audit_pair_runs(
    const wui_tk_audit_text_run *runs,
    size_t run_count,
    const wui_tk_audit_shape *shapes,
    size_t shape_count,
    float scale,
    wui_tk_arena *arena,
    wui_tk_centering_audit *out_audit) {
    if (!out_audit) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    memset(out_audit, 0, sizeof(*out_audit));
    float s = (isfinite(scale) && scale > 0.0f) ? scale : 1.0f;
    out_audit->scale = s;
    out_audit->tolerance = wui_tk_centering_tolerance_for_scale(s);

    wui_tk_arena *dst_arena = arena;
    if (!dst_arena) {
        wui_tk_status st = wui_tk_arena_init(&out_audit->owned_arena, 16u * 1024u);
        if (st != WUI_TK_OK) {
            return st;
        }
        dst_arena = &out_audit->owned_arena;
    }

    if (!runs || run_count == 0u || !shapes || shape_count == 0u) {
        if (runs && run_count > 0u) {
            for (size_t r = 0u; r < run_count; r++) {
                wui_tk_rect2f ink = {0};
                wui_tk_rect2f vis = {0};
                audit_run_bounds(&runs[r], &ink, &vis);
                if (!wui_tk_rect2f_is_empty(ink)) {
                    out_audit->unpaired_runs++;
                }
            }
        }
        return WUI_TK_OK;
    }

    size_t *run_parent = (size_t *)malloc(run_count * sizeof(size_t));
    wui_tk_rect2f *run_inks = (wui_tk_rect2f *)malloc(run_count * sizeof(wui_tk_rect2f));
    wui_tk_rect2f *run_viss = (wui_tk_rect2f *)malloc(run_count * sizeof(wui_tk_rect2f));
    wui_tk_audit_text_run *group_runs = (wui_tk_audit_text_run *)malloc(run_count * sizeof(wui_tk_audit_text_run));
    wui_tk_rect2f *group_vis_rects = (wui_tk_rect2f *)malloc(run_count * sizeof(wui_tk_rect2f));
    if (!run_parent || !run_inks || !run_viss || !group_runs || !group_vis_rects) {
        free(run_parent);
        free(run_inks);
        free(run_viss);
        free(group_runs);
        free(group_vis_rects);
        wui_tk_centering_audit_destroy(out_audit);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    for (size_t r = 0u; r < run_count; r++) {
        audit_run_bounds(&runs[r], &run_inks[r], &run_viss[r]);
        if (wui_tk_rect2f_is_empty(run_inks[r])) {
            run_parent[r] = shape_count + 1u;
            continue;
        }
        size_t best = shape_count;
        float best_area = 0.0f;
        for (size_t si = 0u; si < shape_count; si++) {
            const wui_tk_audit_shape *sh = &shapes[si];
            if (sh->draw_list != runs[r].draw_list || sh->draw_order >= runs[r].draw_order) {
                continue;
            }
            if (sh->rect.height > runs[r].font_size * AUDIT_MAX_PARENT_HEIGHT_IN_FONT_SIZES) {
                continue;
            }
            if (!audit_contains_slack(sh->rect, run_inks[r], 1.0f)) {
                continue;
            }
            float area = sh->rect.width * sh->rect.height;
            if (best == shape_count || area < best_area) {
                best = si;
                best_area = area;
            }
        }
        run_parent[r] = best;
        if (best == shape_count) {
            out_audit->unpaired_runs++;
        }
    }

    out_audit->items = (wui_tk_centering_item *)wui_tk_arena_alloc_zero(
        dst_arena, shape_count * sizeof(wui_tk_centering_item), 8u);
    if (!out_audit->items) {
        free(run_parent);
        free(run_inks);
        free(run_viss);
        free(group_runs);
        free(group_vis_rects);
        wui_tk_centering_audit_destroy(out_audit);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    for (size_t si = 0u; si < shape_count; si++) {
        size_t group_count = 0u;
        size_t vis_count = 0u;
        float overlap_top = -1e30f;
        float overlap_bot = 1e30f;
        wui_tk_rect2f combined_vis = {0};
        size_t total_icons = 0u;
        const wui_tk_audit_text_run *main_run = NULL;

        for (size_t r = 0u; r < run_count; r++) {
            if (run_parent[r] != si) {
                continue;
            }
            group_runs[group_count++] = runs[r];
            wui_tk_rect2f rv = run_viss[r];
            if (!wui_tk_rect2f_is_empty(rv)) {
                if (rv.y > overlap_top) overlap_top = rv.y;
                if (rv.y + rv.height < overlap_bot) overlap_bot = rv.y + rv.height;
                combined_vis = wui_tk_rect2f_union(combined_vis, rv);
                group_vis_rects[vis_count++] = rv;
            }
            for (size_t g = 0u; g < runs[r].glyph_count; g++) {
                if (runs[r].glyphs[g].is_icon != 0u) {
                    total_icons++;
                }
            }
            if (!main_run || runs[r].font_size > main_run->font_size) {
                main_run = &runs[r];
            }
        }
        if (group_count == 0u || !main_run) {
            continue;
        }
        if (overlap_top >= overlap_bot) {
            out_audit->multiline_parents++;
            continue;
        }

        if (vis_count > 1u) {
            qsort(group_vis_rects, vis_count, sizeof(*group_vis_rects), audit_cmp_rect_x);
        }
        bool multi_control_strip = (group_count > 2u) || (total_icons > 1u);
        for (size_t r = 1u; !multi_control_strip && r < vis_count; r++) {
            float prev_max_x = group_vis_rects[r - 1u].x + group_vis_rects[r - 1u].width;
            if (group_vis_rects[r].x - prev_max_x > main_run->font_size * 1.5f) {
                multi_control_strip = true;
            }
        }

        const wui_tk_audit_shape *shape = &shapes[si];
        bool has_inline_ornament = false;
        for (size_t other_idx = 0u; !has_inline_ornament && other_idx < shape_count; other_idx++) {
            if (other_idx == si) {
                continue;
            }
            const wui_tk_audit_shape *other = &shapes[other_idx];
            if (other->draw_list != shape->draw_list || other->draw_order <= shape->draw_order) {
                continue;
            }
            if (!audit_contains_slack(shape->rect, other->rect, 0.5f)) {
                continue;
            }
            if (other->rect.width > shape->rect.height ||
                other->rect.height >= shape->rect.height * 0.85f) {
                continue;
            }
            float ot = other->rect.y > overlap_top ? other->rect.y : overlap_top;
            float ob = (other->rect.y + other->rect.height) < overlap_bot
                ? (other->rect.y + other->rect.height)
                : overlap_bot;
            if (ot >= ob) {
                continue;
            }
            float o_max_x = other->rect.x + other->rect.width;
            float vis_max_x = combined_vis.x + combined_vis.width;
            if (o_max_x <= combined_vis.x || other->rect.x >= vis_max_x) {
                has_inline_ornament = true;
            }
        }

        bool check_x = !multi_control_strip && !has_inline_ornament &&
                       wui_tk_audit_looks_centered_x(shape->rect, combined_vis);

        wui_tk_centering_item *item = &out_audit->items[out_audit->item_count++];
        item->label = wui_tk_audit_describe_runs(group_runs, group_count, dst_arena);
        char wbuf[32];
        int wn = snprintf(wbuf, sizeof(wbuf), "Filled #%02X%02X%02X",
                          shape->color.r, shape->color.g, shape->color.b);
        item->widget = wui_tk_arena_dup_str(dst_arena, wui_tk_str_from(wbuf, wn > 0 ? (size_t)wn : 0u));
        item->font_role = main_run->font_role;
        item->font_size = main_run->font_size;
        item->measurement = wui_tk_audit_measure_centering(shape->rect, group_runs, group_count, check_x);
        item->vertical_error = audit_meas_verr(item->measurement);
        item->horizontal_error = audit_meas_herr(item->measurement);
        if (item->vertical_error > out_audit->tolerance.vertical ||
            item->horizontal_error > out_audit->tolerance.horizontal) {
            item->off_center = 1u;
            out_audit->off_center_count++;
        }
    }

    free(run_parent);
    free(run_inks);
    free(run_viss);
    free(group_runs);
    free(group_vis_rects);
    return WUI_TK_OK;
}

typedef struct audit_sel_entry {
    wui_tk_centering_item item;
    float max_err;
} audit_sel_entry;

static int audit_cmp_sel_desc(const void *a, const void *b) {
    const audit_sel_entry *sa = (const audit_sel_entry *)a;
    const audit_sel_entry *sb = (const audit_sel_entry *)b;
    if (sa->max_err > sb->max_err) return -1;
    if (sa->max_err < sb->max_err) return 1;
    return 0;
}

wui_tk_status wui_tk_audit_select_off_center(
    const wui_tk_centering_item *items,
    size_t item_count,
    wui_tk_centering_tolerance tolerance,
    wui_tk_arena *arena,
    wui_tk_centering_item **out_items,
    size_t *out_count) {
    if (out_items) *out_items = NULL;
    if (out_count) *out_count = 0u;
    if (!arena || !out_items || !out_count) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (!items || item_count == 0u) {
        return WUI_TK_OK;
    }

    audit_sel_entry *sel = (audit_sel_entry *)malloc(item_count * sizeof(*sel));
    if (!sel) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    size_t n = 0u;
    for (size_t i = 0u; i < item_count; i++) {
        float verr = audit_meas_verr(items[i].measurement);
        float herr = audit_meas_herr(items[i].measurement);
        if (verr > tolerance.vertical || herr > tolerance.horizontal) {
            sel[n].item = items[i];
            sel[n].max_err = verr > herr ? verr : herr;
            n++;
        }
    }
    if (n > 1u) {
        qsort(sel, n, sizeof(*sel), audit_cmp_sel_desc);
    }
    if (n > 0u) {
        wui_tk_centering_item *dst = (wui_tk_centering_item *)wui_tk_arena_alloc_zero(
            arena, n * sizeof(wui_tk_centering_item), 8u);
        if (!dst) {
            free(sel);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        for (size_t i = 0u; i < n; i++) {
            dst[i] = sel[i].item;
        }
        *out_items = dst;
        *out_count = n;
    }
    free(sel);
    return WUI_TK_OK;
}

wui_tk_str wui_tk_audit_format_centering_item(
    const wui_tk_centering_item *item,
    wui_tk_arena *arena) {
    if (!item || !arena) {
        return wui_tk_str_from(NULL, 0u);
    }
    const wui_tk_centering_measurement *m = &item->measurement;
    float h = m->parent.height > 1e-3f ? m->parent.height : 1e-3f;
    float w = m->parent.width > 1e-3f ? m->parent.width : 1e-3f;
    audit_dyn_buf db = {0};
    db_appendf(&db, "\"%.*s\" (%.*s, %s %.1f px): parent [%.2f, %.2f .. %.2f, %.2f] (%.2f x %.2f), "
                    "visual [%.2f, %.2f .. %.2f, %.2f], ink [%.2f, %.2f .. %.2f, %.2f]; "
                    "offset y %+.2f px (%+.1f%% of the height)",
               (int)item->label.len, item->label.data ? item->label.data : "",
               (int)item->widget.len, item->widget.data ? item->widget.data : "",
               audit_font_role_name(item->font_role),
               item->font_size,
               m->parent.x, m->parent.y, m->parent.x + m->parent.width, m->parent.y + m->parent.height,
               m->parent.width, m->parent.height,
               m->visual.x, m->visual.y, m->visual.x + m->visual.width, m->visual.y + m->visual.height,
               m->ink.x, m->ink.y, m->ink.x + m->ink.width, m->ink.y + m->ink.height,
               m->offset_y, m->offset_y / h * 100.0f);
    if (!wui_tk_rect2f_is_empty(m->text_visual) && !wui_tk_rect2f_is_empty(m->icon_visual)) {
        db_appendf(&db, ", text part %+.2f px, icon part %+.2f px", m->text_offset_y, m->icon_offset_y);
    }
    db_appendf(&db, ", offset x %+.2f px (%+.1f%% of the width%s)",
               m->offset_x, m->offset_x / w * 100.0f, m->check_x ? "" : ", not checked");
    wui_tk_str out = wui_tk_arena_dup_str(arena, wui_tk_str_from(db.data, db.len));
    free(db.data);
    return out;
}

static wui_tk_status audit_shape_op_into_run(
    const wui_tk_scene_op *op,
    int32_t draw_list,
    int32_t draw_order,
    wui_tk_str text,
    wui_tk_font_system *fonts,
    wui_tk_arena *dst_arena,
    wui_tk_audit_text_run *out_run) {
    memset(out_run, 0, sizeof(*out_run));
    out_run->draw_list = draw_list;
    out_run->draw_order = draw_order;
    out_run->font_role = op->font_role;
    out_run->font_size = op->param0 > 0.0f ? op->param0 : WUI_TK_FONT_DEFAULT_SIZE_PX;
    out_run->fallback_label = text;
    if (wui_tk_str_is_empty(text)) {
        return WUI_TK_OK;
    }

    if (!fonts) {
        /* 5x7 monospaced fallback glyph geometry matching wui_tk_font 5x7 path. */
        size_t cap = text.len;
        wui_tk_audit_glyph *gl = (wui_tk_audit_glyph *)wui_tk_arena_alloc_zero(
            dst_arena, cap * sizeof(*gl), 8u);
        if (!gl) {
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        float sz = out_run->font_size;
        float adv = floorf(sz * (6.0f / 7.0f) + 0.5f);
        if (adv < 1.0f) adv = 1.0f;
        float glyph_w = adv > 1.0f ? (adv - adv / 6.0f) : adv;
        float x = op->bounds.x;
        float y = op->bounds.y;
        size_t n = 0u;
        size_t i = 0u;
        while (i < text.len) {
            uint32_t cp = 0u;
            int step = wui_tk_utf8_decode_one(wui_tk_str_slice(text, i, text.len), &cp);
            if (step <= 0) { i++; continue; }
            i += (size_t)step;
            if (cp == ' ' || cp == '\t' || cp == '\r' || cp == '\n') {
                x += adv;
                continue;
            }
            bool is_icon = (cp >= WUI_TK_ICON_FIRST_CP && cp <= WUI_TK_ICON_LAST_CP);
            float gw = is_icon ? sz : glyph_w;
            wui_tk_rect2f box = wui_tk_rect2f_make(x, y, gw, sz);
            gl[n].codepoint = cp;
            gl[n].is_icon = is_icon ? 1u : 0u;
            gl[n].ink = box;
            gl[n].visual = box;
            n++;
            x += (is_icon ? sz : adv);
        }
        out_run->glyphs = gl;
        out_run->glyph_count = n;
        return WUI_TK_OK;
    }

    wui_tk_shaped_glyph *sg = NULL;
    uint32_t sg_count = 0u;
    wui_tk_text_bounds tb = {0};
    wui_tk_arena_mark mark = wui_tk_arena_save(dst_arena);
    wui_tk_status st = wui_tk_font_shape_run_arena(
        fonts, op->font_role, out_run->font_size,
        wui_tk_vec2f_make(op->bounds.x, op->bounds.y),
        text, op->param1, dst_arena, &sg, &sg_count, &tb);
    if (st != WUI_TK_OK || !sg) {
        wui_tk_arena_rewind(dst_arena, mark);
        return audit_shape_op_into_run(op, draw_list, draw_order, text, NULL, dst_arena, out_run);
    }

    wui_tk_audit_glyph *gl = sg_count > 0u
        ? (wui_tk_audit_glyph *)wui_tk_arena_alloc_zero(dst_arena, sg_count * sizeof(*gl), 8u)
        : NULL;
    if (sg_count > 0u && !gl) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    size_t n = 0u;
    for (uint32_t i = 0u; i < sg_count; i++) {
        const wui_tk_shaped_glyph *g = &sg[i];
        if ((g->flags & WUI_TK_GLYPH_VISIBLE) == 0u || wui_tk_rect2f_is_empty(g->local_ink)) {
            continue;
        }
        wui_tk_rect2f ink = wui_tk_rect2f_make(
            g->quad.x + g->local_ink.x,
            g->quad.y + g->local_ink.y,
            g->local_ink.width,
            g->local_ink.height);
        bool is_icon = (g->codepoint >= WUI_TK_ICON_FIRST_CP && g->codepoint <= WUI_TK_ICON_LAST_CP);
        float line_top = g->quad.y - g->offset_y;
        wui_tk_rect2f vis = ink;
        if (!is_icon && g->cap_bottom_offset > g->cap_top_offset) {
            vis.y = line_top + g->cap_top_offset;
            vis.height = g->cap_bottom_offset - g->cap_top_offset;
        }
        gl[n].codepoint = g->codepoint;
        gl[n].is_icon = is_icon ? 1u : 0u;
        gl[n].ink = ink;
        gl[n].visual = vis;
        n++;
    }
    out_run->glyphs = gl;
    out_run->glyph_count = n;
    return WUI_TK_OK;
}

wui_tk_status wui_tk_audit_collect_slice_shapes(
    const wui_tk_slice *slice,
    int32_t slice_index,
    wui_tk_arena *arena,
    wui_tk_audit_shape **out_shapes,
    size_t *out_count) {
    if (out_shapes) *out_shapes = NULL;
    if (out_count) *out_count = 0u;
    if (!slice || !arena || !out_shapes || !out_count) {
        return WUI_TK_ERR_INVALID_ARG;
    }

    if (slice->instance_count > 0u) {
        size_t cap = slice->instance_count;
        wui_tk_audit_shape *sh = (wui_tk_audit_shape *)wui_tk_arena_alloc_zero(
            arena, cap * sizeof(*sh), 8u);
        if (!sh) return WUI_TK_ERR_OUT_OF_MEMORY;
        size_t n = 0u;
        for (uint32_t i = 0u; i < slice->instance_count; i++) {
            const wui_tk_instance *inst = &slice->instances[i];
            if (wui_tk_unpack_primitive_kind(inst->kind_and_corners) != WUI_TK_PRIM_SOLID_RECT) {
                continue;
            }
            if (inst->width <= 0.0f || inst->height <= 0.0f || inst->fill_to.a == 0u) {
                continue;
            }
            sh[n].rect = wui_tk_rect2f_make(inst->x, inst->y, inst->width, inst->height);
            sh[n].draw_list = slice_index;
            sh[n].draw_order = (int32_t)i;
            sh[n].color = inst->fill_to;
            n++;
        }
        *out_shapes = sh;
        *out_count = n;
        return WUI_TK_OK;
    }

    if (slice->op_count == 0u) {
        return WUI_TK_OK;
    }
    wui_tk_audit_shape *sh = (wui_tk_audit_shape *)wui_tk_arena_alloc_zero(
        arena, slice->op_count * sizeof(*sh), 8u);
    if (!sh) return WUI_TK_ERR_OUT_OF_MEMORY;
    size_t n = 0u;
    for (uint32_t i = 0u; i < slice->op_count; i++) {
        const wui_tk_scene_op *op = &slice->ops[i];
        if (op->kind != WUI_TK_OP_RECT || op->color0.a == 0u ||
            op->bounds.width <= 0.0f || op->bounds.height <= 0.0f) {
            continue;
        }
        sh[n].rect = op->bounds;
        sh[n].draw_list = slice_index;
        sh[n].draw_order = (int32_t)i;
        sh[n].color = op->color0;
        n++;
    }
    *out_shapes = sh;
    *out_count = n;
    return WUI_TK_OK;
}

static wui_tk_status audit_collect_slice_runs_with(
    const wui_tk_slice *slice,
    int32_t slice_index,
    size_t first_idx,
    size_t end_idx,
    wui_tk_font_system *fonts,
    wui_tk_arena *arena,
    wui_tk_audit_text_run **out_runs,
    size_t *out_count) {
    if (out_runs) *out_runs = NULL;
    if (out_count) *out_count = 0u;
    if (!slice || !arena || !out_runs || !out_count) {
        return WUI_TK_ERR_INVALID_ARG;
    }

    if (slice->glyph_audit_count > 0u && slice->instance_count > 0u) {
        size_t limit = end_idx < slice->instance_count ? end_idx : slice->instance_count;
        if (first_idx >= limit) {
            return WUI_TK_OK;
        }
        wui_tk_audit_text_run *runs = (wui_tk_audit_text_run *)wui_tk_arena_alloc_zero(
            arena, slice->glyph_audit_count * sizeof(*runs), 8u);
        wui_tk_audit_glyph *glyph_pool = (wui_tk_audit_glyph *)wui_tk_arena_alloc_zero(
            arena, slice->glyph_audit_count * sizeof(*glyph_pool), 8u);
        if (!runs || !glyph_pool) {
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        size_t run_count = 0u;
        size_t glyph_used = 0u;
        wui_tk_color run_color = {0};
        uint8_t run_xf = 0u;
        uint8_t run_clip = 0u;
        uint8_t run_is_icon = 0u;
        float run_vis_min_y = 0.0f;
        float run_vis_max_y = 0.0f;
        float prev_ink_min_x = -1e30f;
        uint32_t prev_inst_idx = UINT32_MAX;

        for (uint32_t i = 0u; i < slice->glyph_audit_count; i++) {
            const wui_tk_slice_glyph_audit *e = &slice->glyph_audits[i];
            if ((size_t)e->instance_index < first_idx || (size_t)e->instance_index >= limit) {
                continue;
            }
            if (wui_tk_rect2f_is_empty(e->ink_rect) || wui_tk_rect2f_is_empty(e->visual_rect)) {
                continue;
            }
            const wui_tk_instance *inst = &slice->instances[e->instance_index];
            float vis_max_y = e->visual_rect.y + e->visual_rect.height;
            bool continues = run_count > 0u &&
                             prev_inst_idx != UINT32_MAX &&
                             e->instance_index == prev_inst_idx + 1u &&
                             e->is_icon == run_is_icon &&
                             e->font_role == runs[run_count - 1u].font_role &&
                             fabsf(e->font_size - runs[run_count - 1u].font_size) < 0.05f &&
                             wui_tk_color_eq(inst->fill_to, run_color) &&
                             inst->transform_slot == run_xf &&
                             inst->clip_slot == run_clip &&
                             e->visual_rect.y < run_vis_max_y &&
                             vis_max_y > run_vis_min_y &&
                             e->ink_rect.x >= prev_ink_min_x - 0.5f;
            if (!continues) {
                wui_tk_audit_text_run *nr = &runs[run_count++];
                nr->glyphs = &glyph_pool[glyph_used];
                nr->glyph_count = 0u;
                nr->draw_list = slice_index;
                nr->draw_order = (int32_t)e->instance_index;
                nr->font_role = e->font_role;
                nr->font_size = e->font_size;
                run_color = inst->fill_to;
                run_xf = inst->transform_slot;
                run_clip = inst->clip_slot;
                run_is_icon = e->is_icon;
                run_vis_min_y = e->visual_rect.y;
                run_vis_max_y = vis_max_y;
            } else {
                if (e->visual_rect.y > run_vis_min_y) run_vis_min_y = e->visual_rect.y;
                if (vis_max_y < run_vis_max_y) run_vis_max_y = vis_max_y;
            }

            wui_tk_audit_glyph *gl = &glyph_pool[glyph_used++];
            gl->codepoint = e->codepoint;
            gl->is_icon = e->is_icon;
            gl->ink = e->ink_rect;
            gl->visual = e->visual_rect;
            runs[run_count - 1u].glyph_count++;

            prev_ink_min_x = e->ink_rect.x;
            prev_inst_idx = e->instance_index;
        }
        *out_runs = runs;
        *out_count = run_count;
        return WUI_TK_OK;
    }

    size_t limit = end_idx < slice->op_count ? end_idx : slice->op_count;
    if (first_idx >= limit) {
        return WUI_TK_OK;
    }
    wui_tk_audit_text_run *runs = (wui_tk_audit_text_run *)wui_tk_arena_alloc_zero(
        arena, (limit - first_idx) * sizeof(*runs), 8u);
    if (!runs) return WUI_TK_ERR_OUT_OF_MEMORY;
    size_t n = 0u;
    for (size_t i = first_idx; i < limit; i++) {
        const wui_tk_scene_op *op = &slice->ops[i];
        if (op->kind != WUI_TK_OP_TEXT_RUN) {
            continue;
        }
        wui_tk_str txt = wui_tk_slice_op_text(slice, op);
        wui_tk_status st = audit_shape_op_into_run(
            op, slice_index, (int32_t)i, txt, fonts, arena, &runs[n]);
        if (st != WUI_TK_OK) return st;
        if (runs[n].glyph_count > 0u) {
            n++;
        }
    }
    *out_runs = runs;
    *out_count = n;
    return WUI_TK_OK;
}

wui_tk_status wui_tk_audit_collect_slice_runs(
    const wui_tk_slice *slice,
    int32_t slice_index,
    size_t first_idx,
    size_t end_idx,
    wui_tk_arena *arena,
    wui_tk_audit_text_run **out_runs,
    size_t *out_count) {
    return audit_collect_slice_runs_with(
        slice, slice_index, first_idx, end_idx, wui_tk_font_shared_system_peek(), arena, out_runs, out_count);
}

wui_tk_status wui_tk_audit_centering(
    const wui_tk_scene *scene,
    float scale,
    wui_tk_arena *arena,
    wui_tk_centering_audit *out_audit) {
    if (!scene || !out_audit) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    memset(out_audit, 0, sizeof(*out_audit));

    wui_tk_arena scratch = {0};
    if (wui_tk_arena_init(&scratch, 32u * 1024u) != WUI_TK_OK) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    wui_tk_audit_shape *shapes = scene->op_count > 0u
        ? (wui_tk_audit_shape *)wui_tk_arena_alloc_zero(&scratch, scene->op_count * sizeof(*shapes), 8u)
        : NULL;
    wui_tk_audit_text_run *runs = scene->op_count > 0u
        ? (wui_tk_audit_text_run *)wui_tk_arena_alloc_zero(&scratch, scene->op_count * sizeof(*runs), 8u)
        : NULL;
    size_t shape_count = 0u;
    size_t run_count = 0u;
    wui_tk_font_system *fonts = wui_tk_font_shared_system_peek();

    for (uint32_t i = 0u; i < scene->op_count; i++) {
        const wui_tk_scene_op *op = &scene->ops[i];
        if (op->kind == WUI_TK_OP_RECT && op->color0.a > 0u &&
            op->bounds.width > 0.0f && op->bounds.height > 0.0f && shapes) {
            shapes[shape_count].rect = op->bounds;
            shapes[shape_count].draw_list = 0;
            shapes[shape_count].draw_order = (int32_t)i;
            shapes[shape_count].color = op->color0;
            shape_count++;
        } else if (op->kind == WUI_TK_OP_TEXT_RUN && runs) {
            wui_tk_str txt = wui_tk_scene_op_text(scene, op);
            wui_tk_status st = audit_shape_op_into_run(
                op, 0, (int32_t)i, txt, fonts, &scratch, &runs[run_count]);
            if (st != WUI_TK_OK) {
                wui_tk_arena_destroy(&scratch);
                return st;
            }
            if (runs[run_count].glyph_count > 0u) {
                run_count++;
            }
        }
    }

    wui_tk_status st = wui_tk_audit_pair_runs(
        runs, run_count, shapes, shape_count, scale, arena, out_audit);
    wui_tk_arena_destroy(&scratch);
    return st;
}

static wui_tk_status audit_centering_slices_with(
    const wui_tk_slice *const *slices,
    size_t slice_count,
    wui_tk_font_system *fonts,
    float scale,
    wui_tk_arena *arena,
    wui_tk_centering_audit *out_audit) {
    if (!out_audit || (slice_count > 0u && !slices)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_arena scratch = {0};
    if (wui_tk_arena_init(&scratch, 32u * 1024u) != WUI_TK_OK) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    wui_tk_audit_shape *all_shapes = NULL;
    uint32_t sc_cap = 0u;
    size_t sc_count = 0u;
    wui_tk_audit_text_run *all_runs = NULL;
    uint32_t rc_cap = 0u;
    size_t rc_count = 0u;

    for (size_t si = 0u; si < slice_count; si++) {
        if (!slices[si]) continue;
        wui_tk_audit_shape *ss = NULL;
        size_t s_n = 0u;
        wui_tk_status st = wui_tk_audit_collect_slice_shapes(slices[si], (int32_t)si, &scratch, &ss, &s_n);
        if (st != WUI_TK_OK) {
            free(all_shapes);
            free(all_runs);
            wui_tk_arena_destroy(&scratch);
            return st;
        }
        if (s_n > 0u) {
            if (!WUI_TK_GROW(all_shapes, sc_cap, (uint32_t)(sc_count + s_n))) {
                free(all_shapes);
                free(all_runs);
                wui_tk_arena_destroy(&scratch);
                return WUI_TK_ERR_OUT_OF_MEMORY;
            }
            memcpy(all_shapes + sc_count, ss, s_n * sizeof(*ss));
            sc_count += s_n;
        }

        wui_tk_audit_text_run *rr = NULL;
        size_t r_n = 0u;
        st = audit_collect_slice_runs_with(slices[si], (int32_t)si, 0u, SIZE_MAX, fonts, &scratch, &rr, &r_n);
        if (st != WUI_TK_OK) {
            free(all_shapes);
            free(all_runs);
            wui_tk_arena_destroy(&scratch);
            return st;
        }
        if (r_n > 0u) {
            if (!WUI_TK_GROW(all_runs, rc_cap, (uint32_t)(rc_count + r_n))) {
                free(all_shapes);
                free(all_runs);
                wui_tk_arena_destroy(&scratch);
                return WUI_TK_ERR_OUT_OF_MEMORY;
            }
            memcpy(all_runs + rc_count, rr, r_n * sizeof(*rr));
            rc_count += r_n;
        }
    }

    wui_tk_status st = wui_tk_audit_pair_runs(
        all_runs, rc_count, all_shapes, sc_count, scale, arena, out_audit);
    free(all_shapes);
    free(all_runs);
    wui_tk_arena_destroy(&scratch);
    return st;
}

wui_tk_status wui_tk_audit_centering_slices(
    const wui_tk_slice *const *slices,
    size_t slice_count,
    float scale,
    wui_tk_arena *arena,
    wui_tk_centering_audit *out_audit) {
    return audit_centering_slices_with(
        slices, slice_count, wui_tk_font_shared_system_peek(), scale, arena, out_audit);
}

wui_tk_status wui_tk_audit_centering_imm(
    const wui_tk_imm_ctx *imm,
    float scale,
    wui_tk_arena *arena,
    wui_tk_centering_audit *out_audit) {
    if (!imm || !out_audit) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    size_t slice_count = 0u;
    const wui_tk_slice *const *slices = wui_tk_imm_ordered_slices(imm, &slice_count);
    if (slices && slice_count > 0u) {
        return audit_centering_slices_with(slices, slice_count, NULL, scale, arena, out_audit);
    }
    const wui_tk_slice *active = wui_tk_imm_active_slice(imm);
    if (!active) {
        memset(out_audit, 0, sizeof(*out_audit));
        out_audit->scale = (isfinite(scale) && scale > 0.0f) ? scale : 1.0f;
        out_audit->tolerance = wui_tk_centering_tolerance_for_scale(out_audit->scale);
        return WUI_TK_OK;
    }
    return audit_centering_slices_with(&active, 1u, NULL, scale, arena, out_audit);
}

void wui_tk_centering_audit_destroy(wui_tk_centering_audit *audit) {
    if (!audit) {
        return;
    }
    wui_tk_arena_destroy(&audit->owned_arena);
    memset(audit, 0, sizeof(*audit));
}

void wui_tk_button_audit_start(void) {
    g_btn_rec.count = 0u;
    g_btn_rec.str_len = 0u;
    g_btn_rec.active = true;
}

bool wui_tk_button_audit_is_active(void) {
    return g_btn_rec.active;
}

void wui_tk_button_audit_record(
    wui_tk_str label,
    wui_tk_rect2f rect,
    bool auto_width,
    bool auto_height,
    bool primary,
    float standard_height) {
    if (!g_btn_rec.active) {
        return;
    }
    if (!WUI_TK_GROW(g_btn_rec.items, g_btn_rec.cap, (uint32_t)(g_btn_rec.count + 1u))) {
        return;
    }
    size_t offset = g_btn_rec.str_len;
    if (label.len > 0u) {
        if (offset + label.len + 1u > g_btn_rec.str_cap) {
            size_t old_cap = g_btn_rec.str_cap;
            size_t next_cap = old_cap > 0u ? old_cap * 2u : 512u;
            while (next_cap < offset + label.len + 1u) next_cap *= 2u;
            char *next = (char *)realloc(g_btn_rec.str_pool, next_cap);
            if (!next) return;
            /* Relocate existing label pointers if str_pool moved. */
            if (g_btn_rec.str_pool && next != g_btn_rec.str_pool) {
                for (size_t i = 0u; i < g_btn_rec.count; i++) {
                    if (g_btn_rec.items[i].label.data) {
                        size_t d = (size_t)(g_btn_rec.items[i].label.data - g_btn_rec.str_pool);
                        g_btn_rec.items[i].label.data = next + d;
                    }
                }
            }
            g_btn_rec.str_pool = next;
            g_btn_rec.str_cap = next_cap;
        }
        memcpy(g_btn_rec.str_pool + offset, label.data, label.len);
        g_btn_rec.str_pool[offset + label.len] = '\0';
        g_btn_rec.str_len += label.len + 1u;
    }
    wui_tk_button_size_item *it = &g_btn_rec.items[g_btn_rec.count++];
    memset(it, 0, sizeof(*it));
    it->label = label.len > 0u
        ? wui_tk_str_from(g_btn_rec.str_pool + offset, label.len)
        : wui_tk_str_from(NULL, 0u);
    it->rect = rect;
    it->standard_height = standard_height;
    it->difference = rect.height - standard_height;
    it->auto_width = auto_width ? 1u : 0u;
    it->auto_height = auto_height ? 1u : 0u;
    it->primary = primary ? 1u : 0u;
}

wui_tk_status wui_tk_button_audit_finish(
    wui_tk_arena *arena,
    wui_tk_button_size_item **out_items,
    size_t *out_count) {
    if (out_items) *out_items = NULL;
    if (out_count) *out_count = 0u;
    g_btn_rec.active = false;
    size_t n = g_btn_rec.count;
    if (!arena || !out_items || !out_count) {
        g_btn_rec.count = 0u;
        g_btn_rec.str_len = 0u;
        return (!arena || !out_items || !out_count) ? WUI_TK_ERR_INVALID_ARG : WUI_TK_OK;
    }
    if (n == 0u) {
        g_btn_rec.str_len = 0u;
        return WUI_TK_OK;
    }
    wui_tk_button_size_item *dst = (wui_tk_button_size_item *)wui_tk_arena_alloc_zero(
        arena, n * sizeof(wui_tk_button_size_item), 8u);
    if (!dst) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    for (size_t i = 0u; i < n; i++) {
        dst[i] = g_btn_rec.items[i];
        dst[i].label = wui_tk_arena_dup_str(arena, g_btn_rec.items[i].label);
    }
    g_btn_rec.count = 0u;
    g_btn_rec.str_len = 0u;
    *out_items = dst;
    *out_count = n;
    return WUI_TK_OK;
}

static int audit_cmp_btn_err_desc(const void *a, const void *b) {
    const wui_tk_button_size_item *ba = (const wui_tk_button_size_item *)a;
    const wui_tk_button_size_item *bb = (const wui_tk_button_size_item *)b;
    /* Keep mismatches ahead of non-mismatches, sorted by |difference| descending. */
    if (ba->mismatched != bb->mismatched) {
        return ba->mismatched ? -1 : 1;
    }
    float ea = fabsf(ba->difference);
    float eb = fabsf(bb->difference);
    if (ea > eb) return -1;
    if (ea < eb) return 1;
    return 0;
}

wui_tk_status wui_tk_audit_button_items(
    const wui_tk_button_size_item *buttons,
    size_t button_count,
    float scale,
    float tolerance,
    wui_tk_arena *arena,
    wui_tk_button_size_audit *out_audit) {
    if (!out_audit || (button_count > 0u && !buttons)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    memset(out_audit, 0, sizeof(*out_audit));
    float s = (isfinite(scale) && scale > 0.0f) ? scale : 1.0f;
    out_audit->scale = s;
    out_audit->tolerance = tolerance >= 0.0f ? tolerance : 0.5f * s;

    wui_tk_arena *dst_arena = arena;
    if (!dst_arena) {
        wui_tk_status st = wui_tk_arena_init(&out_audit->owned_arena, 16u * 1024u);
        if (st != WUI_TK_OK) {
            return st;
        }
        dst_arena = &out_audit->owned_arena;
    }
    if (button_count == 0u) {
        return WUI_TK_OK;
    }

    out_audit->buttons = (wui_tk_button_size_item *)wui_tk_arena_alloc_zero(
        dst_arena, button_count * sizeof(wui_tk_button_size_item), 8u);
    if (!out_audit->buttons) {
        wui_tk_button_size_audit_destroy(out_audit);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    out_audit->button_count = button_count;
    for (size_t i = 0u; i < button_count; i++) {
        wui_tk_button_size_item b = buttons[i];
        b.label = wui_tk_arena_dup_str(dst_arena, buttons[i].label);
        b.difference = b.rect.height - b.standard_height;
        b.mismatched = 0u;
        if (!b.auto_height) {
            out_audit->explicit_count++;
        } else if (b.standard_height > 0.0f && fabsf(b.difference) > out_audit->tolerance) {
            b.mismatched = 1u;
            out_audit->mismatched_count++;
        }
        out_audit->buttons[i] = b;
    }
    if (button_count > 1u && out_audit->mismatched_count > 1u) {
        qsort(out_audit->buttons, button_count, sizeof(wui_tk_button_size_item), audit_cmp_btn_err_desc);
    }
    return WUI_TK_OK;
}

wui_tk_str wui_tk_audit_format_button_size_item(
    const wui_tk_button_size_item *item,
    wui_tk_arena *arena) {
    if (!item || !arena) {
        return wui_tk_str_from(NULL, 0u);
    }
    const char *kind = item->primary ? "primary button" : "button";
    char exp_buf[32];
    if (item->standard_height > 0.0f) {
        snprintf(exp_buf, sizeof(exp_buf), "%.2f px", item->standard_height);
    } else {
        snprintf(exp_buf, sizeof(exp_buf), "unknown");
    }
    float diff = item->rect.height - item->standard_height;
    audit_dyn_buf db = {0};
    db_appendf(&db, "\"%.*s\" (%s at [%.2f, %.2f]): %.2f x %.2f px, frame height %s, height difference %+.2f px",
               (int)item->label.len, item->label.data ? item->label.data : "",
               kind, item->rect.x, item->rect.y,
               item->rect.width, item->rect.height, exp_buf, diff);
    wui_tk_str out = wui_tk_arena_dup_str(arena, wui_tk_str_from(db.data, db.len));
    free(db.data);
    return out;
}

wui_tk_status wui_tk_audit_buttons(
    const wui_tk_imm_ctx *imm,
    float scale,
    wui_tk_arena *arena,
    wui_tk_button_size_audit *out_audit) {
    if (!imm || !out_audit) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    float s = (isfinite(scale) && scale > 0.0f) ? scale : 1.0f;
    size_t total = 0u;
    const wui_tk_audit_entry *entries = wui_tk_imm_audit_entries(imm, &total);
    wui_tk_button_size_item *tmp = total > 0u
        ? (wui_tk_button_size_item *)calloc(total, sizeof(*tmp))
        : NULL;
    size_t n = 0u;
    for (size_t i = 0u; i < total && tmp; i++) {
        const wui_tk_audit_entry *e = &entries[i];
        if (e->kind != WUI_TK_AUDIT_WIDGET_BUTTON &&
            e->kind != WUI_TK_AUDIT_WIDGET_PRIMARY_BUTTON) {
            continue;
        }
        tmp[n].label = e->label;
        tmp[n].rect = e->rect;
        tmp[n].standard_height = e->standard_height;
        tmp[n].difference = e->rect.height - e->standard_height;
        tmp[n].auto_width = e->auto_width;
        tmp[n].auto_height = e->auto_height;
        tmp[n].primary = e->primary;
        n++;
    }
    wui_tk_status st = wui_tk_audit_button_items(tmp, n, s, 0.5f * s, arena, out_audit);
    free(tmp);
    return st;
}

void wui_tk_button_size_audit_destroy(wui_tk_button_size_audit *audit) {
    if (!audit) {
        return;
    }
    wui_tk_arena_destroy(&audit->owned_arena);
    memset(audit, 0, sizeof(*audit));
}

wui_tk_status wui_tk_audit_scene_lint(
    const wui_tk_scene *scene,
    wui_tk_arena *arena,
    wui_tk_scene_lint_report *out_report) {
    if (!scene || !out_report) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    memset(out_report, 0, sizeof(*out_report));

    wui_tk_arena *dst_arena = arena;
    if (!dst_arena) {
        wui_tk_status st = wui_tk_arena_init(&out_report->owned_arena, 16u * 1024u);
        if (st != WUI_TK_OK) {
            return st;
        }
        dst_arena = &out_report->owned_arena;
    }

    wui_tk_arena scratch = {0};
    if (wui_tk_arena_init(&scratch, 32u * 1024u) != WUI_TK_OK) {
        wui_tk_scene_lint_report_destroy(out_report);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    size_t cap = 64u;
    out_report->items = (wui_tk_scene_lint_item *)wui_tk_arena_alloc_zero(
        dst_arena, cap * sizeof(wui_tk_scene_lint_item), 8u);
    if (!out_report->items) {
        wui_tk_arena_destroy(&scratch);
        wui_tk_scene_lint_report_destroy(out_report);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    if (!wui_tk_scene_is_valid(scene)) {
        wui_tk_scene_lint_item *it = &out_report->items[out_report->item_count++];
        it->kind = WUI_TK_LINT_INVALID_SCENE;
        it->op_index = -1;
        it->other_op_index = -1;
        it->text = wui_tk_arena_dup_str(dst_arena, WUI_TK_LIT("scene invalid or unbalanced"));
    }

    wui_tk_font_system *fonts = wui_tk_font_shared_system_peek();
    for (uint32_t i = 0u; i < scene->op_count; i++) {
        const wui_tk_scene_op *op = &scene->ops[i];
        if (op->kind != WUI_TK_OP_TEXT_RUN) {
            continue;
        }
        wui_tk_arena_mark mk = wui_tk_arena_save(&scratch);
        wui_tk_audit_text_run run;
        wui_tk_str txt = wui_tk_scene_op_text(scene, op);
        if (audit_shape_op_into_run(op, 0, (int32_t)i, txt, fonts, &scratch, &run) != WUI_TK_OK) {
            wui_tk_arena_rewind(&scratch, mk);
            continue;
        }
        wui_tk_rect2f run_ink = {0};
        wui_tk_rect2f run_vis = {0};
        audit_run_bounds(&run, &run_ink, &run_vis);
        wui_tk_arena_rewind(&scratch, mk);
        if (wui_tk_rect2f_is_empty(run_vis)) {
            continue;
        }

        float row_max = run.font_size * AUDIT_MAX_PARENT_HEIGHT_IN_FONT_SIZES;
        wui_tk_rect2f surface = {0};
        bool found_surf = false;
        float best_area = 0.0f;
        for (uint32_t j = i; j > 0u; j--) {
            const wui_tk_scene_op *sh = &scene->ops[j - 1u];
            if (sh->kind != WUI_TK_OP_RECT || sh->color0.a == 0u) {
                continue;
            }
            if (sh->bounds.height < run_vis.height || sh->bounds.height > row_max) {
                continue;
            }
            wui_tk_vec2f start_pt = wui_tk_vec2f_make(run_vis.x, run_vis.y + run_vis.height * 0.5f);
            if (!wui_tk_rect2f_contains(sh->bounds, start_pt)) {
                continue;
            }
            float area = sh->bounds.width * sh->bounds.height;
            if (!found_surf || area < best_area) {
                surface = sh->bounds;
                best_area = area;
                found_surf = true;
            }
        }

        if (found_surf) {
            float top = run_vis.y - surface.y;
            float bot = (surface.y + surface.height) - (run_vis.y + run_vis.height);
            if (fabsf(top - bot) > 2.0f && out_report->item_count < cap) {
                wui_tk_scene_lint_item *it = &out_report->items[out_report->item_count++];
                it->kind = WUI_TK_LINT_V_CENTER;
                it->op_index = (int32_t)i;
                it->other_op_index = -1;
                it->offset = (top - bot) * 0.5f;
                it->text_box = run_vis;
                it->surface = surface;
                it->text = wui_tk_arena_dup_str(dst_arena, txt);
            }
            float over_r = (run_ink.x + run_ink.width) - (surface.x + surface.width);
            float over_l = surface.x - run_ink.x;
            float over = over_r > over_l ? over_r : over_l;
            if (over > 1.0f && out_report->item_count < cap) {
                wui_tk_scene_lint_item *it = &out_report->items[out_report->item_count++];
                it->kind = WUI_TK_LINT_OVERFLOW;
                it->op_index = (int32_t)i;
                it->other_op_index = -1;
                it->offset = over;
                it->text_box = run_ink;
                it->surface = surface;
                it->text = wui_tk_arena_dup_str(dst_arena, txt);
            }
        }
    }

    wui_tk_arena_destroy(&scratch);
    return WUI_TK_OK;
}

void wui_tk_scene_lint_report_destroy(wui_tk_scene_lint_report *report) {
    if (!report) {
        return;
    }
    wui_tk_arena_destroy(&report->owned_arena);
    memset(report, 0, sizeof(*report));
}

static void db_append_escaped_str(audit_dyn_buf *db, wui_tk_str s) {
    db_append_bytes(db, "\"", 1u);
    for (size_t i = 0u; i < s.len; i++) {
        unsigned char c = (unsigned char)s.data[i];
        if (c == '"' || c == '\\') {
            db_appendf(db, "\\%c", (char)c);
        } else if (c == '\n') {
            db_append_bytes(db, "\\n", 2u);
        } else if (c == '\r') {
            db_append_bytes(db, "\\r", 2u);
        } else if (c == '\t') {
            db_append_bytes(db, "\\t", 2u);
        } else if (c < 0x20u) {
            db_appendf(db, "\\u%04x", (unsigned)c);
        } else {
            char ch = (char)c;
            db_append_bytes(db, &ch, 1u);
        }
    }
    db_append_bytes(db, "\"", 1u);
}

static void db_append_rect_json(audit_dyn_buf *db, wui_tk_rect2f r) {
    if (wui_tk_rect2f_is_empty(r)) {
        db_append_bytes(db, "null", 4u);
        return;
    }
    db_appendf(db, "[%.3f, %.3f, %.3f, %.3f]",
               r.x, r.y, r.x + r.width, r.y + r.height);
}

static void audit_centering_format_json_buf(
    const wui_tk_centering_audit *audit,
    wui_tk_centering_tolerance tol,
    float scale,
    audit_dyn_buf *db) {
    wui_tk_arena scratch = {0};
    wui_tk_centering_item *off = NULL;
    size_t off_count = 0u;
    if (wui_tk_arena_init(&scratch, 8u * 1024u) == WUI_TK_OK) {
        (void)wui_tk_audit_select_off_center(audit->items, audit->item_count, tol, &scratch, &off, &off_count);
    }

    db_appendf(
        db,
        "{\n  \"scale\": %.2f,\n  \"verticalTolerance\": %.2f,\n  \"horizontalTolerance\": %.2f,\n"
        "  \"audited\": %zu,\n  \"offCenter\": %zu,\n  \"unpairedRuns\": %u,\n  \"multilineParents\": %u,\n"
        "  \"items\": [\n",
        scale, tol.vertical, tol.horizontal,
        audit->item_count, off_count,
        audit->unpaired_runs, audit->multiline_parents);
    for (size_t i = 0u; i < off_count; i++) {
        const wui_tk_centering_item *it = &off[i];
        const wui_tk_centering_measurement *m = &it->measurement;
        float h = m->parent.height > 1e-3f ? m->parent.height : 1e-3f;
        float w = m->parent.width > 1e-3f ? m->parent.width : 1e-3f;
        if (i > 0u) db_append_bytes(db, ",\n", 2u);
        db_append_bytes(db, "    { \"label\": ", 15u);
        db_append_escaped_str(db, it->label);
        db_append_bytes(db, ", \"widget\": ", 12u);
        db_append_escaped_str(db, it->widget);
        db_appendf(db, ", \"font\": \"%s\", \"fontSize\": %.1f, "
                       "\"verticalError\": %.3f, \"horizontalError\": %.3f, \"parent\": ",
                   audit_font_role_name(it->font_role), it->font_size,
                   audit_meas_verr(*m), audit_meas_herr(*m));
        db_append_rect_json(db, m->parent);
        db_append_bytes(db, ", \"visual\": ", 12u);
        db_append_rect_json(db, m->visual);
        db_append_bytes(db, ", \"ink\": ", 9u);
        db_append_rect_json(db, m->ink);
        db_append_bytes(db, ", \"textVisual\": ", 16u);
        db_append_rect_json(db, m->text_visual);
        db_append_bytes(db, ", \"iconVisual\": ", 16u);
        db_append_rect_json(db, m->icon_visual);
        db_appendf(db, ", \"offsetX\": %.3f, \"offsetY\": %.3f, "
                       "\"fractionX\": %.4f, \"fractionY\": %.4f, "
                       "\"textOffsetY\": %.3f, \"iconOffsetY\": %.3f, \"checkX\": %s }",
                   m->offset_x, m->offset_y,
                   m->offset_x / w, m->offset_y / h,
                   m->text_offset_y, m->icon_offset_y,
                   m->check_x ? "true" : "false");
    }
    db_append_bytes(db, "\n  ]\n}\n", 7u);
    wui_tk_arena_destroy(&scratch);
}

wui_tk_str wui_tk_audit_centering_to_json(
    const wui_tk_centering_audit *audit,
    wui_tk_arena *arena) {
    if (!audit || !arena) {
        return wui_tk_str_from(NULL, 0u);
    }
    audit_dyn_buf db = {0};
    audit_centering_format_json_buf(audit, audit->tolerance, audit->scale, &db);
    wui_tk_str out = wui_tk_arena_dup_str(arena, wui_tk_str_from(db.data, db.len));
    free(db.data);
    return out;
}

static void audit_btn_item_to_json(audit_dyn_buf *db, const wui_tk_button_size_item *b) {
    db_append_bytes(db, "    { \"label\": ", 15u);
    db_append_escaped_str(db, b->label);
    db_appendf(db, ", \"primary\": %s, \"autoWidth\": %s, \"autoHeight\": %s, \"rect\": ",
               b->primary ? "true" : "false",
               b->auto_width ? "true" : "false",
               b->auto_height ? "true" : "false");
    db_append_rect_json(db, b->rect);
    db_appendf(db, ", \"width\": %.2f, \"height\": %.2f, \"standardHeight\": %.2f, \"difference\": %.2f }",
               b->rect.width, b->rect.height, b->standard_height, b->difference);
}

static void audit_buttons_format_json_buf(
    const wui_tk_button_size_audit *audit,
    float scale,
    audit_dyn_buf *db) {
    db_appendf(
        db,
        "{\n  \"scale\": %.2f,\n  \"tolerance\": %.2f,\n  \"audited\": %zu,\n"
        "  \"mismatched\": %zu,\n  \"explicit\": %zu,\n  \"buttons\": [\n",
        scale, audit->tolerance, audit->button_count,
        audit->mismatched_count, audit->explicit_count);
    for (size_t i = 0u; i < audit->button_count; i++) {
        if (i > 0u) db_append_bytes(db, ",\n", 2u);
        audit_btn_item_to_json(db, &audit->buttons[i]);
    }
    db_append_bytes(db, "\n  ],\n  \"items\": [\n", 18u);
    bool first = true;
    for (size_t i = 0u; i < audit->button_count; i++) {
        if (!audit->buttons[i].mismatched) continue;
        if (!first) db_append_bytes(db, ",\n", 2u);
        first = false;
        audit_btn_item_to_json(db, &audit->buttons[i]);
    }
    db_append_bytes(db, "\n  ]\n}\n", 7u);
}

wui_tk_str wui_tk_audit_buttons_to_json(
    const wui_tk_button_size_audit *audit,
    wui_tk_arena *arena) {
    if (!audit || !arena) {
        return wui_tk_str_from(NULL, 0u);
    }
    audit_dyn_buf db = {0};
    audit_buttons_format_json_buf(audit, audit->scale, &db);
    wui_tk_str out = wui_tk_arena_dup_str(arena, wui_tk_str_from(db.data, db.len));
    free(db.data);
    return out;
}

static wui_tk_status audit_write_text_atomic(wui_tk_str path, const char *data, size_t len) {
    if (wui_tk_str_is_empty(path)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    char *cpath = (char *)malloc(path.len + 1u);
    char *tmppath = (char *)malloc(path.len + 16u);
    if (!cpath || !tmppath) {
        free(cpath);
        free(tmppath);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    memcpy(cpath, path.data, path.len);
    cpath[path.len] = '\0';
    snprintf(tmppath, path.len + 16u, "%s.tmp", cpath);

    FILE *fp = fopen(tmppath, "wb");
    if (!fp) {
        free(cpath);
        free(tmppath);
        return WUI_TK_ERR_IO;
    }
    bool ok = (len == 0u || fwrite(data, 1u, len, fp) == len);
    if (fclose(fp) != 0) {
        ok = false;
    }
    if (ok) {
        if (rename(tmppath, cpath) != 0) {
#if defined(_WIN32)
            remove(cpath);
            ok = (rename(tmppath, cpath) == 0);
#else
            ok = false;
#endif
        }
    }
    if (!ok) {
        remove(tmppath);
    }
    free(cpath);
    free(tmppath);
    return ok ? WUI_TK_OK : WUI_TK_ERR_IO;
}

wui_tk_status wui_tk_audit_write_centering_report(
    wui_tk_str path,
    const wui_tk_centering_audit *audit,
    wui_tk_centering_tolerance tolerance,
    float scale) {
    if (!audit || wui_tk_str_is_empty(path)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    audit_dyn_buf db = {0};
    audit_centering_format_json_buf(audit, tolerance, scale, &db);
    wui_tk_status st = audit_write_text_atomic(path, db.data, db.len);
    free(db.data);
    return st;
}

wui_tk_status wui_tk_audit_write_button_report(
    wui_tk_str path,
    const wui_tk_button_size_audit *audit,
    float scale) {
    if (!audit || wui_tk_str_is_empty(path)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    audit_dyn_buf db = {0};
    audit_buttons_format_json_buf(audit, scale, &db);
    wui_tk_status st = audit_write_text_atomic(path, db.data, db.len);
    free(db.data);
    return st;
}

wui_tk_str wui_tk_audit_scene_lint_to_json(
    const wui_tk_scene_lint_report *report,
    wui_tk_arena *arena) {
    if (!report || !arena) {
        return wui_tk_str_from(NULL, 0u);
    }
    audit_dyn_buf db = {0};
    db_appendf(&db, "{\n  \"count\": %zu,\n  \"findings\": [\n", report->item_count);
    for (size_t i = 0u; i < report->item_count; i++) {
        const wui_tk_scene_lint_item *it = &report->items[i];
        const char *kname = it->kind == WUI_TK_LINT_V_CENTER ? "v-center"
            : (it->kind == WUI_TK_LINT_OVERFLOW ? "overflow"
               : (it->kind == WUI_TK_LINT_ROW ? "row" : "invalid-scene"));
        if (i > 0u) db_append_bytes(&db, ",\n", 2u);
        db_appendf(&db, "    { \"kind\": \"%s\", \"op\": %d, \"offset\": %.2f, \"text\": ",
                   kname, it->op_index, it->offset);
        db_append_escaped_str(&db, it->text);
        db_append_bytes(&db, " }", 2u);
    }
    db_append_bytes(&db, "\n  ]\n}\n", 7u);
    wui_tk_str out = wui_tk_arena_dup_str(arena, wui_tk_str_from(db.data, db.len));
    free(db.data);
    return out;
}
