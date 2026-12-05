#include <yasl/yasl.h>

#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

static void fill_frame(const struct yasl_cpu_frame *frame, uint32_t pixel)
{
    assert(frame->stride_bytes >= frame->pixel_width * (int)sizeof(uint32_t));
    assert(frame->stride_bytes % (int)sizeof(uint32_t) == 0);
    size_t stride = (size_t)frame->stride_bytes / sizeof(uint32_t);
    for (int y = 0; y < frame->pixel_height; y++) {
        uint32_t *row = frame->pixels + (size_t)y * stride;
        for (int x = 0; x < frame->pixel_width; x++)
            row[x] = pixel;
    }
}

static void test_window(enum yasl_backend request, bool null_spec)
{
    struct yasl_options options = {.backend = request};
    assert(yasl_init(null_spec ? NULL : &options) == 0);
    assert(yasl_get_backend() == YASL_BACKEND_COCOA);

    struct yasl_surface_options spec = {
        .title = "Native backend test",
        .width = 160,
        .height = 100,
        .type = YASL_SURFACE_CPU,
        .tearing = true,
    };
    yasl_surface *surface = yasl_surface_create(&spec);
    assert(surface);

    struct yasl_native native = {0};
    assert(yasl_surface_get_native(surface, &native) == 0);
    assert(native.ns_window && native.ns_view);

    struct yasl_surface_info info = yasl_surface_get_info(surface);
    assert(info.pixel_width > 0 && info.pixel_height > 0);

    struct yasl_cpu_frame frame = {0};
    assert(yasl_cpu_acquire(surface, &frame) == 0);
    assert(frame.pixels);
    assert(frame.pixel_width == info.pixel_width && frame.pixel_height == info.pixel_height);
    assert(frame.stride_bytes >= frame.pixel_width * (int)sizeof(uint32_t));

    struct yasl_cpu_frame busy = {0};
    assert(yasl_cpu_acquire(surface, &busy) == -EBUSY);

    yasl_cpu_discard(surface);
    assert(yasl_cpu_commit(surface, NULL, 0, 0) == -EINVAL);

    /* Invalid damage fails validation and discards the acquired frame. */
    assert(yasl_cpu_acquire(surface, &frame) == 0 && frame.pixels);
    fill_frame(&frame, 0xff4080c0u);
    struct yasl_damage invalid = {.x = 0, .y = 0, .width = -1, .height = 1};
    assert(yasl_cpu_commit(surface, &invalid, 1, 0) == -EINVAL);
    assert(yasl_cpu_commit(surface, NULL, 0, 0) == -EINVAL);

    assert(yasl_cpu_acquire(surface, &frame) == 0 && frame.pixels);
    fill_frame(&frame, 0xff4080c0u);
    assert(yasl_cpu_commit(surface, NULL, 0, 0) == 0);
    assert(yasl_cpu_commit(surface, NULL, 0, 0) == -EINVAL);

    assert(yasl_surface_destroy(surface) == 0);
    assert(yasl_shutdown() == 0);
}

int main(void)
{
    test_window(YASL_BACKEND_AUTO, true);
    test_window(YASL_BACKEND_AUTO, false);
    test_window(YASL_BACKEND_COCOA, false);
    return 0;
}
