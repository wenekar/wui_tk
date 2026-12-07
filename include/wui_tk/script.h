/* Input replay script parser and deterministic runner for retained UI surfaces. */

#ifndef WUI_TK_SCRIPT_H
#define WUI_TK_SCRIPT_H

#include "wui_tk/arena.h"
#include "wui_tk/geom.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"
#include "wui_tk/view.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Command discriminant identifying the action of a parsed replay command. */
typedef enum wui_tk_script_cmd_kind {
    WUI_TK_SCRIPT_WAIT = 0,
    WUI_TK_SCRIPT_WAIT_IDLE = 1,
    WUI_TK_SCRIPT_CLICK = 2,
    WUI_TK_SCRIPT_DOUBLE_CLICK = 3,
    WUI_TK_SCRIPT_RIGHT_CLICK = 4,
    WUI_TK_SCRIPT_DRAG = 5,
    WUI_TK_SCRIPT_RELEASE = 6,
    WUI_TK_SCRIPT_WHEEL = 7,
    WUI_TK_SCRIPT_HOVER = 8,
    WUI_TK_SCRIPT_DROP = 9,
    WUI_TK_SCRIPT_KEY = 10,
    WUI_TK_SCRIPT_TYPE = 11,
    WUI_TK_SCRIPT_SCREENSHOT = 12,
    WUI_TK_SCRIPT_AUDIT_CENTERING = 13,
    WUI_TK_SCRIPT_QUIT = 14,
    WUI_TK_SCRIPT_CLICK_TARGET = 15,
    WUI_TK_SCRIPT_DOUBLE_CLICK_TARGET = 16,
    WUI_TK_SCRIPT_RIGHT_CLICK_TARGET = 17,
    WUI_TK_SCRIPT_DRAG_TARGET = 18,
    WUI_TK_SCRIPT_WHEEL_TARGET = 19,
    WUI_TK_SCRIPT_HOVER_TARGET = 20,
    WUI_TK_SCRIPT_WAIT_TARGET = 21,
    WUI_TK_SCRIPT_FILE_DIALOG = 22,
    WUI_TK_SCRIPT_MARK_LOG = 23,
    WUI_TK_SCRIPT_EXPECT_LOG = 24,
    WUI_TK_SCRIPT_EXPECT_NO_LOG = 25,
    WUI_TK_SCRIPT_FAILURE_SCREENSHOT = 26,
    WUI_TK_SCRIPT_TRIPLE_CLICK = 27,
    WUI_TK_SCRIPT_TRIPLE_CLICK_TARGET = 28,
    WUI_TK_SCRIPT_QUAD_CLICK = 29,
    WUI_TK_SCRIPT_QUAD_CLICK_TARGET = 30,
    /* "expect-tooltip REGEX [TIMEOUT]": waits until the surface shows a tooltip that matches
     * REGEX, failing after TIMEOUT seconds (30 by default). */
    WUI_TK_SCRIPT_EXPECT_TOOLTIP = 31
} wui_tk_script_cmd_kind;

/* Resolved UI target geometry and state returned for target-based script commands. */
typedef struct wui_tk_script_target {
    wui_tk_rect2f rect;
    const wui_tk_widget *widget;
    uint32_t viewport;
    uint8_t enabled;
    uint8_t reserved[3];
} wui_tk_script_target;

/* Number of pointer buttons tracked by a script runner (primary, middle, and secondary). */
#define WUI_TK_SCRIPT_MOUSE_BUTTON_COUNT 3u

/* Single parsed replay command whose string slices point into the owning wui_tk_script arena. */
typedef struct wui_tk_script_cmd {
    uint32_t kind;
    int32_t line;
    double seconds;
    float x;
    float y;
    float x2;
    float y2;
    float wheel_y;
    uint32_t mods;
    wui_tk_ui_key key;
    uint32_t codepoint;
    wui_tk_str text;
    wui_tk_str target;
    wui_tk_str target2;
    const wui_tk_str *paths;
    size_t path_count;
    uint8_t hold;
    uint8_t alt;
    uint8_t reserved[6];
} wui_tk_script_cmd;

/* Parsed sequence of replay commands backed by an arena.
 * A zero-initialized {0} struct represents an empty script. */
typedef struct wui_tk_script {
    wui_tk_script_cmd *commands;
    size_t count;
    wui_tk_arena arena;
} wui_tk_script;

/* Optional host callbacks invoked by wui_tk_script_runner_step().
 * With a zero-initialized {0} struct, the runner resolves targets against the surface and
 * dispatches events directly. */
typedef struct wui_tk_script_host {
    void *userdata;
    bool (*resolve_target)(void *userdata, wui_tk_str name, wui_tk_rect2f *out_rect);
    bool (*resolve_target_ex)(void *userdata, wui_tk_str name, wui_tk_script_target *out_target);
    void (*on_event)(void *userdata, const wui_tk_ui_event *event);
    void (*on_screenshot)(void *userdata, wui_tk_str path);
    bool (*is_capture_pending)(void *userdata);
    void (*on_audit_centering)(void *userdata, wui_tk_str optional_path);
    void (*on_drop_files)(void *userdata, const wui_tk_str *paths, size_t count);
    bool (*on_file_dialog)(void *userdata, const wui_tk_str *paths, size_t count);
    bool (*take_logs)(void *userdata, wui_tk_arena *arena, wui_tk_str **out_lines, size_t *out_count);
    void (*on_failure)(void *userdata, int32_t line, wui_tk_str reason);
    void (*on_quit)(void *userdata);
} wui_tk_script_host;

/* Execution status returned by wui_tk_script_runner_step(). */
typedef enum wui_tk_script_run_status {
    WUI_TK_SCRIPT_RUNNING = 0,
    WUI_TK_SCRIPT_DONE = 1,
    WUI_TK_SCRIPT_FAILED = 2
} wui_tk_script_run_status;

/* Stateful step-by-step executor for a parsed wui_tk_script.
 * A zero-initialized {0} struct starts at command 0 once bound to a script. */
typedef struct wui_tk_script_runner {
    const wui_tk_script *script;
    size_t next_index;
    int32_t phase;
    double phase_start_sec;
    double wait_start_sec;
    double idle_since_sec;
    uint64_t last_click_ms;
    wui_tk_vec2f mouse_pos;
    uint8_t mouse_down[WUI_TK_SCRIPT_MOUSE_BUTTON_COUNT];
    uint8_t alt_held;
    uint8_t initialized;
    uint8_t failed;
    uint8_t done;
    uint8_t failure_capture_pending;
    uint8_t is_aimed;
    uint8_t reserved_pad[3];
    uint32_t clicks;
    uint32_t drags;
    uint32_t drops;
    uint32_t wheels;
    uint32_t keys;
    uint32_t texts;
    wui_tk_str failure_reason;
    int32_t failure_line;
    uint32_t aimed_viewport;
    wui_tk_script_cmd aimed_cmd;
    wui_tk_str failure_screenshot;
    size_t log_mark;
    char **captured_logs;
    size_t captured_log_count;
    size_t captured_log_cap;
} wui_tk_script_runner;

/* Parses line-oriented replay script text into out_script.
 * Requires an uninitialized or previously destroyed out_script. Copies command strings and path
 * arrays into out_script->arena, leaving *out_script valid until wui_tk_script_destroy() is
 * called. When out_error is non-NULL and parsing fails validation, writes a line-numbered
 * diagnostic slice backed by out_script->arena; call wui_tk_script_destroy() even after failure.
 * Errors: WUI_TK_ERR_INVALID_ARG when out_script is NULL, WUI_TK_ERR_VALIDATION when a line
 * fails syntax, range, or regex validation, and WUI_TK_ERR_OUT_OF_MEMORY on allocation failure. */
WUI_TK_EXPORT wui_tk_status wui_tk_script_parse(
    wui_tk_str text,
    wui_tk_script *out_script,
    wui_tk_str *out_error);

/* Releases all arena storage owned by script and resets *script to zero.
 * Accepts NULL as a no-op. */
WUI_TK_EXPORT void wui_tk_script_destroy(wui_tk_script *script);

/* Initializes runner to execute script starting at command 0.
 * Borrows script for the lifetime of runner. Pass a zero-initialized or destroyed runner;
 * calling wui_tk_script_runner_init() on a runner that retains pushed logs requires calling
 * wui_tk_script_runner_destroy() first. Accepts NULL runner as a no-op. */
WUI_TK_EXPORT void wui_tk_script_runner_init(
    wui_tk_script_runner *runner,
    const wui_tk_script *script);

/* Releases log buffers owned by runner and resets *runner to zero.
 * Accepts NULL as a no-op. */
WUI_TK_EXPORT void wui_tk_script_runner_destroy(wui_tk_script_runner *runner);

/* Appends a copy of line to the runner log buffer for mark-log, expect-log, and expect-no-log
 * commands. Ignores empty slices (line.len == 0 or line.data == NULL) without reading line.data.
 * Logs stay owned by runner until wui_tk_script_runner_destroy() releases them.
 * Errors: WUI_TK_ERR_INVALID_ARG when runner is NULL, and WUI_TK_ERR_OUT_OF_MEMORY on
 * allocation failure (preserving existing logs). */
WUI_TK_EXPORT wui_tk_status wui_tk_script_runner_push_log(
    wui_tk_script_runner *runner,
    wui_tk_str line);

/* Advances runner at monotonic timestamp now_seconds, resolving targets and dispatching
 * wui_tk_ui_event values into surface.
 * When host is non-NULL, invokes host->resolve_target_ex or host->resolve_target before
 * resolving surface targets. Supported surface selectors are #style_id, .style_class,
 * @debug_key, /path, ~overlay/path, or a plain debug key, style ID, or accessible name; non-path
 * selectors search surface overlays top-down and then the surface root. Prepares surface layout
 * before reading widget bounds and rejects hidden, empty-bounds, or disabled targets. A pointer
 * command scrolls its surface target into view through every scrolling ancestor before aiming
 * at it; drag-target scrolls its destination into view after the press, and wait-target does
 * not scroll. The runner does not scroll host-resolved targets. Invokes optional
 * host->on_event for each synthesized event and drains optional host->take_logs into the runner
 * log buffer. Passing a NULL surface runs coordinate-only, host-driven, and log commands without
 * widget dispatch.
 * Returns WUI_TK_SCRIPT_RUNNING while commands or failure screenshots remain pending,
 * WUI_TK_SCRIPT_DONE once every command completes, or WUI_TK_SCRIPT_FAILED on invalid arguments,
 * timeout, or assertion failure. */
WUI_TK_EXPORT wui_tk_script_run_status wui_tk_script_runner_step(
    wui_tk_script_runner *runner,
    wui_tk_surface *surface,
    double now_seconds,
    bool is_idle,
    const wui_tk_script_host *host);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_SCRIPT_H */
