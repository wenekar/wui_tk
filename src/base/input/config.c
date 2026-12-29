/* Input keybinding configuration loader for wui_tk. */

#ifndef _WIN32
#  ifndef _POSIX_C_SOURCE
#    define _POSIX_C_SOURCE 200809L
#  endif
#endif

#include "wui_tk/input.h"
#include "wui_tk/platform.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#  include <unistd.h>
#else
#  include <io.h>
#endif

static int ascii_strcasecmp(const char *a, const char *b) {
    for (;;) {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + ('a' - 'A'));
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + ('a' - 'A'));
        if (ca != cb || ca == '\0') {
            return (int)ca - (int)cb;
        }
    }
}

static bool input_config_default_path(
    const wui_tk_app_identity *identity,
    char *out,
    size_t sz) {
    return wui_tk_app_identity_config_path(identity, out, sz, "input.conf");
}

static void write_default_input_config(
    const wui_tk_app_identity *identity,
    const char *path) {
    const char *id = identity && identity->id[0] ? identity->id : "wui_tk";
    FILE *f = wui_tk_fs_create(id, path);
    if (!f) {
        return;
    }
    fprintf(f,
        "# %s input configuration.\n"
        "# Lines are 'chord = action'; everything here is commented out.\n\n"
        "# 'style' picks the built-in copy and paste keys for the whole\n"
        "# file, wherever the line is. Both styles also bind ctrl+shift+c\n"
        "# and ctrl+shift+v.\n"
        "#   modern  (default) ctrl+c copies when text is selected, otherwise\n"
        "#           it reaches the shell (interrupt); ctrl+v pastes\n"
        "#   legacy  plain ctrl+c and ctrl+v always reach the shell\n"
        "# The tab shortcuts use ctrl+shift in both styles.\n"
        "# Ignored on macOS, where copy and paste use cmd.\n"
        "#style = modern\n\n"
        "# 'clear' on a line by itself drops every default binding.\n"
        "#clear\n\n"
        "# modifiers: ctrl, shift, alt, super (cmd), hyper, meta\n"
        "# keys: a single character, f1-f35, or one of\n"
        "#   enter backspace tab escape space insert delete\n"
        "#   up down left right home end pageup pagedown\n"
        "#   kp_add kp_subtract kp_enter\n"
        "# actions:\n"
        "#   copy paste font_larger font_smaller scroll_up scroll_down\n"
        "#   undo redo cut select_all command_palette settings\n"
        "#   debug_overlay\n"
        "#   new_tab close_tab next_tab prev_tab last_tab tab_1 .. tab_8\n"
        "#   focus_tabs toggles focus for keyboard tab navigation\n"
        "#   kill_line (sends ^U)\n"
        "#   none (unbinds the chord)\n\n"
        "#ctrl+shift+t = new_tab\n"
        "#ctrl+shift+w = close_tab\n"
        "#ctrl+tab = next_tab\n"
        "#ctrl+shift+tab = prev_tab\n"
        "#ctrl+shift+1 = tab_1\n"
        "#ctrl+shift+9 = last_tab\n"
        "#ctrl+shift+f6 = focus_tabs (Linux)\n"
        "#cmd+f6 = focus_tabs (macOS)\n", id);
    fclose(f);
}

static const char *g_config_tag = "";
static wui_tk_keybind_style g_config_style = WUI_TK_KEYBIND_MODERN;
static char g_config_path[4096];
static bool g_config_has_path;

struct input_config_pass {
    wui_tk_keymap *km;
    bool find_style;
};

static void input_config_line(
    void *ctx,
    const char *path,
    int line,
    const char *chord,
    const char *val) {
    struct input_config_pass *pass = ctx;
    wui_tk_keymap *km = pass->km;
    const char *tag = g_config_tag;
    if (pass->find_style) {
        if (val && !ascii_strcasecmp(chord, "style")) {
            wui_tk_keybind_style style;
            if (wui_tk_input_parse_keybind_style(val, &style)) {
                g_config_style = style;
            } else {
                fprintf(stderr, "[%s] %s:%d: invalid style '%s'\n",
                        tag, path, line, val);
            }
        }
        return;
    }
    if (!val) {
        if (!ascii_strcasecmp(chord, "clear")) {
            wui_tk_keymap_clear_scope(km, WUI_TK_COMMAND_SCOPE_APP);
            return;
        }
        fprintf(stderr, "[%s] %s:%d: expected 'chord = action'\n",
                tag, path, line);
        return;
    }

    if (!ascii_strcasecmp(chord, "style")) {
        return;
    }

    char spec[256];
    if (snprintf(spec, sizeof(spec), "%s=%s", chord, val) >= (int)sizeof(spec) ||
        !wui_tk_keymap_apply_spec(km, spec)) {
        fprintf(stderr, "[%s] %s:%d: cannot bind '%s' to '%s'\n",
                tag, path, line, chord, val);
    }
}

static void input_config_find_style(void) {
    if (!g_config_has_path) {
        return;
    }
    struct input_config_pass pass = { .km = NULL, .find_style = true };
    if (!wui_tk_config_parse_file(g_config_path, input_config_line, &pass) &&
        errno != ENOENT) {
        fprintf(stderr, "[%s] cannot read %s: %s\n", g_config_tag, g_config_path,
                strerror(errno));
    }
}

void wui_tk_input_config_load(wui_tk_keymap *km) {
    if (!km) {
        return;
    }
    g_config_style = WUI_TK_KEYBIND_MODERN;
    input_config_find_style();
    wui_tk_keymap_reset(km, g_config_style);
    if (!g_config_has_path) {
        return;
    }
    struct input_config_pass pass = { .km = km };
    if (!wui_tk_config_parse_file(g_config_path, input_config_line, &pass) &&
        errno != ENOENT) {
        fprintf(stderr, "[%s] cannot read %s: %s\n", g_config_tag, g_config_path,
                strerror(errno));
    }
}

void wui_tk_input_config_init(const wui_tk_app_identity *identity) {
    if (identity) {
        g_config_tag = identity->id;
    } else {
        g_config_tag = "";
    }
    g_config_style = WUI_TK_KEYBIND_MODERN;
    g_config_has_path = false;

    const char *path = getenv("WUI_TK_INPUT_CONFIG");
    if (path && !path[0]) {
        path = NULL;
    }
    if (!path && input_config_default_path(identity, g_config_path,
                                           sizeof(g_config_path))) {
        path = g_config_path;
    }
    if (!path || !ascii_strcasecmp(path, "NONE")) {
        return;
    }
    if (path != g_config_path) {
        size_t len = strlen(path);
        if (len >= sizeof(g_config_path)) {
            return;
        }
        memcpy(g_config_path, path, len + 1u);
    }
    g_config_has_path = true;
#ifndef _WIN32
    if (access(g_config_path, R_OK) != 0 && errno == ENOENT) {
        write_default_input_config(identity, g_config_path);
    }
#else
    if (_access(g_config_path, 4) != 0 && errno == ENOENT) {
        write_default_input_config(identity, g_config_path);
    }
#endif
    g_config_style = WUI_TK_KEYBIND_MODERN;
    input_config_find_style();
}
