/* Core-to-core font SPI for shared font system access and glyph atlas synchronization. */

#ifndef WUI_TK_FONT_SPI_ATLAS_H
#define WUI_TK_FONT_SPI_ATLAS_H

#include "wui_tk/font.h"
#include "wui_tk/geom.h"
#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque handle owning font faces, shaping state, and the GPU-uploadable glyph atlas. */
typedef struct wui_tk_font_system wui_tk_font_system;

/* Dirty state flags reported by wui_tk_glyph_atlas.dirty_flags. */
typedef enum wui_tk_atlas_dirty_flag {
    WUI_TK_ATLAS_DIRTY_NONE = 0,
    WUI_TK_ATLAS_DIRTY_REGION = 1 << 0,
    WUI_TK_ATLAS_DIRTY_FULL = 1 << 1
} wui_tk_atlas_dirty_flag;

/* Snapshot view of the R8 and RGBA8 glyph atlas pixel buffers and dirty upload state.
 * Pointers stay valid until the next shaping or atlas-mutating call on the owning font system. */
typedef struct wui_tk_glyph_atlas {
    const uint8_t *r8_pixels;
    const uint8_t *rgba8_pixels;
    uint32_t width;
    uint32_t height;
    uint32_t r8_stride;
    uint32_t rgba8_stride;
    uint64_t upload_serial;
    uint64_t dirty_base_serial;
    wui_tk_rect2i dirty_rect;
    uint32_t dirty_flags;
    uint64_t rgba8_upload_serial;
    uint64_t rgba8_dirty_base_serial;
    wui_tk_rect2i rgba8_dirty_rect;
    uint32_t rgba8_dirty_flags;
} wui_tk_glyph_atlas;

/* Returns the role-based font system of session without creating it, or NULL when session is
 * NULL or its role-based font system does not exist. */
wui_tk_font_system *wui_tk_font_shared_system_peek(const wui_tk_font_session *session);

/* Fills *out_atlas with current R8/RGBA8 glyph atlas dimensions, pixel pointers, and dirty rect. */
wui_tk_status wui_tk_font_get_atlas(
    const wui_tk_font_system *sys,
    wui_tk_glyph_atlas *out_atlas);

/* Marks atlas pixels up through upload_serial as uploaded, clearing dirty state when serial matches. */
void wui_tk_font_atlas_mark_uploaded(wui_tk_font_system *sys, uint64_t upload_serial);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_FONT_SPI_ATLAS_H */
