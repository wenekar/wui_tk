/* Shared dlopen-ed Fontconfig loader and thread-safe refcounting for FreeType modules. */

#ifndef WUI_TK_FONT_INTERNAL_FC_DL_H
#define WUI_TK_FONT_INTERNAL_FC_DL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if !defined(_WIN32) && !defined(WUI_TK_USE_CORETEXT) && !defined(WUI_TK_USE_DIRECTWRITE)
#  define WUI_TK_HAVE_FC_DLOPEN 1
#endif

#ifdef WUI_TK_HAVE_FC_DLOPEN

typedef struct FcConfig FcConfig;
typedef struct FcPattern FcPattern;
typedef struct FcCharSet FcCharSet;
typedef struct FcObjectSet FcObjectSet;
typedef struct FcBlanks FcBlanks;
typedef unsigned char FcChar8;
typedef unsigned int FcChar32;
typedef int FcBool;
typedef int FcResult;

typedef struct FcFontSet {
    int nfont;
    int sfont;
    FcPattern **fonts;
} FcFontSet;

enum {
    WUI_TK_FC_FALSE = 0,
    WUI_TK_FC_TRUE = 1,
    WUI_TK_FC_MATCH_PATTERN = 0,
    WUI_TK_FC_RESULT_MATCH = 0,
    WUI_TK_FC_RESULT_NO_MATCH = 1,
    WUI_TK_FC_RGBA_UNKNOWN = 0,
    WUI_TK_FC_RGBA_RGB = 1,
    WUI_TK_FC_RGBA_BGR = 2,
    WUI_TK_FC_RGBA_VRGB = 3,
    WUI_TK_FC_RGBA_VBGR = 4,
    WUI_TK_FC_RGBA_NONE = 5,
    WUI_TK_FC_WEIGHT_REGULAR = 80,
    WUI_TK_FC_WEIGHT_DEMIBOLD = 180,
    WUI_TK_FC_WEIGHT_BOLD = 200,
    WUI_TK_FC_SLANT_ROMAN = 0,
    WUI_TK_FC_SLANT_ITALIC = 100,
    WUI_TK_FC_SLANT_OBLIQUE = 110,
    WUI_TK_FC_HINT_NONE = 0,
    WUI_TK_FC_HINT_SLIGHT = 1,
    WUI_TK_FC_HINT_MEDIUM = 2,
    WUI_TK_FC_HINT_FULL = 3,
    WUI_TK_FC_LCD_NONE = 0,
    WUI_TK_FC_LCD_DEFAULT = 1,
    WUI_TK_FC_LCD_LIGHT = 2,
    WUI_TK_FC_LCD_LEGACY = 3,
    WUI_TK_FC_SET_APPLICATION = 1
};

#define WUI_TK_FC_CHARSET_MAP_SIZE 8u
#define WUI_TK_FC_CHARSET_DONE ((FcChar32)-1)

typedef struct wui_tk_fc_api {
    void *lib;
    FcBool (*FcInit)(void);
    void (*FcFini)(void);
    FcConfig *(*FcInitLoadConfigAndFonts)(void);
    FcConfig *(*FcConfigReference)(FcConfig *);
    void (*FcConfigDestroy)(FcConfig *);
    FcBool (*FcConfigAppFontAddDir)(FcConfig *, const FcChar8 *);
    FcBool (*FcConfigAppFontAddFile)(FcConfig *, const FcChar8 *);
    FcFontSet *(*FcConfigGetFonts)(FcConfig *, int);
    FcPattern *(*FcPatternCreate)(void);
    void (*FcPatternDestroy)(FcPattern *);
    FcPattern *(*FcNameParse)(const FcChar8 *);
    FcBool (*FcPatternAddString)(FcPattern *, const char *, const FcChar8 *);
    FcBool (*FcPatternAddInteger)(FcPattern *, const char *, int);
    FcBool (*FcPatternAddCharSet)(FcPattern *, const char *, const FcCharSet *);
    int (*FcPatternGetString)(const FcPattern *, const char *, int, FcChar8 **);
    int (*FcPatternGetInteger)(const FcPattern *, const char *, int, int *);
    int (*FcPatternGetBool)(const FcPattern *, const char *, int, FcBool *);
    int (*FcPatternGetCharSet)(const FcPattern *, const char *, int, FcCharSet **);
    FcBool (*FcConfigSubstitute)(FcConfig *, FcPattern *, int);
    void (*FcDefaultSubstitute)(FcPattern *);
    FcPattern *(*FcFontMatch)(FcConfig *, FcPattern *, FcResult *);
    FcFontSet *(*FcFontSort)(FcConfig *, FcPattern *, FcBool, FcCharSet **, FcResult *);
    FcFontSet *(*FcFontList)(FcConfig *, FcPattern *, FcObjectSet *);
    void (*FcFontSetDestroy)(FcFontSet *);
    FcObjectSet *(*FcObjectSetCreate)(void);
    FcBool (*FcObjectSetAdd)(FcObjectSet *, const char *);
    void (*FcObjectSetDestroy)(FcObjectSet *);
    FcCharSet *(*FcCharSetCreate)(void);
    void (*FcCharSetDestroy)(FcCharSet *);
    FcBool (*FcCharSetAddChar)(FcCharSet *, FcChar32);
    FcBool (*FcCharSetHasChar)(const FcCharSet *, FcChar32);
    FcChar32 (*FcCharSetFirstPage)(const FcCharSet *, FcChar32[WUI_TK_FC_CHARSET_MAP_SIZE], FcChar32 *);
    FcChar32 (*FcCharSetNextPage)(const FcCharSet *, FcChar32[WUI_TK_FC_CHARSET_MAP_SIZE], FcChar32 *);
    FcPattern *(*FcFreeTypeQuery)(const FcChar8 *, unsigned int, FcBlanks *, int *);
} wui_tk_fc_api;

/* Returns the loaded Fontconfig dispatch table while a reference is retained, or NULL. */
const wui_tk_fc_api *wui_tk_fc_get(void);

/* Increments the Fontconfig active reference count and calls FcInit() on 0->1. */
bool wui_tk_fc_retain(void);

/* Decrements the Fontconfig active reference count and calls FcFini() and dlclose() on 1->0. */
void wui_tk_fc_release_ref(void);

/* Acquires a reference to the current FcConfig via FcConfigReference(NULL) while retaining a ref. */
FcConfig *wui_tk_fc_acquire_config(void);

/* Destroys cfg and releases the matching Fontconfig ref. */
void wui_tk_fc_release_config(FcConfig *cfg);

/* Serializes Fontconfig queries across threads (Fontconfig is not thread-safe). */
void wui_tk_fc_query_lock(void);
void wui_tk_fc_query_unlock(void);

#endif /* WUI_TK_HAVE_FC_DLOPEN */

#endif /* WUI_TK_FONT_INTERNAL_FC_DL_H */
