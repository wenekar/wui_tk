/* Hinting and antialiasing resolution, parsing, and name formatting. */

#define _GNU_SOURCE
#include "font/internal/cell_font.h"
#if !defined(WUI_TK_USE_CORETEXT) && !defined(WUI_TK_USE_DIRECTWRITE)
#  include "font/internal/fc_dl.h"
#  include "font/internal/freetype.h"
#  include FT_LCD_FILTER_H
#  include <hb-ft.h>
#endif

#ifdef _WIN32
#  include <string.h>
#  define wui_tk_strcasecmp _stricmp
#else
#  include <strings.h>
#  define wui_tk_strcasecmp strcasecmp
#endif

#if !defined(WUI_TK_USE_CORETEXT) && !defined(WUI_TK_USE_DIRECTWRITE)

static wui_tk_font_hint_style current_style;
static wui_tk_font_aa_mode current_aa;
static FT_LcdFilter lcd_filter = FT_LCD_FILTER_DEFAULT;

_Atomic bool wui_tk_ft_fc_ready;

static inline bool is_subpixel_aa(wui_tk_font_aa_mode aa) {
    return aa >= WUI_TK_FONT_AA_RGB && aa <= WUI_TK_FONT_AA_VBGR;
}

int wui_tk_font_ft_load_flags(void) {
    int hint = current_style == WUI_TK_FONT_HINT_NONE ? FT_LOAD_NO_HINTING : 0;
    if (current_aa == WUI_TK_FONT_AA_MONO) {
        return hint | FT_LOAD_TARGET_MONO | FT_LOAD_MONOCHROME;
    }
    if (current_style == WUI_TK_FONT_HINT_SLIGHT) {
        return hint | FT_LOAD_TARGET_LIGHT;
    }
    switch (current_aa) {
    case WUI_TK_FONT_AA_RGB:
    case WUI_TK_FONT_AA_BGR:
        return hint | FT_LOAD_TARGET_LCD;
    case WUI_TK_FONT_AA_VRGB:
    case WUI_TK_FONT_AA_VBGR:
        return hint | FT_LOAD_TARGET_LCD_V;
    default:
        break;
    }
    return hint | FT_LOAD_TARGET_NORMAL;
}

FT_Render_Mode wui_tk_font_ft_render_mode(void) {
    switch (current_aa) {
    case WUI_TK_FONT_AA_MONO:
        return FT_RENDER_MODE_MONO;
    case WUI_TK_FONT_AA_RGB:
    case WUI_TK_FONT_AA_BGR:
        return FT_RENDER_MODE_LCD;
    case WUI_TK_FONT_AA_VRGB:
    case WUI_TK_FONT_AA_VBGR:
        return FT_RENDER_MODE_LCD_V;
    default:
        return FT_RENDER_MODE_NORMAL;
    }
}

_Static_assert(WUI_TK_FONT_HINT_FULL < 16 && WUI_TK_FONT_AA_MONO < 16,
               "raster_hint_key packs each axis into 4 bits");

uint8_t wui_tk_raster_hint_key(void) {
    return (uint8_t)((unsigned)current_style | ((unsigned)current_aa << 4));
}

static void fontconfig_query_hinting(wui_tk_font_hint_style *style, wui_tk_font_aa_mode *aa) {
    *style = WUI_TK_FONT_HINT_SLIGHT;
    *aa = WUI_TK_FONT_AA_GRAYSCALE;
#ifdef WUI_TK_HAVE_FC_DLOPEN
    const wui_tk_fc_api *fc = wui_tk_fc_get();
    if (!fc || !wui_tk_ft_fc_pin()) {
        return;
    }
    wui_tk_ft_fc_query_lock();
    FcPattern *pat = fc->FcPatternCreate();
    FcPattern *match = NULL;
    if (pat) {
        fc->FcPatternAddString(pat, "family", (const FcChar8 *)"monospace");
        match = wui_tk_ft_fc_font_match(pat);
        fc->FcPatternDestroy(pat);
    }
    if (!match) {
        wui_tk_ft_fc_query_unlock();
        wui_tk_ft_fc_unpin();
        return;
    }

    FcBool antialias = WUI_TK_FC_TRUE, hinting = WUI_TK_FC_TRUE;
    int rgba = WUI_TK_FC_RGBA_UNKNOWN;
    int hintstyle = -1;
    int filter = WUI_TK_FC_LCD_DEFAULT;
    if (fc->FcPatternGetBool) {
        fc->FcPatternGetBool(match, "antialias", 0, &antialias);
        fc->FcPatternGetBool(match, "hinting", 0, &hinting);
    }
    fc->FcPatternGetInteger(match, "rgba", 0, &rgba);
    fc->FcPatternGetInteger(match, "hintstyle", 0, &hintstyle);
    fc->FcPatternGetInteger(match, "lcdfilter", 0, &filter);
    fc->FcPatternDestroy(match);
    wui_tk_ft_fc_query_unlock();
    wui_tk_ft_fc_unpin();

    switch (filter) {
    case WUI_TK_FC_LCD_NONE:
        lcd_filter = FT_LCD_FILTER_NONE;
        break;
    case WUI_TK_FC_LCD_LIGHT:
        lcd_filter = FT_LCD_FILTER_LIGHT;
        break;
    case WUI_TK_FC_LCD_LEGACY:
        lcd_filter = FT_LCD_FILTER_LEGACY;
        break;
    default:
        lcd_filter = FT_LCD_FILTER_DEFAULT;
        break;
    }

    if (antialias == WUI_TK_FC_FALSE) {
        *aa = WUI_TK_FONT_AA_MONO;
    } else {
        switch (rgba) {
        case WUI_TK_FC_RGBA_RGB:  *aa = WUI_TK_FONT_AA_RGB;  break;
        case WUI_TK_FC_RGBA_BGR:  *aa = WUI_TK_FONT_AA_BGR;  break;
        case WUI_TK_FC_RGBA_VRGB: *aa = WUI_TK_FONT_AA_VRGB; break;
        case WUI_TK_FC_RGBA_VBGR: *aa = WUI_TK_FONT_AA_VBGR; break;
        default: break;
        }
    }

    if (hinting == WUI_TK_FC_FALSE) {
        *style = WUI_TK_FONT_HINT_NONE;
    } else {
        switch (hintstyle) {
        case WUI_TK_FC_HINT_NONE:   *style = WUI_TK_FONT_HINT_NONE;   break;
        case WUI_TK_FC_HINT_MEDIUM: *style = WUI_TK_FONT_HINT_MEDIUM; break;
        case WUI_TK_FC_HINT_FULL:   *style = WUI_TK_FONT_HINT_FULL;   break;
        default:                    break;
        }
    }
#endif
}

static void resolve_hinting(void) {
    if (!wui_tk_ft_lib && !wui_tk_ft_configured_faces_count() &&
        !atomic_load_explicit(&wui_tk_ft_fc_ready, memory_order_relaxed)) {
        return;
    }
    if (current_style != WUI_TK_FONT_HINT_AUTO &&
        current_aa != WUI_TK_FONT_AA_AUTO) {
        return;
    }
    wui_tk_font_hint_style style;
    wui_tk_font_aa_mode aa;
    fontconfig_query_hinting(&style, &aa);
    if (current_style == WUI_TK_FONT_HINT_AUTO) {
        current_style = style;
    }
    if (current_aa == WUI_TK_FONT_AA_AUTO) {
        current_aa = aa;
    }
}

void wui_tk_font_hinting_init_library(FT_Library lib) {
    if (lib && is_subpixel_aa(current_aa)) {
        FT_Library_SetLcdFilter(lib, lcd_filter);
    }
}

void wui_tk_ft_apply_hinting(void) {
    resolve_hinting();
    wui_tk_ft_raster_cache_clear();
    int flags = wui_tk_font_ft_load_flags();
    if (wui_tk_ft_lib) {
        wui_tk_font_hinting_init_library(wui_tk_ft_lib);
    }
    for (int i = 0; i < wui_tk_ft_num_faces; i++) {
        for (int s = 0; s < WUI_TK_FONT_VARIANT_COUNT; s++) {
            if (wui_tk_ft_faces[i].hb[s]) {
                hb_ft_font_set_load_flags(wui_tk_ft_faces[i].hb[s], flags);
            }
        }
    }
    atomic_fetch_add_explicit(&wui_tk_ft_sync_epoch, 1u, memory_order_relaxed);
    wui_tk_font_bump_generation();
}

void wui_tk_font_global_set_hint_style(wui_tk_font_hint_style style) {
    current_style = style;
    wui_tk_ft_apply_hinting();
}

void wui_tk_font_global_set_aa_mode(wui_tk_font_aa_mode aa) {
    current_aa = aa;
    wui_tk_ft_apply_hinting();
}

bool wui_tk_font_hinting_has_auto_axis(void) {
    return current_style == WUI_TK_FONT_HINT_AUTO || current_aa == WUI_TK_FONT_AA_AUTO;
}
#endif /* !WUI_TK_USE_CORETEXT && !WUI_TK_USE_DIRECTWRITE */

/* Canonical raster mode names: the first entry of each enum value is its canonical
 * name and later entries with the same value are accepted aliases, which
 * WUI_TK_OPT_TYPE_ENUM requires when it picks one UI choice per value. Each table
 * ends with a NULL name. */
#if defined(WUI_TK_USE_CORETEXT)
static const wui_tk_enum_name hint_style_names[] = {
    { "auto", WUI_TK_FONT_HINT_AUTO },
    { "none", WUI_TK_FONT_HINT_NONE },
    { "off", WUI_TK_FONT_HINT_NONE },
    { NULL, 0 }
};
static const wui_tk_enum_name aa_mode_names[] = {
    { "auto", WUI_TK_FONT_AA_AUTO },
    { "grayscale", WUI_TK_FONT_AA_GRAYSCALE },
    { "mono", WUI_TK_FONT_AA_MONO },
    { NULL, 0 }
};
#else
static const wui_tk_enum_name hint_style_names[] = {
    { "auto", WUI_TK_FONT_HINT_AUTO },
    { "none", WUI_TK_FONT_HINT_NONE },
    { "off", WUI_TK_FONT_HINT_NONE },
    { "false", WUI_TK_FONT_HINT_NONE },
    { "0", WUI_TK_FONT_HINT_NONE },
    { "no", WUI_TK_FONT_HINT_NONE },
    { "none hinting", WUI_TK_FONT_HINT_NONE },
    { "slight", WUI_TK_FONT_HINT_SLIGHT },
    { "light", WUI_TK_FONT_HINT_SLIGHT },
    { "slight hinting", WUI_TK_FONT_HINT_SLIGHT },
    { "medium", WUI_TK_FONT_HINT_MEDIUM },
    { "medium hinting", WUI_TK_FONT_HINT_MEDIUM },
    { "full", WUI_TK_FONT_HINT_FULL },
    { "normal", WUI_TK_FONT_HINT_FULL },
    { "full hinting", WUI_TK_FONT_HINT_FULL },
    { NULL, 0 }
};
static const wui_tk_enum_name aa_mode_names[] = {
    { "auto", WUI_TK_FONT_AA_AUTO },
    { "grayscale", WUI_TK_FONT_AA_GRAYSCALE },
    { "gray", WUI_TK_FONT_AA_GRAYSCALE },
    { "greyscale", WUI_TK_FONT_AA_GRAYSCALE },
    { "grey", WUI_TK_FONT_AA_GRAYSCALE },
    { "rgb", WUI_TK_FONT_AA_RGB },
    { "subpixel", WUI_TK_FONT_AA_RGB },
    { "lcd", WUI_TK_FONT_AA_RGB },
    { "lcd-rgb", WUI_TK_FONT_AA_RGB },
    { "bgr", WUI_TK_FONT_AA_BGR },
    { "lcd-bgr", WUI_TK_FONT_AA_BGR },
    { "vrgb", WUI_TK_FONT_AA_VRGB },
    { "vertical-rgb", WUI_TK_FONT_AA_VRGB },
    { "lcd-vrgb", WUI_TK_FONT_AA_VRGB },
    { "vbgr", WUI_TK_FONT_AA_VBGR },
    { "vertical-bgr", WUI_TK_FONT_AA_VBGR },
    { "lcd-vbgr", WUI_TK_FONT_AA_VBGR },
    { "mono", WUI_TK_FONT_AA_MONO },
    { "monochrome", WUI_TK_FONT_AA_MONO },
    { "aliased", WUI_TK_FONT_AA_MONO },
    { "1bit", WUI_TK_FONT_AA_MONO },
    { NULL, 0 }
};
#endif

static const wui_tk_enum_name *name_parse(const char *str, const wui_tk_enum_name *names) {
    if (!str) {
        return NULL;
    }
    for (; names->name; names++) {
        if (wui_tk_strcasecmp(str, names->name) == 0) {
            return names;
        }
    }
    return NULL;
}

static const char *name_of(int value, const wui_tk_enum_name *names) {
    /* Out-of-range values fall back to the canonical auto name that heads both tables. */
    const char *auto_name = names[0].name;
    for (; names->name; names++) {
        if (names->value == value) {
            return names->name;
        }
    }
    return auto_name;
}

wui_tk_status wui_tk_font_get_raster_modes(wui_tk_font_raster_modes *amodes) {
    if (!amodes) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    *amodes = (wui_tk_font_raster_modes){
        .hinting = hint_style_names,
        .antialias = aa_mode_names,
    };
    return WUI_TK_OK;
}

bool wui_tk_font_parse_hint_style(const char *str, wui_tk_font_hint_style *out) {
    const wui_tk_enum_name *n = out ? name_parse(str, hint_style_names) : NULL;
    if (n) {
        *out = (wui_tk_font_hint_style)n->value;
    }
    return n != NULL;
}

bool wui_tk_font_parse_aa_mode(const char *str, wui_tk_font_aa_mode *out) {
    const wui_tk_enum_name *n = out ? name_parse(str, aa_mode_names) : NULL;
    if (n) {
        *out = (wui_tk_font_aa_mode)n->value;
    }
    return n != NULL;
}

const char *wui_tk_font_hint_style_name(wui_tk_font_hint_style style) {
    return name_of((int)style, hint_style_names);
}

const char *wui_tk_font_aa_mode_name(wui_tk_font_aa_mode aa) {
    return name_of((int)aa, aa_mode_names);
}
