#ifndef _POSIX_C_SOURCE
#  define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#  define _DEFAULT_SOURCE
#endif
#ifdef NDEBUG
#  undef NDEBUG
#endif

#include "wui_tk/input.h"
#include "../common/temp_path.h"

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static wui_tk_command_id shortcut(
    wui_tk_input_key_event ev,
    const wui_tk_shortcut_policy *p) {
    wui_tk_keymap km;
    wui_tk_keymap_defaults(&km, p, WUI_TK_KEYBIND_LEGACY);
    wui_tk_command_id sc = wui_tk_keymap_lookup(&km, &ev);
    wui_tk_keymap_free(&km);
    return sc;
}
#define SC(p, ...) shortcut((wui_tk_input_key_event){ __VA_ARGS__ }, p)

static void keymap_match_test(void) {
    static const wui_tk_shortcut_policy lin = {
        .accel = WUI_TK_INPUT_MOD_CTRL,
        .zoom = WUI_TK_INPUT_MOD_CTRL,
        .accel_alt = WUI_TK_INPUT_MOD_CTRL | WUI_TK_INPUT_MOD_SHIFT,
        .tab_accel = WUI_TK_INPUT_MOD_CTRL,
    };
    wui_tk_keymap km;
    wui_tk_keymap_defaults(&km, &lin, WUI_TK_KEYBIND_MODERN);
    wui_tk_input_key_event ev = {0};
    ev.key = WUI_TK_INPUT_KEY_NONE;
    ev.codepoint = 'c';
    ev.mods = WUI_TK_INPUT_MOD_CTRL;
    assert(wui_tk_keymap_match(&km, &ev));
    ev.mods = WUI_TK_INPUT_MOD_ALT;
    assert(!wui_tk_keymap_match(&km, &ev));
    assert(wui_tk_keymap_lookup(&km, &ev) == WUI_TK_COMMAND_NONE);
    wui_tk_keymap_free(&km);
}

static void zero_modifier_binding_test(void) {
    wui_tk_keymap km;
    wui_tk_keymap_init(&km);
    assert(wui_tk_keymap_apply_spec(&km, "escape = command_palette"));
    wui_tk_input_key_event ev = { .key = WUI_TK_INPUT_KEY_ESCAPE };
    assert(wui_tk_keymap_lookup(&km, &ev) == WUI_TK_COMMAND_COMMAND_PALETTE);
    assert(wui_tk_keymap_apply_spec(&km, "escape = none"));
    assert(wui_tk_keymap_lookup(&km, &ev) == WUI_TK_COMMAND_NONE);
    wui_tk_keymap_free(&km);
}

static void wide_codepoint_binding_test(void) {
    wui_tk_keymap km;
    wui_tk_keymap_init(&km);
    assert(wui_tk_keymap_apply_spec(&km, "ctrl+\xcf\x80 = copy"));
    assert(wui_tk_keymap_apply_spec(&km, "ctrl+\xf0\x9f\x98\x80 = paste"));
    wui_tk_input_key_event ev = { .key = WUI_TK_INPUT_KEY_NONE, .mods = WUI_TK_INPUT_MOD_CTRL };
    ev.codepoint = 0x3c0u;
    assert(wui_tk_keymap_lookup(&km, &ev) == WUI_TK_COMMAND_COPY);
    ev.codepoint = 0x1f600u;
    assert(wui_tk_keymap_lookup(&km, &ev) == WUI_TK_COMMAND_PASTE);
    ev.codepoint = 0x3c1u;
    assert(wui_tk_keymap_lookup(&km, &ev) == WUI_TK_COMMAND_NONE);
    ev.codepoint = 0x1f601u;
    assert(wui_tk_keymap_lookup(&km, &ev) == WUI_TK_COMMAND_NONE);
    wui_tk_keymap_free(&km);
}

static void keymap_grows_test(void) {
    wui_tk_keymap km;
    wui_tk_keymap_init(&km);
    static const unsigned mods[] = {
        WUI_TK_INPUT_MOD_CTRL,
        WUI_TK_INPUT_MOD_ALT,
        WUI_TK_INPUT_MOD_CTRL | WUI_TK_INPUT_MOD_ALT,
    };
    static const char *const names[] = { "ctrl+", "alt+", "ctrl+alt+" };
    unsigned added = 0;
    for (size_t m = 0; m < 3; m++) {
        for (char c = '!'; c <= '~'; c++) {
            if (c == '+') {
                continue;
            }
            char spec[64];
            snprintf(spec, sizeof(spec), "%s%c = copy", names[m], c);
            assert(wui_tk_keymap_apply_spec(&km, spec));
            added++;
        }
    }
    assert(added > 128u);
    assert(km.n > 128u);
    wui_tk_input_key_event ev = { .codepoint = '~', .mods = mods[2] };
    assert(wui_tk_keymap_lookup(&km, &ev) == WUI_TK_COMMAND_COPY);
    wui_tk_keymap_free(&km);
}

static void command_registry_test(void) {
    const wui_tk_command_registry *reg = wui_tk_command_builtin();
    assert(reg && reg->n > 0);

    const wui_tk_command *copy =
        wui_tk_command_find(reg, WUI_TK_COMMAND_SCOPE_APP, WUI_TK_COMMAND_COPY);
    assert(copy && copy->id == WUI_TK_COMMAND_COPY);
    assert(!strcmp(copy->name, "copy"));
    assert(copy->label && copy->label[0]);

    const wui_tk_command *by_name = wui_tk_command_find_name(reg, "new_tab");
    assert(by_name && by_name->id == WUI_TK_COMMAND_NEW_TAB);
    wui_tk_command_id id = WUI_TK_COMMAND_NONE;
    assert(wui_tk_input_parse_action("new_tab", &id) && id == WUI_TK_COMMAND_NEW_TAB);
    assert(wui_tk_input_parse_action("none", &id) && id == WUI_TK_COMMAND_NONE);
    assert(!wui_tk_input_parse_action("no_such_command", &id));

    uint8_t scope = wui_tk_command_scope_new();
    assert(scope != WUI_TK_COMMAND_SCOPE_APP);
    wui_tk_command_registry own;
    wui_tk_command_registry_init(&own);
    wui_tk_command_id widget_id =
        wui_tk_command_add(&own, scope, "widget_settings", "Widget Settings");
    assert(widget_id >= WUI_TK_COMMAND_DYNAMIC_ID);
    const wui_tk_command *scoped = wui_tk_command_find(&own, scope, widget_id);
    assert(scoped && scoped->scope == scope);
    assert(!strcmp(scoped->label, "Widget Settings"));
    assert(!strcmp(wui_tk_command_label(&own, scope, widget_id), "Widget Settings"));
    assert(!strcmp(wui_tk_command_label(&own, scope, WUI_TK_COMMAND_COPY), ""));
    const wui_tk_command *app =
        wui_tk_command_find(&own, WUI_TK_COMMAND_SCOPE_APP, widget_id);
    assert(!app);
    wui_tk_command_id other =
        wui_tk_command_add(&own, scope, "widget_other", "Widget Other");
    assert(other == widget_id + 1u);
    assert(wui_tk_command_add(&own, WUI_TK_COMMAND_SCOPE_COUNT,
                              "x", "X") == WUI_TK_COMMAND_NONE);
    wui_tk_command_registry_free(&own);
    assert(!own.cmds && !own.n);
    wui_tk_command_scope_release(scope);
}

static void default_chord_table_test(void) {
    static const wui_tk_shortcut_policy policies[] = {
        { .accel = WUI_TK_INPUT_MOD_CTRL | WUI_TK_INPUT_MOD_SHIFT,
          .accel_alt = WUI_TK_INPUT_MOD_CTRL,
          .zoom = WUI_TK_INPUT_MOD_CTRL,
          .tab_accel = WUI_TK_INPUT_MOD_CTRL | WUI_TK_INPUT_MOD_SHIFT },
        { .accel = WUI_TK_INPUT_MOD_SUPER,
          .accel_alt = WUI_TK_INPUT_MOD_CTRL | WUI_TK_INPUT_MOD_SHIFT,
          .zoom = WUI_TK_INPUT_MOD_SUPER | WUI_TK_INPUT_MOD_SHIFT,
          .tab_accel = WUI_TK_INPUT_MOD_SUPER },
    };
    const wui_tk_command_registry *reg = wui_tk_command_builtin();
    unsigned checked = 0;
    for (size_t p = 0; p < sizeof(policies) / sizeof(policies[0]); p++) {
        wui_tk_keymap km;
        wui_tk_keymap_defaults(&km, &policies[p], WUI_TK_KEYBIND_LEGACY);
        assert(km.n > 0);
        for (size_t i = 0; i < km.n; i++) {
            const wui_tk_keybind *b = &km.binds[i];
            wui_tk_input_key_event ev = {
                .codepoint = b->codepoint,
                .key = (wui_tk_key)b->key,
                .mods = b->mods,
            };
            assert(wui_tk_keymap_lookup(&km, &ev) == b->action);
            const wui_tk_command *cmd =
                wui_tk_command_find(reg, b->scope, b->action);
            assert(cmd && cmd->name);
            wui_tk_command_id parsed = WUI_TK_COMMAND_NONE;
            assert(wui_tk_input_parse_action(cmd->name, &parsed));
            assert(parsed == b->action);
            checked++;
        }
        wui_tk_keymap_free(&km);
    }
    assert(checked > 20u);
    for (wui_tk_command_id id = WUI_TK_COMMAND_FONT_LARGER;
         id < WUI_TK_COMMAND_APP_COUNT; id++) {
        const wui_tk_command *cmd =
            wui_tk_command_find(reg, WUI_TK_COMMAND_SCOPE_APP, id);
        assert(cmd && cmd->name && cmd->label && cmd->label[0]);
    }
}

static void scoped_binding_wins_test(void) {
    wui_tk_keymap km;
    wui_tk_keymap_init(&km);
    assert(wui_tk_keymap_apply_spec(&km, "ctrl+w = close_tab"));
    assert(wui_tk_keymap_apply_spec_scoped(&km, 2, "ctrl+w = settings"));

    wui_tk_input_key_event ev = {
        .key = WUI_TK_INPUT_KEY_NONE,
        .codepoint = 'w',
        .mods = WUI_TK_INPUT_MOD_CTRL,
    };
    assert(wui_tk_keymap_lookup_scoped(&km, &ev, 2) == WUI_TK_COMMAND_SETTINGS);
    assert(wui_tk_keymap_lookup_scoped(&km, &ev, 0) == WUI_TK_COMMAND_CLOSE_TAB);
    assert(wui_tk_keymap_lookup_scoped(&km, &ev, 5) == WUI_TK_COMMAND_CLOSE_TAB);

    assert(wui_tk_keymap_apply_spec_scoped(&km, 2, "ctrl+w = none"));
    assert(wui_tk_keymap_lookup_scoped(&km, &ev, 2) == WUI_TK_COMMAND_CLOSE_TAB);

    assert(wui_tk_keymap_apply_spec_scoped(&km, 2, "\xc3\xa9 = command_palette"));
    wui_tk_input_key_event e_acute = { .key = WUI_TK_INPUT_KEY_NONE, .codepoint = 0xe9u };
    assert(wui_tk_keymap_lookup_scoped(&km, &e_acute, 2) == WUI_TK_COMMAND_COMMAND_PALETTE);
    assert(wui_tk_keymap_lookup_scoped(&km, &e_acute, 0) == WUI_TK_COMMAND_NONE);
    wui_tk_keymap_free(&km);
}

static void widget_command_binding_test(void) {
    uint8_t two_scope = wui_tk_command_scope_new();
    uint8_t three_scope = wui_tk_command_scope_new();
    assert(two_scope && three_scope && two_scope != three_scope);
    wui_tk_command_registry two, three;
    wui_tk_command_registry_init(&two);
    wui_tk_command_registry_init(&three);
    wui_tk_command_id id_two =
        wui_tk_command_add(&two, two_scope, "widget_two", "Widget Two");
    wui_tk_command_id id_three =
        wui_tk_command_add(&three, three_scope, "widget_three", "Widget Three");
    assert(id_two >= WUI_TK_COMMAND_DYNAMIC_ID);
    assert(id_three >= WUI_TK_COMMAND_DYNAMIC_ID);
    assert(id_two != id_three);

    wui_tk_keymap km;
    wui_tk_keymap_init(&km);
    assert(wui_tk_keymap_apply_spec_registry(&km, &two, two_scope,
                                             "ctrl+j = widget_two"));
    assert(wui_tk_keymap_apply_spec_registry(&km, &three, three_scope,
                                             "ctrl+j = widget_three"));
    assert(!wui_tk_keymap_apply_spec_registry(&km, &three, two_scope,
                                              "ctrl+k = widget_two"));

    wui_tk_input_key_event ctrl_j = {
        .key = WUI_TK_INPUT_KEY_NONE,
        .codepoint = 'j',
        .mods = WUI_TK_INPUT_MOD_CTRL,
    };
    assert(wui_tk_keymap_lookup_scoped(&km, &ctrl_j, two_scope) == id_two);
    assert(wui_tk_keymap_lookup_scoped(&km, &ctrl_j, three_scope) == id_three);
    assert(wui_tk_keymap_lookup_scoped(&km, &ctrl_j, 0) == WUI_TK_COMMAND_NONE);

    char out[64];
    assert(wui_tk_keymap_format_action_chord_scoped(&km, id_two, two_scope,
                                                    out, sizeof(out)));
    assert(!strcmp(out, "Ctrl+J"));
    assert(!wui_tk_keymap_format_action_chord(&km, id_two, out, sizeof(out)));
    wui_tk_keymap_free(&km);
    wui_tk_command_registry_free(&two);
    wui_tk_command_registry_free(&three);
    wui_tk_command_scope_release(two_scope);
    wui_tk_command_scope_release(three_scope);
}

static void scope_new_test(void) {
    uint8_t scopes[WUI_TK_COMMAND_SCOPE_COUNT];
    size_t n = 0;
    for (;;) {
        uint8_t scope = wui_tk_command_scope_new();
        if (scope == WUI_TK_COMMAND_SCOPE_APP) {
            break;
        }
        assert(scope < WUI_TK_COMMAND_SCOPE_COUNT);
        for (size_t i = 0; i < n; i++) {
            assert(scopes[i] != scope);
        }
        assert(n < WUI_TK_COMMAND_SCOPE_COUNT - 1u);
        scopes[n++] = scope;
    }
    assert(n == WUI_TK_COMMAND_SCOPE_COUNT - 1u);

    wui_tk_command_registry a, b;
    wui_tk_command_registry_init(&a);
    wui_tk_command_registry_init(&b);
    wui_tk_command_id id_a = wui_tk_command_add(&a, scopes[0], "find", "Find");
    wui_tk_command_id id_b = wui_tk_command_add(&b, scopes[1], "save", "Save");
    assert(id_a != WUI_TK_COMMAND_NONE && id_b != WUI_TK_COMMAND_NONE);
    assert(id_a != id_b);
    wui_tk_command_registry_free(&a);
    wui_tk_command_registry_free(&b);

    wui_tk_command_registry c;
    wui_tk_command_registry_init(&c);
    assert(wui_tk_command_add(&c, 200, "x", "X") == WUI_TK_COMMAND_NONE);
    wui_tk_command_registry_free(&c);

    wui_tk_command_scope_release(WUI_TK_COMMAND_SCOPE_APP);
    assert(wui_tk_command_scope_new() == WUI_TK_COMMAND_SCOPE_APP);
    wui_tk_command_scope_release(scopes[3]);
    assert(wui_tk_command_scope_new() == scopes[3]);
    for (size_t i = 0; i < n; i++) {
        wui_tk_command_scope_release(scopes[i]);
    }
}

static void scope_owner_test(void) {
    wui_tk_command_registry a, b;
    wui_tk_command_registry_init(&a);
    wui_tk_command_registry_init(&b);
    assert(wui_tk_command_add(&a, 1, "find", "Find") == WUI_TK_COMMAND_NONE);

    uint8_t scope = wui_tk_command_scope_new();
    assert(scope != WUI_TK_COMMAND_SCOPE_APP);
    wui_tk_command_id id_a = wui_tk_command_add(&a, scope, "find", "Find");
    wui_tk_command_id id_b = wui_tk_command_add(&b, scope, "save", "Save");
    assert(id_a != WUI_TK_COMMAND_NONE);
    assert(id_b == WUI_TK_COMMAND_NONE);
    assert(wui_tk_command_add(&a, scope, "save", "Save") == id_a + 1u);

    wui_tk_command_registry_free(&a);
    assert(wui_tk_command_add(&b, scope, "save", "Save") != WUI_TK_COMMAND_NONE);

    wui_tk_command_registry_free(&b);
    wui_tk_command_scope_release(scope);
    assert(wui_tk_command_add(&b, scope, "save", "Save") == WUI_TK_COMMAND_NONE);
    wui_tk_command_registry_free(&b);
}

static void widget_scope_binds_app_command_test(void) {
    uint8_t scope = wui_tk_command_scope_new();
    assert(scope != WUI_TK_COMMAND_SCOPE_APP);
    wui_tk_command_registry own;
    wui_tk_command_registry_init(&own);
    wui_tk_command_id find = wui_tk_command_add(&own, scope, "find", "Find");
    wui_tk_command_id own_copy = wui_tk_command_add(&own, scope, "copy", "Copy Path");
    assert(find != WUI_TK_COMMAND_NONE && own_copy != WUI_TK_COMMAND_NONE);

    wui_tk_keymap km;
    wui_tk_keymap_init(&km);
    assert(wui_tk_keymap_apply_spec_registry(&km, &own, scope, "ctrl+w = close_tab"));
    assert(wui_tk_keymap_apply_spec_registry(&km, &own, scope, "ctrl+f = find"));
    assert(wui_tk_keymap_apply_spec_registry(&km, &own, scope, "ctrl+y = copy"));
    assert(!wui_tk_keymap_apply_spec_registry(&km, &own, scope, "ctrl+q = no_such"));

    wui_tk_input_key_event ctrl_w = { .codepoint = 'w', .mods = WUI_TK_INPUT_MOD_CTRL };
    wui_tk_input_key_event ctrl_f = { .codepoint = 'f', .mods = WUI_TK_INPUT_MOD_CTRL };
    wui_tk_input_key_event ctrl_y = { .codepoint = 'y', .mods = WUI_TK_INPUT_MOD_CTRL };
    assert(wui_tk_keymap_lookup_scoped(&km, &ctrl_w, scope) == WUI_TK_COMMAND_CLOSE_TAB);
    assert(wui_tk_keymap_lookup_scoped(&km, &ctrl_w, 0) == WUI_TK_COMMAND_NONE);
    assert(wui_tk_keymap_lookup_scoped(&km, &ctrl_f, scope) == find);
    assert(wui_tk_keymap_lookup_scoped(&km, &ctrl_y, scope) == own_copy);
    wui_tk_keymap_free(&km);
    wui_tk_command_registry_free(&own);
    wui_tk_command_scope_release(scope);
}

static void write_input_config(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    assert(f);
    fputs(text, f);
    assert(fclose(f) == 0);
}

static void temp_cfg_open(char path[PATH_MAX], const char *text) {
    int fd = wui_tk_test_temp_file(path, PATH_MAX, "wui-tk-input-config-XXXXXX");
    assert(fd >= 0 && close(fd) == 0);
    write_input_config(path, text);
    assert(setenv("WUI_TK_INPUT_CONFIG", path, 1) == 0);
    wui_tk_input_config_init(NULL);
}

static void temp_cfg_close(const char *path) {
    unlink(path);
    unsetenv("WUI_TK_INPUT_CONFIG");
}

static void fill_queue_keys(wui_tk_input_queue *q, int count) {
    wui_tk_input_event key_ev = {
        .kind = WUI_TK_INPUT_KIND_KEY,
        .key = { .key = WUI_TK_INPUT_KEY_RETURN, .action = WUI_TK_INPUT_PRESS },
    };
    for (int i = 0; i < count; i++) {
        assert(wui_tk_input_queue_add(q, &key_ev) == WUI_TK_INPUT_PUSH_OK);
    }
}

static void config_style_order_test(void) {
    char path[PATH_MAX];
    temp_cfg_open(path, "ctrl+alt+k = new_tab\nstyle = legacy\n");
    wui_tk_keymap km;
    wui_tk_keymap_init(&km);
    wui_tk_input_config_load(&km);
    wui_tk_input_key_event bound = {
        .codepoint = 'k', .mods = WUI_TK_INPUT_MOD_CTRL | WUI_TK_INPUT_MOD_ALT,
    };
    assert(wui_tk_keymap_lookup(&km, &bound) == WUI_TK_COMMAND_NEW_TAB);
    wui_tk_input_key_event ctrl_c = { .codepoint = 'c', .mods = WUI_TK_INPUT_MOD_CTRL };
    wui_tk_input_key_event plain_c = { .codepoint = 'c' };
    assert(wui_tk_keymap_lookup(&km, &ctrl_c) == WUI_TK_COMMAND_NONE);
    assert(wui_tk_keymap_lookup(&km, &plain_c) == WUI_TK_COMMAND_NONE);
    wui_tk_keymap_free(&km);
    temp_cfg_close(path);
}

static void config_reload_style_test(void) {
    char path[PATH_MAX];
    temp_cfg_open(path, "style = modern\n");

    wui_tk_keymap km;
    wui_tk_keymap_init(&km);
    /* macOS binds copy to Cmd+C for every style: the style only switches the
     * Linux chord between Ctrl+C and Ctrl+Shift+C, the platform preset wins. */
#ifdef __APPLE__
    wui_tk_input_key_event copy_chord = { .codepoint = 'c', .mods = WUI_TK_INPUT_MOD_SUPER };
#else
    wui_tk_input_key_event copy_chord = { .codepoint = 'c', .mods = WUI_TK_INPUT_MOD_CTRL };
#endif
    static const struct { const char *cfg; wui_tk_command_id want; } cases[] = {
        { "style = modern\n", WUI_TK_COMMAND_COPY },
#ifdef __APPLE__
        { "style = legacy\n", WUI_TK_COMMAND_COPY },
#else
        { "style = legacy\n", WUI_TK_COMMAND_NONE },
#endif
        { "clear\nstyle = modern\n", WUI_TK_COMMAND_NONE },
        { "style = legacy\nclear\n", WUI_TK_COMMAND_NONE },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        write_input_config(path, cases[i].cfg);
        wui_tk_input_config_load(&km);
        assert(wui_tk_keymap_lookup(&km, &copy_chord) == cases[i].want);
    }

    wui_tk_keymap_free(&km);
    temp_cfg_close(path);
}

static void config_reload_keeps_widget_scope_test(void) {
    char path[PATH_MAX];
    temp_cfg_open(path, "ctrl+k = new_tab\n");

    uint8_t scope = wui_tk_command_scope_new();
    assert(scope != WUI_TK_COMMAND_SCOPE_APP);
    wui_tk_command_registry own;
    wui_tk_command_registry_init(&own);
    wui_tk_command_id find = wui_tk_command_add(&own, scope, "find", "Find");
    wui_tk_keymap km;
    wui_tk_keymap_init(&km);
    wui_tk_input_config_load(&km);
    assert(wui_tk_keymap_apply_spec_registry(&km, &own, scope, "ctrl+f = find"));

    wui_tk_input_key_event ctrl_f = { .codepoint = 'f', .mods = WUI_TK_INPUT_MOD_CTRL };
    wui_tk_input_key_event ctrl_j = { .codepoint = 'j', .mods = WUI_TK_INPUT_MOD_CTRL };
    wui_tk_input_key_event ctrl_k = { .codepoint = 'k', .mods = WUI_TK_INPUT_MOD_CTRL };
    wui_tk_input_key_event ctrl_c = { .codepoint = 'c', .mods = WUI_TK_INPUT_MOD_CTRL };
    assert(wui_tk_keymap_lookup(&km, &ctrl_k) == WUI_TK_COMMAND_NEW_TAB);

    write_input_config(path, "style = legacy\nctrl+j = new_tab\n");
    wui_tk_input_config_load(&km);
    assert(wui_tk_keymap_lookup_scoped(&km, &ctrl_f, scope) == find);
    assert(wui_tk_keymap_lookup(&km, &ctrl_f) == WUI_TK_COMMAND_NONE);
    assert(wui_tk_keymap_lookup(&km, &ctrl_j) == WUI_TK_COMMAND_NEW_TAB);
    assert(wui_tk_keymap_lookup(&km, &ctrl_k) == WUI_TK_COMMAND_NONE);
    assert(wui_tk_keymap_lookup(&km, &ctrl_c) == WUI_TK_COMMAND_NONE);

    size_t n = km.n;
    wui_tk_input_config_load(&km);
    assert(km.n == n);
    assert(wui_tk_keymap_lookup_scoped(&km, &ctrl_f, scope) == find);

    wui_tk_keymap_free(&km);
    wui_tk_command_registry_free(&own);
    wui_tk_command_scope_release(scope);
    temp_cfg_close(path);
}

static void clear_scope_test(void) {
    wui_tk_keymap km;
    wui_tk_keymap_init(&km);
    assert(wui_tk_keymap_apply_spec(&km, "ctrl+w = close_tab"));
    assert(wui_tk_keymap_apply_spec_scoped(&km, 6, "ctrl+e = settings"));
    assert(wui_tk_keymap_apply_spec_scoped(&km, 7, "ctrl+e = command_palette"));
    wui_tk_input_key_event ctrl_w = { .codepoint = 'w', .mods = WUI_TK_INPUT_MOD_CTRL };
    wui_tk_input_key_event ctrl_e = { .codepoint = 'e', .mods = WUI_TK_INPUT_MOD_CTRL };

    wui_tk_keymap_clear_scope(&km, 6);
    assert(wui_tk_keymap_lookup_scoped(&km, &ctrl_e, 6) == WUI_TK_COMMAND_NONE);
    assert(wui_tk_keymap_lookup_scoped(&km, &ctrl_e, 7) == WUI_TK_COMMAND_COMMAND_PALETTE);
    assert(wui_tk_keymap_lookup_scoped(&km, &ctrl_w, 6) == WUI_TK_COMMAND_CLOSE_TAB);

    assert(wui_tk_keymap_apply_spec_scoped(&km, 7, "clear"));
    assert(wui_tk_keymap_lookup_scoped(&km, &ctrl_e, 7) == WUI_TK_COMMAND_NONE);
    assert(wui_tk_keymap_lookup(&km, &ctrl_w) == WUI_TK_COMMAND_CLOSE_TAB);

    assert(wui_tk_keymap_apply_spec_scoped(&km, 7, "ctrl+e = command_palette"));
    assert(wui_tk_keymap_apply_spec(&km, "clear"));
    assert(wui_tk_keymap_lookup(&km, &ctrl_w) == WUI_TK_COMMAND_NONE);
    assert(wui_tk_keymap_lookup_scoped(&km, &ctrl_e, 7) == WUI_TK_COMMAND_COMMAND_PALETTE);

    char path[PATH_MAX];
    temp_cfg_open(path, "clear\nctrl+k = new_tab\n");
    wui_tk_input_config_load(&km);
    wui_tk_input_key_event ctrl_k = { .codepoint = 'k', .mods = WUI_TK_INPUT_MOD_CTRL };
    wui_tk_input_key_event ctrl_shift_c = {
        .codepoint = 'c', .mods = WUI_TK_INPUT_MOD_CTRL | WUI_TK_INPUT_MOD_SHIFT,
    };
    assert(wui_tk_keymap_lookup(&km, &ctrl_shift_c) == WUI_TK_COMMAND_NONE);
    assert(wui_tk_keymap_lookup(&km, &ctrl_k) == WUI_TK_COMMAND_NEW_TAB);
    assert(wui_tk_keymap_lookup_scoped(&km, &ctrl_e, 7) == WUI_TK_COMMAND_COMMAND_PALETTE);

    wui_tk_keymap_free(&km);
    temp_cfg_close(path);
}

static void expect_separate_scrolls(wui_tk_input_event a, wui_tk_input_event b) {
    wui_tk_input_queue q = {0};
    assert(wui_tk_input_queue_add(&q, &a) == WUI_TK_INPUT_PUSH_OK);
    assert(wui_tk_input_queue_add(&q, &b) == WUI_TK_INPUT_PUSH_OK);
    wui_tk_input_event out;
    assert(wui_tk_input_queue_take(&q, &out) && out.mouse.scroll_x == a.mouse.scroll_x);
    assert(wui_tk_input_queue_take(&q, &out) && out.mouse.scroll_x == b.mouse.scroll_x);
    assert(!wui_tk_input_queue_take(&q, &out));
}

static void scroll_queue_test(void) {
    wui_tk_input_event a = {
        .kind = WUI_TK_INPUT_KIND_MOUSE,
        .mouse = {
            .kind = WUI_TK_PTR_SCROLL, .button = WUI_TK_POINTER_WHEEL_DOWN,
            .scroll_is_distance = true, .scroll_x = 0.125f, .scroll_y = -0.5f,
            .scroll_delta = -0.5f, .mods = WUI_TK_INPUT_MOD_SHIFT,
        },
    };
    wui_tk_input_queue q = {0};
    assert(wui_tk_input_queue_add(&q, &a) == WUI_TK_INPUT_PUSH_OK);
    assert(wui_tk_input_queue_add(&q, &a) == WUI_TK_INPUT_PUSH_OK);
    assert(q.tail == 1u);
    wui_tk_input_event out;
    assert(wui_tk_input_queue_take(&q, &out));
    assert(out.mouse.scroll_x == 0.25f && out.mouse.scroll_y == -1.0f);
    assert(out.mouse.scroll_delta == -1.0f && out.mouse.scroll_is_distance);

    wui_tk_input_event b = a;
    b.mouse.scroll_x = -0.125f;
    expect_separate_scrolls(a, b);
    b.mouse.scroll_x = 0;
    expect_separate_scrolls(a, b);
    b = a;
    b.mouse.pos.x++;
    expect_separate_scrolls(a, b);
    b = a;
    b.mouse.mods = 0;
    expect_separate_scrolls(a, b);
    b = a;
    b.mouse.device = WUI_TK_POINTER_DEVICE_TOUCH;
    expect_separate_scrolls(a, b);
    b = a;
    b.mouse.popup = 1;
    expect_separate_scrolls(a, b);
    b = a;
    b.mouse.scroll_is_distance = false;
    expect_separate_scrolls(a, b);
    a = b;
    b.mouse.notches = true;
    expect_separate_scrolls(a, b);
    b = a;
    b.mouse.scroll_x = b.mouse.scroll_y = 0;
    expect_separate_scrolls(a, b);
    b.mouse.scroll_delta = 0;
    expect_separate_scrolls(b, b);

    b.mouse.scroll_lines = INT_MIN;
    assert(wui_tk_input_queue_add(&q, &b) == WUI_TK_INPUT_PUSH_OK);
    assert(wui_tk_input_queue_add(&q, &b) == WUI_TK_INPUT_PUSH_OK);
    assert(wui_tk_input_queue_take(&q, &out));
    assert(out.mouse.scroll_lines == -WUI_TK_INPUT_SCROLL_MAX_LINES);
    assert(!wui_tk_input_queue_take(&q, &out));
}

int main(void) {
    scroll_queue_test();
    command_registry_test();
    default_chord_table_test();
    scoped_binding_wins_test();
    widget_command_binding_test();
    scope_new_test();
    scope_owner_test();
    widget_scope_binds_app_command_test();
    keymap_match_test();
    zero_modifier_binding_test();
    wide_codepoint_binding_test();
    keymap_grows_test();
    config_style_order_test();
    config_reload_style_test();
    config_reload_keeps_widget_scope_test();
    clear_scope_test();

    static const wui_tk_shortcut_policy lin = {
        .accel = WUI_TK_INPUT_MOD_CTRL | WUI_TK_INPUT_MOD_SHIFT,
        .zoom = WUI_TK_INPUT_MOD_CTRL | WUI_TK_INPUT_MOD_SHIFT,
    };
    static const wui_tk_shortcut_policy mac = {
        .accel = WUI_TK_INPUT_MOD_SUPER,
        .accel_alt = WUI_TK_INPUT_MOD_CTRL | WUI_TK_INPUT_MOD_SHIFT,
        .zoom = WUI_TK_INPUT_MOD_SUPER | WUI_TK_INPUT_MOD_SHIFT,
    };
    unsigned ctrl_shift = WUI_TK_INPUT_MOD_CTRL | WUI_TK_INPUT_MOD_SHIFT;

    assert(SC(&lin, .codepoint = 'c', .mods = ctrl_shift) == WUI_TK_COMMAND_COPY);
    assert(SC(&mac, .codepoint = 'c', .mods = WUI_TK_INPUT_MOD_SUPER) == WUI_TK_COMMAND_COPY);
    assert(SC(&mac, .codepoint = 'c', .mods = ctrl_shift) == WUI_TK_COMMAND_COPY);

    assert(SC(&lin, .codepoint = 'c', .mods = WUI_TK_INPUT_MOD_CTRL) == WUI_TK_COMMAND_NONE);
    assert(SC(&lin, .codepoint = 'c', .mods = WUI_TK_INPUT_MOD_SUPER) == WUI_TK_COMMAND_NONE);

    assert(SC(&lin, .codepoint = 'v', .mods = ctrl_shift | WUI_TK_INPUT_MOD_CAPS) ==
           WUI_TK_COMMAND_PASTE);
    assert(SC(&lin, .key = WUI_TK_INPUT_KEY_INSERT, .mods = WUI_TK_INPUT_MOD_SHIFT) ==
           WUI_TK_COMMAND_PASTE);
    assert(SC(&lin, .key = WUI_TK_INPUT_KEY_PAGE_UP, .mods = WUI_TK_INPUT_MOD_SHIFT) ==
           WUI_TK_COMMAND_SCROLL_UP);
    assert(SC(&lin, .key = WUI_TK_INPUT_KEY_PAGE_DOWN, .mods = WUI_TK_INPUT_MOD_SHIFT) ==
           WUI_TK_COMMAND_SCROLL_DOWN);

#ifdef __APPLE__
    assert(SC(&mac, .codepoint = '=', .mods = WUI_TK_INPUT_MOD_SUPER | WUI_TK_INPUT_MOD_SHIFT) ==
           WUI_TK_COMMAND_FONT_LARGER);
#else
    assert(SC(&lin, .codepoint = '=', .mods = WUI_TK_INPUT_MOD_CTRL) ==
           WUI_TK_COMMAND_FONT_LARGER);
#endif
    assert(SC(&lin, .keypad = WUI_TK_INPUT_KEY_KP_ADD, .mods = ctrl_shift) ==
           WUI_TK_COMMAND_FONT_LARGER);
#ifdef __APPLE__
    assert(SC(&mac, .codepoint = '-', .mods = WUI_TK_INPUT_MOD_SUPER | WUI_TK_INPUT_MOD_SHIFT) ==
           WUI_TK_COMMAND_FONT_SMALLER);
#else
    assert(SC(&lin, .codepoint = '-', .mods = WUI_TK_INPUT_MOD_CTRL) ==
           WUI_TK_COMMAND_FONT_SMALLER);
    assert(SC(&lin, .codepoint = '=', .shifted = '+', .base = '=',
              .mods = ctrl_shift) == WUI_TK_COMMAND_NONE);
    /* An ASCII label skips the US-position fallback so keys such as Turkish Q
     * '*' do not match Ctrl+'-'. A non-ASCII label keeps the fallback. */
    assert(SC(&lin, .codepoint = '*', .shifted = '?', .base = '-',
              .mods = WUI_TK_INPUT_MOD_CTRL) == WUI_TK_COMMAND_NONE);
    assert(SC(&lin, .codepoint = 0x441u, .base = 'c',
              .mods = ctrl_shift) == WUI_TK_COMMAND_COPY);
#endif
#ifdef __APPLE__
    assert(SC(&mac, .codepoint = '4', .shifted = '+', .base = '4',
              .mods = WUI_TK_INPUT_MOD_SUPER) == WUI_TK_COMMAND_TAB_4);
#else
    assert(SC(&lin, .codepoint = '4', .shifted = '+', .base = '4',
              .mods = ctrl_shift) == WUI_TK_COMMAND_TAB_4);
#endif

#ifdef __APPLE__
    assert(SC(&mac, .key = WUI_TK_INPUT_KEY_BACKSPACE, .mods = WUI_TK_INPUT_MOD_SUPER) ==
           WUI_TK_COMMAND_KILL_LINE);
    assert(SC(&mac, .codepoint = 'p',
              .mods = WUI_TK_INPUT_MOD_SUPER | WUI_TK_INPUT_MOD_SHIFT) ==
           WUI_TK_COMMAND_COMMAND_PALETTE);
#else
    assert(SC(&lin, .codepoint = 'p', .mods = ctrl_shift) ==
           WUI_TK_COMMAND_COMMAND_PALETTE);
#endif

    {
        wui_tk_keybind_style style = WUI_TK_KEYBIND_MODERN;
        assert(wui_tk_input_parse_keybind_style("Legacy", &style) && style == WUI_TK_KEYBIND_LEGACY);
        assert(wui_tk_input_parse_keybind_style("modern", &style) && style == WUI_TK_KEYBIND_MODERN);
        assert(!wui_tk_input_parse_keybind_style("classic", &style) && style == WUI_TK_KEYBIND_MODERN);
    }

#ifndef __APPLE__
    {
        wui_tk_keymap modern, legacy;
        wui_tk_keymap_defaults(&modern, &lin, WUI_TK_KEYBIND_MODERN);
        wui_tk_keymap_defaults(&legacy, &lin, WUI_TK_KEYBIND_LEGACY);
        wui_tk_input_key_event ctrl_c = { .codepoint = 'c', .mods = WUI_TK_INPUT_MOD_CTRL };
        wui_tk_input_key_event ctrl_v = { .codepoint = 'v', .mods = WUI_TK_INPUT_MOD_CTRL };
        wui_tk_input_key_event ctrl_shift_c = { .codepoint = 'c', .mods = ctrl_shift };
        wui_tk_input_key_event ctrl_t = { .codepoint = 't', .mods = WUI_TK_INPUT_MOD_CTRL };
        wui_tk_input_key_event ctrl_shift_t = { .codepoint = 't', .mods = ctrl_shift };
        assert(wui_tk_keymap_lookup(&modern, &ctrl_c) == WUI_TK_COMMAND_COPY);
        assert(wui_tk_keymap_lookup(&modern, &ctrl_v) == WUI_TK_COMMAND_PASTE);
        assert(wui_tk_keymap_lookup(&legacy, &ctrl_c) == WUI_TK_COMMAND_NONE);
        assert(wui_tk_keymap_lookup(&legacy, &ctrl_v) == WUI_TK_COMMAND_NONE);
        assert(wui_tk_keymap_lookup(&modern, &ctrl_shift_c) == WUI_TK_COMMAND_COPY);
        assert(wui_tk_keymap_lookup(&legacy, &ctrl_shift_c) == WUI_TK_COMMAND_COPY);
        assert(wui_tk_keymap_lookup(&modern, &ctrl_t) == WUI_TK_COMMAND_NONE);
        assert(wui_tk_keymap_lookup(&legacy, &ctrl_t) == WUI_TK_COMMAND_NONE);
        assert(wui_tk_keymap_lookup(&modern, &ctrl_shift_t) == WUI_TK_COMMAND_NEW_TAB);
        assert(wui_tk_keymap_lookup(&legacy, &ctrl_shift_t) == WUI_TK_COMMAND_NEW_TAB);
        wui_tk_input_key_event plain_c = { .codepoint = 'c' };
        wui_tk_input_key_event plain_v = { .codepoint = 'v' };
        assert(wui_tk_keymap_lookup(&modern, &plain_c) == WUI_TK_COMMAND_NONE);
        assert(wui_tk_keymap_lookup(&legacy, &plain_c) == WUI_TK_COMMAND_NONE);
        assert(wui_tk_keymap_lookup(&legacy, &plain_v) == WUI_TK_COMMAND_NONE);
        wui_tk_keymap_free(&modern);
        wui_tk_keymap_free(&legacy);
    }
#endif

    {
        wui_tk_input_queue q = {0};
        char big[9000];
        memset(big, 'x', sizeof(big));
        for (size_t i = 0; i < sizeof(big); i += 97u) {
            big[i] = (char)('a' + (i % 26u));
        }

        assert(wui_tk_input_queue_push_paste(&q, big, sizeof(big)) == sizeof(big));
        size_t got = 0;
        wui_tk_input_event pev;
        while (wui_tk_input_queue_take(&q, &pev)) {
            assert(pev.kind == WUI_TK_INPUT_KIND_PASTE);
            assert(pev.paste.len == sizeof(big));
            assert(!memcmp(pev.paste.data, big + got, pev.paste.len));
            got += pev.paste.len;
            wui_tk_input_event_release(&pev);
        }
        assert(got == sizeof(big));

        fill_queue_keys(&q, WUI_TK_INPUT_QUEUE_SIZE - 1);
        assert(wui_tk_input_queue_push_paste(&q, big, sizeof(big)) == 0u);

        wui_tk_input_event dev;
        int pasted = 0;
        while (wui_tk_input_queue_take(&q, &dev)) {
            if (dev.kind == WUI_TK_INPUT_KIND_PASTE) {
                pasted++;
            }
            wui_tk_input_event_release(&dev);
        }
        assert(pasted == 0);
        assert(q.head == q.tail);
    }

    {
        wui_tk_input_queue q = {0};
        wui_tk_input_event down = {
            .kind = WUI_TK_INPUT_KIND_MOUSE,
            .mouse = {
                .kind = WUI_TK_PTR_SCROLL,
                .button = WUI_TK_POINTER_WHEEL_DOWN,
                .scroll_lines = -1,
            },
        };
        wui_tk_input_event right = {
            .kind = WUI_TK_INPUT_KIND_MOUSE,
            .mouse = {
                .kind = WUI_TK_PTR_SCROLL,
                .button = WUI_TK_POINTER_WHEEL_RIGHT,
                .scroll_lines = 1,
            },
        };
        assert(wui_tk_input_queue_add(&q, &down) == WUI_TK_INPUT_PUSH_OK);
        assert(wui_tk_input_queue_add(&q, &down) == WUI_TK_INPUT_PUSH_OK);
        assert(wui_tk_input_queue_add(&q, &right) == WUI_TK_INPUT_PUSH_OK);
        assert(wui_tk_input_queue_add(&q, &down) == WUI_TK_INPUT_PUSH_OK);
        wui_tk_input_event ev;
        assert(wui_tk_input_queue_take(&q, &ev));
        assert(ev.mouse.button == WUI_TK_POINTER_WHEEL_DOWN && ev.mouse.scroll_lines == -2);
        assert(wui_tk_input_queue_take(&q, &ev));
        assert(ev.mouse.button == WUI_TK_POINTER_WHEEL_RIGHT && ev.mouse.scroll_lines == 1);
        assert(wui_tk_input_queue_take(&q, &ev));
        assert(ev.mouse.button == WUI_TK_POINTER_WHEEL_DOWN && ev.mouse.scroll_lines == -1);
        assert(!wui_tk_input_queue_take(&q, &ev));
    }

    {
        wui_tk_input_queue q = {0};
        wui_tk_input_event key_ev = {
            .kind = WUI_TK_INPUT_KIND_KEY,
            .key = { .key = WUI_TK_INPUT_KEY_RETURN, .action = WUI_TK_INPUT_PRESS },
        };
        wui_tk_input_event mot_ev = {
            .kind = WUI_TK_INPUT_KIND_MOUSE,
            .mouse = { .kind = WUI_TK_PTR_MOTION, .button = 3 },
        };

        fill_queue_keys(&q, WUI_TK_INPUT_QUEUE_SIZE - 1);
        assert(wui_tk_input_queue_add(&q, &key_ev) == WUI_TK_INPUT_PUSH_DROPPED);
        assert(wui_tk_input_queue_add(&q, &mot_ev) == WUI_TK_INPUT_PUSH_DROPPED);

        wui_tk_input_queue_reset(&q);
        mot_ev.mouse.pos.x = 42;
        assert(wui_tk_input_queue_add(&q, &mot_ev) == WUI_TK_INPUT_PUSH_OK);
        fill_queue_keys(&q, WUI_TK_INPUT_QUEUE_SIZE - 2);
        assert(wui_tk_input_queue_add(&q, &key_ev) == WUI_TK_INPUT_PUSH_EVICTED_MOTION);
        wui_tk_input_event first;
        assert(wui_tk_input_queue_take(&q, &first));
        assert(first.kind == WUI_TK_INPUT_KIND_KEY);

        wui_tk_input_queue_reset(&q);
        char paste[5000];
        memset(paste, 'p', sizeof(paste));
        assert(wui_tk_input_queue_push_paste(&q, paste, sizeof(paste)) == sizeof(paste));
        wui_tk_input_queue_reset(&q);
        assert(q.head == q.tail);
    }

    {
        wui_tk_input_queue q = {0};
        char *text = malloc(WUI_TK_TEXT_LIMIT_INPUT);
        assert(text);
        memset(text, 'p', WUI_TK_TEXT_LIMIT_INPUT);
        assert(wui_tk_input_queue_push_paste(&q, text, SIZE_MAX) == 0u);
        assert(wui_tk_input_queue_push_paste(&q, text, WUI_TK_TEXT_LIMIT_INPUT) == WUI_TK_TEXT_LIMIT_INPUT);
        assert(wui_tk_input_queue_push_paste(&q, "x", 1) == 0u);
        wui_tk_input_event ev;
        assert(wui_tk_input_queue_take(&q, &ev));
        assert(ev.paste.len == WUI_TK_TEXT_LIMIT_INPUT);
        assert(!memcmp(ev.paste.data, text, WUI_TK_TEXT_LIMIT_INPUT));
        wui_tk_input_event_release(&ev);
        assert(wui_tk_input_queue_push_paste(&q, "x", 1) == 1u);
        wui_tk_input_queue_reset(&q);
        assert(wui_tk_input_queue_push_paste(&q, text, WUI_TK_TEXT_LIMIT_INPUT) == WUI_TK_TEXT_LIMIT_INPUT);
        wui_tk_input_queue_reset(&q);
        free(text);
    }

    {
        static const struct {
            unsigned mods;
            uint32_t cp;
            wui_tk_key key;
            const char *want;
        } fmt_cases[] = {
            { WUI_TK_INPUT_MOD_CTRL, 'c', WUI_TK_INPUT_KEY_NONE, "Ctrl+C" },
            { WUI_TK_INPUT_MOD_CTRL | WUI_TK_INPUT_MOD_SHIFT, 'c', WUI_TK_INPUT_KEY_NONE, "Ctrl+Shift+C" },
            { WUI_TK_INPUT_MOD_SHIFT, 0u, WUI_TK_INPUT_KEY_INSERT, "Shift+Insert" },
            { WUI_TK_INPUT_MOD_HYPER, 'k', WUI_TK_INPUT_KEY_NONE, "Hyper+K" },
        };
        char sc[64];
        for (size_t i = 0; i < sizeof(fmt_cases) / sizeof(fmt_cases[0]); i++) {
            assert(wui_tk_input_format_chord(
                fmt_cases[i].mods, fmt_cases[i].cp, fmt_cases[i].key, sc, sizeof(sc)));
            assert(!strcmp(sc, fmt_cases[i].want));
        }

        wui_tk_keymap km;
        wui_tk_keymap_init(&km);
        wui_tk_keymap_defaults(&km, &wui_tk_platform_shortcuts, WUI_TK_KEYBIND_MODERN);
        assert(wui_tk_keymap_format_action_chord(&km, WUI_TK_COMMAND_COPY, sc, sizeof(sc)));
        assert(!strcmp(sc, "Ctrl+C") || !strcmp(sc, "Cmd+C"));

        assert(wui_tk_keymap_format_action_chord(&km, WUI_TK_COMMAND_PASTE, sc, sizeof(sc)));
        assert(!strcmp(sc, "Ctrl+V") || !strcmp(sc, "Cmd+V"));
        wui_tk_keymap_free(&km);
    }

    {
        wui_tk_input_keyboard_state keyboard = {0};
        wui_tk_input_key_event key = { .key = WUI_TK_INPUT_KEY_LEFT, .action = WUI_TK_INPUT_PRESS };
        wui_tk_input_keyboard_update(&keyboard, &key);
        assert(wui_tk_input_keyboard_key_down(&keyboard, WUI_TK_INPUT_KEY_LEFT));
        key.action = WUI_TK_INPUT_RELEASE;
        wui_tk_input_keyboard_update(&keyboard, &key);
        assert(!wui_tk_input_keyboard_key_down(&keyboard, WUI_TK_INPUT_KEY_LEFT));
        key.action = WUI_TK_INPUT_PRESS;
        wui_tk_input_keyboard_update(&keyboard, &key);
        wui_tk_input_keyboard_reset(&keyboard);
        assert(!wui_tk_input_keyboard_key_down(&keyboard, WUI_TK_INPUT_KEY_LEFT));
    }

    {
        wui_tk_input_queue queue = {0};
        const char uris[] = "file:///tmp/a%20b.txt\r\n";
        assert(wui_tk_input_queue_push_drop_files(&queue, uris, sizeof(uris) - 1u,
                                                  wui_tk_vec2i_make(3, 4)) == sizeof(uris) - 1u);
        wui_tk_input_event event;
        assert(wui_tk_input_queue_take(&queue, &event));
        assert(event.kind == WUI_TK_INPUT_KIND_DROP_FILES);
        assert(event.drop.len == sizeof(uris) - 1u);
        assert(!memcmp(event.drop.data, uris, event.drop.len));
        wui_tk_input_event_release(&event);
        assert(!wui_tk_input_queue_take(&queue, &event));
        char text[100];
        memset(text, 'x', sizeof(text));
        wui_tk_input_queue_push_text(&queue, text, sizeof(text), WUI_TK_INPUT_TEXT_KEY);
        size_t n = 0;
        while (wui_tk_input_queue_take(&queue, &event)) {
            assert(event.kind == WUI_TK_INPUT_KIND_TEXT &&
                   event.text.source == WUI_TK_INPUT_TEXT_KEY);
            assert(!memcmp(event.text.utf8, text + n, event.text.len));
            n += event.text.len;
        }
        assert(n == sizeof(text));
    }

    {
        wui_tk_input_queue queue = {0};
        fill_queue_keys(&queue, WUI_TK_INPUT_QUEUE_SIZE - 1);
        char text[100];
        memset(text, 'x', sizeof(text));
        assert(wui_tk_input_queue_push_text(&queue, text, sizeof(text),
                                            WUI_TK_INPUT_TEXT_COMMIT) == 0u);
        wui_tk_input_event event;
        assert(wui_tk_input_queue_take(&queue, &event));
        assert(wui_tk_input_queue_push_text(&queue, text, sizeof(text),
                                            WUI_TK_INPUT_TEXT_COMMIT) == 48u);
        size_t received = 0;
        while (wui_tk_input_queue_take(&queue, &event)) {
            if (event.kind == WUI_TK_INPUT_KIND_TEXT) {
                received += event.text.len;
            }
            wui_tk_input_event_release(&event);
        }
        assert(received == 48u);
    }

    {
        /* DROP and IME payloads are tracked in q.text_bytes and enforce WUI_TK_TEXT_LIMIT_INPUT. */
        wui_tk_input_queue q = {0};
        char *buf = malloc(WUI_TK_TEXT_LIMIT_INPUT);
        assert(buf);
        memset(buf, 'd', WUI_TK_TEXT_LIMIT_INPUT);
        assert(wui_tk_input_queue_push_drop(&q, "application/octet-stream", buf,
                                            WUI_TK_TEXT_LIMIT_INPUT,
                                            wui_tk_vec2i_make(1, 2)) == WUI_TK_TEXT_LIMIT_INPUT);
        assert(q.text_bytes == WUI_TK_TEXT_LIMIT_INPUT);
        assert(wui_tk_input_queue_push_ime(&q, "x", 1u, 0, 1, 1u, false) == 0u);
        wui_tk_input_event ev;
        assert(wui_tk_input_queue_take(&q, &ev));
        assert(ev.kind == WUI_TK_INPUT_KIND_DROP && q.text_bytes == 0u);
        wui_tk_input_event_release(&ev);

        assert(wui_tk_input_queue_push_ime(&q, buf, WUI_TK_TEXT_LIMIT_INPUT, 0, 1, 2u, true) ==
               WUI_TK_TEXT_LIMIT_INPUT);
        assert(q.text_bytes == WUI_TK_TEXT_LIMIT_INPUT);
        assert(wui_tk_input_queue_push_paste(&q, "x", 1u) == 0u);
        wui_tk_input_queue_reset(&q);
        assert(q.text_bytes == 0u);
        free(buf);

        /* Invalid codepoints > 0x10FFFF cannot alias scope bits in keymap lookup. */
        wui_tk_keymap km;
        wui_tk_keymap_init(&km);
        assert(wui_tk_keymap_apply_spec(&km, "ctrl+c=copy"));
        wui_tk_input_key_event bad_cp = {
            .mods = WUI_TK_INPUT_MOD_CTRL,
            .codepoint = 0x200000u | (uint32_t)'c',
        };
        assert(wui_tk_keymap_lookup(&km, &bad_cp) == WUI_TK_COMMAND_NONE);
        /* Unbinding the last binding avoids out-of-bounds memmove. */
        assert(wui_tk_keymap_apply_spec(&km, "ctrl+c=none"));
        wui_tk_keymap_free(&km);

        /* Overlong WUI_TK_INPUT_CONFIG does not leave a stale config path active. */
        char overlong[5000];
        memset(overlong, 'a', sizeof(overlong) - 1u);
        overlong[sizeof(overlong) - 1u] = '\0';
        assert(setenv("WUI_TK_INPUT_CONFIG", overlong, 1) == 0);
        wui_tk_input_config_init(NULL);
        unsetenv("WUI_TK_INPUT_CONFIG");
    }

    puts("PASS: input queues, keyboard state, and shortcuts");
    return 0;
}
