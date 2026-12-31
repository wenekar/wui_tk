# UI library

Include `wui_tk/view.h` and `wui_tk/widgets.h` to build a retained screen; `wui_tk/ui.h` declares `wui_tk_scene_ripple()` and `wui_tk_ui_shutdown()`. The surface (`wui_tk_surface`) manages layout, style, focus, and input dispatch. The retained widget tree manages composition and painting. Controls share one action callback type (`wui_tk_action_fn`), and built-in controls also offer typed callback helpers. Rows, columns, and stacks use the UI flex layout in `src/ui/layout.c`. [Build a window screen](ui-screen-guide.md) walks through a complete YASL window example.

## Build a screen

Describe a retained widget tree with `wui_tk_node_desc` values and mount the tree once with `wui_tk_view_mount()`. The returned `struct wui_tk_view` owns the widget storage and copies every descriptor string slice. The application owns the userdata passed to action and event callbacks, and must keep the view alive while the surface uses its widgets.

```c
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

struct settings_screen {
    struct wui_tk_view *view;
    wui_tk_input *search;
};

static bool action(wui_tk_widget *source,
                   const wui_tk_action *event, void *userdata)
{
    (void)source;
    struct settings_screen *screen = userdata;
    (void)screen;
    if (event->kind == WUI_TK_ACTION_ACTIVATE && event->id == 1) {
        return true;
    }
    return false;
}

static bool settings_init(struct settings_screen *screen,
                          wui_tk_surface *surface)
{
    const wui_tk_node_desc children[] = {
        { .kind = WUI_TK_NODE_INPUT,
          .key = WUI_TK_LIT("search"),
          .bind.input = &screen->search,
          .props.input = { .placeholder = WUI_TK_LIT("Search"),
                           .accessible_name = WUI_TK_LIT("Search") } },
        { .kind = WUI_TK_NODE_BUTTON,
          .key = WUI_TK_LIT("apply"),
          .action_id = 1,
          .props.button = { .text = WUI_TK_LIT("Apply") } },
    };
    const wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("settings"),
        .class_name = WUI_TK_LIT("settings"),
        .children = children,
        .child_count = sizeof(children) / sizeof(children[0]),
        .on_action = action,
        .action_userdata = screen,
    };
    screen->view = wui_tk_view_mount(&root, NULL);
    if (!screen->view) {
        return false;
    }
    if (!wui_tk_surface_set_root(surface, wui_tk_view_root(screen->view))) {
        wui_tk_view_destroy(screen->view);
        screen->view = NULL;
        return false;
    }
    return true;
}
```

Descriptor arrays and string slices must remain valid during `wui_tk_view_mount()`, after which the caller can discard them. `wui_tk_view_update()` reconciles a mounted view against a new descriptor tree and reuses each widget matched by key or child index ([Build a window screen](ui-screen-guide.md)). Pass a non-`NULL` `wui_tk_view_diagnostic` pointer to `wui_tk_view_mount()` or `wui_tk_view_update()` to inspect the error code, detail slice, and failing descriptor node. The diagnostic `node` pointer is borrowed from the input descriptor tree, so read it before the descriptor tree leaves scope.

Use the `.bind` field that matches the node kind to receive a borrowed control handle. In the example, the view writes `screen->search` on a successful mount or update. Keep the slot alive while bound and supply it again on updates. Removing the node or destroying the view clears the current slot if it still contains that handle. Call setters on the handle to preserve focus and editing state.

For a base widget, call the control's accessor or look up its key. In the example, `wui_tk_input_widget(screen->search)` and `wui_tk_view_find_key(screen->view, WUI_TK_LIT("search"))` return the same `wui_tk_widget *` while the input is mounted. The lookup returns `NULL` if the key is empty or no mounted widget matches.

Label descriptors can specify a link target in `props.label.link`, which `wui_tk_view_mount()` copies into the label widget. Call `wui_tk_view_destroy()` after event or action dispatch returns to detach and destroy the widget tree.

Initialize the surface with `wui_tk_surface_init()` or `wui_tk_surface_create()` before mounting the view. Set the viewport size with `wui_tk_surface_resize()`, the scale context with `wui_tk_surface_set_scale()`, and the stylesheet with `wui_tk_surface_set_sheet()` (plus `wui_tk_surface_set_overlay_sheet()` for a theme overlay sheet). Use CSS for gaps, padding, alignment, colors, and control sizes. Rows, columns, and stacks read `flex-direction`, `align-items`, `justify-content`, `flex-wrap`, `gap`, and `padding` from CSS. A selector can combine pseudo-classes, such as `.tab:checked:hover`, and matches when every listed pseudo-class applies. The CSS cascade sorts rules by specificity: it counts the IDs, then the classes, then the tags in all parts of the selector, so `.toolbar .button` overrides `.button` in any order. Rules with equal counts apply in source order. Unlike in standard CSS, pseudo-classes do not count, so a later `.tab` rule overrides an earlier `.tab:hover` rule. A parent in `:where()`, as in `:where(.menu-list) .menu-item`, matches but does not count; the core stylesheet uses it so that a plain `.menu-item` rule in an app replaces its rules. A disabled control does not receive `:hover`, because the stylesheet syntax omits `:not()`. `color-mix(in srgb, <color> [<percentage>], <color> [<percentage>])` mixes two colors (nested up to 8 calls deep). The embedded core stylesheet (`assets/ui/core.css`) derives pressed colors with `color-mix()` from theme variables such as `--control-hover-bg` and `--fg`, so a theme that sets base colors receives matching pressed colors automatically. Override `--control-active-bg` or `--tab-active-hover-bg` in a theme sheet to specify those colors directly.

Deliver key, pointer, text, paste, and drag events through `wui_tk_surface_dispatch()`. The host sets `wui_tk_key_event.edit_unit` with `wui_tk_edit_unit_for_mods()` and `wui_tk_key_event.edit_command` with `wui_tk_edit_command_for_key()`, using the host's `wui_tk_edit_bindings` policy (`WUI_TK_EDIT_BINDINGS_DEFAULT` or `WUI_TK_EDIT_BINDINGS_MACOS`). The input widget uses `edit_unit` for arrow movement and text deletion, and Shift extends a selection during arrow movement. Clicking an input places the caret, dragging selects a range, double-clicking selects a word, and triple-clicking selects the entire input value (or the explicit line in a label). Ctrl+A or Command+A selects all text. The host supplies the platform double-click interval through `wui_tk_surface_host.double_click_interval_ms`, defaulting to `WUI_TK_DOUBLE_CLICK_FALLBACK_MS` (400 ms). Assign an accessible name to every input and dropdown with `wui_tk_widget_set_accessible_name()` or the descriptor's `accessible_name` field rather than relying on placeholder text. Under `WUI_TK_EDIT_BINDINGS_MACOS`, Option moves by words and Command moves to line edges; under `WUI_TK_EDIT_BINDINGS_DEFAULT`, Control moves by words. Both policies preserve raw modifiers and the native key event pointer. Send UTF-8 text commits with `wui_tk_ui_event_text()` and clipboard pastes with `wui_tk_ui_event_paste()`. An unhandled Tab key moves focus forward, and Shift+Tab moves focus backward. A pointer press hides focus rings until the next navigation or typing key; a shortcut with Ctrl, Alt, or Super does not show focus rings, and neither does a modifier, lock, or media key. `:focus` matches the focused control and its ancestors after any input, while `:focus-visible` matches the focused control while focus rings are shown. The core stylesheet styles `.text-input` with `:focus` and other controls (such as `.button`, `.tab`, `.icon`, and `.label-link`) with `:focus-visible`.

Call `wui_tk_surface_tick()` to advance animations and timers, then call `wui_tk_surface_build_scene()` to build the `wui_tk_scene` and submit that scene to the host renderer. At the start of a frame, the host calls `wui_tk_surface_take_frame_request()`, advances animations with `wui_tk_surface_tick()`, and builds the scene with `wui_tk_surface_build_scene()`. Frame requests raised during tick or scene building schedule a subsequent frame. The host's `wui_tk_surface_host.request_frame` callback must queue a frame rather than rendering synchronously inside a setter or event callback: nested `wui_tk_surface_build_scene()` calls fail with `WUI_TK_ERR_INVALID_ARG`.

## Actions

A `wui_tk_action` contains a kind (`wui_tk_action_kind`), an integer action ID (`id`), an item index (`index`), an extra integer argument (`arg`), a surface position (`pos`), and a `WUI_TK_UI_MOD_*` modifier mask (`modifiers`) copied from the triggering pointer or key event (0 when a pointer or key event did not trigger the action). Buttons, toggles, icons, and links emit `WUI_TK_ACTION_ACTIVATE`. Inputs and sliders emit `WUI_TK_ACTION_CHANGE`. An enabled `wui_tk_input` emits `WUI_TK_ACTION_COMMIT` with its `action_id` and `index` `-1` when it loses focus after edits made since gaining focus without a consumed Enter submission (`WUI_TK_ACTION_ACTIVATE`) or a differing `wui_tk_input_set_text()` call. Menus and command palettes emit `WUI_TK_ACTION_ACTIVATE` and `WUI_TK_ACTION_CLOSE`, and menus emit `WUI_TK_ACTION_HIGHLIGHT` for item previews. Dropdowns emit `WUI_TK_ACTION_CHANGE` with the selected item index. Inputs emit `WUI_TK_ACTION_MENU` when a context menu is requested. A scroll container emits `WUI_TK_ACTION_SCROLL` when user input moves its scroll offset ([Scrolling](#scrolling)).

Attach an action handler to any widget with `wui_tk_widget_set_action_handler()`. A control offers each action to its own generic handler first. If that handler is absent or returns `false`, a matching `wui_tk_button_on_click()`, `wui_tk_input_on_change()`, `wui_tk_input_on_submit()`, or `wui_tk_checkbox_on_toggle()` callback runs on the UI thread and consumes the action. Without a matching callback, the action bubbles through generic ancestor handlers until a handler returns `true`. Destroying the source stops delivery. An explicit `wui_tk_widget_notify()` invokes generic handlers only. Registering or clearing a typed callback does not affect the generic handler, and vice versa.

Use `wui_tk_widget_set_event_handler()` for screen-level input handling. The widget's `.event` or `.event_px` callback runs first. The attached handler receives the raw `wui_tk_ui_event` (including key releases when `key_release` is set) when the widget callback does not consume the event, and also receives `WUI_TK_EVENT_FOCUS_IN` and `WUI_TK_EVENT_FOCUS_OUT` notifications even when the widget callback consumes the event. Keep handler userdata valid until the widget is destroyed.

A menu (`wui_tk_menu`) can span multiple native popup surfaces, and its menu actions use the same `wui_tk_action_fn` callback type (`wui_tk_menu_set_action_handler()`). Submenu population uses a separate `wui_tk_menu_submenu_provider_fn` callback (`wui_tk_menu_set_submenu_provider()`) that returns borrowed `wui_tk_menu_item` model data.

## Built-in widget conventions

Use NUL-terminated UTF-8 for widget text and model items. Fallible text and item setters return `wui_tk_status` and preserve the previous value on failure. Void convenience setters accept a `NULL` handle. Check the header declaration for the sentinel value a getter returns for `NULL`.

Use `wui_tk_widget_set_class()` to replace application CSS classes while preserving the built-in classes and tag. The toolkit copies application strings. Use `wui_tk_widget_set_disabled()` on a control or on a container to block user input to its descendants. A disabled widget remains visible and matches `:disabled`.

| Control | Constructor classes |
|---|---|
| Button, label, and input | `button`, `label`, and `text-input` |
| Checkbox, radio button, and switch | `checkbox`, `radio`, and `switch` |
| Dropdown, list, and scrollview | `dropdown`, `menu-list`, and `scrollview` |
| Slider, progress indicator, spinner, and icon | `slider`, `progress`, `spinner`, and `icon` |
| Command palette | `context-menu command-palette` |
| Tab bar and tab preview | Tags `tab-bar` and `tab-preview` |

The toolkit embeds the SVG files in `assets/ui/icons/` for widget indicators and application buttons. `tools/embed_svg.py` converts them to polylines at build time. Widgets draw anti-aliased strokes in the CSS text color without requiring an icon font. The converter rejects unsupported SVG features and off-center ink. When adding an icon, update `wui_tk_svg_icon_id` in `include/wui_tk/widgets.h` and the asset list in `src/ui/meson.build`. CMake discovers the SVG files automatically.

`wui_tk_button_set_icon()` replaces the painted label with a centered icon, not the button's stored text. The label remains available to accessibility clients, the inspector, and the default tooltip. Usage example: [SVG buttons](ui-screen-guide.md#svg-buttons).

Replacing list items keeps the selected item if its key or label remains selectable. Replacing dropdown choices keeps the selected value if it remains present. The toolkit copies the incoming items. An open dropdown retains its search and scroll offset while choices change. A scrollview and a CSS scroll container clamp an offset that exceeds the new content bounds.

## Text and fonts

Retained widget text has two measurement modes, selected per surface. A proportional surface has a font session attached with `wui_tk_surface_set_fonts()`: built-in widgets measure, fit, wrap, and hit-test text with the session text helpers (`wui_tk/font.h`) and record pixel-space text runs (`WUI_TK_OP_TEXT_RUN`) in the font that the CSS `font-family`, `font-size`, `font-weight`, `font-style`, and `line-height` of their styles select. A fontless surface does not have an attached font session: built-in widgets measure text with the cell metrics of the scale context (`wui_tk_css_scale_ctx.cell_w` and `cell_h`), ignore the CSS font properties, and record cell-grid text (`WUI_TK_OP_GRID_TEXT`), so headless tests lay out deterministically. `wui_tk_app_run()` attaches its session to the window surface, and the YASL host (`wui_tk/host_yasl.h`) attaches the host session (`wui_tk_yasl_host_set_fonts()`) to the window and popup menu surfaces. Terminal grids and other content that calls `wui_tk_paint_text()` keep drawing cell-grid text on either kind of surface.

| Property | Proportional text |
|---|---|
| `font-family` | Comma-separated CSS family list, up to 127 bytes; quoted and generic families resolve as in `wui_tk_font_text_style.family`. Unset selects the faces of the regular role |
| `font-size` | `px` and `ch` resolve like other lengths; `em` and `%` scale the font size of the parent widget, and `rem` scales the default font size. Unset inherits the font size of the parent, and a root widget without one uses the default font size |
| `font-weight` and `font-style` | Weight from 1 to 1000 (unset selects 400) and `italic` or `oblique` (unset selects upright) |
| `line-height` | Height of each line box. `normal` and unset span the ascender and descender of the primary face, at least the font size, and enough leading to contain the descender below the cap-centered baseline. A length in `em` or a percentage scales the font size of the widget that sets it, and descendants inherit the resulting length. A unitless number stays a factor, which each descendant applies to its own font size. `rem` scales the default font size. A value that resolves to 0 or less, such as `0` or `0%`, acts as `normal`, although CSS gives `0` a line box of zero height |

The five font properties, the text color, and opacity inherit: a widget that does not set a font property takes the value of its parent, so a rule on a root widget class sets the font of a whole screen. An overlay (`wui_tk_surface_add_overlay()`) and the tooltip inherit the font properties of the root widget of their surface, and the popup of a dropdown inherits those of the dropdown. Each takes up a font change of the widget it inherits from in the same style pass, including a change made through a class or pseudo-class and a change to a dropdown that sits in another overlay. A tooltip that shows again after a change made while it was hidden uses the new font. The default font size is the `font_size` field of the scale context in device pixels (`wui_tk_surface_set_scale()`), and `0` selects `WUI_TK_CSS_DEFAULT_FONT_SIZE` (13 logical pixels) at the DPI scale; `wui_tk_app_run()` and the YASL host set it to the pixel size of the UI cell font. A single line of text centers its capital letters vertically in the space a widget gives it, and icon labels made of icon font code points (`wui_tk/icons.h`) use the faces of `WUI_TK_FONT_ICON` and center each glyph on the line. Lists take their row font from the `.menu-item` part, tab bars from the `.tab` part (the `.tab.active` part for selected and dragged tab titles), and tab previews from the `.tab-preview-title` part, with the widget style supplying the properties that the part does not set. Selected and dragged tab titles and tab preview titles are bold unless their part sets `font-weight`; a weight inherited from an ancestor does not change them. A role without attached faces, such as the regular role of a session that relies on system fonts, takes its line metrics from the system fallback face that draws the capital H.

A font change that can change text measurement, such as a settings change, an attached font, or a new system fallback face, restyles, measures, lays out, and paints the root and every overlay of the surface again in the next prepared frame, and so does attaching or detaching a session. Device pixel ratio switches and glyph atlas growth and reclaims also change the session's font epoch (`wui_tk_font_get_epoch()`), but they leave measurements unchanged and do not trigger a restyle: a surface measures its text at the DPI scale of its scale context (`wui_tk_surface_set_scale()`), and the session text helpers return the same measurements at a ratio regardless of the ratio of the last `wui_tk_font_begin_frame()` call. A host that drives a surface directly in its own event loop, as an application with one surface per OS window does, attaches the session once and runs each frame in this order:

1. `wui_tk_font_begin_frame(fonts, dpr)` with the device pixel ratio of the window, before the frame's layout and scene building. With several windows on one session, call it before each window's frame with that window's ratio, because text runs rasterize at the ratio of the last call. Measurement does not depend on that ratio, so a window that measures between the frames of another window, or before its own first frame, measures the same text as in its own frame. Windows with different ratios can share a session without measuring their text again, but each switch between ratios empties the glyph atlas, so the next frame of each window rasterizes its glyphs again; one session per distinct ratio avoids that cost.
2. `wui_tk_surface_set_scale()` when the ratio or the UI font changes, then `wui_tk_surface_resize()`, `wui_tk_surface_tick()`, and `wui_tk_surface_build_scene()`.
3. Render the scene with a renderer of the same session (`wui_tk_renderer_desc.fonts` or `wui_tk_gpu_grid_frame.fonts`) and present it.
4. When `wui_tk_font_needs_frame(fonts)` returns true after presenting, render another frame with full damage, even without other changes, because the frame omitted glyphs that the next frame start makes room for.

For single-line [canvas text](#mix-logical-and-device-pixels), specify a font in logical pixels. For CSS-styled text in a device-pixel rectangle, call `wui_tk_paint_text_run(paint, local, style, color, text)`. It resolves the font from the CSS font properties of `style` (the widget style or a part style from `wui_tk_widget_part()`), with the painting widget's style supplying the properties that `style` does not set. On a fontless surface, the helper records cell-grid text instead. To measure, fit, or hit-test the same text, pass the font style that `wui_tk_widget_get_font_style()` writes, with `wui_tk_surface_fonts(wui_tk_widget_surface(widget))`, to the measurement helpers of `wui_tk/font.h`; the function also writes the line height that the paint helper uses, and returns `WUI_TK_ERR_UNSUPPORTED` on a fontless surface. `wui_tk_css_font_size()` and `wui_tk_css_line_height()` (`wui_tk/css.h`) apply the rules of this section to a CSS style without a font session: for the resolved style of a widget (`wui_tk_widget_resolved_style()`) and its scale context, they return the font size and line height of the widget's proportional text, or their fallback argument when the style does not set the property, sets `line-height` to `normal`, or sets a value that resolves to 0 or less. Proportional text rounds the line height up to whole pixels.

## Buttons

A `wui_tk_button` owns a dynamic copy of its label string. The embedded core stylesheet gives `.button` `0.4em` vertical padding, `1ch` horizontal padding, and a `1px` border. A button without a fixed size measures its text, padding, and border; override `padding` and `border-width` in a later `.button` rule to change the button's dimensions. `wui_tk_button_set_text()` returns `WUI_TK_ERR_OUT_OF_MEMORY` if allocation fails or `WUI_TK_ERR_OVERFLOW` if the string exceeds `INT_MAX` bytes. A failed call preserves the previous string. Passing `NULL` clears the button text. Destroy the button widget when its owner closes.

## Inputs

A `wui_tk_input` owns dynamic copies of its value and placeholder strings. `wui_tk_input_set_text()` and `wui_tk_input_set_placeholder()` return `WUI_TK_ERR_OUT_OF_MEMORY` on allocation failure or `WUI_TK_ERR_OVERFLOW` if the source string exceeds `INT_MAX` bytes, preserving the previous value on failure. `wui_tk_input_set_text()` removes invalid UTF-8 bytes and ASCII control characters; when the normalized result equals the current buffer, it returns `WUI_TK_OK` without reallocating, moving the caret or selection, dropping undo/redo history, or clearing a pending focus-out commit, so controlled `wui_tk_view_update()` passes preserve editing state. When the normalized text differs, `wui_tk_input_set_text()` replaces the buffer, clears undo/redo history, moves the caret to the end, clears any pending focus-out commit, and does not emit `WUI_TK_ACTION_CHANGE`. User edits and accessibility edits emit `WUI_TK_ACTION_CHANGE` and mark the input for a `WUI_TK_ACTION_COMMIT` action on focus loss unless a handler consumes the Enter submission (`WUI_TK_ACTION_ACTIVATE`) or the application replaces the value first. Destroy the input widget when its owner closes.

An input places its caret, selection, input method composition, and the caret rectangle it reports to the platform input method (`wui_tk_text_input`) at the caret positions of its font: grapheme cluster boundaries with natural advances on a proportional surface, and whole cells on a fontless one. A value wider than the field scrolls horizontally in device pixels so that the caret stays visible, keeping room for the caret after the last character; on a fontless surface, the scroll offset stays a multiple of the cell width.

## Labels

A `wui_tk_label` owns a dynamic copy of its text. `wui_tk_label_set_text()` preserves the previous text and selection on `WUI_TK_ERR_OUT_OF_MEMORY` or `WUI_TK_ERR_OVERFLOW`. Text up to `INT_MAX` bytes fits without truncation. `wui_tk_label_set_textf()` formats and copies text using `printf` syntax. Passing `NULL` to `wui_tk_label_set_text()` clears the text and frees its buffer. Destroy the label widget when its owner closes.

Labels wrap text at word boundaries (`WUI_TK_LABEL_WRAP_WORD`) by default. Call `wui_tk_label_set_wrap()` to select character wrapping (`WUI_TK_LABEL_WRAP_CHAR`), clipping (`WUI_TK_LABEL_CLIP`), or end ellipsis (`WUI_TK_LABEL_ELLIPSIS`). Ellipsis applies to each explicit line that exceeds the available width. Blank lines and trailing newlines preserve their height, and CRLF counts as a single line break. Measurement, painting, and pointer hit testing share the same cached line breaks. Call `wui_tk_label_set_align()` to select `WUI_TK_LABEL_LEFT`, `WUI_TK_LABEL_CENTER`, or `WUI_TK_LABEL_RIGHT`, and use CSS `padding` to inset label content. A single visual line centers vertically within the content box, while multi-line content starts at the top. Labels measure, wrap, and hit-test text with the font of the surface ("Text and fonts"), breaking lines at the word boundaries of `wui_tk_utf8_break_before()` rather than with full Unicode line breaking (UAX #14).

Enable text selection with `wui_tk_label_set_selectable(label, true)`. Drag the pointer to select across lines, double-click to select a UAX #29 word, triple-click to select an explicit line, and Shift-click to extend the selection. Left and Right move the selection endpoint (holding Shift extends the selection), Home and End move to the start and end of the text, Ctrl+A or Command+A selects all text, Ctrl+C or Command+C copies the selection, and Escape clears the selection. Selection ranges use UTF-8 byte offsets. Copying preserves original text and line breaks, and selection never modifies label text.

Set a URL or target string through the `link` property of a label node descriptor. Clicking the painted text or pressing Enter or Space while focused emits `WUI_TK_ACTION_ACTIVATE` with the label's `action_id`. An application action handler can intercept the activation; if no handler consumes it, the surface invokes `wui_tk_surface_host.open_url`, which validates and opens the target according to host policy. `wui_tk_widget_set_disabled()` blocks activation and selection gestures. A link label can also be selectable, and dragging to select text does not activate the link. Plain labels do not accept keyboard focus, whereas selectable labels and link labels participate in Tab focus traversal.

The surface host (`wui_tk_surface_host`) provides optional `copy_text` (`wui_tk_str`) and `open_url` (`const char *`) callbacks. The host adapter connects those callbacks to the system clipboard and platform URL opener, borrowing each string only for the duration of the callback. A headless test host can record copy and URL requests without launching an external browser.

Style label sub-parts with CSS:

```css
.label-selection { background: #45475a; color: #ffffff; }
.label-link { color: #89b4fa; border-width: 1px; }
.label-link:hover, .label-link:focus-visible { color: #b4befe; }
.label-link:disabled { color: #585b70; }
.label-focus { border-color: #89b4fa; border-width: 1px; }
```

The `border-width` of `.label-link` sets the underline thickness, and the border properties of `.label-focus` set the focus outline drawn while focus rings are visible. The CSS `cursor` property overrides the label's default cursor: a selectable label uses a text cursor, and a link uses a pointer cursor over its painted text. The UI inspector (`wui_tk/host_yasl_inspector.h`) reports content bounds and each visible text line via `debug_parts`.

## Toggles and spinners

A checkbox, radio button, or switch (`wui_tk_toggle`) paints its CSS `background` behind the whole row and inside its box, dot, or off track. Its `border-color` colors the box or radio outline, or the track of a switch that is on. Its text `color` paints the label, the check mark or radio dot, and the switch knob. When a CSS `background` is set, an off switch outlines its track in the text color so the track remains visible against the row background.

A spinner (`wui_tk_spinner`) honors explicit CSS `width` and `height` in pixels (squaring a single specified axis), falls back to CSS `font-size` scaled by its cell span when neither `width` nor `height` is set, and falls back to cell metrics (`cell_w * cell_span` by `cell_h * cell_span`) when neither CSS size nor `font-size` overrides it.

## Composition

All widgets share the child attachment functions `wui_tk_widget_add_child()`, `wui_tk_widget_add_children()`, `wui_tk_widget_insert_child()`, and `wui_tk_widget_remove_child()`. A `wui_tk_scrollview` enforces `child_limit = 2` (one content child plus its internal scrollbar); attaching a second content child fails and leaves the existing content child unchanged. Updating items in a `wui_tk_list` with `wui_tk_list_set_items()` preserves parent attachments and event or action handlers. A `wui_tk_dropdown` copies its `wui_tk_dropdown_item` entries via `wui_tk_dropdown_set_items()` and opens a searchable popup on the surface overlay layer (`wui_tk_surface_add_overlay()`), allowing the popup to extend outside clipping scrollviews and scroll containers. The popup tracks its anchor when layout changes or a scroll container moves the anchor, and closes automatically if a clipping ancestor scrolls the anchor out of sight. `wui_tk_dropdown_set_value()` returns `WUI_TK_ERR_NOT_FOUND` for an unknown value or `WUI_TK_ERR_OUT_OF_MEMORY` if the caption cannot be updated. The previous selection survives failure. Scrollviews provide an optional draggable scrollbar track (`wui_tk_scrollview_set_scrollbar()`) and scroll focused descendants into view via `wui_tk_widget_ops.reveal`.

Child widgets paint in insertion order, so the last child paints on top. Pointer input targets the topmost visible hit region and bubbles upward through ancestors without passing to underlying sibling widgets. Pointer capture (`wui_tk_widget_capture_pointer()`) redirects pointer events to the capturing widget, and each handler receives an event at most once. Clicking blank or passive content clears keyboard focus unless a modal subtree is active, in which case clicks inside the modal keep focus inside that modal.

The surface tracks the hovered widget and sends a `WUI_TK_POINTER_LEAVE` event when the hover target changes. A `wui_tk_icon` without a nonzero `action_id`, an event handler, or a tooltip acts as passive decoration, leaving hover state and cursor selection to the widget behind it. A modal subtree (`wui_tk_widget_set_modal()`) blocks pointer input outside the modal, confines Tab focus traversal to the modal subtree, and restores the previous focus when the modal closes.

`wui_tk_widget_bounds()` and raw pointer positions use device pixels relative to the surface. The bounds include ancestor scroll offsets ([Scrolling](#scrolling)). `wui_tk_widget_to_local()` and `wui_tk_widget_rect_to_surface()` change the origin without changing units. [Custom widget callbacks](#custom-widgets) default to logical pixels relative to the widget.

## Tooltips

A tooltip is a short help string that the surface shows near the pointer after the pointer rests on a widget. Set a static tooltip with `wui_tk_widget_set_tooltip()` or the `tooltip` field of `wui_tk_node_desc`, and read it back with `wui_tk_widget_tooltip()`. The toolkit copies the string, and `NULL` or an empty string removes the tooltip. A custom-painted widget that shows a different tooltip per region, such as the clip under the pointer in a timeline, implements `wui_tk_widget_ops.tooltip`. While the widget does not have a static tooltip, the surface calls that callback with the pointer position on each pointer motion over the widget and during the next prepare pass after a static tooltip on the hovered widget or an ancestor changes. Moving between regions that return different strings replaces the visible tooltip.

The surface shows the tooltip of the innermost hovered widget that has one: it walks from the hovered widget through its ancestors, and a region callback that returns `NULL` or an empty string passes the walk on to the ancestors. While a modal subtree is active, the walk stops at the modal widget, because pointer events do not bubble past it, and a pointer outside the modal does not show a tooltip. A widget that contains an open parent-attached modal, such as a `wui_tk_dropdown` with its list open or the parent of a `wui_tk_menu_layer`, therefore does not show its own tooltip. A disabled widget shows its tooltip even though it never matches `:hover`, so a tooltip can explain why a control is disabled. A widget with a static tooltip is a hover target across its whole box, so a plain label or a decorative icon with a tooltip stops passing the pointer through to the widget behind it.

| Timing | Value |
|---|---|
| Hover delay | `WUI_TK_TOOLTIP_DELAY_MS` (500 ms). The host overrides it with `wui_tk_surface_host.tooltip_delay_ms`, whose return value 0 selects the default |
| Grace period | 300 ms after a visible tooltip hides because the pointer moved away. A tooltip that the pointer reaches within this period appears without the hover delay |
| Clock | Event `time_ms` and the `now_ms` argument of `wui_tk_surface_tick()`. An event with `time_ms` 0 uses the last tick time |

The hover delay runs on the surface deadline machinery. Arming the delay requests a frame, `wui_tk_surface_next_deadline()` then reports the time at which the tooltip appears, and the `wui_tk_surface_tick()` call at that time shows it, so an idle host sleeps until the tooltip is due. Pointer motion that stays on the same owner and region does not allocate memory and preserves the armed delay. Hosts must take event timestamps and tick times from the same clock.

| Event | Effect |
|---|---|
| The pointer leaves the owner, or a region callback returns `NULL` or an empty string | Hides the tooltip and starts the grace period |
| Pointer press, wheel, pointer capture, or keyboard input other than a key release, including a keymap shortcut, committed text, and input-method composition | Hides the tooltip and keeps it hidden until the pointer reaches another owner or region |
| A pointer capture, which lasts until `wui_tk_widget_release_pointer()`, or a primary button press on a scrollbar for a thumb drag or track paging, which lasts until the button release | Suppresses tooltips until the capture or press ends, even when a static tooltip changes in the meantime. The first pointer motion after the end evaluates the tooltip again |
| Window focus loss, a viewport change (`wui_tk_surface_resize()`), or root replacement | Hides the tooltip |
| The owner becomes hidden, disabled, removed, or destroyed, or a modal subtree that does not contain the owner opens | Hides the tooltip and releases the owner |
| The static tooltip of the owner changes | Replaces the text during the next prepare pass, or hides the tooltip when the change removes it |

The tooltip is an internal label owned by the surface. It is pointer transparent, never takes focus, matches only `.tooltip` rules, inherits the font properties of the root widget like an overlay ([Text and fonts](#text-and-fonts)), and stays out of the widget tree, the overlay list (`wui_tk_surface_overlay_at()`), and the accessibility tree. Its text wraps at the CSS `max-width` and at explicit line breaks. The surface places the tooltip 16 logical pixels below the pointer hot spot, flips it to end 4 logical pixels above the pointer when it would cross the bottom edge of the viewport, and shifts it horizontally into the viewport (`wui_tk_anchor_place_below()`). The core stylesheet styles `.tooltip` with these theme variables:

| Variables | Defaults |
|---|---|
| `--tooltip-bg`, `--tooltip-fg`, and `--tooltip-border` | `var(--surface)`, `var(--fg)`, and `var(--border)` |
| `--tooltip-radius`, `--tooltip-padding`, and `--tooltip-max-width` | `4px`, `0.2em 0.6em`, and `48ch` |

When a widget lacks an accessible description, the accessibility tree reports its static tooltip as the description. Every `wui_tk_view_update()` reconciles the `tooltip` of a kept node. A `WUI_TK_NODE_WIDGET` descriptor applies a nonempty `tooltip`, and an empty `tooltip` removes the tooltip only when the previous descriptor of the node applied one, so the view preserves a tooltip that the application set on the supplied widget. The replay command `expect-tooltip REGEX [TIMEOUT]` (`wui_tk/script.h`) waits until the visible tooltip matches `REGEX`, so the commands `hover X Y`, `wait 0.6`, and `expect-tooltip REGEX` verify a tooltip deterministically when the host ticks the surface on the runner clock. Run `wui_tk_ui_tooltip` (`tests/ui/tooltip_test.c`) and, outside Windows, `wui_tk_ui_tooltip_alloc` (`tests/ui/tooltip_alloc_test.c`) to verify tooltip behavior.

**Status:** As of 2026-12-07, list rows, menu items, and tab bar tabs do not support per-item tooltips.

## Custom widgets

Include [`wui_tk/custom.h`](../include/wui_tk/custom.h) and pass a static `wui_tk_widget_ops` table with a `.name` to `wui_tk_widget_init()`. A logical pixel is a unit of length that scales with the display: at scale 1.5, 10 logical pixels span 15 device pixels. Layout, drawing, and pointer input share an origin at the widget's top left. Keep fractional coordinates until drawing or placing a child. Example implementation: [Custom widgets in a view](ui-screen-guide.md#custom-widgets-in-a-view).

A container measures children with `wui_tk_custom_measure_child()` and positions them with `wui_tk_custom_place_child()` in its own logical coordinates. Omit measurement and layout callbacks for the default stack layout. Use `prepare` to update state and child links before style and layout. Draw only the widget's own content in `paint`, without changing content or layout. The toolkit paints children afterward. Set `clip_children` to clip child painting and pointer hit testing to the widget's bounds.

Setters mark dirty state with `wui_tk_widget_invalidate()` (or `wui_tk_widget_invalidate_flags()` with `WUI_TK_WIDGET_INVALIDATE_MEASURE`, `WUI_TK_WIDGET_INVALIDATE_LAYOUT`, or `WUI_TK_WIDGET_INVALIDATE_PAINT`). Invalidating measurement also invalidates layout, and any invalidation requests a frame on the owning surface. The surface runs `prepare`, style resolution, measurement, and layout before dispatching events or building scenes.

Report internal hit regions and text lines through `wui_tk_widget_ops.debug_parts` using `wui_tk_debug_part()` and `wui_tk_debug_part_text()` (`wui_tk/audit.h`). Inspect modified screens with the YASL UI inspector (`wui_tk/host_yasl_inspector.h`), run alignment audits (`wui_tk/audit.h`) to verify zero `lint` findings, and capture a screenshot to verify rendering.

### Migrate device-pixel widgets

**Breaking change:** The [callback table](../include/wui_tk/view.h) changed layout and signatures. Rebuild consumers and regenerate bindings. Keep `wui_tk_widget_init()` and move existing device-pixel callbacks to the `_px` fields. For example, change `.paint = draw_grid` to `.paint_px = draw_grid` without changing `draw_grid()` or casting its function pointer. The `_px` layout and input callbacks take surface coordinates. `.paint_px` draws in widget-local device pixels.

Migrate one operation at a time and supply at most one callback per operation. When both fields are set, the logical callback takes precedence.

| Logical field | Logical contract | Field for existing device-pixel code |
|---|---|---|
| `.measure` | Takes `wui_tk_constraintsf` limits (`INFINITY` for an unbounded maximum) and returns `wui_tk_vec2f` | `.measure_px` |
| `.layout` | Takes local `wui_tk_rect2f` bounds, not a surface rectangle | `.layout_px` |
| `.paint` | Takes a borrowed `wui_tk_canvas *` with local `bounds` | `.paint_px` |
| `.event` | Takes a borrowed `const wui_tk_custom_event *` with the original event in `raw` | `.event_px` |
| `.hit_test`, `.cursor`, `.tooltip` | Take a local `wui_tk_vec2f` position | `.hit_test_px`, `.cursor_px`, `.tooltip_px` |
| `.content_size` | Returns a `wui_tk_vec2f` extent for [virtual content](#virtual-content) | `.content_size_px` |

Check fixed sizes even if the code compiles unchanged. `wui_tk_widget_set_fixed_size()` takes integer logical pixels and applies the current scale during layout, even if called before attachment. Remove manual scaling or call `wui_tk_widget_set_fixed_size_px()` for dimensions already in device pixels. A nonpositive dimension clears that axis with either setter.

### Mix logical and device pixels

| Task | Coordinate and unit rules |
|---|---|
| Pointer and drag input | Read `event->pos` directly. For a raw surface position, `wui_tk_widget_local(widget, pos_px)` changes both origin and units. Use `wui_tk_custom_contains()` to match a region's rounded canvas edges. |
| Wheel input | When `event->scroll_is_distance` is true, `event->scroll` contains logical distances. Otherwise, it counts fractional lines or wheel notches. Do not scale those counts. |
| Single-line text | Pass the same `wui_tk_text_spec` to `wui_tk_widget_measure_text()` and `wui_tk_canvas_text()`. The font size, advance, and line height are logical pixels. Both helpers process the first UTF-8 line and fall back to cell metrics without a font session. |
| Terminal grids | Keep cell dimensions and grid drawing in device pixels. Call `wui_tk_paint_text()` with `canvas->pixels` for a grid inside a logical widget, or implement `.paint_px` for an entire grid. |
| Bitmaps | Pass a logical destination to `wui_tk_canvas_image()`. Keep `wui_tk_image_ref.size` in device pixels and the borrowed pixel data alive until the scene is consumed. |
| Surface overlays | Set `wui_tk_placement.anchor` in surface device pixels. Use `wui_tk_widget_bounds(widget)` for the whole widget. For a local region, convert it with `wui_tk_rect_to_px(wui_tk_widget_scale(widget), rect)`, then call `wui_tk_widget_rect_to_surface(widget, local_px)`. Convert a logical gap with `wui_tk_widget_px()`. |

## Scrolling

Any retained widget scrolls when its CSS sets `overflow`, `overflow-x`, or `overflow-y` to `auto` or `scroll`, as a `div` does on the web. Such a widget, and a widget with `overflow: hidden`, is a scroll container. Applications do not track scroll or scrollbar state: the surface owns the offset, the scrollbars, and the input that moves them. `wui_tk_scrollview` manages its own scrolling, ignores CSS `overflow`, and remains available alongside CSS scroll containers.

| Overflow value | Effect on its axis |
|---|---|
| `visible` | Children paint and take pointer input outside the padding box; the default |
| `clip` | Clips children to the padding box on this axis; never scrolls |
| `hidden` | Clips children to the padding box; scrolls only through `wui_tk_widget_set_scroll_offset()`, scrolling into view, and focus reveal, without displaying a scrollbar |
| `auto` | Scrolls; shows the scrollbar while the content overflows |
| `scroll` | Scrolls; always shows the scrollbar |

`wui_tk` computes the two axes as CSS does. When either axis is `hidden`, `scroll`, or `auto`, a `visible` axis computes to `auto` and a `clip` axis to `hidden`, so a scroll container scrolls on both axes and clips its children to its padding box (the bounds inside the border). A list with `overflow-y: auto` therefore also scrolls horizontally when content extends past its width, such as a row with a fixed width or a row of fixed-width cells, while its rows still receive that width ([Scroll container layout](#scroll-container-layout)). `clip` next to `visible` clips only its own axis and does not make a scroll container. Clipping applies to painting, hit testing, dropdown anchoring, and inspector hit testing.

### Scroll container layout

A scroll container lays out its children as a CSS scroll container does: `overflow` does not change the space that children receive, except on the growth axis of the container, the axis on which its content extends past the viewport (the padding box). Layout distributes the content box inside the viewport, as for any box, and percentage sizes resolve against that content box on both axes.

| Container | Growth axis |
|---|---|
| Row or column with `flex-wrap: nowrap` | Main axis, along which the items follow each other |
| Row or column with `flex-wrap: wrap` or `wrap-reverse` | Cross axis, along which the lines stack |
| Stack | Vertical axis |

Children measure their natural size without the viewport limit on the growth axis. On the other axis the viewport extent limits them as in a container that does not scroll: a vertical list gives its rows at most its width unless a row sets a larger `width` or `min-width`, so its labels wrap and a flex row inside it shrinks its items to fit, and a wrapping row breaks its lines at its own content width rather than at the width that its parent offers.

To scroll a vertical list horizontally instead of shrinking its rows, set `min-width: max-content` on the rows:

```css
.files { flex-direction: column; height: grow; overflow-y: auto; align-items: stretch; }
.files .row { flex-direction: row; min-width: max-content; }
```

Each row then takes the larger of the list width and the width of its own content. A row that is wider than the list extends the horizontal scroll extent, and the shorter rows still end at the edge of the list, so their trailing buttons and badges stay in view. The width of the content counts every label on one line, including a label with `width: grow` or `min-width: 0`, and ignores percentage sizes.

On the main axis of a nowrap row or column, the flex line spans the viewport. Items grow into free space as in any container, and when they do not fit, each item shrinks no further than its automatic minimum size, as CSS flex items do: its `min-width` or `min-height` when set, 0 for an item that is itself a scroll container, and its natural size otherwise. A pane with `height: grow` and `overflow-y: auto` between fixed rows of an `overflow: hidden` or `overflow: auto` column therefore takes the space that its siblings leave and scrolls its own rows, while ordinary rows keep their content height and overflow the column. Outside scroll containers, items shrink down to their `min-width` or `min-height`, which defaults to 0 ([Flex layout](#flex-layout)).

The lines of a wrapping row or column break at the viewport and continue past it on the cross axis; with `wrap-reverse`, they stack up from the end of the larger of the viewport and their total extent, so scrolling reaches every line. In a stack, in-flow children stretch to, or align within, the larger of the viewport height and the tallest height that a child requires plus its margins. A child that stretches or grows requires its automatic minimum. Any other child requires the height at which it is placed, its fixed or percentage height or its natural height within its `min-height` and `max-height`, so `align-items: center` and `end` never start it above the content origin, where no offset reaches. Horizontally, they stretch to or align within the viewport width. Anchored children (`wui_tk_placement` other than `WUI_TK_PLACE_FILL`) follow their placement inside the bounds of the stack and do not move when layout clamps the offset.

**Deviation from CSS:** CSS uses the min-content size, such as the longest word of a label, as the automatic minimum of an ordinary flex item. `wui_tk` does not compute a min-content size and uses the natural size instead, so a label in a scrolling row keeps its unwrapped width instead of shrinking and wrapping unless it sets `width`, `max-width`, or `min-width`.

The scroll extent on each axis covers the placed content: the union of the margin boxes of the in-flow children and of their descendants, measured from the padding-box origin, plus the end padding. The union includes the margin box of a descendant that clips, but not the children of that descendant. Descendants of a custom widget with its own `measure` or `layout` callback, and of a child of a stack, count with their bounds instead of their margin boxes, because those widgets lay out their children in a separate pass. When `wui_tk_widget_ops.content_size` reports a larger size, the extent covers that size ([Virtual content](#virtual-content)). A custom widget with a `layout` callback scrolls over the bounds of the children that it places, measured from its padding-box origin, or over its `content_size` when larger.

Each scroll container keeps its own scroll offset, initially zero. Layout places the children at the requested offset, computes the scroll extent, and clamps the offset to the scroll range, [0, scroll extent − viewport], on each axis; when clamping changes the offset, the placed children move by the difference, so content that shrinks keeps a valid view. Before placing, layout limits the requested offset to the larger of the range that the natural content size gives and the range of the previous layout, so a request far past the end, such as `INT32_MAX` passed to `wui_tk_widget_set_scroll_offset()` to scroll to the end after appending rows, places the children with exact sizes and lands on the last row. Children move by the negated offset; the container's own background and border do not move.

`wui_tk_widget_bounds()` of a descendant returns its on-screen surface rectangle with every ancestor's scroll offset applied. Hit testing, focus rings, input method caret rectangles, accessibility bounds, script targets (`wui_tk/script.h`), dropdown popups anchored to a scrolled widget, and drag-and-drop targets use these bounds without application arithmetic. A pointer script command that names a surface target scrolls the target into view first, as WebDriver does before it clicks an element. `drag-target` scrolls only its source into view before the press and scrolls its destination into view after the press, as Playwright's `dragTo` does, so a drag reaches a destination outside the viewport without moving the source away from the press point. `wait-target` does not scroll, and the runner does not scroll targets that the host resolves.

Changing an offset translates the subtree by the difference and runs the `layout` callback of each moved custom widget at its new bounds; it neither measures nor lays out the rest of the tree, and does not allocate memory in steady state. Painting skips children that lie outside the viewport, so a list of a few thousand rows emits scene operations only for the visible rows, and the scope-based damage tracker repaints only the scrolled viewport and the scrollbars (`tests/ui/overflow_test.c`, `tests/ui/overflow_alloc_test.c`).

### Scrollbars

Scrollbars overlay the content edge inside the padding box and never reduce the layout width, so a scrollbar that appears does not move content. Each bar resolves its part styles with its own `:hover` (pointer over the bar) and `:active` (pressed or dragged) state, so hovering the vertical bar does not change the horizontal bar. The toolkit paints scrollbars after children as container sub-parts styled through these CSS parts:

| Part | Properties read |
|---|---|
| `scrollbar` | `width` (vertical bar thickness), `height` (horizontal bar thickness), `padding` (thumb inset), and box painting properties |
| `scrollbar-thumb` | `width` (vertical thumb thickness), `height` (horizontal thumb thickness), `min-height` and `min-width` (minimum thumb length), and box painting properties |
| `scrollbar-corner` | Box painting properties of the square where both bars meet |

The core stylesheet (`assets/ui/core.css`) draws an 8 px track with a 3 px thumb that grows to a 12 px track and an 8 px thumb on hover or press, colored by `--scrollbar-thumb`, `--scrollbar-thumb-hover`, `--scrollbar-thumb-active`, `--scrollbar-track-hover`, and `--scrollbar-radius`. The preset theme sheets (`wui_tk_css_from_palette()`) derive these variables from the palette's muted text, secondary text, and accent colors, so the bars stay readable on the dark and light presets.

Pressing the primary button on a thumb captures the pointer for the drag, which scrolls in proportion to the thumb travel until release, even when the pointer leaves the bar. Pressing the track outside the thumb pages one viewport toward the pointer. Presses on a scrollbar do not reach the content below it and do not move keyboard focus. The inspector reports the bars as `scrollbar` and `scrollbar-thumb` parts indexed by axis (0 for x, 1 for y), and the widget JSON carries the offset as `scroll`.

### Scroll input

| Input | Effect |
|---|---|
| Vertical wheel | Scrolls vertically |
| Horizontal wheel or Shift with vertical-only input | Scrolls horizontally (`Shift+wheel` down moves right) |
| Diagonal wheel or touchpad gesture | Moves both axes in one event, even with Shift held |
| Precise distance, including native momentum | Moves by the reported distance, independent of the wheel step |
| Page Up and Page Down not consumed by a widget | Scrolls the innermost ancestor of the key target (the focused widget) that can scroll vertically with `overflow-y` `auto` or `scroll` by one viewport |
| Focus moving to a widget | Each scroll container ancestor, `overflow: hidden` included, scrolls the minimum distance that reveals the widget, innermost first |
| Up, Down, Home, or End in a focused `wui_tk_list` | Reveals the newly selected row through every scrolling ancestor, including the list itself when its CSS makes it a scroll container |

The widget under the pointer receives the event first. It can consume the event or let it bubble through its ancestors. If no widget consumes it, the toolkit finds the topmost widget under the pointer that takes pointer input or has scrolling overflow. Passive overlays do not block scrolling. An open modal bounds the search.

Each axis scrolls the nearest container that can move in that direction and has `auto` or `scroll` overflow on that axis. For example, a diagonal gesture over a horizontal strip inside a vertical page can move both. A container retains fractional movement until it reaches a whole device pixel. An axis at its limit passes further input to its parent. When both axes move the same container, it emits one scroll action. The surface updates hover for the content that moved under the pointer.

One wheel line or notch moves a CSS container by three line heights. The container's font determines the line box height on a proportional surface. On a fontless surface, a positive CSS `line-height` rounds up to whole pixels; `normal`, an unset value, or a nonpositive height selects the UI cell height.

### Custom scroll handlers

Raw `scroll_x` and `scroll_y` are positive right and up. The scroll helpers return **content offset changes**, positive right and down. They preserve both axes and apply the Shift rule. Pass the distance per wheel notch or line on each axis. A precise distance bypasses those multipliers.

| Callback or target | Helper |
|---|---|
| Logical `.event` | `wui_tk_scroll_delta(event, step)` takes and returns logical distances |
| Physical `.event_px` or raw event handler | `wui_tk_scroll_delta_px(pointer, step_px)` takes and returns device pixels |
| Integer pixel offsets | `wui_tk_scroll_accumulate(&remainder, delta)` retains fractional pixels |
| Discrete rows or columns | `wui_tk_scroll_accumulate_steps(&remainder, delta, cell_size)` accumulates distance before dividing by the cell size |

Keep one remainder per axis and view. Use `wui_tk_scroll_clamp(offset, maximum, &remainder)` to discard outward movement at a boundary. Reset the remainder when changing units or targets. Consume a fraction that the view retains, even if it has not moved a full pixel. A vertical-only widget should return false for purely horizontal input.

YASL preserves precise distances when the platform supplies them. It converts logical samples to device pixels once at the host boundary. A logical widget receives the distance in its own units. YASL wheel notches, line-only devices, and SDL3 fractional wheel counts are not pixel distances. Do not multiply them by the display scale.

### Scroll API

| Function or value | Contract |
|---|---|
| `wui_tk_widget_scroll_offset()` | Returns the offset in device pixels (x right, y down); 0 for a widget that is not a scroll container. Before the widget is styled on a surface, or while its restyle is pending, a requested offset reads back unchanged until the next layout clamps it |
| `wui_tk_widget_set_scroll_offset()` | Takes device pixels, clamps to the scroll range from the latest layout, moves the children, and requests paint, also for `overflow: hidden`; a widget whose layout is pending keeps the request until its next layout clamps it |
| `wui_tk_widget_scroll_into_view()` | Reveals a widget through every scroll container ancestor, `overflow: hidden` included, innermost first; waits for the next layout when layout is pending |
| `WUI_TK_ACTION_SCROLL` | Emitted by the container through normal action bubbling when wheel input, scrollbar dragging or paging, or Page Up and Page Down move the offset; `pos` carries the new offset in device pixels, and `id`, `index`, and `arg` are 0 |

Setting the offset, scrolling into view, revealing focus, and clamping during layout do not emit `WUI_TK_ACTION_SCROLL`, because the application or the toolkit caused them. Read `source` in the action handler to identify the container.

### Virtual content

For a timeline, terminal scrollback, or other content that the widget paints itself, set `overflow: auto` or `overflow: scroll`. Report the content extent from the top-left corner of the padding box through `.content_size` in logical pixels or `.content_size_px` in device pixels. Layout scrolls over the larger of this extent and the children's extent.

The toolkit translates the children but not the widget's own drawing. Subtract `wui_tk_custom_scroll_offset()` in `.paint` or `wui_tk_widget_scroll_offset()` in `.paint_px` when drawing the visible range. If the content extends beyond the padding box, clip it to that box. Pair each successful `wui_tk_canvas_push_clip()` with `wui_tk_canvas_pop_clip()` before returning. When the content size changes, call `wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_LAYOUT)` so the toolkit clamps the offset again.

## Lifetime

Built-in widgets use opaque typed handles. A `_new(parent, ...)` constructor attaches the widget and gives ownership to the parent. Pass `NULL` for the parent to create a detached widget, and pass the borrowed base widget from the typed `_widget()` accessor to `wui_tk_widget_destroy()` when finished. Removing a child transfers ownership to the caller. A menu layer owns the menu model returned by `wui_tk_menu_layer_menu()`.

Custom widgets can embed `wui_tk_widget` and initialize it with `wui_tk_widget_init()`. The caller owns the enclosing storage. `wui_tk_widget_destroy()` runs destroy callbacks and destroys descendants. The toolkit releases constructor-owned storage after active dispatch. Overlays added with `wui_tk_surface_add_overlay()` detach during surface teardown. The overlay's owner releases its storage.

Detaching a widget cancels its focus, pointer capture, hover, drag-hover, and context-target registrations on the surface. An event or action handler can detach or destroy any widget, including its own widget. For caller-owned widgets, embed a `wui_tk_retired_storage` record in the owner, set its `release` callback, and call `wui_tk_widget_storage_retire()` after destruction. The callback can free the owner once dispatch unwinds, even for direct `wui_tk_widget_event()` calls without a surface. When idle, the toolkit calls `release` immediately.

Use `wui_tk_surface_post()` to release surface storage after the busy section ends. `wui_tk_surface_finish()` returns `false` when the surface is `NULL` or busy (`wui_tk_surface_busy()`), and `wui_tk_surface_destroy()` calls `wui_tk_surface_finish()` and frees heap storage allocated by `wui_tk_surface_create()`. Never copy a `wui_tk_widget` struct after initialization or attachment.

## Accessibility

Every initialized widget receives a stable, nonzero 64-bit accessibility ID (`wui_tk_widget_accessibility_id()`). Virtual children allocate IDs with `wui_tk_widget_accessibility_id_allocate()`. The `wui_tk_accessibility_tree` (`wui_tk/accessibility.h`) owns sanitized UTF-8 copies of node names, descriptions, and values alongside roles (`wui_tk_accessibility_role`), state flags (`wui_tk_accessibility_state`), action flags (`wui_tk_accessibility_action`), and device-pixel bounds relative to the top-left corner of the surface. Text offsets count UTF-8 bytes; tree insertion removes invalid UTF-8 bytes before copying strings and adjusts caret and selection offsets to match the sanitized string. Rebuilding a tree reuses unchanged value allocations from the previous tree without copying them again. Widgets can set help descriptions (`wui_tk_widget_set_accessible_description()`) and invalid state (`wui_tk_widget_set_accessible_invalid()`). A widget without a help description reports its static tooltip as the description. The tree indexes node IDs in a hash table for O(1) lookup and duplicate rejection.

Platform providers receive the same `wui_tk_accessibility_tree` on every OS through `wui_tk_accessibility_provider_ops`, which wraps an opaque native handle and four callbacks (`attach`, `publish_snapshot`, `detach`, `is_active`). Each `publish_snapshot` call borrows the snapshot only for the duration of the call. Providers send incoming assistive-technology requests through `wui_tk_accessibility_action_sink_fn`, which the host window queues onto the UI thread and dispatches via `wui_tk_accessibility_dispatch_surface_action()` or `wui_tk_accessibility_dispatch_action()`. Dispatch validates the target node before running the action, rejecting hidden, disabled, ignored, out-of-modal, or unsupported targets.

AccessKit maps the accessibility tree to AT-SPI on Linux and to AppKit accessibility elements on macOS. The C adapter resides in `src/host/yasl/accessibility/accessibility.c`, keeping the `ui` module free of AccessKit and native window types. While a modal subtree is open, `wui_tk_accessibility_tree_build_surface()` exposes only the modal ancestor path and modal content, and accessibility actions cannot reach controls behind the modal. Nodes marked with `WUI_TK_ACCESSIBILITY_STATE_PASSWORD` omit their value and text offsets from the tree.

Each drawn frame publishes accessibility changes without checking UI damage, and a window publishes snapshots only while its provider reports active (`wui_tk_accessibility_provider_is_active()`). On Linux, the adapter watches `IsEnabled` and `ScreenReaderEnabled` on `org.a11y.Status` (`/org/a11y/bus`, plus `NameOwnerChanged` for `org.a11y.Bus`) over a direct non-blocking `AF_UNIX` D-Bus v1 wire client without loading `libdbus-1`. By default on Linux (`-Daccessibility_static=false` in Meson and `-DWUI_TK_ACCESSIBILITY_STATIC=OFF` in CMake), the adapter loads `libaccesskit-c-0.23.so.0` lazily via `dlopen()` on AT-SPI activation or when `WUI_TK_ACCESSIBILITY=1` is set. On macOS, AccessKit links statically, and `subprojects/packagefiles/accesskit-c/apple-libs-guard.patch` restricts `accesskit-c`'s `-lobjc` and `-lc++` libraries to Apple targets. When an assistive-technology client activates the provider, the provider queues an empty action request so the window renders a frame that publishes the complete tree.

| Control | Scope | Effect |
|---|---|---|
| `accessibility_static` / `WUI_TK_ACCESSIBILITY_STATIC` | Linux build option (default `false` / `OFF`) | Links `accesskit-c` statically instead of loading `libaccesskit-c-0.23.so.0` lazily via `dlopen()` |
| `WUI_TK_ACCESSKIT_LIB` | Linux runtime environment variable | Overrides the shared library path passed to `dlopen()` when lazy loading is active |
| `WUI_TK_ACCESSIBILITY=1` | Linux runtime environment variable | Loads the AccessKit adapter eagerly and prepares local snapshots before AT-SPI activation without changing desktop settings |
| `WUI_TK_ACCESSIBILITY=0` | Linux runtime environment variable | Disables the Linux AT-SPI monitor and AccessKit adapter |

For large read-only documents such as terminal scrollback in terminal consumers like `wsap_term`, `wui_tk/accessibility.h` provides `wui_tk_accessibility_text_provider` (with `length`, `read`, `lock`, and `unlock` callbacks plus `text_version` change tracking) and `WUI_TK_ACCESSIBILITY_ROLE_TERMINAL`. A consumer can throttle document updates, read locked document slices on demand without copying the full buffer or invalidating the UI scene, and expose cursor and selection ranges without modifying active selections. Text runs use the generated UAX #29 grapheme and word boundary tables in `src/base/unicode/uax29.c` (`wui_tk/unicode.h`), and the AccessKit adapter converts selections between run character indices and UTF-8 byte offsets while AccessKit manages native events. Removed or detached macOS elements return empty results and reject actions, and a provider attached without an action sink is read-only.

Run `wui_tk_ui_accessibility` (`tests/ui/accessibility_test.c`) to verify accessibility tree construction, ID reuse, UTF-8 sanitization, password masking, modal scoping, demand-paged `wui_tk_accessibility_text_provider` ranges, and action dispatch. On Linux builds with `host_yasl` and `accessibility` enabled, run `wui_tk_yasl_accessibility` (`tests/host_yasl/accessibility_test.c`) to verify the D-Bus v1 AT-SPI monitor, `WUI_TK_ACCESSIBILITY` controls, missing sidecar fallback, and lazy `dlopen()` lifecycle. Automated tests do not replace manual verification with VoiceOver and Orca.

Applications can detect high-contrast desktop preferences with `wui_tk_platform_prefers_high_contrast()` (`wui_tk/platform.h`) and apply `WUI_TK_THEME_HIGH_CONTRAST` (`wui_tk/palette.h`). Tab bars (`wui_tk_tabbar`) move keyboard focus across tabs and the New Tab button with Left and Right, and activate the focused item with Enter or Space. An explicit `.tab:active` rule colors a pressed tab (omitted from `core.css`, where tabs ripple on press instead) and `.tab:checked:hover` colors the hovered selected tab; each rule applies only when it sets a background that differs from `.tab` or `.tab:hover`, and a pressed tab draws its title in the selected-tab text color unless `.tab:active` sets a distinct text color. Menus (`wui_tk_menu`) scroll by one visible page with Page Up and Page Down.

## Scope

The retained UI module (`wui_tk/view.h`, `wui_tk/widgets.h`) provides application controls, containers, menus, command palettes, tab bars, and dialog screens whose text uses proportional fonts on surfaces with a font session and cell metrics on fontless surfaces ([Text and fonts](#text-and-fonts)). Pixel-space text runs (`WUI_TK_OP_TEXT_RUN`, `wui_tk_scene_add_text_run_px()`) render through the role-based font system (`wui_tk/font.h`) on the CPU and through the GPU frame builder shared by Vulkan and Metal ([Pixel-space text runs](font-api.md#pixel-space-text-runs)). The retained UI module does not provide a general proportional-text editor. Cell grids (`wui_tk/grid.h`) and render backends (`wui_tk/render.h`) remain independent of the `ui` module, an invariant enforced by `tools/dev/dirgraph.py`.

UI behavior tests live in `tests/ui/` (including the integrated screen test `wui_tk_ui_acceptance` in `tests/ui/acceptance_test.c`), and YASL window host tests live in `tests/host_yasl/`.

## Flex layout

The UI flex layout in `src/ui/layout.c` calculates bounds for `wui_tk_box` containers (row, column, stack) and default containers without external layout dependencies. Each layout pass uses an inline stack buffer for up to 64 nodes and falls back to heap allocation only for larger trees, freeing any heap buffer when the pass ends.

Set layout sizes and alignment with CSS. CSS `px` lengths are logical pixels:

```css
.panel { flex-direction: column; width: grow; height: grow; gap: 8px; }
.sidebar { width: 180px; }
.content { width: grow; min-width: 80px; max-width: 600px; }
.note { width: 50%; height: fit; }
```

`fit` and `auto` size an element to its measured content or control default. `max-content`, which `width` and `min-width` accept, is the width that an element takes without a width limit: `width: max-content` sizes the element to its content and does not shrink, and `min-width: max-content` keeps the element from becoming narrower than its content. `max-width` limits the former, and the latter overrides `max-width`. `grow` distributes available space among growing items on that axis, weighted by `flex-grow` (default `1.0`). A fixed or percentage size does not shrink; a `fit` or `grow` item with `flex-shrink > 0` (default `1.0`) can shrink down to its minimum size, compressing the largest items first via `wui_tk_flex_distribute_space()`. On the main axis of a nowrap row or column that is a scroll container, an item shrinks no further than its automatic minimum size instead ([Scroll container layout](#scroll-container-layout)). Percentage sizes compute against available parent space after subtracting parent padding, child margins, and container gaps. Use `min-width`, `min-height`, `max-width`, and `max-height` to bound sizes, `padding` and `gap` to space container contents, and `margin` to space a child from its siblings and parent bounds. The layout places each child's margin box; the surface ignores root margin, and anchored overlays follow placement rules (`wui_tk_placement`) rather than margin. Individual widget sub-parts, such as `.menu-separator`, can also use margins. Containers support `flex-wrap` (`nowrap`, `wrap`, `wrap-reverse`), `align-items` and `align-self` (`stretch`, `start`/`flex-start`, `center`, `end`/`flex-end`), and `justify-content` (`start`/`flex-start`, `center`, `end`/`flex-end`, `space-between`, `space-around`, `space-evenly`).

Layout stores floating-point bounds in `widget.layout_bounds` (`wui_tk_rect2f`) and rounds the outer edges to integers in `widget.bounds` (`wui_tk_rect2i`) for painting and pointer hit testing. Both rectangles use surface device pixels. The UI inspector reports both rectangles.

Nested rows and columns participate in the same layout pass as their parent. A stack (`WUI_TK_BOX_STACK`) places each in-flow child inside the parent's content box, and a default non-box container expands children to fill its bounds. Out-of-flow anchored children follow `wui_tk_anchor_place_below()` and `wui_tk_anchor_place_right()` placement rules, preserving automatic flip and clamp behavior.

A custom widget with its own `measure` and `layout` callbacks is treated as a single leaf element by its parent's flex pass. Set `width_sensitive` in `wui_tk_widget_ops` when a widget's height depends on its assigned width (as `wui_tk_label` does for wrapped text); the layout pass re-measures width-sensitive widgets at their assigned width (up to 4 iterations, requesting another frame if measurement still changes).

The flex layout computes widget geometry, while the UI core manages focus, input, actions, clipping, and scene construction. Retained widgets measure and paint text with the font of their surface ([Text and fonts](#text-and-fonts)); on fontless surfaces, that font uses the cell metrics of the UI font (`wui_tk_grid_font` in `wui_tk_grid_frame.ui_font` or `wui_tk_yasl_ui_frame.font`; [Font API](font-api.md)). CSS `em` and `rem` lengths resolve against the cell height of the scale context and `ch` against the cell width, independently of the text font, except in `font-size` and `line-height`.

## CSS property reference

The parser ignores unknown properties and invalid declaration values, including unresolved custom properties. Define custom properties in `:root` and use `var(--name)` or `var(--name, fallback)` to reference them. The single-window runner reports CSS diagnostics to stderr unless the descriptor supplies a callback. A syntax error in the application's CSS returns `WUI_TK_ERR_VALIDATION` before the window opens.

| Properties | Accepted values |
|---|---|
| `width`, `height`, `min-width`, `min-height`, `max-width`, `max-height`, `gap`, `border-radius`, `border-width`, and `font-size` | Lengths in `px`, `%`, `em`, `rem`, and `ch`. Unitless values use pixels. Sizes accept `auto`, `fit`, and `grow`. `width` and `min-width` also accept `max-content`. `font-size` resolves `em` and `%` against the font size of the parent widget and `rem` against the default font size |
| `padding` and `margin` | One to four lengths in CSS edge order. Use `-top`, `-right`, `-bottom`, and `-left` suffixes for individual edges |
| `border` and per-edge `border-*-width` | Border width, color, or shorthand. `none` and `hidden` clear the width. Borders paint solid |
| `background`, `background-color`, `color`, `border-color`, `ripple`, and `ripple-color` | Colors such as `#RRGGBB`, `#RRGGBBAA`, `transparent`, and `color-mix(in srgb, ...)` |
| `flex-direction` and `flex-wrap` | `row` or `column`, and `nowrap`, `wrap`, or `wrap-reverse` |
| `align-items` and `align-self` | `start`, `end`, `flex-start`, `flex-end`, `center`, and `stretch`. `align-self` also accepts `auto` |
| `justify-content` | `start`, `end`, `flex-start`, `flex-end`, `center`, `space-between`, `space-around`, and `space-evenly` |
| `opacity`, `flex-grow`, and `flex-shrink` | Numbers. Opacity clamps to [0, 1] and flex weights clamp to a minimum of 0 |
| `font-family`, `font-weight`, `font-style`, and `line-height` | Family list of up to 127 bytes, `normal` or `bold` or a weight from 1 to 1000, `normal` or `italic` or `oblique`, and `normal` or a length, percentage, or nonnegative unitless number, respectively. A `line-height` in `em` or a percentage computes to a length from the font size of the widget that sets it, and descendants inherit that length; a unitless number inherits as a factor of the font size of each descendant. The font properties inherit |
| `position`, `z-index`, `top`, `right`, `bottom`, and `left` | `static`, `relative`, or `absolute`, an integer stacking index, and lengths for insets |
| `overflow-x` and `overflow-y` | `visible`, `hidden`, `clip`, `scroll`, or `auto` for one axis ([Scrolling](#scrolling)) |
| `overflow` | Shorthand for `overflow-x` and `overflow-y`: one value sets both axes, and two values set x and then y |
| `cursor` | `auto`, `default`, `arrow`, `text`, `ibeam`, `pointer`, `clickable`, `link`, `hand`, `none`, `crosshair`, `move`, `grab`, `grabbing`, `ew-resize`, `col-resize`, `ns-resize`, `row-resize`, `nwse-resize`, `se-resize`, `nesw-resize`, and `sw-resize` |
| `box-shadow` | Horizontal and vertical offsets, optional blur radius, and color |
| `transition-duration`, `transition`, `animation-duration`, and `ripple-duration` | Time in `ms` or `s`. The first three names share the transition duration |

The parser's property table in `src/ui/css.c` specifies the accepted names and value types. The embedded rules in `assets/ui/core.css` show how built-in controls use them.
