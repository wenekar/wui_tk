/* Regression tests for UI hover hit-testing, indexed pseudo checks,
 * style-equality restyle pruning, O(depth) hover sync, and secondary widget
 * motion/leave hygiene. */

#include "../../src/ui/widgets_internal.h"

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "wui_tk/color.h"
#include "wui_tk/css.h"
#include "wui_tk/scene.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

typedef struct host_counter {
    unsigned frame_requests;
} host_counter;

static void on_request_frame(void *userdata) {
    host_counter *host = userdata;
    host->frame_requests++;
}

typedef struct style_probe {
    wui_tk_widget widget;
    unsigned style_changes;
} style_probe;

static wui_tk_vec2i probe_measure(const wui_tk_widget *widget, wui_tk_constraints constraints) {
    (void)widget;
    return wui_tk_constraints_clamp(constraints, wui_tk_vec2i_make(40, 16));
}

static void probe_style_changed(wui_tk_widget *widget) {
    style_probe *p = widget->userdata;
    if (p) {
        p->style_changes++;
    }
}

static const wui_tk_widget_ops STYLE_PROBE_OPS = {
    .name = "style-probe",
    .measure = probe_measure,
    .style_changed = probe_style_changed,
};

static bool quiet_event(
    wui_tk_widget *widget,
    const wui_tk_ui_event *event,
    void *userdata) {
    (void)widget;
    (void)event;
    (void)userdata;
    return false;
}

static void init_surface(
    wui_tk_surface *surface,
    host_counter *host,
    wui_tk_widget *root,
    const wui_tk_css_sheet *sheet,
    wui_tk_vec2i viewport) {
    wui_tk_surface_host sh = { .request_frame = on_request_frame, .userdata = host };
    wui_tk_surface_init(surface, &sh, host);
    if (sheet) {
        wui_tk_surface_set_sheet(surface, sheet);
    }
    assert(wui_tk_surface_set_root(surface, root));
    wui_tk_surface_set_scale(surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f,
        .cell_w = 8.0f,
        .cell_h = 16.0f,
    });
    wui_tk_surface_resize(surface, viewport);
    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(surface, &scene) == WUI_TK_OK);
    wui_tk_scene_destroy(&scene);
    (void)wui_tk_surface_take_frame_request(surface);
    host->frame_requests = 0u;
}

static bool dispatch_motion(wui_tk_surface *surface, int32_t x, int32_t y, uint64_t t) {
    wui_tk_ui_event ev = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_MOTION,
        .pos = wui_tk_vec2i_make(x, y),
    }, t);
    return wui_tk_surface_dispatch(surface, &ev);
}

static bool dispatch_leave(wui_tk_surface *surface, uint64_t t) {
    wui_tk_ui_event ev = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_LEAVE,
    }, t);
    return wui_tk_surface_dispatch(surface, &ev);
}

static bool scene_has_color(const wui_tk_scene *scene, uint32_t argb) {
    for (uint32_t i = 0u; i < scene->op_count; i++) {
        if (wui_tk_color_to_argb32(scene->ops[i].color0) == argb) {
            return true;
        }
    }
    return false;
}

/* Moving 20x across plain label text, stretched trailing label space, between
 * plain labels, and between plain labels and scrollview / empty box must
 * trigger 0 frame requests and 0 bystander restyles. */
static void plain_label_and_scrollview_zero_redraws_test(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(".stretch-col { align-items: stretch; }")) == WUI_TK_OK);

    wui_tk_box root = {0};
    wui_tk_box_init(&root);
    wui_tk_box_set_direction(&root, WUI_TK_BOX_COLUMN);
    assert(wui_tk_widget_set_class(&root.widget, "stretch-col") == WUI_TK_OK);

    wui_tk_scrollview sv = {0};
    wui_tk_scrollview_init(&sv);
    wui_tk_widget_set_fixed_size(&sv.widget, wui_tk_vec2i_make(320, 200));

    wui_tk_box content = {0};
    wui_tk_box_init(&content);
    wui_tk_box_set_direction(&content, WUI_TK_BOX_COLUMN);
    assert(wui_tk_widget_set_class(&content.widget, "stretch-col") == WUI_TK_OK);

    wui_tk_label first = {0};
    wui_tk_label second = {0};
    wui_tk_label_init(&first);
    wui_tk_label_init(&second);
    assert(wui_tk_label_set_text(&first, "Hello") == WUI_TK_OK);
    assert(wui_tk_label_set_text(&second, "World") == WUI_TK_OK);

    wui_tk_box empty_box = {0};
    wui_tk_box_init(&empty_box);
    wui_tk_widget_set_fixed_size(&empty_box.widget, wui_tk_vec2i_make(320, 32));

    style_probe bystanders[8] = {0};
    assert(wui_tk_widget_add_child(&content.widget, &first.widget));
    assert(wui_tk_widget_add_child(&content.widget, &second.widget));
    assert(wui_tk_widget_add_child(&content.widget, &empty_box.widget));
    for (size_t i = 0u; i < 8u; i++) {
        wui_tk_widget_init(&bystanders[i].widget, &STYLE_PROBE_OPS, &bystanders[i]);
        assert(wui_tk_widget_add_child(&content.widget, &bystanders[i].widget));
    }
    assert(wui_tk_widget_add_child(&sv.widget, &content.widget));
    assert(wui_tk_widget_add_child(&root.widget, &sv.widget));

    host_counter host = {0};
    wui_tk_surface surface = {0};
    init_surface(&surface, &host, &root.widget, &sheet, wui_tk_vec2i_make(400, 300));
    for (size_t i = 0u; i < 8u; i++) {
        bystanders[i].style_changes = 0u;
    }

    assert(first.widget.bounds.width >= 200);
    int32_t y1 = first.widget.bounds.y + first.widget.bounds.height / 2;
    int32_t y2 = second.widget.bounds.y + second.widget.bounds.height / 2;
    int32_t y_empty = empty_box.widget.bounds.y + empty_box.widget.bounds.height / 2;
    int32_t x_text = first.widget.bounds.x + 8;
    int32_t x_trail = first.widget.bounds.x + first.widget.bounds.width - 20;

    /* 20x motion within plain label text. */
    for (int i = 0; i < 20; i++) {
        assert(!dispatch_motion(&surface, x_text + (i % 16), y1, (uint64_t)(i + 1)));
        assert(surface.impl.hovered != &first.widget);
    }
    /* 20x motion within stretched trailing space of plain label. */
    for (int i = 0; i < 20; i++) {
        assert(!dispatch_motion(&surface, x_trail - (i % 16), y1, (uint64_t)(30 + i)));
        assert(surface.impl.hovered != &first.widget);
    }
    /* 20x motion alternating between two plain labels. */
    for (int i = 0; i < 20; i++) {
        int32_t y = (i & 1) ? y2 : y1;
        assert(!dispatch_motion(&surface, x_text + 4, y, (uint64_t)(60 + i)));
    }
    /* 20x motion between plain label, empty box inside scrollview, and outer box. */
    for (int i = 0; i < 20; i++) {
        if ((i % 3) == 0) {
            assert(!dispatch_motion(&surface, x_text + 4, y1, (uint64_t)(90 + i)));
        } else if ((i % 3) == 1) {
            assert(!dispatch_motion(&surface, x_text + 4, y_empty, (uint64_t)(90 + i)));
        } else {
            assert(!dispatch_motion(&surface, 360, 260, (uint64_t)(90 + i)));
        }
    }
    assert(!dispatch_leave(&surface, 200u));

    assert(host.frame_requests == 0u);
    assert(!wui_tk_surface_frame_pending(&surface));
    for (size_t i = 0u; i < 8u; i++) {
        assert(bystanders[i].style_changes == 0u);
    }

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root.widget);
    wui_tk_css_sheet_clear(&sheet);
}

/* Secondary widgets (slider, toggle, tabbar, menu, palette, list) must not
 * schedule redraws on no-op pointer motion or leave events. */
static void secondary_widgets_motion_leave_hygiene_test(void) {
    /* 1. Slider (default CSS has no .slider:hover) and Toggle (unhovered LEAVE). */
    {
        wui_tk_box root = {0};
        wui_tk_box_init(&root);
        wui_tk_box_set_direction(&root, WUI_TK_BOX_COLUMN);

        wui_tk_slider slider = {0};
        wui_tk_slider_init(&slider);
        wui_tk_widget_set_fixed_size(&slider.widget, wui_tk_vec2i_make(160, 24));

        wui_tk_toggle toggle = {0};
        wui_tk_checkbox_init(&toggle);
        wui_tk_toggle_set_label(&toggle, "Option");
        wui_tk_widget_set_fixed_size(&toggle.widget, wui_tk_vec2i_make(160, 24));

        style_probe bystander = {0};
        wui_tk_widget_init(&bystander.widget, &STYLE_PROBE_OPS, &bystander);

        assert(wui_tk_widget_add_child(&root.widget, &slider.widget));
        assert(wui_tk_widget_add_child(&root.widget, &toggle.widget));
        assert(wui_tk_widget_add_child(&root.widget, &bystander.widget));

        host_counter host = {0};
        wui_tk_surface surface = {0};
        init_surface(&surface, &host, &root.widget, NULL, wui_tk_vec2i_make(240, 120));
        bystander.style_changes = 0u;

        int32_t sy = slider.widget.bounds.y + slider.widget.bounds.height / 2;
        for (int i = 0; i < 20; i++) {
            assert(!dispatch_motion(&surface, slider.widget.bounds.x + 10 + i * 2, sy, (uint64_t)(i + 1)));
        }
        assert(!dispatch_leave(&surface, 50u));
        assert(host.frame_requests == 0u);
        assert(!wui_tk_surface_frame_pending(&surface));
        assert(bystander.style_changes == 0u);

        /* Direct LEAVE on an unhovered toggle does not dirty anything. */
        wui_tk_ui_event leave = wui_tk_ui_event_pointer((wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_LEAVE,
        }, 60u);
        assert(!toggle.widget.ops->event(&toggle.widget, &leave));
        assert(host.frame_requests == 0u);
        assert(!wui_tk_surface_frame_pending(&surface));

        /* Custom .slider:hover still triggers immediately when defined. */
        wui_tk_css_sheet custom = {0};
        assert(wui_tk_css_parse(&custom, WUI_TK_LIT(".slider:hover { border-color: #ff8800; }")) == WUI_TK_OK);
        wui_tk_surface_set_overlay_sheet(&surface, &custom);
        wui_tk_surface_prepare(&surface);
        (void)wui_tk_surface_take_frame_request(&surface);
        host.frame_requests = 0u;

        assert(!dispatch_motion(&surface, slider.widget.bounds.x + 20, sy, 70u));
        assert(wui_tk_surface_frame_pending(&surface));
        assert(wui_tk_color_to_argb32(slider.widget.style.border_color) == 0xFFFF8800u);
        (void)wui_tk_surface_take_frame_request(&surface);
        host.frame_requests = 0u;
        for (int i = 0; i < 20; i++) {
            assert(!dispatch_motion(&surface, slider.widget.bounds.x + 22 + i, sy, (uint64_t)(80 + i)));
        }
        assert(host.frame_requests == 0u);
        assert(!wui_tk_surface_frame_pending(&surface));

        wui_tk_surface_destroy(&surface);
        wui_tk_widget_destroy(&root.widget);
        wui_tk_css_sheet_clear(&custom);
    }

    /* 2. Tabbar: 20x motion inside the same tab and no-op LEAVE produce 0 frames. */
    {
        wui_tk_tabbar tb = {0};
        wui_tk_tabbar_init(&tb);
        const wui_tk_tab_label tabs[] = {
            { .text = "Alpha", .active = true },
            { .text = "Beta" },
        };
        wui_tk_tabbar_set_tabs(&tb, tabs, 2);

        host_counter host = {0};
        wui_tk_surface surface = {0};
        init_surface(&surface, &host, &tb.widget, NULL, wui_tk_vec2i_make(320, 48));

        wui_tk_rect2i tab = {0};
        assert(wui_tk_tabbar_tab_rect(&tb, 0, &tab));
        int32_t ty = tab.y + tab.height / 2;

        /* Enter tab 0 once (requests frame for hover state), then move 20x within it. */
        assert(!dispatch_motion(&surface, tab.x + 4, ty, 1u));
        assert(wui_tk_surface_take_frame_request(&surface));
        host.frame_requests = 0u;

        for (int i = 0; i < 20; i++) {
            assert(!dispatch_motion(&surface, tab.x + 4 + (i % 12), ty, (uint64_t)(10 + i)));
        }
        assert(host.frame_requests == 0u);
        assert(!wui_tk_surface_frame_pending(&surface));

        /* Leave clears hover once; subsequent LEAVE is a no-op with 0 frames. */
        assert(!dispatch_leave(&surface, 40u));
        assert(wui_tk_surface_take_frame_request(&surface));
        host.frame_requests = 0u;
        assert(!dispatch_leave(&surface, 41u));
        assert(host.frame_requests == 0u);
        assert(!wui_tk_surface_frame_pending(&surface));

        wui_tk_surface_destroy(&surface);
        wui_tk_widget_destroy(&tb.widget);
    }

    /* 3. Menu: motion inside same item, outside level on layer, and LEAVE produce 0 frames. */
    {
        wui_tk_widget root = {0};
        wui_tk_widget_init(&root, NULL, NULL);
        wui_tk_menu menu = {0};
        wui_tk_menu_init(&menu);
        wui_tk_menu_layer layer = {0};
        wui_tk_menu_layer_init(&layer, &menu);
        assert(wui_tk_widget_add_child(&root, &layer.widget));

        host_counter host = {0};
        wui_tk_surface surface = {0};
        init_surface(&surface, &host, &root, NULL, wui_tk_vec2i_make(320, 240));

        const wui_tk_menu_item items[] = {
            { .label = "Copy", .action = 1 },
            { .label = "Paste", .action = 2 },
        };
        assert(wui_tk_menu_open(&menu, items, 2));
        wui_tk_surface_prepare(&surface);
        (void)wui_tk_surface_take_frame_request(&surface);
        host.frame_requests = 0u;

        wui_tk_rect2i row = wui_tk_list_item_rect(&menu.levels[0].list, 0);
        assert(!wui_tk_rect2i_is_empty(row));
        wui_tk_vec2i center = wui_tk_rect2i_center(row);

        /* First hover onto row 0 requests a frame; 20x moves inside row 0 request 0. */
        assert(!dispatch_motion(&surface, center.x, center.y, 1u));
        assert(wui_tk_surface_take_frame_request(&surface));
        host.frame_requests = 0u;
        for (int i = 0; i < 20; i++) {
            assert(!dispatch_motion(&surface, center.x + (i % 8) - 4, center.y, (uint64_t)(10 + i)));
        }
        assert(host.frame_requests == 0u);
        assert(!wui_tk_surface_frame_pending(&surface));

        /* Move onto modal layer outside the menu popup, clear hover once, then 20x motion + LEAVE. */
        assert(!dispatch_motion(&surface, 300, 220, 40u));
        (void)wui_tk_surface_take_frame_request(&surface);
        host.frame_requests = 0u;
        for (int i = 0; i < 20; i++) {
            assert(!dispatch_motion(&surface, 290 + (i % 10), 220, (uint64_t)(50 + i)));
        }
        assert(!dispatch_leave(&surface, 80u));
        assert(host.frame_requests == 0u);
        assert(!wui_tk_surface_frame_pending(&surface));

        wui_tk_menu_close(&menu);
        wui_tk_surface_destroy(&surface);
        wui_tk_widget_destroy(&root);
        wui_tk_menu_destroy(&menu);
    }

    /* 4. Command palette: 20x motion inside/outside panel and LEAVE produce 0 frames. */
    {
        wui_tk_widget root = {0};
        wui_tk_widget_init(&root, NULL, NULL);
        wui_tk_cmd_palette palette = {0};
        assert(wui_tk_cmd_palette_init(&palette));
        assert(wui_tk_widget_add_child(&root, &palette.widget));

        host_counter host = {0};
        wui_tk_surface surface = {0};
        init_surface(&surface, &host, &root, NULL, wui_tk_vec2i_make(400, 300));

        const wui_tk_palette_cmd cmds[] = {
            { .label = "Open File", .action = 1 },
            { .label = "Save File", .action = 2 },
        };
        assert(wui_tk_cmd_palette_open(&palette, cmds, 2));
        wui_tk_surface_prepare(&surface);
        /* palette_layout computes max_rows on the first pass and invalidates once. */
        wui_tk_surface_prepare(&surface);
        (void)wui_tk_surface_take_frame_request(&surface);
        host.frame_requests = 0u;

        /* Move outside panel bounds (modal backdrop) 20x and leave: 0 frames. */
        for (int i = 0; i < 20; i++) {
            assert(!dispatch_motion(&surface, 2 + (i % 4), 2 + (i % 4), (uint64_t)(i + 1)));
        }
        assert(!dispatch_leave(&surface, 30u));
        assert(host.frame_requests == 0u);
        assert(!wui_tk_surface_frame_pending(&surface));

        wui_tk_cmd_palette_close(&palette);
        wui_tk_surface_destroy(&surface);
        wui_tk_widget_destroy(&root);
    }

    /* 5. List: same-row motion and no-op LEAVE produce 0 frames. */
    {
        wui_tk_list list = {0};
        wui_tk_list_init(&list);
        const wui_tk_list_item items[] = {
            { .label = "First" },
            { .label = "Second" },
        };
        assert(wui_tk_list_set_items(&list, items, 2) == WUI_TK_OK);

        host_counter host = {0};
        wui_tk_surface surface = {0};
        init_surface(&surface, &host, &list.widget, NULL, wui_tk_vec2i_make(200, 120));

        /* No-op LEAVE before any row is hovered produces 0 frames. */
        wui_tk_ui_event leave = wui_tk_ui_event_pointer((wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_LEAVE,
        }, 1u);
        assert(!list.widget.ops->event(&list.widget, &leave));
        assert(host.frame_requests == 0u);
        assert(!wui_tk_surface_frame_pending(&surface));

        wui_tk_rect2i r0 = wui_tk_list_item_rect(&list, 0);
        assert(!wui_tk_rect2i_is_empty(r0));
        wui_tk_vec2i c0 = wui_tk_rect2i_center(r0);
        assert(!dispatch_motion(&surface, c0.x, c0.y, 2u));
        assert(wui_tk_surface_take_frame_request(&surface));
        host.frame_requests = 0u;
        for (int i = 0; i < 20; i++) {
            assert(!dispatch_motion(&surface, c0.x + (i % 10) - 5, c0.y, (uint64_t)(10 + i)));
        }
        assert(host.frame_requests == 0u);
        assert(!wui_tk_surface_frame_pending(&surface));

        /* Leave clears hovered row once; repeated LEAVE produces 0 frames. */
        assert(!dispatch_leave(&surface, 40u));
        assert(wui_tk_surface_take_frame_request(&surface));
        host.frame_requests = 0u;
        assert(!dispatch_leave(&surface, 41u));
        assert(host.frame_requests == 0u);
        assert(!wui_tk_surface_frame_pending(&surface));

        wui_tk_surface_destroy(&surface);
        wui_tk_widget_destroy(&list.widget);
    }
}

/* Interactive hover styles (.button:hover, .label-link:hover, selectable+link,
 * .demo-tile:hover, CSS transitions) must trigger immediately on enter/leave
 * while avoiding bystander restyles and preserving inherited color/opacity. */
static void interactive_hover_and_style_pruning_test(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".stretch-col { align-items: stretch; }"
        ".demo-tile { background: #202020; }"
        ".demo-tile:hover { background: #405060; }"
        ".noop { background: #102030; }"
        ".noop:hover { background: #102030; }"
        ".card-bg { background: #111111; }"
        ".card-bg:hover { background: #222222; }"
        ".card-color { color: #333333; }"
        ".card-color:hover { color: #11aa22; }"
        ".card-fade { opacity: 1.0; }"
        ".card-fade:hover { opacity: 0.5; }"
        ".a.b:hover { background: #aa5500; }"
        "#only-id:hover { background: #00aa55; }"
        ".label-link { color: #00cc00; border-width: 1px; }"
        ".label-link:hover { color: #0044ff; }"
        ".anim-tile { background: #202020; transition-duration: 100ms; }"
        ".anim-tile:hover { background: #e0e0e0; }")) == WUI_TK_OK);

    wui_tk_box root = {0};
    wui_tk_box_init(&root);
    wui_tk_box_set_direction(&root, WUI_TK_BOX_COLUMN);
    assert(wui_tk_widget_set_class(&root.widget, "stretch-col") == WUI_TK_OK);

    wui_tk_button btn = {0};
    wui_tk_button_init(&btn);
    wui_tk_button_set_text(&btn, "Click");
    wui_tk_widget_set_fixed_size(&btn.widget, wui_tk_vec2i_make(120, 24));

    wui_tk_label link = {0};
    wui_tk_label_init(&link);
    assert(wui_tk_label_set_text(&link, "Docs") == WUI_TK_OK);
    assert(wui_tk_label_set_link(&link, "https://example.org") == WUI_TK_OK);

    wui_tk_label sel_link = {0};
    wui_tk_label_init(&sel_link);
    assert(wui_tk_label_set_text(&sel_link, "SelectLink") == WUI_TK_OK);
    assert(wui_tk_label_set_link(&sel_link, "https://example.org/sel") == WUI_TK_OK);
    wui_tk_label_set_selectable(&sel_link, true);

    wui_tk_box tile = {0};
    wui_tk_box_init(&tile);
    assert(wui_tk_widget_set_class(&tile.widget, "demo-tile") == WUI_TK_OK);
    wui_tk_widget_set_event_handler(&tile.widget, quiet_event, NULL);
    wui_tk_widget_set_fixed_size(&tile.widget, wui_tk_vec2i_make(120, 24));

    wui_tk_box anim_tile = {0};
    wui_tk_box_init(&anim_tile);
    assert(wui_tk_widget_set_class(&anim_tile.widget, "anim-tile") == WUI_TK_OK);
    wui_tk_widget_set_event_handler(&anim_tile.widget, quiet_event, NULL);
    wui_tk_widget_set_fixed_size(&anim_tile.widget, wui_tk_vec2i_make(120, 24));

    /* Parent with non-inherited hover bg and bystander child. */
    wui_tk_box card_bg = {0};
    wui_tk_box_init(&card_bg);
    assert(wui_tk_widget_set_class(&card_bg.widget, "card-bg") == WUI_TK_OK);
    wui_tk_widget_set_event_handler(&card_bg.widget, quiet_event, NULL);
    style_probe bg_child = {0};
    wui_tk_widget_init(&bg_child.widget, &STYLE_PROBE_OPS, &bg_child);
    assert(wui_tk_widget_add_child(&card_bg.widget, &bg_child.widget));

    /* Parent with inherited hover color and child. */
    wui_tk_box card_color = {0};
    wui_tk_box_init(&card_color);
    assert(wui_tk_widget_set_class(&card_color.widget, "card-color") == WUI_TK_OK);
    wui_tk_widget_set_event_handler(&card_color.widget, quiet_event, NULL);
    style_probe color_child = {0};
    wui_tk_widget_init(&color_child.widget, &STYLE_PROBE_OPS, &color_child);
    assert(wui_tk_widget_add_child(&card_color.widget, &color_child.widget));

    /* Parent with inherited hover opacity and child. */
    wui_tk_box card_fade = {0};
    wui_tk_box_init(&card_fade);
    assert(wui_tk_widget_set_class(&card_fade.widget, "card-fade") == WUI_TK_OK);
    wui_tk_widget_set_event_handler(&card_fade.widget, quiet_event, NULL);
    style_probe fade_child = {0};
    wui_tk_widget_init(&fade_child.widget, &STYLE_PROBE_OPS, &fade_child);
    assert(wui_tk_widget_add_child(&card_fade.widget, &fade_child.widget));

    /* No-op hover rule probe (identical bg on hover -> style_changed skipped). */
    style_probe noop = {0};
    wui_tk_widget_init(&noop.widget, &STYLE_PROBE_OPS, &noop);
    assert(wui_tk_widget_set_class(&noop.widget, "noop") == WUI_TK_OK);
    wui_tk_widget_set_event_handler(&noop.widget, quiet_event, NULL);

    /* Compound class (.a.b:hover with reversed token order) and #id:hover. */
    wui_tk_box compound = {0};
    wui_tk_box_init(&compound);
    assert(wui_tk_widget_set_class(&compound.widget, "b a") == WUI_TK_OK);
    wui_tk_widget_set_event_handler(&compound.widget, quiet_event, NULL);
    wui_tk_widget_set_fixed_size(&compound.widget, wui_tk_vec2i_make(80, 16));

    wui_tk_box id_box = {0};
    wui_tk_box_init(&id_box);
    assert(wui_tk_widget_set_style_identity(&id_box.widget, NULL, "only-id", NULL) == WUI_TK_OK);
    wui_tk_widget_set_event_handler(&id_box.widget, quiet_event, NULL);
    wui_tk_widget_set_fixed_size(&id_box.widget, wui_tk_vec2i_make(80, 16));

    style_probe bystander = {0};
    wui_tk_widget_init(&bystander.widget, &STYLE_PROBE_OPS, &bystander);

    assert(wui_tk_widget_add_child(&root.widget, &btn.widget));
    assert(wui_tk_widget_add_child(&root.widget, &link.widget));
    assert(wui_tk_widget_add_child(&root.widget, &sel_link.widget));
    assert(wui_tk_widget_add_child(&root.widget, &tile.widget));
    assert(wui_tk_widget_add_child(&root.widget, &anim_tile.widget));
    assert(wui_tk_widget_add_child(&root.widget, &card_bg.widget));
    assert(wui_tk_widget_add_child(&root.widget, &card_color.widget));
    assert(wui_tk_widget_add_child(&root.widget, &card_fade.widget));
    assert(wui_tk_widget_add_child(&root.widget, &noop.widget));
    assert(wui_tk_widget_add_child(&root.widget, &compound.widget));
    assert(wui_tk_widget_add_child(&root.widget, &id_box.widget));
    assert(wui_tk_widget_add_child(&root.widget, &bystander.widget));

    host_counter host = {0};
    wui_tk_surface surface = {0};
    init_surface(&surface, &host, &root.widget, &sheet, wui_tk_vec2i_make(320, 480));
    bystander.style_changes = 0u;
    bg_child.style_changes = 0u;
    color_child.style_changes = 0u;
    fade_child.style_changes = 0u;
    noop.style_changes = 0u;

    /* 1. .button:hover applies immediately on the first MOTION event. */
    wui_tk_color btn_base = btn.widget.style.bg_color;
    wui_tk_vec2i btn_pt = wui_tk_rect2i_center(btn.widget.bounds);
    assert(!dispatch_motion(&surface, btn_pt.x, btn_pt.y, 1u));
    assert(wui_tk_surface_frame_pending(&surface));
    assert(!wui_tk_color_eq(btn.widget.style.bg_color, btn_base));
    assert(bystander.style_changes == 0u);
    (void)wui_tk_surface_take_frame_request(&surface);
    host.frame_requests = 0u;
    for (int i = 0; i < 20; i++) {
        assert(!dispatch_motion(&surface, btn_pt.x + (i % 6) - 3, btn_pt.y, (uint64_t)(10 + i)));
    }
    assert(host.frame_requests == 0u);
    assert(!dispatch_leave(&surface, 40u));
    assert(wui_tk_surface_frame_pending(&surface));
    assert(wui_tk_color_eq(btn.widget.style.bg_color, btn_base));
    assert(bystander.style_changes == 0u);
    (void)wui_tk_surface_take_frame_request(&surface);
    host.frame_requests = 0u;

    /* 2. Link-only label (!selectable && link): hover text hits; trailing space misses. */
    int32_t link_y = link.widget.bounds.y + link.widget.bounds.height / 2;
    assert(!dispatch_motion(&surface, link.widget.bounds.x + 8, link_y, 50u));
    assert(wui_tk_surface_frame_pending(&surface));
    assert(wui_tk_surface_cursor(&surface) == WUI_TK_CURSOR_HAND);
    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(scene_has_color(&scene, 0xFF0044FFu));
    (void)wui_tk_surface_take_frame_request(&surface);
    host.frame_requests = 0u;
    for (int i = 0; i < 20; i++) {
        assert(!dispatch_motion(&surface, link.widget.bounds.x + 4 + (i % 12), link_y, (uint64_t)(60 + i)));
    }
    assert(host.frame_requests == 0u);
    assert(!dispatch_motion(&surface, link.widget.bounds.x + link.widget.bounds.width - 10, link_y, 90u));
    assert(wui_tk_surface_frame_pending(&surface));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(scene_has_color(&scene, 0xFF00CC00u));
    (void)wui_tk_surface_take_frame_request(&surface);
    host.frame_requests = 0u;
    for (int i = 0; i < 20; i++) {
        assert(!dispatch_motion(&surface, link.widget.bounds.x + link.widget.bounds.width - 10 - (i % 10), link_y, (uint64_t)(100 + i)));
    }
    assert(host.frame_requests == 0u);

    /* 3. Selectable + link label: trailing space gives TEXT cursor with 0 frames;
     * text glyphs flip link_hovered and render hover link color once. */
    int32_t sel_y = sel_link.widget.bounds.y + sel_link.widget.bounds.height / 2;
    int32_t sel_trail_x = sel_link.widget.bounds.x + sel_link.widget.bounds.width - 10;
    assert(!dispatch_motion(&surface, sel_trail_x, sel_y, 130u));
    assert(wui_tk_surface_cursor(&surface) == WUI_TK_CURSOR_TEXT_INPUT);
    assert(host.frame_requests == 0u);
    assert(!wui_tk_surface_frame_pending(&surface));
    assert(!dispatch_motion(&surface, sel_link.widget.bounds.x + 8, sel_y, 131u));
    assert(wui_tk_surface_cursor(&surface) == WUI_TK_CURSOR_HAND);
    assert(wui_tk_surface_frame_pending(&surface));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(scene_has_color(&scene, 0xFF0044FFu));
    (void)wui_tk_surface_take_frame_request(&surface);
    host.frame_requests = 0u;
    for (int i = 0; i < 20; i++) {
        assert(!dispatch_motion(&surface, sel_link.widget.bounds.x + 4 + (i % 20), sel_y, (uint64_t)(140 + i)));
    }
    assert(host.frame_requests == 0u);
    assert(!dispatch_motion(&surface, sel_trail_x, sel_y, 170u));
    assert(wui_tk_surface_cursor(&surface) == WUI_TK_CURSOR_TEXT_INPUT);
    assert(wui_tk_surface_frame_pending(&surface));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(scene_has_color(&scene, 0xFF00CC00u));
    (void)wui_tk_surface_take_frame_request(&surface);
    host.frame_requests = 0u;
    assert(!dispatch_leave(&surface, 175u));
    assert(host.frame_requests == 0u);

    /* 4. .demo-tile:hover updates immediately on first MOTION (zero 1-event lag). */
    wui_tk_vec2i tile_pt = wui_tk_rect2i_center(tile.widget.bounds);
    assert(!dispatch_motion(&surface, tile_pt.x, tile_pt.y, 180u));
    assert(wui_tk_surface_frame_pending(&surface));
    assert(wui_tk_color_to_argb32(tile.widget.style.bg_color) == 0xFF405060u);
    assert(bystander.style_changes == 0u);
    (void)wui_tk_surface_take_frame_request(&surface);
    host.frame_requests = 0u;
    for (int i = 0; i < 20; i++) {
        assert(!dispatch_motion(&surface, tile_pt.x + (i % 6) - 3, tile_pt.y, (uint64_t)(190 + i)));
    }
    assert(host.frame_requests == 0u);
    assert(!dispatch_leave(&surface, 220u));
    assert(wui_tk_surface_frame_pending(&surface));
    assert(wui_tk_color_to_argb32(tile.widget.style.bg_color) == 0xFF202020u);
    (void)wui_tk_surface_take_frame_request(&surface);
    host.frame_requests = 0u;

    /* 5. CSS transition-duration starts smoothly on tick after immediate hover sync. */
    wui_tk_vec2i anim_pt = wui_tk_rect2i_center(anim_tile.widget.bounds);
    assert(!dispatch_motion(&surface, anim_pt.x, anim_pt.y, 230u));
    assert(wui_tk_surface_frame_pending(&surface));
    (void)wui_tk_surface_tick(&surface, 1000u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    uint64_t dl = wui_tk_surface_next_deadline(&surface);
    assert(dl > 1000u && dl < 1100u);
    (void)wui_tk_surface_tick(&surface, 1100u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(wui_tk_color_to_argb32(anim_tile.widget.style.bg_color) == 0xFFE0E0E0u);
    assert(!dispatch_leave(&surface, 1200u));
    (void)wui_tk_surface_tick(&surface, 1300u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    (void)wui_tk_surface_take_frame_request(&surface);
    host.frame_requests = 0u;

    /* 6. Non-inherited hover bg on parent does not restyle child; inherited
     * color and opacity on parent do propagate to child. */
    wui_tk_vec2i cbg_pt = wui_tk_rect2i_center(card_bg.widget.bounds);
    assert(!dispatch_motion(&surface, cbg_pt.x, cbg_pt.y, 1400u));
    assert(wui_tk_color_to_argb32(card_bg.widget.style.bg_color) == 0xFF222222u);
    assert(bg_child.style_changes == 0u);

    wui_tk_vec2i ccol_pt = wui_tk_rect2i_center(card_color.widget.bounds);
    assert(!dispatch_motion(&surface, ccol_pt.x, ccol_pt.y, 1410u));
    assert(wui_tk_color_to_argb32(color_child.widget.style.text_color) == 0xFF11AA22u);
    assert(color_child.style_changes == 1u);

    wui_tk_vec2i cfade_pt = wui_tk_rect2i_center(card_fade.widget.bounds);
    assert(!dispatch_motion(&surface, cfade_pt.x, cfade_pt.y, 1420u));
    assert(fabsf(fade_child.widget.style.opacity - 0.5f) < 1e-4f);
    assert(fade_child.style_changes == 1u);

    /* 7. No-op :hover rule skips ops->style_changed. */
    wui_tk_vec2i noop_pt = wui_tk_rect2i_center(noop.widget.bounds);
    assert(!dispatch_motion(&surface, noop_pt.x, noop_pt.y, 1430u));
    assert(noop.style_changes == 0u);

    /* 8. Compound class (.a.b:hover with "b a") and #id:hover match immediately. */
    wui_tk_vec2i comp_pt = wui_tk_rect2i_center(compound.widget.bounds);
    assert(!dispatch_motion(&surface, comp_pt.x, comp_pt.y, 1440u));
    assert(wui_tk_color_to_argb32(compound.widget.style.bg_color) == 0xFFAA5500u);

    wui_tk_vec2i id_pt = wui_tk_rect2i_center(id_box.widget.bounds);
    assert(!dispatch_motion(&surface, id_pt.x, id_pt.y, 1450u));
    assert(wui_tk_color_to_argb32(id_box.widget.style.bg_color) == 0xFF00AA55u);

    assert(bystander.style_changes == 0u);

    wui_tk_scene_destroy(&scene);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root.widget);
    wui_tk_css_sheet_clear(&sheet);
}

typedef struct self_free_probe {
    wui_tk_box *victim;
    unsigned freed;
} self_free_probe;

static bool free_on_leave(
    wui_tk_widget *widget,
    const wui_tk_ui_event *event,
    void *userdata) {
    self_free_probe *probe = userdata;
    if (event->kind == WUI_TK_EVENT_POINTER &&
        event->data.pointer.kind == WUI_TK_POINTER_LEAVE &&
        probe->victim) {
        wui_tk_box *dead = probe->victim;
        probe->victim = NULL;
        probe->freed++;
        wui_tk_widget_destroy(widget);
        free(dead);
    }
    return false;
}

static bool free_on_focus_out(
    wui_tk_widget *widget,
    const wui_tk_ui_event *event,
    void *userdata) {
    self_free_probe *probe = userdata;
    if (event->kind == WUI_TK_EVENT_FOCUS_OUT && probe->victim) {
        wui_tk_box *dead = probe->victim;
        probe->victim = NULL;
        probe->freed++;
        wui_tk_widget_destroy(widget);
        free(dead);
    }
    return false;
}

/* Caller-owned widgets freed inside LEAVE or FOCUS_OUT must not trigger UAF,
 * and removing a hovered child must clear :hover on its surviving parent. */
static void caller_owned_self_free_and_child_removal_test(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".hover-parent { background: #101010; }"
        ".hover-parent:hover { background: #204060; }"
        ".hover-parent:focus { border-color: #306090; }")) == WUI_TK_OK);

    wui_tk_box root = {0};
    wui_tk_box_init(&root);
    wui_tk_box_set_direction(&root, WUI_TK_BOX_COLUMN);

    wui_tk_box parent = {0};
    wui_tk_box_init(&parent);
    assert(wui_tk_widget_set_class(&parent.widget, "hover-parent") == WUI_TK_OK);
    wui_tk_widget_set_fixed_size(&parent.widget, wui_tk_vec2i_make(160, 40));
    assert(wui_tk_widget_add_child(&root.widget, &parent.widget));

    /* 1. Caller-owned widget freed inside POINTER_LEAVE during dispatch_pointer(). */
    wui_tk_box *leave_victim = calloc(1u, sizeof(*leave_victim));
    assert(leave_victim);
    wui_tk_box_init(leave_victim);
    assert(!leave_victim->widget.impl.owns_storage);
    wui_tk_widget_set_fixed_size(&leave_victim->widget, wui_tk_vec2i_make(80, 24));
    self_free_probe leave_probe = { .victim = leave_victim };
    wui_tk_widget_set_event_handler(&leave_victim->widget, free_on_leave, &leave_probe);
    assert(wui_tk_widget_add_child(&parent.widget, &leave_victim->widget));

    host_counter host = {0};
    wui_tk_surface surface = {0};
    init_surface(&surface, &host, &root.widget, &sheet, wui_tk_vec2i_make(300, 200));

    wui_tk_vec2i pt = wui_tk_rect2i_center(leave_victim->widget.bounds);
    assert(!dispatch_motion(&surface, pt.x, pt.y, 1u));
    assert((wui_tk_widget_style_pseudo(&parent.widget) & WUI_TK_CSS_PSEUDO_HOVER) != 0u);
    assert(wui_tk_color_to_argb32(parent.widget.style.bg_color) == 0xFF204060u);

    /* Leaving destroys and frees leave_victim inside LEAVE; parent must revert cleanly. */
    assert(!dispatch_leave(&surface, 2u));
    assert(leave_probe.freed == 1u);
    assert((wui_tk_widget_style_pseudo(&parent.widget) & WUI_TK_CSS_PSEUDO_HOVER) == 0u);
    assert(wui_tk_color_to_argb32(parent.widget.style.bg_color) == 0xFF101010u);

    /* 2. Caller-owned focusable widget freed inside FOCUS_OUT during wui_tk_surface_focus(). */
    wui_tk_box *focus_victim = calloc(1u, sizeof(*focus_victim));
    assert(focus_victim);
    wui_tk_box_init(focus_victim);
    assert(!focus_victim->widget.impl.owns_storage);
    wui_tk_widget_set_focusable(&focus_victim->widget, true);
    wui_tk_widget_set_fixed_size(&focus_victim->widget, wui_tk_vec2i_make(80, 24));
    self_free_probe focus_probe = { .victim = focus_victim };
    wui_tk_widget_set_event_handler(&focus_victim->widget, free_on_focus_out, &focus_probe);
    assert(wui_tk_widget_add_child(&parent.widget, &focus_victim->widget));
    wui_tk_surface_prepare(&surface);

    wui_tk_surface_focus(&surface, &focus_victim->widget);
    assert((wui_tk_widget_style_pseudo(&parent.widget) & WUI_TK_CSS_PSEUDO_FOCUS) != 0u);
    wui_tk_surface_focus(&surface, NULL);
    assert(focus_probe.freed == 1u);
    assert((wui_tk_widget_style_pseudo(&parent.widget) & WUI_TK_CSS_PSEUDO_FOCUS) == 0u);

    /* 3. Caller-owned hovered widget freed inside LEAVE triggered by wui_tk_surface_forget(). */
    wui_tk_box *forget_victim = calloc(1u, sizeof(*forget_victim));
    assert(forget_victim);
    wui_tk_box_init(forget_victim);
    wui_tk_widget_set_fixed_size(&forget_victim->widget, wui_tk_vec2i_make(80, 24));
    self_free_probe forget_probe = { .victim = forget_victim };
    wui_tk_widget_set_event_handler(&forget_victim->widget, free_on_leave, &forget_probe);
    assert(wui_tk_widget_add_child(&parent.widget, &forget_victim->widget));
    wui_tk_surface_prepare(&surface);

    pt = wui_tk_rect2i_center(forget_victim->widget.bounds);
    assert(!dispatch_motion(&surface, pt.x, pt.y, 10u));
    assert((wui_tk_widget_style_pseudo(&parent.widget) & WUI_TK_CSS_PSEUDO_HOVER) != 0u);
    wui_tk_widget_set_hidden(&forget_victim->widget, true);
    assert(forget_probe.freed == 1u);
    assert((wui_tk_widget_style_pseudo(&parent.widget) & WUI_TK_CSS_PSEUDO_HOVER) == 0u);

    /* 4. Removing a hovered child under a .hover-parent:hover ancestor clears parent :hover. */
    wui_tk_box child = {0};
    wui_tk_box_init(&child);
    wui_tk_widget_set_event_handler(&child.widget, quiet_event, NULL);
    wui_tk_widget_set_fixed_size(&child.widget, wui_tk_vec2i_make(80, 24));
    assert(wui_tk_widget_add_child(&parent.widget, &child.widget));
    wui_tk_surface_prepare(&surface);

    pt = wui_tk_rect2i_center(child.widget.bounds);
    assert(!dispatch_motion(&surface, pt.x, pt.y, 20u));
    assert((wui_tk_widget_style_pseudo(&parent.widget) & WUI_TK_CSS_PSEUDO_HOVER) != 0u);
    assert(wui_tk_color_to_argb32(parent.widget.style.bg_color) == 0xFF204060u);

    assert(wui_tk_widget_remove_child(&parent.widget, &child.widget));
    wui_tk_surface_prepare(&surface);
    assert((wui_tk_widget_style_pseudo(&parent.widget) & WUI_TK_CSS_PSEUDO_HOVER) == 0u);
    assert(wui_tk_color_to_argb32(parent.widget.style.bg_color) == 0xFF101010u);

    wui_tk_widget_destroy(&child.widget);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root.widget);
    wui_tk_css_sheet_clear(&sheet);
}

typedef struct pointer_counter {
    unsigned motions;
    unsigned leaves;
} pointer_counter;

static bool count_root_pointer(
    wui_tk_widget *widget,
    const wui_tk_ui_event *event,
    void *userdata) {
    (void)widget;
    pointer_counter *c = userdata;
    if (event->kind == WUI_TK_EVENT_POINTER) {
        if (event->data.pointer.kind == WUI_TK_POINTER_MOTION) {
            c->motions++;
        } else if (event->data.pointer.kind == WUI_TK_POINTER_LEAVE) {
            c->leaves++;
        }
    }
    return false;
}

/* Parent-attached modal menu_layer and cmd_palette must isolate root's event
 * handler from MOTION and LEAVE events while open. */
static void modal_pointer_isolation_test(void) {
    /* 1. Parent-attached menu_layer. */
    {
        wui_tk_widget root = {0};
        wui_tk_widget_init(&root, NULL, NULL);
        pointer_counter root_ev = {0};
        wui_tk_widget_set_event_handler(&root, count_root_pointer, &root_ev);

        wui_tk_menu menu = {0};
        wui_tk_menu_init(&menu);
        wui_tk_menu_layer layer = {0};
        wui_tk_menu_layer_init(&layer, &menu);
        assert(wui_tk_widget_add_child(&root, &layer.widget));

        host_counter host = {0};
        wui_tk_surface surface = {0};
        init_surface(&surface, &host, &root, NULL, wui_tk_vec2i_make(320, 240));

        const wui_tk_menu_item items[] = {
            { .label = "Copy", .action = 1 },
            { .label = "Paste", .action = 2 },
        };
        assert(wui_tk_menu_open(&menu, items, 2));
        wui_tk_surface_prepare(&surface);
        root_ev = (pointer_counter){0};

        wui_tk_rect2i row = wui_tk_list_item_rect(&menu.levels[0].list, 0);
        wui_tk_vec2i c = wui_tk_rect2i_center(row);
        assert(!dispatch_motion(&surface, c.x, c.y, 1u));
        assert(!dispatch_motion(&surface, c.x + 2, c.y, 2u));
        assert(!dispatch_motion(&surface, 300, 220, 3u));
        assert(!dispatch_leave(&surface, 4u));

        /* Direct wui_tk_widget_event() must also stop bubbling at the modal. */
        wui_tk_ui_event raw_motion = wui_tk_ui_event_pointer((wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_MOTION,
            .pos = wui_tk_vec2i_make(300, 220),
        }, 5u);
        (void)wui_tk_widget_event(&root, &raw_motion);

        assert(root_ev.motions == 0u && root_ev.leaves == 0u);

        wui_tk_menu_close(&menu);
        wui_tk_surface_destroy(&surface);
        wui_tk_widget_destroy(&root);
        wui_tk_menu_destroy(&menu);
    }

    /* 2. Parent-attached cmd_palette. */
    {
        wui_tk_widget root = {0};
        wui_tk_widget_init(&root, NULL, NULL);
        pointer_counter root_ev = {0};
        wui_tk_widget_set_event_handler(&root, count_root_pointer, &root_ev);

        wui_tk_cmd_palette palette = {0};
        assert(wui_tk_cmd_palette_init(&palette));
        assert(wui_tk_widget_add_child(&root, &palette.widget));

        host_counter host = {0};
        wui_tk_surface surface = {0};
        init_surface(&surface, &host, &root, NULL, wui_tk_vec2i_make(400, 300));

        const wui_tk_palette_cmd cmds[] = {
            { .label = "Open File", .action = 1 },
            { .label = "Save File", .action = 2 },
        };
        assert(wui_tk_cmd_palette_open(&palette, cmds, 2));
        wui_tk_surface_prepare(&surface);
        wui_tk_surface_prepare(&surface);
        root_ev = (pointer_counter){0};

        wui_tk_vec2i inside = wui_tk_rect2i_center(palette.widget.bounds);
        assert(!dispatch_motion(&surface, inside.x, inside.y, 1u));
        assert(!dispatch_motion(&surface, 2, 2, 2u));
        assert(!dispatch_leave(&surface, 3u));

        wui_tk_ui_event raw_motion = wui_tk_ui_event_pointer((wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_MOTION,
            .pos = wui_tk_vec2i_make(2, 2),
        }, 4u);
        (void)wui_tk_widget_event(&root, &raw_motion);

        assert(root_ev.motions == 0u && root_ev.leaves == 0u);

        wui_tk_cmd_palette_close(&palette);
        wui_tk_surface_destroy(&surface);
        wui_tk_widget_destroy(&root);
    }
}

static const wui_tk_menu_item *submenu_provider(void *userdata, int32_t action, int32_t *n) {
    (void)userdata;
    if (action == 10) {
        static const wui_tk_menu_item sub[] = {
            { .label = "Dark", .action = 100 },
            { .label = "Light", .action = 101 },
        };
        *n = 2;
        return sub;
    }
    *n = 0;
    return NULL;
}

/* Closing a submenu via keyboard while the pointer stays on the submenu row
 * must re-arm the hover-delay timer on subsequent motion within that row
 * without requesting extra frames once armed. */
static void menu_submenu_reopen_after_keyboard_close_test(void) {
    wui_tk_widget root = {0};
    wui_tk_widget_init(&root, NULL, NULL);
    wui_tk_menu menu = {0};
    wui_tk_menu_init(&menu);
    wui_tk_menu_set_submenu_provider(&menu, submenu_provider, NULL);
    wui_tk_menu_layer layer = {0};
    wui_tk_menu_layer_init(&layer, &menu);
    wui_tk_menu_layer_set_origin(&layer, wui_tk_vec2i_make(20, 20));
    assert(wui_tk_widget_add_child(&root, &layer.widget));

    host_counter host = {0};
    wui_tk_surface surface = {0};
    init_surface(&surface, &host, &root, NULL, wui_tk_vec2i_make(400, 300));

    const wui_tk_menu_item items[] = {
        { .label = "Copy", .action = 1 },
        { .label = "Theme", .action = 10, .flags = WUI_TK_LIST_ITEM_SUBMENU },
    };
    assert(wui_tk_menu_open(&menu, items, 2));
    wui_tk_surface_prepare(&surface);

    wui_tk_rect2i trigger = wui_tk_list_item_rect(&menu.levels[0].list, 1);
    wui_tk_vec2i c = wui_tk_rect2i_center(trigger);
    assert(!dispatch_motion(&surface, c.x, c.y, 1000u));
    (void)wui_tk_surface_tick(&surface, 1000u);
    uint64_t dl = wui_tk_surface_next_deadline(&surface);
    assert(dl > 1000u);
    (void)wui_tk_surface_tick(&surface, dl);
    wui_tk_surface_prepare(&surface);
    assert(menu.state.n_levels == 2);

    /* Close submenu via Escape while pointer remains on the submenu row. */
    wui_tk_ui_event esc = wui_tk_ui_event_key((wui_tk_key_event){
        .key = WUI_TK_UI_KEY_ESCAPE,
        .action = WUI_TK_UI_KEY_PRESS,
    }, dl + 10u);
    assert(wui_tk_surface_dispatch(&surface, &esc));
    wui_tk_surface_prepare(&surface);
    (void)wui_tk_surface_tick(&surface, dl + 10u);
    assert(menu.state.n_levels == 1);
    assert(wui_tk_list_hovered(&menu.levels[0].list) == 1);
    assert(wui_tk_surface_next_deadline(&surface) == 0u);
    (void)wui_tk_surface_take_frame_request(&surface);
    host.frame_requests = 0u;

    /* Next motion inside the same row re-arms pending_level and requests one frame. */
    uint64_t t_rearm = dl + 20u;
    assert(!dispatch_motion(&surface, c.x + 2, c.y, t_rearm));
    assert(wui_tk_surface_frame_pending(&surface));
    (void)wui_tk_surface_tick(&surface, t_rearm);
    uint64_t dl2 = wui_tk_surface_next_deadline(&surface);
    assert(dl2 > t_rearm);

    /* Steady motion while already armed produces 0 extra frame requests. */
    (void)wui_tk_surface_take_frame_request(&surface);
    host.frame_requests = 0u;
    for (int i = 0; i < 10; i++) {
        assert(!dispatch_motion(&surface, c.x + (i % 4), c.y, t_rearm + 1u + (uint64_t)i));
    }
    assert(host.frame_requests == 0u);
    assert(!wui_tk_surface_frame_pending(&surface));

    /* Advancing to dl2 refreshes the debounced deadline; advancing to that
     * deadline re-opens the submenu. */
    (void)wui_tk_surface_tick(&surface, dl2);
    uint64_t dl3 = wui_tk_surface_next_deadline(&surface);
    assert(dl3 > dl2);
    (void)wui_tk_surface_tick(&surface, dl3);
    wui_tk_surface_prepare(&surface);
    assert(menu.state.n_levels == 2);

    wui_tk_menu_close(&menu);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root);
    wui_tk_menu_destroy(&menu);
}

int main(void) {
    plain_label_and_scrollview_zero_redraws_test();
    secondary_widgets_motion_leave_hygiene_test();
    interactive_hover_and_style_pruning_test();
    caller_owned_self_free_and_child_removal_test();
    modal_pointer_isolation_test();
    menu_submenu_reopen_after_keyboard_close_test();
    wui_tk_ui_shutdown();
    return 0;
}
