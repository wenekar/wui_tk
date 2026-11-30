/* Retained cell-font instance resolver for grid and scene text descriptors. */

#ifndef WUI_TK_FONT_INTERNAL_CELL_RESOLVER_H
#define WUI_TK_FONT_INTERNAL_CELL_RESOLVER_H

#include "font/internal/cell_font.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Resolves font to a retained cell-font instance and returns it borrowed. A
 * size_pt at or below 0 selects the current configured size and a scale_120 of
 * 0 selects 120; the resolver normalizes both before the lookup. The resolver
 * initializes the cell-font backend on demand, refreshes a stale instance, and
 * keeps every resolved instance alive until eviction or teardown releases it,
 * so a caller must not hold the pointer across enough other resolves to evict
 * it. Returns NULL when the cell-font backend cannot initialize or the
 * instance cannot be created. Main thread only. */
wui_tk_font_instance *wui_tk_grid_font_resolve(const wui_tk_grid_font *font);

/* Releases every instance the resolver retains. Teardown calls it before the
 * remaining instances are freed. */
void wui_tk_grid_font_release_all(void);

/* Test hook: returns how many instances the resolver currently retains. */
int wui_tk_grid_font_test_retained(void);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_FONT_INTERNAL_CELL_RESOLVER_H */
