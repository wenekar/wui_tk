/* Hinting and antialiasing resolution, parsing, and name formatting. */

#define _GNU_SOURCE
#include "font/internal/cell_font.h"
#include "font/internal/session.h"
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

_Static_assert((int)FT_LCD_FILTER_DEFAULT == 1,
               "api.c initializes hinting.lcd_filter to FT_LCD_FILTER_DEFAULT (1)");

static inline bool is_subpixel_aa(wui_tk_font_aa_mode aa) {
    return aa >= WUI_TK_FONT_AA_RGB && aa <= WUI_TK_FONT_AA_VBGR;
}

int wui_tk_font_ft_load_flags(const wui_tk_font_session *session) {
    wui_tk_font_hint_style style = session ? session->hinting.current_style : WUI_TK_FONT_HINT_AUTO;
    wui_tk_font_aa_mode aa = session ? session->hinting.current_aa : WUI_TK_FONT_AA_AUTO;
    int hint = style == WUI_TK_FONT_HINT_NONE ? FT_LOAD_NO_HINTING : 0;
    if (aa == WUI_TK_FONT_AA_MONO) {
        return hint | FT_LOAD_TARGET_MONO | FT_LOAD_MONOCHROME;
    }
    if (style == WUI_TK_FONT_HINT_SLIGHT) {
        return hint | FT_LOAD_TARGET_LIGHT;
    }
    switch (aa) {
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

FT_Render_Mode wui_tk_font_ft_render_mode(const wui_tk_font_session *session) {
    wui_tk_font_aa_mode aa = session ? session->hinting.current_aa : WUI_TK_FONT_AA_AUTO;
    switch (aa) {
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

uint8_t wui_tk_raster_hint_key(const wui_tk_font_session *session) {
    wui_tk_font_hint_style style = session ? session->hinting.current_style : WUI_TK_FONT_HINT_AUTO;
    wui_tk_font_aa_mode aa = session ? session->hinting.current_aa : WUI_TK_FONT_AA_AUTO;
    return (uint8_t)((unsigned)style | ((unsigned)aa << 4));
}

static void fontconfig_query_hinting(wui_tk_font_session *session,
                                     wui_tk_font_hint_style *style,
                                     wui_tk_font_aa_mode *aa) {
    *style = WUI_TK_FONT_HINT_SLIGHT;
    *aa = WUI_TK_FONT_AA_GRAYSCALE;
#ifdef WUI_TK_HAVE_FC_DLOPEN
    if (!session || !wui_tk_ft_fc_pin(session)) {
        return;
    }
    const wui_tk_fc_api *fc = wui_tk_fc_get();
    FcConfig *cfg = wui_tk_ft_fc_config(session);
    if (!fc || !cfg) {
        wui_tk_ft_fc_unpin(session);
        return;
    }
    wui_tk_ft_fc_query_lock();
    FcPattern *pat = fc->FcPatternCreate();
    FcPattern *match = NULL;
    if (pat) {
        fc->FcPatternAddString(pat, "family", (const FcChar8 *)"monospace");
        match = wui_tk_ft_fc_font_match(cfg, pat);
        fc->FcPatternDestroy(pat);
    }
    if (!match) {
        wui_tk_ft_fc_query_unlock();
        wui_tk_ft_fc_unpin(session);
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
    wui_tk_ft_fc_unpin(session);

    switch (filter) {
    case WUI_TK_FC_LCD_NONE:
        session->hinting.lcd_filter = (int)FT_LCD_FILTER_NONE;
        break;
    case WUI_TK_FC_LCD_LIGHT:
        session->hinting.lcd_filter = (int)FT_LCD_FILTER_LIGHT;
        break;
    case WUI_TK_FC_LCD_LEGACY:
        session->hinting.lcd_filter = (int)FT_LCD_FILTER_LEGACY;
        break;
    default:
        session->hinting.lcd_filter = (int)FT_LCD_FILTER_DEFAULT;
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
#else
    (void)session;
#endif
}

static void resolve_hinting(wui_tk_font_session *session) {
    if (!session) {
        return;
    }
    struct wui_tk_ft_session *ft = wui_tk_ft_session_get(session);
    wui_tk_ft_tls_slot *ts = wui_tk_ft_tls_find(session->id);
    bool ft_live = (ts && ts->ft_lib) ||
                   (ft && (wui_tk_ft_configured_faces_count(ft) > 0 ||
                           atomic_load_explicit(&ft->fc_ready, memory_order_relaxed)));
    if (!ft_live) {
        return;
    }
    if (session->hinting.current_style != WUI_TK_FONT_HINT_AUTO &&
        session->hinting.current_aa != WUI_TK_FONT_AA_AUTO) {
        return;
    }
    wui_tk_font_hint_style style;
    wui_tk_font_aa_mode aa;
    fontconfig_query_hinting(session, &style, &aa);
    if (session->hinting.current_style == WUI_TK_FONT_HINT_AUTO) {
        session->hinting.current_style = style;
    }
    if (session->hinting.current_aa == WUI_TK_FONT_AA_AUTO) {
        session->hinting.current_aa = aa;
    }
}

void wui_tk_font_hinting_init_library(const wui_tk_font_session *session, FT_Library lib) {
    if (session && lib && is_subpixel_aa(session->hinting.current_aa)) {
        FT_Library_SetLcdFilter(lib, (FT_LcdFilter)session->hinting.lcd_filter);
    }
}

void wui_tk_ft_apply_hinting(wui_tk_font_session *session) {
    if (!session) {
        return;
    }
    resolve_hinting(session);
    wui_tk_ft_tls_slot *ts = wui_tk_ft_tls_find(session->id);
    if (ts) {
        wui_tk_ft_raster_cache_clear(ts);
        int flags = wui_tk_font_ft_load_flags(session);
        if (ts->ft_lib) {
            wui_tk_font_hinting_init_library(session, ts->ft_lib);
        }
        for (int i = 0; i < ts->num_faces; i++) {
            for (int s = 0; s < WUI_TK_FONT_VARIANT_COUNT; s++) {
                if (ts->faces[i].hb[s]) {
                    hb_ft_font_set_load_flags(ts->faces[i].hb[s], flags);
                }
            }
        }
    }
    struct wui_tk_ft_session *ft = wui_tk_ft_session_get(session);
    if (ft) {
        atomic_fetch_add_explicit(&ft->sync_epoch, 1u, memory_order_release);
    }
    wui_tk_font_bump_generation(session);
}

void wui_tk_font_global_set_hint_style(wui_tk_font_session *session,
                                       wui_tk_font_hint_style style) {
    if (!session) {
        return;
    }
    session->hinting.current_style = style;
    wui_tk_ft_apply_hinting(session);
}

void wui_tk_font_global_set_aa_mode(wui_tk_font_session *session,
                                    wui_tk_font_aa_mode aa) {
    if (!session) {
        return;
    }
    session->hinting.current_aa = aa;
    wui_tk_ft_apply_hinting(session);
}

bool wui_tk_font_hinting_has_auto_axis(const wui_tk_font_session *session) {
    if (!session) {
        return true;
    }
    return session->hinting.current_style == WUI_TK_FONT_HINT_AUTO ||
           session->hinting.current_aa == WUI_TK_FONT_AA_AUTO;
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
