/* Live test of GPU loss recovery. Opens YASL windows that share one Vulkan device, makes the
 * driver entry points report a lost surface and then a lost device, and requires the host to
 * attach new surfaces for windows with a device provider. Returns 77 without a display or
 * a presentable Vulkan surface. */

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifdef NDEBUG
#  undef NDEBUG
#endif

#include "host/yasl/internal.h"
#include "render/gpu/vulkan/internal.h"
#include "../common/session_trace.h"
#include "wui_tk/font.h"
#include "wui_tk/gpu.h"
#include "wui_tk/grid.h"
#include "wui_tk/host_yasl.h"
#include "wui_tk/platform.h"
#include "wui_tk/render.h"
#include "wui_tk/scene.h"

#include <yasl/yasl.h>

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SKIP 77

enum { N_WINDOWS = 2, TIMEOUT_MS = 8000 };

static struct {
    PFN_vkAcquireNextImageKHR AcquireNextImageKHR;
    PFN_vkQueuePresentKHR QueuePresentKHR;
    PFN_vkCreateSwapchainKHR CreateSwapchainKHR;
    PFN_vkQueueSubmit2 QueueSubmit2;
    PFN_vkGetSemaphoreCounterValue GetSemaphoreCounterValue;
    PFN_vkWaitSemaphores WaitSemaphores;
    PFN_vkGetFenceStatus GetFenceStatus;
    PFN_vkWaitForFences WaitForFences;
    PFN_vkDeviceWaitIdle DeviceWaitIdle;
} real;

/* The result that every wrapped call reports, or VK_SUCCESS to call the driver. */
static VkResult device_result;
static VkResult surface_result;

static VkResult injected(bool uses_surface) {
    return device_result != VK_SUCCESS || !uses_surface ? device_result : surface_result;
}

#define WRAP(name, uses_surface, params, args)                         \
    static VKAPI_ATTR VkResult VKAPI_CALL wrap_##name params {         \
        VkResult vr = injected(uses_surface);                          \
        return vr == VK_SUCCESS ? real.name args : vr;                 \
    }

WRAP(AcquireNextImageKHR, true,
     (VkDevice d, VkSwapchainKHR sc, uint64_t t, VkSemaphore s, VkFence f, uint32_t *i),
     (d, sc, t, s, f, i))
WRAP(QueuePresentKHR, true, (VkQueue q, const VkPresentInfoKHR *p), (q, p))
WRAP(CreateSwapchainKHR, true,
     (VkDevice d, const VkSwapchainCreateInfoKHR *ci, const VkAllocationCallbacks *a, VkSwapchainKHR *o),
     (d, ci, a, o))
WRAP(QueueSubmit2, false, (VkQueue q, uint32_t n, const VkSubmitInfo2 *s, VkFence f), (q, n, s, f))
WRAP(GetSemaphoreCounterValue, false, (VkDevice d, VkSemaphore s, uint64_t *v), (d, s, v))
WRAP(WaitSemaphores, false, (VkDevice d, const VkSemaphoreWaitInfo *i, uint64_t t), (d, i, t))
WRAP(GetFenceStatus, false, (VkDevice d, VkFence f), (d, f))
WRAP(WaitForFences, false,
     (VkDevice d, uint32_t n, const VkFence *f, VkBool32 all, uint64_t t), (d, n, f, all, t))
WRAP(DeviceWaitIdle, false, (VkDevice d), (d))

static void wrap_context(wui_tk_gpu_context *ctx) {
#define INSTALL(name)                        \
    do {                                     \
        if (ctx->vk.name != wrap_##name) {   \
            real.name = ctx->vk.name;        \
            ctx->vk.name = wrap_##name;      \
        }                                    \
    } while (0)
    INSTALL(AcquireNextImageKHR);
    INSTALL(QueuePresentKHR);
    INSTALL(CreateSwapchainKHR);
    INSTALL(QueueSubmit2);
    INSTALL(GetSemaphoreCounterValue);
    INSTALL(WaitSemaphores);
    INSTALL(GetFenceStatus);
    INSTALL(WaitForFences);
    INSTALL(DeviceWaitIdle);
}

typedef struct loss_state {
    wui_tk_renderer *renderer;
    wui_tk_renderer *replacement;
    wui_tk_gpu_native_handles device;
    wui_tk_scene scene;
    unsigned attached; /* Windows that took the device since the last injection. */
    bool delay_acquire;
    unsigned released;
    unsigned requests;
    unsigned presented[N_WINDOWS];
} loss_state;

typedef struct window_state {
    loss_state *st;
    int index;
} window_state;

static void *acquire_device(void *ud) {
    loss_state *st = ud;
    if (st->delay_acquire) {
        st->delay_acquire = false;
        return NULL;
    }
    device_result = VK_SUCCESS;
    surface_result = VK_SUCCESS;
    if (!wui_tk_renderer_native_gpu_device(st->renderer, &st->device)) {
        return NULL;
    }
    wrap_context(wui_tk_renderer_gpu(st->renderer));
    st->attached++;
    return &st->device;
}

static void release_device(void *ud) {
    loss_state *st = ud;
    /* One window can already be drawing with the replacement when another retries. */
    assert(st->attached == 0u);
    st->released++;
    if (st->replacement) {
        st->renderer = st->replacement;
    } else {
        wui_tk_renderer_drop_gpu(st->renderer);
    }
}

static void on_compose(wui_tk_yasl_window *w, wui_tk_yasl_frame *frame, void *ud) {
    window_state *ws = ud;
    const wui_tk_grid_frame gf = { .ui = &ws->st->scene, .base = 0xFF182430u, .repaint = true };
    wui_tk_grid_result res = wui_tk_renderer_draw_grid(ws->st->renderer, &frame->target, &gf);
    (void)wui_tk_yasl_window_present(w, frame, &res.damage, res.presented);
    if (res.presented) {
        ws->st->presented[ws->index]++;
    }
}

static bool on_close(void *ud, wui_tk_yasl_window *w) {
    (void)ud;
    (void)w;
    return false;
}

/* Runs the loop until each window presents two more frames. Only the first draw is requested, so
 * the host has to schedule every attempt after a failed one. */
static void expect_frames(struct yasl_loop *loop, loss_state *st, wui_tk_yasl_window *const *windows) {
    unsigned want[N_WINDOWS];
    for (int i = 0; i < N_WINDOWS; i++) {
        want[i] = st->presented[i] + 2u;
        wui_tk_session_input input;
        assert(wui_tk_session_input_begin(&windows[i]->timing, &input));
        wui_tk_yasl_window_redraw(windows[i]);
        wui_tk_session_input_end(&windows[i]->timing, &input, WUI_TK_SESSION_KEY_PRESS);
        ++st->requests;
    }
    uint64_t deadline = wui_tk_time_now_ns() + WUI_TK_MS_TO_NS(TIMEOUT_MS);
    for (int i = 0; i < N_WINDOWS; i++) {
        while (st->presented[i] < want[i]) {
            assert(wui_tk_time_now_ns() < deadline);
            if (st->presented[i] + 1u == want[i]) {
                wui_tk_yasl_window_redraw(windows[i]);
            }
            assert(yasl_loop_step(loop, 10) >= 0);
        }
    }
}

static unsigned lookups;

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL unavailable(VkInstance instance, const char *name) {
    (void)instance;
    (void)name;
    ++lookups;
    return NULL;
}

static void test_reacquire_after_failed_restart(void) {
    PFN_vkGetInstanceProcAddr resolver = unavailable;
    wui_tk_renderer_desc desc = {0};
    memcpy(&desc.gpu.vk_get_instance_proc_addr, &resolver, sizeof(resolver));
    wui_tk_renderer *renderer = wui_tk_renderer_create(&desc);
    assert(renderer && lookups);
    unsigned initial = lookups;
    wui_tk_gpu_native_handles handles;
    assert(!wui_tk_renderer_native_gpu_device(renderer, &handles));
    assert(!wui_tk_renderer_start_gpu(renderer));
    assert(lookups == initial);

    /* A host retries a lost device on a timer. It releases the device once. */
    wui_tk_renderer_drop_gpu(renderer);
    assert(!wui_tk_renderer_native_gpu_device(renderer, &handles));
    assert(lookups > initial);
    unsigned failed = lookups;
    assert(!wui_tk_renderer_native_gpu_device(renderer, &handles));
    assert(lookups > failed);
    wui_tk_renderer_destroy(renderer);
}

int main(void) {
    test_reacquire_after_failed_restart();
    if (!getenv("WAYLAND_DISPLAY") && !getenv("DISPLAY")) {
        fprintf(stderr, "vk_loss_live: skipped, no display\n");
        return SKIP;
    }
    wui_tk_font_session *fonts = NULL;
    assert(wui_tk_font_new_session(&fonts) == WUI_TK_OK);
    loss_state st = {
        .renderer = wui_tk_renderer_create(&(wui_tk_renderer_desc){
            .gpu = { .allow_software_vulkan = true },
            .fonts = fonts,
        }),
    };
    assert(st.renderer);
    assert(wui_tk_scene_reset(&st.scene, wui_tk_rect2f_make(0.0f, 0.0f, 320.0f, 200.0f)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&st.scene, wui_tk_rect2i_make(16, 16, 120, 80),
                                    wui_tk_rgb(60, 140, 220)) == WUI_TK_OK);

    struct yasl_loop *loop = yasl_loop_create();
    assert(loop);
    static const wui_tk_yasl_config CONFIG = { .size = { 320, 200 } };
    const wui_tk_yasl_host_hooks hooks = { .close = on_close };
    wui_tk_yasl_host host;
    wui_tk_yasl_host_init(&host, loop, &CONFIG, &hooks);
    wui_tk_yasl_host_set_fonts(&host, fonts);
    wui_tk_session *session = wui_tk_session_create();
    assert(session && wui_tk_session_start(session, 16384) == WUI_TK_OK);
    wui_tk_yasl_host_set_observer(&host, wui_tk_session_observer(session));

    wui_tk_yasl_window *windows[N_WINDOWS] = {0};
    window_state states[N_WINDOWS];
    wui_tk_renderer *retired = NULL;
    bool ready = true;
    for (int i = 0; i < N_WINDOWS && ready; i++) {
        states[i] = (window_state){ .st = &st, .index = i };
        windows[i] = wui_tk_yasl_window_open(&host, &(wui_tk_yasl_open_spec){
            .title = "vk loss test",
            .acquire_device = acquire_device,
            .release_device = release_device,
            .device_ud = &st,
            .compose = on_compose,
            .compose_ud = &states[i],
            .size = { 320, 200 },
            .windowed = true,
        });
        ready = windows[i] && wui_tk_yasl_window_has_gpu(windows[i]);
    }
    if (!ready) {
        fprintf(stderr, "vk_loss_live: skipped, no Vulkan window\n");
    } else {
        expect_frames(loop, &st, windows);
        assert(st.released == 0u);

        static const VkResult SURFACE[] = { VK_ERROR_SURFACE_LOST_KHR, VK_ERROR_INITIALIZATION_FAILED };
        for (size_t i = 0u; i < sizeof(SURFACE) / sizeof(SURFACE[0]); i++) {
            st.attached = 0u;
            surface_result = SURFACE[i];
            expect_frames(loop, &st, windows);
            assert(st.attached >= 1u);
            assert(st.released == 0u);
        }

        for (int i = 0; i < 2; i++) {
            st.attached = st.released = 0u;
            st.delay_acquire = i == 1;
            device_result = VK_ERROR_DEVICE_LOST;
            expect_frames(loop, &st, windows);
            assert(st.released >= 1u);
            assert(st.attached >= (unsigned)N_WINDOWS);
            for (int k = 0; k < N_WINDOWS; k++) {
                assert(wui_tk_yasl_window_has_gpu(windows[k]));
            }
        }

        /* Keep the old instance alive so a mistaken reattachment fails the
         * assertion below instead of calling Vulkan through a dead handle. */
        wui_tk_yasl_window *fixed = wui_tk_yasl_window_open(&host, &(wui_tk_yasl_open_spec){
            .title = "fixed device",
            .graphics_device = &st.device,
            .size = { 320, 200 },
            .windowed = true,
        });
        assert(fixed && wui_tk_yasl_window_has_gpu(fixed));
        retired = st.renderer;
        st.replacement = wui_tk_renderer_create(&(wui_tk_renderer_desc){
            .gpu = { .allow_software_vulkan = true },
            .fonts = fonts,
        });
        assert(st.replacement);
        st.attached = st.released = 0u;
        device_result = VK_ERROR_DEVICE_LOST;
        expect_frames(loop, &st, windows);
        assert(st.renderer == st.replacement);
        assert(!wui_tk_yasl_window_has_gpu(fixed));
    }

    wui_tk_yasl_host_destroy(&host);
    if (ready) {
        /* Exactly one successful submission must account for each input,
         * including a key press whose first frame lost the device. */
        char *trace = read_session_trace(session);
        unsigned submits = 0;
        for (const char *p = trace; (p = strstr(p, "\"input_to_present_us\"")); ++p) {
            ++submits;
        }
        assert(submits == st.requests);
        free(trace);
    }
    wui_tk_session_destroy(session);
    wui_tk_renderer_destroy(retired);
    wui_tk_scene_destroy(&st.scene);
    wui_tk_renderer_destroy(st.renderer);
    wui_tk_font_done_session(fonts);
    yasl_loop_destroy(loop);
    if (!ready) {
        return SKIP;
    }
    puts("PASS: vk_loss_live");
    return 0;
}
