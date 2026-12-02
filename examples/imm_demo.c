#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wui_tk/app.h"
#include "wui_tk/font.h"
#include "wui_tk/icons.h"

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
    char single_text[128];
    size_t single_len;
    char multi_text[256];
    size_t multi_len;
    char last_action[128];
} demo_ui_state;

static bool attach_demo_fonts(
    float body_size_px,
    const char *regular_opt,
    const char *bold_opt,
    const char *icon_opt) {
    const wui_tk_codepoint_range icon_range[1] = {
        { WUI_TK_ICON_FIRST_CP, WUI_TK_ICON_LAST_CP }
    };

    const char *reg_path = regular_opt ? regular_opt : getenv("WUI_TK_EXAMPLE_FONT");
    const char *bold_path = bold_opt ? bold_opt : getenv("WUI_TK_EXAMPLE_BOLD_FONT");
    const char *icon_path = icon_opt ? icon_opt : getenv("WUI_TK_EXAMPLE_ICON_FONT");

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

static void build_demo_ui(wui_tk_app *app, wui_tk_imm_ctx *imm, void *userdata) {
    demo_ui_state *ui = userdata;
    wui_tk_app_info info;
    wui_tk_app_get_info(app, &info);
    wui_tk_palette palette = wui_tk_imm_palette(imm);
    wui_tk_palette *pal = &palette;
    wui_tk_metrics metrics = wui_tk_metrics_default(1.0f);
    const char *render_mode = info.renderer == WUI_TK_APP_RENDERER_VULKAN ? "Vulkan"
        : info.renderer == WUI_TK_APP_RENDERER_METAL ? "Metal" : "CPU";
    float win_w = (float)info.size.x;
    float win_h = (float)info.size.y;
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

        wui_tk_imm_bold_text(imm, WUI_TK_LIT("wui_tk Immediate-Mode Demo"), 15.0f);

        char info_line[160];
        snprintf(info_line, sizeof(info_line),
                 "%.*s | %s | %.2f ms | %.2fx (%dx%d) | Frame %" PRIu64,
                 (int)info.platform.len, info.platform.data, render_mode,
                 info.render_ms, info.dpr, info.pixel_size.x, info.pixel_size.y, info.frame_index);
        wui_tk_imm_hint(imm, wui_tk_cstr(info_line));

        float avail_w = wui_tk_imm_content_region_avail(imm).x;
        float spacing_x = wui_tk_imm_item_spacing(imm).x;
        float half_w = (avail_w - spacing_x) * 0.5f;
        if (half_w < 80.0f) half_w = 80.0f;
        float btn_h = wui_tk_metrics_frame_height(&metrics);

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

static void print_usage(const char *argv0) {
    printf("Usage: %s [options]\n"
           "  --cpu               Force CPU scene rasterization\n"
           "  --font PATH         Attach a TrueType/OpenType regular UI font\n"
           "  --bold-font PATH    Attach a TrueType/OpenType bold UI font\n"
           "  --icon-font PATH    Attach a Lucide icon font (enables PUA icons)\n"
           "  --help              Show this help text\n"
           "\nSet WUI_TK_FRAME_LOG=PATH to write a Cocoa/Metal frame trace.\n"
           "Set WUI_TK_METAL_PRESENT=immediate for lower latency with VSync off.\n",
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

    wui_tk_metrics metrics = wui_tk_metrics_default(1.0f);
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

    wui_tk_status status = wui_tk_app_run(&(wui_tk_app_desc){
        .title = "wui_tk Immediate-Mode Demo",
        .app_id = "org.wui_tk.example.imm_demo",
        .size = { .x = 860, .y = 640 },
        .renderer = force_cpu ? WUI_TK_APP_RENDERER_CPU : WUI_TK_APP_RENDERER_AUTO,
        .frame = build_demo_ui,
        .userdata = &ui,
    });
    if (status != WUI_TK_OK) {
        fprintf(stderr, "Immediate-mode demo: %s\n", wui_tk_status_string(status));
    }
    return status == WUI_TK_OK ? EXIT_SUCCESS : EXIT_FAILURE;
}
