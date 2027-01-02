/* GPU device context, generational images, swapchain targets, and offscreen readback. */

#ifndef WUI_TK_GPU_H
#define WUI_TK_GPU_H

#include "wui_tk/color.h"
#include "wui_tk/font.h"
#include "wui_tk/handle.h"
#include "wui_tk/platform.h"
#include "wui_tk/scene.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque GPU device and command submission context. */
typedef struct wui_tk_gpu_context wui_tk_gpu_context;

/* Opaque window swapchain presentation target bound to one wui_tk_gpu_context. */
typedef struct wui_tk_gpu_target wui_tk_gpu_target;

/* Forward declarations for font atlas and cell-grid helpers. */
struct wui_tk_damage;
struct wui_tk_framebuffer;
struct wui_tk_grid_surface;
struct wui_tk_grid_view;

/* Generic Vulkan procedure pointer compatible with PFN_vkVoidFunction. */
typedef void (*wui_tk_vk_proc_fn)(void);

/* Vulkan instance procedure resolver signature matching PFN_vkGetInstanceProcAddr. */
typedef wui_tk_vk_proc_fn (*wui_tk_vk_get_instance_proc_addr_fn)(void *instance, const char *name);

/* Active GPU backend kind selected at context creation. */
typedef enum wui_tk_gpu_backend_kind {
    WUI_TK_GPU_BACKEND_NONE = 0,
    WUI_TK_GPU_BACKEND_VULKAN = 1,
    WUI_TK_GPU_BACKEND_METAL = 2
} wui_tk_gpu_backend_kind;

/* Pixel storage layout for GPU texture uploads and glyph atlas synchronization. */
typedef enum wui_tk_image_format {
    WUI_TK_IMAGE_FORMAT_RGBA8 = 0,
    WUI_TK_IMAGE_FORMAT_BGRA8 = 1,
    WUI_TK_IMAGE_FORMAT_R8 = 2,
    WUI_TK_IMAGE_FORMAT_R16F = 3
} wui_tk_image_format;

/* Glyph atlas pixel layout selectors; zero selects single-channel R8 coverage. */
typedef enum wui_tk_glyph_atlas_format {
    WUI_TK_GLYPH_ATLAS_R8 = 0,
    WUI_TK_GLYPH_ATLAS_RGBA8 = 1,
    WUI_TK_GLYPH_ATLAS_BGRA8 = 2
} wui_tk_glyph_atlas_format;

/* Configuration flags for wui_tk_gpu_desc.flags. */
typedef enum wui_tk_gpu_flag {
    WUI_TK_GPU_FLAG_NONE = 0,
    WUI_TK_GPU_FLAG_DISABLE_GPU = 1 << 0,
    /* Caller enabled VkPhysicalDeviceFeatures::dualSrcBlend on borrowed vk_device. */
    WUI_TK_GPU_FLAG_BORROWED_DUAL_SRC_BLEND = 1 << 1,
    /* Prefer FIFO on Vulkan surfaces where MAILBOX requires extra swapchain
     * images and the host can still switch to IMMEDIATE for unpaced frames. */
    WUI_TK_GPU_FLAG_PREFER_FEWER_IMAGES = 1 << 2
} wui_tk_gpu_flag;

/* GPU context creation descriptor supporting owned or borrowed Vulkan/Metal handles.
 * Zero-initialized {0} creates an owned context preferring hardware acceleration. */
typedef struct wui_tk_gpu_desc {
    uint32_t api_version;
    uint32_t flags;
    void *vk_instance;
    void *vk_physical_device;
    void *vk_device;
    void *vk_graphics_queue;
    uint32_t graphics_queue_family;
    uint32_t reserved0;
    wui_tk_vk_get_instance_proc_addr_fn vk_get_instance_proc_addr;
    void *metal_device;
    wui_tk_str preferred_device_name;
    bool allow_software_vulkan;
    bool enable_validation;
    uint8_t reserved1[6];
} wui_tk_gpu_desc;

/* Texture creation or update descriptor for wui_tk_gpu_create_image() and update.
 * Zero-initialized {0} represents an empty RGBA8 descriptor. */
typedef struct wui_tk_image_desc {
    uint32_t width;
    uint32_t height;
    uint32_t stride_bytes;
    uint32_t format;
    uint32_t flags;
    uint32_t reserved;
    wui_tk_bytes pixels;
} wui_tk_image_desc;

/* Borrowed external Vulkan image descriptor for wui_tk_gpu_register_external_vk(); superseded by
 * wui_tk_external_image_desc.
 * Caller retains ownership of vk_image_view, vk_image, and wait_semaphore. */
typedef struct wui_tk_external_vk_image_desc {
    void *vk_image_view;
    void *vk_image;
    uint32_t vk_image_layout;
    uint32_t vk_format;
    uint32_t width;
    uint32_t height;
    void *wait_semaphore;
    uint64_t wait_semaphore_value;
    uint32_t flags;
    uint32_t reserved;
} wui_tk_external_vk_image_desc;

/* Borrowed external image descriptor for wui_tk_gpu_register_external(), one shape for every
 * backend. Flat on purpose: no anonymous unions, so C17 -Wpedantic and C++ both accept it.
 * Vulkan requires view and samples it in layout. Metal requires image to be a 2D id<MTLTexture>
 * of the context's MTLDevice with MTLTextureUsageShaderRead, nonzero width and height, and view,
 * layout, and format NULL or zero. Only single-plane formats that sample as texture2d<float>
 * work on Metal: depth, stencil, and integer (Uint/Sint) formats are rejected, and an sRGB
 * format is linearised on sampling, so pass a non-sRGB texture such as MTLPixelFormatBGRA8Unorm
 * holding sRGB-encoded values. A Metal wait may be any id<MTLEvent> of the same device. */
typedef struct wui_tk_external_image_desc {
    void *image;          /* Vulkan: VkImage (optional); Metal: id<MTLTexture> (required) */
    void *view;           /* Vulkan: VkImageView (required); Metal: must be NULL */
    uint32_t layout;      /* Vulkan: VkImageLayout the image is in when first sampled; Metal: 0 */
    uint32_t format;      /* Vulkan: VkFormat; Metal: 0 (taken from the texture) */
    uint32_t width;
    uint32_t height;
    void *wait;           /* optional: Vulkan timeline VkSemaphore / Metal id<MTLSharedEvent>; NULL = ready */
    uint64_t wait_value;
    uint32_t flags;       /* must be zero */
    uint32_t reserved;    /* must be zero */
} wui_tk_external_image_desc;

/* Borrowed glyph atlas pixel view uploaded when upload_serial or dimensions change.
 * Zero-initialized {0} represents an empty atlas. Optional rgba8_pixels holds straight-alpha
 * RGBA8 color/subpixel glyphs alongside R8 grayscale coverage in pixels. */
typedef struct wui_tk_glyph_atlas_view {
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t stride_bytes;
    wui_tk_bytes pixels;
    uint64_t upload_serial;
    uint32_t rgba8_stride_bytes;
    uint32_t rgba8_format;
    wui_tk_bytes rgba8_pixels;
} wui_tk_glyph_atlas_view;

/* Capability bit of wui_tk_gpu_present_info.caps: reports of the present carry presentation
 * times. */
#define WUI_TK_GPU_PRESENT_CAP_FEEDBACK  (1u << 0)
/* Capability bit of wui_tk_gpu_present_info.caps: the renderer can hold the present until
 * wui_tk_gpu_present_request.target_ns. */
#define WUI_TK_GPU_PRESENT_CAP_TARGET    (1u << 1)
/* Capability bit of wui_tk_gpu_present_info.caps: presentation times of the present are not
 * display times, and its reports carry WUI_TK_HOST_PRESENT_ESTIMATED. */
#define WUI_TK_GPU_PRESENT_CAP_ESTIMATED (1u << 2)
/* Untargeted synced frames wait in FIFO order. Hosts can coalesce input
 * before drawing to avoid a queue of obsolete frames. */
#define WUI_TK_GPU_PRESENT_CAP_FIFO      (1u << 3)
/* The presentation engine scales this frame from swapchain images of another size, as during
 * a live resize. Draw once more after the resize to show the frame at its own size. */
#define WUI_TK_GPU_PRESENT_CAP_SCALED    (1u << 4)

/* Request bit of wui_tk_gpu_present_request.flags: the renderer reports the present exactly
 * once through wui_tk_gpu_present_hook.report. */
#define WUI_TK_GPU_PRESENT_TRACK   (1u << 0)
/* Request bit of wui_tk_gpu_present_request.flags: show the frame at the refresh nearest to
 * wui_tk_gpu_present_request.target_ns. */
#define WUI_TK_GPU_PRESENT_NEAREST (1u << 1)

/* State of a swapchain target that the renderer passes to wui_tk_gpu_present_hook.prepare for
 * each present. */
typedef struct wui_tk_gpu_present_info {
    /* Swapchain generation, which changes whenever the renderer creates a swapchain for the
     * target. */
    uint64_t chain;
    /* Refresh interval in nanoseconds, or the shortest interval under a variable refresh rate;
     * 0 when unknown. */
    uint32_t refresh_ns;
    /* WUI_TK_HOST_PRESENT_FIXED_RATE or WUI_TK_HOST_PRESENT_VARIABLE_RATE, or 0 when the rate
     * is unknown. */
    uint32_t rate;
    /* WUI_TK_GPU_PRESENT_CAP_* bits of the present that the prepare call describes. */
    uint32_t caps;
} wui_tk_gpu_present_info;

/* Per-present request that the host writes in wui_tk_gpu_present_hook.prepare. The renderer
 * zero-initializes the request before each prepare call. */
typedef struct wui_tk_gpu_present_request {
    /* Planned display time in the wui_tk_time_now_ns() clock, or 0 to present as soon as
     * possible. The renderer holds the frame until that time when caps include
     * WUI_TK_GPU_PRESENT_CAP_TARGET, and echoes the value in the report regardless of caps. */
    uint64_t target_ns;
    /* wui_tk_time_now_ns() value when the host started building the frame; echoed in the
     * report. */
    uint64_t frame_start_ns;
    /* The host's refresh interval estimate in nanoseconds, which the report carries when the
     * swapchain reports no interval; 0 for none. */
    uint64_t refresh_hint_ns;
    /* Opaque host value echoed in the report as info.token. */
    uint64_t token;
    /* Opaque host pointer echoed in the report as cookie; the renderer never dereferences it. */
    void *cookie;
    /* WUI_TK_GPU_PRESENT_* request bits. */
    uint32_t flags;
} wui_tk_gpu_present_request;

/* Outcome of a single tracked present, passed to wui_tk_gpu_present_hook.report. */
typedef struct wui_tk_gpu_present_report {
    /* Report for the observer; info.token is the request token. */
    wui_tk_host_presentation info;
    /* Request cookie, echoed. */
    void *cookie;
    /* Request frame start, echoed. */
    uint64_t frame_start_ns;
    /* Request display target, echoed. */
    uint64_t target_ns;
    /* Time in nanoseconds that the frame spent waiting for a swapchain image. */
    uint64_t acquire_wait_ns;
    /* wui_tk_time_now_ns() value after the present call returned. */
    uint64_t submit_ns;
    /* Time when the GPU finished the frame's queue operations, or 0 when unknown. */
    uint64_t queue_done_ns;
} wui_tk_gpu_present_report;

/* What a swapchain target lost, passed to wui_tk_gpu_present_hook.lost. */
typedef enum wui_tk_gpu_loss {
    WUI_TK_GPU_LOSS_NONE = 0,
    /* The native surface takes no more frames. Release the target, then create a new
     * VkSurfaceKHR for the window. */
    WUI_TK_GPU_LOSS_SURFACE,
    /* The device of the context failed. Release every target and surface of the context, then
     * replace the context. */
    WUI_TK_GPU_LOSS_DEVICE,
} wui_tk_gpu_loss;

/* Callbacks that a window host attaches to a swapchain target. The renderer calls prepare on
 * the drawing thread right before it queues each present of the target, and calls report
 * exactly once for each present that prepare marked WUI_TK_GPU_PRESENT_TRACK, on the drawing
 * thread or on the renderer's presentation feedback thread, at the latest before the target
 * is destroyed. The callbacks must not call renderer APIs. Keep the struct and userdata alive
 * until wui_tk_gpu_target_destroy() or wui_tk_framebuffer_history_release() destroys the
 * target.
 *
 * lost is optional. wui_tk_renderer_draw_grid() calls it on the drawing thread for every frame
 * that it could not present because the surface or the device is lost. The target stays valid
 * until the host releases it after the draw returns. */
typedef struct wui_tk_gpu_present_hook {
    void (*prepare)(void *userdata, const wui_tk_gpu_present_info *info,
                    wui_tk_gpu_present_request *areq);
    void (*report)(void *userdata, const wui_tk_gpu_present_report *report);
    void *userdata;
    void (*lost)(void *userdata, wui_tk_gpu_loss loss);
} wui_tk_gpu_present_hook;

/* Swapchain presentation target descriptor wrapping a VkSurfaceKHR or CAMetalLayer.
 * Zero-initialized {0} represents an empty descriptor. */
typedef struct wui_tk_gpu_target_desc {
    void *vk_surface;
    void *metal_layer;
    void *userdata;
    /* Optional borrowed present hook, read on every frame by wui_tk_renderer_draw_grid() and
     * stored at creation by wui_tk_gpu_target_create(); NULL disables it. */
    const wui_tk_gpu_present_hook *present;
    uint32_t width;
    uint32_t height;
    uint32_t flags;
    bool allow_tearing;
    bool owns_vk_surface;
    /* Prefers premultiplied alpha at Vulkan swapchain creation. An opaque
     * compositor falls back to the default presentation mode. */
    bool transparent;
    uint8_t reserved[1];
} wui_tk_gpu_target_desc;

/* Borrowed native Vulkan or Metal handles for surface integration. */
typedef struct wui_tk_gpu_native_handles {
    uint32_t backend; /* enum wui_tk_gpu_backend_kind */
    uint32_t graphics_queue_family;
    void *vk_instance;
    void *vk_physical_device;
    void *vk_device;
    void *vk_graphics_queue;
    wui_tk_vk_get_instance_proc_addr_fn vk_get_instance_proc_addr;
    void *metal_device;
} wui_tk_gpu_native_handles;

/* Creates a GPU context according to desc (NULL selects zero-initialized defaults).
 * Borrows any non-NULL Vulkan or Metal handles in desc without taking ownership.
 * Returns NULL when no compatible GPU backend initializes or allocation fails. */
WUI_TK_EXPORT wui_tk_gpu_context *wui_tk_gpu_create(const wui_tk_gpu_desc *desc);

/* Waits for in-flight GPU submissions, destroys owned GPU resources, and frees ctx.
 * Ignores NULL. */
WUI_TK_EXPORT void wui_tk_gpu_destroy(wui_tk_gpu_context *ctx);

/* Returns the active backend kind of ctx, or WUI_TK_GPU_BACKEND_NONE when ctx is NULL. */
WUI_TK_EXPORT wui_tk_gpu_backend_kind wui_tk_gpu_backend(const wui_tk_gpu_context *ctx);

/* Returns true when ctx runs on a software Vulkan implementation such as llvmpipe. */
WUI_TK_EXPORT bool wui_tk_gpu_is_software(const wui_tk_gpu_context *ctx);

/* Returns a borrowed UTF-8 description of the active GPU device (valid until destroy). */
WUI_TK_EXPORT wui_tk_str wui_tk_gpu_description(const wui_tk_gpu_context *ctx);

/* Returns the underlying VkDevice or id<MTLDevice> handle, or NULL when unavailable. */
WUI_TK_EXPORT void *wui_tk_gpu_native_device(const wui_tk_gpu_context *ctx);

/* Returns the serial number of the most recently submitted GPU command buffer. */
WUI_TK_EXPORT uint64_t wui_tk_gpu_submitted_serial(const wui_tk_gpu_context *ctx);

/* Queries the GPU timeline semaphore and returns the highest completed serial. */
WUI_TK_EXPORT uint64_t wui_tk_gpu_completed_serial(const wui_tk_gpu_context *ctx);

/* Returns the GPU execution duration in nanoseconds of the most recently completed
 * command buffer, or 0 when unavailable or no submission has completed yet. */
#define WUI_TK_HAS_GPU_DURATION_NS 1
WUI_TK_EXPORT uint64_t wui_tk_gpu_last_gpu_duration_ns(const wui_tk_gpu_context *ctx);

/* Blocks up to timeout_ns nanoseconds until completed serial reaches serial, on every backend
 * also when serial has not been submitted yet (it then waits for the frame that carries it).
 * Returns true when serial has completed, false on timeout or invalid context. */
WUI_TK_EXPORT bool wui_tk_gpu_wait_serial(wui_tk_gpu_context *ctx, uint64_t serial, uint64_t timeout_ns);

/* Reclaims GPU images whose retirement serial has completed on the timeline semaphore. */
WUI_TK_EXPORT void wui_tk_gpu_collect_retirements(wui_tk_gpu_context *ctx);

/* Returns the count of retired GPU images still awaiting timeline completion. */
WUI_TK_EXPORT size_t wui_tk_gpu_pending_retirement_count(const wui_tk_gpu_context *ctx);

/* Allocates a generational GPU image slot and queues pixel upload from desc.
 * Returns {0, 0} on failure; handle {0, 0} resolves to the permanent 1x1 white fallback texture. */
WUI_TK_EXPORT wui_tk_image_handle wui_tk_gpu_create_image(
    wui_tk_gpu_context *ctx, const wui_tk_image_desc *desc);

/* Replaces pixel contents of a live owned image handle, reallocating backing storage on resize.
 * Returns WUI_TK_ERR_INVALID_ARG when handle is nil, stale, or external. */
WUI_TK_EXPORT wui_tk_status wui_tk_gpu_update_image(
    wui_tk_gpu_context *ctx, wui_tk_image_handle handle, const wui_tk_image_desc *desc);

/* Registers an image the caller owns for sampling without copying it. The handle draws through
 * the same image index as wui_tk_gpu_create_image() handles, for example with
 * wui_tk_scene_add_image(), and wui_tk_gpu_update_image() rejects it. The first frame that samples
 * the image waits until wait reaches wait_value; a wait that is never signaled stalls the context.
 * Lifetime, on every backend: keep image, view, and wait alive, and do not write the image again,
 * until wui_tk_gpu_completed_serial() reaches the wui_tk_gpu_submitted_serial() value read when
 * wui_tk_gpu_retire_image() retires the handle (wui_tk_gpu_wait_serial() waits for it). The Metal
 * backend also retains the texture and event until then, so dropping your references early is
 * safe there, but portable callers follow the general rule. Retaining a texture from
 * CVMetalTextureCache does not keep its backing store alive: keep the CVMetalTextureRef or
 * CVPixelBuffer until the retire has completed.
 * Returns {0, 0} when ctx or desc is NULL, when width or height is zero, when flags or reserved is
 * not zero, when desc does not meet the requirements of the context's backend, or when ctx has no
 * GPU backend. */
WUI_TK_EXPORT wui_tk_image_handle wui_tk_gpu_register_external(
    wui_tk_gpu_context *ctx, const wui_tk_external_image_desc *desc);

/* Superseded by wui_tk_gpu_register_external(): registers the same fields, but flags and reserved
 * are ignored and a zero width or height is accepted, as they always were. Returns {0, 0} when
 * ctx, desc, or its vk_image_view is NULL or ctx is not using Vulkan. */
WUI_TK_EXPORT wui_tk_image_handle wui_tk_gpu_register_external_vk(
    wui_tk_gpu_context *ctx, const wui_tk_external_vk_image_desc *desc);

/* Marks handle stale and defers GPU resource destruction until submitted frames complete.
 * Ignores NULL ctx, nil handle {0, 0}, and already-retired handles. */
WUI_TK_EXPORT void wui_tk_gpu_retire_image(wui_tk_gpu_context *ctx, wui_tk_image_handle handle);

/* Returns true when handle references a live owned or external image on ctx. */
WUI_TK_EXPORT bool wui_tk_gpu_is_image_valid(
    const wui_tk_gpu_context *ctx, wui_tk_image_handle handle);

/* Stages glyph atlas pixels from atlas for the next rendered frame when upload_serial changes. */
WUI_TK_EXPORT wui_tk_status wui_tk_gpu_sync_glyph_atlas(
    wui_tk_gpu_context *ctx, const wui_tk_glyph_atlas_view *atlas);

/* Synchronizes both R8 and RGBA8 glyph atlases of the role-based font system in fonts into
 * ctx and marks upload_serial uploaded. Returns WUI_TK_OK without work when fonts is NULL
 * or has no created role-based font system.
 * Errors: WUI_TK_ERR_INVALID_ARG when ctx is NULL. */
WUI_TK_EXPORT wui_tk_status wui_tk_gpu_sync_font_atlas(
    wui_tk_gpu_context *ctx, wui_tk_font_session *fonts);

/* Attaches a borrowed font session to ctx for shaping pixel-space text ops
 * (WUI_TK_OP_TEXT_RUN and WUI_TK_OP_GRID_TEXT) during wui_tk_gpu_target_present(),
 * wui_tk_gpu_target_capture(), wui_tk_gpu_render_offscreen(), and
 * wui_tk_gpu_render_offscreen_at(). Passing NULL detaches the session. Keep fonts alive while
 * attached to ctx. Ignores NULL ctx. */
WUI_TK_EXPORT void wui_tk_gpu_set_font_session(
    wui_tk_gpu_context *ctx, wui_tk_font_session *fonts);

/* Creates a swapchain target bound to ctx from desc.
 * Returns NULL when desc is invalid or swapchain creation fails. */
WUI_TK_EXPORT wui_tk_gpu_target *wui_tk_gpu_target_create(
    wui_tk_gpu_context *ctx, const wui_tk_gpu_target_desc *desc);

/* Waits for pending submissions and destroys target. Ignores NULL. */
WUI_TK_EXPORT void wui_tk_gpu_target_destroy(wui_tk_gpu_target *target);

/* Records a new pixel extent for target and marks its swapchain for rebuild. */
WUI_TK_EXPORT wui_tk_status wui_tk_gpu_target_resize(
    wui_tk_gpu_target *target, uint32_t width, uint32_t height);

/* Writes the current swapchain pixel extent of target into out_width / out_height. */
WUI_TK_EXPORT void wui_tk_gpu_target_extent(
    const wui_tk_gpu_target *target, uint32_t *out_width, uint32_t *out_height);

#ifdef __APPLE__
/* Metal window host integration. Times are monotonic nanoseconds. An acquisition
 * which did not produce a drawable reports zero dimensions. */
typedef struct wui_tk_metal_drawable_result {
    wui_tk_status status;
    uint64_t start_ns;
    uint64_t end_ns;
    uint32_t width;
    uint32_t height;
} wui_tk_metal_drawable_result;

/* On the host thread, start one acquisition or collect its result. Returns false
 * while the worker is acquiring. Pass non-NULL target, result, and wake. The wake
 * callback must be thread-safe and nonblocking; keep its userdata valid until target
 * destruction. Do not resize while acquisition is pending. Present or cancel the
 * collected reservation before starting another acquisition. */
WUI_TK_EXPORT bool wui_tk_metal_target_prepare(
    wui_tk_gpu_target *target, void (*wake)(void *), void *userdata,
    wui_tk_metal_drawable_result *result);

/* Borrow the prepared CAMetalDrawable, or NULL if none. When passing it to the
 * grid renderer, cancel the reservation after the draw call returns. */
WUI_TK_EXPORT void *wui_tk_metal_target_prepared_drawable(const wui_tk_gpu_target *target);
/* Release a collected reservation without presenting it. Does not cancel a pending worker. */
WUI_TK_EXPORT void wui_tk_metal_target_cancel(wui_tk_gpu_target *target);
#endif

/* Returns true when Vulkan vk_surface advertises VK_PRESENT_MODE_MAILBOX_KHR support. */
WUI_TK_EXPORT bool wui_tk_gpu_surface_supports_mailbox(
    const wui_tk_gpu_context *ctx, void *vk_surface);

/* Renders scene scaled by dpr at frame_time_ms onto target after clearing to clear, then presents.
 * Returns WUI_TK_ERR_IO when the presentation engine did not show the frame, as when the surface
 * is out of date; the next call rebuilds the swapchain. */
WUI_TK_EXPORT wui_tk_status wui_tk_gpu_target_present(
    wui_tk_gpu_target *target, const wui_tk_scene *scene,
    float dpr, wui_tk_color clear, uint32_t frame_time_ms);

/* Renders scene onto target, copies the swapchain image as straight-alpha sRGB RGBA8 bytes into
 * out_rgba8 before presenting, and writes the target pixel extent to out_width / out_height.
 * Writes 0 to out_width and out_height on failure, and the contents of out_rgba8 are
 * unspecified on failure. Returns WUI_TK_ERR_IO when the copy fails or the presentation engine
 * did not show the frame, as when the surface is out of date; the next call rebuilds the
 * swapchain. */
WUI_TK_EXPORT wui_tk_status wui_tk_gpu_target_capture(
    wui_tk_gpu_target *target, const wui_tk_scene *scene,
    float dpr, wui_tk_color clear, uint32_t frame_time_ms,
    uint8_t *out_rgba8, size_t out_bytes,
    uint32_t *out_width, uint32_t *out_height);

/* Renders scene offscreen at width x height pixels and copies straight-alpha sRGB RGBA8 bytes
 * into out_rgba8 (requiring out_bytes >= (size_t)width * height * 4). */
WUI_TK_EXPORT wui_tk_status wui_tk_gpu_render_offscreen(
    wui_tk_gpu_context *ctx, const wui_tk_scene *scene,
    uint32_t width, uint32_t height, float dpr, wui_tk_color clear,
    uint8_t *out_rgba8, size_t out_bytes);

/* Renders scene offscreen at explicit frame_time_ms and reads back straight-alpha sRGB RGBA8 bytes
 * into out_rgba8 (requiring out_bytes >= (size_t)width * height * 4). */
WUI_TK_EXPORT wui_tk_status wui_tk_gpu_render_offscreen_at(
    wui_tk_gpu_context *ctx, const wui_tk_scene *scene,
    uint32_t width, uint32_t height, float dpr, wui_tk_color clear,
    uint32_t frame_time_ms, uint8_t *out_rgba8, size_t out_bytes);

/* Populates out with the native Vulkan or Metal device handles backing ctx. */
WUI_TK_EXPORT bool wui_tk_gpu_get_native_handles(
    const wui_tk_gpu_context *ctx, wui_tk_gpu_native_handles *out);

/* Releases idle transient GPU resources when no submissions are in flight.
 * Returns true when the GPU is idle (or NULL), false when work is still active. */
WUI_TK_EXPORT bool wui_tk_gpu_idle(wui_tk_gpu_context *ctx);

#ifdef WUI_TK_ENABLE_CELL_GRID

/* Disposition of a GPU cell-grid frame draw attempt. */
typedef enum wui_tk_gpu_grid_status {
    WUI_TK_GPU_GRID_UNUSED = 0,
    WUI_TK_GPU_GRID_PRESENTED = 1,
    WUI_TK_GPU_GRID_DROPPED = 2
} wui_tk_gpu_grid_status;

/* Borrowed cell-grid and pixel-space UI frame payload passed to wui_tk_gpu_draw_grid_frame().
 * Keep fonts alive until the draw call returns. When fonts is NULL, cell-grid and UI
 * grid-text rendering are skipped while non-text UI primitives still draw. */
typedef struct wui_tk_gpu_grid_frame {
    const struct wui_tk_grid_view *grid;
    const wui_tk_scene *graphics;
    const wui_tk_scene *behind_text;
    const wui_tk_scene *behind_cells;
    const wui_tk_scene *ui;
    /* Borrowed font session for cell-grid and UI grid-text rendering, or NULL. */
    wui_tk_font_session *fonts;
    /* Font descriptor for UI scene text; {0} selects the configured default. */
    wui_tk_grid_font ui_font;
    /* See wui_tk_grid_frame.ui_damage. */
    const struct wui_tk_damage *ui_damage;
    uint32_t base;
    bool repaint;
    uint8_t reserved[3];
    /* Optional embedded grid views referenced by WUI_TK_OP_GRID_SLOT ops in ui.
     * Borrowed for the duration of the draw call. Ignored when grid_slot_count is 0. */
    const struct wui_tk_grid_view *grid_slots;
    uint32_t grid_slot_count;
    uint32_t reserved2;
} wui_tk_gpu_grid_frame;

/* Renders and presents a cell-grid frame onto fb->drawable when backed by GPU.
 * Returns WUI_TK_GPU_GRID_UNUSED when ctx/drawable cannot present directly on GPU, and
 * WUI_TK_GPU_GRID_DROPPED when the presentation engine did not show the frame, as when no
 * swapchain image was available or the surface is out of date; the next call rebuilds an
 * out-of-date swapchain. After WUI_TK_GPU_GRID_DROPPED, draw the frame again with
 * frame->repaint set to true. */
WUI_TK_EXPORT wui_tk_gpu_grid_status wui_tk_gpu_draw_grid_frame(
    wui_tk_gpu_context *ctx, struct wui_tk_framebuffer *fb,
    struct wui_tk_grid_surface *surface, const wui_tk_gpu_grid_frame *frame);

/* Uploads and presents CPU-rendered 0xAARRGGBB pixels from fb->pixels onto fb->drawable.
 * Returns WUI_TK_GPU_GRID_DROPPED when the presentation engine did not show the frame, as when no
 * swapchain image was available or the surface is out of date. After WUI_TK_GPU_GRID_DROPPED,
 * render and present the whole frame again. */
WUI_TK_EXPORT wui_tk_gpu_grid_status wui_tk_gpu_present_pixels(
    wui_tk_gpu_context *ctx, struct wui_tk_grid_surface *surface,
    const struct wui_tk_framebuffer *fb, const struct wui_tk_damage *damage);

/* Frees opaque per-surface GPU state owned by wui_tk_grid_surface.gpu. Ignores NULL. */
WUI_TK_EXPORT void wui_tk_gpu_grid_surface_free(void *gpu_state);

#endif /* WUI_TK_ENABLE_CELL_GRID */

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_GPU_H */
