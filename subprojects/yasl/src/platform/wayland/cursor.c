#include "internal.h"

static bool cursor_theme_for(struct wayland_display *c, int scale)
{
    if (c->cursor_theme && c->cursor_theme_scale == scale)
        return true;
    struct wl_cursor_theme *theme = wl_cursor_theme_load(
        c->cursor_theme_name, c->cursor_size * scale, c->shm);
    if (!theme)
        return c->cursor_theme != NULL;
    if (c->cursor_theme)
        wl_cursor_theme_destroy(c->cursor_theme);
    c->cursor_theme = theme;
    c->cursor_theme_scale = scale;
    return true;
}

static bool seat_cursor_surface(struct seat *s)
{
    struct wayland_display *c = s->conn;
    if (s->cursor_surface)
        return true;
    s->cursor_surface = wl_compositor_create_surface(c->compositor);
    if (!s->cursor_surface)
        return false;
    if (c->viewporter)
        s->cursor_viewport = wp_viewporter_get_viewport(c->viewporter, s->cursor_surface);
    return true;
}

static void set_cursor_theme_fallback(struct seat *s, struct wayland_surface *w,
                                      enum yasl_private_cursor shape)
{
    struct wayland_display *c = s->conn;
    int scale = yasl_scale_ceil_int(w->scale_120);
    if (!seat_cursor_surface(s)) return;
    uint32_t version = wl_surface_get_version(s->cursor_surface);
    if (!s->cursor_viewport && version < WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION)
        scale = 1;
    if (!cursor_theme_for(c, scale)) return;
    static const char *const names[][2] = {
        {"default", "left_ptr"},
        {"text", "xterm"},
        {"pointer", "hand2"},
        {"crosshair", "crosshair"},
        {"move", "move"},
        {"nwse-resize", "nw-resize"},
        {"nesw-resize", "ne-resize"},
        {"ew-resize", "ew-resize"},
        {"ns-resize", "ns-resize"},
    };
    int idx = (unsigned)shape < YASL_PRIVATE_CURSOR_HIDDEN ? (int)shape : 0;
    struct wl_cursor *cursor = wl_cursor_theme_get_cursor(c->cursor_theme, names[idx][0]);
    if (!cursor) cursor = wl_cursor_theme_get_cursor(c->cursor_theme, names[idx][1]);
    if (!cursor || !cursor->image_count) return;
    struct wl_cursor_image *img = cursor->images[0];
    struct wl_buffer *buffer = wl_cursor_image_get_buffer(img);
    if (!buffer) return;

    int theme_scale = c->cursor_theme_scale;
    if (s->cursor_viewport) {
        uint32_t scale_120 = (uint32_t)theme_scale * YASL_PRIVATE_SCALE_UNIT;
        wp_viewport_set_destination(
            s->cursor_viewport,
            (int)(((int64_t)(int)img->width * YASL_PRIVATE_SCALE_UNIT + scale_120 - 1) / scale_120),
            (int)(((int64_t)(int)img->height * YASL_PRIVATE_SCALE_UNIT + scale_120 - 1) / scale_120));
    } else {
        if (img->width % (uint32_t)theme_scale || img->height % (uint32_t)theme_scale)
            theme_scale = 1;
        if (version >= WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION)
            wl_surface_set_buffer_scale(s->cursor_surface, theme_scale);
    }
    int shown = s->cursor_viewport ? c->cursor_theme_scale : theme_scale;
    wl_pointer_set_cursor(s->pointer, s->pointer_serial, s->cursor_surface,
                          (int32_t)img->hotspot_x / shown, (int32_t)img->hotspot_y / shown);
    wl_surface_attach(s->cursor_surface, buffer, 0, 0);
    if (version >= WL_SURFACE_DAMAGE_BUFFER_SINCE_VERSION)
        wl_surface_damage_buffer(s->cursor_surface, 0, 0, (int32_t)img->width, (int32_t)img->height);
    else
        wl_surface_damage(s->cursor_surface, 0, 0, INT32_MAX, INT32_MAX);
    wl_surface_commit(s->cursor_surface);
}

static uint32_t cursor_shape_of(enum yasl_private_cursor shape)
{
    switch (shape) {
    case YASL_PRIVATE_CURSOR_TEXT:        return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT;
    case YASL_PRIVATE_CURSOR_LINK:        return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER;
    case YASL_PRIVATE_CURSOR_CROSSHAIR:   return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_CROSSHAIR;
    case YASL_PRIVATE_CURSOR_MOVE:        return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_MOVE;
    case YASL_PRIVATE_CURSOR_RESIZE_EW:   return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE;
    case YASL_PRIVATE_CURSOR_RESIZE_NS:   return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NS_RESIZE;
    case YASL_PRIVATE_CURSOR_RESIZE_NWSE: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NWSE_RESIZE;
    case YASL_PRIVATE_CURSOR_RESIZE_NESW: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NESW_RESIZE;
    default:                              return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
    }
}

/* Relative mode hides the cursor while preserving w->cursor for normal mode. */
void seat_set_cursor(struct seat *s, struct wayland_surface *w)
{
    enum yasl_private_cursor shape = w->relative ? YASL_PRIVATE_CURSOR_HIDDEN : w->cursor;
    if (!s->pointer || !s->pointer_serial || s->pointer_focus != w || s->cursor_shape == (int)shape)
        return;
    if (shape == YASL_PRIVATE_CURSOR_HIDDEN)
        wl_pointer_set_cursor(s->pointer, s->pointer_serial, NULL, 0, 0);
    else if (s->cursor_shape_dev)
        wp_cursor_shape_device_v1_set_shape(s->cursor_shape_dev, s->pointer_serial,
                                            cursor_shape_of(shape));
    else
        set_cursor_theme_fallback(s, w, shape);
    s->cursor_shape = shape;
}

void wayland_surface_refresh_cursor(struct wayland_surface *w)
{
    if (!w || !w->conn || w->destroyed) return;
    for (struct seat *s = w->conn->seats; s; s = s->next) {
        if (s->pointer_focus != w || s->cursor_shape_dev) continue;
        s->cursor_shape = -1;
        seat_set_cursor(s, w);
    }
}

void tool_set_cursor(struct tablet_tool *t, enum yasl_private_cursor shape)
{
    if (!t->proximity_serial) return;
    if (shape == YASL_PRIVATE_CURSOR_HIDDEN)
        zwp_tablet_tool_v2_set_cursor(t->proxy, t->proximity_serial, NULL, 0, 0);
    else if (t->shape_dev)
        wp_cursor_shape_device_v1_set_shape(t->shape_dev, t->proximity_serial,
                                            cursor_shape_of(shape));
}

void wayland_surface_set_cursor(struct yasl_surface *s, enum yasl_private_cursor cursor)
{
    struct wayland_surface *w = (struct wayland_surface *)s;
    if (!w || !w->conn || w->destroyed || (unsigned)cursor > YASL_PRIVATE_CURSOR_HIDDEN) return;
    w->cursor = cursor;
    for (struct seat *seat = w->conn->seats; seat; seat = seat->next) {
        seat_set_cursor(seat, w);
        if (seat->tool && seat->tablet_focus == w)
            tool_set_cursor(seat->tool, cursor);
    }
}

void surface_init_cursor(struct wayland_display *c)
{
    if (c->cursor_shape_mgr) return;
    const char *env_size = getenv("XCURSOR_SIZE");
    int size = env_size ? atoi(env_size) : 0;
    free(c->cursor_theme_name);
    c->cursor_theme_name = NULL;
    const char *theme = getenv("XCURSOR_THEME");
    if (theme && theme[0])
        c->cursor_theme_name = strdup(theme);
    c->cursor_size = size > 0 && size <= 512 ? size : 24;
    cursor_theme_for(c, 1);
}
