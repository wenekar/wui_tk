/* Centering, button-height, and scene-lint audits with structured C and JSON diagnostics. */

#ifndef WUI_TK_AUDIT_H
#define WUI_TK_AUDIT_H

#include "wui_tk/arena.h"
#include "wui_tk/font.h"
#include "wui_tk/geom.h"
#include "wui_tk/platform.h"
#include "wui_tk/scene.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"
#include "wui_tk/ui.h"

#ifdef __cplusplus
extern "C" {
#endif

struct wui_tk_widget;
struct wui_tk_surface;

/* Standard UI scale factors tested by the 4-scale centering and button audits. */
#define WUI_TK_AUDIT_SCALE_COUNT 4u

/* Returns the standard 4 audit scales {1.0f, 1.25f, 1.5f, 2.0f}. */
WUI_TK_EXPORT void wui_tk_audit_standard_scales(float out_scales[WUI_TK_AUDIT_SCALE_COUNT]);

/* Pixel tolerances for vertical and horizontal centering at a given UI scale. */
typedef struct wui_tk_centering_tolerance {
    float vertical;
    float horizontal;
} wui_tk_centering_tolerance;

/* Single measured glyph with separate ink and visual (cap-box) rectangles. */
typedef struct wui_tk_audit_glyph {
    uint32_t codepoint;
    uint8_t is_icon;
    uint8_t reserved[3];
    wui_tk_rect2f ink;
    wui_tk_rect2f visual;
} wui_tk_audit_glyph;

/* Contiguous text or icon run drawn within one draw list at draw_order. */
typedef struct wui_tk_audit_text_run {
    const wui_tk_audit_glyph *glyphs;
    size_t glyph_count;
    int32_t draw_list;
    int32_t draw_order;
    uint32_t font_role;
    float font_size;
    wui_tk_str fallback_label;
} wui_tk_audit_text_run;

/* Filled control surface shape considered as a candidate parent frame. */
typedef struct wui_tk_audit_shape {
    wui_tk_rect2f rect;
    int32_t draw_list;
    int32_t draw_order;
    wui_tk_color color;
} wui_tk_audit_shape;

/* Subpixel ink and visual bounds of one single-line label or icon-label pair inside parent. */
typedef struct wui_tk_centering_measurement {
    wui_tk_rect2f parent;
    wui_tk_rect2f ink;
    wui_tk_rect2f visual;
    wui_tk_rect2f text_visual;
    wui_tk_rect2f icon_visual;
    float offset_x;
    float offset_y;
    float text_offset_y;
    float icon_offset_y;
    uint8_t check_x;
    uint8_t reserved[3];
} wui_tk_centering_measurement;

/* Audited label-on-frame item produced by centering audits. */
typedef struct wui_tk_centering_item {
    wui_tk_str label;
    wui_tk_str widget;
    uint32_t font_role;
    float font_size;
    wui_tk_centering_measurement measurement;
    float vertical_error;
    float horizontal_error;
    uint8_t off_center;
    uint8_t reserved[3];
} wui_tk_centering_item;

/* Complete result of a scene centering audit. Zero-initialized {0} is valid empty. */
typedef struct wui_tk_centering_audit {
    wui_tk_centering_item *items;
    size_t item_count;
    size_t off_center_count;
    uint32_t unpaired_runs;
    uint32_t multiline_parents;
    float scale;
    wui_tk_centering_tolerance tolerance;
    wui_tk_arena owned_arena;
} wui_tk_centering_audit;

/* Audited framed button item produced by button-size audits. */
typedef struct wui_tk_button_size_item {
    wui_tk_str label;
    wui_tk_rect2f rect;
    float standard_height;
    float difference;
    uint8_t auto_width;
    uint8_t auto_height;
    uint8_t primary;
    uint8_t mismatched;
} wui_tk_button_size_item;

/* Complete result of a button-height consistency audit. Zero-initialized {0} is valid empty. */
typedef struct wui_tk_button_size_audit {
    wui_tk_button_size_item *buttons;
    size_t button_count;
    size_t mismatched_count;
    size_t explicit_count;
    float scale;
    float tolerance;
    wui_tk_arena owned_arena;
} wui_tk_button_size_audit;

/* Scene lint defect categories adapted from wsap-framework ui_debug_lint_kind. */
typedef enum wui_tk_scene_lint_kind {
    WUI_TK_LINT_V_CENTER = 0,
    WUI_TK_LINT_OVERFLOW = 1,
    WUI_TK_LINT_ROW = 2,
    WUI_TK_LINT_INVALID_SCENE = 3
} wui_tk_scene_lint_kind;

/* One structural or alignment defect discovered by wui_tk_audit_scene_lint(). */
typedef struct wui_tk_scene_lint_item {
    uint32_t kind;
    int32_t op_index;
    int32_t other_op_index;
    float offset;
    wui_tk_rect2f text_box;
    wui_tk_rect2f surface;
    wui_tk_str text;
} wui_tk_scene_lint_item;

/* Complete result of wui_tk_audit_scene_lint(). Zero-initialized {0} is valid empty. */
typedef struct wui_tk_scene_lint_report {
    wui_tk_scene_lint_item *items;
    size_t item_count;
    wui_tk_arena owned_arena;
} wui_tk_scene_lint_report;

/* Returns centering tolerance { 0.5f * scale, 1.0f * scale } (non-positive scale defaults to 1.0). */
WUI_TK_EXPORT wui_tk_centering_tolerance wui_tk_centering_tolerance_for_scale(float scale);

/* Prepares glyph cap-box metrics of the role-based font system in fonts at scale before
 * capturing a centering audit frame. Does nothing when fonts is NULL or has no created
 * role-based font system. */
WUI_TK_EXPORT void wui_tk_audit_prepare(wui_tk_font_session *fonts, float scale);

/* Returns true when visual has positive interior margin on both sides and balanced L/R spacing. */
WUI_TK_EXPORT bool wui_tk_audit_looks_centered_x(wui_tk_rect2f parent, wui_tk_rect2f visual);

/* Measures ink and visual centering offsets of runs relative to parent. */
WUI_TK_EXPORT wui_tk_centering_measurement wui_tk_audit_measure_centering(
    wui_tk_rect2f parent,
    const wui_tk_audit_text_run *runs,
    size_t run_count,
    bool check_x);

/* Formats runs in left-to-right visual order into arena (icons formatted as <U+XXXX>). */
WUI_TK_EXPORT wui_tk_str wui_tk_audit_describe_runs(
    const wui_tk_audit_text_run *runs,
    size_t run_count,
    wui_tk_arena *arena);

/* Pairs text runs with their smallest enclosing control shapes (excluding multiline parents,
 * wide control strips, and frames containing inline visual ornaments on horizontal check). */
WUI_TK_EXPORT wui_tk_status wui_tk_audit_pair_runs(
    const wui_tk_audit_text_run *runs,
    size_t run_count,
    const wui_tk_audit_shape *shapes,
    size_t shape_count,
    float scale,
    wui_tk_arena *arena,
    wui_tk_centering_audit *out_audit);

/* Extracts filled rectangular shapes from slice (instances first, falling back to scene ops). */
WUI_TK_EXPORT wui_tk_status wui_tk_audit_collect_slice_shapes(
    const wui_tk_slice *slice,
    int32_t slice_index,
    wui_tk_arena *arena,
    wui_tk_audit_shape **out_shapes,
    size_t *out_count);

/* Extracts merged text and icon runs from slice within instance/op range [first_idx, end_idx).
 * Uses slice->glyph_audits when populated; otherwise shapes WUI_TK_OP_TEXT_RUN with the
 * role-based font system of fonts, or the 5x7 bitmap fallback when fonts is NULL or has no
 * created role-based font system. */
WUI_TK_EXPORT wui_tk_status wui_tk_audit_collect_slice_runs(
    const wui_tk_slice *slice,
    int32_t slice_index,
    size_t first_idx,
    size_t end_idx,
    wui_tk_font_session *fonts,
    wui_tk_arena *arena,
    wui_tk_audit_text_run **out_runs,
    size_t *out_count);

/* Returns off-center items exceeding tolerance sorted descending by worst axis error. */
WUI_TK_EXPORT wui_tk_status wui_tk_audit_select_off_center(
    const wui_tk_centering_item *items,
    size_t item_count,
    wui_tk_centering_tolerance tolerance,
    wui_tk_arena *arena,
    wui_tk_centering_item **out_items,
    size_t *out_count);

/* Formats one centering audit item as a human-readable diagnostic line inside arena. */
WUI_TK_EXPORT wui_tk_str wui_tk_audit_format_centering_item(
    const wui_tk_centering_item *item,
    wui_tk_arena *arena);

/* Audits every text run paired with a filled control frame in scene at scale, measuring text
 * with the role-based font system of fonts, or the 5x7 bitmap font when fonts is NULL or has
 * no created role-based font system. Measures a pixel-space text run
 * (wui_tk_scene_add_text_run_px()) in the physical pixels of scene with its full style, as the
 * renderers draw it, and skips it without the role-based font system, which the renderers
 * need to draw it. Allocates output slices in arena when non-NULL, or in
 * out_audit->owned_arena when arena is NULL. */
WUI_TK_EXPORT wui_tk_status wui_tk_audit_centering(
    const wui_tk_scene *scene,
    wui_tk_font_session *fonts,
    float scale,
    wui_tk_arena *arena,
    wui_tk_centering_audit *out_audit);

/* Audits every slice[0..slice_count) at scale, measuring text like wui_tk_audit_centering(). */
WUI_TK_EXPORT wui_tk_status wui_tk_audit_centering_slices(
    const wui_tk_slice *const *slices,
    size_t slice_count,
    wui_tk_font_session *fonts,
    float scale,
    wui_tk_arena *arena,
    wui_tk_centering_audit *out_audit);

/* Releases any internal arena owned by audit and resets *audit to zero. */
WUI_TK_EXPORT void wui_tk_centering_audit_destroy(wui_tk_centering_audit *audit);

/* Evaluates explicit button items against each item's standard_height within tolerance. */
WUI_TK_EXPORT wui_tk_status wui_tk_audit_button_items(
    const wui_tk_button_size_item *buttons,
    size_t button_count,
    float scale,
    float tolerance,
    wui_tk_arena *arena,
    wui_tk_button_size_audit *out_audit);

/* Formats a single button-size item as a human-readable diagnostic line inside arena. */
WUI_TK_EXPORT wui_tk_str wui_tk_audit_format_button_size_item(
    const wui_tk_button_size_item *item,
    wui_tk_arena *arena);

/* Releases any internal arena owned by audit and resets *audit to zero. */
WUI_TK_EXPORT void wui_tk_button_size_audit_destroy(wui_tk_button_size_audit *audit);

/* Inspects scene operations for invalid stacks, vertical off-centering, horizontal text
 * overflow, and misaligned same-row text labels, measuring text with the role-based font
 * system of fonts or the 5x7 bitmap fallback when fonts is NULL or has no created role-based
 * font system. Measures pixel-space text runs like wui_tk_audit_centering(). */
WUI_TK_EXPORT wui_tk_status wui_tk_audit_scene_lint(
    const wui_tk_scene *scene,
    wui_tk_font_session *fonts,
    wui_tk_arena *arena,
    wui_tk_scene_lint_report *out_report);

/* Releases any internal arena owned by report and resets *report to zero. */
WUI_TK_EXPORT void wui_tk_scene_lint_report_destroy(wui_tk_scene_lint_report *report);

/* Formats a centering audit summary and off-center items as structured JSON inside arena. */
WUI_TK_EXPORT wui_tk_str wui_tk_audit_centering_to_json(
    const wui_tk_centering_audit *audit,
    wui_tk_arena *arena);

/* Writes centering audit JSON report atomically to UTF-8 file path. */
WUI_TK_EXPORT wui_tk_status wui_tk_audit_write_centering_report(
    wui_tk_str path,
    const wui_tk_centering_audit *audit,
    wui_tk_centering_tolerance tolerance,
    float scale);

/* Formats a button-size audit summary and mismatched items as structured JSON inside arena. */
WUI_TK_EXPORT wui_tk_str wui_tk_audit_buttons_to_json(
    const wui_tk_button_size_audit *audit,
    wui_tk_arena *arena);

/* Writes button-size audit JSON report atomically to UTF-8 file path. */
WUI_TK_EXPORT wui_tk_status wui_tk_audit_write_button_report(
    wui_tk_str path,
    const wui_tk_button_size_audit *audit,
    float scale);

/* Formats a scene-lint report as structured JSON inside arena. */
WUI_TK_EXPORT wui_tk_str wui_tk_audit_scene_lint_to_json(
    const wui_tk_scene_lint_report *report,
    wui_tk_arena *arena);


/* One named sub-rectangle reported by widget debug_parts for hit/lint inspection. */
typedef struct wui_tk_debug_part_item {
    const char *name;
    char *text;
    wui_tk_rect2i rect;
    int32_t index;
} wui_tk_debug_part_item;

/* Dynamic collection of debug sub-parts. Zero-initialized {0} is valid empty. */
typedef struct wui_tk_debug_parts {
    wui_tk_debug_part_item *items;
    int32_t n;
    int32_t cap;
} wui_tk_debug_parts;

/* Frees the text copies and the item array owned by parts and resets parts to an empty collection.
 * Does nothing when parts is NULL. */
WUI_TK_EXPORT void wui_tk_debug_parts_free(wui_tk_debug_parts *parts);
/* Appends a named sub-rectangle part with index and rect to out, without text. Stores name without copying it.
 * Does nothing when out is NULL or allocation for the new part fails. */
WUI_TK_EXPORT void wui_tk_debug_part(
    wui_tk_debug_parts *out,
    const char *name,
    int32_t index,
    wui_tk_rect2i rect);
/* Appends a named sub-rectangle part with index and rect to out, copying len bytes of text into an owned
 * NUL-terminated string when text is not NULL and len is greater than 0. Stores name without copying it.
 * Does nothing when out is NULL or allocation for the new part fails. */
WUI_TK_EXPORT void wui_tk_debug_part_text(
    wui_tk_debug_parts *out,
    const char *name,
    int32_t index,
    wui_tk_rect2i rect,
    const char *text,
    size_t len);
/* Clears the existing parts in out, freeing their text copies, then collects the debug parts reported by widget
 * and widget scroll parts. Does nothing when out is NULL and collects nothing for a NULL or destroyed widget. */
WUI_TK_EXPORT void wui_tk_debug_collect_parts(
    const struct wui_tk_widget *widget,
    wui_tk_debug_parts *out);

/* View bundle inspected by retained debug tree/hit/scene/lint routines. */
typedef struct wui_tk_debug_view {
    const char *name;
    const struct wui_tk_widget *root;
    const struct wui_tk_surface *surface;
    const wui_tk_scene *scene;
} wui_tk_debug_view;

/* Returns the type name of widget, or 'widget' when widget, widget->ops, or the type name is NULL. */
WUI_TK_EXPORT const char *wui_tk_debug_type_name(const struct wui_tk_widget *widget);
/* Finds the first widget under root matching selector. Selector forms are a '/'-separated child-index path from
 * root, a '~' overlay path, a '0x' hexadecimal address, and a '.class', '#id', '@debug_key', or bare type-name
 * selector searched in root and overlays. Returns NULL when root or selector is NULL, selector is empty, or no
 * widget matches. */
WUI_TK_EXPORT const struct wui_tk_widget *wui_tk_debug_find(
    const struct wui_tk_widget *root,
    const char *selector);
/* Writes the debug path of widget relative to root into buf with capacity cap as '/'-separated child indices, or
 * as '~overlay_index' followed by child indices for a widget in an overlay. Returns false when buf is NULL, cap
 * is below 2, widget is not in the tree of root, or the path does not fit in buf. */
WUI_TK_EXPORT bool wui_tk_debug_path(
    const struct wui_tk_widget *root,
    const struct wui_tk_widget *widget,
    char *buf,
    size_t cap);
/* Returns the frontmost widget under root containing point p, considering child order, clipping, hidden and
 * pointer-transparent state, and widget debug parts. Returns NULL when no widget under root contains p. */
WUI_TK_EXPORT const struct wui_tk_widget *wui_tk_debug_widget_at(
    const struct wui_tk_widget *root,
    wui_tk_vec2i p);
/* Returns the widget in the tree of view->root that owns scene operation op_index of view->scene.
 * Returns NULL when view or view->scene is NULL, op_index belongs to no scope, or the owner is not in the tree. */
WUI_TK_EXPORT const struct wui_tk_widget *wui_tk_debug_op_owner(
    const wui_tk_debug_view *view,
    int32_t op_index);
/* Returns the text box of a text op of scene: the cell box of a WUI_TK_OP_GRID_TEXT op
 * (wui_tk_scene_grid_text_box()) or the layout bounds of a pixel-space WUI_TK_OP_TEXT_RUN op.
 * Returns an empty rectangle for any other op. */
WUI_TK_EXPORT wui_tk_rect2i wui_tk_debug_text_box(
    const wui_tk_scene *scene,
    const wui_tk_scene_op *op);

/* Writes the widget tree starting at start as JSON into j, using view->root when start is NULL and including
 * surface overlays at the root. A negative max_depth means no depth limit. Writes a JSON null when view or start
 * is NULL or start is not in the tree of view->root. */
WUI_TK_EXPORT void wui_tk_debug_write_tree(
    wui_tk_json_writer *j,
    const wui_tk_debug_view *view,
    const struct wui_tk_widget *start,
    int32_t max_depth);
/* Writes a JSON description of widget, including style, parts, and pixel text operations owned by widget, into j.
 * Writes a JSON null when view or widget is NULL or widget is not in the tree of view->root. */
WUI_TK_EXPORT void wui_tk_debug_write_widget(
    wui_tk_json_writer *j,
    const wui_tk_debug_view *view,
    const struct wui_tk_widget *widget);
/* Writes a JSON hit report for point p in view into j: the point, the target widget at p, the ancestor stack of
 * the target with the parts containing p, and up to 8 scene operations under p. Writes a JSON null when view or
 * view->root is NULL. */
WUI_TK_EXPORT void wui_tk_debug_write_hit(
    wui_tk_json_writer *j,
    const wui_tk_debug_view *view,
    wui_tk_vec2i p);
/* Writes a JSON summary and the operations of view->scene into j, restricted to operations owned by filter when
 * filter is not NULL. Writes a JSON null when view or view->scene is NULL. */
WUI_TK_EXPORT void wui_tk_debug_write_scene(
    wui_tk_json_writer *j,
    const wui_tk_debug_view *view,
    const struct wui_tk_widget *filter);

typedef enum wui_tk_debug_lint_kind {
    WUI_TK_DEBUG_LINT_V_CENTER = 0,
    WUI_TK_DEBUG_LINT_OVERFLOW = 1,
    WUI_TK_DEBUG_LINT_ROW = 2
} wui_tk_debug_lint_kind;

typedef struct wui_tk_debug_lint {
    const struct wui_tk_widget *owner;
    wui_tk_rect2i text_box;
    wui_tk_rect2i surface;
    uint32_t kind;
    int32_t op;
    int32_t other_op;
    int32_t offset;
} wui_tk_debug_lint;

/* Collects scene lint findings of view->scene for vertical centering, overflow, and row alignment.
 * Returns the total number of findings and stores the first cap findings in out when out is not NULL.
 * Returns 0 when view or view->scene is NULL. */
WUI_TK_EXPORT int32_t wui_tk_debug_lint_scene(
    const wui_tk_debug_view *view,
    wui_tk_debug_lint *out,
    int32_t cap);
/* Writes a JSON object with the count and findings collected by wui_tk_debug_lint_scene(view) into j. */
WUI_TK_EXPORT void wui_tk_debug_write_lint(
    wui_tk_json_writer *j,
    const wui_tk_debug_view *view);

typedef enum wui_tk_debug_overlay_flags {
    WUI_TK_DEBUG_OVERLAY_BOUNDS = 1 << 0,
    WUI_TK_DEBUG_OVERLAY_BOX    = 1 << 1,
    WUI_TK_DEBUG_OVERLAY_TEXT   = 1 << 2,
    WUI_TK_DEBUG_OVERLAY_PARTS  = 1 << 3,
    WUI_TK_DEBUG_OVERLAY_LABEL  = 1 << 4,
    WUI_TK_DEBUG_OVERLAY_LINT   = 1 << 5
} wui_tk_debug_overlay_flags;

#define WUI_TK_DEBUG_OVERLAY_DEFAULT \
    (WUI_TK_DEBUG_OVERLAY_BOUNDS | WUI_TK_DEBUG_OVERLAY_BOX | \
     WUI_TK_DEBUG_OVERLAY_PARTS | WUI_TK_DEBUG_OVERLAY_LABEL | \
     WUI_TK_DEBUG_OVERLAY_LINT)

typedef struct wui_tk_debug_overlay {
    const struct wui_tk_widget *selected;
    wui_tk_vec2i pointer;
    unsigned flags;
    bool has_pointer;
} wui_tk_debug_overlay;

/* Appends debug overlay drawing selected by overlay->flags, including the highlighted focused or selected widget
 * and the part under overlay->pointer, to scene using view. Returns false when the appended operations overflow
 * scene and true otherwise, including when scene, view, view->root, or overlay is NULL, overlay->flags is 0, or
 * scene is invalid. */
WUI_TK_EXPORT bool wui_tk_debug_overlay_append(
    wui_tk_scene *scene,
    const wui_tk_debug_view *view,
    const wui_tk_debug_overlay *overlay);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_AUDIT_H */
