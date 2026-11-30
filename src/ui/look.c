/* Runtime theme catalog, preview/commit manager, .theme metadata, and palette-to-CSS bridge. */

#ifndef _WIN32
#  ifndef _POSIX_C_SOURCE
#    define _POSIX_C_SOURCE 200809L
#  endif
#endif
/* With _POSIX_C_SOURCE alone, Darwin's struct stat has st_mtime and
 * st_mtimensec instead of the st_mtimespec that get_file_stamp() reads. */
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#  define _DARWIN_C_SOURCE
#endif

#include "wui_tk/look.h"

#include "base/grow.h"

#ifdef WUI_TK_ENABLE_JSON
#  include <yyjson.h>
#endif

#ifndef _WIN32
#  include <dirent.h>
#  include <limits.h>
#  include <sys/stat.h>
#  include <time.h>
#endif

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct look_theme_value {
    char *block;
    char *key;
    char *value;
} look_theme_value;

typedef struct look_theme_data {
    look_theme_value *items;
    int32_t count;
    int32_t cap;
} look_theme_data;

typedef struct look_file_stamp {
    int64_t sec;
    int64_t nsec;
    int64_t size;
    uint64_t ino;
    uint64_t dev;
    bool valid;
} look_file_stamp;

typedef struct look_catalog_entry {
    char *name;
    char *label;
    char *css_overlay;
    char *css_path;
    char *data_path;
    uint32_t polarity;
    uint32_t preset;
    wui_tk_palette palette;
    look_theme_data data;
    wui_tk_css_sheet cached_sheet;
    look_file_stamp css_stamp;
    look_file_stamp data_stamp;
    bool has_cached_sheet;
    uint8_t has_custom_palette;
} look_catalog_entry;

struct wui_tk_look_impl {
    look_catalog_entry *entries;
    uint32_t entry_count;
    uint32_t entry_cap;

    bool catalog_mode;
    bool has_identity;
    wui_tk_app_identity identity;
    char *dev_themes_dir;

    wui_tk_metrics metrics;
    wui_tk_palette committed_palette;
    wui_tk_palette preview_palette;
    wui_tk_css_sheet committed_sheet;
    wui_tk_css_sheet preview_sheet;
    look_theme_data committed_data;
    look_theme_data preview_data;
    char *committed_name;
    char *committed_overlay;

    int32_t preview_index;
    uint64_t epoch;

    wui_tk_look_changed_fn listener;
    void *listener_ud;
};

static char *look_dup_n(const char *s, size_t len) {
    char *out = (char *)malloc(len + 1u);
    if (!out) {
        return NULL;
    }
    if (len > 0u && s) {
        memcpy(out, s, len);
    }
    out[len] = '\0';
    return out;
}

static char *look_dup_cstr(const char *s) {
    return s ? look_dup_n(s, strlen(s)) : NULL;
}

static char *look_dup_str(wui_tk_str s) {
    return look_dup_n(s.data, s.len);
}

static int look_strcasecmp(const char *a, const char *b) {
    const unsigned char *pa = (const unsigned char *)(a ? a : "");
    const unsigned char *pb = (const unsigned char *)(b ? b : "");
    while (*pa && *pb) {
        int ca = tolower(*pa);
        int cb = tolower(*pb);
        if (ca != cb) {
            return ca - cb;
        }
        pa++;
        pb++;
    }
    return tolower(*pa) - tolower(*pb);
}

static char *look_trim_cstr(char *s) {
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') {
        s++;
    }
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) {
        *--e = '\0';
    }
    return s;
}

static void theme_data_clear(look_theme_data *data) {
    if (!data) {
        return;
    }
    for (int32_t i = 0; i < data->count; i++) {
        free(data->items[i].block);
        free(data->items[i].key);
        free(data->items[i].value);
    }
    free(data->items);
    *data = (look_theme_data){0};
}

static bool theme_data_set(
    look_theme_data *data,
    const char *block,
    const char *key,
    const char *value) {
    for (int32_t i = 0; i < data->count; i++) {
        look_theme_value *item = &data->items[i];
        if (strcmp(item->block, block) != 0 || strcmp(item->key, key) != 0) {
            continue;
        }
        char *copy = look_dup_cstr(value);
        if (!copy) {
            return false;
        }
        free(item->value);
        item->value = copy;
        return true;
    }
    if (!WUI_TK_GROW_I32(data->items, data->cap, data->count + 1)) {
        return false;
    }
    look_theme_value *item = &data->items[data->count];
    item->block = look_dup_cstr(block);
    item->key = look_dup_cstr(key);
    item->value = look_dup_cstr(value);
    if (!item->block || !item->key || !item->value) {
        free(item->block);
        free(item->key);
        free(item->value);
        return false;
    }
    data->count++;
    return true;
}

static bool theme_data_copy(look_theme_data *dst, const look_theme_data *src) {
    theme_data_clear(dst);
    if (!src) {
        return true;
    }
    for (int32_t i = 0; i < src->count; i++) {
        const look_theme_value *item = &src->items[i];
        if (!theme_data_set(dst, item->block, item->key, item->value)) {
            theme_data_clear(dst);
            return false;
        }
    }
    return true;
}

static const char *theme_data_value(
    const look_theme_data *data,
    const char *block,
    const char *key) {
    if (!data || !block || !key) {
        return NULL;
    }
    for (int32_t i = 0; i < data->count; i++) {
        const look_theme_value *item = &data->items[i];
        if (strcmp(item->block, block) == 0 && strcmp(item->key, key) == 0) {
            return item->value;
        }
    }
    return NULL;
}

static uint32_t parse_polarity(const char *value) {
    wui_tk_str v = wui_tk_cstr(value);
    if (wui_tk_str_eq_ignore_case(v, WUI_TK_LIT("dark"))) {
        return (uint32_t)WUI_TK_POLARITY_DARK;
    }
    if (wui_tk_str_eq_ignore_case(v, WUI_TK_LIT("light"))) {
        return (uint32_t)WUI_TK_POLARITY_LIGHT;
    }
    return (uint32_t)WUI_TK_POLARITY_UNKNOWN;
}

static void data_warning(
    const char *tag,
    const char *path,
    int line,
    const char *message,
    const char *detail) {
    if (detail) {
        fprintf(stderr, "[%s] %s:%d: %s '%s'\n", tag, path, line, message, detail);
    } else {
        fprintf(stderr, "[%s] %s:%d: %s\n", tag, path, line, message);
    }
}

static bool theme_data_load(
    const char *path,
    look_theme_data *data,
    char **out_label,
    uint32_t *out_polarity,
    const char *tag) {
    char *text = wui_tk_file_read(path, tag);
    if (!text) {
        return false;
    }
    char *section = NULL;
    int line = 0;
    for (char *p = text; p && *p;) {
        char *end = strchr(p, '\n');
        if (end) {
            *end = '\0';
        }
        line++;
        char *entry = look_trim_cstr(p);
        if (*entry && *entry != '#') {
            if (*entry == '[') {
                char *close = strchr(entry + 1, ']');
                if (!close || close[1] != '\0') {
                    data_warning(tag, path, line, "bad data block header", entry);
                } else {
                    *close = '\0';
                    section = look_trim_cstr(entry + 1);
                    if (!*section) {
                        data_warning(tag, path, line, "empty data block name", NULL);
                    }
                }
            } else {
                char *eq = strchr(entry, '=');
                if (!eq) {
                    data_warning(tag, path, line, "missing value for key", entry);
                } else {
                    *eq = '\0';
                    char *key = look_trim_cstr(entry);
                    char *value = look_trim_cstr(eq + 1);
                    if (section) {
                        if (!theme_data_set(data, section, key, value)) {
                            break;
                        }
                    } else if (strcmp(key, "label") == 0) {
                        char *copy = look_dup_cstr(value);
                        if (!copy) {
                            break;
                        }
                        free(*out_label);
                        *out_label = copy;
                    } else if (strcmp(key, "polarity") == 0) {
                        uint32_t pol = parse_polarity(value);
                        *out_polarity = pol;
                        if (pol == (uint32_t)WUI_TK_POLARITY_UNKNOWN) {
                            data_warning(tag, path, line, "bad polarity", value);
                        }
                    } else {
                        data_warning(tag, path, line, "unknown theme metadata key", key);
                    }
                }
            }
        }
        p = end ? end + 1 : NULL;
    }
    free(text);
    return true;
}

static void entry_clear(look_catalog_entry *e) {
    if (!e) {
        return;
    }
    free(e->name);
    free(e->label);
    free(e->css_overlay);
    free(e->css_path);
    free(e->data_path);
    theme_data_clear(&e->data);
    wui_tk_css_sheet_destroy(&e->cached_sheet);
    *e = (look_catalog_entry){0};
}

static bool has_suffix(const char *s, size_t len, const char *suffix, size_t slen) {
    return len > slen && memcmp(s + len - slen, suffix, slen) == 0;
}

static char *title_case(const char *name) {
    size_t len = strlen(name);
    char *out = (char *)malloc(len + 1u);
    if (!out) {
        return NULL;
    }
    size_t n = 0u;
    bool word = true;
    for (const char *p = name; *p; p++) {
        if (*p == '-' || *p == '_') {
            if (n > 0u && out[n - 1u] != ' ') {
                out[n++] = ' ';
            }
            word = true;
        } else {
            out[n++] = word ? (char)toupper((unsigned char)*p) : *p;
            word = false;
        }
    }
    out[n] = '\0';
    return out;
}

static bool same_cstr(const char *a, const char *b) {
    return a == b || (a && b && strcmp(a, b) == 0);
}

static look_file_stamp get_file_stamp(const char *path) {
#ifndef _WIN32
    struct stat st;
    if (!path || stat(path, &st) != 0) {
        return (look_file_stamp){0};
    }
#  ifdef __APPLE__
    struct timespec mt = st.st_mtimespec;
#  else
    struct timespec mt = st.st_mtim;
#  endif
    return (look_file_stamp){
        .sec = (int64_t)mt.tv_sec,
        .nsec = (int64_t)mt.tv_nsec,
        .size = (int64_t)st.st_size,
        .ino = (uint64_t)st.st_ino,
        .dev = (uint64_t)st.st_dev,
        .valid = true,
    };
#else
    (void)path;
    return (look_file_stamp){0};
#endif
}

static bool same_stamp(look_file_stamp a, look_file_stamp b) {
    return a.valid == b.valid &&
           a.sec == b.sec &&
           a.nsec == b.nsec &&
           a.size == b.size &&
           a.ino == b.ino &&
           a.dev == b.dev;
}

static look_catalog_entry *catalog_find_or_add(
    struct wui_tk_look_impl *im,
    const char *name,
    size_t len) {
    for (uint32_t i = 0u; i < im->entry_count; i++) {
        look_catalog_entry *e = &im->entries[i];
        if (strlen(e->name) == len && memcmp(e->name, name, len) == 0) {
            return e;
        }
    }
    if (!WUI_TK_GROW(im->entries, im->entry_cap, im->entry_count + 1u)) {
        return NULL;
    }
    look_catalog_entry *e = &im->entries[im->entry_count];
    *e = (look_catalog_entry){0};
    e->name = look_dup_n(name, len);
    if (!e->name) {
        return NULL;
    }
    e->preset = (uint32_t)WUI_TK_THEME_DARK;
    e->palette = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    im->entry_count++;
    return e;
}

static char *join_path(const char *dir, const char *file) {
    size_t dlen = strlen(dir);
    size_t flen = strlen(file);
    char *out = (char *)malloc(dlen + 1u + flen + 1u);
    if (!out) {
        return NULL;
    }
    memcpy(out, dir, dlen);
    out[dlen] = '/';
    memcpy(out + dlen + 1u, file, flen);
    out[dlen + 1u + flen] = '\0';
    return out;
}

static void catalog_scan_dir(struct wui_tk_look_impl *im, const char *dir) {
#ifndef _WIN32
    if (!dir || !dir[0]) {
        return;
    }
    DIR *d = opendir(dir);
    if (!d) {
        return;
    }
    static const char CSS_SUFFIX[] = ".css";
    static const char DATA_SUFFIX[] = ".theme";
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        const char *f = ent->d_name;
        size_t len = strlen(f);
        bool css = has_suffix(f, len, CSS_SUFFIX, sizeof(CSS_SUFFIX) - 1u);
        bool data = has_suffix(f, len, DATA_SUFFIX, sizeof(DATA_SUFFIX) - 1u);
        if (f[0] == '.' || (!css && !data)) {
            continue;
        }
        size_t blen = len - (css ? (sizeof(CSS_SUFFIX) - 1u) : (sizeof(DATA_SUFFIX) - 1u));
        look_catalog_entry *e = catalog_find_or_add(im, f, blen);
        if (!e) {
            continue;
        }
        char **slot = css ? &e->css_path : &e->data_path;
        if (!*slot) {
            *slot = join_path(dir, f);
        }
    }
    closedir(d);
#else
    (void)im;
    (void)dir;
#endif
}

static int catalog_entry_compare(const void *a, const void *b) {
    const look_catalog_entry *ea = (const look_catalog_entry *)a;
    const look_catalog_entry *eb = (const look_catalog_entry *)b;
    return look_strcasecmp(ea->label, eb->label);
}

static const wui_tk_app_identity *look_identity(const struct wui_tk_look_impl *im) {
    return im->has_identity ? &im->identity : wui_tk_app_identity_current();
}

static void look_scan_catalog(struct wui_tk_look_impl *im) {
    look_catalog_entry *old_entries = im->entries;
    uint32_t old_count = im->entry_count;
    im->entries = NULL;
    im->entry_count = 0u;
    im->entry_cap = 0u;

    const wui_tk_app_identity *id = look_identity(im);
    const char *tag = (id && id->id[0]) ? id->id : "wui_tk";

    char user_dir[WUI_TK_APP_IDENTITY_PATH_MAX];
    if (wui_tk_app_identity_config_path(id, user_dir, sizeof(user_dir), "themes")) {
        catalog_scan_dir(im, user_dir);
    }
    if (im->dev_themes_dir && im->dev_themes_dir[0]) {
        catalog_scan_dir(im, im->dev_themes_dir);
    }
    char bundle_dir[WUI_TK_APP_IDENTITY_PATH_MAX];
    if (wui_tk_platform_resource_dir(bundle_dir, sizeof(bundle_dir) - sizeof("/themes")) == 0) {
        size_t blen = strlen(bundle_dir);
        if (blen + sizeof("/themes") <= sizeof(bundle_dir)) {
            memcpy(bundle_dir + blen, "/themes", sizeof("/themes"));
            catalog_scan_dir(im, bundle_dir);
        }
    }
    char data_dir[WUI_TK_APP_IDENTITY_PATH_MAX];
    if (wui_tk_app_identity_data_path(id, data_dir, sizeof(data_dir), "themes")) {
        catalog_scan_dir(im, data_dir);
    }

    uint32_t out_n = 0u;
    for (uint32_t i = 0u; i < im->entry_count; i++) {
        look_catalog_entry *e = &im->entries[i];
        if (e->data_path) {
            theme_data_load(e->data_path, &e->data, &e->label, &e->polarity, tag);
        }
        if (!e->label) {
            e->label = title_case(e->name);
        }
        if (!e->label) {
            entry_clear(e);
            continue;
        }
        for (uint32_t k = 0u; k < old_count; k++) {
            look_catalog_entry *o = &old_entries[k];
            if (o->has_cached_sheet &&
                same_cstr(o->name, e->name) &&
                same_cstr(o->css_path, e->css_path) &&
                same_cstr(o->data_path, e->data_path)) {
                e->cached_sheet = o->cached_sheet;
                memset(&o->cached_sheet, 0, sizeof(o->cached_sheet));
                e->has_cached_sheet = true;
                e->css_stamp = o->css_stamp;
                e->data_stamp = o->data_stamp;
                o->has_cached_sheet = false;
                break;
            }
        }
        im->entries[out_n++] = *e;
    }
    im->entry_count = out_n;
    if (out_n > 1u) {
        qsort(im->entries, (size_t)out_n, sizeof(*im->entries), catalog_entry_compare);
    }

    for (uint32_t k = 0u; k < old_count; k++) {
        entry_clear(&old_entries[k]);
    }
    free(old_entries);
}

typedef struct css_warn_ctx {
    const char *tag;
    const char *path;
} css_warn_ctx;

static void catalog_css_warning(const wui_tk_css_diagnostic *diag, void *userdata) {
    const css_warn_ctx *ctx = (const css_warn_ctx *)userdata;
    wui_tk_str msg = wui_tk_css_diagnostic_message(diag->kind);
    fprintf(stderr, "[%s] %s:%zu:%zu: %.*s '%.*s: %.*s'\n",
            ctx && ctx->tag ? ctx->tag : "wui_tk",
            ctx && ctx->path ? ctx->path : "",
            diag->line, diag->column,
            (int)msg.len, msg.data ? msg.data : "",
            (int)diag->property.len, diag->property.data ? diag->property.data : "",
            (int)diag->value.len, diag->value.data ? diag->value.data : "");
}

static wui_tk_status catalog_load_css_file(
    wui_tk_css_sheet *out_sheet,
    const char *tag,
    const char *css_path) {
    wui_tk_css_sheet_clear(out_sheet);
    if (!css_path || !css_path[0]) {
        return WUI_TK_OK;
    }
    char *text = wui_tk_file_read(css_path, tag);
    if (!text) {
        return WUI_TK_ERR_NOT_FOUND;
    }
    css_warn_ctx ctx = { .tag = tag, .path = css_path };
    wui_tk_status st = wui_tk_css_parse_deferred(
        out_sheet, wui_tk_cstr(text), catalog_css_warning, &ctx);
    free(text);
    return st;
}

static bool clone_sheet(wui_tk_css_sheet *dst, const wui_tk_css_sheet *src) {
    wui_tk_css_sheet_clear(dst);
    return wui_tk_css_sheet_append(dst, src) == WUI_TK_OK;
}

static bool is_css_path_ref(wui_tk_str ref) {
    for (size_t i = 0u; i < ref.len; i++) {
        if (ref.data[i] == '/' || ref.data[i] == '\\') {
            return true;
        }
    }
    return ref.len > 4u &&
           wui_tk_str_eq_ignore_case(
               wui_tk_str_from(ref.data + ref.len - 4u, 4u), WUI_TK_LIT(".css"));
}

static look_catalog_entry *catalog_find_entry(struct wui_tk_look_impl *im, wui_tk_str name) {
    wui_tk_str trimmed = wui_tk_str_trim(name);
    for (uint32_t i = 0u; i < im->entry_count; i++) {
        look_catalog_entry *e = &im->entries[i];
        if (wui_tk_str_eq(trimmed, wui_tk_cstr(e->name)) ||
            wui_tk_str_eq_ignore_case(trimmed, wui_tk_cstr(e->label))) {
            return e;
        }
    }
    return NULL;
}

static wui_tk_status look_build_sheet(
    wui_tk_css_sheet *sheet,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_str overlay_css) {
    wui_tk_status st = wui_tk_css_from_palette(sheet, palette, metrics);
    if (st != WUI_TK_OK) {
        return st;
    }
    if (!wui_tk_str_is_empty(overlay_css)) {
        wui_tk_css_sheet ov = {0};
        st = wui_tk_css_parse_deferred(&ov, overlay_css, NULL, NULL);
        if (st == WUI_TK_OK) {
            st = wui_tk_css_sheet_append(sheet, &ov);
        }
        wui_tk_css_sheet_destroy(&ov);
    }
    return st;
}

static void look_notify(struct wui_tk_look_impl *im) {
    im->epoch++;
    if (im->listener) {
        im->listener(im->listener_ud);
    }
}

static wui_tk_status look_ensure_init(wui_tk_look *look) {
    if (!look) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (look->impl) {
        return WUI_TK_OK;
    }
    return wui_tk_look_init(look, WUI_TK_THEME_DARK, NULL);
}

wui_tk_status wui_tk_look_init(
    wui_tk_look *look,
    wui_tk_theme_preset initial_preset,
    const wui_tk_metrics *metrics) {
    if (!look) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (look->impl) {
        wui_tk_look_destroy(look);
    }
    struct wui_tk_look_impl *im = (struct wui_tk_look_impl *)calloc(1u, sizeof(*im));
    if (!im) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    im->metrics = (metrics && metrics->scale > 0.0f && metrics->body_size > 0.0f)
        ? *metrics
        : wui_tk_metrics_default(metrics ? metrics->scale : 1.0f);
    im->preview_index = -1;
    im->epoch = 1u;
    look->impl = im;

    static const struct {
        wui_tk_theme_preset preset;
        const char *label;
        wui_tk_theme_polarity polarity;
    } builtins[4] = {
        { WUI_TK_THEME_DARK, "Dark", WUI_TK_POLARITY_DARK },
        { WUI_TK_THEME_MIDNIGHT, "Midnight", WUI_TK_POLARITY_DARK },
        { WUI_TK_THEME_HIGH_CONTRAST, "High Contrast", WUI_TK_POLARITY_DARK },
        { WUI_TK_THEME_LIGHT, "Light", WUI_TK_POLARITY_LIGHT }
    };

    for (size_t i = 0u; i < 4u; i++) {
        wui_tk_str pname = wui_tk_theme_preset_name(builtins[i].preset);
        wui_tk_palette pal = wui_tk_palette_preset(builtins[i].preset);
        if (!WUI_TK_GROW(im->entries, im->entry_cap, im->entry_count + 1u)) {
            wui_tk_look_destroy(look);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        look_catalog_entry *e = &im->entries[im->entry_count++];
        memset(e, 0, sizeof(*e));
        e->name = look_dup_str(pname);
        e->label = look_dup_cstr(builtins[i].label);
        e->polarity = (uint32_t)builtins[i].polarity;
        e->preset = (uint32_t)builtins[i].preset;
        e->palette = pal;
        e->has_custom_palette = 1u;
    }

    wui_tk_status st = wui_tk_look_apply_preset(look, initial_preset);
    if (st != WUI_TK_OK) {
        wui_tk_look_destroy(look);
        return st;
    }
    return WUI_TK_OK;
}

wui_tk_status wui_tk_look_init_catalog(
    wui_tk_look *look,
    wui_tk_str initial_theme,
    const wui_tk_metrics *metrics) {
    if (!look) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (look->impl) {
        wui_tk_look_destroy(look);
    }
    struct wui_tk_look_impl *im = (struct wui_tk_look_impl *)calloc(1u, sizeof(*im));
    if (!im) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    im->catalog_mode = true;
    im->metrics = (metrics && metrics->scale > 0.0f && metrics->body_size > 0.0f)
        ? *metrics
        : wui_tk_metrics_default(metrics ? metrics->scale : 1.0f);
    im->committed_palette = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    im->preview_index = -1;
    im->epoch = 1u;
    look->impl = im;

    look_scan_catalog(im);

    wui_tk_str trimmed = wui_tk_str_trim(initial_theme);
    if (!wui_tk_str_is_empty(trimmed)) {
        if (wui_tk_look_apply_name(look, trimmed) != WUI_TK_OK) {
            const wui_tk_app_identity *id = look_identity(im);
            fprintf(stderr, "[%s] unknown theme '%.*s'\n",
                    (id && id->id[0]) ? id->id : "wui_tk",
                    (int)trimmed.len, trimmed.data ? trimmed.data : "");
        }
    }
    return WUI_TK_OK;
}

void wui_tk_look_set_identity(
    wui_tk_look *look,
    const wui_tk_app_identity *identity) {
    if (!look || look_ensure_init(look) != WUI_TK_OK) {
        return;
    }
    struct wui_tk_look_impl *im = look->impl;
    if (identity) {
        im->identity = *identity;
        im->has_identity = true;
    } else {
        memset(&im->identity, 0, sizeof(im->identity));
        im->has_identity = false;
    }
    if (im->catalog_mode) {
        look_scan_catalog(im);
    }
}

void wui_tk_look_set_dev_themes_dir(wui_tk_look *look, wui_tk_str dir) {
    if (!look || look_ensure_init(look) != WUI_TK_OK) {
        return;
    }
    struct wui_tk_look_impl *im = look->impl;
    char *copy = wui_tk_str_is_empty(dir) ? NULL : look_dup_str(dir);
    if (!wui_tk_str_is_empty(dir) && !copy) {
        return;
    }
    free(im->dev_themes_dir);
    im->dev_themes_dir = copy;
    if (im->catalog_mode) {
        look_scan_catalog(im);
    }
}

size_t wui_tk_look_rescan(wui_tk_look *look) {
    if (!look || look_ensure_init(look) != WUI_TK_OK) {
        return 0u;
    }
    struct wui_tk_look_impl *im = look->impl;
    wui_tk_look_cancel(look);
    if (im->catalog_mode) {
        look_scan_catalog(im);
    }
    return im->entry_count;
}

void wui_tk_look_destroy(wui_tk_look *look) {
    if (!look || !look->impl) {
        return;
    }
    struct wui_tk_look_impl *im = look->impl;
    for (uint32_t i = 0u; i < im->entry_count; i++) {
        entry_clear(&im->entries[i]);
    }
    free(im->entries);
    free(im->dev_themes_dir);
    free(im->committed_name);
    free(im->committed_overlay);
    theme_data_clear(&im->committed_data);
    theme_data_clear(&im->preview_data);
    wui_tk_css_sheet_destroy(&im->committed_sheet);
    wui_tk_css_sheet_destroy(&im->preview_sheet);
    free(im);
    look->impl = NULL;
}

void wui_tk_look_set_listener(
    wui_tk_look *look,
    wui_tk_look_changed_fn changed,
    void *userdata) {
    if (!look || look_ensure_init(look) != WUI_TK_OK) {
        return;
    }
    look->impl->listener = changed;
    look->impl->listener_ud = userdata;
}

wui_tk_status wui_tk_look_register_theme(
    wui_tk_look *look,
    wui_tk_str name,
    wui_tk_str label,
    wui_tk_theme_polarity polarity,
    const wui_tk_palette *palette,
    wui_tk_str css_overlay) {
    wui_tk_status st = look_ensure_init(look);
    if (st != WUI_TK_OK) {
        return st;
    }
    if (wui_tk_str_is_empty(name)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    struct wui_tk_look_impl *im = look->impl;
    if (!WUI_TK_GROW(im->entries, im->entry_cap, im->entry_count + 1u)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    look_catalog_entry *e = &im->entries[im->entry_count++];
    memset(e, 0, sizeof(*e));
    e->name = look_dup_str(name);
    e->label = look_dup_str(wui_tk_str_is_empty(label) ? name : label);
    e->css_overlay = wui_tk_str_is_empty(css_overlay) ? NULL : look_dup_str(css_overlay);
    e->polarity = (uint32_t)polarity;
    e->preset = (uint32_t)WUI_TK_THEME_DARK;
    e->palette = palette ? *palette : wui_tk_palette_preset(WUI_TK_THEME_DARK);
    e->has_custom_palette = 1u;
    if (!e->name || !e->label || (!wui_tk_str_is_empty(css_overlay) && !e->css_overlay)) {
        entry_clear(e);
        im->entry_count--;
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    return WUI_TK_OK;
}

wui_tk_status wui_tk_look_set_metrics(wui_tk_look *look, const wui_tk_metrics *metrics) {
    wui_tk_status st = look_ensure_init(look);
    if (st != WUI_TK_OK) {
        return st;
    }
    struct wui_tk_look_impl *im = look->impl;
    im->metrics = (metrics && metrics->scale > 0.0f && metrics->body_size > 0.0f)
        ? *metrics
        : wui_tk_metrics_default(metrics ? metrics->scale : 1.0f);

    if (!im->catalog_mode) {
        st = look_build_sheet(
            &im->committed_sheet, &im->committed_palette, &im->metrics,
            wui_tk_cstr(im->committed_overlay));
        if (st != WUI_TK_OK) {
            return st;
        }
        if (im->preview_index >= 0 && (uint32_t)im->preview_index < im->entry_count) {
            const look_catalog_entry *pe = &im->entries[(uint32_t)im->preview_index];
            st = look_build_sheet(
                &im->preview_sheet, &im->preview_palette, &im->metrics,
                wui_tk_cstr(pe->css_overlay));
            if (st != WUI_TK_OK) {
                return st;
            }
        }
    }
    look_notify(im);
    return WUI_TK_OK;
}

size_t wui_tk_look_theme_count(const wui_tk_look *look) {
    if (!look || !look->impl) {
        return 0u;
    }
    return look->impl->entry_count;
}

bool wui_tk_look_theme_at(
    const wui_tk_look *look,
    size_t index,
    wui_tk_look_theme *out_theme) {
    if (!look || !look->impl || !out_theme || index >= look->impl->entry_count) {
        return false;
    }
    const look_catalog_entry *e = &look->impl->entries[index];
    out_theme->name = wui_tk_cstr(e->name);
    out_theme->label = wui_tk_cstr(e->label);
    out_theme->polarity = e->polarity;
    out_theme->preset = e->preset;
    out_theme->css_path = wui_tk_cstr(e->css_path);
    return true;
}

static bool catalog_entry_prepare_sheet(
    struct wui_tk_look_impl *im,
    look_catalog_entry *e) {
    const wui_tk_app_identity *id = look_identity(im);
    const char *tag = (id && id->id[0]) ? id->id : "wui_tk";
    look_file_stamp css_st = get_file_stamp(e->css_path);
    look_file_stamp data_st = get_file_stamp(e->data_path);
    if (e->has_cached_sheet &&
        same_stamp(css_st, e->css_stamp) &&
        same_stamp(data_st, e->data_stamp)) {
        return true;
    }
    wui_tk_css_sheet next = {0};
    if (e->css_path) {
        (void)catalog_load_css_file(&next, tag, e->css_path);
    }
    if (e->css_overlay) {
        wui_tk_css_sheet ov = {0};
        if (wui_tk_css_parse_deferred(&ov, wui_tk_cstr(e->css_overlay), NULL, NULL) == WUI_TK_OK) {
            (void)wui_tk_css_sheet_append(&next, &ov);
        }
        wui_tk_css_sheet_destroy(&ov);
    }
    if (e->data_path && !same_stamp(data_st, e->data_stamp)) {
        theme_data_clear(&e->data);
        theme_data_load(e->data_path, &e->data, &e->label, &e->polarity, tag);
    }
    wui_tk_css_sheet_destroy(&e->cached_sheet);
    e->cached_sheet = next;
    e->has_cached_sheet = true;
    e->css_stamp = css_st;
    e->data_stamp = data_st;
    return true;
}

bool wui_tk_look_preview(wui_tk_look *look, size_t index) {
    if (!look || look_ensure_init(look) != WUI_TK_OK) {
        return false;
    }
    struct wui_tk_look_impl *im = look->impl;
    if (index >= im->entry_count) {
        return false;
    }
    if (im->preview_index == (int32_t)index) {
        return true;
    }
    look_catalog_entry *e = &im->entries[index];
    wui_tk_css_sheet next_sheet = {0};
    look_theme_data next_data = {0};
    if (im->catalog_mode && !e->has_custom_palette) {
        if (!catalog_entry_prepare_sheet(im, e) ||
            !clone_sheet(&next_sheet, &e->cached_sheet) ||
            !theme_data_copy(&next_data, &e->data)) {
            wui_tk_css_sheet_destroy(&next_sheet);
            theme_data_clear(&next_data);
            return false;
        }
    } else {
        if (look_build_sheet(&next_sheet, &e->palette, &im->metrics, wui_tk_cstr(e->css_overlay)) != WUI_TK_OK ||
            !theme_data_copy(&next_data, &e->data)) {
            wui_tk_css_sheet_destroy(&next_sheet);
            theme_data_clear(&next_data);
            return false;
        }
    }
    wui_tk_css_sheet_destroy(&im->preview_sheet);
    theme_data_clear(&im->preview_data);
    im->preview_sheet = next_sheet;
    im->preview_data = next_data;
    im->preview_palette = e->palette;
    im->preview_index = (int32_t)index;
    look_notify(im);
    return true;
}

int32_t wui_tk_look_previewed(const wui_tk_look *look) {
    if (!look || !look->impl) {
        return -1;
    }
    return look->impl->preview_index;
}

void wui_tk_look_commit(wui_tk_look *look) {
    if (!look || !look->impl || look->impl->preview_index < 0) {
        return;
    }
    struct wui_tk_look_impl *im = look->impl;
    uint32_t idx = (uint32_t)im->preview_index;
    if (idx < im->entry_count) {
        const look_catalog_entry *e = &im->entries[idx];
        wui_tk_css_sheet_destroy(&im->committed_sheet);
        im->committed_sheet = im->preview_sheet;
        memset(&im->preview_sheet, 0, sizeof(im->preview_sheet));
        theme_data_clear(&im->committed_data);
        im->committed_data = im->preview_data;
        memset(&im->preview_data, 0, sizeof(im->preview_data));
        im->committed_palette = im->preview_palette;
        free(im->committed_name);
        free(im->committed_overlay);
        im->committed_name = look_dup_cstr(e->name);
        im->committed_overlay = e->css_overlay ? look_dup_cstr(e->css_overlay) : NULL;
    }
    im->preview_index = -1;
}

void wui_tk_look_cancel(wui_tk_look *look) {
    if (!look || !look->impl || look->impl->preview_index < 0) {
        return;
    }
    struct wui_tk_look_impl *im = look->impl;
    wui_tk_css_sheet_destroy(&im->preview_sheet);
    theme_data_clear(&im->preview_data);
    im->preview_index = -1;
    look_notify(im);
}

wui_tk_status wui_tk_look_apply_name(wui_tk_look *look, wui_tk_str name) {
    wui_tk_status st = look_ensure_init(look);
    if (st != WUI_TK_OK) {
        return st;
    }
    struct wui_tk_look_impl *im = look->impl;
    wui_tk_str trimmed = wui_tk_str_trim(name);

    if (im->catalog_mode && wui_tk_str_is_empty(trimmed)) {
        wui_tk_css_sheet_destroy(&im->preview_sheet);
        wui_tk_css_sheet_destroy(&im->committed_sheet);
        theme_data_clear(&im->preview_data);
        theme_data_clear(&im->committed_data);
        im->preview_index = -1;
        free(im->committed_name);
        free(im->committed_overlay);
        im->committed_name = NULL;
        im->committed_overlay = NULL;
        look_notify(im);
        return WUI_TK_OK;
    }

    if (im->catalog_mode && is_css_path_ref(trimmed)) {
        char *path = look_dup_str(trimmed);
        if (!path) {
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        const wui_tk_app_identity *id = look_identity(im);
        const char *tag = (id && id->id[0]) ? id->id : "wui_tk";
        wui_tk_css_sheet next_sheet = {0};
        st = catalog_load_css_file(&next_sheet, tag, path);
        free(path);
        if (st != WUI_TK_OK) {
            wui_tk_css_sheet_destroy(&next_sheet);
            return st;
        }
        wui_tk_css_sheet_destroy(&im->preview_sheet);
        wui_tk_css_sheet_destroy(&im->committed_sheet);
        theme_data_clear(&im->preview_data);
        theme_data_clear(&im->committed_data);
        im->committed_sheet = next_sheet;
        im->preview_index = -1;
        free(im->committed_name);
        free(im->committed_overlay);
        im->committed_name = NULL;
        im->committed_overlay = NULL;
        look_notify(im);
        return WUI_TK_OK;
    }

    look_catalog_entry *e = catalog_find_entry(im, trimmed);
    if (e) {
        wui_tk_css_sheet next_sheet = {0};
        look_theme_data next_data = {0};
        if (im->catalog_mode && !e->has_custom_palette) {
            e->has_cached_sheet = false;
            if (!catalog_entry_prepare_sheet(im, e) ||
                !clone_sheet(&next_sheet, &e->cached_sheet) ||
                !theme_data_copy(&next_data, &e->data)) {
                wui_tk_css_sheet_destroy(&next_sheet);
                theme_data_clear(&next_data);
                return WUI_TK_ERR_OUT_OF_MEMORY;
            }
        } else {
            st = look_build_sheet(
                &next_sheet, &e->palette, &im->metrics, wui_tk_cstr(e->css_overlay));
            if (st != WUI_TK_OK || !theme_data_copy(&next_data, &e->data)) {
                wui_tk_css_sheet_destroy(&next_sheet);
                theme_data_clear(&next_data);
                return st != WUI_TK_OK ? st : WUI_TK_ERR_OUT_OF_MEMORY;
            }
        }
        wui_tk_css_sheet_destroy(&im->preview_sheet);
        wui_tk_css_sheet_destroy(&im->committed_sheet);
        theme_data_clear(&im->preview_data);
        theme_data_clear(&im->committed_data);
        im->committed_sheet = next_sheet;
        im->committed_data = next_data;
        im->committed_palette = e->palette;
        im->preview_index = -1;
        free(im->committed_name);
        free(im->committed_overlay);
        im->committed_name = look_dup_cstr(e->name);
        im->committed_overlay = e->css_overlay ? look_dup_cstr(e->css_overlay) : NULL;
        for (uint32_t i = 0u; i < im->entry_count; i++) {
            wui_tk_css_sheet_destroy(&im->entries[i].cached_sheet);
            im->entries[i].has_cached_sheet = false;
        }
        look_notify(im);
        return WUI_TK_OK;
    }

    wui_tk_theme_preset preset;
    if (wui_tk_theme_preset_parse(trimmed, &preset)) {
        return wui_tk_look_apply_preset(look, preset);
    }
    return WUI_TK_ERR_NOT_FOUND;
}

wui_tk_status wui_tk_look_apply_preset(wui_tk_look *look, wui_tk_theme_preset preset) {
    wui_tk_status st = look_ensure_init(look);
    if (st != WUI_TK_OK) {
        return st;
    }
    wui_tk_palette pal = wui_tk_palette_preset(preset);
    wui_tk_str pname = wui_tk_theme_preset_name(preset);
    struct wui_tk_look_impl *im = look->impl;
    wui_tk_css_sheet next_sheet = {0};
    st = look_build_sheet(&next_sheet, &pal, &im->metrics, wui_tk_str_from(NULL, 0u));
    if (st != WUI_TK_OK) {
        wui_tk_css_sheet_destroy(&next_sheet);
        return st;
    }
    wui_tk_css_sheet_destroy(&im->preview_sheet);
    wui_tk_css_sheet_destroy(&im->committed_sheet);
    theme_data_clear(&im->preview_data);
    theme_data_clear(&im->committed_data);
    im->committed_sheet = next_sheet;
    im->committed_palette = pal;
    im->preview_index = -1;
    free(im->committed_name);
    free(im->committed_overlay);
    im->committed_name = look_dup_str(pname);
    im->committed_overlay = NULL;
    look_notify(im);
    return WUI_TK_OK;
}

wui_tk_status wui_tk_look_apply_custom(
    wui_tk_look *look,
    const wui_tk_palette *palette,
    wui_tk_str css_overlay) {
    wui_tk_status st = look_ensure_init(look);
    if (st != WUI_TK_OK) {
        return st;
    }
    wui_tk_palette pal = palette ? *palette : wui_tk_palette_preset(WUI_TK_THEME_DARK);
    struct wui_tk_look_impl *im = look->impl;
    wui_tk_css_sheet next_sheet = {0};
    st = look_build_sheet(&next_sheet, &pal, &im->metrics, css_overlay);
    if (st != WUI_TK_OK) {
        wui_tk_css_sheet_destroy(&next_sheet);
        return st;
    }
    wui_tk_css_sheet_destroy(&im->preview_sheet);
    wui_tk_css_sheet_destroy(&im->committed_sheet);
    theme_data_clear(&im->preview_data);
    theme_data_clear(&im->committed_data);
    im->committed_sheet = next_sheet;
    im->committed_palette = pal;
    im->preview_index = -1;
    free(im->committed_name);
    free(im->committed_overlay);
    im->committed_name = NULL;
    im->committed_overlay = wui_tk_str_is_empty(css_overlay) ? NULL : look_dup_str(css_overlay);
    look_notify(im);
    return WUI_TK_OK;
}

const wui_tk_css_sheet *wui_tk_look_sheet(const wui_tk_look *look) {
    if (!look || !look->impl) {
        return NULL;
    }
    return look->impl->preview_index >= 0 ? &look->impl->preview_sheet : &look->impl->committed_sheet;
}

const wui_tk_palette *wui_tk_look_palette(const wui_tk_look *look) {
    if (!look || !look->impl) {
        return NULL;
    }
    return look->impl->preview_index >= 0 ? &look->impl->preview_palette : &look->impl->committed_palette;
}

uint64_t wui_tk_look_epoch(const wui_tk_look *look) {
    if (!look || !look->impl) {
        return 0u;
    }
    return look->impl->epoch;
}

wui_tk_str wui_tk_look_committed_name(const wui_tk_look *look) {
    if (!look || !look->impl || !look->impl->committed_name) {
        return wui_tk_str_from(NULL, 0u);
    }
    return wui_tk_cstr(look->impl->committed_name);
}

bool wui_tk_look_is_committed(const wui_tk_look *look, size_t index) {
    if (!look || !look->impl || !look->impl->committed_name ||
        index >= look->impl->entry_count) {
        return false;
    }
    const char *cname = look->impl->committed_name;
    const look_catalog_entry *e = &look->impl->entries[index];
    return cname[0] && e->name && strcmp(cname, e->name) == 0;
}

const char *wui_tk_look_theme_value(
    const wui_tk_look *look,
    const char *block,
    const char *key) {
    if (!look || !look->impl) {
        return NULL;
    }
    const look_theme_data *data = look->impl->preview_index >= 0
        ? &look->impl->preview_data
        : &look->impl->committed_data;
    return theme_data_value(data, block, key);
}

#ifdef WUI_TK_ENABLE_JSON
wui_tk_str wui_tk_look_export_json(const wui_tk_look *look, wui_tk_arena *scratch_arena) {
    if (!look || !look->impl || !scratch_arena) {
        return wui_tk_str_from(NULL, 0u);
    }
    const wui_tk_palette *pal = wui_tk_look_palette(look);
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    if (!doc) {
        return wui_tk_str_from(NULL, 0u);
    }
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);

    wui_tk_str cname = wui_tk_look_committed_name(look);
    yyjson_mut_obj_add_strn(doc, root, "committed", cname.data ? cname.data : "", cname.len);
    yyjson_mut_obj_add_int(doc, root, "preview_index", look->impl->preview_index);
    yyjson_mut_obj_add_uint(doc, root, "epoch", look->impl->epoch);

    if (pal) {
        yyjson_mut_val *pobj = yyjson_mut_obj(doc);
        yyjson_mut_obj_add_uint(doc, pobj, "background", wui_tk_color_to_argb32(pal->background));
        yyjson_mut_obj_add_uint(doc, pobj, "surface", wui_tk_color_to_argb32(pal->surface));
        yyjson_mut_obj_add_uint(doc, pobj, "text_primary", wui_tk_color_to_argb32(pal->text_primary));
        yyjson_mut_obj_add_uint(doc, pobj, "accent", wui_tk_color_to_argb32(pal->accent));
        yyjson_mut_obj_add_uint(doc, pobj, "action", wui_tk_color_to_argb32(pal->action));
        yyjson_mut_obj_add_val(doc, root, "palette", pobj);
    }

    size_t len = 0u;
    char *written = yyjson_mut_write(doc, YYJSON_WRITE_PRETTY, &len);
    yyjson_mut_doc_free(doc);
    if (!written) {
        return wui_tk_str_from(NULL, 0u);
    }
    wui_tk_str out = wui_tk_arena_dup_str(scratch_arena, wui_tk_str_from(written, len));
    free(written);
    return out;
}
#endif
