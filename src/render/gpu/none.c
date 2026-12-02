/* No-GPU stub implementing wui_tk_gpu_* when Vulkan and Metal are disabled. */

#include "wui_tk/gpu.h"
#include "render/internal/gpu_atlas.h"
#include "render/internal/gpu_external.h"

#include <stddef.h>

wui_tk_gpu_context *wui_tk_gpu_create(const wui_tk_gpu_desc *desc) {
    (void)desc;
    return NULL;
}

void wui_tk_gpu_destroy(wui_tk_gpu_context *ctx) {
    (void)ctx;
}

wui_tk_gpu_backend_kind wui_tk_gpu_backend(const wui_tk_gpu_context *ctx) {
    (void)ctx;
    return WUI_TK_GPU_BACKEND_NONE;
}

bool wui_tk_gpu_is_software(const wui_tk_gpu_context *ctx) {
    (void)ctx;
    return false;
}

wui_tk_str wui_tk_gpu_description(const wui_tk_gpu_context *ctx) {
    (void)ctx;
    return wui_tk_str_from(NULL, 0);
}

void *wui_tk_gpu_native_device(const wui_tk_gpu_context *ctx) {
    (void)ctx;
    return NULL;
}

uint64_t wui_tk_gpu_submitted_serial(const wui_tk_gpu_context *ctx) {
    (void)ctx;
    return 0u;
}

uint64_t wui_tk_gpu_completed_serial(const wui_tk_gpu_context *ctx) {
    (void)ctx;
    return 0u;
}

bool wui_tk_gpu_wait_serial(wui_tk_gpu_context *ctx, uint64_t serial, uint64_t timeout_ns) {
    (void)ctx;
    (void)serial;
    (void)timeout_ns;
    return false;
}

void wui_tk_gpu_collect_retirements(wui_tk_gpu_context *ctx) {
    (void)ctx;
}

size_t wui_tk_gpu_pending_retirement_count(const wui_tk_gpu_context *ctx) {
    (void)ctx;
    return 0u;
}

wui_tk_image_handle wui_tk_gpu_create_image(
    wui_tk_gpu_context *ctx, const wui_tk_image_desc *desc) {
    (void)ctx;
    (void)desc;
    return wui_tk_image_handle_nil();
}

wui_tk_status wui_tk_gpu_update_image(
    wui_tk_gpu_context *ctx, wui_tk_image_handle handle, const wui_tk_image_desc *desc) {
    (void)ctx;
    (void)handle;
    (void)desc;
    return WUI_TK_ERR_UNSUPPORTED;
}

wui_tk_image_handle wui_tk_gpu_backend_register_external(
    wui_tk_gpu_context *ctx, const wui_tk_external_image_desc *desc) {
    (void)ctx;
    (void)desc;
    return wui_tk_image_handle_nil();
}

void wui_tk_gpu_retire_image(wui_tk_gpu_context *ctx, wui_tk_image_handle handle) {
    (void)ctx;
    (void)handle;
}

bool wui_tk_gpu_is_image_valid(
    const wui_tk_gpu_context *ctx, wui_tk_image_handle handle) {
    (void)ctx;
    (void)handle;
    return false;
}

wui_tk_status wui_tk_gpu_sync_glyph_atlas_dirty(
    wui_tk_gpu_context *ctx,
    const wui_tk_glyph_atlas_view *atlas,
    const wui_tk_gpu_atlas_dirty *dirty) {
    (void)ctx;
    (void)atlas;
    (void)dirty;
    return WUI_TK_ERR_UNSUPPORTED;
}

wui_tk_status wui_tk_gpu_sync_glyph_atlas(
    wui_tk_gpu_context *ctx, const wui_tk_glyph_atlas_view *atlas) {
    return wui_tk_gpu_sync_glyph_atlas_dirty(ctx, atlas, NULL);
}

wui_tk_status wui_tk_gpu_upload_waveform_peaks(
    wui_tk_gpu_context *ctx, const uint16_t *peaks, size_t peak_count) {
    (void)ctx;
    (void)peaks;
    (void)peak_count;
    return WUI_TK_ERR_UNSUPPORTED;
}

void wui_tk_gpu_set_late_latch(
    wui_tk_gpu_context *ctx, wui_tk_late_latch_fn fn, void *user) {
    (void)ctx;
    (void)fn;
    (void)user;
}

wui_tk_gpu_target *wui_tk_gpu_target_create(
    wui_tk_gpu_context *ctx, const wui_tk_gpu_target_desc *desc) {
    (void)ctx;
    (void)desc;
    return NULL;
}

void wui_tk_gpu_target_destroy(wui_tk_gpu_target *target) {
    (void)target;
}

wui_tk_status wui_tk_gpu_target_resize(
    wui_tk_gpu_target *target, uint32_t width, uint32_t height) {
    (void)target;
    (void)width;
    (void)height;
    return WUI_TK_ERR_UNSUPPORTED;
}

wui_tk_status wui_tk_gpu_target_present(
    wui_tk_gpu_target *target, const wui_tk_scene *scene,
    float dpr, wui_tk_color clear, uint32_t frame_time_ms) {
    (void)target;
    (void)scene;
    (void)dpr;
    (void)clear;
    (void)frame_time_ms;
    return WUI_TK_ERR_UNSUPPORTED;
}

wui_tk_status wui_tk_gpu_target_capture(
    wui_tk_gpu_target *target, const wui_tk_scene *scene,
    float dpr, wui_tk_color clear, uint32_t frame_time_ms,
    uint8_t *out_rgba8, size_t out_bytes,
    uint32_t *out_width, uint32_t *out_height) {
    (void)target;
    (void)scene;
    (void)dpr;
    (void)clear;
    (void)frame_time_ms;
    (void)out_rgba8;
    (void)out_bytes;
    if (out_width) *out_width = 0u;
    if (out_height) *out_height = 0u;
    return WUI_TK_ERR_UNSUPPORTED;
}

wui_tk_status wui_tk_gpu_render_offscreen(
    wui_tk_gpu_context *ctx, const wui_tk_scene *scene,
    uint32_t width, uint32_t height, float dpr, wui_tk_color clear,
    uint8_t *out_rgba8, size_t out_bytes) {
    (void)ctx;
    (void)scene;
    (void)width;
    (void)height;
    (void)dpr;
    (void)clear;
    (void)out_rgba8;
    (void)out_bytes;
    return WUI_TK_ERR_UNSUPPORTED;
}

wui_tk_status wui_tk_gpu_render_offscreen_at(
    wui_tk_gpu_context *ctx, const wui_tk_scene *scene,
    uint32_t width, uint32_t height, float dpr, wui_tk_color clear,
    uint32_t frame_time_ms, uint8_t *out_rgba8, size_t out_bytes) {
    (void)ctx;
    (void)scene;
    (void)width;
    (void)height;
    (void)dpr;
    (void)clear;
    (void)frame_time_ms;
    (void)out_rgba8;
    (void)out_bytes;
    return WUI_TK_ERR_UNSUPPORTED;
}

wui_tk_status wui_tk_gpu_bind_external_vk_slot(
    wui_tk_gpu_context *ctx, uint8_t slot, const wui_tk_external_vk_image_desc *desc) {
    (void)ctx;
    (void)slot;
    (void)desc;
    return WUI_TK_ERR_UNSUPPORTED;
}

void wui_tk_gpu_unbind_external_slot(wui_tk_gpu_context *ctx, uint8_t slot) {
    (void)ctx;
    (void)slot;
}

void wui_tk_gpu_clear_external_slots(wui_tk_gpu_context *ctx) {
    (void)ctx;
}

void wui_tk_gpu_target_extent(
    const wui_tk_gpu_target *target, uint32_t *out_width, uint32_t *out_height) {
    (void)target;
    if (out_width) *out_width = 0u;
    if (out_height) *out_height = 0u;
}

bool wui_tk_gpu_surface_supports_mailbox(const wui_tk_gpu_context *ctx, void *vk_surface) {
    (void)ctx;
    (void)vk_surface;
    return false;
}

bool wui_tk_gpu_get_native_handles(
    const wui_tk_gpu_context *ctx, wui_tk_gpu_native_handles *out) {
    (void)ctx;
    if (out) {
        *out = (wui_tk_gpu_native_handles){0};
    }
    return false;
}

bool wui_tk_gpu_idle(wui_tk_gpu_context *ctx) {
    (void)ctx;
    return true;
}

#ifdef WUI_TK_ENABLE_CELL_GRID

wui_tk_gpu_grid_status wui_tk_gpu_draw_grid_frame(
    wui_tk_gpu_context *ctx, struct wui_tk_framebuffer *fb,
    struct wui_tk_grid_surface *surface, const wui_tk_gpu_grid_frame *frame) {
    (void)ctx;
    (void)fb;
    (void)surface;
    (void)frame;
    return WUI_TK_GPU_GRID_UNUSED;
}

wui_tk_gpu_grid_status wui_tk_gpu_present_pixels(
    wui_tk_gpu_context *ctx, struct wui_tk_grid_surface *surface,
    const struct wui_tk_framebuffer *fb, const struct wui_tk_damage *damage) {
    (void)ctx;
    (void)surface;
    (void)fb;
    (void)damage;
    return WUI_TK_GPU_GRID_UNUSED;
}

void wui_tk_gpu_grid_surface_free(void *gpu_state) {
    (void)gpu_state;
}

#endif /* WUI_TK_ENABLE_CELL_GRID */
