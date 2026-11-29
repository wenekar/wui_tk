/* CSS stylesheet parser, selector matcher, variable expansion, and palette bridge. */

#include "wui_tk/css.h"

#include "base/grow.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum css_key_kind {
    CSS_KEY_CLASS = 0,
    CSS_KEY_ID = 1,
    CSS_KEY_TAG = 2,
    CSS_KEY_NONE = 3
} css_key_kind;

typedef struct css_var {
    char *name;
    char *value;
    size_t line;
    size_t column;
} css_var;

typedef struct css_var_prop {
    char *prop_name;
    char *value;
    size_t line;
    size_t column;
} css_var_prop;

typedef struct css_class_tok {
    uint32_t offset;
    uint16_t length;
} css_class_tok;

typedef struct css_sel_part {
    uint32_t offset;
    uint32_t class_first;
    uint16_t length;
    uint16_t class_count;
    uint8_t kind;
    uint8_t reserved[3];
} css_sel_part;

#define CSS_PROP_MAX 48u

typedef struct css_rule {
    char *selector;
    uint64_t set_mask;
    uint32_t pseudo;
    uint32_t specificity;
    uint32_t order;
    css_sel_part *parts;
    uint32_t part_count;
    uint32_t part_cap;
    css_class_tok *classes;
    uint32_t class_count;
    uint32_t class_cap;
    css_var_prop *var_props;
    uint32_t var_prop_count;
    uint32_t var_prop_cap;
    wui_tk_css_style style;
} css_rule;

struct wui_tk_css_sheet_impl {
    css_rule *rules;
    uint32_t rule_count;
    uint32_t rule_cap;
    css_var *vars;
    uint32_t var_count;
    uint32_t var_cap;
    uint32_t next_order;
};

/* Property indices stored in css_rule.set_mask (<= 64 properties). */
enum css_prop_idx {
    PROP_WIDTH = 0,
    PROP_HEIGHT,
    PROP_MIN_WIDTH,
    PROP_MIN_HEIGHT,
    PROP_MAX_WIDTH,
    PROP_MAX_HEIGHT,
    PROP_PADDING_TOP,
    PROP_PADDING_RIGHT,
    PROP_PADDING_BOTTOM,
    PROP_PADDING_LEFT,
    PROP_MARGIN_TOP,
    PROP_MARGIN_RIGHT,
    PROP_MARGIN_BOTTOM,
    PROP_MARGIN_LEFT,
    PROP_GAP,
    PROP_BG_COLOR,
    PROP_TEXT_COLOR,
    PROP_BORDER_COLOR,
    PROP_BORDER_WIDTH,
    PROP_BORDER_RADIUS,
    PROP_BORDER_TOP,
    PROP_BORDER_RIGHT,
    PROP_BORDER_BOTTOM,
    PROP_BORDER_LEFT,
    PROP_OPACITY,
    PROP_FLEX_DIRECTION,
    PROP_ALIGN_ITEMS,
    PROP_JUSTIFY_CONTENT,
    PROP_FLEX_WRAP,
    PROP_FLEX_GROW,
    PROP_FLEX_SHRINK,
    PROP_ALIGN_SELF,
    PROP_FONT_SIZE,
    PROP_LINE_HEIGHT,
    PROP_FONT_WEIGHT,
    PROP_FONT_STYLE,
    PROP_FONT_FAMILY,
    PROP_OVERFLOW,
    PROP_POSITION,
    PROP_Z_INDEX,
    PROP_TOP,
    PROP_RIGHT,
    PROP_BOTTOM,
    PROP_LEFT,
    PROP_CURSOR,
    PROP_TRANSITION_DURATION,
    PROP_SHADOW_COLOR,
    PROP_RIPPLE_COLOR
};

static char *css_strdup_n(const char *s, size_t n) {
    char *out = (char *)malloc(n + 1u);
    if (!out) {
        return NULL;
    }
    if (n > 0u && s) {
        memcpy(out, s, n);
    }
    out[n] = '\0';
    return out;
}

static void css_emit_diag(
    wui_tk_css_diagnostic_fn report,
    void *userdata,
    wui_tk_css_diagnostic_kind kind,
    size_t line,
    size_t col,
    const char *prop,
    const char *val) {
    if (!report) {
        return;
    }
    wui_tk_css_diagnostic d;
    d.kind = (uint32_t)kind;
    d.reserved = 0u;
    d.line = line;
    d.column = col;
    d.property = wui_tk_cstr(prop);
    d.value = wui_tk_cstr(val);
    report(&d, userdata);
}

static bool css_parse_hex_color(const char *s, wui_tk_color *out) {
    if (!s || s[0] != '#') {
        return false;
    }
    s++;
    size_t len = 0u;
    while (isxdigit((unsigned char)s[len])) {
        len++;
    }
    if (s[len] != '\0' || (len != 3u && len != 6u && len != 8u)) {
        return false;
    }
    unsigned long v = strtoul(s, NULL, 16);
    if (len == 6u) {
        *out = wui_tk_rgb((uint8_t)((v >> 16) & 0xFFu),
                          (uint8_t)((v >> 8) & 0xFFu),
                          (uint8_t)(v & 0xFFu));
    } else if (len == 8u) {
        *out = wui_tk_rgba((uint8_t)((v >> 24) & 0xFFu),
                           (uint8_t)((v >> 16) & 0xFFu),
                           (uint8_t)((v >> 8) & 0xFFu),
                           (uint8_t)(v & 0xFFu));
    } else {
        uint8_t r = (uint8_t)(((v >> 8) & 0xFu) * 0x11u);
        uint8_t g = (uint8_t)(((v >> 4) & 0xFu) * 0x11u);
        uint8_t b = (uint8_t)((v & 0xFu) * 0x11u);
        *out = wui_tk_rgb(r, g, b);
    }
    return true;
}

static bool css_parse_rgb_color(const char *s, wui_tk_color *out) {
    bool has_alpha = strncmp(s, "rgba(", 5) == 0;
    if (!has_alpha && strncmp(s, "rgb(", 4) != 0) {
        return false;
    }
    const char *p = s + (has_alpha ? 5 : 4);
    int parts[4] = { 0, 0, 0, 255 };
    int count = has_alpha ? 4 : 3;
    for (int i = 0; i < count; i++) {
        while (isspace((unsigned char)*p)) p++;
        char *end = NULL;
        if (i == 3 && strchr(p, '.') != NULL) {
            float af = strtof(p, &end);
            if (end == p || !isfinite(af)) {
                return false;
            }
            parts[3] = (int)(wui_tk_clamp_f(af, 0.0f, 1.0f) * 255.0f + 0.5f);
        } else {
            long v = strtol(p, &end, 10);
            if (end == p || v < 0 || v > 255) {
                return false;
            }
            parts[i] = (int)v;
        }
        p = end;
        while (isspace((unsigned char)*p)) p++;
        if (i + 1 < count) {
            if (*p != ',') {
                return false;
            }
            p++;
        }
    }
    if (*p != ')') {
        return false;
    }
    p++;
    while (isspace((unsigned char)*p)) p++;
    if (*p != '\0') {
        return false;
    }
    *out = wui_tk_rgba((uint8_t)parts[0], (uint8_t)parts[1], (uint8_t)parts[2], (uint8_t)parts[3]);
    return true;
}

static bool css_parse_color(const char *s, wui_tk_color *out) {
    if (!s || !s[0]) {
        return false;
    }
    if (css_parse_hex_color(s, out) || css_parse_rgb_color(s, out)) {
        return true;
    }
    static const struct {
        const char *name;
        uint8_t r;
        uint8_t g;
        uint8_t b;
        uint8_t a;
    } k_named_colors[] = {
        { "transparent", 0u, 0u, 0u, 0u },
        { "white", 255u, 255u, 255u, 255u },
        { "black", 0u, 0u, 0u, 255u },
        { "red", 255u, 0u, 0u, 255u },
        { "green", 0u, 128u, 0u, 255u },
        { "blue", 0u, 0u, 255u, 255u },
        { "gray", 128u, 128u, 128u, 255u },
        { "grey", 128u, 128u, 128u, 255u },
        { "darkgray", 169u, 169u, 169u, 255u },
        { "darkgrey", 169u, 169u, 169u, 255u },
        { "dimgray", 105u, 105u, 105u, 255u },
        { "dimgrey", 105u, 105u, 105u, 255u },
        { "lightgray", 211u, 211u, 211u, 255u },
        { "lightgrey", 211u, 211u, 211u, 255u },
        { "silver", 192u, 192u, 192u, 255u }
    };
    for (size_t i = 0u; i < sizeof(k_named_colors) / sizeof(k_named_colors[0]); i++) {
        if (strcmp(s, k_named_colors[i].name) == 0) {
            *out = wui_tk_rgba(
                k_named_colors[i].r, k_named_colors[i].g, k_named_colors[i].b, k_named_colors[i].a);
            return true;
        }
    }
    return false;
}

static wui_tk_css_value css_parse_value(const char *s) {
    while (isspace((unsigned char)*s)) s++;
    if (strcmp(s, "auto") == 0 || strcmp(s, "fit") == 0) {
        return wui_tk_css_val(0.0f, WUI_TK_CSS_UNIT_AUTO);
    }
    if (strcmp(s, "grow") == 0) {
        return wui_tk_css_val(0.0f, WUI_TK_CSS_UNIT_GROW);
    }
    char *end = NULL;
    float val = strtof(s, &end);
    if (!end || end == s || !isfinite(val)) {
        return wui_tk_css_val(0.0f, WUI_TK_CSS_UNIT_NONE);
    }
    while (isspace((unsigned char)*end)) end++;
    if (*end == '\0' || strcmp(end, "px") == 0) {
        return wui_tk_css_val(val, WUI_TK_CSS_UNIT_PX);
    }
    if (strcmp(end, "%") == 0) {
        return wui_tk_css_val(val, WUI_TK_CSS_UNIT_PERCENT);
    }
    if (strcmp(end, "em") == 0) {
        return wui_tk_css_val(val, WUI_TK_CSS_UNIT_EM);
    }
    if (strcmp(end, "rem") == 0) {
        return wui_tk_css_val(val, WUI_TK_CSS_UNIT_REM);
    }
    if (strcmp(end, "ch") == 0) {
        return wui_tk_css_val(val, WUI_TK_CSS_UNIT_CH);
    }
    return wui_tk_css_val(0.0f, WUI_TK_CSS_UNIT_NONE);
}

static const char *css_lookup_var(const struct wui_tk_css_sheet_impl *sh, const char *name) {
    if (!sh || !name) {
        return NULL;
    }
    for (uint32_t i = sh->var_count; i > 0u; i--) {
        if (strcmp(sh->vars[i - 1u].name, name) == 0) {
            return sh->vars[i - 1u].value;
        }
    }
    return NULL;
}

static bool css_set_var(
    struct wui_tk_css_sheet_impl *sh,
    const char *name,
    const char *value,
    size_t line,
    size_t col) {
    for (uint32_t i = 0u; i < sh->var_count; i++) {
        if (strcmp(sh->vars[i].name, name) == 0) {
            char *copy = css_strdup_n(value, strlen(value));
            if (!copy) {
                return false;
            }
            free(sh->vars[i].value);
            sh->vars[i].value = copy;
            sh->vars[i].line = line;
            sh->vars[i].column = col;
            return true;
        }
    }
    if (!WUI_TK_GROW(sh->vars, sh->var_cap, sh->var_count + 1u)) {
        return false;
    }
    css_var *v = &sh->vars[sh->var_count++];
    v->name = css_strdup_n(name, strlen(name));
    v->value = css_strdup_n(value, strlen(value));
    v->line = line;
    v->column = col;
    if (!v->name || !v->value) {
        free(v->name);
        free(v->value);
        sh->var_count--;
        return false;
    }
    return true;
}

static bool css_expand_vars(
    const struct wui_tk_css_sheet_impl *sh,
    const char *in,
    char *out,
    size_t out_cap,
    int depth) {
    if (!in || depth > 8) {
        return false;
    }
    size_t oi = 0u;
    const char *p = in;
    while (*p) {
        if (strncmp(p, "var(", 4) == 0) {
            const char *start = p + 4;
            while (isspace((unsigned char)*start)) start++;
            const char *comma = NULL;
            const char *close = start;
            int paren = 1;
            while (*close && paren > 0) {
                if (*close == '(') paren++;
                else if (*close == ')') paren--;
                else if (*close == ',' && paren == 1 && !comma) comma = close;
                if (paren > 0) close++;
            }
            if (paren != 0) {
                return false;
            }
            const char *name_end = comma ? comma : close;
            while (name_end > start && isspace((unsigned char)name_end[-1])) name_end--;
            char name_buf[128];
            size_t nlen = (size_t)(name_end - start);
            if (nlen == 0u || nlen >= sizeof(name_buf)) {
                return false;
            }
            memcpy(name_buf, start, nlen);
            name_buf[nlen] = '\0';

            const char *resolved = css_lookup_var(sh, name_buf);
            char fallback_buf[256];
            if (!resolved && comma) {
                const char *fb = comma + 1;
                while (isspace((unsigned char)*fb)) fb++;
                const char *fb_end = close;
                while (fb_end > fb && isspace((unsigned char)fb_end[-1])) fb_end--;
                size_t flen = (size_t)(fb_end - fb);
                if (flen < sizeof(fallback_buf)) {
                    memcpy(fallback_buf, fb, flen);
                    fallback_buf[flen] = '\0';
                    resolved = fallback_buf;
                }
            }
            if (!resolved) {
                return false;
            }
            char nested[512];
            if (!css_expand_vars(sh, resolved, nested, sizeof(nested), depth + 1)) {
                return false;
            }
            size_t rlen = strlen(nested);
            if (oi + rlen >= out_cap) {
                return false;
            }
            memcpy(out + oi, nested, rlen);
            oi += rlen;
            p = close + 1;
        } else {
            if (oi + 1u >= out_cap) {
                return false;
            }
            out[oi++] = *p++;
        }
    }
    out[oi] = '\0';
    return true;
}

static bool css_apply_box_values(
    wui_tk_css_box *box,
    uint64_t *mask,
    int prop_base,
    const char *val) {
    char copy[256];
    size_t vlen = strlen(val);
    if (vlen >= sizeof(copy)) {
        return false;
    }
    memcpy(copy, val, vlen + 1u);

    wui_tk_css_value vals[4];
    int count = 0;
    char *p = copy;
    while (*p && count < 4) {
        while (isspace((unsigned char)*p)) p++;
        if (!*p) break;
        char *tok = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        if (*p) *p++ = '\0';
        wui_tk_css_value cv = css_parse_value(tok);
        if (cv.unit == WUI_TK_CSS_UNIT_NONE) {
            return false;
        }
        vals[count++] = cv;
    }
    if (count == 0) {
        return false;
    }
    if (count == 1) {
        vals[1] = vals[2] = vals[3] = vals[0];
    } else if (count == 2) {
        vals[2] = vals[0];
        vals[3] = vals[1];
    } else if (count == 3) {
        vals[3] = vals[1];
    }
    for (int i = 0; i < 4; i++) {
        box->edges[i] = vals[i];
        *mask |= (UINT64_C(1) << (prop_base + i));
    }
    return true;
}

static bool css_apply_declaration(
    css_rule *rule,
    const char *prop,
    const char *val,
    wui_tk_css_diagnostic_fn report,
    void *userdata,
    size_t line,
    size_t col) {
    wui_tk_css_style *st = &rule->style;
    wui_tk_color c;
    wui_tk_css_value cv;

    if (strcmp(prop, "width") == 0) {
        cv = css_parse_value(val);
        if (cv.unit == WUI_TK_CSS_UNIT_NONE) goto bad_val;
        st->width = cv;
        rule->set_mask |= (UINT64_C(1) << PROP_WIDTH);
    } else if (strcmp(prop, "height") == 0) {
        cv = css_parse_value(val);
        if (cv.unit == WUI_TK_CSS_UNIT_NONE) goto bad_val;
        st->height = cv;
        rule->set_mask |= (UINT64_C(1) << PROP_HEIGHT);
    } else if (strcmp(prop, "min-width") == 0) {
        cv = css_parse_value(val);
        if (cv.unit == WUI_TK_CSS_UNIT_NONE) goto bad_val;
        st->min_width = cv;
        rule->set_mask |= (UINT64_C(1) << PROP_MIN_WIDTH);
    } else if (strcmp(prop, "min-height") == 0) {
        cv = css_parse_value(val);
        if (cv.unit == WUI_TK_CSS_UNIT_NONE) goto bad_val;
        st->min_height = cv;
        rule->set_mask |= (UINT64_C(1) << PROP_MIN_HEIGHT);
    } else if (strcmp(prop, "max-width") == 0) {
        cv = css_parse_value(val);
        if (cv.unit == WUI_TK_CSS_UNIT_NONE) goto bad_val;
        st->max_width = cv;
        rule->set_mask |= (UINT64_C(1) << PROP_MAX_WIDTH);
    } else if (strcmp(prop, "max-height") == 0) {
        cv = css_parse_value(val);
        if (cv.unit == WUI_TK_CSS_UNIT_NONE) goto bad_val;
        st->max_height = cv;
        rule->set_mask |= (UINT64_C(1) << PROP_MAX_HEIGHT);
    } else if (strcmp(prop, "padding") == 0) {
        if (!css_apply_box_values(&st->padding, &rule->set_mask, PROP_PADDING_TOP, val)) goto bad_val;
    } else if (strcmp(prop, "padding-top") == 0) {
        cv = css_parse_value(val);
        if (cv.unit == WUI_TK_CSS_UNIT_NONE) goto bad_val;
        st->padding.edges[0] = cv;
        rule->set_mask |= (UINT64_C(1) << PROP_PADDING_TOP);
    } else if (strcmp(prop, "padding-right") == 0) {
        cv = css_parse_value(val);
        if (cv.unit == WUI_TK_CSS_UNIT_NONE) goto bad_val;
        st->padding.edges[1] = cv;
        rule->set_mask |= (UINT64_C(1) << PROP_PADDING_RIGHT);
    } else if (strcmp(prop, "padding-bottom") == 0) {
        cv = css_parse_value(val);
        if (cv.unit == WUI_TK_CSS_UNIT_NONE) goto bad_val;
        st->padding.edges[2] = cv;
        rule->set_mask |= (UINT64_C(1) << PROP_PADDING_BOTTOM);
    } else if (strcmp(prop, "padding-left") == 0) {
        cv = css_parse_value(val);
        if (cv.unit == WUI_TK_CSS_UNIT_NONE) goto bad_val;
        st->padding.edges[3] = cv;
        rule->set_mask |= (UINT64_C(1) << PROP_PADDING_LEFT);
    } else if (strcmp(prop, "margin") == 0) {
        if (!css_apply_box_values(&st->margin, &rule->set_mask, PROP_MARGIN_TOP, val)) goto bad_val;
    } else if (strcmp(prop, "margin-top") == 0) {
        cv = css_parse_value(val);
        if (cv.unit == WUI_TK_CSS_UNIT_NONE) goto bad_val;
        st->margin.edges[0] = cv;
        rule->set_mask |= (UINT64_C(1) << PROP_MARGIN_TOP);
    } else if (strcmp(prop, "margin-right") == 0) {
        cv = css_parse_value(val);
        if (cv.unit == WUI_TK_CSS_UNIT_NONE) goto bad_val;
        st->margin.edges[1] = cv;
        rule->set_mask |= (UINT64_C(1) << PROP_MARGIN_RIGHT);
    } else if (strcmp(prop, "margin-bottom") == 0) {
        cv = css_parse_value(val);
        if (cv.unit == WUI_TK_CSS_UNIT_NONE) goto bad_val;
        st->margin.edges[2] = cv;
        rule->set_mask |= (UINT64_C(1) << PROP_MARGIN_BOTTOM);
    } else if (strcmp(prop, "margin-left") == 0) {
        cv = css_parse_value(val);
        if (cv.unit == WUI_TK_CSS_UNIT_NONE) goto bad_val;
        st->margin.edges[3] = cv;
        rule->set_mask |= (UINT64_C(1) << PROP_MARGIN_LEFT);
    } else if (strcmp(prop, "gap") == 0) {
        cv = css_parse_value(val);
        if (cv.unit == WUI_TK_CSS_UNIT_NONE) goto bad_val;
        st->gap = cv;
        rule->set_mask |= (UINT64_C(1) << PROP_GAP);
    } else if (strcmp(prop, "background") == 0 || strcmp(prop, "background-color") == 0) {
        if (!css_parse_color(val, &c)) goto bad_val;
        st->bg_color = c;
        st->has_flags |= WUI_TK_CSS_HAS_BG_COLOR;
        rule->set_mask |= (UINT64_C(1) << PROP_BG_COLOR);
    } else if (strcmp(prop, "color") == 0) {
        if (!css_parse_color(val, &c)) goto bad_val;
        st->text_color = c;
        st->has_flags |= WUI_TK_CSS_HAS_TEXT_COLOR;
        rule->set_mask |= (UINT64_C(1) << PROP_TEXT_COLOR);
    } else if (strcmp(prop, "border-color") == 0) {
        if (!css_parse_color(val, &c)) goto bad_val;
        st->border_color = c;
        st->has_flags |= WUI_TK_CSS_HAS_BORDER_COLOR;
        rule->set_mask |= (UINT64_C(1) << PROP_BORDER_COLOR);
    } else if (strcmp(prop, "border-width") == 0) {
        cv = css_parse_value(val);
        if (cv.unit == WUI_TK_CSS_UNIT_NONE) goto bad_val;
        st->border_width = cv;
        rule->set_mask |= (UINT64_C(1) << PROP_BORDER_WIDTH);
    } else if (strcmp(prop, "border-radius") == 0) {
        cv = css_parse_value(val);
        if (cv.unit == WUI_TK_CSS_UNIT_NONE) goto bad_val;
        st->border_radius = cv;
        rule->set_mask |= (UINT64_C(1) << PROP_BORDER_RADIUS);
    } else if (strcmp(prop, "opacity") == 0) {
        char *end = NULL;
        float op = strtof(val, &end);
        if (!end || end == val || !isfinite(op)) goto bad_val;
        st->opacity = wui_tk_clamp_f(op, 0.0f, 1.0f);
        st->has_flags |= WUI_TK_CSS_HAS_OPACITY;
        rule->set_mask |= (UINT64_C(1) << PROP_OPACITY);
    } else if (strcmp(prop, "flex-direction") == 0) {
        if (strcmp(val, "row") == 0) st->flex_direction = WUI_TK_CSS_FLEX_ROW;
        else if (strcmp(val, "column") == 0) st->flex_direction = WUI_TK_CSS_FLEX_COLUMN;
        else goto bad_val;
        st->has_flags |= WUI_TK_CSS_HAS_FLEX_DIRECTION;
        rule->set_mask |= (UINT64_C(1) << PROP_FLEX_DIRECTION);
    } else if (strcmp(prop, "align-items") == 0) {
        if (strcmp(val, "stretch") == 0) st->align_items = WUI_TK_CSS_ALIGN_STRETCH;
        else if (strcmp(val, "start") == 0 || strcmp(val, "flex-start") == 0) st->align_items = WUI_TK_CSS_ALIGN_START;
        else if (strcmp(val, "center") == 0) st->align_items = WUI_TK_CSS_ALIGN_CENTER;
        else if (strcmp(val, "end") == 0 || strcmp(val, "flex-end") == 0) st->align_items = WUI_TK_CSS_ALIGN_END;
        else goto bad_val;
        st->has_flags |= WUI_TK_CSS_HAS_ALIGN_ITEMS;
        rule->set_mask |= (UINT64_C(1) << PROP_ALIGN_ITEMS);
    } else if (strcmp(prop, "justify-content") == 0) {
        if (strcmp(val, "start") == 0 || strcmp(val, "flex-start") == 0) st->justify_content = WUI_TK_CSS_JUSTIFY_START;
        else if (strcmp(val, "center") == 0) st->justify_content = WUI_TK_CSS_JUSTIFY_CENTER;
        else if (strcmp(val, "end") == 0 || strcmp(val, "flex-end") == 0) st->justify_content = WUI_TK_CSS_JUSTIFY_END;
        else if (strcmp(val, "space-between") == 0) st->justify_content = WUI_TK_CSS_JUSTIFY_SPACE_BETWEEN;
        else if (strcmp(val, "space-around") == 0) st->justify_content = WUI_TK_CSS_JUSTIFY_SPACE_AROUND;
        else if (strcmp(val, "space-evenly") == 0) st->justify_content = WUI_TK_CSS_JUSTIFY_SPACE_EVENLY;
        else goto bad_val;
        st->has_flags |= WUI_TK_CSS_HAS_JUSTIFY_CONTENT;
        rule->set_mask |= (UINT64_C(1) << PROP_JUSTIFY_CONTENT);
    } else if (strcmp(prop, "flex-wrap") == 0) {
        if (strcmp(val, "nowrap") == 0) st->flex_wrap = WUI_TK_CSS_WRAP_NONE;
        else if (strcmp(val, "wrap") == 0) st->flex_wrap = WUI_TK_CSS_WRAP_WRAP;
        else if (strcmp(val, "wrap-reverse") == 0) st->flex_wrap = WUI_TK_CSS_WRAP_REVERSE;
        else goto bad_val;
        st->has_flags |= WUI_TK_CSS_HAS_FLEX_WRAP;
        rule->set_mask |= (UINT64_C(1) << PROP_FLEX_WRAP);
    } else if (strcmp(prop, "flex-grow") == 0) {
        char *end = NULL;
        float g = strtof(val, &end);
        if (!end || end == val || !isfinite(g) || g < 0.0f) goto bad_val;
        st->flex_grow = g;
        st->has_flags |= WUI_TK_CSS_HAS_FLEX_GROW;
        rule->set_mask |= (UINT64_C(1) << PROP_FLEX_GROW);
    } else if (strcmp(prop, "flex-shrink") == 0) {
        char *end = NULL;
        float sh = strtof(val, &end);
        if (!end || end == val || !isfinite(sh) || sh < 0.0f) goto bad_val;
        st->flex_shrink = sh;
        st->has_flags |= WUI_TK_CSS_HAS_FLEX_SHRINK;
        rule->set_mask |= (UINT64_C(1) << PROP_FLEX_SHRINK);
    } else if (strcmp(prop, "align-self") == 0) {
        if (strcmp(val, "stretch") == 0) st->align_self = WUI_TK_CSS_ALIGN_STRETCH;
        else if (strcmp(val, "start") == 0 || strcmp(val, "flex-start") == 0) st->align_self = WUI_TK_CSS_ALIGN_START;
        else if (strcmp(val, "center") == 0) st->align_self = WUI_TK_CSS_ALIGN_CENTER;
        else if (strcmp(val, "end") == 0 || strcmp(val, "flex-end") == 0) st->align_self = WUI_TK_CSS_ALIGN_END;
        else goto bad_val;
        st->has_flags |= WUI_TK_CSS_HAS_ALIGN_SELF;
        rule->set_mask |= (UINT64_C(1) << PROP_ALIGN_SELF);
    } else if (strcmp(prop, "font-size") == 0) {
        cv = css_parse_value(val);
        if (cv.unit == WUI_TK_CSS_UNIT_NONE) goto bad_val;
        st->font_size = cv;
        st->has_flags |= WUI_TK_CSS_HAS_FONT_SIZE;
        rule->set_mask |= (UINT64_C(1) << PROP_FONT_SIZE);
    } else if (strcmp(prop, "line-height") == 0) {
        if (strcmp(val, "normal") == 0) {
            st->line_height = wui_tk_css_val(0.0f, WUI_TK_CSS_UNIT_AUTO);
        } else {
            cv = css_parse_value(val);
            if (cv.unit == WUI_TK_CSS_UNIT_NONE) goto bad_val;
            st->line_height = cv;
        }
        st->has_flags |= WUI_TK_CSS_HAS_LINE_HEIGHT;
        rule->set_mask |= (UINT64_C(1) << PROP_LINE_HEIGHT);
    } else if (strcmp(prop, "font-weight") == 0) {
        if (strcmp(val, "bold") == 0) st->font_weight = 700;
        else if (strcmp(val, "normal") == 0) st->font_weight = 400;
        else {
            char *end = NULL;
            long w = strtol(val, &end, 10);
            if (!end || end == val || w <= 0) goto bad_val;
            st->font_weight = (int32_t)w;
        }
        st->has_flags |= WUI_TK_CSS_HAS_FONT_WEIGHT;
        rule->set_mask |= (UINT64_C(1) << PROP_FONT_WEIGHT);
    } else if (strcmp(prop, "overflow") == 0) {
        if (strcmp(val, "visible") == 0) st->overflow = WUI_TK_CSS_OVERFLOW_VISIBLE;
        else if (strcmp(val, "hidden") == 0) st->overflow = WUI_TK_CSS_OVERFLOW_HIDDEN;
        else if (strcmp(val, "clip") == 0) st->overflow = WUI_TK_CSS_OVERFLOW_CLIP;
        else if (strcmp(val, "scroll") == 0) st->overflow = WUI_TK_CSS_OVERFLOW_SCROLL;
        else if (strcmp(val, "auto") == 0) st->overflow = WUI_TK_CSS_OVERFLOW_AUTO;
        else goto bad_val;
        st->has_flags |= WUI_TK_CSS_HAS_OVERFLOW;
        rule->set_mask |= (UINT64_C(1) << PROP_OVERFLOW);
    } else if (strcmp(prop, "position") == 0) {
        if (strcmp(val, "static") == 0) st->position = WUI_TK_CSS_POSITION_STATIC;
        else if (strcmp(val, "relative") == 0) st->position = WUI_TK_CSS_POSITION_RELATIVE;
        else if (strcmp(val, "absolute") == 0) st->position = WUI_TK_CSS_POSITION_ABSOLUTE;
        else goto bad_val;
        st->has_flags |= WUI_TK_CSS_HAS_POSITION;
        rule->set_mask |= (UINT64_C(1) << PROP_POSITION);
    } else if (strcmp(prop, "z-index") == 0) {
        char *end = NULL;
        long z = strtol(val, &end, 10);
        if (!end || end == val) goto bad_val;
        st->z_index = (int32_t)z;
        st->has_flags |= WUI_TK_CSS_HAS_Z_INDEX;
        rule->set_mask |= (UINT64_C(1) << PROP_Z_INDEX);
    } else if (strcmp(prop, "cursor") == 0) {
        if (strcmp(val, "pointer") == 0) st->cursor = WUI_TK_CURSOR_HAND;
        else if (strcmp(val, "text") == 0) st->cursor = WUI_TK_CURSOR_TEXT_INPUT;
        else if (strcmp(val, "ew-resize") == 0) st->cursor = WUI_TK_CURSOR_RESIZE_EW;
        else if (strcmp(val, "ns-resize") == 0) st->cursor = WUI_TK_CURSOR_RESIZE_NS;
        else st->cursor = WUI_TK_CURSOR_ARROW;
        st->has_flags |= WUI_TK_CSS_HAS_CURSOR;
        rule->set_mask |= (UINT64_C(1) << PROP_CURSOR);
    } else if (strcmp(prop, "transition-duration") == 0) {
        char *end = NULL;
        float t = strtof(val, &end);
        if (!end || end == val || !isfinite(t) || t < 0.0f) goto bad_val;
        if (strcmp(end, "ms") == 0) t /= 1000.0f;
        st->transition_duration = t;
        st->has_flags |= WUI_TK_CSS_HAS_TRANSITION_DURATION;
        rule->set_mask |= (UINT64_C(1) << PROP_TRANSITION_DURATION);
    } else {
        css_emit_diag(report, userdata, WUI_TK_CSS_DIAG_UNKNOWN_PROPERTY, line, col, prop, val);
        return false;
    }
    return true;

bad_val:
    css_emit_diag(report, userdata, WUI_TK_CSS_DIAG_INVALID_VALUE, line, col, prop, val);
    return false;
}

static bool css_compile_rule_selector(css_rule *rule, const char *sel_raw) {
    char buf[256];
    size_t len = strlen(sel_raw);
    if (len == 0u || len >= sizeof(buf)) {
        return false;
    }
    memcpy(buf, sel_raw, len + 1u);

    /* Extract trailing pseudo-classes (:hover, :active, :focus, :disabled, :checked). */
    for (;;) {
        char *colon = strrchr(buf, ':');
        if (!colon) break;
        if (strcmp(colon, ":hover") == 0) rule->pseudo |= WUI_TK_CSS_PSEUDO_HOVER;
        else if (strcmp(colon, ":active") == 0) rule->pseudo |= WUI_TK_CSS_PSEUDO_ACTIVE;
        else if (strcmp(colon, ":focus") == 0) rule->pseudo |= WUI_TK_CSS_PSEUDO_FOCUS;
        else if (strcmp(colon, ":disabled") == 0) rule->pseudo |= WUI_TK_CSS_PSEUDO_DISABLED;
        else if (strcmp(colon, ":checked") == 0) rule->pseudo |= WUI_TK_CSS_PSEUDO_CHECKED;
        else break;
        *colon = '\0';
    }

    rule->selector = css_strdup_n(buf, strlen(buf));
    if (!rule->selector) {
        return false;
    }

    uint32_t spec_id = 0u;
    uint32_t spec_cls = 0u;
    uint32_t spec_tag = 0u;
    if (rule->pseudo != 0u) {
        for (uint32_t b = 0u; b < 5u; b++) {
            if ((rule->pseudo & (1u << b)) != 0u) spec_cls++;
        }
    }

    const char *p = rule->selector;
    while (*p) {
        while (isspace((unsigned char)*p)) p++;
        if (!*p) break;
        const char *comp_start = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        const char *comp_end = p;

        if (!WUI_TK_GROW(rule->parts, rule->part_cap, rule->part_count + 1u)) {
            return false;
        }
        css_sel_part *part = &rule->parts[rule->part_count++];
        memset(part, 0, sizeof(*part));
        part->offset = (uint32_t)(comp_start - rule->selector);
        part->length = (uint16_t)(comp_end - comp_start);
        part->class_first = rule->class_count;

        const char *s = comp_start;
        if (*s == '*') {
            part->kind = CSS_KEY_TAG;
            part->length = 0u;
            s++;
        } else if (*s != '.' && *s != '#') {
            part->kind = CSS_KEY_TAG;
            const char *t_start = s;
            while (s < comp_end && *s != '.' && *s != '#') s++;
            part->offset = (uint32_t)(t_start - rule->selector);
            part->length = (uint16_t)(s - t_start);
            spec_tag++;
        } else if (*s == '#') {
            part->kind = CSS_KEY_ID;
            s++;
            const char *id_start = s;
            while (s < comp_end && *s != '.' && *s != '#') s++;
            part->offset = (uint32_t)(id_start - rule->selector);
            part->length = (uint16_t)(s - id_start);
            spec_id++;
        } else {
            part->kind = CSS_KEY_CLASS;
        }

        while (s < comp_end) {
            if (*s == '.') {
                s++;
                const char *c_start = s;
                while (s < comp_end && *s != '.' && *s != '#') s++;
                if (s > c_start) {
                    if (!WUI_TK_GROW(rule->classes, rule->class_cap, rule->class_count + 1u)) {
                        return false;
                    }
                    css_class_tok *ct = &rule->classes[rule->class_count++];
                    ct->offset = (uint32_t)(c_start - rule->selector);
                    ct->length = (uint16_t)(s - c_start);
                    part->class_count++;
                    spec_cls++;
                }
            } else {
                s++;
            }
        }
    }

    rule->specificity = (spec_id << 16) | (spec_cls << 8) | spec_tag;
    return rule->part_count > 0u;
}

static void css_rule_destroy(css_rule *r) {
    free(r->selector);
    free(r->parts);
    free(r->classes);
    for (uint32_t i = 0u; i < r->var_prop_count; i++) {
        free(r->var_props[i].prop_name);
        free(r->var_props[i].value);
    }
    free(r->var_props);
}

static bool css_ensure_sheet(wui_tk_css_sheet *sheet) {
    if (!sheet) {
        return false;
    }
    if (sheet->impl) {
        return true;
    }
    sheet->impl = (struct wui_tk_css_sheet_impl *)calloc(1u, sizeof(*sheet->impl));
    return sheet->impl != NULL;
}

void wui_tk_css_sheet_destroy(wui_tk_css_sheet *sheet) {
    if (!sheet || !sheet->impl) {
        return;
    }
    wui_tk_css_sheet_clear(sheet);
    free(sheet->impl->rules);
    free(sheet->impl->vars);
    free(sheet->impl);
    sheet->impl = NULL;
}

void wui_tk_css_sheet_clear(wui_tk_css_sheet *sheet) {
    if (!sheet || !sheet->impl) {
        return;
    }
    struct wui_tk_css_sheet_impl *sh = sheet->impl;
    for (uint32_t i = 0u; i < sh->rule_count; i++) {
        css_rule_destroy(&sh->rules[i]);
    }
    sh->rule_count = 0u;
    for (uint32_t i = 0u; i < sh->var_count; i++) {
        free(sh->vars[i].name);
        free(sh->vars[i].value);
    }
    sh->var_count = 0u;
    sh->next_order = 0u;
}

static wui_tk_status css_parse_internal(
    wui_tk_css_sheet *sheet,
    wui_tk_str css_text,
    bool deferred,
    wui_tk_css_diagnostic_fn report,
    void *userdata) {
    if (!sheet) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (!css_ensure_sheet(sheet)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (wui_tk_str_is_empty(css_text)) {
        return WUI_TK_OK;
    }

    char *buf = css_strdup_n(css_text.data, css_text.len);
    if (!buf) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    struct wui_tk_css_sheet_impl *sh = sheet->impl;
    const char *p = buf;
    size_t line = 1u;

    while (*p) {
        while (*p) {
            if (*p == '\n') { line++; p++; }
            else if (isspace((unsigned char)*p)) { p++; }
            else if (*p == '/' && p[1] == '*') {
                p += 2;
                while (*p && !(p[0] == '*' && p[1] == '/')) {
                    if (*p == '\n') line++;
                    p++;
                }
                if (*p) p += 2;
            } else {
                break;
            }
        }
        if (!*p) break;

        const char *sel_start = p;
        size_t sel_line = line;
        while (*p && *p != '{') {
            if (*p == '\n') line++;
            p++;
        }
        if (*p != '{') {
            css_emit_diag(report, userdata, WUI_TK_CSS_DIAG_INVALID_SYNTAX, sel_line, 1u, "", "");
            break;
        }
        const char *sel_end = p;
        p++; /* skip '{' */

        const char *body_start = p;
        while (*p && *p != '}') {
            if (*p == '\n') line++;
            p++;
        }
        if (*p != '}') {
            css_emit_diag(report, userdata, WUI_TK_CSS_DIAG_INVALID_SYNTAX, line, 1u, "", "");
            break;
        }
        const char *body_end = p;
        p++; /* skip '}' */

        /* Split comma-separated selectors. */
        const char *sp = sel_start;
        while (sp < sel_end) {
            const char *comma = sp;
            while (comma < sel_end && *comma != ',') comma++;
            const char *s0 = sp;
            const char *s1 = comma;
            while (s0 < s1 && isspace((unsigned char)*s0)) s0++;
            while (s1 > s0 && isspace((unsigned char)s1[-1])) s1--;

            bool is_root = ((size_t)(s1 - s0) == 5u && strncmp(s0, ":root", 5) == 0);
            css_rule *target_rule = NULL;
            if (!is_root && s1 > s0) {
                char sel_copy[256];
                size_t slen = (size_t)(s1 - s0);
                if (slen < sizeof(sel_copy)) {
                    memcpy(sel_copy, s0, slen);
                    sel_copy[slen] = '\0';
                    if (!WUI_TK_GROW(sh->rules, sh->rule_cap, sh->rule_count + 1u)) {
                        free(buf);
                        return WUI_TK_ERR_OUT_OF_MEMORY;
                    }
                    target_rule = &sh->rules[sh->rule_count];
                    memset(target_rule, 0, sizeof(*target_rule));
                    target_rule->order = sh->next_order++;
                    if (css_compile_rule_selector(target_rule, sel_copy)) {
                        sh->rule_count++;
                    } else {
                        css_rule_destroy(target_rule);
                        target_rule = NULL;
                    }
                }
            }

            /* Parse declarations inside { ... } for this selector. */
            const char *dp = body_start;
            size_t dline = sel_line;
            while (dp < body_end) {
                while (dp < body_end && (isspace((unsigned char)*dp) || *dp == ';')) {
                    if (*dp == '\n') dline++;
                    dp++;
                }
                if (dp < body_end && dp[0] == '/' && dp[1] == '*') {
                    dp += 2;
                    while (dp < body_end && !(dp[0] == '*' && dp[1] == '/')) {
                        if (*dp == '\n') dline++;
                        dp++;
                    }
                    if (dp < body_end) dp += 2;
                    continue;
                }
                if (dp >= body_end) break;

                const char *prop_start = dp;
                while (dp < body_end && *dp != ':' && *dp != ';') dp++;
                if (dp >= body_end || *dp != ':') {
                    while (dp < body_end && *dp != ';') dp++;
                    continue;
                }
                const char *prop_end = dp;
                dp++; /* skip ':' */
                const char *val_start = dp;
                while (dp < body_end && *dp != ';') dp++;
                const char *val_end = dp;
                if (dp < body_end && *dp == ';') dp++;

                while (prop_start < prop_end && isspace((unsigned char)*prop_start)) prop_start++;
                while (prop_end > prop_start && isspace((unsigned char)prop_end[-1])) prop_end--;
                while (val_start < val_end && isspace((unsigned char)*val_start)) val_start++;
                while (val_end > val_start && isspace((unsigned char)val_end[-1])) val_end--;

                char prop_buf[128];
                char val_buf[512];
                size_t plen = (size_t)(prop_end - prop_start);
                size_t vlen = (size_t)(val_end - val_start);
                if (plen == 0u || plen >= sizeof(prop_buf) || vlen >= sizeof(val_buf)) {
                    continue;
                }
                memcpy(prop_buf, prop_start, plen);
                prop_buf[plen] = '\0';
                memcpy(val_buf, val_start, vlen);
                val_buf[vlen] = '\0';

                if (is_root && strncmp(prop_buf, "--", 2) == 0) {
                    (void)css_set_var(sh, prop_buf, val_buf, dline, 1u);
                } else if (target_rule) {
                    if (strstr(val_buf, "var(") != NULL) {
                        char expanded[512];
                        if (!deferred && css_expand_vars(sh, val_buf, expanded, sizeof(expanded), 0)) {
                            (void)css_apply_declaration(target_rule, prop_buf, expanded, report, userdata, dline, 1u);
                        } else if (WUI_TK_GROW(target_rule->var_props, target_rule->var_prop_cap,
                                               target_rule->var_prop_count + 1u)) {
                            css_var_prop *vp = &target_rule->var_props[target_rule->var_prop_count++];
                            vp->prop_name = css_strdup_n(prop_buf, plen);
                            vp->value = css_strdup_n(val_buf, vlen);
                            vp->line = dline;
                            vp->column = 1u;
                        }
                    } else {
                        (void)css_apply_declaration(target_rule, prop_buf, val_buf, report, userdata, dline, 1u);
                    }
                }
            }

            sp = comma < sel_end ? comma + 1 : sel_end;
        }
    }

    free(buf);
    return WUI_TK_OK;
}

wui_tk_status wui_tk_css_parse_with_diagnostics(
    wui_tk_css_sheet *sheet,
    wui_tk_str css_text,
    wui_tk_css_diagnostic_fn report,
    void *userdata) {
    return css_parse_internal(sheet, css_text, false, report, userdata);
}

wui_tk_status wui_tk_css_parse(wui_tk_css_sheet *sheet, wui_tk_str css_text) {
    return css_parse_internal(sheet, css_text, false, NULL, NULL);
}

wui_tk_status wui_tk_css_parse_deferred(
    wui_tk_css_sheet *sheet,
    wui_tk_str css_text,
    wui_tk_css_diagnostic_fn report,
    void *userdata) {
    return css_parse_internal(sheet, css_text, true, report, userdata);
}

wui_tk_status wui_tk_css_sheet_append(wui_tk_css_sheet *dst, const wui_tk_css_sheet *src) {
    if (!dst || !src) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (!css_ensure_sheet(dst)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (!src->impl) {
        return WUI_TK_OK;
    }
    struct wui_tk_css_sheet_impl *dsh = dst->impl;
    const struct wui_tk_css_sheet_impl *ssh = src->impl;

    for (uint32_t i = 0u; i < ssh->var_count; i++) {
        (void)css_set_var(dsh, ssh->vars[i].name, ssh->vars[i].value, ssh->vars[i].line, ssh->vars[i].column);
    }

    for (uint32_t i = 0u; i < ssh->rule_count; i++) {
        const css_rule *sr = &ssh->rules[i];
        if (!WUI_TK_GROW(dsh->rules, dsh->rule_cap, dsh->rule_count + 1u)) {
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        css_rule *dr = &dsh->rules[dsh->rule_count++];
        memset(dr, 0, sizeof(*dr));
        dr->selector = sr->selector ? css_strdup_n(sr->selector, strlen(sr->selector)) : NULL;
        dr->set_mask = sr->set_mask;
        dr->pseudo = sr->pseudo;
        dr->specificity = sr->specificity;
        dr->order = dsh->next_order++;
        dr->style = sr->style;
        if (sr->part_count > 0u) {
            dr->parts = (css_sel_part *)malloc(sr->part_count * sizeof(css_sel_part));
            if (dr->parts) {
                memcpy(dr->parts, sr->parts, sr->part_count * sizeof(css_sel_part));
                dr->part_count = dr->part_cap = sr->part_count;
            }
        }
        if (sr->class_count > 0u) {
            dr->classes = (css_class_tok *)malloc(sr->class_count * sizeof(css_class_tok));
            if (dr->classes) {
                memcpy(dr->classes, sr->classes, sr->class_count * sizeof(css_class_tok));
                dr->class_count = dr->class_cap = sr->class_count;
            }
        }
        for (uint32_t v = 0u; v < sr->var_prop_count; v++) {
            char expanded[512];
            if (sr->var_props[v].prop_name && sr->var_props[v].value &&
                css_expand_vars(dsh, sr->var_props[v].value, expanded, sizeof(expanded), 0)) {
                (void)css_apply_declaration(
                    dr, sr->var_props[v].prop_name, expanded, NULL, NULL,
                    sr->var_props[v].line, sr->var_props[v].column);
            }
        }
    }
    return WUI_TK_OK;
}

wui_tk_status wui_tk_css_from_palette(
    wui_tk_css_sheet *sheet,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics) {
    if (!sheet) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_palette pal = palette ? *palette : wui_tk_palette_preset(WUI_TK_THEME_DARK);
    wui_tk_metrics m = (metrics && metrics->scale > 0.0f && metrics->body_size > 0.0f)
        ? *metrics
        : wui_tk_metrics_default(metrics ? metrics->scale : 1.0f);

    float frame_h = wui_tk_metrics_frame_height(&m);
    float pad_x = floorf(m.frame_padding_x + 0.5f);
    float pad_y = floorf(m.frame_padding_y + 0.5f);
    float radius = m.frame_rounding > 0.0f ? m.frame_rounding : 3.0f;
    float gap = m.panel_gap > 0.0f ? m.panel_gap : 6.0f;

    char buf[4096];
    int n = snprintf(
        buf, sizeof(buf),
        ":root {\n"
        "  --bg: #%02X%02X%02X;\n"
        "  --surface: #%02X%02X%02X;\n"
        "  --surface-raised: #%02X%02X%02X;\n"
        "  --surface-hover: #%02X%02X%02X;\n"
        "  --border: #%02X%02X%02X;\n"
        "  --border-strong: #%02X%02X%02X;\n"
        "  --field: #%02X%02X%02X;\n"
        "  --text: #%02X%02X%02X;\n"
        "  --text-secondary: #%02X%02X%02X;\n"
        "  --text-muted: #%02X%02X%02X;\n"
        "  --accent: #%02X%02X%02X;\n"
        "  --accent-hover: #%02X%02X%02X;\n"
        "  --action: #%02X%02X%02X;\n"
        "  --action-hover: #%02X%02X%02X;\n"
        "  --action-active: #%02X%02X%02X;\n"
        "  --success: #%02X%02X%02X;\n"
        "  --warning: #%02X%02X%02X;\n"
        "  --danger: #%02X%02X%02X;\n"
        "  --frame-height: %.1fpx;\n"
        "  --frame-radius: %.1fpx;\n"
        "  --pad-x: %.1fpx;\n"
        "  --pad-y: %.1fpx;\n"
        "  --gap: %.1fpx;\n"
        "}\n"
        "box { gap: var(--gap); }\n"
        "label { color: var(--text); font-size: %.1fpx; }\n"
        "label.muted { color: var(--text-muted); }\n"
        "button { background: var(--surface-hover); color: var(--text); border-color: var(--border-strong); border-width: 1px; border-radius: var(--frame-radius); padding: var(--pad-y) var(--pad-x); min-height: var(--frame-height); cursor: pointer; }\n"
        "button:hover { border-color: var(--accent-hover); }\n"
        "button:disabled { color: var(--text-muted); opacity: 0.5; }\n"
        "button.primary { background: var(--action); color: #FFFFFF; border-width: 0px; font-weight: 700; }\n"
        "button.primary:hover { background: var(--action-hover); }\n"
        "button.primary:active { background: var(--action-active); }\n"
        "checkbox { color: var(--text); min-height: var(--frame-height); cursor: pointer; }\n"
        "input { background: var(--field); color: var(--text); border-color: var(--border-strong); border-width: 1px; border-radius: var(--frame-radius); padding: var(--pad-y) var(--pad-x); min-height: var(--frame-height); cursor: text; }\n"
        "input:focus { border-color: var(--accent); }\n"
        "dropdown { background: var(--field); color: var(--text); border-color: var(--border-strong); border-width: 1px; border-radius: var(--frame-radius); min-height: var(--frame-height); cursor: pointer; }\n"
        "scrollview { overflow: auto; }\n"
        "slice { background: transparent; }\n",
        pal.background.r, pal.background.g, pal.background.b,
        pal.surface.r, pal.surface.g, pal.surface.b,
        pal.surface_raised.r, pal.surface_raised.g, pal.surface_raised.b,
        pal.surface_hover.r, pal.surface_hover.g, pal.surface_hover.b,
        pal.border.r, pal.border.g, pal.border.b,
        pal.border_strong.r, pal.border_strong.g, pal.border_strong.b,
        pal.field.r, pal.field.g, pal.field.b,
        pal.text_primary.r, pal.text_primary.g, pal.text_primary.b,
        pal.text_secondary.r, pal.text_secondary.g, pal.text_secondary.b,
        pal.text_muted.r, pal.text_muted.g, pal.text_muted.b,
        pal.accent.r, pal.accent.g, pal.accent.b,
        pal.accent_hover.r, pal.accent_hover.g, pal.accent_hover.b,
        pal.action.r, pal.action.g, pal.action.b,
        pal.action_hover.r, pal.action_hover.g, pal.action_hover.b,
        pal.action_active.r, pal.action_active.g, pal.action_active.b,
        pal.success.r, pal.success.g, pal.success.b,
        pal.warning.r, pal.warning.g, pal.warning.b,
        pal.danger.r, pal.danger.g, pal.danger.b,
        frame_h / (m.scale > 0.0f ? m.scale : 1.0f),
        radius, pad_x, pad_y, gap, m.body_size);
    if (n <= 0 || (size_t)n >= sizeof(buf)) {
        return WUI_TK_ERR_OVERFLOW;
    }
    wui_tk_css_sheet_clear(sheet);
    return wui_tk_css_parse(sheet, wui_tk_str_from(buf, (size_t)n));
}

static bool css_element_has_class(wui_tk_str class_list, const char *tok, uint16_t tok_len) {
    if (wui_tk_str_is_empty(class_list) || tok_len == 0u) {
        return false;
    }
    size_t i = 0u;
    while (i < class_list.len) {
        while (i < class_list.len && isspace((unsigned char)class_list.data[i])) i++;
        size_t start = i;
        while (i < class_list.len && !isspace((unsigned char)class_list.data[i])) i++;
        size_t len = i - start;
        if (len == tok_len && memcmp(class_list.data + start, tok, len) == 0) {
            return true;
        }
    }
    return false;
}

static bool css_part_matches(
    const css_rule *r,
    const css_sel_part *part,
    const wui_tk_css_element *el) {
    if (!el) {
        return false;
    }
    if (part->kind == CSS_KEY_TAG && part->length > 0u) {
        wui_tk_str tag = wui_tk_str_from(r->selector + part->offset, part->length);
        if (!wui_tk_str_eq(el->tag_name, tag)) {
            return false;
        }
    } else if (part->kind == CSS_KEY_ID) {
        wui_tk_str id = wui_tk_str_from(r->selector + part->offset, part->length);
        if (!wui_tk_str_eq(el->id_name, id)) {
            return false;
        }
    }
    for (uint32_t c = 0u; c < part->class_count; c++) {
        const css_class_tok *ct = &r->classes[part->class_first + c];
        if (!css_element_has_class(el->class_name, r->selector + ct->offset, ct->length)) {
            return false;
        }
    }
    return true;
}

static bool css_rule_matches(
    const css_rule *r,
    const wui_tk_css_element *el,
    uint32_t pseudo_flags,
    const wui_tk_css_element *ancestors,
    size_t ancestor_count) {
    if ((r->pseudo & pseudo_flags) != r->pseudo || r->part_count == 0u) {
        return false;
    }
    if (!css_part_matches(r, &r->parts[r->part_count - 1u], el)) {
        return false;
    }
    if (r->part_count == 1u) {
        return true;
    }
    size_t anc_idx = ancestor_count;
    for (uint32_t p = r->part_count - 1u; p > 0u; p--) {
        const css_sel_part *part = &r->parts[p - 1u];
        bool matched = false;
        while (anc_idx > 0u) {
            anc_idx--;
            if (css_part_matches(r, part, &ancestors[anc_idx])) {
                matched = true;
                break;
            }
        }
        if (!matched) {
            return false;
        }
    }
    return true;
}

static void css_merge_rule(wui_tk_css_style *dst, const css_rule *r) {
    uint64_t m = r->set_mask;
    const wui_tk_css_style *s = &r->style;
    if (m & (UINT64_C(1) << PROP_WIDTH)) dst->width = s->width;
    if (m & (UINT64_C(1) << PROP_HEIGHT)) dst->height = s->height;
    if (m & (UINT64_C(1) << PROP_MIN_WIDTH)) dst->min_width = s->min_width;
    if (m & (UINT64_C(1) << PROP_MIN_HEIGHT)) dst->min_height = s->min_height;
    if (m & (UINT64_C(1) << PROP_MAX_WIDTH)) dst->max_width = s->max_width;
    if (m & (UINT64_C(1) << PROP_MAX_HEIGHT)) dst->max_height = s->max_height;
    for (int i = 0; i < 4; i++) {
        if (m & (UINT64_C(1) << (PROP_PADDING_TOP + i))) dst->padding.edges[i] = s->padding.edges[i];
        if (m & (UINT64_C(1) << (PROP_MARGIN_TOP + i))) dst->margin.edges[i] = s->margin.edges[i];
        if (m & (UINT64_C(1) << (PROP_BORDER_TOP + i))) dst->border_edges.edges[i] = s->border_edges.edges[i];
    }
    if (m & (UINT64_C(1) << PROP_GAP)) dst->gap = s->gap;
    if (m & (UINT64_C(1) << PROP_BG_COLOR)) { dst->bg_color = s->bg_color; dst->has_flags |= WUI_TK_CSS_HAS_BG_COLOR; }
    if (m & (UINT64_C(1) << PROP_TEXT_COLOR)) { dst->text_color = s->text_color; dst->has_flags |= WUI_TK_CSS_HAS_TEXT_COLOR; }
    if (m & (UINT64_C(1) << PROP_BORDER_COLOR)) { dst->border_color = s->border_color; dst->has_flags |= WUI_TK_CSS_HAS_BORDER_COLOR; }
    if (m & (UINT64_C(1) << PROP_BORDER_WIDTH)) dst->border_width = s->border_width;
    if (m & (UINT64_C(1) << PROP_BORDER_RADIUS)) dst->border_radius = s->border_radius;
    if (m & (UINT64_C(1) << PROP_OPACITY)) { dst->opacity = s->opacity; dst->has_flags |= WUI_TK_CSS_HAS_OPACITY; }
    if (m & (UINT64_C(1) << PROP_FLEX_DIRECTION)) { dst->flex_direction = s->flex_direction; dst->has_flags |= WUI_TK_CSS_HAS_FLEX_DIRECTION; }
    if (m & (UINT64_C(1) << PROP_ALIGN_ITEMS)) { dst->align_items = s->align_items; dst->has_flags |= WUI_TK_CSS_HAS_ALIGN_ITEMS; }
    if (m & (UINT64_C(1) << PROP_JUSTIFY_CONTENT)) { dst->justify_content = s->justify_content; dst->has_flags |= WUI_TK_CSS_HAS_JUSTIFY_CONTENT; }
    if (m & (UINT64_C(1) << PROP_FLEX_WRAP)) { dst->flex_wrap = s->flex_wrap; dst->has_flags |= WUI_TK_CSS_HAS_FLEX_WRAP; }
    if (m & (UINT64_C(1) << PROP_FLEX_GROW)) { dst->flex_grow = s->flex_grow; dst->has_flags |= WUI_TK_CSS_HAS_FLEX_GROW; }
    if (m & (UINT64_C(1) << PROP_FLEX_SHRINK)) { dst->flex_shrink = s->flex_shrink; dst->has_flags |= WUI_TK_CSS_HAS_FLEX_SHRINK; }
    if (m & (UINT64_C(1) << PROP_ALIGN_SELF)) { dst->align_self = s->align_self; dst->has_flags |= WUI_TK_CSS_HAS_ALIGN_SELF; }
    if (m & (UINT64_C(1) << PROP_FONT_SIZE)) { dst->font_size = s->font_size; dst->has_flags |= WUI_TK_CSS_HAS_FONT_SIZE; }
    if (m & (UINT64_C(1) << PROP_LINE_HEIGHT)) { dst->line_height = s->line_height; dst->has_flags |= WUI_TK_CSS_HAS_LINE_HEIGHT; }
    if (m & (UINT64_C(1) << PROP_FONT_WEIGHT)) { dst->font_weight = s->font_weight; dst->has_flags |= WUI_TK_CSS_HAS_FONT_WEIGHT; }
    if (m & (UINT64_C(1) << PROP_OVERFLOW)) { dst->overflow = s->overflow; dst->has_flags |= WUI_TK_CSS_HAS_OVERFLOW; }
    if (m & (UINT64_C(1) << PROP_POSITION)) { dst->position = s->position; dst->has_flags |= WUI_TK_CSS_HAS_POSITION; }
    if (m & (UINT64_C(1) << PROP_Z_INDEX)) { dst->z_index = s->z_index; dst->has_flags |= WUI_TK_CSS_HAS_Z_INDEX; }
    if (m & (UINT64_C(1) << PROP_CURSOR)) { dst->cursor = s->cursor; dst->has_flags |= WUI_TK_CSS_HAS_CURSOR; }
    if (m & (UINT64_C(1) << PROP_TRANSITION_DURATION)) { dst->transition_duration = s->transition_duration; dst->has_flags |= WUI_TK_CSS_HAS_TRANSITION_DURATION; }
}

typedef struct css_matched_rule {
    const css_rule *rule;
} css_matched_rule;

static int css_cmp_matched(const void *a, const void *b) {
    const css_rule *ra = ((const css_matched_rule *)a)->rule;
    const css_rule *rb = ((const css_matched_rule *)b)->rule;
    if (ra->specificity != rb->specificity) {
        return ra->specificity < rb->specificity ? -1 : 1;
    }
    return ra->order < rb->order ? -1 : (ra->order > rb->order ? 1 : 0);
}

void wui_tk_css_style_resolve(
    const wui_tk_css_sheet *sheet,
    wui_tk_str class_name,
    wui_tk_str id_name,
    wui_tk_str tag_name,
    uint32_t pseudo_flags,
    wui_tk_css_style *out_style) {
    wui_tk_css_element el;
    el.class_name = class_name;
    el.id_name = id_name;
    el.tag_name = tag_name;
    wui_tk_css_style_resolve_node(sheet, &el, pseudo_flags, NULL, 0u, out_style);
}

void wui_tk_css_style_resolve_node(
    const wui_tk_css_sheet *sheet,
    const wui_tk_css_element *element,
    uint32_t pseudo_flags,
    const wui_tk_css_element *ancestors,
    size_t ancestor_count,
    wui_tk_css_style *out_style) {
    if (!out_style) {
        return;
    }
    memset(out_style, 0, sizeof(*out_style));
    out_style->opacity = 1.0f;
    out_style->flex_shrink = 1.0f;
    if (!sheet || !sheet->impl || !element) {
        return;
    }

    const struct wui_tk_css_sheet_impl *sh = sheet->impl;
    css_matched_rule stack_matches[64];
    css_matched_rule *matches = stack_matches;
    size_t cap = sizeof(stack_matches) / sizeof(stack_matches[0]);
    size_t count = 0u;

    for (uint32_t i = 0u; i < sh->rule_count; i++) {
        const css_rule *r = &sh->rules[i];
        if (!css_rule_matches(r, element, pseudo_flags, ancestors, ancestor_count)) {
            continue;
        }
        if (count == cap) {
            size_t next_cap = cap * 2u;
            css_matched_rule *next = (css_matched_rule *)malloc(next_cap * sizeof(css_matched_rule));
            if (!next) {
                break;
            }
            memcpy(next, matches, count * sizeof(css_matched_rule));
            if (matches != stack_matches) free(matches);
            matches = next;
            cap = next_cap;
        }
        matches[count++].rule = r;
    }

    if (count > 1u) {
        qsort(matches, count, sizeof(css_matched_rule), css_cmp_matched);
    }
    for (size_t i = 0u; i < count; i++) {
        css_merge_rule(out_style, matches[i].rule);
    }
    if (matches != stack_matches) {
        free(matches);
    }
}

float wui_tk_css_value_resolve(
    wui_tk_css_value v,
    float parent_dim,
    float auto_val,
    const wui_tk_css_scale_ctx *ctx) {
    float dpi = (ctx && isfinite(ctx->dpi_scale) && ctx->dpi_scale > 0.0f) ? ctx->dpi_scale : 1.0f;
    float cw = (ctx && isfinite(ctx->cell_w) && ctx->cell_w > 0.0f) ? ctx->cell_w : 8.0f;
    float ch = (ctx && isfinite(ctx->cell_h) && ctx->cell_h > 0.0f) ? ctx->cell_h : 16.0f;

    switch (v.unit) {
        case WUI_TK_CSS_UNIT_AUTO:
        case WUI_TK_CSS_UNIT_NONE:
        case WUI_TK_CSS_UNIT_GROW:
            return auto_val;
        case WUI_TK_CSS_UNIT_PX:
            return v.val * dpi;
        case WUI_TK_CSS_UNIT_PERCENT:
            return parent_dim * (v.val / 100.0f);
        case WUI_TK_CSS_UNIT_EM:
        case WUI_TK_CSS_UNIT_REM:
            return v.val * ch;
        case WUI_TK_CSS_UNIT_CH:
            return v.val * cw;
        default:
            return auto_val;
    }
}

int32_t wui_tk_css_resolve_int(
    wui_tk_css_value v,
    float parent_dim,
    float auto_val,
    const wui_tk_css_scale_ctx *ctx,
    bool nonnegative) {
    float f = wui_tk_css_value_resolve(v, parent_dim, auto_val, ctx);
    if (!isfinite(f)) {
        return 0;
    }
    if (nonnegative && f < 0.0f) {
        return 0;
    }
    if (f >= (float)INT32_MAX) {
        return INT32_MAX;
    }
    if (f <= (float)INT32_MIN) {
        return nonnegative ? 0 : INT32_MIN;
    }
    return (int32_t)lroundf(f);
}

wui_tk_insets2i wui_tk_css_resolve_insets(
    wui_tk_css_box box,
    wui_tk_vec2i basis,
    const wui_tk_css_scale_ctx *ctx,
    bool nonnegative) {
    wui_tk_insets2i out;
    out.top = wui_tk_css_resolve_int(box.edges[0], (float)basis.y, 0.0f, ctx, nonnegative);
    out.right = wui_tk_css_resolve_int(box.edges[1], (float)basis.x, 0.0f, ctx, nonnegative);
    out.bottom = wui_tk_css_resolve_int(box.edges[2], (float)basis.y, 0.0f, ctx, nonnegative);
    out.left = wui_tk_css_resolve_int(box.edges[3], (float)basis.x, 0.0f, ctx, nonnegative);
    return out;
}

static bool css_val_eq(wui_tk_css_value a, wui_tk_css_value b) {
    return a.unit == b.unit && fabsf(a.val - b.val) < 1e-6f;
}

bool wui_tk_css_style_layout_eq(const wui_tk_css_style *a, const wui_tk_css_style *b) {
    if (!a || !b) {
        return a == b;
    }
    if (!css_val_eq(a->width, b->width) || !css_val_eq(a->height, b->height) ||
        !css_val_eq(a->min_width, b->min_width) || !css_val_eq(a->min_height, b->min_height) ||
        !css_val_eq(a->max_width, b->max_width) || !css_val_eq(a->max_height, b->max_height) ||
        !css_val_eq(a->gap, b->gap) || !css_val_eq(a->border_width, b->border_width)) {
        return false;
    }
    for (int i = 0; i < 4; i++) {
        if (!css_val_eq(a->padding.edges[i], b->padding.edges[i]) ||
            !css_val_eq(a->margin.edges[i], b->margin.edges[i]) ||
            !css_val_eq(a->border_edges.edges[i], b->border_edges.edges[i])) {
            return false;
        }
    }
    return a->flex_direction == b->flex_direction &&
           a->align_items == b->align_items &&
           a->justify_content == b->justify_content &&
           a->flex_wrap == b->flex_wrap &&
           a->align_self == b->align_self &&
           a->position == b->position &&
           a->overflow == b->overflow &&
           fabsf(a->flex_grow - b->flex_grow) < 1e-6f &&
           fabsf(a->flex_shrink - b->flex_shrink) < 1e-6f;
}

wui_tk_str wui_tk_css_diagnostic_message(wui_tk_css_diagnostic_kind kind) {
    switch (kind) {
        case WUI_TK_CSS_DIAG_UNKNOWN_PROPERTY:
            return WUI_TK_LIT("unknown CSS property");
        case WUI_TK_CSS_DIAG_INVALID_VALUE:
            return WUI_TK_LIT("invalid CSS property value");
        case WUI_TK_CSS_DIAG_INVALID_SYNTAX:
            return WUI_TK_LIT("invalid CSS syntax");
        case WUI_TK_CSS_DIAG_UNSUPPORTED_SELECTOR:
            return WUI_TK_LIT("unsupported CSS selector");
        default:
            return WUI_TK_LIT("unknown CSS diagnostic");
    }
}

bool wui_tk_css_parse_color(wui_tk_str text, wui_tk_color *out_color) {
    if (!out_color || wui_tk_str_is_empty(text)) {
        return false;
    }
    char stack_buf[128];
    char *buf = stack_buf;
    if (text.len + 1u > sizeof(stack_buf)) {
        buf = (char *)malloc(text.len + 1u);
        if (!buf) {
            return false;
        }
    }
    memcpy(buf, text.data, text.len);
    buf[text.len] = '\0';
    bool ok = css_parse_color(buf, out_color);
    if (buf != stack_buf) {
        free(buf);
    }
    return ok;
}

wui_tk_css_value wui_tk_css_parse_value(wui_tk_str text) {
    if (wui_tk_str_is_empty(text)) {
        return wui_tk_css_val(0.0f, WUI_TK_CSS_UNIT_NONE);
    }
    char stack_buf[64];
    char *buf = stack_buf;
    if (text.len + 1u > sizeof(stack_buf)) {
        buf = (char *)malloc(text.len + 1u);
        if (!buf) {
            return wui_tk_css_val(0.0f, WUI_TK_CSS_UNIT_NONE);
        }
    }
    memcpy(buf, text.data, text.len);
    buf[text.len] = '\0';
    wui_tk_css_value v = css_parse_value(buf);
    if (buf != stack_buf) {
        free(buf);
    }
    return v;
}
