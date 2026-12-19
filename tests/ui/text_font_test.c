/* Retained widget typography: with a font session attached to the surface, built-in widgets
 * measure text with the session text helpers and draw pixel-space text runs
 * (WUI_TK_OP_TEXT_RUN) with the CSS font-family, font-size, font-weight, font-style, and
 * line-height of their styles, which inherit through the widget tree; fontless surfaces keep
 * cell metrics and cell-grid text (WUI_TK_OP_GRID_TEXT). The in-memory fixture font
 * (tests/font/fixture_font.h) gives every printable ASCII character except the space a 0.6 em
 * advance and the space a 0.3 em advance, with an ascender of 0.8 em and a descender of
 * 0.2 em, so its normal line height equals the font size. */

#include "../../src/scene/spi/text_run.h"
#include "../../src/ui/ui_internal.h"
#include "../font/fixture_font.h"

#include "wui_tk/audit.h"
#include "wui_tk/font.h"
#include "wui_tk/icons.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FAMILY "WUI TK UI FIXTURE"
/* CSS spelling of FAMILY, which the font system resolves like the bare family name. */
#define CSS_FAMILY "\"" FAMILY "\""

static uint8_t g_font[FIXTURE_FONT_MAX_BYTES];
static size_t g_font_len;

typedef struct fixture {
    wui_tk_surface surface;
    wui_tk_widget *root;
    wui_tk_css_sheet sheet;
    wui_tk_scene scene;
    wui_tk_font_session *fonts;
    bool owns_fonts;
    wui_tk_text_input ime;
    float dpr;
} fixture;

static void set_text_input(void *userdata, const wui_tk_text_input *input) {
    fixture *f = userdata;
    if (input) {
        f->ime = *input;
    }
}

/* Creates a session whose regular, bold, and icon roles use the fixture font. Without hinting
 * and with grayscale antialiasing, the advances stay exact multiples of the em. */
static wui_tk_font_session *new_fonts(float dpr) {
    wui_tk_font_session *fonts = NULL;
    assert(wui_tk_font_new_session(&fonts) == WUI_TK_OK);
    const wui_tk_font_settings settings = {
        .hinting = WUI_TK_FONT_HINT_NONE,
        .antialias = WUI_TK_FONT_AA_GRAYSCALE,
    };
    assert(wui_tk_font_set_settings(fonts, &settings) == WUI_TK_OK);
    const wui_tk_font_role roles[] = { WUI_TK_FONT_REGULAR, WUI_TK_FONT_BOLD, WUI_TK_FONT_ICON };
    for (size_t i = 0u; i < sizeof(roles) / sizeof(roles[0]); i++) {
        const wui_tk_font_attach_args args = { .role = roles[i] };
        assert(wui_tk_font_attach_memory(fonts, g_font, g_font_len, &args) == WUI_TK_OK);
    }
    wui_tk_font_begin_frame(fonts, dpr);
    return fonts;
}

/* Initializes f with fonts, a borrowed session, or without a session when fonts is NULL. */
static void init_with(fixture *f, float dpr, wui_tk_font_session *fonts, const char *css) {
    *f = (fixture){ .dpr = dpr, .fonts = fonts };
    const wui_tk_surface_host host = { .set_text_input = set_text_input };
    wui_tk_surface_init(&f->surface, &host, f);
    wui_tk_surface_set_scale(&f->surface, (wui_tk_css_scale_ctx){
        .dpi_scale = dpr, .cell_w = 8.0f * dpr, .cell_h = 16.0f * dpr });
    if (fonts) {
        wui_tk_surface_set_fonts(&f->surface, fonts);
        assert(wui_tk_surface_fonts(&f->surface) == fonts);
    }
    if (css) {
        assert(wui_tk_css_parse(&f->sheet, wui_tk_cstr(css)) == WUI_TK_OK);
        wui_tk_surface_set_sheet(&f->surface, &f->sheet);
    }
    f->root = wui_tk_column_new(NULL);
    assert(f->root);
}

static void init(fixture *f, float dpr, bool with_fonts, const char *css) {
    init_with(f, dpr, with_fonts ? new_fonts(dpr) : NULL, css);
    f->owns_fonts = with_fonts;
}

static void show(fixture *f, wui_tk_vec2i size) {
    assert(wui_tk_surface_set_root(&f->surface, f->root));
    wui_tk_surface_resize(&f->surface, wui_tk_vec2i_make(
        (int32_t)lroundf((float)size.x * f->dpr), (int32_t)lroundf((float)size.y * f->dpr)));
    wui_tk_surface_prepare(&f->surface);
}

static void build(fixture *f) {
    if (f->fonts) {
        wui_tk_font_begin_frame(f->fonts, f->dpr);
    }
    assert(wui_tk_surface_build_scene(&f->surface, &f->scene) == WUI_TK_OK);
}

static void destroy(fixture *f) {
    wui_tk_surface_finish(&f->surface);
    wui_tk_widget_destroy(f->root);
    wui_tk_scene_destroy(&f->scene);
    wui_tk_css_sheet_destroy(&f->sheet);
    if (f->owns_fonts) {
        wui_tk_font_done_session(f->fonts);
    }
}

static int count_ops(const fixture *f, uint32_t kind) {
    int n = 0;
    for (uint32_t i = 0; i < f->scene.op_count; i++) {
        n += f->scene.ops[i].kind == kind;
    }
    return n;
}

/* Returns the text run op of f->scene whose text is text, and writes its style to ainfo. */
static const wui_tk_scene_op *find_run(
    const fixture *f, const char *text, wui_tk_scene_text_run_info *ainfo) {
    for (uint32_t i = 0; i < f->scene.op_count; i++) {
        const wui_tk_scene_op *op = &f->scene.ops[i];
        wui_tk_scene_text_run_info info;
        if (wui_tk_scene_text_run_get(&f->scene, op, &info) &&
            info.text.len == strlen(text) && memcmp(info.text.data, text, info.text.len) == 0) {
            if (ainfo) {
                *ainfo = info;
            }
            return op;
        }
    }
    return NULL;
}

static bool family_is(const wui_tk_scene_text_run_info *info, const char *family) {
    return info->family.len == strlen(family) &&
           memcmp(info->family.data, family, info->family.len) == 0;
}

static wui_tk_font_text_style fixture_style(float size_px, uint32_t weight, float dpr) {
    return (wui_tk_font_text_style){
        .family = FAMILY,
        .weight = weight,
        .size_px = size_px,
        .device_pixel_ratio = dpr,
    };
}

static int32_t width_of(const fixture *f, const wui_tk_font_text_style *style, const char *text) {
    wui_tk_font_text_extent extent;
    assert(wui_tk_font_measure_text_px(f->fonts, style, wui_tk_cstr(text), 0.0f, &extent) ==
           WUI_TK_OK);
    return (int32_t)ceilf(extent.width_px - 1e-3f);
}

static void lint_clean(const fixture *f) {
    const wui_tk_debug_view view = {
        .root = f->root,
        .surface = &f->surface,
        .scene = &f->scene,
    };
    assert(wui_tk_debug_lint_scene(&view, NULL, 0) == 0);
}

static void fontless_surfaces_keep_cell_grid_text_test(void) {
    fixture f;
    init(&f, 1.0f, false, NULL);
    wui_tk_label *label = wui_tk_label_new(f.root, "Hello");
    assert(label && wui_tk_button_new(f.root, "Apply"));
    assert(wui_tk_input_new(f.root, "abc") && wui_tk_checkbox_new(f.root, "Check", true));
    wui_tk_list *list = wui_tk_list_new(f.root);
    const wui_tk_list_item items[] = { { .label = "One" }, { .label = "Two", .shortcut = "Ctrl+T" } };
    assert(list && wui_tk_list_set_items(list, items, 2) == WUI_TK_OK);
    show(&f, wui_tk_vec2i_make(320, 240));
    build(&f);
    assert(count_ops(&f, WUI_TK_OP_TEXT_RUN) == 0);
    assert(count_ops(&f, WUI_TK_OP_GRID_TEXT) >= 7);
    assert(wui_tk_surface_fonts(&f.surface) == NULL);
    wui_tk_font_text_style style;
    float line = 1.0f;
    assert(wui_tk_widget_get_font_style(wui_tk_label_widget(label), NULL, &style, &line) ==
           WUI_TK_ERR_UNSUPPORTED);
    assert(line == 0.0f && style.size_px == 0.0f);
    assert(wui_tk_widget_get_font_style(NULL, NULL, &style, NULL) == WUI_TK_ERR_INVALID_ARG);
    /* Cell metrics measure a 5-character label as 5 cells of 8 pixels. */
    assert(wui_tk_label_widget(label)->measured_size.x == 40);
    assert(wui_tk_list_row_height(list) >= 16);
    lint_clean(&f);
    destroy(&f);
}

static void widgets_draw_text_runs_with_css_fonts_test(float dpr) {
    fixture f;
    init(&f, dpr, true,
         ".label { color: #ffffff; font-family: " CSS_FAMILY "; font-size: 20px; "
         "font-weight: 700; }"
         ".button { font-family: " CSS_FAMILY "; font-size: 16px; }"
         ".checkbox { font-family: " CSS_FAMILY "; font-size: 15px; font-style: italic; }"
         ".menu-list { font-family: " CSS_FAMILY "; font-size: 14px; }");
    wui_tk_label *label = wui_tk_label_new(f.root, "Hello H");
    wui_tk_button *button = wui_tk_button_new(f.root, "Apply");
    assert(label && button && wui_tk_checkbox_new(f.root, "Check", false));
    wui_tk_list *list = wui_tk_list_new(f.root);
    const wui_tk_list_item items[] = { { .label = "One" }, { .label = "Two", .shortcut = "T" } };
    assert(list && wui_tk_list_set_items(list, items, 2) == WUI_TK_OK);
    show(&f, wui_tk_vec2i_make(320, 320));
    build(&f);
    assert(count_ops(&f, WUI_TK_OP_GRID_TEXT) == 0);

    wui_tk_scene_text_run_info info;
    const wui_tk_scene_op *op = find_run(&f, "Hello H", &info);
    assert(op && family_is(&info, CSS_FAMILY));
    assert(info.size_px == 20.0f * dpr && info.weight == 700u && !info.italic);
    const wui_tk_font_text_style label_style = fixture_style(20.0f * dpr, 700u, dpr);
    int32_t label_w = width_of(&f, &label_style, "Hello H");
    assert(op->bounds_px.width == label_w);
    /* The fixture's ascender and descender span 1 em, but the font system centers its 0.7 em
     * capitals in the em box, which puts the baseline 0.85 em down, so the normal line grows
     * to 1.1 em to hold the 0.2 em descender. */
    assert(info.line_height_px == 22.0f * dpr && op->bounds_px.height == (int32_t)(22.0f * dpr));
    assert(wui_tk_label_widget(label)->measured_size.x == label_w);
    assert(wui_tk_label_widget(label)->measured_size.y == (int32_t)(22.0f * dpr));

    wui_tk_font_text_style measured;
    float line = 0.0f;
    assert(wui_tk_widget_get_font_style(wui_tk_label_widget(label), NULL, &measured, &line) ==
           WUI_TK_OK);
    assert(strcmp(measured.family, CSS_FAMILY) == 0 && measured.weight == 700u);
    assert(measured.size_px == 20.0f * dpr && measured.device_pixel_ratio == dpr);
    assert(line == 22.0f * dpr);

    op = find_run(&f, "Apply", &info);
    assert(op && family_is(&info, CSS_FAMILY) && info.size_px == 16.0f * dpr && info.weight == 400u);
    const wui_tk_font_text_style button_style = fixture_style(16.0f * dpr, 400u, dpr);
    assert(op->bounds_px.width == width_of(&f, &button_style, "Apply"));
    assert(find_run(&f, "Check", &info) && info.italic && info.size_px == 15.0f * dpr);
    assert(find_run(&f, "One", &info) && info.size_px == 14.0f * dpr && family_is(&info, CSS_FAMILY));
    assert(find_run(&f, "T", &info) && info.size_px == 14.0f * dpr);
    /* A list row holds one line of the row font between the item padding. */
    assert(wui_tk_list_row_height(list) > (int32_t)(14.0f * dpr));

    /* Centering audits and the scene lint accept the proportional runs. */
    lint_clean(&f);
    wui_tk_centering_audit ca = {0};
    assert(wui_tk_audit_centering(&f.scene, f.fonts, dpr, NULL, &ca) == WUI_TK_OK);
    wui_tk_arena arena = {0};
    assert(wui_tk_arena_init(&arena, 4096u) == WUI_TK_OK);
    for (size_t i = 0u; i < ca.item_count; i++) {
        if (ca.items[i].off_center) {
            wui_tk_str text = wui_tk_audit_format_centering_item(&ca.items[i], &arena);
            fprintf(stderr, "off center: %.*s\n", (int)text.len, text.data);
        }
    }
    wui_tk_arena_destroy(&arena);
    assert(ca.item_count > 0u && ca.off_center_count == 0u);
    wui_tk_centering_audit_destroy(&ca);
    destroy(&f);
}

static void input_caret_selection_and_scroll_test(float dpr) {
    fixture f;
    init(&f, dpr, true,
         ".text-input { font-family: " CSS_FAMILY "; font-size: 20px; width: 80px; "
         "padding: 0px 4px; border-width: 0px; }");
    wui_tk_input *input = wui_tk_input_new(f.root, "HH HH");
    assert(input);
    wui_tk_widget *widget = wui_tk_input_widget(input);
    show(&f, wui_tk_vec2i_make(200, 100));
    wui_tk_surface_focus(&f.surface, widget);
    wui_tk_surface_prepare(&f.surface);
    build(&f);
    const float em = 20.0f * dpr;
    const wui_tk_font_text_style style = fixture_style(em, 400u, dpr);
    wui_tk_str text = wui_tk_cstr("HH HH");
    float caret = 0.0f;
    assert(wui_tk_font_get_caret_x(f.fonts, &style, text, text.len, &caret) == WUI_TK_OK);
    /* Four 0.6 em letters and a 0.3 em space. */
    assert(fabsf(caret - 2.7f * em) < 0.05f);
    int32_t inset = wui_tk_input_text_inset(input);
    assert(input->state.scroll_x == 0);
    assert(fabsf(f.ime.caret_x * dpr - (float)(widget->bounds.x + inset) - caret) <= 1.0f);
    /* The caret spans the 1.1 em normal line of the fixture. */
    assert(f.ime.caret_height * dpr == 22.0f * dpr);

    wui_tk_scene_text_run_info info;
    const wui_tk_scene_op *run = find_run(&f, "HH HH", &info);
    assert(run && info.size_px == em && family_is(&info, CSS_FAMILY));

    /* Selecting all text highlights the measured width of the value. */
    wui_tk_input_select_all(input);
    build(&f);
    bool highlight = false;
    for (uint32_t i = 0; i < f.scene.op_count; i++) {
        const wui_tk_scene_op *op = &f.scene.ops[i];
        highlight |= op->kind == WUI_TK_OP_RECT && op->bounds_px.width == (int32_t)lroundf(caret) &&
                     op->bounds_px.x == widget->bounds.x + inset;
    }
    assert(highlight);

    /* A press 0.65 em into the text lands between the first two letters. */
    wui_tk_vec2i at = wui_tk_vec2i_make(
        widget->bounds.x + inset + (int32_t)lroundf(0.65f * em), widget->bounds.y + 2);
    wui_tk_ui_event press = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){ .kind = WUI_TK_POINTER_PRESS, .pos = at }, 5000u);
    assert(wui_tk_surface_dispatch(&f.surface, &press));
    press.data.pointer.kind = WUI_TK_POINTER_RELEASE;
    assert(wui_tk_surface_dispatch(&f.surface, &press));
    assert(f.ime.selection_begin == 1u && f.ime.selection_end == 1u);

    /* A value wider than the field scrolls by whole pixels to keep the caret visible. */
    assert(wui_tk_input_set_text(input, "HHHHHHHHHHHHHHHH") == WUI_TK_OK);
    wui_tk_surface_prepare(&f.surface);
    build(&f);
    int32_t content_w = widget->bounds.width - 2 * inset;
    float end = 0.0f;
    assert(wui_tk_font_get_caret_x(
               f.fonts, &style, wui_tk_cstr("HHHHHHHHHHHHHHHH"), 16u, &end) == WUI_TK_OK);
    int32_t caret_w = wui_tk_ctx_px(&widget->style_scale, 2);
    assert(input->state.scroll_x == (int32_t)lroundf(end) - content_w + caret_w);
    assert(input->state.scroll_x % (int32_t)(8.0f * dpr) != 0 || dpr != 1.0f);
    run = find_run(&f, "HHHHHHHHHHHHHHHH", &info);
    assert(run && run->bounds_px.x == widget->bounds.x + inset - input->state.scroll_x);
    destroy(&f);
}

static void css_font_properties_inherit_test(void) {
    fixture f;
    init(&f, 1.0f, true,
         ".label { color: #ffffff; }"
         ".app { font-family: " CSS_FAMILY "; font-size: 18px; font-weight: 600; "
         "font-style: italic; line-height: 30px; }"
         ".small { font-size: 10px; }");
    wui_tk_widget *inner = wui_tk_column_new(f.root);
    wui_tk_label *plain = wui_tk_label_new(inner, "Plain");
    wui_tk_label *small = wui_tk_label_new(inner, "Small");
    assert(inner && plain && small);
    assert(wui_tk_widget_set_class(f.root, "app") == WUI_TK_OK);
    assert(wui_tk_widget_set_class(wui_tk_label_widget(small), "small") == WUI_TK_OK);
    show(&f, wui_tk_vec2i_make(300, 200));
    build(&f);
    const wui_tk_css_style *style = wui_tk_widget_resolved_style(wui_tk_label_widget(plain));
    uint32_t font_flags = WUI_TK_CSS_HAS_FONT_FAMILY | WUI_TK_CSS_HAS_FONT_SIZE |
                          WUI_TK_CSS_HAS_FONT_WEIGHT | WUI_TK_CSS_HAS_FONT_STYLE |
                          WUI_TK_CSS_HAS_LINE_HEIGHT;
    assert(style && (style->has_flags & font_flags) == font_flags);
    assert(strcmp(style->font_family, CSS_FAMILY) == 0 && style->font_weight == 600);

    wui_tk_scene_text_run_info info;
    const wui_tk_scene_op *op = find_run(&f, "Plain", &info);
    assert(op && family_is(&info, CSS_FAMILY) && info.size_px == 18.0f && info.weight == 600u);
    assert(info.italic && info.line_height_px == 30.0f && op->bounds_px.height == 30);
    assert(wui_tk_label_widget(plain)->measured_size.y == 30);
    op = find_run(&f, "Small", &info);
    assert(op && family_is(&info, CSS_FAMILY) && info.size_px == 10.0f && info.italic);

    /* Removing the ancestor rule restyles the descendants with the default font. */
    assert(wui_tk_widget_set_class(f.root, NULL) == WUI_TK_OK);
    build(&f);
    op = find_run(&f, "Plain", &info);
    assert(op && info.family.len == 0u && !info.italic && info.weight == 400u);
    assert(info.size_px == WUI_TK_CSS_DEFAULT_FONT_SIZE);
    assert(find_run(&f, "Small", &info) && info.size_px == 10.0f);

    /* The scale context sets the default font size, and a font size of 0 selects the
     * built-in default again. */
    wui_tk_surface_set_scale(&f.surface, (wui_tk_css_scale_ctx){ .font_size = 24.0f });
    build(&f);
    assert(find_run(&f, "Plain", &info) && info.size_px == 24.0f);
    assert(wui_tk_surface_scale(&f.surface).font_size == 24.0f);
    wui_tk_surface_set_scale(&f.surface, (wui_tk_css_scale_ctx){ .font_size = 0.0f });
    build(&f);
    assert(find_run(&f, "Plain", &info) && info.size_px == WUI_TK_CSS_DEFAULT_FONT_SIZE);
    assert(wui_tk_surface_scale(&f.surface).font_size == 0.0f);
    destroy(&f);
}

/* Relative font lengths compute like CSS: em and percentage font sizes scale the font size of
 * the parent, rem scales the default font size, an em line height inherits as the length it
 * computes to, and a multiplier inherits as a multiplier. */
static void relative_font_lengths_test(void) {
    fixture f;
    init(&f, 1.0f, true,
         ".label { color: #ffffff; }"
         ".app { font-family: " CSS_FAMILY "; font-size: 20px; line-height: 2em; }"
         ".half { font-size: 0.5em; }"
         ".wide { font-size: 150%; line-height: 1.5; }"
         ".big { font-size: 2rem; }"
         ".menu-item { font-size: 0.5em; }");
    assert(wui_tk_widget_set_class(f.root, "app") == WUI_TK_OK);
    wui_tk_label *half = wui_tk_label_new(f.root, "Half");
    wui_tk_widget *nested = wui_tk_column_new(f.root);
    wui_tk_label *quarter = wui_tk_label_new(nested, "Quarter");
    wui_tk_widget *wide = wui_tk_column_new(f.root);
    wui_tk_label *wide_label = wui_tk_label_new(wide, "Wide");
    wui_tk_label *big = wui_tk_label_new(wide, "Big");
    wui_tk_list *list = wui_tk_list_new(f.root);
    const wui_tk_list_item items[] = { { .label = "Row" } };
    assert(half && nested && quarter && wide && wide_label && big && list);
    assert(wui_tk_list_set_items(list, items, 1) == WUI_TK_OK);
    assert(wui_tk_widget_set_class(wui_tk_label_widget(half), "half") == WUI_TK_OK);
    assert(wui_tk_widget_set_class(nested, "half") == WUI_TK_OK);
    assert(wui_tk_widget_set_class(wui_tk_label_widget(quarter), "half") == WUI_TK_OK);
    assert(wui_tk_widget_set_class(wide, "wide") == WUI_TK_OK);
    assert(wui_tk_widget_set_class(wui_tk_label_widget(big), "big") == WUI_TK_OK);
    show(&f, wui_tk_vec2i_make(400, 400));
    build(&f);

    wui_tk_scene_text_run_info info;
    /* The 2em line height of the 20-pixel root computes to 40 pixels for every descendant. */
    assert(find_run(&f, "Half", &info) && info.size_px == 10.0f && info.line_height_px == 40.0f);
    assert(find_run(&f, "Quarter", &info) && info.size_px == 5.0f &&
           info.line_height_px == 40.0f);
    /* The 1.5 multiplier applies to the 30-pixel font of its widget and to the 26-pixel
     * font of a descendant with its own font size. */
    assert(find_run(&f, "Wide", &info) && info.size_px == 30.0f && info.line_height_px == 45.0f);
    assert(find_run(&f, "Big", &info) && info.size_px == 2.0f * WUI_TK_CSS_DEFAULT_FONT_SIZE &&
           info.line_height_px == 39.0f);
    /* A part font size in em scales the font size of its widget. */
    assert(find_run(&f, "Row", &info) && info.size_px == 10.0f);
    destroy(&f);
}

/* A percentage line-height computes to a length on the widget that sets it, which
 * descendants inherit as CSS specifies, while a unitless line-height inherits as a factor
 * that each descendant applies to its own font size. */
static void line_height_percentage_and_number_test(void) {
    fixture f;
    init(&f, 1.0f, true,
         ".label { color: #ffffff; }"
         ".app { font-family: " CSS_FAMILY "; }"
         ".pct { font-size: 10px; line-height: 200%; }"
         ".num { font-size: 10px; line-height: 2; }"
         ".root-pct { line-height: 150%; }"
         ".thirty { font-size: 30px; }"
         ".own { font-size: 30px; line-height: 150%; }"
         ".rows { font-size: 10px; }"
         ".menu-item { font-size: 2em; line-height: 150%; }");
    assert(wui_tk_widget_set_class(f.root, "app") == WUI_TK_OK);
    const char *const boxes[] = { "pct", "num" };
    const char *const names[2][4] = {
        { "Pct", "PctBig", "PctDeep", "PctOwn" },
        { "Num", "NumBig", "NumDeep", "NumOwn" },
    };
    wui_tk_label *big[2] = { NULL, NULL };
    wui_tk_widget *row = wui_tk_row_new(f.root);
    assert(row);
    for (int i = 0; i < 2; i++) {
        wui_tk_widget *box = wui_tk_column_new(row);
        assert(box && wui_tk_widget_set_class(box, boxes[i]) == WUI_TK_OK);
        wui_tk_widget *inner = wui_tk_column_new(box);
        wui_tk_label *plain = wui_tk_label_new(box, names[i][0]);
        big[i] = wui_tk_label_new(box, names[i][1]);
        wui_tk_label *deep = wui_tk_label_new(inner, names[i][2]);
        wui_tk_label *own = wui_tk_label_new(box, names[i][3]);
        assert(inner && plain && big[i] && deep && own);
        assert(wui_tk_widget_set_class(wui_tk_label_widget(big[i]), "thirty") == WUI_TK_OK);
        assert(wui_tk_widget_set_class(wui_tk_label_widget(deep), "thirty") == WUI_TK_OK);
        assert(wui_tk_widget_set_class(wui_tk_label_widget(own), "own") == WUI_TK_OK);
    }
    wui_tk_widget *root_pct = wui_tk_column_new(row);
    wui_tk_label *root_pct_label = root_pct ? wui_tk_label_new(root_pct, "RootPct") : NULL;
    assert(root_pct_label && wui_tk_widget_set_class(root_pct, "root-pct") == WUI_TK_OK);
    assert(wui_tk_widget_set_class(wui_tk_label_widget(root_pct_label), "thirty") == WUI_TK_OK);
    wui_tk_list *list = wui_tk_list_new(row);
    const wui_tk_list_item items[] = { { .label = "Row" } };
    assert(list && wui_tk_list_set_items(list, items, 1) == WUI_TK_OK);
    assert(wui_tk_widget_set_class(wui_tk_list_widget(list), "rows") == WUI_TK_OK);
    show(&f, wui_tk_vec2i_make(800, 400));
    build(&f);

    wui_tk_scene_text_run_info info;
    /* 200% of the 10-pixel font of .pct computes to 20 pixels for every descendant. */
    assert(find_run(&f, "Pct", &info) && info.size_px == 10.0f && info.line_height_px == 20.0f);
    assert(find_run(&f, "PctBig", &info) && info.size_px == 30.0f &&
           info.line_height_px == 20.0f);
    assert(find_run(&f, "PctDeep", &info) && info.size_px == 30.0f &&
           info.line_height_px == 20.0f);
    const wui_tk_css_style *style = wui_tk_widget_resolved_style(wui_tk_label_widget(big[0]));
    assert(style && style->line_height.unit == WUI_TK_CSS_UNIT_PX &&
           style->line_height.val == 20.0f);
    /* The factor 2 applies to the font size of each descendant. */
    assert(find_run(&f, "Num", &info) && info.size_px == 10.0f && info.line_height_px == 20.0f);
    assert(find_run(&f, "NumBig", &info) && info.size_px == 30.0f &&
           info.line_height_px == 60.0f);
    assert(find_run(&f, "NumDeep", &info) && info.size_px == 30.0f &&
           info.line_height_px == 60.0f);
    style = wui_tk_widget_resolved_style(wui_tk_label_widget(big[1]));
    assert(style && style->line_height.unit == WUI_TK_CSS_UNIT_NUMBER &&
           style->line_height.val == 2.0f);
    /* A percentage set with the font size scales that font size. */
    assert(find_run(&f, "PctOwn", &info) && info.line_height_px == 45.0f);
    assert(find_run(&f, "NumOwn", &info) && info.line_height_px == 45.0f);
    /* Without a font size, a percentage computes against the default font size: 150% of
     * 13 pixels is 19.5 pixels, and text rounds the line up to 20. */
    assert(find_run(&f, "RootPct", &info) && info.size_px == 30.0f &&
           info.line_height_px == 20.0f);
    style = wui_tk_widget_resolved_style(root_pct);
    assert(style && style->line_height.unit == WUI_TK_CSS_UNIT_REM &&
           style->line_height.val == 1.5f);
    /* A percentage in a part style scales the font size of the part. */
    assert(find_run(&f, "Row", &info) && info.size_px == 20.0f && info.line_height_px == 30.0f);
    destroy(&f);
}

/* The public CSS font helpers return the font size and line height of the text that a
 * widget draws: rem scales the default font size instead of the cell height, and a factor
 * scales the computed font size. */
static void css_helpers_match_text_test(void) {
    fixture f;
    init(&f, 1.0f, true,
         ".label { color: #ffffff; }"
         ".app { font-family: " CSS_FAMILY "; }"
         ".number { font-size: 2em; line-height: 1.5; }"
         ".percent { font-size: 2em; line-height: 150%; }"
         ".rem { font-size: 2em; line-height: 1.5rem; }");
    assert(wui_tk_widget_set_class(f.root, "app") == WUI_TK_OK);
    const char *const classes[] = { "number", "percent", "rem" };
    wui_tk_label *labels[3];
    for (int i = 0; i < 3; i++) {
        labels[i] = wui_tk_label_new(f.root, classes[i]);
        assert(labels[i]);
        assert(wui_tk_widget_set_class(wui_tk_label_widget(labels[i]), classes[i]) == WUI_TK_OK);
    }
    show(&f, wui_tk_vec2i_make(400, 300));
    build(&f);

    const float size = 2.0f * WUI_TK_CSS_DEFAULT_FONT_SIZE;
    const float lines[] = { 1.5f * size, 1.5f * size, 1.5f * WUI_TK_CSS_DEFAULT_FONT_SIZE };
    for (int i = 0; i < 3; i++) {
        const wui_tk_widget *w = wui_tk_label_widget(labels[i]);
        const wui_tk_css_style *style = wui_tk_widget_resolved_style(w);
        wui_tk_scene_text_run_info info;
        assert(style && find_run(&f, classes[i], &info));
        /* The fixture cell height is 16 pixels, so resolving em or rem against it would
         * give 32 and 24 pixels instead. */
        assert(wui_tk_css_font_size(style, &w->style_scale, -1.0f) == size);
        assert(info.size_px == size);
        float line = wui_tk_css_line_height(style, &w->style_scale, -1.0f);
        assert(line == lines[i] && info.line_height_px == ceilf(line));
    }
    destroy(&f);
}

/* Returns the distance that one wheel line scrolls a scroll container with class list under
 * a root with class app at device pixel ratio dpr, with or without a font session, and
 * writes the line height of the container's text to aline. */
static int32_t wheel_line_px(float dpr, bool with_fonts, const char *css, float *aline) {
    fixture f;
    init(&f, dpr, with_fonts, css);
    assert(wui_tk_widget_set_class(f.root, "app") == WUI_TK_OK);
    wui_tk_widget *list = wui_tk_column_new(f.root);
    assert(list && wui_tk_widget_set_class(list, "list") == WUI_TK_OK);
    wui_tk_widget_set_fixed_size(list, wui_tk_vec2i_make(200, 100));
    for (int i = 0; i < 40; i++) {
        wui_tk_widget *row = wui_tk_column_new(list);
        assert(row);
        wui_tk_widget_set_fixed_size(row, wui_tk_vec2i_make(150, 30));
    }
    show(&f, wui_tk_vec2i_make(300, 300));
    build(&f);
    *aline = 0.0f;
    wui_tk_font_text_style style;
    wui_tk_status status = wui_tk_widget_get_font_style(list, NULL, &style, aline);
    assert(status == (with_fonts ? WUI_TK_OK : WUI_TK_ERR_UNSUPPORTED));
    wui_tk_pointer_event p = {
        .kind = WUI_TK_POINTER_SCROLL,
        .pos = wui_tk_vec2i_make(10, 10),
        .button = WUI_TK_POINTER_WHEEL_DOWN,
        .scroll_delta = -1.0f,
        .scroll_lines = -1,
    };
    wui_tk_ui_event ev = wui_tk_ui_event_pointer(p, 0u);
    assert(wui_tk_surface_dispatch(&f.surface, &ev));
    int32_t step = wui_tk_widget_scroll_offset(list).y;
    destroy(&f);
    return step;
}

/* A wheel line scrolls three line heights of the container's text. With a font session, that
 * line height is the line box of the container's font; without one, the CSS line-height
 * resolves under the same rules, so a positive line-height scrolls both surfaces by the same
 * distance, and normal, or a line-height that resolves to 0, selects the cell height. */
static void wheel_step_follows_text_line_height_test(void) {
    static const struct {
        float dpr;
        const char *css;
        int32_t step;
    } cases[] = {
        /* 1.5 times the 13-pixel default font size is 19.5 pixels, rounded up to 20. */
        { 1.0f, ".list { overflow-y: auto; line-height: 1.5rem; }", 60 },
        { 2.0f, ".list { overflow-y: auto; line-height: 1.5rem; }", 117 },
        { 1.0f, ".app { font-size: 10px; line-height: 1.5em; } .list { overflow-y: auto; }",
          45 },
        { 1.0f, ".app { font-size: 150%; line-height: 1; } .list { overflow-y: auto; }", 60 },
        { 1.0f, ".app { font-size: 10px; line-height: 200%; } "
                ".list { overflow-y: auto; font-size: 30px; }", 60 },
        { 1.0f, ".app { font-size: 10px; line-height: 2; } "
                ".list { overflow-y: auto; font-size: 30px; }", 180 },
    };
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i++) {
        float line = 0.0f;
        assert(wheel_line_px(cases[i].dpr, true, cases[i].css, &line) == cases[i].step);
        assert(3.0f * line == (float)cases[i].step);
        assert(wheel_line_px(cases[i].dpr, false, cases[i].css, &line) == cases[i].step);
    }
    float line = 0.0f;
    const char *normal = ".list { overflow-y: auto; font-size: 20px; }";
    int32_t step = wheel_line_px(1.0f, true, normal, &line);
    const float normal_line = line;
    assert(line > 0.0f && step == (int32_t)(3.0f * line));
    assert(wheel_line_px(1.0f, false, normal, &line) == 3 * 16);
    assert(step != 3 * 16);

    /* A line-height that resolves to 0 acts as normal on each surface, so it keeps the step
     * of normal there, and the two surfaces scroll by different distances. */
    static const char *const zero[] = {
        ".list { overflow-y: auto; font-size: 20px; line-height: 0; }",
        ".list { overflow-y: auto; font-size: 20px; line-height: 0px; }",
        ".list { overflow-y: auto; font-size: 20px; line-height: 0%; }",
        ".list { overflow-y: auto; font-size: 20px; line-height: 0em; }",
        ".app { line-height: 0%; } .list { overflow-y: auto; font-size: 20px; }",
    };
    for (size_t i = 0u; i < sizeof(zero) / sizeof(zero[0]); i++) {
        assert(wheel_line_px(1.0f, true, zero[i], &line) == step && line == normal_line);
        assert(wheel_line_px(1.0f, false, zero[i], &line) == 3 * 16);
    }
}

typedef struct probe {
    wui_tk_widget widget;
    int measures;
} probe;

static wui_tk_vec2i probe_measure(const wui_tk_widget *widget, wui_tk_constraints constraints) {
    probe *p = WUI_TK_CONTAINER_OF((wui_tk_widget *)widget, probe, widget);
    p->measures++;
    return wui_tk_constraints_clamp(constraints, wui_tk_vec2i_make(10, 10));
}

/* Paints its caption with the caption part style, whose unset font properties come from the
 * probe style. */
static void probe_paint(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    wui_tk_css_style caption = wui_tk_widget_part_style(widget, "probe-caption", 0u);
    wui_tk_color color = wui_tk_color_from_argb32(0xFFFFFFFFu);
    assert(wui_tk_paint_text_run(paint, wui_tk_paint_bounds(paint), &caption, color,
                                 wui_tk_cstr("Hi")));
    wui_tk_rect2i lines = wui_tk_rect2i_make(0, 0, 40, 40);
    assert(wui_tk_paint_text_run(paint, lines, NULL, color, wui_tk_cstr("A\nB")));
}

static const wui_tk_widget_ops PROBE_OPS = {
    .name = "probe",
    .measure = probe_measure,
    .paint = probe_paint,
};

static void font_epoch_change_invalidates_test(void) {
    fixture f;
    init(&f, 1.0f, true, ".label { color: #ffffff; font-family: " CSS_FAMILY "; font-size: 16px; }");
    probe in_tree = {0};
    probe overlay = {0};
    wui_tk_widget_init(&in_tree.widget, &PROBE_OPS, NULL);
    wui_tk_widget_init(&overlay.widget, &PROBE_OPS, NULL);
    assert(wui_tk_widget_add_child(f.root, &in_tree.widget));
    wui_tk_label *label = wui_tk_label_new(f.root, "Hello");
    assert(label);
    show(&f, wui_tk_vec2i_make(200, 100));
    assert(wui_tk_surface_add_overlay(&f.surface, &overlay.widget));
    build(&f);
    build(&f);
    (void)wui_tk_surface_take_frame_request(&f.surface);
    int before_tree = in_tree.measures;
    int before_overlay = overlay.measures;
    uint64_t lines_key = label->state.lines.font_key;
    build(&f);
    assert(in_tree.measures == before_tree && overlay.measures == before_overlay);
    assert(!wui_tk_surface_frame_pending(&f.surface));

    /* A settings change raises the font epoch, so the next frame measures the root and every
     * overlay again and refreshes cached label lines. */
    uint64_t epoch = 0u, changed = 0u;
    assert(wui_tk_font_get_epoch(f.fonts, &epoch) == WUI_TK_OK);
    const wui_tk_font_settings settings = {
        .hinting = WUI_TK_FONT_HINT_SLIGHT,
        .antialias = WUI_TK_FONT_AA_GRAYSCALE,
    };
    assert(wui_tk_font_set_settings(f.fonts, &settings) == WUI_TK_OK);
    assert(wui_tk_font_get_epoch(f.fonts, &changed) == WUI_TK_OK && changed != epoch);
    build(&f);
    assert(in_tree.measures > before_tree && overlay.measures > before_overlay);
    assert(wui_tk_surface_take_frame_request(&f.surface));
    assert(label->state.lines.font_key != lines_key);
    assert(find_run(&f, "Hello", NULL));

    /* Detaching the session switches the surface to cell-grid text, and attaching it again
     * switches back. */
    before_tree = in_tree.measures;
    wui_tk_surface_set_fonts(&f.surface, NULL);
    build(&f);
    assert(in_tree.measures > before_tree);
    assert(count_ops(&f, WUI_TK_OP_TEXT_RUN) == 0 && count_ops(&f, WUI_TK_OP_GRID_TEXT) > 0);
    wui_tk_surface_set_fonts(&f.surface, f.fonts);
    build(&f);
    assert(find_run(&f, "Hello", NULL) && count_ops(&f, WUI_TK_OP_GRID_TEXT) == 0);
    assert(wui_tk_surface_remove_overlay(&f.surface, &overlay.widget));
    wui_tk_widget_destroy(&overlay.widget);
    destroy(&f);
}

static void frame(fixture *f, uint64_t now_ms) {
    wui_tk_font_begin_frame(f->fonts, f->dpr);
    (void)wui_tk_surface_take_frame_request(&f->surface);
    (void)wui_tk_surface_tick(&f->surface, now_ms);
    assert(wui_tk_surface_build_scene(&f->surface, &f->scene) == WUI_TK_OK);
}

/* Windows with different device pixel ratios that share a session start a font frame at
 * their own ratio. The switches change the font epoch, but not text measurement, so the
 * surfaces become idle and keep their text sizes. */
static void shared_session_across_ratios_test(void) {
    wui_tk_font_session *fonts = new_fonts(1.0f);
    fixture a, b;
    init_with(&a, 1.0f, fonts, ".label { color: #ffffff; }");
    init_with(&b, 2.0f, fonts, ".label { color: #ffffff; }");
    probe pa = {0};
    probe pb = {0};
    wui_tk_widget_init(&pa.widget, &PROBE_OPS, NULL);
    wui_tk_widget_init(&pb.widget, &PROBE_OPS, NULL);
    assert(wui_tk_widget_add_child(a.root, &pa.widget));
    assert(wui_tk_widget_add_child(b.root, &pb.widget));
    assert(wui_tk_label_new(a.root, "Hello") && wui_tk_label_new(b.root, "Hello"));
    show(&a, wui_tk_vec2i_make(200, 100));
    show(&b, wui_tk_vec2i_make(200, 100));
    uint64_t now = 1000u;
    for (int i = 0; i < 3; i++) {
        frame(&a, now);
        frame(&b, now);
        now += 16u;
    }
    uint64_t epoch = 0u, after = 0u;
    assert(wui_tk_font_get_epoch(fonts, &epoch) == WUI_TK_OK);
    int measures_a = pa.measures;
    int measures_b = pb.measures;
    for (int i = 0; i < 20; i++) {
        frame(&a, now);
        assert(!wui_tk_surface_frame_pending(&a.surface));
        frame(&b, now);
        assert(!wui_tk_surface_frame_pending(&b.surface));
        now += 16u;
    }
    assert(wui_tk_font_get_epoch(fonts, &after) == WUI_TK_OK && after != epoch);
    assert(pa.measures == measures_a && pb.measures == measures_b);
    wui_tk_scene_text_run_info info;
    assert(find_run(&a, "Hello", &info) && info.size_px == WUI_TK_CSS_DEFAULT_FONT_SIZE);
    assert(find_run(&b, "Hello", &info) && info.size_px == 2.0f * WUI_TK_CSS_DEFAULT_FONT_SIZE);
    destroy(&a);
    destroy(&b);
    wui_tk_font_done_session(fonts);
}

static wui_tk_vec2i label_size(wui_tk_label *label) {
    return wui_tk_label_widget(label)->measured_size;
}

static bool size_eq(wui_tk_vec2i a, wui_tk_vec2i b) {
    return a.x == b.x && a.y == b.y;
}

/* Returns the measured size of a label with text and css in a surface at dpr whose own
 * session started its font frames at dpr before the surface measured anything. */
static wui_tk_vec2i reference_label_size(float dpr, const char *css, const char *text) {
    fixture f;
    init(&f, dpr, true, css);
    wui_tk_label *label = wui_tk_label_new(f.root, text);
    assert(label);
    show(&f, wui_tk_vec2i_make(300, 200));
    frame(&f, 1000u);
    const wui_tk_vec2i size = label_size(label);
    destroy(&f);
    return size;
}

/* Windows with different device pixel ratios that share a session measure their text at
 * their own ratio, regardless of the ratio of the session's last font frame: a window that
 * mounts before its first font frame, a window that handles an event after the frame of the
 * other window, and a window that the host rescales to another ratio before its next font
 * frame measure what a window with a session of its own measures. The pair still goes idle.
 * The fixture font rounds its baseline differently at ratios 1 and 2 at these sizes. */
static void ratio_switches_keep_measurements_test(void) {
    static const char *const sheets[] = {
        ".label { color: #ffffff; font-size: 13.3px; }",
        ".label { color: #ffffff; font-size: 15px; }",
    };
    const char *text = "Hello World";
    const wui_tk_vec2i logical = wui_tk_vec2i_make(300, 200);
    for (size_t k = 0u; k < sizeof(sheets) / sizeof(sheets[0]); k++) {
        const char *css = sheets[k];
        const wui_tk_vec2i ref1 = reference_label_size(1.0f, css, text);
        const wui_tk_vec2i ref2 = reference_label_size(2.0f, css, text);

        /* The last font frame of the session ran at ratio 1 when window b mounts. */
        wui_tk_font_session *fonts = new_fonts(1.0f);
        fixture a, b;
        init_with(&a, 1.0f, fonts, css);
        init_with(&b, 2.0f, fonts, css);
        probe pa = {0};
        probe pb = {0};
        wui_tk_widget_init(&pa.widget, &PROBE_OPS, NULL);
        wui_tk_widget_init(&pb.widget, &PROBE_OPS, NULL);
        assert(wui_tk_widget_add_child(a.root, &pa.widget));
        assert(wui_tk_widget_add_child(b.root, &pb.widget));
        wui_tk_label *la = wui_tk_label_new(a.root, text);
        wui_tk_label *lb = wui_tk_label_new(b.root, text);
        assert(la && lb);
        show(&a, logical);
        show(&b, logical);
        assert(size_eq(label_size(lb), ref2));
        uint64_t now = 1000u;
        for (int i = 0; i < 3; i++, now += 16u) {
            frame(&a, now);
            frame(&b, now);
        }
        assert(size_eq(label_size(la), ref1) && size_eq(label_size(lb), ref2));

        /* An event for window a arrives after the frame of window b, so the session is at
         * ratio 2 when window a measures its new label. */
        wui_tk_label *late = wui_tk_label_new(a.root, text);
        assert(late);
        const wui_tk_pointer_event motion = {
            .pos = wui_tk_vec2i_make(250, 150),
            .kind = WUI_TK_POINTER_MOTION,
        };
        wui_tk_ui_event ev = wui_tk_ui_event_pointer(motion, now);
        (void)wui_tk_surface_dispatch(&a.surface, &ev);
        assert(size_eq(label_size(late), ref1));

        /* Once settled, alternating frames neither measure nor request frames. */
        for (int i = 0; i < 3; i++, now += 16u) {
            frame(&a, now);
            frame(&b, now);
        }
        const int measures_a = pa.measures;
        const int measures_b = pb.measures;
        for (int i = 0; i < 20; i++, now += 16u) {
            frame(&a, now);
            assert(!wui_tk_surface_frame_pending(&a.surface));
            frame(&b, now);
            assert(!wui_tk_surface_frame_pending(&b.surface));
        }
        assert(pa.measures == measures_a && pb.measures == measures_b);
        assert(size_eq(label_size(la), ref1) && size_eq(label_size(late), ref1));
        assert(size_eq(label_size(lb), ref2));

        /* Window a moves to ratio 2: the host rescales and resizes it after the last font
         * frame, which ran at ratio 1, and before its next one. */
        frame(&b, now);
        frame(&a, now);
        now += 16u;
        a.dpr = 2.0f;
        wui_tk_surface_set_scale(&a.surface, (wui_tk_css_scale_ctx){
            .dpi_scale = 2.0f, .cell_w = 16.0f, .cell_h = 32.0f });
        wui_tk_surface_resize(&a.surface, wui_tk_vec2i_make(2 * logical.x, 2 * logical.y));
        assert(size_eq(label_size(la), ref2) && size_eq(label_size(late), ref2));
        for (int i = 0; i < 3; i++, now += 16u) {
            frame(&a, now);
            frame(&b, now);
        }
        assert(size_eq(label_size(la), ref2) && size_eq(label_size(late), ref2));

        assert(wui_tk_widget_remove_child(a.root, &pa.widget));
        assert(wui_tk_widget_remove_child(b.root, &pb.widget));
        destroy(&a);
        destroy(&b);
        wui_tk_font_done_session(fonts);
    }
}

/* Overlays inherit the font properties of the surface root, and the popup of a dropdown those
 * of its dropdown, so a font rule on the root class sets the font of popups as well. */
static void overlays_inherit_fonts_test(void) {
    fixture f;
    init(&f, 1.0f, true,
         ".label { color: #ffffff; }"
         ".app { font-family: " CSS_FAMILY "; font-size: 20px; }"
         ".side { font-size: 16px; }");
    assert(wui_tk_widget_set_class(f.root, "app") == WUI_TK_OK);
    wui_tk_widget *side = wui_tk_column_new(f.root);
    assert(side && wui_tk_widget_set_class(side, "side") == WUI_TK_OK);
    wui_tk_dropdown *dropdown = wui_tk_dropdown_new(side);
    const wui_tk_dropdown_item items[] = { { .label = "Alpha" }, { .label = "Beta" } };
    assert(dropdown && wui_tk_dropdown_set_items(dropdown, items, 2) == WUI_TK_OK);
    probe overlay = {0};
    wui_tk_widget_init(&overlay.widget, &PROBE_OPS, NULL);
    wui_tk_widget_set_fixed_size(&overlay.widget, wui_tk_vec2i_make(100, 40));
    show(&f, wui_tk_vec2i_make(400, 300));
    assert(wui_tk_surface_add_overlay(&f.surface, &overlay.widget));
    assert(wui_tk_dropdown_open(dropdown));
    build(&f);
    build(&f);

    wui_tk_scene_text_run_info info;
    assert(find_run(&f, "Hi", &info) && family_is(&info, CSS_FAMILY) && info.size_px == 20.0f);
    const char *const popup[] = { "Alpha", "Beta" };
    for (size_t i = 0u; i < 2u; i++) {
        assert(find_run(&f, popup[i], &info));
        assert(family_is(&info, CSS_FAMILY) && info.size_px == 16.0f);
    }

    /* Removing the root rule restyles the overlays with the default font. */
    assert(wui_tk_widget_set_class(f.root, NULL) == WUI_TK_OK);
    build(&f);
    assert(find_run(&f, "Hi", &info) && info.family.len == 0u &&
           info.size_px == WUI_TK_CSS_DEFAULT_FONT_SIZE);
    assert(find_run(&f, "Beta", &info) && info.family.len == 0u && info.size_px == 16.0f);
    wui_tk_dropdown_close(dropdown);
    assert(wui_tk_surface_remove_overlay(&f.surface, &overlay.widget));
    wui_tk_widget_destroy(&overlay.widget);
    destroy(&f);
}

static void move_pointer(fixture *f, int32_t x, int32_t y, uint64_t time_ms) {
    const wui_tk_pointer_event pe = {
        .kind = WUI_TK_POINTER_MOTION,
        .pos = wui_tk_vec2i_make(x, y),
    };
    const wui_tk_ui_event ev = wui_tk_ui_event_pointer(pe, time_ms);
    (void)wui_tk_surface_dispatch(&f->surface, &ev);
}

/* Shows the tooltip of the widget under (x, y) by resting the pointer there from time_ms
 * past the hover delay, then builds a frame. */
static void rest_pointer(fixture *f, int32_t x, int32_t y, uint64_t time_ms) {
    (void)wui_tk_surface_tick(&f->surface, time_ms);
    move_pointer(f, x, y, time_ms);
    (void)wui_tk_surface_tick(&f->surface, time_ms + WUI_TK_TOOLTIP_DELAY_MS);
    build(f);
}

/* Asserts that the visible tooltip shows text in the CSS family family (empty for unset) at
 * size_px in its style, and with a font session in its text run as well. */
static void assert_tooltip_font(
    const fixture *f, const char *text, const char *family, float size_px) {
    const wui_tk_widget *tooltip = wui_tk_surface_tooltip_widget(&f->surface);
    assert(tooltip && strcmp(wui_tk_widget_text(tooltip).data, text) == 0);
    const wui_tk_css_style *style = &tooltip->style;
    assert((style->has_flags & WUI_TK_CSS_HAS_FONT_SIZE) != 0u);
    assert(style->font_size.unit == WUI_TK_CSS_UNIT_PX && style->font_size.val == size_px);
    if (family[0]) {
        assert((style->has_flags & WUI_TK_CSS_HAS_FONT_FAMILY) != 0u);
        assert(strcmp(style->font_family, family) == 0);
    } else {
        assert((style->has_flags & WUI_TK_CSS_HAS_FONT_FAMILY) == 0u);
    }
    if (f->fonts) {
        wui_tk_scene_text_run_info info;
        assert(find_run(f, text, &info) && family_is(&info, family) && info.size_px == size_px);
    }
}

/* The tooltip inherits the font properties of the root, and follows root font changes made
 * through a class or pseudo-class change, both while it is visible and while it is hidden. */
static void tooltip_follows_root_font_test(bool with_fonts) {
    fixture f;
    init(&f, 1.0f, with_fonts,
         ".app { font-family: " CSS_FAMILY "; font-size: 20px; }"
         ".big { font-size: 30px; }"
         ".big:checked { font-size: 24px; }");
    assert(wui_tk_widget_set_class(f.root, "app") == WUI_TK_OK);
    wui_tk_button *button = wui_tk_button_new(f.root, "Go");
    assert(button && wui_tk_widget_set_tooltip(wui_tk_button_widget(button), "Tip") == WUI_TK_OK);
    show(&f, wui_tk_vec2i_make(400, 300));
    build(&f);
    rest_pointer(&f, 5, 5, 1000u);
    assert_tooltip_font(&f, "Tip", CSS_FAMILY, 20.0f);

    assert(wui_tk_widget_set_class(f.root, "big") == WUI_TK_OK);
    build(&f);
    assert_tooltip_font(&f, "Tip", "", 30.0f);
    wui_tk_widget_set_style_pseudo(f.root, WUI_TK_CSS_PSEUDO_CHECKED);
    build(&f);
    assert_tooltip_font(&f, "Tip", "", 24.0f);

    /* Changes made while the tooltip is hidden apply when it shows again. */
    move_pointer(&f, 300, 250, 2000u);
    build(&f);
    assert(!wui_tk_surface_tooltip_widget(&f.surface));
    wui_tk_widget_set_style_pseudo(f.root, 0u);
    assert(wui_tk_widget_set_class(f.root, "app") == WUI_TK_OK);
    build(&f);
    rest_pointer(&f, 5, 5, 5000u);
    assert_tooltip_font(&f, "Tip", CSS_FAMILY, 20.0f);
    destroy(&f);
}

/* Overlays take a root font change in the pass that makes it: the popup of a dropdown that
 * sits in an earlier overlay draws a root class change in the first frame, and a hover
 * change of the root restyles an overlay in the dispatch that changes it. */
static void overlays_follow_root_font_changes_test(void) {
    fixture f;
    init(&f, 1.0f, true,
         ".label { color: #ffffff; }"
         ".app { font-family: " CSS_FAMILY "; font-size: 20px; }"
         ".app:hover { font-size: 24px; }"
         ".big { font-size: 30px; }");
    assert(wui_tk_widget_set_class(f.root, "app") == WUI_TK_OK);
    wui_tk_button *button = wui_tk_button_new(f.root, "Go");
    assert(button);
    show(&f, wui_tk_vec2i_make(400, 300));
    wui_tk_widget *dialog = wui_tk_column_new(NULL);
    wui_tk_dropdown *dropdown = wui_tk_dropdown_new(dialog);
    const wui_tk_dropdown_item items[] = { { .label = "Alpha" }, { .label = "Beta" } };
    assert(dropdown && wui_tk_dropdown_set_items(dropdown, items, 2) == WUI_TK_OK);
    assert(wui_tk_surface_add_overlay(&f.surface, dialog));
    assert(wui_tk_dropdown_open(dropdown));
    build(&f);
    build(&f);
    wui_tk_scene_text_run_info info;
    assert(find_run(&f, "Alpha", &info) && family_is(&info, CSS_FAMILY) && info.size_px == 20.0f);
    assert(wui_tk_widget_set_class(f.root, "big") == WUI_TK_OK);
    build(&f);
    assert(find_run(&f, "Alpha", &info) && info.family.len == 0u && info.size_px == 30.0f);
    wui_tk_dropdown_close(dropdown);
    assert(wui_tk_surface_remove_overlay(&f.surface, dialog));
    wui_tk_widget_destroy(dialog);

    assert(wui_tk_widget_set_class(f.root, "app") == WUI_TK_OK);
    probe overlay = {0};
    wui_tk_widget_init(&overlay.widget, &PROBE_OPS, NULL);
    wui_tk_widget_set_fixed_size(&overlay.widget, wui_tk_vec2i_make(100, 40));
    wui_tk_widget_set_pointer_transparent(&overlay.widget, true);
    assert(wui_tk_surface_add_overlay(&f.surface, &overlay.widget));
    build(&f);
    wui_tk_font_text_style style;
    assert(wui_tk_widget_get_font_style(&overlay.widget, NULL, &style, NULL) == WUI_TK_OK);
    assert(style.size_px == 20.0f);
    move_pointer(&f, 5, 5, 1000u);
    assert((wui_tk_widget_style_pseudo(f.root) & WUI_TK_CSS_PSEUDO_HOVER) != 0u);
    assert(wui_tk_widget_get_font_style(&overlay.widget, NULL, &style, NULL) == WUI_TK_OK);
    assert(style.size_px == 24.0f);
    build(&f);
    assert(find_run(&f, "Hi", &info) && family_is(&info, CSS_FAMILY) && info.size_px == 24.0f);
    assert(wui_tk_surface_remove_overlay(&f.surface, &overlay.widget));
    wui_tk_widget_destroy(&overlay.widget);
    destroy(&f);
}

static void paint_text_run_helper_test(void) {
    fixture f;
    init(&f, 1.0f, true,
         ".probe { font-family: " CSS_FAMILY "; font-size: 20px; }"
         ".probe-caption { font-weight: 700; }");
    probe p = {0};
    wui_tk_widget_init(&p.widget, &PROBE_OPS, NULL);
    assert(wui_tk_widget_set_class(&p.widget, "probe") == WUI_TK_OK);
    wui_tk_widget_set_fixed_size(&p.widget, wui_tk_vec2i_make(100, 40));
    assert(wui_tk_widget_add_child(f.root, &p.widget));
    show(&f, wui_tk_vec2i_make(200, 100));
    build(&f);

    wui_tk_scene_text_run_info info;
    const wui_tk_scene_op *op = find_run(&f, "Hi", &info);
    assert(op && family_is(&info, CSS_FAMILY) && info.size_px == 20.0f && info.weight == 700u);
    /* The capital letters of the fixture span 0.7 em above the baseline, which the font
     * system centers in the em box, and the 22-pixel normal line adds 1 pixel of leading
     * above that box, so the capitals center in the 40-pixel widget when the line starts at 9. */
    assert(op->bounds_px.y - p.widget.bounds.y == 9 && op->bounds_px.height == 22);
    const wui_tk_scene_op *a = find_run(&f, "A", &info);
    const wui_tk_scene_op *b = find_run(&f, "B", NULL);
    assert(a && b && info.weight == 400u);
    assert(a->bounds_px.y == p.widget.bounds.y && b->bounds_px.y == a->bounds_px.y + 22);

    wui_tk_font_text_style style;
    float line = 0.0f;
    wui_tk_css_style caption = wui_tk_widget_part_style(&p.widget, "probe-caption", 0u);
    assert(wui_tk_widget_get_font_style(&p.widget, &caption, &style, &line) == WUI_TK_OK);
    assert(strcmp(style.family, CSS_FAMILY) == 0 && style.weight == 700u && style.size_px == 20.0f);
    assert(line == 22.0f);

    /* Without a widget, the helper records cell-grid text at the default scale. */
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f)) == WUI_TK_OK);
    wui_tk_paint_context paint = { .scene = &scene, .size = wui_tk_vec2i_make(50, 20) };
    assert(wui_tk_paint_text_run(&paint, wui_tk_rect2i_make(0, 0, 50, 20), NULL,
                                 wui_tk_color_from_argb32(0xFFFFFFFFu), wui_tk_cstr("Hi")));
    assert(scene.op_count == 1u && scene.ops[0].kind == WUI_TK_OP_GRID_TEXT);
    assert(!wui_tk_paint_text_run(NULL, wui_tk_rect2i_make(0, 0, 1, 1), NULL,
                                  wui_tk_color_from_argb32(0xFFFFFFFFu), wui_tk_cstr("x")));
    wui_tk_scene_destroy(&scene);
    destroy(&f);
}

static void icons_and_tab_bars_test(void) {
    fixture f;
    /* The selected tab title stays bold under an ancestor that sets font-weight. */
    init(&f, 1.0f, true,
         ".app { font-weight: 400; }"
         "tab-bar { width: 300px; color: #ffffff; font-family: " CSS_FAMILY "; "
         "font-size: 14px; }");
    assert(wui_tk_widget_set_class(f.root, "app") == WUI_TK_OK);
    wui_tk_icon *glyph = wui_tk_icon_new(f.root);
    wui_tk_icon *letter = wui_tk_icon_new(f.root);
    assert(glyph && letter);
    assert(wui_tk_icon_set_label(glyph, WUI_TK_ICON_CHECK) == WUI_TK_OK);
    assert(wui_tk_icon_set_label(letter, "x") == WUI_TK_OK);
    wui_tk_tabbar *tabbar = wui_tk_tabbar_new(f.root);
    assert(tabbar);
    const wui_tk_tab_label tabs[] = { { .text = "One", .active = true }, { .text = "Two" } };
    wui_tk_tabbar_set_tabs(tabbar, tabs, 2);
    show(&f, wui_tk_vec2i_make(400, 200));
    build(&f);
    wui_tk_scene_text_run_info info;
    assert(find_run(&f, WUI_TK_ICON_CHECK, &info) && info.role == WUI_TK_FONT_ICON);
    assert(find_run(&f, "x", &info) && info.role == WUI_TK_FONT_REGULAR);
    assert(find_run(&f, "One", &info) && info.weight == 700u && info.size_px == 14.0f);
    assert(find_run(&f, "Two", &info) && info.weight == 400u && family_is(&info, CSS_FAMILY));
    assert(count_ops(&f, WUI_TK_OP_GRID_TEXT) == 0);

    /* A weight that the active tab part sets replaces the built-in bold. */
    wui_tk_css_sheet active_sheet = {0};
    assert(wui_tk_css_parse(&active_sheet, wui_tk_cstr(
               "tab-bar { width: 300px; color: #ffffff; font-family: " CSS_FAMILY "; "
               "font-size: 14px; } .tab.active { font-weight: 500; }")) == WUI_TK_OK);
    wui_tk_surface_set_sheet(&f.surface, &active_sheet);
    build(&f);
    assert(find_run(&f, "One", &info) && info.weight == 500u);
    assert(find_run(&f, "Two", &info) && info.weight == 400u);
    destroy(&f);
    wui_tk_css_sheet_destroy(&active_sheet);
}

static void centered_icon_single_snap_test(void) {
    static const float scales[] = { 1.0f, 1.25f, 1.5f, 2.0f };
    static const wui_tk_font_hint_style hints[] = {
        WUI_TK_FONT_HINT_NONE,
        WUI_TK_FONT_HINT_SLIGHT,
    };
    static const int32_t extra_heights[] = { 0, 1, 2, 7, 8, 9, 10 };

    for (size_t hi = 0u; hi < sizeof(hints) / sizeof(hints[0]); hi++) {
        for (size_t si = 0u; si < sizeof(scales) / sizeof(scales[0]); si++) {
            const float dpr = scales[si];
            wui_tk_font_session *fonts = NULL;
            assert(wui_tk_font_new_session(&fonts) == WUI_TK_OK && fonts);
            const wui_tk_font_settings settings = {
                .hinting = hints[hi],
                .antialias = WUI_TK_FONT_AA_GRAYSCALE,
            };
            assert(wui_tk_font_set_settings(fonts, &settings) == WUI_TK_OK);
            const wui_tk_font_attach_args reg_args = { .role = WUI_TK_FONT_REGULAR };
            assert(wui_tk_font_attach_memory(fonts, g_font, g_font_len, &reg_args) == WUI_TK_OK);
            const wui_tk_font_attach_args icon_args = {
                .role = WUI_TK_FONT_ICON,
                .flags = WUI_TK_FONT_ATTACH_CENTER_ON_LINE,
            };
            assert(wui_tk_font_attach_memory(fonts, g_font, g_font_len, &icon_args) == WUI_TK_OK);
            wui_tk_font_begin_frame(fonts, dpr);

            wui_tk_css_scale_ctx scale = {
                .dpi_scale = dpr,
                .font_size = 13.0f,
            };
            wui_tk_ui_font icon_font;
            wui_tk_ui_font_resolve(&icon_font, fonts, &scale, NULL, NULL, WUI_TK_UI_FONT_ICON);
            assert(icon_font.session == fonts && icon_font.style.role == WUI_TK_FONT_ICON);

            for (size_t ei = 0u; ei < sizeof(extra_heights) / sizeof(extra_heights[0]); ei++) {
                const int32_t box_h = icon_font.line_h + extra_heights[ei];
                const int32_t box_y = 10;
                float y_off = 0.0f;
                int32_t run_y = wui_tk_ui_text_center_y_offset(
                    &icon_font, box_y, box_h, true, &y_off);

                wui_tk_scene scene = {0};
                assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f)) ==
                       WUI_TK_OK);
                assert(wui_tk_scene_add_rect_px(
                    &scene, wui_tk_rect2i_make(0, box_y, 64, box_h),
                    wui_tk_color_from_argb32(0xFF202020u)) == WUI_TK_OK);
                wui_tk_rect2i box = wui_tk_rect2i_make(10, run_y, 32, icon_font.line_h);
                assert(wui_tk_ui_text_draw_offset(
                    &icon_font, &scene, box, wui_tk_color_from_argb32(0xFFFFFFFFu),
                    WUI_TK_LIT("A"), y_off));
                assert(scene.op_count == 2u);

                wui_tk_scene_text_run_info info;
                assert(wui_tk_scene_text_run_get(&scene, &scene.ops[1], &info));
                assert(fabsf(info.center_y_offset_px - y_off) < 1e-5f);

                wui_tk_centering_audit ca = {0};
                assert(wui_tk_audit_centering(&scene, fonts, dpr, NULL, &ca) == WUI_TK_OK);
                assert(ca.item_count == 1u && ca.off_center_count == 0u);
                assert(fabsf(ca.items[0].measurement.offset_y) <= 0.501f);
                wui_tk_centering_audit_destroy(&ca);
                wui_tk_scene_destroy(&scene);
            }

            /* Normal text runs ignore center_y_offset_px so baselines stay aligned. */
            wui_tk_ui_font text_font;
            wui_tk_ui_font_resolve(&text_font, fonts, &scale, NULL, NULL, 0u);
            wui_tk_scene ts0 = {0}, ts1 = {0};
            assert(wui_tk_scene_reset(&ts0, wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f)) == WUI_TK_OK);
            assert(wui_tk_scene_reset(&ts1, wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f)) == WUI_TK_OK);
            assert(wui_tk_scene_add_rect_px(
                &ts0, wui_tk_rect2i_make(0, 0, 64, 40),
                wui_tk_color_from_argb32(0xFF202020u)) == WUI_TK_OK);
            assert(wui_tk_scene_add_rect_px(
                &ts1, wui_tk_rect2i_make(0, 0, 64, 40),
                wui_tk_color_from_argb32(0xFF202020u)) == WUI_TK_OK);
            assert(wui_tk_ui_text_draw_offset(
                &text_font, &ts0, wui_tk_rect2i_make(10, 10, 32, text_font.line_h),
                wui_tk_color_from_argb32(0xFFFFFFFFu), WUI_TK_LIT("H"), 0.0f));
            assert(wui_tk_ui_text_draw_offset(
                &text_font, &ts1, wui_tk_rect2i_make(10, 10, 32, text_font.line_h),
                wui_tk_color_from_argb32(0xFFFFFFFFu), WUI_TK_LIT("H"), 1.0f));
            wui_tk_centering_audit ca0 = {0}, ca1 = {0};
            assert(wui_tk_audit_centering(&ts0, fonts, dpr, NULL, &ca0) == WUI_TK_OK);
            assert(wui_tk_audit_centering(&ts1, fonts, dpr, NULL, &ca1) == WUI_TK_OK);
            assert(ca0.item_count == 1u && ca1.item_count == 1u);
            assert(fabsf(ca0.items[0].measurement.offset_y - ca1.items[0].measurement.offset_y) < 1e-5f);
            wui_tk_centering_audit_destroy(&ca0);
            wui_tk_centering_audit_destroy(&ca1);
            wui_tk_scene_destroy(&ts0);
            wui_tk_scene_destroy(&ts1);

            /* Icon runs honor center_y_offset_px by shifting by the rounded residual. */
            wui_tk_scene is0 = {0}, is1 = {0};
            assert(wui_tk_scene_reset(&is0, wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f)) == WUI_TK_OK);
            assert(wui_tk_scene_reset(&is1, wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f)) == WUI_TK_OK);
            assert(wui_tk_scene_add_rect_px(
                &is0, wui_tk_rect2i_make(0, 0, 64, 40),
                wui_tk_color_from_argb32(0xFF202020u)) == WUI_TK_OK);
            assert(wui_tk_scene_add_rect_px(
                &is1, wui_tk_rect2i_make(0, 0, 64, 40),
                wui_tk_color_from_argb32(0xFF202020u)) == WUI_TK_OK);
            assert(wui_tk_ui_text_draw_offset(
                &icon_font, &is0, wui_tk_rect2i_make(10, 10, 32, icon_font.line_h),
                wui_tk_color_from_argb32(0xFFFFFFFFu), WUI_TK_LIT("A"), 0.0f));
            assert(wui_tk_ui_text_draw_offset(
                &icon_font, &is1, wui_tk_rect2i_make(10, 10, 32, icon_font.line_h),
                wui_tk_color_from_argb32(0xFFFFFFFFu), WUI_TK_LIT("A"), 1.0f));
            assert(wui_tk_audit_centering(&is0, fonts, dpr, NULL, &ca0) == WUI_TK_OK);
            assert(wui_tk_audit_centering(&is1, fonts, dpr, NULL, &ca1) == WUI_TK_OK);
            assert(ca0.item_count == 1u && ca1.item_count == 1u);
            assert(fabsf((ca1.items[0].measurement.offset_y - ca0.items[0].measurement.offset_y) - 1.0f) < 1e-4f);
            wui_tk_centering_audit_destroy(&ca0);
            wui_tk_centering_audit_destroy(&ca1);
            wui_tk_scene_destroy(&is0);
            wui_tk_scene_destroy(&is1);

            /* Scene scope hashes distinguish different centering residuals. */
            wui_tk_scene s0 = {0}, s1 = {0};
            assert(wui_tk_scene_reset(&s0, wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f)) == WUI_TK_OK);
            assert(wui_tk_scene_reset(&s1, wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f)) == WUI_TK_OK);
            const wui_tk_scene_text_style st = {
                .role = WUI_TK_FONT_ICON,
                .size_px = 13.0f * dpr,
                .line_height_px = 17.0f * dpr,
                .color = wui_tk_color_from_argb32(0xFFFFFFFFu),
            };
            const void *owner = &st;
            assert(wui_tk_scene_begin_node(&s0, owner, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
            assert(wui_tk_scene_add_text_run_px_aligned(
                &s0, wui_tk_rect2i_make(0, 0, 20, 20), WUI_TK_LIT("A"), &st, 0.0f) == WUI_TK_OK);
            assert(wui_tk_scene_end_scope(&s0) == WUI_TK_OK);
            assert(wui_tk_scene_begin_node(&s1, owner, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
            assert(wui_tk_scene_add_text_run_px_aligned(
                &s1, wui_tk_rect2i_make(0, 0, 20, 20), WUI_TK_LIT("A"), &st, 0.5f) == WUI_TK_OK);
            assert(wui_tk_scene_end_scope(&s1) == WUI_TK_OK);
            assert(s0.scope_count >= 1u && s0.scope_count == s1.scope_count);
            assert(s0.scopes[s0.scope_count - 1u].hash != s1.scopes[s1.scope_count - 1u].hash);
            wui_tk_scene_destroy(&s0);
            wui_tk_scene_destroy(&s1);

            wui_tk_font_done_session(fonts);
        }
    }

    /* Multiline paint_text_run leaves center_y_offset_px at 0. */
    fixture f;
    init(&f, 1.0f, true, ".probe { font-family: " CSS_FAMILY "; font-size: 20px; }");
    probe p = {0};
    wui_tk_widget_init(&p.widget, &PROBE_OPS, NULL);
    assert(wui_tk_widget_set_class(&p.widget, "probe") == WUI_TK_OK);
    wui_tk_widget_set_fixed_size(&p.widget, wui_tk_vec2i_make(100, 40));
    assert(wui_tk_widget_add_child(f.root, &p.widget));
    show(&f, wui_tk_vec2i_make(200, 100));
    build(&f);
    wui_tk_scene_text_run_info info;
    assert(find_run(&f, "A", &info) && info.center_y_offset_px == 0.0f);
    assert(find_run(&f, "B", &info) && info.center_y_offset_px == 0.0f);
    destroy(&f);
}

int main(void) {
    g_font_len = fixture_font_build(FAMILY, g_font, sizeof(g_font));
    assert(g_font_len > 0u);
    fontless_surfaces_keep_cell_grid_text_test();
    widgets_draw_text_runs_with_css_fonts_test(1.0f);
    widgets_draw_text_runs_with_css_fonts_test(2.0f);
    input_caret_selection_and_scroll_test(1.0f);
    input_caret_selection_and_scroll_test(2.0f);
    css_font_properties_inherit_test();
    relative_font_lengths_test();
    line_height_percentage_and_number_test();
    css_helpers_match_text_test();
    wheel_step_follows_text_line_height_test();
    font_epoch_change_invalidates_test();
    shared_session_across_ratios_test();
    ratio_switches_keep_measurements_test();
    overlays_inherit_fonts_test();
    overlays_follow_root_font_changes_test();
    tooltip_follows_root_font_test(false);
    tooltip_follows_root_font_test(true);
    paint_text_run_helper_test();
    icons_and_tab_bars_test();
    centered_icon_single_snap_test();
    wui_tk_ui_shutdown();
    puts("wui_tk_ui_text_font: OK");
    return 0;
}
