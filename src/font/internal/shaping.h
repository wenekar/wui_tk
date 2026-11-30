/* Shared HarfBuzz shaping helper suppressing ligatures across long '=' runs. */

#ifndef WUI_TK_FONT_INTERNAL_SHAPING_H
#define WUI_TK_FONT_INTERNAL_SHAPING_H

#include "font/internal/cell_font.h"

#if !defined(WUI_TK_USE_DIRECTWRITE)
#include <hb.h>

static inline void wui_tk_cell_shape_text(hb_font_t *font, hb_buffer_t *buffer,
                                          const uint32_t *cps, int len) {
    static const hb_tag_t tags[] = {
        HB_TAG('c', 'a', 'l', 't'), HB_TAG('l', 'i', 'g', 'a'),
        HB_TAG('c', 'l', 'i', 'g'), HB_TAG('d', 'l', 'i', 'g'),
        HB_TAG('c', 'c', 'm', 'p')
    };
    hb_feature_t features[WUI_TK_FONT_RUN_MAX / 4 * 5];
    unsigned count = 0u;
    for (int i = 0; i < len;) {
        if (cps[i] != (uint32_t)'=') {
            i++;
            continue;
        }
        int start = i;
        while (i < len && cps[i] == (uint32_t)'=') {
            i++;
        }
        if (i - start < 4) {
            continue;
        }
        for (unsigned k = 0u; k < (unsigned)(sizeof(tags) / sizeof(tags[0])); k++) {
            features[count++] = (hb_feature_t){ tags[k], 0u, (unsigned)start, (unsigned)i };
        }
    }
    hb_shape(font, buffer, features, count);
}
#endif

#endif /* WUI_TK_FONT_INTERNAL_SHAPING_H */
