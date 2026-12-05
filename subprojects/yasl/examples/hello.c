/* A CPU-rendered window. */
#include <yasl/yasl.h>

int main(void)
{
    yasl_surface *surface = yasl_surface_create(
        &(struct yasl_surface_options){.title = "Hello YASL", .width = 640, .height = 480});
    if (!surface)
        return 1;
    yasl_event event;
    while (yasl_wait_event(&event, -1) >= 0) {
        if (event.type == YASL_EVENT_CLOSE || event.type == YASL_EVENT_QUIT)
            break;
        if (event.type != YASL_EVENT_REFRESH)
            continue;
        struct yasl_cpu_frame cf;
        int rc = yasl_cpu_acquire(surface, &cf);
        if (rc == -EAGAIN) {
            yasl_surface_request_frame(surface);
            continue;
        }
        if (rc < 0)
            break;
        int w = cf.pixel_width, h = cf.pixel_height;
        int stride = cf.stride_bytes / (int)sizeof(uint32_t);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                /* Opaque premultiplied ARGB: red grows rightward, green downward. */
                uint32_t r = (uint32_t)(x * 255 / (w > 1 ? w - 1 : 1));
                uint32_t g = (uint32_t)(y * 255 / (h > 1 ? h - 1 : 1));
                cf.pixels[(size_t)y * (size_t)stride + (size_t)x] = 0xff000000u | r << 16 | g << 8 | (255 - r);
            }
        yasl_cpu_commit(surface, NULL, 0, 0);
    }
    return yasl_shutdown() < 0;
}
