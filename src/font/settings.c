/* Bundled cell-font settings application helper. */

#include "wui_tk/font.h"

#include <string.h>

static bool family_differs(const char *a, const char *b) {
    return (a || b) && (!a || !b || strcmp(a, b) != 0);
}

void wui_tk_font_apply_settings(const wui_tk_font_settings *prev,
                                 const wui_tk_font_settings *next) {
    if (!next) {
        return;
    }
    if (!prev) {
        wui_tk_font_set_family(next->cell_family);
        wui_tk_font_set_configured_size(next->cell_size_pt);
        wui_tk_font_global_set_hint_style(next->hinting);
        wui_tk_font_global_set_aa_mode(next->antialias);
        wui_tk_font_set_smoothing(next->smoothing);
        return;
    }
    if (family_differs(prev->cell_family, next->cell_family)) {
        wui_tk_font_set_family(next->cell_family);
    }
    if (prev->cell_size_pt != next->cell_size_pt) {
        wui_tk_font_set_configured_size(next->cell_size_pt);
    }
    if (prev->hinting != next->hinting) {
        wui_tk_font_global_set_hint_style(next->hinting);
    }
    if (prev->antialias != next->antialias) {
        wui_tk_font_global_set_aa_mode(next->antialias);
    }
    if (prev->smoothing != next->smoothing) {
        wui_tk_font_set_smoothing(next->smoothing);
    }
}
