# Build a window screen

A retained screen mounts a declarative widget view (`wui_tk/view.h`, `wui_tk/widgets.h`) into a YASL host window (`wui_tk/host_yasl.h`). The `ui` module never includes `yasl` headers; only host and application code opens windows and mounts window content. Single-window applications can pass a constructor-owned retained widget tree directly to `wui_tk_app_run()` (`wui_tk/app.h`), as in `examples/counter.c`.

| Header | Application API |
|---|---|
| `wui_tk/app.h` | Single-window runner, built-in widgets, themes, callbacks, and timers |
| `wui_tk/widgets.h` | Built-in widget constructors, handles, and control state |
| `wui_tk/view.h` | Widget trees, callback tables, surfaces, and declarative views |
| `wui_tk/custom.h` | Logical widget geometry, drawing, text, and device-pixel conversions |
| `wui_tk/css.h` | Stylesheets, diagnostics, and resolved styles |
| `wui_tk/host_yasl.h` | Multi-window hosts and applications with their own event loop |

## Create and mount the screen

This example mounts a declarative view into an open `wui_tk_yasl_window`. When the application opens the window with `wui_tk_yasl_window_open()`, it supplies a `wui_tk_yasl_frame_composer` callback in `wui_tk_yasl_open_spec.compose`. That composer calls `wui_tk_yasl_ui_build_frame()` to build the UI scene, submits the scene to the renderer, and finishes the frame with `wui_tk_yasl_ui_frame_done()`. Screen code neither renders frames nor dispatches native input directly.

```c
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include "wui_tk/host_yasl.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

enum example_action {
    EXAMPLE_APPLY = 1,
};

struct example_screen {
    struct wui_tk_view *view;
    wui_tk_input *name;
    wui_tk_label *result;
};

static bool example_action(wui_tk_widget *source,
                           const wui_tk_action *action, void *userdata)
{
    (void)source;
    struct example_screen *screen = userdata;
    if (action->kind != WUI_TK_ACTION_ACTIVATE || action->id != EXAMPLE_APPLY) {
        return false;
    }
    if (wui_tk_label_set_text(screen->result, wui_tk_input_text(screen->name)) != WUI_TK_OK) {
        fprintf(stderr, "example: cannot update the result\n");
    }
    return true;
}

static void example_destroy(wui_tk_yasl_window *window)
{
    struct example_screen *screen = wui_tk_yasl_ui_content(window);
    wui_tk_view_destroy(screen->view);
    free(screen);
}

bool example_mount(wui_tk_yasl_window *window)
{
    struct example_screen *screen = calloc(1u, sizeof(*screen));
    if (!screen) {
        return false;
    }

    const wui_tk_node_desc children[] = {
        { .kind = WUI_TK_NODE_INPUT,
          .key = WUI_TK_LIT("name"),
          .bind.input = &screen->name,
          .props.input = { .accessible_name = WUI_TK_LIT("Name") } },
        { .kind = WUI_TK_NODE_BUTTON,
          .action_id = EXAMPLE_APPLY,
          .props.button = { .text = WUI_TK_LIT("Apply") } },
        { .kind = WUI_TK_NODE_LABEL,
          .key = WUI_TK_LIT("result"),
          .id_name = WUI_TK_LIT("result"),
          .bind.label = &screen->result },
    };
    const wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .class_name = WUI_TK_LIT("example"),
        .children = children,
        .child_count = sizeof(children) / sizeof(children[0]),
        .on_action = example_action,
        .action_userdata = screen,
    };
    wui_tk_view_diagnostic diagnostic = {0};
    screen->view = wui_tk_view_mount(&root, &diagnostic);
    if (!screen->view) {
        wui_tk_str key = (diagnostic.node && diagnostic.node->key.len > 0u)
            ? diagnostic.node->key : WUI_TK_LIT("unknown");
        wui_tk_str detail = diagnostic.detail.len > 0u
            ? diagnostic.detail : WUI_TK_LIT("No details");
        fprintf(stderr, "example: %s: %.*s (node: %.*s)\n",
                wui_tk_view_error_message((wui_tk_view_error)diagnostic.error),
                (int)detail.len, detail.data,
                (int)key.len, key.data);
        free(screen);
        return false;
    }

    const wui_tk_yasl_ui_spec spec = {
        .name = "example",
        .root = wui_tk_view_root(screen->view),
        .content = screen,
        .destroy = example_destroy,
    };
    if (!wui_tk_yasl_ui_mount(window, &spec)) {
        wui_tk_view_destroy(screen->view);
        free(screen);
        return false;
    }
    return true;
}
```

The application calls `example_mount()` after `wui_tk_yasl_window_open()` succeeds, closes the window with `wui_tk_yasl_window_close()` if mounting fails, and applies base and theme stylesheets with `wui_tk_yasl_ui_set_style()` once mounted.

`wui_tk_view_mount()` copies all descriptor string slices during mounting, so local descriptor structs and child arrays can leave scope immediately afterward. Pass child descriptors through `.children` and `.child_count`, defining nested child arrays in separate `const wui_tk_node_desc` variables. The view owns its widget storage, while the screen struct owns the view and action userdata. After a successful `wui_tk_yasl_ui_mount()`, window teardown detaches `spec.root` from the window root and then invokes `example_destroy()`. If mounting fails, the caller retains ownership of the screen and releases both the view and the screen struct. Keep callback userdata alive until dispatch returns, and never destroy the view from inside an action callback.

Set the `.bind` field that matches the node kind, such as `.bind.input = &screen->name`, to receive a borrowed control handle. A successful mount or update writes the handle; a failed call leaves the slot unchanged. Keep the slot alive while bound and supply it again on updates. Use the handle for control-specific setters and `wui_tk_input_widget(screen->name)` for operations on the base widget.

Use `wui_tk_view_find_key(screen->view, WUI_TK_LIT("name"))` to borrow the base widget by key. The lookup works for any node kind and returns `NULL` for an empty key or a key without a mounted widget. Use a typed binding instead of casting the result. Nonempty view keys must be unique within a view. Use `@key` in the inspector to select a widget by view key. Set `id_name` separately for CSS `#id` rules and `#id` inspector selectors.

`wui_tk_view_update()` reconciles a mounted view against a new descriptor tree. A descriptor with a key matches the mounted sibling node carrying the same key; a descriptor without a key matches the mounted node at the same child index. Matched nodes must share the same `wui_tk_node_kind`. A matched widget keeps its focus, hover state, and edit state while receiving the updated text, disabled state, and style identity. Unmatched descriptors allocate new widgets, removed nodes destroy their widgets and clear their bound handle slots, and children adopt the new descriptor order. A `WUI_TK_NODE_WIDGET` node reuses its widget only when the updated descriptor supplies the identical widget pointer; a different pointer replaces the node. An action handler can call `wui_tk_view_update()`, and the view defers freeing removed node storage via `wui_tk_surface_post()` until dispatch ends. Pass a `wui_tk_view_diagnostic` pointer to `wui_tk_view_update()` to inspect failure details; a failed update preserves the mounted tree, though matched widgets can keep property changes applied before the failing node.

A `WUI_TK_NODE_LIST` node owns a `wui_tk_list` whose CSS style class comes from `class_name`. Use `.bind.list` for the list handle and `wui_tk_list_widget()` for its base widget.

A `WUI_TK_NODE_MENU` node owns a `wui_tk_menu` and its `wui_tk_menu_layer`. Use `.bind.menu` for the menu handle. Looking up the node by key returns the layer's widget, not the menu handle. To display the menu over screen content, pass the layer's widget to `wui_tk_surface_add_overlay()`. The menu opens when `props.menu.count > 0` and closes when `props.menu.count == 0`.

The view registers a destroy observer on every widget it owns. If external code destroys a view-owned widget, the view clears its internal pointer and the current typed slot if the slot still contains the handle. A subsequent `wui_tk_view_update()` can recreate the node.

When `wui_tk_view_mount()` or `wui_tk_view_update()` fails with a non-`NULL` `out_diag`, the diagnostic records an error code (`wui_tk_view_error`), a detail slice (`detail`), and, when applicable, a borrowed `node` pointer into the input descriptor tree. Read `diagnostic.node` before the descriptor tree leaves scope, and call `wui_tk_view_error_message()` for a static description of the error code. A `WUI_TK_NODE_DROPDOWN` opens its popup on the surface overlay layer so the popup can extend outside scrollviews. `wui_tk_view_root()` returns the root `wui_tk_widget` of the mounted view.

## Client-side window decorations

The YASL host does not draw a title bar. On Linux, set `wui_tk_yasl_open_spec.client_decorations` to request a window without a system frame. Read `yasl_surface_get_info(wui_tk_yasl_window_surface(window)).state` after configuration and when the window state changes. The compositor can select a different mode from the request.

| State or operation | Application responsibility |
|---|---|
| `YASL_STATE_CSD` | Draw the controls. `wui_tk_chrome_detect_layout()` reports the platform style, side, and button order. Hide duplicate controls when the system supplies a frame. |
| Draggable title area | After layout, pass the noninteractive title rectangles in device pixels to `wui_tk_yasl_window_set_titlebar_areas()`. Exclude buttons, menus, and inputs. A count of zero disables these gestures. |
| Mounted Linux window with client decorations | With an area registered, the host starts a system move on a primary mouse press in the title, toggles maximize on a double-click, and drives resize edges and resize cursors. Menus, modals, and pointer capture take precedence. |
| Maximized, tiled, or fullscreen | Use square corners. The host disables edge resizing. Hide client window controls in fullscreen mode. |
| Floating Wayland window | For rounded corners, leave the host background transparent and clip content to the rounded root. Vulkan requests premultiplied alpha when the surface supports it. |
| macOS title bar overlay | Set `titlebar_overlay` instead and reserve the native control bounds in device pixels from `wui_tk_yasl_window_titlebar()`. Do not paint duplicate buttons. |

For native geometry, `wui_tk_yasl_ui_display_scale(window, &viewport_px)` returns the number of device pixels per logical pixel and writes the viewport size in device pixels. Pass native dimensions directly to `wui_tk_widget_set_fixed_size_px()` to avoid scaling them twice.

## Actions and state

The source widget's generic action handler runs first. If the handler is absent or returns `false`, the source's matching typed callback consumes the action. If neither consumes it, the action bubbles to generic ancestor handlers until a handler returns `true`. Each `wui_tk_action` carries a kind, an integer `id`, an item `index`, an extra `arg`, a `pos` coordinate, and a `WUI_TK_UI_MOD_*` `modifiers` mask, with each widget populating the fields relevant to its action ([Actions](ui-library-state.md#actions)).

An enabled `wui_tk_input` emits `WUI_TK_ACTION_CHANGE` for user and accessibility edits. The initial, unmodified Enter press outside IME composition emits `WUI_TK_ACTION_ACTIVATE` with the input's action ID, even if the ID is zero and no `wui_tk_input_on_submit()` callback is registered. A form can consume the action and move focus without triggering a duplicate `WUI_TK_ACTION_COMMIT`. If no handler consumes the action, the input preserves the pending edit for commit on focus loss. If a handler already moved focus, the input commits the unchanged edit before Enter bubbles as a key event.

`wui_tk_input_set_text()` loads a value without emitting a change action: unchanged normalized text preserves the caret, selection, undo history, and pending commit, while a different value replaces the text, clears undo history, and moves the caret to the end. Multi-window SDL3 hosts can wire clipboard, IME, and double-click callbacks with `wui_tk_host_sdl3_surface_host()` and forward per-window `SDL_Event` values into a `wui_tk_surface` with `wui_tk_host_sdl3_dispatch_surface_event()` (`wui_tk/host_sdl3.h`).

Call `wui_tk_yasl_host_request_close()` to trigger the host's close hook, or `wui_tk_yasl_window_close()` to close the window directly. Never free the screen struct or its view from inside an input or action callback; keep callback userdata and widgets valid until the callback returns.

## SVG buttons

Use a meaningful label even when the button shows only an icon. The inspector and accessibility tree retain that label. The automatic tooltip follows the label unless the application supplies its own tooltip. A button still uses the standard activation and focus behavior.

```c
wui_tk_button *pause = wui_tk_button_new(toolbar, "Pause");
if (pause) {
    wui_tk_button_set_icon(pause, WUI_TK_SVG_PAUSE);
    wui_tk_widget_set_disabled(wui_tk_button_widget(pause), !playing);
}
```

Choose an icon from `wui_tk_svg_icon_id` in `wui_tk/widgets.h`. Pass `WUI_TK_SVG_NONE` to display the text again. Set or query disabled state through the base widget, including for labels, toggles, and sliders.

## Tooltips

Give a control a tooltip with the descriptor's `tooltip` field, or call `wui_tk_widget_set_tooltip()` on a widget built with a `_new()` constructor. The toolkit copies the string and shows it after the pointer rests on the control for the hover delay. A disabled control also shows its tooltip, so the tooltip can explain why the control is disabled.

```c
{ .kind = WUI_TK_NODE_BUTTON,
  .action_id = EXAMPLE_APPLY,
  .tooltip = WUI_TK_LIT("Copy the name into the result label"),
  .props.button = { .text = WUI_TK_LIT("Apply") } },
```

A theme sheet recolors tooltips through `--tooltip-bg`, `--tooltip-fg`, and `--tooltip-border`; [Tooltips](ui-library-state.md#tooltips) specifies timing, hide rules, region callbacks for custom-painted widgets, and placement.

## Style and inspect

Style screens with CSS. The application owns the `wui_tk_css_sheet` instances and passes them to `wui_tk_yasl_ui_set_style(window, sheet, theme_sheet, background)` after mounting and whenever the theme changes, keeping both sheets alive while the window uses them. Resolved CSS properties override C widget defaults:

```css
.example { flex-direction: column; align-items: stretch; padding: 12px; gap: 8px; }
#result { color: #ffffff; }
```

The stylesheet parser supports a subset of CSS including `:root` custom properties, `var()` references with fallback values, and `color-mix(in srgb, ...)`. A theme sheet can override `:root` variables to recolor default widget rules from `assets/ui/core.css`:

```css
:root { --accent: #3daee9; --surface: #141618; }
.panel { background: var(--surface, #1e1e2e); border-color: var(--accent); }
```

Set the screen font with CSS on the root widget class. The font properties inherit, so built-in widgets below the root, overlays such as command palettes, and dropdown popups draw their text in that font unless a rule for a widget or part sets its own:

```css
.example { font-family: "Inter", system-ui, sans-serif; font-size: 13px; }
#result { font-weight: 600; }
```

The YASL host attaches the host font session (`wui_tk_yasl_host_set_fonts()`) to every window and popup menu surface and starts a font frame before building each UI frame, so screen text renders proportionally without further setup; a fontless host keeps cell-metric text. `wui_tk_app_run()` attaches its session the same way. An application that drives a `wui_tk_surface` from its own event loop attaches a session with `wui_tk_surface_set_fonts()` and follows the per-frame order in [Text and fonts](ui-library-state.md#text-and-fonts).

[Flex layout](ui-library-state.md#flex-layout) specifies sizing, wrapping, alignment, and spacing rules.

Enable scrolling on any container with CSS instead of a scroll-view widget. A column that grows to the window height and scrolls its rows vertically requires one rule; the toolkit clamps the offset, paints overlay scrollbars, and processes wheel input, scrollbar dragging, Page Up and Page Down, and focus reveal:

```css
.results { flex-direction: column; height: grow; overflow-y: auto; }
.results .scrollbar-thumb { background: var(--accent); }
```

As in CSS, the x axis of that list computes to `auto`. Its rows receive at most the list's width (all of it with `align-items: stretch`) unless a row sets a larger `width` or `min-width`, so labels wrap and a flex row shrinks its items to fit; the list scrolls horizontally only when content extends past that width, such as a row with a fixed width wider than the list or a row of fixed-width cells. Set `min-width: max-content` on the rows to scroll them horizontally at their full width instead. The rows keep their content height and the list scrolls them, while a child with `height: grow` and `overflow-y: auto` takes the space that its siblings leave and scrolls on its own. A label in a scrolling row keeps its unwrapped width, because `wui_tk` does not compute a CSS min-content size; set `min-width: 0` or a `max-width` on the label to let it shrink and wrap. Use `overflow: hidden` for a box that clips and that only the application and focus reveal scroll, and `overflow: clip` for a box that never scrolls. Read or set the offset with `wui_tk_widget_scroll_offset()` and `wui_tk_widget_set_scroll_offset()`, reveal a row with `wui_tk_widget_scroll_into_view()`, and intercept `WUI_TK_ACTION_SCROLL` in an action handler to follow user scrolling. [Scrolling](ui-library-state.md#scrolling) specifies scrollbar parts, input rules, and the virtual-content hook for widgets that paint their own long content.

Parse stylesheets with `wui_tk_css_parse_with_diagnostics()` to receive diagnostics for unknown properties, invalid values, syntax errors, and unsupported selectors via `wui_tk_css_diagnostic_fn`; `wui_tk_css_parse()` ignores non-fatal diagnostics while still returning `WUI_TK_ERR_VALIDATION` when validation errors occur.

To inspect a live YASL host application, start the inspector server in host code with `wui_tk_yasl_debug_server_start(loop, host, socket_path)` (`wui_tk/host_yasl_inspector.h`), or evaluate inspector commands in-process with `wui_tk_yasl_debug_eval()`. Consumer applications such as `wsap_term` expose this socket via a CLI flag and helper script:

```sh
./my_app --debug-socket ./debug.sock &
export WSAP_DEBUG_SOCKET=./debug.sock
wsap-debug windows
```

Select the target window index `N` from the `windows` response and send inspection commands over the socket:

```sh
wsap-debug tree -w N --depth 4
wsap-debug widget -w N '@name'
wsap-debug lint -w N
wsap-debug screenshot -w N ./example.png
```

`tree` reports widget bounds, flags, pending invalidation, and the scroll offset of scroll containers. `widget` reports resolved CSS styles and `debug_parts` sub-regions, including the `scrollbar` and `scrollbar-thumb` parts of a scroll container. Run `lint` on modified screens to verify zero findings. Consumers such as `wsap_term` also document headless inspection, input injection, and scene capture workflows built on `wui_tk/host_yasl_inspector.h`.

## Follow desktop colors on Linux

For a single window, set `wui_tk_app_desc.theme` to the fallback preset and
assign this function to `start`. When the app has its own theme preference,
call it only for the desktop option.

```c
#include <wui_tk/app.h>

static void follow_colors(wui_tk_app *app, void *userdata) {
    (void)userdata;
    if (!wui_tk_platform_prefers_high_contrast()) {
        (void)wui_tk_app_follow_desktop_theme(app);
    }
}
```

Use variables such as `var(--bg)`, `var(--text)`, and `var(--accent)` in
application CSS. For custom drawing, read `wui_tk_widget_palette(widget)`
in the paint callback. Calling `wui_tk_app_set_theme()` returns the window
to a fixed theme. The YASL host tracks changes automatically. On other
Linux hosts, call `wui_tk_app_follow_desktop_theme()` again to refresh.

A desktop publishes a complete, resolved palette with
`wui_tk_desktop_theme_publish()` from [desktop.h](../include/wui_tk/desktop.h).
It replaces `$XDG_CONFIG_HOME/wui_tk/desktop.css` atomically, using
`~/.config` when the configuration directory is unset. The reader imports
only named colors and the light or dark setting. The application controls
its own selectors, spacing, fonts, and layout.

For a custom YASL event loop, register `wui_tk_yasl_watch_desktop_theme()`
before the first load. Call `wui_tk_desktop_theme_load()` at startup and
in the callback. On success, use the palette directly or call
`wui_tk_css_append_desktop_theme()` on a fresh copy of the app stylesheet.
Keep the last good colors on a read or validation error. Restore the app
defaults on `WUI_TK_ERR_NOT_FOUND`. Remove the watch with
`wui_tk_fs_watch_remove()` before destroying the loop or callback context.

## Custom widgets in a view

Use `WUI_TK_NODE_WIDGET` to embed a caller-initialized custom widget. This color swatch leaves a gap of 2 logical pixels around the fill. It shows a tooltip over the fill but not in the gap. `wui_tk_custom_contains()` tests the edges that the canvas rounds to device pixels, so the tooltip matches the fill at fractional scales.

```c
#include "wui_tk/custom.h"

static wui_tk_rect2f swatch_fill(wui_tk_rect2f bounds)
{
    return wui_tk_rect2f_inset(bounds, 2.0f);
}

static void swatch_paint(const wui_tk_widget *widget, wui_tk_canvas *canvas)
{
    (void)widget;
    wui_tk_canvas_rect(canvas, swatch_fill(canvas->bounds), wui_tk_rgb(61, 174, 233));
}

static const char *swatch_tooltip(const wui_tk_widget *widget, wui_tk_vec2f pos)
{
    wui_tk_rect2f fill = swatch_fill(wui_tk_custom_bounds(widget));
    return wui_tk_custom_contains(widget, fill, pos) ? "#3DAEE9" : NULL;
}

static const wui_tk_widget_ops swatch_ops = {
    .name = "swatch",
    .paint = swatch_paint,
    .tooltip = swatch_tooltip,
};
```

Add a `wui_tk_widget swatch` member to the screen struct. Initialize it once, leave it detached until mounting, and include `control` in the view's child array. Reuse the same widget pointer on view updates.

```c
wui_tk_widget_init(&screen->swatch, &swatch_ops, NULL);
wui_tk_widget_set_fixed_size(&screen->swatch, wui_tk_vec2i_make(32, 24));
const wui_tk_node_desc control = {
    .kind = WUI_TK_NODE_WIDGET,
    .key = WUI_TK_LIT("custom"),
    .props.widget = &screen->swatch,
};
```

The caller owns the custom widget's backing storage and keeps it alive through `wui_tk_view_destroy()`. If mounting fails, the caller destroys the detached widget. Look up a mounted widget with `wui_tk_view_find_key(view, WUI_TK_LIT("custom"))`. Pass NUL-terminated class strings to `wui_tk_widget_set_class()` or supply classes, an ID, and a tag with `wui_tk_widget_set_style_identity()`. The toolkit copies the strings and preserves the widget's built-in classes. Related contracts: [Custom widgets](ui-library-state.md#custom-widgets) and [Lifetime](ui-library-state.md#lifetime).

For a scrollable viewport, prefer CSS `overflow: auto` to a custom wheel handler. For a custom scrolling model, call `wui_tk_scroll_delta(event, wui_tk_vec2f_splat(48))` in `.event` to move by 48 logical pixels per wheel notch or line and by the actual distance for touchpad gestures. Add both components to the content offset. [Custom scroll handlers](ui-library-state.md#custom-scroll-handlers) covers device-pixel and cell-based targets.

## Run a single window

Create controls with `_new(parent, ...)` and pass the detached root to `wui_tk_app_run()`. The runner takes ownership of a valid root once it accepts the descriptor, including on startup failure. Supply application CSS as a string and let the runner combine the core rules, the theme, and application rules. Use `wui_tk_app_set_theme()` to switch presets at runtime.

```c
wui_tk_widget *root = wui_tk_column_new(NULL);
if (!root) {
    return WUI_TK_ERR_OUT_OF_MEMORY;
}
wui_tk_label *heading = wui_tk_label_new(root, "Available releases");
if (!heading || wui_tk_widget_set_class(root, "app-root") != WUI_TK_OK) {
    wui_tk_widget_destroy(root);
    return WUI_TK_ERR_OUT_OF_MEMORY;
}
return wui_tk_app_run(&(wui_tk_app_desc){
    .title = "Release browser",
    .root = root,
    .theme = WUI_TK_THEME_DARK,
    .css = ".app-root { padding: 12px; background: var(--surface); }",
});
```

Use per-control callbacks such as `wui_tk_button_on_click()` and `wui_tk_input_on_submit()` for actions tied to a control. An ancestor action handler can dispatch on the source widget and action kind. List activation reports the current item index, so an application can look up its item directly.

Call widget and appearance APIs on the UI thread. Workers use `wui_tk_app_post()` with the handle from `start` to transfer completed work to the UI thread. Keep callback data alive through the callback or `stop`, and join workers in `stop`. Schedule deferred UI work with `wui_tk_app_timer()`. Callbacks and timers can run while the window is suspended.
