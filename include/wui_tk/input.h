/* Input events, queues, commands, keybindings, and pointer types for wui_tk. */

#ifndef WUI_TK_INPUT_H
#define WUI_TK_INPUT_H

#include "wui_tk/geom.h"
#include "wui_tk/platform.h"
#include "wui_tk/types.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------------------
 * Commands and command scopes
 * --------------------------------------------------------------------------- */

/* Command identifier. WUI_TK_COMMAND_NONE (0) runs no command.
 * App command IDs are stable; widget commands receive IDs via wui_tk_command_add(). */
typedef uint16_t wui_tk_command_id;

/* Stable IDs of built-in application commands. */
typedef enum wui_tk_command_app_id {
    WUI_TK_COMMAND_NONE = 0,

    WUI_TK_COMMAND_FONT_LARGER,
    WUI_TK_COMMAND_FONT_SMALLER,
    WUI_TK_COMMAND_COPY,
    WUI_TK_COMMAND_PASTE,
    WUI_TK_COMMAND_SELECT_ALL,
    WUI_TK_COMMAND_SCROLL_UP,
    WUI_TK_COMMAND_SCROLL_DOWN,
    WUI_TK_COMMAND_NEW_TAB,
    WUI_TK_COMMAND_CLOSE_TAB,
    WUI_TK_COMMAND_NEXT_TAB,
    WUI_TK_COMMAND_PREV_TAB,
    WUI_TK_COMMAND_LAST_TAB,

    WUI_TK_COMMAND_TAB_1,
    WUI_TK_COMMAND_TAB_2,
    WUI_TK_COMMAND_TAB_3,
    WUI_TK_COMMAND_TAB_4,
    WUI_TK_COMMAND_TAB_5,
    WUI_TK_COMMAND_TAB_6,
    WUI_TK_COMMAND_TAB_7,
    WUI_TK_COMMAND_TAB_8,
    WUI_TK_COMMAND_KILL_LINE,
    WUI_TK_COMMAND_COMMAND_PALETTE,
    WUI_TK_COMMAND_DEBUG_OVERLAY,
    WUI_TK_COMMAND_SETTINGS,
    WUI_TK_COMMAND_FOCUS_TABS,
    /* New commands go after this line, so no existing ID moves. */
    WUI_TK_COMMAND_UNDO,
    WUI_TK_COMMAND_REDO,
    WUI_TK_COMMAND_CUT,
    WUI_TK_COMMAND_APP_COUNT
} wui_tk_command_app_id;

WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_FONT_LARGER == 1, "font_larger ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_FONT_SMALLER == 2, "font_smaller ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_COPY == 3, "copy ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_PASTE == 4, "paste ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_SELECT_ALL == 5, "select_all ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_SCROLL_UP == 6, "scroll_up ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_SCROLL_DOWN == 7, "scroll_down ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_NEW_TAB == 8, "new_tab ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_CLOSE_TAB == 9, "close_tab ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_NEXT_TAB == 10, "next_tab ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_PREV_TAB == 11, "prev_tab ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_LAST_TAB == 12, "last_tab ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_TAB_1 == 13, "tab_1 ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_TAB_2 == 14, "tab_2 ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_TAB_3 == 15, "tab_3 ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_TAB_4 == 16, "tab_4 ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_TAB_5 == 17, "tab_5 ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_TAB_6 == 18, "tab_6 ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_TAB_7 == 19, "tab_7 ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_TAB_8 == 20, "tab_8 ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_KILL_LINE == 21, "kill_line ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_COMMAND_PALETTE == 22, "command_palette ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_DEBUG_OVERLAY == 23, "debug_overlay ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_SETTINGS == 24, "settings ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_FOCUS_TABS == 25, "focus_tabs ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_UNDO == 26, "undo ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_REDO == 27, "redo ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_CUT == 28, "cut ID moved");
WUI_TK_STATIC_ASSERT(WUI_TK_COMMAND_APP_COUNT == 29, "app ID count moved");

#define WUI_TK_COMMAND_DYNAMIC_ID 256
#define WUI_TK_COMMAND_SCOPE_ID_SPAN 4096

typedef enum wui_tk_command_scope {
    WUI_TK_COMMAND_SCOPE_APP = 0,
    WUI_TK_COMMAND_SCOPE_COUNT = 16
} wui_tk_command_scope;

typedef struct wui_tk_command {
    wui_tk_command_id id;
    const char *name;
    const char *label;
    uint8_t scope;
} wui_tk_command;

#define WUI_TK_COMMAND_INITIAL_CAP 8

typedef struct wui_tk_command_registry {
    wui_tk_command *cmds;
    size_t n;
    size_t cap;
} wui_tk_command_registry;

WUI_TK_EXPORT void wui_tk_command_registry_init(wui_tk_command_registry *reg);
WUI_TK_EXPORT void wui_tk_command_registry_free(wui_tk_command_registry *reg);
WUI_TK_EXPORT uint8_t wui_tk_command_scope_new(void);
WUI_TK_EXPORT void wui_tk_command_scope_release(uint8_t scope);
WUI_TK_EXPORT wui_tk_command_id wui_tk_command_add(
    wui_tk_command_registry *reg,
    uint8_t scope,
    const char *name,
    const char *label);
WUI_TK_EXPORT const wui_tk_command *wui_tk_command_find(
    const wui_tk_command_registry *reg,
    uint8_t scope,
    wui_tk_command_id id);
WUI_TK_EXPORT const wui_tk_command *wui_tk_command_find_name(
    const wui_tk_command_registry *reg,
    const char *name);
WUI_TK_EXPORT const wui_tk_command *wui_tk_command_find_name_scoped(
    const wui_tk_command_registry *reg,
    uint8_t scope,
    const char *name);
WUI_TK_EXPORT const char *wui_tk_command_label(
    const wui_tk_command_registry *reg,
    uint8_t scope,
    wui_tk_command_id id);
WUI_TK_EXPORT const wui_tk_command_registry *wui_tk_command_builtin(void);

/* ---------------------------------------------------------------------------
 * Pointer events and tablet pen metadata
 * --------------------------------------------------------------------------- */

typedef enum wui_tk_pointer_button {
    WUI_TK_POINTER_BUTTON_PRIMARY = 0,
    WUI_TK_POINTER_BUTTON_MIDDLE,
    WUI_TK_POINTER_BUTTON_SECONDARY,
    WUI_TK_POINTER_BUTTON_NONE,
    WUI_TK_POINTER_BUTTON_EXTRA_1,
    WUI_TK_POINTER_BUTTON_EXTRA_2,
    WUI_TK_POINTER_BUTTON_EXTRA_3,
    WUI_TK_POINTER_BUTTON_EXTRA_4,
    WUI_TK_POINTER_WHEEL_UP = 16,
    WUI_TK_POINTER_WHEEL_DOWN,
    WUI_TK_POINTER_WHEEL_LEFT,
    WUI_TK_POINTER_WHEEL_RIGHT
} wui_tk_pointer_button;

typedef enum wui_tk_ptr_kind {
    WUI_TK_PTR_PRESS = 0,
    WUI_TK_PTR_RELEASE,
    WUI_TK_PTR_MOTION,
    WUI_TK_PTR_SCROLL,
    WUI_TK_PTR_LEAVE
} wui_tk_ptr_kind;

typedef enum wui_tk_pointer_device {
    WUI_TK_POINTER_DEVICE_MOUSE = 0,
    WUI_TK_POINTER_DEVICE_TOUCH,
    WUI_TK_POINTER_DEVICE_PEN,
    WUI_TK_POINTER_DEVICE_ERASER
} wui_tk_pointer_device;

typedef struct wui_tk_pointer_pen {
    uint16_t pressure;
    int8_t tilt_x;
    int8_t tilt_y;
} wui_tk_pointer_pen;

typedef struct wui_tk_ptr_event {
    wui_tk_ptr_kind kind;
    wui_tk_vec2i pos;
    int button;
    int scroll_lines;
    float scroll_delta;
    unsigned mods;
} wui_tk_ptr_event;

static inline wui_tk_ptr_event wui_tk_ptr_event_make(
    wui_tk_ptr_kind kind,
    wui_tk_vec2i pos,
    int button,
    unsigned mods) {
    wui_tk_ptr_event ev;
    ev.kind = kind;
    ev.pos = pos;
    ev.button = button;
    ev.scroll_lines = 0;
    ev.scroll_delta = 0.0f;
    ev.mods = mods;
    return ev;
}

static inline bool wui_tk_pointer_wheel_is_horizontal(int button) {
    return button == WUI_TK_POINTER_WHEEL_LEFT || button == WUI_TK_POINTER_WHEEL_RIGHT;
}

/* ---------------------------------------------------------------------------
 * Keyboard, text, IME, drop, and event queue
 * --------------------------------------------------------------------------- */

struct wui_tk_keymap;

typedef enum wui_tk_key {
    WUI_TK_INPUT_KEY_NONE = 0,

    WUI_TK_INPUT_KEY_RETURN,
    WUI_TK_INPUT_KEY_BACKSPACE,
    WUI_TK_INPUT_KEY_TAB,
    WUI_TK_INPUT_KEY_ESCAPE,

    WUI_TK_INPUT_KEY_UP,
    WUI_TK_INPUT_KEY_DOWN,
    WUI_TK_INPUT_KEY_RIGHT,
    WUI_TK_INPUT_KEY_LEFT,
    WUI_TK_INPUT_KEY_HOME,
    WUI_TK_INPUT_KEY_END,
    WUI_TK_INPUT_KEY_PAGE_UP,
    WUI_TK_INPUT_KEY_PAGE_DOWN,
    WUI_TK_INPUT_KEY_INSERT,
    WUI_TK_INPUT_KEY_DELETE,

    WUI_TK_INPUT_KEY_F1,  WUI_TK_INPUT_KEY_F2,  WUI_TK_INPUT_KEY_F3,  WUI_TK_INPUT_KEY_F4,  WUI_TK_INPUT_KEY_F5,
    WUI_TK_INPUT_KEY_F6,  WUI_TK_INPUT_KEY_F7,  WUI_TK_INPUT_KEY_F8,  WUI_TK_INPUT_KEY_F9,  WUI_TK_INPUT_KEY_F10,
    WUI_TK_INPUT_KEY_F11, WUI_TK_INPUT_KEY_F12, WUI_TK_INPUT_KEY_F13, WUI_TK_INPUT_KEY_F14, WUI_TK_INPUT_KEY_F15,
    WUI_TK_INPUT_KEY_F16, WUI_TK_INPUT_KEY_F17, WUI_TK_INPUT_KEY_F18, WUI_TK_INPUT_KEY_F19, WUI_TK_INPUT_KEY_F20,
    WUI_TK_INPUT_KEY_F21, WUI_TK_INPUT_KEY_F22, WUI_TK_INPUT_KEY_F23, WUI_TK_INPUT_KEY_F24, WUI_TK_INPUT_KEY_F25,
    WUI_TK_INPUT_KEY_F26, WUI_TK_INPUT_KEY_F27, WUI_TK_INPUT_KEY_F28, WUI_TK_INPUT_KEY_F29, WUI_TK_INPUT_KEY_F30,
    WUI_TK_INPUT_KEY_F31, WUI_TK_INPUT_KEY_F32, WUI_TK_INPUT_KEY_F33, WUI_TK_INPUT_KEY_F34, WUI_TK_INPUT_KEY_F35,

    WUI_TK_INPUT_KEY_KP_0, WUI_TK_INPUT_KEY_KP_1, WUI_TK_INPUT_KEY_KP_2, WUI_TK_INPUT_KEY_KP_3, WUI_TK_INPUT_KEY_KP_4,
    WUI_TK_INPUT_KEY_KP_5, WUI_TK_INPUT_KEY_KP_6, WUI_TK_INPUT_KEY_KP_7, WUI_TK_INPUT_KEY_KP_8, WUI_TK_INPUT_KEY_KP_9,
    WUI_TK_INPUT_KEY_KP_DECIMAL,
    WUI_TK_INPUT_KEY_KP_ENTER,
    WUI_TK_INPUT_KEY_KP_ADD,
    WUI_TK_INPUT_KEY_KP_SUBTRACT,
    WUI_TK_INPUT_KEY_KP_MULTIPLY,
    WUI_TK_INPUT_KEY_KP_DIVIDE,
    WUI_TK_INPUT_KEY_KP_EQUAL,
    WUI_TK_INPUT_KEY_KP_SEPARATOR,
    WUI_TK_INPUT_KEY_KP_LEFT,
    WUI_TK_INPUT_KEY_KP_RIGHT,
    WUI_TK_INPUT_KEY_KP_UP,
    WUI_TK_INPUT_KEY_KP_DOWN,
    WUI_TK_INPUT_KEY_KP_PAGE_UP,
    WUI_TK_INPUT_KEY_KP_PAGE_DOWN,
    WUI_TK_INPUT_KEY_KP_HOME,
    WUI_TK_INPUT_KEY_KP_END,
    WUI_TK_INPUT_KEY_KP_INSERT,
    WUI_TK_INPUT_KEY_KP_DELETE,
    WUI_TK_INPUT_KEY_KP_BEGIN,

    WUI_TK_INPUT_KEY_CAPS_LOCK,
    WUI_TK_INPUT_KEY_SCROLL_LOCK,
    WUI_TK_INPUT_KEY_NUM_LOCK,
    WUI_TK_INPUT_KEY_PRINT_SCREEN,
    WUI_TK_INPUT_KEY_PAUSE,
    WUI_TK_INPUT_KEY_MENU,

    WUI_TK_INPUT_KEY_MEDIA_PLAY,
    WUI_TK_INPUT_KEY_MEDIA_PAUSE,
    WUI_TK_INPUT_KEY_MEDIA_STOP,
    WUI_TK_INPUT_KEY_MEDIA_FORWARD,
    WUI_TK_INPUT_KEY_MEDIA_REWIND,
    WUI_TK_INPUT_KEY_MEDIA_NEXT,
    WUI_TK_INPUT_KEY_MEDIA_PREV,
    WUI_TK_INPUT_KEY_MEDIA_RECORD,
    WUI_TK_INPUT_KEY_VOLUME_DOWN,
    WUI_TK_INPUT_KEY_VOLUME_UP,
    WUI_TK_INPUT_KEY_MUTE,

    WUI_TK_INPUT_KEY_LSHIFT,
    WUI_TK_INPUT_KEY_LCTRL,
    WUI_TK_INPUT_KEY_LALT,
    WUI_TK_INPUT_KEY_LSUPER,
    WUI_TK_INPUT_KEY_LHYPER,
    WUI_TK_INPUT_KEY_LMETA,
    WUI_TK_INPUT_KEY_RSHIFT,
    WUI_TK_INPUT_KEY_RCTRL,
    WUI_TK_INPUT_KEY_RALT,
    WUI_TK_INPUT_KEY_RSUPER,
    WUI_TK_INPUT_KEY_RHYPER,
    WUI_TK_INPUT_KEY_RMETA,
    WUI_TK_INPUT_KEY_ISO_LEVEL3_SHIFT,
    WUI_TK_INPUT_KEY_ISO_LEVEL5_SHIFT,

    WUI_TK_INPUT_KEY_COUNT
} wui_tk_key;

/* Modifier bit flags for raw host input events and keybindings, including Hyper, Meta,
 * Caps Lock, and Num Lock. The low four bits (SHIFT, ALT, CTRL, and SUPER) match
 * wui_tk_ui_mod in wui_tk/view.h so host adapters pass retained-UI modifiers without
 * remapping. */
typedef enum wui_tk_input_mod {
    WUI_TK_INPUT_MOD_SHIFT = 1,
    WUI_TK_INPUT_MOD_ALT   = 2,
    WUI_TK_INPUT_MOD_CTRL  = 4,
    WUI_TK_INPUT_MOD_SUPER = 8,
    WUI_TK_INPUT_MOD_HYPER = 16,
    WUI_TK_INPUT_MOD_META  = 32,
    WUI_TK_INPUT_MOD_CAPS  = 64,
    WUI_TK_INPUT_MOD_NUM   = 128
} wui_tk_input_mod;

typedef enum wui_tk_input_action {
    WUI_TK_INPUT_ACTION_NONE = 0,
    WUI_TK_INPUT_PRESS       = 1,
    WUI_TK_INPUT_REPEAT      = 2,
    WUI_TK_INPUT_RELEASE     = 3
} wui_tk_input_action;

typedef struct wui_tk_input_key_event {
    wui_tk_key key;
    wui_tk_key keypad;
    wui_tk_input_action action;
    unsigned mods;
    uint32_t codepoint;
    uint32_t shifted;
    uint32_t base;
    uint32_t text;
    char *text_utf8;
    size_t text_len;
    unsigned consumed_mods;
    bool text_deferred;
    bool ime_handled;
} wui_tk_input_key_event;

typedef struct wui_tk_input_mouse_event {
    wui_tk_vec2i pos;
    int button;
    unsigned mods;
    int scroll_lines;
    float scroll_delta;
    int popup;
    wui_tk_pointer_pen pen;
    uint8_t kind;   /* wui_tk_ptr_kind */
    uint8_t device; /* wui_tk_pointer_device */
    uint8_t clicks; /* Host-reported click count; 0 when unreported */
} wui_tk_input_mouse_event;

typedef enum wui_tk_input_text_source {
    WUI_TK_INPUT_TEXT_COMMIT = 0,
    WUI_TK_INPUT_TEXT_KEY
} wui_tk_input_text_source;

typedef enum wui_tk_input_kind {
    WUI_TK_INPUT_KIND_NONE = 0,
    WUI_TK_INPUT_KIND_KEY,
    WUI_TK_INPUT_KIND_TEXT,
    WUI_TK_INPUT_KIND_MOUSE,
    WUI_TK_INPUT_KIND_FOCUS,
    WUI_TK_INPUT_KIND_PASTE,
    WUI_TK_INPUT_KIND_DROP_FILES,
    WUI_TK_INPUT_KIND_DROP,
    WUI_TK_INPUT_KIND_DRAG,
    WUI_TK_INPUT_KIND_IME,
    WUI_TK_INPUT_KIND_SHORTCUT
} wui_tk_input_kind;

typedef struct wui_tk_input_data {
    char *data;
    size_t len;
    wui_tk_vec2i pos;
    bool dropped;
} wui_tk_input_data;

/* Payload structs for the input_event union. They live outside the union on
 * purpose: clang calls unnamed struct types inside an anonymous union an
 * extension (-Wnested-anon-types breaks -Werror builds in C), while C++
 * forbids declaring any type inside an anonymous union. Named member
 * declarations are valid in both. */
typedef struct wui_tk_input_focus_event {
    bool focused;
} wui_tk_input_focus_event;

typedef struct wui_tk_input_text_event {
    char utf8[48];
    uint8_t len;
    uint8_t source; /* wui_tk_input_text_source */
} wui_tk_input_text_event;

typedef struct wui_tk_input_drop_type_event {
    char *mime;
    char *data;
    size_t len;
    wui_tk_vec2i pos;
    bool leave;
} wui_tk_input_drop_type_event;

typedef struct wui_tk_input_ime_event {
    char *data;
    size_t len;
    int begin;
    int end;
    uint64_t revision;
    bool edit;
    uint8_t source; /* wui_tk_input_text_source */
} wui_tk_input_ime_event;

typedef struct wui_tk_input_shortcut_event {
    wui_tk_command_id action;
} wui_tk_input_shortcut_event;

typedef struct wui_tk_input_event {
    union {
        wui_tk_input_key_event key;
        wui_tk_input_mouse_event mouse;
        wui_tk_input_focus_event focus;
        wui_tk_input_text_event text;
        wui_tk_input_data paste;
        wui_tk_input_data drop;
        wui_tk_input_drop_type_event drop_type;
        wui_tk_input_ime_event ime;
        wui_tk_input_shortcut_event shortcut;
    };
    wui_tk_input_kind kind;
} wui_tk_input_event;

WUI_TK_STATIC_ASSERT(sizeof(wui_tk_input_event) == 64,
                     "wui_tk_input_event should be 64 bytes (single cacheline)");

#define WUI_TK_INPUT_QUEUE_SIZE 256

typedef struct wui_tk_input_queue {
    wui_tk_input_event ev[WUI_TK_INPUT_QUEUE_SIZE];
    unsigned head;
    unsigned tail;
    size_t text_bytes;
} wui_tk_input_queue;

typedef enum wui_tk_input_push_result {
    WUI_TK_INPUT_PUSH_OK = 0,
    WUI_TK_INPUT_PUSH_DROPPED,
    WUI_TK_INPUT_PUSH_EVICTED_MOTION
} wui_tk_input_push_result;

WUI_TK_EXPORT wui_tk_input_push_result wui_tk_input_queue_add(
    wui_tk_input_queue *q,
    const wui_tk_input_event *ev);

WUI_TK_EXPORT size_t wui_tk_input_queue_push_drop_files(
    wui_tk_input_queue *q,
    const char *uris,
    size_t len,
    wui_tk_vec2i pos);

WUI_TK_EXPORT size_t wui_tk_input_queue_push_drop_text(
    wui_tk_input_queue *q,
    const char *data,
    size_t len,
    wui_tk_vec2i pos);

WUI_TK_EXPORT size_t wui_tk_input_queue_push_drop(
    wui_tk_input_queue *q,
    const char *mime,
    const char *data,
    size_t len,
    wui_tk_vec2i pos);

WUI_TK_EXPORT size_t wui_tk_input_queue_push_drag(
    wui_tk_input_queue *q,
    const char *mime,
    wui_tk_vec2i pos);

WUI_TK_EXPORT size_t wui_tk_input_queue_push_ime(
    wui_tk_input_queue *q,
    const char *data,
    size_t len,
    int begin,
    int end,
    uint64_t revision,
    bool edit);

WUI_TK_EXPORT size_t wui_tk_input_queue_push_paste(
    wui_tk_input_queue *q,
    const char *data,
    size_t len);

#define WUI_TK_INPUT_SCROLL_MAX_LINES 15

static inline int wui_tk_input_scroll_clamp(int lines) {
    if (lines > WUI_TK_INPUT_SCROLL_MAX_LINES) {
        return WUI_TK_INPUT_SCROLL_MAX_LINES;
    }
    if (lines < -WUI_TK_INPUT_SCROLL_MAX_LINES) {
        return -WUI_TK_INPUT_SCROLL_MAX_LINES;
    }
    return lines;
}

WUI_TK_EXPORT size_t wui_tk_input_queue_push_text(
    wui_tk_input_queue *q,
    const char *text,
    size_t len,
    wui_tk_input_text_source source);

WUI_TK_EXPORT bool wui_tk_input_queue_take(wui_tk_input_queue *q, wui_tk_input_event *out);
WUI_TK_EXPORT void wui_tk_input_queue_reset(wui_tk_input_queue *q);
WUI_TK_EXPORT void wui_tk_input_event_release(wui_tk_input_event *ev);

typedef struct wui_tk_input_keyboard_state {
    uint64_t down[(WUI_TK_INPUT_KEY_COUNT + 63) / 64];
} wui_tk_input_keyboard_state;

WUI_TK_EXPORT void wui_tk_input_keyboard_reset(wui_tk_input_keyboard_state *s);
WUI_TK_EXPORT void wui_tk_input_keyboard_update(
    wui_tk_input_keyboard_state *s,
    const wui_tk_input_key_event *ev);

static inline bool wui_tk_input_keyboard_key_down(
    const wui_tk_input_keyboard_state *s,
    wui_tk_key key) {
    return s && key > WUI_TK_INPUT_KEY_NONE && (unsigned)key < WUI_TK_INPUT_KEY_COUNT &&
           ((s->down[key >> 6] >> (key & 63)) & 1u);
}

typedef struct wui_tk_shortcut_policy {
    unsigned accel;
    unsigned zoom;
    unsigned accel_alt;
    unsigned tab_accel;
} wui_tk_shortcut_policy;

WUI_TK_EXPORT extern const wui_tk_shortcut_policy wui_tk_platform_shortcuts;

#define WUI_TK_INPUT_SHORTCUT_KEY_COUNT 768

typedef struct wui_tk_input_shortcut_state {
    uint8_t routes[(WUI_TK_INPUT_SHORTCUT_KEY_COUNT + 1) / 2];
} wui_tk_input_shortcut_state;

typedef enum wui_tk_input_key_route {
    WUI_TK_INPUT_KEY_SWALLOWED = 0,
    WUI_TK_INPUT_KEY_SHORTCUT,
    WUI_TK_INPUT_KEY_PASSTHROUGH,
    WUI_TK_INPUT_KEY_DROPPED
} wui_tk_input_key_route;

WUI_TK_EXPORT unsigned wui_tk_input_key_id(const wui_tk_input_key_event *ev);
WUI_TK_EXPORT bool wui_tk_keymap_match(
    const struct wui_tk_keymap *km,
    const wui_tk_input_key_event *ev);

WUI_TK_EXPORT wui_tk_input_key_route wui_tk_shortcut_route_key(
    const struct wui_tk_keymap *km,
    wui_tk_input_queue *q,
    wui_tk_input_shortcut_state *st,
    const wui_tk_input_key_event *key,
    unsigned key_id,
    wui_tk_command_id *out_sc);

WUI_TK_EXPORT wui_tk_input_key_route wui_tk_shortcut_route_key_scoped(
    const struct wui_tk_keymap *km,
    wui_tk_input_queue *q,
    wui_tk_input_shortcut_state *st,
    const wui_tk_input_key_event *key,
    unsigned key_id,
    uint8_t scope,
    wui_tk_command_id *out_sc);

/* ---------------------------------------------------------------------------
 * Keybindings, keymaps, and input config
 * --------------------------------------------------------------------------- */

#define WUI_TK_KEYMAP_INITIAL_CAP 8

typedef enum wui_tk_keybind_style {
    WUI_TK_KEYBIND_LEGACY = 0,
    WUI_TK_KEYBIND_MODERN
} wui_tk_keybind_style;

typedef struct wui_tk_keybind {
    unsigned mods;
    uint32_t codepoint;
    uint16_t key;
    uint16_t action;
    uint8_t scope;
} wui_tk_keybind;

typedef struct wui_tk_keymap {
    uint64_t *hash_chord;
    uint16_t *hash_action;
    size_t hash_cap;
    wui_tk_keybind *binds;
    size_t n;
    size_t cap;
    bool hash_valid;
} wui_tk_keymap;

WUI_TK_EXPORT void wui_tk_keymap_init(wui_tk_keymap *km);
WUI_TK_EXPORT void wui_tk_keymap_free(wui_tk_keymap *km);
WUI_TK_EXPORT void wui_tk_keymap_clear(wui_tk_keymap *km);
WUI_TK_EXPORT bool wui_tk_keymap_copy_scope(
    wui_tk_keymap *dst,
    const wui_tk_keymap *src,
    uint8_t scope);
WUI_TK_EXPORT void wui_tk_keymap_clear_scope(wui_tk_keymap *km, uint8_t scope);
WUI_TK_EXPORT void wui_tk_keymap_defaults(
    wui_tk_keymap *km,
    const wui_tk_shortcut_policy *p,
    wui_tk_keybind_style style);
WUI_TK_EXPORT bool wui_tk_keymap_apply_spec(wui_tk_keymap *km, const char *spec);
WUI_TK_EXPORT bool wui_tk_keymap_apply_spec_scoped(
    wui_tk_keymap *km,
    uint8_t scope,
    const char *spec);
WUI_TK_EXPORT bool wui_tk_keymap_apply_spec_registry(
    wui_tk_keymap *km,
    const wui_tk_command_registry *reg,
    uint8_t scope,
    const char *spec);
WUI_TK_EXPORT wui_tk_command_id wui_tk_keymap_lookup(
    const wui_tk_keymap *km,
    const wui_tk_input_key_event *ev);
WUI_TK_EXPORT wui_tk_command_id wui_tk_keymap_lookup_scoped(
    const wui_tk_keymap *km,
    const wui_tk_input_key_event *ev,
    uint8_t scope);
WUI_TK_EXPORT bool wui_tk_input_format_chord(
    unsigned mods,
    uint32_t codepoint,
    uint16_t key,
    char *out,
    size_t sz);
WUI_TK_EXPORT bool wui_tk_keymap_format_action_chord(
    const wui_tk_keymap *km,
    wui_tk_command_id action,
    char *out,
    size_t sz);
WUI_TK_EXPORT bool wui_tk_keymap_format_action_chord_scoped(
    const wui_tk_keymap *km,
    wui_tk_command_id action,
    uint8_t scope,
    char *out,
    size_t sz);
WUI_TK_EXPORT bool wui_tk_input_parse_keybind_style(const char *s, wui_tk_keybind_style *out);
WUI_TK_EXPORT bool wui_tk_input_parse_chord(
    const char *s,
    unsigned *mods,
    uint32_t *codepoint,
    uint16_t *key);
WUI_TK_EXPORT bool wui_tk_input_parse_action(const char *s, wui_tk_command_id *out);
WUI_TK_EXPORT void wui_tk_keymap_reset(wui_tk_keymap *km, wui_tk_keybind_style style);

WUI_TK_EXPORT void wui_tk_input_config_init(const wui_tk_app_identity *identity);
WUI_TK_EXPORT void wui_tk_input_config_load(wui_tk_keymap *km);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_INPUT_H */
