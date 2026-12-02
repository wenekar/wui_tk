#ifndef WUI_TK_RENDER_INTERNAL_METAL_TARGET_H
#define WUI_TK_RENDER_INTERNAL_METAL_TARGET_H

#include "wui_tk/gpu.h"

typedef struct wui_tk_metal_drawable_result {
    wui_tk_status status;
    uint64_t start_ns;
    uint64_t end_ns;
    uint32_t width;
    uint32_t height;
} wui_tk_metal_drawable_result;

/* Starts one acquisition, or collects its result after a wake. Returns false
 * while the worker is acquiring. The wake must be safe to call from the worker
 * and its userdata must remain valid until the target is destroyed. Present
 * consumes the reservation. Cancel it if the app skips the frame. */
bool wui_tk_metal_target_prepare(
    wui_tk_gpu_target *target, void (*wake)(void *), void *userdata,
    wui_tk_metal_drawable_result *result);
void wui_tk_metal_target_cancel(wui_tk_gpu_target *target);

typedef struct wui_tk_metal_frame_timing {
    uint64_t frame;
    uint64_t acquire_start_ns;
    uint64_t acquire_end_ns;
    uint64_t input_sample_ns;
    uint64_t pointer_queued_ns;
    uint64_t pointer_delivered_ns;
    uint64_t refresh_hint_ns;
    uint64_t submit_start_ns;
    uint64_t slot_wait_ns;
    uint64_t commit_ns;
    uint64_t end_ns;
    uint32_t pointer_moves;
    bool left_down;
    bool display_sync;
} wui_tk_metal_frame_timing;

bool wui_tk_metal_target_open_frame_log(wui_tk_gpu_target *target, const char *path);
/* The logger copies the timing. result names the outcome and must have static storage. */
void wui_tk_metal_target_log_frame(
    wui_tk_gpu_target *target, wui_tk_metal_frame_timing timing,
    const char *result, wui_tk_status status);
wui_tk_status wui_tk_metal_target_present_frame(
    wui_tk_gpu_target *target, const wui_tk_scene *scene, float dpr,
    wui_tk_color clear, uint32_t frame_time_ms, wui_tk_metal_frame_timing *timing);

#endif
