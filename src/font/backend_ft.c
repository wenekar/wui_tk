/* FreeType, HarfBuzz, and dlopen-ed Fontconfig backend for wui_tk font module. */

#include "font/internal.h"
#include "font/internal/fc_dl.h"
#include "font/internal/ft_bitmap.h"
#ifdef WUI_TK_HAVE_FC_DLOPEN
#  include "font/internal/freetype.h"
#endif

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_COLOR_H
#include FT_GLYPH_H
#include FT_LCD_FILTER_H
#include FT_MODULE_H
#include FT_MULTIPLE_MASTERS_H
#include FT_OUTLINE_H
#include FT_SYNTHESIS_H
#include FT_TRUETYPE_TABLES_H

#include <hb.h>
#include <hb-ft.h>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  include "font/internal/cell_font.h"
#  include "font/internal/shared.h"
#elif defined(WUI_TK_HAVE_FC_DLOPEN)
#  include <pthread.h>
#endif

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct wui_tk_ft_state {
    FT_Library ft_lib;
    hb_buffer_t *hb_buf;
    uint32_t os_aa_mode;
    uint32_t os_hint_style;
    bool os_autohint;
    FT_LcdFilter os_lcd_filter;
    bool os_prefs_cached;
#ifdef WUI_TK_HAVE_FC_DLOPEN
    wui_tk_font_session *session;
    pthread_mutex_t fc_mu;
    FcConfig *fc_cfg;
    uint32_t fc_hold_count;
    uint32_t fc_batch_depth;
    bool fc_unavailable;
    bool fc_warmed;
#endif
#ifdef _WIN32
    /* DirectWrite family lookup state, created on first use under the font system mutex. */
    HMODULE dw_dll;
    void *dw_factory;
    void *dw_collection;
    bool dw_tried;
#endif
} wui_tk_ft_state;

#ifdef _WIN32
/* DirectWrite through a dynamically loaded dwrite.dll. The Windows SDK declares the
 * DirectWrite interfaces for C++ only, so this file declares the vtable prefixes that it
 * calls. Each method keeps the slot order of dwrite.h. */
typedef struct wui_tk_dw_unknown_vtbl {
    HRESULT (WINAPI *QueryInterface)(void *self, REFIID riid, void **out);
    ULONG (WINAPI *AddRef)(void *self);
    ULONG (WINAPI *Release)(void *self);
} wui_tk_dw_unknown_vtbl;

typedef struct wui_tk_dw_object {
    const wui_tk_dw_unknown_vtbl *lpVtbl;
} wui_tk_dw_object;

typedef struct wui_tk_dw_factory_vtbl {
    wui_tk_dw_unknown_vtbl unknown;
    HRESULT (WINAPI *GetSystemFontCollection)(void *self, void **collection,
                                                          BOOL check_for_updates);
} wui_tk_dw_factory_vtbl;

typedef struct wui_tk_dw_collection_vtbl {
    wui_tk_dw_unknown_vtbl unknown;
    UINT32 (WINAPI *GetFontFamilyCount)(void *self);
    HRESULT (WINAPI *GetFontFamily)(void *self, UINT32 index, void **family);
    HRESULT (WINAPI *FindFamilyName)(void *self, const WCHAR *name, UINT32 *index,
                                                BOOL *exists);
} wui_tk_dw_collection_vtbl;

typedef struct wui_tk_dw_family_vtbl {
    wui_tk_dw_unknown_vtbl unknown;
    HRESULT (WINAPI *GetFontCollection)(void *self, void **collection);
    UINT32 (WINAPI *GetFontCount)(void *self);
    HRESULT (WINAPI *GetFont)(void *self, UINT32 index, void **font);
    HRESULT (WINAPI *GetFamilyNames)(void *self, void **names);
    HRESULT (WINAPI *GetFirstMatchingFont)(void *self, int weight, int stretch,
                                                      int style, void **font);
} wui_tk_dw_family_vtbl;

typedef struct wui_tk_dw_strings_vtbl {
    wui_tk_dw_unknown_vtbl unknown;
    UINT32 (WINAPI *GetCount)(void *self);
    HRESULT (WINAPI *FindLocaleName)(void *self, const WCHAR *locale, UINT32 *index, BOOL *exists);
    HRESULT (WINAPI *GetLocaleNameLength)(void *self, UINT32 index, UINT32 *length);
    HRESULT (WINAPI *GetLocaleName)(void *self, UINT32 index, WCHAR *locale, UINT32 size);
    HRESULT (WINAPI *GetStringLength)(void *self, UINT32 index, UINT32 *length);
    HRESULT (WINAPI *GetString)(void *self, UINT32 index, WCHAR *text, UINT32 size);
} wui_tk_dw_strings_vtbl;

typedef struct wui_tk_dw_font_vtbl {
    wui_tk_dw_unknown_vtbl unknown;
    HRESULT (WINAPI *GetFontFamily)(void *self, void **family);
    int (WINAPI *GetWeight)(void *self);
    int (WINAPI *GetStretch)(void *self);
    int (WINAPI *GetStyle)(void *self);
    BOOL (WINAPI *IsSymbolFont)(void *self);
    HRESULT (WINAPI *GetFaceNames)(void *self, void **names);
    HRESULT (WINAPI *GetInformationalStrings)(void *self, int id, void **strings,
                                                         BOOL *exists);
    int (WINAPI *GetSimulations)(void *self);
    void (WINAPI *GetMetrics)(void *self, void *metrics);
    HRESULT (WINAPI *HasCharacter)(void *self, UINT32 cp, BOOL *exists);
    HRESULT (WINAPI *CreateFontFace)(void *self, void **face);
} wui_tk_dw_font_vtbl;

typedef struct wui_tk_dw_face_vtbl {
    wui_tk_dw_unknown_vtbl unknown;
    int (WINAPI *GetType)(void *self);
    HRESULT (WINAPI *GetFiles)(void *self, UINT32 *count, void **files);
    UINT32 (WINAPI *GetIndex)(void *self);
} wui_tk_dw_face_vtbl;

typedef struct wui_tk_dw_file_vtbl {
    wui_tk_dw_unknown_vtbl unknown;
    HRESULT (WINAPI *GetReferenceKey)(void *self, const void **key, UINT32 *key_size);
    HRESULT (WINAPI *GetLoader)(void *self, void **loader);
} wui_tk_dw_file_vtbl;

typedef struct wui_tk_dw_local_loader_vtbl {
    wui_tk_dw_unknown_vtbl unknown;
    HRESULT (WINAPI *CreateStreamFromKey)(void *self, const void *key, UINT32 key_size,
                                                     void **stream);
    HRESULT (WINAPI *GetFilePathLengthFromKey)(void *self, const void *key,
                                                          UINT32 key_size, UINT32 *length);
    HRESULT (WINAPI *GetFilePathFromKey)(void *self, const void *key, UINT32 key_size,
                                                    WCHAR *path, UINT32 path_size);
} wui_tk_dw_local_loader_vtbl;

#define WUI_TK_DW_VTBL(obj, type) ((const type *)(const void *)((wui_tk_dw_object *)(obj))->lpVtbl)

typedef HRESULT (WINAPI *wui_tk_dw_create_factory_fn)(int factory_type, REFIID iid, void **factory);

static const GUID k_wui_tk_iid_dwrite_factory = {
    0xb859ee5au, 0xd838u, 0x4b5bu, { 0xa2u, 0xe8u, 0x1au, 0xdcu, 0x7du, 0x93u, 0xdbu, 0x48u }
};
static const GUID k_wui_tk_iid_dwrite_local_loader = {
    0xb2d9f3ecu, 0xc9feu, 0x4a11u, { 0xa2u, 0xecu, 0xd8u, 0x62u, 0x08u, 0xf7u, 0xc0u, 0xa2u }
};

#define WUI_TK_DW_STRETCH_NORMAL 5
#define WUI_TK_DW_STYLE_NORMAL 0
#define WUI_TK_DW_STYLE_ITALIC 2

static void dw_release(void *obj) {
    if (obj) {
        WUI_TK_DW_VTBL(obj, wui_tk_dw_unknown_vtbl)->Release(obj);
    }
}

/* Loads dwrite.dll and the system font collection on first use. Called under sys->mutex. */
static void *dw_collection(wui_tk_ft_state *st) {
    if (!st) {
        return NULL;
    }
    if (st->dw_collection || st->dw_tried) {
        return st->dw_collection;
    }
    st->dw_tried = true;
    st->dw_dll = LoadLibraryExW(L"dwrite.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!st->dw_dll) {
        return NULL;
    }
    wui_tk_dw_create_factory_fn create = NULL;
    FARPROC proc = GetProcAddress(st->dw_dll, "DWriteCreateFactory");
    memcpy(&create, &proc, sizeof(create));
    void *factory = NULL;
    /* DWRITE_FACTORY_TYPE_ISOLATED keeps the factory state private to this font system. */
    if (!create || FAILED(create(1, &k_wui_tk_iid_dwrite_factory, &factory)) || !factory) {
        FreeLibrary(st->dw_dll);
        st->dw_dll = NULL;
        return NULL;
    }
    void *collection = NULL;
    if (FAILED(WUI_TK_DW_VTBL(factory, wui_tk_dw_factory_vtbl)->GetSystemFontCollection(
            factory, &collection, FALSE)) || !collection) {
        dw_release(factory);
        FreeLibrary(st->dw_dll);
        st->dw_dll = NULL;
        return NULL;
    }
    st->dw_factory = factory;
    st->dw_collection = collection;
    return collection;
}

static void dw_shutdown(wui_tk_ft_state *st) {
    dw_release(st->dw_collection);
    dw_release(st->dw_factory);
    st->dw_collection = NULL;
    st->dw_factory = NULL;
    if (st->dw_dll) {
        FreeLibrary(st->dw_dll);
        st->dw_dll = NULL;
    }
}

/* Writes the local file path (UTF-8) and collection index of font. Returns false for a font
 * that a non-local loader serves, such as a cloud or in-memory font. */
static bool dw_font_file_path(void *font, char *out_path, size_t out_path_cap,
                              uint32_t *out_face_index) {
    void *face = NULL;
    if (FAILED(WUI_TK_DW_VTBL(font, wui_tk_dw_font_vtbl)->CreateFontFace(font, &face)) || !face) {
        return false;
    }
    bool ok = false;
    void *file = NULL;
    void *loader = NULL;
    void *local = NULL;
    UINT32 file_count = 0u;
    const wui_tk_dw_face_vtbl *fv = WUI_TK_DW_VTBL(face, wui_tk_dw_face_vtbl);
    if (SUCCEEDED(fv->GetFiles(face, &file_count, NULL)) && file_count >= 1u) {
        file_count = 1u;
        if (SUCCEEDED(fv->GetFiles(face, &file_count, &file)) && file) {
            const void *key = NULL;
            UINT32 key_size = 0u;
            const wui_tk_dw_file_vtbl *fiv = WUI_TK_DW_VTBL(file, wui_tk_dw_file_vtbl);
            if (SUCCEEDED(fiv->GetReferenceKey(file, &key, &key_size)) &&
                SUCCEEDED(fiv->GetLoader(file, &loader)) && loader &&
                SUCCEEDED(WUI_TK_DW_VTBL(loader, wui_tk_dw_unknown_vtbl)->QueryInterface(
                    loader, &k_wui_tk_iid_dwrite_local_loader, &local)) && local) {
                const wui_tk_dw_local_loader_vtbl *lv =
                    WUI_TK_DW_VTBL(local, wui_tk_dw_local_loader_vtbl);
                WCHAR wpath[1024];
                UINT32 wlen = 0u;
                if (SUCCEEDED(lv->GetFilePathLengthFromKey(local, key, key_size, &wlen)) &&
                    wlen > 0u && wlen < 1024u &&
                    SUCCEEDED(lv->GetFilePathFromKey(local, key, key_size, wpath, wlen + 1u))) {
                    int n = WideCharToMultiByte(CP_UTF8, 0, wpath, -1, out_path,
                                                (int)(out_path_cap > INT_MAX ? INT_MAX : out_path_cap),
                                                NULL, NULL);
                    if (n > 1) {
                        *out_face_index = (uint32_t)fv->GetIndex(face);
                        ok = true;
                    }
                }
            }
        }
    }
    dw_release(local);
    dw_release(loader);
    dw_release(file);
    dw_release(face);
    return ok;
}

static bool dw_family_name(void *family, const WCHAR *locale, WCHAR *name, UINT32 capacity) {
    void *strings = NULL;
    const wui_tk_dw_family_vtbl *fv = WUI_TK_DW_VTBL(family, wui_tk_dw_family_vtbl);
    if (FAILED(fv->GetFamilyNames(family, &strings)) || !strings) {
        return false;
    }
    const wui_tk_dw_strings_vtbl *sv = WUI_TK_DW_VTBL(strings, wui_tk_dw_strings_vtbl);
    BOOL found = FALSE;
    UINT32 index = 0;
    if (!locale[0] || FAILED(sv->FindLocaleName(strings, locale, &index, &found)) || !found) {
        if (FAILED(sv->FindLocaleName(strings, L"en-us", &index, &found)) || !found) {
            index = 0;
        }
    }
    bool ok = SUCCEEDED(sv->GetString(strings, index, name, capacity));
    dw_release(strings);
    return ok;
}

wui_tk_status wui_tk_font_list_families(wui_tk_font_session *session,
                                      wui_tk_font_family_list *list) {
    wui_tk_font_system *sys = wui_tk_font_shared_system(session);
    if (!sys) return WUI_TK_ERR_OUT_OF_MEMORY;
    /* Retain the same collection used by face lookup without blocking
     * other glyph requests while DirectWrite reads localized names. */
    wui_tk_font_mutex_lock(&sys->mutex);
    void *collection = dw_collection((wui_tk_ft_state *)sys->backend_state);
    if (collection) WUI_TK_DW_VTBL(collection, wui_tk_dw_unknown_vtbl)->AddRef(collection);
    wui_tk_font_mutex_unlock(&sys->mutex);
    if (!collection) return WUI_TK_OK;

    const wui_tk_dw_collection_vtbl *cv = WUI_TK_DW_VTBL(collection, wui_tk_dw_collection_vtbl);
    UINT32 total = cv->GetFontFamilyCount(collection);
    char **names = calloc(total, sizeof(*names));
    list->names = (const char *const *)names;
    bool ok = !total || names;
    WCHAR locale[LOCALE_NAME_MAX_LENGTH] = {0};
    GetUserDefaultLocaleName(locale, LOCALE_NAME_MAX_LENGTH);
    for (UINT32 i = 0; ok && i < total; ++i) {
        void *family = NULL;
        if (FAILED(cv->GetFontFamily(collection, i, &family)) || !family) continue;
        WCHAR name[WUI_TK_FONT_FAMILY_NAME_MAX];
        bool read = dw_family_name(family, locale, name, WUI_TK_FONT_FAMILY_NAME_MAX);
        dw_release(family);
        if (!read) continue;

        char utf8[3 * WUI_TK_FONT_FAMILY_NAME_MAX];
        if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name, -1, utf8, sizeof(utf8),
                                NULL, NULL) <= 1) continue;
        names[list->count] = _strdup(utf8);
        if (names[list->count]) ++list->count;
        else ok = false;
    }
    dw_release(collection);
    return ok ? WUI_TK_OK : WUI_TK_ERR_OUT_OF_MEMORY;
}

/* Finds family_w in the system collection and writes the file of its face nearest to the CSS
 * weight and slant. When cp is nonzero, the face must also map cp. */
static bool dw_find_family_face(void *collection, const WCHAR *family_w, uint32_t weight,
                                bool italic, uint32_t cp, char *out_path, size_t out_path_cap,
                                uint32_t *out_face_index) {
    const wui_tk_dw_collection_vtbl *cv = WUI_TK_DW_VTBL(collection, wui_tk_dw_collection_vtbl);
    UINT32 index = 0u;
    BOOL exists = FALSE;
    if (FAILED(cv->FindFamilyName(collection, family_w, &index, &exists)) || !exists) {
        return false;
    }
    void *family = NULL;
    if (FAILED(cv->GetFontFamily(collection, index, &family)) || !family) {
        return false;
    }
    bool ok = false;
    void *font = NULL;
    int dw_weight = weight == 0u ? 400 : (weight > 999u ? 999 : (int)weight);
    if (SUCCEEDED(WUI_TK_DW_VTBL(family, wui_tk_dw_family_vtbl)->GetFirstMatchingFont(
            family, dw_weight, WUI_TK_DW_STRETCH_NORMAL,
            italic ? WUI_TK_DW_STYLE_ITALIC : WUI_TK_DW_STYLE_NORMAL, &font)) && font) {
        BOOL has = TRUE;
        if (cp != 0u &&
            FAILED(WUI_TK_DW_VTBL(font, wui_tk_dw_font_vtbl)->HasCharacter(font, cp, &has))) {
            has = FALSE;
        }
        if (has) {
            ok = dw_font_file_path(font, out_path, out_path_cap, out_face_index);
        }
    }
    dw_release(font);
    dw_release(family);
    return ok;
}

/* Families that cover the scripts of the world on a stock Windows, in order of preference. */
static const WCHAR *const k_fallback_families[] = {
    L"Segoe UI", L"Segoe UI Symbol", L"Segoe UI Emoji", L"Segoe UI Historic",
    L"Microsoft YaHei", L"Microsoft JhengHei", L"Yu Gothic", L"Malgun Gothic",
    L"Nirmala UI", L"Leelawadee UI", L"Ebrima", L"Gadugi", L"Myanmar Text",
    L"Javanese Text", L"Mongolian Baiti", L"Microsoft Himalaya", L"Microsoft Yi Baiti",
    L"Microsoft Tai Le", L"Microsoft New Tai Lue", L"Sylfaen", L"Cambria Math",
    L"Arial Unicode MS", L"SimSun-ExtB"
};

size_t wui_tk_font_dw_fallback_count(void) {
    return sizeof(k_fallback_families) / sizeof(k_fallback_families[0]);
}

bool wui_tk_font_dw_fallback_face(wui_tk_font_system *sys, size_t i, char *out_path,
                                  size_t out_path_cap, uint32_t *out_face_index,
                                  bool *out_is_emoji) {
    void *collection = dw_collection((wui_tk_ft_state *)sys->backend_state);
    if (!collection || i >= wui_tk_font_dw_fallback_count()) {
        return false;
    }
    *out_is_emoji = wcscmp(k_fallback_families[i], L"Segoe UI Emoji") == 0;
    return dw_find_family_face(collection, k_fallback_families[i], 400u, false, 0u, out_path,
                               out_path_cap, out_face_index);
}

static const WCHAR *dw_generic_family(wui_tk_font_generic generic) {
    switch (generic) {
    case WUI_TK_FONT_GENERIC_SERIF:
        return L"Times New Roman";
    case WUI_TK_FONT_GENERIC_SANS_SERIF:
        return L"Arial";
    case WUI_TK_FONT_GENERIC_SYSTEM_UI:
        return L"Segoe UI";
    case WUI_TK_FONT_GENERIC_MONOSPACE:
        return L"Consolas";
    case WUI_TK_FONT_GENERIC_CURSIVE:
        return L"Comic Sans MS";
    case WUI_TK_FONT_GENERIC_FANTASY:
        return L"Impact";
    case WUI_TK_FONT_GENERIC_EMOJI:
        return L"Segoe UI Emoji";
    case WUI_TK_FONT_GENERIC_MATH:
        return L"Cambria Math";
    case WUI_TK_FONT_GENERIC_NONE:
    default:
        return NULL;
    }
}
#endif

#ifdef WUI_TK_HAVE_FC_DLOPEN
static void ft_fc_release_cfg(wui_tk_font_session *session, FcConfig *cfg) {
    if (!cfg) {
        return;
    }
    if (session) {
        wui_tk_ft_fc_release_for_session(session, cfg);
    } else {
        wui_tk_fc_release_config(cfg);
    }
}

static FcConfig *ft_fc_ensure_locked(wui_tk_ft_state *st) {
    if (!st->fc_cfg && !st->fc_unavailable) {
        st->fc_cfg = st->session
            ? wui_tk_ft_fc_acquire_for_session(st->session)
            : wui_tk_fc_acquire_config();
        if (!st->fc_cfg) {
            st->fc_unavailable = true;
        }
    }
    return st->fc_cfg;
}

static FcConfig *ft_fc_take_idle_locked(wui_tk_ft_state *st, wui_tk_font_session **out_session) {
    if (st->fc_hold_count > 0u || st->fc_batch_depth > 0u || st->fc_warmed || !st->fc_cfg) {
        return NULL;
    }
    FcConfig *cfg = st->fc_cfg;
    st->fc_cfg = NULL;
    *out_session = st->session;
    return cfg;
}

/* Acquires a transient Fontconfig configuration handle unless warmup_system_fonts()
 * pinned one; pair every non-NULL return with ft_fc_unhold(). */
static FcConfig *ft_fc_hold(wui_tk_ft_state *st) {
    if (!st) {
        return NULL;
    }
    pthread_mutex_lock(&st->fc_mu);
    FcConfig *cfg = ft_fc_ensure_locked(st);
    if (cfg) {
        st->fc_hold_count++;
    }
    pthread_mutex_unlock(&st->fc_mu);
    return cfg;
}

static void ft_fc_unhold(wui_tk_ft_state *st) {
    if (!st) {
        return;
    }
    wui_tk_font_session *session = NULL;
    pthread_mutex_lock(&st->fc_mu);
    if (st->fc_hold_count > 0u) {
        st->fc_hold_count--;
    }
    FcConfig *release_cfg = ft_fc_take_idle_locked(st, &session);
    pthread_mutex_unlock(&st->fc_mu);
    ft_fc_release_cfg(session, release_cfg);
}
#endif

typedef struct wui_tk_ft_face {
    FT_Face ft_face;
    hb_blob_t *hb_blob;
    hb_face_t *hb_face;
    hb_font_t *hb_font;
    int32_t ref_size_px;
    int32_t applied_ppem_26;
    bool is_scalable;
    bool ascii_gid_ready;
    uint32_t ascii_gid[128];
} wui_tk_ft_face;

static uint16_t read_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static int16_t read_s16(const uint8_t *p) {
    return (int16_t)read_be16(p);
}

static bool ft_load_sfnt_table(FT_Face face, uint32_t tag, uint8_t *buf, size_t buf_cap, size_t *out_len) {
    FT_ULong len = 0u;
    if (FT_Load_Sfnt_Table(face, (FT_ULong)tag, 0, NULL, &len) != 0 || len == 0u) {
        if (out_len) {
            *out_len = 0u;
        }
        return false;
    }
    size_t copy_len = (size_t)len < buf_cap ? (size_t)len : buf_cap;
    FT_ULong ft_len = (FT_ULong)copy_len;
    if (FT_Load_Sfnt_Table(face, (FT_ULong)tag, 0, buf, &ft_len) != 0) {
        if (out_len) {
            *out_len = 0u;
        }
        return false;
    }
    if (out_len) {
        *out_len = copy_len;
    }
    return true;
}

/* The OS/2 table describes the default instance of a variable font. Takes the weight and slant
 * of the named instance from its design coordinates instead. */
static void ft_read_instance_style(FT_Library lib, FT_Face ft_face, uint32_t instance,
                                   wui_tk_font_source *meta) {
    FT_MM_Var *mm = NULL;
    if (instance == 0u || FT_Get_MM_Var(ft_face, &mm) != 0) {
        return;
    }
    if (instance <= mm->num_namedstyles) {
        const FT_Fixed *coords = mm->namedstyle[instance - 1u].coords;
        for (FT_UInt i = 0u; i < mm->num_axis; i++) {
            long value = coords[i] / 65536;
            if (mm->axis[i].tag == FT_MAKE_TAG('w', 'g', 'h', 't') && value >= 1 && value <= 1000) {
                meta->weight = (uint32_t)value;
            } else if (mm->axis[i].tag == FT_MAKE_TAG('i', 't', 'a', 'l') ||
                       mm->axis[i].tag == FT_MAKE_TAG('s', 'l', 'n', 't')) {
                meta->is_italic |= coords[i] != 0;
            }
        }
    }
    FT_Done_MM_Var(lib, mm);
}

static void ft_read_table_metrics(FT_Face ft_face, wui_tk_font_source *meta) {
    uint8_t head_buf[64];
    size_t head_len = 0u;
    ft_load_sfnt_table(ft_face, FT_MAKE_TAG('h', 'e', 'a', 'd'), head_buf, sizeof(head_buf), &head_len);

    int32_t upem = head_len >= 20u ? (int32_t)read_be16(head_buf + 18u) : (int32_t)ft_face->units_per_EM;
    if (upem < 16 || upem > 16384) {
        upem = 1000;
    }
    uint16_t mac_style = head_len >= 46u ? read_be16(head_buf + 44u) : 0u;

    uint8_t hhea_buf[16];
    size_t hhea_len = 0u;
    ft_load_sfnt_table(ft_face, FT_MAKE_TAG('h', 'h', 'e', 'a'), hhea_buf, sizeof(hhea_buf), &hhea_len);
    bool has_hhea = hhea_len >= 8u;
    int32_t hhea_asc = has_hhea ? (int32_t)read_s16(hhea_buf + 4u) : 0;
    int32_t hhea_desc = has_hhea ? (int32_t)read_s16(hhea_buf + 6u) : 0;

    uint8_t os2_buf[96];
    size_t os2_len = 0u;
    ft_load_sfnt_table(ft_face, FT_MAKE_TAG('O', 'S', '/', '2'), os2_buf, sizeof(os2_buf), &os2_len);
    bool has_os2 = os2_len >= 64u;
    uint16_t fs_selection = has_os2 ? read_be16(os2_buf + 62u) : 0u;
    bool has_typo = os2_len >= 72u;
    int32_t typo_asc = has_typo ? (int32_t)read_s16(os2_buf + 68u) : 0;
    int32_t typo_desc = has_typo ? (int32_t)read_s16(os2_buf + 70u) : 0;

    meta->units_per_em = upem;
    if (has_hhea && (hhea_asc - hhea_desc) > 0) {
        meta->hhea_ascender = hhea_asc;
        meta->hhea_descender = hhea_desc;
    } else if (has_typo && (typo_asc - typo_desc) > 0) {
        meta->hhea_ascender = typo_asc;
        meta->hhea_descender = typo_desc;
    } else if (ft_face->ascender - ft_face->descender > 0) {
        meta->hhea_ascender = (int32_t)ft_face->ascender;
        meta->hhea_descender = (int32_t)ft_face->descender;
    } else {
        meta->hhea_ascender = (upem * 4) / 5;
        meta->hhea_descender = meta->hhea_ascender - upem;
    }

    bool bold = has_os2 ? ((fs_selection & (1u << 5)) != 0u) : ((mac_style & 1u) != 0u);
    meta->is_italic = has_os2 ? ((fs_selection & 1u) != 0u) : ((mac_style & 2u) != 0u);
    meta->weight = bold ? 700u : 400u;
    if (os2_len >= 6u) {
        uint16_t weight_class = read_be16(os2_buf + 4u);
        if (weight_class >= 1u && weight_class <= 1000u) {
            meta->weight = weight_class;
        }
    }

    float cap_units = 0.0f;
    FT_UInt cap_gid = FT_Get_Char_Index(ft_face, (FT_ULong)'H');
    if (cap_gid != 0u && FT_IS_SCALABLE(ft_face)) {
        if (FT_Load_Glyph(ft_face, cap_gid, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP) == 0 &&
            ft_face->glyph->format == FT_GLYPH_FORMAT_OUTLINE &&
            ft_face->glyph->outline.n_points > 0) {
            FT_Pos top_y = 0;
            const FT_Outline *ol = &ft_face->glyph->outline;
            for (int i = 0; i < ol->n_points; i++) {
                if (ol->points[i].y > top_y) {
                    top_y = ol->points[i].y;
                }
            }
            if (top_y > 0) {
                cap_units = ((float)top_y / 64.0f) * (float)upem / (float)WUI_TK_FONT_REF_SIZE_PX;
            }
        }
    }
    if (!(cap_units > 0.0f) && os2_len >= 90u) {
        int16_t s_cap = read_s16(os2_buf + 88u);
        if (s_cap > 0) {
            cap_units = (float)s_cap;
        }
    }
    if (!(cap_units > 0.0f)) {
        cap_units = (float)meta->hhea_ascender * 0.72f;
    }
    meta->cap_height_units = cap_units;
}

static bool ft_be_init(wui_tk_font_system *sys) {
    wui_tk_ft_state *st = (wui_tk_ft_state *)calloc(1u, sizeof(*st));
    if (!st) {
        return false;
    }
    if (FT_Init_FreeType(&st->ft_lib) != 0) {
        free(st);
        return false;
    }
    FT_Bool no_darken = 1;
    FT_Property_Set(st->ft_lib, "cff", "no-stem-darkening", &no_darken);
    FT_Property_Set(st->ft_lib, "type1", "no-stem-darkening", &no_darken);
    FT_Property_Set(st->ft_lib, "t1cid", "no-stem-darkening", &no_darken);
    FT_Property_Set(st->ft_lib, "autofit", "no-stem-darkening", &no_darken);
    st->os_aa_mode = WUI_TK_FONT_AA_GRAYSCALE;
    st->os_hint_style = WUI_TK_FONT_HINT_SLIGHT;
    st->os_lcd_filter = FT_LCD_FILTER_DEFAULT;
    FT_Library_SetLcdFilter(st->ft_lib, st->os_lcd_filter);

    st->hb_buf = hb_buffer_create();
    if (!st->hb_buf) {
        FT_Done_FreeType(st->ft_lib);
        free(st);
        return false;
    }
#ifdef WUI_TK_HAVE_FC_DLOPEN
    st->session = sys->session;
    pthread_mutex_init(&st->fc_mu, NULL);
#endif
    sys->backend_state = st;
    return true;
}

static void ft_be_destroy(wui_tk_font_system *sys) {
    wui_tk_ft_state *st = (wui_tk_ft_state *)sys->backend_state;
    if (!st) {
        return;
    }
    if (st->hb_buf) {
        hb_buffer_destroy(st->hb_buf);
    }
#ifdef WUI_TK_HAVE_FC_DLOPEN
    pthread_mutex_lock(&st->fc_mu);
    FcConfig *release_cfg = st->fc_cfg;
    wui_tk_font_session *session = st->session;
    st->fc_cfg = NULL;
    st->fc_hold_count = 0u;
    st->fc_batch_depth = 0u;
    st->fc_warmed = false;
    pthread_mutex_unlock(&st->fc_mu);
    ft_fc_release_cfg(session, release_cfg);
    pthread_mutex_destroy(&st->fc_mu);
#endif
#ifdef _WIN32
    dw_shutdown(st);
#endif
    if (st->ft_lib) {
        FT_Done_FreeType(st->ft_lib);
    }
    free(st);
    sys->backend_state = NULL;
}

static void *ft_be_open_memory_face(wui_tk_font_system *sys, const uint8_t *bytes, size_t len,
                                    const char *path, uint32_t face_index,
                                    wui_tk_font_source *out_meta) {
    (void)path;
    wui_tk_ft_state *st = (wui_tk_ft_state *)sys->backend_state;
    if (!st || !st->ft_lib || !bytes || len == 0u || len > (size_t)LONG_MAX || len > (size_t)UINT_MAX) {
        return NULL;
    }

    FT_Face ft_face = NULL;
    if (FT_New_Memory_Face(st->ft_lib, (const FT_Byte *)bytes, (FT_Long)len, (FT_Long)face_index, &ft_face) != 0) {
        return NULL;
    }

    bool scalable = FT_IS_SCALABLE(ft_face) != 0;
    if (scalable) {
        if (FT_Set_Pixel_Sizes(ft_face, 0u, (FT_UInt)WUI_TK_FONT_REF_SIZE_PX) != 0) {
            FT_Done_Face(ft_face);
            return NULL;
        }
    } else if (ft_face->num_fixed_sizes <= 0 || FT_Select_Size(ft_face, 0) != 0) {
        FT_Done_Face(ft_face);
        return NULL;
    }

    /* Fontconfig and FreeType encode a variable font's named instance in bits 16-30 of the
     * face index; HarfBuzz takes the collection index alone and the instance separately, so
     * shaping advances match the instance that FreeType rasterizes. */
    hb_blob_t *blob = hb_blob_create((const char *)bytes, (unsigned int)len, HB_MEMORY_MODE_READONLY, NULL, NULL);
    hb_face_t *hb_face = blob ? hb_face_create(blob, (unsigned int)(face_index & 0xFFFFu)) : NULL;
    hb_font_t *hb_font = hb_face ? hb_font_create(hb_face) : NULL;
    if (hb_font && (face_index >> 16) != 0u) {
        hb_font_set_var_named_instance(hb_font, (unsigned int)((face_index >> 16) - 1u));
    }
    if (!blob || !hb_face || !hb_font) {
        if (hb_font) hb_font_destroy(hb_font);
        if (hb_face) hb_face_destroy(hb_face);
        if (blob) hb_blob_destroy(blob);
        FT_Done_Face(ft_face);
        return NULL;
    }

    hb_font_set_scale(hb_font, WUI_TK_FONT_REF_SIZE_PX * 64, WUI_TK_FONT_REF_SIZE_PX * 64);

    if (out_meta) {
        ft_read_table_metrics(ft_face, out_meta);
        ft_read_instance_style(st->ft_lib, ft_face, face_index >> 16, out_meta);
        out_meta->has_color = FT_HAS_COLOR(ft_face) != 0;
        out_meta->is_sfnt = FT_IS_SFNT(ft_face) != 0;
        if (ft_face->family_name) {
            out_meta->family_hash = wui_tk_font_family_hash(
                ft_face->family_name, strlen(ft_face->family_name));
        }
    }

    wui_tk_ft_face *bf = (wui_tk_ft_face *)calloc(1u, sizeof(*bf));
    if (!bf) {
        hb_font_destroy(hb_font);
        hb_face_destroy(hb_face);
        hb_blob_destroy(blob);
        FT_Done_Face(ft_face);
        return NULL;
    }
    bf->ft_face = ft_face;
    bf->hb_blob = blob;
    bf->hb_face = hb_face;
    bf->hb_font = hb_font;
    bf->ref_size_px = WUI_TK_FONT_REF_SIZE_PX;
    bf->applied_ppem_26 = 0;
    bf->is_scalable = scalable;
    return bf;
}

static void ft_be_close_face(wui_tk_font_system *sys, void *be_face) {
    (void)sys;
    wui_tk_ft_face *bf = (wui_tk_ft_face *)be_face;
    if (!bf) {
        return;
    }
    if (bf->hb_font) hb_font_destroy(bf->hb_font);
    if (bf->hb_face) hb_face_destroy(bf->hb_face);
    if (bf->hb_blob) hb_blob_destroy(bf->hb_blob);
    if (bf->ft_face) FT_Done_Face(bf->ft_face);
    free(bf);
}

static uint32_t ft_be_nominal_glyph(void *be_face, uint32_t cp) {
    wui_tk_ft_face *bf = (wui_tk_ft_face *)be_face;
    if (!bf || !bf->ft_face) {
        return 0u;
    }
    if (cp < 128u) {
        if (!bf->ascii_gid_ready) {
            for (uint32_t i = 0u; i < 128u; i++) {
                bf->ascii_gid[i] = (uint32_t)FT_Get_Char_Index(bf->ft_face, (FT_ULong)i);
            }
            bf->ascii_gid_ready = true;
        }
        return bf->ascii_gid[cp];
    }
    return (uint32_t)FT_Get_Char_Index(bf->ft_face, (FT_ULong)cp);
}

static bool ft_be_shape_run(wui_tk_font_system *sys, void *be_face, const uint32_t *cps,
                            uint32_t count, uint32_t style_flags, bool grid_mode,
                            wui_tk_be_shaped_glyph *out_glyphs, uint32_t out_cap,
                            uint32_t *out_count) {
    wui_tk_ft_state *st = (wui_tk_ft_state *)sys->backend_state;
    wui_tk_ft_face *bf = (wui_tk_ft_face *)be_face;
    if (out_count) {
        *out_count = 0u;
    }
    if (!st || !st->hb_buf || !bf || !bf->hb_font || !cps || count == 0u) {
        return false;
    }

    hb_buffer_clear_contents(st->hb_buf);
    hb_buffer_set_cluster_level(st->hb_buf, HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS);
    hb_buffer_add_utf32(st->hb_buf, cps, (int)count, 0u, (int)count);
    hb_buffer_guess_segment_properties(st->hb_buf);
    if (hb_buffer_get_direction(st->hb_buf) == HB_DIRECTION_INVALID) {
        hb_buffer_set_direction(st->hb_buf, HB_DIRECTION_LTR);
    }
    hb_buffer_set_flags(st->hb_buf, HB_BUFFER_FLAG_REMOVE_DEFAULT_IGNORABLES);

    /* Suppress OpenType ligatures inside long runs of '=' in terminal/code grid mode. */
    hb_feature_t stack_feats[40];
    hb_feature_t *feats = stack_feats;
    unsigned int feat_count = 0u;
    (void)style_flags;
    if (grid_mode) {
        static const hb_tag_t tags[5] = {
            HB_TAG('c', 'a', 'l', 't'),
            HB_TAG('l', 'i', 'g', 'a'),
            HB_TAG('c', 'l', 'i', 'g'),
            HB_TAG('d', 'l', 'i', 'g'),
            HB_TAG('c', 'c', 'm', 'p')
        };
        for (uint32_t i = 0u; i < count && feat_count + 5u <= 40u;) {
            if (cps[i] != (uint32_t)'=') {
                i++;
                continue;
            }
            uint32_t start = i;
            while (i < count && cps[i] == (uint32_t)'=') {
                i++;
            }
            if (i - start >= 4u) {
                for (unsigned int k = 0u; k < 5u; k++) {
                    feats[feat_count].tag = tags[k];
                    feats[feat_count].value = 0u;
                    feats[feat_count].start = start;
                    feats[feat_count].end = i;
                    feat_count++;
                }
            }
        }
    }

    hb_shape(bf->hb_font, st->hb_buf, feat_count > 0u ? feats : NULL, feat_count);

    unsigned int glyph_count = 0u;
    const hb_glyph_info_t *infos = hb_buffer_get_glyph_infos(st->hb_buf, &glyph_count);
    const hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(st->hb_buf, &glyph_count);
    if (out_count) {
        *out_count = (uint32_t)glyph_count;
    }

    uint32_t to_copy = (uint32_t)glyph_count;
    if (to_copy > out_cap) {
        to_copy = out_cap;
    }
    for (uint32_t i = 0u; i < to_copy; i++) {
        out_glyphs[i].glyph_index = infos[i].codepoint;
        out_glyphs[i].cluster = infos[i].cluster;
        out_glyphs[i].x_advance_26 = (int32_t)pos[i].x_advance;
        out_glyphs[i].x_offset_26 = (int32_t)pos[i].x_offset;
        out_glyphs[i].y_offset_26 = (int32_t)pos[i].y_offset;
    }
    return true;
}

static void ft_ensure_os_prefs(wui_tk_ft_state *st) {
    if (!st || st->os_prefs_cached) {
        return;
    }
    uint32_t mode = WUI_TK_FONT_AA_GRAYSCALE;
    uint32_t hint_style = WUI_TK_FONT_HINT_SLIGHT;
    bool autohint = false;
    FT_LcdFilter lcd_filter = FT_LCD_FILTER_DEFAULT;
#if defined(_WIN32)
    BOOL smoothing = FALSE;
    UINT smoothing_type = 0u;
    UINT orient = 1u;
    if (SystemParametersInfoW(SPI_GETFONTSMOOTHING, 0u, &smoothing, 0u) && smoothing) {
        if (SystemParametersInfoW(SPI_GETFONTSMOOTHINGTYPE, 0u, &smoothing_type, 0u) &&
            smoothing_type == 0x0002u) {
            if (SystemParametersInfoW(0x2012u, 0u, &orient, 0u) && orient == 0u) {
                mode = WUI_TK_FONT_AA_BGR;
            } else {
                mode = WUI_TK_FONT_AA_RGB;
            }
        } else {
            mode = WUI_TK_FONT_AA_GRAYSCALE;
        }
    } else {
        mode = WUI_TK_FONT_AA_GRAYSCALE;
    }
#elif defined(__APPLE__)
    mode = WUI_TK_FONT_AA_GRAYSCALE;
    hint_style = WUI_TK_FONT_HINT_NONE;
#elif defined(WUI_TK_HAVE_FC_DLOPEN)
    FcConfig *cfg = ft_fc_hold(st);
    const wui_tk_fc_api *fc = cfg ? wui_tk_fc_get() : NULL;
    if (cfg && fc) {
        wui_tk_fc_query_lock();
        FcPattern *pat = fc->FcPatternCreate();
        if (pat) {
            fc->FcConfigSubstitute(cfg, pat, WUI_TK_FC_MATCH_PATTERN);
            fc->FcDefaultSubstitute(pat);
            int res = WUI_TK_FC_RESULT_NO_MATCH;
            FcPattern *match = fc->FcFontMatch(cfg, pat, &res);
            if (match) {
                FcBool aa = 1;
                if (fc->FcPatternGetBool &&
                    fc->FcPatternGetBool(match, "antialias", 0, &aa) == WUI_TK_FC_RESULT_MATCH &&
                    aa == 0) {
                    mode = WUI_TK_FONT_AA_MONO;
                } else {
                    int rgba = WUI_TK_FC_RGBA_UNKNOWN;
                    if (fc->FcPatternGetInteger(match, "rgba", 0, &rgba) == WUI_TK_FC_RESULT_MATCH) {
                        switch (rgba) {
                        case WUI_TK_FC_RGBA_BGR:
                            mode = WUI_TK_FONT_AA_BGR;
                            break;
                        case WUI_TK_FC_RGBA_RGB:
                            mode = WUI_TK_FONT_AA_RGB;
                            break;
                        case WUI_TK_FC_RGBA_VRGB:
                            mode = WUI_TK_FONT_AA_VRGB;
                            break;
                        case WUI_TK_FC_RGBA_VBGR:
                            mode = WUI_TK_FONT_AA_VBGR;
                            break;
                        case WUI_TK_FC_RGBA_NONE:
                        case WUI_TK_FC_RGBA_UNKNOWN:
                        default:
                            mode = WUI_TK_FONT_AA_GRAYSCALE;
                            break;
                        }
                    }
                }

                FcBool fc_hinting = 1;
                if (fc->FcPatternGetBool &&
                    fc->FcPatternGetBool(match, "hinting", 0, &fc_hinting) == WUI_TK_FC_RESULT_MATCH &&
                    fc_hinting == 0) {
                    hint_style = WUI_TK_FONT_HINT_NONE;
                } else {
                    int fc_hintstyle = 1;
                    if (fc->FcPatternGetInteger(match, "hintstyle", 0, &fc_hintstyle) ==
                        WUI_TK_FC_RESULT_MATCH) {
                        if (fc_hintstyle <= 0) {
                            hint_style = WUI_TK_FONT_HINT_NONE;
                        } else if (fc_hintstyle == 1) {
                            hint_style = WUI_TK_FONT_HINT_SLIGHT;
                        } else if (fc_hintstyle == 2) {
                            hint_style = WUI_TK_FONT_HINT_MEDIUM;
                        } else {
                            hint_style = WUI_TK_FONT_HINT_FULL;
                        }
                    }
                }

                FcBool fc_autohint = 0;
                if (fc->FcPatternGetBool &&
                    fc->FcPatternGetBool(match, "autohint", 0, &fc_autohint) == WUI_TK_FC_RESULT_MATCH) {
                    autohint = (fc_autohint != 0);
                }

                int fc_lcd = 1;
                if (fc->FcPatternGetInteger(match, "lcdfilter", 0, &fc_lcd) == WUI_TK_FC_RESULT_MATCH) {
                    switch (fc_lcd) {
                    case 0:
                        lcd_filter = FT_LCD_FILTER_NONE;
                        break;
                    case 2:
                        lcd_filter = FT_LCD_FILTER_LIGHT;
                        break;
                    case 3:
                        lcd_filter = FT_LCD_FILTER_LEGACY;
                        break;
                    case 1:
                    default:
                        lcd_filter = FT_LCD_FILTER_DEFAULT;
                        break;
                    }
                }
                fc->FcPatternDestroy(match);
            }
            fc->FcPatternDestroy(pat);
        }
        wui_tk_fc_query_unlock();
    }
    if (cfg) {
        ft_fc_unhold(st);
    }
#endif
    st->os_aa_mode = mode;
    st->os_hint_style = hint_style;
    st->os_autohint = autohint;
    st->os_lcd_filter = lcd_filter;
    st->os_prefs_cached = true;
    if (st->ft_lib) {
        FT_Library_SetLcdFilter(st->ft_lib, lcd_filter);
    }
}

static uint32_t ft_query_os_aa_mode(wui_tk_ft_state *st) {
    if (!st) {
        return WUI_TK_FONT_AA_GRAYSCALE;
    }
    ft_ensure_os_prefs(st);
    return st->os_aa_mode;
}

/* Returns the antialiasing mode of sys for glyphs rasterized at the device pixel ratio dpr. */
static uint32_t ft_effective_aa_mode(wui_tk_font_system *sys, float dpr) {
    if (!sys) {
        return WUI_TK_FONT_AA_GRAYSCALE;
    }
    uint32_t mode = sys->aa_mode;
    if (mode == WUI_TK_FONT_AA_AUTO) {
        if (fabsf(dpr - 1.0f) <= 0.05f && sys->atlas.enable_rgba8) {
            mode = ft_query_os_aa_mode((wui_tk_ft_state *)sys->backend_state);
        } else {
            mode = WUI_TK_FONT_AA_GRAYSCALE;
        }
    }
    if (ft_lcd_mode(mode) && !sys->atlas.enable_rgba8) {
        mode = WUI_TK_FONT_AA_GRAYSCALE;
    }
    return mode;
}

static uint32_t ft_be_detect_aa_mode(wui_tk_font_system *sys) {
    return ft_effective_aa_mode(sys, sys ? sys->dpr : 1.0f);
}

/* FreeType supplies premultiplied BGRA. The atlas stores straight RGBA. */
static inline void ft_store_color(uint8_t *dst, uint8_t b, uint8_t g, uint8_t r, uint8_t a) {
    if (a > 0u && a < 255u) {
        r = r >= a ? 255u : (uint8_t)(r * 255u / a);
        g = g >= a ? 255u : (uint8_t)(g * 255u / a);
        b = b >= a ? 255u : (uint8_t)(b * 255u / a);
    }
    dst[0] = r;
    dst[1] = g;
    dst[2] = b;
    dst[3] = a;
}

static bool ft_copy_bitmap(const FT_Bitmap *bm, int32_t left, int32_t top,
                           float advance_x_px, bool subpx_bgr,
                           wui_tk_raster_bitmap *out_bm) {
    uint32_t w = (uint32_t)bm->width;
    uint32_t h = (uint32_t)bm->rows;
    bool color = bm->pixel_mode == FT_PIXEL_MODE_BGRA;
    bool subpx = !color && (bm->pixel_mode == FT_PIXEL_MODE_LCD || bm->pixel_mode == FT_PIXEL_MODE_LCD_V);
    if (bm->pixel_mode == FT_PIXEL_MODE_LCD) {
        w /= 3u;
    } else if (bm->pixel_mode == FT_PIXEL_MODE_LCD_V) {
        h /= 3u;
    }

    out_bm->left = left;
    out_bm->top = top;
    out_bm->advance_x_px = advance_x_px;
    if (!wui_tk_raster_bitmap_alloc(out_bm, w, h, color || subpx)) {
        return false;
    }
    out_bm->is_color = color;
    out_bm->is_subpx = subpx;
    if (w == 0u || h == 0u || !bm->buffer) {
        return true;
    }

    for (uint32_t r = 0u; r < h; r++) {
        const uint8_t *src = ft_bitmap_row(bm, r);
        uint8_t *dst_a = out_bm->alpha + (size_t)r * (size_t)w;

        if (color) {
            uint8_t *dst_rgba = out_bm->rgba8 + (size_t)r * (size_t)w * 4u;
            for (uint32_t c = 0u; c < w; c++) {
                const uint8_t *p = src + (size_t)c * 4u;
                ft_store_color(dst_rgba + (size_t)c * 4u, p[0], p[1], p[2], p[3]);
                dst_a[c] = p[3];
            }
        } else if (subpx) {
            const struct ft_lcd_row row = ft_lcd_row_at(bm, r, subpx_bgr);
            uint8_t *dst = out_bm->rgba8 + (size_t)r * w * 4u;
            for (uint32_t c = 0u; c < w; c++, dst += 4) {
                size_t i = (size_t)c * row.step;
                dst[0] = row.r[i];
                dst[1] = row.g[i];
                dst[2] = row.b[i];
                uint8_t luma = ft_subpx_luma(dst[0], dst[1], dst[2]);
                if (luma == 0u && (dst[0] | dst[1] | dst[2]) != 0u) luma = 1u;
                dst[3] = dst_a[c] = luma;
            }
        } else {
            for (uint32_t c = 0u; c < w; c++) {
                dst_a[c] = ft_bitmap_alpha(bm, src, c);
            }
        }
    }
    return true;
}

/* Fixed strikes keep their native resolution even when HarfBuzz has scaled
 * the advances. Scale both bearings relative to the text baseline. */
static bool ft_copy_strike(FT_Face face, double px, double py, float advance,
                           uint32_t limit, wui_tk_raster_bitmap *out) {
    const FT_Bitmap *bm = &face->glyph->bitmap;
    const FT_Size_Metrics *metrics = &face->size->metrics;
    if (!metrics->x_ppem || !metrics->y_ppem) return false;
    double sx = px / metrics->x_ppem, sy = py / metrics->y_ppem;
    double width = round(bm->width * sx), height = round(bm->rows * sy);
    double left = round(face->glyph->bitmap_left * sx), top = round(face->glyph->bitmap_top * sy);
    if (!(width <= limit && height <= limit && left >= INT32_MIN && left <= INT32_MAX &&
          top >= INT32_MIN && top <= INT32_MAX)) return false;
    if (advance <= 0.0f) advance = (float)(face->glyph->advance.x * sx / 64.0);
    if (!bm->width || !bm->rows || !bm->buffer || (width == bm->width && height == bm->rows))
        return ft_copy_bitmap(bm, (int32_t)left, (int32_t)top, advance, false, out);

    unsigned w = width < 1 ? 1u : (unsigned)width, h = height < 1 ? 1u : (unsigned)height;
    bool color = bm->pixel_mode == FT_PIXEL_MODE_BGRA;
    if (!wui_tk_raster_bitmap_alloc(out, w, h, color)) return false;
    out->left = (int32_t)left;
    out->top = (int32_t)top;
    out->advance_x_px = advance;
    for (unsigned y = 0; y < h; y++) {
        unsigned y0, y1;
        ft_bitmap_span(y, bm->rows, h, &y0, &y1);
        for (unsigned x = 0; x < w; x++) {
            unsigned x0, x1;
            ft_bitmap_span(x, bm->width, w, &x0, &x1);
            size_t index = (size_t)y * w + x;
            if (color) {
                uint32_t argb = ft_bitmap_color_box(bm, x0, y0, x1, y1);
                uint8_t alpha = (uint8_t)(argb >> 24);
                ft_store_color(out->rgba8 + index * 4u, (uint8_t)argb, (uint8_t)(argb >> 8),
                               (uint8_t)(argb >> 16), alpha);
                out->alpha[index] = alpha;
            } else {
                out->alpha[index] = ft_bitmap_alpha_box(bm, x0, y0, x1, y1);
            }
        }
    }
    return true;
}

static bool ft_glyph_has_color_layers(FT_Face face, uint32_t glyph_index) {
    FT_LayerIterator layers = { .p = NULL };
    FT_UInt layer_glyph = 0u;
    FT_UInt color_index = 0u;
    return FT_HAS_COLOR(face) &&
           FT_Get_Color_Glyph_Layer(face, glyph_index, &layer_glyph, &color_index, &layers) != 0;
}

static bool ft_be_rasterize_glyph(wui_tk_font_system *sys, void *be_face, uint32_t glyph_index,
                                  float scale_x, float scale_y, float dpr, uint8_t phase,
                                  uint32_t style_flags, wui_tk_raster_bitmap *out_bm) {
    wui_tk_ft_state *st = (wui_tk_ft_state *)sys->backend_state;
    wui_tk_ft_face *bf = (wui_tk_ft_face *)be_face;
    if (!st || !st->ft_lib || !bf || !bf->ft_face || glyph_index == 0u || !out_bm) {
        return false;
    }
    if (!(scale_x > 0.0f) || !(scale_y > 0.0f)) {
        return false;
    }

    FT_Face ft_face = bf->ft_face;
    FT_Pos hb_adv_26 = (FT_Pos)hb_font_get_glyph_h_advance(bf->hb_font, glyph_index);
    float adv_px = ((float)hb_adv_26 / 64.0f) * scale_x;

    uint32_t aa = ft_effective_aa_mode(sys, dpr);
    if ((style_flags & WUI_TK_FONT_RASTER_NO_SUBPX) != 0u && ft_lcd_mode(aa)) {
        aa = WUI_TK_FONT_AA_GRAYSCALE;
    }
    bool subpx_bgr = ft_lcd_bgr(aa);
    FT_Render_Mode render_mode = ft_render_mode(aa);

    if (bf->is_scalable) {
        double target_ppem_26 = (double)scale_y * (double)bf->ref_size_px * 64.0;
        if (!isfinite(target_ppem_26) || target_ppem_26 < 64.0) {
            target_ppem_26 = 64.0;
        } else if (target_ppem_26 > 4096.0 * 64.0) {
            target_ppem_26 = 4096.0 * 64.0;
        }
        FT_F26Dot6 want_ppem_26 = (FT_F26Dot6)llround(target_ppem_26);
        if (want_ppem_26 != bf->applied_ppem_26) {
            if (FT_Set_Char_Size(ft_face, 0, want_ppem_26, 72u, 72u) == 0) {
                bf->applied_ppem_26 = want_ppem_26;
            }
        }

        if (sys->hint_style == WUI_TK_FONT_HINT_AUTO || ft_lcd_mode(aa)) {
            ft_ensure_os_prefs(st);
        }
        const uint8_t *curve = (style_flags & WUI_TK_FONT_RASTER_NO_SUBPX) ?
            NULL : wui_tk_ft_noto_curve(ft_face, sys->hint_style, render_mode);
        uint32_t hint_style = sys->hint_style;
        if (hint_style == WUI_TK_FONT_HINT_AUTO) {
            hint_style = curve ? WUI_TK_FONT_HINT_SLIGHT : st->os_hint_style;
        }

        FT_Int32 load_flags = FT_LOAD_NO_BITMAP;
        switch (hint_style) {
        case WUI_TK_FONT_HINT_NONE:
            load_flags |= FT_LOAD_NO_HINTING;
            break;
        case WUI_TK_FONT_HINT_MEDIUM:
        case WUI_TK_FONT_HINT_FULL:
            load_flags |= FT_LOAD_TARGET_(render_mode);
            if (sys->hint_style == WUI_TK_FONT_HINT_AUTO && st->os_autohint) {
                load_flags |= FT_LOAD_FORCE_AUTOHINT;
            }
            break;
        case WUI_TK_FONT_HINT_SLIGHT:
        default:
            load_flags |= FT_LOAD_TARGET_LIGHT;
            if (sys->hint_style == WUI_TK_FONT_HINT_AUTO && st->os_autohint) {
                load_flags |= FT_LOAD_FORCE_AUTOHINT;
            }
            break;
        }

        /* FT_LOAD_COLOR below draws the layers of a color glyph. Its base outline is often empty. */
        if (!ft_glyph_has_color_layers(ft_face, glyph_index) &&
            FT_Load_Glyph(ft_face, glyph_index, load_flags) == 0 &&
            ft_face->glyph->format == FT_GLYPH_FORMAT_OUTLINE) {
            if (ft_face->glyph->outline.n_points == 0) {
                wui_tk_raster_bitmap_alloc(out_bm, 0u, 0u, false);
                out_bm->left = 0;
                out_bm->top = 0;
                out_bm->advance_x_px = adv_px;
                out_bm->is_color = false;
                out_bm->is_subpx = false;
                return true;
            }
            if ((style_flags & WUI_TK_GRID_BOLD) != 0u) {
                FT_GlyphSlot_Embolden(ft_face->glyph);
            }
            if ((style_flags & WUI_TK_GRID_ITALIC) != 0u) {
                FT_GlyphSlot_Oblique(ft_face->glyph);
            }

            FT_Outline *ol = &ft_face->glyph->outline;
            if (scale_y > 0.0f && fabsf(scale_x - scale_y) > 1e-4f) {
                double ratio = ((double)scale_x / (double)scale_y) * 65536.0;
                if (isfinite(ratio)) {
                    if (ratio < -2147483648.0) {
                        ratio = -2147483648.0;
                    } else if (ratio > 2147483647.0) {
                        ratio = 2147483647.0;
                    }
                    FT_Matrix matrix;
                    matrix.xx = (FT_Fixed)llround(ratio);
                    matrix.xy = 0;
                    matrix.yx = 0;
                    matrix.yy = 65536;
                    FT_Outline_Transform(ol, &matrix);
                }
            }

            FT_Pos shift_x = (FT_Pos)((uint32_t)(phase & 3u) * 16u);
            float span = (style_flags & WUI_TK_GRID_ITALIC) ? 0.0f : adv_px;
            if (wui_tk_ft_render_outline(ft_face->glyph, render_mode, shift_x, span, curve)) {
                return false;
            }
            return ft_copy_bitmap(&ft_face->glyph->bitmap,
                                  (int32_t)ft_face->glyph->bitmap_left,
                                  (int32_t)ft_face->glyph->bitmap_top,
                                  adv_px, subpx_bgr, out_bm);
        }
    }

    /* Select the closest strike when a bitmap face offers several sizes. */
    double px = (double)scale_x * bf->ref_size_px, py = (double)scale_y * bf->ref_size_px;
    if (!bf->is_scalable && ft_face->num_fixed_sizes > 1) {
        int best = 0;
        for (int i = 1; i < ft_face->num_fixed_sizes; ++i) {
            if (fabs(ft_face->available_sizes[i].y_ppem - py * 64.0) <
                fabs(ft_face->available_sizes[best].y_ppem - py * 64.0)) best = i;
        }
        if (FT_Select_Size(ft_face, best) != 0) return false;
    }
    FT_Vector zero_vec = { 0, 0 };
    FT_Set_Transform(ft_face, NULL, &zero_vec);
    if (FT_Load_Glyph(ft_face, glyph_index, FT_LOAD_COLOR | FT_LOAD_RENDER) != 0) {
        return false;
    }
    if (!bf->is_scalable)
        return ft_copy_strike(ft_face, px, py, adv_px, sys->atlas.max_size, out_bm);
    return ft_copy_bitmap(&ft_face->glyph->bitmap,
                          (int32_t)ft_face->glyph->bitmap_left,
                          (int32_t)ft_face->glyph->bitmap_top,
                          adv_px > 0.0f ? adv_px : ((float)ft_face->glyph->advance.x / 64.0f),
                          false, out_bm);
}

static bool ft_be_find_system_font(wui_tk_font_system *sys, uint32_t cp, uint32_t weight,
                                   bool italic, char *out_path, size_t out_path_cap,
                                   uint32_t *out_face_index) {
    if (out_path && out_path_cap > 0u) {
        out_path[0] = '\0';
    }
    if (out_face_index) {
        *out_face_index = 0u;
    }
    if (!out_path || out_path_cap == 0u || !out_face_index) {
        return false;
    }
#ifdef WUI_TK_HAVE_FC_DLOPEN
    wui_tk_ft_state *st = (wui_tk_ft_state *)sys->backend_state;
    FcConfig *cfg = ft_fc_hold(st);
    const wui_tk_fc_api *fc = cfg ? wui_tk_fc_get() : NULL;
    if (!cfg || !fc) {
        if (cfg) {
            ft_fc_unhold(st);
        }
        return false;
    }
    wui_tk_fc_query_lock();

    FcPattern *pat = fc->FcPatternCreate();
    FcCharSet *cs = fc->FcCharSetCreate();
    if (!pat || !cs) {
        if (cs) fc->FcCharSetDestroy(cs);
        if (pat) fc->FcPatternDestroy(pat);
        wui_tk_fc_query_unlock();
        ft_fc_unhold(st);
        return false;
    }
    fc->FcCharSetAddChar(cs, (FcChar32)cp);
    fc->FcPatternAddCharSet(pat, "charset", cs);
    if (wui_tk_unicode_emoji_presentation(cp)) {
        fc->FcPatternAddString(pat, "family", (const FcChar8 *)"emoji");
    }
    fc->FcPatternAddInteger(
        pat, "weight", weight >= 600u ? WUI_TK_FC_WEIGHT_BOLD : WUI_TK_FC_WEIGHT_REGULAR);
    fc->FcPatternAddInteger(
        pat, "slant", italic ? WUI_TK_FC_SLANT_ITALIC : WUI_TK_FC_SLANT_ROMAN);
    fc->FcConfigSubstitute(cfg, pat, WUI_TK_FC_MATCH_PATTERN);
    fc->FcDefaultSubstitute(pat);

    int res = WUI_TK_FC_RESULT_NO_MATCH;
    FcPattern *match = fc->FcFontMatch(cfg, pat, &res);
    bool ok = false;
    if (match) {
        FcChar8 *file = NULL;
        int idx = 0;
        FcCharSet *match_cs = NULL;
        if (fc->FcPatternGetString(match, "file", 0, &file) == WUI_TK_FC_RESULT_MATCH &&
            file && file[0] != '\0') {
            fc->FcPatternGetInteger(match, "index", 0, &idx);
            if (fc->FcPatternGetCharSet(match, "charset", 0, &match_cs) != WUI_TK_FC_RESULT_MATCH ||
                !match_cs || fc->FcCharSetHasChar(match_cs, (FcChar32)cp)) {
                size_t path_len = strlen((const char *)file);
                if (path_len > 0u && path_len < out_path_cap) {
                    memcpy(out_path, file, path_len + 1u);
                    *out_face_index = idx >= 0 ? (uint32_t)idx : 0u;
                    ok = true;
                }
            }
        }
        fc->FcPatternDestroy(match);
    }
    fc->FcCharSetDestroy(cs);
    fc->FcPatternDestroy(pat);
    wui_tk_fc_query_unlock();
    ft_fc_unhold(st);
    return ok;
#elif defined(_WIN32)
    /* DirectWrite offers per-character fallback only through IDWriteFontFallback, which
     * requires a COM text analysis source; probing the script families that Windows ships
     * covers the same scripts with one HasCharacter() call per family. */
    void *collection = dw_collection((wui_tk_ft_state *)sys->backend_state);
    if (!collection) {
        return false;
    }
    if (wui_tk_unicode_emoji_presentation(cp) &&
        dw_find_family_face(collection, L"Segoe UI Emoji", weight, italic, cp,
                            out_path, out_path_cap, out_face_index)) {
        return true;
    }
    for (size_t i = 0u; i < sizeof(k_fallback_families) / sizeof(k_fallback_families[0]); i++) {
        if (dw_find_family_face(collection, k_fallback_families[i], weight, italic, cp,
                                out_path, out_path_cap, out_face_index)) {
            return true;
        }
    }
    return false;
#else
    (void)sys;
    (void)cp;
    (void)weight;
    (void)italic;
    return false;
#endif
}

#ifdef WUI_TK_HAVE_FC_DLOPEN
/* Converts a CSS weight to a Fontconfig weight with the piecewise-linear table of
 * FcWeightFromOpenType(), which the lazily loaded Fontconfig dispatch table omits. */
static int ft_fc_weight_from_css(uint32_t css_weight) {
    static const int k_map[][2] = {
        { 0, 0 }, { 100, 0 }, { 200, 40 }, { 300, 50 }, { 350, 55 }, { 380, 75 },
        { 400, 80 }, { 500, 100 }, { 600, 180 }, { 700, 200 }, { 800, 205 },
        { 900, 210 }, { 1000, 215 }
    };
    int w = css_weight > 1000u ? 1000 : (int)css_weight;
    for (size_t i = 1u; i < sizeof(k_map) / sizeof(k_map[0]); i++) {
        if (w <= k_map[i][0]) {
            int x0 = k_map[i - 1u][0];
            int x1 = k_map[i][0];
            int y0 = k_map[i - 1u][1];
            int y1 = k_map[i][1];
            return y0 + ((w - x0) * (y1 - y0)) / (x1 - x0);
        }
    }
    return 215;
}

static const char *ft_fc_generic_family(wui_tk_font_generic generic) {
    switch (generic) {
    case WUI_TK_FONT_GENERIC_SERIF:
        return "serif";
    case WUI_TK_FONT_GENERIC_SANS_SERIF:
    case WUI_TK_FONT_GENERIC_SYSTEM_UI:
        return "sans-serif";
    case WUI_TK_FONT_GENERIC_MONOSPACE:
        return "monospace";
    case WUI_TK_FONT_GENERIC_CURSIVE:
        return "cursive";
    case WUI_TK_FONT_GENERIC_FANTASY:
        return "fantasy";
    case WUI_TK_FONT_GENERIC_EMOJI:
        return "emoji";
    case WUI_TK_FONT_GENERIC_MATH:
        return "math";
    case WUI_TK_FONT_GENERIC_NONE:
    default:
        return NULL;
    }
}

/* FcFontMatch() always returns its best candidate, so a named family resolves only when one
 * of the match's family names equals the request (ASCII case-insensitive, whitespace
 * collapsed); any other result is a substitute, and the CSS list moves on to its next
 * entry. */
static bool ft_fc_match_has_family(const wui_tk_fc_api *fc, FcPattern *match, const char *family) {
    uint64_t want = wui_tk_font_family_hash(family, strlen(family));
    for (int i = 0; i < 64; i++) {
        FcChar8 *name = NULL;
        if (fc->FcPatternGetString(match, "family", i, &name) != WUI_TK_FC_RESULT_MATCH || !name) {
            return false;
        }
        if (wui_tk_font_family_hash((const char *)name, strlen((const char *)name)) == want) {
            return true;
        }
    }
    return false;
}
#endif


static bool ft_be_find_family_font(wui_tk_font_system *sys, const char *family, uint32_t weight,
                                   bool italic, char *out_path, size_t out_path_cap,
                                   uint32_t *out_face_index) {
    if (out_path && out_path_cap > 0u) {
        out_path[0] = '\0';
    }
    if (out_face_index) {
        *out_face_index = 0u;
    }
    if (!sys || !family || family[0] == '\0' || !out_path || out_path_cap == 0u ||
        !out_face_index) {
        return false;
    }
    wui_tk_font_generic generic = wui_tk_font_css_generic(family);
#if defined(WUI_TK_HAVE_FC_DLOPEN)
    wui_tk_ft_state *st = (wui_tk_ft_state *)sys->backend_state;
    FcConfig *cfg = ft_fc_hold(st);
    const wui_tk_fc_api *fc = cfg ? wui_tk_fc_get() : NULL;
    if (!cfg || !fc) {
        if (cfg) {
            ft_fc_unhold(st);
        }
        return false;
    }
    const char *generic_fc = ft_fc_generic_family(generic);
    wui_tk_fc_query_lock();
    bool ok = false;
    FcPattern *pat = fc->FcPatternCreate();
    if (pat) {
        fc->FcPatternAddString(pat, "family",
                               (const FcChar8 *)(generic_fc ? generic_fc : family));
        fc->FcPatternAddInteger(pat, "weight", ft_fc_weight_from_css(weight));
        fc->FcPatternAddInteger(pat, "slant",
                                italic ? WUI_TK_FC_SLANT_ITALIC : WUI_TK_FC_SLANT_ROMAN);
        fc->FcConfigSubstitute(cfg, pat, WUI_TK_FC_MATCH_PATTERN);
        fc->FcDefaultSubstitute(pat);
        int res = WUI_TK_FC_RESULT_NO_MATCH;
        FcPattern *match = fc->FcFontMatch(cfg, pat, &res);
        if (match) {
            FcChar8 *file = NULL;
            int idx = 0;
            if ((generic_fc || ft_fc_match_has_family(fc, match, family)) &&
                fc->FcPatternGetString(match, "file", 0, &file) == WUI_TK_FC_RESULT_MATCH &&
                file && file[0] != '\0') {
                fc->FcPatternGetInteger(match, "index", 0, &idx);
                size_t path_len = strlen((const char *)file);
                if (path_len < out_path_cap) {
                    memcpy(out_path, file, path_len + 1u);
                    *out_face_index = idx >= 0 ? (uint32_t)idx : 0u;
                    ok = true;
                }
            }
            fc->FcPatternDestroy(match);
        }
        fc->FcPatternDestroy(pat);
    }
    wui_tk_fc_query_unlock();
    ft_fc_unhold(st);
    return ok;
#elif defined(_WIN32)
    void *collection = dw_collection((wui_tk_ft_state *)sys->backend_state);
    if (!collection) {
        return false;
    }
    const WCHAR *generic_w = dw_generic_family(generic);
    WCHAR family_w[WUI_TK_FONT_FAMILY_NAME_MAX];
    if (!generic_w) {
        if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, family, -1, family_w,
                                (int)(sizeof(family_w) / sizeof(family_w[0]))) <= 0) {
            return false;
        }
    }
    return dw_find_family_face(collection, generic_w ? generic_w : family_w, weight, italic, 0u,
                               out_path, out_path_cap, out_face_index);
#else
    (void)generic;
    (void)weight;
    (void)italic;
    return false;
#endif
}

static void ft_be_lookup_begin(wui_tk_font_system *sys) {
#ifdef WUI_TK_HAVE_FC_DLOPEN
    if (!sys || !sys->backend_state) {
        return;
    }
    wui_tk_ft_state *st = (wui_tk_ft_state *)sys->backend_state;
    pthread_mutex_lock(&st->fc_mu);
    st->fc_batch_depth++;
    pthread_mutex_unlock(&st->fc_mu);
#else
    (void)sys;
#endif
}

static void ft_be_lookup_end(wui_tk_font_system *sys) {
#ifdef WUI_TK_HAVE_FC_DLOPEN
    if (!sys || !sys->backend_state) {
        return;
    }
    wui_tk_ft_state *st = (wui_tk_ft_state *)sys->backend_state;
    wui_tk_font_session *session = NULL;
    pthread_mutex_lock(&st->fc_mu);
    if (st->fc_batch_depth > 0u) {
        st->fc_batch_depth--;
    }
    FcConfig *release_cfg = ft_fc_take_idle_locked(st, &session);
    pthread_mutex_unlock(&st->fc_mu);
    ft_fc_release_cfg(session, release_cfg);
#else
    (void)sys;
#endif
}

static bool ft_be_warmup_system_fonts(wui_tk_font_system *sys) {
#ifdef WUI_TK_HAVE_FC_DLOPEN
    if (!sys || !sys->backend_state) {
        return false;
    }
    wui_tk_ft_state *st = (wui_tk_ft_state *)sys->backend_state;
    pthread_mutex_lock(&st->fc_mu);
    FcConfig *cfg = ft_fc_ensure_locked(st);
    if (cfg) {
        st->fc_warmed = true;
    }
    pthread_mutex_unlock(&st->fc_mu);
    return cfg != NULL;
#else
    (void)sys;
    return false;
#endif
}

static const wui_tk_font_backend g_wui_tk_ft_backend = {
    "freetype",
    ft_be_init,
    ft_be_destroy,
    ft_be_open_memory_face,
    ft_be_close_face,
    ft_be_nominal_glyph,
    ft_be_shape_run,
    ft_be_rasterize_glyph,
    ft_be_find_system_font,
    ft_be_detect_aa_mode,
    ft_be_warmup_system_fonts,
    ft_be_find_family_font,
    ft_be_lookup_begin,
    ft_be_lookup_end
};

const wui_tk_font_backend *wui_tk_font_freetype_backend(void) {
    return &g_wui_tk_ft_backend;
}
