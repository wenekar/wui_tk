/* Translation of scene image handles into a GPU context's own image handles. */

#ifndef WUI_TK_RENDER_INTERNAL_GPU_IMAGE_RESOLVE_H
#define WUI_TK_RENDER_INTERNAL_GPU_IMAGE_RESOLVE_H

#include "wui_tk/gpu.h"
#include "wui_tk/handle.h"

/* Returns the handle of ctx's image pool that draws for handle, handle itself when the resolver
 * does not own it, or the nil handle when handle is stale. */
typedef wui_tk_image_handle (*wui_tk_gpu_image_resolve_fn)(
    void *user, wui_tk_image_handle handle);

/* Installs fn on ctx for every scene image lookup; NULL removes it. The renderer that owns ctx
 * installs it so scenes can reference renderer images. */
void wui_tk_gpu_set_image_resolver(
    wui_tk_gpu_context *ctx, wui_tk_gpu_image_resolve_fn fn, void *user);

#endif /* WUI_TK_RENDER_INTERNAL_GPU_IMAGE_RESOLVE_H */
