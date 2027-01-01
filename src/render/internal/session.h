/* Timings for public renderer calls. Internal raster passes share the enclosing span. */

#ifndef WUI_TK_RENDER_INTERNAL_SESSION_H
#define WUI_TK_RENDER_INTERNAL_SESSION_H

#include "base/spi/session.h"
#include "wui_tk/gpu.h"

struct wui_tk_render_span {
    wui_tk_session *session;
    uint64_t start_ns;
};

static inline struct wui_tk_render_span wui_tk_render_begin(void) {
    wui_tk_session *session = wui_tk_session_current();
    return (struct wui_tk_render_span){ session, session ? wui_tk_time_now_ns() : 0u };
}

static inline const char *wui_tk_render_backend(const wui_tk_gpu_context *gpu, bool cpu_pixels) {
    switch (wui_tk_gpu_backend(gpu)) {
    case WUI_TK_GPU_BACKEND_VULKAN: return cpu_pixels ? "CPU via Vulkan" : "Vulkan";
    case WUI_TK_GPU_BACKEND_METAL: return cpu_pixels ? "CPU via Metal" : "Metal";
    case WUI_TK_GPU_BACKEND_NONE: return "None";
    }
    return "GPU";
}

static inline wui_tk_status wui_tk_render_end(
    struct wui_tk_render_span span, const char *name,
    const wui_tk_gpu_context *gpu, wui_tk_status status) {
    if (span.session) {
        const char *renderer = gpu ? wui_tk_render_backend(gpu, false)
                                   : status == WUI_TK_ERR_UNSUPPORTED ? "None" : "CPU";
        wui_tk_session_render(span.session, name, span.start_ns, renderer,
                              status == WUI_TK_OK ? NULL : wui_tk_status_string(status));
    }
    return status;
}

#endif /* WUI_TK_RENDER_INTERNAL_SESSION_H */
