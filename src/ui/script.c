/* Input replay script parser and deterministic runner for retained UI surfaces. */

#if !defined(_WIN32)
#  ifndef _POSIX_C_SOURCE
#    define _POSIX_C_SOURCE 200809L
#  endif
#  include <regex.h>
#endif

#include "wui_tk/script.h"

#include "ui_internal.h"
#include "wui_tk/audit.h"
#include "wui_tk/unicode.h"

#include <ctype.h>
#include <float.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
static bool script_regex_to_ere(wui_tk_str pat, char **out_ere) {
    *out_ere = NULL;
    if (wui_tk_str_is_empty(pat) || pat.len > (SIZE_MAX - 2u) / 14u) {
        return false;
    }
    /* Worst-case expansion is 12 bytes per byte (\S -> [^ \t\r\n]). */
    size_t cap = pat.len * 14u + 2u;
    char *buf = (char *)malloc(cap);
    if (!buf) {
        return false;
    }
    size_t out = 0u;
    bool in_class = false;
    for (size_t i = 0u; i < pat.len; i++) {
        char c = pat.data[i];
        if (c == '\\' && i + 1u < pat.len) {
            char nx = pat.data[i + 1u];
            const char *rep = NULL;
            if (!in_class) {
                if (nx == 'd') rep = "[0-9]";
                else if (nx == 'D') rep = "[^0-9]";
                else if (nx == 'w') rep = "[A-Za-z0-9_]";
                else if (nx == 'W') rep = "[^A-Za-z0-9_]";
                else if (nx == 's') rep = "[ \t\r\n]";
                else if (nx == 'S') rep = "[^ \t\r\n]";
            } else {
                if (nx == 'd') rep = "0-9";
                else if (nx == 'w') rep = "A-Za-z0-9_";
                else if (nx == 's') rep = " \t\r\n";
            }
            if (rep) {
                size_t rl = strlen(rep);
                memcpy(buf + out, rep, rl);
                out += rl;
                i++;
                continue;
            }
            buf[out++] = c;
            buf[out++] = nx;
            i++;
            continue;
        }
        if (!in_class && c == '[') {
            in_class = true;
            buf[out++] = c;
            if (i + 1u < pat.len && pat.data[i + 1u] == '^') {
                buf[out++] = pat.data[++i];
            }
            if (i + 1u < pat.len && pat.data[i + 1u] == ']') {
                buf[out++] = pat.data[++i];
            }
        } else if (in_class && c == ']') {
            in_class = false;
            buf[out++] = c;
        } else {
            buf[out++] = c;
        }
    }
    buf[out] = '\0';
    *out_ere = buf;
    return true;
}
#endif

static bool script_validate_regex(wui_tk_str pat, char *err_buf, size_t err_cap) {
    err_buf[0] = '\0';
    if (wui_tk_str_is_empty(pat)) {
        snprintf(err_buf, err_cap, "empty regular expression");
        return false;
    }
#if !defined(_WIN32)
    char *ere = NULL;
    if (!script_regex_to_ere(pat, &ere)) {
        snprintf(err_buf, err_cap, "out of memory");
        return false;
    }
    regex_t rx;
    int rc = regcomp(&rx, ere, REG_EXTENDED | REG_NOSUB);
    free(ere);
    if (rc != 0) {
        regerror(rc, &rx, err_buf, err_cap);
        return false;
    }
    regfree(&rx);
    return true;
#else
    int depth = 0;
    bool in_cls = false;
    for (size_t i = 0u; i < pat.len; i++) {
        char c = pat.data[i];
        if (c == '\\') {
            if (i + 1u >= pat.len) {
                snprintf(err_buf, err_cap, "trailing backslash");
                return false;
            }
            i++;
            continue;
        }
        if (in_cls) {
            if (c == ']') in_cls = false;
            continue;
        }
        if (c == '[') in_cls = true;
        else if (c == '(') depth++;
        else if (c == ')') {
            depth--;
            if (depth < 0) {
                snprintf(err_buf, err_cap, "unmatched ')'");
                return false;
            }
        }
    }
    if (in_cls) {
        snprintf(err_buf, err_cap, "unterminated '['");
        return false;
    }
    if (depth != 0) {
        snprintf(err_buf, err_cap, "unterminated '('");
        return false;
    }
    return true;
#endif
}

static bool script_regex_search(wui_tk_str pat, const char *line) {
    if (!line || wui_tk_str_is_empty(pat)) {
        return false;
    }
#if !defined(_WIN32)
    char *ere = NULL;
    if (!script_regex_to_ere(pat, &ere)) {
        return false;
    }
    regex_t rx;
    int rc = regcomp(&rx, ere, REG_EXTENDED | REG_NOSUB);
    free(ere);
    if (rc != 0) {
        return false;
    }
    int matched = regexec(&rx, line, 0u, NULL, 0);
    regfree(&rx);
    return matched == 0;
#else
    /* Windows lacks POSIX <regex.h>, so fall back to literal substring matching. */
    size_t ll = strlen(line);
    if (ll < pat.len) return false;
    for (size_t i = 0u; i + pat.len <= ll; i++) {
        if (memcmp(line + i, pat.data, pat.len) == 0) return true;
    }
    return false;
#endif
}

static wui_tk_str script_trim_ws(wui_tk_str s) {
    while (s.len > 0u) {
        char c = s.data[0];
        if (c != ' ' && c != '\t' && c != '\r') break;
        s.data++;
        s.len--;
    }
    while (s.len > 0u) {
        char c = s.data[s.len - 1u];
        if (c != ' ' && c != '\t' && c != '\r') break;
        s.len--;
    }
    return s;
}

static bool script_parse_double(wui_tk_str s, double *out) {
    if (wui_tk_str_is_empty(s) || s.len >= 64u) {
        return false;
    }
    char buf[64];
    memcpy(buf, s.data, s.len);
    buf[s.len] = '\0';
    char *end = NULL;
    double v = strtod(buf, &end);
    if (!end || end != buf + s.len || !isfinite(v)) {
        return false;
    }
    *out = v;
    return true;
}

static bool script_double_to_float(double v, float *out) {
    if (!isfinite(v) || fabs(v) > (double)FLT_MAX) {
        return false;
    }
    *out = (float)v;
    return true;
}

static bool script_dup_str(wui_tk_arena *arena, wui_tk_str src, wui_tk_str *out) {
    if (wui_tk_str_is_empty(src)) {
        *out = wui_tk_str_from(NULL, 0u);
        return true;
    }
    wui_tk_str dup = wui_tk_arena_dup_str(arena, src);
    if (wui_tk_str_is_empty(dup)) {
        *out = wui_tk_str_from(NULL, 0u);
        return false;
    }
    *out = dup;
    return true;
}

static wui_tk_status script_parse_target_ref(
    wui_tk_arena *arena,
    wui_tk_str arg,
    wui_tk_str *out_name,
    float *out_fx,
    float *out_fy) {
    *out_name = wui_tk_str_from(NULL, 0u);
    *out_fx = 0.5f;
    *out_fy = 0.5f;
    if (wui_tk_str_is_empty(arg)) {
        return WUI_TK_ERR_VALIDATION;
    }

    /* Split fractional @fx,fy coordinates from the final '@' so leading '@' debug_key selectors
     * (such as "@ok_btn@0.25,0.5") and names containing '@' remain unambiguous. */
    size_t last_at = arg.len;
    for (size_t i = arg.len; i > 0u; i--) {
        if (arg.data[i - 1u] == '@') {
            last_at = i - 1u;
            break;
        }
    }

    if (last_at < arg.len) {
        wui_tk_str coords = wui_tk_str_slice(arg, last_at + 1u, arg.len);
        size_t comma = 0u;
        double fx = 0.0;
        double fy = 0.0;
        if (wui_tk_str_find_char(coords, ',', &comma) &&
            script_parse_double(wui_tk_str_slice(coords, 0u, comma), &fx) &&
            script_parse_double(wui_tk_str_slice(coords, comma + 1u, coords.len), &fy)) {
            float fx_f = 0.0f;
            float fy_f = 0.0f;
            if (last_at == 0u ||
                !script_double_to_float(fx, &fx_f) ||
                !script_double_to_float(fy, &fy_f)) {
                return WUI_TK_ERR_VALIDATION;
            }
            wui_tk_str name = wui_tk_str_slice(arg, 0u, last_at);
            if (!script_dup_str(arena, name, out_name)) {
                return WUI_TK_ERR_OUT_OF_MEMORY;
            }
            *out_fx = fx_f;
            *out_fy = fy_f;
            return WUI_TK_OK;
        }
        if (arg.len == 1u) {
            return WUI_TK_ERR_VALIDATION;
        }
    }

    if (!script_dup_str(arena, arg, out_name)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    return WUI_TK_OK;
}

static wui_tk_ui_key script_parse_key(
    wui_tk_str key_tok,
    uint32_t *out_mods,
    uint32_t *out_codepoint) {
    *out_mods = 0u;
    *out_codepoint = 0u;
    if (wui_tk_str_is_empty(key_tok)) {
        return WUI_TK_UI_KEY_NONE;
    }

    size_t pos = 0u;
    wui_tk_str last = key_tok;
    while (pos < key_tok.len) {
        size_t plus = 0u;
        wui_tk_str rem = wui_tk_str_slice(key_tok, pos, key_tok.len);
        if (!wui_tk_str_find_char(rem, '+', &plus) || plus + 1u >= rem.len) {
            last = rem;
            break;
        }
        wui_tk_str mod = wui_tk_str_slice(rem, 0u, plus);
        if (wui_tk_str_eq_ignore_case(mod, WUI_TK_LIT("ctrl")) ||
            wui_tk_str_eq_ignore_case(mod, WUI_TK_LIT("control"))) {
            *out_mods |= WUI_TK_UI_MOD_CTRL;
        } else if (wui_tk_str_eq_ignore_case(mod, WUI_TK_LIT("shift"))) {
            *out_mods |= WUI_TK_UI_MOD_SHIFT;
        } else if (wui_tk_str_eq_ignore_case(mod, WUI_TK_LIT("alt")) ||
                   wui_tk_str_eq_ignore_case(mod, WUI_TK_LIT("option")) ||
                   wui_tk_str_eq_ignore_case(mod, WUI_TK_LIT("opt"))) {
            *out_mods |= WUI_TK_UI_MOD_ALT;
        } else if (wui_tk_str_eq_ignore_case(mod, WUI_TK_LIT("super")) ||
                   wui_tk_str_eq_ignore_case(mod, WUI_TK_LIT("cmd")) ||
                   wui_tk_str_eq_ignore_case(mod, WUI_TK_LIT("command")) ||
                   wui_tk_str_eq_ignore_case(mod, WUI_TK_LIT("meta"))) {
            *out_mods |= WUI_TK_UI_MOD_SUPER;
        } else {
            return WUI_TK_UI_KEY_NONE;
        }
        pos += plus + 1u;
    }

    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("left"))) return WUI_TK_UI_KEY_LEFT;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("right"))) return WUI_TK_UI_KEY_RIGHT;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("up"))) return WUI_TK_UI_KEY_UP;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("down"))) return WUI_TK_UI_KEY_DOWN;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("home"))) return WUI_TK_UI_KEY_HOME;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("end"))) return WUI_TK_UI_KEY_END;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("pageup")) ||
        wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("page_up")) ||
        wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("pgup"))) {
        return WUI_TK_UI_KEY_PAGE_UP;
    }
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("pagedown")) ||
        wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("page_down")) ||
        wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("pgdn"))) {
        return WUI_TK_UI_KEY_PAGE_DOWN;
    }
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("backspace")) ||
        wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("bs"))) {
        return WUI_TK_UI_KEY_BACKSPACE;
    }
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("delete")) ||
        wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("del"))) {
        return WUI_TK_UI_KEY_DELETE;
    }
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("insert")) ||
        wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("ins"))) {
        return WUI_TK_UI_KEY_INSERT;
    }
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("return")) ||
        wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("enter"))) {
        return WUI_TK_UI_KEY_ENTER;
    }
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("escape")) ||
        wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("esc"))) {
        return WUI_TK_UI_KEY_ESCAPE;
    }
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("tab"))) return WUI_TK_UI_KEY_TAB;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("menu"))) return WUI_TK_UI_KEY_MENU;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("space"))) {
        *out_codepoint = (uint32_t)' ';
        return WUI_TK_UI_KEY_CHAR;
    }
    if (last.len >= 2u && last.len <= 3u && (last.data[0] == 'f' || last.data[0] == 'F')) {
        uint32_t fn = 0u;
        bool digits = true;
        for (size_t i = 1u; i < last.len; i++) {
            unsigned char ch = (unsigned char)last.data[i];
            if (ch < '0' || ch > '9') {
                digits = false;
                break;
            }
            fn = fn * 10u + (uint32_t)(ch - '0');
        }
        if (digits && fn >= 1u && fn <= 35u) {
            return (wui_tk_ui_key)(WUI_TK_UI_KEY_F1 + (fn - 1u));
        }
    }
    if (last.len == 1u) {
        unsigned char ch = (unsigned char)last.data[0];
        if (ch >= 0x20u && ch < 0x7fu) {
            *out_codepoint = (uint32_t)tolower(ch);
            return WUI_TK_UI_KEY_CHAR;
        }
        return WUI_TK_UI_KEY_NONE;
    }
    if (last.len <= (size_t)WUI_TK_UTF8_MAX_BYTES) {
        uint32_t cp = 0u;
        int consumed = wui_tk_utf8_decode_one(last, &cp);
        if (consumed > 0 && (size_t)consumed == last.len && cp >= 0x20u && cp != 0x7fu) {
            *out_codepoint = cp;
            return WUI_TK_UI_KEY_CHAR;
        }
    }
    return WUI_TK_UI_KEY_NONE;
}

static size_t script_tokenize_ws(wui_tk_str line, wui_tk_str *out_toks, size_t max_toks) {
    size_t count = 0u;
    size_t i = 0u;
    while (i < line.len && count < max_toks) {
        while (i < line.len && (line.data[i] == ' ' || line.data[i] == '\t' || line.data[i] == '\r')) {
            i++;
        }
        if (i >= line.len) break;
        size_t start = i;
        while (i < line.len && line.data[i] != ' ' && line.data[i] != '\t' && line.data[i] != '\r') {
            i++;
        }
        out_toks[count++] = wui_tk_str_slice(line, start, i);
    }
    return count;
}

static wui_tk_str script_strip_inline_comment(wui_tk_str line) {
    /* Inline comments require whitespace before '#' and whitespace or '#' immediately after,
     * preserving '#id' widget selectors and bare '#' key tokens. */
    for (size_t i = 1u; i < line.len; i++) {
        if (line.data[i] == '#' &&
            (line.data[i - 1u] == ' ' || line.data[i - 1u] == '\t') &&
            i + 1u < line.len &&
            (line.data[i + 1u] == ' ' || line.data[i + 1u] == '\t' || line.data[i + 1u] == '#')) {
            return script_trim_ws(wui_tk_str_slice(line, 0u, i));
        }
    }
    return line;
}

static wui_tk_status script_fail_parse(
    wui_tk_script *script,
    wui_tk_str *out_error,
    int32_t line_no,
    const char *msg) {
    if (out_error) {
        char buf[320];
        int n = snprintf(buf, sizeof(buf), "Input script line %d: %s", line_no, msg);
        size_t len = 0u;
        if (n > 0) {
            len = (size_t)n >= sizeof(buf) ? (sizeof(buf) - 1u) : (size_t)n;
        }
        *out_error = len > 0u
            ? wui_tk_arena_dup_str(&script->arena, wui_tk_str_from(buf, len))
            : wui_tk_str_from(NULL, 0u);
    }
    return WUI_TK_ERR_VALIDATION;
}

wui_tk_status wui_tk_script_parse(
    wui_tk_str text,
    wui_tk_script *out_script,
    wui_tk_str *out_error) {
    if (!out_script) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    memset(out_script, 0, sizeof(*out_script));
    if (out_error) *out_error = wui_tk_str_from(NULL, 0u);
    if (wui_tk_str_is_empty(text)) {
        text = wui_tk_str_from(NULL, 0u);
    }

    wui_tk_status st = wui_tk_arena_init(&out_script->arena, 8u * 1024u);
    if (st != WUI_TK_OK) {
        return st;
    }

    size_t max_cmds = SIZE_MAX / sizeof(wui_tk_script_cmd);
    size_t line_cap = 16u;
    for (size_t i = 0u; i < text.len; i++) {
        if (text.data[i] == '\n') {
            if (line_cap >= max_cmds) {
                wui_tk_script_destroy(out_script);
                return WUI_TK_ERR_OUT_OF_MEMORY;
            }
            line_cap++;
        }
    }
    if (line_cap > max_cmds) {
        wui_tk_script_destroy(out_script);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    out_script->commands = (wui_tk_script_cmd *)wui_tk_arena_alloc_zero(
        &out_script->arena, line_cap * sizeof(wui_tk_script_cmd), 8u);
    if (!out_script->commands) {
        wui_tk_script_destroy(out_script);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    size_t pos = 0u;
    int32_t line_no = 0;
    while (pos < text.len) {
        size_t nl = pos;
        while (nl < text.len && text.data[nl] != '\n') {
            nl++;
        }
        wui_tk_str raw = wui_tk_str_slice(text, pos, nl);
        pos = (nl < text.len) ? (nl + 1u) : text.len;
        line_no++;

        wui_tk_str line = script_trim_ws(raw);
        if (wui_tk_str_is_empty(line) || line.data[0] == '#') {
            continue;
        }
        size_t wend = 0u;
        while (wend < line.len && line.data[wend] != ' ' && line.data[wend] != '\t') {
            wend++;
        }
        wui_tk_str word = wui_tk_str_slice(line, 0u, wend);

        if (!wui_tk_str_eq(word, WUI_TK_LIT("type"))) {
            line = script_strip_inline_comment(line);
            if (wui_tk_str_is_empty(line)) {
                continue;
            }
            wend = 0u;
            while (wend < line.len && line.data[wend] != ' ' && line.data[wend] != '\t') {
                wend++;
            }
            word = wui_tk_str_slice(line, 0u, wend);
        }

        wui_tk_str rest = script_trim_ws(wui_tk_str_slice(line, word.len, line.len));

        wui_tk_str toks[128];
        size_t ntoks = script_tokenize_ws(line, toks, 128u);
        if (ntoks == 0u) {
            continue;
        }
        size_t nargs = ntoks - 1u;
        wui_tk_str *args = &toks[1];

        wui_tk_script_cmd *cmd = &out_script->commands[out_script->count];
        memset(cmd, 0, sizeof(*cmd));
        cmd->line = line_no;

        if (wui_tk_str_eq(word, WUI_TK_LIT("drag")) ||
            wui_tk_str_eq(word, WUI_TK_LIT("drag-target"))) {
            bool hold = false;
            bool alt = false;
            while (nargs > 0u) {
                if (wui_tk_str_eq(args[nargs - 1u], WUI_TK_LIT("hold")) && !hold) {
                    hold = true;
                    nargs--;
                } else if (wui_tk_str_eq(args[nargs - 1u], WUI_TK_LIT("alt")) && !alt) {
                    alt = true;
                    nargs--;
                } else {
                    break;
                }
            }
            cmd->hold = hold ? 1u : 0u;
            cmd->alt = alt ? 1u : 0u;
        }

        double nums[128];
        bool all_numeric = true;
        for (size_t i = 0u; i < nargs; i++) {
            nums[i] = 0.0;
            if (!script_parse_double(args[i], &nums[i])) {
                all_numeric = false;
            }
        }

        if (wui_tk_str_eq(word, WUI_TK_LIT("wait")) ||
            wui_tk_str_eq(word, WUI_TK_LIT("wait-idle"))) {
            bool is_wait = wui_tk_str_eq(word, WUI_TK_LIT("wait"));
            if (nargs > 1u || !all_numeric || (is_wait && nargs == 0u)) {
                return script_fail_parse(out_script, out_error, line_no, "expected a number of seconds");
            }
            cmd->kind = is_wait ? WUI_TK_SCRIPT_WAIT : WUI_TK_SCRIPT_WAIT_IDLE;
            cmd->seconds = is_wait ? 0.0 : 300.0;
            if (nargs == 1u) {
                cmd->seconds = nums[0];
            }
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("click")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("doubleclick")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("tripleclick")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("quadclick")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("rightclick")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("drag")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("hover"))) {
            bool is_drag = wui_tk_str_eq(word, WUI_TK_LIT("drag"));
            size_t expect = is_drag ? 4u : 2u;
            float coords[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            bool coords_ok = all_numeric && nargs == expect;
            for (size_t i = 0u; coords_ok && i < expect; i++) {
                coords_ok = script_double_to_float(nums[i], &coords[i]);
            }
            if (!coords_ok) {
                return script_fail_parse(
                    out_script, out_error, line_no,
                    is_drag ? "expected X Y X2 Y2" : "expected X Y");
            }
            cmd->kind = is_drag ? WUI_TK_SCRIPT_DRAG
                : (wui_tk_str_eq(word, WUI_TK_LIT("hover")) ? WUI_TK_SCRIPT_HOVER
                   : (wui_tk_str_eq(word, WUI_TK_LIT("doubleclick")) ? WUI_TK_SCRIPT_DOUBLE_CLICK
                      : (wui_tk_str_eq(word, WUI_TK_LIT("tripleclick")) ? WUI_TK_SCRIPT_TRIPLE_CLICK
                         : (wui_tk_str_eq(word, WUI_TK_LIT("quadclick")) ? WUI_TK_SCRIPT_QUAD_CLICK
                            : (wui_tk_str_eq(word, WUI_TK_LIT("rightclick")) ? WUI_TK_SCRIPT_RIGHT_CLICK
                               : WUI_TK_SCRIPT_CLICK)))));
            cmd->x = coords[0];
            cmd->y = coords[1];
            if (is_drag) {
                cmd->x2 = coords[2];
                cmd->y2 = coords[3];
            }
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("wheel"))) {
            float wx = 0.0f;
            float wy = 0.0f;
            float wdy = 0.0f;
            if (!all_numeric || nargs != 3u ||
                !script_double_to_float(nums[0], &wx) ||
                !script_double_to_float(nums[1], &wy) ||
                !script_double_to_float(nums[2], &wdy) ||
                wdy == 0.0f) {
                return script_fail_parse(
                    out_script, out_error, line_no,
                    "expected X Y DY, where DY is a nonzero number of wheel notches");
            }
            cmd->kind = WUI_TK_SCRIPT_WHEEL;
            cmd->x = wx;
            cmd->y = wy;
            cmd->wheel_y = wdy;
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("drop")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("file-dialog"))) {
            if (nargs == 0u) {
                return script_fail_parse(out_script, out_error, line_no, "expected at least one path");
            }
            cmd->kind = wui_tk_str_eq(word, WUI_TK_LIT("drop"))
                ? WUI_TK_SCRIPT_DROP
                : WUI_TK_SCRIPT_FILE_DIALOG;
            wui_tk_str *paths = (wui_tk_str *)wui_tk_arena_alloc_zero(
                &out_script->arena, nargs * sizeof(wui_tk_str), 8u);
            if (!paths) {
                wui_tk_script_destroy(out_script);
                return WUI_TK_ERR_OUT_OF_MEMORY;
            }
            for (size_t i = 0u; i < nargs; i++) {
                if (!script_dup_str(&out_script->arena, args[i], &paths[i])) {
                    wui_tk_script_destroy(out_script);
                    return WUI_TK_ERR_OUT_OF_MEMORY;
                }
            }
            cmd->paths = paths;
            cmd->path_count = nargs;
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("key"))) {
            if (nargs != 1u) {
                return script_fail_parse(out_script, out_error, line_no, "expected a key name");
            }
            cmd->kind = WUI_TK_SCRIPT_KEY;
            cmd->key = script_parse_key(args[0], &cmd->mods, &cmd->codepoint);
            if (cmd->key == WUI_TK_UI_KEY_NONE) {
                return script_fail_parse(out_script, out_error, line_no, "unknown key name");
            }
            if (!script_dup_str(&out_script->arena, args[0], &cmd->text)) {
                wui_tk_script_destroy(out_script);
                return WUI_TK_ERR_OUT_OF_MEMORY;
            }
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("type"))) {
            cmd->kind = WUI_TK_SCRIPT_TYPE;
            if (!script_dup_str(&out_script->arena, rest, &cmd->text)) {
                wui_tk_script_destroy(out_script);
                return WUI_TK_ERR_OUT_OF_MEMORY;
            }
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("screenshot")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("failure-screenshot"))) {
            if (nargs != 1u) {
                return script_fail_parse(out_script, out_error, line_no, "expected one path");
            }
            bool is_fail = wui_tk_str_eq(word, WUI_TK_LIT("failure-screenshot"));
            cmd->kind = is_fail ? WUI_TK_SCRIPT_FAILURE_SCREENSHOT : WUI_TK_SCRIPT_SCREENSHOT;
            wui_tk_str *paths = (wui_tk_str *)wui_tk_arena_alloc_zero(&out_script->arena, sizeof(wui_tk_str), 8u);
            if (!paths) {
                wui_tk_script_destroy(out_script);
                return WUI_TK_ERR_OUT_OF_MEMORY;
            }
            if (!script_dup_str(&out_script->arena, args[0], &paths[0])) {
                wui_tk_script_destroy(out_script);
                return WUI_TK_ERR_OUT_OF_MEMORY;
            }
            cmd->paths = paths;
            cmd->path_count = 1u;
            cmd->text = paths[0];
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("audit-centering"))) {
            if (nargs > 1u) {
                return script_fail_parse(out_script, out_error, line_no, "expected at most one path");
            }
            cmd->kind = WUI_TK_SCRIPT_AUDIT_CENTERING;
            if (nargs == 1u) {
                wui_tk_str *paths = (wui_tk_str *)wui_tk_arena_alloc_zero(&out_script->arena, sizeof(wui_tk_str), 8u);
                if (!paths) {
                    wui_tk_script_destroy(out_script);
                    return WUI_TK_ERR_OUT_OF_MEMORY;
                }
                if (!script_dup_str(&out_script->arena, args[0], &paths[0])) {
                    wui_tk_script_destroy(out_script);
                    return WUI_TK_ERR_OUT_OF_MEMORY;
                }
                cmd->paths = paths;
                cmd->path_count = 1u;
                cmd->text = paths[0];
            }
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("quit")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("release")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("mark-log"))) {
            if (nargs != 0u) {
                char msg[96];
                snprintf(msg, sizeof(msg), "%.*s takes no arguments", (int)word.len, word.data);
                return script_fail_parse(out_script, out_error, line_no, msg);
            }
            cmd->kind = wui_tk_str_eq(word, WUI_TK_LIT("quit")) ? WUI_TK_SCRIPT_QUIT
                : (wui_tk_str_eq(word, WUI_TK_LIT("release")) ? WUI_TK_SCRIPT_RELEASE
                   : WUI_TK_SCRIPT_MARK_LOG);
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("click-target")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("doubleclick-target")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("tripleclick-target")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("quadclick-target")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("rightclick-target")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("hover-target")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("wait-target"))) {
            cmd->seconds = 15.0;
            if (nargs > 1u) {
                double to = 0.0;
                if (script_parse_double(args[nargs - 1u], &to)) {
                    cmd->seconds = to;
                    nargs--;
                }
            }
            if (nargs != 1u) {
                return script_fail_parse(
                    out_script, out_error, line_no,
                    "expected TARGET [TIMEOUT], where TARGET is NAME or NAME@FX,FY");
            }
            wui_tk_status tgt_st = script_parse_target_ref(
                &out_script->arena, args[0], &cmd->target, &cmd->x, &cmd->y);
            if (tgt_st == WUI_TK_ERR_OUT_OF_MEMORY) {
                wui_tk_script_destroy(out_script);
                return WUI_TK_ERR_OUT_OF_MEMORY;
            }
            if (tgt_st != WUI_TK_OK) {
                return script_fail_parse(
                    out_script, out_error, line_no,
                    "expected TARGET [TIMEOUT], where TARGET is NAME or NAME@FX,FY");
            }
            cmd->kind = wui_tk_str_eq(word, WUI_TK_LIT("click-target")) ? WUI_TK_SCRIPT_CLICK_TARGET
                : (wui_tk_str_eq(word, WUI_TK_LIT("doubleclick-target")) ? WUI_TK_SCRIPT_DOUBLE_CLICK_TARGET
                   : (wui_tk_str_eq(word, WUI_TK_LIT("tripleclick-target")) ? WUI_TK_SCRIPT_TRIPLE_CLICK_TARGET
                      : (wui_tk_str_eq(word, WUI_TK_LIT("quadclick-target")) ? WUI_TK_SCRIPT_QUAD_CLICK_TARGET
                         : (wui_tk_str_eq(word, WUI_TK_LIT("rightclick-target")) ? WUI_TK_SCRIPT_RIGHT_CLICK_TARGET
                            : (wui_tk_str_eq(word, WUI_TK_LIT("hover-target")) ? WUI_TK_SCRIPT_HOVER_TARGET
                               : WUI_TK_SCRIPT_WAIT_TARGET)))));
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("wheel-target"))) {
            cmd->seconds = 15.0;
            if (nargs > 2u) {
                double to = 0.0;
                if (script_parse_double(args[nargs - 1u], &to)) {
                    cmd->seconds = to;
                    nargs--;
                }
            }
            double dy = 0.0;
            float dy_f = 0.0f;
            if (nargs != 2u ||
                !script_parse_double(args[1], &dy) ||
                !script_double_to_float(dy, &dy_f) ||
                dy_f == 0.0f) {
                return script_fail_parse(
                    out_script, out_error, line_no,
                    "expected TARGET DY [TIMEOUT], where TARGET is NAME or NAME@FX,FY and DY is a nonzero number of wheel notches");
            }
            wui_tk_status tgt_st = script_parse_target_ref(
                &out_script->arena, args[0], &cmd->target, &cmd->x, &cmd->y);
            if (tgt_st == WUI_TK_ERR_OUT_OF_MEMORY) {
                wui_tk_script_destroy(out_script);
                return WUI_TK_ERR_OUT_OF_MEMORY;
            }
            if (tgt_st != WUI_TK_OK) {
                return script_fail_parse(
                    out_script, out_error, line_no,
                    "expected TARGET DY [TIMEOUT], where TARGET is NAME or NAME@FX,FY and DY is a nonzero number of wheel notches");
            }
            cmd->kind = WUI_TK_SCRIPT_WHEEL_TARGET;
            cmd->wheel_y = dy_f;
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("drag-target"))) {
            cmd->seconds = 15.0;
            if (nargs > 2u) {
                double to = 0.0;
                if (script_parse_double(args[nargs - 1u], &to)) {
                    cmd->seconds = to;
                    nargs--;
                }
            }
            if (nargs != 2u) {
                return script_fail_parse(
                    out_script, out_error, line_no,
                    "expected TARGET TARGET2 [TIMEOUT], where each TARGET is NAME or NAME@FX,FY");
            }
            wui_tk_status t1_st = script_parse_target_ref(
                &out_script->arena, args[0], &cmd->target, &cmd->x, &cmd->y);
            if (t1_st == WUI_TK_ERR_OUT_OF_MEMORY) {
                wui_tk_script_destroy(out_script);
                return WUI_TK_ERR_OUT_OF_MEMORY;
            }
            if (t1_st != WUI_TK_OK) {
                return script_fail_parse(
                    out_script, out_error, line_no,
                    "expected TARGET TARGET2 [TIMEOUT], where each TARGET is NAME or NAME@FX,FY");
            }
            wui_tk_status t2_st = script_parse_target_ref(
                &out_script->arena, args[1], &cmd->target2, &cmd->x2, &cmd->y2);
            if (t2_st == WUI_TK_ERR_OUT_OF_MEMORY) {
                wui_tk_script_destroy(out_script);
                return WUI_TK_ERR_OUT_OF_MEMORY;
            }
            if (t2_st != WUI_TK_OK) {
                return script_fail_parse(
                    out_script, out_error, line_no,
                    "expected TARGET TARGET2 [TIMEOUT], where each TARGET is NAME or NAME@FX,FY");
            }
            cmd->kind = WUI_TK_SCRIPT_DRAG_TARGET;
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("expect-log")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("expect-no-log")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("expect-tooltip"))) {
            bool is_tooltip = wui_tk_str_eq(word, WUI_TK_LIT("expect-tooltip"));
            bool is_expect = is_tooltip || wui_tk_str_eq(word, WUI_TK_LIT("expect-log"));
            cmd->kind = is_tooltip ? WUI_TK_SCRIPT_EXPECT_TOOLTIP
                : (is_expect ? WUI_TK_SCRIPT_EXPECT_LOG : WUI_TK_SCRIPT_EXPECT_NO_LOG);
            double timeout = 30.0;
            wui_tk_str pat = rest;
            if (is_expect) {
                size_t last_sp = pat.len;
                for (size_t i = pat.len; i > 0u; i--) {
                    char c = pat.data[i - 1u];
                    if (c == ' ' || c == '\t') {
                        last_sp = i - 1u;
                        break;
                    }
                }
                if (last_sp < pat.len) {
                    wui_tk_str tail = script_trim_ws(wui_tk_str_slice(pat, last_sp + 1u, pat.len));
                    double num = 0.0;
                    if (script_parse_double(tail, &num)) {
                        timeout = num;
                        pat = script_trim_ws(wui_tk_str_slice(pat, 0u, last_sp));
                    }
                }
            }
            cmd->seconds = timeout;
            if (wui_tk_str_is_empty(pat)) {
                return script_fail_parse(out_script, out_error, line_no, "expected a regular expression");
            }
            if (!script_dup_str(&out_script->arena, pat, &cmd->text)) {
                wui_tk_script_destroy(out_script);
                return WUI_TK_ERR_OUT_OF_MEMORY;
            }
            char rx_err[192];
            if (!script_validate_regex(cmd->text, rx_err, sizeof(rx_err))) {
                char msg[256];
                snprintf(msg, sizeof(msg), "invalid regular expression: %s", rx_err);
                return script_fail_parse(out_script, out_error, line_no, msg);
            }
        } else {
            char msg[160];
            size_t shown = word.len > 128u ? 128u : word.len;
            snprintf(msg, sizeof(msg), "unknown command \"%.*s\"", (int)shown, word.data);
            return script_fail_parse(out_script, out_error, line_no, msg);
        }

        out_script->count++;
    }

    return WUI_TK_OK;
}

void wui_tk_script_destroy(wui_tk_script *script) {
    if (!script) {
        return;
    }
    wui_tk_arena_destroy(&script->arena);
    memset(script, 0, sizeof(*script));
}

void wui_tk_script_runner_init(
    wui_tk_script_runner *runner,
    const wui_tk_script *script) {
    if (!runner) {
        return;
    }
    memset(runner, 0, sizeof(*runner));
    runner->script = script;
    runner->initialized = 1u;
    runner->phase_start_sec = -1.0;
    runner->wait_start_sec = -1.0;
    runner->idle_since_sec = -1.0;
    runner->mouse_pos = wui_tk_vec2f_make(-10000.0f, -10000.0f);
}

void wui_tk_script_runner_destroy(wui_tk_script_runner *runner) {
    if (!runner) {
        return;
    }
    for (size_t i = 0u; i < runner->captured_log_count; i++) {
        free(runner->captured_logs[i]);
    }
    free(runner->captured_logs);
    memset(runner, 0, sizeof(*runner));
}

wui_tk_status wui_tk_script_runner_push_log(
    wui_tk_script_runner *runner,
    wui_tk_str line) {
    if (!runner) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (wui_tk_str_is_empty(line)) {
        return WUI_TK_OK;
    }
    if (line.len >= SIZE_MAX) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (runner->captured_log_count == runner->captured_log_cap) {
        size_t next_cap = runner->captured_log_cap > 0u ? runner->captured_log_cap * 2u : 64u;
        if (next_cap < runner->captured_log_cap || next_cap > SIZE_MAX / sizeof(char *)) {
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        char **grown = (char **)realloc(runner->captured_logs, next_cap * sizeof(char *));
        if (!grown) {
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        runner->captured_logs = grown;
        runner->captured_log_cap = next_cap;
    }
    char *copy = (char *)malloc(line.len + 1u);
    if (!copy) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    memcpy(copy, line.data, line.len);
    copy[line.len] = '\0';
    runner->captured_logs[runner->captured_log_count++] = copy;
    return WUI_TK_OK;
}

static void runner_advance(wui_tk_script_runner *r) {
    r->next_index++;
    r->phase = 0;
    r->phase_start_sec = -1.0;
    r->wait_start_sec = -1.0;
    r->idle_since_sec = -1.0;
    r->is_aimed = 0u;
}

static uint64_t runner_time_ms(double now_seconds) {
    if (!(now_seconds > 0.0) || !isfinite(now_seconds)) {
        return 0u;
    }
    double ms = floor(now_seconds * 1000.0 + 0.5);
    if (ms >= (double)UINT64_MAX) {
        return UINT64_MAX;
    }
    return (uint64_t)ms;
}

static int32_t runner_floor_to_i32(float v) {
    /* (float)INT32_MAX rounds up to 2^31 (2147483648.0f), so saturate at +-2^31 before casting. */
    if (v >= 2147483648.0f) {
        return INT32_MAX;
    }
    if (v <= -2147483648.0f) {
        return INT32_MIN;
    }
    if (!isfinite(v)) {
        return 0;
    }
    return (int32_t)floorf(v);
}

static int32_t runner_round_to_i32(float v) {
    if (v >= 2147483648.0f) {
        return INT32_MAX;
    }
    if (v <= -2147483648.0f) {
        return INT32_MIN;
    }
    if (!isfinite(v)) {
        return 0;
    }
    double r = round((double)v);
    if (r >= (double)INT32_MAX) {
        return INT32_MAX;
    }
    if (r <= (double)INT32_MIN) {
        return INT32_MIN;
    }
    return (int32_t)r;
}

static wui_tk_vec2i runner_pos_i(wui_tk_vec2f p) {
    return wui_tk_vec2i_make(runner_floor_to_i32(p.x), runner_floor_to_i32(p.y));
}

static void runner_dispatch_event(
    wui_tk_surface *surface,
    const wui_tk_script_host *host,
    const wui_tk_ui_event *ev) {
    if (host && host->on_event) {
        host->on_event(host->userdata, ev);
    }
    if (surface) {
        (void)wui_tk_surface_dispatch(surface, ev);
    }
}

static bool runner_fail(
    wui_tk_script_runner *r,
    const wui_tk_script_cmd *cmd,
    const char *reason,
    const wui_tk_script_host *host) {
    r->failed = 1u;
    r->failure_line = cmd ? cmd->line : 0;
    r->failure_reason = reason ? wui_tk_cstr(reason) : WUI_TK_LIT("");
    if (host && host->on_failure && reason) {
        host->on_failure(host->userdata, r->failure_line, r->failure_reason);
    }
    if (!wui_tk_str_is_empty(r->failure_screenshot) && host && host->on_screenshot) {
        host->on_screenshot(host->userdata, r->failure_screenshot);
        r->failure_capture_pending = 1u;
        return true;
    }
    r->next_index = r->script ? r->script->count : 0u;
    return false;
}

static bool runner_is_own_script_log(const char *line) {
    const char *colon = line ? strstr(line, ": ") : NULL;
    return colon && strncmp(colon + 2, "Script ", 7u) == 0;
}

static void runner_collect_logs(wui_tk_script_runner *r, const wui_tk_script_host *host) {
    if (!host || !host->take_logs) {
        return;
    }
    wui_tk_arena scratch = {0};
    if (wui_tk_arena_init(&scratch, 4096u) != WUI_TK_OK) {
        return;
    }
    wui_tk_str *lines = NULL;
    size_t count = 0u;
    if (host->take_logs(host->userdata, &scratch, &lines, &count) && lines && count > 0u) {
        for (size_t i = 0u; i < count; i++) {
            if (wui_tk_script_runner_push_log(r, lines[i]) != WUI_TK_OK) {
                break;
            }
        }
    }
    wui_tk_arena_destroy(&scratch);
}

static bool script_str_eq_cstr(wui_tk_str s, const char *cstr) {
    if (!cstr || wui_tk_str_is_empty(s)) {
        return false;
    }
    return strlen(cstr) == s.len && memcmp(cstr, s.data, s.len) == 0;
}

static bool script_class_matches(const char *style_class, wui_tk_str needle) {
    if (!style_class || wui_tk_str_is_empty(needle)) {
        return false;
    }
    if (script_str_eq_cstr(needle, style_class)) {
        return true;
    }
    const char *p = style_class;
    while (*p) {
        while (*p == ' ' || *p == '\t') {
            p++;
        }
        const char *start = p;
        while (*p && *p != ' ' && *p != '\t') {
            p++;
        }
        size_t len = (size_t)(p - start);
        if (len == needle.len && memcmp(start, needle.data, len) == 0) {
            return true;
        }
    }
    return false;
}

static const char *script_widget_accessible_name(const wui_tk_widget *w) {
    if (!w) {
        return NULL;
    }
    if (w->impl.accessible_name && w->impl.accessible_name[0] != '\0') {
        return w->impl.accessible_name;
    }
    if (!w->impl.accessibility_ignored && w->ops && w->ops->accessibility) {
        wui_tk_accessibility_node_spec spec = {0};
        if (w->ops->accessibility(w, &spec) && spec.name && spec.name[0] != '\0') {
            return spec.name;
        }
    }
    return NULL;
}

typedef enum script_match_mode {
    SCRIPT_MATCH_DEBUG_KEY = 0,
    SCRIPT_MATCH_STYLE_ID = 1,
    SCRIPT_MATCH_STYLE_CLASS = 2,
    SCRIPT_MATCH_ACCESSIBLE_NAME = 3
} script_match_mode;

static bool script_widget_matches(
    const wui_tk_widget *w,
    script_match_mode mode,
    wui_tk_str needle) {
    if (!wui_tk_widget_visible(w) || wui_tk_rect2i_is_empty(wui_tk_widget_bounds(w))) {
        return false;
    }
    switch (mode) {
    case SCRIPT_MATCH_DEBUG_KEY:
        return script_str_eq_cstr(needle, w->impl.debug_key);
    case SCRIPT_MATCH_STYLE_ID:
        return script_str_eq_cstr(needle, w->impl.style_id);
    case SCRIPT_MATCH_STYLE_CLASS:
        return script_class_matches(w->impl.style_class, needle);
    case SCRIPT_MATCH_ACCESSIBLE_NAME:
        return script_str_eq_cstr(needle, script_widget_accessible_name(w));
    default:
        return false;
    }
}

static const wui_tk_widget *script_find_in_tree(
    const wui_tk_widget *w,
    script_match_mode mode,
    wui_tk_str needle) {
    if (!w || w->impl.destroyed || w->impl.hidden) {
        return NULL;
    }
    if (script_widget_matches(w, mode, needle)) {
        return w;
    }
    for (const wui_tk_widget *c = w->first_child; c; c = c->next_sibling) {
        const wui_tk_widget *hit = script_find_in_tree(c, mode, needle);
        if (hit) {
            return hit;
        }
    }
    return NULL;
}

static const wui_tk_widget *script_find_plain_in_tree(
    const wui_tk_widget *top,
    wui_tk_str name) {
    if (!top) {
        return NULL;
    }
    const wui_tk_widget *hit = script_find_in_tree(top, SCRIPT_MATCH_DEBUG_KEY, name);
    if (hit) return hit;
    hit = script_find_in_tree(top, SCRIPT_MATCH_STYLE_ID, name);
    if (hit) return hit;
    return script_find_in_tree(top, SCRIPT_MATCH_ACCESSIBLE_NAME, name);
}

static const wui_tk_widget *script_find_via_debug_selector(
    wui_tk_surface *surface,
    wui_tk_str selector) {
    const wui_tk_widget *root = wui_tk_surface_root(surface);
    if (!root || wui_tk_str_is_empty(selector)) {
        return NULL;
    }
    char stack_buf[256];
    char *heap_buf = NULL;
    const char *cstr = stack_buf;
    if (selector.len < sizeof(stack_buf)) {
        memcpy(stack_buf, selector.data, selector.len);
        stack_buf[selector.len] = '\0';
    } else {
        if (selector.len >= SIZE_MAX) {
            return NULL;
        }
        heap_buf = (char *)malloc(selector.len + 1u);
        if (!heap_buf) {
            return NULL;
        }
        memcpy(heap_buf, selector.data, selector.len);
        heap_buf[selector.len] = '\0';
        cstr = heap_buf;
    }
    const wui_tk_widget *hit = wui_tk_debug_find(root, cstr);
    free(heap_buf);
    if (!hit || !wui_tk_widget_visible(hit) || wui_tk_rect2i_is_empty(wui_tk_widget_bounds(hit))) {
        return NULL;
    }
    return hit;
}

static bool runner_resolve_surface_target(
    wui_tk_surface *surface,
    wui_tk_str name,
    bool reveal,
    wui_tk_script_target *out_target) {
    if (!surface || wui_tk_str_is_empty(name)) {
        return false;
    }
    /* Ensure layout and bounds reflect pending widget or viewport mutations before lookup. */
    wui_tk_surface_prepare(surface);

    const wui_tk_widget *hit = NULL;
    char prefix = name.data[0];
    if (prefix == '/' || prefix == '~') {
        hit = script_find_via_debug_selector(surface, name);
    } else if (prefix == '#' || prefix == '.' || prefix == '@') {
        wui_tk_str body = wui_tk_str_slice(name, 1u, name.len);
        if (!wui_tk_str_is_empty(body)) {
            script_match_mode mode = (prefix == '#') ? SCRIPT_MATCH_STYLE_ID
                : (prefix == '.' ? SCRIPT_MATCH_STYLE_CLASS : SCRIPT_MATCH_DEBUG_KEY);
            for (size_t i = wui_tk_surface_overlay_count(surface); i > 0u && !hit; i--) {
                hit = script_find_in_tree(wui_tk_surface_overlay_at(surface, i - 1u), mode, body);
            }
            if (!hit) {
                hit = script_find_in_tree(wui_tk_surface_root(surface), mode, body);
            }
        }
    } else {
        for (size_t i = wui_tk_surface_overlay_count(surface); i > 0u && !hit; i--) {
            hit = script_find_plain_in_tree(wui_tk_surface_overlay_at(surface, i - 1u), name);
        }
        if (!hit) {
            hit = script_find_plain_in_tree(wui_tk_surface_root(surface), name);
        }
    }

    if (!hit) {
        return false;
    }
    /* A pointer command scrolls its target into view first, as WebDriver does before it
       clicks an element, so that it acts on the on-screen rectangle. */
    if (reveal) {
        (void)wui_tk_widget_scroll_into_view((wui_tk_widget *)hit);
    }
    wui_tk_rect2i b = wui_tk_widget_bounds(hit);
    out_target->rect = wui_tk_rect2f_make(
        (float)b.x, (float)b.y, (float)b.width, (float)b.height);
    out_target->widget = hit;
    out_target->viewport = 0u;
    out_target->enabled =
        ((wui_tk_widget_style_pseudo(hit) & WUI_TK_CSS_PSEUDO_DISABLED) == 0u) ? 1u : 0u;
    return true;
}

static bool runner_lookup_target(
    wui_tk_surface *surface,
    const wui_tk_script_host *host,
    wui_tk_str name,
    bool reveal,
    wui_tk_script_target *out_target,
    bool *aon_surface) {
    if (aon_surface) {
        *aon_surface = false;
    }
    memset(out_target, 0, sizeof(*out_target));
    out_target->enabled = 1u;
    if (host && host->resolve_target_ex &&
        host->resolve_target_ex(host->userdata, name, out_target)) {
        return true;
    }
    memset(out_target, 0, sizeof(*out_target));
    out_target->enabled = 1u;
    if (host && host->resolve_target &&
        host->resolve_target(host->userdata, name, &out_target->rect)) {
        return true;
    }
    memset(out_target, 0, sizeof(*out_target));
    bool found = runner_resolve_surface_target(surface, name, reveal, out_target);
    if (aon_surface) {
        *aon_surface = found;
    }
    return found;
}

/* Aims a drag-target destination again after the press, scrolling it into view as
   Playwright's dragTo does, so that a drag reaches a destination that does not fit in a
   scroll container's viewport together with its source. Revealing the destination before
   the press would move the source away from the aimed point. A destination that the
   lookup no longer finds keeps the point aimed before the press. */
static void runner_reaim_drop(wui_tk_script_runner *runner, wui_tk_surface *surface) {
    wui_tk_script_cmd *aimed = &runner->aimed_cmd;
    if (!runner->is_aimed || wui_tk_str_is_empty(aimed->target2) ||
        runner->next_index >= runner->script->count) {
        return;
    }
    const wui_tk_script_cmd *cmd = &runner->script->commands[runner->next_index];
    wui_tk_script_target to = { 0 };
    if (runner_resolve_surface_target(surface, aimed->target2, true, &to) && to.enabled) {
        aimed->x2 = to.rect.x + to.rect.width * cmd->x2;
        aimed->y2 = to.rect.y + to.rect.height * cmd->y2;
    }
}

static void runner_dispatch_drop_files(
    wui_tk_surface *surface,
    const wui_tk_script_host *host,
    const wui_tk_str *paths,
    size_t count,
    uint64_t time_ms) {
    if (count == 0u || !paths) {
        return;
    }
    size_t total = 0u;
    for (size_t i = 0u; i < count; i++) {
        if (i > 0u) {
            if (total == SIZE_MAX) return;
            total += 1u;
        }
        if (paths[i].len > SIZE_MAX - total) return;
        total += paths[i].len;
    }
    char stack_buf[512];
    char *heap_buf = NULL;
    char *dst = stack_buf;
    if (total >= sizeof(stack_buf)) {
        if (total >= SIZE_MAX) {
            return;
        }
        heap_buf = (char *)malloc(total + 1u);
        if (!heap_buf) {
            return;
        }
        dst = heap_buf;
    }
    size_t pos = 0u;
    for (size_t i = 0u; i < count; i++) {
        if (i > 0u) {
            dst[pos++] = '\n';
        }
        if (paths[i].len > 0u && paths[i].data) {
            memcpy(dst + pos, paths[i].data, paths[i].len);
            pos += paths[i].len;
        }
    }
    dst[pos] = '\0';
    wui_tk_ui_event ev = wui_tk_ui_event_drop_files(dst, pos, time_ms);
    runner_dispatch_event(surface, host, &ev);
    free(heap_buf);
}

wui_tk_script_run_status wui_tk_script_runner_step(
    wui_tk_script_runner *runner,
    wui_tk_surface *surface,
    double now_seconds,
    bool is_idle,
    const wui_tk_script_host *host) {
    if (!runner || !runner->script) {
        return WUI_TK_SCRIPT_FAILED;
    }
    if (!runner->initialized) {
        runner->initialized = 1u;
        runner->phase_start_sec = -1.0;
        runner->wait_start_sec = -1.0;
        runner->idle_since_sec = -1.0;
        runner->mouse_pos = wui_tk_vec2f_make(-10000.0f, -10000.0f);
    }
    if (runner->failure_capture_pending) {
        if (host && host->is_capture_pending && host->is_capture_pending(host->userdata)) {
            return WUI_TK_SCRIPT_RUNNING;
        }
        runner->failure_capture_pending = 0u;
        runner->next_index = runner->script->count;
        return WUI_TK_SCRIPT_FAILED;
    }
    if (runner->failed) {
        return WUI_TK_SCRIPT_FAILED;
    }
    runner_collect_logs(runner, host);

    if (runner->done || runner->next_index >= runner->script->count) {
        runner->done = 1u;
        return WUI_TK_SCRIPT_DONE;
    }

    const wui_tk_script_cmd *cmd = &runner->script->commands[runner->next_index];
    uint32_t kind = cmd->kind;

    if ((kind == WUI_TK_SCRIPT_CLICK_TARGET ||
         kind == WUI_TK_SCRIPT_DOUBLE_CLICK_TARGET ||
         kind == WUI_TK_SCRIPT_TRIPLE_CLICK_TARGET ||
         kind == WUI_TK_SCRIPT_QUAD_CLICK_TARGET ||
         kind == WUI_TK_SCRIPT_RIGHT_CLICK_TARGET ||
         kind == WUI_TK_SCRIPT_DRAG_TARGET ||
         kind == WUI_TK_SCRIPT_WHEEL_TARGET ||
         kind == WUI_TK_SCRIPT_HOVER_TARGET ||
         kind == WUI_TK_SCRIPT_WAIT_TARGET) && !runner->is_aimed) {
        if (runner->wait_start_sec < 0.0) runner->wait_start_sec = now_seconds;
        wui_tk_script_target from = {0};
        wui_tk_script_target to = {0};
        bool drag = (kind == WUI_TK_SCRIPT_DRAG_TARGET);
        bool to_surface = false;
        bool ok_from = runner_lookup_target(
            surface, host, cmd->target, kind != WUI_TK_SCRIPT_WAIT_TARGET, &from, NULL);
        bool ok_to = drag
            ? runner_lookup_target(surface, host, cmd->target2, false, &to, &to_surface)
            : true;
        if (!ok_from || !from.enabled || (drag && (!ok_to || !to.enabled))) {
            if (now_seconds - runner->wait_start_sec <= cmd->seconds) {
                return WUI_TK_SCRIPT_RUNNING;
            }
            const char *reason = (ok_from && !from.enabled) || (drag && ok_to && !to.enabled)
                ? "target is disabled"
                : "target lookup timed out";
            runner_fail(runner, cmd, reason, host);
            return runner->failure_capture_pending ? WUI_TK_SCRIPT_RUNNING : WUI_TK_SCRIPT_FAILED;
        }
        if (kind == WUI_TK_SCRIPT_WAIT_TARGET) {
            runner_advance(runner);
            return (runner->next_index >= runner->script->count)
                ? (runner->done = 1u, WUI_TK_SCRIPT_DONE)
                : WUI_TK_SCRIPT_RUNNING;
        }
        if (drag && to.viewport != from.viewport) {
            runner_fail(runner, cmd, "targets are in different windows", host);
            return runner->failure_capture_pending ? WUI_TK_SCRIPT_RUNNING : WUI_TK_SCRIPT_FAILED;
        }

        runner->aimed_cmd = *cmd;
        runner->aimed_cmd.kind = drag ? WUI_TK_SCRIPT_DRAG
            : (kind == WUI_TK_SCRIPT_WHEEL_TARGET ? WUI_TK_SCRIPT_WHEEL
               : (kind == WUI_TK_SCRIPT_HOVER_TARGET ? WUI_TK_SCRIPT_HOVER
                  : (kind == WUI_TK_SCRIPT_DOUBLE_CLICK_TARGET ? WUI_TK_SCRIPT_DOUBLE_CLICK
                     : (kind == WUI_TK_SCRIPT_TRIPLE_CLICK_TARGET ? WUI_TK_SCRIPT_TRIPLE_CLICK
                        : (kind == WUI_TK_SCRIPT_QUAD_CLICK_TARGET ? WUI_TK_SCRIPT_QUAD_CLICK
                           : (kind == WUI_TK_SCRIPT_RIGHT_CLICK_TARGET ? WUI_TK_SCRIPT_RIGHT_CLICK
                              : WUI_TK_SCRIPT_CLICK))))));
        runner->aimed_cmd.x = from.rect.x + from.rect.width * cmd->x;
        runner->aimed_cmd.y = from.rect.y + from.rect.height * cmd->y;
        if (drag) {
            runner->aimed_cmd.x2 = to.rect.x + to.rect.width * cmd->x2;
            runner->aimed_cmd.y2 = to.rect.y + to.rect.height * cmd->y2;
            /* Only a surface-resolved destination is aimed again after the press; a
               host-resolved one keeps the rectangle that the host reported. */
            if (!to_surface) {
                runner->aimed_cmd.target2 = (wui_tk_str){ 0 };
            }
        }
        runner->aimed_viewport = from.viewport;
        runner->is_aimed = 1u;
        runner->phase = 0;
        cmd = &runner->aimed_cmd;
        kind = cmd->kind;
    } else if (runner->is_aimed) {
        cmd = &runner->aimed_cmd;
        kind = cmd->kind;
    }

    uint64_t t_ms = runner_time_ms(now_seconds);

    switch (kind) {
    case WUI_TK_SCRIPT_WAIT:
        if (runner->wait_start_sec < 0.0) {
            runner->wait_start_sec = now_seconds;
        }
        if (now_seconds - runner->wait_start_sec >= cmd->seconds) {
            runner_advance(runner);
        }
        break;

    case WUI_TK_SCRIPT_WAIT_IDLE:
        if (runner->wait_start_sec < 0.0) {
            runner->wait_start_sec = now_seconds;
        }
        if (is_idle) {
            if (runner->idle_since_sec < 0.0) runner->idle_since_sec = now_seconds;
            if (now_seconds - runner->idle_since_sec >= 0.05) {
                runner_advance(runner);
            }
        } else {
            runner->idle_since_sec = -1.0;
            if (now_seconds - runner->wait_start_sec > cmd->seconds) {
                runner_fail(runner, cmd, "wait-idle timed out", host);
                return runner->failure_capture_pending ? WUI_TK_SCRIPT_RUNNING : WUI_TK_SCRIPT_FAILED;
            }
        }
        break;

    case WUI_TK_SCRIPT_CLICK:
    case WUI_TK_SCRIPT_RIGHT_CLICK: {
        uint32_t btn = (kind == WUI_TK_SCRIPT_RIGHT_CLICK)
            ? (uint32_t)WUI_TK_POINTER_BUTTON_SECONDARY
            : (uint32_t)WUI_TK_POINTER_BUTTON_PRIMARY;
        runner->mouse_pos = wui_tk_vec2f_make(cmd->x, cmd->y);
        wui_tk_pointer_event pe = {0};
        pe.pos = runner_pos_i(runner->mouse_pos);
        pe.button = btn;
        pe.mods = runner->alt_held ? (uint32_t)WUI_TK_UI_MOD_ALT : 0u;
        if (runner->phase == 0) {
            runner->mouse_down[btn] = 1u;
            pe.kind = WUI_TK_POINTER_PRESS;
            wui_tk_ui_event ev = wui_tk_ui_event_pointer(pe, t_ms);
            runner_dispatch_event(surface, host, &ev);
            runner->phase = 1;
        } else {
            runner->mouse_down[btn] = 0u;
            pe.kind = WUI_TK_POINTER_RELEASE;
            wui_tk_ui_event ev = wui_tk_ui_event_pointer(pe, t_ms);
            runner_dispatch_event(surface, host, &ev);
            runner->clicks++;
            runner_advance(runner);
        }
        break;
    }

    case WUI_TK_SCRIPT_DOUBLE_CLICK:
    case WUI_TK_SCRIPT_TRIPLE_CLICK:
    case WUI_TK_SCRIPT_QUAD_CLICK: {
        uint32_t total_clicks = kind == WUI_TK_SCRIPT_QUAD_CLICK ? 4u
            : (kind == WUI_TK_SCRIPT_TRIPLE_CLICK ? 3u : 2u);
        uint32_t btn = (uint32_t)WUI_TK_POINTER_BUTTON_PRIMARY;
        uint32_t click_idx = (uint32_t)(runner->phase / 2);
        bool is_release = (runner->phase % 2) != 0;
        bool is_final = runner->phase >= (int32_t)(total_clicks * 2u - 1u);
        uint32_t interval = wui_tk_surface_double_click_interval_ms(surface);
        runner->mouse_pos = wui_tk_vec2f_make(cmd->x, cmd->y);
        wui_tk_pointer_event pe = {0};
        pe.pos = runner_pos_i(runner->mouse_pos);
        pe.button = btn;
        pe.clicks = (uint8_t)(click_idx + 1u);
        pe.mods = runner->alt_held ? (uint32_t)WUI_TK_UI_MOD_ALT : 0u;
        uint64_t ev_ms = t_ms;
        if (!is_release) {
            if (click_idx == 0u) {
                runner->last_click_ms = t_ms;
            } else {
                /* Clamp consecutive presses to half the double-click interval so slow
                 * synthetic frame steps register the full multi-click gesture while
                 * keeping all press and release timestamps monotonically ordered. */
                if (ev_ms < runner->last_click_ms) {
                    ev_ms = runner->last_click_ms;
                }
                if (interval > 0u) {
                    uint64_t max_press_delta = interval > 1u
                        ? (uint64_t)(interval / 2u) : (uint64_t)interval;
                    if (ev_ms - runner->last_click_ms > max_press_delta) {
                        ev_ms = runner->last_click_ms + max_press_delta;
                    }
                }
                runner->last_click_ms = ev_ms;
            }
            runner->mouse_down[btn] = 1u;
            pe.kind = WUI_TK_POINTER_PRESS;
            wui_tk_ui_event ev = wui_tk_ui_event_pointer(pe, ev_ms);
            runner_dispatch_event(surface, host, &ev);
            runner->phase++;
        } else {
            if (ev_ms < runner->last_click_ms) {
                ev_ms = runner->last_click_ms;
            }
            if (!is_final && interval > 0u) {
                uint64_t max_rel_delta = (uint64_t)(interval / 4u);
                if (ev_ms - runner->last_click_ms > max_rel_delta) {
                    ev_ms = runner->last_click_ms + max_rel_delta;
                }
            }
            runner->mouse_down[btn] = 0u;
            pe.kind = WUI_TK_POINTER_RELEASE;
            wui_tk_ui_event ev = wui_tk_ui_event_pointer(pe, ev_ms);
            runner_dispatch_event(surface, host, &ev);
            if (is_final) {
                runner->clicks++;
                runner_advance(runner);
            } else {
                runner->phase++;
            }
        }
        break;
    }

    case WUI_TK_SCRIPT_HOVER: {
        runner->mouse_pos = wui_tk_vec2f_make(cmd->x, cmd->y);
        wui_tk_pointer_event pe = {0};
        pe.pos = runner_pos_i(runner->mouse_pos);
        pe.kind = WUI_TK_POINTER_MOTION;
        pe.mods = runner->alt_held ? (uint32_t)WUI_TK_UI_MOD_ALT : 0u;
        wui_tk_ui_event ev = wui_tk_ui_event_pointer(pe, t_ms);
        runner_dispatch_event(surface, host, &ev);
        runner_advance(runner);
        break;
    }

    case WUI_TK_SCRIPT_DRAG: {
        wui_tk_pointer_event pe = {0};
        pe.button = (uint32_t)WUI_TK_POINTER_BUTTON_PRIMARY;
        if (runner->phase == 0) {
            runner->mouse_pos = wui_tk_vec2f_make(cmd->x, cmd->y);
            runner->mouse_down[WUI_TK_POINTER_BUTTON_PRIMARY] = 1u;
            if (cmd->alt) runner->alt_held = 1u;
            pe.pos = runner_pos_i(runner->mouse_pos);
            pe.kind = WUI_TK_POINTER_PRESS;
            pe.mods = runner->alt_held ? (uint32_t)WUI_TK_UI_MOD_ALT : 0u;
            wui_tk_ui_event ev = wui_tk_ui_event_pointer(pe, t_ms);
            runner_dispatch_event(surface, host, &ev);
            runner->phase = 1;
        } else if (runner->phase == 1) {
            runner_reaim_drop(runner, surface);
            runner->mouse_pos = wui_tk_vec2f_make(cmd->x2, cmd->y2);
            pe.pos = runner_pos_i(runner->mouse_pos);
            pe.kind = WUI_TK_POINTER_MOTION;
            pe.mods = runner->alt_held ? (uint32_t)WUI_TK_UI_MOD_ALT : 0u;
            wui_tk_ui_event ev = wui_tk_ui_event_pointer(pe, t_ms);
            runner_dispatch_event(surface, host, &ev);
            runner->phase = 2;
        } else {
            if (!cmd->hold) {
                runner->mouse_down[WUI_TK_POINTER_BUTTON_PRIMARY] = 0u;
                runner->alt_held = 0u;
                pe.pos = runner_pos_i(runner->mouse_pos);
                pe.kind = WUI_TK_POINTER_RELEASE;
                pe.mods = 0u;
                wui_tk_ui_event ev = wui_tk_ui_event_pointer(pe, t_ms);
                runner_dispatch_event(surface, host, &ev);
            }
            runner->drags++;
            runner_advance(runner);
        }
        break;
    }

    case WUI_TK_SCRIPT_RELEASE: {
        for (uint32_t b = 0u; b < WUI_TK_SCRIPT_MOUSE_BUTTON_COUNT; b++) {
            if (runner->mouse_down[b] != 0u) {
                runner->mouse_down[b] = 0u;
                wui_tk_pointer_event pe = {0};
                pe.pos = runner_pos_i(runner->mouse_pos);
                pe.kind = WUI_TK_POINTER_RELEASE;
                pe.button = b;
                pe.mods = 0u;
                wui_tk_ui_event ev = wui_tk_ui_event_pointer(pe, t_ms);
                runner_dispatch_event(surface, host, &ev);
            }
        }
        runner->alt_held = 0u;
        runner_advance(runner);
        break;
    }

    case WUI_TK_SCRIPT_WHEEL: {
        runner->mouse_pos = wui_tk_vec2f_make(cmd->x, cmd->y);
        wui_tk_pointer_event pe = {0};
        pe.pos = runner_pos_i(runner->mouse_pos);
        pe.kind = WUI_TK_POINTER_SCROLL;
        pe.button = cmd->wheel_y > 0.0f
            ? (uint32_t)WUI_TK_POINTER_WHEEL_UP
            : (uint32_t)WUI_TK_POINTER_WHEEL_DOWN;
        pe.mods = runner->alt_held ? (uint32_t)WUI_TK_UI_MOD_ALT : 0u;
        pe.notches = true;
        pe.scroll_y = cmd->wheel_y;
        pe.scroll_delta = cmd->wheel_y;
        int32_t lines = runner_round_to_i32(cmd->wheel_y);
        if (lines == 0 && isfinite(cmd->wheel_y) && cmd->wheel_y != 0.0f) {
            lines = cmd->wheel_y > 0.0f ? 1 : -1;
        }
        pe.scroll_lines = lines;
        wui_tk_ui_event ev = wui_tk_ui_event_pointer(pe, t_ms);
        runner_dispatch_event(surface, host, &ev);
        runner->wheels++;
        runner_advance(runner);
        break;
    }

    case WUI_TK_SCRIPT_KEY: {
#ifdef __APPLE__
        const wui_tk_edit_bindings bindings = WUI_TK_EDIT_BINDINGS_MACOS;
#else
        const wui_tk_edit_bindings bindings = WUI_TK_EDIT_BINDINGS_DEFAULT;
#endif
        wui_tk_key_event ke = {0};
        ke.key = (uint8_t)cmd->key;
        ke.text = cmd->codepoint;
        ke.mods = cmd->mods;
        ke.edit_unit = (uint8_t)wui_tk_edit_unit_for_mods(cmd->mods, bindings);
        ke.edit_command = (uint8_t)wui_tk_edit_command_for_key(
            cmd->key, cmd->codepoint, cmd->mods, bindings);
        ke.pressed = 1u;
        ke.action = (uint8_t)WUI_TK_UI_KEY_PRESS;
        wui_tk_ui_event press_ev = wui_tk_ui_event_key(ke, t_ms);
        runner_dispatch_event(surface, host, &press_ev);

        ke.pressed = 0u;
        ke.action = (uint8_t)WUI_TK_UI_KEY_RELEASE;
        wui_tk_ui_event rel_ev = wui_tk_ui_event_key(ke, t_ms);
        runner_dispatch_event(surface, host, &rel_ev);

        runner->keys++;
        runner_advance(runner);
        break;
    }

    case WUI_TK_SCRIPT_TYPE: {
        wui_tk_ui_event ev = wui_tk_ui_event_text(cmd->text.data, cmd->text.len, t_ms);
        runner_dispatch_event(surface, host, &ev);
        runner->texts++;
        runner_advance(runner);
        break;
    }

    case WUI_TK_SCRIPT_SCREENSHOT:
        if (runner->phase == 0) {
            if (host && host->on_screenshot) host->on_screenshot(host->userdata, cmd->text);
            if (host && host->is_capture_pending) {
                runner->phase = 1;
            } else {
                runner_advance(runner);
            }
        } else if (!host || !host->is_capture_pending || !host->is_capture_pending(host->userdata)) {
            runner_advance(runner);
        }
        break;

    case WUI_TK_SCRIPT_AUDIT_CENTERING:
        if (host && host->on_audit_centering) host->on_audit_centering(host->userdata, cmd->text);
        runner_advance(runner);
        break;

    case WUI_TK_SCRIPT_DROP:
        if (host && host->on_drop_files) {
            host->on_drop_files(host->userdata, cmd->paths, cmd->path_count);
        } else if (surface || (host && host->on_event)) {
            runner_dispatch_drop_files(surface, host, cmd->paths, cmd->path_count, t_ms);
        }
        runner->drops++;
        runner_advance(runner);
        break;

    case WUI_TK_SCRIPT_FILE_DIALOG:
        if (!host || !host->on_file_dialog ||
            !host->on_file_dialog(host->userdata, cmd->paths, cmd->path_count)) {
            runner_fail(runner, cmd, "host window has no file dialog handler", host);
            return runner->failure_capture_pending ? WUI_TK_SCRIPT_RUNNING : WUI_TK_SCRIPT_FAILED;
        }
        runner_advance(runner);
        break;

    case WUI_TK_SCRIPT_MARK_LOG:
        runner->log_mark = runner->captured_log_count;
        runner_advance(runner);
        break;

    case WUI_TK_SCRIPT_EXPECT_LOG: {
        if (runner->wait_start_sec < 0.0) runner->wait_start_sec = now_seconds;
        bool matched = false;
        for (size_t i = runner->log_mark; i < runner->captured_log_count; i++) {
            const char *ln = runner->captured_logs[i];
            if (!runner_is_own_script_log(ln) && script_regex_search(cmd->text, ln)) {
                matched = true;
                break;
            }
        }
        if (matched) {
            runner_advance(runner);
            break;
        }
        if (now_seconds - runner->wait_start_sec > cmd->seconds) {
            runner_fail(runner, cmd, "expected log message did not appear", host);
            return runner->failure_capture_pending ? WUI_TK_SCRIPT_RUNNING : WUI_TK_SCRIPT_FAILED;
        }
        break;
    }

    case WUI_TK_SCRIPT_EXPECT_TOOLTIP: {
        if (runner->wait_start_sec < 0.0) runner->wait_start_sec = now_seconds;
        const wui_tk_widget *tooltip = wui_tk_surface_tooltip_widget(surface);
        wui_tk_str shown = wui_tk_widget_text(tooltip);
        if (tooltip && shown.data && script_regex_search(cmd->text, shown.data)) {
            runner_advance(runner);
            break;
        }
        if (now_seconds - runner->wait_start_sec > cmd->seconds) {
            runner_fail(runner, cmd, "expected tooltip did not appear", host);
            return runner->failure_capture_pending ? WUI_TK_SCRIPT_RUNNING : WUI_TK_SCRIPT_FAILED;
        }
        break;
    }

    case WUI_TK_SCRIPT_EXPECT_NO_LOG: {
        for (size_t i = runner->log_mark; i < runner->captured_log_count; i++) {
            const char *ln = runner->captured_logs[i];
            if (!runner_is_own_script_log(ln) && script_regex_search(cmd->text, ln)) {
                runner_fail(runner, cmd, "unexpected log message appeared", host);
                return runner->failure_capture_pending ? WUI_TK_SCRIPT_RUNNING : WUI_TK_SCRIPT_FAILED;
            }
        }
        runner_advance(runner);
        break;
    }

    case WUI_TK_SCRIPT_FAILURE_SCREENSHOT:
        runner->failure_screenshot = cmd->text;
        runner_advance(runner);
        break;

    case WUI_TK_SCRIPT_QUIT:
        if (host && host->on_quit) host->on_quit(host->userdata);
        runner_advance(runner);
        break;

    default:
        runner_advance(runner);
        break;
    }

    if (runner->next_index >= runner->script->count) {
        runner->done = 1u;
        return WUI_TK_SCRIPT_DONE;
    }
    return WUI_TK_SCRIPT_RUNNING;
}
