/* Centering, button-height, and scene-lint audits with JSON report serialization. */

#include "wui_tk/audit.h"

#include "base/unicode.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AUDIT_MAX_PARENT_HEIGHT_IN_FONT_SIZES 3.5f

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

static bool audit_contains_slack(wui_tk_rect2f outer, wui_tk_rect2f inner, float slack) {
    if (wui_tk_rect2f_is_empty(outer) || wui_tk_rect2f_is_empty(inner)) {
        return false;
    }
    return inner.x >= outer.x - slack &&
           inner.y >= outer.y - slack &&
           (inner.x + inner.width) <= (outer.x + outer.width + slack) &&
           (inner.y + inner.height) <= (outer.y + outer.height + slack);
}

static bool audit_looks_centered_x(wui_tk_rect2f parent, wui_tk_rect2f visual) {
    if (wui_tk_rect2f_is_empty(parent) || wui_tk_rect2f_is_empty(visual)) {
        return false;
    }
    float left = visual.x - parent.x;
    float right = (parent.x + parent.width) - (visual.x + visual.width);
    float mx = left > right ? left : right;
    return left > 0.0f && right > 0.0f && fabsf(left - right) <= mx * 0.5f;
}

typedef struct audit_shape {
    uint32_t op_index;
    wui_tk_rect2f rect;
    wui_tk_color color;
} audit_shape;

typedef struct audit_run {
    uint32_t op_index;
    uint32_t font_role;
    float font_size;
    wui_tk_str label;
    wui_tk_rect2f ink;
    wui_tk_rect2f visual;
    wui_tk_rect2f text_visual;
    wui_tk_rect2f icon_visual;
    uint32_t icon_count;
} audit_run;

static void audit_shape_run_5x7(const wui_tk_scene_op *op, wui_tk_str text, audit_run *run) {
    float sz = op->param0 > 0.0f ? op->param0 : WUI_TK_FONT_DEFAULT_SIZE_PX;
    float adv = floorf(sz * (6.0f / 7.0f) + 0.5f);
    if (adv < 1.0f) adv = 1.0f;
    float glyph_w = adv > 1.0f ? (adv - adv / 6.0f) : adv;
    float x = op->bounds.x;
    float y = op->bounds.y;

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
        wui_tk_rect2f gbox = wui_tk_rect2f_make(x, y, gw, sz);
        run->ink = wui_tk_rect2f_union(run->ink, gbox);
        run->visual = wui_tk_rect2f_union(run->visual, gbox);
        if (is_icon) {
            run->icon_visual = wui_tk_rect2f_union(run->icon_visual, gbox);
            run->icon_count++;
        } else {
            run->text_visual = wui_tk_rect2f_union(run->text_visual, gbox);
        }
        x += (is_icon ? sz : adv);
    }
}

static void audit_measure_run(
    const wui_tk_scene *scene,
    uint32_t op_index,
    wui_tk_font_system *fonts,
    wui_tk_arena *scratch,
    audit_run *out_run) {
    const wui_tk_scene_op *op = &scene->ops[op_index];
    memset(out_run, 0, sizeof(*out_run));
    out_run->op_index = op_index;
    out_run->font_role = op->font_role;
    out_run->font_size = op->param0 > 0.0f ? op->param0 : WUI_TK_FONT_DEFAULT_SIZE_PX;

    wui_tk_str text = wui_tk_scene_op_text(scene, op);
    out_run->label = text;
    if (wui_tk_str_is_empty(text)) {
        return;
    }

    if (!fonts) {
        audit_shape_run_5x7(op, text, out_run);
        return;
    }

    wui_tk_shaped_glyph *glyphs = NULL;
    uint32_t count = 0u;
    wui_tk_text_bounds tb;
    memset(&tb, 0, sizeof(tb));
    wui_tk_arena_mark mark = wui_tk_arena_save(scratch);
    wui_tk_status st = wui_tk_font_shape_run_arena(
        fonts, op->font_role, out_run->font_size,
        wui_tk_vec2f_make(op->bounds.x, op->bounds.y),
        text, op->param1, scratch, &glyphs, &count, &tb);
    if (st != WUI_TK_OK || !glyphs) {
        wui_tk_arena_rewind(scratch, mark);
        audit_shape_run_5x7(op, text, out_run);
        return;
    }

    for (uint32_t i = 0u; i < count; i++) {
        const wui_tk_shaped_glyph *g = &glyphs[i];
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
        out_run->ink = wui_tk_rect2f_union(out_run->ink, ink);
        out_run->visual = wui_tk_rect2f_union(out_run->visual, vis);
        if (is_icon) {
            out_run->icon_visual = wui_tk_rect2f_union(out_run->icon_visual, vis);
            out_run->icon_count++;
        } else {
            out_run->text_visual = wui_tk_rect2f_union(out_run->text_visual, vis);
        }
    }
    wui_tk_arena_rewind(scratch, mark);
}

wui_tk_status wui_tk_audit_centering(
    const wui_tk_scene *scene,
    wui_tk_font_system *fonts,
    float scale,
    wui_tk_arena *arena,
    wui_tk_centering_audit *out_audit) {
    if (!scene || !out_audit) {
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

    wui_tk_arena scratch = {0};
    if (wui_tk_arena_init(&scratch, 32u * 1024u) != WUI_TK_OK) {
        wui_tk_centering_audit_destroy(out_audit);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    size_t shape_cap = 0u;
    size_t run_cap = 0u;
    for (uint32_t i = 0u; i < scene->op_count; i++) {
        uint8_t k = scene->ops[i].kind;
        if (k == WUI_TK_OP_RECT) shape_cap++;
        else if (k == WUI_TK_OP_TEXT_RUN) run_cap++;
    }

    audit_shape *shapes = shape_cap > 0u
        ? (audit_shape *)wui_tk_arena_alloc_zero(&scratch, shape_cap * sizeof(audit_shape), 8u)
        : NULL;
    audit_run *runs = run_cap > 0u
        ? (audit_run *)wui_tk_arena_alloc_zero(&scratch, run_cap * sizeof(audit_run), 8u)
        : NULL;

    size_t shape_count = 0u;
    size_t run_count = 0u;
    for (uint32_t i = 0u; i < scene->op_count; i++) {
        const wui_tk_scene_op *op = &scene->ops[i];
        if (op->kind == WUI_TK_OP_RECT && op->color0.a > 0u &&
            op->bounds.width > 0.0f && op->bounds.height > 0.0f && shapes) {
            shapes[shape_count].op_index = i;
            shapes[shape_count].rect = op->bounds;
            shapes[shape_count].color = op->color0;
            shape_count++;
        } else if (op->kind == WUI_TK_OP_TEXT_RUN && runs) {
            audit_measure_run(scene, i, fonts, &scratch, &runs[run_count]);
            if (!wui_tk_rect2f_is_empty(runs[run_count].ink)) {
                run_count++;
            }
        }
    }

    size_t *run_parent = run_count > 0u
        ? (size_t *)wui_tk_arena_alloc(&scratch, run_count * sizeof(size_t), 8u)
        : NULL;
    for (size_t r = 0u; r < run_count; r++) {
        size_t best = shape_count;
        float best_area = 0.0f;
        for (size_t si = 0u; si < shape_count; si++) {
            const audit_shape *sh = &shapes[si];
            if (sh->op_index >= runs[r].op_index) {
                continue;
            }
            if (sh->rect.height > runs[r].font_size * AUDIT_MAX_PARENT_HEIGHT_IN_FONT_SIZES) {
                continue;
            }
            if (!audit_contains_slack(sh->rect, runs[r].ink, 1.0f)) {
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

    if (shape_count > 0u) {
        out_audit->items = (wui_tk_centering_item *)wui_tk_arena_alloc_zero(
            dst_arena, shape_count * sizeof(wui_tk_centering_item), 8u);
    }

    for (size_t si = 0u; si < shape_count; si++) {
        size_t group_count = 0u;
        float overlap_top = -1e9f;
        float overlap_bot = 1e9f;
        wui_tk_rect2f combined_ink = {0};
        wui_tk_rect2f combined_vis = {0};
        wui_tk_rect2f combined_text_vis = {0};
        wui_tk_rect2f combined_icon_vis = {0};
        uint32_t total_icons = 0u;
        const audit_run *main_run = NULL;
        float min_run_x = 1e9f;
        float max_run_x = -1e9f;

        for (size_t r = 0u; r < run_count; r++) {
            if (run_parent[r] != si) continue;
            const audit_run *ar = &runs[r];
            group_count++;
            if (ar->visual.y > overlap_top) overlap_top = ar->visual.y;
            if (ar->visual.y + ar->visual.height < overlap_bot) overlap_bot = ar->visual.y + ar->visual.height;
            combined_ink = wui_tk_rect2f_union(combined_ink, ar->ink);
            combined_vis = wui_tk_rect2f_union(combined_vis, ar->visual);
            combined_text_vis = wui_tk_rect2f_union(combined_text_vis, ar->text_visual);
            combined_icon_vis = wui_tk_rect2f_union(combined_icon_vis, ar->icon_visual);
            total_icons += ar->icon_count;
            if (!main_run || ar->font_size > main_run->font_size) main_run = ar;
            if (ar->visual.x < min_run_x) min_run_x = ar->visual.x;
            if (ar->visual.x + ar->visual.width > max_run_x) max_run_x = ar->visual.x + ar->visual.width;
        }
        if (group_count == 0u || !main_run) {
            continue;
        }
        if (overlap_top >= overlap_bot) {
            out_audit->multiline_parents++;
            continue;
        }

        wui_tk_centering_item *item = &out_audit->items[out_audit->item_count++];
        item->label = wui_tk_arena_dup_str(dst_arena, main_run->label);
        char wbuf[32];
        int wn = snprintf(wbuf, sizeof(wbuf), "Filled #%02X%02X%02X",
                          shapes[si].color.r, shapes[si].color.g, shapes[si].color.b);
        item->widget = wui_tk_arena_dup_str(dst_arena, wui_tk_str_from(wbuf, wn > 0 ? (size_t)wn : 0u));
        item->font_role = main_run->font_role;
        item->font_size = main_run->font_size;

        bool multi_strip = (group_count > 2u) || (total_icons > 1u);
        bool check_x = !multi_strip && audit_looks_centered_x(shapes[si].rect, combined_vis);

        wui_tk_centering_measurement *m = &item->measurement;
        m->parent = shapes[si].rect;
        m->ink = combined_ink;
        m->visual = combined_vis;
        m->text_visual = combined_text_vis;
        m->icon_visual = combined_icon_vis;
        m->check_x = check_x ? 1u : 0u;

        wui_tk_vec2f pc = wui_tk_rect2f_center(m->parent);
        wui_tk_vec2f vc = wui_tk_rect2f_center(m->visual);
        m->offset_x = vc.x - pc.x;
        m->offset_y = vc.y - pc.y;
        if (!wui_tk_rect2f_is_empty(m->text_visual)) {
            m->text_offset_y = wui_tk_rect2f_center(m->text_visual).y - pc.y;
        }
        if (!wui_tk_rect2f_is_empty(m->icon_visual)) {
            m->icon_offset_y = wui_tk_rect2f_center(m->icon_visual).y - pc.y;
        }

        float verr = fabsf(m->offset_y);
        if (fabsf(m->text_offset_y) > verr) verr = fabsf(m->text_offset_y);
        if (fabsf(m->icon_offset_y) > verr) verr = fabsf(m->icon_offset_y);
        float herr = check_x ? fabsf(m->offset_x) : 0.0f;

        item->vertical_error = verr;
        item->horizontal_error = herr;
        if (verr > out_audit->tolerance.vertical || herr > out_audit->tolerance.horizontal) {
            item->off_center = 1u;
            out_audit->off_center_count++;
        }
    }

    wui_tk_arena_destroy(&scratch);
    return WUI_TK_OK;
}

void wui_tk_centering_audit_destroy(wui_tk_centering_audit *audit) {
    if (!audit) {
        return;
    }
    wui_tk_arena_destroy(&audit->owned_arena);
    memset(audit, 0, sizeof(*audit));
}

wui_tk_status wui_tk_audit_buttons(
    const wui_tk_imm_ctx *imm,
    float scale,
    wui_tk_arena *arena,
    wui_tk_button_size_audit *out_audit) {
    if (!imm || !out_audit) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    memset(out_audit, 0, sizeof(*out_audit));
    float s = (isfinite(scale) && scale > 0.0f) ? scale : 1.0f;
    out_audit->scale = s;
    out_audit->tolerance = 0.5f * s;

    wui_tk_arena *dst_arena = arena;
    if (!dst_arena) {
        wui_tk_status st = wui_tk_arena_init(&out_audit->owned_arena, 16u * 1024u);
        if (st != WUI_TK_OK) {
            return st;
        }
        dst_arena = &out_audit->owned_arena;
    }

    size_t total = 0u;
    const wui_tk_audit_entry *entries = wui_tk_imm_audit_entries(imm, &total);
    size_t btn_count = 0u;
    for (size_t i = 0u; i < total; i++) {
        if (entries[i].kind == WUI_TK_AUDIT_WIDGET_BUTTON ||
            entries[i].kind == WUI_TK_AUDIT_WIDGET_PRIMARY_BUTTON) {
            btn_count++;
        }
    }
    if (btn_count == 0u) {
        return WUI_TK_OK;
    }

    out_audit->buttons = (wui_tk_button_size_item *)wui_tk_arena_alloc_zero(
        dst_arena, btn_count * sizeof(wui_tk_button_size_item), 8u);
    if (!out_audit->buttons) {
        wui_tk_button_size_audit_destroy(out_audit);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    for (size_t i = 0u; i < total; i++) {
        const wui_tk_audit_entry *e = &entries[i];
        if (e->kind != WUI_TK_AUDIT_WIDGET_BUTTON &&
            e->kind != WUI_TK_AUDIT_WIDGET_PRIMARY_BUTTON) {
            continue;
        }
        wui_tk_button_size_item *b = &out_audit->buttons[out_audit->button_count++];
        b->label = wui_tk_arena_dup_str(dst_arena, e->label);
        b->rect = e->rect;
        b->standard_height = e->standard_height;
        b->difference = e->rect.height - e->standard_height;
        b->auto_width = e->auto_width;
        b->auto_height = e->auto_height;
        b->primary = e->primary;
        if (!e->auto_height) {
            out_audit->explicit_count++;
        } else if (e->standard_height > 0.0f && fabsf(b->difference) > out_audit->tolerance) {
            b->mismatched = 1u;
            out_audit->mismatched_count++;
        }
    }
    return WUI_TK_OK;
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
    wui_tk_font_system *fonts,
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

    for (uint32_t i = 0u; i < scene->op_count; i++) {
        const wui_tk_scene_op *op = &scene->ops[i];
        if (op->kind != WUI_TK_OP_TEXT_RUN) {
            continue;
        }
        audit_run run;
        audit_measure_run(scene, i, fonts, &scratch, &run);
        if (wui_tk_rect2f_is_empty(run.visual)) {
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
            if (sh->bounds.height < run.visual.height || sh->bounds.height > row_max) {
                continue;
            }
            wui_tk_vec2f start_pt = wui_tk_vec2f_make(run.visual.x, run.visual.y + run.visual.height * 0.5f);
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
            float top = run.visual.y - surface.y;
            float bot = (surface.y + surface.height) - (run.visual.y + run.visual.height);
            if (fabsf(top - bot) > 2.0f && out_report->item_count < cap) {
                wui_tk_scene_lint_item *it = &out_report->items[out_report->item_count++];
                it->kind = WUI_TK_LINT_V_CENTER;
                it->op_index = (int32_t)i;
                it->other_op_index = -1;
                it->offset = (top - bot) * 0.5f;
                it->text_box = run.visual;
                it->surface = surface;
                it->text = wui_tk_arena_dup_str(dst_arena, run.label);
            }
            float over_r = (run.ink.x + run.ink.width) - (surface.x + surface.width);
            float over_l = surface.x - run.ink.x;
            float over = over_r > over_l ? over_r : over_l;
            if (over > 1.0f && out_report->item_count < cap) {
                wui_tk_scene_lint_item *it = &out_report->items[out_report->item_count++];
                it->kind = WUI_TK_LINT_OVERFLOW;
                it->op_index = (int32_t)i;
                it->other_op_index = -1;
                it->offset = over;
                it->text_box = run.ink;
                it->surface = surface;
                it->text = wui_tk_arena_dup_str(dst_arena, run.label);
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

typedef struct json_buf {
    char *data;
    size_t len;
    size_t cap;
} json_buf;

static void jb_appendf(json_buf *jb, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char tmp[512];
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    size_t add = (size_t)n;
    if (add >= sizeof(tmp)) add = sizeof(tmp) - 1u;
    if (jb->len + add + 1u > jb->cap) {
        size_t next_cap = jb->cap > 0u ? jb->cap * 2u : 1024u;
        while (next_cap < jb->len + add + 1u) next_cap *= 2u;
        char *next = (char *)realloc(jb->data, next_cap);
        if (!next) return;
        jb->data = next;
        jb->cap = next_cap;
    }
    memcpy(jb->data + jb->len, tmp, add);
    jb->len += add;
    jb->data[jb->len] = '\0';
}

static void jb_append_escaped_str(json_buf *jb, wui_tk_str s) {
    jb_appendf(jb, "\"");
    for (size_t i = 0u; i < s.len; i++) {
        unsigned char c = (unsigned char)s.data[i];
        if (c == '"' || c == '\\') {
            jb_appendf(jb, "\\%c", (char)c);
        } else if (c == '\n') {
            jb_appendf(jb, "\\n");
        } else if (c < 0x20u) {
            jb_appendf(jb, "\\u%04x", (unsigned)c);
        } else {
            jb_appendf(jb, "%c", (char)c);
        }
    }
    jb_appendf(jb, "\"");
}

wui_tk_str wui_tk_audit_centering_to_json(
    const wui_tk_centering_audit *audit,
    wui_tk_arena *arena) {
    if (!audit || !arena) {
        return wui_tk_str_from(NULL, 0u);
    }
    json_buf jb = {0};
    jb_appendf(
        &jb,
        "{\n  \"scale\": %.2f,\n  \"verticalTolerance\": %.2f,\n  \"horizontalTolerance\": %.2f,\n"
        "  \"audited\": %zu,\n  \"offCenter\": %zu,\n  \"unpairedRuns\": %u,\n  \"multilineParents\": %u,\n"
        "  \"items\": [\n",
        audit->scale, audit->tolerance.vertical, audit->tolerance.horizontal,
        audit->item_count, audit->off_center_count,
        audit->unpaired_runs, audit->multiline_parents);
    bool first = true;
    for (size_t i = 0u; i < audit->item_count; i++) {
        const wui_tk_centering_item *it = &audit->items[i];
        if (!it->off_center) continue;
        if (!first) jb_appendf(&jb, ",\n");
        first = false;
        jb_appendf(&jb, "    { \"label\": ");
        jb_append_escaped_str(&jb, it->label);
        jb_appendf(&jb, ", \"widget\": ");
        jb_append_escaped_str(&jb, it->widget);
        jb_appendf(&jb, ", \"verticalError\": %.3f, \"horizontalError\": %.3f }",
                   it->vertical_error, it->horizontal_error);
    }
    jb_appendf(&jb, "\n  ]\n}\n");
    wui_tk_str out = wui_tk_arena_dup_str(arena, wui_tk_str_from(jb.data, jb.len));
    free(jb.data);
    return out;
}

wui_tk_str wui_tk_audit_buttons_to_json(
    const wui_tk_button_size_audit *audit,
    wui_tk_arena *arena) {
    if (!audit || !arena) {
        return wui_tk_str_from(NULL, 0u);
    }
    json_buf jb = {0};
    jb_appendf(
        &jb,
        "{\n  \"scale\": %.2f,\n  \"tolerance\": %.2f,\n  \"audited\": %zu,\n"
        "  \"mismatched\": %zu,\n  \"explicit\": %zu,\n  \"items\": [\n",
        audit->scale, audit->tolerance, audit->button_count,
        audit->mismatched_count, audit->explicit_count);
    bool first = true;
    for (size_t i = 0u; i < audit->button_count; i++) {
        const wui_tk_button_size_item *b = &audit->buttons[i];
        if (!b->mismatched) continue;
        if (!first) jb_appendf(&jb, ",\n");
        first = false;
        jb_appendf(&jb, "    { \"label\": ");
        jb_append_escaped_str(&jb, b->label);
        jb_appendf(&jb, ", \"height\": %.2f, \"standardHeight\": %.2f, \"difference\": %.2f }",
                   b->rect.height, b->standard_height, b->difference);
    }
    jb_appendf(&jb, "\n  ]\n}\n");
    wui_tk_str out = wui_tk_arena_dup_str(arena, wui_tk_str_from(jb.data, jb.len));
    free(jb.data);
    return out;
}

wui_tk_str wui_tk_audit_scene_lint_to_json(
    const wui_tk_scene_lint_report *report,
    wui_tk_arena *arena) {
    if (!report || !arena) {
        return wui_tk_str_from(NULL, 0u);
    }
    json_buf jb = {0};
    jb_appendf(&jb, "{\n  \"count\": %zu,\n  \"findings\": [\n", report->item_count);
    for (size_t i = 0u; i < report->item_count; i++) {
        const wui_tk_scene_lint_item *it = &report->items[i];
        const char *kname = it->kind == WUI_TK_LINT_V_CENTER ? "v-center"
            : (it->kind == WUI_TK_LINT_OVERFLOW ? "overflow"
               : (it->kind == WUI_TK_LINT_ROW ? "row" : "invalid-scene"));
        if (i > 0u) jb_appendf(&jb, ",\n");
        jb_appendf(&jb, "    { \"kind\": \"%s\", \"op\": %d, \"offset\": %.2f, \"text\": ",
                   kname, it->op_index, it->offset);
        jb_append_escaped_str(&jb, it->text);
        jb_appendf(&jb, " }");
    }
    jb_appendf(&jb, "\n  ]\n}\n");
    wui_tk_str out = wui_tk_arena_dup_str(arena, wui_tk_str_from(jb.data, jb.len));
    free(jb.data);
    return out;
}
