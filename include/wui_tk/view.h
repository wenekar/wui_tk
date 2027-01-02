/* Retained widget tree, flex-box layout, style context, surface dispatch, and declarative view mounting. */

#ifndef WUI_TK_VIEW_H
#define WUI_TK_VIEW_H

#include "wui_tk/accessibility.h"
#include "wui_tk/arena.h"
#include "wui_tk/css.h"
#include "wui_tk/font.h"
#include "wui_tk/geom.h"
#include "wui_tk/input.h"
#include "wui_tk/palette.h"
#include "wui_tk/scene.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"
#include "wui_tk/ui.h"

#ifdef __cplusplus
extern "C" {
#  define WUI_TK_VIEW_ZERO_ {}
#else
#  define WUI_TK_VIEW_ZERO_ { 0 }
#endif

#define WUI_TK_DOUBLE_CLICK_FALLBACK_MS 400u
/* Default hover delay in milliseconds before a retained widget tooltip appears. */
#define WUI_TK_TOOLTIP_DELAY_MS 500u
#define WUI_TK_TEXT_SELECT_DRAG_PX 4
#define WUI_TK_DRAG_MIME_MAX 64

struct wui_tk_widget;
struct wui_tk_widget_ops;
struct wui_tk_surface;
struct wui_tk_surface_tooltip;
struct wui_tk_view;
struct wui_tk_debug_parts;

/* Forward declarations for typed widget bindings. */
struct wui_tk_box;
struct wui_tk_label;
struct wui_tk_button;
struct wui_tk_input;
struct wui_tk_dropdown;
struct wui_tk_scrollview;
struct wui_tk_list;
struct wui_tk_menu;
struct wui_tk_toggle;
struct wui_tk_slider;
struct wui_tk_progress;
struct wui_tk_spinner;
struct wui_tk_icon;
struct wui_tk_tabbar;
struct wui_tk_cmd_palette;


/* Retained widget action kinds emitted by interactive controls. A scroll container emits
 * WUI_TK_ACTION_SCROLL when wheel input, scrollbar dragging or paging, or Page Up or Page
 * Down moves its scroll offset; the action carries id 0, index 0, arg 0, and the new offset
 * in pixels in pos (pos.x horizontal, pos.y vertical). wui_tk_widget_set_scroll_offset(),
 * wui_tk_widget_scroll_into_view(), focus changes, and layout clamping do not emit it.
 * An enabled input emits WUI_TK_ACTION_ACTIVATE on an initial, unmodified Enter press
 * outside IME composition, even without a submit callback. If no handler consumes the
 * action, the key can bubble and the unchanged edit remains pending. An enabled, visible
 * input emits WUI_TK_ACTION_COMMIT on focus loss for edits since gaining focus unless a
 * handler consumed the submission or wui_tk_input_set_text() replaced the value. If a
 * handler moves focus during submission, the input waits for the activation result before
 * committing. Both actions carry the input's action ID (including 0) in id and -1 in index. */
typedef enum wui_tk_action_kind {
    WUI_TK_ACTION_NONE = 0,
    WUI_TK_ACTION_ACTIVATE = 1,
    WUI_TK_ACTION_CHANGE = 2,
    WUI_TK_ACTION_HIGHLIGHT = 3,
    WUI_TK_ACTION_CLOSE = 4,
    WUI_TK_ACTION_MENU = 5,
    WUI_TK_ACTION_SCROLL = 6,
    WUI_TK_ACTION_COMMIT = 7,
    WUI_TK_ACTION_USER = 64
} wui_tk_action_kind;

/* Action payload delivered to a widget action callback. */
typedef struct wui_tk_action {
    uint32_t kind;
    int32_t id;
    int32_t index;
    int32_t arg;
    wui_tk_vec2i pos;
    /* WUI_TK_UI_MOD_* modifier mask from the triggering pointer or key event
     * (matching the low four bits of wui_tk_input_mod, wui_tk_pointer_event.mods,
     * and wui_tk_key_event.mods); 0 when a pointer or key event did not trigger
     * the action. */
    uint32_t modifiers;
} wui_tk_action;

/* Callback invoked when a retained widget fires an action. */
typedef bool (*wui_tk_action_fn)(
    struct wui_tk_widget *source,
    const wui_tk_action *action,
    void *userdata);

/* Paired action callback and userdata. */
typedef struct wui_tk_action_handler {
    wui_tk_action_fn fn;
    void *userdata;
} wui_tk_action_handler;


/* Four-flag modifier subset (SHIFT, ALT, CTRL, and SUPER) for retained UI pointer, key,
 * and action payloads. Shares identical bit positions with the low four bits of
 * wui_tk_input_mod in wui_tk/input.h so host adapters pass modifiers without remapping. */
typedef enum wui_tk_ui_mod {
    WUI_TK_UI_MOD_SHIFT = 1,
    WUI_TK_UI_MOD_ALT = 2,
    WUI_TK_UI_MOD_CTRL = 4,
    WUI_TK_UI_MOD_SUPER = 8
} wui_tk_ui_mod;

/* Logical key symbols delivered in retained UI key events. */
typedef enum wui_tk_ui_key {
    WUI_TK_UI_KEY_NONE = 0,
    WUI_TK_UI_KEY_ENTER,
    WUI_TK_UI_KEY_ESCAPE,
    WUI_TK_UI_KEY_TAB,
    WUI_TK_UI_KEY_BACKSPACE,
    WUI_TK_UI_KEY_DELETE,
    WUI_TK_UI_KEY_INSERT,
    WUI_TK_UI_KEY_UP,
    WUI_TK_UI_KEY_DOWN,
    WUI_TK_UI_KEY_LEFT,
    WUI_TK_UI_KEY_RIGHT,
    WUI_TK_UI_KEY_HOME,
    WUI_TK_UI_KEY_END,
    WUI_TK_UI_KEY_PAGE_UP,
    WUI_TK_UI_KEY_PAGE_DOWN,
    WUI_TK_UI_KEY_F1,
    WUI_TK_UI_KEY_F2,
    WUI_TK_UI_KEY_F3,
    WUI_TK_UI_KEY_F4,
    WUI_TK_UI_KEY_F5,
    WUI_TK_UI_KEY_F6,
    WUI_TK_UI_KEY_F7,
    WUI_TK_UI_KEY_F8,
    WUI_TK_UI_KEY_F9,
    WUI_TK_UI_KEY_F10,
    WUI_TK_UI_KEY_F11,
    WUI_TK_UI_KEY_F12,
    WUI_TK_UI_KEY_F13,
    WUI_TK_UI_KEY_F14,
    WUI_TK_UI_KEY_F15,
    WUI_TK_UI_KEY_F16,
    WUI_TK_UI_KEY_F17,
    WUI_TK_UI_KEY_F18,
    WUI_TK_UI_KEY_F19,
    WUI_TK_UI_KEY_F20,
    WUI_TK_UI_KEY_F21,
    WUI_TK_UI_KEY_F22,
    WUI_TK_UI_KEY_F23,
    WUI_TK_UI_KEY_F24,
    WUI_TK_UI_KEY_F25,
    WUI_TK_UI_KEY_F26,
    WUI_TK_UI_KEY_F27,
    WUI_TK_UI_KEY_F28,
    WUI_TK_UI_KEY_F29,
    WUI_TK_UI_KEY_F30,
    WUI_TK_UI_KEY_F31,
    WUI_TK_UI_KEY_F32,
    WUI_TK_UI_KEY_F33,
    WUI_TK_UI_KEY_F34,
    WUI_TK_UI_KEY_F35,
    WUI_TK_UI_KEY_KP_0,
    WUI_TK_UI_KEY_KP_1,
    WUI_TK_UI_KEY_KP_2,
    WUI_TK_UI_KEY_KP_3,
    WUI_TK_UI_KEY_KP_4,
    WUI_TK_UI_KEY_KP_5,
    WUI_TK_UI_KEY_KP_6,
    WUI_TK_UI_KEY_KP_7,
    WUI_TK_UI_KEY_KP_8,
    WUI_TK_UI_KEY_KP_9,
    WUI_TK_UI_KEY_KP_DECIMAL,
    WUI_TK_UI_KEY_KP_ENTER,
    WUI_TK_UI_KEY_KP_ADD,
    WUI_TK_UI_KEY_KP_SUBTRACT,
    WUI_TK_UI_KEY_KP_MULTIPLY,
    WUI_TK_UI_KEY_KP_DIVIDE,
    WUI_TK_UI_KEY_KP_EQUAL,
    WUI_TK_UI_KEY_KP_SEPARATOR,
    WUI_TK_UI_KEY_KP_LEFT,
    WUI_TK_UI_KEY_KP_RIGHT,
    WUI_TK_UI_KEY_KP_UP,
    WUI_TK_UI_KEY_KP_DOWN,
    WUI_TK_UI_KEY_KP_PAGE_UP,
    WUI_TK_UI_KEY_KP_PAGE_DOWN,
    WUI_TK_UI_KEY_KP_HOME,
    WUI_TK_UI_KEY_KP_END,
    WUI_TK_UI_KEY_KP_INSERT,
    WUI_TK_UI_KEY_KP_DELETE,
    WUI_TK_UI_KEY_KP_BEGIN,
    WUI_TK_UI_KEY_CAPS_LOCK,
    WUI_TK_UI_KEY_SCROLL_LOCK,
    WUI_TK_UI_KEY_NUM_LOCK,
    WUI_TK_UI_KEY_PRINT_SCREEN,
    WUI_TK_UI_KEY_PAUSE,
    WUI_TK_UI_KEY_MENU,
    WUI_TK_UI_KEY_MEDIA_PLAY,
    WUI_TK_UI_KEY_MEDIA_PAUSE,
    WUI_TK_UI_KEY_MEDIA_STOP,
    WUI_TK_UI_KEY_MEDIA_FORWARD,
    WUI_TK_UI_KEY_MEDIA_REWIND,
    WUI_TK_UI_KEY_MEDIA_NEXT,
    WUI_TK_UI_KEY_MEDIA_PREV,
    WUI_TK_UI_KEY_MEDIA_RECORD,
    WUI_TK_UI_KEY_VOLUME_DOWN,
    WUI_TK_UI_KEY_VOLUME_UP,
    WUI_TK_UI_KEY_MUTE,
    WUI_TK_UI_KEY_LSHIFT,
    WUI_TK_UI_KEY_LCTRL,
    WUI_TK_UI_KEY_LALT,
    WUI_TK_UI_KEY_LSUPER,
    WUI_TK_UI_KEY_LHYPER,
    WUI_TK_UI_KEY_LMETA,
    WUI_TK_UI_KEY_RSHIFT,
    WUI_TK_UI_KEY_RCTRL,
    WUI_TK_UI_KEY_RALT,
    WUI_TK_UI_KEY_RSUPER,
    WUI_TK_UI_KEY_RHYPER,
    WUI_TK_UI_KEY_RMETA,
    WUI_TK_UI_KEY_ISO_LEVEL3_SHIFT,
    WUI_TK_UI_KEY_ISO_LEVEL5_SHIFT,
    WUI_TK_UI_KEY_CHAR
} wui_tk_ui_key;

/* Text movement and word/line selection granularity. */
typedef enum wui_tk_edit_unit {
    WUI_TK_EDIT_CHARACTER = 0,
    WUI_TK_EDIT_WORD = 1,
    WUI_TK_EDIT_WORD_END = 2,
    WUI_TK_EDIT_LINE = 3
} wui_tk_edit_unit;

/* Platform editing keymap convention. */
typedef enum wui_tk_edit_bindings {
    WUI_TK_EDIT_BINDINGS_DEFAULT = 0,
    WUI_TK_EDIT_BINDINGS_MACOS = 1
} wui_tk_edit_bindings;

/* Semantic text editing command resolved from keyboard chords. */
typedef enum wui_tk_edit_command {
    WUI_TK_EDIT_NONE = 0,
    WUI_TK_EDIT_START,
    WUI_TK_EDIT_END,
    WUI_TK_EDIT_LEFT,
    WUI_TK_EDIT_RIGHT,
    WUI_TK_EDIT_DELETE_BACK,
    WUI_TK_EDIT_DELETE_FORWARD,
    WUI_TK_EDIT_SELECT_ALL,
    WUI_TK_EDIT_COPY,
    WUI_TK_EDIT_CUT,
    WUI_TK_EDIT_PASTE,
    WUI_TK_EDIT_UNDO,
    WUI_TK_EDIT_REDO,
    WUI_TK_EDIT_KILL_START,
    WUI_TK_EDIT_KILL_END,
    WUI_TK_EDIT_KILL_WORD,
    WUI_TK_EDIT_YANK,
    WUI_TK_EDIT_TRANSPOSE
} wui_tk_edit_command;

/* Key transition kind for retained UI events. */
typedef enum wui_tk_ui_key_action {
    WUI_TK_UI_KEY_PRESS = 0,
    WUI_TK_UI_KEY_REPEAT = 1,
    WUI_TK_UI_KEY_RELEASE = 2
} wui_tk_ui_key_action;

/* Returns the edit unit selected by modifier mask mods under bindings. */
static inline wui_tk_edit_unit wui_tk_edit_unit_for_mods(
    unsigned mods,
    wui_tk_edit_bindings bindings) {
    if (bindings == WUI_TK_EDIT_BINDINGS_MACOS) {
        if ((mods & WUI_TK_UI_MOD_SUPER) != 0u) {
            return WUI_TK_EDIT_LINE;
        }
        if ((mods & WUI_TK_UI_MOD_ALT) != 0u) {
            return WUI_TK_EDIT_WORD_END;
        }
    } else if ((mods & WUI_TK_UI_MOD_CTRL) != 0u) {
        return WUI_TK_EDIT_WORD;
    }
    return WUI_TK_EDIT_CHARACTER;
}

/* Resolves an editing command for key, Unicode scalar text, and mods under bindings. */
static inline wui_tk_edit_command wui_tk_edit_command_for_key(
    wui_tk_ui_key key,
    uint32_t text,
    unsigned mods,
    wui_tk_edit_bindings bindings) {
    unsigned primary = bindings == WUI_TK_EDIT_BINDINGS_MACOS ? WUI_TK_UI_MOD_SUPER : WUI_TK_UI_MOD_CTRL;
    if ((mods & (WUI_TK_UI_MOD_CTRL | WUI_TK_UI_MOD_ALT | WUI_TK_UI_MOD_SUPER)) == primary &&
        key == WUI_TK_UI_KEY_CHAR) {
        uint32_t lc = (text >= 'A' && text <= 'Z') ? (text + 'a' - 'A') : text;
        switch (lc) {
        case 'a': return WUI_TK_EDIT_SELECT_ALL;
        case 'c': return WUI_TK_EDIT_COPY;
        case 'x': return WUI_TK_EDIT_CUT;
        case 'v': return WUI_TK_EDIT_PASTE;
        case 'z': return (mods & WUI_TK_UI_MOD_SHIFT) ? WUI_TK_EDIT_REDO : WUI_TK_EDIT_UNDO;
        case 'y':
            if (bindings == WUI_TK_EDIT_BINDINGS_DEFAULT) {
                return WUI_TK_EDIT_REDO;
            }
            break;
        default: break;
        }
    }
    if (bindings == WUI_TK_EDIT_BINDINGS_MACOS) {
        if (key == WUI_TK_UI_KEY_UP && (mods & WUI_TK_UI_MOD_SUPER)) return WUI_TK_EDIT_START;
        if (key == WUI_TK_UI_KEY_DOWN && (mods & WUI_TK_UI_MOD_SUPER)) return WUI_TK_EDIT_END;
        if ((mods & (WUI_TK_UI_MOD_CTRL | WUI_TK_UI_MOD_ALT | WUI_TK_UI_MOD_SUPER)) == WUI_TK_UI_MOD_CTRL &&
            key == WUI_TK_UI_KEY_CHAR) {
            uint32_t lc = (text >= 'A' && text <= 'Z') ? (text + 'a' - 'A') : text;
            switch (lc) {
            case 'a': case 'p': return WUI_TK_EDIT_START;
            case 'e': case 'n': return WUI_TK_EDIT_END;
            case 'b': return WUI_TK_EDIT_LEFT;
            case 'f': return WUI_TK_EDIT_RIGHT;
            case 'h': return WUI_TK_EDIT_DELETE_BACK;
            case 'd': return WUI_TK_EDIT_DELETE_FORWARD;
            case 'k': return WUI_TK_EDIT_KILL_END;
            case 'u': return WUI_TK_EDIT_KILL_START;
            case 'w': return WUI_TK_EDIT_KILL_WORD;
            case 'y': return WUI_TK_EDIT_YANK;
            case 't': return WUI_TK_EDIT_TRANSPOSE;
            default: break;
            }
        }
    }
    return WUI_TK_EDIT_NONE;
}

/* Pointer event sub-kinds dispatched to a retained surface. */
typedef enum wui_tk_pointer_kind {
    WUI_TK_POINTER_NONE = 0,
    WUI_TK_POINTER_PRESS = 1,
    WUI_TK_POINTER_RELEASE = 2,
    WUI_TK_POINTER_MOTION = 3,
    WUI_TK_POINTER_SCROLL = 4,
    WUI_TK_POINTER_LEAVE = 5
} wui_tk_pointer_kind;

/* Retained surface event categories. */
typedef enum wui_tk_event_kind {
    WUI_TK_EVENT_NONE = 0,
    WUI_TK_EVENT_POINTER = 1,
    WUI_TK_EVENT_KEY = 2,
    WUI_TK_EVENT_TEXT = 3,
    WUI_TK_EVENT_FOCUS_IN = 4,
    WUI_TK_EVENT_FOCUS_OUT = 5,
    WUI_TK_EVENT_CAPTURE_LOST = 6,
    WUI_TK_EVENT_WINDOW_FOCUS = 7,
    WUI_TK_EVENT_PASTE = 8,
    WUI_TK_EVENT_SHORTCUT = 9,
    WUI_TK_EVENT_DROP_FILES = 10,
    WUI_TK_EVENT_DRAG_ENTER = 11,
    WUI_TK_EVENT_DRAG_OVER = 12,
    WUI_TK_EVENT_DRAG_LEAVE = 13,
    WUI_TK_EVENT_DROP = 14,
    WUI_TK_EVENT_COMPOSITION = 15,
    WUI_TK_EVENT_TEXT_EDIT = 16
} wui_tk_event_kind;

/* Pointer input payload for wui_tk_ui_event. */
typedef struct wui_tk_pointer_event {
    wui_tk_vec2i pos;
    uint32_t kind;
    uint32_t button;
    uint32_t mods;
    /* Both axes can move in one event. Positive x means right and positive
     * y means up. Axes alone report device pixels unless notches is set.
     * The scalar fields describe just the dominant axis. Use the scroll
     * helpers below to get the change in content offset on both axes. */
    float scroll_x;
    float scroll_y;
    int32_t scroll_lines;
    /* Fractional lines or notches, or device pixels when scroll_is_distance. */
    float scroll_delta;
    wui_tk_pointer_pen pen;
    uint8_t device;
    /* Host-reported consecutive click count on press or release; 0 when unreported. */
    uint8_t clicks;
    /* True when a scroll event counts wheel notches rather than a distance. */
    bool notches;
    bool scroll_is_distance;
} wui_tk_pointer_event;

static inline bool wui_tk_pointer_is_button_press(const wui_tk_pointer_event *p) {
    return p && p->kind == WUI_TK_POINTER_PRESS && p->button < (uint32_t)WUI_TK_POINTER_WHEEL_UP;
}

static inline bool wui_tk_pointer_is_horizontal_wheel(const wui_tk_pointer_event *p) {
    return p && wui_tk_pointer_wheel_is_horizontal((int)p->button);
}

/* Key input payload for wui_tk_ui_event. */
typedef struct wui_tk_key_event {
    uint32_t keycode;
    uint32_t mods;
    uint8_t pressed;
    uint8_t repeat;
    uint8_t reserved[2];
    const void *native;
    uint32_t text;
    uint8_t key;
    uint8_t edit_unit;
    uint8_t edit_command;
    uint8_t action;
    uint8_t text_deferred;
    uint8_t reserved2[3];
} wui_tk_key_event;

/* Input method composition or replacement text event payload. */
typedef struct wui_tk_ime_text_event {
    const char *data;
    size_t len;
    int32_t begin;
    int32_t end;
    uint64_t revision;
} wui_tk_ime_text_event;

/* Drag-and-drop payload source queried lazily by drop targets. */
typedef struct wui_tk_drop_source {
    bool (*read)(void *userdata, const char *mime, const char **data, size_t *len);
    void *userdata;
} wui_tk_drop_source;

/* Drag-enter/over/leave/drop event payload in surface coordinates. */
typedef struct wui_tk_drag_event {
    const char *const *mimes;
    size_t mime_count;
    const char *mime;
    const char *data;
    size_t len;
    const wui_tk_drop_source *source;
    wui_tk_vec2i pos;
} wui_tk_drag_event;

/* Shortcut command event payload. */
typedef struct wui_tk_shortcut_event {
    int32_t action;
    uint32_t edit;
} wui_tk_shortcut_event;

/* Returns the length of the MIME type token prior to ';' or space. */
static inline size_t wui_tk_mime_type_length(const char *mime) {
    size_t n = 0u;
    if (!mime) {
        return 0u;
    }
    while (mime[n] && mime[n] != ';' && mime[n] != ' ') {
        n++;
    }
    return n;
}

/* Returns the length of the major type before '/' (or len when absent). */
static inline size_t wui_tk_mime_major_length(const char *type, size_t len) {
    size_t n = 0u;
    while (n < len && type[n] != '/') {
        n++;
    }
    return n;
}

/* ASCII case-insensitive equality for MIME type components. */
static inline bool wui_tk_mime_part_eq(const char *a, size_t alen, const char *b, size_t blen) {
    if (alen != blen) {
        return false;
    }
    for (size_t i = 0u; i < alen; i++) {
        char ca = a[i];
        char cb = b[i];
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca + ('a' - 'A'));
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb + ('a' - 'A'));
        if (ca != cb) {
            return false;
        }
    }
    return true;
}

/* True when c ends a MIME type: NUL, a parameter separator, or a space. */
static inline bool wui_tk_mime_type_end(char c) {
    return c == '\0' || c == ';' || c == ' ';
}

/* Returns c folded to ASCII lowercase. */
static inline char wui_tk_mime_fold(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

/* RFC 6838 MIME offer matching with wildcard support ('*' or 'type/...'). */
static inline bool wui_tk_mime_offer_matches(const char *offer, const char *mime) {
    /* Each read follows a check that the previous character was not a
     * terminator. Indexing by precomputed lengths instead trips GCC's
     * -Warray-bounds at -O3 when callers pass short literals. */
    if (!offer || !mime || wui_tk_mime_type_end(offer[0]) || wui_tk_mime_type_end(mime[0])) {
        return false;
    }
    if (offer[0] == '*' && wui_tk_mime_type_end(offer[1])) {
        return true;
    }
    const char *o = offer;
    const char *m = mime;
    bool major_star = (o[0] == '*' && o[1] == '/');
    if (major_star) {
        o++;
        while (!wui_tk_mime_type_end(*m) && *m != '/') {
            m++;
        }
    } else {
        while (!wui_tk_mime_type_end(*o) && *o != '/' &&
               !wui_tk_mime_type_end(*m) && *m != '/' &&
               wui_tk_mime_fold(*o) == wui_tk_mime_fold(*m)) {
            o++;
            m++;
        }
        bool o_stop = wui_tk_mime_type_end(*o) || *o == '/';
        bool m_stop = wui_tk_mime_type_end(*m) || *m == '/';
        if (!o_stop || !m_stop) {
            return false;
        }
    }
    /* o and m now point at '/' or at the end of their major types. */
    if (*o != '/') {
        return *m != '/';
    }
    o++;
    bool sub_star = (o[0] == '*' && wui_tk_mime_type_end(o[1]));
    if (major_star && sub_star) {
        return true;
    }
    if (*m != '/') {
        return false;
    }
    m++;
    if (sub_star) {
        return !wui_tk_mime_type_end(*m);
    }
    while (!wui_tk_mime_type_end(*o) && !wui_tk_mime_type_end(*m) &&
           wui_tk_mime_fold(*o) == wui_tk_mime_fold(*m)) {
        o++;
        m++;
    }
    return wui_tk_mime_type_end(*o) && wui_tk_mime_type_end(*m);
}

/* Returns true when drag offers a MIME type matching mime. */
static inline bool wui_tk_drag_offers(const wui_tk_drag_event *drag, const char *mime) {
    if (!drag || !mime) {
        return false;
    }
    for (size_t i = 0u; i < drag->mime_count; i++) {
        const char *offer = drag->mimes[i];
        if (offer && wui_tk_mime_offer_matches(offer, mime)) {
            return true;
        }
    }
    return false;
}

/* Reads payload for mime from drag's source into *data and *len. */
static inline bool wui_tk_drag_event_read(
    const wui_tk_drag_event *drag,
    const char *mime,
    const char **data,
    size_t *len) {
    if (!drag || !mime || !drag->source || !drag->source->read) {
        return false;
    }
    const char *out = NULL;
    size_t size = 0u;
    if (!drag->source->read(drag->source->userdata, mime, &out, &size) || !out) {
        return false;
    }
    if (data) *data = out;
    if (len) *len = size;
    return true;
}

/* Tagged union event dispatched through wui_tk_surface_dispatch(). */
typedef union wui_tk_event_payload {
    wui_tk_pointer_event pointer;
    wui_tk_key_event key;
    wui_tk_str text;
    uint8_t window_focused;
    wui_tk_ime_text_event ime;
    wui_tk_drag_event drag;
    wui_tk_shortcut_event shortcut;
} wui_tk_event_payload;

/* Flag of a WUI_TK_EVENT_PASTE event whose text lists the absolute paths of copied files, one per line, without
 * quotes. A widget that ignores the flag pastes the paths as text. */
#define WUI_TK_PASTE_FILE_PATHS (1u << 0)

/* Input or lifecycle event dispatched to a retained surface and widget subtree. flags contains WUI_TK_PASTE_* bits
 * for WUI_TK_EVENT_PASTE and is 0 for every other kind. */
typedef struct wui_tk_ui_event {
    uint64_t time_ms;
    uint32_t kind;
    uint32_t flags;
    wui_tk_event_payload data;
} wui_tk_ui_event;

static inline wui_tk_ui_event wui_tk_ui_event_pointer(wui_tk_pointer_event p, uint64_t time_ms) {
    wui_tk_ui_event ev = WUI_TK_VIEW_ZERO_;
    ev.time_ms = time_ms;
    ev.kind = WUI_TK_EVENT_POINTER;
    ev.data.pointer = p;
    return ev;
}

static inline wui_tk_ui_event wui_tk_ui_event_key(wui_tk_key_event k, uint64_t time_ms) {
    wui_tk_ui_event ev = WUI_TK_VIEW_ZERO_;
    ev.time_ms = time_ms;
    ev.kind = WUI_TK_EVENT_KEY;
    ev.data.key = k;
    return ev;
}

static inline wui_tk_ui_event wui_tk_ui_event_focus(bool focused, uint64_t time_ms) {
    wui_tk_ui_event ev = WUI_TK_VIEW_ZERO_;
    ev.time_ms = time_ms;
    ev.kind = focused ? WUI_TK_EVENT_FOCUS_IN : WUI_TK_EVENT_FOCUS_OUT;
    return ev;
}

static inline wui_tk_ui_event wui_tk_ui_event_text(const char *data, size_t len, uint64_t time_ms) {
    wui_tk_ui_event ev = WUI_TK_VIEW_ZERO_;
    ev.time_ms = time_ms;
    ev.kind = WUI_TK_EVENT_TEXT;
    ev.data.text = wui_tk_str_from(data, len);
    return ev;
}

static inline wui_tk_ui_event wui_tk_ui_event_paste(const char *data, size_t len, uint64_t time_ms) {
    wui_tk_ui_event ev = WUI_TK_VIEW_ZERO_;
    ev.time_ms = time_ms;
    ev.kind = WUI_TK_EVENT_PASTE;
    ev.data.text = wui_tk_str_from(data, len);
    return ev;
}

static inline wui_tk_ui_event wui_tk_ui_event_shortcut(
    int32_t action,
    wui_tk_edit_command edit,
    uint64_t time_ms) {
    wui_tk_ui_event ev = WUI_TK_VIEW_ZERO_;
    ev.time_ms = time_ms;
    ev.kind = WUI_TK_EVENT_SHORTCUT;
    ev.data.shortcut.action = action;
    ev.data.shortcut.edit = (uint32_t)edit;
    return ev;
}

static inline wui_tk_ui_event wui_tk_ui_event_drop_files(
    const char *data,
    size_t len,
    uint64_t time_ms) {
    wui_tk_ui_event ev = WUI_TK_VIEW_ZERO_;
    ev.time_ms = time_ms;
    ev.kind = WUI_TK_EVENT_DROP_FILES;
    ev.data.text = wui_tk_str_from(data, len);
    return ev;
}

static inline wui_tk_ui_event wui_tk_ui_event_composition(
    const wui_tk_ime_text_event *ime,
    uint64_t time_ms) {
    wui_tk_ui_event ev = WUI_TK_VIEW_ZERO_;
    ev.time_ms = time_ms;
    ev.kind = WUI_TK_EVENT_COMPOSITION;
    if (ime) ev.data.ime = *ime;
    return ev;
}

static inline wui_tk_ui_event wui_tk_ui_event_text_edit(
    const wui_tk_ime_text_event *ime,
    uint64_t time_ms) {
    wui_tk_ui_event ev = WUI_TK_VIEW_ZERO_;
    ev.time_ms = time_ms;
    ev.kind = WUI_TK_EVENT_TEXT_EDIT;
    if (ime) ev.data.ime = *ime;
    return ev;
}

static inline wui_tk_ui_event wui_tk_ui_event_drag(
    wui_tk_event_kind kind,
    const wui_tk_drag_event *drag,
    uint64_t time_ms) {
    wui_tk_ui_event ev = WUI_TK_VIEW_ZERO_;
    ev.time_ms = time_ms;
    ev.kind = (uint32_t)kind;
    if (drag) ev.data.drag = *drag;
    return ev;
}

static inline wui_tk_ui_event wui_tk_ui_event_window_focus(bool focused, uint64_t time_ms) {
    wui_tk_ui_event ev = WUI_TK_VIEW_ZERO_;
    ev.time_ms = time_ms;
    ev.kind = WUI_TK_EVENT_WINDOW_FOCUS;
    ev.data.window_focused = focused ? 1u : 0u;
    return ev;
}

/* Callback invoked when a widget receives an event directly. */
typedef bool (*wui_tk_event_fn)(
    struct wui_tk_widget *widget,
    const wui_tk_ui_event *event,
    void *userdata);

/* Key-capture callback invoked top-down prior to bubbling. */
typedef bool (*wui_tk_capture_fn)(
    struct wui_tk_widget *widget,
    const wui_tk_ui_event *event,
    void *userdata);


/* Measure min/max bounds passed during two-pass layout. */
typedef struct wui_tk_constraints {
    wui_tk_vec2i min;
    wui_tk_vec2i max;
} wui_tk_constraints;

static inline wui_tk_constraints wui_tk_constraints_unbounded(void) {
    wui_tk_constraints c = WUI_TK_VIEW_ZERO_;
    c.max = wui_tk_vec2i_make(INT32_MAX, INT32_MAX);
    return c;
}

static inline wui_tk_vec2i wui_tk_constraints_clamp(
    wui_tk_constraints constraints,
    wui_tk_vec2i size) {
    return wui_tk_vec2i_clamp(size, constraints.min, constraints.max);
}

/* Overlay / out-of-flow placement strategy inside parent or surface bounds. */
typedef enum wui_tk_place_kind {
    WUI_TK_PLACE_FILL = 0,
    WUI_TK_PLACE_BELOW = 1,
    WUI_TK_PLACE_RIGHT = 2,
    WUI_TK_PLACE_AT = 3,
    WUI_TK_PLACE_CENTER = 4
} wui_tk_place_kind;

typedef struct wui_tk_placement {
    wui_tk_rect2i anchor;
    int32_t gap;
    float y_fraction;
    uint8_t kind;
    uint8_t reserved[3];
} wui_tk_placement;

/* Places popup of size below anchor, flipping above flip_to if clipped at extent bottom. */
WUI_TK_EXPORT wui_tk_rect2i wui_tk_anchor_place_below(
    wui_tk_vec2i anchor,
    wui_tk_vec2i size,
    int32_t gap,
    int32_t flip_to,
    wui_tk_rect2i extent);

/* Places submenu of size to the right of anchor, flipping left of flip_to if clipped. */
WUI_TK_EXPORT wui_tk_rect2i wui_tk_anchor_place_right(
    wui_tk_vec2i anchor,
    wui_tk_vec2i size,
    int32_t gap,
    int32_t flip_to,
    wui_tk_vec2i extent);

/* Retained widget paint context in widget-local pixel coordinates. */
typedef struct wui_tk_paint_context {
    wui_tk_scene *scene;
    wui_tk_vec2i size;
    /* Widget being painted, which supplies the font session, the scale context, and the
     * inherited font properties of wui_tk_paint_text_run(). NULL selects cell metrics at the
     * default scale. */
    const struct wui_tk_widget *widget;
} wui_tk_paint_context;

/* Resolved CSS box painting parameters (fill, border, corner radius, shadow). */
typedef struct wui_tk_paint_box_style {
    wui_tk_color bg_color;
    wui_tk_color border_color;
    int32_t border_width;
    wui_tk_insets2i border_insets;
    int32_t radius;
    wui_tk_color shadow_color;
    wui_tk_vec2i shadow_offset;
    int32_t shadow_blur;
} wui_tk_paint_box_style;

/* Writes the shadow offset, blur, and color resolved from style at scale into out; the
 * radius argument does not affect the result. Returns false when style or out is NULL, when
 * style sets no shadow, or when the resolved shadow color is transparent. */
WUI_TK_EXPORT bool wui_tk_paint_shadow_style_of(
    const wui_tk_css_style *style,
    const wui_tk_css_scale_ctx *scale,
    int32_t radius,
    wui_tk_paint_box_style *out);

/* Paints the shadow of style, translated by its shadow offset, over local. Returns true
 * without painting when paint or style is NULL or the shadow color is transparent. */
WUI_TK_EXPORT bool wui_tk_paint_box_shadow(
    wui_tk_paint_context *paint,
    wui_tk_rect2i local,
    const wui_tk_paint_box_style *style);

/* Returns the paint box style resolved from style at scale, with the effective opacity
 * applied to the background, border, and shadow colors. Returns a zeroed style when style
 * is NULL. */
WUI_TK_EXPORT wui_tk_paint_box_style wui_tk_paint_box_style_of(
    const wui_tk_css_style *style,
    const wui_tk_css_scale_ctx *scale);

/* Paints the border and background of style inside local and, on success, writes the inset
 * fill rectangle to out_fill when out_fill is non-NULL. Returns false when paint, style, or
 * the paint scene is NULL or the scene overflows. */
WUI_TK_EXPORT bool wui_tk_paint_box(
    wui_tk_paint_context *paint,
    wui_tk_rect2i local,
    const wui_tk_paint_box_style *style,
    wui_tk_rect2i *out_fill);

/* Returns the paint bounds rectangle with its origin at (0, 0) and the size of paint.
 * Returns an empty rectangle when paint is NULL. */
WUI_TK_EXPORT wui_tk_rect2i wui_tk_paint_bounds(const wui_tk_paint_context *paint);
/* Pushes local as the current clip rectangle on the paint scene. Returns false when paint
 * is NULL or the scene rejects the clip. */
WUI_TK_EXPORT bool wui_tk_paint_push_clip(wui_tk_paint_context *paint, wui_tk_rect2i local);
/* Pops the most recently pushed clip rectangle from the paint scene. Returns false when
 * paint is NULL or the scene has no clip to pop. */
WUI_TK_EXPORT bool wui_tk_paint_pop_clip(wui_tk_paint_context *paint);
/* Records a filled rectangle at local with color in the paint scene. Returns false when
 * paint is NULL or the scene fails to record the rectangle. */
WUI_TK_EXPORT bool wui_tk_paint_rect(wui_tk_paint_context *paint, wui_tk_rect2i local, wui_tk_color color);
/* Records a rectangle outline at local with the given stroke width and color in the paint
 * scene. Returns false when paint is NULL or the scene fails to record the outline. */
WUI_TK_EXPORT bool wui_tk_paint_rect_stroke(wui_tk_paint_context *paint, wui_tk_rect2i local, int32_t width, wui_tk_color color);
/* Records a rounded rectangle at local with the given corner radius and color in the paint
 * scene. Returns false when paint is NULL or the scene fails to record the rectangle. */
WUI_TK_EXPORT bool wui_tk_paint_rounded_rect(wui_tk_paint_context *paint, wui_tk_rect2i local, int32_t radius, wui_tk_color color);
/* Records a shadow for local with the given corner radius and blur and with color in the
 * paint scene. Returns false when paint is NULL or the scene fails to record the shadow. */
WUI_TK_EXPORT bool wui_tk_paint_shadow(wui_tk_paint_context *paint, wui_tk_rect2i local, int32_t radius, int32_t blur, wui_tk_color color);
/* Records image at position local in the paint scene. Returns false when paint is NULL or
 * the scene fails to record the image. */
WUI_TK_EXPORT bool wui_tk_paint_image(wui_tk_paint_context *paint, wui_tk_vec2i local, const wui_tk_image_ref *image);
/* Records cell-grid text over local with the given grid text style and color in the paint
 * scene. Returns false when paint is NULL or the scene fails to record the text. */
WUI_TK_EXPORT bool wui_tk_paint_text(wui_tk_paint_context *paint, wui_tk_rect2i local, wui_tk_grid_text_style style, wui_tk_color color, wui_tk_str text);

/* Records UTF-8 text in widget-local pixels with the font that the CSS font properties
 * (font-family, font-size, font-weight, font-style, and line-height) of style select; the
 * style of paint->widget supplies the properties that style does not set, and NULL style
 * selects that widget style. Pass the resolved style of the widget or of one of its parts
 * (wui_tk_widget_part()). Lines start at the left edge of local and do not wrap; a line feed
 * starts a new line. Text without a line feed centers its capital letters vertically in
 * local, and text with line feeds starts at the top of local. The function does not clip the
 * text to local; push a clip (wui_tk_paint_push_clip()) to bound it. When the surface of
 * paint->widget has a font session (wui_tk_surface_set_fonts()), the function records a
 * pixel-space text run (WUI_TK_OP_TEXT_RUN); otherwise, it records cell-grid text
 * (WUI_TK_OP_GRID_TEXT) with the cell metrics of the widget's scale context, ignoring the
 * CSS font properties. Measure the text with the font style that
 * wui_tk_widget_get_font_style() writes. Returns true when the text is recorded or there is
 * nothing to record (empty text, empty local, or a transparent color), and false when paint
 * is NULL, text.data is NULL with a nonzero text.len, or the scene fails to record the
 * text. */
WUI_TK_EXPORT bool wui_tk_paint_text_run(
    wui_tk_paint_context *paint,
    wui_tk_rect2i local,
    const wui_tk_css_style *style,
    wui_tk_color color,
    wui_tk_str text);


typedef struct wui_tk_text_select {
    size_t caret;
    size_t anchor;
    size_t gesture_start;
    size_t gesture_end;
    wui_tk_vec2i press_pos;
    wui_tk_vec2i click_pos;
    uint64_t click_at;
    uint32_t clicks;
    bool pressed;
    bool dragged;
    bool selects;
} wui_tk_text_select;

/* Pointer press parameters passed to wui_tk_text_select_press(). */
typedef struct wui_tk_text_select_click {
    wui_tk_vec2i pos;
    uint64_t time_ms;
    size_t offset;
    uint32_t interval_ms;
    int32_t threshold_px;
    unsigned mods;
    /* Host-reported click count; 0 derives consecutive clicks from timing and distance. */
    uint32_t clicks;
    bool selects;
    /* Enables the four-click cycle (caret, word, line, and all); false uses three clicks. */
    bool multiline;
} wui_tk_text_select_click;

/* Zeroes sel, clearing the caret, the anchor, and the gesture and click state. Accepts NULL
 * sel as a no-op. */
WUI_TK_EXPORT void wui_tk_text_select_clear(wui_tk_text_select *sel);
/* Ends the current press gesture in sel by clearing the pressed and dragged flags and the
 * click count, while preserving the caret and the anchor. Accepts NULL sel as a no-op. */
WUI_TK_EXPORT void wui_tk_text_select_end(wui_tk_text_select *sel);
/* Sets the caret of sel to offset and, unless extend is true, sets the anchor to the same
 * offset. Accepts NULL sel as a no-op. */
WUI_TK_EXPORT void wui_tk_text_select_to(wui_tk_text_select *sel, size_t offset, bool extend);
/* Moves the caret of sel through text by one edit unit in the backward or forward direction
 * and updates the anchor unless extend is true; without extend, a character move collapses
 * an existing selection to its start or end. Accepts NULL sel as a no-op. */
WUI_TK_EXPORT void wui_tk_text_select_move(
    wui_tk_text_select *sel,
    const char *text,
    size_t len,
    wui_tk_edit_unit unit,
    bool backward,
    bool extend);
/* Selects the whole range of length len by setting the anchor of sel to 0 and the caret to
 * len. Accepts NULL sel as a no-op. */
WUI_TK_EXPORT void wui_tk_text_select_all(wui_tk_text_select *sel, size_t len);
/* Sets the anchor and caret of sel from start and end, clamped to UTF-8 boundaries in text
 * of length len; when start equals end, sets both to the clamped caret. Accepts NULL sel as
 * a no-op. */
WUI_TK_EXPORT void wui_tk_text_select_apply(
    wui_tk_text_select *sel,
    const char *text,
    size_t len,
    size_t start,
    size_t end,
    size_t caret);
/* Starts a selection press in sel from click, deriving the click count from click->clicks
 * or from timing and distance and selecting the clicked unit on repeated selecting clicks.
 * A single selecting click moves the caret to the clamped click offset, extending the
 * selection when Shift is held, and a non-selecting click collapses the caret and anchor to
 * that offset; accepts NULL sel or click as a no-op. */
WUI_TK_EXPORT void wui_tk_text_select_press(
    wui_tk_text_select *sel,
    const char *text,
    size_t len,
    const wui_tk_text_select_click *click);
/* Continues the press gesture in sel to offset at pos, updating the selection once the
 * pointer moves beyond threshold_px from the press position. Returns false when sel is NULL
 * or not pressed, when the threshold is not crossed, or when the gesture does not select. */
WUI_TK_EXPORT bool wui_tk_text_select_drag(
    wui_tk_text_select *sel,
    const char *text,
    size_t len,
    size_t offset,
    wui_tk_vec2i pos,
    int32_t threshold_px);
/* Ends the pressed state of sel while preserving the caret, the anchor, and the click
 * count. Accepts NULL sel as a no-op. */
WUI_TK_EXPORT void wui_tk_text_select_release(wui_tk_text_select *sel);
/* Writes the selected range of sel in order to start and end when those pointers are
 * non-NULL. Returns false when sel is NULL or the anchor equals the caret. */
WUI_TK_EXPORT bool wui_tk_text_select_range(
    const wui_tk_text_select *sel,
    size_t *start,
    size_t *end);


typedef uint32_t wui_tk_part_id;

/* Returns the interned part ID for name, copying name into the part table on first use.
 * Returns 0 when name is NULL or empty or allocation fails. */
WUI_TK_EXPORT wui_tk_part_id wui_tk_part_intern(const char *name);
/* Returns the borrowed interned name for part, valid until wui_tk_part_shutdown(). Returns
 * NULL when part is 0. */
WUI_TK_EXPORT const char *wui_tk_part_name(wui_tk_part_id part);
/* Returns the current part table epoch, which wui_tk_part_shutdown() increments when it
 * releases the table. */
WUI_TK_EXPORT uint32_t wui_tk_part_epoch(void);
/* Releases the interned part name table and increments the part epoch. */
WUI_TK_EXPORT void wui_tk_part_shutdown(void);

typedef struct wui_tk_part_slot {
    struct wui_tk_part_slot *next;
    uint64_t context_generation;
    uint64_t style_generation;
    wui_tk_part_id part;
    uint32_t pseudo;
    bool valid;
    wui_tk_css_style style;
} wui_tk_part_slot;

typedef struct wui_tk_style_context {
    const wui_tk_css_sheet *sheet;
    const wui_tk_css_sheet *host_sheet;
    const wui_tk_css_sheet *overlay_sheet;
    wui_tk_css_sheet *owned_sheet;
    uint64_t generation;
    wui_tk_css_scale_ctx scale;
    wui_tk_css_element *path;
    size_t path_count;
    size_t path_cap;
} wui_tk_style_context;

/* Initializes context as an empty style context with the default CSS scale and generation
 * 1. Accepts NULL context as a no-op. */
WUI_TK_EXPORT void wui_tk_style_context_init(wui_tk_style_context *context);
/* Releases the owned sheet and the element path owned by context and clears its sheet
 * pointers. Accepts NULL context as a no-op. */
WUI_TK_EXPORT void wui_tk_style_context_destroy(wui_tk_style_context *context);
/* Sets the borrowed host sheet of context, rebuilds the merged sheet, and increments the
 * context generation. Accepts NULL context as a no-op. */
WUI_TK_EXPORT void wui_tk_style_context_set_sheet(
    wui_tk_style_context *context,
    const wui_tk_css_sheet *sheet);
/* Sets the borrowed overlay sheet of context, rebuilds the merged sheet, and increments the
 * context generation. Accepts NULL context as a no-op. */
WUI_TK_EXPORT void wui_tk_style_context_set_overlay_sheet(
    wui_tk_style_context *context,
    const wui_tk_css_sheet *sheet);
/* Applies wui_tk_css_scale_set() and clears a nonpositive or nonfinite font_size.
 * Increments the generation when the stored scale changes. Accepts NULL. */
WUI_TK_EXPORT void wui_tk_style_context_set_scale(
    wui_tk_style_context *context,
    wui_tk_css_scale_ctx scale);
/* Returns the merged sheet of context. Returns the default sheet when context or its merged
 * sheet is NULL. */
WUI_TK_EXPORT const wui_tk_css_sheet *wui_tk_style_context_sheet(
    const wui_tk_style_context *context);
/* Resolves the style for class_name and pseudo_flags in the sheet of context and returns
 * the resolved style by value. */
WUI_TK_EXPORT wui_tk_css_style wui_tk_style_context_style(
    const wui_tk_style_context *context,
    const char *class_name,
    unsigned pseudo_flags);
/* Returns the generation of context, reporting a stored generation of 0 as 1. Returns 0
 * when context is NULL. */
WUI_TK_EXPORT uint64_t wui_tk_style_context_generation(
    const wui_tk_style_context *context);
/* Applies the styles of context to the subtree rooted at root, without a font parent. */
WUI_TK_EXPORT void wui_tk_style_context_apply(
    wui_tk_style_context *context,
    struct wui_tk_widget *root);

/* Resolves and caches a sub-part style on widget for interned part and pseudo_flags. */
WUI_TK_EXPORT wui_tk_css_style wui_tk_widget_part(
    const struct wui_tk_widget *widget,
    wui_tk_part_id part,
    unsigned pseudo_flags);

/* Resolves a sub-part style on widget by CSS class name without interning. */
WUI_TK_EXPORT wui_tk_css_style wui_tk_widget_part_style(
    const struct wui_tk_widget *widget,
    const char *class_name,
    unsigned pseudo_flags);

/* Returns widget's currently resolved style if valid, or NULL. */
WUI_TK_EXPORT const wui_tk_css_style *wui_tk_widget_resolved_style(
    const struct wui_tk_widget *widget);

/* Writes to astyle the font style that wui_tk_paint_text_run() uses for widget with the CSS
 * font properties of style, and writes the line height in physical pixels to
 * aline_height_px when it is non-NULL. The resolved style of widget supplies the font
 * properties that style does not set, and NULL style selects that widget style. Pass astyle
 * with the font session of the widget's surface (wui_tk_surface_fonts()) to the measurement
 * helpers of wui_tk/font.h. astyle->family borrows the font-family string of style, or of
 * the widget style when style does not set font-family; it stays valid while that style is
 * unchanged, and the widget style changes in the style pass of the surface. Call on the UI
 * thread after the surface has resolved the widget style, such as in a measure, layout, or
 * paint callback.
 * Errors: WUI_TK_ERR_INVALID_ARG when widget or astyle is NULL; WUI_TK_ERR_UNSUPPORTED when
 * widget is not attached to a surface with a font session, so its text uses cell metrics. On
 * failure, *astyle and *aline_height_px are zeroed. */
WUI_TK_EXPORT wui_tk_status wui_tk_widget_get_font_style(
    const struct wui_tk_widget *widget,
    const wui_tk_css_style *style,
    wui_tk_font_text_style *astyle,
    float *aline_height_px);


#define WUI_TK_CONTAINER_OF(ptr, type, member) \
    ((type *)((char *)(ptr) - offsetof(type, member)))
#define WUI_TK_WIDGET(w) (&(w)->widget)

/* Work requested by a widget change. Measurement also invalidates layout. */
typedef enum wui_tk_widget_invalidation {
    WUI_TK_WIDGET_INVALIDATE_NONE = 0,
    WUI_TK_WIDGET_INVALIDATE_MEASURE = 1 << 0,
    WUI_TK_WIDGET_INVALIDATE_LAYOUT = 1 << 1,
    WUI_TK_WIDGET_INVALIDATE_PAINT = 1 << 2
} wui_tk_widget_invalidation;

/* Logical size limits. A positive infinite maximum means unbounded. */
typedef struct wui_tk_constraintsf {
    wui_tk_vec2f min;
    wui_tk_vec2f max;
} wui_tk_constraintsf;

/* Logical input borrowed during an event callback. pos is local for pointer
 * and drag events. scroll carries fractional lines or wheel notches
 * without display scaling. When scroll_is_distance is true, it carries a
 * logical distance instead. raw points to the unmodified surface event. */
typedef struct wui_tk_custom_event {
    const wui_tk_ui_event *raw;
    wui_tk_vec2f pos;
    wui_tk_vec2f scroll;
    bool scroll_is_distance;
} wui_tk_custom_event;

/* Returns the change in scroll offset, positive right and down, in device
 * pixels. Precise input moves by its reported distance. Lines and notches
 * multiply by step_px on each axis. Shift redirects vertical-only input
 * horizontally (down moves right). NULL or non-scroll input returns zero. */
WUI_TK_EXPORT wui_tk_vec2f wui_tk_scroll_delta_px(
    const wui_tk_pointer_event *pointer, wui_tk_vec2f step_px);

/* Returns the same offset change in logical units for a custom widget.
 * Pass logical units per line or notch in step. Do not scale the result. */
WUI_TK_EXPORT wui_tk_vec2f wui_tk_scroll_delta(
    const wui_tk_custom_event *event, wui_tk_vec2f step);

/* Adds delta to a signed fraction and returns the whole units toward zero,
 * capped at ±2^24. Keeps the fraction in *remainder unless remainder is NULL.
 * Start at zero and keep a separate remainder per view and axis.
 * A nonfinite delta returns zero and leaves the fraction unchanged. */
WUI_TK_EXPORT int32_t wui_tk_scroll_accumulate(float *remainder, float delta);

/* Returns whole steps as above, keeping the remainder in the same units as
 * delta. For a row-based view, pass pixel deltas and the row height in pixels.
 * A nonpositive or nonfinite step returns zero without changing the remainder. */
WUI_TK_EXPORT int32_t wui_tk_scroll_accumulate_steps(float *remainder, float delta, float step);

/* Clamps offset to [0, maximum] and clears any fraction pointing past an
 * edge. A nonpositive maximum leaves no scroll range. Pass NULL if the
 * view has no fractional remainder. Offsets can span a 64-bit document. */
WUI_TK_EXPORT int64_t wui_tk_scroll_clamp(int64_t offset, int64_t maximum, float *remainder);

/* Drawing context borrowed during paint. Use pixels for exact device-pixel
 * operations, including scene commands with the _px suffix. */
typedef struct wui_tk_canvas {
    wui_tk_rect2f bounds;
    wui_tk_paint_context *pixels;
} wui_tk_canvas;

/* Callback table borrowed by a widget for its lifetime. Callbacks run on the
 * UI thread. Geometry uses widget-local logical pixels. The toolkit converts
 * between logical and device pixels at dispatch and snaps shared edges once.
 * See wui_tk/custom.h for child layout, hit testing, and drawing helpers.
 *
 * Supply at most one callback per operation. A logical callback takes
 * precedence over its _px variant. Omit both to use the toolkit default. */
typedef struct wui_tk_widget_ops {
    /* Static type name used by the inspector. */
    const char *name;
    /* Updates model-derived state and children before CSS resolution and layout. */
    void (*prepare)(struct wui_tk_widget *widget);
    /* Returns a preferred size. The toolkit clamps it to the constraints.
     * The default measures visible, in-flow children as a stack. */
    wui_tk_vec2f (*measure)(const struct wui_tk_widget *widget, wui_tk_constraintsf limits);
    /* Positions children in local bounds. The default stacks visible children
     * and honors explicit placements. */
    void (*layout)(struct wui_tk_widget *widget, wui_tk_rect2f bounds);
    /* Returns true to consume the event. The event and its data are borrowed for the call. */
    bool (*event)(struct wui_tk_widget *widget, const wui_tk_custom_event *event);
    /* Reports whether pos hits the widget. The default tests bounds. */
    bool (*hit_test)(const struct wui_tk_widget *widget, wui_tk_vec2f pos);
    /* Updates time-dependent state. Returns the next absolute deadline in milliseconds on
     * the now_ms clock, or 0 when idle. Invalidate any state that changes the scene. */
    uint64_t (*tick)(struct wui_tk_widget *widget, uint64_t now_ms);
    /* Releases widget resources after its children are destroyed. The owner frees storage. */
    void (*destroy)(struct wui_tk_widget *widget);
    /* Records the widget's paint commands after layout. */
    void (*paint)(const struct wui_tk_widget *widget, wui_tk_canvas *canvas);
    /* Refreshes style-dependent state after CSS resolution and before layout. */
    void (*style_changed)(struct wui_tk_widget *widget);
    void (*reveal)(struct wui_tk_widget *widget, struct wui_tk_widget *descendant);
    wui_tk_cursor (*cursor)(const struct wui_tk_widget *widget, wui_tk_vec2f pos);
    void (*debug_parts)(const struct wui_tk_widget *widget, struct wui_tk_debug_parts *out);
    bool (*accessibility)(const struct wui_tk_widget *widget, wui_tk_accessibility_node_spec *out);
    size_t (*accessibility_child_count)(const struct wui_tk_widget *widget);
    bool (*accessibility_child)(const struct wui_tk_widget *widget, size_t index, wui_tk_accessibility_node_spec *out);
    bool (*accessibility_action)(struct wui_tk_widget *widget, uint64_t node_id, const wui_tk_accessibility_action_request *request);
    size_t child_limit;
    bool clip_children;
    bool key_release;
    bool width_sensitive;
    /* Releases widget-specific interaction state when the widget becomes disabled. */
    void (*cancel_interaction)(struct wui_tk_widget *widget);
    /* Returns the logical size of content that the widget paints itself, measured from
     * the top-left corner of its padding box, such as a timeline or a scrollback buffer.
     * wui_tk calls it during layout of a scroll container (computed overflow hidden, scroll,
     * or auto) and scrolls over the larger of this size and the children's extent. The
     * widget reads wui_tk_custom_scroll_offset() in paint and paints the visible range
     * itself, because wui_tk translates only its children. Invalidate layout with
     * wui_tk_widget_invalidate_flags() when the returned size changes. */
    wui_tk_vec2f (*content_size)(const struct wui_tk_widget *widget);
    /* Returns the tooltip for the widget region under pos, or NULL
     * or an empty string when that region has no tooltip, which passes the query on to the
     * ancestors. The surface calls the callback while the widget has no static tooltip
     * (wui_tk_widget_set_tooltip() or wui_tk_node_desc.tooltip) and the pointer rests on the
     * widget or on a descendant without a tooltip: during pointer dispatch, and during the
     * next surface prepare pass after a static tooltip on the hovered widget or an ancestor
     * changes. wui_tk_surface_prepare() runs that pass, and so do wui_tk_surface_dispatch(),
     * wui_tk_surface_build_scene(), and the surface calls that prepare the tree, such as
     * wui_tk_surface_resize(). The surface copies the returned string before it uses the
     * string, so the widget can return a reused buffer. A different string replaces the
     * visible tooltip. A widget with this callback is a pointer hit target where
     * ops->hit_test reports a hit, or across its bounds without ops->hit_test. Do not modify
     * the widget tree inside the callback. */
    const char *(*tooltip)(const struct wui_tk_widget *widget, wui_tk_vec2f pos);

    /* Device-pixel callbacks. Layout bounds and input positions use surface
     * coordinates. Painting uses a widget-local origin. The event is the
     * unmodified surface event. All other callback contracts apply. */
    wui_tk_vec2i (*measure_px)(const struct wui_tk_widget *widget, wui_tk_constraints limits);
    void (*layout_px)(struct wui_tk_widget *widget, wui_tk_rect2i bounds);
    void (*paint_px)(const struct wui_tk_widget *widget, wui_tk_paint_context *paint);
    bool (*event_px)(struct wui_tk_widget *widget, const wui_tk_ui_event *event);
    bool (*hit_test_px)(const struct wui_tk_widget *widget, wui_tk_vec2i pos);
    wui_tk_cursor (*cursor_px)(const struct wui_tk_widget *widget, wui_tk_vec2i pos);
    const char *(*tooltip_px)(const struct wui_tk_widget *widget, wui_tk_vec2i pos);
    wui_tk_vec2i (*content_size_px)(const struct wui_tk_widget *widget);
} wui_tk_widget_ops;

typedef enum wui_tk_style_channel {
    WUI_TK_STYLE_CHANNEL_BG = 0,
    WUI_TK_STYLE_CHANNEL_BORDER = 1,
    WUI_TK_STYLE_CHANNEL_TEXT = 2,
    WUI_TK_STYLE_CHANNEL_COUNT = 3
} wui_tk_style_channel;

typedef struct wui_tk_widget_style_anim {
    wui_tk_color from[WUI_TK_STYLE_CHANNEL_COUNT];
    wui_tk_color to[WUI_TK_STYLE_CHANNEL_COUNT];
    wui_tk_color current[WUI_TK_STYLE_CHANNEL_COUNT];
    float opacity_from;
    float opacity_to;
    float opacity_current;
    uint64_t start_ms;
    uint32_t duration_ms;
    bool valid;
    bool target_dirty;
} wui_tk_widget_style_anim;

typedef struct wui_tk_widget_impl {
    uint16_t style_pseudo;
    uint16_t style_pseudo_auto;
    uint8_t invalidation;
    bool accessibility_ignored;
    bool accessibility_invalid;
    bool style_valid;
    bool destroyed;
    bool owns_storage;
    bool hidden;
    bool disabled;
    bool focusable;
    bool modal;
    bool pointer_transparent;
    bool keeps_press_focus;
    bool fixed_device_pixels;
    /* Width in device pixels that the last measurement found without a width limit. Valid
     * while style.width or style.min_width is max-content. */
    float max_content_width;
    wui_tk_vec2i fixed_size;
    wui_tk_placement placement;
    struct wui_tk_surface *surface;
    wui_tk_action_handler actions;
    wui_tk_event_fn event_fn;
    void *event_userdata;
    wui_tk_capture_fn key_capture;
    void *key_capture_userdata;
    void (*destroy_observer)(struct wui_tk_widget *widget, void *userdata);
    void *destroy_observer_userdata;
    uint64_t accessibility_id;
    char *accessible_name;
    char *accessible_description;
    char *tooltip;
    const char *style_class;
    const char *style_id;
    const char *style_tag;
    const char *builtin_class;
    const char *builtin_tag;
    char *owned_class;
    char *owned_id;
    char *owned_tag;
    const char *debug_key;
    uint64_t style_generation;
    /* Widget whose font properties a widget without a parent, such as an overlay, inherits;
     * NULL selects the root of the surface. */
    const struct wui_tk_widget *style_owner;
    uint64_t inherited_font_key;
    wui_tk_part_slot *part_slots;
    uint64_t deadline;
    size_t child_count;
    struct wui_tk_widget_scroll *scroll;
    wui_tk_widget_style_anim style_anim;
} wui_tk_widget_impl;

/* Value-embeddable retained widget base. Zero-initialized {0} is safe before init. */
typedef struct wui_tk_widget {
    const wui_tk_widget_ops *ops;
    struct wui_tk_widget *first_child;
    struct wui_tk_widget *last_child;
    struct wui_tk_widget *prev_sibling;
    struct wui_tk_widget *next_sibling;
    struct wui_tk_widget *parent;
    wui_tk_rect2i bounds;
    void *userdata;
    wui_tk_rect2f layout_bounds;
    wui_tk_vec2i measured_size;
    uint8_t command_scope;
    struct wui_tk_widget_impl impl;
    wui_tk_css_style style;
    wui_tk_css_scale_ctx style_scale;
} wui_tk_widget;

/* Initializes caller-owned storage for a widget. The widget borrows ops and
 * userdata until destruction. Call on the UI thread before attaching the widget. */
WUI_TK_EXPORT void wui_tk_widget_init(
    struct wui_tk_widget *widget,
    const wui_tk_widget_ops *ops,
    void *userdata);
/* Destroys a widget and its descendants. Releases constructor-owned storage after active
 * dispatch completes. The caller releases storage passed to an init function. Accepts NULL. */
WUI_TK_EXPORT void wui_tk_widget_destroy(struct wui_tk_widget *widget);

/* A release record embedded in caller-owned widget storage. Set release before
 * retirement. The toolkit manages next. The callback may free the enclosing object. */
typedef struct wui_tk_retired_storage {
    struct wui_tk_retired_storage *next;
    void (*release)(struct wui_tk_retired_storage *storage);
} wui_tk_retired_storage;

/* Calls release after the outermost active widget dispatch or destruction on this UI
 * thread, or immediately if idle. Destroy the widget first. Keep the record and storage
 * alive and do not retire them again before release runs. No allocation is required.
 * Does nothing for NULL storage or a NULL release callback. */
WUI_TK_EXPORT void wui_tk_widget_storage_retire(wui_tk_retired_storage *storage);

/* Returns the accessibility ID assigned to widget. Returns 0 for a NULL widget. */
WUI_TK_EXPORT uint64_t wui_tk_widget_accessibility_id(const struct wui_tk_widget *widget);
/* Allocates and returns a new nonzero accessibility ID from the process-wide counter. */
WUI_TK_EXPORT uint64_t wui_tk_widget_accessibility_id_allocate(void);
/* Resets the process-wide accessibility ID counter to 1. */
WUI_TK_EXPORT void wui_tk_widget_shutdown(void);

/* Copies name as the accessible name of widget, clearing the accessible name when name is
 * NULL. Returns false when widget is NULL or destroyed or copying name fails. */
WUI_TK_EXPORT bool wui_tk_widget_set_accessible_name(struct wui_tk_widget *widget, const char *name);
/* Copies description as the accessible description of widget, clearing the accessible
 * description when description is NULL. Returns false when widget is NULL or destroyed or
 * copying description fails. */
WUI_TK_EXPORT bool wui_tk_widget_set_accessible_description(struct wui_tk_widget *widget, const char *description);
/* Sets the accessibility invalid flag of widget. Returns false when widget is NULL or
 * destroyed. */
WUI_TK_EXPORT bool wui_tk_widget_set_accessible_invalid(struct wui_tk_widget *widget, bool invalid);
/* Sets whether accessibility ignores widget. Does nothing when widget is NULL or destroyed
 * or the flag is unchanged. */
WUI_TK_EXPORT void wui_tk_widget_set_accessibility_ignored(struct wui_tk_widget *widget, bool ignored);

/* Copies text as the static tooltip that the surface shows after the pointer rests on
 * widget, or on a descendant without a tooltip, for the hover delay. A disabled widget shows
 * its tooltip. A widget with a static tooltip is a pointer hit target across its whole
 * bounds, even where ops->hit_test reports a miss, so a passive widget such as a plain label
 * or a decorative icon stops passing pointer input to the widget behind it. While widget has
 * no accessible description, accessibility clients read the tooltip as its description.
 * Pass NULL or an empty string to remove the tooltip. Returns WUI_TK_ERR_INVALID_ARG for a
 * NULL or destroyed widget, or WUI_TK_ERR_OUT_OF_MEMORY on allocation failure. The previous
 * tooltip survives failure. */
WUI_TK_EXPORT wui_tk_status wui_tk_widget_set_tooltip(struct wui_tk_widget *widget, const char *text);
/* Returns the static tooltip of widget, set by wui_tk_widget_set_tooltip() or by a view
 * descriptor (wui_tk_node_desc.tooltip), borrowed until the tooltip changes or widget is
 * destroyed. Returns NULL for a NULL widget or a widget without a static tooltip. */
WUI_TK_EXPORT const char *wui_tk_widget_tooltip(const struct wui_tk_widget *widget);

/* Appends an initialized child that has neither a parent nor a surface. Returns false for
 * an attached child, invalid widgets, a cycle, or a full container. Removing a
 * constructor-owned child transfers ownership to the caller. */
WUI_TK_EXPORT bool wui_tk_widget_add_child(struct wui_tk_widget *parent, struct wui_tk_widget *child);
/* Appends count children in order. Returns false without adding children for an invalid
 * parent or child, a child with a parent or surface, a duplicate, a cycle, or a batch
 * that exceeds the child limit. */
WUI_TK_EXPORT bool wui_tk_widget_add_children(struct wui_tk_widget *parent, struct wui_tk_widget *const children[], size_t count);
/* Inserts child before the specified sibling, or appends child when before is NULL.
 * Allows reordering within parent. Otherwise, child must have neither a parent nor a
 * surface. Returns false for conflicting attachments, invalid widgets, a cycle, an
 * invalid sibling (including child itself), or a new child in a full container. */
WUI_TK_EXPORT bool wui_tk_widget_insert_child(struct wui_tk_widget *parent, struct wui_tk_widget *child, struct wui_tk_widget *before);
/* Detaches child from parent and transfers ownership of child storage to the caller.
 * Returns false when parent or child is NULL or child is not a child of parent. */
WUI_TK_EXPORT bool wui_tk_widget_remove_child(struct wui_tk_widget *parent, struct wui_tk_widget *child);
/* Returns the number of children of widget. Returns 0 for a NULL widget. */
WUI_TK_EXPORT size_t wui_tk_widget_child_count(const struct wui_tk_widget *widget);
/* Returns the borrowed child of widget at index in child order. Returns NULL when widget is
 * NULL or index is out of range. */
WUI_TK_EXPORT struct wui_tk_widget *wui_tk_widget_child_at(const struct wui_tk_widget *widget, size_t index);
/* Returns the surface to which widget is attached, or NULL for a NULL or detached widget. */
WUI_TK_EXPORT struct wui_tk_surface *wui_tk_widget_surface(const struct wui_tk_widget *widget);
/* Returns the surface palette for custom drawing, or NULL for a detached or
 * NULL widget. The result is borrowed until the theme changes or the widget
 * detaches. Individual CSS rules can override colors for styled widgets. */
WUI_TK_EXPORT const wui_tk_palette *wui_tk_widget_palette(const struct wui_tk_widget *widget);

/* Sets the hidden flag of widget and invalidates measurement of its parent, or of widget
 * when widget has no parent. Does nothing when widget is NULL or destroyed or the flag is
 * unchanged. */
WUI_TK_EXPORT void wui_tk_widget_set_hidden(struct wui_tk_widget *widget, bool hidden);
/* Returns true when widget is hidden. Returns false for a NULL widget. */
WUI_TK_EXPORT bool wui_tk_widget_is_hidden(const struct wui_tk_widget *widget);
/* Disables input and applies :disabled to widget and its descendants while the flag
 * is set. Releases focus and pointer capture in the subtree. Accepts NULL. */
WUI_TK_EXPORT void wui_tk_widget_set_disabled(struct wui_tk_widget *widget, bool disabled);
/* Returns true when widget or an ancestor is disabled. Returns false for NULL. */
WUI_TK_EXPORT bool wui_tk_widget_is_disabled(const struct wui_tk_widget *widget);
/* Returns true when widget is destroyed. Returns false for a NULL widget. */
WUI_TK_EXPORT bool wui_tk_widget_is_destroyed(const struct wui_tk_widget *widget);
/* Sets the explicit placement of widget and invalidates layout of its parent, or of widget
 * when widget has no parent. Does nothing for a NULL widget or when the placement is
 * unchanged. */
WUI_TK_EXPORT void wui_tk_widget_set_placement(struct wui_tk_widget *widget, wui_tk_placement placement);
/* Returns the explicit placement of widget. Returns a zeroed placement for a NULL widget. */
WUI_TK_EXPORT wui_tk_placement wui_tk_widget_placement(const struct wui_tk_widget *widget);
/* Sets fixed dimensions in logical pixels. The widget resolves them at its current
 * display scale during layout, even when set before attachment. A nonpositive
 * dimension clears that axis. Accepts NULL widget as a no-op. */
WUI_TK_EXPORT void wui_tk_widget_set_fixed_size(struct wui_tk_widget *widget, wui_tk_vec2i size);
/* Sets fixed dimensions in device pixels without display scaling. Use for native
 * geometry or measured pixel extents. Clears nonpositive axes. Accepts NULL. */
WUI_TK_EXPORT void wui_tk_widget_set_fixed_size_px(struct wui_tk_widget *widget, wui_tk_vec2i size);
/* Sets the modal flag of widget and resyncs the modal widget of its surface. Does nothing
 * for a NULL widget or when the flag is unchanged. */
WUI_TK_EXPORT void wui_tk_widget_set_modal(struct wui_tk_widget *widget, bool modal);
/* Sets the pointer-transparent flag of widget. Pointer input, including the wheel, passes
 * through a pointer-transparent widget and all of its descendants to the content behind
 * them, even when they have event handlers, tooltips, or scrolling overflow. Accepts NULL
 * widget as a no-op. */
WUI_TK_EXPORT void wui_tk_widget_set_pointer_transparent(struct wui_tk_widget *widget, bool transparent);

/* Returns true when measurement or layout invalidation is pending on widget. Returns false
 * for a NULL widget. */
WUI_TK_EXPORT bool wui_tk_widget_needs_layout(const struct wui_tk_widget *widget);
/* Returns true when measurement invalidation is pending on widget. Returns false for a NULL
 * widget. */
WUI_TK_EXPORT bool wui_tk_widget_needs_measure(const struct wui_tk_widget *widget);
/* Returns true when the resolved style of widget is valid and matches the generation of the
 * style context of its surface. Returns false for a NULL widget or an invalid style. */
WUI_TK_EXPORT bool wui_tk_widget_is_style_current(const struct wui_tk_widget *widget);

/* Registers a generic handler for actions from widget and its descendants. Return true
 * to consume an action. If the source handler is absent or returns false, the source's
 * matching typed callback consumes the control-generated action. If neither consumes it,
 * the action bubbles through generic ancestor handlers. Destroying the source stops
 * delivery. Pass NULL for fn to clear only the generic handler. The toolkit borrows
 * userdata and accepts a NULL widget. */
WUI_TK_EXPORT void wui_tk_widget_set_action_handler(struct wui_tk_widget *widget, wui_tk_action_fn fn, void *userdata);
/* Registers fn and userdata to run after the widget callback for focus
 * notifications and for events that the widget did not consume. Pass NULL for
 * fn to clear the handler. Does nothing for a NULL or destroyed widget. */
WUI_TK_EXPORT void wui_tk_widget_set_event_handler(struct wui_tk_widget *widget, wui_tk_event_fn fn, void *userdata);
/* Registers fn and userdata as the top-down key-capture callback of widget, replacing any
 * previous callback. Pass NULL for fn to clear the callback. Does nothing for a NULL or
 * destroyed widget. */
WUI_TK_EXPORT void wui_tk_widget_set_key_capture(struct wui_tk_widget *widget, wui_tk_capture_fn fn, void *userdata);
/* Registers fn and userdata as the destroy observer of widget, replacing any previous
 * observer. Pass NULL for fn to clear the observer. Does nothing for a NULL or destroyed
 * widget. */
WUI_TK_EXPORT void wui_tk_widget_set_destroy_observer(
    struct wui_tk_widget *widget,
    void (*fn)(struct wui_tk_widget *widget, void *userdata),
    void *userdata);

/* Dispatches event through widget and its descendants, including hit testing for pointer
 * events. Returns false when widget or event is NULL, when widget is destroyed, or when no
 * widget consumes the event. */
WUI_TK_EXPORT bool wui_tk_widget_event(struct wui_tk_widget *widget, const wui_tk_ui_event *event);

/* Copies the application classes, ID, and tag, and invalidates CSS matching. Built-in
 * classes remain active. Pass NULL or an empty string to clear the corresponding
 * application attribute. A cleared tag uses the built-in tag. Returns WUI_TK_ERR_INVALID_ARG
 * for a NULL or destroyed widget, or WUI_TK_ERR_OUT_OF_MEMORY on allocation failure.
 * The previous identity survives failure. */
WUI_TK_EXPORT wui_tk_status wui_tk_widget_set_style_identity(
    struct wui_tk_widget *widget,
    const char *class_names,
    const char *id_name,
    const char *tag_name);

/* Replaces the copied application CSS classes while preserving built-in classes, the
 * ID, and the tag. Separate class names with spaces. Pass NULL or an empty string to
 * clear the application classes. Returns WUI_TK_ERR_INVALID_ARG for a NULL or destroyed
 * widget, or WUI_TK_ERR_OUT_OF_MEMORY on allocation failure. */
WUI_TK_EXPORT wui_tk_status wui_tk_widget_set_class(
    struct wui_tk_widget *widget, const char *class_names);

/* Borrows the inspector key until it is replaced or the widget is destroyed. Pass NULL
 * for key to clear it. Accepts NULL widget. */
WUI_TK_EXPORT void wui_tk_widget_set_debug_key(struct wui_tk_widget *widget, const char *key);
/* Requests measurement, layout, and paint after the widget's preferred size changes.
 * Accepts NULL. */
WUI_TK_EXPORT void wui_tk_widget_invalidate(struct wui_tk_widget *widget);
/* Requests a frame on the owning surface and invalidates the specified work.
 * Measurement invalidation also invalidates layout. Accepts NULL. */
WUI_TK_EXPORT void wui_tk_widget_invalidate_flags(struct wui_tk_widget *widget, uint32_t flags);

/* Sets the focusable flag of widget, releasing surface focus when clearing the flag on the
 * focused widget. Does nothing for a NULL widget or when the flag is unchanged. */
WUI_TK_EXPORT void wui_tk_widget_set_focusable(struct wui_tk_widget *widget, bool focusable);
/* Returns true when widget is focusable and not disabled. Returns false for a NULL widget. */
WUI_TK_EXPORT bool wui_tk_widget_is_focusable(const struct wui_tk_widget *widget);
/* Sets the keeps-press-focus flag of widget. Accepts NULL widget as a no-op. */
WUI_TK_EXPORT void wui_tk_widget_set_keeps_press_focus(struct wui_tk_widget *widget, bool keeps);
/* Replaces the style pseudo-class flags of widget and invalidates the style when the change
 * can affect CSS matching. Does nothing for a NULL widget or when the flags are unchanged. */
WUI_TK_EXPORT void wui_tk_widget_set_style_pseudo(struct wui_tk_widget *widget, unsigned pseudo_flags);
/* Returns the style pseudo-class flags of widget, including the disabled flag derived from
 * the disabled state of widget. Returns 0 for a NULL widget. */
WUI_TK_EXPORT unsigned wui_tk_widget_style_pseudo(const struct wui_tk_widget *widget);
/* Invalidates the resolved style of widget and its descendants and marks the subtree
 * style-dirty. Accepts NULL widget as a no-op. */
WUI_TK_EXPORT void wui_tk_widget_restyle(struct wui_tk_widget *widget);
/* Delivers action to the generic handlers of source and its ancestors without invoking
 * typed control callbacks. Stops when a handler consumes the action or destroys source.
 * Returns true if a handler consumed the action and false otherwise, including for a NULL
 * or already destroyed source. */
WUI_TK_EXPORT bool wui_tk_widget_notify(struct wui_tk_widget *source, wui_tk_action action);

/* Gives keyboard focus to widget on its surface. Does nothing when widget is NULL or has no
 * surface. */
WUI_TK_EXPORT void wui_tk_widget_focus(struct wui_tk_widget *widget);
/* Returns true when widget is the focused widget of its surface. Returns false for a NULL
 * widget or a widget without a surface. */
WUI_TK_EXPORT bool wui_tk_widget_has_focus(const struct wui_tk_widget *widget);
/* Captures the pointer for widget on its surface and dismisses the surface tooltip. Does
 * nothing unless widget has a surface, is visible, and is not disabled. */
WUI_TK_EXPORT void wui_tk_widget_capture_pointer(struct wui_tk_widget *widget);
/* Releases pointer capture from widget when widget currently captures the pointer. Does
 * nothing otherwise. */
WUI_TK_EXPORT void wui_tk_widget_release_pointer(struct wui_tk_widget *widget);
/* Returns true when widget captures the pointer on its surface. Returns false for a NULL
 * widget or a widget without a surface. */
WUI_TK_EXPORT bool wui_tk_widget_is_captured(const struct wui_tk_widget *widget);
/* Returns true when widget is NULL, destroyed, owned by a surface other than surface, or
 * not visible. */
WUI_TK_EXPORT bool wui_tk_widget_stale(const struct wui_tk_surface *surface, const struct wui_tk_widget *widget);
/* Routes a pointer event through the tree rooted at root to the hit widget, stopping
 * bubbling at the modal widget when applicable. Returns false when root or event is NULL,
 * when event is not a pointer event, when root is not visible, or when no widget consumes
 * the event. */
WUI_TK_EXPORT bool wui_tk_widget_route_pointer(struct wui_tk_widget *root, const wui_tk_ui_event *event);

/* Measures widget within constraints through the measure callback of widget or the default
 * stack measurement, stores the size clamped to constraints, and clears measurement
 * invalidation. Returns a zero size for a NULL or destroyed widget. */
WUI_TK_EXPORT wui_tk_vec2i wui_tk_widget_measure(struct wui_tk_widget *widget, wui_tk_constraints constraints);
/* Lays out widget and its children inside bounds in surface coordinates and clears layout
 * invalidation. Does nothing for a NULL or destroyed widget. */
WUI_TK_EXPORT void wui_tk_widget_layout(struct wui_tk_widget *widget, wui_tk_rect2i bounds);
/* Places widget at bounds, laying out widget when bounds changed or layout invalidation is
 * pending. Does nothing for a NULL or destroyed widget. */
WUI_TK_EXPORT void wui_tk_widget_place(struct wui_tk_widget *widget, wui_tk_rect2i bounds);
/* Places child inside parent_bounds according to the placement of child. Does nothing when
 * child is NULL or hidden. */
WUI_TK_EXPORT void wui_tk_widget_place_child(struct wui_tk_widget *child, wui_tk_rect2i parent_bounds);

/* Returns the widget rectangle in surface pixels from the latest layout, including the scroll
 * offsets of its scrolling ancestors, or an empty rectangle for NULL. */
WUI_TK_EXPORT wui_tk_rect2i wui_tk_widget_bounds(const struct wui_tk_widget *widget);

/* Returns the scroll offset of widget in pixels; x grows as the view moves right and y as it
 * moves down. A scroll container, a widget whose computed CSS overflow is hidden, scroll, or
 * auto, moves its children by the negated offset on both axes; every other widget reports
 * 0. As in CSS, visible computes to auto and clip to hidden when the other axis is hidden,
 * scroll, or auto, and hidden scrolls only through this API and reveal. Until widget is
 * styled on a surface, and while a restyle of widget is pending, its scrolling axes are
 * unknown, so an offset requested through wui_tk_widget_set_scroll_offset() reads back
 * unchanged until the next layout clamps it. Returns {0, 0} for NULL. */
WUI_TK_EXPORT wui_tk_vec2i wui_tk_widget_scroll_offset(const struct wui_tk_widget *widget);

/* Sets the scroll offset of widget in pixels, clamping each axis to [0, content size minus
 * viewport size] from the latest layout, moves the children, and requests paint. Works on
 * overflow: hidden, which the user cannot scroll; a widget that is not a scroll container
 * stays at 0. A widget that has not been laid out, or whose layout is
 * pending, keeps the requested offset until its next layout clamps it. Does not emit
 * WUI_TK_ACTION_SCROLL. Call on the UI thread.
 * Errors: WUI_TK_ERR_INVALID_ARG for a NULL or destroyed widget, and
 * WUI_TK_ERR_OUT_OF_MEMORY when the scroll state cannot be allocated. */
WUI_TK_EXPORT wui_tk_status wui_tk_widget_set_scroll_offset(
    struct wui_tk_widget *widget,
    wui_tk_vec2i offset);

/* Scrolls every scroll container that contains widget, overflow: hidden included, by the
 * smallest amount that reveals the widget, innermost ancestor first, as a focus change
 * does. Takes effect at once when layout is
 * current, and otherwise after the next layout of the surface; a later request replaces a
 * pending one. Does not emit WUI_TK_ACTION_SCROLL. Call on the UI thread.
 * Errors: WUI_TK_ERR_INVALID_ARG for a NULL or destroyed widget or a widget without a
 * surface. */
WUI_TK_EXPORT wui_tk_status wui_tk_widget_scroll_into_view(struct wui_tk_widget *widget);

/* Returns a borrowed pointer to the resolved CSS style of widget. Returns NULL for a NULL
 * widget. */
WUI_TK_EXPORT const wui_tk_css_style *wui_tk_widget_style(const struct wui_tk_widget *widget);
/* Returns the text of widget as a borrowed string for label, button, input, dropdown,
 * toggle, and icon widgets, selected by the name in widget->ops. Returns an empty string
 * for a NULL or destroyed widget and for widgets without text. */
WUI_TK_EXPORT wui_tk_str wui_tk_widget_text(const struct wui_tk_widget *widget);

static inline wui_tk_vec2i wui_tk_widget_to_local(const struct wui_tk_widget *widget, wui_tk_vec2i surface) {
    return widget ? wui_tk_vec2i_sub(surface, wui_tk_rect2i_pos(widget->bounds)) : surface;
}

static inline wui_tk_rect2i wui_tk_widget_rect_to_surface(const struct wui_tk_widget *widget, wui_tk_rect2i local) {
    return widget ? wui_tk_rect2i_translate(local, wui_tk_rect2i_pos(widget->bounds)) : local;
}

static inline int32_t wui_tk_cell_dim(float cell, int32_t fallback) {
    return (isfinite(cell) && cell >= 1.0f && cell < (float)INT32_MAX) ? (int32_t)lroundf(cell) : fallback;
}

static inline wui_tk_grid_text_style wui_tk_widget_text_style(const wui_tk_css_scale_ctx *scale) {
    wui_tk_grid_text_style s = WUI_TK_VIEW_ZERO_;
    s.advance = wui_tk_cell_dim(scale ? scale->cell_w : 0.0f, WUI_TK_DEFAULT_CELL_W);
    s.cell_h = wui_tk_cell_dim(scale ? scale->cell_h : 0.0f, WUI_TK_DEFAULT_CELL_H);
    return s;
}

static inline int32_t wui_tk_widget_cell_w(const struct wui_tk_widget *widget) {
    return wui_tk_widget_text_style(widget ? &widget->style_scale : NULL).advance;
}

static inline int32_t wui_tk_widget_cell_h(const struct wui_tk_widget *widget) {
    return wui_tk_widget_text_style(widget ? &widget->style_scale : NULL).cell_h;
}

static inline int32_t wui_tk_widget_border_width(const struct wui_tk_widget *widget) {
    return widget ? wui_tk_css_border_width(&widget->style, &widget->style_scale) : 0;
}

/* Flex container widget (ROW / COLUMN / STACK). */
typedef enum wui_tk_box_direction {
    WUI_TK_BOX_ROW = 0,
    WUI_TK_BOX_COLUMN = 1,
    WUI_TK_BOX_STACK = 2
} wui_tk_box_direction;

/* Flex container handle. */
typedef struct wui_tk_box wui_tk_box;

/* Creates a horizontal box and appends it to parent. Pass NULL
 * for a detached box. Returns NULL on allocation failure or when parent rejects the child. */
WUI_TK_EXPORT wui_tk_widget *wui_tk_row_new(wui_tk_widget *parent);
/* Creates a vertical box and appends it to parent. Pass NULL for a detached box.
 * Returns NULL on allocation failure or when parent rejects the child. */
WUI_TK_EXPORT wui_tk_widget *wui_tk_column_new(wui_tk_widget *parent);
/* Creates a stack box and appends it to parent. Pass NULL for a detached box.
 * Returns NULL on allocation failure or when parent rejects the child. */
WUI_TK_EXPORT wui_tk_widget *wui_tk_stack_new(wui_tk_widget *parent);
/* Sets the layout direction of box and invalidates measurement when the direction changes.
 * Accepts NULL box as a no-op. */
WUI_TK_EXPORT void wui_tk_box_set_direction(wui_tk_box *box, wui_tk_box_direction direction);
/* Returns the base widget borrowed from box, or NULL for a NULL handle. */
WUI_TK_EXPORT wui_tk_widget *wui_tk_box_widget(wui_tk_box *box);


typedef enum wui_tk_drop_mark {
    WUI_TK_DROP_MARK_NONE = 0,
    WUI_TK_DROP_MARK_TAB = 1,
    WUI_TK_DROP_MARK_ROW = 2,
    WUI_TK_DROP_MARK_PANE = 3
} wui_tk_drop_mark;

typedef struct wui_tk_drop_indicator {
    wui_tk_rect2i rect;
    uint32_t mark;
} wui_tk_drop_indicator;

static inline bool wui_tk_drop_indicator_active(const wui_tk_drop_indicator *indicator) {
    return indicator && indicator->mark != WUI_TK_DROP_MARK_NONE &&
           indicator->rect.width > 0 && indicator->rect.height > 0;
}

typedef enum wui_tk_text_purpose {
    WUI_TK_TEXT_NORMAL = 0,
    WUI_TK_TEXT_PASSWORD = 1,
    WUI_TK_TEXT_NUMBER = 2,
    WUI_TK_TEXT_TERMINAL = 3
} wui_tk_text_purpose;

/* Focused text field state reported to the platform input method service.
 * Caret geometry (caret_x, caret_y, caret_width, and caret_height) uses logical
 * surface pixels from the top-left corner of the window content area. */
typedef struct wui_tk_text_input {
    uint32_t purpose;
    uint32_t reserved;
    const char *text;
    size_t length;
    size_t selection_begin;
    size_t selection_end;
    uint64_t revision;
    float caret_x;
    float caret_y;
    float caret_width;
    float caret_height;
} wui_tk_text_input;

/* Host callbacks supplied to wui_tk_surface_create() or wui_tk_surface_init().
 * Complete each paste request with a WUI_TK_EVENT_PASTE on the requesting
 * surface, in request order. Send empty text for a failed transfer.
 * Zero-initialize the host before setting callbacks. Copy callbacks borrow
 * their strings until they return. Do not modify or destroy the requesting
 * widget from a copy callback. */
typedef struct wui_tk_surface_host {
    void (*request_frame)(void *userdata);
    /* Use this callback for infallible copies. Cut treats its return as success. */
    void (*copy_text)(void *userdata, wui_tk_str text);
    void (*paste_text)(void *userdata);
    void *userdata;
    void (*copy_primary)(void *userdata, wui_tk_str text);
    void (*paste_primary)(void *userdata);
    void (*set_text_input)(void *userdata, const wui_tk_text_input *input);
    void (*open_url)(void *userdata, const char *target);
    uint32_t (*double_click_interval_ms)(void *userdata);
    /* Returns the hover delay in milliseconds before a tooltip appears. A NULL callback or
     * a return value of 0 selects WUI_TK_TOOLTIP_DELAY_MS. */
    uint32_t (*tooltip_delay_ms)(void *userdata);
    /* Takes precedence over copy_text. Return true if the clipboard accepted
     * the NUL-terminated UTF-8 string. A false result preserves the selection
     * on Cut and does not invoke copy_text. */
    bool (*try_copy_text)(void *userdata, const char *text);
} wui_tk_surface_host;

typedef void (*wui_tk_post_fn)(struct wui_tk_surface *surface, void *userdata);

typedef struct wui_tk_surface_post_entry {
    wui_tk_post_fn fn;
    void *userdata;
} wui_tk_surface_post_entry;

typedef struct wui_tk_surface_focus_frame {
    struct wui_tk_widget *modal;
    struct wui_tk_widget *focus;
} wui_tk_surface_focus_frame;

typedef struct wui_tk_drop_hover {
    struct wui_tk_widget *target;
    struct wui_tk_widget *previous;
    bool active;
    bool entered;
} wui_tk_drop_hover;

typedef struct wui_tk_surface_impl {
    wui_tk_surface_host host;
    /* Borrowed from the host for the lifetime of this surface. */
    struct wui_tk_session_track *timing;
    struct wui_tk_widget *root;
    struct wui_tk_widget **overlays;
    size_t overlay_count;
    size_t overlay_cap;
    struct wui_tk_widget *focused;
    struct wui_tk_widget *captured;
    struct wui_tk_widget *hovered;
    wui_tk_drop_hover drop_hover;
    wui_tk_vec2i pointer;
    struct wui_tk_widget *modal;
    wui_tk_surface_focus_frame *focus_stack;
    size_t focus_count;
    size_t focus_cap;
    struct wui_tk_widget *default_focus;
    struct wui_tk_widget **paste_targets;
    size_t paste_count;
    size_t paste_cap;
    struct wui_tk_widget *context_target;
    struct wui_tk_widget *last_press_widget;
    uint32_t last_press_button;
    struct wui_tk_surface_tooltip *tooltip;
    wui_tk_vec2i viewport;
    wui_tk_style_context style;
    wui_tk_palette palette;
    wui_tk_metrics metrics;
    wui_tk_font_session *fonts;
    uint64_t font_epoch;
    uint64_t tick_deadline;
    uint64_t anim_deadline;
    uint64_t now_ms;
    uint64_t generation;
    wui_tk_surface_post_entry *post;
    size_t post_count;
    size_t post_cap;
    struct wui_tk_widget *scroll_hover;
    struct wui_tk_widget *scroll_drag;
    struct wui_tk_widget *reveal;
    int32_t scroll_grab;
    uint8_t scroll_hover_axis;
    uint8_t scroll_drag_axis;
    bool scroll_drag_thumb;
    bool key_text_kept;
    bool frame_requested;
    bool busy;
    bool owns_storage;
    bool pointer_modality;
} wui_tk_surface_impl;

/* Value-embeddable or heap-allocated retained UI surface. Zero-initialized {0} is valid. */
typedef struct wui_tk_surface {
    wui_tk_surface_impl impl;
} wui_tk_surface;

/* Initializes a caller-owned surface. Passing NULL host uses no-op defaults.
 * A non-NULL host_userdata overrides host->userdata for this surface. */
WUI_TK_EXPORT void wui_tk_surface_init(
    struct wui_tk_surface *surface,
    const wui_tk_surface_host *host,
    void *host_userdata);

/* Allocates a surface or returns NULL on allocation failure. Release the surface with
 * wui_tk_surface_destroy(), even after a successful wui_tk_surface_finish(). */
WUI_TK_EXPORT struct wui_tk_surface *wui_tk_surface_create(const wui_tk_surface_host *host);

/* Detaches the root and overlays and releases surface resources without freeing surface
 * storage. Returns false without changes for a NULL or busy surface. On success, the
 * caller can release its own storage or call wui_tk_surface_destroy() for a surface
 * allocated by wui_tk_surface_create(). */
WUI_TK_EXPORT bool wui_tk_surface_finish(struct wui_tk_surface *surface);

/* Tears down surface and frees storage allocated by wui_tk_surface_create(). Does nothing
 * for a NULL or busy surface. If busy, retry after the operation, for example by calling
 * wui_tk_surface_destroy() from a callback queued with wui_tk_surface_post(). */
WUI_TK_EXPORT void wui_tk_surface_destroy(struct wui_tk_surface *surface);

/* Runs fn immediately if surface is NULL or idle. Call on the UI thread. A busy surface
 * runs queued callbacks in posting order after clearing the busy flag, before returning.
 * A callback can finish or destroy surface, canceling remaining callbacks for that surface
 * even in nested dispatches. Finish or destroy an embedded surface before releasing its
 * enclosing storage. Posts queued during teardown run after the surface resets; use them
 * for cleanup, not to reattach widgets. Keep the borrowed userdata valid until the
 * callback runs or is canceled. Returns false if fn is NULL or the queue cannot grow. */
WUI_TK_EXPORT bool wui_tk_surface_post(
    struct wui_tk_surface *surface,
    wui_tk_post_fn fn,
    void *userdata);
/* Returns true during dispatch, focus changes, preparation, ticks, scene building,
 * root and overlay changes, attached view destruction, and teardown. Returns false
 * for NULL and while running queued callbacks. */
WUI_TK_EXPORT bool wui_tk_surface_busy(const struct wui_tk_surface *surface);

/* Updates the drag-hover state of surface for target and writes the enter flag for target
 * through enter when enter is non-NULL. Returns the previous hover target that the drag
 * left, or NULL. */
WUI_TK_EXPORT struct wui_tk_widget *wui_tk_surface_drag_hover(
    struct wui_tk_surface *surface,
    struct wui_tk_widget *target,
    bool *enter);
/* Returns the current drag-hover target of surface. Returns NULL for a NULL surface or when
 * no drag-hover target is set. */
WUI_TK_EXPORT struct wui_tk_widget *wui_tk_surface_drag_target(const struct wui_tk_surface *surface);

/* Borrows root as the surface root. Changing the root detaches the old root and all
 * overlays. Pass NULL to clear the root before moving it to another surface. Setting
 * the current root again preserves its overlays. Returns false for a NULL surface or
 * a destroyed widget, a child, an overlay, or another surface's root. If a callback
 * attaches or destroys the new root during detachment, returns false with the old
 * tree detached. */
WUI_TK_EXPORT bool wui_tk_surface_set_root(struct wui_tk_surface *surface, struct wui_tk_widget *root);
/* Returns the root widget of surface. Returns NULL for a NULL surface or a surface without
 * a root. */
WUI_TK_EXPORT struct wui_tk_widget *wui_tk_surface_root(const struct wui_tk_surface *surface);

/* Borrows overlay as the topmost overlay. Returns false for a NULL argument, a destroyed
 * widget, a widget with a parent or surface (including an existing overlay or root on
 * this surface), or an allocation failure. Detach the widget before changing its role. */
WUI_TK_EXPORT bool wui_tk_surface_add_overlay(struct wui_tk_surface *surface, struct wui_tk_widget *overlay);
/* Removes overlay from the overlays of surface and detaches overlay from surface. Returns
 * false when overlay is not an overlay of surface. */
WUI_TK_EXPORT bool wui_tk_surface_remove_overlay(struct wui_tk_surface *surface, struct wui_tk_widget *overlay);
/* Returns the number of overlays on surface. Returns 0 for a NULL surface. */
WUI_TK_EXPORT size_t wui_tk_surface_overlay_count(const struct wui_tk_surface *surface);
/* Returns the overlay of surface at index in overlay order. Returns NULL for a NULL surface
 * or an out-of-range index. */
WUI_TK_EXPORT struct wui_tk_widget *wui_tk_surface_overlay_at(const struct wui_tk_surface *surface, size_t index);

/* Sets the borrowed host CSS sheet of surface, rebuilds the merged sheet in the style
 * context of surface, and invalidates measurement of the root. Accepts NULL surface as a
 * no-op. */
WUI_TK_EXPORT void wui_tk_surface_set_sheet(struct wui_tk_surface *surface, const wui_tk_css_sheet *sheet);
/* Sets the borrowed overlay CSS sheet of surface and rebuilds the merged sheet in the style
 * context of surface. Accepts NULL surface as a no-op. */
WUI_TK_EXPORT void wui_tk_surface_set_overlay_sheet(struct wui_tk_surface *surface, const wui_tk_css_sheet *sheet);
/* Copies palette and metrics into surface, using the dark palette preset for a NULL palette
 * and default metrics for NULL or invalid metrics, and invalidates measurement of the root.
 * Accepts NULL surface as a no-op. */
WUI_TK_EXPORT void wui_tk_surface_set_theme(
    struct wui_tk_surface *surface,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics);
/* Attaches fonts, a borrowed font session, to surface for its retained widget text, or
 * detaches the session when fonts is NULL. With a session, built-in widgets measure text with
 * the session text helpers and draw proportional pixel-space text runs (WUI_TK_OP_TEXT_RUN)
 * with the CSS font-family, font-size, font-weight, font-style, and line-height of their
 * styles; without one, they measure with the cell metrics of the scale context
 * (wui_tk_surface_set_scale()) and draw cell-grid text (WUI_TK_OP_GRID_TEXT). A session
 * change, and every later change of fonts that can change text measurement (settings,
 * attached faces, or system fallback faces), restyle, measure, lay out, and paint the root
 * and every overlay again in the next frame. Device pixel ratio switches and glyph atlas
 * changes, which also change the font epoch (wui_tk_font_get_epoch()), do not: the widgets
 * measure their text at the DPI scale of the scale context of surface
 * (wui_tk_surface_set_scale()), regardless of the ratio of the last wui_tk_font_begin_frame()
 * call, so the surfaces of windows with different device pixel ratios can share fonts. Keep
 * fonts alive until the surface is finished or the session is detached, and render the
 * scenes of surface with a renderer of the same session. Each frame, call
 * wui_tk_font_begin_frame(fonts, dpr) with the device pixel ratio of the window of surface
 * before wui_tk_surface_tick() and wui_tk_surface_build_scene(), so that its text runs
 * rasterize at that ratio, and render another frame when wui_tk_font_needs_frame(fonts)
 * returns true after presenting. Call on the UI thread. Accepts NULL surface as a no-op. */
WUI_TK_EXPORT void wui_tk_surface_set_fonts(struct wui_tk_surface *surface, wui_tk_font_session *fonts);
/* Returns the font session borrowed by surface, or NULL when surface is NULL or has no font
 * session attached. */
WUI_TK_EXPORT wui_tk_font_session *wui_tk_surface_fonts(const struct wui_tk_surface *surface);
/* Sets the scale context that resolves the CSS lengths and the default font size of the
 * widgets of surface, and restyles and measures the widgets when it changes.
 * Supply dpi_scale alone for 8x16 logical fallback cells, or set cell_w and
 * cell_h to measured device-pixel dimensions. See wui_tk_css_scale_set().
 * A nonpositive or nonfinite font_size selects WUI_TK_CSS_DEFAULT_FONT_SIZE
 * logical pixels at dpi_scale. Accepts NULL. */
WUI_TK_EXPORT void wui_tk_surface_set_scale(struct wui_tk_surface *surface, wui_tk_css_scale_ctx scale);
/* Returns the scale context of surface, with the values of wui_tk_css_scale_default() for
 * values that are not positive; font_size is 0 when the default font size applies. Returns a
 * zeroed scale context when surface is NULL. */
WUI_TK_EXPORT wui_tk_css_scale_ctx wui_tk_surface_scale(const struct wui_tk_surface *surface);
/* Sets the viewport size of surface, cancelling the tooltip and invalidating measurement of
 * the root and overlays when the size changes, and prepares surface. Accepts NULL surface
 * as a no-op. */
WUI_TK_EXPORT void wui_tk_surface_resize(struct wui_tk_surface *surface, wui_tk_vec2i viewport);
/* Returns the viewport size of surface. Returns a zero size for a NULL surface. */
WUI_TK_EXPORT wui_tk_vec2i wui_tk_surface_viewport(const struct wui_tk_surface *surface);

/* Dispatches event to the widgets of surface according to the kind of event, including
 * overlays, the modal widget, and the focused widget. Losing window focus cancels
 * pointer capture before event delivery. Returns true when a widget consumes
 * event and false when surface or event is NULL, when surface is busy, or when no widget
 * consumes event. Posted callbacks can destroy surface before dispatch returns. */
WUI_TK_EXPORT bool wui_tk_surface_dispatch(struct wui_tk_surface *surface, const wui_tk_ui_event *event);
/* Delivers a window focus change event to root and, when the focused widget on surface
 * does not lie on the path from the open modal or root to its ancestors, to the focused
 * widget first. Losing window focus cancels pointer capture before event delivery.
 * Does nothing when event is NULL. Skips the focused-widget check when
 * surface is NULL and skips root delivery when root is NULL. */
WUI_TK_EXPORT void wui_tk_surface_deliver_window_focus(
    struct wui_tk_surface *surface,
    struct wui_tk_widget *root,
    const wui_tk_ui_event *event);
/* Sets the default focus widget of surface, used as the key target when no widget is
 * focused. Accepts NULL surface as a no-op, and a NULL widget clears the default focus
 * widget. */
WUI_TK_EXPORT void wui_tk_surface_set_default_focus(struct wui_tk_surface *surface, struct wui_tk_widget *widget);
/* Returns the widget that receives key and text events on surface: the focused widget,
 * otherwise the modal widget, otherwise a nonstale default focus widget, otherwise the
 * root. Returns NULL for a NULL surface. */
WUI_TK_EXPORT struct wui_tk_widget *wui_tk_surface_key_target(const struct wui_tk_surface *surface);
/* Returns the command scope declared closest to the key target of surface, walking from the
 * key target to its ancestors. Returns the app command scope when no ancestor declares a
 * scope or surface is NULL. */
WUI_TK_EXPORT uint8_t wui_tk_surface_command_scope(const struct wui_tk_surface *surface);
/* Marks deferred key text on surface as kept for the current key dispatch so that a host
 * adapter retains the text instead of replacing it. Accepts NULL surface as a no-op. */
WUI_TK_EXPORT void wui_tk_surface_keep_key_text(struct wui_tk_surface *surface);
/* Returns true when deferred key text is marked kept on surface for the current dispatch.
 * Returns false for a NULL surface. */
WUI_TK_EXPORT bool wui_tk_surface_key_text_kept(const struct wui_tk_surface *surface);

/* Moves keyboard focus on surface to widget, sending focus-out and focus-in events, or
 * clears focus when widget is NULL. A stale or disabled widget does not take focus, and a
 * NULL surface is a no-op. Posted callbacks can destroy surface before focus returns. */
WUI_TK_EXPORT void wui_tk_surface_focus(struct wui_tk_surface *surface, struct wui_tk_widget *widget);
/* Returns the focused widget of surface. Returns NULL for a NULL surface or when no widget
 * is focused. */
WUI_TK_EXPORT struct wui_tk_widget *wui_tk_surface_focused(const struct wui_tk_surface *surface);
/* Returns the pointer-capturing widget of surface. Returns NULL for a NULL surface or when
 * no widget captures the pointer. */
WUI_TK_EXPORT struct wui_tk_widget *wui_tk_surface_captured(const struct wui_tk_surface *surface);
/* Returns the context target widget of surface. Returns NULL for a NULL surface. */
WUI_TK_EXPORT struct wui_tk_widget *wui_tk_surface_context_target(const struct wui_tk_surface *surface);
/* Sets the context target of surface to target when target belongs to surface and clears
 * the context target otherwise. Accepts NULL surface as a no-op. */
WUI_TK_EXPORT void wui_tk_surface_set_context_target(struct wui_tk_surface *surface, struct wui_tk_widget *target);
/* Moves focus on surface to the next focusable widget after the focused widget in the modal
 * or root tree, wrapping to the first focusable widget. Returns false when surface or the
 * root of surface is NULL or no widget is focusable. */
WUI_TK_EXPORT bool wui_tk_surface_focus_next(struct wui_tk_surface *surface);
/* Moves focus on surface to the previous focusable widget before the focused widget in the
 * modal or root tree, wrapping to the last focusable widget. Returns false when surface or
 * the root of surface is NULL or no widget is focusable. */
WUI_TK_EXPORT bool wui_tk_surface_focus_prev(struct wui_tk_surface *surface);
/* Clears pointer capture on surface and sends a capture-lost event to the captured widget.
 * Accepts NULL surface as a no-op. */
WUI_TK_EXPORT void wui_tk_surface_cancel_capture(struct wui_tk_surface *surface);
/* Returns true when surface has a modal widget. Returns false for a NULL surface. */
WUI_TK_EXPORT bool wui_tk_surface_has_modal(const struct wui_tk_surface *surface);

/* Returns the topmost widget on surface at pos, testing overlays from last to first before
 * the root. Returns NULL for a NULL surface or when no widget contains pos. */
WUI_TK_EXPORT struct wui_tk_widget *wui_tk_surface_hit_test(struct wui_tk_surface *surface, wui_tk_vec2i pos);
/* Returns the drop target widget on surface at pos. Returns NULL when no widget is hit or
 * the hit widget lies outside the modal widget of surface. */
WUI_TK_EXPORT struct wui_tk_widget *wui_tk_surface_drop_target(struct wui_tk_surface *surface, wui_tk_vec2i pos);
/* Dispatches event to target on surface, stopping bubbling at the modal widget when target
 * lies in the modal subtree. Returns false when surface, target, or event is NULL or no
 * widget consumes event. */
WUI_TK_EXPORT bool wui_tk_surface_drop_event(struct wui_tk_surface *surface, struct wui_tk_widget *target, const wui_tk_ui_event *event);

/* Returns the cursor for the pointer position of surface from the captured or hovered
 * widget chain, falling back to the arrow cursor. Returns the arrow cursor for a NULL
 * surface. */
WUI_TK_EXPORT wui_tk_cursor wui_tk_surface_cursor(const struct wui_tk_surface *surface);
/* Advances time-dependent state on surface to now_ms by ticking the root, the overlays, and
 * the tooltip of surface. Returns true when a frame is due at now_ms and false for a NULL
 * or busy surface. */
WUI_TK_EXPORT bool wui_tk_surface_tick(struct wui_tk_surface *surface, uint64_t now_ms);
/* Returns the next tick deadline in milliseconds stored on surface. Returns 0 for a NULL
 * surface or when surface is idle. */
WUI_TK_EXPORT uint64_t wui_tk_surface_next_deadline(const struct wui_tk_surface *surface);

/* Returns true if the host provides try_copy_text or copy_text. A NULL surface
 * returns false. The clipboard can still reject the next copy. */
WUI_TK_EXPORT bool wui_tk_surface_can_copy(const struct wui_tk_surface *surface);
/* Returns true when the host of surface provides a paste-text callback. Returns false for a
 * NULL surface. */
WUI_TK_EXPORT bool wui_tk_surface_can_paste(const struct wui_tk_surface *surface);
/* Passes the NUL-terminated UTF-8 string to try_copy_text, or to copy_text if
 * try_copy_text is absent. Returns false if the host rejects the copy, neither
 * callback exists, or surface or text is NULL. */
WUI_TK_EXPORT bool wui_tk_surface_copy_text(struct wui_tk_surface *surface, const char *text);
/* Requests clipboard text for the currently focused widget. The reply follows
 * that widget across focus changes and is discarded if the widget detaches.
 * Returns false if the surface, focus, callback, or queue storage is unavailable. */
WUI_TK_EXPORT bool wui_tk_surface_paste_text(struct wui_tk_surface *surface);
/* Returns true when the host of surface provides a copy-primary callback. Returns false for
 * a NULL surface. */
WUI_TK_EXPORT bool wui_tk_surface_can_copy_primary(const struct wui_tk_surface *surface);
/* Returns true when the host of surface provides a paste-primary callback. Returns false
 * for a NULL surface. */
WUI_TK_EXPORT bool wui_tk_surface_can_paste_primary(const struct wui_tk_surface *surface);
/* Copies text through the copy-primary host callback of surface. Returns false when
 * surface, text, or the copy-primary callback is NULL. */
WUI_TK_EXPORT bool wui_tk_surface_copy_primary(struct wui_tk_surface *surface, const char *text);
/* Requests the primary selection for the currently focused widget. Discards
 * the reply if no widget has focus at request time or the widget detaches.
 * Returns false if the surface, callback, or queue storage is unavailable. */
WUI_TK_EXPORT bool wui_tk_surface_paste_primary(struct wui_tk_surface *surface);
/* Feature flag indicating support for canceling pending clipboard deliveries by widget. */
#define WUI_TK_HAS_CANCEL_PASTE 1
/* Cancels pending paste requests for widget and its descendants. Call
 * wui_tk_widget_cancel_paste() when a live widget changes its editing target.
 * Accepts NULL. */
WUI_TK_EXPORT void wui_tk_widget_cancel_paste(struct wui_tk_widget *widget);
/* Returns true while a paste that widget requested can still arrive. Returns
 * false after the reply, and when no reply will come because the host
 * rejected the request, the transfer failed, or the request was canceled.
 * Returns false for NULL. */
WUI_TK_EXPORT bool wui_tk_widget_paste_pending(const struct wui_tk_widget *widget);
/* Reports input through the set-text-input host callback of surface. Returns false when
 * surface or the set-text-input callback is NULL. */
WUI_TK_EXPORT bool wui_tk_surface_set_text_input(struct wui_tk_surface *surface, const wui_tk_text_input *input);
/* Opens target through the open-url host callback of surface. Returns false when surface or
 * the open-url callback is NULL, when target is NULL, or when target is empty. */
WUI_TK_EXPORT bool wui_tk_surface_open_url(struct wui_tk_surface *surface, const char *target);
/* Returns the double-click interval in milliseconds reported by the host callback of
 * surface. Returns WUI_TK_DOUBLE_CLICK_FALLBACK_MS for a NULL surface or a NULL callback. */
WUI_TK_EXPORT uint32_t wui_tk_surface_double_click_interval_ms(const struct wui_tk_surface *surface);

/* Requests a frame on surface, invoking the request-frame host callback when no frame
 * request is pending. Accepts NULL surface as a no-op. */
WUI_TK_EXPORT void wui_tk_surface_request_frame(struct wui_tk_surface *surface);
/* Returns true when a frame request is pending on surface. Returns false for a NULL
 * surface. */
WUI_TK_EXPORT bool wui_tk_surface_frame_pending(const struct wui_tk_surface *surface);
/* Clears a pending frame request on surface and returns whether a request was pending.
 * Returns false for a NULL surface. */
WUI_TK_EXPORT bool wui_tk_surface_take_frame_request(struct wui_tk_surface *surface);

/* Prepares the widget tree of surface by preparing widgets, applying styles, and measuring
 * and laying out the root and overlays. Does nothing for a NULL or busy surface. */
WUI_TK_EXPORT void wui_tk_surface_prepare(struct wui_tk_surface *surface);
/* Builds the scene of surface into scene from the root, overlays, and tooltip widget of
 * surface; a NULL surface resets scene to an empty scene. Returns WUI_TK_ERR_INVALID_ARG
 * when scene is NULL or surface is busy, WUI_TK_ERR_OUT_OF_MEMORY when the scene cannot
 * reset, and WUI_TK_ERR_OVERFLOW when a widget cannot append a valid scene. */
WUI_TK_EXPORT wui_tk_status wui_tk_surface_build_scene(struct wui_tk_surface *surface, wui_tk_scene *scene);


/* Declarative node kind discriminant for wui_tk_node_desc.
 * Values 0..10 remain stable; 11..20 extend with retained widgets. */
typedef enum wui_tk_node_kind {
    WUI_TK_NODE_ROW = 0,
    WUI_TK_NODE_COLUMN = 1,
    WUI_TK_NODE_STACK = 2,
    WUI_TK_NODE_LABEL = 3,
    WUI_TK_NODE_BUTTON = 4,
    WUI_TK_NODE_CHECKBOX = 5,
    WUI_TK_NODE_INPUT = 6,
    WUI_TK_NODE_DROPDOWN = 7,
    WUI_TK_NODE_SCROLLVIEW = 8,
    WUI_TK_NODE_SLICE = 9,
    WUI_TK_NODE_WIDGET = 10,
    WUI_TK_NODE_LIST = 11,
    WUI_TK_NODE_MENU = 12,
    WUI_TK_NODE_RADIO = 13,
    WUI_TK_NODE_SWITCH = 14,
    WUI_TK_NODE_SLIDER = 15,
    WUI_TK_NODE_PROGRESS = 16,
    WUI_TK_NODE_SPINNER = 17,
    WUI_TK_NODE_ICON = 18,
    WUI_TK_NODE_TABBAR = 19,
    WUI_TK_NODE_PALETTE = 20
} wui_tk_node_kind;

/* Label alignment modes for WUI_TK_NODE_LABEL. */
typedef enum wui_tk_label_align {
    WUI_TK_LABEL_LEFT = 0,
    WUI_TK_LABEL_CENTER = 1,
    WUI_TK_LABEL_RIGHT = 2
} wui_tk_label_align;

/* Label wrapping modes for WUI_TK_NODE_LABEL and wui_tk_label. */
typedef enum wui_tk_label_wrap {
    WUI_TK_LABEL_WRAP_WORD = 0,
    WUI_TK_LABEL_WRAP_CHAR = 1,
    WUI_TK_LABEL_CLIP = 2,
    WUI_TK_LABEL_ELLIPSIS = 3
} wui_tk_label_wrap;

typedef struct wui_tk_node_label_props {
    wui_tk_str text;
    uint32_t align;
    uint8_t wrap;
    uint8_t disabled;
    uint8_t selectable;
    uint8_t reserved;
    wui_tk_str link;
} wui_tk_node_label_props;

typedef struct wui_tk_node_button_props {
    wui_tk_str text;
    uint8_t primary;
    uint8_t disabled;
    uint8_t reserved[6];
} wui_tk_node_button_props;

typedef struct wui_tk_node_checkbox_props {
    wui_tk_str text;
    uint8_t checked;
    uint8_t disabled;
    uint8_t reserved[6];
} wui_tk_node_checkbox_props;

typedef struct wui_tk_node_input_props {
    wui_tk_str text;
    wui_tk_str placeholder;
    wui_tk_str accessible_name;
    uint8_t read_only;
    uint8_t disabled;
    uint8_t reserved[6];
} wui_tk_node_input_props;

/* Dropdown choice with NUL-terminated label and value. A NULL value uses the label. */
typedef struct wui_tk_dropdown_item {
    const char *label;
    const char *value;
} wui_tk_dropdown_item;

typedef struct wui_tk_node_dropdown_props {
    const wui_tk_dropdown_item *items;
    size_t item_count;
    size_t selected_index;
    uint8_t disabled;
    uint8_t reserved[7];
    wui_tk_str selected_value;
    wui_tk_str accessible_name;
} wui_tk_node_dropdown_props;

typedef struct wui_tk_node_scrollview_props {
    int32_t scroll_step;
    uint8_t scrollbar;
    uint8_t reserved[3];
} wui_tk_node_scrollview_props;

/* List item with NUL-terminated text and an optional stable key. NULL label creates
 * a separator. When key is NULL, selection follows the label across replacements. */
typedef struct wui_tk_list_item {
    const char *label;
    const char *shortcut;
    int32_t action;
    uint32_t flags;
    const char *key;
} wui_tk_list_item;

typedef wui_tk_list_item wui_tk_menu_item;

typedef const wui_tk_menu_item *(*wui_tk_menu_submenu_provider_fn)(
    void *userdata,
    int32_t action,
    int32_t *n);

typedef struct wui_tk_node_list_props {
    const wui_tk_list_item *items;
    int32_t count;
    int32_t selected;
    bool wrap_navigation;
} wui_tk_node_list_props;

typedef struct wui_tk_node_menu_props {
    const wui_tk_menu_item *items;
    int32_t count;
    wui_tk_vec2i pos;
    wui_tk_menu_submenu_provider_fn on_submenu;
    void *submenu_userdata;
    uint32_t hover_delay_ms;
} wui_tk_node_menu_props;

typedef struct wui_tk_node_slider_props {
    float min;
    float max;
    float value;
    float step;
    bool disabled;
} wui_tk_node_slider_props;

typedef struct wui_tk_node_progress_props {
    float value;
    bool indeterminate;
} wui_tk_node_progress_props;

typedef struct wui_tk_node_spinner_props {
    int32_t cell_span;
    bool running;
} wui_tk_node_spinner_props;

typedef struct wui_tk_node_icon_props {
    wui_tk_str label;
    const wui_tk_image_ref *image;
} wui_tk_node_icon_props;

/* Measure callback for WUI_TK_NODE_SLICE invoked during flex layout. */
typedef wui_tk_vec2f (*wui_tk_slice_measure_fn)(wui_tk_vec2f avail, void *userdata);

/* Paint callback for WUI_TK_NODE_SLICE invoked during scene building. */
typedef void (*wui_tk_slice_paint_fn)(
    wui_tk_slice *slice,
    wui_tk_rect2f bounds,
    void *userdata);

typedef struct wui_tk_node_slice_props {
    wui_tk_slice *slice;
    wui_tk_slice_paint_fn paint;
    wui_tk_slice_measure_fn measure;
    void *userdata;
    wui_tk_vec2f natural_size;
} wui_tk_node_slice_props;

typedef union wui_tk_node_props {
    wui_tk_node_label_props label;
    wui_tk_node_button_props button;
    wui_tk_node_checkbox_props checkbox;
    wui_tk_node_input_props input;
    wui_tk_node_dropdown_props dropdown;
    wui_tk_node_scrollview_props scrollview;
    wui_tk_node_slice_props slice;
    struct wui_tk_widget *widget;
    wui_tk_node_list_props list;
    wui_tk_node_menu_props menu;
    wui_tk_node_slider_props slider;
    wui_tk_node_progress_props progress;
    wui_tk_node_spinner_props spinner;
    wui_tk_node_icon_props icon;
} wui_tk_node_props;

/* Caller-owned slots for borrowed control handles. Set the field that matches the node
 * kind, such as .bind.input for WUI_TK_NODE_INPUT. Keep the slot alive while bound.
 * A successful mount or update writes the handle. Removing the node or destroying the
 * view clears the current slot if it still contains that handle. Use the control's
 * widget accessor, such as wui_tk_input_widget(), to obtain its base widget. */
typedef struct wui_tk_node_bindings {
    struct wui_tk_box **box;
    struct wui_tk_label **label;
    struct wui_tk_button **button;
    struct wui_tk_input **input;
    struct wui_tk_dropdown **dropdown;
    struct wui_tk_scrollview **scrollview;
    struct wui_tk_list **list;
    struct wui_tk_menu **menu;
    struct wui_tk_toggle **toggle;
    struct wui_tk_slider **slider;
    struct wui_tk_progress **progress;
    struct wui_tk_spinner **spinner;
    struct wui_tk_icon **icon;
    struct wui_tk_tabbar **tabbar;
    struct wui_tk_cmd_palette **palette;
} wui_tk_node_bindings;

typedef struct wui_tk_node_desc {
    uint32_t kind;
    int32_t action_id;
    wui_tk_str key;
    wui_tk_str class_name;
    wui_tk_str id_name;
    wui_tk_str tag_name;
    const struct wui_tk_node_desc *children;
    size_t child_count;
    wui_tk_action_fn on_action;
    void *action_userdata;
    wui_tk_event_fn on_event;
    void *event_userdata;
    struct wui_tk_widget **bind_widget;
    wui_tk_node_props props;
    wui_tk_node_bindings bind;
    /* Tooltip copied into the widget. An empty slice removes the tooltip. On a
     * WUI_TK_NODE_WIDGET node, an empty slice removes the tooltip only when the previous
     * descriptor of the node applied one, and otherwise preserves the tooltip that the
     * application set on the widget. */
    wui_tk_str tooltip;
} wui_tk_node_desc;

typedef enum wui_tk_view_error {
    WUI_TK_VIEW_OK = 0,
    WUI_TK_VIEW_ERR_INVALID_ARG = 1,
    WUI_TK_VIEW_ERR_INVALID_KIND = 2,
    WUI_TK_VIEW_ERR_INVALID_CHILDREN = 3,
    WUI_TK_VIEW_ERR_DUPLICATE_KEY = 4,
    WUI_TK_VIEW_ERR_OUT_OF_MEMORY = 5,
    WUI_TK_VIEW_ERR_BUSY = 6,
    WUI_TK_VIEW_ERR_INIT_FAILED = 7
} wui_tk_view_error;

typedef struct wui_tk_view_diagnostic {
    uint32_t error;
    uint32_t reserved;
    const wui_tk_node_desc *node;
    wui_tk_str detail;
} wui_tk_view_diagnostic;

/* Returns a static message describing error. Returns the unknown-error message for an
 * unrecognized error value. */
WUI_TK_EXPORT const char *wui_tk_view_error_message(wui_tk_view_error error);

/* Mounts root as a new declarative view and returns the view. Writes a diagnostic to
 * out_diag when out_diag is non-NULL and returns NULL on failure. */
WUI_TK_EXPORT struct wui_tk_view *wui_tk_view_mount(
    const wui_tk_node_desc *root,
    wui_tk_view_diagnostic *out_diag);

/* Updates view to match root, reconciling the mounted widget tree of view against root.
 * Returns false on failure and writes a diagnostic to out_diag when out_diag is non-NULL. */
WUI_TK_EXPORT bool wui_tk_view_update(
    struct wui_tk_view *view,
    const wui_tk_node_desc *root,
    wui_tk_view_diagnostic *out_diag);

/* Destroys view and the widgets it owns. Accepts NULL as a no-op. During an update,
 * defers destruction until the update finishes. Callbacks posted while detaching the
 * view can destroy its surface before this call returns. */
WUI_TK_EXPORT void wui_tk_view_destroy(struct wui_tk_view *view);
/* Returns the root widget of view. Returns NULL for a NULL view or a view without a root. */
WUI_TK_EXPORT struct wui_tk_widget *wui_tk_view_root(const struct wui_tk_view *view);
/* Returns the borrowed widget mounted under key, regardless of node kind. Returns NULL
 * for a NULL view, NULL key.data, an empty key, or a key without a mounted widget.
 * The result is valid while the widget remains mounted. For a typed handle, set the
 * matching .bind field in wui_tk_node_desc instead of casting the result. */
WUI_TK_EXPORT struct wui_tk_widget *wui_tk_view_find_key(
    const struct wui_tk_view *view,
    wui_tk_str key);

#ifdef WUI_TK_ENABLE_JSON
/* Serializes the widget tree rooted at the root of surface as a JSON string allocated in
 * scratch_arena. Returns an empty string when surface, the root of surface, or
 * scratch_arena is NULL or serialization fails. */
WUI_TK_EXPORT wui_tk_str wui_tk_view_inspect_json(
    const struct wui_tk_surface *surface,
    wui_tk_arena *scratch_arena);
#endif

#undef WUI_TK_VIEW_ZERO_

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_VIEW_H */
