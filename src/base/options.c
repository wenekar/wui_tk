/* Typed options parser and config file persistence for wui_tk. */

#ifndef _WIN32
#  ifndef _POSIX_C_SOURCE
#    define _POSIX_C_SOURCE 200809L
#  endif
#  ifndef _DEFAULT_SOURCE
#    define _DEFAULT_SOURCE
#  endif
#  if defined(__linux__) && !defined(_GNU_SOURCE)
#    define _GNU_SOURCE
#  endif
#endif

#include "wui_tk/platform.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#  include <fcntl.h>
#  include <sys/stat.h>
#  include <unistd.h>
#endif

#ifndef PATH_MAX
#  define PATH_MAX 4096
#endif

static int ascii_strcasecmp(const char *a, const char *b) {
    for (;;) {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + ('a' - 'A'));
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + ('a' - 'A'));
        if (ca != cb || ca == '\0') {
            return (int)ca - (int)cb;
        }
    }
}

static char *dup_cstr(const char *s) {
    size_t len = strlen(s);
    char *copy = malloc(len + 1u);
    if (copy) {
        memcpy(copy, s, len + 1u);
    }
    return copy;
}

static int parse_bool_word(const char *s) {
    if (!ascii_strcasecmp(s, "true") || !ascii_strcasecmp(s, "yes") ||
        !ascii_strcasecmp(s, "on") || !strcmp(s, "1")) {
        return 1;
    }
    if (!ascii_strcasecmp(s, "false") || !ascii_strcasecmp(s, "no") ||
        !ascii_strcasecmp(s, "off") || !strcmp(s, "0")) {
        return 0;
    }
    return -1;
}

static bool parse_int_word(const char *s, int *out) {
    char *end;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (end == s || *end || errno == ERANGE || v < INT_MIN || v > INT_MAX) {
        return false;
    }
    *out = (int)v;
    return true;
}

static int failed_errno(void) {
    return errno ? errno : EIO;
}

static FILE *temp_open(const char *path, char *temp, size_t size) {
#ifndef _WIN32
    int n = snprintf(temp, size, "%s.tmp.XXXXXX", path);
    if (n < 0 || (size_t)n >= size) {
        errno = ENAMETOOLONG;
        return NULL;
    }
#ifdef __linux__
    int fd = mkostemp(temp, O_CLOEXEC);
#else
    int fd = mkstemp(temp);
#endif
    if (fd < 0) {
        return NULL;
    }
#ifndef __linux__
    fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif
    FILE *f = fdopen(fd, "w");
    if (!f) {
        int err = errno;
        close(fd);
        unlink(temp);
        errno = err;
    }
    return f;
#else
    int n = snprintf(temp, size, "%s.tmp", path);
    if (n < 0 || (size_t)n >= size) {
        errno = ENAMETOOLONG;
        return NULL;
    }
    return fopen(temp, "w");
#endif
}

static bool temp_commit(FILE *f, const char *temp, const char *path) {
    int err = 0;
    if (fflush(f) != 0) {
        err = failed_errno();
    }
#ifndef _WIN32
    if (!err && fsync(fileno(f)) != 0) {
        err = failed_errno();
    }
#endif
    if (fclose(f) != 0 && !err) {
        err = failed_errno();
    }
    if (!err && rename(temp, path) != 0) {
        err = failed_errno();
    }
    if (err) {
        remove(temp);
        errno = err;
        return false;
    }
    return true;
}

static void *field_of(const wui_tk_opt *o, void *base) {
    return (char *)base + o->off;
}

static const void *field_of_const(const wui_tk_opt *o, const void *base) {
    return (const char *)base + o->off;
}

static bool parse_text(const wui_tk_opt *o, const char *val, void *field) {
    (void)o;
    char *copy = dup_cstr(val);
    if (!copy) {
        return false;
    }
    free(*(char **)field);
    *(char **)field = copy;
    return true;
}

static void format_text(const wui_tk_opt *o, const void *field, char *buf, size_t n) {
    const char *s = *(const char *const *)field;
    snprintf(buf, n, "%s", s ? s : o->example ? o->example : "");
}

static void release_text(void *field) {
    free(*(char **)field);
    *(char **)field = NULL;
}

static bool parse_int(const wui_tk_opt *o, const char *val, void *field) {
    int v;
    if (!parse_int_word(val, &v) || v < o->min || v > o->max) {
        return false;
    }
    *(int *)field = v;
    return true;
}

static bool parse_size(const wui_tk_opt *o, const char *val, void *field) {
    int v;
    if (!parse_int_word(val, &v) || (v && (v < o->min || v > o->max))) {
        return false;
    }
    *(int *)field = v;
    return true;
}

static void format_int(const wui_tk_opt *o, const void *field, char *buf, size_t n) {
    (void)o;
    snprintf(buf, n, "%d", *(const int *)field);
}

static bool parse_bool(const wui_tk_opt *o, const char *val, void *field) {
    (void)o;
    int b = parse_bool_word(val);
    if (b < 0) {
        return false;
    }
    *(bool *)field = b != 0;
    return true;
}

static void format_bool(const wui_tk_opt *o, const void *field, char *buf, size_t n) {
    (void)o;
    snprintf(buf, n, "%s", *(const bool *)field ? "true" : "false");
}

static bool parse_not_bool(const wui_tk_opt *o, const char *val, void *field) {
    (void)o;
    int b = parse_bool_word(val);
    if (b < 0) {
        return false;
    }
    *(bool *)field = b == 0;
    return true;
}

static void format_not_bool(const wui_tk_opt *o, const void *field, char *buf, size_t n) {
    (void)o;
    snprintf(buf, n, "%s", *(const bool *)field ? "false" : "true");
}

static bool parse_enum(const wui_tk_opt *o, const char *val, void *field) {
    for (const wui_tk_enum_name *e = o->names; e->name; e++) {
        if (!ascii_strcasecmp(val, e->name)) {
            *(int *)field = e->value;
            return true;
        }
    }
    return false;
}

static void format_enum(const wui_tk_opt *o, const void *field, char *buf, size_t n) {
    int v = *(const int *)field;
    for (const wui_tk_enum_name *e = o->names; e->name; e++) {
        if (e->value == v) {
            snprintf(buf, n, "%s", e->name);
            return;
        }
    }
    snprintf(buf, n, "%d", v);
}

static const char *bool_choice(const wui_tk_opt *o, size_t index) {
    (void)o;
    static const char *const choices[] = { "true", "false" };
    return index < 2u ? choices[index] : NULL;
}

static const char *enum_choice(const wui_tk_opt *o, size_t index) {
    for (const wui_tk_enum_name *e = o->names; e->name; e++) {
        bool alias = false;
        for (const wui_tk_enum_name *p = o->names; p < e; p++) {
            alias |= p->value == e->value;
        }
        if (!alias && !index--) {
            return e->name;
        }
    }
    return NULL;
}

const wui_tk_opt_type WUI_TK_OPT_TYPE_TEXT = {
    .parse = parse_text,
    .format = format_text,
    .release = release_text,
    .size = sizeof(const char *),
    .kind = WUI_TK_OPT_KIND_TEXT,
};

const wui_tk_opt_type WUI_TK_OPT_TYPE_INT = {
    .parse = parse_int,
    .format = format_int,
    .size = sizeof(int),
    .kind = WUI_TK_OPT_KIND_NUMBER,
};

const wui_tk_opt_type WUI_TK_OPT_TYPE_SIZE = {
    .parse = parse_size,
    .format = format_int,
    .size = sizeof(int),
    .kind = WUI_TK_OPT_KIND_NUMBER,
};

const wui_tk_opt_type WUI_TK_OPT_TYPE_BOOL = {
    .parse = parse_bool,
    .format = format_bool,
    .size = sizeof(bool),
    .kind = WUI_TK_OPT_KIND_CHOICE,
    .choice = bool_choice,
};

const wui_tk_opt_type WUI_TK_OPT_TYPE_NOT_BOOL = {
    .parse = parse_not_bool,
    .format = format_not_bool,
    .size = sizeof(bool),
    .kind = WUI_TK_OPT_KIND_CHOICE,
    .choice = bool_choice,
};

const wui_tk_opt_type WUI_TK_OPT_TYPE_ENUM = {
    .parse = parse_enum,
    .format = format_enum,
    .size = sizeof(int),
    .kind = WUI_TK_OPT_KIND_CHOICE,
    .choice = enum_choice,
};

static const wui_tk_opt *opt_find(
    const wui_tk_opts_spec *spec,
    const char *key,
    size_t len) {
    if (!len) {
        for (size_t i = 0; i < spec->count; i++) {
            if (!spec->table[i].key[0]) {
                return &spec->table[i];
            }
        }
        return NULL;
    }
    const char first = key[0];
    for (size_t i = 0; i < spec->count; i++) {
        const char *k = spec->table[i].key;
        if (k[0] == first && strlen(k) == len && !strncmp(k, key, len)) {
            return &spec->table[i];
        }
    }
    return NULL;
}

static bool opt_apply(
    const wui_tk_opts_spec *spec,
    void *base,
    const wui_tk_opt *o,
    const char *val,
    const char *origin) {
    void *field = field_of(o, base);
    if (!val[0]) {
        if (o->type->release) {
            o->type->release(field);
        }
        void *def = calloc(1u, spec->size);
        if (!def) {
            return false;
        }
        spec->defaults(def);
        memcpy(field, field_of_const(o, def), o->type->size);
        free(def);
        return true;
    }
    if (o->type->parse(o, val, field)) {
        return true;
    }
    fprintf(stderr, "[%s] %s: invalid value '%s' for '%s'\n",
            spec->name(), origin, val, o->key);
    return false;
}

static void print_usage(const wui_tk_opts_spec *spec, FILE *out) {
    fprintf(out,
        "usage: %s [--config PATH] [--KEY VALUE]...\n"
        "  --config PATH      config file (also %s); NONE disables it\n"
        "  -h, --help         this text\n",
        spec->name(), spec->config_env);
    for (size_t i = 0; i < spec->count; i++) {
        const wui_tk_opt *o = &spec->table[i];
        if (o->doc) {
            fprintf(out, "  --%-17s%s\n", o->key, o->doc);
        }
    }
    if (spec->usage_tail) {
        fputs(spec->usage_tail, out);
    }
}

struct load_ctx {
    const wui_tk_opts_spec *spec;
    void *base;
};

static void load_line(
    void *ctx,
    const char *path,
    int line,
    const char *key,
    const char *val) {
    struct load_ctx *lc = ctx;
    char origin[PATH_MAX + 16];
    snprintf(origin, sizeof(origin), "%s:%d", path, line);
    if (!val) {
        fprintf(stderr, "[%s] %s: expected 'key = value'\n", lc->spec->name(), origin);
        return;
    }
    const wui_tk_opt *o = opt_find(lc->spec, key, strlen(key));
    if (!o) {
        fprintf(stderr, "[%s] %s: unknown key '%s'\n", lc->spec->name(), origin, key);
        return;
    }
    opt_apply(lc->spec, lc->base, o, val, origin);
}

static void write_default_file(
    const wui_tk_opts_spec *spec,
    const void *base,
    const char *path) {
    FILE *f = wui_tk_fs_create(spec->name(), path);
    if (!f) {
        return;
    }
#ifndef _WIN32
    fchmod(fileno(f), 0600);
#endif
    wui_tk_options_write_default(spec, base, f);
    fclose(f);
}

static void load_file(const wui_tk_opts_spec *spec, void *base, const char *path) {
    struct load_ctx lc = { .spec = spec, .base = base };
    if (wui_tk_config_parse_file(path, load_line, &lc)) {
        return;
    }
    if (errno == ENOENT) {
        write_default_file(spec, base, path);
    } else {
        fprintf(stderr, "[%s] cannot read %s: %s\n",
                spec->name(), path, strerror(errno));
    }
}

static void load_env(const wui_tk_opts_spec *spec, void *base) {
    const char *prefix = spec->env_prefix ? spec->env_prefix : "";
    for (size_t i = 0; i < spec->count; i++) {
        char name[64];
        int w = snprintf(name, sizeof(name), "%s", prefix);
        if (w < 0 || (size_t)w >= sizeof(name)) {
            continue;
        }
        size_t pos = (size_t)w;
        const char *k = spec->table[i].key;
        for (; *k && pos + 1u < sizeof(name); k++) {
            name[pos++] = *k == '-' ? '_' : (char)toupper((unsigned char)*k);
        }
        if (*k) {
            continue;
        }
        name[pos] = '\0';
        const char *val = getenv(name);
        if (val && val[0]) {
            char origin[80];
            snprintf(origin, sizeof(origin), "$%s", name);
            opt_apply(spec, base, &spec->table[i], val, origin);
        }
    }
}

struct parsed_arg {
    const char *key;
    size_t klen;
    const char *val;
};

enum args_result { ARGS_OK = 0, ARGS_HELP, ARGS_BAD };

static enum args_result split_args(
    const wui_tk_opts_spec *spec,
    int argc,
    char **argv,
    struct parsed_arg *args,
    int *n) {
    *n = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
            return ARGS_HELP;
        }
        if (strncmp(a, "--", 2) || !a[2]) {
            fprintf(stderr, "[%s] unexpected argument '%s'\n", spec->name(), a);
            return ARGS_BAD;
        }
        struct parsed_arg *out = &args[(*n)++];
        out->key = a + 2;
        const char *eq = strchr(out->key, '=');
        if (eq) {
            out->klen = (size_t)(eq - out->key);
            out->val = eq + 1;
        } else {
            out->klen = strlen(out->key);
            const wui_tk_opt *o = opt_find(spec, out->key, out->klen);
            if (o && (o->type == &WUI_TK_OPT_TYPE_BOOL || o->type == &WUI_TK_OPT_TYPE_NOT_BOOL)) {
                if (i + 1 < argc && parse_bool_word(argv[i + 1]) >= 0) {
                    out->val = argv[++i];
                } else {
                    out->val = "true";
                }
            } else if (i + 1 < argc) {
                out->val = argv[++i];
            } else {
                fprintf(stderr, "[%s] '%s' needs a value\n", spec->name(), a);
                return ARGS_BAD;
            }
        }
    }
    return ARGS_OK;
}

static bool is_config_arg(const struct parsed_arg *a) {
    const char *name = "config";
    return a->klen == strlen(name) && !strncmp(a->key, name, a->klen);
}

static const char *find_config(
    const wui_tk_opts_spec *spec,
    char *buf,
    size_t n,
    const struct parsed_arg *args,
    int nargs) {
    const char *path = NULL;
    for (int i = 0; i < nargs; i++) {
        if (is_config_arg(&args[i])) {
            path = args[i].val;
        }
    }
    if (!path) {
        const char *env = getenv(spec->config_env);
        if (env && env[0]) {
            path = env;
        }
    }
    if (!path && spec->config_file && wui_tk_path_xdg_config_path(buf, n, spec->config_file)) {
        path = buf;
    }
    return path && ascii_strcasecmp(path, "NONE") ? path : NULL;
}

int wui_tk_options_load(
    const wui_tk_opts_spec *spec,
    void *base,
    int argc,
    char **argv,
    char **config_path) {
    *config_path = NULL;
    memset(base, 0, spec->size);
    spec->defaults(base);
    struct parsed_arg *args = calloc((size_t)(argc > 0 ? argc : 1), sizeof(*args));
    if (!args) {
        return 2;
    }
    int nargs = 0;
    enum args_result r = split_args(spec, argc, argv, args, &nargs);
    if (r != ARGS_OK) {
        print_usage(spec, r == ARGS_HELP ? stdout : stderr);
        free(args);
        return r == ARGS_HELP ? 1 : 2;
    }

    char defpath[PATH_MAX];
    const char *path = find_config(spec, defpath, sizeof(defpath), args, nargs);
    if (path) {
        *config_path = dup_cstr(path);
        if (!*config_path) {
            free(args);
            wui_tk_options_destroy(spec, base);
            return 2;
        }
        load_file(spec, base, path);
    }
    load_env(spec, base);

    int result = 0;
    for (int i = 0; i < nargs && !result; i++) {
        if (is_config_arg(&args[i])) {
            continue;
        }
        const wui_tk_opt *o = opt_find(spec, args[i].key, args[i].klen);
        if (!o) {
            fprintf(stderr, "[%s] unknown option '--%.*s'\n", spec->name(),
                    (int)args[i].klen, args[i].key);
            print_usage(spec, stderr);
            result = 2;
            continue;
        }
        char origin[80];
        snprintf(origin, sizeof(origin), "--%s", o->key);
        if (!opt_apply(spec, base, o, args[i].val, origin)) {
            result = 2;
        }
    }
    free(args);
    if (result) {
        wui_tk_options_destroy(spec, base);
        free(*config_path);
        *config_path = NULL;
    }
    return result;
}

void wui_tk_options_destroy(const wui_tk_opts_spec *spec, void *base) {
    for (size_t i = 0; i < spec->count; i++) {
        if (spec->table[i].type->release) {
            spec->table[i].type->release(field_of(&spec->table[i], base));
        }
    }
}

bool wui_tk_options_copy(const wui_tk_opts_spec *spec, void *dst, const void *src) {
    memcpy(dst, src, spec->size);
    for (size_t i = 0; i < spec->count; i++) {
        if (spec->table[i].type == &WUI_TK_OPT_TYPE_TEXT) {
            *(const char **)field_of(&spec->table[i], dst) = NULL;
        }
    }
    for (size_t i = 0; i < spec->count; i++) {
        const wui_tk_opt *o = &spec->table[i];
        if (o->type != &WUI_TK_OPT_TYPE_TEXT) {
            continue;
        }
        const char *value = *(const char *const *)field_of_const(o, src);
        if (!value || *(const char *const *)field_of_const(o, dst)) {
            continue;
        }
        if (!parse_text(o, value, field_of(o, dst))) {
            wui_tk_options_destroy(spec, dst);
            return false;
        }
    }
    return true;
}

bool wui_tk_options_set(
    const wui_tk_opts_spec *spec,
    void *base,
    const char *key,
    const char *val) {
    const wui_tk_opt *o = opt_find(spec, key, strlen(key));
    if (!o) {
        fprintf(stderr, "[%s] unknown key '%s'\n", spec->name(), key);
        return false;
    }
    return opt_apply(spec, base, o, val, key);
}

bool wui_tk_options_validate(
    const wui_tk_opts_spec *spec,
    const char *key,
    const char *val) {
    const wui_tk_opt *o = opt_find(spec, key, strlen(key));
    if (!o) {
        return false;
    }
    if (!val[0]) {
        return true;
    }
    void *scratch = calloc(1u, spec->size);
    if (!scratch) {
        return false;
    }
    bool valid = o->type->parse(o, val, field_of(o, scratch));
    wui_tk_options_destroy(spec, scratch);
    free(scratch);
    return valid;
}

bool wui_tk_options_format(
    const wui_tk_opts_spec *spec,
    const void *base,
    const char *key,
    char *out,
    size_t size) {
    if (!spec || !base || !key || !out || !size) {
        return false;
    }
    const wui_tk_opt *o = opt_find(spec, key, strlen(key));
    if (!o) {
        return false;
    }
    const void *field = field_of_const(o, base);
    if (o->type == &WUI_TK_OPT_TYPE_TEXT) {
        const char *value = *(const char *const *)field;
        int n = snprintf(out, size, "%s", value ? value : "");
        return n >= 0 && (size_t)n < size;
    }
    char buf[64];
    o->type->format(o, field, buf, sizeof(buf));
    int n = snprintf(out, size, "%s", buf);
    return n >= 0 && (size_t)n < size;
}

static ptrdiff_t read_line_alloc(char **lineptr, size_t *cap, FILE *stream) {
    size_t len = 0;
    if (!*lineptr || *cap == 0u) {
        size_t init_cap = 128u;
        char *buf = malloc(init_cap);
        if (!buf) {
            return -1;
        }
        *lineptr = buf;
        *cap = init_cap;
    }
    int c;
    while ((c = fgetc(stream)) != EOF) {
        if (len >= (size_t)PTRDIFF_MAX - 1u) {
            return -1;
        }
        if (len + 2u > *cap) {
            if (*cap > SIZE_MAX / 2u) {
                return -1;
            }
            size_t next_cap = *cap * 2u;
            char *grown = realloc(*lineptr, next_cap);
            if (!grown) {
                return -1;
            }
            *lineptr = grown;
            *cap = next_cap;
        }
        (*lineptr)[len++] = (char)c;
        if (c == '\n') {
            break;
        }
    }
    if (len == 0u && c == EOF) {
        return -1;
    }
    (*lineptr)[len] = '\0';
    return (ptrdiff_t)len;
}

bool wui_tk_options_save(
    const wui_tk_opts_spec *spec,
    const void *base,
    const char *path,
    const char *const *keys,
    size_t count) {
    if (!count) {
        return true;
    }
    if (!spec || !base || !path || !keys) {
        errno = EINVAL;
        return false;
    }
    char temp[PATH_MAX + 16];
    char (*values)[1024] = calloc(count, sizeof(*values));
    bool *written = calloc(count, sizeof(*written));
    FILE *in = NULL;
    FILE *out = NULL;
    char *line = NULL;
    size_t cap = 0;
    bool ok = false;
    int saved_errno = EINVAL;
    if (!values || !written) {
        saved_errno = ENOMEM;
        goto done;
    }
    for (size_t i = 0; i < count; i++) {
        if (!keys[i] ||
            !wui_tk_options_format(spec, base, keys[i], values[i], sizeof(values[i])) ||
            strpbrk(values[i], "\r\n") ||
            strlen(keys[i]) + strlen(values[i]) + 4u >= 1024u) {
            goto done;
        }
        size_t len = strlen(values[i]);
        if (len && (isspace((unsigned char)values[i][0]) ||
                    isspace((unsigned char)values[i][len - 1u]))) {
            goto done;
        }
    }
    char target[PATH_MAX];
    int tn = snprintf(target, sizeof(target), "%s", path);
    if (tn < 0 || (size_t)tn >= sizeof(target)) {
        saved_errno = ENAMETOOLONG;
        goto done;
    }
#ifndef _WIN32
    char *resolved = realpath(target, NULL);
    if (resolved) {
        int rn = snprintf(target, sizeof(target), "%s", resolved);
        free(resolved);
        if (rn < 0 || (size_t)rn >= sizeof(target)) {
            saved_errno = ENAMETOOLONG;
            goto done;
        }
    } else if (errno != ENOENT) {
        goto io_error;
    }
#endif
    if (!wui_tk_path_mkdir_parents(target)) {
        goto io_error;
    }
#ifndef _WIN32
    int in_fd = open(target, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (in_fd < 0) {
        if (errno != ENOENT) {
            goto io_error;
        }
    } else {
        struct stat st;
        if (fstat(in_fd, &st) < 0) {
            int err = errno;
            close(in_fd);
            errno = err;
            goto io_error;
        }
        if (!S_ISREG(st.st_mode)) {
            close(in_fd);
            goto done;
        }
        in = fdopen(in_fd, "r");
        if (!in) {
            int err = errno;
            close(in_fd);
            errno = err;
            goto io_error;
        }
    }
#else
    in = fopen(target, "r");
    if (!in && errno != ENOENT) {
        goto io_error;
    }
#endif
    out = temp_open(target, temp, sizeof(temp));
    if (!out) {
        goto io_error;
    }
    bool newline = true;
    ptrdiff_t len;
    while (in && (len = read_line_alloc(&line, &cap, in)) >= 0) {
        const char *start = line;
        while (isspace((unsigned char)*start)) {
            start++;
        }
        const char *eq = strchr(start, '=');
        const char *end = eq;
        if (end) {
            while (end > start && isspace((unsigned char)end[-1])) {
                end--;
            }
        }
        const wui_tk_opt *existing = *start != '#' && end
            ? opt_find(spec, start, (size_t)(end - start))
            : NULL;
        size_t i;
        for (i = 0; i < count; i++) {
            if (existing) {
                const wui_tk_opt *selected = opt_find(spec, keys[i], strlen(keys[i]));
                if (selected && existing->off == selected->off && existing->type == selected->type) {
                    break;
                }
            }
        }
        if (i < count) {
            if (fprintf(out, "%s = %s\n", keys[i], values[i]) < 0) {
                goto io_error;
            }
            written[i] = true;
            newline = true;
        } else {
            if (fwrite(line, 1u, (size_t)len, out) != (size_t)len) {
                goto io_error;
            }
            newline = len > 0 && line[len - 1] == '\n';
        }
    }
    if (in && ferror(in)) {
        goto io_error;
    }
    for (size_t i = 0; i < count; i++) {
        if (written[i]) {
            continue;
        }
        if (!newline && fputc('\n', out) == EOF) {
            goto io_error;
        }
        if (fprintf(out, "%s = %s\n", keys[i], values[i]) < 0) {
            goto io_error;
        }
        newline = true;
    }
    FILE *staged = out;
    out = NULL;
    if (!temp_commit(staged, temp, target)) {
        goto io_error;
    }
    ok = true;
    goto done;
io_error:
    saved_errno = errno ? errno : EIO;
done:
    if (out) {
        fclose(out);
        remove(temp);
    }
    if (in) {
        fclose(in);
    }
    free(line);
    free(values);
    free(written);
    if (!ok) {
        errno = saved_errno;
    }
    return ok;
}

void wui_tk_options_write_default(
    const wui_tk_opts_spec *spec,
    const void *base,
    FILE *out) {
    fprintf(out,
        "# %s configuration: flat 'key = value' lines.\n"
        "# Everything below is commented out; shown values are the defaults.\n"
        "# An empty value ('key =') resets a key to its default.\n",
        spec->name());
    if (spec->file_note) {
        fputs(spec->file_note, out);
    }
    for (size_t i = 0; i < spec->count; i++) {
        const wui_tk_opt *o = &spec->table[i];
        if (o->unlisted) {
            continue;
        }
        char val[256];
        o->type->format(o, field_of_const(o, base), val, sizeof(val));
        if (o->doc) {
            fprintf(out, "\n# %s\n", o->doc);
        }
        fprintf(out, "#%s = %s\n", o->key, val);
    }
}

size_t wui_tk_options_count(const wui_tk_opts_spec *spec) {
    size_t n = 0;
    for (size_t i = 0; i < spec->count; i++) {
        n += !spec->table[i].unlisted;
    }
    return n;
}

bool wui_tk_options_at(
    const wui_tk_opts_spec *spec,
    size_t index,
    wui_tk_opts_option *out) {
    for (size_t i = 0; i < spec->count; i++) {
        const wui_tk_opt *o = &spec->table[i];
        if (o->unlisted) {
            continue;
        }
        if (index--) {
            continue;
        }
        *out = (wui_tk_opts_option){
            .key = o->key,
            .doc = o->doc,
            .kind = o->type->kind,
            .min = o->min,
            .max = o->max,
        };
        return true;
    }
    return false;
}

const char *wui_tk_options_choice_at(
    const wui_tk_opts_spec *spec,
    const char *key,
    size_t index) {
    const wui_tk_opt *o = opt_find(spec, key, strlen(key));
    if (!o || !o->type->choice) {
        return NULL;
    }
    return o->type->choice(o, index);
}
