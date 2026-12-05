#include <yasl/yasl.h>
#include <assert.h>
static void on_event(void *userdata, const yasl_event *event)
{
    (void)userdata;
    (void)event;
}
int main(void)
{
    assert(yasl_shutdown() == 0);
    yasl_event event = {.type = YASL_EVENT_QUIT};
    assert(yasl_wait_event(&event, 0) == -ENODEV && event.type == YASL_EVENT_NONE);
    assert(yasl_wait_event(NULL, 0) == -EINVAL);
    assert(yasl_init(&(struct yasl_options){.backend = (enum yasl_backend)999}) == -EINVAL);
    /* The loop and its event callback come together or not at all. */
    yasl_loop *loop = yasl_loop_create();
    assert(loop);
    assert(yasl_init(&(struct yasl_options){.loop = loop}) == -EINVAL);
    assert(yasl_init(&(struct yasl_options){.on_event = on_event}) == -EINVAL);
    assert(yasl_loop_destroy(loop) == 0);
    assert(yasl_surface_request_frame(NULL) == -ENODEV);
    assert(yasl_surface_frame_interval_ns(NULL) == 0);
    assert(yasl_get_backend() == YASL_BACKEND_AUTO && yasl_get_features() == 0);
    assert(!yasl_surface_create(NULL) && errno == EINVAL);
    struct yasl_surface_options options = {.width = 0, .height = 64};
    assert(!yasl_surface_create(&options) && errno == EINVAL);
    options.width = 64;
    options.type = (enum yasl_surface_type)99;
    assert(!yasl_surface_create(&options) && errno == EINVAL);
    options.type = YASL_SURFACE_GL;
    options.gl.major = 9;
    assert(!yasl_surface_create(&options) && errno == EINVAL);
    struct yasl_cpu_frame frame = {.pixel_width = 9, .pixel_height = 9};
    assert(yasl_cpu_acquire(NULL, &frame) == -ENODEV && frame.pixel_width == 0 && frame.pixel_height == 0);
    assert(yasl_cpu_commit(NULL, NULL, 0, 0) == -ENODEV);
    yasl_cpu_discard(NULL);
    assert(!yasl_metal_get_layer(NULL) && errno == ENODEV);
    struct yasl_native native = {.x11_window = 7};
    assert(yasl_surface_get_native(NULL, &native) == -ENODEV && native.x11_window == 0);
    int px = 0, py = 0;
    double sx = 0, sy = 0;
    assert(yasl_surface_get_position(NULL, &px, &py) == -ENODEV);
    assert(yasl_surface_client_to_screen(NULL, 0, 0, &sx, &sy) == -ENODEV);
    assert(yasl_surface_destroy(NULL) == 0);
    assert(yasl_time_ns() > 0);
    struct yasl_surface_info info = yasl_surface_get_info(NULL);
    assert(info.width == 0 && info.pixel_height == 0 && info.scale == 1.0);
    assert(yasl_gl_make_current(NULL) == 0);
    struct yasl_monitor_info monitor;
    assert(yasl_get_monitor_count() == 0);
    assert(yasl_get_monitor(0, &monitor) == -ENOTSUP);
    assert(yasl_get_primary_monitor(&monitor) == -ENOTSUP);
    assert(yasl_get_appearance() == 0);
    assert(yasl_get_double_click_ms() == 400);
    assert(yasl_shutdown() == 0);
    return 0;
}
