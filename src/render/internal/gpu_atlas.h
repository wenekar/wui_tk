/* Backend half of dirty-rect glyph atlas synchronization. */

#ifndef WUI_TK_RENDER_INTERNAL_GPU_ATLAS_H
#define WUI_TK_RENDER_INTERNAL_GPU_ATLAS_H

#include "font/internal/font_system.h"
#include "wui_tk/geom.h"
#include "wui_tk/gpu.h"

typedef struct wui_tk_gpu_atlas_dirty {
    wui_tk_rect2i r8_rect;
    uint32_t r8_flags;
    uint64_t r8_base_serial;
    wui_tk_rect2i rgba8_rect;
    uint32_t rgba8_flags;
    uint64_t rgba8_base_serial;
    uint64_t rgba8_serial;
} wui_tk_gpu_atlas_dirty;

wui_tk_status wui_tk_gpu_sync_glyph_atlas_dirty(
    wui_tk_gpu_context *ctx,
    const wui_tk_glyph_atlas_view *atlas,
    const wui_tk_gpu_atlas_dirty *dirty);

#endif /* WUI_TK_RENDER_INTERNAL_GPU_ATLAS_H */
