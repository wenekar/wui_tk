/* Pen canvas: pressure, eraser, and coherent strokes on a CPU surface. */
#include <yasl/yasl.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define PAPER 0xfff0eee8u
#define INK 0xff202830u

static void stamp(uint32_t *pixels, int w, int h, double x, double y, double radius, bool erase)
{
    int left = (int)floor(x - radius), top = (int)floor(y - radius);
    int right = (int)ceil(x + radius), bottom = (int)ceil(y + radius);
    if (left < 0) left = 0;
    if (top < 0) top = 0;
    if (right > w) right = w;
    if (bottom > h) bottom = h;
    for (int row = top; row < bottom; row++) {
        for (int col = left; col < right; col++) {
            double dx = col - x, dy = row - y;
            if (dx * dx + dy * dy <= radius * radius) pixels[(size_t)row * (size_t)w + (size_t)col] = erase ? PAPER : INK;
        }
    }
}

/* Keeps an application-owned backing canvas across double-buffered frames and resizes. */
static bool canvas_prepare(uint32_t **backing, int *bw, int *bh, int w, int h, bool clear)
{
    if (w <= 0 || h <= 0) return false;
    if (!*backing || w != *bw || h != *bh) {
        size_t total = (size_t)w * (size_t)h;
        uint32_t *next = malloc(total * sizeof(*next));
        if (!next) return false;
        for (size_t i = 0; i < total; i++) next[i] = PAPER;
        if (*backing && !clear) {
            int copy_w = w < *bw ? w : *bw;
            int copy_h = h < *bh ? h : *bh;
            for (int y = 0; y < copy_h; y++)
                memcpy(next + (size_t)y * (size_t)w, *backing + (size_t)y * (size_t)*bw,
                       (size_t)copy_w * sizeof(*next));
        }
        free(*backing);
        *backing = next;
        *bw = w;
        *bh = h;
        return true;
    }
    if (clear) {
        size_t total = (size_t)w * (size_t)h;
        for (size_t i = 0; i < total; i++) (*backing)[i] = PAPER;
    }
    return true;
}

int main(int argc, char **argv)
{
    bool smoke = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--smoke-test")) smoke = true;
        else if (!strcmp(argv[i], "--backend") && i + 1 < argc) {
            const char *b = argv[++i];
            enum yasl_backend backend = !strcmp(b, "wayland") ? YASL_BACKEND_WAYLAND :
                                        !strcmp(b, "x11") ? YASL_BACKEND_X11 : YASL_BACKEND_COCOA;
            if (yasl_init(&(struct yasl_options){.backend = backend}) < 0) return 1;
        } else return 1;
    }
    yasl_surface *s = yasl_surface_create(&(struct yasl_surface_options){.title="YASL pen canvas — C clears, Escape exits", .width=800, .height=600});
    if (!s) return 1;
    uint32_t *backing = NULL;
    int backing_w = 0, backing_h = 0, frames = 0, result = 1;
    bool contact = false, dirty = false, pending_clear = false;
    double last_x = 0, last_y = 0;
    yasl_event e;
    for (;;) {
        int n = yasl_wait_event(&e, smoke ? 20 : -1);
        if (n < 0) break;
        if (smoke && frames && n == 0) { result = 0; break; }
        bool escape = e.type == YASL_EVENT_KEY && e.action == YASL_KEY_PRESS && e.key.key == YASL_KEY_ESCAPE;
        if (e.type == YASL_EVENT_CLOSE || e.type == YASL_EVENT_QUIT || escape) { result = 0; break; }
        bool clear = false, draw = false, erase = false, down = false;
        if (e.type == YASL_EVENT_REFRESH) dirty = true;
        double x = 0, y = 0, p = 0.5;
        switch (e.type) {
        case YASL_EVENT_KEY:
            if (e.action == YASL_KEY_PRESS && e.key.key == YASL_KEY_C) clear = dirty = true;
            break;
        case YASL_EVENT_PEN:
            x = e.x; y = e.y;
            p = (e.pen.axes & YASL_PEN_PRESSURE) ? e.pen.pressure : 0.5;
            erase = e.pen.tool == YASL_PEN_ERASER;
            down = e.pen.in_contact;
            draw = down && (e.action == YASL_PEN_DOWN || e.action == YASL_PEN_MOVE);
            if (e.action == YASL_PEN_LEAVE || e.action == YASL_PEN_CANCEL) contact = false;
            break;
        case YASL_EVENT_POINTER:
            x = e.x; y = e.y;
            down = (e.pointer.buttons & YASL_BUTTON_BIT(YASL_BUTTON_PRIMARY)) != 0;
            draw = down && (e.action == YASL_POINTER_DOWN || e.action == YASL_POINTER_MOVE);
            break;
        case YASL_EVENT_INPUT_RESET:
            contact = false;
            break;
        default:
            break;
        }
        if (clear) pending_clear = true;
        if (draw || pending_clear) {
            struct yasl_surface_info info = yasl_surface_get_info(s);
            if (info.pixel_width > 0 && info.pixel_height > 0) {
                int old_w = backing_w, old_h = backing_h;
                if (!canvas_prepare(&backing, &backing_w, &backing_h,
                                    info.pixel_width, info.pixel_height, pending_clear))
                    break;
                pending_clear = false;
                if (backing_w != old_w || backing_h != old_h) contact = false;
                if (draw) {
                    x *= info.scale; y *= info.scale;
                    double radius = (1.5 + 12 * p) * info.scale;
                    double dx = contact ? x - last_x : 0, dy = contact ? y - last_y : 0;
                    int steps = (int)ceil(hypot(dx, dy) / (radius * 0.4));
                    if (steps < 1) steps = 1;
                    for (int i = 1; i <= steps; i++)
                        stamp(backing, backing_w, backing_h, x - dx + dx * i / steps,
                              y - dy + dy * i / steps, radius, erase);
                    last_x = x; last_y = y;
                }
                dirty = true;
            }
        }
        if (dirty) {
            struct yasl_cpu_frame cf;
            int rc = yasl_cpu_acquire(s, &cf);
            if (rc == -EAGAIN) {
                yasl_surface_request_frame(s);
            } else if (rc < 0) {
                break;
            } else {
                int old_w = backing_w, old_h = backing_h;
                if (!canvas_prepare(&backing, &backing_w, &backing_h,
                                    cf.pixel_width, cf.pixel_height, pending_clear)) {
                    yasl_cpu_discard(s);
                    break;
                }
                pending_clear = false;
                if (backing_w != old_w || backing_h != old_h) contact = false;
                int stride = cf.stride_bytes / (int)sizeof(uint32_t);
                for (int row = 0; row < cf.pixel_height; row++)
                    memcpy(cf.pixels + (size_t)row * (size_t)stride,
                           backing + (size_t)row * (size_t)backing_w,
                           (size_t)cf.pixel_width * sizeof(uint32_t));
                if (yasl_cpu_commit(s, NULL, 0, 0) < 0) break;
                dirty = false;
                frames++;
            }
        }
        if (e.type == YASL_EVENT_PEN || e.type == YASL_EVENT_POINTER) contact = down;
    }
    free(backing);
    yasl_shutdown();
    return result;
}
