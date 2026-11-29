/* Runtime theme catalog, preview/commit manager, and palette-to-CSS bridge. */

#include "wui_tk/look.h"

#include "base/grow.h"

#ifdef WUI_TK_ENABLE_JSON
#  include <yyjson.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct look_catalog_entry {
    char *name;
    char *label;
    char *css_overlay;
    uint32_t polarity;
    uint32_t preset;
    wui_tk_palette palette;
    uint8_t has_custom_palette;
    uint8_t reserved[7];
} look_catalog_entry;

struct wui_tk_look_impl {
    look_catalog_entry *entries;
    uint32_t entry_count;
    uint32_t entry_cap;

    wui_tk_metrics metrics;
    wui_tk_palette committed_palette;
    wui_tk_palette preview_palette;
    wui_tk_css_sheet committed_sheet;
    wui_tk_css_sheet preview_sheet;
    char *committed_name;
    char *committed_overlay;

    int32_t preview_index;
    uint64_t epoch;

    wui_tk_look_changed_fn listener;
    void *listener_ud;
};

static char *look_dup_str(wui_tk_str s) {
    char *out = (char *)malloc(s.len + 1u);
    if (!out) {
        return NULL;
    }
    if (s.len > 0u && s.data) {
        memcpy(out, s.data, s.len);
    }
    out[s.len] = '\0';
    return out;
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
        e->label = look_dup_str(wui_tk_cstr(builtins[i].label));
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

void wui_tk_look_destroy(wui_tk_look *look) {
    if (!look || !look->impl) {
        return;
    }
    struct wui_tk_look_impl *im = look->impl;
    for (uint32_t i = 0u; i < im->entry_count; i++) {
        free(im->entries[i].name);
        free(im->entries[i].label);
        free(im->entries[i].css_overlay);
    }
    free(im->entries);
    free(im->committed_name);
    free(im->committed_overlay);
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
        free(e->name);
        free(e->label);
        free(e->css_overlay);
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

    st = look_build_sheet(
        &im->committed_sheet, &im->committed_palette, &im->metrics,
        wui_tk_cstr(im->committed_overlay));
    if (st != WUI_TK_OK) {
        return st;
    }
    if (im->preview_index >= 0 && (uint32_t)im->preview_index < im->entry_count) {
        const look_catalog_entry *pe = &im->entries[(uint32_t)im->preview_index];
        st = look_build_sheet(&im->preview_sheet, &im->preview_palette, &im->metrics, wui_tk_cstr(pe->css_overlay));
        if (st != WUI_TK_OK) {
            return st;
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
    out_theme->css_path = wui_tk_str_from(NULL, 0u);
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
    const look_catalog_entry *e = &im->entries[index];
    wui_tk_css_sheet next_sheet = {0};
    if (look_build_sheet(&next_sheet, &e->palette, &im->metrics, wui_tk_cstr(e->css_overlay)) != WUI_TK_OK) {
        wui_tk_css_sheet_destroy(&next_sheet);
        return false;
    }
    wui_tk_css_sheet_destroy(&im->preview_sheet);
    im->preview_sheet = next_sheet;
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
        im->committed_palette = im->preview_palette;
        free(im->committed_name);
        free(im->committed_overlay);
        im->committed_name = look_dup_str(wui_tk_cstr(e->name));
        im->committed_overlay = e->css_overlay ? look_dup_str(wui_tk_cstr(e->css_overlay)) : NULL;
    }
    im->preview_index = -1;
}

void wui_tk_look_cancel(wui_tk_look *look) {
    if (!look || !look->impl || look->impl->preview_index < 0) {
        return;
    }
    struct wui_tk_look_impl *im = look->impl;
    wui_tk_css_sheet_destroy(&im->preview_sheet);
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
    for (uint32_t i = 0u; i < im->entry_count; i++) {
        const look_catalog_entry *e = &im->entries[i];
        if (wui_tk_str_eq_ignore_case(trimmed, wui_tk_cstr(e->name)) ||
            wui_tk_str_eq_ignore_case(trimmed, wui_tk_cstr(e->label))) {
            wui_tk_css_sheet next_sheet = {0};
            st = look_build_sheet(&next_sheet, &e->palette, &im->metrics, wui_tk_cstr(e->css_overlay));
            if (st != WUI_TK_OK) {
                wui_tk_css_sheet_destroy(&next_sheet);
                return st;
            }
            wui_tk_css_sheet_destroy(&im->preview_sheet);
            wui_tk_css_sheet_destroy(&im->committed_sheet);
            im->committed_sheet = next_sheet;
            im->committed_palette = e->palette;
            im->preview_index = -1;
            free(im->committed_name);
            free(im->committed_overlay);
            im->committed_name = look_dup_str(wui_tk_cstr(e->name));
            im->committed_overlay = e->css_overlay ? look_dup_str(wui_tk_cstr(e->css_overlay)) : NULL;
            look_notify(im);
            return WUI_TK_OK;
        }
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
