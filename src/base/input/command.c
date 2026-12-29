/* Command registry and widget command scope allocation for wui_tk. */

#include "wui_tk/input.h"

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#else
#  include <pthread.h>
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

/* The app commands. The order of the rows does not matter. */
static const wui_tk_command g_app_commands[] = {
    {WUI_TK_COMMAND_FONT_LARGER,     "font_larger",     "Zoom In",             0},
    {WUI_TK_COMMAND_FONT_SMALLER,    "font_smaller",    "Zoom Out",            0},
    {WUI_TK_COMMAND_COPY,            "copy",            "Copy",                0},
    {WUI_TK_COMMAND_PASTE,           "paste",           "Paste",               0},
    {WUI_TK_COMMAND_SELECT_ALL,      "select_all",      "Select All",          0},
    {WUI_TK_COMMAND_SCROLL_UP,       "scroll_up",       "Scroll Up",           0},
    {WUI_TK_COMMAND_SCROLL_DOWN,     "scroll_down",     "Scroll Down",         0},
    {WUI_TK_COMMAND_NEW_TAB,         "new_tab",         "New Tab",             0},
    {WUI_TK_COMMAND_CLOSE_TAB,       "close_tab",       "Close Tab",           0},
    {WUI_TK_COMMAND_NEXT_TAB,        "next_tab",        "Next Tab",            0},
    {WUI_TK_COMMAND_PREV_TAB,        "prev_tab",        "Previous Tab",        0},
    {WUI_TK_COMMAND_LAST_TAB,        "last_tab",        "Last Tab",            0},
    {WUI_TK_COMMAND_TAB_1,           "tab_1",           "Tab 1",               0},
    {WUI_TK_COMMAND_TAB_2,           "tab_2",           "Tab 2",               0},
    {WUI_TK_COMMAND_TAB_3,           "tab_3",           "Tab 3",               0},
    {WUI_TK_COMMAND_TAB_4,           "tab_4",           "Tab 4",               0},
    {WUI_TK_COMMAND_TAB_5,           "tab_5",           "Tab 5",               0},
    {WUI_TK_COMMAND_TAB_6,           "tab_6",           "Tab 6",               0},
    {WUI_TK_COMMAND_TAB_7,           "tab_7",           "Tab 7",               0},
    {WUI_TK_COMMAND_TAB_8,           "tab_8",           "Tab 8",               0},
    {WUI_TK_COMMAND_KILL_LINE,       "kill_line",       "Kill Line",           0},
    {WUI_TK_COMMAND_UNDO,            "undo",            "Undo",                0},
    {WUI_TK_COMMAND_REDO,            "redo",            "Redo",                0},
    {WUI_TK_COMMAND_CUT,             "cut",             "Cut",                 0},
    {WUI_TK_COMMAND_COMMAND_PALETTE, "command_palette", "Command Palette",     0},
    {WUI_TK_COMMAND_DEBUG_OVERLAY,   "debug_overlay",   "Toggle Debug Overlay", 0},
    {WUI_TK_COMMAND_SETTINGS,        "settings",        "Settings",            0},
    {WUI_TK_COMMAND_FOCUS_TABS,      "focus_tabs",      "Focus Tabs",          0},
};
WUI_TK_STATIC_ASSERT(sizeof g_app_commands / sizeof g_app_commands[0] ==
                     WUI_TK_COMMAND_APP_COUNT - 1,
                     "each app command ID needs one row in g_app_commands");

static uint32_t g_scopes_used = 1u;
static const wui_tk_command_registry *g_scope_registry[WUI_TK_COMMAND_SCOPE_COUNT];
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_SCOPE_COUNT <= 32,
                     "the scope set needs one bit per scope");

void wui_tk_command_registry_init(wui_tk_command_registry *reg) {
    if (reg) {
        *reg = (wui_tk_command_registry){0};
    }
}

void wui_tk_command_registry_free(wui_tk_command_registry *reg) {
    if (!reg) {
        return;
    }
    for (unsigned scope = 1; scope < WUI_TK_COMMAND_SCOPE_COUNT; scope++) {
        if (g_scope_registry[scope] == reg) {
            g_scope_registry[scope] = NULL;
        }
    }
    free(reg->cmds);
    *reg = (wui_tk_command_registry){0};
}

static wui_tk_command *registry_slot(
    wui_tk_command_registry *reg,
    uint8_t scope,
    wui_tk_command_id id) {
    for (size_t i = 0; i < reg->n; i++) {
        if (reg->cmds[i].scope == scope && reg->cmds[i].id == id) {
            return &reg->cmds[i];
        }
    }
    return NULL;
}

static bool registry_add_at(
    wui_tk_command_registry *reg,
    uint8_t scope,
    wui_tk_command_id id,
    const char *name,
    const char *label) {
    if (!reg || !name || scope >= WUI_TK_COMMAND_SCOPE_COUNT ||
        id == WUI_TK_COMMAND_NONE) {
        return false;
    }
    wui_tk_command *slot = registry_slot(reg, scope, id);
    if (slot) {
        slot->name = name;
        slot->label = label;
        return true;
    }
    if (reg->n == reg->cap) {
        if (reg->cap > SIZE_MAX / 2u) {
            return false;
        }
        size_t cap = reg->cap ? reg->cap * 2u : WUI_TK_COMMAND_INITIAL_CAP;
        if (cap > SIZE_MAX / sizeof(*reg->cmds)) {
            return false;
        }
        wui_tk_command *cmds = realloc(reg->cmds, cap * sizeof(*cmds));
        if (!cmds) {
            return false;
        }
        reg->cmds = cmds;
        reg->cap = cap;
    }
    reg->cmds[reg->n++] = (wui_tk_command){
        .id = id,
        .name = name,
        .label = label,
        .scope = scope,
    };
    return true;
}

static wui_tk_command_id registry_free_id(
    const wui_tk_command_registry *reg,
    uint8_t scope) {
    unsigned base = WUI_TK_COMMAND_DYNAMIC_ID +
                    (unsigned)(scope - 1) * WUI_TK_COMMAND_SCOPE_ID_SPAN;
    unsigned end = base + WUI_TK_COMMAND_SCOPE_ID_SPAN;
    if (end > (unsigned)UINT16_MAX + 1u) {
        end = (unsigned)UINT16_MAX + 1u;
    }
    for (unsigned id = base; id < end; id++) {
        bool used = false;
        for (size_t i = 0; i < reg->n; i++) {
            if (reg->cmds[i].id == (wui_tk_command_id)id) {
                used = true;
                break;
            }
        }
        if (!used) {
            return (wui_tk_command_id)id;
        }
    }
    return WUI_TK_COMMAND_NONE;
}

uint8_t wui_tk_command_scope_new(void) {
    for (unsigned scope = 1; scope < WUI_TK_COMMAND_SCOPE_COUNT; scope++) {
        if (!(g_scopes_used & (1u << scope))) {
            g_scopes_used |= 1u << scope;
            return (uint8_t)scope;
        }
    }
    return WUI_TK_COMMAND_SCOPE_APP;
}

void wui_tk_command_scope_release(uint8_t scope) {
    if (scope != WUI_TK_COMMAND_SCOPE_APP && scope < WUI_TK_COMMAND_SCOPE_COUNT) {
        g_scopes_used &= ~(1u << scope);
        g_scope_registry[scope] = NULL;
    }
}

wui_tk_command_id wui_tk_command_add(
    wui_tk_command_registry *reg,
    uint8_t scope,
    const char *name,
    const char *label) {
    if (!reg || !name || !name[0] || scope == WUI_TK_COMMAND_SCOPE_APP ||
        scope >= WUI_TK_COMMAND_SCOPE_COUNT || !(g_scopes_used & (1u << scope))) {
        return WUI_TK_COMMAND_NONE;
    }
    if (g_scope_registry[scope] && g_scope_registry[scope] != reg) {
        return WUI_TK_COMMAND_NONE;
    }
    wui_tk_command_id id = registry_free_id(reg, scope);
    if (id == WUI_TK_COMMAND_NONE || !registry_add_at(reg, scope, id, name, label)) {
        return WUI_TK_COMMAND_NONE;
    }
    g_scope_registry[scope] = reg;
    return id;
}

const wui_tk_command *wui_tk_command_find(
    const wui_tk_command_registry *reg,
    uint8_t scope,
    wui_tk_command_id id) {
    if (!reg || id == WUI_TK_COMMAND_NONE) {
        return NULL;
    }
    if (scope && scope < WUI_TK_COMMAND_SCOPE_COUNT) {
        const wui_tk_command *scoped =
            registry_slot((wui_tk_command_registry *)reg, scope, id);
        if (scoped) {
            return scoped;
        }
    }
    return registry_slot((wui_tk_command_registry *)reg,
                         WUI_TK_COMMAND_SCOPE_APP, id);
}

const wui_tk_command *wui_tk_command_find_name(
    const wui_tk_command_registry *reg,
    const char *name) {
    if (!reg || !name || !name[0]) {
        return NULL;
    }
    const wui_tk_command *match = NULL;
    for (size_t i = 0; i < reg->n; i++) {
        const wui_tk_command *cmd = &reg->cmds[i];
        if (ascii_strcasecmp(cmd->name, name) != 0) {
            continue;
        }
        if (!match || (match->scope == WUI_TK_COMMAND_SCOPE_APP &&
                       cmd->scope != WUI_TK_COMMAND_SCOPE_APP)) {
            match = cmd;
        }
    }
    return match;
}

const wui_tk_command *wui_tk_command_find_name_scoped(
    const wui_tk_command_registry *reg,
    uint8_t scope,
    const char *name) {
    if (!reg || !name || !name[0] || scope >= WUI_TK_COMMAND_SCOPE_COUNT) {
        return NULL;
    }
    const wui_tk_command *app = NULL;
    for (size_t i = 0; i < reg->n; i++) {
        const wui_tk_command *cmd = &reg->cmds[i];
        if (ascii_strcasecmp(cmd->name, name) != 0) {
            continue;
        }
        if (cmd->scope == scope) {
            return cmd;
        }
        if (cmd->scope == WUI_TK_COMMAND_SCOPE_APP) {
            app = cmd;
        }
    }
    return app;
}

const char *wui_tk_command_label(
    const wui_tk_command_registry *reg,
    uint8_t scope,
    wui_tk_command_id id) {
    const wui_tk_command *cmd = wui_tk_command_find(reg, scope, id);
    return cmd && cmd->label ? cmd->label : "";
}

static wui_tk_command_registry g_builtin_registry;

static void command_builtin_init_once(void) {
    wui_tk_command_registry_init(&g_builtin_registry);
    for (size_t i = 0; i < sizeof(g_app_commands) / sizeof(*g_app_commands); i++) {
        const wui_tk_command *c = &g_app_commands[i];
        registry_add_at(&g_builtin_registry, WUI_TK_COMMAND_SCOPE_APP, c->id,
                        c->name, c->label);
    }
}

#ifdef _WIN32
static BOOL CALLBACK command_builtin_init_win32(
    PINIT_ONCE once,
    PVOID param,
    PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    command_builtin_init_once();
    return TRUE;
}
#endif

const wui_tk_command_registry *wui_tk_command_builtin(void) {
#ifdef _WIN32
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    InitOnceExecuteOnce(&once, command_builtin_init_win32, NULL, NULL);
#else
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, command_builtin_init_once);
#endif
    return &g_builtin_registry;
}
