/* Unit tests for retained UI views, CSS, look, chrome, audits, input scripts, and SDL3 host. */

#include "../../src/ui/widgets_internal.h"

#include "wui_tk/wui_tk.h"
#include "wui_tk/host_sdl3.h"
#ifdef WUI_TK_ENABLE_SDL3
#include <SDL3/SDL.h>
#endif

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void test_poisoned_empty_slices(void) {
    const char *poison = (const char *)(uintptr_t)0x1u;
    wui_tk_str empty = wui_tk_str_from(poison, 0u);

    /* Poisoned empty CSS & script parse. */
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, empty) == WUI_TK_OK);
    wui_tk_css_sheet_destroy(&sheet);

    wui_tk_script script = {0};
    assert(wui_tk_script_parse(empty, &script, NULL) == WUI_TK_OK);
    assert(script.count == 0u);

    wui_tk_str null_nonempty = wui_tk_str_from(NULL, 32u);
    wui_tk_script null_script = {0};
    assert(wui_tk_script_parse(null_nonempty, &null_script, NULL) == WUI_TK_OK);
    assert(null_script.count == 0u);
    wui_tk_script_destroy(&null_script);

    wui_tk_script_runner runner = {0};
    wui_tk_script_runner_init(&runner, &script);
    assert(wui_tk_script_runner_push_log(NULL, empty) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_script_runner_push_log(&runner, empty) == WUI_TK_OK);
    assert(wui_tk_script_runner_push_log(&runner, null_nonempty) == WUI_TK_OK);
    assert(runner.captured_log_count == 0u);
    wui_tk_script_runner_destroy(&runner);
    wui_tk_script_destroy(&script);

    /* Poisoned empty label inside wui_tk_view_mount. */
    wui_tk_node_desc btn_node = {0};
    btn_node.kind = WUI_TK_NODE_BUTTON;
    btn_node.key = empty;
    btn_node.props.button.text = empty;
    wui_tk_view_diagnostic diag = {0};
    struct wui_tk_view *view = wui_tk_view_mount(&btn_node, &diag);
    assert(view != NULL);
    assert(diag.error == WUI_TK_VIEW_OK);
    wui_tk_view_destroy(view);
}

typedef struct slice_embed_state {
    int slice_paints;
    int retained_clicks;
} slice_embed_state;

static bool on_retained_button_action(
    struct wui_tk_widget *source,
    const wui_tk_action *action,
    void *userdata) {
    (void)source;
    slice_embed_state *st = (slice_embed_state *)userdata;
    if (action->kind == WUI_TK_ACTION_ACTIVATE) {
        st->retained_clicks++;
        return true;
    }
    return false;
}

static wui_tk_vec2f embed_slice_measure(wui_tk_vec2f avail, void *userdata) {
    (void)avail;
    (void)userdata;
    return wui_tk_vec2f_make(220.0f, 40.0f);
}

static void embed_slice_paint(
    wui_tk_slice *slice,
    wui_tk_rect2f bounds,
    void *userdata) {
    slice_embed_state *st = (slice_embed_state *)userdata;
    assert(slice != NULL && bounds.width > 100.0f && bounds.height >= 24.0f);
    assert(wui_tk_slice_add_rect(
        slice, bounds, wui_tk_rgb(40, 80, 120), 4.0f,
        wui_tk_rgb(80, 120, 160), 1.0f, WUI_TK_CORNER_ALL) == WUI_TK_OK);
    st->slice_paints++;
}

static void test_retained_view_css_look_and_slice_node(void) {
    wui_tk_look look = {0};
    wui_tk_metrics m = wui_tk_metrics_default(1.0f);
    assert(wui_tk_look_init(&look, WUI_TK_THEME_DARK, &m) == WUI_TK_OK);
    assert(wui_tk_look_theme_count(&look) == 4u);

    /* Preview Light theme and verify sheet switches, then cancel back to Dark. */
    assert(wui_tk_look_preview(&look, 3u));
    assert(wui_tk_look_previewed(&look) == 3);
    assert(wui_tk_look_palette(&look)->background.r > 200u);
    wui_tk_look_cancel(&look);
    assert(wui_tk_look_previewed(&look) == -1);
    assert(wui_tk_look_palette(&look)->background.r < 30u);

    /* Resolve CSS generated from palette. */
    const wui_tk_css_sheet *sheet = wui_tk_look_sheet(&look);
    assert(sheet != NULL);
    wui_tk_css_style btn_style = {0};
    wui_tk_css_style_resolve(
        sheet, WUI_TK_LIT("primary"), wui_tk_str_from(NULL, 0u),
        WUI_TK_LIT("button"), WUI_TK_CSS_PSEUDO_NONE, &btn_style);
    assert((btn_style.has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u);
    assert(wui_tk_color_eq(btn_style.bg_color, wui_tk_look_palette(&look)->action));

    /* Build declarative flex-box view with WUI_TK_NODE_SLICE painting directly into its slice. */
    slice_embed_state state = {0};
    wui_tk_node_desc children[3];
    memset(children, 0, sizeof(children));

    children[0].kind = WUI_TK_NODE_LABEL;
    children[0].key = WUI_TK_LIT("title");
    children[0].props.label.text = WUI_TK_LIT("Inspector");

    children[1].kind = WUI_TK_NODE_BUTTON;
    children[1].key = WUI_TK_LIT("ok_btn");
    children[1].class_name = WUI_TK_LIT("primary");
    children[1].on_action = on_retained_button_action;
    children[1].action_userdata = &state;
    children[1].props.button.text = WUI_TK_LIT("OK");
    children[1].props.button.primary = 1u;

    children[2].kind = WUI_TK_NODE_SLICE;
    children[2].key = WUI_TK_LIT("custom_slice");
    children[2].props.slice.measure = embed_slice_measure;
    children[2].props.slice.paint = embed_slice_paint;
    children[2].props.slice.userdata = &state;

    wui_tk_node_desc root_desc = {0};
    root_desc.kind = WUI_TK_NODE_COLUMN;
    root_desc.key = WUI_TK_LIT("root");
    root_desc.children = children;
    root_desc.child_count = 3u;

    wui_tk_view_diagnostic diag = {0};
    struct wui_tk_view *view = wui_tk_view_mount(&root_desc, &diag);
    assert(view != NULL);

    struct wui_tk_surface *surface = wui_tk_surface_create(NULL);
    assert(surface != NULL);
    wui_tk_surface_set_sheet(surface, sheet);
    wui_tk_surface_set_theme(surface, wui_tk_look_palette(&look), &m);
    wui_tk_surface_resize(surface, wui_tk_vec2i_make(640, 480));
    assert(wui_tk_surface_set_root(surface, wui_tk_view_root(view)));

    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(surface, &scene) == WUI_TK_OK);
    assert(wui_tk_scene_is_valid(&scene));
    assert(scene.op_count >= 4u);
    assert(state.slice_paints >= 1);

    /* Verify centering and scene-lint audits run cleanly on the retained scene. */
    float scales[WUI_TK_AUDIT_SCALE_COUNT];
    wui_tk_audit_standard_scales(scales);
    assert(scales[0] == 1.0f && scales[3] == 2.0f);
    wui_tk_centering_audit ca = {0};
    assert(wui_tk_audit_centering(&scene, NULL, 1.0f, NULL, &ca) == WUI_TK_OK);
    wui_tk_centering_audit_destroy(&ca);
    wui_tk_scene_lint_report lint = {0};
    assert(wui_tk_audit_scene_lint(&scene, NULL, NULL, &lint) == WUI_TK_OK);
    wui_tk_scene_lint_report_destroy(&lint);

    /* Verify flex column placed children top-to-bottom without overlap and slice embedded cleanly. */
    struct wui_tk_widget *w_title = wui_tk_view_find_key(view, WUI_TK_LIT("title"));
    struct wui_tk_widget *w_btn = wui_tk_view_find_key(view, WUI_TK_LIT("ok_btn"));
    struct wui_tk_widget *w_slice = wui_tk_view_find_key(view, WUI_TK_LIT("custom_slice"));
    assert(w_title && w_btn && w_slice);
    wui_tk_rect2i rb = wui_tk_widget_bounds(w_btn);
    wui_tk_rect2i rs = wui_tk_widget_bounds(w_slice);
    assert(rb.y > wui_tk_widget_bounds(w_title).y);
    assert(rs.y >= rb.y + rb.height);
    assert(rs.height == 40);

    /* Dispatch pointer click onto retained button and verify action callback fires. */
    wui_tk_ui_event ev_down = {0};
    ev_down.kind = WUI_TK_EVENT_POINTER;
    ev_down.time_ms = 10u;
    ev_down.data.pointer.kind = WUI_TK_POINTER_PRESS;
    ev_down.data.pointer.button = WUI_TK_POINTER_BUTTON_PRIMARY;
    ev_down.data.pointer.pos = wui_tk_rect2i_center(rb);
    assert(wui_tk_surface_dispatch(surface, &ev_down));

    wui_tk_ui_event ev_up = ev_down;
    ev_up.time_ms = 20u;
    ev_up.data.pointer.kind = WUI_TK_POINTER_RELEASE;
    assert(wui_tk_surface_dispatch(surface, &ev_up));
    assert(state.retained_clicks == 1);

    wui_tk_scene_destroy(&scene);
    wui_tk_surface_destroy(surface);
    wui_tk_view_destroy(view);
    wui_tk_look_destroy(&look);
}

typedef struct recorded_events {
    wui_tk_ui_event items[64];
    size_t count;
    int quit_count;
    int drop_cb_count;
    size_t drop_cb_paths;
    int screenshot_count;
    int audit_centering_count;
    int failure_count;
    int32_t last_failure_line;
    char last_drop_buf[256];
} recorded_events;

static void on_script_event_record(void *userdata, const wui_tk_ui_event *event) {
    recorded_events *rec = (recorded_events *)userdata;
    if (rec && rec->count < sizeof(rec->items) / sizeof(rec->items[0])) {
        rec->items[rec->count++] = *event;
    }
    if (rec && event->kind == WUI_TK_EVENT_DROP_FILES) {
        size_t n = event->data.text.len;
        if (n >= sizeof(rec->last_drop_buf)) n = sizeof(rec->last_drop_buf) - 1u;
        if (n > 0u && event->data.text.data) {
            memcpy(rec->last_drop_buf, event->data.text.data, n);
        }
        rec->last_drop_buf[n] = '\0';
    }
}

static void on_script_quit_record(void *userdata) {
    recorded_events *rec = (recorded_events *)userdata;
    if (rec) rec->quit_count++;
}

static void on_script_drop_cb_record(void *userdata, const wui_tk_str *paths, size_t count) {
    (void)paths;
    recorded_events *rec = (recorded_events *)userdata;
    if (rec) {
        rec->drop_cb_count++;
        rec->drop_cb_paths = count;
    }
}

static void on_script_failure_record(void *userdata, int32_t line, wui_tk_str reason) {
    (void)reason;
    recorded_events *rec = (recorded_events *)userdata;
    if (rec) {
        rec->failure_count++;
        rec->last_failure_line = line;
    }
}

static void test_input_script_parsing_and_timing(void) {
    wui_tk_str src = WUI_TK_LIT(
        "# Verify seconds wait, pointer click, text, key, and quit\n"
        "wait 0.25\n"
        "click 100 50\n"
        "type Hello\n"
        "key ctrl+a\n"
        "quit\n");
    wui_tk_script script = {0};
    wui_tk_str err = {0};
    assert(wui_tk_script_parse(src, &script, &err) == WUI_TK_OK);
    assert(script.count == 5u);
    assert(script.commands[0].kind == WUI_TK_SCRIPT_WAIT);
    assert(fabs(script.commands[0].seconds - 0.25) < 1e-6);
    assert(script.commands[1].kind == WUI_TK_SCRIPT_CLICK);
    assert(fabsf(script.commands[1].x - 100.0f) < 1e-5f);
    assert(script.commands[2].kind == WUI_TK_SCRIPT_TYPE);
    assert(wui_tk_str_eq(script.commands[2].text, WUI_TK_LIT("Hello")));
    assert(script.commands[3].kind == WUI_TK_SCRIPT_KEY);
    assert(script.commands[3].mods == WUI_TK_UI_MOD_CTRL);
    assert(script.commands[3].key == WUI_TK_UI_KEY_CHAR);
    assert(script.commands[3].codepoint == (uint32_t)'a');

    recorded_events rec = {0};
    wui_tk_script_host host = {0};
    host.userdata = &rec;
    host.on_event = on_script_event_record;
    host.on_quit = on_script_quit_record;

    wui_tk_script_runner runner = {0};
    wui_tk_script_runner_init(&runner, &script);

    /* t = 0.0 -> still waiting */
    assert(wui_tk_script_runner_step(&runner, NULL, 0.0, true, &host) == WUI_TK_SCRIPT_RUNNING);
    assert(runner.next_index == 0u && rec.count == 0u);
    /* t = 0.20 -> still waiting (0.25 s required) */
    assert(wui_tk_script_runner_step(&runner, NULL, 0.20, true, &host) == WUI_TK_SCRIPT_RUNNING);
    assert(runner.next_index == 0u && rec.count == 0u);
    /* t = 0.26 -> wait completes, advances to click */
    assert(wui_tk_script_runner_step(&runner, NULL, 0.26, true, &host) == WUI_TK_SCRIPT_RUNNING);
    assert(runner.next_index == 1u);
    /* click press + release */
    assert(wui_tk_script_runner_step(&runner, NULL, 0.27, true, &host) == WUI_TK_SCRIPT_RUNNING);
    assert(rec.count == 1u);
    assert(rec.items[0].kind == WUI_TK_EVENT_POINTER);
    assert(rec.items[0].data.pointer.kind == WUI_TK_POINTER_PRESS);
    assert(rec.items[0].data.pointer.button == WUI_TK_POINTER_BUTTON_PRIMARY);
    assert(rec.items[0].data.pointer.pos.x == 100 && rec.items[0].data.pointer.pos.y == 50);

    assert(wui_tk_script_runner_step(&runner, NULL, 0.28, true, &host) == WUI_TK_SCRIPT_RUNNING);
    assert(rec.count == 2u);
    assert(rec.items[1].data.pointer.kind == WUI_TK_POINTER_RELEASE);
    assert(runner.next_index == 2u && runner.clicks == 1u);

    /* type, key (PRESS + RELEASE), quit */
    assert(wui_tk_script_runner_step(&runner, NULL, 0.29, true, &host) == WUI_TK_SCRIPT_RUNNING);
    assert(rec.count == 3u && rec.items[2].kind == WUI_TK_EVENT_TEXT);
    assert(wui_tk_str_eq(rec.items[2].data.text, WUI_TK_LIT("Hello")));

    assert(wui_tk_script_runner_step(&runner, NULL, 0.30, true, &host) == WUI_TK_SCRIPT_RUNNING);
    assert(rec.count == 5u);
    assert(rec.items[3].kind == WUI_TK_EVENT_KEY);
    assert(rec.items[3].data.key.action == WUI_TK_UI_KEY_PRESS);
    assert(rec.items[3].data.key.key == WUI_TK_UI_KEY_CHAR);
    assert(rec.items[3].data.key.text == (uint32_t)'a');
    assert(rec.items[3].data.key.mods == WUI_TK_UI_MOD_CTRL);
    assert(rec.items[4].kind == WUI_TK_EVENT_KEY);
    assert(rec.items[4].data.key.action == WUI_TK_UI_KEY_RELEASE);
    assert(rec.items[4].data.key.pressed == 0u);

    assert(wui_tk_script_runner_step(&runner, NULL, 0.31, true, &host) == WUI_TK_SCRIPT_DONE);
    assert(rec.quit_count == 1);

    wui_tk_script_runner_destroy(&runner);
    wui_tk_script_destroy(&script);
}

static void test_window_chrome_layouts_and_hit_testing(void) {
    const wui_tk_chrome_rect rects[2] = {
        { 60.0f, 9.0f, 380.0f, 37.0f },
        { 862.0f, 0.0f, 1000.0f, 46.0f }
    };
    wui_tk_window_hit_test_input in = {0};
    in.width = 1000.0f;
    in.height = 600.0f;
    in.title_bar_height = 46.0f;
    in.resize_border = 5.0f;
    in.title_bar_draggable = 1u;
    in.interactive = rects;
    in.interactive_count = 2u;

    assert(wui_tk_chrome_compute_hit_area(&in, 500.0f, 20.0f) == WUI_TK_HIT_DRAGGABLE);
    assert(wui_tk_chrome_compute_hit_area(&in, 100.0f, 20.0f) == WUI_TK_HIT_NORMAL);
    assert(wui_tk_chrome_compute_hit_area(&in, 100.0f, 40.0f) == WUI_TK_HIT_DRAGGABLE);
    assert(wui_tk_chrome_compute_hit_area(&in, 950.0f, 20.0f) == WUI_TK_HIT_NORMAL);
    assert(wui_tk_chrome_compute_hit_area(&in, 500.0f, 2.0f) == WUI_TK_HIT_RESIZE_TOP);
    assert(wui_tk_chrome_compute_hit_area(&in, 500.0f, 598.0f) == WUI_TK_HIT_RESIZE_BOTTOM);
    assert(wui_tk_chrome_compute_hit_area(&in, 2.0f, 300.0f) == WUI_TK_HIT_RESIZE_LEFT);
    assert(wui_tk_chrome_compute_hit_area(&in, 998.0f, 300.0f) == WUI_TK_HIT_RESIZE_RIGHT);
    assert(wui_tk_chrome_compute_hit_area(&in, 12.0f, 2.0f) == WUI_TK_HIT_RESIZE_TOP_LEFT);
    assert(wui_tk_chrome_compute_hit_area(&in, 998.0f, 2.0f) == WUI_TK_HIT_RESIZE_TOP_RIGHT);
    assert(wui_tk_chrome_compute_hit_area(&in, 2.0f, 598.0f) == WUI_TK_HIT_RESIZE_BOTTOM_LEFT);
    assert(wui_tk_chrome_compute_hit_area(&in, 998.0f, 598.0f) == WUI_TK_HIT_RESIZE_BOTTOM_RIGHT);

    in.resize_border = 0.0f;
    assert(wui_tk_chrome_compute_hit_area(&in, 998.0f, 2.0f) == WUI_TK_HIT_NORMAL);
    in.title_bar_draggable = 0u;
    assert(wui_tk_chrome_compute_hit_area(&in, 500.0f, 20.0f) == WUI_TK_HIT_NORMAL);

    wui_tk_platform_decoration_env empty = {0};
    wui_tk_window_decoration_layout win = wui_tk_chrome_resolve_layout(WUI_TK_PLATFORM_WINDOWS, &empty);
    assert(win.style == WUI_TK_DECOR_WINDOWS && win.on_left == 0u && fabsf(win.width - 138.0f) < 1e-4f);
    assert(win.order[0] == WUI_TK_WIN_CTRL_MINIMIZE && win.order[2] == WUI_TK_WIN_CTRL_CLOSE);

    wui_tk_window_decoration_layout mac = wui_tk_chrome_resolve_layout(WUI_TK_PLATFORM_MACOS, &empty);
    assert(mac.style == WUI_TK_DECOR_MACOS && mac.on_left == 1u && fabsf(mac.width - 66.0f) < 1e-4f);
    assert(mac.order[0] == WUI_TK_WIN_CTRL_CLOSE && mac.order[2] == WUI_TK_WIN_CTRL_MAXIMIZE);

    wui_tk_platform_decoration_env gnome = {0};
    gnome.xdg_current_desktop = WUI_TK_LIT("ubuntu:GNOME");
    gnome.gtk_decoration_layout = WUI_TK_LIT("close,minimize,maximize:menu");
    wui_tk_window_decoration_layout gtk = wui_tk_chrome_resolve_layout(WUI_TK_PLATFORM_LINUX, &gnome);
    assert(gtk.style == WUI_TK_DECOR_GTK && gtk.on_left == 1u);
    assert(gtk.order[0] == WUI_TK_WIN_CTRL_CLOSE && gtk.order[1] == WUI_TK_WIN_CTRL_MINIMIZE);

    wui_tk_platform_decoration_env kde = {0};
    kde.kde_full_session = WUI_TK_LIT("true");
    kde.kwin_buttons_on_left = WUI_TK_LIT("XIA");
    wui_tk_window_decoration_layout qt = wui_tk_chrome_resolve_layout(WUI_TK_PLATFORM_LINUX, &kde);
    assert(qt.style == WUI_TK_DECOR_QT && qt.on_left == 1u);
    assert(qt.order[0] == WUI_TK_WIN_CTRL_CLOSE);
    assert(strcmp(wui_tk_chrome_decoration_style_name(WUI_TK_DECOR_QT), "Qt") == 0);
}

static void test_flex_distributor_and_inline_audit(void) {
    wui_tk_flex_item items[3] = {
        { 50.0f, 20.0f, 100.0f, 1.0f, 1.0f, 1u, 1u, {0} },
        { 50.0f, 40.0f, 80.0f, 2.0f, 1.0f, 1u, 1u, {0} },
        { 50.0f, 50.0f, 50.0f, 0.0f, 0.0f, 0u, 0u, {0} }
    };
    float leftover = wui_tk_flex_distribute_space(items, 3u, 90.0f, NULL);
    assert(fabsf(leftover - 10.0f) < 1e-4f);
    assert(fabsf(items[0].size - 100.0f) < 1e-4f);
    assert(fabsf(items[1].size - 80.0f) < 1e-4f);
    assert(fabsf(items[2].size - 50.0f) < 1e-4f);

    float shrink_left = wui_tk_flex_distribute_space(items, 3u, -100.0f, NULL);
    assert(fabsf(shrink_left) < 1e-4f);
    assert(items[0].size >= 20.0f && items[1].size >= 40.0f);

    /* Frames containing inline visual ornaments must suppress horizontal centering error checks. */
    wui_tk_audit_glyph glyph = { (uint32_t)'A', 0u, {0}, { 20.0f, 10.0f, 10.0f, 14.0f }, { 20.0f, 10.0f, 10.0f, 14.0f } };
    wui_tk_audit_text_run run = { &glyph, 1u, 0, 2, WUI_TK_FONT_REGULAR, 13.0f, WUI_TK_LIT("A") };
    wui_tk_audit_shape shapes[2] = {
        { { 10.0f, 6.0f, 140.0f, 22.0f }, 0, 1, wui_tk_rgb(40, 40, 44) },
        { { 120.0f, 10.0f, 20.0f, 14.0f }, 0, 3, wui_tk_rgb(180, 100, 100) }
    };
    wui_tk_arena arena = {0};
    wui_tk_centering_audit ca = {0};
    assert(wui_tk_audit_pair_runs(&run, 1u, shapes, 2u, 1.0f, &arena, &ca) == WUI_TK_OK);
    assert(ca.item_count == 1u);
    assert(ca.items[0].measurement.check_x == 0u);
    assert(ca.off_center_count == 0u);

    wui_tk_str json = wui_tk_audit_centering_to_json(&ca, &arena);
    assert(wui_tk_str_find(json, WUI_TK_LIT("offCenter"), NULL));
    wui_tk_arena_destroy(&arena);
}

static bool test_resolve_target_ex_cb(void *userdata, wui_tk_str name, wui_tk_script_target *out_target) {
    (void)userdata;
    if (wui_tk_str_eq(name, WUI_TK_LIT("btn.ok"))) {
        out_target->rect = wui_tk_rect2f_make(100.0f, 200.0f, 80.0f, 24.0f);
        out_target->widget = NULL;
        out_target->viewport = 0u;
        out_target->enabled = 1u;
        return true;
    }
    return false;
}

typedef struct host_log_source {
    const char *pending;
} host_log_source;

static bool test_take_logs_cb(
    void *userdata,
    wui_tk_arena *arena,
    wui_tk_str **out_lines,
    size_t *out_count) {
    host_log_source *src = (host_log_source *)userdata;
    if (!src || !src->pending) {
        *out_lines = NULL;
        *out_count = 0u;
        return false;
    }
    wui_tk_str *arr = (wui_tk_str *)wui_tk_arena_alloc_zero(arena, sizeof(wui_tk_str), 8u);
    assert(arr != NULL);
    arr[0] = wui_tk_arena_dup_str(arena, wui_tk_cstr(src->pending));
    src->pending = NULL;
    *out_lines = arr;
    *out_count = 1u;
    return true;
}

static bool test_take_logs_null_lines_cb(
    void *userdata,
    wui_tk_arena *arena,
    wui_tk_str **out_lines,
    size_t *out_count) {
    (void)userdata;
    (void)arena;
    *out_lines = NULL;
    *out_count = 3u;
    return true;
}

static void test_input_script_all_commands_and_errors(void) {
    wui_tk_str full = WUI_TK_LIT(
        "# Full 31-command parse check\n"
        "wait 0.1\n"
        "wait-idle 5\n"
        "click 10 20\n"
        "doubleclick 15 25\n"
        "tripleclick 16 26\n"
        "quadclick 17 27\n"
        "rightclick 30 40\n"
        "drag 1 2 3 4 hold\n"
        "release\n"
        "wheel 10 20 -2.5\n"
        "hover 50 60\n"
        "drop /work/a.txt /work/b.txt\n"
        "key alt+shift+return\n"
        "type Hello World\n"
        "screenshot /work/out.png\n"
        "audit-centering /work/c.json\n"
        "click-target btn.ok\n"
        "doubleclick-target btn.ok@0.25,0.5 2\n"
        "tripleclick-target btn.ok@0.25,0.5 2\n"
        "quadclick-target btn.ok@0.25,0.5 2\n"
        "rightclick-target btn.ok 2\n"
        "drag-target btn.ok btn.ok@0.9,0.5 2 hold\n"
        "wheel-target btn.ok 1.5 2\n"
        "hover-target btn.ok 2\n"
        "wait-target btn.ok 2\n"
        "file-dialog /work/c.txt\n"
        "mark-log\n"
        "expect-log ready 1\n"
        "expect-no-log panic\n"
        "failure-screenshot /work/fail.png\n"
        "quit\n");
    wui_tk_script s = {0};
    wui_tk_str err = {0};
    assert(wui_tk_script_parse(full, &s, &err) == WUI_TK_OK);
    assert(s.count == 31u);
    assert(s.commands[4].kind == WUI_TK_SCRIPT_TRIPLE_CLICK);
    assert(s.commands[5].kind == WUI_TK_SCRIPT_QUAD_CLICK);
    assert(s.commands[7].hold == 1u);
    assert(s.commands[11].path_count == 2u);
    assert(s.commands[12].key == WUI_TK_UI_KEY_ENTER);
    assert(s.commands[12].mods == (WUI_TK_UI_MOD_ALT | WUI_TK_UI_MOD_SHIFT));
    assert(s.commands[17].kind == WUI_TK_SCRIPT_DOUBLE_CLICK_TARGET);
    assert(fabsf(s.commands[17].x - 0.25f) < 1e-4f);
    assert(fabsf(s.commands[17].y - 0.5f) < 1e-4f);
    assert(s.commands[18].kind == WUI_TK_SCRIPT_TRIPLE_CLICK_TARGET);
    assert(s.commands[19].kind == WUI_TK_SCRIPT_QUAD_CLICK_TARGET);
    wui_tk_script_destroy(&s);

    const char *bad_lines[] = {
        "wait 1\nclick 10\n",
        "tripleclick 10\n",
        "quadclick 10 20 30\n",
        "tripleclick-target\n",
        "quadclick-target @0.5,0.5\n",
        "drag 1 2 3\n",
        "wheel 1 2 0\n",
        "swipe 1 2\n",
        "quit extra\n",
        "audit-centering a.json b.json\n",
        "expect-playing 0.2 0.1\n",
        "audit-buttons /work/b.json\n",
        "key invalidkeyname\n",
        "key bogmod+a\n",
        "click-target @0.5,0.5\n",
        "click 1e300 0\n",
        "drag 0 0 -1e300 1\n",
        "wheel 1 2 1e300\n",
        "wheel 1 2 1e-100\n",
        "click-target btn.ok@1e300,0.5\n",
        "wheel-target btn.ok 1e300\n"
    };
    for (size_t i = 0u; i < sizeof(bad_lines) / sizeof(bad_lines[0]); i++) {
        wui_tk_script bad = {0};
        wui_tk_str msg = {0};
        assert(wui_tk_script_parse(wui_tk_cstr(bad_lines[i]), &bad, &msg) == WUI_TK_ERR_VALIDATION);
        assert(!wui_tk_str_is_empty(msg));
        wui_tk_script_destroy(&bad);
    }

    /* Long unknown command validates snprintf diagnostic clamping cleanly under ASan. */
    char long_cmd[420];
    memset(long_cmd, 'x', sizeof(long_cmd) - 2u);
    long_cmd[sizeof(long_cmd) - 2u] = '\n';
    long_cmd[sizeof(long_cmd) - 1u] = '\0';
    {
        wui_tk_script long_bad = {0};
        wui_tk_str long_msg = {0};
        assert(wui_tk_script_parse(wui_tk_cstr(long_cmd), &long_bad, &long_msg) == WUI_TK_ERR_VALIDATION);
        assert(!wui_tk_str_is_empty(long_msg));
        wui_tk_script_destroy(&long_bad);
    }

    /* Large float coordinates and wheel notches saturate cleanly to [INT32_MIN, INT32_MAX],
     * and a host->take_logs returning true with NULL lines is ignored without crashing. */
    {
        wui_tk_script sat_script = {0};
        assert(wui_tk_script_parse(
            WUI_TK_LIT(
                "click 1e30 -1e30\n"
                "click 2147483648 -2147483648\n"
                "wheel 10 20 1e30\n"
                "wheel 10 20 -1e30\n"
                "click-target btn.ok@1e38,0.5\n"
                "quit\n"),
            &sat_script, &err) == WUI_TK_OK);
        recorded_events sat_rec = {0};
        wui_tk_script_host sat_host = {0};
        sat_host.userdata = &sat_rec;
        sat_host.on_event = on_script_event_record;
        sat_host.resolve_target_ex = test_resolve_target_ex_cb;
        sat_host.take_logs = test_take_logs_null_lines_cb;
        wui_tk_script_runner sat_runner = {0};
        wui_tk_script_runner_init(&sat_runner, &sat_script);
        double sat_t = 0.0;
        wui_tk_script_run_status sat_st = WUI_TK_SCRIPT_RUNNING;
        for (int step = 0; step < 30 && sat_st == WUI_TK_SCRIPT_RUNNING; step++) {
            sat_st = wui_tk_script_runner_step(&sat_runner, NULL, sat_t, true, &sat_host);
            sat_t += 0.05;
        }
        assert(sat_st == WUI_TK_SCRIPT_DONE);
        assert(sat_runner.captured_log_count == 0u);
        assert(sat_rec.count == 8u);
        assert(sat_rec.items[0].data.pointer.pos.x == INT32_MAX);
        assert(sat_rec.items[0].data.pointer.pos.y == INT32_MIN);
        assert(sat_rec.items[2].data.pointer.pos.x == INT32_MAX);
        assert(sat_rec.items[2].data.pointer.pos.y == INT32_MIN);
        assert(sat_rec.items[4].data.pointer.scroll_lines == INT32_MAX);
        assert(sat_rec.items[5].data.pointer.scroll_lines == INT32_MIN);
        assert(sat_rec.items[6].data.pointer.pos.x == INT32_MAX);
        wui_tk_script_runner_destroy(&sat_runner);
        wui_tk_script_destroy(&sat_script);
    }

    /* Execute host-resolved target click + host->take_logs alongside per-runner push_log. */
    wui_tk_script run_script = {0};
    assert(wui_tk_script_parse(
        WUI_TK_LIT(
            "mark-log\n"
            "expect-no-log fatal\n"
            "click-target btn.ok 1\n"
            "expect-log host-ready 1\n"
            "expect-log pushed-line-42 1\n"
            "quit\n"),
        &run_script, &err) == WUI_TK_OK);
    wui_tk_script_runner runner = {0};
    wui_tk_script_runner_init(&runner, &run_script);
    assert(wui_tk_script_runner_push_log(&runner, WUI_TK_LIT("fatal before mark")) == WUI_TK_OK);

    host_log_source log_src = { .pending = NULL };
    wui_tk_script_host host = {0};
    host.userdata = &log_src;
    host.resolve_target_ex = test_resolve_target_ex_cb;
    host.take_logs = test_take_logs_cb;

    double t = 0.0;
    wui_tk_script_run_status st = WUI_TK_SCRIPT_RUNNING;
    for (int step = 0; step < 30 && st == WUI_TK_SCRIPT_RUNNING; step++) {
        if (step == 3) {
            log_src.pending = "host-ready";
            assert(wui_tk_script_runner_push_log(&runner, WUI_TK_LIT("pushed-line-42")) == WUI_TK_OK);
        }
        st = wui_tk_script_runner_step(&runner, NULL, t, true, &host);
        t += 0.05;
    }
    assert(st == WUI_TK_SCRIPT_DONE);
    assert(runner.clicks == 1u);
    wui_tk_script_runner_destroy(&runner);
    wui_tk_script_destroy(&run_script);
}

typedef struct replay_probe {
    int ok_clicks;
    int overlay_clicks;
    int disabled_clicks;
    int right_menu_count;
    int pointer_presses;
    int pointer_motions;
    int pointer_releases;
    int key_presses;
    int key_releases;
    int drop_events;
    wui_tk_vec2i last_press_pos;
    wui_tk_vec2i last_motion_pos;
    wui_tk_vec2i last_release_pos;
    uint32_t last_press_mods;
    uint32_t last_key_mods;
    wui_tk_ui_key last_key;
    uint32_t last_codepoint;
    char dropped[256];
} replay_probe;

static bool replay_on_action(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    replay_probe *p = (replay_probe *)userdata;
    if (action->kind == WUI_TK_ACTION_ACTIVATE) {
        if (action->id == 1) p->ok_clicks++;
        else if (action->id == 2) p->overlay_clicks++;
        else if (action->id == 3) p->disabled_clicks++;
        return true;
    }
    if (action->kind == WUI_TK_ACTION_MENU) {
        (void)source;
        p->right_menu_count++;
        return true;
    }
    return false;
}

static bool replay_on_root_event(wui_tk_widget *widget, const wui_tk_ui_event *event, void *userdata) {
    (void)widget;
    replay_probe *p = (replay_probe *)userdata;
    if (event->kind == WUI_TK_EVENT_DROP_FILES) {
        p->drop_events++;
        size_t n = event->data.text.len;
        if (n >= sizeof(p->dropped)) n = sizeof(p->dropped) - 1u;
        if (n > 0u && event->data.text.data) {
            memcpy(p->dropped, event->data.text.data, n);
        }
        p->dropped[n] = '\0';
        return true;
    }
    if (event->kind == WUI_TK_EVENT_KEY) {
        if (event->data.key.action == WUI_TK_UI_KEY_PRESS) {
            p->key_presses++;
            p->last_key = (wui_tk_ui_key)event->data.key.key;
            p->last_codepoint = event->data.key.text;
            p->last_key_mods = event->data.key.mods;
        } else if (event->data.key.action == WUI_TK_UI_KEY_RELEASE) {
            p->key_releases++;
        }
        return false;
    }
    return false;
}

static bool replay_on_probe_box_event(
    wui_tk_widget *widget,
    const wui_tk_ui_event *event,
    void *userdata) {
    replay_probe *p = (replay_probe *)userdata;
    if (event->kind != WUI_TK_EVENT_POINTER) {
        return false;
    }
    const wui_tk_pointer_event *pe = &event->data.pointer;
    if (pe->kind == WUI_TK_POINTER_PRESS) {
        p->pointer_presses++;
        p->last_press_pos = pe->pos;
        p->last_press_mods = pe->mods;
        wui_tk_widget_capture_pointer(widget);
        return true;
    }
    if (pe->kind == WUI_TK_POINTER_MOTION) {
        p->pointer_motions++;
        p->last_motion_pos = pe->pos;
        return true;
    }
    if (pe->kind == WUI_TK_POINTER_RELEASE) {
        p->pointer_releases++;
        p->last_release_pos = pe->pos;
        wui_tk_widget_release_pointer(widget);
        return true;
    }
    return false;
}

static wui_tk_script_run_status run_script_to_completion(
    wui_tk_script_runner *runner,
    wui_tk_surface *surface,
    const wui_tk_script_host *host,
    double start_t,
    double step_dt,
    int max_steps) {
    double t = start_t;
    wui_tk_script_run_status st = WUI_TK_SCRIPT_RUNNING;
    for (int i = 0; i < max_steps && st == WUI_TK_SCRIPT_RUNNING; i++) {
        st = wui_tk_script_runner_step(runner, surface, t, true, host);
        t += step_dt;
    }
    return st;
}

static void test_input_script_retained_surface_replay(void) {
    wui_tk_look look = {0};
    wui_tk_metrics metrics = wui_tk_metrics_default(1.0f);
    assert(wui_tk_look_init(&look, WUI_TK_THEME_DARK, &metrics) == WUI_TK_OK);

    wui_tk_css_sheet extra = {0};
    assert(wui_tk_css_parse(&extra, WUI_TK_LIT(
        "#probe_box { width: 200px; height: 80px; }\n"
        "#scroll_area { width: 200px; height: 60px; }\n"
        "#tall_content { width: 180px; height: 320px; }\n")) == WUI_TK_OK);

    replay_probe probe = {0};
    wui_tk_button *ok_btn = NULL;
    wui_tk_button *disabled_btn = NULL;
    wui_tk_input *text_input = NULL;
    wui_tk_scrollview *scroll_view = NULL;
    wui_tk_widget *probe_box_w = NULL;
    wui_tk_widget *delayed_w = NULL;

    wui_tk_node_desc tall_child = {0};
    tall_child.kind = WUI_TK_NODE_LABEL;
    tall_child.key = WUI_TK_LIT("tall_lbl");
    tall_child.id_name = WUI_TK_LIT("tall_content");
    tall_child.props.label.text = WUI_TK_LIT("Scrollable content");

    wui_tk_node_desc children[6];
    memset(children, 0, sizeof(children));

    /* 0: Enabled button with debug_key, style_id, and accessible name ("Save") */
    children[0].kind = WUI_TK_NODE_BUTTON;
    children[0].key = WUI_TK_LIT("shared_btn");
    children[0].id_name = WUI_TK_LIT("save_id");
    children[0].class_name = WUI_TK_LIT("primary");
    children[0].action_id = 1;
    children[0].on_action = replay_on_action;
    children[0].action_userdata = &probe;
    children[0].props.button.text = WUI_TK_LIT("Save");
    children[0].bind.button = &ok_btn;

    /* 1: Disabled button */
    children[1].kind = WUI_TK_NODE_BUTTON;
    children[1].key = WUI_TK_LIT("disabled_btn");
    children[1].action_id = 3;
    children[1].on_action = replay_on_action;
    children[1].action_userdata = &probe;
    children[1].props.button.text = WUI_TK_LIT("Locked");
    children[1].props.button.disabled = 1u;
    children[1].bind.button = &disabled_btn;

    /* 2: Text input for doubleclick, rightclick, type, and key editing */
    children[2].kind = WUI_TK_NODE_INPUT;
    children[2].key = WUI_TK_LIT("name_input");
    children[2].on_action = replay_on_action;
    children[2].action_userdata = &probe;
    children[2].props.input.text = WUI_TK_LIT("alpha beta");
    children[2].props.input.accessible_name = WUI_TK_LIT("ProjectTitle");
    children[2].bind.input = &text_input;

    /* 3: Interactive probe box for @fx,fy, drag, hold, alt, release, hover */
    children[3].kind = WUI_TK_NODE_ROW;
    children[3].key = WUI_TK_LIT("probe_box");
    children[3].id_name = WUI_TK_LIT("probe_box");
    children[3].on_event = replay_on_probe_box_event;
    children[3].event_userdata = &probe;
    children[3].bind_widget = &probe_box_w;

    /* 4: Scrollview for wheel-target */
    children[4].kind = WUI_TK_NODE_SCROLLVIEW;
    children[4].key = WUI_TK_LIT("scroll_area");
    children[4].id_name = WUI_TK_LIT("scroll_area");
    children[4].props.scrollview.scroll_step = 24;
    children[4].children = &tall_child;
    children[4].child_count = 1u;
    children[4].bind.scrollview = &scroll_view;

    /* 5: Initially hidden button for wait-target */
    children[5].kind = WUI_TK_NODE_BUTTON;
    children[5].key = WUI_TK_LIT("delayed_btn");
    children[5].action_id = 1;
    children[5].on_action = replay_on_action;
    children[5].action_userdata = &probe;
    children[5].props.button.text = WUI_TK_LIT("Delayed");
    children[5].bind_widget = &delayed_w;

    wui_tk_node_desc root_desc = {0};
    root_desc.kind = WUI_TK_NODE_COLUMN;
    root_desc.key = WUI_TK_LIT("root");
    root_desc.children = children;
    root_desc.child_count = 6u;
    root_desc.on_event = replay_on_root_event;
    root_desc.event_userdata = &probe;

    struct wui_tk_view *view = wui_tk_view_mount(&root_desc, NULL);
    assert(view && ok_btn && disabled_btn && text_input && scroll_view && probe_box_w && delayed_w);
    wui_tk_widget_set_hidden(delayed_w, true);

    wui_tk_surface *surface = wui_tk_surface_create(NULL);
    assert(surface != NULL);
    wui_tk_surface_set_sheet(surface, wui_tk_look_sheet(&look));
    wui_tk_surface_set_overlay_sheet(surface, &extra);
    wui_tk_surface_set_theme(surface, wui_tk_look_palette(&look), &metrics);
    wui_tk_surface_resize(surface, wui_tk_vec2i_make(640, 480));
    assert(wui_tk_surface_set_root(surface, wui_tk_view_root(view)));

    /* 1. Target resolution by debug_key, style_id, accessible.name, and #/./@// selectors. */
    wui_tk_script s1 = {0};
    assert(wui_tk_script_parse(WUI_TK_LIT(
        "click-target shared_btn\n"
        "click-target save_id\n"
        "click-target Save\n"
        "click-target #save_id\n"
        "click-target .primary\n"
        "click-target @shared_btn\n"
        "click-target /0\n"), &s1, NULL) == WUI_TK_OK);
    wui_tk_script_runner r1 = {0};
    wui_tk_script_runner_init(&r1, &s1);
    assert(run_script_to_completion(&r1, surface, NULL, 0.0, 0.02, 40) == WUI_TK_SCRIPT_DONE);
    assert(probe.ok_clicks == 7 && r1.clicks == 7u);
    wui_tk_script_runner_destroy(&r1);
    wui_tk_script_destroy(&s1);

    /* 2. Overlay priority over root: overlay button shares debug_key "shared_btn". */
    wui_tk_button overlay_btn = {0};
    wui_tk_button_init(&overlay_btn);
    assert(wui_tk_button_set_text(&overlay_btn, "OverlaySave") == WUI_TK_OK);
    wui_tk_button_set_action_id(&overlay_btn, 2);
    wui_tk_widget_set_debug_key(&overlay_btn.widget, "shared_btn");
    wui_tk_widget_set_action_handler(&overlay_btn.widget, replay_on_action, &probe);
    wui_tk_widget_set_fixed_size(&overlay_btn.widget, wui_tk_vec2i_make(120, 32));
    wui_tk_placement ov_place = {0};
    ov_place.kind = WUI_TK_PLACE_AT;
    ov_place.anchor = wui_tk_rect2i_make(360, 40, 120, 32);
    wui_tk_widget_set_placement(&overlay_btn.widget, ov_place);
    assert(wui_tk_surface_add_overlay(surface, &overlay_btn.widget));

    wui_tk_script s_ov = {0};
    assert(wui_tk_script_parse(WUI_TK_LIT(
        "click-target shared_btn\n"
        "click-target ~0\n"), &s_ov, NULL) == WUI_TK_OK);
    wui_tk_script_runner r_ov = {0};
    wui_tk_script_runner_init(&r_ov, &s_ov);
    assert(run_script_to_completion(&r_ov, surface, NULL, 1.0, 0.02, 20) == WUI_TK_SCRIPT_DONE);
    assert(probe.overlay_clicks == 2 && probe.ok_clicks == 7);
    wui_tk_script_runner_destroy(&r_ov);
    wui_tk_script_destroy(&s_ov);

    assert(wui_tk_surface_remove_overlay(surface, &overlay_btn.widget));
    wui_tk_widget_destroy(&overlay_btn.widget);

    wui_tk_script s_root_after = {0};
    assert(wui_tk_script_parse(WUI_TK_LIT("click-target shared_btn\n"), &s_root_after, NULL) == WUI_TK_OK);
    wui_tk_script_runner r_root_after = {0};
    wui_tk_script_runner_init(&r_root_after, &s_root_after);
    assert(run_script_to_completion(&r_root_after, surface, NULL, 1.5, 0.02, 10) == WUI_TK_SCRIPT_DONE);
    assert(probe.ok_clicks == 8);
    wui_tk_script_runner_destroy(&r_root_after);
    wui_tk_script_destroy(&s_root_after);

    /* 3. Disabled target rejection: times out and never activates disabled_btn. */
    wui_tk_script s_dis = {0};
    assert(wui_tk_script_parse(WUI_TK_LIT("click-target disabled_btn 0.1\n"), &s_dis, NULL) == WUI_TK_OK);
    recorded_events fail_rec = {0};
    wui_tk_script_host fail_host = {0};
    fail_host.userdata = &fail_rec;
    fail_host.on_failure = on_script_failure_record;
    wui_tk_script_runner r_dis = {0};
    wui_tk_script_runner_init(&r_dis, &s_dis);
    assert(run_script_to_completion(&r_dis, surface, &fail_host, 2.0, 0.05, 10) == WUI_TK_SCRIPT_FAILED);
    assert(probe.disabled_clicks == 0);
    assert(r_dis.failed == 1u && r_dis.failure_line == 1);
    assert(!wui_tk_str_is_empty(r_dis.failure_reason));
    assert(fail_rec.failure_count == 1 && fail_rec.last_failure_line == 1);
    wui_tk_script_runner_destroy(&r_dis);
    wui_tk_script_destroy(&s_dis);

    /* 4. doubleclick-target on wui_tk_input selects word even with slow 0.6s steps
     * and preserves monotonic timestamps across all four pointer events,
     * followed by type, key editing, and rightclick-target context menu. */
    recorded_events dbl_rec = {0};
    wui_tk_script_host dbl_host = {0};
    dbl_host.userdata = &dbl_rec;
    dbl_host.on_event = on_script_event_record;
    wui_tk_script s_inp = {0};
    assert(wui_tk_script_parse(WUI_TK_LIT(
        "doubleclick-target ProjectTitle@0.05,0.5\n"), &s_inp, NULL) == WUI_TK_OK);
    wui_tk_script_runner r_inp = {0};
    wui_tk_script_runner_init(&r_inp, &s_inp);
    /* Step by 0.6s (> 400ms fallback interval) to verify clamping keeps double-click intact. */
    assert(run_script_to_completion(&r_inp, surface, &dbl_host, 3.0, 0.6, 10) == WUI_TK_SCRIPT_DONE);
    assert(dbl_rec.count == 4u);
    assert(dbl_rec.items[0].kind == WUI_TK_EVENT_POINTER &&
           dbl_rec.items[0].data.pointer.kind == WUI_TK_POINTER_PRESS);
    assert(dbl_rec.items[1].kind == WUI_TK_EVENT_POINTER &&
           dbl_rec.items[1].data.pointer.kind == WUI_TK_POINTER_RELEASE);
    assert(dbl_rec.items[2].kind == WUI_TK_EVENT_POINTER &&
           dbl_rec.items[2].data.pointer.kind == WUI_TK_POINTER_PRESS);
    assert(dbl_rec.items[3].kind == WUI_TK_EVENT_POINTER &&
           dbl_rec.items[3].data.pointer.kind == WUI_TK_POINTER_RELEASE);
    assert(dbl_rec.items[0].time_ms <= dbl_rec.items[1].time_ms);
    assert(dbl_rec.items[1].time_ms <= dbl_rec.items[2].time_ms);
    assert(dbl_rec.items[2].time_ms <= dbl_rec.items[3].time_ms);
    assert(dbl_rec.items[2].time_ms - dbl_rec.items[0].time_ms <=
           (uint64_t)wui_tk_surface_double_click_interval_ms(surface));
    size_t sel_start = 0u, sel_end = 0u;
    assert(wui_tk_input_selection(text_input, &sel_start, &sel_end));
    assert(sel_start == 0u && sel_end == 5u);
    assert(dbl_rec.items[0].data.pointer.clicks == 1u &&
           dbl_rec.items[1].data.pointer.clicks == 1u &&
           dbl_rec.items[2].data.pointer.clicks == 2u &&
           dbl_rec.items[3].data.pointer.clicks == 2u);
    wui_tk_script_runner_destroy(&r_inp);
    wui_tk_script_destroy(&s_inp);

    /* 4b. tripleclick-target on wui_tk_input selects the full line even with slow 0.6s steps. */
    recorded_events tri_rec = {0};
    wui_tk_script_host tri_host = {0};
    tri_host.userdata = &tri_rec;
    tri_host.on_event = on_script_event_record;
    wui_tk_script s_tri = {0};
    assert(wui_tk_script_parse(WUI_TK_LIT(
        "tripleclick-target ProjectTitle@0.05,0.5\n"), &s_tri, NULL) == WUI_TK_OK);
    wui_tk_script_runner r_tri = {0};
    wui_tk_script_runner_init(&r_tri, &s_tri);
    assert(run_script_to_completion(&r_tri, surface, &tri_host, 4.0, 0.6, 12) == WUI_TK_SCRIPT_DONE);
    assert(tri_rec.count == 6u);
    for (size_t i = 0u; i < 6u; i++) {
        assert(tri_rec.items[i].kind == WUI_TK_EVENT_POINTER);
        assert(tri_rec.items[i].data.pointer.kind ==
               ((i % 2u == 0u) ? (uint32_t)WUI_TK_POINTER_PRESS : (uint32_t)WUI_TK_POINTER_RELEASE));
        assert(tri_rec.items[i].data.pointer.clicks == (uint8_t)(i / 2u + 1u));
        if (i > 0u) {
            assert(tri_rec.items[i - 1u].time_ms <= tri_rec.items[i].time_ms);
        }
    }
    uint64_t surface_interval = (uint64_t)wui_tk_surface_double_click_interval_ms(surface);
    assert(tri_rec.items[2].time_ms - tri_rec.items[0].time_ms <= surface_interval);
    assert(tri_rec.items[4].time_ms - tri_rec.items[2].time_ms <= surface_interval);
    assert(wui_tk_input_selection(text_input, &sel_start, &sel_end));
    assert(sel_start == 0u && sel_end == strlen("alpha beta"));
    wui_tk_script_runner_destroy(&r_tri);
    wui_tk_script_destroy(&s_tri);

    /* Restore word selection on input before the subsequent edit sequence. */
    wui_tk_script s_reselect = {0};
    assert(wui_tk_script_parse(WUI_TK_LIT(
        "doubleclick-target ProjectTitle@0.05,0.5\n"), &s_reselect, NULL) == WUI_TK_OK);
    wui_tk_script_runner r_reselect = {0};
    wui_tk_script_runner_init(&r_reselect, &s_reselect);
    assert(run_script_to_completion(&r_reselect, surface, NULL, 5.5, 0.02, 10) == WUI_TK_SCRIPT_DONE);
    assert(wui_tk_input_selection(text_input, &sel_start, &sel_end));
    assert(sel_start == 0u && sel_end == 5u);
    wui_tk_script_runner_destroy(&r_reselect);
    wui_tk_script_destroy(&s_reselect);

    /* 4c. tripleclick / quadclick / tripleclick-target / quadclick-target on multi-line label. */
    {
        static const char ml_text[] = "first line\nsecond line\nthird line";
        wui_tk_surface ml_surface = {0};
        wui_tk_label ml_label = {0};
        wui_tk_label_init(&ml_label);
        assert(wui_tk_label_set_text(&ml_label, ml_text) == WUI_TK_OK);
        wui_tk_label_set_selectable(&ml_label, true);
        wui_tk_widget_set_debug_key(wui_tk_label_widget(&ml_label), "ml_lbl");
        wui_tk_surface_init(&ml_surface, NULL, NULL);
        wui_tk_surface_set_scale(&ml_surface, (wui_tk_css_scale_ctx){
            .dpi_scale = 1.0f, .cell_w = 8.0f, .cell_h = 16.0f,
        });
        assert(wui_tk_surface_set_root(&ml_surface, wui_tk_label_widget(&ml_label)));
        wui_tk_surface_resize(&ml_surface, wui_tk_vec2i_make(240, 64));
        wui_tk_surface_prepare(&ml_surface);

        recorded_events ml_rec = {0};
        wui_tk_script_host ml_host = {0};
        ml_host.userdata = &ml_rec;
        ml_host.on_event = on_script_event_record;

        wui_tk_script s_ml_tri = {0};
        assert(wui_tk_script_parse(WUI_TK_LIT("tripleclick 16 24\n"), &s_ml_tri, NULL) == WUI_TK_OK);
        wui_tk_script_runner r_ml_tri = {0};
        wui_tk_script_runner_init(&r_ml_tri, &s_ml_tri);
        assert(run_script_to_completion(&r_ml_tri, &ml_surface, &ml_host, 1.0, 0.6, 12) == WUI_TK_SCRIPT_DONE);
        assert(ml_rec.count == 6u);
        assert(wui_tk_label_selection(&ml_label, &sel_start, &sel_end));
        assert(sel_start == 11u && sel_end == 23u);
        assert(memcmp(ml_text + sel_start, "second line\n", 12u) == 0);
        wui_tk_script_runner_destroy(&r_ml_tri);
        wui_tk_script_destroy(&s_ml_tri);

        memset(&ml_rec, 0, sizeof(ml_rec));
        wui_tk_script s_ml_quad = {0};
        assert(wui_tk_script_parse(WUI_TK_LIT("quadclick 16 24\n"), &s_ml_quad, NULL) == WUI_TK_OK);
        wui_tk_script_runner r_ml_quad = {0};
        wui_tk_script_runner_init(&r_ml_quad, &s_ml_quad);
        assert(run_script_to_completion(&r_ml_quad, &ml_surface, &ml_host, 5.0, 0.6, 16) == WUI_TK_SCRIPT_DONE);
        assert(ml_rec.count == 8u);
        uint64_t ml_interval = (uint64_t)wui_tk_surface_double_click_interval_ms(&ml_surface);
        for (size_t i = 0u; i < 8u; i++) {
            assert(ml_rec.items[i].kind == WUI_TK_EVENT_POINTER);
            assert(ml_rec.items[i].data.pointer.clicks == (uint8_t)(i / 2u + 1u));
            if (i > 0u) {
                assert(ml_rec.items[i - 1u].time_ms <= ml_rec.items[i].time_ms);
            }
        }
        assert(ml_rec.items[2].time_ms - ml_rec.items[0].time_ms <= ml_interval);
        assert(ml_rec.items[4].time_ms - ml_rec.items[2].time_ms <= ml_interval);
        assert(ml_rec.items[6].time_ms - ml_rec.items[4].time_ms <= ml_interval);
        assert(wui_tk_label_selection(&ml_label, &sel_start, &sel_end));
        assert(sel_start == 0u && sel_end == strlen(ml_text));
        wui_tk_script_runner_destroy(&r_ml_quad);
        wui_tk_script_destroy(&s_ml_quad);

        wui_tk_label_clear_selection(&ml_label);
        wui_tk_script s_ml_qtgt = {0};
        assert(wui_tk_script_parse(WUI_TK_LIT("quadclick-target ml_lbl@0.1,0.4\n"), &s_ml_qtgt, NULL) == WUI_TK_OK);
        wui_tk_script_runner r_ml_qtgt = {0};
        wui_tk_script_runner_init(&r_ml_qtgt, &s_ml_qtgt);
        assert(run_script_to_completion(&r_ml_qtgt, &ml_surface, NULL, 10.0, 0.6, 16) == WUI_TK_SCRIPT_DONE);
        assert(wui_tk_label_selection(&ml_label, &sel_start, &sel_end));
        assert(sel_start == 0u && sel_end == strlen(ml_text));
        wui_tk_script_runner_destroy(&r_ml_qtgt);
        wui_tk_script_destroy(&s_ml_qtgt);

        wui_tk_surface_set_root(&ml_surface, NULL);
        wui_tk_surface_destroy(&ml_surface);
        wui_tk_widget_destroy(wui_tk_label_widget(&ml_label));
    }

    wui_tk_script s_edit = {0};
    assert(wui_tk_script_parse(WUI_TK_LIT(
        "type gamma\n"
        "key end\n"
        "key backspace\n"
        "type !\n"
        "key right\n"
        "key up\n"
        "key down\n"
        "key f5\n"
        "rightclick-target name_input\n"), &s_edit, NULL) == WUI_TK_OK);
    wui_tk_script_runner r_edit = {0};
    wui_tk_script_runner_init(&r_edit, &s_edit);
    assert(run_script_to_completion(&r_edit, surface, NULL, 6.0, 0.02, 30) == WUI_TK_SCRIPT_DONE);
    assert(strcmp(wui_tk_input_text(text_input), "gamma bet!") == 0);
    assert(probe.right_menu_count == 1);
    assert(probe.key_presses >= 3 && probe.last_key == WUI_TK_UI_KEY_F5);
    wui_tk_script_runner_destroy(&r_edit);
    wui_tk_script_destroy(&s_edit);

    /* 5. @fx,fy offset, drag-target (normal + hold alt + release), and hover-target. */
    wui_tk_surface_prepare(surface);
    wui_tk_rect2i pb = wui_tk_widget_bounds(probe_box_w);
    assert(!wui_tk_rect2i_is_empty(pb));

    wui_tk_script s_drag = {0};
    assert(wui_tk_script_parse(WUI_TK_LIT(
        "hover-target @probe_box@0.75,0.25\n"
        "drag-target probe_box@0.25,0.75 probe_box@0.8,0.5 hold alt\n"
        "release\n"), &s_drag, NULL) == WUI_TK_OK);
    wui_tk_script_runner r_drag = {0};
    wui_tk_script_runner_init(&r_drag, &s_drag);
    assert(run_script_to_completion(&r_drag, surface, NULL, 7.0, 0.02, 20) == WUI_TK_SCRIPT_DONE);
    assert(r_drag.drags == 1u);
    assert(probe.pointer_presses == 1 && probe.pointer_motions == 2 && probe.pointer_releases == 1);
    assert(probe.last_press_mods == WUI_TK_UI_MOD_ALT);
    assert(probe.last_press_pos.x == (int32_t)floorf((float)pb.x + (float)pb.width * 0.25f));
    assert(probe.last_press_pos.y == (int32_t)floorf((float)pb.y + (float)pb.height * 0.75f));
    assert(probe.last_motion_pos.x == (int32_t)floorf((float)pb.x + (float)pb.width * 0.8f));
    assert(probe.last_motion_pos.y == (int32_t)floorf((float)pb.y + (float)pb.height * 0.5f));
    assert(probe.last_release_pos.x == probe.last_motion_pos.x);
    wui_tk_script_runner_destroy(&r_drag);
    wui_tk_script_destroy(&s_drag);

    /* 6. wheel-target scrolls wui_tk_scrollview and populates scroll_delta + scroll_lines. */
    recorded_events wheel_rec = {0};
    wui_tk_script_host wheel_host = {0};
    wheel_host.userdata = &wheel_rec;
    wheel_host.on_event = on_script_event_record;
    wui_tk_script s_wheel = {0};
    assert(wui_tk_script_parse(WUI_TK_LIT("wheel-target scroll_area -2.5\n"), &s_wheel, NULL) == WUI_TK_OK);
    wui_tk_script_runner r_wheel = {0};
    wui_tk_script_runner_init(&r_wheel, &s_wheel);
    assert(wui_tk_scrollview_offset(scroll_view) == 0);
    assert(run_script_to_completion(&r_wheel, surface, &wheel_host, 8.0, 0.02, 10) == WUI_TK_SCRIPT_DONE);
    assert(r_wheel.wheels == 1u);
    assert(wui_tk_scrollview_offset(scroll_view) > 0);
    assert(wheel_rec.count == 1u);
    assert(wheel_rec.items[0].data.pointer.kind == WUI_TK_POINTER_SCROLL);
    assert(fabsf(wheel_rec.items[0].data.pointer.scroll_delta - (-2.5f)) < 1e-4f);
    assert(wheel_rec.items[0].data.pointer.scroll_lines == -3);
    wui_tk_script_runner_destroy(&r_wheel);
    wui_tk_script_destroy(&s_wheel);

    /* 7. wait-target waits until delayed_btn becomes visible, then clicks it. */
    wui_tk_script s_wait = {0};
    assert(wui_tk_script_parse(WUI_TK_LIT(
        "wait-target delayed_btn 2\n"
        "click-target delayed_btn 1\n"), &s_wait, NULL) == WUI_TK_OK);
    wui_tk_script_runner r_wait = {0};
    wui_tk_script_runner_init(&r_wait, &s_wait);
    assert(wui_tk_script_runner_step(&r_wait, surface, 9.0, true, NULL) == WUI_TK_SCRIPT_RUNNING);
    assert(r_wait.next_index == 0u);
    wui_tk_widget_set_hidden(delayed_w, false);
    assert(run_script_to_completion(&r_wait, surface, NULL, 9.05, 0.02, 10) == WUI_TK_SCRIPT_DONE);
    assert(probe.ok_clicks == 9);
    wui_tk_script_runner_destroy(&r_wait);
    wui_tk_script_destroy(&s_wait);

    /* 8. drop dispatches WUI_TK_EVENT_DROP_FILES with '\n'-joined paths when on_drop_files is NULL,
     * and invokes host->on_drop_files when provided. */
    wui_tk_script s_drop = {0};
    assert(wui_tk_script_parse(WUI_TK_LIT("drop /a/one.txt /b/two.txt\n"), &s_drop, NULL) == WUI_TK_OK);
    wui_tk_script_runner r_drop_surf = {0};
    wui_tk_script_runner_init(&r_drop_surf, &s_drop);
    assert(run_script_to_completion(&r_drop_surf, surface, NULL, 10.0, 0.02, 5) == WUI_TK_SCRIPT_DONE);
    assert(probe.drop_events == 1);
    assert(strcmp(probe.dropped, "/a/one.txt\n/b/two.txt") == 0);
    wui_tk_script_runner_destroy(&r_drop_surf);

    recorded_events drop_cb_rec = {0};
    wui_tk_script_host drop_host = {0};
    drop_host.userdata = &drop_cb_rec;
    drop_host.on_drop_files = on_script_drop_cb_record;
    wui_tk_script_runner r_drop_cb = {0};
    wui_tk_script_runner_init(&r_drop_cb, &s_drop);
    assert(run_script_to_completion(&r_drop_cb, surface, &drop_host, 10.5, 0.02, 5) == WUI_TK_SCRIPT_DONE);
    assert(drop_cb_rec.drop_cb_count == 1 && drop_cb_rec.drop_cb_paths == 2u);
    assert(probe.drop_events == 1);
    wui_tk_script_runner_destroy(&r_drop_cb);
    wui_tk_script_destroy(&s_drop);

    /* 9. Per-runner log isolation: two runners hold independent log buffers. */
    wui_tk_script s_log_a = {0};
    wui_tk_script s_log_b = {0};
    assert(wui_tk_script_parse(WUI_TK_LIT("mark-log\nexpect-log job-77 0.2\n"), &s_log_a, NULL) == WUI_TK_OK);
    assert(wui_tk_script_parse(WUI_TK_LIT("mark-log\nexpect-no-log job-77\n"), &s_log_b, NULL) == WUI_TK_OK);
    wui_tk_script_runner ra = {0};
    wui_tk_script_runner rb = {0};
    wui_tk_script_runner_init(&ra, &s_log_a);
    wui_tk_script_runner_init(&rb, &s_log_b);
    assert(wui_tk_script_runner_step(&ra, surface, 0.0, true, NULL) == WUI_TK_SCRIPT_RUNNING);
    assert(wui_tk_script_runner_step(&rb, surface, 0.0, true, NULL) == WUI_TK_SCRIPT_RUNNING);
    assert(wui_tk_script_runner_push_log(&ra, WUI_TK_LIT("worker job-77 done")) == WUI_TK_OK);
    assert(wui_tk_script_runner_step(&ra, surface, 0.05, true, NULL) == WUI_TK_SCRIPT_DONE);
    assert(wui_tk_script_runner_step(&rb, surface, 0.05, true, NULL) == WUI_TK_SCRIPT_DONE);
    wui_tk_script_runner_destroy(&ra);
    wui_tk_script_runner_destroy(&rb);

    /* Verify expect-no-log fails when matching log is pushed after mark-log. */
    wui_tk_script_runner rb_fail = {0};
    wui_tk_script_runner_init(&rb_fail, &s_log_b);
    assert(wui_tk_script_runner_step(&rb_fail, surface, 0.0, true, NULL) == WUI_TK_SCRIPT_RUNNING);
    assert(wui_tk_script_runner_push_log(&rb_fail, WUI_TK_LIT("job-77 failed")) == WUI_TK_OK);
    assert(wui_tk_script_runner_step(&rb_fail, surface, 0.05, true, NULL) == WUI_TK_SCRIPT_FAILED);
    wui_tk_script_runner_destroy(&rb_fail);
    wui_tk_script_destroy(&s_log_a);
    wui_tk_script_destroy(&s_log_b);

#if !defined(_WIN32)
    /* POSIX builds support ERE regular expressions plus \d/\s shorthands. */
    wui_tk_script s_rx = {0};
    assert(wui_tk_script_parse(WUI_TK_LIT("mark-log\nexpect-log worker\\s+job-\\d+ 0.2\n"), &s_rx, NULL) == WUI_TK_OK);
    wui_tk_script_runner r_rx = {0};
    wui_tk_script_runner_init(&r_rx, &s_rx);
    assert(wui_tk_script_runner_step(&r_rx, surface, 0.0, true, NULL) == WUI_TK_SCRIPT_RUNNING);
    assert(wui_tk_script_runner_push_log(&r_rx, WUI_TK_LIT("worker job-404 ok")) == WUI_TK_OK);
    assert(wui_tk_script_runner_step(&r_rx, surface, 0.05, true, NULL) == WUI_TK_SCRIPT_DONE);
    wui_tk_script_runner_destroy(&r_rx);
    wui_tk_script_destroy(&s_rx);
#endif

    wui_tk_surface_destroy(surface);
    wui_tk_view_destroy(view);
    wui_tk_css_sheet_destroy(&extra);
    wui_tk_look_destroy(&look);
}

static void test_host_sdl3_pacer_and_yasl_stub(void) {
    wui_tk_resize_pacer pacer = {0};
    uint64_t period = 16666666ull;
    wui_tk_resize_timing timing = {0};
    timing.presented_ns = 1000000000ull;
    timing.period_ns = period;
    assert(wui_tk_resize_timing_is_fresh(timing, 1020000000ull));
    assert(!wui_tk_resize_timing_is_fresh(timing, 1400000000ull));
    assert(wui_tk_resize_pacer_has_budget(&pacer, period));
    assert(wui_tk_resize_pacer_can_schedule(&pacer));

    uint64_t target = 0u;
    assert(!wui_tk_resize_pacer_begin_frame(&pacer, 1005000000ull, &target));
    wui_tk_resize_pacer_record_cost(&pacer, 1000000ull);
    wui_tk_resize_pacer_update(&pacer, 1006000000ull, timing, true, true);
    wui_tk_resize_pacer_begin_frame(&pacer, 1007000000ull, &target);
    wui_tk_resize_pacer_update(&pacer, 1008000000ull, timing, true, true);
    assert(wui_tk_resize_pacer_wait_ms(&pacer, 1008000000ull) >= 0);

    /* Three missed refreshes exhaust probe cutoff attempts cleanly. */
    for (int i = 0; i < 4; i++) {
        wui_tk_resize_pacer_note_missed_refresh(&pacer);
    }
    assert(!wui_tk_resize_pacer_can_schedule(&pacer));
    wui_tk_resize_pacer_reset(&pacer);
    assert(wui_tk_resize_pacer_can_schedule(&pacer));

    assert(!wui_tk_host_sdl3_consume_wake_event(NULL));
}

#ifdef WUI_TK_ENABLE_SDL3
static void test_host_sdl3_translate_ui_event(void) {
    wui_tk_ui_event out;
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));

    /* NULL arguments and unmapped event types return false. */
    assert(!wui_tk_host_sdl3_translate_ui_event(NULL, &out));
    assert(!wui_tk_host_sdl3_translate_ui_event(&ev, NULL));
    assert(!wui_tk_host_sdl3_translate_ui_event(NULL, NULL));

    ev.type = SDL_EVENT_QUIT;
    assert(!wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    ev.type = SDL_EVENT_USER;
    assert(!wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    ev.type = SDL_EVENT_WINDOW_MOUSE_LEAVE;
    assert(!wui_tk_host_sdl3_translate_ui_event(&ev, &out));

    /* Pointer motion translates coordinates, nanosecond timestamp, and clears stale output. */
    memset(&out, 0xAA, sizeof(out));
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_MOUSE_MOTION;
    ev.common.timestamp = 123456789000ull;
    ev.motion.x = 42.5f;
    ev.motion.y = -17.25f;
    assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    assert(out.time_ms == 123456ull);
    assert(out.kind == WUI_TK_EVENT_POINTER);
    assert(out.data.pointer.kind == WUI_TK_POINTER_MOTION);
    assert(out.data.pointer.pos.x == 42 && out.data.pointer.pos.y == -17);
    assert(out.data.pointer.button == 0u && out.data.pointer.mods == 0u);

    /* Mouse buttons: primary, middle, secondary mapping and unmapped extra buttons. */
    static const struct {
        Uint8 sdl_btn;
        Uint32 sdl_type;
        uint32_t want_kind;
        uint32_t want_btn;
    } button_cases[] = {
        { SDL_BUTTON_LEFT, SDL_EVENT_MOUSE_BUTTON_DOWN, WUI_TK_POINTER_PRESS, WUI_TK_POINTER_BUTTON_PRIMARY },
        { SDL_BUTTON_LEFT, SDL_EVENT_MOUSE_BUTTON_UP, WUI_TK_POINTER_RELEASE, WUI_TK_POINTER_BUTTON_PRIMARY },
        { SDL_BUTTON_MIDDLE, SDL_EVENT_MOUSE_BUTTON_DOWN, WUI_TK_POINTER_PRESS, WUI_TK_POINTER_BUTTON_MIDDLE },
        { SDL_BUTTON_MIDDLE, SDL_EVENT_MOUSE_BUTTON_UP, WUI_TK_POINTER_RELEASE, WUI_TK_POINTER_BUTTON_MIDDLE },
        { SDL_BUTTON_RIGHT, SDL_EVENT_MOUSE_BUTTON_DOWN, WUI_TK_POINTER_PRESS, WUI_TK_POINTER_BUTTON_SECONDARY },
        { SDL_BUTTON_RIGHT, SDL_EVENT_MOUSE_BUTTON_UP, WUI_TK_POINTER_RELEASE, WUI_TK_POINTER_BUTTON_SECONDARY }
    };
    assert(WUI_TK_POINTER_BUTTON_MIDDLE != WUI_TK_POINTER_BUTTON_SECONDARY);
    for (size_t i = 0u; i < sizeof(button_cases) / sizeof(button_cases[0]); i++) {
        memset(&ev, 0, sizeof(ev));
        ev.type = button_cases[i].sdl_type;
        ev.common.timestamp = (Uint64)(i + 1u) * 1000000ull;
        ev.button.button = button_cases[i].sdl_btn;
        ev.button.clicks = (Uint8)(i + 1u);
        ev.button.x = 15.0f;
        ev.button.y = 28.0f;
        assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
        assert(out.time_ms == (uint64_t)(i + 1u));
        assert(out.kind == WUI_TK_EVENT_POINTER);
        assert(out.data.pointer.kind == button_cases[i].want_kind);
        assert(out.data.pointer.button == button_cases[i].want_btn);
        assert(out.data.pointer.clicks == (uint8_t)(i + 1u));
        assert(out.data.pointer.pos.x == 15 && out.data.pointer.pos.y == 28);
    }

    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    ev.button.button = SDL_BUTTON_X1;
    assert(!wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    ev.button.button = SDL_BUTTON_X2;
    assert(!wui_tk_host_sdl3_translate_ui_event(&ev, &out));

    /* Mouse wheel translates scroll deltas and pointer position. */
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_MOUSE_WHEEL;
    ev.common.timestamp = 9000000ull;
    ev.wheel.x = -1.5f;
    ev.wheel.y = 3.25f;
    ev.wheel.mouse_x = 120.0f;
    ev.wheel.mouse_y = 85.0f;
    assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    assert(out.time_ms == 9u);
    assert(out.kind == WUI_TK_EVENT_POINTER);
    assert(out.data.pointer.kind == WUI_TK_POINTER_SCROLL);
    assert(fabsf(out.data.pointer.scroll_x - (-1.5f)) < 1e-6f);
    assert(fabsf(out.data.pointer.scroll_y - 3.25f) < 1e-6f);
    assert(out.data.pointer.pos.x == 120 && out.data.pointer.pos.y == 85);

    /* Navigation, control, KP_Enter, Menu, and F1..F12 keys. */
    static const struct {
        SDL_Keycode sdl_key;
        wui_tk_ui_key want_key;
    } key_cases[] = {
        { SDLK_LEFT, WUI_TK_UI_KEY_LEFT },
        { SDLK_RIGHT, WUI_TK_UI_KEY_RIGHT },
        { SDLK_UP, WUI_TK_UI_KEY_UP },
        { SDLK_DOWN, WUI_TK_UI_KEY_DOWN },
        { SDLK_PAGEUP, WUI_TK_UI_KEY_PAGE_UP },
        { SDLK_PAGEDOWN, WUI_TK_UI_KEY_PAGE_DOWN },
        { SDLK_HOME, WUI_TK_UI_KEY_HOME },
        { SDLK_END, WUI_TK_UI_KEY_END },
        { SDLK_BACKSPACE, WUI_TK_UI_KEY_BACKSPACE },
        { SDLK_DELETE, WUI_TK_UI_KEY_DELETE },
        { SDLK_INSERT, WUI_TK_UI_KEY_INSERT },
        { SDLK_RETURN, WUI_TK_UI_KEY_ENTER },
        { SDLK_KP_ENTER, WUI_TK_UI_KEY_ENTER },
        { SDLK_ESCAPE, WUI_TK_UI_KEY_ESCAPE },
        { SDLK_TAB, WUI_TK_UI_KEY_TAB },
        { SDLK_APPLICATION, WUI_TK_UI_KEY_MENU },
        { SDLK_F1, WUI_TK_UI_KEY_F1 },
        { SDLK_F2, WUI_TK_UI_KEY_F2 },
        { SDLK_F3, WUI_TK_UI_KEY_F3 },
        { SDLK_F4, WUI_TK_UI_KEY_F4 },
        { SDLK_F5, WUI_TK_UI_KEY_F5 },
        { SDLK_F6, WUI_TK_UI_KEY_F6 },
        { SDLK_F7, WUI_TK_UI_KEY_F7 },
        { SDLK_F8, WUI_TK_UI_KEY_F8 },
        { SDLK_F9, WUI_TK_UI_KEY_F9 },
        { SDLK_F10, WUI_TK_UI_KEY_F10 },
        { SDLK_F11, WUI_TK_UI_KEY_F11 },
        { SDLK_F12, WUI_TK_UI_KEY_F12 }
    };
    for (size_t i = 0u; i < sizeof(key_cases) / sizeof(key_cases[0]); i++) {
        memset(&ev, 0, sizeof(ev));
        ev.type = SDL_EVENT_KEY_DOWN;
        ev.key.key = key_cases[i].sdl_key;
        assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
        assert(out.kind == WUI_TK_EVENT_KEY);
        assert(out.data.key.key == (uint8_t)key_cases[i].want_key);
        assert(out.data.key.text == 0u);
    }

    /* Character keys (ASCII and Unicode) and non-character exclusions. */
    static const SDL_Keycode char_keys[] = { SDLK_SPACE, SDLK_A, (SDL_Keycode)'~', 0x00E9u };
    for (size_t i = 0u; i < sizeof(char_keys) / sizeof(char_keys[0]); i++) {
        memset(&ev, 0, sizeof(ev));
        ev.type = SDL_EVENT_KEY_DOWN;
        ev.key.key = char_keys[i];
        assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
        assert(out.kind == WUI_TK_EVENT_KEY);
        assert(out.data.key.key == (uint8_t)WUI_TK_UI_KEY_CHAR);
        assert(out.data.key.text == (uint32_t)char_keys[i]);
    }

    static const SDL_Keycode unmapped_keys[] = {
        SDLK_UNKNOWN, 1u, 31u, 0x110000u, SDLK_LSHIFT, SDLK_CAPSLOCK, (SDLK_EXTENDED_MASK | 1u)
    };
    for (size_t i = 0u; i < sizeof(unmapped_keys) / sizeof(unmapped_keys[0]); i++) {
        memset(&ev, 0, sizeof(ev));
        ev.type = SDL_EVENT_KEY_DOWN;
        ev.key.key = unmapped_keys[i];
        assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
        assert(out.kind == WUI_TK_EVENT_KEY);
        assert(out.data.key.key == (uint8_t)WUI_TK_UI_KEY_NONE);
        assert(out.data.key.text == 0u);
    }

    /* Modifiers: Shift, Alt, Ctrl, Super (left, right, combined, and ignored lock bits). */
    static const struct {
        SDL_Keymod sdl_mod;
        uint32_t want_mod;
    } mod_cases[] = {
        { SDL_KMOD_LSHIFT, WUI_TK_UI_MOD_SHIFT },
        { SDL_KMOD_RSHIFT, WUI_TK_UI_MOD_SHIFT },
        { SDL_KMOD_LALT, WUI_TK_UI_MOD_ALT },
        { SDL_KMOD_RALT, WUI_TK_UI_MOD_ALT },
        { SDL_KMOD_LCTRL, WUI_TK_UI_MOD_CTRL },
        { SDL_KMOD_RCTRL, WUI_TK_UI_MOD_CTRL },
        { SDL_KMOD_LGUI, WUI_TK_UI_MOD_SUPER },
        { SDL_KMOD_RGUI, WUI_TK_UI_MOD_SUPER },
        { SDL_KMOD_LSHIFT | SDL_KMOD_RALT | SDL_KMOD_LCTRL | SDL_KMOD_RGUI,
          WUI_TK_UI_MOD_SHIFT | WUI_TK_UI_MOD_ALT | WUI_TK_UI_MOD_CTRL | WUI_TK_UI_MOD_SUPER },
        { SDL_KMOD_CAPS | SDL_KMOD_NUM, 0u }
    };
    for (size_t i = 0u; i < sizeof(mod_cases) / sizeof(mod_cases[0]); i++) {
        memset(&ev, 0, sizeof(ev));
        ev.type = SDL_EVENT_KEY_DOWN;
        ev.key.key = SDLK_LEFT;
        ev.key.mod = mod_cases[i].sdl_mod;
        assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
        assert(out.data.key.mods == mod_cases[i].want_mod);
    }

    /* Press, repeat, and release actions. */
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_KEY_DOWN;
    ev.key.key = SDLK_A;
    ev.key.repeat = false;
    assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    assert(out.data.key.action == (uint8_t)WUI_TK_UI_KEY_PRESS);
    assert(out.data.key.pressed == 1u && out.data.key.repeat == 0u);

    ev.key.repeat = true;
    assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    assert(out.data.key.action == (uint8_t)WUI_TK_UI_KEY_REPEAT);
    assert(out.data.key.pressed == 1u && out.data.key.repeat == 1u);

    ev.type = SDL_EVENT_KEY_UP;
    ev.key.repeat = false;
    assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    assert(out.data.key.action == (uint8_t)WUI_TK_UI_KEY_RELEASE);
    assert(out.data.key.pressed == 0u && out.data.key.repeat == 0u);

    /* Platform-aware edit_unit and edit_command derivation. */
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_KEY_DOWN;
    ev.key.key = SDLK_RIGHT;
#ifdef __APPLE__
    ev.key.mod = SDL_KMOD_LALT;
    assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    assert(out.data.key.edit_unit == (uint8_t)WUI_TK_EDIT_WORD_END);
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_NONE);

    ev.key.mod = SDL_KMOD_LGUI;
    assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    assert(out.data.key.edit_unit == (uint8_t)WUI_TK_EDIT_LINE);

    ev.key.key = SDLK_C;
    ev.key.mod = SDL_KMOD_LGUI;
    assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_COPY);

    ev.key.key = SDLK_Z;
    ev.key.mod = SDL_KMOD_LGUI;
    assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_UNDO);

    ev.key.mod = SDL_KMOD_LGUI | SDL_KMOD_LSHIFT;
    assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_REDO);

    ev.key.key = SDLK_K;
    ev.key.mod = SDL_KMOD_LCTRL;
    assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_KILL_END);
#else
    ev.key.mod = SDL_KMOD_LCTRL;
    assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    assert(out.data.key.edit_unit == (uint8_t)WUI_TK_EDIT_WORD);
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_NONE);

    ev.key.mod = SDL_KMOD_LGUI;
    assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    assert(out.data.key.edit_unit == (uint8_t)WUI_TK_EDIT_CHARACTER);

    ev.key.key = SDLK_A;
    ev.key.mod = SDL_KMOD_LCTRL;
    assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_SELECT_ALL);

    ev.key.key = SDLK_C;
    assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_COPY);

    ev.key.key = SDLK_X;
    assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_CUT);

    ev.key.key = SDLK_V;
    assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_PASTE);

    ev.key.key = SDLK_Z;
    assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_UNDO);

    ev.key.mod = SDL_KMOD_LCTRL | SDL_KMOD_LSHIFT;
    assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_REDO);

    ev.key.key = SDLK_Y;
    ev.key.mod = SDL_KMOD_LCTRL;
    assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_REDO);
#endif

    /* Text input event (UTF-8 and NULL text). */
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_TEXT_INPUT;
    ev.common.timestamp = 45000000ull;
    ev.text.text = "caf\xC3\xA9";
    assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    assert(out.time_ms == 45u);
    assert(out.kind == WUI_TK_EVENT_TEXT);
    assert(out.data.text.len == 5u && memcmp(out.data.text.data, "caf\xC3\xA9", 5u) == 0);

    ev.text.text = NULL;
    assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    assert(out.kind == WUI_TK_EVENT_TEXT && out.data.text.len == 0u);

    /* Window focus gained and lost events. */
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
    assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    assert(out.kind == WUI_TK_EVENT_WINDOW_FOCUS && out.data.window_focused == 1u);

    ev.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    assert(wui_tk_host_sdl3_translate_ui_event(&ev, &out));
    assert(out.kind == WUI_TK_EVENT_WINDOW_FOCUS && out.data.window_focused == 0u);
}

typedef struct sdl3_observer_log {
    unsigned focus_calls;
    bool last_focus;
    unsigned fullscreen_calls;
    bool last_fullscreen;
    unsigned key_inputs;
} sdl3_observer_log;

static void sdl3_obs_focus(void *userdata, bool focused) {
    sdl3_observer_log *log = (sdl3_observer_log *)userdata;
    log->focus_calls++;
    log->last_focus = focused;
}

static void sdl3_obs_fullscreen(void *userdata, bool fullscreen) {
    sdl3_observer_log *log = (sdl3_observer_log *)userdata;
    log->fullscreen_calls++;
    log->last_fullscreen = fullscreen;
}

static void sdl3_obs_key_input(void *userdata) {
    sdl3_observer_log *log = (sdl3_observer_log *)userdata;
    log->key_inputs++;
}

static void test_host_sdl3_observe_event(void) {
    sdl3_observer_log log = {0};
    wui_tk_host_observer obs = {
        .on_focus = sdl3_obs_focus,
        .on_fullscreen = sdl3_obs_fullscreen,
        .on_key_input = sdl3_obs_key_input,
        .userdata = &log,
    };
    wui_tk_host_observer empty_obs = {0};

    /* NULL safety for observer, event, and empty callback table. */
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_KEY_DOWN;
    wui_tk_host_sdl3_observe_event(NULL, NULL);
    wui_tk_host_sdl3_observe_event(NULL, &ev);
    wui_tk_host_sdl3_observe_event(&obs, NULL);
    wui_tk_host_sdl3_observe_event(&empty_obs, &ev);
    assert(log.focus_calls == 0u && log.fullscreen_calls == 0u && log.key_inputs == 0u);

    /* Focus gained and lost. */
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
    wui_tk_host_sdl3_observe_event(&obs, &ev);
    assert(log.focus_calls == 1u && log.last_focus);

    ev.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    wui_tk_host_sdl3_observe_event(&obs, &ev);
    assert(log.focus_calls == 2u && !log.last_focus);

    /* Fullscreen enter and leave. */
    ev.type = SDL_EVENT_WINDOW_ENTER_FULLSCREEN;
    wui_tk_host_sdl3_observe_event(&obs, &ev);
    assert(log.fullscreen_calls == 1u && log.last_fullscreen);

    ev.type = SDL_EVENT_WINDOW_LEAVE_FULLSCREEN;
    wui_tk_host_sdl3_observe_event(&obs, &ev);
    assert(log.fullscreen_calls == 2u && !log.last_fullscreen);

    /* Initial key press fires on_key_input; repeat, release, and motion do not. */
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_KEY_DOWN;
    ev.key.key = SDLK_A;
    ev.key.repeat = false;
    wui_tk_host_sdl3_observe_event(&obs, &ev);
    assert(log.key_inputs == 1u);

    ev.key.repeat = true;
    wui_tk_host_sdl3_observe_event(&obs, &ev);
    assert(log.key_inputs == 1u);

    ev.type = SDL_EVENT_KEY_UP;
    ev.key.repeat = false;
    wui_tk_host_sdl3_observe_event(&obs, &ev);
    assert(log.key_inputs == 1u);

    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_MOUSE_MOTION;
    wui_tk_host_sdl3_observe_event(&obs, &ev);
    assert(log.focus_calls == 2u && log.fullscreen_calls == 2u && log.key_inputs == 1u);
}
#endif

static void test_css_x11_grays_and_script_key_parsing(void) {
    /* 1. CSS named X11 gray colors */
    static const struct {
        const char *name;
        uint8_t r;
        uint8_t g;
        uint8_t b;
    } grays[] = {
        { "darkgray", 169u, 169u, 169u },
        { "darkgrey", 169u, 169u, 169u },
        { "dimgray", 105u, 105u, 105u },
        { "dimgrey", 105u, 105u, 105u },
        { "lightgray", 211u, 211u, 211u },
        { "lightgrey", 211u, 211u, 211u },
        { "silver", 192u, 192u, 192u }
    };
    for (size_t i = 0u; i < sizeof(grays) / sizeof(grays[0]); i++) {
        wui_tk_color c = {0};
        assert(wui_tk_css_parse_color(wui_tk_cstr(grays[i].name), &c));
        assert(c.r == grays[i].r && c.g == grays[i].g && c.b == grays[i].b && c.a == 255u);
    }

    /* 2. Script key parsing: arrows, navigation, control, space, F1..F12, chars, and modifiers. */
    static const struct {
        const char *line;
        wui_tk_ui_key key;
        uint32_t codepoint;
        uint32_t mods;
    } cases[] = {
        { "key left\n", WUI_TK_UI_KEY_LEFT, 0u, 0u },
        { "key right\n", WUI_TK_UI_KEY_RIGHT, 0u, 0u },
        { "key up\n", WUI_TK_UI_KEY_UP, 0u, 0u },
        { "key down\n", WUI_TK_UI_KEY_DOWN, 0u, 0u },
        { "key home\n", WUI_TK_UI_KEY_HOME, 0u, 0u },
        { "key end\n", WUI_TK_UI_KEY_END, 0u, 0u },
        { "key pageup\n", WUI_TK_UI_KEY_PAGE_UP, 0u, 0u },
        { "key pagedown\n", WUI_TK_UI_KEY_PAGE_DOWN, 0u, 0u },
        { "key enter\n", WUI_TK_UI_KEY_ENTER, 0u, 0u },
        { "key return\n", WUI_TK_UI_KEY_ENTER, 0u, 0u },
        { "key escape\n", WUI_TK_UI_KEY_ESCAPE, 0u, 0u },
        { "key esc\n", WUI_TK_UI_KEY_ESCAPE, 0u, 0u },
        { "key tab\n", WUI_TK_UI_KEY_TAB, 0u, 0u },
        { "key backspace\n", WUI_TK_UI_KEY_BACKSPACE, 0u, 0u },
        { "key delete\n", WUI_TK_UI_KEY_DELETE, 0u, 0u },
        { "key space\n", WUI_TK_UI_KEY_CHAR, (uint32_t)' ', 0u },
        { "key f1\n", WUI_TK_UI_KEY_F1, 0u, 0u },
        { "key F5\n", WUI_TK_UI_KEY_F5, 0u, 0u },
        { "key Shift+f12\n", WUI_TK_UI_KEY_F12, 0u, WUI_TK_UI_MOD_SHIFT },
        { "key Ctrl+F10\n", WUI_TK_UI_KEY_F10, 0u, WUI_TK_UI_MOD_CTRL },
        { "key Alt+Super+z\n", WUI_TK_UI_KEY_CHAR, (uint32_t)'z', WUI_TK_UI_MOD_ALT | WUI_TK_UI_MOD_SUPER },
        { "key cmd+k\n", WUI_TK_UI_KEY_CHAR, (uint32_t)'k', WUI_TK_UI_MOD_SUPER },
        { "key meta+shift+x\n", WUI_TK_UI_KEY_CHAR, (uint32_t)'x', WUI_TK_UI_MOD_SUPER | WUI_TK_UI_MOD_SHIFT },
        { "key ctrl++\n", WUI_TK_UI_KEY_CHAR, (uint32_t)'+', WUI_TK_UI_MOD_CTRL },
        { "key #\n", WUI_TK_UI_KEY_CHAR, (uint32_t)'#', 0u }
    };
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i++) {
        wui_tk_script ks = {0};
        wui_tk_str kerr = {0};
        assert(wui_tk_script_parse(wui_tk_cstr(cases[i].line), &ks, &kerr) == WUI_TK_OK);
        assert(ks.count == 1u);
        assert(ks.commands[0].key == cases[i].key);
        assert(ks.commands[0].codepoint == cases[i].codepoint);
        assert(ks.commands[0].mods == cases[i].mods);
        wui_tk_script_destroy(&ks);
    }
}

int main(void) {
    test_poisoned_empty_slices();
    test_retained_view_css_look_and_slice_node();
    test_input_script_parsing_and_timing();
    test_window_chrome_layouts_and_hit_testing();
    test_flex_distributor_and_inline_audit();
    test_input_script_all_commands_and_errors();
    test_input_script_retained_surface_replay();
    test_host_sdl3_pacer_and_yasl_stub();
#ifdef WUI_TK_ENABLE_SDL3
    test_host_sdl3_translate_ui_event();
    test_host_sdl3_observe_event();
#endif
    test_css_x11_grays_and_script_key_parsing();
    /* Smoke-test OS double-click interval query for ASan/LSan hygiene. */
    (void)wui_tk_platform_double_click_ms();
    wui_tk_ui_shutdown();
    printf("test_ui: all tests passed!\n");
    return 0;
}
