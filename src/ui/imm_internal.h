/* Internal shared declarations across imm_context.c, imm_slice.c, and imm_widgets.c. */

#ifndef WUI_TK_IMM_INTERNAL_H
#define WUI_TK_IMM_INTERNAL_H

#include "wui_tk/imm.h"

#include "base/grow.h"
#include "base/hash.h"
#include "base/unicode.h"
#include "font/internal/shared.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define IMM_MAX_ID_DEPTH 64u
#define IMM_MAX_DISABLED_DEPTH 64u
#define IMM_MAX_PADDING_DEPTH 32u
#define IMM_MAX_SPACING_DEPTH 32u
#define IMM_MAX_FONT_DEPTH 32u
#define IMM_MAX_TAB_DEPTH 16u
#define IMM_MAX_SLICE_DEPTH 32u
#define IMM_MAX_CHILD_DEPTH 32u
#define IMM_MAX_POPUP_DEPTH 16u
#define IMM_MAX_CARD_DEPTH 16u
#define IMM_UNDO_MAX 8u
#define IMM_EDIT_BUF_CAP 128u
#define IMM_ELLIPSIZE_CACHE_CAP 128u
#define IMM_HOVER_TOOLTIP_DELAY_MS 400u

typedef struct imm_hit_entry {
    wui_tk_id id;
    wui_tk_rect2f rect;
    wui_tk_clip_rect clip;
    wui_tk_xform xform;
    uint32_t clip_slot;
    uint32_t xform_slot;
    wui_tk_cursor cursor;
    uint8_t disabled;
    uint8_t is_overlay;
    uint8_t reserved[2];
} imm_hit_entry;

typedef struct imm_slice_cache_entry {
    char *name;
    size_t name_len;
    wui_tk_slice slice;
    imm_hit_entry *hits;
    uint32_t hit_count;
    uint32_t hit_cap;
    wui_tk_audit_entry *audits;
    uint32_t audit_count;
    uint32_t audit_cap;
    uint64_t last_used_frame;
    uint32_t global_clip_base;
    uint32_t global_xform_base;
    uint32_t built_atlas_w;
    uint32_t built_atlas_h;
} imm_slice_cache_entry;

typedef struct imm_ordered_slice_meta {
    const wui_tk_slice *slice;
    wui_tk_slice *mutable_slice;
    imm_slice_cache_entry *cache_entry;
    wui_tk_str name;
    uint32_t global_clip_base;
    uint32_t global_xform_base;
    uint32_t built_atlas_w;
    uint32_t built_atlas_h;
} imm_ordered_slice_meta;

typedef struct imm_font_stack_entry {
    wui_tk_font_role role;
    float size;
} imm_font_stack_entry;

typedef struct imm_builder_frame {
    wui_tk_slice *slice;
    imm_slice_cache_entry *cache_entry;
    wui_tk_rect2f bounds;
    wui_tk_vec2f cursor;
    wui_tk_vec2f prev_item_start;
    float prev_item_max_x;
    float row_max_y;
    float prev_row_max_y;
    float indent_x;
    float next_item_width;
    wui_tk_vec2f padding;
    wui_tk_vec2f spacing;
    wui_tk_font_role font_role;
    float unscaled_font_size;
    float content_max_x;
    float content_max_y;
    wui_tk_rect2f last_item_rect;
    wui_tk_id last_item_id;
    uint8_t last_item_hovered;
    uint8_t last_item_disabled;
    uint8_t owns_slice;
    uint8_t is_overlay;
    /* Nesting depth of overlay slices: 0 for popups opened at the frame's top
     * level, one more for each popup opened inside another. EndFrame commits
     * deferred overlay slices ordered by this depth. */
    uint8_t overlay_depth;

    uint32_t id_base;
    uint32_t id_depth;
    uint32_t disabled_base;
    uint32_t disabled_depth;
    uint32_t disabled_count;
    uint32_t padding_base;
    uint32_t padding_depth;
    uint32_t spacing_base;
    uint32_t spacing_depth;
    uint32_t font_base;
    uint32_t font_depth;
    uint32_t entry_atlas_w;
    uint32_t entry_atlas_h;
} imm_builder_frame;

typedef struct imm_child_scope {
    wui_tk_id id;
    wui_tk_rect2f outer_rect;
    bool scrollable;
    bool padded;
} imm_child_scope;

/* One overlay slice EndSlice deferred from the scene commit. EndFrame commits
 * them after every base slice, ordered by nesting depth then EndSlice order,
 * so a popup paints above the workspace and a submenu above the popup. */
typedef struct imm_deferred_overlay {
    imm_slice_cache_entry *entry;
    uint32_t meta_index;
    uint8_t overlay_depth;
    uint64_t seq;
} imm_deferred_overlay;

typedef struct imm_popup_entry {
    wui_tk_id id;
    char name[128];
    wui_tk_vec2f anchor;
    wui_tk_vec2f fitted_size;
    wui_tk_rect2f last_bounds;
    wui_tk_id keyboard_selected_id;
    bool has_fitted;
    bool drawn_this_frame;
    uint8_t opened_this_frame;
} imm_popup_entry;

typedef struct imm_tab_scope {
    wui_tk_id bar_id;
    wui_tk_vec2f origin;
    float next_tab_x;
    float bar_height;
    float content_start_y;
    float content_max_end_y;
    uint32_t tab_index;
} imm_tab_scope;

typedef struct imm_card_scope {
    size_t bg_instance_idx;
    size_t bg_op_idx;
    wui_tk_color fill;
    float rounding_px;
    float padding_px;
    float start_x;
    float start_y;
    float width;
} imm_card_scope;

typedef struct imm_text_field_state {
    wui_tk_id id;
    size_t cursor_byte;
    size_t sel_anchor_byte;
    float scroll_x;
    float scroll_y;
    uint32_t last_blink_ms;
    char *undo_bufs[IMM_UNDO_MAX];
    size_t undo_lens[IMM_UNDO_MAX];
    uint32_t undo_count;
    uint8_t initialized;
    uint8_t reserved[3];
} imm_text_field_state;

typedef struct imm_scrub_state {
    wui_tk_id id;
    double drag_accum;
    char edit_buf[IMM_EDIT_BUF_CAP];
    size_t edit_len;
    uint8_t editing_text;
    uint8_t focus_edit;
    uint8_t dragged_during_press;
    uint8_t reserved[5];
} imm_scrub_state;

typedef struct imm_scroll_entry {
    wui_tk_id id;
    wui_tk_spring_state scroll_y;
    wui_tk_spring_state scroll_x;
    float content_height;
    float content_width;
} imm_scroll_entry;

typedef struct imm_bool_entry {
    wui_tk_id id;
    uint8_t value;
    uint8_t reserved[7];
} imm_bool_entry;

typedef struct imm_id_entry {
    wui_tk_id key;
    wui_tk_id value;
} imm_id_entry;

typedef struct imm_splitter_drag_entry {
    wui_tk_id id;
    float click_offset;
    uint8_t ignore_drag;
    uint8_t reserved[7];
} imm_splitter_drag_entry;

typedef struct imm_waveform_cache_entry {
    const void *key;
    uint32_t offset;
    uint32_t count;
} imm_waveform_cache_entry;

typedef struct imm_defer_entry {
    wui_tk_imm_defer_fn fn;
    void *userdata;
} imm_defer_entry;

typedef struct imm_ellipsize_slot {
    uint64_t hash;
    wui_tk_font_role role;
    float font_px;
    int64_t width_half_px;
    bool fits;
    char *input;
    size_t input_len;
    char *output;
    size_t output_len;
    uint64_t last_used;
} imm_ellipsize_slot;

struct wui_tk_imm_impl {
    wui_tk_palette palette;
    wui_tk_metrics metrics;
    wui_tk_imm_clipboard_hooks clipboard;

    wui_tk_vec2f display_size;
    float device_pixel_ratio;
    uint32_t viewport_id;
    wui_tk_motion_preset motion_preset;
    uint8_t script_force_motion_off;
    uint8_t in_frame;
    uint8_t wheel_consumed_this_frame;
    uint8_t any_spring_active;

    wui_tk_frame_arenas frame_arenas;
    wui_tk_arena *arena;
    uint64_t frame_index;
    float dt_seconds;
    uint32_t prev_now_ms;

    wui_tk_scene *scene;
    wui_tk_rect2f viewport;
    wui_tk_imm_input input;
    wui_tk_anim_table anims;

    /* Slices used during current frame. */
    wui_tk_slice owned_frame_slice;
    wui_tk_slice combo_slice;
    wui_tk_slice tooltip_slice;
    wui_tk_slice drag_preview_slice;

    uint32_t frame_atlas_w;
    uint32_t frame_atlas_h;
    uint32_t scene_atlas_w;
    uint32_t scene_atlas_h;
    uint32_t combo_atlas_w;
    uint32_t combo_atlas_h;

    imm_builder_frame *builders;
    uint32_t builder_depth;
    uint32_t builder_cap;

    wui_tk_id *id_stack;
    uint32_t id_stack_count;
    uint32_t id_stack_cap;

    uint8_t *disabled_stack;
    uint32_t disabled_stack_count;
    uint32_t disabled_stack_cap;

    wui_tk_vec2f *padding_stack;
    uint32_t padding_stack_count;
    uint32_t padding_stack_cap;

    wui_tk_vec2f *spacing_stack;
    uint32_t spacing_stack_count;
    uint32_t spacing_stack_cap;

    imm_font_stack_entry *font_stack;
    uint32_t font_stack_count;
    uint32_t font_stack_cap;

    /* Separately allocated entries, never evicted, so entry and slice pointers
     * stay valid until wui_tk_imm_destroy() even when the table grows. */
    imm_slice_cache_entry **slice_cache;
    uint32_t slice_cache_count;
    uint32_t slice_cache_cap;

    const wui_tk_slice **ordered_slices;
    imm_ordered_slice_meta *ordered_meta;
    uint32_t ordered_slice_count;
    uint32_t ordered_slice_cap;
    uint32_t ordered_meta_cap;

    /* Overlay slices EndSlice deferred from the scene commit; see
     * imm_deferred_overlay. */
    imm_deferred_overlay *deferred_overlays;
    uint32_t deferred_overlay_count;
    uint32_t deferred_overlay_cap;
    uint64_t overlay_seq;

    imm_child_scope *child_stack;
    uint32_t child_depth;
    uint32_t child_stack_cap;

    imm_tab_scope *tab_stack;
    uint32_t tab_depth;
    uint32_t tab_stack_cap;

    imm_card_scope *card_stack;
    uint32_t card_depth;
    uint32_t card_stack_cap;

    /* Per-frame anonymous hit & audit arrays (points into frame arena when not using cache_entry). */
    imm_hit_entry *hits;
    uint32_t hit_count;
    uint32_t hit_cap;

    wui_tk_audit_entry *audits;
    size_t audit_count;
    size_t audit_cap;

    /* Retained snapshot of previous frame hits for ResolveHitTest in BeginFrame(). */
    imm_hit_entry *prev_hits;
    uint32_t prev_hit_count;
    uint32_t prev_hit_cap;

    /* Combo & Popup stack. */
    wui_tk_id open_combo_id;
    wui_tk_vec2f open_combo_anchor;
    float open_combo_width;
    uint8_t combo_recording;
    uint8_t combo_opened_this_frame;

    imm_popup_entry *popups;
    uint32_t popup_count;
    uint32_t popup_cap;
    uint32_t popup_build_stack[IMM_MAX_POPUP_DEPTH];
    uint32_t popup_build_depth;
    uint8_t had_popup_at_frame_start;

    /* Drag-and-drop. */
    wui_tk_drag_drop_payload drag_drop;
    char *drag_type_buf;
    size_t drag_type_cap;
    uint8_t *drag_data_buf;
    size_t drag_data_cap;
    char *drag_label_buf;
    size_t drag_label_cap;

    /* Tooltip (400 ms hover delay). */
    wui_tk_str tooltip_text;
    wui_tk_vec2f tooltip_pos;
    uint32_t hover_start_ms;
    uint8_t hover_delay_pending;

    /* Line alignment state & last two-value rect. */
    const wui_tk_slice *aligned_slice;
    float aligned_line_y;
    float aligned_frame_h;
    wui_tk_rect2f last_two_value_rect;

    /* Deferred actions executed after EndFrame(). */
    imm_defer_entry *deferred;
    uint32_t deferred_count;
    uint32_t deferred_cap;

    /* Cross-frame interaction state. */
    wui_tk_id hovered_id;
    wui_tk_id prev_hovered_id;
    wui_tk_id active_id;
    wui_tk_id prev_active_id;
    wui_tk_vec2f prev_mouse_pos;
    wui_tk_id focused_field_id;
    wui_tk_id prev_focused_field_id;
    wui_tk_id frame_start_focused_field_id;
    wui_tk_id frame_start_active_id;
    uint8_t active_edited;
    uint8_t prev_active_edited;
    uint8_t focused_field_edited;
    uint8_t prev_focused_field_edited;
    uint8_t focus_next_item;
    wui_tk_cursor requested_cursor;

    /* Waveform peak buffer. */
    uint16_t *waveform_peaks;
    uint32_t waveform_peak_count;
    uint32_t waveform_peak_cap;
    imm_waveform_cache_entry *waveform_cache;
    uint32_t waveform_cache_count;
    uint32_t waveform_cache_cap;

    /* Persistent widget state tables freed in destroy(). */
    imm_text_field_state *text_fields;
    uint32_t text_field_count;
    uint32_t text_field_cap;

    imm_scrub_state *scrubs;
    uint32_t scrub_count;
    uint32_t scrub_cap;

    imm_scroll_entry *scrolls;
    uint32_t scroll_count;
    uint32_t scroll_cap;

    imm_bool_entry *bools;
    uint32_t bool_count;
    uint32_t bool_cap;

    imm_id_entry *tabs;
    uint32_t tab_count;
    uint32_t tab_cap;

    imm_splitter_drag_entry *splitters;
    uint32_t splitter_count;
    uint32_t splitter_cap;

    char *internal_clip;
    size_t internal_clip_len;
    size_t internal_clip_cap;

    imm_ellipsize_slot *ellipsize_cache;
    uint64_t ellipsize_clock;
};

/* Shared internal helpers across imm_*.c translation units. */
static inline wui_tk_id imm_i_hash_str(wui_tk_id seed, wui_tk_str s) {
    return wui_tk_fnv1a64_bytes((const uint8_t *)s.data, s.len, seed);
}

static inline wui_tk_id imm_i_hash_u64(wui_tk_id seed, uint64_t val) {
    return wui_tk_fnv1a64_bytes((const uint8_t *)&val, sizeof(val), seed);
}

wui_tk_status wui_tk_imm_i_ensure_init(wui_tk_imm_ctx *ctx);
imm_builder_frame *wui_tk_imm_i_active_builder(const wui_tk_imm_ctx *ctx);
float wui_tk_imm_i_px(const struct wui_tk_imm_impl *im, float logical_px);
float wui_tk_imm_i_roundf(float v);
wui_tk_id wui_tk_imm_i_resolve_id_b(
    const struct wui_tk_imm_impl *im,
    const imm_builder_frame *bf,
    wui_tk_str raw);
void wui_tk_imm_i_rewind_builder_stacks(
    struct wui_tk_imm_impl *im,
    const imm_builder_frame *bf);
void wui_tk_imm_i_current_atlas_dims(uint32_t *out_w, uint32_t *out_h);
void wui_tk_imm_i_rescale_outer_builders(
    struct wui_tk_imm_impl *im,
    const wui_tk_slice *closed_slice,
    uint32_t entry_w,
    uint32_t entry_h);
bool wui_tk_imm_i_is_disabled(const imm_builder_frame *bf);
float wui_tk_imm_i_consume_next_width(imm_builder_frame *bf, float default_w);
void wui_tk_imm_i_submit_item_raw(
    struct wui_tk_imm_impl *im,
    imm_builder_frame *bf,
    wui_tk_rect2f rect,
    wui_tk_id id,
    wui_tk_cursor cursor,
    bool advance_cursor);
bool wui_tk_imm_i_item_hovered(const struct wui_tk_imm_impl *im, const imm_builder_frame *bf, wui_tk_id id, bool allow_disabled);
bool wui_tk_imm_i_item_active(const struct wui_tk_imm_impl *im, const imm_builder_frame *bf, wui_tk_id id);
bool wui_tk_imm_i_item_clicked(const struct wui_tk_imm_impl *im, const imm_builder_frame *bf, wui_tk_id id, wui_tk_mouse_button btn);
void wui_tk_imm_i_record_audit(
    struct wui_tk_imm_impl *im,
    imm_builder_frame *bf,
    wui_tk_id id,
    uint32_t kind,
    uint32_t op_first,
    uint32_t op_end,
    wui_tk_rect2f rect,
    wui_tk_str label,
    bool auto_w,
    bool auto_h,
    bool primary,
    float standard_h);
imm_scroll_entry *wui_tk_imm_i_get_scroll_state(struct wui_tk_imm_impl *im, wui_tk_id id);
imm_text_field_state *wui_tk_imm_i_get_text_state(struct wui_tk_imm_impl *im, wui_tk_id id);
bool wui_tk_imm_i_arena_grow(
    wui_tk_arena *arena,
    void **arr_ptr,
    size_t *cap_ptr,
    size_t need,
    size_t elem_size);
wui_tk_str wui_tk_imm_i_clipboard_get(struct wui_tk_imm_impl *im);
void wui_tk_imm_i_clipboard_set(struct wui_tk_imm_impl *im, wui_tk_str utf8);
void wui_tk_imm_i_draw_aligned_text(
    struct wui_tk_imm_impl *im,
    imm_builder_frame *bf,
    wui_tk_rect2f frame,
    wui_tk_str text,
    wui_tk_color color,
    bool center_x);

#endif /* WUI_TK_IMM_INTERNAL_H */
