/* Retained cell-font instance resolver for grid and scene text descriptors. */

#ifndef WUI_TK_FONT_INTERNAL_CELL_RESOLVER_H
#define WUI_TK_FONT_INTERNAL_CELL_RESOLVER_H

#include "font/internal/cell_font.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Releases every instance the resolver retains for session. Teardown calls it before the
 * remaining instances are freed. */
void wui_tk_grid_font_release_all(wui_tk_font_session *session);

/* Test hook: returns how many instances the resolver currently retains for session. */
int wui_tk_grid_font_test_retained(const wui_tk_font_session *session);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_FONT_INTERNAL_CELL_RESOLVER_H */
