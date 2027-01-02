/* CoreText cell-font backend for macOS. */

#if defined(__APPLE__) && defined(WUI_TK_USE_CORETEXT)

#import <CoreText/CoreText.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>

#include "font/internal/backend.h"
#include "font/internal/cell_font.h"
#include "font/internal/ct_fit.h"
#include "font/internal/glyph.h"
#include "font/internal/layout.h"
#include "font/internal/session.h"
#include "font/internal/shaping.h"

#include <wui_tk/platform.h>
#include <wui_tk/str.h>
#include <wui_tk/unicode.h>

#include <hb-ot.h>
#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#if defined(__aarch64__)
#  include <arm_neon.h>
#endif

static bool register_bundled_fonts(bool include_extras);

/* Process-level refcounted table for CoreText process-scoped font URL registrations. */
struct ct_url_ref {
    CFURLRef url;
    uint32_t refcount;
    bool owned_reg;
};

static pthread_mutex_t g_ct_url_mu = PTHREAD_MUTEX_INITIALIZER;
static struct ct_url_ref *g_ct_urls;
static size_t g_ct_url_count;
static size_t g_ct_url_cap;

/* Per-session CoreText state, lazily heap-allocated on session->ct. */
struct wui_tk_ct_session {
    pthread_mutex_t attached_lock;
    CFMutableArrayRef attached_urls;
    _Atomic unsigned render_options;
    bool observer_registered;
};

static struct wui_tk_ct_session *ct_session_get(const wui_tk_font_session *session) {
    /* Cast away const for AppleClang C11/Objective-C <stdatomic.h> compatibility. */
    return session
        ? atomic_load_explicit((_Atomic(struct wui_tk_ct_session *) *)&session->ct,
                               memory_order_acquire)
        : NULL;
}

static struct wui_tk_ct_session *ct_session_ensure(wui_tk_font_session *session) {
    if (!session) {
        return NULL;
    }
    struct wui_tk_ct_session *ct = atomic_load_explicit(&session->ct, memory_order_acquire);
    if (ct) {
        return ct;
    }
    wui_tk_font_mutex_lock(&session->backend_mu);
    ct = atomic_load_explicit(&session->ct, memory_order_relaxed);
    if (!ct) {
        ct = (struct wui_tk_ct_session *)calloc(1u, sizeof(*ct));
        if (ct) {
            pthread_mutex_init(&ct->attached_lock, NULL);
            atomic_init(&ct->render_options, 0u);
            atomic_store_explicit(&session->ct, ct, memory_order_release);
        }
    }
    wui_tk_font_mutex_unlock(&session->backend_mu);
    return ct;
}

static bool attached_urls_contain(CFMutableArrayRef list, CFURLRef url) {
    if (!list) {
        return false;
    }
    for (CFIndex i = 0; i < CFArrayGetCount(list); i++) {
        if (CFEqual((CFURLRef)CFArrayGetValueAtIndex(list, i), url)) {
            return true;
        }
    }
    return false;
}

static bool ct_global_url_retain(CFURLRef url) {
    pthread_mutex_lock(&g_ct_url_mu);
    for (size_t i = 0u; i < g_ct_url_count; i++) {
        if (CFEqual(g_ct_urls[i].url, url)) {
            g_ct_urls[i].refcount++;
            pthread_mutex_unlock(&g_ct_url_mu);
            return true;
        }
    }
    CFErrorRef error = NULL;
    bool ok = CTFontManagerRegisterFontsForURL(url, kCTFontManagerScopeProcess, &error);
    bool owned_reg = ok;
    if (!ok && error && CFErrorGetCode(error) == kCTFontManagerErrorAlreadyRegistered) {
        ok = true;
    }
    if (error) {
        CFRelease(error);
    }
    if (!ok) {
        pthread_mutex_unlock(&g_ct_url_mu);
        return false;
    }
    if (g_ct_url_count == g_ct_url_cap) {
        size_t cap = g_ct_url_cap ? g_ct_url_cap * 2u : 16u;
        struct ct_url_ref *grown = (struct ct_url_ref *)realloc(g_ct_urls, cap * sizeof(*grown));
        if (!grown) {
            if (owned_reg) {
                CFErrorRef uerr = NULL;
                CTFontManagerUnregisterFontsForURL(url, kCTFontManagerScopeProcess, &uerr);
                if (uerr) CFRelease(uerr);
            }
            pthread_mutex_unlock(&g_ct_url_mu);
            return false;
        }
        g_ct_urls = grown;
        g_ct_url_cap = cap;
    }
    g_ct_urls[g_ct_url_count++] = (struct ct_url_ref){
        .url = (CFURLRef)CFRetain(url),
        .refcount = 1u,
        .owned_reg = owned_reg
    };
    pthread_mutex_unlock(&g_ct_url_mu);
    return true;
}

static void ct_global_url_release(CFURLRef url) {
    pthread_mutex_lock(&g_ct_url_mu);
    for (size_t i = 0u; i < g_ct_url_count; i++) {
        if (CFEqual(g_ct_urls[i].url, url)) {
            if (--g_ct_urls[i].refcount == 0u) {
                if (g_ct_urls[i].owned_reg) {
                    CFErrorRef error = NULL;
                    CTFontManagerUnregisterFontsForURL(
                        g_ct_urls[i].url, kCTFontManagerScopeProcess, &error);
                    if (error) {
                        CFRelease(error);
                    }
                }
                CFRelease(g_ct_urls[i].url);
                g_ct_urls[i] = g_ct_urls[--g_ct_url_count];
                if (g_ct_url_count == 0u) {
                    free(g_ct_urls);
                    g_ct_urls = NULL;
                    g_ct_url_cap = 0u;
                }
            }
            break;
        }
    }
    pthread_mutex_unlock(&g_ct_url_mu);
}

static bool ct_session_attach_url_locked(struct wui_tk_ct_session *ct, CFURLRef url,
                                         bool *changed) {
    if (attached_urls_contain(ct->attached_urls, url)) {
        return true;
    }
    if (!ct_global_url_retain(url)) {
        return false;
    }
    if (!ct->attached_urls) {
        ct->attached_urls = CFArrayCreateMutable(kCFAllocatorDefault, 0, &kCFTypeArrayCallBacks);
        if (!ct->attached_urls) {
            ct_global_url_release(url);
            return false;
        }
    }
    CFArrayAppendValue(ct->attached_urls, url);
    if (changed) {
        *changed = true;
    }
    return true;
}

wui_tk_status wui_tk_font_list_families(wui_tk_font_session *session,
                                      wui_tk_font_family_list *list) {
    (void)session;
    register_bundled_fonts(true);
    @autoreleasepool {
        CTFontCollectionRef collection =
            CTFontCollectionCreateFromAvailableFonts(NULL);
        if (!collection) {
            return WUI_TK_OK;
        }
        CFArrayRef families = CTFontCollectionCreateMatchingFontDescriptors(collection);
        CFRelease(collection);
        CFIndex total = families ? CFArrayGetCount(families) : 0;
        char **names = (char **)calloc((size_t)total + 1u, sizeof(*names));
        bool ok = names != NULL;
        NSMutableSet<NSString *> *seen = [NSMutableSet set];
        for (CFIndex i = 0; ok && i < total; i++) {
            CTFontDescriptorRef descriptor =
                (CTFontDescriptorRef)CFArrayGetValueAtIndex(families, i);
            CFStringRef family = (CFStringRef)CTFontDescriptorCopyAttribute(
                descriptor, kCTFontFamilyNameAttribute);
            if (!family) {
                continue;
            }
            NSString *ns_family = (__bridge NSString *)family;
            if ([seen containsObject:ns_family]) {
                CFRelease(family);
                continue;
            }
            [seen addObject:ns_family];
            const char *name = [ns_family UTF8String];
            names[list->count] = name ? strdup(name) : NULL;
            CFRelease(family);
            if (names[list->count]) ++list->count;
            else ok = false;
        }
        if (families) {
            CFRelease(families);
        }
        list->names = (const char *const *)names;
        return ok ? WUI_TK_OK : WUI_TK_ERR_OUT_OF_MEMORY;
    }
}

enum {
    CT_CASCADE_MAX = 64,
    CT_FB_FONTS_MAX = 512,
    CT_FB_FONT_NONE = 0xFFFFu,
    CT_FB_CACHE_SETS_BITS = 14,
    CT_FB_CACHE_SETS = (1 << CT_FB_CACHE_SETS_BITS),
    CT_FB_CACHE_WAYS = 2,
    CT_FB_CACHE_SIZE = CT_FB_CACHE_SETS * CT_FB_CACHE_WAYS,
    CT_SCRIPT_CACHE_BITS = 8,
    CT_SCRIPT_CACHE_SIZE = (1 << CT_SCRIPT_CACHE_BITS),
    CT_SCRIPT_CACHE_PROBES = 4
};

/* Packed 64-bit lock-free fallback cache entry:
 *   bits  0..20 (21): Unicode scalar [0, 0x10FFFF]
 *   bits 21..22 ( 2): wui_tk_font_variant [0, 3]
 *   bit  23     ( 1): populated entry marker
 *   bit  24     ( 1): negative miss marker
 *   bit  25     ( 1): color glyph font marker
 *   bits 26..37 (12): index into face->fb_fonts[]
 *   bits 38..53 (16): resolved CGGlyph
 */
#define CT_FB_VARIANT_SHIFT 21
#define CT_FB_VALID_BIT     (UINT64_C(1) << 23)
#define CT_FB_KEY_MASK      ((UINT64_C(1) << 24) - 1u)
#define CT_FB_MISS_BIT      (UINT64_C(1) << 24)
#define CT_FB_COLOR_BIT     (UINT64_C(1) << 25)
#define CT_FB_FONT_SHIFT    26
#define CT_FB_FONT_MASK     UINT64_C(0xFFF)
#define CT_FB_GID_SHIFT     38
#define CT_FB_GID_MASK      UINT64_C(0xFFFF)

/* Packed 64-bit lock-free per-script fallback font cache entry:
 *   bits  0..31 (32): hb_script_t tag
 *   bits 32..33 ( 2): wui_tk_font_variant [0, 3]
 *   bit  34     ( 1): populated entry marker
 *   bits 35..46 (12): index into face->fb_fonts[]
 */
#define CT_SC_VARIANT_SHIFT 32
#define CT_SC_VALID_BIT     (UINT64_C(1) << 34)
#define CT_SC_KEY_MASK      ((UINT64_C(1) << 35) - 1u)
#define CT_SC_FONT_SHIFT    35
#define CT_SC_FONT_MASK     UINT64_C(0xFFF)

typedef _Atomic uint64_t ct_fb_entry;

/* Unicode coverage bitmap backed by CFCharacterSetCreateBitmapRepresentation(). */
struct ct_cov {
    CFDataRef data;
    const uint8_t *planes[17];
};

struct ct_font_props {
    CTFontRef font;
    CGFontRef cg_font;
    _Atomic(struct ct_cov *) cov;
    _Atomic(CFDictionaryRef) ct_attrs;
    _Atomic(wui_tk_ct_metrics *) metrics;
    CGAffineTransform matrix;
    CGFloat font_size;
    bool matrix_identity;
    bool is_color;
    bool is_bold;
    bool is_last_resort;
};

struct ct_variant_data {
    _Atomic(CTFontRef) font;
    struct ct_font_props props;
    CGGlyph ascii_cg_gid[128];
    _Atomic(struct ct_cov *) cov;
    _Atomic(hb_font_t *) hb_font;
    hb_face_t *hb_face;
    uint16_t ascii_gid[128];
    _Atomic(CFDictionaryRef) ct_attrs;
    CTFontRef no_ot_font;
    CFDictionaryRef ct_attrs_no_ot;
    wui_tk_font_layout *ot_layout;
    uint64_t ot_sym_canon[128][2];
    uint32_t ot_fffd_si;
    bool ot_lig_ready;
    _Atomic uint8_t ascii_contained;
    int ascii_contained_cw;
    int ascii_contained_ch;
    int ascii_contained_base;
};

struct wui_tk_cell_font_handle {
    wui_tk_font_session *session;
    /* Non-owning alias of variants[WUI_TK_FONT_VARIANT_REGULAR].props.font. */
    CTFontRef regular;
    int pixel_size;
    bool monospace;
    bool low_density; /* At most one device pixel per logical pixel. */
    CGFloat scale;
    uint32_t serial;
    struct ct_variant_data variants[WUI_TK_FONT_VARIANT_COUNT];
    pthread_mutex_t style_lock;
    CFArrayRef cascade_descriptors;
    uint16_t cascade_fb_idx[CT_CASCADE_MAX];
    _Atomic CFIndex cascade_loaded;
    _Atomic bool cascade_exhausted;
    _Atomic(struct ct_font_props *) fb_fonts;
    uint32_t fb_font_count;
    _Atomic(ct_fb_entry *) fb_cache;
    _Atomic(ct_fb_entry *) script_cache;
    _Atomic uint16_t last_resort_fb_idx[WUI_TK_FONT_VARIANT_COUNT];
    pthread_mutex_t cascade_lock;
};

static void ct_cov_destroy(struct ct_cov *cov) {
    if (!cov) {
        return;
    }
    if (cov->data) {
        CFRelease(cov->data);
    }
    free(cov);
}

static void ct_init_font_props(struct ct_font_props *p, CTFontRef font) {
    CTFontSymbolicTraits traits = CTFontGetSymbolicTraits(font);
    p->font = font;
    atomic_init(&p->cov, NULL);
    atomic_init(&p->ct_attrs, NULL);
    atomic_init(&p->metrics, NULL);
    p->is_color = (traits & kCTFontTraitColorGlyphs) != 0;
    p->is_bold = (traits & kCTFontTraitBold) != 0;
    p->font_size = CTFontGetSize(font);
    p->matrix = CTFontGetMatrix(font);
    p->matrix_identity = CGAffineTransformIsIdentity(p->matrix);
    p->cg_font = p->is_color ? NULL : CTFontCopyGraphicsFont(font, NULL);
    CFStringRef ps = CTFontCopyPostScriptName(font);
    p->is_last_resort = ps && (CFEqual(ps, CFSTR("LastResort")) ||
                               CFEqual(ps, CFSTR(".LastResort")));
    if (ps) {
        CFRelease(ps);
    }
}

static void ct_font_props_release(struct ct_font_props *p) {
    CFDictionaryRef attrs = atomic_load_explicit(&p->ct_attrs, memory_order_relaxed);
    if (attrs) {
        CFRelease(attrs);
        atomic_store_explicit(&p->ct_attrs, NULL, memory_order_relaxed);
    }
    ct_cov_destroy(atomic_load_explicit(&p->cov, memory_order_relaxed));
    atomic_store_explicit(&p->cov, NULL, memory_order_relaxed);
    free(atomic_load_explicit(&p->metrics, memory_order_relaxed));
    atomic_store_explicit(&p->metrics, NULL, memory_order_relaxed);
    if (p->cg_font) {
        CGFontRelease(p->cg_font);
        p->cg_font = NULL;
    }
    if (p->font) {
        CFRelease(p->font);
        p->font = NULL;
    }
}

static void ct_init_variant_props(struct ct_variant_data *v, CTFontRef font) {
    ct_init_font_props(&v->props, font);
    UniChar chars[128];
    for (int i = 33; i < 127; i++) {
        chars[i] = (UniChar)i;
    }
    memset(v->ascii_cg_gid, 0, sizeof(v->ascii_cg_gid));
    (void)CTFontGetGlyphsForCharacters(font, chars + 33, v->ascii_cg_gid + 33, 127 - 33);
}

static struct ct_cov *ct_cov_build(CTFontRef font) {
    struct ct_cov *cov = (struct ct_cov *)calloc(1u, sizeof(*cov));
    if (!cov) {
        return NULL;
    }
    CFCharacterSetRef cs = CTFontCopyCharacterSet(font);
    if (!cs) {
        return cov;
    }
    CFDataRef bmp = CFCharacterSetCreateBitmapRepresentation(kCFAllocatorDefault, cs);
    CFRelease(cs);
    if (!bmp) {
        return cov;
    }
    const uint8_t *bytes = CFDataGetBytePtr(bmp);
    CFIndex len = CFDataGetLength(bmp);
    if (bytes && len >= 8192) {
        cov->planes[0] = bytes;
        CFIndex off = 8192;
        while (off + 1 + 8192 <= len) {
            uint8_t plane = bytes[off++];
            if (plane >= 1u && plane <= 16u) {
                cov->planes[plane] = bytes + off;
            }
            off += 8192;
        }
        cov->data = bmp;
    } else {
        CFRelease(bmp);
    }
    return cov;
}

static const struct ct_cov *ct_ensure_cov(struct ct_variant_data *v) {
    struct ct_cov *cov = atomic_load_explicit(&v->cov, memory_order_acquire);
    if (WUI_TK_EXPECT(cov != NULL, 1)) {
        return cov;
    }
    CTFontRef font = atomic_load_explicit(&v->font, memory_order_relaxed);
    if (!font) {
        return NULL;
    }
    cov = ct_cov_build(font);
    if (!cov) {
        return NULL;
    }
    struct ct_cov *expected = NULL;
    if (!atomic_compare_exchange_strong_explicit(&v->cov, &expected, cov,
            memory_order_release, memory_order_acquire)) {
        if (cov->data) {
            CFRelease(cov->data);
        }
        free(cov);
        cov = expected;
    }
    return cov;
}

static const struct ct_cov *ct_props_ensure_cov(struct ct_font_props *p) {
    struct ct_cov *cov = atomic_load_explicit(&p->cov, memory_order_acquire);
    if (WUI_TK_EXPECT(cov != NULL, 1)) {
        return cov;
    }
    if (!p->font) {
        return NULL;
    }
    cov = ct_cov_build(p->font);
    if (!cov) {
        return NULL;
    }
    struct ct_cov *expected = NULL;
    if (!atomic_compare_exchange_strong_explicit(&p->cov, &expected, cov,
            memory_order_release, memory_order_acquire)) {
        ct_cov_destroy(cov);
        cov = expected;
    }
    return cov;
}

static inline bool ct_cov_has(const struct ct_cov *cov, uint32_t cp) {
    if (!cov || cp > 0x10FFFFu) {
        return false;
    }
    const uint8_t *plane = cov->planes[cp >> 16];
    if (!plane) {
        return false;
    }
    uint32_t idx = cp & 0xFFFFu;
    return ((plane[idx >> 3] >> (idx & 7u)) & 1u) != 0u;
}

static _Atomic uint32_t ct_face_serial;

/* CT_NO_HINTING keeps the outlines and positions that macOS uses. */
enum { CT_NO_HINTING = 1, CT_SMOOTH = 2, CT_MONO = 4, CT_FIT_COLUMNS = 8 };

static unsigned ct_get_render_options(const wui_tk_font_session *session) {
    struct wui_tk_ct_session *ct = ct_session_get(session);
    return ct ? atomic_load_explicit(&ct->render_options, memory_order_relaxed) : 0u;
}

static void ct_set_render_options(wui_tk_font_session *session, unsigned mask, unsigned value) {
    struct wui_tk_ct_session *ct = ct_session_ensure(session);
    if (!ct) {
        return;
    }
    unsigned old = atomic_load_explicit(&ct->render_options, memory_order_relaxed);
    unsigned next;
    do {
        next = (old & ~mask) | value;
        if (next == old) {
            return;
        }
    } while (!atomic_compare_exchange_weak_explicit(&ct->render_options, &old, next,
                memory_order_relaxed, memory_order_relaxed));
    wui_tk_font_bump_generation(session);
}

void wui_tk_font_global_set_hint_style(wui_tk_font_session *session,
                                       wui_tk_font_hint_style style) {
    ct_set_render_options(session, CT_NO_HINTING | CT_FIT_COLUMNS,
                          style == WUI_TK_FONT_HINT_NONE ? CT_NO_HINTING :
                          style >= WUI_TK_FONT_HINT_MEDIUM ? CT_FIT_COLUMNS : 0u);
}

void wui_tk_font_global_set_aa_mode(wui_tk_font_session *session, wui_tk_font_aa_mode aa) {
    ct_set_render_options(session, CT_MONO, aa == WUI_TK_FONT_AA_MONO ? CT_MONO : 0u);
}

void wui_tk_font_set_smoothing(wui_tk_font_session *session, bool enabled) {
    ct_set_render_options(session, CT_SMOOTH, enabled ? CT_SMOOTH : 0u);
}

static void ct_configure_context_options(CGContextRef ctx, unsigned options, bool color) {
    bool aa = color || !(options & CT_MONO);
    bool smooth = aa && ((options & CT_SMOOTH) != 0u);
    CGContextSetAllowsFontSmoothing(ctx, true);
    CGContextSetShouldSmoothFonts(ctx, smooth);
    CGContextSetAllowsAntialiasing(ctx, aa);
    CGContextSetShouldAntialias(ctx, aa);
    CGContextSetAllowsFontSubpixelPositioning(ctx, true);
    CGContextSetShouldSubpixelPositionFonts(ctx, !(options & CT_MONO));
    CGContextSetAllowsFontSubpixelQuantization(ctx, true);
    CGContextSetShouldSubpixelQuantizeFonts(ctx, !(options & CT_NO_HINTING));
}

static CGRect ct_device_rect(CGRect r, CGFloat scale) {
    if (CGRectIsNull(r)) {
        return r;
    }
    return CGRectMake(r.origin.x * scale, r.origin.y * scale,
                      r.size.width * scale, r.size.height * scale);
}

static CTLineRef ct_line_with_attrs(CFDictionaryRef attrs, CFStringRef string) {
    if (!attrs || !string) {
        return NULL;
    }
    CFAttributedStringRef text = CFAttributedStringCreate(kCFAllocatorDefault, string, attrs);
    if (!text) {
        return NULL;
    }
    CTLineRef line = CTLineCreateWithAttributedString(text);
    CFRelease(text);
    return line;
}

static CTFontRef ct_make_no_ot_font(CTFontRef base) {
    int zero = 0;
    CFNumberRef n0 = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &zero);
    if (!n0) {
        return NULL;
    }
    CFStringRef tags[4] = { CFSTR("calt"), CFSTR("liga"), CFSTR("clig"), CFSTR("dlig") };
    const void *fk[2] = { kCTFontOpenTypeFeatureTag, kCTFontOpenTypeFeatureValue };
    const void *dicts[4] = { NULL, NULL, NULL, NULL };
    bool ok = true;
    for (int i = 0; i < 4; i++) {
        const void *fv[2] = { tags[i], n0 };
        dicts[i] = CFDictionaryCreate(kCFAllocatorDefault, fk, fv, 2,
            &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        if (!dicts[i]) {
            ok = false;
        }
    }
    CTFontRef out = NULL;
    if (ok) {
        CFArrayRef feat = CFArrayCreate(kCFAllocatorDefault, dicts, 4, &kCFTypeArrayCallBacks);
        if (feat) {
            const void *ak[1] = { kCTFontFeatureSettingsAttribute };
            const void *av[1] = { feat };
            CFDictionaryRef attrs = CFDictionaryCreate(kCFAllocatorDefault, ak, av, 1,
                &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
            if (attrs) {
                CTFontDescriptorRef desc = CTFontDescriptorCreateWithAttributes(attrs);
                if (desc) {
                    out = CTFontCreateCopyWithAttributes(base, 0.0, NULL, desc);
                    CFRelease(desc);
                }
                CFRelease(attrs);
            }
            CFRelease(feat);
        }
    }
    for (int i = 0; i < 4; i++) {
        if (dicts[i]) CFRelease(dicts[i]);
    }
    CFRelease(n0);
    return out;
}

static CFDictionaryRef ct_make_line_attrs(CTFontRef font) {
    if (!font) {
        return NULL;
    }
    const void *keys[2] = { kCTFontAttributeName, kCTForegroundColorFromContextAttributeName };
    const void *values[2] = { font, kCFBooleanTrue };
    return CFDictionaryCreate(kCFAllocatorDefault, keys, values, 2,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
}

static CFDictionaryRef ct_props_ensure_attrs(const struct ct_font_props *p) {
    if (!p || !p->font) {
        return NULL;
    }
    _Atomic(CFDictionaryRef) *slot = (_Atomic(CFDictionaryRef) *)&p->ct_attrs;
    CFDictionaryRef attrs = atomic_load_explicit(slot, memory_order_acquire);
    if (WUI_TK_EXPECT(attrs != NULL, 1)) {
        return attrs;
    }
    attrs = ct_make_line_attrs(p->font);
    if (!attrs) {
        return NULL;
    }
    CFDictionaryRef expected = NULL;
    if (!atomic_compare_exchange_strong_explicit(slot, &expected, attrs,
            memory_order_release, memory_order_acquire)) {
        CFRelease(attrs);
        attrs = expected;
    }
    return attrs;
}

static inline bool ct_cp_is_special_cluster(uint32_t cp) {
    if (cp < 0x20u || cp == 0x7Fu || (cp >= 0x80u && cp <= 0x9Fu) || cp == 0xADu) {
        return true;
    }
    /* Exclude BMP PUA (including Apple's U+F860..U+F862 transcoding hints). */
    if (cp >= 0xE000u && cp <= 0xF8FFu) {
        return true;
    }
    if (cp < 0x02B0u) {
        return false;
    }
    /* Exclude Hangul Jamo which compose across adjacent code points. */
    if ((cp >= 0x1100u && cp <= 0x11FFu) ||
        (cp >= 0xA960u && cp <= 0xA97Fu) ||
        (cp >= 0xD7B0u && cp <= 0xD7FFu)) {
        return true;
    }
    hb_unicode_general_category_t gc =
        hb_unicode_general_category(hb_unicode_funcs_get_default(), cp);
    return gc == HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK ||
           gc == HB_UNICODE_GENERAL_CATEGORY_SPACING_MARK ||
           gc == HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK ||
           gc == HB_UNICODE_GENERAL_CATEGORY_FORMAT ||
           gc == HB_UNICODE_GENERAL_CATEGORY_CONTROL ||
           gc == HB_UNICODE_GENERAL_CATEGORY_MODIFIER_LETTER ||
           gc == HB_UNICODE_GENERAL_CATEGORY_MODIFIER_SYMBOL;
}

static inline bool ct_cp_is_rtl_bidi(uint32_t cp) {
    return (cp >= 0x0590u && cp <= 0x08FFu) ||
           (cp >= 0xFB1Du && cp <= 0xFDFFu) ||
           (cp >= 0xFE70u && cp <= 0xFEFFu) ||
           (cp >= 0x10800u && cp <= 0x10FFFu) ||
           (cp >= 0x1E800u && cp <= 0x1EFFFu) ||
           cp == 0x200Fu ||
           (cp >= 0x202Au && cp <= 0x202Eu) ||
           (cp >= 0x2066u && cp <= 0x2069u);
}

static inline bool ct_vd_covers(const struct ct_variant_data *vd, const struct ct_cov *cov,
                                uint32_t cp) {
    if (cp < 128u) {
        return cp == (uint32_t)' ' || vd->ascii_cg_gid[cp] != 0;
    }
    return cov && ct_cov_has(cov, cp);
}

static CFStringRef ct_string_for_line(wui_tk_font_session *session,
                                      struct ct_variant_data *vd,
                                      const uint32_t *cps, int count,
                                      int *cell_map, int *cell_pos, int *cell_len,
                                      bool *cell_spec, bool *use_no_ot,
                                      bool *has_special_out, bool *has_non_bmp_out) {
    UniChar chars[WUI_TK_FONT_RUN_MAX * WUI_TK_GRAPHEME_MAX_LEN * 2];
    int used = 0;
    if (count < 1 || count > WUI_TK_FONT_RUN_MAX) {
        return NULL;
    }
    const struct ct_cov *cov = vd ? ct_ensure_cov(vd) : NULL;
    const wui_tk_font_layout *ot_l = (vd && vd->ot_lig_ready) ? vd->ot_layout : NULL;
    bool no_ot_ok = use_no_ot && ot_l && vd->ct_attrs_no_ot && cov;
    bool prev_fc = false;
    uint32_t prev_si = 0u;
    bool has_special = false;
    bool has_non_bmp = false;

    for (int c = 0; c < count; c++) {
        int start_used = used;
        bool c_spec = wui_tk_grapheme_is_handle(cps[c]);
        uint32_t expanded[WUI_TK_GRAPHEME_MAX_LEN];
        int n = wui_tk_glyph_intern_expand(session, cps[c], expanded, WUI_TK_GRAPHEME_MAX_LEN);
        if (n < 1) {
            return NULL;
        }
        if (n > 1) {
            c_spec = true;
        }
        for (int i = 0; i < n; i++) {
            uint32_t cp = expanded[i];
            if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
                return NULL;
            }
            bool spec = ct_cp_is_special_cluster(cp);
            if (spec) {
                c_spec = true;
            }
            if (no_ot_ok) {
                if (ct_vd_covers(vd, cov, cp)) {
                    uint32_t e = wui_tk_font_layout_entry(ot_l, cp);
                    enum wui_tk_layout_role role = wui_tk_font_layout_entry_role(e);
                    uint32_t si = wui_tk_font_layout_entry_cp(e);
                    if (role == WUI_TK_LAYOUT_NEUTRAL || si == vd->ot_fffd_si) {
                        prev_fc = false;
                    } else if (si < 128u) {
                        if ((ot_l->trigger[si >> 6] >> (si & 63u)) & 1u) {
                            no_ot_ok = false;
                        } else if (prev_fc &&
                                   ((vd->ot_sym_canon[prev_si][si >> 6] >> (si & 63u)) & 1u)) {
                            no_ot_ok = false;
                        }
                        prev_fc = true;
                        prev_si = si;
                    } else {
                        no_ot_ok = false;
                    }
                } else if (!spec) {
                    prev_fc = false;
                }
            }
            if (cp > 0xFFFFu) {
                has_non_bmp = true;
                chars[used] = (UniChar)(0xD800u + ((cp - 0x10000u) >> 10));
                if (cell_map) cell_map[used] = c;
                used++;
                cp = 0xDC00u + ((cp - 0x10000u) & 0x3FFu);
            }
            chars[used] = (UniChar)cp;
            if (cell_map) cell_map[used] = c;
            used++;
        }
        if (c_spec) {
            has_special = true;
        }
        if (cell_pos) cell_pos[c] = start_used;
        if (cell_len) cell_len[c] = used - start_used;
        if (cell_spec) cell_spec[c] = c_spec;
    }
    if (use_no_ot) {
        *use_no_ot = no_ot_ok;
    }
    if (has_special_out) {
        *has_special_out = has_special;
    }
    if (has_non_bmp_out) {
        *has_non_bmp_out = has_non_bmp;
    }
    return CFStringCreateWithCharacters(kCFAllocatorDefault, chars, used);
}

static hb_blob_t *ct_reference_table(hb_face_t *face, hb_tag_t tag, void *ud) {
    (void)face;
    if (!tag) {
        return NULL;
    }
    CFDataRef data = CTFontCopyTable((CTFontRef)ud, (CTFontTableTag)tag,
                                     kCTFontTableOptionNoOptions);
    if (!data) {
        return NULL;
    }
    return hb_blob_create((const char *)CFDataGetBytePtr(data),
                          (unsigned)CFDataGetLength(data), HB_MEMORY_MODE_READONLY,
                          (void *)data, (hb_destroy_func_t)CFRelease);
}

static void copy_variations(CTFontRef font, hb_font_t *hb) {
    CFDictionaryRef vars = CTFontCopyVariation(font);
    if (!vars) {
        return;
    }
    CFIndex n = CFDictionaryGetCount(vars);
    if (n > 0 && n <= 64) {
        const void *keys[64], *values[64];
        hb_variation_t out[64];
        unsigned count = 0u;
        CFDictionaryGetKeysAndValues(vars, keys, values);
        for (CFIndex i = 0; i < n; i++) {
            int64_t tag = 0;
            double value = 0.0;
            if (CFNumberGetValue((CFNumberRef)keys[i], kCFNumberSInt64Type, &tag) &&
                CFNumberGetValue((CFNumberRef)values[i], kCFNumberDoubleType, &value)) {
                out[count++] = (hb_variation_t){ (hb_tag_t)tag, (float)value };
            }
        }
        hb_font_set_variations(hb, out, count);
    }
    CFRelease(vars);
}

static void ct_open_hb(wui_tk_cell_font_handle *face, wui_tk_font_variant variant,
                       CTFontRef font) {
    struct ct_variant_data *v = &face->variants[variant];
    hb_face_t *hb_face = hb_face_create_for_tables(ct_reference_table,
        (void *)CFRetain(font), (hb_destroy_func_t)CFRelease);
    hb_face_set_upem(hb_face, CTFontGetUnitsPerEm(font));
    hb_face_make_immutable(hb_face);
    hb_font_t *hb = hb_font_create(hb_face);
    int scale = (int)lround(v->props.font_size * face->scale * 64.0);
    hb_font_set_scale(hb, scale, scale);
    copy_variations(font, hb);
    hb_font_make_immutable(hb);
    memset(v->ascii_gid, 0, sizeof(v->ascii_gid));
    for (uint32_t cp = 0u; cp < 128u; cp++) {
        hb_codepoint_t nominal = 0u;
        if (hb_font_get_nominal_glyph(hb, cp, &nominal) && nominal <= UINT16_MAX) {
            v->ascii_gid[cp] = (uint16_t)nominal;
        }
    }
    v->hb_face = hb_face;
    atomic_store_explicit(&v->hb_font, hb, memory_order_release);
}

static bool bundled_regular_done;
static bool bundled_extras_done;
static pthread_mutex_t bundled_lock = PTHREAD_MUTEX_INITIALIZER;

static bool is_extra_style_font(NSString *filename) {
    NSString *stem = filename.stringByDeletingPathExtension.lowercaseString;
    return [stem rangeOfString:@"bold"].location != NSNotFound ||
           [stem rangeOfString:@"italic"].location != NSNotFound ||
           [stem rangeOfString:@"oblique"].location != NSNotFound;
}

static void register_urls(CFArrayRef urls) {
    if (!urls || !CFArrayGetCount(urls)) {
        return;
    }
    CTFontManagerRegisterFontURLs(urls, kCTFontManagerScopeProcess, true,
        ^bool(CFArrayRef errors, bool done) {
            (void)done;
            for (CFIndex i = 0; errors && i < CFArrayGetCount(errors); i++) {
                CFErrorRef error = (CFErrorRef)CFArrayGetValueAtIndex(errors, i);
                CFStringRef description = CFErrorCopyDescription(error);
                if (description) {
                    NSLog(@"Unable to register bundled font: %@", description);
                    CFRelease(description);
                }
            }
            return true;
        });
}

static void register_font_dir(NSString *dir, bool include_extras) {
    if (!dir) {
        return;
    }
    @autoreleasepool {
        NSArray<NSString *> *files =
            [[NSFileManager defaultManager] contentsOfDirectoryAtPath:dir error:nil];
        if (!files) {
            return;
        }
        CFMutableArrayRef regular_urls = CFArrayCreateMutable(kCFAllocatorDefault, 0,
            &kCFTypeArrayCallBacks);
        CFMutableArrayRef extra_urls = CFArrayCreateMutable(kCFAllocatorDefault, 0,
            &kCFTypeArrayCallBacks);
        if (!regular_urls || !extra_urls) {
            if (regular_urls) CFRelease(regular_urls);
            if (extra_urls) CFRelease(extra_urls);
            return;
        }
        for (NSString *f in files) {
            NSString *ext = f.pathExtension.lowercaseString;
            if (![ext isEqualToString:@"ttf"] && ![ext isEqualToString:@"otf"] &&
                ![ext isEqualToString:@"ttc"] && ![ext isEqualToString:@"dfont"]) {
                continue;
            }
            NSURL *url = [NSURL fileURLWithPath:[dir stringByAppendingPathComponent:f]];
            if (is_extra_style_font(f)) {
                CFArrayAppendValue(extra_urls, (__bridge CFURLRef)url);
            } else {
                CFArrayAppendValue(regular_urls, (__bridge CFURLRef)url);
            }
        }
        bool styled_only = CFArrayGetCount(regular_urls) == 0;
        if (!bundled_regular_done) {
            register_urls(styled_only ? extra_urls : regular_urls);
        }
        if (include_extras && !styled_only) {
            register_urls(extra_urls);
        }
        CFRelease(regular_urls);
        CFRelease(extra_urls);
    }
}

static bool register_bundled_fonts(bool include_extras) {
    pthread_mutex_lock(&bundled_lock);
    bool pending = include_extras ? !bundled_extras_done : !bundled_regular_done;
    if (pending) {
        char resources[PATH_MAX];
        if (wui_tk_platform_resource_dir(resources, sizeof(resources)) == 0) {
            register_font_dir([[NSString stringWithUTF8String:resources]
                               stringByAppendingPathComponent:@"fonts"], include_extras);
        } else {
            char app_fonts[WUI_TK_APP_IDENTITY_PATH_MAX];
            if (wui_tk_app_identity_data_path(wui_tk_app_identity_current(), app_fonts,
                                              sizeof(app_fonts), "fonts")) {
                register_font_dir([NSString stringWithUTF8String:app_fonts],
                                  include_extras);
            }
        }
        bundled_regular_done = true;
        if (include_extras) {
            bundled_extras_done = true;
        }
    }
    pthread_mutex_unlock(&bundled_lock);
    return pending;
}

static CTFontRef create_style_copy(CTFontRef base, CTFontSymbolicTraits traits) {
    if (!base) {
        return NULL;
    }
    CTFontRef copy = CTFontCreateCopyWithSymbolicTraits(base, 0.0, NULL, traits, traits);
    if (copy) {
        return copy;
    }
    if ((traits & kCTFontTraitBold) && (traits & kCTFontTraitItalic)) {
        CTFontRef bold = CTFontCreateCopyWithSymbolicTraits(base, 0.0, NULL,
            kCTFontTraitBold, kCTFontTraitBold);
        CTFontRef target = bold ? bold : base;
        CGAffineTransform shear = CGAffineTransformMake(1, 0, tan(12.0 * M_PI / 180.0), 1, 0, 0);
        CTFontRef sheared = CTFontCreateCopyWithAttributes(target, 0.0, &shear, NULL);
        if (bold) CFRelease(bold);
        if (sheared) return sheared;
    }
    if (traits & kCTFontTraitItalic) {
        CGAffineTransform shear = CGAffineTransformMake(1, 0, tan(12.0 * M_PI / 180.0), 1, 0, 0);
        return CTFontCreateCopyWithAttributes(base, 0.0, &shear, NULL);
    }
    return (CTFontRef)CFRetain(base);
}

static void normalize_name(const char *src, char *dst, size_t cap) {
    size_t n = 0u;
    for (; *src && n + 1u < cap; src++) {
        if (*src >= 'a' && *src <= 'z') {
            dst[n++] = *src;
        } else if (*src >= 'A' && *src <= 'Z') {
            dst[n++] = (char)(*src + ('a' - 'A'));
        } else if (*src >= '0' && *src <= '9') {
            dst[n++] = *src;
        }
    }
    dst[n] = '\0';
}

static bool ct_font_name_matches(CTFontRef font, const char *want) {
    char w[128];
    normalize_name(want, w, sizeof(w));
    if (!w[0]) {
        return true;
    }

    CFStringRef names[] = {
        CTFontCopyPostScriptName(font),
        CTFontCopyFamilyName(font),
        CTFontCopyFullName(font),
        CTFontCopyDisplayName(font)
    };
    bool ok = false;
    for (size_t i = 0u; i < sizeof(names) / sizeof(names[0]); i++) {
        char buf[256], norm[128];
        if (names[i] &&
            CFStringGetCString(names[i], buf, sizeof(buf), kCFStringEncodingUTF8)) {
            normalize_name(buf, norm, sizeof(norm));
            if (strcmp(norm, w) == 0) {
                ok = true;
            }
        }
        if (names[i]) {
            CFRelease(names[i]);
        }
    }
    return ok;
}

static CTFontRef ct_font_from_descriptor(CFStringRef name, CFStringRef attribute, CGFloat size) {
    const void *keys[] = { attribute };
    const void *values[] = { name };
    CFDictionaryRef attrs = CFDictionaryCreate(kCFAllocatorDefault, keys, values, 1,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    if (!attrs) return NULL;
    CTFontDescriptorRef query = CTFontDescriptorCreateWithAttributes(attrs);
    CFRelease(attrs);
    if (!query) return NULL;
    CTFontDescriptorRef match = CTFontDescriptorCreateMatchingFontDescriptor(query, NULL);
    CFRelease(query);
    if (!match) return NULL;
    CTFontRef font = CTFontCreateWithFontDescriptor(match, size, NULL);
    CFRelease(match);
    return font;
}

static CTFontRef ct_match_named_font(const char *name, const char *norm, CGFloat pt) {
    CTFontRef font = NULL;
    if (strcmp(norm, "sfmono") == 0) {
        CTFontRef ui = CTFontCreateUIFontForLanguage(kCTFontUIFontUserFixedPitch, pt, NULL);
        if (ui && ct_font_name_matches(ui, name)) {
            font = ui;
        } else if (ui) {
            CFRelease(ui);
        }
    }
    if (!font) {
        CFStringRef cf_name = CFStringCreateWithCString(kCFAllocatorDefault, name, kCFStringEncodingUTF8);
        if (cf_name) {
            font = ct_font_from_descriptor(cf_name, kCTFontNameAttribute, pt);
            if (!font) {
                font = ct_font_from_descriptor(cf_name, kCTFontFamilyNameAttribute, pt);
            }
            CFRelease(cf_name);
        }
    }
    return font;
}

static CTFontRef ct_load_base_font(const wui_tk_font_session *session,
                                   const char *family_list, CGFloat pt) {
    char copy[256];
    strncpy(copy, (family_list && family_list[0]) ? family_list : wui_tk_font_get_family(session),
            sizeof(copy) - 1u);
    copy[sizeof(copy) - 1u] = '\0';

    char *saveptr = NULL;
    for (char *name = strtok_r(copy, ",", &saveptr); name; name = strtok_r(NULL, ",", &saveptr)) {
        while (*name == ' ') name++;
        char *end = name + strlen(name) - 1;
        while (end > name && *end == ' ') *end-- = '\0';
        if (!*name) {
            continue;
        }

        char norm[128];
        normalize_name(name, norm, sizeof(norm));

        CTFontRef font = ct_match_named_font(name, norm, pt);
        if (!font && register_bundled_fonts(false)) {
            font = ct_match_named_font(name, norm, pt);
        }
        if (!font && register_bundled_fonts(true)) {
            font = ct_match_named_font(name, norm, pt);
        }
        if (font) {
            return font;
        }
    }

    CTFontRef sys = CTFontCreateUIFontForLanguage(kCTFontUIFontUserFixedPitch, pt, NULL);
    if (sys) {
        return sys;
    }

    return CTFontCreateWithName(CFSTR("Menlo"), pt, NULL);
}

static wui_tk_cell_font_handle *ct_face_open(wui_tk_font_session *session,
                                             const wui_tk_font_instance_desc *desc) {
    if (!session || !desc) {
        return NULL;
    }
    wui_tk_font_size size = wui_tk_font_size_resolve(session, desc->size);
    int pt = size.pt;
    int pixel_size = wui_tk_font_size_px(session, desc->size);

    CTFontRef base = ct_load_base_font(session, desc->family_list, (CGFloat)pt);
    if (!base) {
        return NULL;
    }

    wui_tk_cell_font_handle *face = (wui_tk_cell_font_handle *)calloc(1u, sizeof(*face));
    if (!face) {
        CFRelease(base);
        return NULL;
    }

    face->session = session;
    face->regular = base;
    face->pixel_size = pixel_size;
    face->monospace = !desc->proportional;
    face->low_density = size.scale_120 <= 120u;
    face->scale = (CGFloat)pixel_size / (CGFloat)pt;
    face->serial = atomic_fetch_add_explicit(&ct_face_serial, 1u, memory_order_relaxed) + 1u;
    for (int i = 0; i < WUI_TK_FONT_VARIANT_COUNT; i++) {
        atomic_init(&face->variants[i].font, NULL);
        atomic_init(&face->variants[i].cov, NULL);
        atomic_init(&face->variants[i].hb_font, NULL);
        atomic_init(&face->variants[i].ct_attrs, NULL);
        atomic_init(&face->last_resort_fb_idx[i], CT_FB_FONT_NONE);
    }
    ct_init_variant_props(&face->variants[WUI_TK_FONT_VARIANT_REGULAR], base);
    atomic_store_explicit(&face->variants[WUI_TK_FONT_VARIANT_REGULAR].font,
                          base, memory_order_release);
    for (int i = 0; i < CT_CASCADE_MAX; i++) {
        face->cascade_fb_idx[i] = CT_FB_FONT_NONE;
    }
    atomic_init(&face->cascade_loaded, 0);
    atomic_init(&face->cascade_exhausted, false);
    atomic_init(&face->fb_fonts, NULL);
    atomic_init(&face->fb_cache, NULL);
    atomic_init(&face->script_cache, NULL);
    pthread_mutex_init(&face->style_lock, NULL);
    pthread_mutex_init(&face->cascade_lock, NULL);
    return face;
}

static void ct_face_close(wui_tk_cell_font_handle *face) {
    if (!face) {
        return;
    }
    for (int i = 0; i < WUI_TK_FONT_VARIANT_COUNT; i++) {
        struct ct_variant_data *v = &face->variants[i];
        CFDictionaryRef attrs = atomic_load_explicit(&v->ct_attrs, memory_order_relaxed);
        if (attrs) {
            CFRelease(attrs);
        }
        if (v->ct_attrs_no_ot) {
            CFRelease(v->ct_attrs_no_ot);
        }
        if (v->no_ot_font) {
            CFRelease(v->no_ot_font);
        }
        wui_tk_font_layout_free(v->ot_layout);
        if (atomic_load_explicit(&v->font, memory_order_relaxed)) {
            ct_font_props_release(&v->props);
        }
        ct_cov_destroy(atomic_load_explicit(&v->cov, memory_order_relaxed));
        hb_font_t *hb = atomic_load_explicit(&v->hb_font, memory_order_relaxed);
        hb_font_destroy(hb);
        hb_face_destroy(v->hb_face);
    }
    if (face->cascade_descriptors) {
        CFRelease(face->cascade_descriptors);
    }
    struct ct_font_props *fb_fonts = atomic_load_explicit(&face->fb_fonts, memory_order_relaxed);
    if (fb_fonts) {
        for (uint32_t i = 0u; i < face->fb_font_count; i++) {
            ct_font_props_release(&fb_fonts[i]);
        }
        free(fb_fonts);
    }
    free(atomic_load_explicit(&face->fb_cache, memory_order_relaxed));
    free(atomic_load_explicit(&face->script_cache, memory_order_relaxed));
    pthread_mutex_destroy(&face->style_lock);
    pthread_mutex_destroy(&face->cascade_lock);
    free(face);
}

static bool ct_face_metrics(wui_tk_cell_font_handle *face, wui_tk_cell_metrics *out) {
    if (!face || !face->regular || !out) {
        return false;
    }

    CTFontRef f = face->regular;
    CGFloat ascent = CTFontGetAscent(f) * face->scale;
    CGFloat descent = CTFontGetDescent(f) * face->scale;
    CGFloat leading = CTFontGetLeading(f) * face->scale;

    UniChar m = face->monospace ? 'M' : '0';
    CGGlyph glyph = 0;
    CTFontGetGlyphsForCharacters(f, &m, &glyph, 1);

    CGSize adv = CGSizeZero;
    if (glyph) {
        CTFontGetAdvancesForGlyphs(f, kCTFontOrientationHorizontal, &glyph, &adv, 1);
    }
    int cell_w = (int)lround(adv.width * face->scale);
    if (cell_w <= 0) {
        UniChar fallback = face->monospace ? '0' : 'M';
        CGGlyph fallback_glyph = 0;
        CGSize fallback_advance = CGSizeZero;
        if (CTFontGetGlyphsForCharacters(f, &fallback, &fallback_glyph, 1) && fallback_glyph) {
            CTFontGetAdvancesForGlyphs(f, kCTFontOrientationHorizontal,
                                       &fallback_glyph, &fallback_advance, 1);
        }
        cell_w = (int)lround(fallback_advance.width * face->scale);
    }
    if (cell_w <= 0) {
        cell_w = 8;
    }

    int asc = (int)ceil(ascent);
    int desc = (int)ceil(descent);
    int lead = leading > 0.0 ? (int)ceil(leading) : 0;
    int cell_h = asc + desc + lead;
    if (cell_h <= 0) {
        cell_h = 16;
    }

    *out = (wui_tk_cell_metrics){
        .cell_w = cell_w,
        .cell_h = cell_h,
        .baseline = asc,
        .pixel_size = face->pixel_size,
        .ink_rows = cell_h
    };
    return true;
}

static struct ct_variant_data *ct_get_variant_locked(wui_tk_cell_font_handle *face,
                                                     wui_tk_font_variant variant) {
    struct ct_variant_data *v = &face->variants[variant];
    if (!atomic_load_explicit(&v->font, memory_order_relaxed)) {
        CTFontRef font = NULL;
        if (variant == WUI_TK_FONT_VARIANT_REGULAR) {
            font = (CTFontRef)CFRetain(face->regular);
        } else {
            register_bundled_fonts(true);
            CTFontSymbolicTraits traits = 0;
            if (variant & WUI_TK_FONT_VARIANT_BOLD) {
                traits |= kCTFontTraitBold;
            }
            if (variant & WUI_TK_FONT_VARIANT_ITALIC) {
                traits |= kCTFontTraitItalic;
            }
            font = create_style_copy(face->regular, traits);
            if (!font) {
                font = (CTFontRef)CFRetain(face->regular);
            }
        }
        ct_init_variant_props(v, font);
        atomic_store_explicit(&v->font, font, memory_order_release);
    }
    return v;
}

static struct ct_variant_data *ct_get_variant(wui_tk_cell_font_handle *face,
                                              wui_tk_font_variant variant) {
    if (!face) {
        return NULL;
    }
    struct ct_variant_data *v = &face->variants[variant];
    if (WUI_TK_EXPECT(atomic_load_explicit(&v->font, memory_order_acquire) != NULL, 1)) {
        return v;
    }
    pthread_mutex_lock(&face->style_lock);
    v = ct_get_variant_locked(face, variant);
    pthread_mutex_unlock(&face->style_lock);
    return v;
}

static hb_font_t *ct_ensure_hb(wui_tk_cell_font_handle *face, wui_tk_font_variant variant) {
    if (!face) {
        return NULL;
    }
    struct ct_variant_data *v = &face->variants[variant];
    hb_font_t *hb = atomic_load_explicit(&v->hb_font, memory_order_acquire);
    if (WUI_TK_EXPECT(hb != NULL, 1)) {
        return hb;
    }
    pthread_mutex_lock(&face->style_lock);
    hb = atomic_load_explicit(&v->hb_font, memory_order_relaxed);
    if (!hb) {
        struct ct_variant_data *ready = ct_get_variant_locked(face, variant);
        CTFontRef font = ready ? ready->props.font : NULL;
        if (font) {
            ct_open_hb(face, variant, font);
            hb = atomic_load_explicit(&v->hb_font, memory_order_relaxed);
        }
    }
    pthread_mutex_unlock(&face->style_lock);
    return hb;
}

static CFDictionaryRef ct_ensure_line_attrs(wui_tk_cell_font_handle *face,
                                            wui_tk_font_variant variant) {
    if (!face) {
        return NULL;
    }
    struct ct_variant_data *v = &face->variants[variant];
    CFDictionaryRef attrs = atomic_load_explicit(&v->ct_attrs, memory_order_acquire);
    if (WUI_TK_EXPECT(attrs != NULL, 1)) {
        return attrs;
    }
    pthread_mutex_lock(&face->style_lock);
    attrs = atomic_load_explicit(&v->ct_attrs, memory_order_relaxed);
    if (!attrs) {
        struct ct_variant_data *ready = ct_get_variant_locked(face, variant);
        CTFontRef font = ready ? ready->props.font : NULL;
        if (font) {
            attrs = ct_make_line_attrs(font);
            if (!v->hb_face) {
                ct_open_hb(face, variant, font);
            }
            if (v->hb_face && !v->props.is_color) {
                static const hb_tag_t feat_tags[5] = {
                    HB_TAG('c', 'a', 'l', 't'), HB_TAG('l', 'i', 'g', 'a'),
                    HB_TAG('c', 'l', 'i', 'g'), HB_TAG('d', 'l', 'i', 'g'),
                    HB_TAG_NONE
                };
                hb_set_t *lookups = hb_set_create();
                hb_ot_layout_collect_lookups(v->hb_face, HB_OT_TAG_GSUB,
                                             NULL, NULL, feat_tags, lookups);
                if (!hb_set_is_empty(lookups)) {
                    wui_tk_font_layout *ot_l = wui_tk_font_layout_build(v->hb_face);
                    if (ot_l && !ot_l->opaque && ot_l->ascii_links_valid) {
                        wui_tk_font_layout_pack_ascii(ot_l);
                        hb_unicode_funcs_t *uf = hb_unicode_funcs_get_default();
                        memset(v->ot_sym_canon, 0, sizeof(v->ot_sym_canon));
                        for (uint32_t a = 0u; a < 128u; a++) {
                            uint32_t ma = hb_unicode_mirroring(uf, a);
                            uint32_t ca1 = wui_tk_font_layout_entry_cp(ot_l->ascii[a]);
                            uint32_t ca2 = ma < 128u
                                ? wui_tk_font_layout_entry_cp(ot_l->ascii[ma]) : ca1;
                            for (uint32_t b = 0u; b < 128u; b++) {
                                uint32_t mb = hb_unicode_mirroring(uf, b);
                                uint32_t cb1 = wui_tk_font_layout_entry_cp(ot_l->ascii[b]);
                                uint32_t cb2 = mb < 128u
                                    ? wui_tk_font_layout_entry_cp(ot_l->ascii[mb]) : cb1;
                                if (wui_tk_font_layout_ascii_linked(ot_l, ca1, cb1) ||
                                    wui_tk_font_layout_ascii_linked(ot_l, cb1, ca1) ||
                                    wui_tk_font_layout_ascii_linked(ot_l, ca1, cb2) ||
                                    wui_tk_font_layout_ascii_linked(ot_l, cb2, ca1) ||
                                    wui_tk_font_layout_ascii_linked(ot_l, ca2, cb1) ||
                                    wui_tk_font_layout_ascii_linked(ot_l, cb1, ca2) ||
                                    wui_tk_font_layout_ascii_linked(ot_l, ca2, cb2) ||
                                    wui_tk_font_layout_ascii_linked(ot_l, cb2, ca2)) {
                                    v->ot_sym_canon[ca1][cb1 >> 6] |= UINT64_C(1) << (cb1 & 63u);
                                }
                            }
                        }
                        v->ot_fffd_si = UINT32_MAX;
                        uint32_t e_fffd = wui_tk_font_layout_entry(ot_l, 0xFFFDu);
                        uint32_t si = wui_tk_font_layout_entry_cp(e_fffd);
                        if (wui_tk_font_layout_entry_role(e_fffd) < WUI_TK_LAYOUT_INPUT &&
                            si < WUI_TK_LAYOUT_PAIR_CPS &&
                            !((ot_l->trigger[si >> 6] >> (si & 63u)) & 1u)) {
                            uint64_t any = 0u;
                            for (int w = 0; w < WUI_TK_LAYOUT_PAIR_CPS / 64; w++) {
                                any |= ot_l->pairs[si][w] | ot_l->chain_pairs[si][w];
                            }
                            for (unsigned k = 0u; !any && k < WUI_TK_LAYOUT_PAIR_CPS; k++) {
                                any |= ((ot_l->pairs[k][si >> 6] |
                                         ot_l->chain_pairs[k][si >> 6]) >> (si & 63u)) & 1u;
                            }
                            if (!any) {
                                v->ot_fffd_si = si;
                            }
                        }
                        v->ot_layout = ot_l;
                        v->no_ot_font = ct_make_no_ot_font(font);
                        if (v->no_ot_font) {
                            v->ct_attrs_no_ot = ct_make_line_attrs(v->no_ot_font);
                        }
                        v->ot_lig_ready = (v->ct_attrs_no_ot != NULL);
                    } else {
                        wui_tk_font_layout_free(ot_l);
                    }
                }
                hb_set_destroy(lookups);
            }
            if (attrs) {
                atomic_store_explicit(&v->ct_attrs, attrs, memory_order_release);
            }
        }
    }
    pthread_mutex_unlock(&face->style_lock);
    return attrs;
}

struct ct_scratch {
    uint8_t *pixels;
    CGContextRef context;
    size_t row_bytes;
    int width;
    int height;
    unsigned applied_options;
    bool color;
    bool options_valid;
};

enum { CT_GID_SCRATCH_CACHE = 16 };

static _Thread_local struct ct_scratch ct_gray_scratch;
static _Thread_local struct ct_scratch ct_color_scratch;
static _Thread_local struct ct_scratch ct_bounds_gray_scratch;
static _Thread_local struct ct_scratch ct_bounds_color_scratch;
static _Thread_local struct ct_scratch ct_gid_scratches[CT_GID_SCRATCH_CACHE];
static _Thread_local uint32_t ct_gid_scratch_next;
static _Thread_local uint32_t ct_fb_victim;

enum { CT_LR_GLYPH_CACHE = 8 };

struct ct_lr_glyph {
    uint8_t *alpha;
    uint64_t *masks;
    size_t alpha_cap;
    size_t mask_cap;
    uint32_t serial;
    uint16_t gid;
    uint16_t style;
    uint16_t width;
    uint16_t height;
    uint16_t mask_words;
    int16_t x_offset;
    int16_t advance;
    uint8_t phase;
    uint8_t options;
    int cell_w;
    int cell_h;
    int baseline;
    int ink_rows;
    bool valid;
};

static _Thread_local struct ct_lr_glyph ct_lr_glyphs[CT_LR_GLYPH_CACHE];
static _Thread_local uint32_t ct_lr_next;

static void ct_worker_destroy(void);

static pthread_key_t ct_worker_key;
static pthread_once_t ct_worker_key_once = PTHREAD_ONCE_INIT;

static void ct_thread_exit_cleanup(void *val) {
    (void)val;
    ct_worker_destroy();
}

static void ct_init_worker_key(void) {
    pthread_key_create(&ct_worker_key, ct_thread_exit_cleanup);
}

static void ct_ensure_worker_cleanup(void) {
    pthread_once(&ct_worker_key_once, ct_init_worker_key);
    if (!pthread_getspecific(ct_worker_key)) {
        pthread_setspecific(ct_worker_key, (void *)1);
    }
}

static CGContextRef ct_scratch_get(struct ct_scratch *scratch,
                                   const wui_tk_font_session *session,
                                   bool color, int width, int height,
                                   size_t *row_bytes) {
    ct_ensure_worker_cleanup();
    if (width <= 0 || height <= 0) {
        return NULL;
    }
    int cap_w = (width == 1 && height == 1) ? 1 : 64;
    while (cap_w < width && cap_w <= INT_MAX / 2) {
        cap_w *= 2;
    }
    size_t bpp = color ? 4u : 1u;
    if (!scratch->context || scratch->height != height || scratch->width < width ||
        scratch->color != color) {
        if (scratch->context) CGContextRelease(scratch->context);
        free(scratch->pixels);
        memset(scratch, 0, sizeof(*scratch));
        scratch->width = cap_w;
        scratch->height = height;
        scratch->color = color;
        scratch->row_bytes = ((size_t)cap_w * bpp + 15u) & ~(size_t)15u;
        scratch->pixels = (uint8_t *)calloc(scratch->row_bytes, (size_t)height);
        if (!scratch->pixels) {
            memset(scratch, 0, sizeof(*scratch));
            return NULL;
        }
        CGColorSpaceRef space = color ? CGColorSpaceCreateWithName(kCGColorSpaceSRGB) : NULL;
        scratch->context = CGBitmapContextCreate(scratch->pixels, (size_t)cap_w, (size_t)height, 8,
            scratch->row_bytes, space,
            color ? (kCGBitmapByteOrder32Host | (CGBitmapInfo)kCGImageAlphaPremultipliedFirst)
                  : (CGBitmapInfo)kCGImageAlphaOnly);
        if (space) CGColorSpaceRelease(space);
        if (!scratch->context) {
            free(scratch->pixels);
            memset(scratch, 0, sizeof(*scratch));
            return NULL;
        }
        if (color) {
            CGContextSetRGBFillColor(scratch->context, 1.0, 1.0, 1.0, 1.0);
        } else {
            CGContextSetGrayFillColor(scratch->context, 1.0, 1.0);
        }
        scratch->options_valid = false;
    }
    /* Apply render options to the base graphics state before saving so
     * CGContextRestoreGState() keeps them cached across glyphs. */
    unsigned options = ct_get_render_options(session);
    if (!scratch->options_valid || scratch->applied_options != options) {
        ct_configure_context_options(scratch->context, options, color);
        scratch->applied_options = options;
        scratch->options_valid = true;
    }
    *row_bytes = scratch->row_bytes;
    CGContextSaveGState(scratch->context);
    CGContextSetTextMatrix(scratch->context, CGAffineTransformIdentity);
    size_t clear_bytes = (size_t)width * bpp;
    if (clear_bytes == scratch->row_bytes) {
        memset(scratch->pixels, 0, scratch->row_bytes * (size_t)height);
    } else {
        for (int y = 0; y < height; y++) {
            memset(scratch->pixels + (size_t)y * scratch->row_bytes, 0, clear_bytes);
        }
    }
    return scratch->context;
}

static struct ct_scratch *ct_gid_scratch_pick(int height) {
    struct ct_scratch *empty = NULL;
    for (int i = 0; i < CT_GID_SCRATCH_CACHE; i++) {
        if (ct_gid_scratches[i].context && ct_gid_scratches[i].height == height) {
            return &ct_gid_scratches[i];
        }
        if (!empty && !ct_gid_scratches[i].context) {
            empty = &ct_gid_scratches[i];
        }
    }
    return empty ? empty
                 : &ct_gid_scratches[ct_gid_scratch_next++ & (CT_GID_SCRATCH_CACHE - 1u)];
}

static void ct_scratch_put(struct ct_scratch *scratch) {
    CGContextRestoreGState(scratch->context);
}

static void ct_scratch_destroy(struct ct_scratch *scratch) {
    if (scratch->context) CGContextRelease(scratch->context);
    free(scratch->pixels);
    memset(scratch, 0, sizeof(*scratch));
}

static void ct_draw_single_glyph(CGContextRef ctx, CTFontRef font,
                                 const struct ct_font_props *props, CGGlyph gid) {
    CGPoint pos = CGPointZero;
    if (props) {
        if (!props->is_color && props->cg_font) {
            CGContextSetFont(ctx, props->cg_font);
            CGContextSetFontSize(ctx, props->font_size);
            if (!props->matrix_identity) {
                CGContextSetTextMatrix(ctx, props->matrix);
            }
            CGContextShowGlyphsAtPositions(ctx, &gid, &pos, 1);
            return;
        }
        CTFontDrawGlyphs(font, &gid, &pos, 1, ctx);
        return;
    }
    if (!(CTFontGetSymbolicTraits(font) & kCTFontTraitColorGlyphs)) {
        CGFontRef cg = CTFontCopyGraphicsFont(font, NULL);
        if (cg) {
            CGAffineTransform mat = CTFontGetMatrix(font);
            CGContextSetFont(ctx, cg);
            CGContextSetFontSize(ctx, CTFontGetSize(font));
            if (!CGAffineTransformIsIdentity(mat)) {
                CGContextSetTextMatrix(ctx, mat);
            }
            CGContextShowGlyphsAtPositions(ctx, &gid, &pos, 1);
            CGFontRelease(cg);
            return;
        }
    }
    CTFontDrawGlyphs(font, &gid, &pos, 1, ctx);
}

static void ct_configure_synthetic_bold_size(CGContextRef ctx, CGFloat font_size, CGFloat scale) {
    CGContextSetTextDrawingMode(ctx, kCGTextFillStroke);
    CGContextSetLineWidth(ctx, fmax(0.5 / scale, font_size * 0.04));
}

static void ct_copy_ink_rows(wui_tk_glyph *out, const uint8_t *pixels,
                             size_t row_bytes, int span, int rows, bool color) {
#if defined(__aarch64__)
    static const uint8_t k_bit_mask[16] = {
        1u, 2u, 4u, 8u, 16u, 32u, 64u, 128u,
        1u, 2u, 4u, 8u, 16u, 32u, 64u, 128u
    };
    const uint8x16_t bit_mask16 = vld1q_u8(k_bit_mask);
    const uint8x8_t bit_mask8 = vget_low_u8(bit_mask16);
    const uint8x16_t zero16 = vdupq_n_u8(0u);
    const uint8x8_t zero8 = vdup_n_u8(0u);
    if (color) {
        for (int y = 0; y < rows; y++) {
            const uint8_t *src_b = pixels + (size_t)y * row_bytes;
            uint32_t *dst_c = out->color + (size_t)y * (size_t)span;
            memcpy(dst_c, src_b, (size_t)span * sizeof(uint32_t));
            uint64_t *rm = wui_tk_glyph_mask(out, y);
            int x = 0;
            for (; x + 16 <= span; x += 16) {
                uint8x16x4_t bgra = vld4q_u8(src_b + (size_t)x * 4u);
                uint8x16_t bits = vandq_u8(vcgtq_u8(bgra.val[3], zero16), bit_mask16);
                uint16_t m16 = (uint16_t)vaddv_u8(vget_low_u8(bits)) |
                               ((uint16_t)vaddv_u8(vget_high_u8(bits)) << 8);
                rm[x >> 6] |= (uint64_t)m16 << (x & 63);
            }
            for (; x + 8 <= span; x += 8) {
                uint8x8x4_t bgra = vld4_u8(src_b + (size_t)x * 4u);
                uint8_t m8 = vaddv_u8(vand_u8(vcgt_u8(bgra.val[3], zero8), bit_mask8));
                rm[x >> 6] |= (uint64_t)m8 << (x & 63);
            }
            for (; x < span; x++) {
                if (dst_c[x] >> 24) {
                    rm[x >> 6] |= UINT64_C(1) << (x & 63);
                }
            }
        }
    } else {
        for (int y = 0; y < rows; y++) {
            const uint8_t *src = pixels + (size_t)y * row_bytes;
            uint8_t *dst = out->alpha[y];
            uint64_t *rm = wui_tk_glyph_mask(out, y);
            int x = 0;
            for (; x + 16 <= span; x += 16) {
                uint8x16_t v = vld1q_u8(src + x);
                vst1q_u8(dst + x, v);
                uint8x16_t bits = vandq_u8(vcgtq_u8(v, zero16), bit_mask16);
                uint16_t m16 = (uint16_t)vaddv_u8(vget_low_u8(bits)) |
                               ((uint16_t)vaddv_u8(vget_high_u8(bits)) << 8);
                rm[x >> 6] |= (uint64_t)m16 << (x & 63);
            }
            for (; x + 8 <= span; x += 8) {
                uint8x8_t v = vld1_u8(src + x);
                vst1_u8(dst + x, v);
                uint8_t m8 = vaddv_u8(vand_u8(vcgt_u8(v, zero8), bit_mask8));
                rm[x >> 6] |= (uint64_t)m8 << (x & 63);
            }
            for (; x < span; x++) {
                uint8_t a = src[x];
                dst[x] = a;
                if (a) {
                    rm[x >> 6] |= UINT64_C(1) << (x & 63);
                }
            }
        }
    }
#else
    if (color) {
        for (int y = 0; y < rows; y++) {
            const uint32_t *src = (const uint32_t *)(pixels + (size_t)y * row_bytes);
            uint32_t *dst = out->color + (size_t)y * (size_t)span;
            memcpy(dst, src, (size_t)span * sizeof(uint32_t));
            uint64_t *rm = wui_tk_glyph_mask(out, y);
            for (int x = 0; x < span; x++) {
                if (src[x] >> 24) {
                    rm[x >> 6] |= UINT64_C(1) << (x & 63);
                }
            }
        }
    } else {
        for (int y = 0; y < rows; y++) {
            const uint8_t *src = pixels + (size_t)y * row_bytes;
            uint8_t *dst = out->alpha[y];
            memcpy(dst, src, (size_t)span);
            uint64_t *rm = wui_tk_glyph_mask(out, y);
            for (int x = 0; x < span; x++) {
                if (src[x]) {
                    rm[x >> 6] |= UINT64_C(1) << (x & 63);
                }
            }
        }
    }
#endif
}

/* Icon fonts place their glyphs in the private use areas. */
static inline bool ct_is_private_use(uint32_t cp) {
    return (cp >= 0xE000u && cp <= 0xF8FFu) || cp >= 0xF0000u;
}

/* Returns the shared metrics of the font of p in device pixels, or NULL if allocation fails. */
static const wui_tk_ct_metrics *ct_props_ensure_metrics(const struct ct_font_props *p, CGFloat scale) {
    _Atomic(wui_tk_ct_metrics *) *slot = (_Atomic(wui_tk_ct_metrics *) *)&p->metrics;
    wui_tk_ct_metrics *metrics = atomic_load_explicit(slot, memory_order_acquire);
    if (metrics) {
        return metrics;
    }
    metrics = malloc(sizeof(*metrics));
    if (!metrics) {
        return NULL;
    }
    wui_tk_ct_measure(p->font, scale, metrics);
    wui_tk_ct_metrics *expected = NULL;
    if (!atomic_compare_exchange_strong_explicit(slot, &expected, metrics,
            memory_order_release, memory_order_acquire)) {
        free(metrics);
        metrics = expected;
    }
    return metrics;
}

/* Returns the fitted outline of gid in device pixels, or NULL to draw the glyph as it is. Font
 * smoothing thickens glyphs only when Core Text draws them, so it takes precedence. */
static CGPathRef ct_create_fitted_path(const wui_tk_cell_font_handle *face, CTFontRef font,
                                       const struct ct_font_props *props, CGGlyph gid,
                                       uint8_t phase) {
    unsigned options = ct_get_render_options(face->session);
    if (!face->low_density || !props || props->is_color || props->is_last_resort ||
        (options & (CT_SMOOTH | CT_MONO | CT_NO_HINTING))) {
        return NULL;
    }
    const wui_tk_ct_metrics *metrics = ct_props_ensure_metrics(props, face->scale);
    if (!metrics) {
        return NULL;
    }
    CGSize advance = CGSizeZero;
    CTFontGetAdvancesForGlyphs(font, kCTFontOrientationHorizontal, &gid, &advance, 1);
    return wui_tk_ct_create_fitted_path(font, metrics, gid, face->scale, (CGFloat)phase * 0.25 * face->scale,
                                        round(advance.width * face->scale), options & CT_FIT_COLUMNS);
}

static bool ct_rasterize_ink(const wui_tk_font_session *session, CTFontRef font,
                             const struct ct_font_props *props,
                             CGGlyph gid, CTLineRef line, CGPathRef path,
                             CGRect bb, int advance, uint8_t phase, CGFloat units,
                             bool color, uint16_t style, const wui_tk_cell_metrics *m,
                             wui_tk_glyph *out) {
    int cols = m->cell_w * ((style & WUI_TK_FONT_STYLE_WIDE) ? 2 : 1);
    int rows = m->cell_h < wui_tk_glyph_rows(out) ? m->cell_h : wui_tk_glyph_rows(out);
    bool ok = false;
    if (cols <= 0 || rows <= 0 || CGRectIsNull(bb)) {
        goto done;
    }
    if (CGRectIsEmpty(bb)) {
        ok = wui_tk_glyph_prepare(out, (unsigned)cols, (unsigned)rows);
        goto done;
    }
    int left = (int)floor(CGRectGetMinX(bb));
    int above = (int)ceil(CGRectGetMaxY(bb));
    int ink_w = (int)ceil(CGRectGetMaxX(bb)) - left;
    int ink_h = above - (int)floor(CGRectGetMinY(bb));
    int limit = (m->ink_rows > 0 && m->ink_rows < rows) ? m->ink_rows : rows;
    double scale = (color || ink_h > limit) ? ((double)limit / (double)ink_h) : 1.0;
    int dst_x = left, dst_y = m->baseline - above;
    if (scale != 1.0 || color) {
        dst_x = (cols - (int)ceil((double)ink_w * scale)) / 2;
        dst_y = (rows - (int)ceil((double)ink_h * scale)) / 2;
    } else {
        if (dst_y < 0) dst_y = 0;
        if (dst_y + ink_h > rows) dst_y = rows - ink_h;
    }
    int span_l = dst_x < 0 ? dst_x : 0;
    int span_r = dst_x + (int)ceil((double)ink_w * scale);
    if (span_r < cols) span_r = cols;
    int max_span = 4 * cols > 60 ? 4 * cols : 60;
    if (span_r - span_l > max_span) {
        scale *= (double)max_span / (double)(span_r - span_l);
        dst_x = (cols - (int)ceil((double)ink_w * scale)) / 2;
        span_l = dst_x < 0 ? dst_x : 0;
        span_r = dst_x + (int)ceil((double)ink_w * scale);
        if (span_r < cols) span_r = cols;
        if (span_r - span_l > max_span) span_r = span_l + max_span;
    }
    int span = span_r - span_l;
    if (!wui_tk_glyph_prepare(out, (unsigned)span, (unsigned)rows) ||
        (color && !wui_tk_glyph_color_plane(out))) {
        goto done;
    }
    struct ct_scratch *scratch = color ? &ct_color_scratch : &ct_gray_scratch;
    size_t row_bytes = 0u;
    CGContextRef ctx = ct_scratch_get(scratch, session, color, span, rows, &row_bytes);
    if (!ctx) {
        goto done;
    }
    uint8_t *pixels = scratch->pixels;
    if (style & WUI_TK_FONT_STYLE_BOLD) {
        if (props) {
            if (!props->is_bold) {
                ct_configure_synthetic_bold_size(ctx, props->font_size, units);
            }
        } else {
            CTFontRef draw_font = font;
            if (!draw_font && line) {
                CFArrayRef line_runs = CTLineGetGlyphRuns(line);
                if (CFArrayGetCount(line_runs)) {
                    CTRunRef run = (CTRunRef)CFArrayGetValueAtIndex(line_runs, 0);
                    draw_font = (CTFontRef)CFDictionaryGetValue(
                        CTRunGetAttributes(run), kCTFontAttributeName);
                }
            }
            if (draw_font && !(CTFontGetSymbolicTraits(draw_font) & kCTFontTraitBold)) {
                ct_configure_synthetic_bold_size(ctx, CTFontGetSize(draw_font), units);
            }
        }
    }
    CGContextTranslateCTM(ctx, (dst_x - span_l) - left * scale,
                          scratch->height - dst_y - above * scale);
    if (path) {
        CGContextScaleCTM(ctx, scale, scale);
        CGContextAddPath(ctx, path);
        CGContextFillPath(ctx);
    } else {
        CGContextScaleCTM(ctx, scale * units, scale * units);
        if (phase) {
            CGContextTranslateCTM(ctx, phase * 0.25, 0);
        }
        if (line) {
            CGContextSetTextPosition(ctx, 0, 0);
            CTLineDraw(line, ctx);
        } else {
            ct_draw_single_glyph(ctx, font, props, gid);
        }
    }
    ct_scratch_put(scratch);
    out->x_offset = (int16_t)span_l;
    out->advance = (int16_t)advance;
    out->has_color = color ? 1u : 0u;
    ct_copy_ink_rows(out, pixels, row_bytes, span, rows, color);
    ok = true;
done:
    return ok;
}

static bool ct_rasterize_cluster(wui_tk_cell_font_handle *face,
                                 struct ct_variant_data *vd,
                                 wui_tk_font_variant variant,
                                 uint32_t cp, uint16_t style, uint8_t phase,
                                 const wui_tk_cell_metrics *m, wui_tk_glyph *out) {
    CFDictionaryRef base_attrs = ct_ensure_line_attrs(face, variant);
    if (!base_attrs) {
        return false;
    }
    bool use_no_ot = false;
    CFStringRef string = ct_string_for_line(face->session, vd, &cp, 1, NULL, NULL, NULL,
                                            NULL, &use_no_ot, NULL, NULL);
    if (!string) {
        return false;
    }
    CTLineRef line = ct_line_with_attrs(use_no_ot ? vd->ct_attrs_no_ot : base_attrs, string);
    CFRelease(string);
    if (!line) {
        return false;
    }
    bool color = false;
    CFArrayRef runs = CTLineGetGlyphRuns(line);
    for (CFIndex i = 0; i < CFArrayGetCount(runs); i++) {
        CTRunRef run = (CTRunRef)CFArrayGetValueAtIndex(runs, i);
        CTFontRef run_font = (CTFontRef)CFDictionaryGetValue(
            CTRunGetAttributes(run), kCTFontAttributeName);
        color |= (CTFontGetSymbolicTraits(run_font) & kCTFontTraitColorGlyphs) != 0;
    }
    struct ct_scratch *bounds_scratch = color ? &ct_bounds_color_scratch : &ct_bounds_gray_scratch;
    size_t row_bytes = 0u;
    CGContextRef bounds_context = ct_scratch_get(bounds_scratch, face->session, color, 1, 1, &row_bytes);
    if (!bounds_context) {
        CFRelease(line);
        return false;
    }
    CGRect bb = ct_device_rect(CTLineGetImageBounds(line, bounds_context), face->scale);
    ct_scratch_put(bounds_scratch);
    int advance = (int)lround(CTLineGetTypographicBounds(line, NULL, NULL, NULL) * face->scale);
    bool ok = ct_rasterize_ink(face->session, NULL, NULL, 0, line, NULL, bb, advance, phase,
                               face->scale, color, style, m, out);
    CFRelease(line);
    return ok;
}

struct ct_fb_result {
    const struct ct_font_props *props;
    CTFontRef font;
    CGGlyph gid;
    bool is_color;
    bool is_miss;
    bool owned_font;
};

static inline uint64_t ct_fb_key(uint32_t cp, wui_tk_font_variant variant) {
    return ((uint64_t)cp & UINT64_C(0x1FFFFF)) |
           ((uint64_t)variant << CT_FB_VARIANT_SHIFT) |
           CT_FB_VALID_BIT;
}

static inline uint32_t ct_fb_set_base(uint32_t cp, wui_tk_font_variant variant) {
    uint32_t h = (cp ^ ((uint32_t)variant << CT_FB_VARIANT_SHIFT)) * 2654435761u;
    return (h >> (32u - CT_FB_CACHE_SETS_BITS)) * CT_FB_CACHE_WAYS;
}

static ct_fb_entry *ct_fb_cache_ensure(wui_tk_cell_font_handle *face) {
    ct_fb_entry *cache = atomic_load_explicit(&face->fb_cache, memory_order_acquire);
    if (WUI_TK_EXPECT(cache != NULL, 1)) {
        return cache;
    }
    cache = (ct_fb_entry *)calloc(CT_FB_CACHE_SIZE, sizeof(*cache));
    if (!cache) {
        return NULL;
    }
    ct_fb_entry *expected = NULL;
    if (!atomic_compare_exchange_strong_explicit(&face->fb_cache, &expected, cache,
            memory_order_release, memory_order_acquire)) {
        free(cache);
        cache = expected;
    }
    return cache;
}

static void ct_fb_cache_store(wui_tk_cell_font_handle *face, uint64_t key,
                              uint32_t set_base, uint32_t font_idx, CGGlyph gid,
                              bool is_color, bool is_miss) {
    ct_fb_entry *cache = ct_fb_cache_ensure(face);
    if (!cache) {
        return;
    }
    uint64_t val = key
        | (is_miss ? CT_FB_MISS_BIT : 0u)
        | (is_color ? CT_FB_COLOR_BIT : 0u)
        | (((uint64_t)font_idx & CT_FB_FONT_MASK) << CT_FB_FONT_SHIFT)
        | (((uint64_t)gid & CT_FB_GID_MASK) << CT_FB_GID_SHIFT);
    uint64_t e0 = atomic_load_explicit(&cache[set_base], memory_order_relaxed);
    if (!(e0 & CT_FB_VALID_BIT) || (e0 & CT_FB_KEY_MASK) == key) {
        atomic_store_explicit(&cache[set_base], val, memory_order_release);
        return;
    }
    uint64_t e1 = atomic_load_explicit(&cache[set_base + 1u], memory_order_relaxed);
    if (!(e1 & CT_FB_VALID_BIT) || (e1 & CT_FB_KEY_MASK) == key) {
        atomic_store_explicit(&cache[set_base + 1u], val, memory_order_release);
        return;
    }
    uint32_t way = ct_fb_victim++ & 1u;
    atomic_store_explicit(&cache[set_base + way], val, memory_order_release);
}

static inline void ct_fb_unpack(wui_tk_cell_font_handle *face, uint64_t entry,
                                struct ct_fb_result *out) {
    out->is_miss = (entry & CT_FB_MISS_BIT) != 0u;
    out->is_color = (entry & CT_FB_COLOR_BIT) != 0u;
    out->owned_font = false;
    if (out->is_miss) {
        out->props = NULL;
        out->font = NULL;
        out->gid = 0;
        return;
    }
    uint32_t fidx = (uint32_t)((entry >> CT_FB_FONT_SHIFT) & CT_FB_FONT_MASK);
    const struct ct_font_props *fb_fonts =
        atomic_load_explicit(&face->fb_fonts, memory_order_acquire);
    out->props = &fb_fonts[fidx];
    out->font = out->props->font;
    out->gid = (CGGlyph)((entry >> CT_FB_GID_SHIFT) & CT_FB_GID_MASK);
}

/* Interns font into face->fb_fonts[] (fixed capacity, never reallocated) so lock-free
 * readers can borrow ct_font_props without CFRetain/CFRelease. Caller holds cascade_lock. */
static uint16_t ct_fb_intern_locked(wui_tk_cell_font_handle *face, CTFontRef font) {
    if (!font) {
        return CT_FB_FONT_NONE;
    }
    struct ct_font_props *fb_fonts = atomic_load_explicit(&face->fb_fonts, memory_order_relaxed);
    if (!fb_fonts) {
        fb_fonts = (struct ct_font_props *)calloc(CT_FB_FONTS_MAX, sizeof(*fb_fonts));
        if (!fb_fonts) {
            return CT_FB_FONT_NONE;
        }
        atomic_store_explicit(&face->fb_fonts, fb_fonts, memory_order_release);
    }
    for (uint32_t i = 0u; i < face->fb_font_count; i++) {
        if (fb_fonts[i].font == font || CFEqual(fb_fonts[i].font, font)) {
            return (uint16_t)i;
        }
    }
    if (face->fb_font_count >= CT_FB_FONTS_MAX) {
        return CT_FB_FONT_NONE;
    }
    uint32_t idx = face->fb_font_count;
    ct_init_font_props(&fb_fonts[idx], (CTFontRef)CFRetain(font));
    face->fb_font_count = idx + 1u;
    return (uint16_t)idx;
}

static bool ct_encode_utf16(uint32_t cp, UniChar chars[2], CFIndex *count) {
    if (cp <= 0xFFFFu) {
        if (cp >= 0xD800u && cp <= 0xDFFFu) {
            return false;
        }
        chars[0] = (UniChar)cp;
        *count = 1;
        return true;
    }
    if (cp <= 0x10FFFFu) {
        uint32_t value = cp - 0x10000u;
        chars[0] = (UniChar)(0xD800u + (value >> 10));
        chars[1] = (UniChar)(0xDC00u + (value & 0x3FFu));
        *count = 2;
        return true;
    }
    return false;
}

static ct_fb_entry *ct_script_cache_ensure(wui_tk_cell_font_handle *face) {
    ct_fb_entry *cache = atomic_load_explicit(&face->script_cache, memory_order_acquire);
    if (WUI_TK_EXPECT(cache != NULL, 1)) {
        return cache;
    }
    cache = (ct_fb_entry *)calloc(CT_SCRIPT_CACHE_SIZE, sizeof(*cache));
    if (!cache) {
        return NULL;
    }
    ct_fb_entry *expected = NULL;
    if (!atomic_compare_exchange_strong_explicit(&face->script_cache, &expected, cache,
            memory_order_release, memory_order_acquire)) {
        free(cache);
        cache = expected;
    }
    return cache;
}

static inline bool ct_script_cacheable(hb_script_t sc) {
    return sc != HB_SCRIPT_COMMON && sc != HB_SCRIPT_INHERITED &&
           sc != HB_SCRIPT_UNKNOWN && sc != HB_SCRIPT_LATIN &&
           sc != HB_SCRIPT_HAN && sc != HB_SCRIPT_GREEK &&
           sc != HB_SCRIPT_CYRILLIC && sc != HB_SCRIPT_INVALID;
}

static inline uint32_t ct_script_slot(hb_script_t sc, wui_tk_font_variant variant) {
    return (((uint32_t)sc ^ ((uint32_t)variant * 0x9E3779B9u)) * 2654435761u) >>
           (32u - CT_SCRIPT_CACHE_BITS);
}

static uint16_t ct_script_cache_lookup(wui_tk_cell_font_handle *face, hb_script_t sc,
                                       wui_tk_font_variant variant) {
    ct_fb_entry *cache = atomic_load_explicit(&face->script_cache, memory_order_acquire);
    if (!cache) {
        return CT_FB_FONT_NONE;
    }
    uint64_t key = (uint64_t)(uint32_t)sc |
                   ((uint64_t)variant << CT_SC_VARIANT_SHIFT) |
                   CT_SC_VALID_BIT;
    uint32_t base = ct_script_slot(sc, variant);
    for (uint32_t p = 0u; p < CT_SCRIPT_CACHE_PROBES; p++) {
        uint64_t e = atomic_load_explicit(
            &cache[(base + p) & (CT_SCRIPT_CACHE_SIZE - 1u)], memory_order_acquire);
        if ((e & CT_SC_KEY_MASK) == key) {
            return (uint16_t)((e >> CT_SC_FONT_SHIFT) & CT_SC_FONT_MASK);
        }
        if (!(e & CT_SC_VALID_BIT)) {
            break;
        }
    }
    return CT_FB_FONT_NONE;
}

static void ct_script_cache_store(wui_tk_cell_font_handle *face, hb_script_t sc,
                                  wui_tk_font_variant variant, uint16_t fidx) {
    ct_fb_entry *cache = ct_script_cache_ensure(face);
    if (!cache) {
        return;
    }
    uint64_t key = (uint64_t)(uint32_t)sc |
                   ((uint64_t)variant << CT_SC_VARIANT_SHIFT) |
                   CT_SC_VALID_BIT;
    uint64_t val = key | (((uint64_t)fidx & CT_SC_FONT_MASK) << CT_SC_FONT_SHIFT);
    uint32_t base = ct_script_slot(sc, variant);
    for (uint32_t p = 0u; p < CT_SCRIPT_CACHE_PROBES; p++) {
        uint32_t idx = (base + p) & (CT_SCRIPT_CACHE_SIZE - 1u);
        uint64_t e = atomic_load_explicit(&cache[idx], memory_order_relaxed);
        if (!(e & CT_SC_VALID_BIT) || (e & CT_SC_KEY_MASK) == key) {
            atomic_store_explicit(&cache[idx], val, memory_order_release);
            return;
        }
    }
}

static inline bool ct_is_unassigned_plane(uint32_t cp) {
    /* Formally unassigned Unicode ranges (Planes 4..13, unassigned tails of
     * Planes 1..3 and 14) resolve directly to LastResort on macOS. */
    return (cp >= 0x40000u && cp <= 0xDFFFFu) ||
           (cp >= 0xE0200u && cp <= 0xEFFFFu) ||
           (cp >= 0x1FC00u && cp <= 0x1FFFFu) ||
           (cp >= 0x2FA20u && cp <= 0x2FFFFu) ||
           (cp >= 0x33500u && cp <= 0x3FFFFu);
}

static bool ct_scan_cascade_range(wui_tk_cell_font_handle *face, CFIndex from, CFIndex to,
                                  uint32_t cp, const UniChar chars[2], CFIndex count,
                                  uint64_t key, uint32_t set_base,
                                  struct ct_fb_result *out) {
    if (from >= to) {
        return false;
    }
    struct ct_font_props *fb_fonts =
        atomic_load_explicit(&face->fb_fonts, memory_order_acquire);
    if (!fb_fonts) {
        return false;
    }
    for (CFIndex i = from; i < to; i++) {
        uint16_t fidx = face->cascade_fb_idx[i];
        if (fidx == CT_FB_FONT_NONE) {
            continue;
        }
        struct ct_font_props *fp = &fb_fonts[fidx];
        const struct ct_cov *cov = ct_props_ensure_cov(fp);
        if (cov && !ct_cov_has(cov, cp)) {
            continue;
        }
        CGGlyph gids[2] = { 0, 0 };
        if (CTFontGetGlyphsForCharacters(fp->font, chars, gids, count) && gids[0]) {
            ct_fb_cache_store(face, key, set_base, fidx, gids[0], fp->is_color, false);
            *out = (struct ct_fb_result){
                .props = fp, .font = fp->font, .gid = gids[0],
                .is_color = fp->is_color, .is_miss = false, .owned_font = false
            };
            return true;
        }
    }
    return false;
}

static void ct_resolve_fallback(wui_tk_cell_font_handle *face,
                                const struct ct_variant_data *vd,
                                wui_tk_font_variant variant,
                                uint32_t cp, const UniChar chars[2], CFIndex count,
                                struct ct_fb_result *out) {
    uint64_t key = ct_fb_key(cp, variant);
    uint32_t set_base = ct_fb_set_base(cp, variant);
    ct_fb_entry *cache = atomic_load_explicit(&face->fb_cache, memory_order_acquire);
    if (cache) {
        uint64_t e0 = atomic_load_explicit(&cache[set_base], memory_order_acquire);
        if ((e0 & CT_FB_KEY_MASK) == key) {
            ct_fb_unpack(face, e0, out);
            return;
        }
        uint64_t e1 = atomic_load_explicit(&cache[set_base + 1u], memory_order_acquire);
        if ((e1 & CT_FB_KEY_MASK) == key) {
            ct_fb_unpack(face, e1, out);
            return;
        }
    }

    /* Scan already-published cascade fonts lock-free. */
    CFIndex loaded = atomic_load_explicit(&face->cascade_loaded, memory_order_acquire);
    if (ct_scan_cascade_range(face, 0, loaded, cp, chars, count, key, set_base, out)) {
        return;
    }

    if (atomic_load_explicit(&face->cascade_exhausted, memory_order_acquire)) {
        /* Re-read cascade_loaded in case another thread finished publishing
         * remaining cascade entries while we scanned [0, loaded). */
        CFIndex final_loaded = atomic_load_explicit(&face->cascade_loaded, memory_order_acquire);
        if (ct_scan_cascade_range(face, loaded, final_loaded, cp, chars, count, key, set_base, out)) {
            return;
        }
    } else {
        uint16_t matched_idx = CT_FB_FONT_NONE;
        CGGlyph matched_gid = 0;
        pthread_mutex_lock(&face->cascade_lock);
        CFIndex cur = atomic_load_explicit(&face->cascade_loaded, memory_order_relaxed);
        struct ct_font_props *fb_fonts =
            atomic_load_explicit(&face->fb_fonts, memory_order_relaxed);
        for (CFIndex i = loaded; i < cur && fb_fonts; i++) {
            uint16_t fidx = face->cascade_fb_idx[i];
            if (fidx == CT_FB_FONT_NONE) {
                continue;
            }
            struct ct_font_props *fp = &fb_fonts[fidx];
            const struct ct_cov *cov = ct_props_ensure_cov(fp);
            if (cov && !ct_cov_has(cov, cp)) {
                continue;
            }
            CGGlyph gids[2] = { 0, 0 };
            if (CTFontGetGlyphsForCharacters(fp->font, chars, gids, count) && gids[0]) {
                matched_idx = fidx;
                matched_gid = gids[0];
                break;
            }
        }
        if (matched_idx == CT_FB_FONT_NONE) {
            if (!face->cascade_descriptors) {
                face->cascade_descriptors =
                    CTFontCopyDefaultCascadeListForLanguages(face->regular, NULL);
            }
            if (face->cascade_descriptors) {
                CFIndex total = CFArrayGetCount(face->cascade_descriptors);
                CGFloat reg_size = face->variants[WUI_TK_FONT_VARIANT_REGULAR].props.font_size;
                while (cur < total && cur < CT_CASCADE_MAX) {
                    CTFontDescriptorRef desc = (CTFontDescriptorRef)CFArrayGetValueAtIndex(
                        face->cascade_descriptors, cur);
                    CTFontRef fb = CTFontCreateWithFontDescriptor(desc, reg_size, NULL);
                    uint16_t fidx = ct_fb_intern_locked(face, fb);
                    if (fb) {
                        CFRelease(fb);
                    }
                    face->cascade_fb_idx[cur] = fidx;
                    cur++;
                    atomic_store_explicit(&face->cascade_loaded, cur, memory_order_release);
                    if (fidx != CT_FB_FONT_NONE) {
                        fb_fonts = atomic_load_explicit(&face->fb_fonts, memory_order_relaxed);
                        struct ct_font_props *fp = &fb_fonts[fidx];
                        const struct ct_cov *cov = ct_props_ensure_cov(fp);
                        if (cov && !ct_cov_has(cov, cp)) {
                            continue;
                        }
                        CGGlyph gids[2] = { 0, 0 };
                        if (CTFontGetGlyphsForCharacters(fp->font, chars, gids, count) &&
                            gids[0]) {
                            matched_idx = fidx;
                            matched_gid = gids[0];
                            break;
                        }
                    }
                }
                if (cur >= total || cur >= CT_CASCADE_MAX) {
                    atomic_store_explicit(&face->cascade_exhausted, true, memory_order_release);
                }
            } else {
                atomic_store_explicit(&face->cascade_exhausted, true, memory_order_release);
            }
        }
        pthread_mutex_unlock(&face->cascade_lock);
        if (matched_idx != CT_FB_FONT_NONE) {
            const struct ct_font_props *fp =
                &atomic_load_explicit(&face->fb_fonts, memory_order_acquire)[matched_idx];
            ct_fb_cache_store(face, key, set_base, matched_idx, matched_gid, fp->is_color, false);
            *out = (struct ct_fb_result){
                .props = fp, .font = fp->font, .gid = matched_gid,
                .is_color = fp->is_color, .is_miss = false, .owned_font = false
            };
            return;
        }
    }

    /* Direct LastResort fast path for formally unassigned Unicode planes once
     * LastResort has been discovered for this variant, avoiding XPC fontd IPC. */
    if (ct_is_unassigned_plane(cp)) {
        uint16_t lr_idx = atomic_load_explicit(&face->last_resort_fb_idx[variant],
                                               memory_order_acquire);
        if (lr_idx != CT_FB_FONT_NONE) {
            const struct ct_font_props *fp =
                &atomic_load_explicit(&face->fb_fonts, memory_order_acquire)[lr_idx];
            CGGlyph gids[2] = { 0, 0 };
            if (CTFontGetGlyphsForCharacters(fp->font, chars, gids, count) && gids[0]) {
                ct_fb_cache_store(face, key, set_base, lr_idx, gids[0], fp->is_color, false);
                *out = (struct ct_fb_result){
                    .props = fp, .font = fp->font, .gid = gids[0],
                    .is_color = fp->is_color, .is_miss = false, .owned_font = false
                };
                return;
            }
        }
    }

    /* Per-script fallback cache for non-cascade single-font scripts (Yi, Syriac,
     * NKo, Thaana, Vai, Balinese, Coptic, etc.) to avoid repeated fontd XPC IPC. */
    hb_script_t script = hb_unicode_script(hb_unicode_funcs_get_default(), cp);
    bool cacheable_script = ct_script_cacheable(script);
    if (cacheable_script) {
        uint16_t sc_idx = ct_script_cache_lookup(face, script, variant);
        if (sc_idx != CT_FB_FONT_NONE) {
            struct ct_font_props *fp =
                &atomic_load_explicit(&face->fb_fonts, memory_order_acquire)[sc_idx];
            const struct ct_cov *cov = ct_props_ensure_cov(fp);
            CGGlyph gids[2] = { 0, 0 };
            if ((!cov || ct_cov_has(cov, cp)) &&
                CTFontGetGlyphsForCharacters(fp->font, chars, gids, count) && gids[0]) {
                ct_fb_cache_store(face, key, set_base, sc_idx, gids[0], fp->is_color, false);
                *out = (struct ct_fb_result){
                    .props = fp, .font = fp->font, .gid = gids[0],
                    .is_color = fp->is_color, .is_miss = false, .owned_font = false
                };
                return;
            }
        }
    }

    UniChar copy[2] = { chars[0], count == 2 ? chars[1] : 0 };
    CFStringRef string = CFStringCreateWithCharacters(kCFAllocatorDefault, copy, count);
    if (!string) {
        *out = (struct ct_fb_result){ .is_miss = true };
        return;
    }
    CTFontRef matched = CTFontCreateForString(vd->props.font, string, CFRangeMake(0, count));
    CFRelease(string);
    CGGlyph gids[2] = { 0, 0 };
    if (!matched || !CTFontGetGlyphsForCharacters(matched, chars, gids, count) || !gids[0]) {
        if (matched) {
            CFRelease(matched);
        }
        ct_fb_cache_store(face, key, set_base, 0u, 0, false, true);
        *out = (struct ct_fb_result){ .is_miss = true };
        return;
    }

    pthread_mutex_lock(&face->cascade_lock);
    uint16_t fidx = ct_fb_intern_locked(face, matched);
    pthread_mutex_unlock(&face->cascade_lock);
    if (fidx != CT_FB_FONT_NONE) {
        CFRelease(matched);
        const struct ct_font_props *fp =
            &atomic_load_explicit(&face->fb_fonts, memory_order_acquire)[fidx];
        if (fp->is_last_resort) {
            atomic_store_explicit(&face->last_resort_fb_idx[variant], fidx, memory_order_release);
        } else if (cacheable_script) {
            ct_script_cache_store(face, script, variant, fidx);
        }
        ct_fb_cache_store(face, key, set_base, fidx, gids[0], fp->is_color, false);
        *out = (struct ct_fb_result){
            .props = fp, .font = fp->font, .gid = gids[0],
            .is_color = fp->is_color, .is_miss = false, .owned_font = false
        };
        return;
    }
    bool color = (CTFontGetSymbolicTraits(matched) & kCTFontTraitColorGlyphs) != 0;
    *out = (struct ct_fb_result){
        .props = NULL, .font = matched, .gid = gids[0],
        .is_color = color, .is_miss = false, .owned_font = true
    };
}

static bool ct_lr_cache_copy(const wui_tk_cell_font_handle *face, CGGlyph gid,
                             uint16_t style, uint8_t phase, unsigned options,
                             const wui_tk_cell_metrics *m, wui_tk_glyph *out) {
    for (int i = 0; i < CT_LR_GLYPH_CACHE; i++) {
        const struct ct_lr_glyph *e = &ct_lr_glyphs[i];
        if (e->valid && e->serial == face->serial && e->gid == gid &&
            e->style == style && e->phase == phase && e->options == (uint8_t)options &&
            e->cell_w == m->cell_w && e->cell_h == m->cell_h &&
            e->baseline == m->baseline && e->ink_rows == m->ink_rows) {
            if (!wui_tk_glyph_prepare(out, e->width, e->height)) {
                return false;
            }
            out->x_offset = e->x_offset;
            out->advance = e->advance;
            out->has_color = 0u;
            size_t mbytes = (size_t)e->height * (size_t)e->mask_words * sizeof(uint64_t);
            size_t abytes = (size_t)e->height * (size_t)e->width;
            memcpy(out->row_masks, e->masks, mbytes);
            memcpy(out->alpha[0], e->alpha, abytes);
            return true;
        }
    }
    return false;
}

static void ct_lr_cache_save(const wui_tk_cell_font_handle *face, CGGlyph gid,
                             uint16_t style, uint8_t phase, unsigned options,
                             const wui_tk_cell_metrics *m, const wui_tk_glyph *g) {
    if (!g || g->has_color || !g->width || !g->height || !g->alpha || !g->row_masks) {
        return;
    }
    ct_ensure_worker_cleanup();
    struct ct_lr_glyph *e = &ct_lr_glyphs[ct_lr_next++ & (CT_LR_GLYPH_CACHE - 1u)];
    size_t mbytes = (size_t)g->height * (size_t)g->mask_words * sizeof(uint64_t);
    size_t abytes = (size_t)g->height * (size_t)g->width;
    if (abytes > e->alpha_cap) {
        uint8_t *p = (uint8_t *)realloc(e->alpha, abytes);
        if (!p) {
            return;
        }
        e->alpha = p;
        e->alpha_cap = abytes;
    }
    if (mbytes > e->mask_cap) {
        uint64_t *p = (uint64_t *)realloc(e->masks, mbytes);
        if (!p) {
            return;
        }
        e->masks = p;
        e->mask_cap = mbytes;
    }
    memcpy(e->alpha, g->alpha[0], abytes);
    memcpy(e->masks, g->row_masks, mbytes);
    e->serial = face->serial;
    e->gid = gid;
    e->style = style;
    e->width = g->width;
    e->height = g->height;
    e->mask_words = g->mask_words;
    e->x_offset = g->x_offset;
    e->advance = g->advance;
    e->phase = phase;
    e->options = (uint8_t)options;
    e->cell_w = m->cell_w;
    e->cell_h = m->cell_h;
    e->baseline = m->baseline;
    e->ink_rows = m->ink_rows;
    e->valid = true;
}

static bool ct_rasterize_glyph(wui_tk_cell_font_handle *face, uint32_t cp, uint16_t style,
                               uint8_t phase, const wui_tk_cell_metrics *m,
                               wui_tk_glyph *out) {
    if (!face || !m || !out) {
        return false;
    }
    if (cp <= (uint32_t)' ') {
        return true;
    }
    wui_tk_font_variant variant = wui_tk_font_variant_of(style);
    struct ct_variant_data *vd = ct_get_variant(face, variant);
    if (!vd) {
        return false;
    }
    if (wui_tk_grapheme_is_handle(cp)) {
        return ct_rasterize_cluster(face, vd, variant, cp, style, phase, m, out);
    }

    const struct ct_font_props *props = NULL;
    CTFontRef matched = NULL;
    CGGlyph gid = 0;
    bool owned_font = false;

    if (WUI_TK_EXPECT(cp < 128u && vd->ascii_cg_gid[cp] != 0, 1)) {
        props = &vd->props;
        matched = vd->props.font;
        gid = vd->ascii_cg_gid[cp];
    } else {
        UniChar chars[2];
        CFIndex count = 0;
        if (!ct_encode_utf16(cp, chars, &count)) {
            return false;
        }
        CGGlyph gids[2] = { 0, 0 };
        const struct ct_cov *cov = ct_ensure_cov(vd);
        if ((!cov || ct_cov_has(cov, cp)) &&
            CTFontGetGlyphsForCharacters(vd->props.font, chars, gids, count) && gids[0]) {
            props = &vd->props;
            matched = vd->props.font;
            gid = gids[0];
        } else {
            struct ct_fb_result fb = {0};
            ct_resolve_fallback(face, vd, variant, cp, chars, count, &fb);
            if (fb.is_miss) {
                return false;
            }
            props = fb.props;
            matched = fb.font;
            gid = fb.gid;
            owned_font = fb.owned_font;
        }
    }

    bool cache_lr = props && props->is_last_resort && !props->is_color;
    unsigned options = cache_lr ? ct_get_render_options(face->session) : 0u;
    if (cache_lr && ct_lr_cache_copy(face, gid, style, phase, options, m, out)) {
        return true;
    }

    CGRect bb;
    CGSize advance;
    CTFontGetBoundingRectsForGlyphs(matched, kCTFontOrientationHorizontal, &gid, &bb, 1);
    CGPathRef path = NULL;
    bool is_bold = props ? props->is_bold
                         : ((CTFontGetSymbolicTraits(matched) & kCTFontTraitBold) != 0);
    if ((style & WUI_TK_FONT_STYLE_BOLD) && !is_bold) {
        CGFloat fsize = props ? props->font_size : CTFontGetSize(matched);
        CGFloat lw = fmax(0.5 / face->scale, fsize * 0.04) * face->scale;
        CGFloat pad = ceil(lw * 0.5);
        bb = CGRectInset(bb, -pad, -pad);
    } else if (!ct_is_private_use(cp)) {
        path = ct_create_fitted_path(face, matched, props, gid, phase);
    }
    CTFontGetAdvancesForGlyphs(matched, kCTFontOrientationHorizontal, &gid, &advance, 1);
    bool color = props ? props->is_color
                       : ((CTFontGetSymbolicTraits(matched) & kCTFontTraitColorGlyphs) != 0);
    bb = path ? CGPathGetPathBoundingBox(path) : ct_device_rect(bb, face->scale);
    bool ok = ct_rasterize_ink(face->session, matched, props, gid, NULL, path, bb,
                               (int)lround(advance.width * face->scale), phase,
                               face->scale, color, style, m, out);
    CGPathRelease(path);
    if (ok && cache_lr) {
        ct_lr_cache_save(face, gid, style, phase, options, m, out);
    }
    if (owned_font) {
        CFRelease(matched);
    }
    return ok;
}

struct ct_raster {
    uint8_t *alpha;
    CTFontRef font;
    int w, h;
    int left, above;
    uint32_t serial;
    uint32_t use_pass;
    uint16_t gid;
    uint8_t variant;
    uint8_t options;
    bool valid;
};

#define CT_RASTER_CACHE 4096
#define CT_RASTER_PROBES 8
#define CT_SOLO_FB_CACHE 4096
#define CT_RUN_FONT_CACHE 16

struct ct_solo_fb {
    CTFontRef font;
    const struct ct_font_props *props;
    uint32_t serial;
    uint32_t cp;
    uint16_t gid;
    uint8_t variant;
    bool valid;
    bool ok_for_dec;
};

struct ct_run_font_entry {
    CTFontRef font;
    struct ct_font_props props;
    bool valid;
};

static _Thread_local struct ct_raster *ct_rasters;
static _Thread_local struct ct_solo_fb *ct_solo_fb;
static _Thread_local struct ct_run_font_entry ct_run_fonts[CT_RUN_FONT_CACHE];
static _Thread_local uint32_t ct_run_font_next;
static _Thread_local uint32_t ct_use_pass;
static _Thread_local hb_buffer_t *ct_buffer;

static void ct_worker_destroy(void) {
    if (ct_rasters) {
        for (int i = 0; i < CT_RASTER_CACHE; i++) {
            free(ct_rasters[i].alpha);
            if (ct_rasters[i].font) CFRelease(ct_rasters[i].font);
        }
        free(ct_rasters);
        ct_rasters = NULL;
    }
    if (ct_solo_fb) {
        for (int i = 0; i < CT_SOLO_FB_CACHE; i++) {
            if (ct_solo_fb[i].font) CFRelease(ct_solo_fb[i].font);
        }
        free(ct_solo_fb);
        ct_solo_fb = NULL;
    }
    for (int i = 0; i < CT_RUN_FONT_CACHE; i++) {
        if (ct_run_fonts[i].valid) {
            ct_font_props_release(&ct_run_fonts[i].props);
            memset(&ct_run_fonts[i], 0, sizeof(ct_run_fonts[i]));
        }
    }
    ct_run_font_next = 0u;
    for (int i = 0; i < CT_LR_GLYPH_CACHE; i++) {
        free(ct_lr_glyphs[i].alpha);
        free(ct_lr_glyphs[i].masks);
        memset(&ct_lr_glyphs[i], 0, sizeof(ct_lr_glyphs[i]));
    }
    ct_lr_next = 0u;
    hb_buffer_destroy(ct_buffer);
    ct_buffer = NULL;
    ct_scratch_destroy(&ct_gray_scratch);
    ct_scratch_destroy(&ct_color_scratch);
    ct_scratch_destroy(&ct_bounds_gray_scratch);
    ct_scratch_destroy(&ct_bounds_color_scratch);
    for (int i = 0; i < CT_GID_SCRATCH_CACHE; i++) {
        ct_scratch_destroy(&ct_gid_scratches[i]);
    }
    ct_gid_scratch_next = 0u;
    ct_use_pass = 0u;
}

static const struct ct_font_props *ct_run_font_props(CTFontRef font) {
    for (int i = 0; i < CT_RUN_FONT_CACHE; i++) {
        if (ct_run_fonts[i].valid && ct_run_fonts[i].font == font) {
            return &ct_run_fonts[i].props;
        }
    }
    ct_ensure_worker_cleanup();
    struct ct_run_font_entry *e =
        &ct_run_fonts[ct_run_font_next++ & (CT_RUN_FONT_CACHE - 1u)];
    if (e->valid) {
        ct_font_props_release(&e->props);
        memset(e, 0, sizeof(*e));
    }
    e->font = font;
    ct_init_font_props(&e->props, (CTFontRef)CFRetain(font));
    e->valid = true;
    return &e->props;
}

static const struct ct_raster *ct_raster_gid(const wui_tk_cell_font_handle *face,
                                             wui_tk_font_variant variant,
                                             CTFontRef font,
                                             const struct ct_font_props *props,
                                             CGGlyph gid) {
    if (!ct_rasters) {
        ct_ensure_worker_cleanup();
        ct_rasters = (struct ct_raster *)calloc(CT_RASTER_CACHE, sizeof(*ct_rasters));
        if (!ct_rasters) {
            return NULL;
        }
    }
    uintptr_t fp = (uintptr_t)font;
    uint32_t fh = (uint32_t)((fp >> 4) ^ (fp >> 20));
    uint32_t h = (face->serial * 2654435761u) ^ ((uint32_t)gid * 40503u) ^
                 ((uint32_t)variant << 28) ^ (fh * 2654435761u);
    h ^= h >> 15;
    struct ct_raster *r = NULL;
    unsigned options = ct_get_render_options(face->session);
    for (uint32_t p = 0u; p < CT_RASTER_PROBES; p++) {
        struct ct_raster *e = &ct_rasters[(h + p) & (CT_RASTER_CACHE - 1u)];
        if (e->valid && e->serial == face->serial && e->gid == gid &&
            e->variant == (uint8_t)variant && e->options == (uint8_t)options &&
            (e->font == font || CFEqual(e->font, font))) {
            e->use_pass = ct_use_pass;
            return e;
        }
        if (!r && (!e->valid || e->use_pass != ct_use_pass)) {
            r = e;
        }
    }
    if (!r) {
        return NULL;
    }
    free(r->alpha);
    if (r->font) CFRelease(r->font);
    *r = (struct ct_raster){
        .font = (CTFontRef)CFRetain(font),
        .serial = face->serial,
        .use_pass = ct_use_pass,
        .gid = gid,
        .variant = (uint8_t)variant,
        .options = (uint8_t)options
    };

    bool is_bold = props ? props->is_bold
                         : ((CTFontGetSymbolicTraits(font) & kCTFontTraitBold) != 0);
    bool synth_bold = (variant & WUI_TK_FONT_VARIANT_BOLD) && !is_bold;
    CGPathRef path = synth_bold ? NULL : ct_create_fitted_path(face, font, props, gid, 0u);
    CGRect bb = CGRectNull;
    if (path) {
        bb = CGPathGetPathBoundingBox(path);
    } else {
        CTFontGetBoundingRectsForGlyphs(font, kCTFontOrientationHorizontal, &gid, &bb, 1);
        bb = ct_device_rect(bb, face->scale);
    }
    if (!CGRectIsNull(bb) && bb.size.width > 0.0 && bb.size.height > 0.0) {
        CGFloat fsize = props ? props->font_size : CTFontGetSize(font);
        int pad = 0;
        if (synth_bold) {
            CGFloat lw = fmax(0.5 / face->scale, fsize * 0.04) * face->scale;
            pad = (int)ceil(lw * 0.5);
        }
        r->left = (int)floor(bb.origin.x) - pad;
        r->above = (int)ceil(bb.origin.y + bb.size.height) + pad;
        r->w = (int)ceil(bb.origin.x + bb.size.width) + pad - r->left;
        r->h = r->above - ((int)floor(bb.origin.y) - pad);
        size_t row_bytes = 0u;
        r->alpha = (uint8_t *)calloc((size_t)r->w, (size_t)r->h);
        if (!r->alpha) {
            CGPathRelease(path);
            return NULL;
        }
        struct ct_scratch *gs = ct_gid_scratch_pick(r->h);
        CGContextRef ctx = ct_scratch_get(gs, face->session, false,
                                          r->w, r->h, &row_bytes);
        if (!ctx) {
            CGPathRelease(path);
            return NULL;
        }
        uint8_t *scratch = gs->pixels;
        if (synth_bold) {
            ct_configure_synthetic_bold_size(ctx, fsize, face->scale);
        }
        CGContextTranslateCTM(ctx, -r->left, gs->height - r->above);
        if (path) {
            CGContextAddPath(ctx, path);
            CGContextFillPath(ctx);
        } else {
            CGContextScaleCTM(ctx, face->scale, face->scale);
            ct_draw_single_glyph(ctx, font, props, gid);
        }
        ct_scratch_put(gs);
        for (int y = 0; y < r->h; y++) {
            memcpy(r->alpha + (size_t)y * (size_t)r->w,
                   scratch + (size_t)y * row_bytes, (size_t)r->w);
        }
    }
    CGPathRelease(path);
    r->valid = true;
    return r;
}

static void ct_blit_direct(wui_tk_glyph *g, const struct ct_raster *src,
                           const wui_tk_font_box *dst, bool fresh) {
    int sw = src->w, sh = src->h;
    int r0 = dst->y < 0 ? -dst->y : 0;
    int rows = wui_tk_glyph_rows(g);
    int r1 = dst->y + sh > rows ? rows - dst->y : sh;
    int c0 = dst->x < 0 ? -dst->x : 0;
    int c1 = dst->x + sw > (int)g->width ? (int)g->width - dst->x : sw;
    if (r0 >= r1 || c0 >= c1) {
        return;
    }

#if defined(__aarch64__)
    static const uint8_t k_bit_mask[16] = {
        1u, 2u, 4u, 8u, 16u, 32u, 64u, 128u,
        1u, 2u, 4u, 8u, 16u, 32u, 64u, 128u
    };
    const uint8x16_t bit_mask16 = vld1q_u8(k_bit_mask);
    const uint8x8_t bit_mask8 = vget_low_u8(bit_mask16);
    const uint8x16_t zero16 = vdupq_n_u8(0u);
    const uint8x8_t zero8 = vdup_n_u8(0u);
    int n = c1 - c0;
    int x0 = dst->x + c0;
    for (int r = r0; r < r1; r++) {
        int y = dst->y + r;
        const uint8_t *src_row = src->alpha + (size_t)r * (size_t)sw + c0;
        uint8_t *alpha = g->alpha[y] + x0;
        uint64_t *rm = wui_tk_glyph_mask(g, y);
        int i = 0;
        if (fresh) {
            for (; i + 16 <= n && ((x0 + i) & 63) <= 48; i += 16) {
                uint8x16_t v = vld1q_u8(src_row + i);
                vst1q_u8(alpha + i, v);
                uint8x16_t bits = vandq_u8(vcgtq_u8(v, zero16), bit_mask16);
                uint16_t m16 = (uint16_t)vaddv_u8(vget_low_u8(bits)) |
                               ((uint16_t)vaddv_u8(vget_high_u8(bits)) << 8);
                int x = x0 + i;
                rm[x >> 6] |= (uint64_t)m16 << (x & 63);
            }
            for (; i + 8 <= n && ((x0 + i) & 63) <= 56; i += 8) {
                uint8x8_t v = vld1_u8(src_row + i);
                vst1_u8(alpha + i, v);
                uint8_t m8 = vaddv_u8(vand_u8(vcgt_u8(v, zero8), bit_mask8));
                int x = x0 + i;
                rm[x >> 6] |= (uint64_t)m8 << (x & 63);
            }
            for (; i < n; i++) {
                uint8_t a = src_row[i];
                alpha[i] = a;
                if (a) {
                    int x = x0 + i;
                    rm[x >> 6] |= UINT64_C(1) << (x & 63);
                }
            }
        } else {
            for (; i + 16 <= n && ((x0 + i) & 63) <= 48; i += 16) {
                uint8x16_t s = vld1q_u8(src_row + i);
                uint8x16_t d = vld1q_u8(alpha + i);
                uint8x16_t v = vmaxq_u8(s, d);
                vst1q_u8(alpha + i, v);
                uint8x16_t bits = vandq_u8(vcgtq_u8(v, zero16), bit_mask16);
                uint16_t m16 = (uint16_t)vaddv_u8(vget_low_u8(bits)) |
                               ((uint16_t)vaddv_u8(vget_high_u8(bits)) << 8);
                int x = x0 + i;
                rm[x >> 6] |= (uint64_t)m16 << (x & 63);
            }
            for (; i + 8 <= n && ((x0 + i) & 63) <= 56; i += 8) {
                uint8x8_t s = vld1_u8(src_row + i);
                uint8x8_t d = vld1_u8(alpha + i);
                uint8x8_t v = vmax_u8(s, d);
                vst1_u8(alpha + i, v);
                uint8_t m8 = vaddv_u8(vand_u8(vcgt_u8(v, zero8), bit_mask8));
                int x = x0 + i;
                rm[x >> 6] |= (uint64_t)m8 << (x & 63);
            }
            for (; i < n; i++) {
                uint8_t a = src_row[i];
                if (a > alpha[i]) {
                    alpha[i] = a;
                }
                if (alpha[i]) {
                    int x = x0 + i;
                    rm[x >> 6] |= UINT64_C(1) << (x & 63);
                }
            }
        }
    }
#else
    (void)fresh;
    for (int r = r0; r < r1; r++) {
        int y = dst->y + r;
        const uint8_t *src_row = src->alpha + (size_t)r * (size_t)sw;
        uint8_t *alpha = g->alpha[y];
        for (int c = c0; c < c1; c++) {
            uint8_t a = src_row[c];
            int x = dst->x + c;
            if (a > alpha[x]) {
                alpha[x] = a;
            }
            if (alpha[x]) {
                wui_tk_glyph_mark(g, y, x);
            }
        }
    }
#endif
}

static void ct_blit_scaled(const wui_tk_font_session *session, wui_tk_glyph *g,
                           const struct ct_raster *src, const wui_tk_font_box *dst) {
    int sw = src->w, sh = src->h;
    bool mono = (ct_get_render_options(session) & CT_MONO) != 0u;
    int rows = wui_tk_glyph_rows(g);
    for (int r = 0; r < dst->h; r++) {
        int y = dst->y + r;
        if (y < 0 || y >= rows) {
            continue;
        }
        int sy = r * sh / dst->h, sy_end = (r + 1) * sh / dst->h;
        if (sy_end <= sy) sy_end = sy + 1;
        if (sy_end > sh) sy_end = sh;

        for (int c = 0; c < dst->w; c++) {
            int x = dst->x + c;
            if (x < 0 || x >= (int)g->width) {
                continue;
            }
            int sx = c * sw / dst->w, sx_end = (c + 1) * sw / dst->w;
            if (sx_end <= sx) sx_end = sx + 1;
            if (sx_end > sw) sx_end = sw;

            unsigned sum = 0u, count = 0u;
            for (int yy = sy; yy < sy_end; yy++) {
                const uint8_t *row = src->alpha + (size_t)yy * (size_t)sw;
                for (int xx = sx; xx < sx_end; xx++) {
                    sum += row[xx];
                    count++;
                }
            }
            if (!count) {
                continue;
            }
            uint8_t a = (uint8_t)(sum / count);
            if (mono) a = a >= 128u ? 255u : 0u;
            if (a > g->alpha[y][x]) {
                g->alpha[y][x] = a;
            }
            if (g->alpha[y][x]) {
                wui_tk_glyph_mark(g, y, x);
            }
        }
    }
}

static void ct_blit(const wui_tk_font_session *session, wui_tk_glyph *g,
                    const struct ct_raster *src, const wui_tk_font_box *dst, bool fresh) {
    if (!src || !src->alpha || dst->w <= 0 || dst->h <= 0 || src->w <= 0 || src->h <= 0) {
        return;
    }
    if (dst->w == src->w && dst->h == src->h) {
        ct_blit_direct(g, src, dst, fresh);
    } else {
        ct_blit_scaled(session, g, src, dst);
    }
}

struct ct_ink {
    const struct ct_raster *ras;
    wui_tk_font_box box;
};

static bool ct_fit_cells(const wui_tk_font_session *session, const struct ct_ink *ink,
                         int drawn, int n_cells, wui_tk_glyph *cells) {
    if (!drawn) {
        return false;
    }
    int cw = wui_tk_font_thread_metrics.cell_w;
    int rows = wui_tk_font_thread_metrics.cell_h;
    int left = INT_MAX, top = INT_MAX, right = INT_MIN, bottom = INT_MIN;
    for (int i = 0; i < drawn; i++) {
        const wui_tk_font_box *b = &ink[i].box;
        if (b->x < left) left = b->x;
        if (b->y < top) top = b->y;
        if (b->x + b->w > right) right = b->x + b->w;
        if (b->y + b->h > bottom) bottom = b->y + b->h;
    }
    int run_w = right - left, run_h = bottom - top;
    if (run_w <= 0 || run_h <= 0) {
        return false;
    }
    wui_tk_font_box fit = { left, wui_tk_font_thread_metrics.baseline + top, run_w, run_h };
    if (run_h > rows) {
        int64_t scaled_w = (int64_t)run_w * (int64_t)rows / run_h;
        fit.w = scaled_w > 0 ? (int)scaled_w : 1;
        fit.h = rows;
        fit.x = (n_cells * cw - fit.w) / 2;
        fit.y = 0;
    } else {
        if (fit.y + fit.h > rows) fit.y = rows - fit.h;
        if (fit.y < 0) fit.y = 0;
    }
    for (int i = 0; i < n_cells; i++) {
        if (!wui_tk_glyph_reset(&cells[i], (unsigned)cw, (unsigned)rows)) {
            return false;
        }
        cells[i].advance = (int16_t)cw;
    }
    bool unscaled = (fit.w == run_w && fit.h == run_h);
    int dx_unscaled = fit.x - left;
    int dy_unscaled = fit.y - top;
    uint8_t covered[WUI_TK_FONT_RUN_MAX] = {0};
    for (int i = 0; i < drawn; i++) {
        const wui_tk_font_box *b = &ink[i].box;
        wui_tk_font_box dst;
        if (WUI_TK_EXPECT(unscaled, 1)) {
            dst = (wui_tk_font_box){
                b->x + dx_unscaled,
                b->y + dy_unscaled,
                b->w > 0 ? b->w : 1,
                b->h > 0 ? b->h : 1
            };
        } else {
            int64_t sw = (int64_t)b->w * (int64_t)fit.w / run_w;
            int64_t sh = (int64_t)b->h * (int64_t)fit.h / run_h;
            dst = (wui_tk_font_box){
                (int)((int64_t)fit.x + ((int64_t)b->x - left) * (int64_t)fit.w / run_w),
                (int)((int64_t)fit.y + ((int64_t)b->y - top) * (int64_t)fit.h / run_h),
                sw > 0 ? (int)sw : 1,
                sh > 0 ? (int)sh : 1
            };
        }
        if (dst.x < 0) {
            dst.x = 0;
        }
        int first = dst.x / cw;
        int last = (dst.x + dst.w - 1) / cw;
        if (last >= n_cells) last = n_cells - 1;
        for (int c = first; c <= last; c++) {
            wui_tk_font_box slice = dst;
            slice.x -= c * cw;
            ct_blit(session, &cells[c], ink[i].ras, &slice, covered[c] == 0u);
            covered[c] = 1u;
        }
    }
    for (int c = 0; c < n_cells; c++) {
        bool inked = false;
        for (int y = 0; covered[c] && y < rows && !inked; y++) {
            inked = wui_tk_glyph_row_inked(&cells[c], y);
        }
        if (covered[c] && !inked) {
            return false;
        }
    }
    wui_tk_run_last_self_contained =
        wui_tk_font_thread_metrics.baseline + top >= 0 &&
        wui_tk_font_thread_metrics.baseline + bottom <= rows &&
        left >= 0 && right <= n_cells * cw;
    return true;
}

static bool ct_solo_fb_resolve(wui_tk_cell_font_handle *face,
                               wui_tk_font_variant variant,
                               CFDictionaryRef base_attrs,
                               uint32_t cp, const struct ct_fb_result *fb,
                               CTFontRef *out_font, const struct ct_font_props **out_props,
                               CGGlyph *out_gid) {
    if (!ct_solo_fb) {
        ct_ensure_worker_cleanup();
        ct_solo_fb = (struct ct_solo_fb *)calloc(CT_SOLO_FB_CACHE, sizeof(*ct_solo_fb));
        if (!ct_solo_fb) {
            return false;
        }
    }
    uint32_t idx = ((cp ^ ((uint32_t)variant << 21) ^ (face->serial * 40503u)) *
                    2654435761u) & (CT_SOLO_FB_CACHE - 1u);
    struct ct_solo_fb *e = &ct_solo_fb[idx];
    if (e->valid && e->serial == face->serial && e->cp == cp &&
        e->variant == (uint8_t)variant) {
        if (!e->ok_for_dec) {
            return false;
        }
        *out_font = e->font;
        *out_props = e->props;
        *out_gid = e->gid;
        return true;
    }

    UniChar ch[2];
    CFIndex n = 0;
    if (!ct_encode_utf16(cp, ch, &n)) {
        return false;
    }
    CFStringRef s = CFStringCreateWithCharacters(kCFAllocatorDefault, ch, n);
    if (!s) {
        return false;
    }
    CFDictionaryRef solo_attrs = (fb && fb->props) ? ct_props_ensure_attrs(fb->props) : NULL;
    CTLineRef line = ct_line_with_attrs(solo_attrs ? solo_attrs : base_attrs, s);
    CFRelease(s);
    if (!line) {
        return false;
    }
    bool ok = false;
    CTFontRef run_font = NULL;
    CGGlyph gid = 0;
    CFArrayRef runs = CTLineGetGlyphRuns(line);
    if (CFArrayGetCount(runs) == 1) {
        CTRunRef run = (CTRunRef)CFArrayGetValueAtIndex(runs, 0);
        if (CTRunGetGlyphCount(run) == 1) {
            run_font = (CTFontRef)CFDictionaryGetValue(
                CTRunGetAttributes(run), kCTFontAttributeName);
            if (run_font && !(CTFontGetSymbolicTraits(run_font) & kCTFontTraitColorGlyphs)) {
                CGPoint pos = CGPointZero;
                CGSize adv = CGSizeZero;
                CFIndex str_idx = 0;
                CTRunGetGlyphs(run, CFRangeMake(0, 1), &gid);
                CTRunGetPositions(run, CFRangeMake(0, 1), &pos);
                CTRunGetAdvances(run, CFRangeMake(0, 1), &adv);
                CTRunGetStringIndices(run, CFRangeMake(0, 1), &str_idx);
                if (gid && str_idx == 0) {
                    bool rtl = (CTRunGetStatus(run) & kCTRunStatusRightToLeft) != 0;
                    CGFloat sec = 0.0;
                    CGFloat anc = CTLineGetOffsetForStringIndex(line, 0, &sec);
                    if (rtl) {
                        anc -= adv.width;
                        sec -= adv.width;
                    }
                    if (fabs(pos.x - sec) < fabs(pos.x - anc)) {
                        anc = sec;
                    }
                    if ((int)lround((pos.x - anc) * face->scale) == 0 &&
                        (int)lround(pos.y * face->scale) == 0) {
                        ok = true;
                    }
                }
            }
        }
    }

    if (e->font) {
        CFRelease(e->font);
    }
    *e = (struct ct_solo_fb){
        .serial = face->serial,
        .cp = cp,
        .variant = (uint8_t)variant,
        .valid = true,
        .ok_for_dec = ok
    };
    if (ok) {
        const struct ct_font_props *matched_props = NULL;
        CTFontRef store_font = run_font;
        if (fb && fb->props && (run_font == fb->props->font || CFEqual(run_font, fb->props->font))) {
            matched_props = fb->props;
            store_font = fb->props->font;
        }
        e->font = (CTFontRef)CFRetain(store_font);
        e->props = matched_props;
        e->gid = gid;
        *out_font = e->font;
        *out_props = e->props;
        *out_gid = gid;
    }
    CFRelease(line);
    return ok;
}

static bool ct_shape_fallback_decomposed(wui_tk_cell_font_handle *face,
                                         struct ct_variant_data *vd,
                                         wui_tk_font_variant variant,
                                         CFDictionaryRef base_attrs,
                                         const wui_tk_font_window *w,
                                         const wui_tk_cell_metrics *m,
                                         wui_tk_glyph *cells,
                                         wui_tk_font_run_result *out_res) {
    if (variant != WUI_TK_FONT_VARIANT_REGULAR || !vd->ot_lig_ready ||
        !vd->ot_layout || w->core != 0 || w->core_len != w->len) {
        return false;
    }
    const struct ct_cov *cov = ct_ensure_cov(vd);
    if (!cov) {
        return false;
    }
    const wui_tk_font_layout *ot_l = vd->ot_layout;
    hb_unicode_funcs_t *uf = hb_unicode_funcs_get_default();

    struct {
        CTFontRef font;
        const struct ct_font_props *props;
        CGGlyph gid;
        bool is_fb;
    } resolved[WUI_TK_FONT_RUN_MAX];

    bool prev_fc = false;
    bool prev_fb_real = false;
    bool any_mirrorable = false;
    bool any_rtl = false;
    uint32_t prev_si = 0u;

    for (int i = 0; i < w->len; i++) {
        uint32_t cp = w->cps[i];
        if (wui_tk_grapheme_is_handle(cp) || cp > 0x10FFFFu ||
            (cp >= 0xD800u && cp <= 0xDFFFu) || ct_cp_is_special_cluster(cp)) {
            return false;
        }
        if (hb_unicode_mirroring(uf, cp) != cp) {
            any_mirrorable = true;
        }
        if (cp >= 0x0590u && ct_cp_is_rtl_bidi(cp)) {
            any_rtl = true;
        }
        if (ct_vd_covers(vd, cov, cp)) {
            prev_fb_real = false;
            uint32_t e = wui_tk_font_layout_entry(ot_l, cp);
            enum wui_tk_layout_role role = wui_tk_font_layout_entry_role(e);
            uint32_t si = wui_tk_font_layout_entry_cp(e);
            if (role == WUI_TK_LAYOUT_NEUTRAL || si == vd->ot_fffd_si) {
                prev_fc = false;
            } else if (si < 128u) {
                if ((ot_l->trigger[si >> 6] >> (si & 63u)) & 1u) {
                    return false;
                }
                if (prev_fc && ((vd->ot_sym_canon[prev_si][si >> 6] >> (si & 63u)) & 1u)) {
                    return false;
                }
                prev_fc = true;
                prev_si = si;
            } else {
                return false;
            }
            CGGlyph gid = 0;
            if (cp < 128u && vd->ascii_cg_gid[cp] != 0) {
                gid = vd->ascii_cg_gid[cp];
            } else {
                UniChar ch[2];
                CFIndex n = 0;
                CGGlyph gids[2] = { 0, 0 };
                if (!ct_encode_utf16(cp, ch, &n) ||
                    !CTFontGetGlyphsForCharacters(vd->props.font, ch, gids, n) || !gids[0]) {
                    return false;
                }
                gid = gids[0];
            }
            resolved[i].font = vd->props.font;
            resolved[i].props = &vd->props;
            resolved[i].gid = gid;
            resolved[i].is_fb = false;
        } else {
            prev_fc = false;
            if (prev_fb_real) {
                return false;
            }
            UniChar ch[2];
            CFIndex n = 0;
            if (!ct_encode_utf16(cp, ch, &n)) {
                return false;
            }
            struct ct_fb_result fb = {0};
            ct_resolve_fallback(face, vd, variant, cp, ch, n, &fb);
            if (fb.is_miss || fb.is_color) {
                if (fb.owned_font) CFRelease(fb.font);
                *out_res = WUI_TK_FONT_RUN_UNAVAILABLE;
                return true;
            }
            if (!fb.props || fb.owned_font) {
                if (fb.owned_font) CFRelease(fb.font);
                return false;
            }
            if (fb.props->is_last_resort) {
                resolved[i].font = fb.props->font;
                resolved[i].props = fb.props;
                resolved[i].gid = fb.gid;
                resolved[i].is_fb = false;
            } else {
                CTFontRef rf = NULL;
                const struct ct_font_props *rp = NULL;
                CGGlyph rg = 0;
                if (!ct_solo_fb_resolve(face, variant, base_attrs, cp, &fb, &rf, &rp, &rg)) {
                    return false;
                }
                resolved[i].font = rf;
                resolved[i].props = rp;
                resolved[i].gid = rg;
                resolved[i].is_fb = true;
                prev_fb_real = true;
            }
        }
    }
    if (any_rtl && any_mirrorable) {
        return false;
    }

    struct ct_ink ink[WUI_TK_FONT_RUN_MAX];
    int drawn = 0;
    ct_use_pass++;
    for (int i = 0; i < w->len; i++) {
        const struct ct_font_props *rp = resolved[i].props
            ? resolved[i].props : ct_run_font_props(resolved[i].font);
        const struct ct_raster *r = ct_raster_gid(
            face, variant, resolved[i].font, rp, resolved[i].gid);
        if (!r) {
            *out_res = WUI_TK_FONT_RUN_UNAVAILABLE;
            return true;
        }
        if (!r->w || !r->h) {
            continue;
        }
        ink[drawn++] = (struct ct_ink){
            .ras = r,
            .box = {
                i * m->cell_w + r->left,
                -r->above,
                r->w,
                r->h
            }
        };
    }
    *out_res = ct_fit_cells(face->session, ink, drawn, w->core_len, cells)
        ? WUI_TK_FONT_RUN_SHAPED
        : WUI_TK_FONT_RUN_UNAVAILABLE;
    return true;
}

static wui_tk_font_run_result ct_shape_fallback(wui_tk_cell_font_handle *face,
                                                const wui_tk_font_window *w,
                                                const wui_tk_cell_metrics *m,
                                                wui_tk_glyph *cells) {
    wui_tk_font_variant variant = wui_tk_font_variant_of(w->style);
    struct ct_variant_data *vd = ct_get_variant(face, variant);
    CFDictionaryRef base_attrs = ct_ensure_line_attrs(face, variant);
    if (!vd || !base_attrs) {
        return WUI_TK_FONT_RUN_UNAVAILABLE;
    }

    wui_tk_font_run_result fast_res = WUI_TK_FONT_RUN_UNAVAILABLE;
    if (ct_shape_fallback_decomposed(face, vd, variant, base_attrs, w, m, cells, &fast_res)) {
        return fast_res;
    }

    int cell_map[WUI_TK_FONT_RUN_MAX * WUI_TK_GRAPHEME_MAX_LEN * 2];
    int cell_pos[WUI_TK_FONT_RUN_MAX];
    int cell_len[WUI_TK_FONT_RUN_MAX];
    bool cell_spec[WUI_TK_FONT_RUN_MAX];
    bool use_no_ot = false;
    bool has_special = false;
    bool has_non_bmp = false;
    CFStringRef string = ct_string_for_line(face->session, vd, w->cps, w->len,
                                            cell_map, cell_pos, cell_len, cell_spec,
                                            &use_no_ot, &has_special, &has_non_bmp);
    if (!string) {
        return WUI_TK_FONT_RUN_UNAVAILABLE;
    }
    CFIndex units = CFStringGetLength(string);
    if (units > WUI_TK_FONT_RUN_MAX * WUI_TK_GRAPHEME_MAX_LEN * 2) {
        CFRelease(string);
        return WUI_TK_FONT_RUN_UNAVAILABLE;
    }

    const struct ct_font_props *cell_fb_props[WUI_TK_FONT_RUN_MAX] = {0};
    CFDictionaryRef primary_attrs = use_no_ot ? vd->ct_attrs_no_ot : base_attrs;
    CTLineRef line = NULL;
    if (variant == WUI_TK_FONT_VARIANT_REGULAR) {
        const struct ct_cov *cov = ct_ensure_cov(vd);
        if (cov) {
            CFMutableAttributedStringRef mas = NULL;
            for (int c = 0; c < w->len; c++) {
                bool near_spec = has_special &&
                    (cell_spec[c] || (c > 0 && cell_spec[c - 1]) ||
                     (c + 1 < w->len && cell_spec[c + 1]));
                uint32_t cp = w->cps[c];
                if (!near_spec && !ct_vd_covers(vd, cov, cp)) {
                    UniChar ch[2];
                    CFIndex cn = 0;
                    if (ct_encode_utf16(cp, ch, &cn)) {
                        struct ct_fb_result fb = {0};
                        ct_resolve_fallback(face, vd, variant, cp, ch, cn, &fb);
                        if (!fb.is_miss && !fb.is_color && fb.props && !fb.owned_font) {
                            CFDictionaryRef fa = ct_props_ensure_attrs(fb.props);
                            if (fa) {
                                if (!mas) {
                                    mas = CFAttributedStringCreateMutable(
                                        kCFAllocatorDefault, units);
                                    if (mas) {
                                        CFAttributedStringReplaceString(
                                            mas, CFRangeMake(0, 0), string);
                                        CFAttributedStringSetAttributes(
                                            mas, CFRangeMake(0, units), primary_attrs, true);
                                    }
                                }
                                if (mas) {
                                    CFAttributedStringSetAttributes(
                                        mas, CFRangeMake(cell_pos[c], cell_len[c]), fa, true);
                                    cell_fb_props[c] = fb.props;
                                }
                            }
                        }
                        if (fb.owned_font) {
                            CFRelease(fb.font);
                        }
                    }
                }
            }
            if (mas) {
                line = CTLineCreateWithAttributedString(mas);
                CFRelease(mas);
            }
        }
    }
    if (!line) {
        line = ct_line_with_attrs(primary_attrs, string);
    }
    CFRelease(string);
    if (!line) {
        return WUI_TK_FONT_RUN_UNAVAILABLE;
    }
    struct ct_ink ink[WUI_TK_FONT_RUN_MAX * WUI_TK_GRAPHEME_MAX_LEN];
    CGFloat primary[WUI_TK_FONT_RUN_MAX * WUI_TK_GRAPHEME_MAX_LEN * 2];
    CGFloat secondary_offsets[WUI_TK_FONT_RUN_MAX * WUI_TK_GRAPHEME_MAX_LEN * 2];
    bool offset_valid[WUI_TK_FONT_RUN_MAX * WUI_TK_GRAPHEME_MAX_LEN * 2] = {0};
    int drawn = 0;
    wui_tk_font_run_result result = WUI_TK_FONT_RUN_UNAVAILABLE;
    bool simple_offsets_allowed = !has_special && !has_non_bmp;
    CGFloat run_x = 0.0;
    ct_use_pass++;
    CFArrayRef runs = CTLineGetGlyphRuns(line);
    for (CFIndex i = 0; i < CFArrayGetCount(runs); i++) {
        CTRunRef run = (CTRunRef)CFArrayGetValueAtIndex(runs, i);
        CTFontRef font = (CTFontRef)CFDictionaryGetValue(
            CTRunGetAttributes(run), kCTFontAttributeName);
        if (!font) {
            goto done;
        }
        CFIndex count = CTRunGetGlyphCount(run);
        if (count > WUI_TK_FONT_RUN_MAX * WUI_TK_GRAPHEME_MAX_LEN) {
            goto done;
        }
        CGGlyph gids[WUI_TK_FONT_RUN_MAX * WUI_TK_GRAPHEME_MAX_LEN];
        CGPoint positions[WUI_TK_FONT_RUN_MAX * WUI_TK_GRAPHEME_MAX_LEN];
        CGSize advances[WUI_TK_FONT_RUN_MAX * WUI_TK_GRAPHEME_MAX_LEN];
        CFIndex indices[WUI_TK_FONT_RUN_MAX * WUI_TK_GRAPHEME_MAX_LEN];
        CTRunGetGlyphs(run, CFRangeMake(0, count), gids);
        CTRunGetPositions(run, CFRangeMake(0, count), positions);
        CTRunGetAdvances(run, CFRangeMake(0, count), advances);
        CTRunGetStringIndices(run, CFRangeMake(0, count), indices);

        const struct ct_font_props *rprops = NULL;
        CTFontRef raster_font = font;
        if (font == vd->props.font || (vd->no_ot_font && font == vd->no_ot_font)) {
            rprops = &vd->props;
            raster_font = vd->props.font;
            if (vd->props.is_color) {
                goto done;
            }
        } else {
            if (count > 0 && indices[0] >= 0 && indices[0] < units) {
                int c0 = cell_map[indices[0]];
                if (c0 >= 0 && c0 < WUI_TK_FONT_RUN_MAX &&
                    cell_fb_props[c0] && cell_fb_props[c0]->font == font) {
                    rprops = cell_fb_props[c0];
                }
            }
            if (!rprops) {
                rprops = ct_run_font_props(font);
            }
            if (rprops->is_color) {
                goto done;
            }
        }

        bool rtl = (CTRunGetStatus(run) & kCTRunStatusRightToLeft) != 0;
        bool zero_dx = false;
        if (simple_offsets_allowed && !rtl && count > 0 &&
            (rprops == &vd->props || rprops->is_last_resort)) {
            CFRange sr = CTRunGetStringRange(run);
            if (count == sr.length && fabs(positions[0].x - run_x) < 1e-4) {
                zero_dx = true;
                for (CFIndex k = 0; k < count; k++) {
                    if (indices[k] != sr.location + k || advances[k].width <= 0.0 ||
                        (k > 0 &&
                         fabs(positions[k].x - (positions[k - 1].x + advances[k - 1].width)) > 1e-4)) {
                        zero_dx = false;
                        break;
                    }
                }
            }
        }
        for (CFIndex k = 0; k < count; k++) {
            run_x += advances[k].width;
        }
        for (CFIndex k = 0; k < count; k++) {
            CFIndex index = indices[k];
            if (index < 0 || index >= units || !gids[k]) {
                goto done;
            }
            int c = cell_map[index] - w->core;
            if (c < 0 || c >= w->core_len) {
                continue;
            }
            const struct ct_raster *r = ct_raster_gid(
                face, variant, raster_font, rprops, gids[k]);
            if (!r) {
                goto done;
            }
            if (!r->w || !r->h) {
                continue;
            }
            if (drawn == WUI_TK_FONT_RUN_MAX * WUI_TK_GRAPHEME_MAX_LEN) {
                goto done;
            }
            int dx_px = 0;
            if (!zero_dx) {
                CGFloat anchor, secondary;
                if (offset_valid[index]) {
                    anchor = primary[index];
                    secondary = secondary_offsets[index];
                } else {
                    anchor = CTLineGetOffsetForStringIndex(line, index, &secondary);
                    primary[index] = anchor;
                    secondary_offsets[index] = secondary;
                    offset_valid[index] = true;
                }
                if (rtl) {
                    anchor -= advances[k].width;
                    secondary -= advances[k].width;
                }
                if (fabs(positions[k].x - secondary) < fabs(positions[k].x - anchor)) {
                    anchor = secondary;
                }
                dx_px = (int)lround((positions[k].x - anchor) * face->scale);
            }
            ink[drawn++] = (struct ct_ink){
                .ras = r,
                .box = {
                    c * m->cell_w + dx_px + r->left,
                    -(int)lround(positions[k].y * face->scale) - r->above,
                    r->w,
                    r->h
                }
            };
        }
    }
    if (ct_fit_cells(face->session, ink, drawn, w->core_len, cells)) {
        result = WUI_TK_FONT_RUN_SHAPED;
    }
done:
    CFRelease(line);
    return result;
}

static inline bool ct_is_scan_ignorable(uint32_t cp) {
    return (cp >= 0xFE00u && cp <= 0xFE0Fu) ||
           (cp >= 0xE0100u && cp <= 0xE01EFu) ||
           cp == 0x200Cu || cp == 0x200Du;
}

uint64_t wui_tk_ct_scan_run_face(wui_tk_cell_font_handle *face, const uint32_t *cps, int len,
                                 uint16_t style, uint64_t *hash, int *dead_at) {
    if (dead_at) {
        *dead_at = -1;
    }
    uint64_t h = hash ? wui_tk_hash64_step(WUI_TK_HASH64_BASIS, style) : 0u;
    if (!cps || len <= 0) {
        if (hash) {
            *hash = h;
        }
        return UINT64_MAX;
    }
    if (!face) {
        if (hash) {
            for (int i = 0; i < len; i++) {
                h = wui_tk_hash64_step(h, cps[i]);
            }
            *hash = h;
        }
        return UINT64_MAX;
    }

    wui_tk_font_variant variant = wui_tk_font_variant_of(style);
    struct ct_variant_data *vd = ct_get_variant(face, variant);
    if (!vd || vd->props.is_color) {
        if (hash) {
            for (int i = 0; i < len; i++) {
                h = wui_tk_hash64_step(h, cps[i]);
            }
            *hash = h;
        }
        if (dead_at) {
            *dead_at = 0;
        }
        return 0u;
    }

    const struct ct_cov *cov = ct_ensure_cov(vd);
    for (int i = 0; i < len; i++) {
        uint32_t cp = cps[i];
        if (hash) {
            h = wui_tk_hash64_step(h, cp);
        }
        if (cp <= (uint32_t)' ') {
            continue;
        }
        if (WUI_TK_EXPECT(cp < 128u && vd->ascii_cg_gid[cp] != 0, 1)) {
            continue;
        }
        if (wui_tk_grapheme_is_handle(cp)) {
            continue;
        }
        if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
            if (dead_at) {
                *dead_at = i;
            }
            if (hash) {
                *hash = h;
            }
            return 0u;
        }
        if (cov && ct_cov_has(cov, cp)) {
            continue;
        }
        if (ct_is_scan_ignorable(cp)) {
            continue;
        }
        UniChar chars[2];
        CFIndex count = 0;
        if (!ct_encode_utf16(cp, chars, &count)) {
            if (dead_at) {
                *dead_at = i;
            }
            if (hash) {
                *hash = h;
            }
            return 0u;
        }
        struct ct_fb_result fb = {0};
        ct_resolve_fallback(face, vd, variant, cp, chars, count, &fb);
        bool dead = fb.is_miss || fb.is_color;
        if (fb.owned_font) {
            CFRelease(fb.font);
        }
        if (dead) {
            if (dead_at) {
                *dead_at = i;
            }
            if (hash) {
                *hash = h;
            }
            return 0u;
        }
    }
    if (hash) {
        *hash = h;
    }
    return UINT64_MAX;
}

static uint64_t ct_scan_run(wui_tk_font_session *session, const uint32_t *cps, int len,
                            uint16_t style, uint64_t *hash, int *dead_at) {
    wui_tk_cell_font_handle *face =
        (session && session->cache.default_instance) ? session->cache.default_instance->face : NULL;
    return wui_tk_ct_scan_run_face(face, cps, len, style, hash, dead_at);
}

/* Verifies once per (variant, cell metrics) that every mapped ASCII / U+00A6 /
 * U+FFFD glyph stays strictly within [0, cell_w] x [0, cell_h], so unshaped
 * cells never scale, clamp vertically, or bleed into neighboring cells when a
 * mega-window is decomposed into self-contained components. */
static bool ct_variant_ascii_contained(wui_tk_cell_font_handle *face,
                                       struct ct_variant_data *vd,
                                       wui_tk_font_variant variant,
                                       const wui_tk_cell_metrics *m) {
    uint8_t state = atomic_load_explicit(&vd->ascii_contained, memory_order_acquire);
    if (WUI_TK_EXPECT(state != 0u, 1)) {
        return state == 2u && vd->ascii_contained_cw == m->cell_w &&
               vd->ascii_contained_ch == m->cell_h &&
               vd->ascii_contained_base == m->baseline;
    }
    pthread_mutex_lock(&face->style_lock);
    state = atomic_load_explicit(&vd->ascii_contained, memory_order_relaxed);
    if (state == 0u) {
        bool ok = !vd->props.is_color && !(variant & WUI_TK_FONT_VARIANT_ITALIC) &&
                  m->cell_w > 0 && m->cell_h > 0;
        bool synth_bold = (variant & WUI_TK_FONT_VARIANT_BOLD) && !vd->props.is_bold;
        int pad = 0;
        if (synth_bold) {
            CGFloat lw = fmax(0.5 / face->scale, vd->props.font_size * 0.04) * face->scale;
            pad = (int)ceil(lw * 0.5);
        }
        CTFontRef font = vd->props.font;
        for (uint32_t cp = 33u; ok && cp < 127u; cp++) {
            CGGlyph g = vd->ascii_cg_gid[cp];
            if (!g) continue;
            CGRect bb = CGRectNull;
            CTFontGetBoundingRectsForGlyphs(font, kCTFontOrientationHorizontal, &g, &bb, 1);
            bb = ct_device_rect(bb, face->scale);
            if (CGRectIsNull(bb) || bb.size.width <= 0.0 || bb.size.height <= 0.0) continue;
            int left = (int)floor(bb.origin.x) - pad;
            int right = (int)ceil(bb.origin.x + bb.size.width) + pad;
            int above = (int)ceil(bb.origin.y + bb.size.height) + pad;
            int below = (int)floor(bb.origin.y) - pad;
            if (left < 0 || right > m->cell_w ||
                m->baseline - above < 0 || m->baseline - below > m->cell_h) {
                ok = false;
            }
        }
        static const UniChar extras[2] = { 0x00A6u, 0xFFFDu };
        for (int i = 0; ok && i < 2; i++) {
            CGGlyph g = 0;
            if (!CTFontGetGlyphsForCharacters(font, &extras[i], &g, 1) || !g) continue;
            CGRect bb = CGRectNull;
            CTFontGetBoundingRectsForGlyphs(font, kCTFontOrientationHorizontal, &g, &bb, 1);
            bb = ct_device_rect(bb, face->scale);
            if (CGRectIsNull(bb) || bb.size.width <= 0.0 || bb.size.height <= 0.0) continue;
            int left = (int)floor(bb.origin.x) - pad;
            int right = (int)ceil(bb.origin.x + bb.size.width) + pad;
            int above = (int)ceil(bb.origin.y + bb.size.height) + pad;
            int below = (int)floor(bb.origin.y) - pad;
            if (left < 0 || right > m->cell_w ||
                m->baseline - above < 0 || m->baseline - below > m->cell_h) {
                ok = false;
            }
        }
        vd->ascii_contained_cw = m->cell_w;
        vd->ascii_contained_ch = m->cell_h;
        vd->ascii_contained_base = m->baseline;
        state = ok ? 2u : 1u;
        atomic_store_explicit(&vd->ascii_contained, state, memory_order_release);
    }
    pthread_mutex_unlock(&face->style_lock);
    return state == 2u && vd->ascii_contained_cw == m->cell_w &&
           vd->ascii_contained_ch == m->cell_h &&
           vd->ascii_contained_base == m->baseline;
}

static wui_tk_font_run_result ct_shape_run(wui_tk_cell_font_handle *face,
                                           const wui_tk_font_window *w,
                                           const wui_tk_cell_metrics *m,
                                           wui_tk_glyph *cells) {
    if (!face || !m || !w || !cells || w->len < 1 || w->len > WUI_TK_FONT_RUN_MAX ||
        w->core < 0 || w->core_len < 1 || w->core + w->core_len > w->len) {
        return WUI_TK_FONT_RUN_UNAVAILABLE;
    }
    wui_tk_cell_face_activate(face->session, m);
    wui_tk_font_variant variant = wui_tk_font_variant_of(w->style);
    struct ct_variant_data *vd = ct_get_variant(face, variant);
    hb_font_t *hb = ct_ensure_hb(face, variant);
    if (!vd || !vd->props.font || !hb || vd->props.is_color) {
        return WUI_TK_FONT_RUN_UNAVAILABLE;
    }
    CTFontRef font = vd->props.font;

    /* 1-cell companion rasterization for unshaped INPUT cells sharing a
     * mega-window with a shaped component (bit-identical to ct_raster_gid). */
    if (w->len == 1 && w->core == 0 && w->core_len == 1) {
        uint32_t cp = w->cps[0];
        if (cp >= 128u || !vd->ascii_cg_gid[cp] ||
            !ct_variant_ascii_contained(face, vd, variant, m)) {
            return WUI_TK_FONT_RUN_UNAVAILABLE;
        }
        ct_use_pass++;
        const struct ct_raster *r = ct_raster_gid(
            face, variant, font, &vd->props, vd->ascii_cg_gid[cp]);
        if (!r || !r->w || !r->h) {
            return WUI_TK_FONT_RUN_UNAVAILABLE;
        }
        struct ct_ink ink = {
            .ras = r,
            .box = { r->left, -r->above, r->w, r->h }
        };
        return ct_fit_cells(face->session, &ink, 1, 1, cells)
            ? WUI_TK_FONT_RUN_SHAPED
            : WUI_TK_FONT_RUN_UNAVAILABLE;
    }

    const struct ct_cov *cov = ct_ensure_cov(vd);
    hb_unicode_funcs_t *uf = NULL;
    for (int i = 0; i < w->len; i++) {
        uint32_t cp = w->cps[i];
        if (wui_tk_grapheme_is_handle(cp)) {
            return ct_shape_fallback(face, w, m, cells);
        }
        if (cp >= 128u && cov && !ct_cov_has(cov, cp)) {
            if (!uf) {
                uf = hb_unicode_funcs_get_default();
            }
            hb_codepoint_t da = 0u, db = 0u;
            if (!ct_is_scan_ignorable(cp) && !ct_cp_is_special_cluster(cp) &&
                hb_unicode_mirroring(uf, cp) == cp &&
                !hb_unicode_decompose(uf, cp, &da, &db)) {
                return ct_shape_fallback(face, w, m, cells);
            }
        }
    }

    if (!ct_buffer && !(ct_buffer = hb_buffer_create())) {
        return WUI_TK_FONT_RUN_UNAVAILABLE;
    }
    hb_buffer_t *buf = ct_buffer;
    hb_buffer_clear_contents(buf);
    hb_buffer_add_codepoints(buf, w->cps, w->len, 0u, w->len);
    if (w->script) {
        hb_buffer_set_script(buf, (hb_script_t)w->script);
        hb_buffer_set_direction(buf, hb_script_get_horizontal_direction((hb_script_t)w->script));
    }
    hb_buffer_guess_segment_properties(buf);
    wui_tk_cell_shape_text(hb, buf, w->cps, w->len);

    unsigned count = 0u;
    const hb_glyph_info_t *info = hb_buffer_get_glyph_infos(buf, &count);
    const hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(buf, &count);
    if (!count || count > WUI_TK_FONT_RUN_MAX) {
        return WUI_TK_FONT_RUN_UNAVAILABLE;
    }

    bool plain = true;
    int seen = 0;
    for (unsigned k = 0u; k < count; k++) {
        if (!info[k].codepoint) {
            return ct_shape_fallback(face, w, m, cells);
        }
        int c = (int)info[k].cluster - w->core;
        if (c < 0 || c >= w->core_len) {
            continue;
        }
        uint32_t cp = w->cps[info[k].cluster];
        hb_codepoint_t nominal = 0u;
        if (WUI_TK_EXPECT(cp < 128u, 1)) {
            nominal = vd->ascii_gid[cp];
        } else {
            hb_font_get_nominal_glyph(hb, cp, &nominal);
        }
        if (info[k].codepoint != nominal || pos[k].x_offset || pos[k].y_offset) {
            plain = false;
        }
        seen++;
    }
    if (plain && seen == w->core_len) {
        return WUI_TK_FONT_RUN_UNCHANGED;
    }

    struct ct_ink ink[WUI_TK_FONT_RUN_MAX];
    int drawn = 0;
    ct_use_pass++;
    int pen_x = 0;
    uint32_t last_cluster = UINT32_MAX;
    for (unsigned k = 0u; k < count; k++) {
        uint32_t cl = info[k].cluster;
        if (cl != last_cluster) {
            pen_x = 0;
            last_cluster = cl;
        }
        int c = (int)cl - w->core;
        if (c < 0 || c >= w->core_len) {
            continue;
        }
        const struct ct_raster *r = ct_raster_gid(
            face, variant, font, &vd->props, (CGGlyph)info[k].codepoint);
        if (!r) {
            return WUI_TK_FONT_RUN_UNAVAILABLE;
        }
        if (!r->w || !r->h) {
            pen_x += (int)(pos[k].x_advance >> 6);
            continue;
        }
        ink[drawn++] = (struct ct_ink){
            .ras = r,
            .box = {
                c * m->cell_w + pen_x + (pos[k].x_offset >> 6) + r->left,
                -(pos[k].y_offset >> 6) - r->above,
                r->w,
                r->h
            }
        };
        pen_x += (int)(pos[k].x_advance >> 6);
    }
    return ct_fit_cells(face->session, ink, drawn, w->core_len, cells)
        ? WUI_TK_FONT_RUN_SHAPED
        : WUI_TK_FONT_RUN_UNAVAILABLE;
}

static hb_face_t *ct_layout_face(wui_tk_cell_font_handle *face, uint16_t style) {
    if (!face) {
        return NULL;
    }
    wui_tk_font_variant variant = wui_tk_font_variant_of(style);
    if (!ct_ensure_hb(face, variant)) {
        return NULL;
    }
    return hb_face_reference(face->variants[variant].hb_face);
}

static void ct_font_registered_changed(CFNotificationCenterRef center, void *observer,
                                       CFStringRef name, const void *object,
                                       CFDictionaryRef userInfo) {
    (void)center;
    (void)name;
    (void)object;
    (void)userInfo;
    wui_tk_font_session *session = (wui_tk_font_session *)observer;
    if (session) {
        wui_tk_font_bump_generation(session);
    }
}

static bool ct_init(wui_tk_font_session *session) {
    struct wui_tk_ct_session *ct = ct_session_ensure(session);
    if (!ct) {
        return false;
    }
    if (!ct->observer_registered) {
        CFNotificationCenterAddObserver(
            CFNotificationCenterGetLocalCenter(),
            (const void *)session,
            ct_font_registered_changed,
            kCTFontManagerRegisteredFontsChangedNotification,
            NULL,
            CFNotificationSuspensionBehaviorDeliverImmediately);
        ct->observer_registered = true;
    }
    return true;
}

static void ct_destroy(wui_tk_font_session *session) {
    if (!session) {
        return;
    }
    struct wui_tk_ct_session *ct = atomic_exchange_explicit(
        &session->ct, NULL, memory_order_acq_rel);
    if (ct) {
        if (ct->observer_registered) {
            CFNotificationCenterRemoveObserver(
                CFNotificationCenterGetLocalCenter(),
                (const void *)session,
                kCTFontManagerRegisteredFontsChangedNotification,
                NULL);
            ct->observer_registered = false;
        }
        pthread_mutex_lock(&ct->attached_lock);
        if (ct->attached_urls) {
            for (CFIndex i = 0; i < CFArrayGetCount(ct->attached_urls); i++) {
                ct_global_url_release((CFURLRef)CFArrayGetValueAtIndex(ct->attached_urls, i));
            }
            CFRelease(ct->attached_urls);
            ct->attached_urls = NULL;
        }
        pthread_mutex_unlock(&ct->attached_lock);
        pthread_mutex_destroy(&ct->attached_lock);
        free(ct);
    }
    ct_worker_destroy();
}

static bool ct_register_file(wui_tk_font_session *session, const char *path) {
    if (!session || !path || path[0] == '\0') {
        return false;
    }
    struct wui_tk_ct_session *ct = ct_session_ensure(session);
    if (!ct) {
        return false;
    }
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(
        NULL, (const UInt8 *)path, (CFIndex)strlen(path), false);
    if (!url) {
        return false;
    }
    pthread_mutex_lock(&ct->attached_lock);
    bool ok = ct_session_attach_url_locked(ct, url, NULL);
    pthread_mutex_unlock(&ct->attached_lock);
    CFRelease(url);
    return ok;
}

/* Registers every supported font file of the directory at path at process scope and
 * records the URLs on session (refcounted globally across live sessions), so teardown
 * unregisters them once the last session referencing each URL closes. Files registered
 * before an error stay registered, and the error propagates. */
static wui_tk_status ct_register_dir(wui_tk_font_session *session, const char *path,
                                     bool *changed) {
    if (changed) {
        *changed = false;
    }
    if (!session || !path || path[0] == '\0') {
        return WUI_TK_ERR_INVALID_ARG;
    }
    struct wui_tk_ct_session *ct = ct_session_ensure(session);
    if (!ct) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    @autoreleasepool {
        NSString *dir = [NSString stringWithUTF8String:path];
        NSError *list_error = nil;
        NSArray<NSString *> *files =
            [[NSFileManager defaultManager] contentsOfDirectoryAtPath:dir error:&list_error];
        if (!files) {
            return WUI_TK_ERR_IO;
        }
        wui_tk_status status = WUI_TK_OK;
        pthread_mutex_lock(&ct->attached_lock);
        for (NSString *f in files) {
            NSString *ext = f.pathExtension.lowercaseString;
            if (![ext isEqualToString:@"ttf"] && ![ext isEqualToString:@"otf"] &&
                ![ext isEqualToString:@"ttc"] && ![ext isEqualToString:@"dfont"]) {
                continue;
            }
            NSURL *url = [NSURL fileURLWithPath:[dir stringByAppendingPathComponent:f]];
            if (!ct_session_attach_url_locked(ct, (__bridge CFURLRef)url, changed)) {
                status = WUI_TK_ERR_IO;
            }
        }
        pthread_mutex_unlock(&ct->attached_lock);
        return status;
    }
}

const wui_tk_cell_font_backend wui_tk_cell_backend_coretext = {
    .name = "coretext",
    .init = ct_init,
    .destroy = ct_destroy,
    .thread_attach = NULL,
    .thread_detach = ct_worker_destroy,
    .open = ct_face_open,
    .close = ct_face_close,
    .measure = ct_face_metrics,
    .rasterize_glyph = ct_rasterize_glyph,
    .scan_run = ct_scan_run,
    .shape_run = ct_shape_run,
    .layout_face = ct_layout_face,
    .register_file = ct_register_file,
    .register_dir = ct_register_dir
};

#endif /* __APPLE__ && WUI_TK_USE_CORETEXT */
