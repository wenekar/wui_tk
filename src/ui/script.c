/* Input replay script parser and deterministic frame-stepped executor. */

#include "wui_tk/script.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool script_parse_double(wui_tk_str s, double *out) {
    if (wui_tk_str_is_empty(s) || s.len >= 64u) {
        return false;
    }
    char buf[64];
    memcpy(buf, s.data, s.len);
    buf[s.len] = '\0';
    char *end = NULL;
    double v = strtod(buf, &end);
    if (!end || end != buf + s.len || !isfinite(v)) {
        return false;
    }
    *out = v;
    return true;
}

static bool script_parse_target_ref(
    wui_tk_arena *arena,
    wui_tk_str arg,
    wui_tk_str *out_name,
    float *out_fx,
    float *out_fy) {
    *out_fx = 0.5f;
    *out_fy = 0.5f;
    size_t at = 0u;
    if (!wui_tk_str_find_char(arg, '@', &at)) {
        if (wui_tk_str_is_empty(arg)) return false;
        *out_name = wui_tk_arena_dup_str(arena, arg);
        return true;
    }
    wui_tk_str name = wui_tk_str_slice(arg, 0u, at);
    wui_tk_str coords = wui_tk_str_slice(arg, at + 1u, arg.len);
    size_t comma = 0u;
    if (wui_tk_str_is_empty(name) || !wui_tk_str_find_char(coords, ',', &comma)) {
        return false;
    }
    double fx = 0.0;
    double fy = 0.0;
    if (!script_parse_double(wui_tk_str_slice(coords, 0u, comma), &fx) ||
        !script_parse_double(wui_tk_str_slice(coords, comma + 1u, coords.len), &fy)) {
        return false;
    }
    *out_name = wui_tk_arena_dup_str(arena, name);
    *out_fx = (float)fx;
    *out_fy = (float)fy;
    return true;
}

static uint32_t script_parse_key(wui_tk_str key_tok, uint32_t *out_mods) {
    *out_mods = WUI_TK_MOD_NONE;
    size_t pos = 0u;
    wui_tk_str last = key_tok;
    while (pos < key_tok.len) {
        size_t plus = 0u;
        wui_tk_str rem = wui_tk_str_slice(key_tok, pos, key_tok.len);
        if (!wui_tk_str_find_char(rem, '+', &plus)) {
            last = rem;
            break;
        }
        wui_tk_str mod = wui_tk_str_slice(rem, 0u, plus);
        if (wui_tk_str_eq_ignore_case(mod, WUI_TK_LIT("ctrl")) ||
            wui_tk_str_eq_ignore_case(mod, WUI_TK_LIT("control"))) {
            *out_mods |= WUI_TK_MOD_CTRL;
        } else if (wui_tk_str_eq_ignore_case(mod, WUI_TK_LIT("shift"))) {
            *out_mods |= WUI_TK_MOD_SHIFT;
        } else if (wui_tk_str_eq_ignore_case(mod, WUI_TK_LIT("alt"))) {
            *out_mods |= WUI_TK_MOD_ALT;
        } else if (wui_tk_str_eq_ignore_case(mod, WUI_TK_LIT("super")) ||
                   wui_tk_str_eq_ignore_case(mod, WUI_TK_LIT("cmd"))) {
            *out_mods |= WUI_TK_MOD_SUPER;
        }
        pos += plus + 1u;
    }

    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("left"))) return WUI_TK_KEY_LEFT;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("right"))) return WUI_TK_KEY_RIGHT;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("home"))) return WUI_TK_KEY_HOME;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("end"))) return WUI_TK_KEY_END;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("backspace"))) return WUI_TK_KEY_BACKSPACE;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("delete"))) return WUI_TK_KEY_DELETE;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("return")) ||
        wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("enter"))) return WUI_TK_KEY_RETURN;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("escape")) ||
        wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("esc"))) return WUI_TK_KEY_ESCAPE;
    if (wui_tk_str_eq_ignore_case(last, WUI_TK_LIT("tab"))) return WUI_TK_KEY_TAB;
    if (last.len == 1u) {
        return (uint32_t)tolower((unsigned char)last.data[0]);
    }
    return WUI_TK_KEY_NONE;
}

static size_t script_tokenize_line(
    wui_tk_str line,
    wui_tk_str out_toks[16]) {
    size_t n = 0u;
    size_t i = 0u;
    while (i < line.len && n < 16u) {
        while (i < line.len && (line.data[i] == ' ' || line.data[i] == '\t')) i++;
        if (i >= line.len) break;
        if (line.data[i] == '"') {
            i++;
            size_t start = i;
            while (i < line.len && line.data[i] != '"') i++;
            out_toks[n++] = wui_tk_str_slice(line, start, i);
            if (i < line.len && line.data[i] == '"') i++;
        } else {
            size_t start = i;
            while (i < line.len && line.data[i] != ' ' && line.data[i] != '\t') i++;
            out_toks[n++] = wui_tk_str_slice(line, start, i);
        }
    }
    return n;
}

static wui_tk_status script_fail_parse(
    wui_tk_script *script,
    wui_tk_str *out_error,
    int32_t line_no,
    const char *msg) {
    if (out_error) {
        char buf[192];
        int n = snprintf(buf, sizeof(buf), "script line %d: %s", line_no, msg);
        *out_error = wui_tk_arena_dup_str(
            &script->arena, wui_tk_str_from(buf, n > 0 ? (size_t)n : 0u));
    }
    return WUI_TK_ERR_VALIDATION;
}

wui_tk_status wui_tk_script_parse(
    wui_tk_str text,
    wui_tk_script *out_script,
    wui_tk_str *out_error) {
    if (!out_script) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_script_destroy(out_script);
    if (wui_tk_arena_init(&out_script->arena, 16u * 1024u) != WUI_TK_OK) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (out_error) {
        *out_error = wui_tk_str_from(NULL, 0u);
    }
    if (wui_tk_str_is_empty(text)) {
        return WUI_TK_OK;
    }

    size_t line_cap = 1u;
    for (size_t i = 0u; i < text.len; i++) {
        if (text.data[i] == '\n') line_cap++;
    }
    out_script->commands = (wui_tk_script_cmd *)wui_tk_arena_alloc_zero(
        &out_script->arena, line_cap * sizeof(wui_tk_script_cmd), 8u);
    if (!out_script->commands) {
        wui_tk_script_destroy(out_script);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    size_t pos = 0u;
    int32_t line_no = 0;
    while (pos < text.len) {
        line_no++;
        size_t end = pos;
        while (end < text.len && text.data[end] != '\n') end++;
        wui_tk_str raw_line = wui_tk_str_slice(text, pos, end);
        pos = (end < text.len) ? (end + 1u) : text.len;

        wui_tk_str trimmed = wui_tk_str_trim(raw_line);
        if (wui_tk_str_is_empty(trimmed) || trimmed.data[0] == '#') {
            continue;
        }

        wui_tk_str toks[16];
        size_t ntoks = script_tokenize_line(trimmed, toks);
        if (ntoks == 0u) {
            continue;
        }

        wui_tk_script_cmd *cmd = &out_script->commands[out_script->count];
        memset(cmd, 0, sizeof(*cmd));
        cmd->line = line_no;
        wui_tk_str word = toks[0];

        if (wui_tk_str_eq(word, WUI_TK_LIT("wait"))) {
            double sec = 0.0;
            if (ntoks != 2u || !script_parse_double(toks[1], &sec) || sec < 0.0) {
                return script_fail_parse(out_script, out_error, line_no, "wait expected SECONDS >= 0");
            }
            cmd->kind = WUI_TK_SCRIPT_WAIT;
            cmd->seconds = sec;
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("wait-idle"))) {
            double sec = 15.0;
            if (ntoks > 2u || (ntoks == 2u && !script_parse_double(toks[1], &sec))) {
                return script_fail_parse(out_script, out_error, line_no, "wait-idle expected [SECONDS]");
            }
            cmd->kind = WUI_TK_SCRIPT_WAIT_IDLE;
            cmd->seconds = sec;
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("click")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("doubleclick")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("rightclick")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("hover"))) {
            double x = 0.0, y = 0.0;
            if (ntoks < 3u || !script_parse_double(toks[1], &x) || !script_parse_double(toks[2], &y)) {
                return script_fail_parse(out_script, out_error, line_no, "expected X Y");
            }
            cmd->kind = wui_tk_str_eq(word, WUI_TK_LIT("click")) ? WUI_TK_SCRIPT_CLICK
                : (wui_tk_str_eq(word, WUI_TK_LIT("doubleclick")) ? WUI_TK_SCRIPT_DOUBLE_CLICK
                   : (wui_tk_str_eq(word, WUI_TK_LIT("rightclick")) ? WUI_TK_SCRIPT_RIGHT_CLICK
                      : WUI_TK_SCRIPT_HOVER));
            cmd->x = (float)x;
            cmd->y = (float)y;
            for (size_t a = 3u; a < ntoks; a++) {
                if (wui_tk_str_eq(toks[a], WUI_TK_LIT("hold"))) cmd->hold = 1u;
                else if (wui_tk_str_eq(toks[a], WUI_TK_LIT("alt"))) cmd->alt = 1u;
            }
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("drag"))) {
            double x1 = 0.0, y1 = 0.0, x2 = 0.0, y2 = 0.0;
            if (ntoks < 5u || !script_parse_double(toks[1], &x1) || !script_parse_double(toks[2], &y1) ||
                !script_parse_double(toks[3], &x2) || !script_parse_double(toks[4], &y2)) {
                return script_fail_parse(out_script, out_error, line_no, "drag expected X1 Y1 X2 Y2");
            }
            cmd->kind = WUI_TK_SCRIPT_DRAG;
            cmd->x = (float)x1;
            cmd->y = (float)y1;
            cmd->x2 = (float)x2;
            cmd->y2 = (float)y2;
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("release"))) {
            cmd->kind = WUI_TK_SCRIPT_RELEASE;
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("wheel"))) {
            double x = 0.0, y = 0.0, dy = 0.0;
            if (ntoks != 4u || !script_parse_double(toks[1], &x) ||
                !script_parse_double(toks[2], &y) || !script_parse_double(toks[3], &dy)) {
                return script_fail_parse(out_script, out_error, line_no, "wheel expected X Y DY");
            }
            cmd->kind = WUI_TK_SCRIPT_WHEEL;
            cmd->x = (float)x;
            cmd->y = (float)y;
            cmd->wheel_y = (float)dy;
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("key"))) {
            if (ntoks != 2u) {
                return script_fail_parse(out_script, out_error, line_no, "key expected KEYNAME");
            }
            cmd->kind = WUI_TK_SCRIPT_KEY;
            cmd->text = wui_tk_arena_dup_str(&out_script->arena, toks[1]);
            cmd->keycode = script_parse_key(toks[1], &cmd->mods);
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("type"))) {
            size_t sp = 0u;
            wui_tk_str rest = wui_tk_str_from(NULL, 0u);
            if (wui_tk_str_find_char(trimmed, ' ', &sp)) {
                rest = wui_tk_str_trim(wui_tk_str_slice(trimmed, sp + 1u, trimmed.len));
                if (rest.len >= 2u && rest.data[0] == '"' && rest.data[rest.len - 1u] == '"') {
                    rest = wui_tk_str_slice(rest, 1u, rest.len - 1u);
                }
            }
            if (wui_tk_str_is_empty(rest)) {
                return script_fail_parse(out_script, out_error, line_no, "type expected TEXT");
            }
            cmd->kind = WUI_TK_SCRIPT_TYPE;
            cmd->text = wui_tk_arena_dup_str(&out_script->arena, rest);
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("screenshot"))) {
            if (ntoks != 2u) {
                return script_fail_parse(out_script, out_error, line_no, "screenshot expected PATH");
            }
            cmd->kind = WUI_TK_SCRIPT_SCREENSHOT;
            cmd->text = wui_tk_arena_dup_str(&out_script->arena, toks[1]);
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("audit-centering"))) {
            cmd->kind = WUI_TK_SCRIPT_AUDIT_CENTERING;
            if (ntoks >= 2u) cmd->text = wui_tk_arena_dup_str(&out_script->arena, toks[1]);
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("audit-buttons"))) {
            cmd->kind = WUI_TK_SCRIPT_AUDIT_BUTTONS;
            if (ntoks >= 2u) cmd->text = wui_tk_arena_dup_str(&out_script->arena, toks[1]);
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("quit"))) {
            cmd->kind = WUI_TK_SCRIPT_QUIT;
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("drop"))) {
            if (ntoks < 2u) {
                return script_fail_parse(out_script, out_error, line_no, "drop expected PATH...");
            }
            cmd->kind = WUI_TK_SCRIPT_DROP;
            size_t pcount = ntoks - 1u;
            wui_tk_str *paths = (wui_tk_str *)wui_tk_arena_alloc_zero(
                &out_script->arena, pcount * sizeof(wui_tk_str), 8u);
            if (!paths) return WUI_TK_ERR_OUT_OF_MEMORY;
            for (size_t pi = 0u; pi < pcount; pi++) {
                paths[pi] = wui_tk_arena_dup_str(&out_script->arena, toks[pi + 1u]);
            }
            cmd->paths = paths;
            cmd->path_count = pcount;
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("click-target")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("doubleclick-target")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("rightclick-target")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("hover-target")) ||
                   wui_tk_str_eq(word, WUI_TK_LIT("wait-target"))) {
            if (ntoks < 2u || ntoks > 3u ||
                !script_parse_target_ref(&out_script->arena, toks[1], &cmd->target, &cmd->x, &cmd->y)) {
                return script_fail_parse(out_script, out_error, line_no, "expected TARGET [TIMEOUT]");
            }
            cmd->seconds = 15.0;
            if (ntoks == 3u && !script_parse_double(toks[2], &cmd->seconds)) {
                return script_fail_parse(out_script, out_error, line_no, "invalid target timeout");
            }
            cmd->kind = wui_tk_str_eq(word, WUI_TK_LIT("click-target")) ? WUI_TK_SCRIPT_CLICK_TARGET
                : (wui_tk_str_eq(word, WUI_TK_LIT("doubleclick-target")) ? WUI_TK_SCRIPT_DOUBLE_CLICK_TARGET
                   : (wui_tk_str_eq(word, WUI_TK_LIT("rightclick-target")) ? WUI_TK_SCRIPT_RIGHT_CLICK_TARGET
                      : (wui_tk_str_eq(word, WUI_TK_LIT("hover-target")) ? WUI_TK_SCRIPT_HOVER_TARGET
                         : WUI_TK_SCRIPT_WAIT_TARGET)));
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("drag-target"))) {
            if (ntoks < 3u || ntoks > 4u ||
                !script_parse_target_ref(&out_script->arena, toks[1], &cmd->target, &cmd->x, &cmd->y) ||
                !script_parse_target_ref(&out_script->arena, toks[2], &cmd->target2, &cmd->x2, &cmd->y2)) {
                return script_fail_parse(out_script, out_error, line_no, "drag-target expected TARGET TARGET2 [TIMEOUT]");
            }
            cmd->seconds = 15.0;
            if (ntoks == 4u && !script_parse_double(toks[3], &cmd->seconds)) {
                return script_fail_parse(out_script, out_error, line_no, "invalid drag-target timeout");
            }
            cmd->kind = WUI_TK_SCRIPT_DRAG_TARGET;
        } else if (wui_tk_str_eq(word, WUI_TK_LIT("wheel-target"))) {
            double dy = 0.0;
            if (ntoks < 3u || ntoks > 4u ||
                !script_parse_target_ref(&out_script->arena, toks[1], &cmd->target, &cmd->x, &cmd->y) ||
                !script_parse_double(toks[2], &dy)) {
                return script_fail_parse(out_script, out_error, line_no, "wheel-target expected TARGET DY [TIMEOUT]");
            }
            cmd->wheel_y = (float)dy;
            cmd->seconds = 15.0;
            if (ntoks == 4u && !script_parse_double(toks[3], &cmd->seconds)) {
                return script_fail_parse(out_script, out_error, line_no, "invalid wheel-target timeout");
            }
            cmd->kind = WUI_TK_SCRIPT_WHEEL_TARGET;
        } else {
            return script_fail_parse(out_script, out_error, line_no, "unknown script command");
        }

        out_script->count++;
    }

    return WUI_TK_OK;
}

void wui_tk_script_destroy(wui_tk_script *script) {
    if (!script) {
        return;
    }
    wui_tk_arena_destroy(&script->arena);
    memset(script, 0, sizeof(*script));
}

void wui_tk_script_runner_init(
    wui_tk_script_runner *runner,
    const wui_tk_script *script) {
    if (!runner) {
        return;
    }
    memset(runner, 0, sizeof(*runner));
    runner->script = script;
    runner->initialized = 1u;
    runner->mouse_pos = wui_tk_vec2f_make(-10000.0f, -10000.0f);
}

static void runner_advance(wui_tk_script_runner *r) {
    r->next_index++;
    r->phase = 0;
    r->phase_start_sec = -1.0;
    r->wait_start_sec = -1.0;
    r->idle_since_sec = -1.0;
}

static void runner_fill_input(const wui_tk_script_runner *r, double now_sec, wui_tk_imm_input *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->mouse_pos = r->mouse_pos;
    for (int i = 0; i < WUI_TK_MOUSE_COUNT; i++) {
        out->mouse_down[i] = r->mouse_down[i];
    }
    out->now_ms = (uint32_t)(now_sec * 1000.0);
}

wui_tk_script_run_status wui_tk_script_runner_step(
    wui_tk_script_runner *runner,
    double now_seconds,
    bool is_idle,
    const wui_tk_script_host *host,
    wui_tk_imm_input *out_input) {
    if (!runner || !runner->script) {
        return WUI_TK_SCRIPT_FAILED;
    }
    if (runner->failed) {
        return WUI_TK_SCRIPT_FAILED;
    }
    if (runner->done || runner->next_index >= runner->script->count) {
        runner->done = 1u;
        runner_fill_input(runner, now_seconds, out_input);
        return WUI_TK_SCRIPT_DONE;
    }

    const wui_tk_script_cmd *cmd = &runner->script->commands[runner->next_index];
    runner_fill_input(runner, now_seconds, out_input);

    switch (cmd->kind) {
        case WUI_TK_SCRIPT_WAIT:
            if (runner->phase == 0) {
                runner->phase = 1;
                runner->wait_start_sec = now_seconds;
            }
            if (now_seconds - runner->wait_start_sec >= cmd->seconds) {
                runner_advance(runner);
            }
            break;

        case WUI_TK_SCRIPT_WAIT_IDLE:
            if (runner->phase == 0) {
                runner->phase = 1;
                runner->wait_start_sec = now_seconds;
            }
            if (is_idle) {
                if (runner->idle_since_sec < 0.0) runner->idle_since_sec = now_seconds;
                if (now_seconds - runner->idle_since_sec >= 0.05) {
                    runner_advance(runner);
                }
            } else {
                runner->idle_since_sec = -1.0;
                if (now_seconds - runner->wait_start_sec > cmd->seconds) {
                    runner->failed = 1u;
                    runner->failure_line = cmd->line;
                    runner->failure_reason = WUI_TK_LIT("wait-idle timed out");
                    return WUI_TK_SCRIPT_FAILED;
                }
            }
            break;

        case WUI_TK_SCRIPT_CLICK:
        case WUI_TK_SCRIPT_DOUBLE_CLICK:
        case WUI_TK_SCRIPT_RIGHT_CLICK: {
            int btn = (cmd->kind == WUI_TK_SCRIPT_RIGHT_CLICK) ? WUI_TK_MOUSE_RIGHT : WUI_TK_MOUSE_LEFT;
            if (runner->phase == 0) {
                runner->mouse_pos = wui_tk_vec2f_make(cmd->x, cmd->y);
                runner->mouse_down[btn] = 1u;
                if (out_input) {
                    out_input->mouse_pos = runner->mouse_pos;
                    out_input->mouse_down[btn] = 1u;
                    out_input->mouse_clicked[btn] = 1u;
                    if (cmd->kind == WUI_TK_SCRIPT_DOUBLE_CLICK) {
                        out_input->mouse_double_clicked[btn] = 1u;
                    }
                    out_input->mouse_click_origin[btn] = runner->mouse_pos;
                }
                runner->phase = 1;
            } else {
                if (!cmd->hold) {
                    runner->mouse_down[btn] = 0u;
                    if (out_input) {
                        out_input->mouse_down[btn] = 0u;
                        out_input->mouse_released[btn] = 1u;
                    }
                }
                runner->clicks++;
                runner_advance(runner);
            }
            break;
        }

        case WUI_TK_SCRIPT_HOVER:
            runner->mouse_pos = wui_tk_vec2f_make(cmd->x, cmd->y);
            if (out_input) out_input->mouse_pos = runner->mouse_pos;
            runner_advance(runner);
            break;

        case WUI_TK_SCRIPT_DRAG:
            if (runner->phase == 0) {
                runner->mouse_pos = wui_tk_vec2f_make(cmd->x, cmd->y);
                runner->mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
                if (out_input) {
                    out_input->mouse_pos = runner->mouse_pos;
                    out_input->mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
                    out_input->mouse_clicked[WUI_TK_MOUSE_LEFT] = 1u;
                    out_input->mouse_click_origin[WUI_TK_MOUSE_LEFT] = runner->mouse_pos;
                }
                runner->phase = 1;
            } else if (runner->phase == 1) {
                wui_tk_vec2f prev = runner->mouse_pos;
                runner->mouse_pos = wui_tk_vec2f_make(cmd->x2, cmd->y2);
                if (out_input) {
                    out_input->mouse_pos = runner->mouse_pos;
                    out_input->mouse_delta = wui_tk_vec2f_sub(runner->mouse_pos, prev);
                    out_input->mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
                }
                runner->phase = 2;
            } else {
                runner->mouse_down[WUI_TK_MOUSE_LEFT] = 0u;
                if (out_input) {
                    out_input->mouse_down[WUI_TK_MOUSE_LEFT] = 0u;
                    out_input->mouse_released[WUI_TK_MOUSE_LEFT] = 1u;
                }
                runner->drags++;
                runner_advance(runner);
            }
            break;

        case WUI_TK_SCRIPT_RELEASE:
            for (int b = 0; b < WUI_TK_MOUSE_COUNT; b++) {
                if (runner->mouse_down[b] != 0u && out_input) {
                    out_input->mouse_released[b] = 1u;
                }
                runner->mouse_down[b] = 0u;
                if (out_input) out_input->mouse_down[b] = 0u;
            }
            runner_advance(runner);
            break;

        case WUI_TK_SCRIPT_WHEEL:
            runner->mouse_pos = wui_tk_vec2f_make(cmd->x, cmd->y);
            if (out_input) {
                out_input->mouse_pos = runner->mouse_pos;
                out_input->wheel_y = cmd->wheel_y;
            }
            runner->wheels++;
            runner_advance(runner);
            break;

        case WUI_TK_SCRIPT_KEY:
            runner->pending_key.keycode = cmd->keycode;
            runner->pending_key.repeat = 0u;
            if (out_input) {
                out_input->mods = cmd->mods;
                out_input->keys_pressed = &runner->pending_key;
                out_input->keys_pressed_count = 1u;
            }
            runner->keys++;
            runner_advance(runner);
            break;

        case WUI_TK_SCRIPT_TYPE:
            if (out_input) {
                size_t len = cmd->text.len < sizeof(runner->pending_text_buf)
                    ? cmd->text.len
                    : sizeof(runner->pending_text_buf);
                if (len > 0u && cmd->text.data) {
                    memcpy(runner->pending_text_buf, cmd->text.data, len);
                }
                runner->pending_text_len = len;
                out_input->text_input = wui_tk_str_from(runner->pending_text_buf, len);
            }
            runner->texts++;
            runner_advance(runner);
            break;

        case WUI_TK_SCRIPT_SCREENSHOT:
            if (host && host->on_screenshot) host->on_screenshot(host->userdata, cmd->text);
            runner_advance(runner);
            break;

        case WUI_TK_SCRIPT_AUDIT_CENTERING:
            if (host && host->on_audit_centering) host->on_audit_centering(host->userdata, cmd->text);
            runner_advance(runner);
            break;

        case WUI_TK_SCRIPT_AUDIT_BUTTONS:
            if (host && host->on_audit_buttons) host->on_audit_buttons(host->userdata, cmd->text);
            runner_advance(runner);
            break;

        case WUI_TK_SCRIPT_DROP:
            if (host && host->on_drop_files) host->on_drop_files(host->userdata, cmd->paths, cmd->path_count);
            runner_advance(runner);
            break;

        case WUI_TK_SCRIPT_QUIT:
            if (host && host->on_quit) host->on_quit(host->userdata);
            runner_advance(runner);
            break;

        case WUI_TK_SCRIPT_CLICK_TARGET:
        case WUI_TK_SCRIPT_DOUBLE_CLICK_TARGET:
        case WUI_TK_SCRIPT_RIGHT_CLICK_TARGET:
        case WUI_TK_SCRIPT_HOVER_TARGET:
        case WUI_TK_SCRIPT_WAIT_TARGET:
        case WUI_TK_SCRIPT_WHEEL_TARGET: {
            if (runner->wait_start_sec < 0.0) runner->wait_start_sec = now_seconds;
            wui_tk_rect2f tr = {0};
            bool found = (host && host->resolve_target) &&
                host->resolve_target(host->userdata, cmd->target, &tr);
            if (!found) {
                if (now_seconds - runner->wait_start_sec > cmd->seconds) {
                    runner->failed = 1u;
                    runner->failure_line = cmd->line;
                    runner->failure_reason = WUI_TK_LIT("target lookup timed out");
                    return WUI_TK_SCRIPT_FAILED;
                }
                break;
            }
            float px = tr.x + tr.width * cmd->x;
            float py = tr.y + tr.height * cmd->y;
            runner->mouse_pos = wui_tk_vec2f_make(px, py);
            if (out_input) out_input->mouse_pos = runner->mouse_pos;
            if (cmd->kind == WUI_TK_SCRIPT_WAIT_TARGET || cmd->kind == WUI_TK_SCRIPT_HOVER_TARGET) {
                runner_advance(runner);
            } else if (cmd->kind == WUI_TK_SCRIPT_WHEEL_TARGET) {
                if (out_input) out_input->wheel_y = cmd->wheel_y;
                runner->wheels++;
                runner_advance(runner);
            } else {
                int btn = (cmd->kind == WUI_TK_SCRIPT_RIGHT_CLICK_TARGET) ? WUI_TK_MOUSE_RIGHT : WUI_TK_MOUSE_LEFT;
                if (runner->phase == 0) {
                    runner->mouse_down[btn] = 1u;
                    if (out_input) {
                        out_input->mouse_down[btn] = 1u;
                        out_input->mouse_clicked[btn] = 1u;
                        if (cmd->kind == WUI_TK_SCRIPT_DOUBLE_CLICK_TARGET) {
                            out_input->mouse_double_clicked[btn] = 1u;
                        }
                        out_input->mouse_click_origin[btn] = runner->mouse_pos;
                    }
                    runner->phase = 1;
                } else {
                    runner->mouse_down[btn] = 0u;
                    if (out_input) {
                        out_input->mouse_down[btn] = 0u;
                        out_input->mouse_released[btn] = 1u;
                    }
                    runner->clicks++;
                    runner_advance(runner);
                }
            }
            break;
        }

        case WUI_TK_SCRIPT_DRAG_TARGET: {
            if (runner->wait_start_sec < 0.0) runner->wait_start_sec = now_seconds;
            wui_tk_rect2f tr1 = {0}, tr2 = {0};
            bool ok1 = (host && host->resolve_target) && host->resolve_target(host->userdata, cmd->target, &tr1);
            bool ok2 = (host && host->resolve_target) && host->resolve_target(host->userdata, cmd->target2, &tr2);
            if (!ok1 || !ok2) {
                if (now_seconds - runner->wait_start_sec > cmd->seconds) {
                    runner->failed = 1u;
                    runner->failure_line = cmd->line;
                    runner->failure_reason = WUI_TK_LIT("drag-target lookup timed out");
                    return WUI_TK_SCRIPT_FAILED;
                }
                break;
            }
            float x1 = tr1.x + tr1.width * cmd->x;
            float y1 = tr1.y + tr1.height * cmd->y;
            float x2 = tr2.x + tr2.width * cmd->x2;
            float y2 = tr2.y + tr2.height * cmd->y2;
            if (runner->phase == 0) {
                runner->mouse_pos = wui_tk_vec2f_make(x1, y1);
                runner->mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
                if (out_input) {
                    out_input->mouse_pos = runner->mouse_pos;
                    out_input->mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
                    out_input->mouse_clicked[WUI_TK_MOUSE_LEFT] = 1u;
                }
                runner->phase = 1;
            } else if (runner->phase == 1) {
                wui_tk_vec2f prev = runner->mouse_pos;
                runner->mouse_pos = wui_tk_vec2f_make(x2, y2);
                if (out_input) {
                    out_input->mouse_pos = runner->mouse_pos;
                    out_input->mouse_delta = wui_tk_vec2f_sub(runner->mouse_pos, prev);
                    out_input->mouse_down[WUI_TK_MOUSE_LEFT] = 1u;
                }
                runner->phase = 2;
            } else {
                runner->mouse_down[WUI_TK_MOUSE_LEFT] = 0u;
                if (out_input) {
                    out_input->mouse_down[WUI_TK_MOUSE_LEFT] = 0u;
                    out_input->mouse_released[WUI_TK_MOUSE_LEFT] = 1u;
                }
                runner->drags++;
                runner_advance(runner);
            }
            break;
        }

        default:
            runner_advance(runner);
            break;
    }

    if (runner->next_index >= runner->script->count) {
        runner->done = 1u;
        return WUI_TK_SCRIPT_DONE;
    }
    return WUI_TK_SCRIPT_RUNNING;
}
