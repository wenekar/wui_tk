/* Backend half of wui_tk_gpu_register_external(). render.c checks the fields every backend
 * shares (context, size, flags, reserved); each backend then checks and registers its own. */

#ifndef WUI_TK_RENDER_INTERNAL_GPU_EXTERNAL_H
#define WUI_TK_RENDER_INTERNAL_GPU_EXTERNAL_H

#include "wui_tk/gpu.h"

wui_tk_image_handle wui_tk_gpu_backend_register_external(
    wui_tk_gpu_context *ctx, const wui_tk_external_image_desc *desc);

#endif
