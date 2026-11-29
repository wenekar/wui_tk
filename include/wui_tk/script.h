/* Input replay script parser, deterministic runner, and named target registry. */

#ifndef WUI_TK_SCRIPT_H
#define WUI_TK_SCRIPT_H

#include "wui_tk/arena.h"
#include "wui_tk/geom.h"
#include "wui_tk/imm.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Command discriminant matching AutoEdit's 29 InputScript commands. */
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
    WUI_TK_SCRIPT_AUDIT_BUTTONS = 14,
    WUI_TK_SCRIPT_QUIT = 15,
    WUI_TK_SCRIPT_CLICK_TARGET = 16,
    WUI_TK_SCRIPT_DOUBLE_CLICK_TARGET = 17,
    WUI_TK_SCRIPT_RIGHT_CLICK_TARGET = 18,
    WUI_TK_SCRIPT_DRAG_TARGET = 19,
    WUI_TK_SCRIPT_WHEEL_TARGET = 20,
    WUI_TK_SCRIPT_HOVER_TARGET = 21,
    WUI_TK_SCRIPT_WAIT_TARGET = 22,
    WUI_TK_SCRIPT_FILE_DIALOG = 23,
    WUI_TK_SCRIPT_MARK_LOG = 24,
    WUI_TK_SCRIPT_EXPECT_LOG = 25,
    WUI_TK_SCRIPT_EXPECT_NO_LOG = 26,
    WUI_TK_SCRIPT_EXPECT_PLAYING = 27,
    WUI_TK_SCRIPT_FAILURE_SCREENSHOT = 28
} wui_tk_script_cmd_kind;

/* Resolved UI widget geometry recorded for target-based script actions. */
typedef struct wui_tk_script_target {
    wui_tk_rect2f rect;
    uint32_t viewport;
    wui_tk_id id;
    uint8_t enabled;
    uint8_t reserved[3];
} wui_tk_script_target;

/* One parsed input script command. Strings point into the owning wui_tk_script arena. */
typedef struct wui_tk_script_cmd {
    uint32_t kind;
    int32_t line;
    double seconds;
    double limit;
    float x;
    float y;
    float x2;
    float y2;
    float wheel_y;
    uint32_t mods;
    uint32_t keycode;
    wui_tk_str text;
    wui_tk_str target;
    wui_tk_str target2;
    const wui_tk_str *paths;
    size_t path_count;
    uint8_t hold;
    uint8_t alt;
    uint8_t reserved[6];
} wui_tk_script_cmd;

/* Parsed script sequence backed by an arena. Zero-initialized {0} is valid empty. */
typedef struct wui_tk_script {
    wui_tk_script_cmd *commands;
    size_t count;
    wui_tk_arena arena;
} wui_tk_script;

/* Host callbacks invoked by wui_tk_script_runner_step() for targets, logs, dialogs, and captures.
 * Zero-initialized {0} uses built-in script-target lookup and coordinate-only execution. */
typedef struct wui_tk_script_host {
    void *userdata;
    bool (*resolve_target)(void *userdata, wui_tk_str name, wui_tk_rect2f *out_rect);
    bool (*resolve_target_ex)(void *userdata, wui_tk_str name, wui_tk_script_target *out_target);
    void (*on_screenshot)(void *userdata, wui_tk_str path);
    bool (*is_capture_pending)(void *userdata);
    void (*on_audit_centering)(void *userdata, wui_tk_str optional_path);
    void (*on_audit_buttons)(void *userdata, wui_tk_str optional_path);
    void (*on_drop_files)(void *userdata, const wui_tk_str *paths, size_t count);
    bool (*on_file_dialog)(void *userdata, const wui_tk_str *paths, size_t count);
    bool (*take_logs)(void *userdata, wui_tk_arena *arena, wui_tk_str **out_lines, size_t *out_count);
    bool (*query_playback)(void *userdata, bool *out_playing, uint64_t *out_serial, uint64_t *out_frame_pos);
    void (*on_failure)(void *userdata, int32_t line, wui_tk_str reason);
    void (*on_quit)(void *userdata);
} wui_tk_script_host;

/* Result status returned by wui_tk_script_runner_step(). */
typedef enum wui_tk_script_run_status {
    WUI_TK_SCRIPT_RUNNING = 0,
    WUI_TK_SCRIPT_DONE = 1,
    WUI_TK_SCRIPT_FAILED = 2
} wui_tk_script_run_status;

/* Stateful step-by-step executor for a parsed wui_tk_script.
 * Zero-initialized {0} starts at command index 0. */
typedef struct wui_tk_script_runner {
    const wui_tk_script *script;
    size_t next_index;
    int32_t phase;
    double phase_start_sec;
    double wait_start_sec;
    double idle_since_sec;
    wui_tk_vec2f mouse_pos;
    uint8_t mouse_down[WUI_TK_MOUSE_COUNT];
    uint8_t alt_held;
    uint8_t initialized;
    uint8_t failed;
    uint8_t done;
    uint8_t failure_capture_pending;
    uint8_t is_aimed;
    uint8_t reserved_pad[2];
    uint32_t clicks;
    uint32_t drags;
    uint32_t drops;
    uint32_t wheels;
    uint32_t keys;
    uint32_t texts;
    wui_tk_str failure_reason;
    int32_t failure_line;
    int32_t hover_frames;
    int32_t hover_steps;
    uint32_t aimed_viewport;
    wui_tk_script_cmd aimed_cmd;
    wui_tk_str failure_screenshot;
    uint64_t playing_serial;
    double playing_change_sec;
    uint64_t playing_frames;
    size_t log_mark;
    char **captured_logs;
    size_t captured_log_count;
    size_t captured_log_cap;
    wui_tk_imm_key_event pending_key;
    char pending_text_buf[64];
    size_t pending_text_len;
} wui_tk_script_runner;

/* Enables or disables recording of named automation targets during widget submission. */
WUI_TK_EXPORT void wui_tk_script_targets_enable(bool enabled);

/* Returns true when automation script target recording is enabled. */
WUI_TK_EXPORT bool wui_tk_script_targets_is_enabled(void);

/* Marks the most recently submitted item in ctx under name when targets are enabled. */
WUI_TK_EXPORT void wui_tk_script_targets_mark(wui_tk_imm_ctx *ctx, wui_tk_str name);

/* Marks the most recently submitted item under "<name>.<index>". */
WUI_TK_EXPORT void wui_tk_script_targets_mark_index(wui_tk_imm_ctx *ctx, wui_tk_str name, size_t index);

/* Marks the most recently submitted item under "<name>.<suffix>". */
WUI_TK_EXPORT void wui_tk_script_targets_mark_suffix(
    wui_tk_imm_ctx *ctx,
    wui_tk_str name,
    wui_tk_str suffix);

/* Marks explicit local_rect relative to the active slice of ctx under name. */
WUI_TK_EXPORT void wui_tk_script_targets_mark_rect(
    wui_tk_imm_ctx *ctx,
    wui_tk_str name,
    wui_tk_rect2f local_rect,
    bool enabled,
    wui_tk_id id);

/* Requests scrolling attention toward target name on subsequent frames (empty clears). */
WUI_TK_EXPORT void wui_tk_script_targets_request(wui_tk_str name);

/* Begins an explicit frame generation boundary for named script targets. */
WUI_TK_EXPORT void wui_tk_script_targets_begin_frame(void);

/* Ends an explicit frame generation boundary for named script targets. */
WUI_TK_EXPORT void wui_tk_script_targets_end_frame(void);

/* Looks up a target recorded in the current frame generation (optionally constrained to ctx). */
WUI_TK_EXPORT bool wui_tk_script_targets_find(
    const wui_tk_imm_ctx *ctx,
    wui_tk_str name,
    wui_tk_script_target *out_target);

/* Collects sorted target names recorded in the current frame generation into arena. */
WUI_TK_EXPORT wui_tk_status wui_tk_script_targets_list(
    const wui_tk_imm_ctx *ctx,
    wui_tk_arena *arena,
    wui_tk_str **out_names,
    size_t *out_count);

/* Clears all recorded named script targets and resets frame tracking state. */
WUI_TK_EXPORT void wui_tk_script_targets_clear(void);

/* Appends one log line to the internal captured log buffer queried by mark-log/expect-log. */
WUI_TK_EXPORT void wui_tk_script_capture_log_line(wui_tk_str line);

/* Clears internal captured log lines. */
WUI_TK_EXPORT void wui_tk_script_clear_captured_logs(void);

/* Parses AutoEdit InputScript text into out_script (all 29 commands, line-numbered diagnostics).
 * When out_error is non-NULL, populates a diagnostic string in out_script->arena on failure. */
WUI_TK_EXPORT wui_tk_status wui_tk_script_parse(
    wui_tk_str text,
    wui_tk_script *out_script,
    wui_tk_str *out_error);

/* Releases all memory owned by script and resets *script to zero. */
WUI_TK_EXPORT void wui_tk_script_destroy(wui_tk_script *script);

/* Initializes runner to execute script starting at command 0. */
WUI_TK_EXPORT void wui_tk_script_runner_init(
    wui_tk_script_runner *runner,
    const wui_tk_script *script);

/* Frees log buffers retained inside runner and resets *runner to zero. */
WUI_TK_EXPORT void wui_tk_script_runner_destroy(wui_tk_script_runner *runner);

/* Advances runner at monotonic timestamp now_seconds and writes synthetic frame input into out_input.
 * Returns WUI_TK_SCRIPT_RUNNING while active, WUI_TK_SCRIPT_DONE on completion, or FAILED on error. */
WUI_TK_EXPORT wui_tk_script_run_status wui_tk_script_runner_step(
    wui_tk_script_runner *runner,
    double now_seconds,
    bool is_idle,
    const wui_tk_script_host *host,
    wui_tk_imm_input *out_input);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_SCRIPT_H */
