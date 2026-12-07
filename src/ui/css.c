/* CSS stylesheet parser, selector compiler/index, var() cascade, and palette bridge. */

#include "ui_internal.h"
#include "wui_tk/css.h"
#include "wui_tk_core_css.h"

#include <ctype.h>
#include <limits.h>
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
    char *value;
    size_t line;
    size_t column;
    uint16_t prop_idx;
    bool reported;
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

typedef struct css_rule {
    char *selector;
    uint64_t set_mask;
    uint32_t pseudo;
    css_sel_part *parts;
    uint16_t part_count;
    uint16_t part_cap;
    css_class_tok *classes;
    uint16_t class_count;
    uint16_t class_cap;
    css_var_prop *var_props;
    int var_prop_count;
    int var_prop_cap;
    wui_tk_css_style style;
} css_rule;

typedef struct css_index_entry {
    const char *key;
    uint32_t rule;
    uint16_t key_len;
    uint8_t kind;
    uint8_t reserved;
} css_index_entry;

struct wui_tk_css_sheet_impl {
    css_rule *rules;
    int rule_count;
    int rule_cap;
    css_index_entry *index;
    int index_count;
    css_var *vars;
    int var_count;
    int var_cap;
    bool index_ready;
    bool has_defaults;
};

static char *css_dup_range(const char *s, size_t n) {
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

static char *css_strdup(const char *s) {
    return s ? css_dup_range(s, strlen(s)) : NULL;
}

static const char *skip_ws_and_comments(const char *p) {
    while (*p && (isspace((unsigned char)*p) || *p == '/')) {
        if (p[0] == '/' && p[1] == '*') {
            p += 2;
            while (*p && !(p[0] == '*' && p[1] == '/')) {
                p++;
            }
            if (*p) {
                p += 2;
            }
        } else {
            p++;
        }
    }
    return p;
}

static int css_ctz64(uint64_t mask) {
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_ctzll(mask);
#else
    int bit = 0;
    while ((mask & UINT64_C(1)) == 0u) {
        mask >>= 1;
        bit++;
    }
    return bit;
#endif
}

/* --- Color & length parsers --- */

static bool css_parse_hex_color(const char *s, wui_tk_color *out) {
    if (!s || s[0] != '#') {
        return false;
    }
    s++;
    size_t len = 0u;
    while (isxdigit((unsigned char)s[len])) {
        len++;
    }
    if (s[len] != '\0' || (len != 3u && len != 4u && len != 6u && len != 8u)) {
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
    } else if (len == 4u) {
        *out = wui_tk_rgba((uint8_t)(((v >> 12) & 0xFu) * 0x11u),
                           (uint8_t)(((v >> 8) & 0xFu) * 0x11u),
                           (uint8_t)(((v >> 4) & 0xFu) * 0x11u),
                           (uint8_t)((v & 0xFu) * 0x11u));
    } else {
        *out = wui_tk_rgb((uint8_t)(((v >> 8) & 0xFu) * 0x11u),
                          (uint8_t)(((v >> 4) & 0xFu) * 0x11u),
                          (uint8_t)((v & 0xFu) * 0x11u));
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
            if (!end || end == p || !isfinite(af)) {
                return false;
            }
            parts[3] = (int)(wui_tk_clamp_f(af, 0.0f, 1.0f) * 255.0f + 0.5f);
        } else {
            long v = strtol(p, &end, 10);
            if (!end || end == p || v < 0 || v > 255) {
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

/* A NUL-terminated copy of a token, on the stack when it is short. */
typedef struct css_token {
    char inline_buf[128];
    char *text;
} css_token;

static bool css_token_take(css_token *tok, const char *s, size_t len) {
    tok->text = len < sizeof(tok->inline_buf) ? tok->inline_buf : (char *)malloc(len + 1u);
    if (!tok->text) {
        return false;
    }
    memcpy(tok->text, s, len);
    tok->text[len] = '\0';
    return true;
}

static void css_token_release(css_token *tok) {
    if (tok->text != tok->inline_buf) {
        free(tok->text);
    }
    tok->text = NULL;
}

/* Returns the length of the token at s. Whitespace and semicolons inside
   parentheses do not end it, so rgb(1, 2, 3) and color-mix() stay whole. */
static size_t css_token_len(const char *s) {
    size_t n = 0u;
    int level = 0;
    for (; s[n]; n++) {
        char c = s[n];
        if (c == '(') {
            level++;
        } else if (c == ')' && level > 0) {
            level--;
        } else if (level == 0 && (isspace((unsigned char)c) || c == ';')) {
            break;
        }
    }
    return n;
}

/* Bounds the nesting of color-mix() calls, which parse recursively. */
#define CSS_COLOR_MIX_MAX_DEPTH 8

static bool parse_color_depth(const char *s, wui_tk_color *out, int depth);

static void css_trim_range(const char **s, size_t *n) {
    while (*n > 0u && isspace((unsigned char)**s)) {
        (*s)++;
        (*n)--;
    }
    while (*n > 0u && isspace((unsigned char)(*s)[*n - 1u])) {
        (*n)--;
    }
}

static bool parse_color_range(const char *s, size_t n, wui_tk_color *out, int depth) {
    css_trim_range(&s, &n);
    css_token tok;
    if (n == 0u || !css_token_take(&tok, s, n)) {
        return false;
    }
    bool ok = parse_color_depth(tok.text, out, depth);
    css_token_release(&tok);
    return ok;
}

static bool parse_percentage_range(const char *s, size_t n, float *out) {
    css_trim_range(&s, &n);
    if (n < 2u || s[n - 1u] != '%') {
        return false;
    }
    css_token tok;
    if (!css_token_take(&tok, s, n - 1u)) {
        return false;
    }
    char *end = NULL;
    float v = strtof(tok.text, &end);
    bool ok = end && end != tok.text && *end == '\0' && isfinite(v) && v >= 0.0f && v <= 100.0f;
    css_token_release(&tok);
    if (ok) {
        *out = v;
    }
    return ok;
}

typedef struct css_mix_stop {
    wui_tk_color color;
    float percent;
    bool has_percent;
} css_mix_stop;

/* Parses a color-mix() color argument: a color with an optional percentage
   before or after it. */
static bool parse_mix_stop(const char *s, size_t n, css_mix_stop *out, int depth) {
    css_trim_range(&s, &n);
    size_t first_space = n;
    size_t last_space = n;
    int level = 0;
    for (size_t i = 0u; i < n; i++) {
        if (s[i] == '(') {
            level++;
        } else if (s[i] == ')' && level > 0) {
            level--;
        } else if (level == 0 && isspace((unsigned char)s[i])) {
            if (first_space == n) {
                first_space = i;
            }
            last_space = i;
        }
    }
    out->has_percent = false;
    if (last_space < n && parse_percentage_range(s + last_space, n - last_space, &out->percent)) {
        out->has_percent = true;
        return parse_color_range(s, last_space, &out->color, depth);
    }
    if (first_space < n && parse_percentage_range(s, first_space, &out->percent)) {
        out->has_percent = true;
        return parse_color_range(s + first_space, n - first_space, &out->color, depth);
    }
    return parse_color_range(s, n, &out->color, depth);
}

static bool is_srgb_interpolation(const char *s, const char *end) {
    while (s < end && isspace((unsigned char)*s)) s++;
    if (end - s < 2 || memcmp(s, "in", 2) != 0) {
        return false;
    }
    s += 2;
    if (s >= end || !isspace((unsigned char)*s)) {
        return false;
    }
    while (s < end && isspace((unsigned char)*s)) s++;
    if (end - s < 4 || memcmp(s, "srgb", 4) != 0) {
        return false;
    }
    s += 4;
    while (s < end && isspace((unsigned char)*s)) s++;
    return s == end;
}

static uint8_t css_channel_u8(float v) {
    return (uint8_t)wui_tk_clamp_f(floorf(v + 0.5f), 0.0f, 255.0f);
}

/* Parses color-mix(in srgb, <color> [<percentage>], <color> [<percentage>])
   from CSS Color 5. The mix interpolates premultiplied sRGB, normalizes
   percentages that do not sum to 100, and scales alpha by a sum under 100. */
static bool css_parse_color_mix(const char *s, wui_tk_color *out, int depth) {
    static const char prefix[] = "color-mix(";
    const size_t prefix_len = sizeof(prefix) - 1u;
    if (strncmp(s, prefix, prefix_len) != 0 || depth >= CSS_COLOR_MIX_MAX_DEPTH) {
        return false;
    }
    const char *args = s + prefix_len;
    const char *commas[2] = { NULL, NULL };
    int comma_count = 0;
    int level = 0;
    const char *p = args;
    for (; *p; p++) {
        if (*p == '(') {
            level++;
        } else if (*p == ')') {
            if (level == 0) {
                break;
            }
            level--;
        } else if (*p == ',' && level == 0) {
            if (comma_count == 2) {
                return false;
            }
            commas[comma_count++] = p;
        }
    }
    if (*p != ')' || comma_count != 2) {
        return false;
    }
    const char *close = p;
    for (p++; *p; p++) {
        if (!isspace((unsigned char)*p)) {
            return false;
        }
    }
    css_mix_stop a;
    css_mix_stop b;
    if (!is_srgb_interpolation(args, commas[0]) ||
        !parse_mix_stop(commas[0] + 1, (size_t)(commas[1] - commas[0] - 1), &a, depth + 1) ||
        !parse_mix_stop(commas[1] + 1, (size_t)(close - commas[1] - 1), &b, depth + 1)) {
        return false;
    }
    float pa = a.has_percent ? a.percent : (b.has_percent ? 100.0f - b.percent : 50.0f);
    float pb = b.has_percent ? b.percent : 100.0f - pa;
    float sum = pa + pb;
    if (!(sum > 0.0f)) {
        return false;
    }
    float alpha_scale = sum < 100.0f ? sum / 100.0f : 1.0f;
    float wa = pa / sum;
    float wb = pb / sum;
    float aa = (float)a.color.a / 255.0f;
    float ab = (float)b.color.a / 255.0f;
    float alpha = aa * wa + ab * wb;
    float r = 0.0f;
    float g = 0.0f;
    float bl = 0.0f;
    if (alpha > 0.0f) {
        r = ((float)a.color.r * aa * wa + (float)b.color.r * ab * wb) / alpha;
        g = ((float)a.color.g * aa * wa + (float)b.color.g * ab * wb) / alpha;
        bl = ((float)a.color.b * aa * wa + (float)b.color.b * ab * wb) / alpha;
    }
    *out = wui_tk_rgba(
        css_channel_u8(r), css_channel_u8(g), css_channel_u8(bl),
        css_channel_u8(alpha * alpha_scale * 255.0f));
    return true;
}

static bool parse_color(const char *s, wui_tk_color *out) {
    return parse_color_depth(s, out, 0);
}

static bool parse_color_depth(const char *s, wui_tk_color *out, int depth) {
    if (!s || !s[0] || !out) {
        return false;
    }
    if (css_parse_hex_color(s, out) || css_parse_rgb_color(s, out) ||
        css_parse_color_mix(s, out, depth)) {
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

static wui_tk_css_value parse_value_len(const char *s, size_t len) {
    char stack_buf[64];
    char *buf = stack_buf;
    if (len == 0u) {
        return wui_tk_css_val(0.0f, WUI_TK_CSS_UNIT_NONE);
    }
    if (len + 1u > sizeof(stack_buf)) {
        buf = (char *)malloc(len + 1u);
        if (!buf) {
            return wui_tk_css_val(0.0f, WUI_TK_CSS_UNIT_NONE);
        }
    }
    memcpy(buf, s, len);
    buf[len] = '\0';

    wui_tk_css_value out = wui_tk_css_val(0.0f, WUI_TK_CSS_UNIT_NONE);
    const char *p = buf;
    while (isspace((unsigned char)*p)) p++;
    if (strcmp(p, "auto") == 0 || strcmp(p, "fit") == 0) {
        out = wui_tk_css_val(0.0f, WUI_TK_CSS_UNIT_AUTO);
    } else if (strcmp(p, "grow") == 0) {
        out = wui_tk_css_val(0.0f, WUI_TK_CSS_UNIT_GROW);
    } else {
        char *end = NULL;
        float val = strtof(p, &end);
        if (end && end != p && isfinite(val)) {
            while (isspace((unsigned char)*end)) end++;
            if (*end == '\0' || strcmp(end, "px") == 0) {
                out = wui_tk_css_val(val, WUI_TK_CSS_UNIT_PX);
            } else if (strcmp(end, "%") == 0) {
                out = wui_tk_css_val(val, WUI_TK_CSS_UNIT_PERCENT);
            } else if (strcmp(end, "em") == 0) {
                out = wui_tk_css_val(val, WUI_TK_CSS_UNIT_EM);
            } else if (strcmp(end, "rem") == 0) {
                out = wui_tk_css_val(val, WUI_TK_CSS_UNIT_REM);
            } else if (strcmp(end, "ch") == 0) {
                out = wui_tk_css_val(val, WUI_TK_CSS_UNIT_CH);
            }
        }
    }
    if (buf != stack_buf) {
        free(buf);
    }
    return out;
}

static wui_tk_css_value parse_value_token(const char *s) {
    if (!s) {
        return wui_tk_css_val(0.0f, WUI_TK_CSS_UNIT_NONE);
    }
    while (isspace((unsigned char)*s)) s++;
    size_t len = 0u;
    while (s[len] && s[len] != ';' && !isspace((unsigned char)s[len])) {
        len++;
    }
    return parse_value_len(s, len);
}

static bool parse_insets(const char *s, wui_tk_css_box *out) {
    wui_tk_css_value vals[4] = { { 0 } };
    int count = 0;
    while (*s && count < 4) {
        s = skip_ws_and_comments(s);
        if (!*s || *s == ';') break;
        vals[count++] = parse_value_token(s);
        if (vals[count - 1].unit == WUI_TK_CSS_UNIT_NONE) {
            return false;
        }
        while (*s && !isspace((unsigned char)*s) && *s != ';') s++;
    }
    s = skip_ws_and_comments(s);
    if (*s && *s != ';') {
        return false;
    }
    switch (count) {
    case 1:
        out->edges[0] = vals[0];
        out->edges[1] = vals[0];
        out->edges[2] = vals[0];
        out->edges[3] = vals[0];
        break;
    case 2:
        out->edges[0] = vals[0];
        out->edges[1] = vals[1];
        out->edges[2] = vals[0];
        out->edges[3] = vals[1];
        break;
    case 3:
        out->edges[0] = vals[0];
        out->edges[1] = vals[1];
        out->edges[2] = vals[2];
        out->edges[3] = vals[1];
        break;
    case 4:
        out->edges[0] = vals[0];
        out->edges[1] = vals[1];
        out->edges[2] = vals[2];
        out->edges[3] = vals[3];
        break;
    default:
        return false;
    }
    return true;
}

static bool parse_box_shadow(const char *s, wui_tk_css_style *out) {
    if (!strcmp(s, "none")) {
        out->has_flags &= ~WUI_TK_CSS_HAS_SHADOW;
        return true;
    }
    wui_tk_css_value lengths[3] = {
        { 0.0f, WUI_TK_CSS_UNIT_NONE },
        { 0.0f, WUI_TK_CSS_UNIT_NONE },
        { 0.0f, WUI_TK_CSS_UNIT_NONE }
    };
    wui_tk_color color = wui_tk_rgba(0u, 0u, 0u, 0x80u);
    int n_len = 0;
    while (*s) {
        s = skip_ws_and_comments(s);
        if (!*s || *s == ';') break;
        size_t len = css_token_len(s);
        css_token tok;
        if (!css_token_take(&tok, s, len)) {
            return false;
        }
        s += len;
        wui_tk_color c;
        bool ok = true;
        if (parse_color(tok.text, &c)) {
            color = c;
        } else if (n_len < 3) {
            wui_tk_css_value v = parse_value_token(tok.text);
            ok = v.unit != WUI_TK_CSS_UNIT_NONE;
            if (ok) {
                lengths[n_len++] = v;
            }
        } else {
            ok = false;
        }
        css_token_release(&tok);
        if (!ok) {
            return false;
        }
    }
    if (n_len < 2) {
        return false;
    }
    out->shadow_x = lengths[0];
    out->shadow_y = lengths[1];
    out->shadow_blur = lengths[2];
    out->shadow_color = color;
    out->has_flags |= WUI_TK_CSS_HAS_SHADOW;
    return true;
}

static bool is_border_style_keyword(const char *tok) {
    static const char *const keywords[] = {
        "solid", "dashed", "dotted", "double",
        "groove", "ridge", "inset", "outset"
    };
    for (size_t i = 0u; i < sizeof(keywords) / sizeof(keywords[0]); i++) {
        if (!strcmp(tok, keywords[i])) {
            return true;
        }
    }
    return false;
}

static bool parse_border(const char *s, wui_tk_css_style *out, bool *out_has_width) {
    bool width_set = false;
    bool color_set = false;
    while (*s) {
        s = skip_ws_and_comments(s);
        if (!*s || *s == ';') break;
        size_t len = css_token_len(s);
        css_token tok;
        if (!css_token_take(&tok, s, len)) {
            return false;
        }
        s += len;
        bool ok = true;
        wui_tk_color color;
        if (!strcmp(tok.text, "none") || !strcmp(tok.text, "hidden")) {
            out->border_width = wui_tk_css_val(0.0f, WUI_TK_CSS_UNIT_PX);
            width_set = true;
        } else if (is_border_style_keyword(tok.text)) {
            /* Borders always paint solid, so a line style does not change the result. */
        } else if (!color_set && parse_color(tok.text, &color)) {
            out->border_color = color;
            out->has_flags |= WUI_TK_CSS_HAS_BORDER_COLOR;
            color_set = true;
        } else if (width_set) {
            ok = false;
        } else {
            wui_tk_css_value v = parse_value_token(tok.text);
            ok = v.unit != WUI_TK_CSS_UNIT_NONE;
            if (ok) {
                out->border_width = v;
                width_set = true;
            }
        }
        css_token_release(&tok);
        if (!ok) {
            return false;
        }
    }
    *out_has_width = width_set;
    return width_set || color_set;
}

/* --- Property table --- */

typedef enum prop_kind {
    P_VAL = 0,
    P_INSETS,
    P_COLOR,
    P_FLOAT,
    P_FLEX_DIR,
    P_ALIGN,
    P_JUSTIFY,
    P_CURSOR,
    P_DURATION,
    P_RIPPLE_DURATION,
    P_SHADOW,
    P_BORDER,
    P_WRAP,
    P_ALIGN_SELF,
    P_FAMILY,
    P_FONT_WEIGHT,
    P_FONT_STYLE,
    P_LINE_HEIGHT,
    P_OVERFLOW,
    P_OVERFLOW_X,
    P_OVERFLOW_Y,
    P_POSITION,
    P_INT,
    P_PAD_EDGE,
    P_MARGIN_EDGE,
    P_BORDER_EDGE,
    P_INSET
} prop_kind;

typedef struct prop_info {
    const char *name;
    uint16_t offset;
    uint8_t kind;
    uint8_t size;
    uint32_t has_flag;
} prop_info;

#define PROP_FIELD_SIZE(m) ((uint8_t)sizeof(((wui_tk_css_style *)0)->m))
#define PROP(n, k, m) { \
    (n), (uint16_t)offsetof(wui_tk_css_style, m), (uint8_t)(k), PROP_FIELD_SIZE(m), 0u \
}
#define PROP_HAS(n, k, m, hf) { \
    (n), (uint16_t)offsetof(wui_tk_css_style, m), (uint8_t)(k), PROP_FIELD_SIZE(m), (uint32_t)(hf) \
}
#define PROP_ENUM(n, k, hf) { \
    (n), 0u, (uint8_t)(k), 0u, (uint32_t)(hf) \
}
#define PROP_COLOR(n, m, hf) PROP_HAS(n, P_COLOR, m, hf)
#define PROP_FLOAT(n, m, hf) PROP_HAS(n, P_FLOAT, m, hf)
#define PROP_SHADOW(n, m, hf) { \
    (n), (uint16_t)offsetof(wui_tk_css_style, m), (uint8_t)P_SHADOW, 0u, (uint32_t)(hf) \
}
#define PROP_BORDER(n, m) { \
    (n), (uint16_t)offsetof(wui_tk_css_style, m), (uint8_t)P_BORDER, PROP_FIELD_SIZE(m), 0u \
}
#define PROP_RIPPLE_DURATION(n, hf) { \
    (n), (uint16_t)offsetof(wui_tk_css_style, ripple_duration_ms), (uint8_t)P_RIPPLE_DURATION, 2u, (uint32_t)(hf) \
}
#define PROP_EDGE(n, k, m, edge) { \
    (n), (uint16_t)offsetof(wui_tk_css_style, m), (uint8_t)(k), (uint8_t)(edge), 0u \
}

static const prop_info props[] = {
    PROP("width",            P_VAL,      width),
    PROP("height",           P_VAL,      height),
    PROP("min-width",        P_VAL,      min_width),
    PROP("min-height",       P_VAL,      min_height),
    PROP("max-width",        P_VAL,      max_width),
    PROP("max-height",       P_VAL,      max_height),
    PROP("gap",              P_VAL,      gap),
    PROP("border-radius",    P_VAL,      border_radius),
    PROP("border-width",     P_VAL,      border_width),
    PROP_BORDER("border",    border_width),
    PROP("padding",          P_INSETS,   padding),
    PROP("margin",           P_INSETS,   margin),
    PROP_COLOR("background-color", bg_color,     WUI_TK_CSS_HAS_BG_COLOR),
    PROP_COLOR("background",       bg_color,     WUI_TK_CSS_HAS_BG_COLOR),
    PROP_COLOR("color",            text_color,   WUI_TK_CSS_HAS_TEXT_COLOR),
    PROP_COLOR("border-color",     border_color, WUI_TK_CSS_HAS_BORDER_COLOR),
    PROP_FLOAT("opacity",          opacity,      WUI_TK_CSS_HAS_OPACITY),
    PROP_ENUM("flex-direction",    P_FLEX_DIR,   WUI_TK_CSS_HAS_FLEX_DIRECTION),
    PROP_ENUM("align-items",       P_ALIGN,      WUI_TK_CSS_HAS_ALIGN_ITEMS),
    PROP_ENUM("justify-content",   P_JUSTIFY,    WUI_TK_CSS_HAS_JUSTIFY_CONTENT),
    PROP_ENUM("flex-wrap",         P_WRAP,       WUI_TK_CSS_HAS_FLEX_WRAP),
    PROP_ENUM("align-self",        P_ALIGN_SELF, WUI_TK_CSS_HAS_ALIGN_SELF),
    PROP_FLOAT("flex-grow",        flex_grow,    WUI_TK_CSS_HAS_FLEX_GROW),
    PROP_FLOAT("flex-shrink",      flex_shrink,  WUI_TK_CSS_HAS_FLEX_SHRINK),
    PROP_ENUM("cursor",            P_CURSOR,     WUI_TK_CSS_HAS_CURSOR),
    PROP_HAS("transition-duration", P_DURATION, transition_duration, WUI_TK_CSS_HAS_TRANSITION_DURATION),
    PROP_HAS("animation-duration",  P_DURATION, transition_duration, WUI_TK_CSS_HAS_TRANSITION_DURATION),
    PROP_HAS("transition",          P_DURATION, transition_duration, WUI_TK_CSS_HAS_TRANSITION_DURATION),
    PROP_RIPPLE_DURATION("ripple-duration", WUI_TK_CSS_HAS_RIPPLE_DURATION),
    PROP_SHADOW("box-shadow",       shadow_x,                        WUI_TK_CSS_HAS_SHADOW),
    PROP_COLOR("ripple-color",     ripple_color, WUI_TK_CSS_HAS_RIPPLE_COLOR),
    PROP_COLOR("ripple",           ripple_color, WUI_TK_CSS_HAS_RIPPLE_COLOR),
    PROP_HAS("font-family",  P_FAMILY,      font_family, WUI_TK_CSS_HAS_FONT_FAMILY),
    PROP_HAS("font-size",    P_VAL,         font_size,   WUI_TK_CSS_HAS_FONT_SIZE),
    PROP_HAS("font-weight",  P_FONT_WEIGHT, font_weight, WUI_TK_CSS_HAS_FONT_WEIGHT),
    PROP_ENUM("font-style",  P_FONT_STYLE,  WUI_TK_CSS_HAS_FONT_STYLE),
    PROP_HAS("line-height",  P_LINE_HEIGHT, line_height, WUI_TK_CSS_HAS_LINE_HEIGHT),
    PROP_ENUM("overflow",    P_OVERFLOW,    0u),
    PROP_ENUM("overflow-x",  P_OVERFLOW_X,  WUI_TK_CSS_HAS_OVERFLOW_X),
    PROP_ENUM("overflow-y",  P_OVERFLOW_Y,  WUI_TK_CSS_HAS_OVERFLOW_Y),
    PROP_ENUM("position",    P_POSITION,    WUI_TK_CSS_HAS_POSITION),
    PROP_HAS("z-index",      P_INT,         z_index,     WUI_TK_CSS_HAS_Z_INDEX),
    PROP_EDGE("padding-top",    P_PAD_EDGE,    padding, 0),
    PROP_EDGE("padding-right",  P_PAD_EDGE,    padding, 1),
    PROP_EDGE("padding-bottom", P_PAD_EDGE,    padding, 2),
    PROP_EDGE("padding-left",   P_PAD_EDGE,    padding, 3),
    PROP_EDGE("margin-top",     P_MARGIN_EDGE, margin,  0),
    PROP_EDGE("margin-right",   P_MARGIN_EDGE, margin,  1),
    PROP_EDGE("margin-bottom",  P_MARGIN_EDGE, margin,  2),
    PROP_EDGE("margin-left",    P_MARGIN_EDGE, margin,  3),
    PROP_EDGE("border-top-width",    P_BORDER_EDGE, border_edges, 0),
    PROP_EDGE("border-right-width",  P_BORDER_EDGE, border_edges, 1),
    PROP_EDGE("border-bottom-width", P_BORDER_EDGE, border_edges, 2),
    PROP_EDGE("border-left-width",   P_BORDER_EDGE, border_edges, 3),
    PROP_EDGE("top",    P_INSET, inset, 0),
    PROP_EDGE("right",  P_INSET, inset, 1),
    PROP_EDGE("bottom", P_INSET, inset, 2),
    PROP_EDGE("left",   P_INSET, inset, 3)
};

static const size_t prop_count = sizeof(props) / sizeof(props[0]);
WUI_TK_STATIC_ASSERT(sizeof(props) / sizeof(props[0]) <= 64u,
                     "CSS property indices must fit in uint64_t set_mask");

typedef enum css_decl_result {
    CSS_DECL_OK = 0,
    CSS_DECL_INVALID = 1,
    CSS_DECL_UNKNOWN = 2,
    CSS_DECL_SYNTAX = 3,
    CSS_DECL_SELECTOR = 4
} css_decl_result;

static int find_prop_idx(const char *key) {
    while (isspace((unsigned char)*key)) key++;
    for (size_t i = 0u; i < prop_count; i++) {
        if (strcmp(key, props[i].name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static bool parse_duration_ms(const char *val, float *out) {
    const char *s = val;
    while (*s && !isdigit((unsigned char)*s) && *s != '.') {
        s++;
    }
    char *end = NULL;
    float f = strtof(s, &end);
    if (!end || end == s || !isfinite(f)) {
        return false;
    }
    while (isspace((unsigned char)*end)) end++;
    if (strncmp(end, "s", 1) == 0 && strncmp(end, "ms", 2) != 0) {
        f *= 1000.0f;
    }
    if (f < 0.0f) {
        f = 0.0f;
    }
    if (f > 3600000.0f) {
        f = 3600000.0f;
    }
    *out = f;
    return true;
}

static bool parse_overflow_keyword(const char *val, size_t len, uint8_t *out) {
    static const struct { const char *name; uint8_t val; } map[] = {
        { "visible", WUI_TK_CSS_OVERFLOW_VISIBLE },
        { "hidden", WUI_TK_CSS_OVERFLOW_HIDDEN },
        { "clip", WUI_TK_CSS_OVERFLOW_CLIP },
        { "scroll", WUI_TK_CSS_OVERFLOW_SCROLL },
        { "auto", WUI_TK_CSS_OVERFLOW_AUTO }
    };
    for (size_t k = 0u; k < sizeof(map) / sizeof(map[0]); k++) {
        if (strlen(map[k].name) == len && strncmp(val, map[k].name, len) == 0) {
            *out = map[k].val;
            return true;
        }
    }
    return false;
}

/* Parses one overflow keyword, or two when pair is true, into x and y. A single keyword sets
   both axes. */
static bool parse_overflow_pair(const char *val, bool pair, uint8_t *x, uint8_t *y) {
    const char *words[2] = { NULL, NULL };
    size_t lens[2] = { 0u, 0u };
    size_t count = 0u;
    const char *p = val;
    while (*p) {
        while (isspace((unsigned char)*p)) p++;
        if (!*p) {
            break;
        }
        const char *start = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        if (count == (pair ? 2u : 1u)) {
            return false;
        }
        words[count] = start;
        lens[count] = (size_t)(p - start);
        count++;
    }
    if (count == 0u || !parse_overflow_keyword(words[0], lens[0], x)) {
        return false;
    }
    *y = *x;
    return count == 1u || parse_overflow_keyword(words[1], lens[1], y);
}

static css_decl_result apply_prop_at(css_rule *r, size_t idx, const char *val) {
    while (isspace((unsigned char)*val)) val++;
    const prop_info *p = &props[idx];
    char *dst = (char *)&r->style + p->offset;
    bool sets_field = true;
    bool sets_has = true;

    switch ((prop_kind)p->kind) {
    case P_VAL: {
        wui_tk_css_value v = parse_value_token(val);
        if (v.unit == WUI_TK_CSS_UNIT_NONE) {
            return CSS_DECL_INVALID;
        }
        const char *end = val;
        while (*end && !isspace((unsigned char)*end)) end++;
        while (isspace((unsigned char)*end)) end++;
        if (*end) {
            return CSS_DECL_INVALID;
        }
        memcpy(dst, &v, sizeof(v));
        break;
    }
    case P_INSETS:
        if (!parse_insets(val, (wui_tk_css_box *)dst)) {
            return CSS_DECL_INVALID;
        }
        break;
    case P_COLOR: {
        wui_tk_color c;
        if (!parse_color(val, &c)) {
            return CSS_DECL_INVALID;
        }
        memcpy(dst, &c, sizeof(c));
        break;
    }
    case P_FLOAT: {
        char *end = NULL;
        float f = strtof(val, &end);
        while (end && isspace((unsigned char)*end)) end++;
        if (!end || end == val || *end != '\0' || !isfinite(f)) {
            return CSS_DECL_INVALID;
        }
        if (p->offset == offsetof(wui_tk_css_style, opacity)) {
            f = wui_tk_clamp_f(f, 0.0f, 1.0f);
        } else if (p->offset == offsetof(wui_tk_css_style, flex_grow) ||
                   p->offset == offsetof(wui_tk_css_style, flex_shrink)) {
            if (f < 0.0f) f = 0.0f;
        }
        memcpy(dst, &f, sizeof(f));
        break;
    }
    case P_FLEX_DIR:
        if (!strcmp(val, "column")) r->style.flex_direction = WUI_TK_CSS_FLEX_COLUMN;
        else if (!strcmp(val, "row")) r->style.flex_direction = WUI_TK_CSS_FLEX_ROW;
        else return CSS_DECL_INVALID;
        break;
    case P_ALIGN: {
        static const struct { const char *name; uint8_t val; } map[] = {
            { "center", WUI_TK_CSS_ALIGN_CENTER },
            { "flex-start", WUI_TK_CSS_ALIGN_START },
            { "start", WUI_TK_CSS_ALIGN_START },
            { "flex-end", WUI_TK_CSS_ALIGN_END },
            { "end", WUI_TK_CSS_ALIGN_END },
            { "stretch", WUI_TK_CSS_ALIGN_STRETCH }
        };
        bool found = false;
        for (size_t k = 0u; k < sizeof(map) / sizeof(map[0]); k++) {
            if (!strcmp(val, map[k].name)) {
                r->style.align_items = map[k].val;
                found = true;
                break;
            }
        }
        if (!found) return CSS_DECL_INVALID;
        break;
    }
    case P_JUSTIFY: {
        static const struct { const char *name; uint8_t val; } map[] = {
            { "center", WUI_TK_CSS_JUSTIFY_CENTER },
            { "flex-end", WUI_TK_CSS_JUSTIFY_END },
            { "end", WUI_TK_CSS_JUSTIFY_END },
            { "flex-start", WUI_TK_CSS_JUSTIFY_START },
            { "start", WUI_TK_CSS_JUSTIFY_START },
            { "space-between", WUI_TK_CSS_JUSTIFY_SPACE_BETWEEN },
            { "space-around", WUI_TK_CSS_JUSTIFY_SPACE_AROUND },
            { "space-evenly", WUI_TK_CSS_JUSTIFY_SPACE_EVENLY }
        };
        bool found = false;
        for (size_t k = 0u; k < sizeof(map) / sizeof(map[0]); k++) {
            if (!strcmp(val, map[k].name)) {
                r->style.justify_content = map[k].val;
                found = true;
                break;
            }
        }
        if (!found) return CSS_DECL_INVALID;
        break;
    }
    case P_WRAP:
        if (!strcmp(val, "nowrap")) r->style.flex_wrap = WUI_TK_CSS_WRAP_NONE;
        else if (!strcmp(val, "wrap")) r->style.flex_wrap = WUI_TK_CSS_WRAP_WRAP;
        else if (!strcmp(val, "wrap-reverse")) r->style.flex_wrap = WUI_TK_CSS_WRAP_REVERSE;
        else return CSS_DECL_INVALID;
        break;
    case P_ALIGN_SELF:
        if (!strcmp(val, "auto")) {
            sets_has = false;
            r->style.has_flags &= ~WUI_TK_CSS_HAS_ALIGN_SELF;
            break;
        } else {
            static const struct { const char *name; uint8_t val; } map[] = {
                { "center", WUI_TK_CSS_ALIGN_CENTER },
                { "flex-start", WUI_TK_CSS_ALIGN_START },
                { "start", WUI_TK_CSS_ALIGN_START },
                { "flex-end", WUI_TK_CSS_ALIGN_END },
                { "end", WUI_TK_CSS_ALIGN_END },
                { "stretch", WUI_TK_CSS_ALIGN_STRETCH }
            };
            bool found = false;
            for (size_t k = 0u; k < sizeof(map) / sizeof(map[0]); k++) {
                if (!strcmp(val, map[k].name)) {
                    r->style.align_self = map[k].val;
                    found = true;
                    break;
                }
            }
            if (!found) return CSS_DECL_INVALID;
        }
        break;
    case P_CURSOR: {
        static const struct { const char *name; uint8_t val; } map[] = {
            { "auto", WUI_TK_CURSOR_AUTO },
            { "default", WUI_TK_CURSOR_ARROW },
            { "arrow", WUI_TK_CURSOR_ARROW },
            { "text", WUI_TK_CURSOR_TEXT_INPUT },
            { "ibeam", WUI_TK_CURSOR_TEXT_INPUT },
            { "pointer", WUI_TK_CURSOR_HAND },
            { "clickable", WUI_TK_CURSOR_HAND },
            { "link", WUI_TK_CURSOR_HAND },
            { "hand", WUI_TK_CURSOR_HAND },
            { "none", WUI_TK_CURSOR_NONE },
            { "crosshair", WUI_TK_CURSOR_CROSSHAIR },
            { "move", WUI_TK_CURSOR_RESIZE_ALL },
            { "grab", WUI_TK_CURSOR_GRAB },
            { "grabbing", WUI_TK_CURSOR_GRAB },
            { "ew-resize", WUI_TK_CURSOR_RESIZE_EW },
            { "col-resize", WUI_TK_CURSOR_RESIZE_EW },
            { "ns-resize", WUI_TK_CURSOR_RESIZE_NS },
            { "row-resize", WUI_TK_CURSOR_RESIZE_NS },
            { "nwse-resize", WUI_TK_CURSOR_RESIZE_NWSE },
            { "se-resize", WUI_TK_CURSOR_RESIZE_NWSE },
            { "nesw-resize", WUI_TK_CURSOR_RESIZE_NESW },
            { "sw-resize", WUI_TK_CURSOR_RESIZE_NESW }
        };
        bool found = false;
        for (size_t k = 0u; k < sizeof(map) / sizeof(map[0]); k++) {
            if (!strcmp(val, map[k].name)) {
                r->style.cursor = map[k].val;
                found = true;
                break;
            }
        }
        if (!found) return CSS_DECL_INVALID;
        break;
    }
    case P_FAMILY: {
        size_t len = strlen(val);
        if (len == 0u || len >= sizeof(r->style.font_family)) {
            return CSS_DECL_INVALID;
        }
        memcpy(r->style.font_family, val, len + 1u);
        break;
    }
    case P_FONT_WEIGHT: {
        int32_t weight = 400;
        if (!strcmp(val, "normal")) {
            weight = 400;
        } else if (!strcmp(val, "bold")) {
            weight = 700;
        } else {
            char *end = NULL;
            long v = strtol(val, &end, 10);
            if (!end || end == val || *end || v < 1 || v > 1000) {
                return CSS_DECL_INVALID;
            }
            weight = (int32_t)v;
        }
        r->style.font_weight = weight;
        break;
    }
    case P_FONT_STYLE:
        if (!strcmp(val, "normal")) r->style.font_style = WUI_TK_CSS_FONT_NORMAL;
        else if (!strcmp(val, "italic")) r->style.font_style = WUI_TK_CSS_FONT_ITALIC;
        else if (!strcmp(val, "oblique")) r->style.font_style = WUI_TK_CSS_FONT_OBLIQUE;
        else return CSS_DECL_INVALID;
        break;
    case P_LINE_HEIGHT: {
        if (!strcmp(val, "normal")) {
            r->style.line_height = wui_tk_css_val(0.0f, WUI_TK_CSS_UNIT_AUTO);
            break;
        }
        char *end = NULL;
        float f = strtof(val, &end);
        while (end && isspace((unsigned char)*end)) end++;
        if (end && end != val && *end == '\0') {
            if (!isfinite(f) || f < 0.0f) {
                return CSS_DECL_INVALID;
            }
            r->style.line_height = wui_tk_css_val(f, WUI_TK_CSS_UNIT_NUMBER);
            break;
        }
        wui_tk_css_value v = parse_value_token(val);
        if (v.unit == WUI_TK_CSS_UNIT_NONE) {
            return CSS_DECL_INVALID;
        }
        r->style.line_height = v;
        break;
    }
    case P_OVERFLOW: {
        uint8_t x = 0u;
        uint8_t y = 0u;
        if (!parse_overflow_pair(val, true, &x, &y)) {
            return CSS_DECL_INVALID;
        }
        r->style.overflow_x = x;
        r->style.overflow_y = y;
        r->style.has_flags |= WUI_TK_CSS_HAS_OVERFLOW_X | WUI_TK_CSS_HAS_OVERFLOW_Y;
        /* The cascade copies the two axes through the longhand bits. The shorthand also keeps
           its own bit so that a later overflow declaration in the rule drops an earlier
           deferred var() value. */
        int x_idx = find_prop_idx("overflow-x");
        int y_idx = find_prop_idx("overflow-y");
        if (x_idx >= 0) r->set_mask |= UINT64_C(1) << (unsigned)x_idx;
        if (y_idx >= 0) r->set_mask |= UINT64_C(1) << (unsigned)y_idx;
        break;
    }
    case P_OVERFLOW_X:
    case P_OVERFLOW_Y: {
        uint8_t v = 0u;
        uint8_t unused = 0u;
        if (!parse_overflow_pair(val, false, &v, &unused)) {
            return CSS_DECL_INVALID;
        }
        if (p->kind == P_OVERFLOW_X) {
            r->style.overflow_x = v;
        } else {
            r->style.overflow_y = v;
        }
        break;
    }
    case P_POSITION:
        if (!strcmp(val, "static")) r->style.position = WUI_TK_CSS_POSITION_STATIC;
        else if (!strcmp(val, "relative")) r->style.position = WUI_TK_CSS_POSITION_RELATIVE;
        else if (!strcmp(val, "absolute")) r->style.position = WUI_TK_CSS_POSITION_ABSOLUTE;
        else return CSS_DECL_INVALID;
        break;
    case P_INT: {
        char *end = NULL;
        long v = strtol(val, &end, 10);
        if (!end || end == val || *end || v < INT32_MIN || v > INT32_MAX) {
            return CSS_DECL_INVALID;
        }
        r->style.z_index = (int32_t)v;
        break;
    }
    case P_PAD_EDGE:
    case P_MARGIN_EDGE:
    case P_BORDER_EDGE:
    case P_INSET: {
        wui_tk_css_value v = parse_value_token(val);
        if (v.unit == WUI_TK_CSS_UNIT_NONE) {
            return CSS_DECL_INVALID;
        }
        wui_tk_css_value *edges = (wui_tk_css_value *)dst;
        edges[p->size] = v;
        break;
    }
    case P_SHADOW:
        if (!parse_box_shadow(val, &r->style)) {
            return CSS_DECL_INVALID;
        }
        break;
    case P_BORDER: {
        wui_tk_css_style border = { 0 };
        bool has_width = false;
        if (!parse_border(val, &border, &has_width)) {
            return CSS_DECL_INVALID;
        }
        if (has_width) {
            r->style.border_width = border.border_width;
        } else {
            sets_field = false;
        }
        if ((border.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) != 0u) {
            int color_idx = find_prop_idx("border-color");
            r->style.border_color = border.border_color;
            r->style.has_flags |= WUI_TK_CSS_HAS_BORDER_COLOR;
            if (color_idx >= 0) {
                r->set_mask |= UINT64_C(1) << (unsigned)color_idx;
            }
        }
        break;
    }
    case P_DURATION: {
        float f = 0.0f;
        if (!parse_duration_ms(val, &f)) {
            return CSS_DECL_INVALID;
        }
        r->style.transition_duration = f;
        break;
    }
    case P_RIPPLE_DURATION: {
        float f = 0.0f;
        if (!parse_duration_ms(val, &f)) {
            return CSS_DECL_INVALID;
        }
        if (f > 65535.0f) {
            f = 65535.0f;
        }
        r->style.ripple_duration_ms = (uint16_t)(f + 0.5f);
        break;
    }
    }

    if (p->has_flag != 0u && p->kind != P_SHADOW && sets_has) {
        r->style.has_flags |= p->has_flag;
    }
    if (sets_field) {
        r->set_mask |= UINT64_C(1) << (unsigned)idx;
    }
    return CSS_DECL_OK;
}

/* --- Selector compiler --- */

static bool rule_add_part(css_rule *r, uint32_t offset, uint16_t length) {
    if (r->part_count == r->part_cap) {
        uint16_t cap = r->part_cap ? (uint16_t)(r->part_cap * 2u) : 4u;
        css_sel_part *next = (css_sel_part *)realloc(r->parts, (size_t)cap * sizeof(*next));
        if (!next) {
            return false;
        }
        r->parts = next;
        r->part_cap = cap;
    }
    css_sel_part *part = &r->parts[r->part_count++];
    memset(part, 0, sizeof(*part));
    part->offset = offset;
    part->length = length;
    return true;
}

static bool rule_add_class(css_rule *r, uint32_t offset, uint16_t length) {
    if (r->class_count == r->class_cap) {
        uint16_t cap = r->class_cap ? (uint16_t)(r->class_cap * 2u) : 4u;
        css_class_tok *next = (css_class_tok *)realloc(r->classes, (size_t)cap * sizeof(*next));
        if (!next) {
            return false;
        }
        r->classes = next;
        r->class_cap = cap;
    }
    css_class_tok *tok = &r->classes[r->class_count++];
    tok->offset = offset;
    tok->length = length;
    return true;
}

static bool parse_pseudo_name(const char *s, wui_tk_css_pseudo *out) {
    if (!strcmp(s, "hover")) *out = WUI_TK_CSS_PSEUDO_HOVER;
    else if (!strcmp(s, "active")) *out = WUI_TK_CSS_PSEUDO_ACTIVE;
    else if (!strcmp(s, "focus")) *out = WUI_TK_CSS_PSEUDO_FOCUS;
    else if (!strcmp(s, "focus-visible")) *out = WUI_TK_CSS_PSEUDO_FOCUS_VISIBLE;
    else if (!strcmp(s, "disabled")) *out = WUI_TK_CSS_PSEUDO_DISABLED;
    else if (!strcmp(s, "checked")) *out = WUI_TK_CSS_PSEUDO_CHECKED;
    else return false;
    return true;
}

static bool rule_compile_part(css_rule *r, css_sel_part *part) {
    const char *text = r->selector + part->offset;
    uint16_t total_len = part->length;
    part->class_first = r->class_count;
    part->class_count = 0u;
    if (total_len == 0u) {
        part->kind = CSS_KEY_NONE;
        return true;
    }
    uint16_t i = 0u;
    if (text[0] == '#') {
        part->kind = CSS_KEY_ID;
        i = 1u;
        while (i < total_len && text[i] != '.') {
            i++;
        }
        part->length = i;
    } else if (text[0] != '.') {
        part->kind = CSS_KEY_TAG;
        while (i < total_len && text[i] != '.') {
            i++;
        }
        part->length = i;
    } else {
        part->kind = CSS_KEY_CLASS;
    }
    while (i < total_len) {
        if (text[i] != '.') {
            part->kind = CSS_KEY_NONE;
            part->class_count = 0u;
            return true;
        }
        uint16_t start = (uint16_t)(i + 1u);
        i = start;
        while (i < total_len && text[i] != '.') {
            i++;
        }
        if (i == start) {
            if (!(part->class_count == 0u && start == total_len && part->kind == CSS_KEY_CLASS)) {
                part->kind = CSS_KEY_NONE;
                part->class_count = 0u;
            }
            return true;
        }
        if (!rule_add_class(r, part->offset + start, (uint16_t)(i - start))) {
            return false;
        }
        part->class_count++;
    }
    return true;
}

static bool rule_compile_selector(css_rule *r, bool *supported) {
    *supported = true;
    r->part_count = 0u;
    r->class_count = 0u;
    r->pseudo = WUI_TK_CSS_PSEUDO_NONE;
    const char *s = r->selector;
    size_t n = strlen(s);
    size_t i = 0u;
    while (i < n) {
        while (i < n && isspace((unsigned char)s[i])) i++;
        if (i == n) break;
        size_t start = i;
        while (i < n && !isspace((unsigned char)s[i])) i++;
        if (!rule_add_part(r, (uint32_t)start, (uint16_t)(i - start))) {
            return false;
        }
    }
    for (uint16_t p = 0u; p < r->part_count; p++) {
        css_sel_part *part = &r->parts[p];
        const char *text = r->selector + part->offset;
        const char *colon = (const char *)memchr(text, ':', part->length);
        if (!colon) {
            continue;
        }
        if (p + 1u != r->part_count) {
            *supported = false;
            part->length = (uint16_t)(colon - text);
            continue;
        }
        const char *end = text + part->length;
        part->length = (uint16_t)(colon - text);
        while (colon < end) {
            const char *start = colon + 1;
            const char *next = memchr(start, ':', (size_t)(end - start));
            colon = next ? next : end;
            size_t length = (size_t)(colon - start);
            char name[32];
            if (length >= sizeof(name)) {
                *supported = false;
                break;
            }
            memcpy(name, start, length);
            name[length] = '\0';
            wui_tk_css_pseudo pseudo;
            if (!parse_pseudo_name(name, &pseudo)) {
                *supported = false;
                break;
            }
            r->pseudo |= (uint32_t)pseudo;
        }
    }
    for (uint16_t p = 0u; p < r->part_count; p++) {
        if (!rule_compile_part(r, &r->parts[p])) {
            return false;
        }
    }
    return true;
}

static void rule_clear_selector(css_rule *r) {
    free(r->selector);
    free(r->parts);
    free(r->classes);
    r->set_mask = 0u;
    r->selector = NULL;
    r->parts = NULL;
    r->classes = NULL;
    r->part_count = 0u;
    r->part_cap = 0u;
    r->class_count = 0u;
    r->class_cap = 0u;
}

static bool parse_single_selector(css_rule *r, const char *s, size_t len, bool *supported) {
    while (len && isspace((unsigned char)*s)) { s++; len--; }
    while (len && isspace((unsigned char)s[len - 1u])) { len--; }
    r->selector = css_dup_range(s, len);
    if (!r->selector) {
        return false;
    }
    return rule_compile_selector(r, supported);
}

/* --- Custom property (var) expansion --- */

#define CSS_VAR_MAX_DEPTH 32
#define CSS_VAR_MAX_BYTES (64u * 1024u)

typedef enum css_var_status {
    CSS_VAR_OK = 0,
    CSS_VAR_SYNTAX = 1,
    CSS_VAR_MISSING = 2,
    CSS_VAR_CYCLE = 3,
    CSS_VAR_LIMIT = 4,
    CSS_VAR_OOM = 5
} css_var_status;

typedef struct css_buf {
    char *data;
    size_t len;
    size_t cap;
} css_buf;

typedef struct css_expand_ctx {
    size_t bytes;
    size_t calls;
} css_expand_ctx;

static css_var_status css_buf_append(css_buf *b, const char *s, size_t n, size_t *work_bytes) {
    if (work_bytes) {
        if (n > CSS_VAR_MAX_BYTES - *work_bytes) {
            return CSS_VAR_LIMIT;
        }
        *work_bytes += n;
    }
    if (n > CSS_VAR_MAX_BYTES - b->len) {
        return CSS_VAR_LIMIT;
    }
    size_t need = b->len + n + 1u;
    if (need > b->cap) {
        size_t cap = b->cap ? b->cap : 64u;
        while (cap < need) {
            if (cap > (size_t)-1 / 2u) {
                cap = need;
                break;
            }
            cap *= 2u;
        }
        char *next = (char *)realloc(b->data, cap);
        if (!next) {
            return CSS_VAR_OOM;
        }
        b->data = next;
        b->cap = cap;
    }
    if (n > 0u) {
        memcpy(b->data + b->len, s, n);
    }
    b->len += n;
    b->data[b->len] = '\0';
    return CSS_VAR_OK;
}

static void rule_clear_vars(css_rule *r) {
    for (int i = 0; i < r->var_prop_count; i++) {
        free(r->var_props[i].value);
    }
    free(r->var_props);
    r->var_props = NULL;
    r->var_prop_count = 0;
    r->var_prop_cap = 0;
}

static bool rule_copy_var_props(css_rule *dst, const css_rule *src) {
    dst->var_props = NULL;
    dst->var_prop_count = 0;
    dst->var_prop_cap = 0;
    if (src->var_prop_count <= 0) {
        return true;
    }
    dst->var_props = (css_var_prop *)calloc((size_t)src->var_prop_count, sizeof(*dst->var_props));
    if (!dst->var_props) {
        return false;
    }
    dst->var_prop_cap = src->var_prop_count;
    for (int i = 0; i < src->var_prop_count; i++) {
        dst->var_props[i] = src->var_props[i];
        dst->var_props[i].value = css_strdup(src->var_props[i].value);
        if (!dst->var_props[i].value) {
            rule_clear_vars(dst);
            return false;
        }
        dst->var_prop_count++;
    }
    return true;
}

static void rule_remove_var_prop(css_rule *r, int idx) {
    free(r->var_props[idx].value);
    if (idx + 1 < r->var_prop_count) {
        memmove(&r->var_props[idx], &r->var_props[idx + 1],
                (size_t)(r->var_prop_count - 1 - idx) * sizeof(*r->var_props));
    }
    r->var_prop_count--;
}

static int rule_drop_matching_var_props(css_rule *r, int limit_idx, size_t prop_idx) {
    uint16_t off = props[prop_idx].offset;
    int dropped = 0;
    for (int i = limit_idx - 1; i >= 0; i--) {
        size_t cur = r->var_props[i].prop_idx;
        if (off == 0u ? (cur == prop_idx) : (props[cur].offset == off)) {
            rule_remove_var_prop(r, i);
            dropped++;
        }
    }
    return limit_idx - dropped;
}

static bool rule_set_var_prop(
    css_rule *r,
    size_t prop_idx,
    const char *val,
    size_t line,
    size_t col,
    bool replace) {
    char *copy = css_strdup(val);
    if (!copy) {
        return false;
    }
    if (r->var_prop_count == r->var_prop_cap) {
        int cap = r->var_prop_cap ? r->var_prop_cap * 2 : 4;
        css_var_prop *next = (css_var_prop *)realloc(r->var_props, (size_t)cap * sizeof(*next));
        if (!next) {
            free(copy);
            return false;
        }
        r->var_props = next;
        r->var_prop_cap = cap;
    }
    if (replace) {
        (void)rule_drop_matching_var_props(r, r->var_prop_count, prop_idx);
    }
    css_var_prop *vp = &r->var_props[r->var_prop_count++];
    memset(vp, 0, sizeof(*vp));
    vp->prop_idx = (uint16_t)prop_idx;
    vp->value = copy;
    vp->line = line;
    vp->column = col;
    return true;
}

static bool is_valid_var_name(const char *s, size_t len) {
    if (len <= 2u || s[0] != '-' || s[1] != '-') {
        return false;
    }
    for (size_t i = 2u; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!isalnum(c) && c != '-' && c != '_') {
            return false;
        }
    }
    return true;
}

static const css_var *sheet_find_var(
    const struct wui_tk_css_sheet_impl *sh,
    const char *name,
    size_t len) {
    for (int i = 0; i < sh->var_count; i++) {
        const char *vn = sh->vars[i].name;
        if (strlen(vn) == len && memcmp(vn, name, len) == 0) {
            return &sh->vars[i];
        }
    }
    return NULL;
}

static bool sheet_set_var(
    struct wui_tk_css_sheet_impl *sh,
    const char *name,
    const char *val,
    size_t line,
    size_t col) {
    char *vcopy = css_strdup(val);
    if (!vcopy) {
        return false;
    }
    for (int i = 0; i < sh->var_count; i++) {
        if (strcmp(sh->vars[i].name, name) == 0) {
            free(sh->vars[i].value);
            sh->vars[i].value = vcopy;
            sh->vars[i].line = line;
            sh->vars[i].column = col;
            return true;
        }
    }
    char *ncopy = css_strdup(name);
    if (!ncopy) {
        free(vcopy);
        return false;
    }
    if (sh->var_count == sh->var_cap) {
        int cap = sh->var_cap ? sh->var_cap * 2 : 16;
        css_var *vars = (css_var *)realloc(sh->vars, (size_t)cap * sizeof(*vars));
        if (!vars) {
            free(ncopy);
            free(vcopy);
            return false;
        }
        sh->vars = vars;
        sh->var_cap = cap;
    }
    css_var *slot = &sh->vars[sh->var_count++];
    slot->name = ncopy;
    slot->value = vcopy;
    slot->line = line;
    slot->column = col;
    return true;
}

static bool selector_is_root(const char *s, const char *e) {
    const char *p = s;
    const char *tok = NULL;
    size_t tok_len = 0u;
    while (p < e) {
        if (isspace((unsigned char)*p)) {
            p++;
            continue;
        }
        if (p + 1 < e && p[0] == '/' && p[1] == '*') {
            p += 2;
            while (p + 1 < e && !(p[0] == '*' && p[1] == '/')) p++;
            p = p + 1 < e ? p + 2 : e;
            continue;
        }
        if (tok) {
            return false;
        }
        tok = p;
        while (p < e && !isspace((unsigned char)*p) &&
               !(p + 1 < e && p[0] == '/' && p[1] == '*')) {
            p++;
        }
        tok_len = (size_t)(p - tok);
    }
    return tok && tok_len == 5u && memcmp(tok, ":root", 5) == 0;
}

static const char *find_var_call(const char *s, const char *base) {
    const char *p = s;
    while ((p = strstr(p, "var(")) != NULL) {
        if (p == base) {
            return p;
        }
        unsigned char prev = (unsigned char)p[-1];
        if (!isalnum(prev) && prev != '-' && prev != '_') {
            return p;
        }
        p += 4;
    }
    return NULL;
}

static bool parse_var_call(
    const char *start,
    const char **out_end,
    const char **out_name,
    size_t *out_nlen,
    const char **out_fb,
    size_t *out_flen,
    bool *out_has_fb) {
    const char *p = start + 4;
    int depth = 1;
    const char *comma = NULL;
    while (*p && depth > 0) {
        if (*p == '(') {
            depth++;
        } else if (*p == ')') {
            depth--;
            if (depth == 0) {
                break;
            }
        } else if (*p == ',' && depth == 1 && !comma) {
            comma = p;
        }
        p++;
    }
    if (depth != 0) {
        return false;
    }
    const char *n_start = start + 4;
    const char *n_end = comma ? comma : p;
    while (n_start < n_end && isspace((unsigned char)*n_start)) n_start++;
    while (n_end > n_start && isspace((unsigned char)n_end[-1])) n_end--;
    size_t n_len = (size_t)(n_end - n_start);
    if (!is_valid_var_name(n_start, n_len)) {
        return false;
    }
    *out_end = p + 1;
    *out_name = n_start;
    *out_nlen = n_len;
    *out_has_fb = (comma != NULL);
    if (comma) {
        const char *f_start = comma + 1;
        const char *f_end = p;
        while (f_start < f_end && isspace((unsigned char)*f_start)) f_start++;
        while (f_end > f_start && isspace((unsigned char)f_end[-1])) f_end--;
        *out_fb = f_start;
        *out_flen = (size_t)(f_end - f_start);
    } else {
        *out_fb = NULL;
        *out_flen = 0u;
    }
    return true;
}

static css_var_status expand_var_text(
    const struct wui_tk_css_sheet_impl *sh,
    const char *text,
    const char *stack[],
    int stack_len,
    int depth,
    css_buf *out,
    css_expand_ctx *ctx) {
    if (depth >= CSS_VAR_MAX_DEPTH || ctx->calls >= CSS_VAR_MAX_BYTES) {
        return CSS_VAR_LIMIT;
    }
    ctx->calls++;
    const char *p = text;
    const char *call;
    while ((call = find_var_call(p, text)) != NULL) {
        css_var_status lit_st = css_buf_append(out, p, (size_t)(call - p), &ctx->bytes);
        if (lit_st != CSS_VAR_OK) {
            return lit_st;
        }
        const char *call_end, *name, *fb;
        size_t nlen, flen;
        bool has_fb;
        if (!parse_var_call(call, &call_end, &name, &nlen, &fb, &flen, &has_fb)) {
            return CSS_VAR_SYNTAX;
        }
        const css_var *v = sheet_find_var(sh, name, nlen);
        if (v) {
            for (int k = 0; k < stack_len; k++) {
                if (strcmp(stack[k], v->name) == 0) {
                    return CSS_VAR_CYCLE;
                }
            }
            stack[stack_len] = v->name;
            css_buf sub = { 0 };
            css_var_status st = expand_var_text(
                sh, v->value, stack, stack_len + 1, depth + 1, &sub, ctx);
            if (st == CSS_VAR_OK) {
                css_var_status cp = css_buf_append(
                    out, sub.data ? sub.data : "", sub.len, NULL);
                free(sub.data);
                if (cp != CSS_VAR_OK) {
                    return cp;
                }
                p = call_end;
                continue;
            }
            free(sub.data);
            if (st != CSS_VAR_MISSING || !has_fb) {
                return st;
            }
        } else if (!has_fb) {
            return CSS_VAR_MISSING;
        }
        char *fb_copy = css_dup_range(fb, flen);
        if (!fb_copy) {
            return CSS_VAR_OOM;
        }
        css_var_status st = expand_var_text(
            sh, fb_copy, stack, stack_len, depth + 1, out, ctx);
        free(fb_copy);
        if (st != CSS_VAR_OK) {
            return st;
        }
        p = call_end;
    }
    return css_buf_append(out, p, strlen(p), &ctx->bytes);
}

/* --- Sheet rule storage, sorting & indexing --- */

static bool sheet_reserve(struct wui_tk_css_sheet_impl *sh, int extra) {
    if (sh->rule_count + extra <= sh->rule_cap) {
        return true;
    }
    int cap = sh->rule_cap ? sh->rule_cap : 32;
    while (cap < sh->rule_count + extra) {
        cap *= 2;
    }
    css_rule *rules = (css_rule *)realloc(sh->rules, (size_t)cap * sizeof(*rules));
    if (!rules) {
        return false;
    }
    sh->rules = rules;
    sh->rule_cap = cap;
    return true;
}

static bool sheet_append_rule(
    struct wui_tk_css_sheet_impl *sh,
    const css_rule *src,
    const char *sel,
    size_t sel_len,
    bool *out_supported) {
    if (!sheet_reserve(sh, 1)) {
        return false;
    }
    css_rule *r = &sh->rules[sh->rule_count];
    *r = *src;
    r->selector = NULL;
    r->parts = NULL;
    r->part_cap = 0u;
    r->classes = NULL;
    r->class_cap = 0u;
    r->var_props = NULL;
    r->var_prop_count = 0;
    r->var_prop_cap = 0;

    if (out_supported) {
        bool supported = true;
        *out_supported = true;
        if (!parse_single_selector(r, sel, sel_len, &supported)) {
            rule_clear_selector(r);
            return false;
        }
        *out_supported = supported;
        if (!supported) {
            rule_clear_selector(r);
            return true;
        }
    } else {
        bool supported = true;
        if (!parse_single_selector(r, src->selector, strlen(src->selector), &supported)) {
            rule_clear_selector(r);
            return false;
        }
    }
    if (!rule_copy_var_props(r, src)) {
        rule_clear_selector(r);
        return false;
    }
    sh->rule_count++;
    return true;
}

static uint32_t rule_tier(const css_rule *r) {
    if (r->part_count == 0u) {
        return 0u;
    }
    const css_sel_part *last = &r->parts[r->part_count - 1u];
    if (last->kind == CSS_KEY_ID) {
        return 2u;
    }
    if (last->kind == CSS_KEY_CLASS || last->class_count > 0u) {
        return 1u;
    }
    return 0u;
}

static uint32_t rule_rank(const css_rule *r) {
    if (r->part_count == 0u) {
        return 1u;
    }
    const css_sel_part *last = &r->parts[r->part_count - 1u];
    uint32_t class_cnt = (last->kind == CSS_KEY_CLASS && last->class_count == 0u)
        ? 1u
        : (uint32_t)last->class_count;
    uint32_t tag_weight = (last->kind == CSS_KEY_TAG) ? 1u : 0u;
    return (class_cnt << 8u) + tag_weight;
}

static int cmp_u32(uint32_t a, uint32_t b) {
    return (a > b) - (a < b);
}

typedef struct rule_order {
    uint32_t tier;
    uint32_t rank;
    uint32_t pos;
} rule_order;

static int cmp_rule_order(const void *pa, const void *pb) {
    const rule_order *a = (const rule_order *)pa;
    const rule_order *b = (const rule_order *)pb;
    int c = cmp_u32(a->tier, b->tier);
    if (c) return c;
    c = cmp_u32(a->rank, b->rank);
    return c ? c : cmp_u32(a->pos, b->pos);
}

static bool sheet_sort_rules(struct wui_tk_css_sheet_impl *sh) {
    size_t n = (size_t)sh->rule_count;
    if (n < 2u) {
        return true;
    }
    rule_order *keys = (rule_order *)malloc(n * sizeof(*keys));
    css_rule *sorted = (css_rule *)malloc(n * sizeof(*sorted));
    if (!keys || !sorted) {
        free(keys);
        free(sorted);
        return false;
    }
    for (size_t i = 0u; i < n; i++) {
        keys[i].tier = rule_tier(&sh->rules[i]);
        keys[i].rank = rule_rank(&sh->rules[i]);
        keys[i].pos = (uint32_t)i;
    }
    qsort(keys, n, sizeof(*keys), cmp_rule_order);
    for (size_t i = 0u; i < n; i++) {
        sorted[i] = sh->rules[keys[i].pos];
    }
    memcpy(sh->rules, sorted, n * sizeof(*sorted));
    free(keys);
    free(sorted);
    return true;
}

static int index_cmp_key(css_key_kind kind, const char *key, size_t len,
                         const css_index_entry *entry) {
    if ((uint8_t)kind != entry->kind) {
        return (uint8_t)kind < entry->kind ? -1 : 1;
    }
    size_t n = entry->key_len < len ? entry->key_len : len;
    int c = memcmp(key, entry->key, n);
    if (c) {
        return c < 0 ? -1 : 1;
    }
    if (len == entry->key_len) {
        return 0;
    }
    return len < entry->key_len ? -1 : 1;
}

static int cmp_index_entry(const void *pa, const void *pb) {
    const css_index_entry *a = (const css_index_entry *)pa;
    const css_index_entry *b = (const css_index_entry *)pb;
    if (a->kind != b->kind) {
        return a->kind < b->kind ? -1 : 1;
    }
    size_t n = a->key_len < b->key_len ? a->key_len : b->key_len;
    int c = memcmp(a->key, b->key, n);
    if (c) {
        return c;
    }
    if (a->key_len != b->key_len) {
        return a->key_len < b->key_len ? -1 : 1;
    }
    return (a->rule > b->rule) - (a->rule < b->rule);
}

static bool sheet_build_index(struct wui_tk_css_sheet_impl *sh) {
    free(sh->index);
    sh->index = NULL;
    sh->index_count = 0;
    sh->index_ready = false;

    int count = 0;
    for (int i = 0; i < sh->rule_count; i++) {
        const css_rule *r = &sh->rules[i];
        if (r->part_count == 0u) {
            continue;
        }
        if (r->parts[r->part_count - 1u].kind != CSS_KEY_NONE) {
            count++;
        }
    }
    if (count == 0) {
        sh->index_ready = true;
        return true;
    }
    css_index_entry *index = (css_index_entry *)malloc((size_t)count * sizeof(*index));
    if (!index) {
        return false;
    }
    int at = 0;
    for (int i = 0; i < sh->rule_count; i++) {
        const css_rule *r = &sh->rules[i];
        if (r->part_count == 0u) {
            continue;
        }
        const css_sel_part *last = &r->parts[r->part_count - 1u];
        if (last->kind == CSS_KEY_NONE) {
            continue;
        }
        const char *text = r->selector + last->offset;
        css_index_entry *entry = &index[at++];
        entry->kind = last->kind;
        entry->reserved = 0u;
        entry->rule = (uint32_t)i;
        if (last->kind == CSS_KEY_CLASS) {
            if (last->class_count == 0u) {
                entry->key = "";
                entry->key_len = 0u;
            } else {
                const css_class_tok *tok = &r->classes[last->class_first];
                entry->key = r->selector + tok->offset;
                entry->key_len = tok->length;
            }
        } else if (last->kind == CSS_KEY_ID) {
            entry->key = text + 1;
            entry->key_len = (uint16_t)(last->length - 1u);
        } else {
            entry->key = text;
            entry->key_len = last->length;
        }
    }
    qsort(index, (size_t)count, sizeof(*index), cmp_index_entry);
    sh->index = index;
    sh->index_count = count;
    sh->index_ready = true;
    return true;
}

/* --- Diagnostics & var re-resolution --- */

static void source_line_col(
    const char *source,
    const char *position,
    size_t *out_line,
    size_t *out_col) {
    size_t line = 1u;
    size_t col = 1u;
    for (const char *p = source; p < position; p++) {
        if (*p == '\n') {
            line++;
            col = 1u;
        } else {
            col++;
        }
    }
    *out_line = line;
    *out_col = col;
}

static void report_at(
    wui_tk_css_diagnostic_fn report,
    void *userdata,
    css_decl_result result,
    size_t line,
    size_t col,
    const char *key,
    const char *val) {
    if (!report || result == CSS_DECL_OK) {
        return;
    }
    wui_tk_css_diagnostic d;
    d.kind = result == CSS_DECL_UNKNOWN ? (uint32_t)WUI_TK_CSS_DIAG_UNKNOWN_PROPERTY
           : result == CSS_DECL_SYNTAX ? (uint32_t)WUI_TK_CSS_DIAG_INVALID_SYNTAX
           : result == CSS_DECL_SELECTOR ? (uint32_t)WUI_TK_CSS_DIAG_UNSUPPORTED_SELECTOR
           : (uint32_t)WUI_TK_CSS_DIAG_INVALID_VALUE;
    d.reserved = 0u;
    d.line = line;
    d.column = col;
    d.property = wui_tk_cstr(key);
    d.value = wui_tk_cstr(val);
    report(&d, userdata);
}

static void report_decl(
    wui_tk_css_diagnostic_fn report,
    void *userdata,
    css_decl_result result,
    const char *source,
    const char *position,
    const char *key,
    const char *val) {
    if (!report || result == CSS_DECL_OK) {
        return;
    }
    size_t line = 1u;
    size_t col = 1u;
    source_line_col(source, position, &line, &col);
    report_at(report, userdata, result, line, col, key, val);
}

static bool try_expand_and_apply(
    const struct wui_tk_css_sheet_impl *sh,
    css_rule *rule,
    size_t prop_idx,
    const char *val,
    css_var_status *out_st,
    css_decl_result *out_res) {
    const char *stack[CSS_VAR_MAX_DEPTH];
    css_buf buf = { 0 };
    css_expand_ctx ctx = { 0 };
    *out_st = expand_var_text(sh, val, stack, 0, 0, &buf, &ctx);
    if (*out_st != CSS_VAR_OK) {
        free(buf.data);
        *out_res = CSS_DECL_INVALID;
        return false;
    }
    css_rule tmp = { 0 };
    tmp.style = rule->style;
    tmp.set_mask = rule->set_mask;
    *out_res = apply_prop_at(&tmp, prop_idx, buf.data ? buf.data : "");
    free(buf.data);
    if (*out_res != CSS_DECL_OK) {
        return false;
    }
    rule->style = tmp.style;
    rule->set_mask = tmp.set_mask;
    return true;
}

static bool sheet_resolve_vars(
    struct wui_tk_css_sheet_impl *sh,
    wui_tk_css_diagnostic_fn report,
    void *userdata) {
    for (int i = 0; i < sh->rule_count; i++) {
        css_rule *r = &sh->rules[i];
        for (int j = 0; j < r->var_prop_count; j++) {
            css_var_prop *vp = &r->var_props[j];
            css_var_status st = CSS_VAR_OK;
            css_decl_result res = CSS_DECL_OK;
            if (try_expand_and_apply(sh, r, vp->prop_idx, vp->value, &st, &res)) {
                vp->reported = false;
                continue;
            }
            if (st == CSS_VAR_OOM) {
                return false;
            }
            if (vp->reported) {
                continue;
            }
            vp->reported = true;
            report_at(report, userdata, CSS_DECL_INVALID, vp->line, vp->column,
                      props[vp->prop_idx].name, vp->value);
        }
    }
    return true;
}

static bool handle_root_decl(
    struct wui_tk_css_sheet_impl *sh,
    const char *source,
    const char *k_start,
    const char *key,
    const char *val,
    wui_tk_css_diagnostic_fn report,
    void *userdata) {
    if (key[0] != '-' || key[1] != '-') {
        report_decl(report, userdata, CSS_DECL_UNKNOWN, source, k_start, key, val);
        return true;
    }
    if (!is_valid_var_name(key, strlen(key)) || val[0] == '\0') {
        report_decl(report, userdata, CSS_DECL_INVALID, source, k_start, key, val);
        return true;
    }
    size_t line = 1u;
    size_t col = 1u;
    source_line_col(source, k_start, &line, &col);
    return sheet_set_var(sh, key, val, line, col);
}

static bool handle_rule_decl(
    const struct wui_tk_css_sheet_impl *sh,
    css_rule *proto,
    const char *source,
    const char *k_start,
    const char *key,
    const char *val,
    wui_tk_css_diagnostic_fn report,
    void *userdata) {
    int idx = find_prop_idx(key);
    if (idx < 0) {
        report_decl(report, userdata, CSS_DECL_UNKNOWN, source, k_start, key, val);
        return true;
    }
    if (!find_var_call(val, val)) {
        css_decl_result res = apply_prop_at(proto, (size_t)idx, val);
        if (res == CSS_DECL_OK && ((proto->set_mask >> (unsigned)idx) & UINT64_C(1)) != 0u) {
            (void)rule_drop_matching_var_props(proto, proto->var_prop_count, (size_t)idx);
        }
        report_decl(report, userdata, res, source, k_start, key, val);
        return true;
    }
    size_t line = 1u;
    size_t col = 1u;
    source_line_col(source, k_start, &line, &col);
    css_var_status st = CSS_VAR_OK;
    css_decl_result res = CSS_DECL_OK;
    bool resolved = try_expand_and_apply(sh, proto, (size_t)idx, val, &st, &res);
    if (st == CSS_VAR_OOM) {
        return false;
    }
    return rule_set_var_prop(proto, (size_t)idx, val, line, col, resolved);
}

static bool parse_rules(
    struct wui_tk_css_sheet_impl *sh,
    const char *source,
    wui_tk_css_diagnostic_fn report,
    void *userdata) {
    bool ok = true;
    css_rule proto = { 0 };
    const char *p = source;
    while (*p) {
        p = skip_ws_and_comments(p);
        if (!*p) break;
        const char *s_start = p;
        while (*p && *p != '{') {
            if (p[0] == '/' && p[1] == '*') {
                p += 2;
                while (*p && !(p[0] == '*' && p[1] == '/')) p++;
                if (*p) p += 2;
            } else {
                p++;
            }
        }
        if (!*p) {
            report_decl(report, userdata, CSS_DECL_SYNTAX, source, s_start, "rule", "missing '{'");
            break;
        }
        const char *s_end = p;
        bool is_root = selector_is_root(s_start, s_end);

        memset(&proto, 0, sizeof(proto));
        p++;
        while (*p && *p != '}') {
            p = skip_ws_and_comments(p);
            if (!*p || *p == '}') break;
            const char *k_start = p;
            while (*p && *p != ':' && *p != ';' && *p != '}') p++;
            if (*p != ':') {
                report_decl(report, userdata, CSS_DECL_SYNTAX, source, k_start, "declaration", "missing ':'");
                if (*p == ';') {
                    p++;
                    continue;
                }
                break;
            }
            const char *k_end = p++;
            const char *v_start = p;
            while (*p && *p != ';' && *p != '}') p++;
            const char *v_end = p;
            if (*p == ';') p++;

            while (k_end > k_start && isspace((unsigned char)k_end[-1])) k_end--;
            while (v_start < v_end && isspace((unsigned char)*v_start)) v_start++;
            while (v_end > v_start && isspace((unsigned char)v_end[-1])) v_end--;

            char *key = css_dup_range(k_start, (size_t)(k_end - k_start));
            char *val = css_dup_range(v_start, (size_t)(v_end - v_start));
            if (!key || !val) {
                free(key);
                free(val);
                ok = false;
                goto done;
            }
            bool decl_ok = is_root
                ? handle_root_decl(sh, source, k_start, key, val, report, userdata)
                : handle_rule_decl(sh, &proto, source, k_start, key, val, report, userdata);
            free(key);
            free(val);
            if (!decl_ok) {
                ok = false;
                goto done;
            }
        }
        if (*p == '}') {
            p++;
        } else {
            report_decl(report, userdata, CSS_DECL_SYNTAX, source, s_start, "rule", "missing '}'");
        }

        if (is_root) {
            rule_clear_vars(&proto);
            continue;
        }

        const char *sel_ptr = s_start;
        while (sel_ptr < s_end) {
            sel_ptr = skip_ws_and_comments(sel_ptr);
            if (sel_ptr > s_end) break;
            const char *comma = sel_ptr;
            while (comma < s_end && *comma != ',') {
                if (comma[0] == '/' && comma + 1 < s_end && comma[1] == '*') {
                    comma += 2;
                    while (comma + 1 < s_end && !(comma[0] == '*' && comma[1] == '/')) {
                        comma++;
                    }
                    comma = comma + 1 < s_end ? comma + 2 : s_end;
                } else {
                    comma++;
                }
            }
            if (comma == s_end) comma = NULL;
            const char *chunk_end = comma ? comma : s_end;
            if (chunk_end > sel_ptr) {
                bool supported = true;
                if (!sheet_append_rule(sh, &proto, sel_ptr, (size_t)(chunk_end - sel_ptr), &supported)) {
                    ok = false;
                    goto done;
                }
                if (!supported && report) {
                    char *sel_copy = css_dup_range(sel_ptr, (size_t)(chunk_end - sel_ptr));
                    if (!sel_copy) {
                        ok = false;
                        goto done;
                    }
                    report_decl(report, userdata, CSS_DECL_SELECTOR, source, sel_ptr,
                                sel_copy, "unsupported pseudo-class");
                    free(sel_copy);
                }
            }
            if (!comma) break;
            sel_ptr = comma + 1;
        }
        rule_clear_vars(&proto);
    }

done:
    rule_clear_vars(&proto);
    return ok;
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

void wui_tk_css_sheet_clear(wui_tk_css_sheet *sheet) {
    if (!sheet || !sheet->impl) {
        return;
    }
    struct wui_tk_css_sheet_impl *sh = sheet->impl;
    for (int i = 0; i < sh->rule_count; i++) {
        rule_clear_selector(&sh->rules[i]);
        rule_clear_vars(&sh->rules[i]);
    }
    free(sh->rules);
    free(sh->index);
    for (int i = 0; i < sh->var_count; i++) {
        free(sh->vars[i].name);
        free(sh->vars[i].value);
    }
    free(sh->vars);
    free(sh);
    sheet->impl = NULL;
}

void wui_tk_css_sheet_destroy(wui_tk_css_sheet *sheet) {
    wui_tk_css_sheet_clear(sheet);
}

static wui_tk_status css_parse_internal(
    wui_tk_css_sheet *sheet,
    wui_tk_str css_text,
    bool deferred,
    wui_tk_css_diagnostic_fn report,
    void *userdata) {
    if (!sheet || (!css_text.data && css_text.len > 0u)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (!css_ensure_sheet(sheet)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (css_text.len == 0u) {
        (void)sheet_build_index(sheet->impl);
        return WUI_TK_OK;
    }
    char *src_copy = css_dup_range(css_text.data, css_text.len);
    if (!src_copy) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    bool ok = parse_rules(sheet->impl, src_copy, report, userdata);
    free(src_copy);
    if (!sheet_sort_rules(sheet->impl)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (!deferred && !sheet_resolve_vars(sheet->impl, report, userdata)) {
        ok = false;
    }
    if (!sheet_build_index(sheet->impl)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    return ok ? WUI_TK_OK : WUI_TK_ERR_VALIDATION;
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

static bool append_vars(struct wui_tk_css_sheet_impl *dst, const struct wui_tk_css_sheet_impl *src) {
    for (int i = 0; i < src->var_count; i++) {
        const css_var *v = &src->vars[i];
        if (!sheet_set_var(dst, v->name, v->value, v->line, v->column)) {
            return false;
        }
    }
    return true;
}

static bool append_rules(struct wui_tk_css_sheet_impl *dst, const struct wui_tk_css_sheet_impl *src) {
    if (!sheet_reserve(dst, src->rule_count)) {
        return false;
    }
    for (int i = 0; i < src->rule_count; i++) {
        if (!sheet_append_rule(dst, &src->rules[i], NULL, 0u, NULL)) {
            return false;
        }
    }
    return true;
}

wui_tk_status wui_tk_css_sheet_append(wui_tk_css_sheet *dst, const wui_tk_css_sheet *src) {
    if (!dst || !src || dst == src) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (!css_ensure_sheet(dst)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (!src->impl) {
        return WUI_TK_OK;
    }
    bool ok = append_vars(dst->impl, src->impl) && append_rules(dst->impl, src->impl);
    dst->impl->has_defaults = dst->impl->has_defaults || src->impl->has_defaults;
    if (!sheet_sort_rules(dst->impl)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (!sheet_resolve_vars(dst->impl, NULL, NULL)) {
        ok = false;
    }
    if (!sheet_build_index(dst->impl)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    return ok ? WUI_TK_OK : WUI_TK_ERR_OUT_OF_MEMORY;
}

wui_tk_status wui_tk_css_init_default(wui_tk_css_sheet *sheet) {
    if (!sheet) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_css_sheet defaults = {0};
    wui_tk_status status = wui_tk_css_parse(&defaults, wui_tk_cstr(kWuiTkCoreCss));
    if (status != WUI_TK_OK) {
        wui_tk_css_sheet_clear(&defaults);
        return status;
    }
    defaults.impl->has_defaults = true;
    wui_tk_css_sheet_clear(sheet);
    *sheet = defaults;
    return WUI_TK_OK;
}

static wui_tk_css_sheet g_default_sheet = { 0 };
static bool g_default_sheet_ready = false;

const wui_tk_css_sheet *wui_tk_css_default_sheet(void) {
    if (!g_default_sheet_ready) {
        g_default_sheet_ready = wui_tk_css_init_default(&g_default_sheet) == WUI_TK_OK;
    }
    return &g_default_sheet;
}

void wui_tk_css_shutdown(void) {
    if (g_default_sheet_ready) {
        wui_tk_css_sheet_clear(&g_default_sheet);
        g_default_sheet_ready = false;
    }
}

size_t wui_tk_css_sheet_rule_count(const wui_tk_css_sheet *sheet) {
    return (sheet && sheet->impl) ? (size_t)sheet->impl->rule_count : 0u;
}

bool wui_tk_css_sheet_has_defaults(const wui_tk_css_sheet *sheet) {
    return sheet && sheet->impl && sheet->impl->has_defaults;
}

void wui_tk_css_sheet_set_has_defaults(wui_tk_css_sheet *sheet, bool has_defaults) {
    if (!sheet) {
        return;
    }
    if (!has_defaults && !sheet->impl) {
        return;
    }
    if (!css_ensure_sheet(sheet)) {
        return;
    }
    sheet->impl->has_defaults = has_defaults;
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
    wui_tk_color button_hover = wui_tk_color_lighten(pal.surface_hover, 0.07f);
    wui_tk_color button_active = wui_tk_color_lighten(pal.surface_hover, 0.12f);
    int n = snprintf(
        buf, sizeof(buf),
        ":root {\n"
        "  --bg: #%02X%02X%02X;\n"
        "  --surface: #%02X%02X%02X;\n"
        "  --surface-raised: #%02X%02X%02X;\n"
        "  --surface-hover: #%02X%02X%02X;\n"
        "  --button-hover: #%02X%02X%02X;\n"
        "  --button-active: #%02X%02X%02X;\n"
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
        "  --scrollbar-thumb: var(--text-muted);\n"
        "  --scrollbar-thumb-hover: var(--text-secondary);\n"
        "  --scrollbar-thumb-active: var(--accent);\n"
        "  --scrollbar-track-hover: color-mix(in srgb, var(--text-muted) 15%%, transparent);\n"
        "  --frame-height: %.1fpx;\n"
        "  --frame-radius: %.1fpx;\n"
        "  --pad-x: %.1fpx;\n"
        "  --pad-y: %.1fpx;\n"
        "  --gap: %.1fpx;\n"
        "}\n"
        "box { gap: var(--gap); }\n"
        "label { color: var(--text); font-size: %.1fpx; }\n"
        "label.muted { color: var(--text-muted); }\n"
        "button { background: var(--surface-hover); color: var(--text); border-color: var(--border-strong); border-width: 1px; border-radius: var(--frame-radius); padding: var(--pad-y) var(--pad-x); min-height: var(--frame-height); }\n"
        "button:hover { background: var(--button-hover); }\n"
        "button:active { background: var(--button-active); }\n"
        "button:focus-visible { border-color: var(--accent-hover); }\n"
        "button:disabled { color: var(--text-muted); opacity: 0.5; }\n"
        "button.primary { background: var(--action); color: #FFFFFF; border-color: transparent; border-width: 1px; font-weight: 700; }\n"
        "button.primary:hover { background: var(--action-hover); }\n"
        "button.primary:active { background: var(--action-active); }\n"
        "button.primary:focus-visible { border-color: var(--accent-hover); }\n"
        "checkbox { color: var(--text); min-height: var(--frame-height); }\n"
        "input { background: var(--field); color: var(--text); border-color: var(--border-strong); border-width: 1px; border-radius: var(--frame-radius); padding: var(--pad-y) var(--pad-x); min-height: var(--frame-height); cursor: text; }\n"
        "input:focus { border-color: var(--accent); }\n"
        "dropdown { background: var(--field); color: var(--text); border-color: var(--border-strong); border-width: 1px; border-radius: var(--frame-radius); min-height: var(--frame-height); }\n"
        "scrollview { overflow: auto; }\n"
        "slice { background: transparent; }\n",
        pal.background.r, pal.background.g, pal.background.b,
        pal.surface.r, pal.surface.g, pal.surface.b,
        pal.surface_raised.r, pal.surface_raised.g, pal.surface_raised.b,
        pal.surface_hover.r, pal.surface_hover.g, pal.surface_hover.b,
        button_hover.r, button_hover.g, button_hover.b,
        button_active.r, button_active.g, button_active.b,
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

/* --- Selector matching & indexed cascade --- */

static bool class_list_has(wui_tk_str list, const char *tok, size_t tlen) {
    if (!list.data || list.len == 0u) {
        return false;
    }
    const char *end = list.data + list.len;
    for (const char *p = list.data; p < end;) {
        while (p < end && isspace((unsigned char)*p)) p++;
        const char *start = p;
        while (p < end && !isspace((unsigned char)*p)) p++;
        if ((size_t)(p - start) == tlen && memcmp(start, tok, tlen) == 0) {
            return true;
        }
    }
    return false;
}

static bool range_equals_str(const char *a, size_t alen, wui_tk_str b) {
    return b.data != NULL && b.len == alen && (alen == 0u || memcmp(a, b.data, alen) == 0);
}

static bool part_matches(
    const css_rule *r,
    const css_sel_part *part,
    const wui_tk_css_element *element) {
    if (!element) {
        return false;
    }
    const char *text = r->selector + part->offset;
    switch ((css_key_kind)part->kind) {
    case CSS_KEY_CLASS:
        if (!element->class_name.data) {
            return false;
        }
        break;
    case CSS_KEY_ID:
        if (part->length == 0u ||
            !range_equals_str(text + 1, part->length - 1u, element->id_name)) {
            return false;
        }
        break;
    case CSS_KEY_TAG:
        if (!range_equals_str(text, part->length, element->tag_name)) {
            return false;
        }
        break;
    case CSS_KEY_NONE:
    default:
        return false;
    }
    if (part->class_count > 0u) {
        if (!element->class_name.data) {
            return false;
        }
        for (uint16_t i = 0u; i < part->class_count; i++) {
            const css_class_tok *tok = &r->classes[part->class_first + i];
            if (!class_list_has(element->class_name, r->selector + tok->offset, tok->length)) {
                return false;
            }
        }
    }
    return true;
}

static bool rule_matches(
    const css_rule *r,
    const wui_tk_css_element *element,
    uint32_t pseudo_flags,
    const wui_tk_css_element *ancestors,
    size_t ancestor_count) {
    if ((pseudo_flags & r->pseudo) != r->pseudo) {
        return false;
    }
    if (r->part_count == 0u) {
        return false;
    }
    if (!part_matches(r, &r->parts[r->part_count - 1u], element)) {
        return false;
    }
    size_t cursor = ancestor_count;
    for (int i = (int)r->part_count - 2; i >= 0; i--) {
        bool found = false;
        while (cursor > 0u) {
            cursor--;
            if (part_matches(r, &r->parts[i], &ancestors[cursor])) {
                found = true;
                break;
            }
        }
        if (!found) {
            return false;
        }
    }
    return true;
}

static void apply_rule_props(const css_rule *r, wui_tk_css_style *out) {
    uint64_t mask = r->set_mask;
    while (mask) {
        int bit = css_ctz64(mask);
        mask &= ~(UINT64_C(1) << (unsigned)bit);
        size_t index = (size_t)bit;
        if (index >= prop_count) {
            continue;
        }
        const prop_info *p = &props[index];
        char *dst = (char *)out + p->offset;
        const char *src = (const char *)&r->style + p->offset;
        switch ((prop_kind)p->kind) {
        case P_INSETS: {
            const wui_tk_css_value *srcv = (const wui_tk_css_value *)src;
            wui_tk_css_value *dstv = (wui_tk_css_value *)dst;
            for (int e = 0; e < 4; e++) {
                if (srcv[e].unit != WUI_TK_CSS_UNIT_NONE) {
                    dstv[e] = srcv[e];
                }
            }
            break;
        }
        case P_PAD_EDGE:
        case P_MARGIN_EDGE:
        case P_BORDER_EDGE:
        case P_INSET: {
            wui_tk_css_value *dstv = (wui_tk_css_value *)dst;
            const wui_tk_css_value *srcv = (const wui_tk_css_value *)src;
            dstv[p->size] = srcv[p->size];
            break;
        }
        case P_SHADOW:
            out->shadow_x = r->style.shadow_x;
            out->shadow_y = r->style.shadow_y;
            out->shadow_blur = r->style.shadow_blur;
            out->shadow_color = r->style.shadow_color;
            break;
        case P_FLEX_DIR: out->flex_direction = r->style.flex_direction; break;
        case P_ALIGN: out->align_items = r->style.align_items; break;
        case P_JUSTIFY: out->justify_content = r->style.justify_content; break;
        case P_CURSOR: out->cursor = r->style.cursor; break;
        case P_WRAP: out->flex_wrap = r->style.flex_wrap; break;
        case P_ALIGN_SELF: out->align_self = r->style.align_self; break;
        case P_FONT_STYLE: out->font_style = r->style.font_style; break;
        case P_OVERFLOW: break;
        case P_OVERFLOW_X: out->overflow_x = r->style.overflow_x; break;
        case P_OVERFLOW_Y: out->overflow_y = r->style.overflow_y; break;
        case P_POSITION: out->position = r->style.position; break;
        case P_FONT_WEIGHT: out->font_weight = r->style.font_weight; break;
        case P_INT: out->z_index = r->style.z_index; break;
        case P_RIPPLE_DURATION: out->ripple_duration_ms = r->style.ripple_duration_ms; break;
        default:
            memcpy(dst, src, p->size);
            break;
        }
        if (p->has_flag != 0u) {
            if ((r->style.has_flags & p->has_flag) != 0u) {
                out->has_flags |= p->has_flag;
            } else {
                out->has_flags &= ~p->has_flag;
            }
        }
    }
}

static int index_lower_bound(
    const struct wui_tk_css_sheet_impl *sh,
    css_key_kind kind,
    const char *key,
    size_t len) {
    int lo = 0;
    int hi = sh->index_count;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (index_cmp_key(kind, key, len, &sh->index[mid]) > 0) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

#define CANDIDATE_INLINE 128

static bool candidates_add_key(
    const struct wui_tk_css_sheet_impl *sh,
    css_key_kind kind,
    const char *key,
    size_t len,
    uint32_t *candidates,
    size_t *count,
    size_t cap) {
    for (int i = index_lower_bound(sh, kind, key, len);
         i < sh->index_count && index_cmp_key(kind, key, len, &sh->index[i]) == 0;
         i++) {
        uint32_t rule = sh->index[i].rule;
        if (*count == cap) {
            return false;
        }
        size_t at = *count;
        while (at > 0u && candidates[at - 1u] > rule) {
            candidates[at] = candidates[at - 1u];
            at--;
        }
        candidates[at] = rule;
        (*count)++;
    }
    return true;
}

static bool candidates_add_classes(
    const struct wui_tk_css_sheet_impl *sh,
    wui_tk_str list,
    uint32_t *candidates,
    size_t *count,
    size_t cap) {
    if (!list.data || list.len == 0u) {
        return true;
    }
    const char *end = list.data + list.len;
    for (const char *p = list.data; p < end;) {
        while (p < end && isspace((unsigned char)*p)) p++;
        const char *start = p;
        while (p < end && !isspace((unsigned char)*p)) p++;
        if (p == start) {
            break;
        }
        if (!candidates_add_key(sh, CSS_KEY_CLASS, start, (size_t)(p - start),
                                candidates, count, cap)) {
            return false;
        }
    }
    return true;
}

static void apply_candidates(
    const struct wui_tk_css_sheet_impl *sh,
    const wui_tk_css_element *element,
    uint32_t pseudo_flags,
    const wui_tk_css_element *ancestors,
    size_t ancestor_count,
    const uint32_t *candidates,
    size_t count,
    wui_tk_css_style *out) {
    uint32_t previous = UINT32_MAX;
    for (size_t i = 0u; i < count; i++) {
        uint32_t rule = candidates[i];
        if (rule == previous) {
            continue;
        }
        previous = rule;
        const css_rule *r = &sh->rules[rule];
        if (rule_matches(r, element, pseudo_flags, ancestors, ancestor_count)) {
            apply_rule_props(r, out);
        }
    }
}

static bool apply_indexed(
    const struct wui_tk_css_sheet_impl *sh,
    const wui_tk_css_element *element,
    uint32_t pseudo_flags,
    const wui_tk_css_element *ancestors,
    size_t ancestor_count,
    wui_tk_css_style *out) {
    uint32_t stack_candidates[CANDIDATE_INLINE];
    size_t count = 0u;
    bool fits = true;
    if (element->class_name.data) {
        fits = candidates_add_key(sh, CSS_KEY_CLASS, "", 0u, stack_candidates, &count, CANDIDATE_INLINE);
        if (fits) {
            fits = candidates_add_classes(sh, element->class_name, stack_candidates, &count, CANDIDATE_INLINE);
        }
    }
    if (fits && element->id_name.data) {
        fits = candidates_add_key(sh, CSS_KEY_ID, element->id_name.data, element->id_name.len,
                                  stack_candidates, &count, CANDIDATE_INLINE);
    }
    if (fits && element->tag_name.data) {
        fits = candidates_add_key(sh, CSS_KEY_TAG, element->tag_name.data, element->tag_name.len,
                                  stack_candidates, &count, CANDIDATE_INLINE);
    }
    if (!fits) {
        return false;
    }
    apply_candidates(sh, element, pseudo_flags, ancestors, ancestor_count,
                     stack_candidates, count, out);
    return true;
}

static bool index_key_has_pseudo(
    const struct wui_tk_css_sheet_impl *sh,
    css_key_kind kind,
    const char *key,
    size_t len,
    const wui_tk_css_element *element,
    uint32_t pseudo_mask) {
    for (int i = index_lower_bound(sh, kind, key, len);
         i < sh->index_count && index_cmp_key(kind, key, len, &sh->index[i]) == 0;
         i++) {
        const css_rule *r = &sh->rules[sh->index[i].rule];
        if ((r->pseudo & pseudo_mask) != 0u &&
            part_matches(r, &r->parts[r->part_count - 1u], element)) {
            return true;
        }
    }
    return false;
}

bool wui_tk_css_sheet_has_pseudo(
    const wui_tk_css_sheet *sheet,
    const wui_tk_css_element *element,
    uint32_t pseudo_mask) {
    if (!sheet || !sheet->impl || !element || pseudo_mask == 0u) {
        return false;
    }
    const struct wui_tk_css_sheet_impl *sh = sheet->impl;
    if (!sh->index_ready) {
        for (int i = 0; i < sh->rule_count; i++) {
            const css_rule *r = &sh->rules[i];
            if ((r->pseudo & pseudo_mask) != 0u && r->part_count > 0u &&
                part_matches(r, &r->parts[r->part_count - 1u], element)) {
                return true;
            }
        }
        return false;
    }
    if (element->class_name.data) {
        if (index_key_has_pseudo(sh, CSS_KEY_CLASS, "", 0u, element, pseudo_mask)) {
            return true;
        }
        const char *end = element->class_name.data + element->class_name.len;
        for (const char *p = element->class_name.data; p < end;) {
            while (p < end && isspace((unsigned char)*p)) p++;
            const char *start = p;
            while (p < end && !isspace((unsigned char)*p)) p++;
            if (p == start) {
                break;
            }
            if (index_key_has_pseudo(sh, CSS_KEY_CLASS, start, (size_t)(p - start),
                                     element, pseudo_mask)) {
                return true;
            }
        }
    }
    if (element->id_name.data &&
        index_key_has_pseudo(sh, CSS_KEY_ID, element->id_name.data, element->id_name.len,
                             element, pseudo_mask)) {
        return true;
    }
    if (element->tag_name.data &&
        index_key_has_pseudo(sh, CSS_KEY_TAG, element->tag_name.data, element->tag_name.len,
                             element, pseudo_mask)) {
        return true;
    }
    return false;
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
    if (!sheet || !sheet->impl || !element) {
        return;
    }
    const struct wui_tk_css_sheet_impl *sh = sheet->impl;
    if (sh->index_ready &&
        apply_indexed(sh, element, pseudo_flags, ancestors, ancestor_count, out_style)) {
        return;
    }
    memset(out_style, 0, sizeof(*out_style));
    out_style->opacity = 1.0f;
    for (int i = 0; i < sh->rule_count; i++) {
        const css_rule *r = &sh->rules[i];
        if (rule_matches(r, element, pseudo_flags, ancestors, ancestor_count)) {
            apply_rule_props(r, out_style);
        }
    }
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

float wui_tk_css_value_resolve(
    wui_tk_css_value v,
    float parent_dim,
    float auto_val,
    const wui_tk_css_scale_ctx *ctx) {
    if (!isfinite(v.val) || !isfinite(parent_dim) || !isfinite(auto_val)) {
        return isfinite(auto_val) ? auto_val : 0.0f;
    }
    if (v.unit == WUI_TK_CSS_UNIT_PERCENT && parent_dim >= 1e9f) {
        return auto_val;
    }
    float dpi = (ctx && isfinite(ctx->dpi_scale) && ctx->dpi_scale > 0.0f) ? ctx->dpi_scale : 1.0f;
    float cw = (ctx && isfinite(ctx->cell_w) && ctx->cell_w > 0.0f) ? ctx->cell_w : 8.0f * dpi;
    float ch = (ctx && isfinite(ctx->cell_h) && ctx->cell_h > 0.0f) ? ctx->cell_h : 16.0f * dpi;

    switch (v.unit) {
    case WUI_TK_CSS_UNIT_AUTO:
    case WUI_TK_CSS_UNIT_NONE:
    case WUI_TK_CSS_UNIT_GROW:
    case WUI_TK_CSS_UNIT_NUMBER:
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

float wui_tk_css_root_font_size(const wui_tk_css_scale_ctx *scale) {
    float size = scale ? scale->font_size : 0.0f;
    if (isfinite(size) && size > 0.0f) {
        return size;
    }
    return WUI_TK_CSS_DEFAULT_FONT_SIZE * wui_tk_css_dpi_scale(scale ? scale->dpi_scale : 0.0f);
}

float wui_tk_css_resolve_font_size(
    wui_tk_css_value v,
    float parent,
    const wui_tk_css_scale_ctx *scale) {
    float size = parent;
    switch (v.unit) {
    case WUI_TK_CSS_UNIT_EM:
        size = v.val * parent;
        break;
    case WUI_TK_CSS_UNIT_REM:
        size = v.val * wui_tk_css_root_font_size(scale);
        break;
    case WUI_TK_CSS_UNIT_PERCENT:
        size = v.val * parent / 100.0f;
        break;
    case WUI_TK_CSS_UNIT_PX:
    case WUI_TK_CSS_UNIT_CH:
        size = wui_tk_css_value_resolve(v, 0.0f, parent, scale);
        break;
    default:
        break;
    }
    if (!isfinite(size) || size <= 0.0f) {
        return parent;
    }
    if (size < 1.0f) {
        return 1.0f;
    }
    return size > WUI_TK_SCENE_TEXT_MAX_SIZE_PX ? WUI_TK_SCENE_TEXT_MAX_SIZE_PX : size;
}

float wui_tk_css_resolve_line_height(
    wui_tk_css_value v,
    float size,
    const wui_tk_css_scale_ctx *scale) {
    float h = 0.0f;
    switch (v.unit) {
    case WUI_TK_CSS_UNIT_NUMBER:
    case WUI_TK_CSS_UNIT_EM:
        h = v.val * size;
        break;
    case WUI_TK_CSS_UNIT_PERCENT:
        h = v.val * size / 100.0f;
        break;
    case WUI_TK_CSS_UNIT_REM:
        h = v.val * wui_tk_css_root_font_size(scale);
        break;
    case WUI_TK_CSS_UNIT_PX:
    case WUI_TK_CSS_UNIT_CH:
        h = wui_tk_css_value_resolve(v, 0.0f, 0.0f, scale);
        break;
    default:
        break;
    }
    return (isfinite(h) && h > 0.0f) ? h : 0.0f;
}

float wui_tk_css_font_size(
    const wui_tk_css_style *style,
    const wui_tk_css_scale_ctx *scale,
    float fallback) {
    if (!style || (style->has_flags & WUI_TK_CSS_HAS_FONT_SIZE) == 0u) {
        return fallback;
    }
    return wui_tk_css_resolve_font_size(style->font_size, fallback, scale);
}

float wui_tk_css_line_height(
    const wui_tk_css_style *style,
    const wui_tk_css_scale_ctx *scale,
    float fallback) {
    if (!style || (style->has_flags & WUI_TK_CSS_HAS_LINE_HEIGHT) == 0u) {
        return fallback;
    }
    float size = wui_tk_css_font_size(style, scale, wui_tk_css_root_font_size(scale));
    float h = wui_tk_css_resolve_line_height(style->line_height, size, scale);
    return h > 0.0f ? h : fallback;
}

int32_t wui_tk_css_resolve_int(
    wui_tk_css_value v,
    float parent_dim,
    float auto_val,
    const wui_tk_css_scale_ctx *ctx,
    bool nonnegative) {
    return wui_tk_css_float_to_int(
        wui_tk_css_value_resolve(v, parent_dim, auto_val, ctx),
        nonnegative);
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
            !css_val_eq(a->border_edges.edges[i], b->border_edges.edges[i]) ||
            !css_val_eq(a->inset[i], b->inset[i])) {
            return false;
        }
    }
    uint32_t layout_mask =
        WUI_TK_CSS_HAS_FLEX_DIRECTION |
        WUI_TK_CSS_HAS_ALIGN_ITEMS |
        WUI_TK_CSS_HAS_JUSTIFY_CONTENT |
        WUI_TK_CSS_HAS_FLEX_WRAP |
        WUI_TK_CSS_HAS_FLEX_GROW |
        WUI_TK_CSS_HAS_FLEX_SHRINK |
        WUI_TK_CSS_HAS_ALIGN_SELF |
        WUI_TK_CSS_HAS_OVERFLOW_X |
        WUI_TK_CSS_HAS_OVERFLOW_Y |
        WUI_TK_CSS_HAS_POSITION |
        WUI_TK_CSS_HAS_FONT_FAMILY |
        WUI_TK_CSS_HAS_FONT_SIZE |
        WUI_TK_CSS_HAS_FONT_WEIGHT |
        WUI_TK_CSS_HAS_FONT_STYLE |
        WUI_TK_CSS_HAS_LINE_HEIGHT;
    return (a->has_flags & layout_mask) == (b->has_flags & layout_mask) &&
           a->flex_direction == b->flex_direction &&
           a->align_items == b->align_items &&
           a->justify_content == b->justify_content &&
           a->flex_wrap == b->flex_wrap &&
           a->align_self == b->align_self &&
           a->position == b->position &&
           a->overflow_x == b->overflow_x &&
           a->overflow_y == b->overflow_y &&
           fabsf(a->flex_grow - b->flex_grow) < 1e-6f &&
           fabsf(a->flex_shrink - b->flex_shrink) < 1e-6f &&
           css_val_eq(a->font_size, b->font_size) &&
           css_val_eq(a->line_height, b->line_height) &&
           a->font_weight == b->font_weight &&
           a->font_style == b->font_style &&
           strncmp(a->font_family, b->font_family, sizeof(a->font_family)) == 0;
}

bool wui_tk_css_style_eq(const wui_tk_css_style *a, const wui_tk_css_style *b) {
    if (!a || !b) {
        return a == b;
    }
    return a->has_flags == b->has_flags &&
           wui_tk_css_style_layout_eq(a, b) &&
           wui_tk_color_eq(a->bg_color, b->bg_color) &&
           wui_tk_color_eq(a->text_color, b->text_color) &&
           wui_tk_color_eq(a->border_color, b->border_color) &&
           wui_tk_color_eq(a->shadow_color, b->shadow_color) &&
           wui_tk_color_eq(a->ripple_color, b->ripple_color) &&
           css_val_eq(a->border_radius, b->border_radius) &&
           fabsf(a->opacity - b->opacity) < 1e-6f &&
           fabsf(a->transition_duration - b->transition_duration) < 1e-6f &&
           css_val_eq(a->font_size, b->font_size) &&
           css_val_eq(a->line_height, b->line_height) &&
           a->font_weight == b->font_weight &&
           a->z_index == b->z_index &&
           strncmp(a->font_family, b->font_family, sizeof(a->font_family)) == 0 &&
           css_val_eq(a->shadow_x, b->shadow_x) &&
           css_val_eq(a->shadow_y, b->shadow_y) &&
           css_val_eq(a->shadow_blur, b->shadow_blur) &&
           a->cursor == b->cursor &&
           a->font_style == b->font_style &&
           a->ripple_duration_ms == b->ripple_duration_ms;
}

wui_tk_str wui_tk_css_diagnostic_message(wui_tk_css_diagnostic_kind kind) {
    switch (kind) {
    case WUI_TK_CSS_DIAG_UNKNOWN_PROPERTY:
        return WUI_TK_LIT("unknown property");
    case WUI_TK_CSS_DIAG_INVALID_VALUE:
        return WUI_TK_LIT("invalid value");
    case WUI_TK_CSS_DIAG_INVALID_SYNTAX:
        return WUI_TK_LIT("invalid syntax");
    case WUI_TK_CSS_DIAG_UNSUPPORTED_SELECTOR:
        return WUI_TK_LIT("unsupported selector");
    default:
        return WUI_TK_LIT("unknown error");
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
    bool ok = parse_color(buf, out_color);
    if (buf != stack_buf) {
        free(buf);
    }
    return ok;
}

wui_tk_css_value wui_tk_css_parse_value(wui_tk_str text) {
    if (wui_tk_str_is_empty(text)) {
        return wui_tk_css_val(0.0f, WUI_TK_CSS_UNIT_NONE);
    }
    return parse_value_len(text.data, text.len);
}
