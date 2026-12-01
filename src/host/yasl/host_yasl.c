/* Optional YASL desktop window host adapter bridging wui_tk_surface and wui_tk_scene. */

#include "wui_tk/host_yasl.h"

#ifdef WUI_TK_ENABLE_YASL
#  include <yasl/yasl.h>
#  include "wui_tk/render.h"
#  include "base/clock.h"
#  include <stdlib.h>
#  include <string.h>

static uint32_t yasl_translate_mods(unsigned mods) {
    uint32_t out = WUI_TK_MOD_NONE;
    if ((mods & YASL_MOD_CTRL) != 0u) out |= WUI_TK_MOD_CTRL;
    if ((mods & YASL_MOD_SHIFT) != 0u) out |= WUI_TK_MOD_SHIFT;
    if ((mods & YASL_MOD_ALT) != 0u) out |= WUI_TK_MOD_ALT;
    if ((mods & YASL_MOD_SUPER) != 0u) out |= WUI_TK_MOD_SUPER;
    return out;
}

static uint32_t yasl_translate_keycode(enum yasl_key key) {
    switch (key) {
        case YASL_KEY_LEFT: return WUI_TK_KEY_LEFT;
        case YASL_KEY_RIGHT: return WUI_TK_KEY_RIGHT;
        case YASL_KEY_HOME: return WUI_TK_KEY_HOME;
        case YASL_KEY_END: return WUI_TK_KEY_END;
        case YASL_KEY_BACKSPACE: return WUI_TK_KEY_BACKSPACE;
        case YASL_KEY_DELETE: return WUI_TK_KEY_DELETE;
        case YASL_KEY_ENTER: return WUI_TK_KEY_RETURN;
        case YASL_KEY_ESCAPE: return WUI_TK_KEY_ESCAPE;
        case YASL_KEY_TAB: return WUI_TK_KEY_TAB;
        case YASL_KEY_A: return WUI_TK_KEY_A;
        case YASL_KEY_C: return WUI_TK_KEY_C;
        case YASL_KEY_V: return WUI_TK_KEY_V;
        case YASL_KEY_X: return WUI_TK_KEY_X;
        case YASL_KEY_Z: return WUI_TK_KEY_Z;
        default: return (uint32_t)key;
    }
}

static uint32_t yasl_translate_button(unsigned button) {
    switch (button) {
        case YASL_BUTTON_PRIMARY: return WUI_TK_MOUSE_LEFT;
        case YASL_BUTTON_MIDDLE: return WUI_TK_MOUSE_MIDDLE;
        case YASL_BUTTON_SECONDARY: return WUI_TK_MOUSE_RIGHT;
        default: return WUI_TK_MOUSE_LEFT;
    }
}

bool wui_tk_host_yasl_translate_event(
    const struct yasl_event *event,
    uint64_t time_ms,
    wui_tk_ui_event *out_event) {
    if (!event || !out_event) {
        return false;
    }
    memset(out_event, 0, sizeof(*out_event));
    out_event->time_ms = time_ms;

    switch (event->type) {
        case YASL_EVENT_POINTER:
            out_event->kind = WUI_TK_EVENT_POINTER;
            out_event->data.pointer.pos = wui_tk_vec2i_make(
                (int32_t)event->x, (int32_t)event->y);
            out_event->data.pointer.mods = yasl_translate_mods(event->mods);
            switch (event->action) {
                case YASL_POINTER_MOVE:
                    out_event->data.pointer.kind = WUI_TK_POINTER_MOTION;
                    return true;
                case YASL_POINTER_DOWN:
                    out_event->data.pointer.kind = WUI_TK_POINTER_PRESS;
                    out_event->data.pointer.button = yasl_translate_button(event->pointer.button);
                    return true;
                case YASL_POINTER_UP:
                    out_event->data.pointer.kind = WUI_TK_POINTER_RELEASE;
                    out_event->data.pointer.button = yasl_translate_button(event->pointer.button);
                    return true;
                case YASL_POINTER_LEAVE:
                    out_event->data.pointer.kind = WUI_TK_POINTER_LEAVE;
                    return true;
                default:
                    return false;
            }

        case YASL_EVENT_SCROLL:
            out_event->kind = WUI_TK_EVENT_POINTER;
            out_event->data.pointer.kind = WUI_TK_POINTER_SCROLL;
            out_event->data.pointer.scroll_x = event->scroll.pixels_x != 0.0
                ? (float)event->scroll.pixels_x
                : (float)(event->scroll.lines_x * 24.0);
            out_event->data.pointer.scroll_y = event->scroll.pixels_y != 0.0
                ? (float)event->scroll.pixels_y
                : (float)(event->scroll.lines_y * 24.0);
            out_event->data.pointer.pos = wui_tk_vec2i_make(
                (int32_t)event->x, (int32_t)event->y);
            out_event->data.pointer.mods = yasl_translate_mods(event->mods);
            return true;

        case YASL_EVENT_KEY:
            out_event->kind = WUI_TK_EVENT_KEY;
            out_event->data.key.keycode = yasl_translate_keycode(event->key.key);
            out_event->data.key.mods = yasl_translate_mods(event->mods);
            out_event->data.key.pressed = (event->action == YASL_KEY_PRESS || event->action == YASL_KEY_REPEAT) ? 1u : 0u;
            out_event->data.key.repeat = (event->action == YASL_KEY_REPEAT) ? 1u : 0u;
            return true;

        case YASL_EVENT_TEXT:
            out_event->kind = WUI_TK_EVENT_TEXT;
            out_event->data.text = wui_tk_str_from(event->text, event->length);
            return true;

        default:
            return false;
    }
}

wui_tk_status wui_tk_host_yasl_run_window(const wui_tk_yasl_window_spec *spec) {
    if (!spec || !spec->root) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (yasl_init(NULL) < 0) {
        return WUI_TK_ERR_IO;
    }

    char title_buf[256];
    const char *title_cstr = "wui_tk";
    if (!wui_tk_str_is_empty(spec->title)) {
        size_t copy = spec->title.len < sizeof(title_buf) - 1u ? spec->title.len : sizeof(title_buf) - 1u;
        memcpy(title_buf, spec->title.data, copy);
        title_buf[copy] = '\0';
        title_cstr = title_buf;
    }

    int w = spec->size.x > 0 ? spec->size.x : 800;
    int h = spec->size.y > 0 ? spec->size.y : 600;
    struct yasl_surface_options opts;
    memset(&opts, 0, sizeof(opts));
    opts.title = title_cstr;
    opts.width = w;
    opts.height = h;
    opts.type = YASL_SURFACE_CPU;

    yasl_surface *ys = yasl_surface_create(&opts);
    if (!ys) {
        yasl_shutdown();
        return WUI_TK_ERR_IO;
    }

    struct wui_tk_surface *ui_surf = wui_tk_surface_create(NULL);
    wui_tk_scene scene = {0};
    if (!ui_surf) {
        yasl_surface_destroy(ys);
        yasl_shutdown();
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    wui_tk_surface_set_root(ui_surf, spec->root);
    wui_tk_surface_set_theme(ui_surf, spec->palette, spec->metrics);
    wui_tk_surface_set_sheet(ui_surf, spec->sheet);
    wui_tk_surface_resize(ui_surf, wui_tk_vec2i_make(w, h));

    bool running = true;
    while (running) {
        yasl_event ev;
        memset(&ev, 0, sizeof(ev));
        int wait_rc = yasl_wait_event(&ev, 16);
        while (wait_rc > 0) {
            if (ev.type == YASL_EVENT_CLOSE || ev.type == YASL_EVENT_QUIT) {
                running = false;
                break;
            }
            if (ev.type == YASL_EVENT_WINDOW) {
                struct yasl_surface_info info = yasl_surface_get_info(ys);
                wui_tk_surface_resize(ui_surf, wui_tk_vec2i_make(info.width, info.height));
            } else {
                wui_tk_ui_event uev;
                if (wui_tk_host_yasl_translate_event(&ev, wui_tk_time_now_ms(), &uev)) {
                    (void)wui_tk_surface_dispatch(ui_surf, &uev);
                }
            }
            memset(&ev, 0, sizeof(ev));
            wait_rc = yasl_wait_event(&ev, 0);
        }
        if (!running) break;

        struct yasl_surface_info info = yasl_surface_get_info(ys);
        if (wui_tk_surface_build_scene(ui_surf, &scene) == WUI_TK_OK) {
            struct yasl_cpu_frame cf = {0};
            if (yasl_cpu_acquire(ys, &cf) == 0) {
                if (cf.pixels && cf.pixel_width > 0 && cf.pixel_height > 0) {
                    wui_tk_palette pal = spec->palette ? *spec->palette : wui_tk_palette_preset(WUI_TK_THEME_DARK);
#ifdef WUI_TK_ENABLE_CPU_RENDER
                    int stride_px = cf.stride_bytes > 0
                        ? cf.stride_bytes / (int)sizeof(uint32_t)
                        : cf.pixel_width;
                    (void)wui_tk_render_scene_cpu(
                        &scene, NULL, cf.pixels,
                        cf.pixel_width, cf.pixel_height, stride_px,
                        wui_tk_rect2i_make(0, 0, cf.pixel_width, cf.pixel_height),
                        pal.background, (float)info.scale, (uint32_t)wui_tk_time_now_ms());
#else
                    (void)pal;
                    (void)info;
#endif
                    (void)yasl_cpu_commit(ys, NULL, 0);
                } else {
                    yasl_cpu_discard(ys);
                }
            }
        }
    }

    wui_tk_scene_destroy(&scene);
    wui_tk_surface_set_root(ui_surf, NULL);
    wui_tk_surface_destroy(ui_surf);
    yasl_surface_destroy(ys);
    yasl_shutdown();
    return WUI_TK_OK;
}

#else

wui_tk_status wui_tk_host_yasl_run_window(const wui_tk_yasl_window_spec *spec) {
    (void)spec;
    return WUI_TK_ERR_UNSUPPORTED;
}

#endif
