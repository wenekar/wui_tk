/* Shared Fontconfig retain and session-pin helpers for white-box tests on FreeType platforms.
 * Avoids pulling FreeType/HarfBuzz headers into targets that do not expose their include paths
 * and compiles to no-ops on macOS (CoreText) and Windows (DirectWrite). */

#ifndef WUI_TK_TESTS_FONT_FC_PIN_H
#define WUI_TK_TESTS_FONT_FC_PIN_H

#include "wui_tk/font.h"

#include <stdbool.h>

#if !defined(_WIN32) && !defined(__APPLE__) && \
    !defined(WUI_TK_USE_CORETEXT) && !defined(WUI_TK_USE_DIRECTWRITE)

extern bool wui_tk_fc_retain(void);
extern void wui_tk_fc_release_ref(void);
extern bool wui_tk_ft_fc_pin(wui_tk_font_session *session);
extern void wui_tk_ft_fc_unpin(wui_tk_font_session *session);

static inline bool wui_tk_test_fc_retain(void) {
    return wui_tk_fc_retain();
}

static inline void wui_tk_test_fc_release(bool retained) {
    if (retained) {
        wui_tk_fc_release_ref();
    }
}

static inline bool wui_tk_test_fc_pin(wui_tk_font_session *session) {
    return session && wui_tk_ft_fc_pin(session);
}

static inline void wui_tk_test_fc_unpin(wui_tk_font_session *session, bool pinned) {
    if (session && pinned) {
        wui_tk_ft_fc_unpin(session);
    }
}

#else

static inline bool wui_tk_test_fc_retain(void) {
    return false;
}

static inline void wui_tk_test_fc_release(bool retained) {
    (void)retained;
}

static inline bool wui_tk_test_fc_pin(wui_tk_font_session *session) {
    (void)session;
    return false;
}

static inline void wui_tk_test_fc_unpin(wui_tk_font_session *session, bool pinned) {
    (void)session;
    (void)pinned;
}

#endif

#endif /* WUI_TK_TESTS_FONT_FC_PIN_H */
