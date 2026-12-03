/* Image handle packed into a textured wui_tk_instance. */

#ifndef WUI_TK_RENDER_INTERNAL_INSTANCE_IMAGE_H
#define WUI_TK_RENDER_INTERNAL_INSTANCE_IMAGE_H

#include "wui_tk/color.h"
#include "wui_tk/handle.h"
#include "wui_tk/scene.h"

static inline bool wui_tk_instance_is_textured(const wui_tk_instance *inst) {
    wui_tk_primitive_kind kind = wui_tk_unpack_primitive_kind(inst->kind_and_corners);
    return kind == WUI_TK_PRIM_TEXTURED || kind == WUI_TK_PRIM_TEXTURED_NEAREST;
}

static inline wui_tk_image_handle wui_tk_instance_image(const wui_tk_instance *inst) {
    return (wui_tk_image_handle){
        .index = inst->anim_start_ms,
        .generation = wui_tk_color_to_rgba32_le(inst->border_to),
    };
}

#endif /* WUI_TK_RENDER_INTERNAL_INSTANCE_IMAGE_H */
