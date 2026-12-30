/* Incremental cell-grid damage planner, surface state, and grid view types. */

#ifndef WUI_TK_GRID_H
#define WUI_TK_GRID_H

#include "wui_tk/cell_font.h"
#include "wui_tk/damage.h"
#include "wui_tk/geom.h"
#include "wui_tk/scene.h"
#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque per-surface retained grid history state owned by the renderer. */
typedef struct wui_tk_framebuffer_history {
    void *data;
    void (*destroy)(void *);
} wui_tk_framebuffer_history;

/* Target framebuffer passed to wui_tk_renderer_draw_grid() for CPU or GPU presentation. */
typedef struct wui_tk_framebuffer {
    uint32_t *pixels;
    wui_tk_framebuffer_history *history;
    void *drawable;
    void *(*acquire)(void *ud);
    void *acquire_ud;
    uint32_t *(*acquire_pixels)(void *ud, wui_tk_vec2i size);
    void *acquire_pixels_ud;
    wui_tk_vec2i size;
    /* True when pixels does not contain the previous frame. The value can change at each
     * frame, so a caller with its own canvas must update that canvas in both cases. */
    bool fresh;
    bool transaction;
    /* Allows Metal to wait for an in-flight frame slot before calling acquire.
     * Paced targets can drop a busy frame without taking a drawable. */
    bool unpaced;
    uint8_t reserved[1];
    /* Restores the previous CPU frame before drawing, except for pixels the
     * renderer will overwrite completely. Receives acquire_pixels_ud and a
     * borrowed list of those regions, or NULL to restore the whole frame. */
    void (*restore_pixels)(void *ud, const wui_tk_damage *overwrite);
} wui_tk_framebuffer;

/* Releases the opaque per-surface renderer history state (row history and GPU
 * swapchain or target state) owned by h and resets *h to zero. Accepts NULL or a
 * zero-initialized wui_tk_framebuffer_history as a no-op. Wait for submitted GPU
 * work targeting h to complete before releasing GPU-backed history. */
WUI_TK_EXPORT void wui_tk_framebuffer_history_release(wui_tk_framebuffer_history *h);

#ifdef WUI_TK_ENABLE_CELL_GRID

struct wui_tk_renderer;

/* Maximum capacity of UI damage rectangles per planned frame. */
#define WUI_TK_GRID_MAX_UI_RECTS WUI_TK_DAMAGE_MAX_RECTS

/* Maximum overlay repaint windows needed per frame for rows grid rows. */
#define WUI_TK_GRID_PLAN_WINDOWS_MAX(rows) (((rows) + 1) * WUI_TK_GRID_MAX_UI_RECTS)

/* Cell attribute bit flags packed into wui_tk_grid_cell.flags. */
typedef enum wui_tk_grid_cell_flag {
    WUI_TK_CELL_BLANK = 1 << 0,
    WUI_TK_CELL_FAINT = 1 << 1,
    WUI_TK_CELL_UNDERLINE_SHIFT = 2,
    WUI_TK_CELL_UNDERLINE_MASK = 7 << 2,
    WUI_TK_CELL_STRIKE = 1 << 5,
    WUI_TK_CELL_OVERLINE = 1 << 6,
    WUI_TK_CELL_LINK = 1 << 7,
    WUI_TK_CELL_CURSOR_BAR = 1 << 8,
    WUI_TK_CELL_CURSOR_UNDERLINE = 1 << 9,
    WUI_TK_CELL_WIDE = 1 << 10,
    WUI_TK_CELL_WIDE_TAIL = 1 << 11,
    WUI_TK_CELL_UL_COLOR = 1 << 12,
    /* Starts a new shaping segment before the marked cell. The adapter sets it
     * when the source foreground or background changes between adjacent columns,
     * before applying selection, reverse video, or cursor colors. */
    WUI_TK_CELL_SHAPE_BREAK = 1 << 13
} wui_tk_grid_cell_flag;

#define WUI_TK_CELL_DECOR_MASK \
    (WUI_TK_CELL_UNDERLINE_MASK | WUI_TK_CELL_STRIKE | WUI_TK_CELL_OVERLINE)
#define WUI_TK_CELL_CURSOR_MASK \
    (WUI_TK_CELL_CURSOR_BAR | WUI_TK_CELL_CURSOR_UNDERLINE)
#define WUI_TK_CELL_PIXEL_MASK \
    (WUI_TK_CELL_FAINT | WUI_TK_CELL_DECOR_MASK | WUI_TK_CELL_CURSOR_MASK)

/* Cell underline decoration styles encoded in bits 2..4 of wui_tk_grid_cell.flags. */
typedef enum wui_tk_grid_underline {
    WUI_TK_UNDERLINE_NONE = 0,
    WUI_TK_UNDERLINE_SINGLE = 1,
    WUI_TK_UNDERLINE_DOUBLE = 2,
    WUI_TK_UNDERLINE_CURLY = 3,
    WUI_TK_UNDERLINE_DOTTED = 4,
    WUI_TK_UNDERLINE_DASHED = 5
} wui_tk_grid_underline;

/* Extracts the underline decoration kind from wui_tk_grid_cell.flags. */
static inline wui_tk_grid_underline wui_tk_grid_cell_underline(uint16_t flags) {
    return (wui_tk_grid_underline)((flags & WUI_TK_CELL_UNDERLINE_MASK) >>
                                   WUI_TK_CELL_UNDERLINE_SHIFT);
}

/* Row scaling modes for terminal double-width and double-height lines. */
typedef enum wui_tk_grid_line_size {
    WUI_TK_LINE_SINGLE = 0,
    WUI_TK_LINE_DOUBLE_WIDTH = 1,
    WUI_TK_LINE_DOUBLE_TOP = 2,
    WUI_TK_LINE_DOUBLE_BOTTOM = 3
} wui_tk_grid_line_size;

/* Per-row action selected by wui_tk_grid_plan_frame(). */
typedef enum wui_tk_plan_row_op {
    WUI_TK_PLAN_KEEP = 0,
    WUI_TK_PLAN_MOVE = 1,
    WUI_TK_PLAN_PAINT = 2
} wui_tk_plan_row_op;

/* 20-byte resolved grid cell descriptor. Zero-initialized {0} is a plain default cell. */
typedef struct wui_tk_grid_cell {
    uint32_t fg;
    uint32_t bg;
    uint32_t text;
    uint32_t ul;
    uint16_t style;
    uint16_t flags;
} wui_tk_grid_cell;

WUI_TK_STATIC_ASSERT(sizeof(wui_tk_grid_cell) == 20, "wui_tk_grid_cell must occupy 20 bytes");

/* Half-open horizontal span [x0, x1) in grid-local pixels. Empty when x1 <= x0. */
typedef struct wui_tk_plan_span {
    int32_t x0;
    int32_t x1;
} wui_tk_plan_span;

/* Returns true when span has zero or negative width. */
static inline bool wui_tk_plan_span_is_empty(wui_tk_plan_span s) {
    return s.x1 <= s.x0;
}

/* Planned row disposition and source row index when op == WUI_TK_PLAN_MOVE. */
typedef struct wui_tk_plan_row {
    int32_t src;
    uint8_t op;
    uint8_t reserved[3];
} wui_tk_plan_row;

/* Contiguous vertical block move from [src, src + count) to [dst, dst + count). */
typedef struct wui_tk_plan_move {
    int32_t dst;
    int32_t src;
    int32_t count;
} wui_tk_plan_move;

/* Horizontal overlay repaint window on row (rows == bottom margin) over x. */
typedef struct wui_tk_plan_window {
    int32_t row;
    wui_tk_plan_span x;
} wui_tk_plan_window;

/* Input state passed to wui_tk_grid_plan_frame(). */
typedef struct wui_tk_plan_input {
    wui_tk_vec2i canvas;
    wui_tk_rect2i grid;
    const uint64_t *old_keys;
    const uint64_t *new_keys;
    const wui_tk_plan_span *old_ui;
    const wui_tk_damage *ui_damage;
    int32_t rows;
    int32_t ch;
    bool invalid;
    uint8_t reserved[3];
} wui_tk_plan_input;

/* Caller-allocated output buffers and computed frame plan from wui_tk_grid_plan_frame(). */
typedef struct wui_tk_plan_output {
    wui_tk_plan_row *rows;
    wui_tk_plan_move *moves;
    wui_tk_plan_window *windows;
    int32_t n_moves;
    int32_t n_windows;
    wui_tk_damage ui;
    wui_tk_damage damage;
    int32_t shift;
    bool all;
    uint8_t reserved[3];
} wui_tk_plan_output;

/* Surface geometry and palette key determining whether persistent pixels remain valid.
 * Zero-initialized {0} compares equal to another zeroed key. */
typedef struct wui_tk_grid_surface_key {
    wui_tk_vec2i canvas;
    wui_tk_rect2i grid;
    wui_tk_vec2i cells;
    wui_tk_vec2i cell;
    uint64_t font_version;
    uint64_t palette_gen;
    uint32_t default_fg;
    uint32_t default_bg;
    uint32_t cursor_color;
    uint32_t selection_fg;
    uint32_t selection_bg;
    uint32_t base;
    bool reverse_video;
    bool blink_on;
    uint8_t reserved[2];
} wui_tk_grid_surface_key;

/* Persistent per-surface row key, UI ink span, and spill reach cache.
 * Zero-initialized {0} is valid with valid == false. */
typedef struct wui_tk_grid_surface {
    wui_tk_grid_surface_key key;
    uint64_t *keys;
    wui_tk_plan_span *ui;
    uint16_t *reach;
    void *gpu;
    uint64_t ui_font_version;
    int32_t rows;
    int32_t cap;
    bool valid;
    uint8_t reserved[3];
} wui_tk_grid_surface;

/* Row access callbacks for a borrowed, immutable grid snapshot.
 *
 * For read_row, row ranges from zero through cells.y - 1, and [c0, c1) lies
 * within the logical row: a single-width row has cells.x columns, and a
 * double-width or double-height row has max(1, cells.x / 2) columns when the
 * grid has at least one column. */
typedef struct wui_tk_grid_ops {
    /* Fills every entry of out_cells with the resolved cells in columns [c0, c1),
     * so out_cells[i] holds the cell of column c0 + i. Required. Pass fonts to
     * wui_tk_grid_intern_grapheme() when interning multi-codepoint clusters so handles
     * match the session rendering the row. Independent calls can run concurrently,
     * including for the same row. Keep source immutable and valid until the render call
     * returns. Borrow out_cells for the duration of the callback. A wide glyph cell
     * carries WUI_TK_CELL_WIDE and the following WUI_TK_CELL_WIDE_TAIL cell carries the
     * head's text and style and its own resolved colors. A cell hidden by conceal or
     * blink policy carries WUI_TK_CELL_BLANK and can keep its underlying code point and
     * style so shaping preserves its context. */
    void (*read_row)(const void *source, wui_tk_font_session *fonts,
                     int32_t row, int32_t c0, int32_t c1,
                     wui_tk_grid_cell *out_cells);
    /* Returns the row scaling mode. NULL selects WUI_TK_LINE_SINGLE.
     * The renderer can query multiple rows concurrently with each other and with read_row. */
    wui_tk_grid_line_size (*line_size)(const void *source, int32_t row);
    /* Returns a key for the row's contents, line size, and row-local paint state.
     * Required. Return 0 when the renderer must repaint the row. */
    uint64_t (*row_key)(const void *source, int32_t row);
} wui_tk_grid_ops;

/* Borrowed cell grid view descriptor for one rendered frame. */
typedef struct wui_tk_grid_view {
    const wui_tk_grid_ops *ops;
    const void *source;
    /* Font descriptor for cell text. Zero-initialized {0} selects the configured
     * default family, size, and scale. */
    wui_tk_grid_font font;
    wui_tk_rect2i rect;
    wui_tk_vec2i cells;
    uint64_t palette_gen;
    uint32_t default_fg;
    uint32_t default_bg;
    uint32_t cursor_color;
    uint32_t selection_fg;
    uint32_t selection_bg;
    bool reverse_video;
    bool blink_on;
    uint8_t reserved[2];
} wui_tk_grid_view;

/* Cursor shapes rendered on grid cells or cursor bands. */
typedef enum wui_tk_grid_cursor_style {
    WUI_TK_GRID_CURSOR_NONE = 0,
    WUI_TK_GRID_CURSOR_BLOCK = 1,
    WUI_TK_GRID_CURSOR_BAR = 2,
    WUI_TK_GRID_CURSOR_UNDERLINE = 3
} wui_tk_grid_cursor_style;

/* Resolved grid cursor placement and visibility descriptor. */
typedef struct wui_tk_grid_cursor {
    int32_t row;
    int32_t col;
    int32_t span_cols;
    uint8_t style;
    bool visible;
    uint8_t reserved[2];
} wui_tk_grid_cursor;

/* Frame composition payload passed to wui_tk_renderer_draw_grid(). */
typedef struct wui_tk_grid_frame {
    const wui_tk_grid_view *grid;
    const wui_tk_scene *graphics;
    const wui_tk_scene *behind_text;
    const wui_tk_scene *behind_cells;
    const wui_tk_scene *ui;
    /* Font descriptor for UI scene text. Zero-initialized {0} selects the
     * configured default family, size, and scale. */
    wui_tk_grid_font ui_font;
    /* Pixels of ui that differ from the frame passed before, as wui_tk_damage_track() reports
     * them, or NULL when they are unknown. CPU and Vulkan rendering can combine UI damage
     * with changes to embedded grid rows. Vulkan includes the bounds of mutable GPU images
     * and redraws the full frame for a primary grid. Set repaint after a missed presentation. */
    const wui_tk_damage *ui_damage;
    uint32_t base;
    bool repaint;
    bool cpu_only;
    uint8_t reserved[2];
    /* Optional embedded grid views referenced by WUI_TK_OP_GRID_SLOT ops in ui.
     * Borrowed for the duration of the draw call. Ignored when grid_slot_count is 0. */
    const wui_tk_grid_view *grid_slots;
    uint32_t grid_slot_count;
    uint32_t reserved2;
} wui_tk_grid_frame;

/* Incremental damage and GPU presentation outcome of wui_tk_renderer_draw_grid(). */
typedef struct wui_tk_grid_result {
    wui_tk_damage damage;
    bool presented;
    uint8_t reserved[3];
} wui_tk_grid_result;

/* Computes row operations, vertical block moves, overlay windows, and output damage
 * from in into caller-provided arrays in out. */
WUI_TK_EXPORT void wui_tk_grid_plan_frame(
    const wui_tk_plan_input *in, wui_tk_plan_output *out);

/* Computes the horizontal ink span [x0, x1) over each grid row and bottom margin
 * from scene ops; out must hold rows + 1 elements. */
WUI_TK_EXPORT void wui_tk_grid_plan_ui_ink(
    const wui_tk_scene *scene, wui_tk_rect2i grid, int32_t ch, int32_t rows,
    wui_tk_plan_span *out);

/* Returns true when surface keys a and b are non-NULL and match field-by-field. */
WUI_TK_EXPORT bool wui_tk_grid_surface_key_eq(
    const wui_tk_grid_surface_key *a, const wui_tk_grid_surface_key *b);

/* Initializes s to an empty invalid surface state. */
WUI_TK_EXPORT void wui_tk_grid_surface_init(wui_tk_grid_surface *s);

/* Releases heap arrays owned by s and resets *s to zero. */
WUI_TK_EXPORT void wui_tk_grid_surface_release(wui_tk_grid_surface *s);

/* Ensures s has capacity for rows rows (plus bottom margin) without losing existing state. */
WUI_TK_EXPORT bool wui_tk_grid_surface_reserve(wui_tk_grid_surface *s, int32_t rows);

/* Marks s invalid while keeping allocated backing arrays for reuse. */
WUI_TK_EXPORT void wui_tk_grid_surface_invalidate(wui_tk_grid_surface *s);

/* Updates s with key, rows row keys, UI ink spans, and spill reaches, marking s valid. */
WUI_TK_EXPORT void wui_tk_grid_surface_commit(
    wui_tk_grid_surface *s, const wui_tk_grid_surface_key *key,
    int32_t rows, const uint64_t *keys, const wui_tk_plan_span *ui,
    const uint16_t *reach);

/* Returns thread-local scratch buffer of at least words uint32_t elements, or NULL on failure. */
WUI_TK_EXPORT uint32_t *wui_tk_grid_thread_scratch(int32_t words);

/* Ensures thread-local scratch buffer can hold words uint32_t elements. */
WUI_TK_EXPORT bool wui_tk_grid_thread_scratch_reserve(int32_t words);

/* Frees the thread-local scratch buffer owned by the calling thread. */
WUI_TK_EXPORT void wui_tk_grid_thread_scratch_release(void);

/* Renders a cell grid and pixel-space UI scenes incrementally into fb, or directly via GPU. */
WUI_TK_EXPORT wui_tk_grid_result wui_tk_renderer_draw_grid(
    struct wui_tk_renderer *r, wui_tk_framebuffer *fb, const wui_tk_grid_frame *frame);

/* Paints one or two columns starting at span_begin on a single-size row into out (0xAARRGGBB). */
WUI_TK_EXPORT bool wui_tk_renderer_cursor_band(
    struct wui_tk_renderer *r, const wui_tk_grid_view *grid, int32_t row,
    int32_t span_begin, int32_t span_cols,
    uint32_t *out, size_t max_px, int32_t *out_w, int32_t *out_h);

#endif /* WUI_TK_ENABLE_CELL_GRID */

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_GRID_H */
