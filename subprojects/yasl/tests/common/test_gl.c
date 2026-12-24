#define _POSIX_C_SOURCE 200809L

#include <yasl/yasl.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef const unsigned char *(*get_string_fn)(unsigned);
typedef void (*clear_color_fn)(float, float, float, float);
typedef void (*clear_fn)(unsigned);
typedef void (*finish_fn)(void);
typedef void (*read_pixels_fn)(int, int, int, int, unsigned, unsigned, void *);
typedef void (*gen_textures_fn)(int, unsigned *);
typedef void (*bind_texture_fn)(unsigned, unsigned);
typedef unsigned char (*is_texture_fn)(unsigned);
typedef void (*delete_textures_fn)(int, const unsigned *);

enum { GL_RENDERER_ = 0x1f01, GL_VERSION_ = 0x1f02, GL_COLOR_BUFFER_BIT_ = 0x00004000,
       GL_RGBA_ = 0x1908, GL_UNSIGNED_BYTE_ = 0x1401, GL_TEXTURE_2D_ = 0x0de1 };

static yasl_surface *primary;
static yasl_surface *shared;
static yasl_surface *cpu;

static void fail(const char *message, int line)
{
    const char *description = NULL;
    int error = errno;
    description = strerror(error);
    fprintf(stderr, "GL integration failure at line %d: %s (YASL error %d: %s, native error %d)\n",
            line, message, error, description ? description : "none", errno);
    (void)yasl_gl_make_current(NULL);
    if (cpu) yasl_surface_destroy(cpu);
    if (shared) yasl_surface_destroy(shared);
    if (primary) yasl_surface_destroy(primary);
    yasl_shutdown();
    exit(1);
}

#define REQUIRE(condition, message) do { if (!(condition)) fail((message), __LINE__); } while (0)

#define LOAD_GL(function, type, symbol) do { \
    union { yasl_gl_proc generic; type typed; } conversion; \
    conversion.generic = yasl_gl_get_proc_address(symbol); \
    REQUIRE(conversion.generic != NULL, "missing OpenGL function " symbol); \
    function = conversion.typed; \
} while (0)

static double seconds_now(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* Tokens of render-thread frames start at RENDER_TOKEN; wait_event() records their reports,
 * which arrive while the main thread waits for other events. */
#define RENDER_TOKEN 1000000u
#define RENDER_FRAMES_MAX 65536
static unsigned char render_reported[RENDER_FRAMES_MAX];
static int render_reports;

static int wait_event(yasl_event *event, int timeout)
{
    int result = yasl_wait_event(event, timeout);
    if (result > 0 && event->type == YASL_EVENT_PRESENTED && event->present.token >= RENDER_TOKEN) {
        uint64_t frame = event->present.token - RENDER_TOKEN;
        REQUIRE(event->surface == primary && frame < RENDER_FRAMES_MAX && !render_reported[frame],
                "report each render-thread frame once");
        render_reported[frame] = 1;
        render_reports++;
    }
    return result;
}

static void wait_for_size(yasl_surface *surface, int width, int height)
{
    double deadline = seconds_now() + 8.0;
    int actual_width = 0, actual_height = 0;
    while (seconds_now() < deadline) {
        struct yasl_surface_info info = yasl_surface_get_info(surface);
        actual_width = info.width;
        actual_height = info.height;
        if (actual_width == width && actual_height == height) return;
        yasl_event event = {0};
        int result = wait_event(&event, 50);
        REQUIRE(result >= 0, "waiting for configure event");
    }
    char message[128];
    snprintf(message, sizeof(message), "resize did not settle at %dx%d (got %dx%d)",
             width, height, actual_width, actual_height);
    fail(message, __LINE__);
}

struct render_thread {
    yasl_surface *surface;
    clear_fn clear;
    atomic_bool stop;
    atomic_int frames;
    atomic_int error;
};

static void *render_frames(void *arg)
{
    struct render_thread *t = arg;
    if (yasl_gl_make_current(t->surface) != 0 || yasl_gl_set_swap_interval(t->surface, 0) != 0) {
        atomic_store(&t->error, 1);
        return NULL;
    }
    while (!atomic_load(&t->stop) && atomic_load(&t->frames) < RENDER_FRAMES_MAX) {
        t->clear(GL_COLOR_BUFFER_BIT_);
        if (yasl_gl_present(t->surface, RENDER_TOKEN + (uint64_t)atomic_load(&t->frames)) != 0) {
            atomic_store(&t->error, 1);
            break;
        }
        atomic_fetch_add(&t->frames, 1);
        struct timespec pause = {.tv_nsec = 1000000};
        nanosleep(&pause, NULL);
    }
    if (yasl_gl_make_current(NULL) != 0)
        atomic_store(&t->error, 1);
    return NULL;
}

/* A rendering thread presents tagged frames while the main thread resizes the surface and
 * dispatches events; each frame that the thread presented reports exactly once. */
static void test_render_thread(clear_fn clear)
{
    REQUIRE(yasl_gl_make_current(NULL) == 0, "detach before render thread");
    struct render_thread thread = {.surface = primary, .clear = clear};
    pthread_t id;
    REQUIRE(pthread_create(&id, NULL, render_frames, &thread) == 0, "start render thread");
    double deadline = seconds_now() + 5.0;
    while (!atomic_load(&thread.frames) && !atomic_load(&thread.error) && seconds_now() < deadline) {
        yasl_event event = {0};
        REQUIRE(wait_event(&event, 20) >= 0, "wait for render thread");
    }
    for (int i = 0; i < 6; i++) {
        int width = 340 + 10 * i, height = 250 + 10 * i;
        REQUIRE(yasl_surface_request_size(primary, width, height) == 0, "resize during GL swaps");
        wait_for_size(primary, width, height);
        yasl_event event = {0};
        REQUIRE(wait_event(&event, 20) >= 0, "dispatch during GL swaps");
    }
    /* Resizes settle within a few frames, so the thread continues presenting for 0.08 s
     * after the last resize while the main thread dispatches its reports. */
    deadline = seconds_now() + 0.08;
    while (seconds_now() < deadline && !atomic_load(&thread.error)) {
        yasl_event event = {0};
        REQUIRE(wait_event(&event, 20) >= 0, "dispatch during GL swaps");
    }
    atomic_store(&thread.stop, true);
    REQUIRE(pthread_join(id, NULL) == 0, "join render thread");
    int frames = atomic_load(&thread.frames);
    REQUIRE(!atomic_load(&thread.error) && frames > 0, "present frames on render thread");
    deadline = seconds_now() + 3.0;
    while (render_reports < frames && seconds_now() < deadline) {
        yasl_event event = {0};
        REQUIRE(wait_event(&event, 20) >= 0, "wait for render-thread frame reports");
    }
    fprintf(stderr, "%d render-thread frames, %d reports\n", frames, render_reports);
    REQUIRE(render_reports == frames, "report every render-thread frame");
    REQUIRE(yasl_gl_make_current(primary) == 0, "restore GL context");
}

#define X11_TOKENS 12

/* Presents X11_TOKENS tagged frames back to back, then requires one PRESENTED event per
 * token. YASL_TEST_X11_GL_REPORTS names the outcome: "shown" for a Mesa DRI3 driver on
 * Xwayland, whose Present completions report ESTIMATED frame steps within six refresh
 * intervals of the swap, and "untracked" when completions never arrive (Xwayland -shm,
 * where the eighth tagged swap resolves the waiting tokens) or the driver is not tracked
 * (zink). Without the variable, either outcome passes, and a SHOWN report can also carry
 * the flags of a Flip on Xorg at swap interval 1. */
static void test_x11_presented_tokens(clear_fn clear)
{
    const char *expected = getenv("YASL_TEST_X11_GL_REPORTS");
    bool shown = expected && !strcmp(expected, "shown");
    bool untracked = expected && !strcmp(expected, "untracked");
    REQUIRE(!expected || shown || untracked, "YASL_TEST_X11_GL_REPORTS is shown or untracked");
    uint64_t submitted[X11_TOKENS + 1] = {0};
    yasl_event reports[X11_TOKENS + 1];
    memset(reports, 0, sizeof(reports));
    int received = 0;
    double deadline = seconds_now() + 5.0;
    for (uint64_t token = 1; received < X11_TOKENS && seconds_now() < deadline;) {
        if (token <= X11_TOKENS) {
            clear(GL_COLOR_BUFFER_BIT_);
            submitted[token] = yasl_time_ns();
            REQUIRE(yasl_gl_present(primary, token) == 0, "present a tagged frame");
            token++;
        }
        yasl_event event = {0};
        int result;
        while ((result = yasl_wait_event(&event, token > X11_TOKENS ? 20 : 0)) > 0) {
            if (event.type != YASL_EVENT_PRESENTED)
                continue;
            uint64_t t = event.present.token;
            REQUIRE(event.surface == primary && t >= 1 && t <= X11_TOKENS &&
                    reports[t].type == YASL_EVENT_NONE, "report each tagged frame once");
            reports[t] = event;
            received++;
            if (token > X11_TOKENS)
                break;
        }
        REQUIRE(result >= 0, "wait for frame reports");
    }
    REQUIRE(received == X11_TOKENS, "report every tagged frame");
    const uint32_t flip = YASL_PRESENT_HW_CLOCK | YASL_PRESENT_HW_COMPLETION |
                          YASL_PRESENT_ZERO_COPY | YASL_PRESENT_VSYNC;
    uint64_t last_shown = 0;
    for (uint64_t token = 1; token <= X11_TOKENS; token++) {
        const yasl_event *r = &reports[token];
        fprintf(stderr, "token %llu: outcome %u, presented %lld ns and received %lld ns after the swap, refresh %llu ns, flags %#x\n",
                (unsigned long long)token, r->action,
                r->present.presented_ns ? (long long)(r->present.presented_ns - submitted[token]) : 0,
                (long long)(r->time_ns - submitted[token]), (unsigned long long)r->present.refresh_ns,
                r->present.flags);
        REQUIRE(r->present.refresh_ns >= 1000000u && r->present.refresh_ns <= 1000000000u,
                "report a refresh interval");
        if (r->action == YASL_PRESENTED_UNTRACKED) {
            REQUIRE(!shown, "show tagged frames on a Present-capable server");
            REQUIRE(!r->present.presented_ns && !r->present.flags, "report an untracked frame without a time");
            continue;
        }
        REQUIRE(!untracked, "report frames untracked without Present feedback");
        REQUIRE(r->action == YASL_PRESENTED_SHOWN, "show each tagged frame at swap interval 1");
        REQUIRE(r->present.flags == YASL_PRESENT_ESTIMATED || (!shown && r->present.flags == flip),
                "report Xwayland frame steps and Xorg copies ESTIMATED, Xorg flips with VSYNC");
        /* Xwayland reports the refresh of its own mode, which can be shorter than the
         * compositor's frame interval that paces its frame steps. */
        REQUIRE(r->present.presented_ns >= submitted[token] &&
                r->present.presented_ns <= submitted[token] + 6 * r->present.refresh_ns,
                "show the frame within six refresh intervals");
        REQUIRE(r->present.presented_ns > last_shown, "show frames in order");
        last_shown = r->present.presented_ns;
    }
}

/* Presents tagged frames one at a time and requires one PRESENTED event per token. The
 * compositor shows each frame within four refresh intervals of the swap, at the refresh
 * that YASL_TEST_REFRESH_NS names when set. */
static void test_wayland_presented_tokens(clear_fn clear)
{
    const char *refresh_env = getenv("YASL_TEST_REFRESH_NS");
    uint64_t expected_refresh = refresh_env ? strtoull(refresh_env, NULL, 10) : 0;
    uint64_t last_shown = 0;
    for (uint64_t token = 1; token <= 4; token++) {
        clear(GL_COLOR_BUFFER_BIT_);
        uint64_t submitted = yasl_time_ns();
        REQUIRE(yasl_gl_present(primary, token) == 0, "present a tagged frame");
        yasl_event report = {0};
        double deadline = seconds_now() + 3.0;
        while (report.type != YASL_EVENT_PRESENTED && seconds_now() < deadline) {
            yasl_event event = {0};
            REQUIRE(yasl_wait_event(&event, 20) >= 0, "wait for a frame report");
            if (event.type == YASL_EVENT_PRESENTED)
                report = event;
        }
        REQUIRE(report.type == YASL_EVENT_PRESENTED && report.surface == primary &&
                report.present.token == token, "report each tagged frame once, in order");
        uint64_t refresh = report.present.refresh_ns;
        fprintf(stderr, "token %llu: outcome %u, presented %lld ns after the swap, refresh %llu ns, flags %#x\n",
                (unsigned long long)token, report.action,
                (long long)(report.present.presented_ns - submitted), (unsigned long long)refresh,
                report.present.flags);
        REQUIRE(report.action == YASL_PRESENTED_SHOWN, "show a tagged Wayland frame");
        REQUIRE(!expected_refresh || refresh == expected_refresh, "report the output refresh");
        REQUIRE(report.present.presented_ns >= submitted &&
                report.present.presented_ns <= submitted + 4 * refresh,
                "show the frame within four refresh intervals");
        REQUIRE(report.present.presented_ns > last_shown, "show frames in order");
        last_shown = report.present.presented_ns;
    }
}

/* Requires one PRESENTED event per tagged frame at swap interval 1 and returns with swap
 * interval 0 on the primary surface. */
static void test_presented_tokens(clear_fn clear, bool wayland)
{
    REQUIRE(yasl_gl_set_swap_interval(primary, 1) == 0, "enable swap interval");
    if (wayland)
        test_wayland_presented_tokens(clear);
    else
        test_x11_presented_tokens(clear);
    /* No token reports twice. */
    yasl_event event = {0};
    while (yasl_wait_event(&event, 0) > 0)
        REQUIRE(event.type != YASL_EVENT_PRESENTED, "report each token once");
    /* At swap interval 1, Mesa's eglSwapBuffers waits for the previous frame callback,
     * which hides duplicate REFRESH events from the one-REFRESH-per-frame check in main. */
    REQUIRE(yasl_gl_set_swap_interval(primary, 0) == 0, "disable swap interval");
}

int main(int argc, char **argv)
{
    REQUIRE(argc == 2, "expected backend argument: wayland or x11");
    if (!strcmp(argv[1], "wayland")) REQUIRE(yasl_init(&(struct yasl_options){.backend = YASL_BACKEND_WAYLAND}) == 0, "select Wayland backend");
    else if (!strcmp(argv[1], "x11")) REQUIRE(yasl_init(&(struct yasl_options){.backend = YASL_BACKEND_X11}) == 0, "select X11 backend");
    else REQUIRE(false, "backend must be wayland or x11");

    primary = yasl_surface_create(&(struct yasl_surface_options){.title="YASL GL test", .width=320, .height=240, .type=YASL_SURFACE_GL});
    REQUIRE(yasl_get_features() & YASL_FEATURE_OPENGL, "report OpenGL support");
    REQUIRE(primary != NULL, "create default OpenGL 3.2 surface");
    REQUIRE((yasl_gl_make_current(primary) == 0), "make first GL context current");

    get_string_fn get_string = NULL;
    clear_color_fn clear_color = NULL;
    clear_fn clear = NULL;
    finish_fn finish = NULL;
    read_pixels_fn read_pixels = NULL;
    gen_textures_fn gen_textures = NULL;
    bind_texture_fn bind_texture = NULL;
    is_texture_fn is_texture = NULL;
    delete_textures_fn delete_textures = NULL;
    LOAD_GL(get_string, get_string_fn, "glGetString");
    LOAD_GL(clear_color, clear_color_fn, "glClearColor");
    LOAD_GL(clear, clear_fn, "glClear");
    LOAD_GL(finish, finish_fn, "glFinish");
    LOAD_GL(read_pixels, read_pixels_fn, "glReadPixels");
    LOAD_GL(gen_textures, gen_textures_fn, "glGenTextures");
    LOAD_GL(bind_texture, bind_texture_fn, "glBindTexture");
    LOAD_GL(is_texture, is_texture_fn, "glIsTexture");
    LOAD_GL(delete_textures, delete_textures_fn, "glDeleteTextures");
    const unsigned char *version = get_string(GL_VERSION_);
    REQUIRE(version && version[0], "query GL version string");
    /* A driver override such as MESA_LOADER_DRIVER_OVERRIDE=zink can fall back to another
     * driver, so a run that targets one driver checks the renderer it got. */
    const char *expected_renderer = getenv("YASL_TEST_GL_RENDERER");
    const char *renderer = (const char *)get_string(GL_RENDERER_);
    fprintf(stderr, "GL renderer: %s\n", renderer ? renderer : "(none)");
    if (expected_renderer && (!renderer || !strstr(renderer, expected_renderer))) {
        fprintf(stderr, "Skipping: the GL renderer is not %s\n", expected_renderer);
        (void)yasl_gl_make_current(NULL);
        yasl_surface_destroy(primary);
        yasl_shutdown();
        return 77;
    }

    clear_color(0.2f, 0.4f, 0.8f, 1.0f);
    clear(GL_COLOR_BUFFER_BIT_);
    finish();
    unsigned char pixel[4] = {0};
    int pixel_width = 0, pixel_height = 0;
    pixel_width = yasl_surface_get_info(primary).pixel_width;
    pixel_height = yasl_surface_get_info(primary).pixel_height;
    REQUIRE(pixel_width > 0 && pixel_height > 0, "query initial framebuffer size");
    read_pixels(pixel_width / 2, pixel_height / 2, 1, 1, GL_RGBA_, GL_UNSIGNED_BYTE_, pixel);
    REQUIRE(abs((int)pixel[0] - 51) <= 3 && abs((int)pixel[1] - 102) <= 3 &&
            abs((int)pixel[2] - 204) <= 3 && pixel[3] >= 250,
            "read rendered pixel from the native GL framebuffer");
    REQUIRE((yasl_gl_set_swap_interval(primary, 0) == 0), "disable swap interval");
    REQUIRE((yasl_gl_present(primary, 0) == 0), "swap first GL surface");

    unsigned texture = 0;
    gen_textures(1, &texture);
    bind_texture(GL_TEXTURE_2D_, texture);
    REQUIRE(is_texture(texture), "create a shareable GL texture");

    shared = yasl_surface_create(&(struct yasl_surface_options){.title="YASL GL shared context", .width=160, .height=120, .type=YASL_SURFACE_GL, .gl = {.share = primary}});
    REQUIRE(shared != NULL, "create shared GL context");
    REQUIRE((yasl_gl_make_current(shared) == 0), "make shared context current");
    REQUIRE(is_texture(texture), "verify context shares GL objects");
    delete_textures(1, &texture);
    REQUIRE((yasl_gl_make_current(primary) == 0), "restore primary GL context");

    REQUIRE((yasl_surface_request_size(primary, 400, 300) == 0), "request surface resize");
    wait_for_size(primary, 400, 300);
    pixel_width = yasl_surface_get_info(primary).pixel_width;
    pixel_height = yasl_surface_get_info(primary).pixel_height;
    double scale = yasl_surface_get_info(primary).scale;
    REQUIRE(abs(pixel_width - (int)lround(400 * scale)) <= 1 &&
            abs(pixel_height - (int)lround(300 * scale)) <= 1,
            "query resized framebuffer dimensions");
    clear_color(0.7f, 0.1f, 0.3f, 1.0f);
    clear(GL_COLOR_BUFFER_BIT_);
    REQUIRE((yasl_gl_present(primary, 0) == 0), "swap resized GL surface");
    test_presented_tokens(clear, !strcmp(argv[1], "wayland"));

    /* An animation that asks for each next frame gets one REFRESH per frame
     * shown, even though GL surfaces also get a REFRESH when a frame is shown. */
    REQUIRE(yasl_surface_request_frame(primary) == 0, "request a frame");
    int frames = 0;
    static const double animation_s = 0.4;
    double animation_end = seconds_now() + animation_s;
    while (seconds_now() < animation_end) {
        yasl_event event = {0};
        int result = yasl_wait_event(&event, 50);
        REQUIRE(result >= 0, "wait during animation");
        if (result == 0 || event.type != YASL_EVENT_REFRESH || event.surface != primary)
            continue;
        frames++;
        REQUIRE(yasl_surface_request_frame(primary) == 0, "request the next frame");
        clear(GL_COLOR_BUFFER_BIT_);
        REQUIRE(yasl_gl_present(primary, 0) == 0, "present an animation frame");
    }
    uint64_t interval = yasl_surface_frame_interval_ns(primary);
    int expected = interval ? (int)(animation_s * 1e9 / (double)interval) : 24;
    if (expected < 12) expected = 24;
    fprintf(stderr, "%d REFRESH events in %.1f s of GL animation (%d expected of %llu ns)\n",
            frames, animation_s, expected, (unsigned long long)interval);
    REQUIRE(frames >= expected / 2 && frames <= expected + expected / 2 + 2,
            "one REFRESH per frame shown");

    test_render_thread(clear);

    REQUIRE(yasl_surface_create(&(struct yasl_surface_options){.title="invalid attrs", .width=100, .height=100, .type=YASL_SURFACE_GL, .gl = {.major = -1}}) == NULL && errno == EINVAL,
            "reject invalid GL context options");
    cpu = yasl_surface_create(&(struct yasl_surface_options){.title="CPU surface", .width=100, .height=100});
    REQUIRE(yasl_surface_create(&(struct yasl_surface_options){.title="no CPU sharing", .width=100, .height=100, .type=YASL_SURFACE_GL, .gl = {.share = cpu}}) == NULL && errno == EINVAL,
            "reject a non-GL share surface");
    REQUIRE(cpu != NULL, "create CPU surface for incompatibility check");
    REQUIRE((yasl_gl_make_current(cpu) < 0), "reject CPU surface as a GL context");

    REQUIRE((yasl_gl_make_current(NULL) == 0), "detach GL context before destruction");
    yasl_surface_destroy(cpu); cpu = NULL;
    yasl_surface_destroy(shared); shared = NULL;
    yasl_surface_destroy(primary); primary = NULL;
    yasl_shutdown();
    return 0;
}
