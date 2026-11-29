/* Input replay script parser, deterministic runner, and named script target registry. */

#if !defined(_WIN32)
#  ifndef _POSIX_C_SOURCE
#    define _POSIX_C_SOURCE 200809L
#  endif
#  include <regex.h>
#endif

#include "wui_tk/script.h"

#include "base/grow.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32) && defined(WUI_TK_HAVE_THREADS)
#  include <pthread.h>
#elif !defined(_WIN32)
#  include <pthread.h>
#endif

/* ========================================================================= */
/* Named Script Target Registry (ScriptTargets parity)                       */
/* ========================================================================= */

typedef struct script_target_entry {
    char *name;
    size_t name_len;
    wui_tk_script_target target;
    uint64_t generation;
} script_target_entry;

static bool g_tgt_enabled = false;
static bool g_tgt_explicit_active = false;
static bool g_tgt_uses_explicit = false;
static uint64_t g_tgt_generation = 1u;
static const wui_tk_imm_ctx *g_tgt_last_ctx = NULL;
static uint64_t g_tgt_last_frame = 0u;
static uint64_t g_tgt_last_prune_gen = 0u;
static script_target_entry *g_tgt_items = NULL;
static uint32_t g_tgt_count = 0u;
static uint32_t g_tgt_cap = 0u;
static char *g_tgt_wanted = NULL;
static size_t g_tgt_wanted_len = 0u;
static size_t g_tgt_wanted_cap = 0u;

static char **g_log_lines = NULL;
static uint32_t g_log_count = 0u;
static uint32_t g_log_cap = 0u;

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
static SRWLOCK g_script_mu = SRWLOCK_INIT;
static void script_lock(void) { AcquireSRWLockExclusive(&g_script_mu); }
static void script_unlock(void) { ReleaseSRWLockExclusive(&g_script_mu); }
#else
static pthread_mutex_t g_script_mu = PTHREAD_MUTEX_INITIALIZER;
static void script_lock(void) { (void)pthread_mutex_lock(&g_script_mu); }
static void script_unlock(void) { (void)pthread_mutex_unlock(&g_script_mu); }
#endif

static uint64_t tgt_current_generation_locked(const wui_tk_imm_ctx *ctx) {
    if (!g_tgt_explicit_active && !g_tgt_uses_explicit && ctx) {
        uint64_t fi = wui_tk_imm_frame_index(ctx);
        if (ctx != g_tgt_last_ctx || fi != g_tgt_last_frame) {
            g_tgt_last_ctx = ctx;
            g_tgt_last_frame = fi;
            g_tgt_generation++;
        }
    }
    return g_tgt_generation;
}

static void tgt_prune_stale_locked(uint64_t gen) {
    if (g_tgt_count <= 512u || g_tgt_last_prune_gen == gen) {
        return;
    }
    g_tgt_last_prune_gen = gen;
    uint32_t dst = 0u;
    for (uint32_t i = 0u; i < g_tgt_count; i++) {
        if (gen > g_tgt_items[i].generation && (gen - g_tgt_items[i].generation) > 60u) {
            free(g_tgt_items[i].name);
        } else {
            if (dst != i) {
                g_tgt_items[dst] = g_tgt_items[i];
            }
            dst++;
        }
    }
    g_tgt_count = dst;
}

static wui_tk_rect2f tgt_transform_rect(wui_tk_rect2f r, wui_tk_xform tr) {
    wui_tk_vec2f p0 = wui_tk_xform_apply(tr, wui_tk_vec2f_make(r.x, r.y));
    wui_tk_vec2f p1 = wui_tk_xform_apply(tr, wui_tk_vec2f_make(r.x + r.width, r.y + r.height));
    float min_x = p0.x < p1.x ? p0.x : p1.x;
    float min_y = p0.y < p1.y ? p0.y : p1.y;
    float max_x = p0.x > p1.x ? p0.x : p1.x;
    float max_y = p0.y > p1.y ? p0.y : p1.y;
    return wui_tk_rect2f_from_minmax(min_x, min_y, max_x, max_y);
}

void wui_tk_script_targets_enable(bool enabled) {
    script_lock();
    g_tgt_enabled = enabled;
    script_unlock();
}

bool wui_tk_script_targets_is_enabled(void) {
    script_lock();
    bool en = g_tgt_enabled;
    script_unlock();
    return en;
}

void wui_tk_script_targets_mark_rect(
    wui_tk_imm_ctx *ctx,
    wui_tk_str name,
    wui_tk_rect2f local_rect,
    bool enabled,
    wui_tk_id id) {
    if (!ctx || wui_tk_str_is_empty(name)) {
        return;
    }
    const wui_tk_slice *sl = wui_tk_imm_active_slice(ctx);
    if (!sl) {
        return;
    }

    wui_tk_xform xf = (sl->current_xform_slot < sl->xform_count)
        ? sl->xforms[sl->current_xform_slot]
        : wui_tk_xform_identity();
    wui_tk_rect2f clip = (sl->current_clip_slot < sl->clip_count)
        ? wui_tk_clip_rect_to_rect2f(sl->clips[sl->current_clip_slot])
        : sl->bounds;

    wui_tk_rect2f screen = tgt_transform_rect(local_rect, xf);
    wui_tk_rect2f visible = wui_tk_rect2f_intersect(screen, clip);
    if (visible.width < 1.0f || visible.height < 1.0f) {
        return;
    }

    bool eff_enabled = enabled && !wui_tk_imm_is_disabled(ctx);
    uint32_t vp = wui_tk_imm_viewport_id(ctx);

    script_lock();
    if (!g_tgt_enabled) {
        script_unlock();
        return;
    }
    uint64_t gen = tgt_current_generation_locked(ctx);
    tgt_prune_stale_locked(gen);

    script_target_entry *found = NULL;
    for (uint32_t i = 0u; i < g_tgt_count; i++) {
        if (g_tgt_items[i].name_len == name.len &&
            memcmp(g_tgt_items[i].name, name.data, name.len) == 0) {
            found = &g_tgt_items[i];
            break;
        }
    }
    if (!found) {
        if (!WUI_TK_GROW(g_tgt_items, g_tgt_cap, g_tgt_count + 1u)) {
            script_unlock();
            return;
        }
        char *copy = (char *)malloc(name.len + 1u);
        if (!copy) {
            script_unlock();
            return;
        }
        memcpy(copy, name.data, name.len);
        copy[name.len] = '\0';
        found = &g_tgt_items[g_tgt_count++];
        found->name = copy;
        found->name_len = name.len;
    }
    found->target.rect = visible;
    found->target.viewport = vp;
    found->target.id = id;
    found->target.enabled = eff_enabled ? 1u : 0u;
    found->generation = gen;
    script_unlock();
}

void wui_tk_script_targets_mark(wui_tk_imm_ctx *ctx, wui_tk_str name) {
    if (!ctx || wui_tk_str_is_empty(name)) {
        return;
    }
    script_lock();
    bool en = g_tgt_enabled;
    script_unlock();
    if (!en) {
        return;
    }
    wui_tk_rect2f rect = wui_tk_imm_last_item_rect(ctx);
    wui_tk_id id = wui_tk_imm_last_item_id(ctx);
    wui_tk_script_targets_mark_rect(ctx, name, rect, true, id);
}

void wui_tk_script_targets_mark_index(wui_tk_imm_ctx *ctx, wui_tk_str name, size_t index) {
    if (!ctx || wui_tk_str_is_empty(name)) {
        return;
    }
    char stack_buf[256];
    int n = snprintf(stack_buf, sizeof(stack_buf), "%.*s.%zu", (int)name.len, name.data, index);
    if (n > 0 && (size_t)n < sizeof(stack_buf)) {
        wui_tk_script_targets_mark(ctx, wui_tk_str_from(stack_buf, (size_t)n));
        return;
    }
    if (n > 0) {
        char *heap = (char *)malloc((size_t)n + 1u);
        if (!heap) return;
        snprintf(heap, (size_t)n + 1u, "%.*s.%zu", (int)name.len, name.data, index);
        wui_tk_script_targets_mark(ctx, wui_tk_str_from(heap, (size_t)n));
        free(heap);
    }
}

void wui_tk_script_targets_mark_suffix(
    wui_tk_imm_ctx *ctx,
    wui_tk_str name,
    wui_tk_str suffix) {
    if (!ctx || wui_tk_str_is_empty(name)) {
        return;
    }
    if (wui_tk_str_is_empty(suffix)) {
        wui_tk_script_targets_mark(ctx, name);
        return;
    }
    char stack_buf[256];
    int n = snprintf(stack_buf, sizeof(stack_buf), "%.*s.%.*s",
                     (int)name.len, name.data, (int)suffix.len, suffix.data);
    if (n > 0 && (size_t)n < sizeof(stack_buf)) {
        wui_tk_script_targets_mark(ctx, wui_tk_str_from(stack_buf, (size_t)n));
        return;
    }
    if (n > 0) {
        char *heap = (char *)malloc((size_t)n + 1u);
        if (!heap) return;
        snprintf(heap, (size_t)n + 1u, "%.*s.%.*s",
                 (int)name.len, name.data, (int)suffix.len, suffix.data);
        wui_tk_script_targets_mark(ctx, wui_tk_str_from(heap, (size_t)n));
        free(heap);
    }
}

void wui_tk_script_targets_request(wui_tk_str name) {
    script_lock();
    if (wui_tk_str_is_empty(name)) {
        g_tgt_wanted_len = 0u;
        if (g_tgt_wanted) g_tgt_wanted[0] = '\0';
        script_unlock();
        return;
    }
    if (name.len + 1u > g_tgt_wanted_cap) {
        size_t next_cap = name.len + 1u;
        char *next = (char *)realloc(g_tgt_wanted, next_cap);
        if (!next) {
            script_unlock();
            return;
        }
        g_tgt_wanted = next;
        g_tgt_wanted_cap = next_cap;
    }
    memcpy(g_tgt_wanted, name.data, name.len);
    g_tgt_wanted[name.len] = '\0';
    g_tgt_wanted_len = name.len;
    script_unlock();
}

void wui_tk_script_targets_begin_frame(void) {
    script_lock();
    g_tgt_uses_explicit = true;
    g_tgt_explicit_active = true;
    g_tgt_generation++;
    tgt_prune_stale_locked(g_tgt_generation);
    script_unlock();
}

void wui_tk_script_targets_end_frame(void) {
    script_lock();
    g_tgt_explicit_active = false;
    script_unlock();
}

bool wui_tk_script_targets_find(
    const wui_tk_imm_ctx *ctx,
    wui_tk_str name,
    wui_tk_script_target *out_target) {
    if (wui_tk_str_is_empty(name)) {
        return false;
    }
    script_lock();
    if (!g_tgt_enabled) {
        for (uint32_t i = 0u; i < g_tgt_count; i++) {
            free(g_tgt_items[i].name);
        }
        g_tgt_count = 0u;
        script_unlock();
        return false;
    }
    uint64_t cur = tgt_current_generation_locked(ctx);
    for (uint32_t i = 0u; i < g_tgt_count; i++) {
        if (g_tgt_items[i].generation == cur &&
            g_tgt_items[i].name_len == name.len &&
            memcmp(g_tgt_items[i].name, name.data, name.len) == 0) {
            if (out_target) {
                *out_target = g_tgt_items[i].target;
            }
            script_unlock();
            return true;
        }
    }
    script_unlock();
    return false;
}

static int tgt_cmp_str_asc(const void *a, const void *b) {
    const wui_tk_str *sa = (const wui_tk_str *)a;
    const wui_tk_str *sb = (const wui_tk_str *)b;
    size_t min_l = sa->len < sb->len ? sa->len : sb->len;
    int c = (min_l > 0u) ? memcmp(sa->data, sb->data, min_l) : 0;
    if (c != 0) return c;
    if (sa->len < sb->len) return -1;
    if (sa->len > sb->len) return 1;
    return 0;
}

wui_tk_status wui_tk_script_targets_list(
    const wui_tk_imm_ctx *ctx,
    wui_tk_arena *arena,
    wui_tk_str **out_names,
    size_t *out_count) {
    if (out_names) *out_names = NULL;
    if (out_count) *out_count = 0u;
    if (!arena || !out_names || !out_count) {
        return WUI_TK_ERR_INVALID_ARG;
    }

    script_lock();
    if (!g_tgt_enabled) {
        for (uint32_t i = 0u; i < g_tgt_count; i++) {
            free(g_tgt_items[i].name);
        }
        g_tgt_count = 0u;
        script_unlock();
        return WUI_TK_OK;
    }
    uint64_t cur = tgt_current_generation_locked(ctx);
    size_t n = 0u;
    for (uint32_t i = 0u; i < g_tgt_count; i++) {
        if (g_tgt_items[i].generation == cur) {
            n++;
        }
    }
    if (n == 0u) {
        script_unlock();
        return WUI_TK_OK;
    }
    wui_tk_str *arr = (wui_tk_str *)wui_tk_arena_alloc_zero(arena, n * sizeof(*arr), 8u);
    if (!arr) {
        script_unlock();
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    size_t k = 0u;
    for (uint32_t i = 0u; i < g_tgt_count; i++) {
        if (g_tgt_items[i].generation == cur) {
            arr[k++] = wui_tk_arena_dup_str(
                arena, wui_tk_str_from(g_tgt_items[i].name, g_tgt_items[i].name_len));
        }
    }
    script_unlock();

    if (k > 1u) {
        qsort(arr, k, sizeof(*arr), tgt_cmp_str_asc);
    }
    *out_names = arr;
    *out_count = k;
    return WUI_TK_OK;
}

void wui_tk_script_targets_clear(void) {
    script_lock();
    for (uint32_t i = 0u; i < g_tgt_count; i++) {
        free(g_tgt_items[i].name);
    }
    free(g_tgt_items);
    g_tgt_items = NULL;
    g_tgt_count = 0u;
    g_tgt_cap = 0u;
    g_tgt_enabled = false;
    g_tgt_explicit_active = false;
    g_tgt_uses_explicit = false;
    g_tgt_generation = 1u;
    g_tgt_last_ctx = NULL;
    g_tgt_last_frame = 0u;
    g_tgt_last_prune_gen = 0u;
    free(g_tgt_wanted);
    g_tgt_wanted = NULL;
    g_tgt_wanted_len = 0u;
    g_tgt_wanted_cap = 0u;
    script_unlock();
}

void wui_tk_script_capture_log_line(wui_tk_str line) {
    if (wui_tk_str_is_empty(line)) {
        return;
    }
    script_lock();
    if (!WUI_TK_GROW(g_log_lines, g_log_cap, g_log_count + 1u)) {
        script_unlock();
        return;
    }
    char *copy = (char *)malloc(line.len + 1u);
    if (!copy) {
        script_unlock();
        return;
    }
    memcpy(copy, line.data, line.len);
    copy[line.len] = '\0';
    g_log_lines[g_log_count++] = copy;
    script_unlock();
}

void wui_tk_script_clear_captured_logs(void) {
    script_lock();
    for (uint32_t i = 0u; i < g_log_count; i++) {
        free(g_log_lines[i]);
    }
    free(g_log_lines);
    g_log_lines = NULL;
    g_log_count = 0u;
    g_log_cap = 0u;
    script_unlock();
}

/* ========================================================================= */
/* Regex Validation & Matching (ERE + ECMAScript shorthands \d, \w, \s)      */
/* ========================================================================= */

static bool script_regex_to_ere(wui_tk_str pat, char **out_ere) {
    *out_ere = NULL;
    if (wui_tk_str_is_empty(pat)) {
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
    (void)script_regex_to_ere;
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
    /* Literal substring fallback on hosts without POSIX regex.h. */
    size_t ll = strlen(line);
    if (ll < pat.len) return false;
    for (size_t i = 0u; i + pat.len <= ll; i++) {
        if (memcmp(line + i, pat.data, pat.len) == 0) return true;
    }
    return false;
#endif
}

/* ========================================================================= */
/* Script Parser Helpers                                                     */
/* ========================================================================= */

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

static bool script_parse_target_ref(
    wui_tk_arena *arena,
    wui_tk_str arg,
    wui_tk_str *out_name,
    float *out_fx,
    float *out_fy) {
    *out_fx = 0.5f;
    *out_fy = 0.5f;
    size_t at = 0u;
    if (!wui_tk_str_find_char(arg, '@', &at)) {
        if (wui_tk_str_is_empty(arg)) return false;
        *out_name = wui_tk_arena_dup_str(arena, arg);
        return true;
    }
    wui_tk_str name = wui_tk_str_slice(arg, 0u, at);
    wui_tk_str coords = wui_tk_str_slice(arg, at + 1u, arg.len);
    size_t comma = 0u;
    if (wui_tk_str_is_empty(name) || !wui_tk_str_find_char(coords, ',', &comma)) {
        return false;
    }
    double fx = 0.0;
    double fy = 0.0;
    if (!script_parse_double(wui_tk_str_slice(coords, 0u, comma), &fx) ||
        !script_parse_double(wui_tk_str_slice(coords, comma + 1u, coords.len), &fy)) {
        return false;
    }
    *out_name = wui_tk_arena_dup_str(arena, name);
    *out_fx = (float)fx;
    *out_fy = (float)fy;
    return true;
}

static uint32_t script_parse_key(wui_tk_str key_tok, uint32_t *out_mods) {
    *out_mods = WUI_TK_MOD_NONE;
    size_t pos = 0u;
    wui_tk_str last = key_tok;
    while (pos < key_tok.len) {
        size_t plus = 0u;
        wui_tk_str rem = wui_tk_str_slice(key_tok, pos, key_tok.len);
        if (!wui_tk_str_find_char(rem, '+', &plus)) {
            last = rem;
            break;
        }
        wui_tk_str mod = wui_tk_str_slice(rem, 0u, plus);
        if (wui_tk_str_eq_ignore_case(mod, WUI_TK_LIT("ctrl")) ||
            wui_tk_str_eq_ignore_case(mod, WUI_TK_LIT("control"))) {
            *out_mods |= WUI_TK_MOD_CTRL;
        } else if (wui_tk_str_eq_ignore_case(mod, WUI_TK_LIT("shift"))) {
            *out_mods |= WUI_TK_MOD_SHIFT;
        } else if (wui_tk_str_eq_ignore_case(mod, WUI_TK_LIT("alt"))) {
            *out_mods |= WUI_TK_MOD_ALT;
        } else if (wui_tk_str_eq_ignore_case(mod, WUI_TK_LIT("super")) ||
                   wui_tk_str_eq_ignore_case(mod, WUI_TK_LIT("cmd"))) {
            *out_mods |= WUI_TK_MOD_SUPER;
        }
        pos += plus + 1u;
    }

    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("left"))) return WUI_TK_KEY_LEFT;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("right"))) return WUI_TK_KEY_RIGHT;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("home"))) return WUI_TK_KEY_HOME;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("end"))) return WUI_TK_KEY_END;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("backspace"))) return WUI_TK_KEY_BACKSPACE;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("delete"))) return WUI_TK_KEY_DELETE;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("return")) ||
        wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("enter"))) return WUI_TK_KEY_RETURN;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("escape")) ||
        wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("esc"))) return WUI_TK_KEY_ESCAPE;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("tab"))) return WUI_TK_KEY_TAB;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("space"))) return (uint32_t)' ';
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("up"))) return 0x100u;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("down"))) return 0x101u;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("pageup"))) return WUI_TK_KEY_PAGE_UP;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("pagedown"))) return WUI_TK_KEY_PAGE_DOWN;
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
        if (digits && fn >= 1u && fn <= 12u) {
            return WUI_TK_KEY_F1 + (fn - 1u);
        }
    }
    if (last.len == 1u) {
        return (uint32_t)tolower((unsigned char)last.data[0]);
    }
    return WUI_TK_KEY_NONE;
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

static wui_tk_status script_fail_parse(
    wui_tk_script *script,
    wui_tk_str *out_error,
    int32_t line_no,
    const char *msg) {
    if (out_error) {
        char buf[320];
        int n = snprintf(buf, sizeof(buf), "Input script line %d: %s", line_no, msg);
        if (n > 0) {
            *out_error = wui_tk_arena_dup_str(&script->arena, wui_tk_str_from(buf, (size_t)n));
        }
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

    wui_tk_status st = wui_tk_arena_init(&out_script->arena, 8u * 1024u);
    if (st != WUI_TK_OK) {
        return st;
    }

    size_t line_cap = 16u;
    for (size_t i = 0u; i < text.len; i++) {
        if (text.data[i] == '\n') line_cap++;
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
        if (wui_tk_str_is_empty(line)) {
            continue;
        }
        size_t wend = 0u;
        while (wend < line.len && line.data[wend] != ' ' && line.data[wend] != '\t') {
            wend++;
        }
        wui_tk_str word = wui_tk_str_slice(line, 0u, wend);

        if (!wui_tk_str_eq(word, WUI_TK_LIT("type"))) {
            size_t comment_pos = 0u;
            if (wui_tk_str_find_char(line, '#', &comment_pos)) {
                line = script_trim_ws(wui_tk_str_slice(line, 0u, comment_pos));
                if (wui_tk_str_is_empty(line)) {
                    continue;
                }
                wend = 0u;
                while (wend < line.len && line.data[wend] != ' ' && line.data[wend] != '\t') {
                    wend++;
                }
                word = wui_tk_str_slice(line, 0u, wend);
            }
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
                   wui_tk_str_eq(word, WUI_TK_LIT("rightclick")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("drag")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("hover"))) {
            bool is_drag = wui_tk_str_eq(word, WUI_TK_LIT("drag"));
            size_t expect = is_drag ? 4u : 2u;
            if (!all_numeric || nargs != expect) {
                return script_fail_parse(
                    out_script, out_error, line_no,
                    is_drag ? "expected X Y X2 Y2" : "expected X Y");
            }
            cmd->kind = is_drag ? WUI_TK_SCRIPT_DRAG
                : (wui_tk_str_eq(word, WUI_TK_LIT("hover")) ? WUI_TK_SCRIPT_HOVER
                   : (wui_tk_str_eq(word, WUI_TK_LIT("doubleclick")) ? WUI_TK_SCRIPT_DOUBLE_CLICK
                      : (wui_tk_str_eq(word, WUI_TK_LIT("rightclick")) ? WUI_TK_SCRIPT_RIGHT_CLICK
                         : WUI_TK_SCRIPT_CLICK)));
            cmd->x = (float)nums[0];
            cmd->y = (float)nums[1];
            if (is_drag) {
                cmd->x2 = (float)nums[2];
                cmd->y2 = (float)nums[3];
            }
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("wheel"))) {
            if (!all_numeric || nargs != 3u || nums[2] == 0.0) {
                return script_fail_parse(
                    out_script, out_error, line_no,
                    "expected X Y DY, where DY is a nonzero number of wheel notches");
            }
            cmd->kind = WUI_TK_SCRIPT_WHEEL;
            cmd->x = (float)nums[0];
            cmd->y = (float)nums[1];
            cmd->wheel_y = (float)nums[2];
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
            if (!paths) return WUI_TK_ERR_OUT_OF_MEMORY;
            for (size_t i = 0u; i < nargs; i++) {
                paths[i] = wui_tk_arena_dup_str(&out_script->arena, args[i]);
            }
            cmd->paths = paths;
            cmd->path_count = nargs;
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("key"))) {
            if (nargs != 1u) {
                return script_fail_parse(out_script, out_error, line_no, "expected a key name");
            }
            cmd->kind = WUI_TK_SCRIPT_KEY;
            cmd->text = wui_tk_arena_dup_str(&out_script->arena, args[0]);
            cmd->keycode = script_parse_key(args[0], &cmd->mods);
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("type"))) {
            cmd->kind = WUI_TK_SCRIPT_TYPE;
            cmd->text = wui_tk_arena_dup_str(&out_script->arena, rest);
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("screenshot")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("failure-screenshot"))) {
            if (nargs != 1u) {
                return script_fail_parse(out_script, out_error, line_no, "expected one path");
            }
            bool is_fail = wui_tk_str_eq(word, WUI_TK_LIT("failure-screenshot"));
            cmd->kind = is_fail ? WUI_TK_SCRIPT_FAILURE_SCREENSHOT : WUI_TK_SCRIPT_SCREENSHOT;
            wui_tk_str *paths = (wui_tk_str *)wui_tk_arena_alloc_zero(&out_script->arena, sizeof(wui_tk_str), 8u);
            if (!paths) return WUI_TK_ERR_OUT_OF_MEMORY;
            paths[0] = wui_tk_arena_dup_str(&out_script->arena, args[0]);
            cmd->paths = paths;
            cmd->path_count = 1u;
            cmd->text = paths[0];
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("audit-centering")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("audit-buttons"))) {
            if (nargs > 1u) {
                return script_fail_parse(out_script, out_error, line_no, "expected at most one path");
            }
            cmd->kind = wui_tk_str_eq(word, WUI_TK_LIT("audit-centering"))
                ? WUI_TK_SCRIPT_AUDIT_CENTERING
                : WUI_TK_SCRIPT_AUDIT_BUTTONS;
            if (nargs == 1u) {
                wui_tk_str *paths = (wui_tk_str *)wui_tk_arena_alloc_zero(&out_script->arena, sizeof(wui_tk_str), 8u);
                if (!paths) return WUI_TK_ERR_OUT_OF_MEMORY;
                paths[0] = wui_tk_arena_dup_str(&out_script->arena, args[0]);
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
            if (nargs != 1u ||
                !script_parse_target_ref(&out_script->arena, args[0], &cmd->target, &cmd->x, &cmd->y)) {
                return script_fail_parse(
                    out_script, out_error, line_no,
                    "expected TARGET [TIMEOUT], where TARGET is NAME or NAME@FX,FY");
            }
            cmd->kind = wui_tk_str_eq(word, WUI_TK_LIT("click-target")) ? WUI_TK_SCRIPT_CLICK_TARGET
                : (wui_tk_str_eq(word, WUI_TK_LIT("doubleclick-target")) ? WUI_TK_SCRIPT_DOUBLE_CLICK_TARGET
                   : (wui_tk_str_eq(word, WUI_TK_LIT("rightclick-target")) ? WUI_TK_SCRIPT_RIGHT_CLICK_TARGET
                      : (wui_tk_str_eq(word, WUI_TK_LIT("hover-target")) ? WUI_TK_SCRIPT_HOVER_TARGET
                         : WUI_TK_SCRIPT_WAIT_TARGET)));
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
            if (nargs != 2u ||
                !script_parse_target_ref(&out_script->arena, args[0], &cmd->target, &cmd->x, &cmd->y) ||
                !script_parse_double(args[1], &dy) || dy == 0.0) {
                return script_fail_parse(
                    out_script, out_error, line_no,
                    "expected TARGET DY [TIMEOUT], where TARGET is NAME or NAME@FX,FY and DY is a nonzero number of wheel notches");
            }
            cmd->kind = WUI_TK_SCRIPT_WHEEL_TARGET;
            cmd->wheel_y = (float)dy;
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("drag-target"))) {
            cmd->seconds = 15.0;
            if (nargs > 2u) {
                double to = 0.0;
                if (script_parse_double(args[nargs - 1u], &to)) {
                    cmd->seconds = to;
                    nargs--;
                }
            }
            if (nargs != 2u ||
                !script_parse_target_ref(&out_script->arena, args[0], &cmd->target, &cmd->x, &cmd->y) ||
                !script_parse_target_ref(&out_script->arena, args[1], &cmd->target2, &cmd->x2, &cmd->y2)) {
                return script_fail_parse(
                    out_script, out_error, line_no,
                    "expected TARGET TARGET2 [TIMEOUT], where each TARGET is NAME or NAME@FX,FY");
            }
            cmd->kind = WUI_TK_SCRIPT_DRAG_TARGET;
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("expect-log")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("expect-no-log"))) {
            bool is_expect = wui_tk_str_eq(word, WUI_TK_LIT("expect-log"));
            cmd->kind = is_expect ? WUI_TK_SCRIPT_EXPECT_LOG : WUI_TK_SCRIPT_EXPECT_NO_LOG;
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
            cmd->text = wui_tk_arena_dup_str(&out_script->arena, pat);
            if (wui_tk_str_is_empty(cmd->text)) {
                return script_fail_parse(out_script, out_error, line_no, "expected a regular expression");
            }
            char rx_err[192];
            if (!script_validate_regex(cmd->text, rx_err, sizeof(rx_err))) {
                char msg[256];
                snprintf(msg, sizeof(msg), "invalid regular expression: %s", rx_err);
                return script_fail_parse(out_script, out_error, line_no, msg);
            }
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("expect-playing"))) {
            double seconds = 0.0;
            double stall = 1.0;
            if (nargs == 0u || nargs > 2u || !all_numeric ||
                !(nums[0] > 0.0) || (nargs == 2u && !(nums[1] > 0.0))) {
                return script_fail_parse(
                    out_script, out_error, line_no, "expected SECONDS [STALL], both positive");
            }
            seconds = nums[0];
            if (nargs == 2u) stall = nums[1];
            cmd->kind = WUI_TK_SCRIPT_EXPECT_PLAYING;
            cmd->seconds = seconds;
            cmd->limit = stall;
        } else {
            char msg[160];
            snprintf(msg, sizeof(msg), "unknown command \"%.*s\"", (int)word.len, word.data);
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

static void runner_advance(wui_tk_script_runner *r) {
    r->next_index++;
    r->phase = 0;
    r->phase_start_sec = -1.0;
    r->wait_start_sec = -1.0;
    r->idle_since_sec = -1.0;
    r->is_aimed = 0u;
    r->hover_frames = 0;
    r->hover_steps = 0;
    wui_tk_script_targets_request(wui_tk_str_from(NULL, 0u));
}

static void runner_fill_input(const wui_tk_script_runner *r, double now_sec, wui_tk_imm_input *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->mouse_pos = r->mouse_pos;
    for (int i = 0; i < WUI_TK_MOUSE_COUNT; i++) {
        out->mouse_down[i] = r->mouse_down[i];
    }
    if (r->alt_held) {
        out->mods |= WUI_TK_MOD_ALT;
    }
    out->now_ms = now_sec >= 0.0 ? (uint32_t)(now_sec * 1000.0) : 0u;
}

static bool runner_fail(
    wui_tk_script_runner *r,
    const wui_tk_script_cmd *cmd,
    const char *reason,
    const wui_tk_script_host *host) {
    r->failed = 1u;
    r->failure_line = cmd ? cmd->line : 0;
    if (reason) {
        r->failure_reason = WUI_TK_LIT("");
        (void)r->failure_reason;
    }
    if (host && host->on_failure && reason) {
        host->on_failure(host->userdata, r->failure_line, wui_tk_cstr(reason));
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
    if (host && host->take_logs) {
        wui_tk_arena scratch = {0};
        if (wui_tk_arena_init(&scratch, 4096u) == WUI_TK_OK) {
            wui_tk_str *lines = NULL;
            size_t count = 0u;
            if (host->take_logs(host->userdata, &scratch, &lines, &count)) {
                for (size_t i = 0u; i < count; i++) {
                    if (r->captured_log_count + 1u > r->captured_log_cap) {
                        size_t nc = r->captured_log_cap > 0u ? r->captured_log_cap * 2u : 64u;
                        char **nx = (char **)realloc(r->captured_logs, nc * sizeof(char *));
                        if (!nx) break;
                        r->captured_logs = nx;
                        r->captured_log_cap = nc;
                    }
                    char *c = (char *)malloc(lines[i].len + 1u);
                    if (c) {
                        if (lines[i].len > 0u && lines[i].data) {
                            memcpy(c, lines[i].data, lines[i].len);
                        }
                        c[lines[i].len] = '\0';
                        r->captured_logs[r->captured_log_count++] = c;
                    }
                }
            }
            wui_tk_arena_destroy(&scratch);
        }
        return;
    }

    script_lock();
    if (g_log_count > 0u) {
        for (uint32_t i = 0u; i < g_log_count; i++) {
            if (r->captured_log_count + 1u > r->captured_log_cap) {
                size_t nc = r->captured_log_cap > 0u ? r->captured_log_cap * 2u : 64u;
                char **nx = (char **)realloc(r->captured_logs, nc * sizeof(char *));
                if (!nx) break;
                r->captured_logs = nx;
                r->captured_log_cap = nc;
            }
            r->captured_logs[r->captured_log_count++] = g_log_lines[i];
            g_log_lines[i] = NULL;
        }
        g_log_count = 0u;
    }
    script_unlock();
}

static bool runner_lookup_target(
    const wui_tk_script_host *host,
    wui_tk_str name,
    wui_tk_script_target *out_target) {
    memset(out_target, 0, sizeof(*out_target));
    out_target->enabled = 1u;
    if (host && host->resolve_target_ex) {
        return host->resolve_target_ex(host->userdata, name, out_target);
    }
    if (host && host->resolve_target) {
        return host->resolve_target(host->userdata, name, &out_target->rect);
    }
    return wui_tk_script_targets_find(NULL, name, out_target);
}

wui_tk_script_run_status wui_tk_script_runner_step(
    wui_tk_script_runner *runner,
    double now_seconds,
    bool is_idle,
    const wui_tk_script_host *host,
    wui_tk_imm_input *out_input) {
    if (!runner || !runner->script) {
        return WUI_TK_SCRIPT_FAILED;
    }
    if (!runner->initialized) {
        wui_tk_script_runner_init(runner, runner->script);
    }
    if (runner->failure_capture_pending) {
        if (host && host->is_capture_pending && host->is_capture_pending(host->userdata)) {
            runner_fill_input(runner, now_seconds, out_input);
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
        runner_fill_input(runner, now_seconds, out_input);
        return WUI_TK_SCRIPT_DONE;
    }

    runner_fill_input(runner, now_seconds, out_input);
    const wui_tk_script_cmd *cmd = &runner->script->commands[runner->next_index];
    uint32_t kind = cmd->kind;

    if ((kind == WUI_TK_SCRIPT_CLICK_TARGET ||
         kind == WUI_TK_SCRIPT_DOUBLE_CLICK_TARGET ||
         kind == WUI_TK_SCRIPT_RIGHT_CLICK_TARGET ||
         kind == WUI_TK_SCRIPT_DRAG_TARGET ||
         kind == WUI_TK_SCRIPT_WHEEL_TARGET ||
         kind == WUI_TK_SCRIPT_HOVER_TARGET ||
         kind == WUI_TK_SCRIPT_WAIT_TARGET) && !runner->is_aimed) {
        if (runner->wait_start_sec < 0.0) runner->wait_start_sec = now_seconds;
        wui_tk_script_target from = {0};
        wui_tk_script_target to = {0};
        bool drag = (kind == WUI_TK_SCRIPT_DRAG_TARGET);
        bool ok_from = runner_lookup_target(host, cmd->target, &from);
        bool ok_to = drag ? runner_lookup_target(host, cmd->target2, &to) : true;
        if (!ok_from || !from.enabled || (drag && !ok_to)) {
            wui_tk_script_targets_request((!ok_from || !from.enabled) ? cmd->target : cmd->target2);
            if (now_seconds - runner->wait_start_sec <= cmd->seconds) {
                return WUI_TK_SCRIPT_RUNNING;
            }
            runner_fail(runner, cmd, "target lookup timed out", host);
            runner->failure_reason = WUI_TK_LIT("target lookup timed out");
            return runner->failure_capture_pending ? WUI_TK_SCRIPT_RUNNING : WUI_TK_SCRIPT_FAILED;
        }
        wui_tk_script_targets_request(wui_tk_str_from(NULL, 0u));
        if (kind == WUI_TK_SCRIPT_WAIT_TARGET) {
            runner_advance(runner);
            return (runner->next_index >= runner->script->count)
                ? (runner->done = 1u, WUI_TK_SCRIPT_DONE)
                : WUI_TK_SCRIPT_RUNNING;
        }
        if (drag && to.viewport != from.viewport) {
            runner_fail(runner, cmd, "targets are in different windows", host);
            runner->failure_reason = WUI_TK_LIT("targets are in different windows");
            return runner->failure_capture_pending ? WUI_TK_SCRIPT_RUNNING : WUI_TK_SCRIPT_FAILED;
        }

        runner->aimed_cmd = *cmd;
        runner->aimed_cmd.kind = drag ? WUI_TK_SCRIPT_DRAG
            : (kind == WUI_TK_SCRIPT_WHEEL_TARGET ? WUI_TK_SCRIPT_WHEEL
               : (kind == WUI_TK_SCRIPT_HOVER_TARGET ? WUI_TK_SCRIPT_HOVER
                  : (kind == WUI_TK_SCRIPT_DOUBLE_CLICK_TARGET ? WUI_TK_SCRIPT_DOUBLE_CLICK
                     : (kind == WUI_TK_SCRIPT_RIGHT_CLICK_TARGET ? WUI_TK_SCRIPT_RIGHT_CLICK
                        : WUI_TK_SCRIPT_CLICK))));
        runner->aimed_cmd.x = from.rect.x + from.rect.width * cmd->x;
        runner->aimed_cmd.y = from.rect.y + from.rect.height * cmd->y;
        if (drag) {
            runner->aimed_cmd.x2 = to.rect.x + to.rect.width * cmd->x2;
            runner->aimed_cmd.y2 = to.rect.y + to.rect.height * cmd->y2;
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
                runner->failure_reason = WUI_TK_LIT("wait-idle timed out");
                return runner->failure_capture_pending ? WUI_TK_SCRIPT_RUNNING : WUI_TK_SCRIPT_FAILED;
            }
        }
        break;

    case WUI_TK_SCRIPT_CLICK:
    case WUI_TK_SCRIPT_DOUBLE_CLICK:
    case WUI_TK_SCRIPT_RIGHT_CLICK: {
        int btn = (kind == WUI_TK_SCRIPT_RIGHT_CLICK) ? WUI_TK_MOUSE_RIGHT : WUI_TK_MOUSE_LEFT;
        runner->mouse_pos = wui_tk_vec2f_make(cmd->x, cmd->y);
        if (out_input) out_input->mouse_pos = runner->mouse_pos;
        if (runner->phase == 0) {
            runner->mouse_down[btn] = 1u;
            if (out_input) {
                out_input->mouse_down[btn] = 1u;
                out_input->mouse_clicked[btn] = 1u;
                if (kind == WUI_TK_SCRIPT_DOUBLE_CLICK) {
                    out_input->mouse_double_clicked[btn] = 1u;
                }
                out_input->mouse_click_origin[btn] = runner->mouse_pos;
            }
            runner->phase = 1;
        } else {
            runner->mouse_down[btn] = 0u;
            if (out_input) {
                out_input->mouse_down[btn] = 0u;
                out_input->mouse_released[btn] = 1u;
            }
            runner->clicks++;
            runner_advance(runner);
        }
        break;
    }

    case WUI_TK_SCRIPT_HOVER:
        runner->mouse_pos = wui_tk_vec2f_make(cmd->x, cmd->y);
        if (out_input) out_input->mouse_pos = runner->mouse_pos;
        runner_advance(runner);
        break;

    case WUI_TK_SCRIPT_DRAG:
        if (runner->phase == 0) {
            runner->mouse_pos = wui_tk_vec2f_make(cmd->x, cmd->y);
            runner->mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
            if (cmd->alt) runner->alt_held = 1u;
            if (out_input) {
                out_input->mouse_pos = runner->mouse_pos;
                out_input->mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
                out_input->mouse_clicked[WUI_TK_MOUSE_LEFT] = 1u;
                out_input->mouse_click_origin[WUI_TK_MOUSE_LEFT] = runner->mouse_pos;
                if (runner->alt_held) out_input->mods |= WUI_TK_MOD_ALT;
            }
            runner->phase = 1;
        } else if (runner->phase == 1) {
            wui_tk_vec2f prev = runner->mouse_pos;
            runner->mouse_pos = wui_tk_vec2f_make(cmd->x2, cmd->y2);
            if (out_input) {
                out_input->mouse_pos = runner->mouse_pos;
                out_input->mouse_delta = wui_tk_vec2f_sub(runner->mouse_pos, prev);
                out_input->mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
                if (runner->alt_held) out_input->mods |= WUI_TK_MOD_ALT;
            }
            runner->phase = 2;
        } else {
            if (!cmd->hold) {
                runner->mouse_down[WUI_TK_MOUSE_LEFT] = 0u;
                runner->alt_held = 0u;
                if (out_input) {
                    out_input->mouse_down[WUI_TK_MOUSE_LEFT] = 0u;
                    out_input->mouse_released[WUI_TK_MOUSE_LEFT] = 1u;
                    out_input->mods &= ~(uint32_t)WUI_TK_MOD_ALT;
                }
            }
            runner->drags++;
            runner_advance(runner);
        }
        break;

    case WUI_TK_SCRIPT_RELEASE:
        for (int b = 0; b < WUI_TK_MOUSE_COUNT; b++) {
            if (runner->mouse_down[b] != 0u && out_input) {
                out_input->mouse_released[b] = 1u;
            }
            runner->mouse_down[b] = 0u;
            if (out_input) out_input->mouse_down[b] = 0u;
        }
        runner->alt_held = 0u;
        if (out_input) out_input->mods &= ~(uint32_t)WUI_TK_MOD_ALT;
        runner_advance(runner);
        break;

    case WUI_TK_SCRIPT_WHEEL:
        runner->mouse_pos = wui_tk_vec2f_make(cmd->x, cmd->y);
        if (out_input) {
            out_input->mouse_pos = runner->mouse_pos;
            out_input->wheel_y = cmd->wheel_y;
        }
        runner->wheels++;
        runner_advance(runner);
        break;

    case WUI_TK_SCRIPT_KEY:
        runner->pending_key.keycode = cmd->keycode;
        runner->pending_key.repeat = 0u;
        if (out_input) {
            out_input->mods = cmd->mods;
            out_input->keys_pressed = &runner->pending_key;
            out_input->keys_pressed_count = 1u;
        }
        runner->keys++;
        runner_advance(runner);
        break;

    case WUI_TK_SCRIPT_TYPE:
        if (out_input) {
            out_input->text_input = cmd->text;
        }
        runner->texts++;
        runner_advance(runner);
        break;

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

    case WUI_TK_SCRIPT_AUDIT_BUTTONS:
        if (host && host->on_audit_buttons) host->on_audit_buttons(host->userdata, cmd->text);
        runner_advance(runner);
        break;

    case WUI_TK_SCRIPT_DROP:
        if (host && host->on_drop_files) host->on_drop_files(host->userdata, cmd->paths, cmd->path_count);
        runner->drops++;
        runner_advance(runner);
        break;

    case WUI_TK_SCRIPT_FILE_DIALOG:
        if (!host || !host->on_file_dialog ||
            !host->on_file_dialog(host->userdata, cmd->paths, cmd->path_count)) {
            runner_fail(runner, cmd, "host window has no file dialog handler", host);
            runner->failure_reason = WUI_TK_LIT("host window has no file dialog handler");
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
            runner->failure_reason = WUI_TK_LIT("expected log message did not appear");
            return runner->failure_capture_pending ? WUI_TK_SCRIPT_RUNNING : WUI_TK_SCRIPT_FAILED;
        }
        break;
    }

    case WUI_TK_SCRIPT_EXPECT_NO_LOG: {
        for (size_t i = runner->log_mark; i < runner->captured_log_count; i++) {
            const char *ln = runner->captured_logs[i];
            if (!runner_is_own_script_log(ln) && script_regex_search(cmd->text, ln)) {
                runner_fail(runner, cmd, "unexpected log message appeared", host);
                runner->failure_reason = WUI_TK_LIT("unexpected log message appeared");
                return runner->failure_capture_pending ? WUI_TK_SCRIPT_RUNNING : WUI_TK_SCRIPT_FAILED;
            }
        }
        runner_advance(runner);
        break;
    }

    case WUI_TK_SCRIPT_EXPECT_PLAYING: {
        if (runner->wait_start_sec < 0.0) runner->wait_start_sec = now_seconds;
        double elapsed = now_seconds - runner->wait_start_sec;
        bool playing = false;
        uint64_t serial = 0u;
        uint64_t fpos = 0u;
        if (!host || !host->query_playback ||
            !host->query_playback(host->userdata, &playing, &serial, &fpos) || !playing) {
            runner_fail(runner, cmd, "playback monitor is not playing", host);
            runner->failure_reason = WUI_TK_LIT("playback monitor is not playing");
            return runner->failure_capture_pending ? WUI_TK_SCRIPT_RUNNING : WUI_TK_SCRIPT_FAILED;
        }
        (void)fpos;
        if (runner->phase == 0) {
            runner->phase = 1;
            runner->playing_serial = serial;
            runner->playing_change_sec = now_seconds;
            runner->playing_frames = 0u;
            break;
        }
        if (serial != runner->playing_serial) {
            runner->playing_serial = serial;
            runner->playing_change_sec = now_seconds;
            runner->playing_frames++;
        } else if (now_seconds - runner->playing_change_sec > cmd->limit) {
            runner_fail(runner, cmd, "playback stalled without advancing", host);
            runner->failure_reason = WUI_TK_LIT("playback stalled without advancing");
            return runner->failure_capture_pending ? WUI_TK_SCRIPT_RUNNING : WUI_TK_SCRIPT_FAILED;
        }
        if (elapsed >= cmd->seconds) {
            runner_advance(runner);
        }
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
