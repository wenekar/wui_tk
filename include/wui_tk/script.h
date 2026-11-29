/* Input replay script parser and deterministic frame-stepped executor. */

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

/* Command discriminant matching AutoEdit's InputScript grammar. */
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
    WUI_TK_SCRIPT_WAIT_TARGET = 22
} wui_tk_script_cmd_kind;

/* One parsed input script command. Strings point into the owning wui_tk_script arena. */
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

/* Host callbacks invoked by wui_tk_script_runner_step() for target lookup and actions.
 * Zero-initialized {0} uses coordinate-only execution without external side effects. */
typedef struct wui_tk_script_host {
    void *userdata;
    bool (*resolve_target)(void *userdata, wui_tk_str name, wui_tk_rect2f *out_rect);
    void (*on_screenshot)(void *userdata, wui_tk_str path);
    void (*on_audit_centering)(void *userdata, wui_tk_str optional_path);
    void (*on_audit_buttons)(void *userdata, wui_tk_str optional_path);
    void (*on_drop_files)(void *userdata, const wui_tk_str *paths, size_t count);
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
    uint8_t initialized;
    uint8_t failed;
    uint8_t done;
    uint8_t reserved[2];
    uint32_t clicks;
    uint32_t drags;
    uint32_t wheels;
    uint32_t keys;
    uint32_t texts;
    wui_tk_str failure_reason;
    int32_t failure_line;
    uint32_t pad;
    wui_tk_imm_key_event pending_key;
    char pending_text_buf[64];
    size_t pending_text_len;
} wui_tk_script_runner;

/* Parses AutoEdit InputScript text (wait <seconds>, click, drag, key, type, etc.) into out_script.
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
