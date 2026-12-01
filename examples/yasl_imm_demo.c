/* Immediate-mode UI showcase driven directly by YASL.
 * Demonstrates event-driven idle pacing, Vulkan swapchain presentation with
 * CPU fallback, hover tooltips, theme presets, segmented controls, collapsible
 * sections, numeric scrub boxes, single-line and multiline text editing,
 * pane splitters, drag-and-drop, and a low-latency 2D drag pad. */

#if defined(WUI_TK_ENABLE_VULKAN)
#define VK_NO_PROTOTYPES
#endif

#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(WUI_TK_ENABLE_VULKAN)
#include <vulkan/vulkan.h>
#include <yasl/vulkan.h>
#endif
#include <yasl/yasl.h>

#include "wui_tk/color.h"
#include "wui_tk/font.h"
#include "wui_tk/geom.h"
#include "wui_tk/gpu.h"
#include "wui_tk/icons.h"
#include "wui_tk/imm.h"
#include "wui_tk/palette.h"
#include "wui_tk/render.h"
#include "wui_tk/scene.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"

#define DEMO_MAX_FRAME_KEYS 32u
#define DEMO_MAX_TEXT_BYTES 256u

/* Persistent pointer, keyboard, and text input accumulated from YASL events. */
typedef struct demo_input_state {
    wui_tk_vec2f mouse_pos;
    wui_tk_vec2f prev_mouse_pos;
    wui_tk_vec2f mouse_click_origin[WUI_TK_MOUSE_COUNT];
    uint8_t mouse_down[WUI_TK_MOUSE_COUNT];
    uint8_t mouse_clicked[WUI_TK_MOUSE_COUNT];
    uint8_t mouse_double_clicked[WUI_TK_MOUSE_COUNT];
    uint8_t mouse_released[WUI_TK_MOUSE_COUNT];
    uint64_t last_click_ns[WUI_TK_MOUSE_COUNT];
    wui_tk_vec2f last_click_pos[WUI_TK_MOUSE_COUNT];
    float wheel_x;
    float wheel_y;
    uint32_t mods;
    wui_tk_imm_key_event keys_pressed[DEMO_MAX_FRAME_KEYS];
    size_t keys_pressed_count;
    uint32_t keys_down[DEMO_MAX_FRAME_KEYS];
    size_t keys_down_count;
    char text_buf[DEMO_MAX_TEXT_BYTES];
    size_t text_len;
    bool has_mouse_pos;
} demo_input_state;

/* Interactive widget state retained across frames. */
typedef struct demo_ui_state {
    int32_t theme_index;
    int32_t split_region;
    bool opacity_open;
    float opacity_pct;
    float rotation_deg;
    float left_width;
    int32_t fit_clicks;
    int32_t fill_clicks;
    int32_t reset_clicks;
    int32_t drop_count;
    bool has_icon_font;
    wui_tk_vec2f pad_norm;
    double last_render_ms;
    char single_text[128];
    size_t single_len;
    char multi_text[256];
    size_t multi_len;
    char last_action[128];
} demo_ui_state;

static const char *backend_name(enum yasl_backend backend) {
    switch (backend) {
        case YASL_BACKEND_WAYLAND: return "Wayland";
        case YASL_BACKEND_X11:     return "X11";
        case YASL_BACKEND_COCOA:   return "Cocoa";
        default:                   return "Auto";
    }
}

static bool file_readable(const char *path) {
    if (!path || path[0] == '\0') {
        return false;
    }
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        return false;
    }
    fclose(fp);
    return true;
}

static const char *resolve_system_font(bool bold) {
    static const char *const k_regular[] = {
        "/usr/share/fonts/TTF/Inter-Regular.ttf",
        "/usr/share/fonts/inter/Inter-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "/Library/Fonts/Arial.ttf"
    };
    static const char *const k_bold[] = {
        "/usr/share/fonts/TTF/Inter-Bold.ttf",
        "/usr/share/fonts/inter/Inter-Bold.ttf",
        "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Bold.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
        "/usr/share/fonts/noto/NotoSans-Bold.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf",
        "/System/Library/Fonts/Supplemental/Arial Bold.ttf",
        "/Library/Fonts/Arial Bold.ttf"
    };
    const char *const *list = bold ? k_bold : k_regular;
    size_t count = bold
        ? (sizeof(k_bold) / sizeof(k_bold[0]))
        : (sizeof(k_regular) / sizeof(k_regular[0]));
    for (size_t i = 0u; i < count; i++) {
        if (file_readable(list[i])) {
            return list[i];
        }
    }
    return NULL;
}

static int translate_yasl_button(unsigned button) {
    switch (button) {
        case YASL_BUTTON_PRIMARY:   return WUI_TK_MOUSE_LEFT;
        case YASL_BUTTON_SECONDARY: return WUI_TK_MOUSE_RIGHT;
        case YASL_BUTTON_MIDDLE:    return WUI_TK_MOUSE_MIDDLE;
        default:                    return -1;
    }
}

static uint32_t translate_yasl_mods(unsigned mods) {
    uint32_t out = WUI_TK_MOD_NONE;
    if (mods & YASL_MOD_CTRL)  out |= WUI_TK_MOD_CTRL;
    if (mods & YASL_MOD_SHIFT) out |= WUI_TK_MOD_SHIFT;
    if (mods & YASL_MOD_ALT)   out |= WUI_TK_MOD_ALT;
    if (mods & YASL_MOD_SUPER) out |= WUI_TK_MOD_SUPER;
    return out;
}

static uint32_t translate_yasl_key(enum yasl_key key) {
    switch (key) {
        case YASL_KEY_LEFT:      return WUI_TK_KEY_LEFT;
        case YASL_KEY_RIGHT:     return WUI_TK_KEY_RIGHT;
        case YASL_KEY_UP:        return WUI_TK_KEY_UP;
        case YASL_KEY_DOWN:      return WUI_TK_KEY_DOWN;
        case YASL_KEY_HOME:      return WUI_TK_KEY_HOME;
        case YASL_KEY_END:       return WUI_TK_KEY_END;
        case YASL_KEY_BACKSPACE: return WUI_TK_KEY_BACKSPACE;
        case YASL_KEY_DELETE:    return WUI_TK_KEY_DELETE;
        case YASL_KEY_ENTER:     return WUI_TK_KEY_RETURN;
        case YASL_KEY_ESCAPE:    return WUI_TK_KEY_ESCAPE;
        case YASL_KEY_TAB:       return WUI_TK_KEY_TAB;
        case YASL_KEY_SPACE:     return WUI_TK_KEY_SPACE;
        case YASL_KEY_A:         return WUI_TK_KEY_A;
        case YASL_KEY_C:         return WUI_TK_KEY_C;
        case YASL_KEY_V:         return WUI_TK_KEY_V;
        case YASL_KEY_X:         return WUI_TK_KEY_X;
        case YASL_KEY_Z:         return WUI_TK_KEY_Z;
        default:                 return WUI_TK_KEY_NONE;
    }
}

static enum yasl_cursor translate_cursor(wui_tk_cursor cursor) {
    switch (cursor) {
        case WUI_TK_CURSOR_TEXT_INPUT:  return YASL_CURSOR_TEXT;
        case WUI_TK_CURSOR_RESIZE_ALL:  return YASL_CURSOR_MOVE;
        case WUI_TK_CURSOR_RESIZE_NS:   return YASL_CURSOR_RESIZE_NS;
        case WUI_TK_CURSOR_RESIZE_EW:   return YASL_CURSOR_RESIZE_EW;
        case WUI_TK_CURSOR_RESIZE_NESW: return YASL_CURSOR_RESIZE_NESW;
        case WUI_TK_CURSOR_RESIZE_NWSE: return YASL_CURSOR_RESIZE_NWSE;
        case WUI_TK_CURSOR_HAND:        return YASL_CURSOR_LINK;
        case WUI_TK_CURSOR_CROSSHAIR:   return YASL_CURSOR_CROSSHAIR;
        case WUI_TK_CURSOR_GRAB:        return YASL_CURSOR_MOVE;
        case WUI_TK_CURSOR_NONE:        return YASL_CURSOR_HIDDEN;
        default:                        return YASL_CURSOR_ARROW;
    }
}

static void keys_down_add(demo_input_state *st, uint32_t kc) {
    if (kc == WUI_TK_KEY_NONE) {
        return;
    }
    for (size_t i = 0u; i < st->keys_down_count; i++) {
        if (st->keys_down[i] == kc) {
            return;
        }
    }
    if (st->keys_down_count < DEMO_MAX_FRAME_KEYS) {
        st->keys_down[st->keys_down_count++] = kc;
    }
}

static void keys_down_remove(demo_input_state *st, uint32_t kc) {
    for (size_t i = 0u; i < st->keys_down_count; i++) {
        if (st->keys_down[i] == kc) {
            if (i + 1u < st->keys_down_count) {
                memmove(&st->keys_down[i], &st->keys_down[i + 1u],
                        (st->keys_down_count - i - 1u) * sizeof(st->keys_down[0]));
            }
            st->keys_down_count--;
            return;
        }
    }
}

static void demo_input_push_event(demo_input_state *st, const yasl_event *ev, int double_click_ms) {
    switch (ev->type) {
        case YASL_EVENT_POINTER: {
            st->mods = translate_yasl_mods(ev->mods);
            if (ev->action == YASL_POINTER_LEAVE) {
                bool any_down = st->mouse_down[0] || st->mouse_down[1] || st->mouse_down[2];
                if (!any_down) {
                    st->mouse_pos = wui_tk_vec2f_make(-10000.0f, -10000.0f);
                    st->prev_mouse_pos = st->mouse_pos;
                    st->has_mouse_pos = false;
                }
                break;
            }

            wui_tk_vec2f pos = wui_tk_vec2f_make((float)ev->x, (float)ev->y);
            if (!st->has_mouse_pos) {
                st->prev_mouse_pos = pos;
                st->has_mouse_pos = true;
            }
            st->mouse_pos = pos;

            if (ev->action == YASL_POINTER_DOWN) {
                int b = translate_yasl_button(ev->pointer.button);
                if (b >= 0 && b < WUI_TK_MOUSE_COUNT) {
                    st->mouse_down[b] = 1u;
                    st->mouse_clicked[b] = 1u;
                    st->mouse_click_origin[b] = pos;
                    uint64_t dt_ns = (ev->time_ns > st->last_click_ns[b])
                        ? (ev->time_ns - st->last_click_ns[b])
                        : UINT64_MAX;
                    float dx = pos.x - st->last_click_pos[b].x;
                    float dy = pos.y - st->last_click_pos[b].y;
                    if (st->last_click_ns[b] > 0u &&
                        dt_ns <= (uint64_t)double_click_ms * UINT64_C(1000000) &&
                        (dx * dx + dy * dy) <= 16.0f) {
                        st->mouse_double_clicked[b] = 1u;
                        st->last_click_ns[b] = 0u;
                    } else {
                        st->last_click_ns[b] = ev->time_ns;
                        st->last_click_pos[b] = pos;
                    }
                }
            } else if (ev->action == YASL_POINTER_UP) {
                int b = translate_yasl_button(ev->pointer.button);
                if (b >= 0 && b < WUI_TK_MOUSE_COUNT) {
                    st->mouse_down[b] = 0u;
                    st->mouse_released[b] = 1u;
                }
            }
            break;
        }

        case YASL_EVENT_SCROLL:
            st->mods = translate_yasl_mods(ev->mods);
            st->wheel_x += (float)ev->scroll.lines_x;
            st->wheel_y += (float)ev->scroll.lines_y;
            break;

        case YASL_EVENT_KEY: {
            st->mods = translate_yasl_mods(ev->mods);
            uint32_t kc = translate_yasl_key(ev->key.key);
            if (ev->action == YASL_KEY_PRESS || ev->action == YASL_KEY_REPEAT) {
                keys_down_add(st, kc);
                if (kc != WUI_TK_KEY_NONE && st->keys_pressed_count < DEMO_MAX_FRAME_KEYS) {
                    wui_tk_imm_key_event *ke = &st->keys_pressed[st->keys_pressed_count++];
                    ke->keycode = kc;
                    ke->repeat = (ev->action == YASL_KEY_REPEAT) ? 1u : 0u;
                    ke->reserved[0] = ke->reserved[1] = ke->reserved[2] = 0u;
                }
            } else if (ev->action == YASL_KEY_RELEASE) {
                keys_down_remove(st, kc);
            }
            break;
        }

        case YASL_EVENT_TEXT:
            if (ev->text && ev->length > 0u) {
                size_t avail = sizeof(st->text_buf) - st->text_len;
                size_t copy = ev->length < avail ? ev->length : avail;
                if (copy > 0u) {
                    memcpy(st->text_buf + st->text_len, ev->text, copy);
                    st->text_len += copy;
                }
            }
            break;

        case YASL_EVENT_INPUT_RESET:
            memset(st->mouse_down, 0, sizeof(st->mouse_down));
            st->keys_down_count = 0u;
            st->mods = 0u;
            break;

        default:
            break;
    }
}

static void demo_input_snapshot(const demo_input_state *st, uint32_t now_ms, wui_tk_imm_input *out) {
    memset(out, 0, sizeof(*out));
    out->mouse_pos = st->mouse_pos;
    out->mouse_delta = wui_tk_vec2f_sub(st->mouse_pos, st->prev_mouse_pos);
    for (int i = 0; i < WUI_TK_MOUSE_COUNT; i++) {
        out->mouse_down[i] = st->mouse_down[i];
        out->mouse_clicked[i] = st->mouse_clicked[i];
        out->mouse_double_clicked[i] = st->mouse_double_clicked[i];
        out->mouse_released[i] = st->mouse_released[i];
        out->mouse_click_origin[i] = st->mouse_click_origin[i];
    }
    out->wheel_x = st->wheel_x;
    out->wheel_y = st->wheel_y;
    out->mods = st->mods;
    out->keys_pressed = st->keys_pressed_count > 0u ? st->keys_pressed : NULL;
    out->keys_pressed_count = st->keys_pressed_count;
    out->keys_down = st->keys_down_count > 0u ? st->keys_down : NULL;
    out->keys_down_count = st->keys_down_count;
    out->text_input = st->text_len > 0u
        ? wui_tk_str_from(st->text_buf, st->text_len)
        : wui_tk_str_from(NULL, 0u);
    out->now_ms = now_ms;
}

static void demo_input_end_frame(demo_input_state *st) {
    st->prev_mouse_pos = st->mouse_pos;
    memset(st->mouse_clicked, 0, sizeof(st->mouse_clicked));
    memset(st->mouse_double_clicked, 0, sizeof(st->mouse_double_clicked));
    memset(st->mouse_released, 0, sizeof(st->mouse_released));
    st->wheel_x = 0.0f;
    st->wheel_y = 0.0f;
    st->keys_pressed_count = 0u;
    st->text_len = 0u;
}

static bool attach_demo_fonts(
    float body_size_px,
    const char *regular_opt,
    const char *bold_opt,
    const char *icon_opt) {
    const wui_tk_codepoint_range icon_range[1] = {
        { WUI_TK_ICON_FIRST_CP, WUI_TK_ICON_LAST_CP }
    };

    const char *reg_path = file_readable(regular_opt)
        ? regular_opt
        : (file_readable(getenv("WUI_TK_EXAMPLE_FONT"))
            ? getenv("WUI_TK_EXAMPLE_FONT")
            : resolve_system_font(false));
    const char *bold_path = file_readable(bold_opt)
        ? bold_opt
        : (file_readable(getenv("WUI_TK_EXAMPLE_BOLD_FONT"))
            ? getenv("WUI_TK_EXAMPLE_BOLD_FONT")
            : resolve_system_font(true));
    const char *icon_path = file_readable(icon_opt)
        ? icon_opt
        : (file_readable(getenv("WUI_TK_EXAMPLE_ICON_FONT"))
            ? getenv("WUI_TK_EXAMPLE_ICON_FONT")
            : NULL);

    if (reg_path) {
        wui_tk_font_attach_args args = {0};
        args.role = WUI_TK_FONT_REGULAR;
        args.base_size_px = body_size_px;
        if (icon_path) {
            args.exclude_ranges = icon_range;
            args.exclude_range_count = 1u;
        }
        (void)wui_tk_font_attach_file(reg_path, &args);
    }

    if (bold_path) {
        wui_tk_font_attach_args args = {0};
        args.role = WUI_TK_FONT_BOLD;
        args.base_size_px = body_size_px;
        if (icon_path) {
            args.exclude_ranges = icon_range;
            args.exclude_range_count = 1u;
        }
        (void)wui_tk_font_attach_file(bold_path, &args);
    }

    bool icons_loaded = false;
    if (icon_path) {
        wui_tk_font_attach_args iargs = {0};
        iargs.role = WUI_TK_FONT_REGULAR;
        iargs.base_size_px = body_size_px;
        iargs.flags = WUI_TK_FONT_ATTACH_MERGE | WUI_TK_FONT_ATTACH_CENTER_ON_LINE;
        if (wui_tk_font_attach_file(icon_path, &iargs) == WUI_TK_OK) {
            icons_loaded = true;
            iargs.role = WUI_TK_FONT_BOLD;
            (void)wui_tk_font_attach_file(icon_path, &iargs);
        }
    }
    return icons_loaded;
}

static void blit_rgba8_to_yasl_xrgb(const uint8_t *src_rgba, struct yasl_cpu_frame *dst) {
    int stride_px = dst->stride_bytes > 0
        ? dst->stride_bytes / (int)sizeof(uint32_t)
        : dst->pixel_width;
    for (int y = 0; y < dst->pixel_height; y++) {
        const uint8_t *srow = src_rgba + (size_t)y * (size_t)dst->pixel_width * 4u;
        uint32_t *drow = dst->pixels + (size_t)y * (size_t)stride_px;
        for (int x = 0; x < dst->pixel_width; x++) {
            uint32_t r = srow[x * 4 + 0];
            uint32_t g = srow[x * 4 + 1];
            uint32_t b = srow[x * 4 + 2];
            uint32_t a = srow[x * 4 + 3];
            if (a < 255u) {
                r = (r * a + 127u) / 255u;
                g = (g * a + 127u) / 255u;
                b = (b * a + 127u) / 255u;
            }
            drow[x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    }
}

static void build_demo_ui(
    wui_tk_imm_ctx *imm,
    wui_tk_palette *pal,
    const wui_tk_metrics *metrics,
    const struct yasl_surface_info *info,
    const char *render_mode,
    float dpr,
    uint64_t frame_num,
    demo_ui_state *ui) {
    float win_w = (float)info->width;
    float win_h = (float)info->height;
    float gap = 8.0f;
    float min_left = 360.0f;
    float max_left = win_w - 240.0f;
    if (max_left < min_left) {
        max_left = min_left;
    }
    if (ui->left_width < min_left) ui->left_width = min_left;
    if (ui->left_width > max_left) ui->left_width = max_left;

    /* ---- Left Pane: Controls, Theme Switcher, Scrubs & Text Inputs ---- */
    wui_tk_rect2f left_bounds = wui_tk_rect2f_make(0.0f, 0.0f, ui->left_width, win_h);
    if (wui_tk_imm_begin_named_slice(imm, WUI_TK_LIT("LeftPane"), left_bounds, true)) {
        wui_tk_imm_add_solid_rect(imm, left_bounds, pal->surface, 0.0f, pal->border, 1.0f, WUI_TK_CORNER_NONE);

        wui_tk_imm_bold_text(imm, WUI_TK_LIT("wui_tk + YASL Immediate-Mode Demo"), 15.0f);

        char info_line[160];
        snprintf(info_line, sizeof(info_line),
                 "YASL (%s) | %s | %.2f ms | %.2fx (%dx%d) | Frame %" PRIu64,
                 backend_name(yasl_get_backend()), render_mode,
                 ui->last_render_ms, dpr, info->pixel_width, info->pixel_height, frame_num);
        wui_tk_imm_hint(imm, wui_tk_cstr(info_line));

        float avail_w = wui_tk_imm_content_region_avail(imm).x;
        float spacing_x = wui_tk_imm_item_spacing(imm).x;
        float half_w = (avail_w - spacing_x) * 0.5f;
        if (half_w < 80.0f) half_w = 80.0f;
        float btn_h = wui_tk_metrics_frame_height(metrics);

        const wui_tk_str theme_labels[4] = {
            WUI_TK_LIT("Dark"),
            WUI_TK_LIT("Midnight"),
            WUI_TK_LIT("Contrast"),
            WUI_TK_LIT("Light")
        };
        if (wui_tk_imm_segmented_control(imm, WUI_TK_LIT("##Theme"), theme_labels, 4u, &ui->theme_index, avail_w, NULL)) {
            *pal = wui_tk_palette_preset((wui_tk_theme_preset)ui->theme_index);
            wui_tk_imm_set_palette(imm, pal);
            snprintf(ui->last_action, sizeof(ui->last_action), "Theme -> %.*s",
                     (int)theme_labels[ui->theme_index].len, theme_labels[ui->theme_index].data);
        }

        wui_tk_imm_separator(imm);
        wui_tk_imm_group_label(imm, WUI_TK_LIT("Buttons & Tooltips"));

        wui_tk_str fit_label = ui->has_icon_font
            ? WUI_TK_LIT(WUI_TK_ICON_SHRINK "  Fit to frame")
            : WUI_TK_LIT("Fit to frame");
        wui_tk_str fill_label = ui->has_icon_font
            ? WUI_TK_LIT(WUI_TK_ICON_EXPAND "  Fill frame")
            : WUI_TK_LIT("Fill frame");

        if (wui_tk_imm_button(imm, fit_label, wui_tk_vec2f_make(half_w, btn_h))) {
            ui->fit_clicks++;
            snprintf(ui->last_action, sizeof(ui->last_action), "Clicked Fit to frame (%d)", ui->fit_clicks);
        }
        wui_tk_imm_item_tooltip(imm, WUI_TK_LIT("Scale content to fit inside the viewport."));

        wui_tk_imm_same_line(imm, 0.0f, -1.0f);
        if (wui_tk_imm_button(imm, fill_label, wui_tk_vec2f_make(half_w, btn_h))) {
            ui->fill_clicks++;
            snprintf(ui->last_action, sizeof(ui->last_action), "Clicked Fill frame (%d)", ui->fill_clicks);
        }
        wui_tk_imm_item_tooltip(imm, WUI_TK_LIT("Scale content to fill the entire viewport."));

        wui_tk_imm_dummy(imm, wui_tk_vec2f_make(0.0f, 4.0f));
        wui_tk_imm_group_label(imm, WUI_TK_LIT("Segmented Control"));

        wui_tk_imm_align_text_to_frame(imm, btn_h);
        wui_tk_imm_text_unformatted(imm, WUI_TK_LIT("Split screen"));
        wui_tk_imm_same_line(imm, 0.0f, 10.0f);

        const wui_tk_str seg_icon_labels[3] = {
            WUI_TK_LIT(WUI_TK_ICON_SQUARE),
            WUI_TK_LIT(WUI_TK_ICON_PANEL_TOP),
            WUI_TK_LIT(WUI_TK_ICON_PANEL_BOTTOM)
        };
        const wui_tk_str seg_text_labels[3] = {
            WUI_TK_LIT("Full"),
            WUI_TK_LIT("Top"),
            WUI_TK_LIT("Bottom")
        };
        const wui_tk_str seg_tips[3] = {
            WUI_TK_LIT("Full screen"),
            WUI_TK_LIT("Top half"),
            WUI_TK_LIT("Bottom half")
        };
        float seg_w = wui_tk_imm_content_region_avail(imm).x;
        if (wui_tk_imm_segmented_control(
                imm, WUI_TK_LIT("##SplitRegion"),
                ui->has_icon_font ? seg_icon_labels : seg_text_labels,
                3u, &ui->split_region, seg_w, seg_tips)) {
            snprintf(ui->last_action, sizeof(ui->last_action), "Split screen -> %.*s",
                     (int)seg_tips[ui->split_region].len, seg_tips[ui->split_region].data);
        }

        wui_tk_imm_dummy(imm, wui_tk_vec2f_make(0.0f, 6.0f));
        wui_tk_imm_group_label(imm, WUI_TK_LIT("Collapsible Section & Scrub Controls"));

        bool reset_opacity = false;
        bool *reset_ptr = ui->has_icon_font ? &reset_opacity : NULL;
        if (wui_tk_imm_collapsible_section(
                imm, WUI_TK_LIT("##OpacitySection"), WUI_TK_LIT("Opacity"),
                &ui->opacity_open, reset_ptr, WUI_TK_LIT("Reset opacity and rotation"))) {
            wui_tk_imm_scrub_float_desc opacity_desc = {0};
            opacity_desc.speed = 0.5f;
            opacity_desc.min_value = 0.0f;
            opacity_desc.max_value = 100.0f;
            opacity_desc.format = WUI_TK_LIT("%.0f%%");
            opacity_desc.flags = WUI_TK_SCRUB_ALWAYS_CLAMP;
            if (wui_tk_imm_scrub_float(imm, WUI_TK_LIT("##Opacity"), WUI_TK_LIT("Opacity"), &ui->opacity_pct, &opacity_desc)) {
                snprintf(ui->last_action, sizeof(ui->last_action), "Opacity -> %.0f%%", ui->opacity_pct);
            }

            wui_tk_imm_scrub_float_desc rot_desc = {0};
            rot_desc.speed = 0.5f;
            rot_desc.min_value = -180.0f;
            rot_desc.max_value = 180.0f;
            rot_desc.format = WUI_TK_LIT("%.1f deg");
            rot_desc.flags = WUI_TK_SCRUB_ALWAYS_CLAMP;
            if (wui_tk_imm_scrub_float(imm, WUI_TK_LIT("##Rotation"), WUI_TK_LIT("Rotation"), &ui->rotation_deg, &rot_desc)) {
                snprintf(ui->last_action, sizeof(ui->last_action), "Rotation -> %.1f deg", ui->rotation_deg);
            }
        }
        if (reset_opacity) {
            ui->opacity_pct = 100.0f;
            ui->rotation_deg = 0.0f;
            ui->reset_clicks++;
            snprintf(ui->last_action, sizeof(ui->last_action), "Reset transform (%d)", ui->reset_clicks);
        }

        wui_tk_imm_dummy(imm, wui_tk_vec2f_make(0.0f, 6.0f));
        wui_tk_imm_group_label(imm, WUI_TK_LIT("Text Inputs (double-click selects word)"));

        wui_tk_imm_text_buf single_buf = {0};
        single_buf.data = ui->single_text;
        single_buf.len = ui->single_len;
        single_buf.cap = sizeof(ui->single_text) - 1u;
        wui_tk_imm_input_desc single_desc = {0};
        single_desc.hint = WUI_TK_LIT("Type here (single-line)...");
        single_desc.size = wui_tk_vec2f_make(avail_w, btn_h);
        if (wui_tk_imm_input_text(imm, WUI_TK_LIT("##SingleInput"), &single_desc, &single_buf)) {
            snprintf(ui->last_action, sizeof(ui->last_action), "Edited single-line (%zu bytes)", single_buf.len);
        }
        ui->single_len = single_buf.len;
        ui->single_text[ui->single_len] = '\0';

        wui_tk_imm_text_buf multi_buf = {0};
        multi_buf.data = ui->multi_text;
        multi_buf.len = ui->multi_len;
        multi_buf.cap = sizeof(ui->multi_text) - 1u;
        if (wui_tk_imm_input_text_multiline(
                imm, WUI_TK_LIT("##MultiInput"), wui_tk_vec2f_make(avail_w, 64.0f),
                WUI_TK_INPUT_MULTILINE, &multi_buf)) {
            snprintf(ui->last_action, sizeof(ui->last_action), "Edited multiline (%zu bytes)", multi_buf.len);
        }
        ui->multi_len = multi_buf.len;
        ui->multi_text[ui->multi_len] = '\0';

        wui_tk_imm_dummy(imm, wui_tk_vec2f_make(0.0f, 6.0f));
        wui_tk_imm_separator(imm);
        char action_line[160];
        snprintf(action_line, sizeof(action_line), "Last action: %s", ui->last_action);
        wui_tk_imm_text_colored(imm, pal->accent, wui_tk_cstr(action_line));

        wui_tk_imm_end_slice(imm);
    }

    /* ---- Right Pane: Click-and-Drag & Drag-and-Drop Sandbox ---- */
    float right_x = ui->left_width + gap;
    float right_w = win_w - right_x;
    if (right_w < 60.0f) right_w = 60.0f;
    wui_tk_rect2f right_bounds = wui_tk_rect2f_make(right_x, 0.0f, right_w, win_h);
    if (wui_tk_imm_begin_named_slice(imm, WUI_TK_LIT("RightPane"), right_bounds, true)) {
        wui_tk_imm_add_solid_rect(imm, right_bounds, pal->surface, 0.0f, pal->border, 1.0f, WUI_TK_CORNER_NONE);

        wui_tk_imm_bold_text(imm, WUI_TK_LIT("Interactive Drag Sandbox"), 15.0f);
        wui_tk_imm_hint(imm, WUI_TK_LIT("Drag the center divider, the clip tile, or the dot below."));
        wui_tk_imm_separator(imm);

        float avail_w = wui_tk_imm_content_region_avail(imm).x;
        const wui_tk_imm_input *in = wui_tk_imm_input_state(imm);

        /* Drag-and-drop source tile. */
        wui_tk_vec2f src_pos = wui_tk_imm_cursor_pos(imm);
        wui_tk_rect2f src_rect = wui_tk_rect2f_make(src_pos.x, src_pos.y, avail_w, 40.0f);
        wui_tk_id src_id = wui_tk_imm_resolve_id(imm, WUI_TK_LIT("##DragSource"));
        wui_tk_imm_submit_item(imm, src_rect, src_id, WUI_TK_CURSOR_GRAB);
        bool src_hovered = wui_tk_imm_is_item_hovered(imm, false);
        if (src_hovered && in->mouse_clicked[WUI_TK_MOUSE_LEFT]) {
            wui_tk_imm_set_active_id(imm, src_id);
        }
        bool src_active = (wui_tk_imm_active_id(imm) == src_id);
        if (src_active && wui_tk_imm_is_mouse_dragging(imm, WUI_TK_MOUSE_LEFT, 4.0f) &&
            !wui_tk_imm_get_drag_drop_payload(imm)) {
            int32_t payload_id = 42;
            wui_tk_imm_begin_drag_drop_payload(
                imm, WUI_TK_LIT("DEMO_CLIP"), &payload_id, sizeof(payload_id),
                WUI_TK_LIT("Sample Clip #42"), src_id);
        }
        wui_tk_color src_fill = src_active ? pal->accent_soft : (src_hovered ? pal->surface_hover : pal->surface_raised);
        wui_tk_color src_border = (src_hovered || src_active) ? pal->accent : pal->border_strong;
        wui_tk_imm_add_solid_rect(imm, src_rect, src_fill, 6.0f, src_border, 1.0f, WUI_TK_CORNER_ALL);
        wui_tk_imm_add_text(imm, wui_tk_vec2f_make(src_rect.x + 12.0f, src_rect.y + 12.0f),
                            WUI_TK_LIT("Drag Source: Sample Clip #42"), pal->text_primary, 0.0f);

        wui_tk_imm_dummy(imm, wui_tk_vec2f_make(0.0f, 8.0f));

        /* Drag-and-drop target zone. */
        wui_tk_vec2f dst_pos = wui_tk_imm_cursor_pos(imm);
        wui_tk_rect2f dst_rect = wui_tk_rect2f_make(dst_pos.x, dst_pos.y, avail_w, 52.0f);
        wui_tk_id dst_id = wui_tk_imm_resolve_id(imm, WUI_TK_LIT("##DropTarget"));
        wui_tk_imm_submit_item(imm, dst_rect, dst_id, WUI_TK_CURSOR_ARROW);
        bool dst_hovered = wui_tk_rect2f_contains(dst_rect, in->mouse_pos);
        const wui_tk_drag_drop_payload *active_payload = wui_tk_imm_get_drag_drop_payload(imm);
        bool payload_over = (active_payload != NULL && dst_hovered);
        if (payload_over && in->mouse_released[WUI_TK_MOUSE_LEFT]) {
            const wui_tk_drag_drop_payload *accepted = wui_tk_imm_accept_drag_drop_payload(imm, WUI_TK_LIT("DEMO_CLIP"));
            if (accepted) {
                ui->drop_count++;
                snprintf(ui->last_action, sizeof(ui->last_action), "Dropped clip (total %d)", ui->drop_count);
            }
        }
        wui_tk_color dst_fill = payload_over ? pal->accent_soft : pal->field;
        wui_tk_color dst_border = payload_over ? pal->accent : pal->border_strong;
        wui_tk_imm_add_solid_rect(imm, dst_rect, dst_fill, 6.0f, dst_border, payload_over ? 2.0f : 1.0f, WUI_TK_CORNER_ALL);
        char drop_label[64];
        snprintf(drop_label, sizeof(drop_label), "Drop Target (drops: %d)", ui->drop_count);
        wui_tk_imm_add_text(imm, wui_tk_vec2f_make(dst_rect.x + 12.0f, dst_rect.y + 18.0f),
                            wui_tk_cstr(drop_label), pal->text_primary, 0.0f);

        wui_tk_imm_dummy(imm, wui_tk_vec2f_make(0.0f, 12.0f));
        wui_tk_imm_group_label(imm, WUI_TK_LIT("2D Drag Pad"));

        /* Interactive 2D drag box tracking continuous pointer motion while held. */
        wui_tk_vec2f pad_pos = wui_tk_imm_cursor_pos(imm);
        float pad_h = wui_tk_imm_content_region_avail(imm).y;
        if (pad_h < 120.0f) pad_h = 120.0f;
        wui_tk_rect2f pad_rect = wui_tk_rect2f_make(pad_pos.x, pad_pos.y, avail_w, pad_h);
        wui_tk_id pad_id = wui_tk_imm_resolve_id(imm, WUI_TK_LIT("##DragPad"));
        wui_tk_imm_submit_item(imm, pad_rect, pad_id, WUI_TK_CURSOR_CROSSHAIR);
        bool pad_hovered = wui_tk_imm_is_item_hovered(imm, false);
        if (pad_hovered && in->mouse_clicked[WUI_TK_MOUSE_LEFT]) {
            wui_tk_imm_set_active_id(imm, pad_id);
        }
        bool pad_active = (wui_tk_imm_active_id(imm) == pad_id);
        if (pad_active && in->mouse_down[WUI_TK_MOUSE_LEFT]) {
            float nx = (in->mouse_pos.x - pad_rect.x) / (pad_rect.width > 1.0f ? pad_rect.width : 1.0f);
            float ny = (in->mouse_pos.y - pad_rect.y) / (pad_rect.height > 1.0f ? pad_rect.height : 1.0f);
            if (nx < 0.0f) nx = 0.0f;
            if (nx > 1.0f) nx = 1.0f;
            if (ny < 0.0f) ny = 0.0f;
            if (ny > 1.0f) ny = 1.0f;
            ui->pad_norm = wui_tk_vec2f_make(nx, ny);
        }
        wui_tk_imm_add_solid_rect(imm, pad_rect, pal->monitor, 6.0f,
                                  pad_active ? pal->accent : pal->border_strong, 1.0f, WUI_TK_CORNER_ALL);
        float hx = pad_rect.x + ui->pad_norm.x * pad_rect.width;
        float hy = pad_rect.y + ui->pad_norm.y * pad_rect.height;
        wui_tk_rect2f handle = wui_tk_rect2f_make(hx - 10.0f, hy - 10.0f, 20.0f, 20.0f);
        wui_tk_imm_add_solid_rect(imm, handle, pad_active ? pal->accent_hover : pal->accent,
                                  10.0f, pal->text_primary, 1.5f, WUI_TK_CORNER_ALL);
        char coord_label[64];
        snprintf(coord_label, sizeof(coord_label), "(%.2f, %.2f)%s",
                 ui->pad_norm.x, ui->pad_norm.y, pad_active ? " DRAGGING" : "");
        wui_tk_imm_add_text(imm, wui_tk_vec2f_make(pad_rect.x + 8.0f, pad_rect.y + 8.0f),
                            wui_tk_cstr(coord_label), pal->text_secondary, 0.0f);

        wui_tk_imm_end_slice(imm);
    }

    /* ---- Full-window Splitter Slice ---- */
    wui_tk_rect2f full_bounds = wui_tk_rect2f_make(0.0f, 0.0f, win_w, win_h);
    if (wui_tk_imm_begin_named_slice(imm, WUI_TK_LIT("Splitter"), full_bounds, true)) {
        wui_tk_splitter_edge edge = {0};
        edge.axis = WUI_TK_SPLITTER_X;
        edge.position = ui->left_width + gap * 0.5f;
        edge.start = 0.0f;
        edge.end = win_h;
        edge.gap = gap;
        wui_tk_rect2f grip = wui_tk_rect2f_make(edge.position - 1.0f, win_h * 0.5f - 24.0f, 2.0f, 48.0f);
        wui_tk_imm_add_solid_rect(imm, grip, pal->border_strong, 1.0f,
                                  wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_ALL);
        wui_tk_splitter_action act = wui_tk_imm_splitter(
            imm, WUI_TK_LIT("##PaneSplit"), edge, true, &ui->left_width, min_left, max_left);
        if (act == WUI_TK_SPLITTER_MOVE) {
            snprintf(ui->last_action, sizeof(ui->last_action), "Splitter -> %.0f px", ui->left_width);
        } else if (act == WUI_TK_SPLITTER_DOUBLE_CLICK) {
            ui->left_width = 500.0f;
            snprintf(ui->last_action, sizeof(ui->last_action), "Splitter reset to 500 px");
        }
        wui_tk_imm_end_slice(imm);
    }
}

#if defined(WUI_TK_ENABLE_VULKAN)
static bool try_attach_vulkan(
    wui_tk_renderer *renderer,
    const struct yasl_surface_options *base_sopts,
    yasl_surface **out_surface,
    wui_tk_gpu_target **out_target) {
    wui_tk_gpu_native_handles dev;
    memset(&dev, 0, sizeof(dev));
    if (!wui_tk_renderer_native_gpu_device(renderer, &dev) ||
        dev.backend != WUI_TK_GPU_BACKEND_VULKAN ||
        !dev.vk_instance || !dev.vk_get_instance_proc_addr) {
        return false;
    }

    struct yasl_vulkan_requirements reqs = {0};
    int irc = yasl_vulkan_init((PFN_vkGetInstanceProcAddr)dev.vk_get_instance_proc_addr, &reqs);
    if (irc != 0 && irc != -EBUSY) {
        return false;
    }

    struct yasl_surface_options sopts = *base_sopts;
    sopts.type = YASL_SURFACE_NATIVE;
    yasl_surface *surface = yasl_surface_create(&sopts);
    if (!surface) {
        return false;
    }

    VkSurfaceKHR vk_surface = VK_NULL_HANDLE;
    VkResult vr = yasl_vulkan_create_surface(surface, (VkInstance)dev.vk_instance, NULL, &vk_surface);
    if (vr != VK_SUCCESS || vk_surface == VK_NULL_HANDLE) {
        yasl_surface_destroy(surface);
        return false;
    }

    PFN_vkGetPhysicalDeviceSurfaceFormatsKHR get_formats =
        (PFN_vkGetPhysicalDeviceSurfaceFormatsKHR)dev.vk_get_instance_proc_addr(
            dev.vk_instance, "vkGetPhysicalDeviceSurfaceFormatsKHR");
    uint32_t fmt_count = 0u;
    if (!get_formats ||
        get_formats((VkPhysicalDevice)dev.vk_physical_device, vk_surface, &fmt_count, NULL) != VK_SUCCESS ||
        fmt_count == 0u) {
        yasl_vulkan_destroy_surface(surface);
        yasl_surface_destroy(surface);
        return false;
    }

    /* Passing zero dimensions checks surface support and defers swapchain creation
     * until the first configure reports pixel dimensions. */
    wui_tk_gpu_target_desc tdesc = {0};
    tdesc.vk_surface = (void *)vk_surface;
    tdesc.width = 0u;
    tdesc.height = 0u;
    tdesc.allow_tearing = false;
    tdesc.owns_vk_surface = false;
    wui_tk_gpu_target *target = wui_tk_gpu_target_create(wui_tk_renderer_gpu(renderer), &tdesc);
    if (!target) {
        yasl_vulkan_destroy_surface(surface);
        yasl_surface_destroy(surface);
        return false;
    }

    *out_surface = surface;
    *out_target = target;
    return true;
}
#endif

static void print_usage(const char *argv0) {
    printf("Usage: %s [options]\n"
           "  --cpu               Force CPU scene rasterization\n"
           "  --font PATH         Attach a TrueType/OpenType regular UI font\n"
           "  --bold-font PATH    Attach a TrueType/OpenType bold UI font\n"
           "  --icon-font PATH    Attach a Lucide icon font (enables PUA icons)\n"
           "  --help              Show this help text\n",
           argv0);
}

int main(int argc, char **argv) {
    bool force_cpu = false;
    const char *regular_font = NULL;
    const char *bold_font = NULL;
    const char *icon_font = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--cpu") == 0) {
            force_cpu = true;
        } else if (strcmp(argv[i], "--font") == 0 && i + 1 < argc) {
            regular_font = argv[++i];
        } else if (strcmp(argv[i], "--bold-font") == 0 && i + 1 < argc) {
            bold_font = argv[++i];
        } else if (strcmp(argv[i], "--icon-font") == 0 && i + 1 < argc) {
            icon_font = argv[++i];
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            print_usage(argv[0]);
            return 0;
        }
    }

    struct yasl_options yopts = {0};
    yopts.backend = YASL_BACKEND_AUTO;
    yopts.app_id = "org.wui_tk.example.yasl_imm_demo";
    int rc = yasl_init(&yopts);
    if (rc != 0) {
        fprintf(stderr, "yasl_init failed: %d (%s)\n", rc, strerror(-rc));
        return 1;
    }

    struct yasl_surface_options sopts = {0};
    sopts.title = "wui_tk + YASL Immediate-Mode Demo";
    sopts.width = 860;
    sopts.height = 640;
    sopts.type = YASL_SURFACE_CPU;

    wui_tk_renderer *renderer = NULL;
    yasl_surface *surface = NULL;
    wui_tk_gpu_target *gpu_target = NULL;
    const char *render_mode = "CPU";

#if defined(WUI_TK_ENABLE_VULKAN)
    if (!force_cpu) {
        wui_tk_renderer_desc gdesc = {0};
        gdesc.disable_gpu = false;
        renderer = wui_tk_renderer_create(&gdesc);
        if (renderer && try_attach_vulkan(renderer, &sopts, &surface, &gpu_target)) {
            render_mode = "Vulkan";
        } else {
            wui_tk_renderer_destroy(renderer);
            renderer = NULL;
        }
    }
#else
    (void)force_cpu;
#endif

    if (!surface) {
        wui_tk_renderer_desc cdesc = {0};
        cdesc.disable_gpu = true;
        renderer = wui_tk_renderer_create(&cdesc);
        surface = yasl_surface_create(&sopts);
        if (!renderer || !surface) {
            fprintf(stderr, "renderer or surface initialization failed\n");
            if (renderer) wui_tk_renderer_destroy(renderer);
            if (surface) yasl_surface_destroy(surface);
            yasl_shutdown();
            return 1;
        }
        render_mode = "CPU";
    }

    wui_tk_palette palette = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    wui_tk_metrics metrics = wui_tk_metrics_default(1.0f);
    wui_tk_imm_ctx imm = {0};
    wui_tk_status st = wui_tk_imm_init(&imm, &palette, &metrics);
    if (st != WUI_TK_OK) {
        fprintf(stderr, "wui_tk_imm_init failed: %s\n", wui_tk_status_string(st));
#if defined(WUI_TK_ENABLE_VULKAN)
        if (gpu_target) {
            wui_tk_gpu_target_destroy(gpu_target);
            yasl_vulkan_destroy_surface(surface);
        }
#endif
        wui_tk_renderer_destroy(renderer);
        yasl_surface_destroy(surface);
        yasl_shutdown();
        return 1;
    }

    demo_ui_state ui;
    memset(&ui, 0, sizeof(ui));
    ui.theme_index = (int32_t)WUI_TK_THEME_DARK;
    ui.split_region = 0;
    ui.opacity_open = true;
    ui.opacity_pct = 100.0f;
    ui.rotation_deg = 0.0f;
    ui.left_width = 500.0f;
    ui.pad_norm = wui_tk_vec2f_make(0.5f, 0.5f);
    ui.has_icon_font = attach_demo_fonts(metrics.body_size, regular_font, bold_font, icon_font);
    snprintf(ui.single_text, sizeof(ui.single_text), "Editable text");
    ui.single_len = strlen(ui.single_text);
    snprintf(ui.multi_text, sizeof(ui.multi_text), "First caption line\nSecond caption line");
    ui.multi_len = strlen(ui.multi_text);
    snprintf(ui.last_action, sizeof(ui.last_action), "(none yet)");

    wui_tk_scene scene = {0};
    demo_input_state input_state;
    memset(&input_state, 0, sizeof(input_state));
    input_state.mouse_pos = wui_tk_vec2f_make(-10000.0f, -10000.0f);
    input_state.prev_mouse_pos = input_state.mouse_pos;

    uint8_t *rgba_buf = NULL;
    size_t rgba_cap = 0u;
    uint32_t target_w = 0u;
    uint32_t target_h = 0u;
    enum yasl_cursor applied_cursor = YASL_CURSOR_ARROW;
    uint64_t frame_num = 0u;
    int next_wait_ms = 16;
    int double_click_ms = yasl_get_double_click_ms();
    bool running = true;

    while (running) {
        yasl_event ev;
        memset(&ev, 0, sizeof(ev));

        int wait_rc = yasl_wait_event(&ev, next_wait_ms);
        while (wait_rc > 0) {
            if (ev.type == YASL_EVENT_CLOSE || ev.type == YASL_EVENT_QUIT) {
                running = false;
                break;
            }
            if (ev.type != YASL_EVENT_WINDOW && ev.type != YASL_EVENT_REFRESH) {
                demo_input_push_event(&input_state, &ev, double_click_ms);
            }
            memset(&ev, 0, sizeof(ev));
            wait_rc = yasl_wait_event(&ev, 0);
        }
        if (wait_rc < 0 || !running) {
            break;
        }

        struct yasl_surface_info info = yasl_surface_get_info(surface);
        if (info.width <= 0 || info.height <= 0 ||
            info.pixel_width <= 0 || info.pixel_height <= 0 ||
            (info.state & YASL_STATE_SUSPENDED)) {
            demo_input_end_frame(&input_state);
            next_wait_ms = -1;
            continue;
        }

        frame_num++;
        float dpr = (float)info.pixel_width / (float)info.width;
        wui_tk_imm_set_display_size(&imm, wui_tk_vec2f_make((float)info.width, (float)info.height), dpr);

        uint32_t now_ms = wui_tk_time_now_ms();
        wui_tk_imm_input frame_input;
        demo_input_snapshot(&input_state, now_ms, &frame_input);

        wui_tk_rect2f viewport = wui_tk_rect2f_make(0.0f, 0.0f, (float)info.width, (float)info.height);
        if (wui_tk_imm_begin_frame(&imm, &scene, viewport, &frame_input) == WUI_TK_OK) {
            build_demo_ui(&imm, &palette, &metrics, &info, render_mode, dpr, frame_num, &ui);
            (void)wui_tk_imm_end_frame(&imm);
        }

        enum yasl_cursor want_cursor = translate_cursor(wui_tk_imm_cursor(&imm));
        if (want_cursor != applied_cursor) {
            (void)yasl_surface_set_cursor(surface, want_cursor);
            applied_cursor = want_cursor;
        }

        bool needs_anim = wui_tk_imm_needs_animation_frame(&imm);
        bool immediate_redraw = wui_tk_imm_take_redraw_request();
        int32_t redraw_wait_ms = -1;
        bool has_redraw_wait = wui_tk_imm_take_redraw_wait_ms(&redraw_wait_ms);
        bool has_hover_delay = wui_tk_imm_has_pending_hover_delay(&imm);

        (void)wui_tk_renderer_sync_font_atlas(renderer);

        uint64_t r0 = wui_tk_time_now_ns();
        if (gpu_target) {
            uint32_t pw = (uint32_t)info.pixel_width;
            uint32_t ph = (uint32_t)info.pixel_height;
            if (pw != target_w || ph != target_h) {
                (void)wui_tk_gpu_target_resize(gpu_target, pw, ph);
                target_w = pw;
                target_h = ph;
            }
            if (needs_anim || immediate_redraw) {
                (void)yasl_surface_request_frame(surface);
            }
            (void)wui_tk_renderer_present_target(
                renderer, gpu_target, &scene, dpr, palette.background, now_ms);
        } else {
            struct yasl_cpu_frame cf = {0};
            if (yasl_cpu_acquire(surface, &cf) == 0) {
                if (cf.pixels && cf.pixel_width > 0 && cf.pixel_height > 0) {
                    size_t need = (size_t)cf.pixel_width * (size_t)cf.pixel_height * 4u;
                    if (need > rgba_cap) {
                        uint8_t *grown = (uint8_t *)realloc(rgba_buf, need);
                        if (grown) {
                            rgba_buf = grown;
                            rgba_cap = need;
                        }
                    }
                    if (rgba_buf && rgba_cap >= need &&
                        wui_tk_renderer_render_offscreen(
                            renderer, &scene,
                            (uint32_t)cf.pixel_width, (uint32_t)cf.pixel_height,
                            dpr, palette.background, now_ms, rgba_buf, need) == WUI_TK_OK) {
                        blit_rgba8_to_yasl_xrgb(rgba_buf, &cf);
                        (void)yasl_cpu_commit(surface, NULL, 0);
                    } else {
                        yasl_cpu_discard(surface);
                    }
                } else {
                    yasl_cpu_discard(surface);
                }
            }
        }
        uint64_t r1 = wui_tk_time_now_ns();
        ui.last_render_ms = (double)(r1 - r0) / 1e6;

        if (needs_anim || immediate_redraw) {
            next_wait_ms = 16;
        } else if (has_redraw_wait && redraw_wait_ms >= 0) {
            next_wait_ms = (int)redraw_wait_ms;
            if (has_hover_delay && next_wait_ms > 50) {
                next_wait_ms = 50;
            }
        } else if (has_hover_delay) {
            next_wait_ms = 50;
        } else {
            next_wait_ms = -1;
        }

        demo_input_end_frame(&input_state);
    }

    free(rgba_buf);
    wui_tk_scene_destroy(&scene);
#if defined(WUI_TK_ENABLE_VULKAN)
    if (gpu_target) {
        wui_tk_gpu_target_destroy(gpu_target);
        yasl_vulkan_destroy_surface(surface);
    }
#endif
    wui_tk_renderer_destroy(renderer);
    wui_tk_imm_destroy(&imm);
    wui_tk_font_done();
    yasl_surface_destroy(surface);
    yasl_shutdown();
    return 0;
}
