/* Compositor restart: run by helpers/run_reconnect.py, which stops the compositor
 * after "ready", writes "stopped", kills the compositor after "committed", and
 * starts a new one after "lost". Windows must survive, retain their size, and
 * accept new CPU, GL, and Vulkan frames after DISPLAY_RESTORED. Frames committed
 * while the compositor is stopped report UNTRACKED once, ahead of DISPLAY_LOST,
 * and frames after DISPLAY_RESTORED report again. */
#include <yasl/yasl.h>
#if TEST_VULKAN
#include <yasl/vulkan.h>
#endif
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond, what) do { if (!(cond)) { const char *why; why = strerror(errno); \
    fprintf(stderr, "reconnect: %s failed at line %d (%s)\n", what, __LINE__, why); exit(1); } } while (0)

typedef void (*clear_color_fn)(float, float, float, float);
typedef void (*clear_fn)(unsigned);

static yasl_surface *cpu, *gl;

/* PRESENTED events by token, recorded by every wait. */
enum { TOKENS = 8 };
static int reports[TOKENS];
static unsigned outcomes[TOKENS];

static void record(const yasl_event *e)
{
    if (e->type != YASL_EVENT_PRESENTED)
        return;
    CHECK(e->present.token > 0 && e->present.token < TOKENS, "reporting a known token");
    CHECK(reports[e->present.token] == 0, "reporting each token once");
    reports[e->present.token]++;
    outcomes[e->present.token] = e->action;
}

/* Waits up to timeout_ms for an event of the given type, failing on any CLOSE. */
static yasl_event expect(enum yasl_event_type type, yasl_surface *surface, int timeout_ms)
{
    yasl_event e;
    for (int waited = 0; waited < timeout_ms; waited += 50) {
        CHECK(yasl_wait_event(&e, 50) >= 0, "wait");
        CHECK(e.type != YASL_EVENT_CLOSE, "keeping windows open");
        record(&e);
        if (e.type == type && (!surface || e.surface == surface)) return e;
    }
    fprintf(stderr, "reconnect: timed out waiting for event %d\n", type);
    exit(1);
}

/* Waits up to timeout_ms until tokens first..last have reported. */
static void expect_reports(uint64_t first, uint64_t last, int timeout_ms)
{
    yasl_event e;
    for (int waited = 0; waited < timeout_ms; waited += 50) {
        bool done = true;
        for (uint64_t t = first; t <= last; t++)
            done = done && reports[t];
        if (done) return;
        CHECK(yasl_wait_event(&e, 50) >= 0, "wait");
        CHECK(e.type != YASL_EVENT_CLOSE && e.type != YASL_EVENT_DISPLAY_LOST, "display stays connected");
        record(&e);
    }
    fprintf(stderr, "reconnect: timed out waiting for tokens %llu to %llu\n",
            (unsigned long long)first, (unsigned long long)last);
    exit(1);
}

static void fill_cpu_frame(const struct yasl_cpu_frame *frame, uint32_t pixel)
{
    CHECK(frame->pixel_width > 0 && frame->pixel_height > 0, "positive CPU frame size");
    CHECK(frame->stride_bytes >= frame->pixel_width * (int)sizeof(uint32_t) &&
          frame->stride_bytes % (int)sizeof(uint32_t) == 0, "valid CPU frame stride");
    size_t stride = (size_t)frame->stride_bytes / sizeof(uint32_t);
    for (int y = 0; y < frame->pixel_height; y++) {
        uint32_t *row = frame->pixels + (size_t)y * stride;
        for (int x = 0; x < frame->pixel_width; x++)
            row[x] = pixel;
    }
}

static void draw_gl(float red, uint64_t token)
{
    CHECK((yasl_gl_make_current(gl) == 0), "binding GL");
    clear_color_fn clear_color = (clear_color_fn)yasl_gl_get_proc_address("glClearColor");
    clear_fn clear = (clear_fn)yasl_gl_get_proc_address("glClear");
    CHECK(clear_color && clear, "loading GL procedures");
    clear_color(red, 0.2f, 0.3f, 1);
    clear(0x00004000u);
    CHECK((yasl_gl_present(gl, token) == 0), "swapping GL buffers");
}

#if TEST_VULKAN
static VkInstance instance;
static yasl_surface *vk;

static VkSurfaceKHR vulkan_surface(void)
{
    VkSurfaceKHR out = VK_NULL_HANDLE;
    CHECK(yasl_vulkan_create_surface(vk, instance, NULL, &out) == VK_SUCCESS, "creating Vulkan surface");
    return out;
}
#endif

int main(void)
{
    CHECK(yasl_init(&(struct yasl_options){.backend = YASL_BACKEND_WAYLAND}) == 0, "selecting Wayland");
    cpu = yasl_surface_create(&(struct yasl_surface_options){.title="reconnect CPU", .width=160, .height=120});
    CHECK(cpu, "creating CPU window");
    gl = yasl_surface_create(&(struct yasl_surface_options){.title="reconnect GL", .width=160, .height=120, .type=YASL_SURFACE_GL});
    CHECK(gl, "creating GL window");

    expect(YASL_EVENT_REFRESH, cpu, 5000);
    struct yasl_cpu_frame frame = {0};
    CHECK(yasl_cpu_acquire(cpu, &frame) == 0 && frame.pixels, "acquiring CPU frame");
    yasl_cpu_discard(cpu);
    CHECK(yasl_cpu_acquire(cpu, &frame) == 0 && frame.pixels, "re-acquiring CPU frame");
    int w = frame.pixel_width, h = frame.pixel_height;
    fill_cpu_frame(&frame, 0xff336699u);
    CHECK(yasl_cpu_commit(cpu, NULL, 0, 1) == 0, "committing CPU frame");
    draw_gl(0.8f, 2);
    /* Weston sends the frame callbacks before the feedback, so EGL's next swap does not
     * wait for the compositor once both tokens reported. */
    expect_reports(1, 2, 5000);
    CHECK(outcomes[1] == YASL_PRESENTED_SHOWN && outcomes[2] == YASL_PRESENTED_SHOWN,
          "showing the first frames");

#if TEST_VULKAN
    struct yasl_vulkan_requirements requirements;
    CHECK(yasl_vulkan_init(vkGetInstanceProcAddr, &requirements) == 0, "loading Vulkan");
    vk = yasl_surface_create(&(struct yasl_surface_options){.title="reconnect Vulkan", .width=160, .height=120, .type=YASL_SURFACE_NATIVE});
    CHECK(vk, "creating Vulkan window");
    VkInstanceCreateInfo info = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .flags = requirements.flags, .enabledExtensionCount = requirements.extension_count,
        .ppEnabledExtensionNames = requirements.extensions};
    CHECK(vkCreateInstance(&info, NULL, &instance) == VK_SUCCESS, "creating Vulkan instance");
    CHECK(vulkan_surface() != VK_NULL_HANDLE, "Vulkan handle");
#endif

    puts("ready");
    fflush(stdout);
    char line[32];
    CHECK(fgets(line, sizeof line, stdin) && strcmp(line, "stopped\n") == 0,
          "reading the stop notice");
    /* The stopped compositor reads neither frame, so both tokens are pending at the kill. */
    CHECK(yasl_cpu_acquire(cpu, &frame) == 0 && frame.pixels, "acquiring CPU frame while stopped");
    fill_cpu_frame(&frame, 0xff996633u);
    CHECK(yasl_cpu_commit(cpu, NULL, 0, 3) == 0, "committing CPU frame while stopped");
    draw_gl(0.5f, 4);
    puts("committed");
    fflush(stdout);

    yasl_event lost = expect(YASL_EVENT_DISPLAY_LOST, NULL, 10000);
    CHECK(lost.action == YASL_LOST_RECONNECTING, "reporting a loss that reconnects");
    CHECK(reports[3] == 1 && reports[4] == 1 && outcomes[3] == YASL_PRESENTED_UNTRACKED &&
          outcomes[4] == YASL_PRESENTED_UNTRACKED, "reporting pending tokens before the loss");
    struct yasl_native native;
    CHECK(yasl_surface_get_native(cpu, &native) == -ENOTCONN && !native.wl_display && !native.wl_surface,
        "rejecting native handles while offline");
    CHECK(yasl_cpu_acquire(cpu, &frame) == -ENOTCONN, "rejecting CPU acquisition while offline");
    CHECK(yasl_gl_make_current(gl) == -ENOTCONN, "rejecting GL binding while offline");
    CHECK(yasl_gl_make_current(NULL) == 0, "detaching GL while offline");
    /* The Vulkan window stays live across the loss. YASL releases its
     * VkSurfaceKHR when the old native window goes, so the application can
     * build a new one. */
    CHECK(!yasl_surface_create(&(struct yasl_surface_options){.title="offline", .width=64, .height=64}), "refusing windows while offline");
    CHECK(errno == ENOTCONN, "reporting the disconnect");
    puts("lost");
    fflush(stdout);

    expect(YASL_EVENT_DISPLAY_RESTORED, NULL, 15000);
    CHECK(yasl_surface_get_native(cpu, &native) == 0 && native.wl_display && native.wl_surface,
        "querying restored native handles");
    expect(YASL_EVENT_REFRESH, cpu, 5000);
    CHECK(yasl_cpu_acquire(cpu, &frame) == 0 && frame.pixels, "acquiring CPU frame after reconnect");
    CHECK(frame.pixel_width == w && frame.pixel_height == h, "keeping the window size");
    fill_cpu_frame(&frame, 0xff336699u);
    CHECK(yasl_cpu_commit(cpu, NULL, 0, 5) == 0, "committing CPU frame after reconnect");
    draw_gl(0.1f, 6);
    expect_reports(5, 6, 5000);
    CHECK(outcomes[5] == YASL_PRESENTED_SHOWN && outcomes[6] == YASL_PRESENTED_SHOWN,
          "showing frames after reconnect");
#if TEST_VULKAN
    CHECK(vulkan_surface() != VK_NULL_HANDLE, "restored Vulkan handle");
    CHECK(yasl_vulkan_destroy_surface(vk) == 0, "destroying Vulkan surface");
    vkDestroyInstance(instance, NULL);
#endif

    /* A second window proves the new connection accepts creation. */
    CHECK(yasl_surface_create(&(struct yasl_surface_options){.title="after reconnect", .width=64, .height=64}), "creating a window after reconnect");
    yasl_gl_make_current(NULL);
    yasl_shutdown();
    puts("restored");
    return 0;
}
