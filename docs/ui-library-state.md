# UI library

Use `ui/ui.h` to build a screen.
The surface manages updates.
The widget tree manages composition.
Controls use one action callback type.
Rows, columns, and stacks use the UI flex layout.
For a complete window example, see [Build a window screen](ui-screen-guide.md).

**Note (2026-11-30):** This document moved here from `wsap_term`. Many identifiers in it predate the `wui_tk_` prefix and the current file layout, and need to be checked against the headers in `include/wui_tk/`.

## Build a screen

Describe the widget tree with `ui_node_desc` values.
Mount it once with `ui_view_mount()`.
The view owns the widget storage.
It copies the descriptor strings.
The app owns the userdata for actions and events.
Keep the view alive while the surface uses its widgets.

```c
#include "ui/ui.h"

struct settings_screen {
    struct ui_view *view;
};

static bool action(struct ui_widget *source,
                   const struct ui_action *event, void *userdata)
{
    (void)source;
    struct settings_screen *screen = userdata;
    if (event->kind == UI_ACTION_ACTIVATE && event->id == 1) {
        return true;
    }
    return false;
}

static bool settings_init(struct settings_screen *screen,
                          struct ui_surface *surface)
{
    const struct ui_node_desc root = {
        .kind = UI_NODE_COLUMN,
        .key = "settings",
        .class_name = "settings",
        .children = UI_NODES(
            { .kind = UI_NODE_INPUT, .key = "search",
              .props.input = { .placeholder = "Search",
                               .accessible_name = "Search" } },
            { .kind = UI_NODE_BUTTON, .key = "apply", .action_id = 1,
              .props.button = { .text = "Apply" } }
        ),
        .child_count = 2,
        .on_action = action,
        .action_userdata = screen,
    };
    screen->view = ui_view_mount(&root, NULL);
    if (!screen->view)
        return false;
    if (!ui_surface_set_root(surface, ui_view_root(screen->view))) {
        ui_view_destroy(screen->view);
        screen->view = NULL;
        return false;
    }
    return true;
}
```

The descriptor arrays and strings only need to stay valid through `ui_view_mount()`.
`ui_view_update()` re-describes the mounted view with a new descriptor tree.
It takes over each widget that it matches by key.
See [Build a window screen](ui-screen-guide.md) for the match rules.
Use `ui_view_mount_ex()` to get the error, details, and the descriptor that caused it.
The diagnostic node is borrowed from the descriptor tree.
Read it while the tree is valid.
Label descriptors can include a link target.
`ui_view_mount()` copies that target into the label.
Set `bind.input`, `bind.label`, or another typed binding to get a control handle.
The view writes these slots only after a successful mount.
The handles stay valid until the view is destroyed.
You can also use `ui_view_input()` or another typed lookup.
Call setters on the handle when application state changes.
This practice preserves focus and edit state in the mounted control.
Destroying the view detaches and destroys its widget tree.
Call `ui_view_destroy()` after event or action dispatch returns.

Initialize the surface before you mount the view.
Set the viewport size with `ui_surface_resize()`.
Set the surface scale with `ui_surface_set_scale()`.
Set the surface theme with `ui_surface_set_sheet()`.
Use CSS for gaps, padding, alignment, colors, and control sizes.
A row, a column, and a stack take `flex-direction`, `align-items`,
`justify-content`, `gap`, and `padding` from CSS.
A selector can combine pseudo-classes, such as `.tab:checked:hover`, and matches when every one of them applies.
The cascade orders rules by class count and source position; pseudo-classes do not raise a rule above a later rule.
A disabled control does not match `:hover`, because selectors cannot use `:not()`.
`color-mix(in srgb, <color> [<percentage>], <color> [<percentage>])` mixes two colors.
The core stylesheet derives its pressed colors with `color-mix()` from variables that themes set, such as `--control-hover-bg` and `--fg`.
A theme that sets only base colors therefore gets matching pressed colors.
Set `--control-active-bg`, `--tab-active-hover-bg`, or `--tab-pressed-bg` in a theme to choose those colors directly.

Send keys and pointer input through `ui_surface_dispatch()`.
The host sets `ui_key_event.edit_unit` for editing keys.
Use `ui_edit_unit_for_mods()` with the binding policy of the host.
The host also sets `ui_key_event.edit_command` for keys that edit text.
Use `ui_edit_command_for_key()` with the same policy.
The input widget uses `edit_unit` for arrow movement and text deletion.
Shift extends a text selection during arrow movement.
Click an input to place the caret.
Drag to select text.
Double-click selects a word.
Triple-click selects the whole value in an input.
Triple-click selects the line in a label.
Ctrl+A or Command+A also selects all text.
The host supplies the platform double-click interval.
The default interval is 400 ms.
Set an accessible name on each input and dropdown.
Do not use placeholder text as the name.
The macOS policy uses Option for words.
It uses Command for line edges.
The default policy uses Control for words.
Both policies preserve raw modifiers and the native key event.
Send a UTF-8 commit or paste with `ui_event_text()`.
An unhandled Tab key moves focus forward.
Shift+Tab moves focus backward.
A pointer press hides focus rings until the next navigation or typing key.
A shortcut with Ctrl, Alt, or Super does not show focus rings, and neither does a modifier, lock, or media key.
`:focus` matches the focused control and its ancestors after any input.
`:focus-visible` matches the focused control while focus rings show.
The core stylesheet styles text inputs with `:focus` and other controls with `:focus-visible`.

Call `ui_surface_tick()` to advance animations.
Build the frame with `ui_surface_build_scene()`.
Render that scene through the host backend.
The host calls `ui_surface_take_frame_request()` at the start of a frame.
The host then advances animations.
Next, the host builds the scene.
Requests made during this work schedule a later frame.
The `request_frame` callback of the host must queue a frame.
It must not render inside a setter or event callback.
Nested scene builds fail.

## Actions

An action contains a kind, an action ID, and an item index.
Buttons emit `UI_ACTION_ACTIVATE`.
Inputs emit `UI_ACTION_CHANGE`.
Menus and palettes emit activation and close actions.
Menus emit highlight actions for previews.
Dropdowns emit change actions with the selected item index.

Set an action handler with `ui_widget_set_action_handler()`.
The action starts at its source control.
It then moves upward through the ancestors of the control.
Return true from the handler to stop the action.
A root handler can handle all controls on a screen.
The handler stays set when the widget moves to another surface.
Control actions do not need an event bus subscription.

Use `ui_widget_set_event_handler()` for screen-level input.
The widget type handles the event first.
The screen handler runs when the widget type does not handle the event.
The screen handler receives key releases.
Keep handler userdata valid until you destroy the widget.

A menu can span several native surfaces.
Its menu options use the same `ui_action_handler` type.
The submenu provider returns model data.
This provider remains separate from action delivery.

## Buttons

A button copies its text.
The core stylesheet gives a button 0.4em vertical and 1ch horizontal padding and a 1 px border.
A button without a fixed size measures its text, that padding, and that border.
Set `padding` and `border-width` in a later `.button` rule to change the size.
`ui_button_set_text()` returns false if memory allocation fails.
The call also returns false if text exceeds `INT_MAX` bytes.
A failed call keeps the previous text.
Pass NULL to clear the text.
Destroy the button widget when its owner closes.

## Inputs

An input copies its text and placeholder.
`ui_input_set_text()` and `ui_input_set_placeholder()` return false if memory
allocation fails or if the source is longer than `INT_MAX` bytes.
A failed call keeps the previous value.
Text input removes invalid UTF-8 bytes and ASCII control characters.
The text setter clears the edit history and moves the caret to the end.
The text setter does not emit a change action.
User edits and accessibility edits emit a change action.
Destroy the input widget when its owner closes.

## Labels

A label owns a dynamic copy of its text.
`ui_label_set_text()` does not truncate text.
The call returns false if memory allocation fails.
The call also returns false if text exceeds `INT_MAX` bytes.
A failed call keeps the previous text and selection.
Pass NULL to clear the text and free its storage.
Destroy the widget when its owner closes.

Labels wrap text at word boundaries by default.
Use `ui_label_set_wrap()` for character wrapping, clipping, or end ellipsis.
Ellipsis applies to each explicit line when line width is insufficient.
Blank lines and trailing newlines retain their height.
CRLF counts as one line break.
Measurement, painting, and pointer input use the same line breaks.
`ui_label_set_align()` selects left, center, or right alignment.
Use CSS padding to inset label content.
A single visual line stays vertically centered.
Multiple lines start at the top.
Text uses terminal cell metrics.
Labels do not provide proportional shaping or full Unicode word segmentation.

Enable selection with `ui_label_set_selectable(label, true)`.
Drag the pointer to select text across lines.
Double-click to select a word.
Triple-click to select an explicit line.
Shift-click extends the selection.
Left and Right move the selection endpoint.
Hold Shift with Left or Right to extend the selection.
Home and End move to the start and end of the text.
Ctrl+A or Command+A selects all text.
Ctrl+C or Command+C copies the selected text.
Escape clears the selection.
Selection offsets from `ui_label_selection()` are UTF-8 byte offsets.
Copying preserves original text and line breaks.
Selection does not edit label text.

Use `ui_label_set_link()` to attach a URL or target string.
Click the text to activate the link.
Alternatively, focus the label and press Enter or Space.
The label emits `UI_ACTION_ACTIVATE` with its action ID.
An application handler can intercept the action.
If no handler intercepts the action, the `open_url` service of the host opens the target.
The host determines which target formats it accepts.
`ui_label_set_disabled()` blocks activation and selection gestures.
A link can also be selectable.
Dragging to select text does not activate the link.
Plain labels do not accept keyboard focus.
Selectable labels and links participate in Tab focus traversal.

The surface host provides optional `copy_text` and `open_url` callbacks.
The UI client connects these callbacks to the system clipboard and platform URL opener.
The callbacks borrow strings only for the duration of the call.
A headless host can record these requests without launching a browser.

Style these label parts with CSS:

```css
.label-selection { background: #45475a; color: #ffffff; }
.label-link { color: #89b4fa; border-width: 1px; }
.label-link:hover, .label-link:focus-visible { color: #b4befe; }
.label-link:disabled { color: #585b70; }
.label-focus { border-color: #89b4fa; border-width: 1px; }
```

The border width of `.label-link` sets underline thickness.
The border properties of `.label-focus` set the focus outline, which the label draws while focus rings show.
The CSS `cursor` property overrides the default cursor of the label.
A selectable label uses a text cursor.
A link uses a pointer cursor over its painted text.
The inspector reports content bounds and each visible text line.

## Toggles

A checkbox, radio button, or switch paints its CSS `background` behind the whole row and inside its box, dot, or off track.
Its `border-color` colors the box edge, or the track of a switch that is on.
Its text `color` paints the label, the check mark or dot, and the switch knob.
When the background is set, a switch that is off outlines its track in the text color so the track stays visible against the row.

## Composition

All controls use the same child attachment functions.
A scrollview accepts one content child and its own scroll bar.
A second content widget fails.
The existing child widget remains unchanged.
Updating list items preserves list attachments and handlers.
Dropdowns copy their items.
They show a searchable popup.
A dropdown adds its popup to the surface overlay layer.
The popup can extend outside scrollviews.
The popup follows the anchor when the layout changes.
It closes when a clipping ancestor scrolls the anchor out of sight.
`ui_dropdown_set_value()` returns false when it cannot update the label.
A failed call keeps the previous selection.
Scrollviews can show an optional draggable scroll track.
Scrollviews scroll focused descendants into view.

Child widgets paint in insertion order.
The last child widget paints on top.
Pointer input targets the topmost visible hit region.
An unhandled event moves upward from that target to its ancestors.
The event does not pass to an underlying sibling widget.
Pointer capture redirects event delivery.
Each handler receives the event once.
Clicking blank or passive content clears keyboard focus.
Clicks inside a modal window retain focus within that modal.

The UI context tracks the hover target.
It sends a leave event when the hover target changes.
An icon without an action ID or an event handler leaves the hover state and the pointer cursor to the widget behind it.
A modal subtree blocks pointer input to other controls.
Focus traversal remains inside the active modal subtree.
The context restores the previous focus when the modal closes.

Widget bounds and pointer positions use surface coordinates.
Paint commands use widget-local coordinates.
Use the geometry conversion helpers in `widget.h`.

## Custom widgets

Give each operation table a name.
A paint callback draws only its own content.
The framework paints child widgets.
Set `clip_children` to clip child painting and pointer input.
Set `hit_test` when the hit region differs from widget bounds.

The measure callback of a container measures its child widgets.
The layout callback places child widgets with `ui_widget_place()`.
Without those callbacks, the framework provides a stack layout.
Use `prepare` to update content and child links before style and layout passes.
Do not modify content or layout inside paint callbacks.

A setter marks dirty state with `ui_widget_invalidate()`.
Invalidating measurement also invalidates layout.
Any invalidation asks for a frame, and the frame paints the tree.
The surface resolves content, style, measurement, and layout before handling input and building scenes.

Report internal hit regions through `debug_parts`.
Check a modified screen with the [UI inspector](https://github.com/wenekar/wsap_term/blob/main/docs/ui-debugging.md).
The alignment lint check must pass without findings.
Capture a screenshot to verify visual output.

## Lifetime

The caller owns storage passed to a widget `_init` function. A `_new` constructor allocates a widget and transfers ownership to the parent when it attaches the widget. A detached constructor-owned widget belongs to the caller.

`wui_tk_widget_destroy()` releases widget resources and destroys descendants. It releases constructor-owned storage after active dispatch, and the caller releases storage passed to an `_init` function.
Destroy the surface before you free its root widget storage.
The surface also owns its overlay widgets, which float above the root.

Detaching a widget cancels focus, capture, hover, and context subscriptions.
A handler can detach or destroy any widget, including its own widget. Use `wui_tk_surface_post()` to release caller-owned widget or surface storage after the busy section ends.
`ui_surface_destroy()` returns false for a busy surface.
Do not copy a widget struct after initialization or attachment.

## Accessibility

Each initialized widget receives a stable, nonzero accessibility ID.
Virtual children use IDs from `ui_widget_accessibility_id_allocate()`.
The accessibility tree copies names, descriptions, and values.
It also stores roles, states, actions, and device-pixel bounds.
Bounds start at the top-left corner of the surface.
Text offsets count UTF-8 bytes.
The tree removes invalid UTF-8 bytes before copying strings.
It adjusts text offsets to match the copied value.
A tree rebuild reuses unchanged values from the previous tree.
The rebuild does not copy unchanged values again.
Widgets can supply help text and an invalid state flag.
Providers receive the same tree on every platform.
The provider API uses an opaque native handle and a small callback set.
It receives a snapshot only for the duration of each publish call.
It sends actions through the shared action sink.
The window queues those actions for the UI thread.
The dispatcher validates the target control before executing an action.
It rejects hidden, disabled, ignored, or unsupported targets.
The tree indexes IDs for fast lookup and duplicate detection.

AccessKit maps the tree to AT-SPI on Linux and to AppKit accessibility elements on macOS. The C adapter resides in `src/host/yasl/accessibility/accessibility.c` in `wui_tk`, and the UI core does not depend on AccessKit. Keep native platform types in the surface provider, and keep the UI tree and provider interface platform neutral. While a modal is open, the accessibility tree exposes only the modal path and content, and actions cannot reach controls behind the modal. Password nodes do not copy their value or text offsets into the tree.

Each drawn frame publishes accessibility changes without checking UI damage, and a window publishes accessibility data only while its provider is active. On Linux, the adapter watches `IsEnabled` and `ScreenReaderEnabled` on `org.a11y.Status` (`/org/a11y/bus`, plus `NameOwnerChanged` for `org.a11y.Bus`) through a direct non-blocking `AF_UNIX` D-Bus v1 wire client without loading `libdbus-1`. By default on Linux (`-Daccessibility_static=false` in Meson and `-DWUI_TK_ACCESSIBILITY_STATIC=OFF` in CMake), the adapter loads `libaccesskit-c-0.23.so.0` lazily via `dlopen()` on AT-SPI activation or when `WSAP_ACCESSIBILITY=1` is set. On macOS, AccessKit links statically, and `accesskit-c`'s `-lobjc` and `-lc++` libraries are restricted to Apple targets. When a client begins listening, the provider sends an empty action request so the window renders a frame that publishes the complete tree.

| Control | Scope | Effect |
|---|---|---|
| `accessibility_static` / `WUI_TK_ACCESSIBILITY_STATIC` | Linux build option (default `false` / `OFF`) | Links `accesskit-c` statically instead of loading `libaccesskit-c-0.23.so.0` lazily via `dlopen()` |
| `WUI_TK_ACCESSKIT_LIB` | Linux runtime environment variable | Overrides the shared library path passed to `dlopen()` when lazy loading is active |
| `WSAP_ACCESSIBILITY=1` | Linux runtime environment variable | Loads the AccessKit adapter eagerly and prepares local snapshots before AT-SPI activation without changing desktop settings |
| `WSAP_ACCESSIBILITY=0` | Linux runtime environment variable | Disables the Linux AT-SPI monitor and AccessKit adapter |

The terminal view updates its accessibility text at most once every 100 ms.
A timer sends the final text change after a burst of terminal output.
A terminal text update does not need to invalidate the UI scene.
Removed or detached macOS elements return empty results.
They cannot execute actions.
A provider without an action sink is read-only.
Text runs use the generated UAX #29 grapheme and word boundary tables in `src/base/unicode/uax29.c` in `wui_tk`.
The adapter converts text selections between run character indices and UTF-8 byte offsets.
AccessKit manages native events and platform text offsets.

The terminal view exposes up to 500 history rows above the current viewport.
It also exposes visible screen text, the cursor position, and selected text ranges.
This content is read-only.
History text preserves grapheme clusters and joins soft-wrapped rows.
History retrieval reads from the terminal writer section.
Retrieval does not alter current text selections.

Run `ui-accessibility-test` to verify accessibility trees and action routing.
Run `history-text-test` to verify Unicode history handling and viewport boundaries.
Run `darwin-native-app-test` to verify AppKit output, ranges, ordering, and object lifetimes.
These tests do not replace testing with VoiceOver and Orca.
The visual bell flashes the terminal view when the bell triggers.
High contrast mode applies a high-contrast color palette.
Tab bars move focus across tabs and the New Tab button using Left and Right.
Enter or Space activates the focused item.
`.tab:active` colors a pressed tab, and `.tab:checked:hover` colors the hovered selected tab.
Each rule applies only when it sets a background that differs from `.tab` or `.tab:hover`.
A pressed tab draws its title in the selected-tab text color unless `.tab:active` sets a text color.
Menus scroll by one visible page with Page Up and Page Down.

## Scope

The library provides terminal controls and small application screens.
Text geometry uses terminal cell metrics.
The library does not provide a general proportional-text editor.
Terminal cells remain a separate render input.
The terminal engine and render backends do not depend on the screen API.

The `wui_tk` tests cover UI behavior in its `tests/ui/` directory. The integrated screen test is `acceptance_test.c`; the `tests/host_yasl/` directory covers the window host.

## Flex layout

The UI flex layout calculates the bounds of boxes and default containers.
The code lives in `src/ui/layout.c` in `wui_tk`.
The build does not download external code.
Each layout pass allocates one node array and frees it when the pass ends.

Set sizes with CSS:

```css
.panel { flex-direction: column; width: grow; height: grow; gap: 8px; }
.sidebar { width: 180px; }
.content { width: grow; min-width: 80px; max-width: 600px; }
.note { width: 50%; height: fit; }
```

`fit` sizes an element to its content.
`auto` uses the content size or the control default.
`grow` distributes available space among growing items on that axis.
A fixed size does not shrink.
A fit or grow item can shrink down to its minimum size.
The layout shrinks the largest items first.
Percent sizes calculate space after subtracting parent padding and gaps.
Use `min-width`, `min-height`, `max-width`, and `max-height` to define limits.
Use padding and gaps to space widgets.
Use `margin` to space one child from its siblings and from the parent bounds.
The layout places the margin box of each child.
The surface ignores the margin of the root widget.
An anchored popup ignores its margin and follows its placement rules.
Individual widget parts can also use margins, such as menu separators.
The layout engine does not support weighted `flex-grow` or `justify-content: space-between`.

The layout computes floating-point bounds.
`widget.layout_bounds` stores these bounds in surface space.
`widget.bounds` rounds outer edges to integers for painting and pointer input.
The inspector reports both sets of bounds.

A nested row or column shares the layout pass of its parent.
A stack places each child on the parent content box.
A default container expands each child to fill container bounds.
Anchored child widgets follow popup placement rules.
These rules preserve automatic flip and clamp behaviors.

A custom widget can retain its own measure and layout callbacks.
The layout treats that widget as a single element.
Set `width_sensitive` in widget ops when content height depends on width.
The layout pass measures this content using the assigned width.
The label widget uses this flag for wrapped text.
Measurement changes can request a subsequent frame.

The flex layout manages layout geometry.
The UI library manages focus, input, actions, clipping, and scene construction.
The text painter measures and draws text with the cell metrics of the UI font, the `wui_tk_grid_font` descriptor in `wui_tk_grid_frame.ui_font`; see [Font API](font-api.md).
Layout sizes can use pixels without cell units.
Proportional text rendering is a separate planned change.
