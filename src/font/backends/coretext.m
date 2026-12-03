/* CoreText cell-font backend for macOS. */

#if defined(__APPLE__) && defined(WUI_TK_USE_CORETEXT)

#import <CoreText/CoreText.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>

#include "font/internal/backend.h"
#include "font/internal/cell_font.h"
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

char **wui_tk_font_list_families(wui_tk_font_session *session, size_t *count) {
    (void)session;
    if (!count) {
        return NULL;
    }
    *count = 0u;
    register_bundled_fonts(true);
    @autoreleasepool {
        CTFontCollectionRef collection =
            CTFontCollectionCreateFromAvailableFonts(NULL);
        if (!collection) {
            return NULL;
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
            names[*count] = name ? strdup(name) : NULL;
            CFRelease(family);
            if (!names[*count]) {
                ok = false;
            } else {
                (*count)++;
            }
        }
        if (families) {
            CFRelease(families);
        }
        if (!ok) {
            for (size_t i = 0u; i < *count; i++) {
                free(names[i]);
            }
            free(names);
            names = NULL;
            *count = 0u;
        }
        return names;
    }
}

enum { CT_CASCADE_MAX = 64 };

struct wui_tk_cell_font_handle {
    wui_tk_font_session *session;
    CTFontRef regular;
    CTFontRef italic;
    CTFontRef bold;
    CTFontRef bold_italic;
    int pixel_size;
    bool monospace;
    CGFloat scale;
    uint32_t serial;
    hb_face_t *hb_face[WUI_TK_FONT_VARIANT_COUNT];
    hb_font_t *hb_font[WUI_TK_FONT_VARIANT_COUNT];
    pthread_mutex_t style_lock;
    CFArrayRef cascade_descriptors;
    CTFontRef cascade_fonts[CT_CASCADE_MAX];
    CFIndex cascade_loaded;
    pthread_mutex_t cascade_lock;
};

static _Atomic uint32_t ct_face_serial;

enum { CT_NO_QUANTIZE = 1, CT_SMOOTH = 2, CT_MONO = 4 };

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
    ct_set_render_options(session, CT_NO_QUANTIZE,
                          style == WUI_TK_FONT_HINT_NONE ? CT_NO_QUANTIZE : 0u);
}

void wui_tk_font_global_set_aa_mode(wui_tk_font_session *session, wui_tk_font_aa_mode aa) {
    ct_set_render_options(session, CT_MONO, aa == WUI_TK_FONT_AA_MONO ? CT_MONO : 0u);
}

void wui_tk_font_set_smoothing(wui_tk_font_session *session, bool enabled) {
    ct_set_render_options(session, CT_SMOOTH, enabled ? CT_SMOOTH : 0u);
}

static void ct_configure_context(const wui_tk_font_session *session, CGContextRef ctx, bool color) {
    unsigned options = ct_get_render_options(session);
    bool aa = color || !(options & CT_MONO);
    bool smooth = aa && ((options & CT_SMOOTH) != 0u);
    CGContextSetAllowsFontSmoothing(ctx, true);
    CGContextSetShouldSmoothFonts(ctx, smooth);
    CGContextSetAllowsAntialiasing(ctx, aa);
    CGContextSetShouldAntialias(ctx, aa);
    CGContextSetAllowsFontSubpixelPositioning(ctx, true);
    CGContextSetShouldSubpixelPositionFonts(ctx, !(options & CT_MONO));
    CGContextSetAllowsFontSubpixelQuantization(ctx, true);
    CGContextSetShouldSubpixelQuantizeFonts(ctx, !(options & CT_NO_QUANTIZE));
}

static CGRect ct_device_rect(CGRect r, CGFloat scale) {
    if (CGRectIsNull(r)) {
        return r;
    }
    return CGRectMake(r.origin.x * scale, r.origin.y * scale,
                      r.size.width * scale, r.size.height * scale);
}

static CFStringRef ct_string(wui_tk_font_session *session, const uint32_t *cps,
                             int count, int *cell_map) {
    UniChar chars[WUI_TK_FONT_RUN_MAX * WUI_TK_GRAPHEME_MAX_LEN * 2];
    int used = 0;
    if (count < 1 || count > WUI_TK_FONT_RUN_MAX) {
        return NULL;
    }
    for (int c = 0; c < count; c++) {
        uint32_t expanded[WUI_TK_GRAPHEME_MAX_LEN];
        int n = wui_tk_glyph_intern_expand(session, cps[c], expanded, WUI_TK_GRAPHEME_MAX_LEN);
        if (n < 1) {
            return NULL;
        }
        for (int i = 0; i < n; i++) {
            uint32_t cp = expanded[i];
            if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
                return NULL;
            }
            if (cp > 0xFFFFu) {
                chars[used] = (UniChar)(0xD800u + ((cp - 0x10000u) >> 10));
                if (cell_map) cell_map[used] = c;
                used++;
                cp = 0xDC00u + ((cp - 0x10000u) & 0x3FFu);
            }
            chars[used] = (UniChar)cp;
            if (cell_map) cell_map[used] = c;
            used++;
        }
    }
    return CFStringCreateWithCharacters(kCFAllocatorDefault, chars, used);
}

static CTLineRef ct_line(CTFontRef font, CFStringRef string) {
    const void *keys[] = { kCTFontAttributeName, kCTForegroundColorFromContextAttributeName };
    const void *values[] = { font, kCFBooleanTrue };
    CFDictionaryRef attrs = CFDictionaryCreate(kCFAllocatorDefault, keys, values, 2,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    if (!attrs) {
        return NULL;
    }
    CFAttributedStringRef text = CFAttributedStringCreate(kCFAllocatorDefault, string, attrs);
    CFRelease(attrs);
    if (!text) {
        return NULL;
    }
    CTLineRef line = CTLineCreateWithAttributedString(text);
    CFRelease(text);
    return line;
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
    face->hb_face[variant] = hb_face_create_for_tables(ct_reference_table,
        (void *)CFRetain(font), (hb_destroy_func_t)CFRelease);
    hb_face_set_upem(face->hb_face[variant], CTFontGetUnitsPerEm(font));
    hb_font_t *hb = hb_font_create(face->hb_face[variant]);
    int scale = (int)lround(CTFontGetSize(font) * face->scale * 64.0);
    hb_font_set_scale(hb, scale, scale);
    copy_variations(font, hb);
    hb_font_make_immutable(hb);
    face->hb_font[variant] = hb;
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
    int pt = wui_tk_font_size_resolve(session, desc->size).pt;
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
    face->scale = (CGFloat)pixel_size / (CGFloat)pt;
    face->serial = atomic_fetch_add_explicit(&ct_face_serial, 1u, memory_order_relaxed) + 1u;
    pthread_mutex_init(&face->style_lock, NULL);
    pthread_mutex_init(&face->cascade_lock, NULL);
    return face;
}

static void ct_face_close(wui_tk_cell_font_handle *face) {
    if (!face) {
        return;
    }
    if (face->regular)     CFRelease(face->regular);
    if (face->italic)      CFRelease(face->italic);
    if (face->bold)        CFRelease(face->bold);
    if (face->bold_italic) CFRelease(face->bold_italic);
    for (int i = 0; i < WUI_TK_FONT_VARIANT_COUNT; i++) {
        hb_font_destroy(face->hb_font[i]);
        hb_face_destroy(face->hb_face[i]);
    }
    if (face->cascade_descriptors) {
        CFRelease(face->cascade_descriptors);
    }
    for (CFIndex i = 0; i < face->cascade_loaded; i++) {
        if (face->cascade_fonts[i]) {
            CFRelease(face->cascade_fonts[i]);
        }
    }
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

static CTFontRef get_style_font_locked(wui_tk_cell_font_handle *face, uint16_t style) {
    bool bold = (style & WUI_TK_FONT_STYLE_BOLD) != 0u;
    bool italic = (style & WUI_TK_FONT_STYLE_ITALIC) != 0u;
    if (bold && italic) {
        if (!face->bold_italic) {
            register_bundled_fonts(true);
            face->bold_italic = create_style_copy(face->regular,
                                                  kCTFontTraitBold | kCTFontTraitItalic);
        }
        return face->bold_italic ? face->bold_italic : face->regular;
    }
    if (bold) {
        if (!face->bold) {
            register_bundled_fonts(true);
            face->bold = create_style_copy(face->regular, kCTFontTraitBold);
        }
        return face->bold ? face->bold : face->regular;
    }
    if (italic) {
        if (!face->italic) {
            register_bundled_fonts(true);
            face->italic = create_style_copy(face->regular, kCTFontTraitItalic);
        }
        return face->italic ? face->italic : face->regular;
    }
    return face->regular;
}

static CTFontRef get_style_font(wui_tk_cell_font_handle *face, uint16_t style) {
    if (!face) {
        return NULL;
    }
    if (!(style & WUI_TK_FONT_STYLE_VARIANT_MASK)) {
        return face->regular;
    }
    pthread_mutex_lock(&face->style_lock);
    CTFontRef font = get_style_font_locked(face, style);
    pthread_mutex_unlock(&face->style_lock);
    return font;
}

static uint16_t style_for_variant(wui_tk_font_variant variant) {
    switch (variant) {
    case WUI_TK_FONT_VARIANT_BOLD:        return WUI_TK_FONT_STYLE_BOLD;
    case WUI_TK_FONT_VARIANT_ITALIC:      return WUI_TK_FONT_STYLE_ITALIC;
    case WUI_TK_FONT_VARIANT_BOLD_ITALIC: return WUI_TK_FONT_STYLE_VARIANT_MASK;
    default:                              return 0u;
    }
}

static hb_font_t *ct_ensure_hb(wui_tk_cell_font_handle *face, wui_tk_font_variant variant) {
    if (!face) {
        return NULL;
    }
    pthread_mutex_lock(&face->style_lock);
    if (!face->hb_font[variant]) {
        CTFontRef font = get_style_font_locked(face, style_for_variant(variant));
        if (font) {
            ct_open_hb(face, variant, font);
        }
    }
    hb_font_t *hb = face->hb_font[variant];
    pthread_mutex_unlock(&face->style_lock);
    return hb;
}

struct ct_scratch {
    uint8_t *pixels;
    CGContextRef context;
    size_t row_bytes;
    int width;
    int height;
    bool color;
};

static _Thread_local struct ct_scratch ct_gray_scratch;
static _Thread_local struct ct_scratch ct_color_scratch;
static _Thread_local struct ct_scratch ct_bounds_scratch;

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

static CGContextRef ct_scratch_get(struct ct_scratch *scratch, bool color,
                                   int width, int height, size_t *row_bytes) {
    ct_ensure_worker_cleanup();
    if (width <= 0 || height <= 0) {
        return NULL;
    }
    int capacity = 64;
    while (capacity < width && capacity <= INT_MAX / 2) {
        capacity *= 2;
    }
    if (!scratch->context || scratch->height != height || scratch->width < width ||
        scratch->color != color) {
        if (scratch->context) CGContextRelease(scratch->context);
        free(scratch->pixels);
        memset(scratch, 0, sizeof(*scratch));
        scratch->width = capacity;
        scratch->height = height;
        scratch->color = color;
        size_t bpp = color ? 4u : 1u;
        scratch->row_bytes = ((size_t)capacity * bpp + 15u) & ~(size_t)15u;
        scratch->pixels = (uint8_t *)calloc(scratch->row_bytes, (size_t)height);
        if (!scratch->pixels) {
            memset(scratch, 0, sizeof(*scratch));
            return NULL;
        }
        CGColorSpaceRef space = color ? CGColorSpaceCreateWithName(kCGColorSpaceSRGB) : NULL;
        scratch->context = CGBitmapContextCreate(scratch->pixels, (size_t)capacity, (size_t)height, 8,
            scratch->row_bytes, space,
            color ? (kCGBitmapByteOrder32Host | (CGBitmapInfo)kCGImageAlphaPremultipliedFirst)
                  : (CGBitmapInfo)kCGImageAlphaOnly);
        if (space) CGColorSpaceRelease(space);
        if (!scratch->context) {
            free(scratch->pixels);
            memset(scratch, 0, sizeof(*scratch));
            return NULL;
        }
    }
    *row_bytes = scratch->row_bytes;
    CGContextSaveGState(scratch->context);
    CGContextSetTextMatrix(scratch->context, CGAffineTransformIdentity);
    CGContextClearRect(scratch->context, CGRectMake(0, 0, scratch->width, scratch->height));
    return scratch->context;
}

static void ct_scratch_put(struct ct_scratch *scratch) {
    CGContextRestoreGState(scratch->context);
}

static void ct_scratch_destroy(struct ct_scratch *scratch) {
    if (scratch->context) CGContextRelease(scratch->context);
    free(scratch->pixels);
    memset(scratch, 0, sizeof(*scratch));
}

static void ct_draw_single_glyph(CGContextRef ctx, CTFontRef font, CGGlyph gid) {
    CGPoint pos = CGPointZero;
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

static void ct_configure_synthetic_bold(CGContextRef ctx, CTFontRef font, CGFloat scale) {
    CGContextSetTextDrawingMode(ctx, kCGTextFillStroke);
    CGContextSetLineWidth(ctx, fmax(0.5 / scale, CTFontGetSize(font) * 0.04));
}

static bool ct_rasterize_ink(const wui_tk_font_session *session, CTFontRef font,
                             CGGlyph gid, CTLineRef line,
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
    CGContextRef ctx = ct_scratch_get(scratch, color, span, rows, &row_bytes);
    if (!ctx) {
        goto done;
    }
    uint8_t *pixels = scratch->pixels;
    ct_configure_context(session, ctx, color);
    if (color) CGContextSetRGBFillColor(ctx, 1, 1, 1, 1);
    else CGContextSetGrayFillColor(ctx, 1, 1);
    CTFontRef draw_font = font;
    if (!draw_font && line) {
        CFArrayRef line_runs = CTLineGetGlyphRuns(line);
        if (CFArrayGetCount(line_runs)) {
            CTRunRef run = (CTRunRef)CFArrayGetValueAtIndex(line_runs, 0);
            draw_font = (CTFontRef)CFDictionaryGetValue(CTRunGetAttributes(run), kCTFontAttributeName);
        }
    }
    if ((style & WUI_TK_FONT_STYLE_BOLD) && draw_font &&
        !(CTFontGetSymbolicTraits(draw_font) & kCTFontTraitBold)) {
        ct_configure_synthetic_bold(ctx, draw_font, units);
    }
    CGContextTranslateCTM(ctx, (dst_x - span_l) - left * scale,
                          rows - dst_y - above * scale);
    CGContextScaleCTM(ctx, scale * units, scale * units);
    if (phase) {
        CGContextTranslateCTM(ctx, phase * 0.25, 0);
    }
    if (line) {
        CGContextSetTextPosition(ctx, 0, 0);
        CTLineDraw(line, ctx);
    } else {
        ct_draw_single_glyph(ctx, font, gid);
    }
    ct_scratch_put(scratch);
    out->x_offset = (int16_t)span_l;
    out->advance = (int16_t)advance;
    out->has_color = color ? 1u : 0u;
    for (int y = 0; y < rows; y++) {
        for (int x = 0; x < span; x++) {
            uint8_t a;
            if (color) {
                const uint32_t *p = (const uint32_t *)(pixels + (size_t)y * row_bytes);
                uint32_t px = p[x];
                out->color[(size_t)y * (size_t)span + (size_t)x] = px;
                a = (uint8_t)(px >> 24);
            } else {
                a = pixels[(size_t)y * row_bytes + (size_t)x];
                out->alpha[y][x] = a;
            }
            if (a) {
                wui_tk_glyph_mark(out, y, x);
            }
        }
    }
    ok = true;
done:
    return ok;
}

static bool ct_rasterize_cluster(wui_tk_font_session *session, CTFontRef font,
                                 CGFloat units, uint32_t cp,
                                 uint16_t style, uint8_t phase,
                                 const wui_tk_cell_metrics *m, wui_tk_glyph *out) {
    CFStringRef string = ct_string(session, &cp, 1, NULL);
    if (!string) {
        return false;
    }
    CTLineRef line = ct_line(font, string);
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
    struct ct_scratch *bounds_scratch = &ct_bounds_scratch;
    size_t row_bytes = 0u;
    CGContextRef bounds_context = ct_scratch_get(bounds_scratch, color, 1, 1, &row_bytes);
    if (!bounds_context) {
        CFRelease(line);
        return false;
    }
    ct_configure_context(session, bounds_context, color);
    CGRect bb = ct_device_rect(CTLineGetImageBounds(line, bounds_context), units);
    ct_scratch_put(bounds_scratch);
    int advance = (int)lround(CTLineGetTypographicBounds(line, NULL, NULL, NULL) * units);
    bool ok = ct_rasterize_ink(session, NULL, 0, line, bb, advance, phase, units, color,
                               style, m, out);
    CFRelease(line);
    return ok;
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
    CTFontRef font = get_style_font(face, style);
    if (wui_tk_grapheme_is_handle(cp)) {
        return ct_rasterize_cluster(face->session, font, face->scale, cp, style, phase, m, out);
    }
    UniChar chars[2];
    CFIndex count = 0;
    if (cp <= 0xFFFFu) {
        if (cp >= 0xD800u && cp <= 0xDFFFu) return false;
        chars[0] = (UniChar)cp;
        count = 1;
    } else if (cp <= 0x10FFFFu) {
        uint32_t value = cp - 0x10000u;
        chars[0] = (UniChar)(0xD800u + (value >> 10));
        chars[1] = (UniChar)(0xDC00u + (value & 0x3FFu));
        count = 2;
    } else {
        return false;
    }
    CTFontRef matched = NULL;
    CGGlyph gids[2] = { 0, 0 };
    if (CTFontGetGlyphsForCharacters(font, chars, gids, count) && gids[0]) {
        matched = (CTFontRef)CFRetain(font);
    } else {
        pthread_mutex_lock(&face->cascade_lock);
        for (CFIndex i = 0; i < face->cascade_loaded; i++) {
            CTFontRef fb = face->cascade_fonts[i];
            if (fb && CTFontGetGlyphsForCharacters(fb, chars, gids, count) && gids[0]) {
                matched = (CTFontRef)CFRetain(fb);
                break;
            }
        }
        if (!matched && !face->cascade_descriptors) {
            face->cascade_descriptors = CTFontCopyDefaultCascadeListForLanguages(face->regular, NULL);
        }
        if (!matched && face->cascade_descriptors) {
            CFIndex total = CFArrayGetCount(face->cascade_descriptors);
            while (!matched && face->cascade_loaded < total &&
                   face->cascade_loaded < CT_CASCADE_MAX) {
                CTFontDescriptorRef desc = (CTFontDescriptorRef)CFArrayGetValueAtIndex(
                    face->cascade_descriptors, face->cascade_loaded);
                CTFontRef fb = CTFontCreateWithFontDescriptor(desc, CTFontGetSize(face->regular), NULL);
                face->cascade_fonts[face->cascade_loaded++] = fb;
                if (fb && CTFontGetGlyphsForCharacters(fb, chars, gids, count) && gids[0]) {
                    matched = (CTFontRef)CFRetain(fb);
                    break;
                }
            }
        }
        pthread_mutex_unlock(&face->cascade_lock);
        if (!matched) {
            UniChar copy[2] = { chars[0], count == 2 ? chars[1] : 0 };
            CFStringRef string = CFStringCreateWithCharacters(kCFAllocatorDefault, copy, count);
            if (!string) return false;
            matched = CTFontCreateForString(font, string, CFRangeMake(0, count));
            CFRelease(string);
        }
    }
    if (!matched) {
        return false;
    }
    bool ok = false;
    if (gids[0] || (CTFontGetGlyphsForCharacters(matched, chars, gids, count) && gids[0])) {
        CGRect bb;
        CGSize advance;
        CTFontGetBoundingRectsForGlyphs(matched, kCTFontOrientationHorizontal, gids, &bb, 1);
        if ((style & WUI_TK_FONT_STYLE_BOLD) &&
            !(CTFontGetSymbolicTraits(matched) & kCTFontTraitBold)) {
            CGFloat lw = fmax(0.5 / face->scale, CTFontGetSize(matched) * 0.04) * face->scale;
            CGFloat pad = ceil(lw * 0.5);
            bb = CGRectInset(bb, -pad, -pad);
        }
        CTFontGetAdvancesForGlyphs(matched, kCTFontOrientationHorizontal, gids, &advance, 1);
        bool color = (CTFontGetSymbolicTraits(matched) & kCTFontTraitColorGlyphs) != 0;
        ok = ct_rasterize_ink(face->session, matched, gids[0], NULL,
                              ct_device_rect(bb, face->scale),
                              (int)lround(advance.width * face->scale), phase,
                              face->scale, color, style, m, out);
    }
    CFRelease(matched);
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

#define CT_RASTER_CACHE 512
#define CT_RASTER_PROBES 8

static _Thread_local struct ct_raster *ct_rasters;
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
    hb_buffer_destroy(ct_buffer);
    ct_buffer = NULL;
    ct_scratch_destroy(&ct_gray_scratch);
    ct_scratch_destroy(&ct_color_scratch);
    ct_scratch_destroy(&ct_bounds_scratch);
    ct_use_pass = 0u;
}

static const struct ct_raster *ct_raster_gid(const wui_tk_cell_font_handle *face,
                                             wui_tk_font_variant variant,
                                             CTFontRef font, CGGlyph gid) {
    if (!ct_rasters && !(ct_rasters = (struct ct_raster *)calloc(CT_RASTER_CACHE, sizeof(*ct_rasters)))) {
        return NULL;
    }
    uint32_t h = (face->serial * 2654435761u) ^ ((uint32_t)gid * 40503u) ^
                 ((uint32_t)variant << 28) ^ (uint32_t)CFHash(font);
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

    CGRect bb = CGRectNull;
    CTFontGetBoundingRectsForGlyphs(font, kCTFontOrientationHorizontal, &gid, &bb, 1);
    bb = ct_device_rect(bb, face->scale);
    if (!CGRectIsNull(bb) && bb.size.width > 0.0 && bb.size.height > 0.0) {
        bool synth_bold = (variant & WUI_TK_FONT_VARIANT_BOLD) &&
                          !(CTFontGetSymbolicTraits(font) & kCTFontTraitBold);
        int pad = 0;
        if (synth_bold) {
            CGFloat lw = fmax(0.5 / face->scale, CTFontGetSize(font) * 0.04) * face->scale;
            pad = (int)ceil(lw * 0.5);
        }
        r->left = (int)floor(bb.origin.x) - pad;
        r->above = (int)ceil(bb.origin.y + bb.size.height) + pad;
        r->w = (int)ceil(bb.origin.x + bb.size.width) + pad - r->left;
        r->h = r->above - ((int)floor(bb.origin.y) - pad);
        size_t row_bytes = 0u;
        r->alpha = (uint8_t *)calloc((size_t)r->w, (size_t)r->h);
        if (!r->alpha) {
            return NULL;
        }
        CGContextRef ctx = ct_scratch_get(&ct_gray_scratch, false, r->w, r->h, &row_bytes);
        if (!ctx) {
            return NULL;
        }
        uint8_t *scratch = ct_gray_scratch.pixels;
        ct_configure_context(face->session, ctx, false);
        CGContextSetGrayFillColor(ctx, 1.0, 1.0);
        if (synth_bold) {
            ct_configure_synthetic_bold(ctx, font, face->scale);
        }
        CGContextTranslateCTM(ctx, -r->left, r->h - r->above);
        CGContextScaleCTM(ctx, face->scale, face->scale);
        ct_draw_single_glyph(ctx, font, gid);
        ct_scratch_put(&ct_gray_scratch);
        for (int y = 0; y < r->h; y++) {
            memcpy(r->alpha + (size_t)y * (size_t)r->w,
                   scratch + (size_t)y * row_bytes, (size_t)r->w);
        }
    }
    r->valid = true;
    return r;
}

static void ct_blit_direct(wui_tk_glyph *g, const struct ct_raster *src, const wui_tk_font_box *dst) {
    int sw = src->w, sh = src->h;
    int r0 = dst->y < 0 ? -dst->y : 0;
    int rows = wui_tk_glyph_rows(g);
    int r1 = dst->y + sh > rows ? rows - dst->y : sh;
    int c0 = dst->x < 0 ? -dst->x : 0;
    int c1 = dst->x + sw > (int)g->width ? (int)g->width - dst->x : sw;
    if (r0 >= r1 || c0 >= c1) {
        return;
    }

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
                    const struct ct_raster *src, const wui_tk_font_box *dst) {
    if (!src || !src->alpha || dst->w <= 0 || dst->h <= 0 || src->w <= 0 || src->h <= 0) {
        return;
    }
    if (dst->w == src->w && dst->h == src->h) {
        ct_blit_direct(g, src, dst);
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
        fit.w = (run_w * rows / run_h > 0) ? (run_w * rows / run_h) : 1;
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
    uint8_t covered[WUI_TK_FONT_RUN_MAX] = {0};
    for (int i = 0; i < drawn; i++) {
        const wui_tk_font_box *b = &ink[i].box;
        wui_tk_font_box dst = {
            fit.x + (b->x - left) * fit.w / run_w,
            fit.y + (b->y - top) * fit.h / run_h,
            (b->w * fit.w / run_w > 0) ? (b->w * fit.w / run_w) : 1,
            (b->h * fit.h / run_h > 0) ? (b->h * fit.h / run_h) : 1
        };
        if (dst.x < 0) {
            dst.x = 0;
        }
        int first = dst.x / cw;
        int last = (dst.x + dst.w - 1) / cw;
        if (last >= n_cells) last = n_cells - 1;
        for (int c = first; c <= last; c++) {
            wui_tk_font_box slice = dst;
            slice.x -= c * cw;
            ct_blit(session, &cells[c], ink[i].ras, &slice);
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
    return true;
}

static wui_tk_font_run_result ct_shape_fallback(wui_tk_cell_font_handle *face,
                                                const wui_tk_font_window *w,
                                                const wui_tk_cell_metrics *m,
                                                wui_tk_glyph *cells) {
    int cell_map[WUI_TK_FONT_RUN_MAX * WUI_TK_GRAPHEME_MAX_LEN * 2];
    CFStringRef string = ct_string(face->session, w->cps, w->len, cell_map);
    if (!string) {
        return WUI_TK_FONT_RUN_UNAVAILABLE;
    }
    CFIndex units = CFStringGetLength(string);
    CTLineRef line = ct_line(get_style_font(face, w->style), string);
    CFRelease(string);
    if (!line) {
        return WUI_TK_FONT_RUN_UNAVAILABLE;
    }
    struct ct_ink ink[WUI_TK_FONT_RUN_MAX * WUI_TK_GRAPHEME_MAX_LEN];
    CGFloat primary[WUI_TK_FONT_RUN_MAX * WUI_TK_GRAPHEME_MAX_LEN * 2];
    CGFloat secondary_offsets[WUI_TK_FONT_RUN_MAX * WUI_TK_GRAPHEME_MAX_LEN * 2];
    bool offset_valid[WUI_TK_FONT_RUN_MAX * WUI_TK_GRAPHEME_MAX_LEN * 2] = {0};
    if (units > WUI_TK_FONT_RUN_MAX * WUI_TK_GRAPHEME_MAX_LEN * 2) {
        CFRelease(line);
        return WUI_TK_FONT_RUN_UNAVAILABLE;
    }
    int drawn = 0;
    wui_tk_font_run_result result = WUI_TK_FONT_RUN_UNAVAILABLE;
    ct_use_pass++;
    CFArrayRef runs = CTLineGetGlyphRuns(line);
    for (CFIndex i = 0; i < CFArrayGetCount(runs); i++) {
        CTRunRef run = (CTRunRef)CFArrayGetValueAtIndex(runs, i);
        CTFontRef font = (CTFontRef)CFDictionaryGetValue(
            CTRunGetAttributes(run), kCTFontAttributeName);
        if (!font || (CTFontGetSymbolicTraits(font) & kCTFontTraitColorGlyphs)) {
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
        bool rtl = (CTRunGetStatus(run) & kCTRunStatusRightToLeft) != 0;
        for (CFIndex k = 0; k < count; k++) {
            CFIndex index = indices[k];
            if (index < 0 || index >= units || !gids[k]) {
                goto done;
            }
            int c = cell_map[index] - w->core;
            if (c < 0 || c >= w->core_len) {
                continue;
            }
            const struct ct_raster *r = ct_raster_gid(face, wui_tk_font_variant_of(w->style), font, gids[k]);
            if (!r) {
                goto done;
            }
            if (!r->w || !r->h) {
                continue;
            }
            if (drawn == WUI_TK_FONT_RUN_MAX * WUI_TK_GRAPHEME_MAX_LEN) {
                goto done;
            }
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
            ink[drawn++] = (struct ct_ink){
                .ras = r,
                .box = {
                    c * m->cell_w + (int)lround((positions[k].x - anchor) * face->scale) + r->left,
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

static uint64_t ct_scan_run(wui_tk_font_session *session, const uint32_t *cps, int len,
                            uint16_t style, uint64_t *hash, int *dead_at) {
    (void)session;
    uint64_t h = wui_tk_hash64_step(WUI_TK_HASH64_BASIS, style);
    for (int i = 0; i < len; i++) {
        h = wui_tk_hash64_step(h, cps[i]);
    }
    if (hash) {
        *hash = h;
    }
    if (dead_at) {
        *dead_at = -1;
    }
    return UINT64_MAX;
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
    CTFontRef font = get_style_font(face, w->style);
    hb_font_t *hb = ct_ensure_hb(face, variant);
    if (!font || !hb || (CTFontGetSymbolicTraits(font) & kCTFontTraitColorGlyphs)) {
        return WUI_TK_FONT_RUN_UNAVAILABLE;
    }

    for (int i = 0; i < w->len; i++) {
        if (wui_tk_grapheme_is_handle(w->cps[i])) {
            return ct_shape_fallback(face, w, m, cells);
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
        hb_codepoint_t nominal = 0u;
        hb_font_get_nominal_glyph(hb, w->cps[info[k].cluster], &nominal);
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
        const struct ct_raster *r = ct_raster_gid(face, variant, font, (CGGlyph)info[k].codepoint);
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
    return hb_face_reference(face->hb_face[variant]);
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
