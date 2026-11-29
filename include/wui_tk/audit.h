/* Centering, button-height, and scene-lint audits with structured C and JSON diagnostics. */

#ifndef WUI_TK_AUDIT_H
#define WUI_TK_AUDIT_H

#include "wui_tk/arena.h"
#include "wui_tk/geom.h"
#include "wui_tk/imm.h"
#include "wui_tk/scene.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"
#include "wui_tk/ui.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Standard UI scale factors tested by the 4-scale centering and button audits. */
#define WUI_TK_AUDIT_SCALE_COUNT 4u

/* Returns the standard 4 audit scales {1.0f, 1.25f, 1.5f, 2.0f}. */
WUI_TK_EXPORT void wui_tk_audit_standard_scales(float out_scales[WUI_TK_AUDIT_SCALE_COUNT]);

/* Pixel tolerances for vertical and horizontal centering at a given UI scale. */
typedef struct wui_tk_centering_tolerance {
    float vertical;
    float horizontal;
} wui_tk_centering_tolerance;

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

/* Audited label-on-frame item produced by wui_tk_audit_centering(). */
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

/* Audited framed button item produced by wui_tk_audit_buttons(). */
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

/* Audits every text run paired with a filled control frame in scene using fonts at scale.
 * Allocates output slices in arena when non-NULL, or in out_audit->owned_arena when arena is NULL. */
WUI_TK_EXPORT wui_tk_status wui_tk_audit_centering(
    const wui_tk_scene *scene,
    wui_tk_font_system *fonts,
    float scale,
    wui_tk_arena *arena,
    wui_tk_centering_audit *out_audit);

/* Releases any internal arena owned by audit and resets *audit to zero. */
WUI_TK_EXPORT void wui_tk_centering_audit_destroy(wui_tk_centering_audit *audit);

/* Audits every framed button recorded in imm against its recorded standard_height at scale.
 * Allocates output slices in arena when non-NULL, or in out_audit->owned_arena when arena is NULL. */
WUI_TK_EXPORT wui_tk_status wui_tk_audit_buttons(
    const wui_tk_imm_ctx *imm,
    float scale,
    wui_tk_arena *arena,
    wui_tk_button_size_audit *out_audit);

/* Releases any internal arena owned by audit and resets *audit to zero. */
WUI_TK_EXPORT void wui_tk_button_size_audit_destroy(wui_tk_button_size_audit *audit);

/* Inspects scene operations for invalid stacks, vertical off-centering, horizontal text overflow,
 * and misaligned same-row text labels. */
WUI_TK_EXPORT wui_tk_status wui_tk_audit_scene_lint(
    const wui_tk_scene *scene,
    wui_tk_font_system *fonts,
    wui_tk_arena *arena,
    wui_tk_scene_lint_report *out_report);

/* Releases any internal arena owned by report and resets *report to zero. */
WUI_TK_EXPORT void wui_tk_scene_lint_report_destroy(wui_tk_scene_lint_report *report);

/* Formats a centering audit summary and off-center items as structured JSON inside arena. */
WUI_TK_EXPORT wui_tk_str wui_tk_audit_centering_to_json(
    const wui_tk_centering_audit *audit,
    wui_tk_arena *arena);

/* Formats a button-size audit summary and mismatched items as structured JSON inside arena. */
WUI_TK_EXPORT wui_tk_str wui_tk_audit_buttons_to_json(
    const wui_tk_button_size_audit *audit,
    wui_tk_arena *arena);

/* Formats a scene-lint report as structured JSON inside arena. */
WUI_TK_EXPORT wui_tk_str wui_tk_audit_scene_lint_to_json(
    const wui_tk_scene_lint_report *report,
    wui_tk_arena *arena);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_AUDIT_H */
