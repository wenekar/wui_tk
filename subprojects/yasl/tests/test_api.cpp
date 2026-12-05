#include <yasl/yasl.h>
#if YASL_HAS_VULKAN
#include <yasl/vulkan.h>
#endif
#include <cassert>
int main()
{
    yasl_event e{};
    e.x = 1.5;
    e.pen.pressure = 0.25;
    assert(e.pen.pressure == 0.25 && e.text == nullptr);
    yasl_event presented{};
    presented.type = YASL_EVENT_PRESENTED;
    presented.action = YASL_PRESENTED_SHOWN;
    presented.present.token = 7;
    presented.present.flags = YASL_PRESENT_VSYNC | YASL_PRESENT_ESTIMATED;
    assert(presented.present.token == 7 && presented.present.presented_ns == 0);
    yasl_surface_options options{};
    options.width = -1;
    options.height = 10;
    assert(!yasl_surface_create(&options) && errno == EINVAL);
    yasl_gl_options gl{};
    assert(gl.major == 0 && gl.share == nullptr);
    yasl_cpu_frame frame{};
    assert(yasl_cpu_acquire(nullptr, &frame) == -ENODEV);
    assert(yasl_cpu_commit(nullptr, nullptr, 0, 0) == -ENODEV);
    assert(yasl_cpu_commit(nullptr, nullptr, 0, 9) == -ENODEV);
    assert(yasl_gl_present(nullptr, 9) == -ENODEV);
    yasl_cpu_discard(nullptr);
    yasl_native native{};
    assert(yasl_surface_get_native(nullptr, &native) == -ENODEV);
    yasl_shutdown();
    return 0;
}
