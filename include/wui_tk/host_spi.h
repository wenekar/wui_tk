/* Window host adapter service provider interface shared by wui_tk_app and host backends. */

#ifndef WUI_TK_HOST_SPI_H
#define WUI_TK_HOST_SPI_H

#include "wui_tk/file_dialog.h"
#include "wui_tk/font.h"
#include "wui_tk/geom.h"
#include "wui_tk/gpu.h"
#include "wui_tk/grid.h"
#include "wui_tk/platform.h"
#include "wui_tk/render.h"
#include "wui_tk/types.h"
#include "wui_tk/view.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Mutable window host state shared between wui_tk_app and a window host adapter.
 *
 * Before calling ops->open(), wui_tk_app zero-initializes the struct and populates:
 *   - renderer: active wui_tk_renderer owned by wui_tk_app until after ops->close() returns.
 *   - fonts: borrowed wui_tk_font_session alive until after ops->close() and renderer teardown.
 *   - ui: borrowed wui_tk_surface initialized after ops->open() returns WUI_TK_OK; host
 *     event callbacks dispatch input to ui during ops->pump().
 *   - observer: copy of the application wui_tk_host_observer callbacks (zeroed when omitted).
 *
 * The host adapter owns and populates state, ui_host, drawable, platform, initial_focused,
 * and initial_fullscreen during ops->open(), and releases resources owned by state in
 * ops->close(). After ops->open() succeeds, wui_tk_app can set drawable.present and
 * cpu_present, and for a GPU renderer it can update drawable.allow_tearing, drawable.width,
 * and drawable.height before probing GPU target creation. During the run loop, the adapter
 * sets changed and close_requested from ops->pump(), and sets retry_frame alongside
 * WUI_TK_ERR_IO from ops->present_cpu() to schedule a transient retry; wui_tk_app clears
 * changed, close_requested, and retry_frame before acting on each flag, sets frame_start_ns
 * before it builds each frame, sets cpu_damage for each ops->present_cpu() call, and sets
 * closed when the window closes. */
typedef struct wui_tk_app_window {
    void *state;
    wui_tk_renderer *renderer;
    wui_tk_font_session *fonts;
    wui_tk_surface *ui;
    wui_tk_surface_host ui_host;
    wui_tk_gpu_target_desc drawable;
    wui_tk_host_observer observer;
    /* Borrowed present hook for CPU frames that the adapter commits with presentation
     * feedback, or NULL. ops->present_cpu() calls prepare right before it commits a frame, and
     * the adapter calls report on the run-loop thread exactly once for each frame that prepare
     * marked WUI_TK_GPU_PRESENT_TRACK, at the latest inside ops->close(). The hook remains
     * valid until ops->close() returns. */
    const wui_tk_gpu_present_hook *cpu_present;
    /* wui_tk_time_now_ns() value when wui_tk_app started building the current frame. */
    uint64_t frame_start_ns;
    /* Damage of the frame that ops->present_cpu() renders: rectangles in backing pixels that
     * contain every pixel that differs from the frame of the previous ops->present_cpu() call
     * that returned WUI_TK_OK, or NULL when any pixel can differ. Valid during the
     * ops->present_cpu() call; the adapter renders every pixel regardless and can commit the
     * damage instead of the whole surface. */
    const struct wui_tk_damage *cpu_damage;
    const char *platform;
    bool initial_focused;
    bool initial_fullscreen;
    bool changed;
    bool close_requested;
    bool closed;
    bool retry_frame;
    /* Draws a frame from inside ops->pump() while the system blocks its return, as a macOS live
     * resize or an open menu does. wui_tk_app sets the callback for the duration of the run
     * loop, and an adapter whose pump() always returns ignores it. Call it on the run-loop
     * thread, and not from inside an event callback. It builds and presents a frame when force
     * is true or a frame is needed, without frame pacing, and calls ops->geometry() and
     * ops->present_cpu() or ops->present_gpu(). Returns the milliseconds until the next frame
     * is due, or -1 when none is scheduled. Posted tasks and wui_tk_app timers do not run.
     * After a frame fails, wui_tk_app ends the run loop when ops->pump() returns. */
    int (*draw)(struct wui_tk_app_window *window, bool force);
} wui_tk_app_window;

/* Current logical size, backing pixel size, and suspension state of an application window. */
typedef struct wui_tk_app_geometry {
    wui_tk_vec2i size;
    wui_tk_vec2i pixels;
    bool suspended;
} wui_tk_app_geometry;

/* Virtual operations table implemented by a window host adapter for wui_tk_app.
 *
 * Required callbacks (must be non-NULL): open, close, pump, wake, geometry, cursor, and
 * present_cpu. Optional callbacks (can be NULL): set_title, native_window, frame_interval_ns,
 * and present_gpu.
 *
 * Lifecycle and failure:
 *   - open() receives positive logical size, NUL-terminated UTF-8 title and app_id, and a
 *     window pre-populated by wui_tk_app. When open() fails after assigning a non-NULL
 *     window->state, wui_tk_app calls close() to release partially initialized adapter state.
 *     Return WUI_TK_ERR_UNSUPPORTED to let wui_tk_app probe another backend, or
 *     WUI_TK_ERR_OUT_OF_MEMORY to abort backend probing immediately.
 *   - close() runs on the run-loop thread only when window->state is non-NULL, after
 *     wui_tk_app waits for submitted GPU work and releases framebuffer history, and before
 *     wui_tk_app destroys window->renderer. close() must release partially initialized state
 *     from a failed open() and free window->state.
 *
 * Event loop and concurrency:
 *   - pump() drains pending host events on the run-loop thread: timeout_ms == 0 polls without
 *     blocking, timeout_ms > 0 waits up to timeout_ms milliseconds for an event or wake signal,
 *     and timeout_ms < 0 waits indefinitely. Return WUI_TK_OK on normal return or timeout, or
 *     an error status to terminate the run loop.
 *   - wake() interrupts a blocking pump() call and must be thread-safe: wui_tk_app_request_frame()
 *     and wui_tk_app_request_quit() can invoke wake() from any thread while the run loop is active.
 *   - geometry(), cursor(), set_title(), native_window(), frame_interval_ns(), present_cpu(),
 *     and present_gpu() run on the run-loop thread. When set_title is NULL,
 *     wui_tk_app_set_title() is a no-op. When native_window is NULL, wui_tk_app_native_window()
 *     returns a zeroed wui_tk_native_window. frame_interval_ns() returns the adapter's estimate of
 *     the refresh interval of the display that shows the window in nanoseconds, or 0 when the
 *     adapter has none; the estimate can be a platform fallback, such as the 60 Hz interval
 *     that YASL returns when the platform reports no rate. When frame_interval_ns is NULL,
 *     wui_tk_app treats the interval as unknown.
 *
 * Presentation and transient retries:
 *   - present_cpu() renders scene into the CPU window surface. When window->cpu_present is
 *     non-NULL and the platform reports presentation for the surface, present_cpu() tags the
 *     frame through window->cpu_present with window->frame_start_ns as its frame start. Before
 *     calling present_cpu(), wui_tk_app clears window->retry_frame. Returning WUI_TK_ERR_IO with
 *     window->retry_frame set to true schedules a retry in 16 ms instead of ending the run loop;
 *     returning WUI_TK_ERR_IO with window->retry_frame false, or returning any other error
 *     status, ends the run loop.
 *   - present_gpu() (available when WUI_TK_ENABLE_CELL_GRID is defined) renders and presents a
 *     GPU frame; when NULL, wui_tk_app calls wui_tk_renderer_draw_grid() directly with
 *     window->drawable. When present_gpu() returns a result with presented set to false,
 *     wui_tk_app sets window->retry_frame to true and retries under the WUI_TK_ERR_IO retry
 *     protocol. */
typedef struct wui_tk_app_window_ops {
    wui_tk_status (*open)(wui_tk_app_window *window, const char *title, const char *app_id,
                          wui_tk_vec2i size);
    void (*close)(wui_tk_app_window *window);
    wui_tk_status (*pump)(wui_tk_app_window *window, int timeout_ms);
    void (*wake)(wui_tk_app_window *window);
    wui_tk_app_geometry (*geometry)(wui_tk_app_window *window);
    void (*cursor)(wui_tk_app_window *window, wui_tk_cursor cursor);
    void (*set_title)(wui_tk_app_window *window, const char *title);
    wui_tk_native_window (*native_window)(const wui_tk_app_window *window);
    uint64_t (*frame_interval_ns)(wui_tk_app_window *window);
    wui_tk_status (*present_cpu)(wui_tk_app_window *window, const wui_tk_scene *scene,
                                 const wui_tk_app_geometry *geometry, float dpr,
                                 wui_tk_color clear, uint32_t now_ms);
#ifdef WUI_TK_ENABLE_CELL_GRID
    wui_tk_grid_result (*present_gpu)(wui_tk_app_window *window,
                                      wui_tk_framebuffer_history *history,
                                      const wui_tk_grid_frame *frame,
                                      const wui_tk_app_geometry *geometry);
#endif
#ifdef WUI_TK_ENABLE_VULKAN
    /* Optional Vulkan recovery on the run-loop thread. After releasing the
     * swapchain, the runner passes NULL to detach the surface before it
     * releases the instance. Detach must succeed. On a later frame, use the
     * borrowed handles to create a new surface on the same window. Update
     * drawable.vk_surface only. Leave it NULL and return false to retry. */
    bool (*bind_vulkan)(wui_tk_app_window *window, wui_tk_gpu_native_handles *handles);
#endif
} wui_tk_app_window_ops;

/* Window host adapter operations table backed by yasl. Compiled only into the wui_tk-app
 * (Meson) / wui_tk::app (CMake) target when the yasl host backend is enabled. */
WUI_TK_EXPORT extern const wui_tk_app_window_ops wui_tk_yasl_app_window_ops;

/* Returns the loop borrowed from an open YASL app window until the host closes it.
 * Available only in the app runner built with the YASL adapter. */
struct yasl_loop *wui_tk_yasl_app_loop(const wui_tk_app_window *window);

/* Window host adapter operations table backed by SDL3. Compiled only into the wui_tk-app
 * (Meson) / wui_tk::app (CMake) target when the SDL3 host backend is enabled. */
WUI_TK_EXPORT extern const wui_tk_app_window_ops wui_tk_sdl3_app_window_ops;

/* The host and pacer assume a 60 Hz display until they learn the refresh interval. */
#define WUI_TK_HOST_DEFAULT_REFRESH_NS UINT64_C(16666667)

/* Frame kind for wui_tk_host_plan_frame(): the first frame after idle, input, or a state
 * change, which starts at once. */
#define WUI_TK_HOST_FRAME_ON_DEMAND  0u
/* Frame kind for wui_tk_host_plan_frame(): a frame of an animation or of streaming output,
 * which starts just in time for the next refresh that it can make. */
#define WUI_TK_HOST_FRAME_CONTINUOUS 1u
/* Frame kind for wui_tk_host_plan_frame(): a frame presented with vsync off, which starts at
 * once without a display target. */
#define WUI_TK_HOST_FRAME_UNPACED    2u

/* Flag of wui_tk_host_reset_pacer() for a window system that reports no variable refresh rate,
 * as on X11: the pacer treats every sample as fixed rate, and samples flagged
 * WUI_TK_HOST_PRESENT_ESTIMATED still give the refresh phase. */
#define WUI_TK_HOST_PACER_FIXED_RATE_ONLY (1u << 0)

/* Presentation outcome of a single frame that a host passes to wui_tk_host_note_presentation(),
 * built from a wui_tk_gpu_present_report or a platform presentation event. Times are in the
 * wui_tk_time_now_ns() clock. */
typedef struct wui_tk_host_pacer_sample {
    /* Time when the host started building the frame, or 0 when unknown. */
    uint64_t frame_start_ns;
    /* Time in nanoseconds that the frame spent waiting for a swapchain image. */
    uint64_t acquire_wait_ns;
    /* Time when the frame's present or commit call returned, or 0 when unknown. */
    uint64_t submit_ns;
    /* Time when the GPU finished the frame's queue operations, or 0 when unknown. */
    uint64_t queue_done_ns;
    /* wui_tk_host_presentation.presented_ns of the report: 0 when the frame was discarded. */
    uint64_t presented_ns;
    /* Display target that the frame's plan requested, or 0 for none. */
    uint64_t target_ns;
    /* wui_tk_host_presentation.refresh_ns of the report: 0 when unknown. */
    uint32_t refresh_ns;
    /* WUI_TK_HOST_PRESENT_* flags of the report. */
    uint32_t flags;
} wui_tk_host_pacer_sample;

/* Plan for a single frame that wui_tk_host_plan_frame() writes. Times are in the
 * wui_tk_time_now_ns() clock. */
typedef struct wui_tk_host_frame_plan {
    /* Earliest time to begin building the frame; never earlier than the planning time. */
    uint64_t start_ns;
    /* Display target for wui_tk_gpu_present_request.target_ns, or 0 for none. */
    uint64_t target_ns;
    /* Bits for wui_tk_gpu_present_request.flags: WUI_TK_GPU_PRESENT_NEAREST when target_ns is
     * a refresh grid point and the present can hold a frame until its target, otherwise 0. */
    uint32_t flags;
} wui_tk_host_frame_plan;

/* Frame pacing state of a single window. Storage only: the host owns the struct, initializes
 * it with wui_tk_host_reset_pacer(), and does not read or write its contents. Keep the struct
 * at a fixed address while any thread can call wui_tk_host_note_presentation() on it. */
typedef struct wui_tk_host_pacer {
    uint64_t opaque[192];
} wui_tk_host_pacer;

/* Clears pacer, seeds its refresh interval with refresh_hint_ns (0 selects 60 Hz), and applies
 * the WUI_TK_HOST_PACER_* bits of flags. Call it on the UI thread before any other pacer call
 * on pacer, and never while another thread can call wui_tk_host_note_presentation() on pacer.
 * Ignores NULL pacer. */
WUI_TK_EXPORT void wui_tk_host_reset_pacer(wui_tk_host_pacer *pacer, uint64_t refresh_hint_ns,
                                           uint32_t flags);

/* Copies sample into pacer for the next wui_tk_host_plan_frame() call. Callable from any
 * thread, also concurrently with other calls of this function and with planning; does not
 * block or allocate. A sample that finds pacer's 16-sample queue full is dropped and counted.
 * Only samples with a presentation time feed the estimators, and samples flagged
 * WUI_TK_HOST_PRESENT_ESTIMATED feed only the work estimate unless the pacer was reset with
 * WUI_TK_HOST_PACER_FIXED_RATE_ONLY. Ignores NULL pacer and NULL sample. */
WUI_TK_EXPORT void wui_tk_host_note_presentation(wui_tk_host_pacer *pacer,
                                                 const wui_tk_host_pacer_sample *sample);

/* Plans the next frame of kind, a WUI_TK_HOST_FRAME_* value (unrecognized values plan as
 * WUI_TK_HOST_FRAME_ON_DEMAND), at now_ns and writes the plan to aplan. caps is the
 * WUI_TK_GPU_PRESENT_CAP_* bits of the last prepare call, and refresh_hint_ns is the host's
 * refresh interval estimate, 0 for none. Consumes the samples noted since the previous
 * call. ON_DEMAND and UNPACED frames start at now_ns without a target. A CONTINUOUS frame
 * targets the next refresh that it can make once recent samples give the refresh phase, and
 * otherwise starts at most once per refresh interval without a target. A targeted frame
 * starts before its target by the work estimate plus the latch allowance, the time from the
 * end of a frame to the display latch, which missed targets raise up to two refresh
 * intervals. A start within 1 ms of now_ns is now_ns. Each call plans a new frame: a
 * CONTINUOUS plan reserves its target, so call it once for each frame that the host builds,
 * and retain the plan of a frame that is already scheduled. Call it on the UI thread. Writes a
 * plan that starts at now_ns without a target when pacer is NULL, and ignores NULL aplan. */
WUI_TK_EXPORT void wui_tk_host_plan_frame(wui_tk_host_pacer *pacer, uint64_t now_ns,
                                          uint32_t kind, uint32_t caps, uint64_t refresh_hint_ns,
                                          wui_tk_host_frame_plan *aplan);

/* Rolls back a pending CONTINUOUS frame plan returned by wui_tk_host_plan_frame() when the
 * host cancels the frame before building or submitting it, so its reserved target or start
 * slot does not advance subsequent CONTINUOUS plans. Call on the UI thread; ignores NULL
 * arguments and plans that no longer match the latest reservation. */
WUI_TK_EXPORT void wui_tk_host_cancel_frame_plan(wui_tk_host_pacer *pacer,
                                                 const wui_tk_host_frame_plan *plan);

/* Reference-counted synchronization box bridging host presentation callbacks to Metal
 * display threads. Created by wui_tk_host_metal_observer_new() and detached by
 * wui_tk_host_metal_observer_detach(). */
typedef struct wui_tk_host_metal_observer_box wui_tk_host_metal_observer_box;

#ifdef __APPLE__

/* Allocates a reference-counted Metal presentation observer box that copies *observer by value.
 * Returns NULL when observer is NULL, allocation fails, or mutex initialization fails. The
 * caller owns a single reference and must release the box by calling
 * wui_tk_host_metal_observer_detach() at most once. Keep observer->userdata valid until
 * wui_tk_host_metal_observer_detach() returns. During presentation, begin_present runs
 * synchronously on the calling thread of wui_tk_host_metal_draw_grid() outside the box mutex,
 * and on_presented runs asynchronously on a Metal display thread under the box mutex;
 * on_presented must not call wui_tk_host_metal_observer_detach() re-entrantly on the same box.
 * Compiled only into the wui_tk-app (Meson) / wui_tk::app (CMake) target on Apple platforms. */
WUI_TK_EXPORT wui_tk_host_metal_observer_box *wui_tk_host_metal_observer_new(
    const wui_tk_host_observer *observer);

/* Delivers a discarded WUI_TK_HOST_PRESENT_UNTRACKED report for each pending tracked frame,
 * detaches observer callbacks under the box mutex, and consumes the caller's single
 * reference to box. Accepts NULL as a no-op. Call at most once per non-NULL box returned by
 * wui_tk_host_metal_observer_new(), and never call re-entrantly from observer->on_presented
 * (which runs under the box mutex and would deadlock). When
 * wui_tk_host_metal_observer_detach() returns, every tracked frame has reported once, every
 * in-flight on_presented callback has completed, and no subsequent display callback accesses
 * observer->userdata, so the caller can release observer->userdata immediately; in-flight
 * Metal handlers observe the detached state and free box when the last reference drops.
 * Compiled only into the wui_tk-app (Meson) / wui_tk::app (CMake) target on Apple platforms. */
WUI_TK_EXPORT void wui_tk_host_metal_observer_detach(wui_tk_host_metal_observer_box *box);

#ifdef WUI_TK_ENABLE_CELL_GRID
/* Acquires a CAMetalDrawable from base_drawable->metal_layer, renders frame via renderer into
 * the drawable, and reports presentation timing through observer when non-NULL. pixels
 * specifies the target dimensions in backing pixels, and refresh_ns specifies the nominal
 * display refresh interval in nanoseconds (or 0 when unknown). Borrows base_drawable and
 * base_drawable->metal_layer for the duration of the call; observer can be NULL. During
 * drawable acquisition on the calling thread, mutates CAMetalLayer properties on
 * base_drawable->metal_layer (device, pixelFormat, displaySyncEnabled when
 * base_drawable->allow_tearing is true, drawableSize when pixels has positive dimensions, and
 * presentsWithTransaction set to NO); synchronize external access to the layer accordingly.
 * Returns the wui_tk_grid_result produced by wui_tk_renderer_draw_grid(); when renderer, frame,
 * base_drawable, or base_drawable->metal_layer is NULL, pixels has a non-positive dimension,
 * or drawable acquisition or GPU rendering fails, returns a result with presented set to false.
 * Compiled only into the wui_tk-app (Meson) / wui_tk::app (CMake) target on Apple platforms
 * when WUI_TK_ENABLE_CELL_GRID is defined. */
WUI_TK_EXPORT wui_tk_grid_result wui_tk_host_metal_draw_grid(
    wui_tk_renderer *renderer,
    wui_tk_framebuffer_history *history,
    const wui_tk_grid_frame *frame,
    const wui_tk_gpu_target_desc *base_drawable,
    wui_tk_vec2i pixels,
    uint32_t refresh_ns,
    wui_tk_host_metal_observer_box *observer);
#endif /* WUI_TK_ENABLE_CELL_GRID */

#endif /* __APPLE__ */

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_HOST_SPI_H */
