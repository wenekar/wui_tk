/* Keymap hash lookup, chord parsing/formatting, and default bindings for wui_tk. */

#include "wui_tk/input.h"
#include "wui_tk/unicode.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

struct name_entry {
    const char *name;
    unsigned value;
};

static const struct name_entry mod_names[] = {
    {"ctrl",    WUI_TK_INPUT_MOD_CTRL},
    {"control", WUI_TK_INPUT_MOD_CTRL},
    {"shift",   WUI_TK_INPUT_MOD_SHIFT},
    {"alt",     WUI_TK_INPUT_MOD_ALT},
    {"option",  WUI_TK_INPUT_MOD_ALT},
    {"super",   WUI_TK_INPUT_MOD_SUPER},
    {"cmd",     WUI_TK_INPUT_MOD_SUPER},
    {"command", WUI_TK_INPUT_MOD_SUPER},
    {"logo",    WUI_TK_INPUT_MOD_SUPER},
    {"hyper",   WUI_TK_INPUT_MOD_HYPER},
    {"meta",    WUI_TK_INPUT_MOD_META},
};

static const struct name_entry key_names[] = {
    {"enter",       WUI_TK_INPUT_KEY_RETURN},
    {"return",      WUI_TK_INPUT_KEY_RETURN},
    {"backspace",   WUI_TK_INPUT_KEY_BACKSPACE},
    {"tab",         WUI_TK_INPUT_KEY_TAB},
    {"escape",      WUI_TK_INPUT_KEY_ESCAPE},
    {"esc",         WUI_TK_INPUT_KEY_ESCAPE},
    {"up",          WUI_TK_INPUT_KEY_UP},
    {"down",        WUI_TK_INPUT_KEY_DOWN},
    {"right",       WUI_TK_INPUT_KEY_RIGHT},
    {"left",        WUI_TK_INPUT_KEY_LEFT},
    {"home",        WUI_TK_INPUT_KEY_HOME},
    {"end",         WUI_TK_INPUT_KEY_END},
    {"pageup",      WUI_TK_INPUT_KEY_PAGE_UP},
    {"page_up",     WUI_TK_INPUT_KEY_PAGE_UP},
    {"pagedown",    WUI_TK_INPUT_KEY_PAGE_DOWN},
    {"page_down",   WUI_TK_INPUT_KEY_PAGE_DOWN},
    {"insert",      WUI_TK_INPUT_KEY_INSERT},
    {"delete",      WUI_TK_INPUT_KEY_DELETE},
    {"kp_add",      WUI_TK_INPUT_KEY_KP_ADD},
    {"kp_subtract", WUI_TK_INPUT_KEY_KP_SUBTRACT},
    {"kp_enter",    WUI_TK_INPUT_KEY_KP_ENTER},
    {"space",       ' '},
};

static bool lookup_name(
    const struct name_entry *tab,
    size_t n,
    const char *s,
    unsigned *out) {
    if (!s || !*s) {
        return false;
    }
    int first = tolower((unsigned char)s[0]);
    for (size_t i = 0; i < n; i++) {
        if (tolower((unsigned char)tab[i].name[0]) == first &&
            !ascii_strcasecmp(tab[i].name, s)) {
            *out = tab[i].value;
            return true;
        }
    }
    return false;
}

static bool parse_action_in(
    const wui_tk_command_registry *reg,
    uint8_t scope,
    const char *s,
    wui_tk_command_id *out) {
    if (!s || !out) {
        return false;
    }
    if (!ascii_strcasecmp(s, "none")) {
        *out = WUI_TK_COMMAND_NONE;
        return true;
    }
    const wui_tk_command *cmd =
        wui_tk_command_find_name_scoped(reg, scope, s);
    if (!cmd && reg != wui_tk_command_builtin()) {
        cmd = wui_tk_command_find_name_scoped(wui_tk_command_builtin(),
                                              WUI_TK_COMMAND_SCOPE_APP, s);
    }
    if (!cmd) {
        return false;
    }
    *out = cmd->id;
    return true;
}

bool wui_tk_input_parse_action(const char *s, wui_tk_command_id *out) {
    return parse_action_in(wui_tk_command_builtin(), WUI_TK_COMMAND_SCOPE_APP, s, out);
}

bool wui_tk_input_parse_keybind_style(const char *s, wui_tk_keybind_style *out) {
    if (!s || !out) {
        return false;
    }
    if (!ascii_strcasecmp(s, "legacy")) {
        *out = WUI_TK_KEYBIND_LEGACY;
        return true;
    }
    if (!ascii_strcasecmp(s, "modern")) {
        *out = WUI_TK_KEYBIND_MODERN;
        return true;
    }
    return false;
}

static bool parse_key_token(const char *tok, uint32_t *codepoint, uint16_t *key) {
    unsigned v = 0u;
    *codepoint = 0u;
    *key = WUI_TK_INPUT_KEY_NONE;

    if (lookup_name(key_names, sizeof(key_names) / sizeof(*key_names), tok, &v)) {
        if (v == ' ') {
            *codepoint = ' ';
        } else {
            *key = (uint16_t)v;
        }
        return true;
    }
    if ((tok[0] == 'f' || tok[0] == 'F') && tok[1]) {
        char *end;
        long n = strtol(tok + 1, &end, 10);
        if (!*end && n >= 1 && n <= 35) {
            *key = (uint16_t)(WUI_TK_INPUT_KEY_F1 + (n - 1));
            return true;
        }
    }
    uint32_t cp = 0u;
    int len = wui_tk_utf8_decode_one(wui_tk_cstr(tok), &cp);
    if (len > 0 && !tok[len]) {
        *codepoint = cp >= 'A' && cp <= 'Z' ? cp - 'A' + 'a' : cp;
        return true;
    }
    return false;
}

bool wui_tk_input_parse_chord(
    const char *s,
    unsigned *mods,
    uint32_t *codepoint,
    uint16_t *key) {
    if (!s || !*s || !mods || !codepoint || !key) {
        return false;
    }
    char buf[128];
    size_t n = strlen(s);
    if (n >= sizeof(buf)) {
        return false;
    }
    memcpy(buf, s, n + 1u);

    *mods = 0u;
    char *tok = buf;
    for (;;) {
        char *plus = strchr(tok, '+');
        if (!plus) {
            break;
        }
        *plus = '\0';
        unsigned m = 0u;
        if (!*tok || !lookup_name(mod_names, sizeof(mod_names) / sizeof(*mod_names),
                                  tok, &m)) {
            return false;
        }
        *mods |= m;
        tok = plus + 1;
    }
    return parse_key_token(tok, codepoint, key);
}

static void append_modifier(char *buf, size_t *pos, const char *name) {
    size_t len = strlen(name);
    memcpy(buf + *pos, name, len);
    *pos += len;
}

bool wui_tk_input_format_chord(
    unsigned mods,
    uint32_t codepoint,
    uint16_t key,
    char *out,
    size_t sz) {
    if (!out || sz == 0u) {
        return false;
    }
    out[0] = '\0';
    char buf[64] = {0};
    size_t pos = 0u;

    if (mods & WUI_TK_INPUT_MOD_CTRL) append_modifier(buf, &pos, "Ctrl+");
#ifdef __APPLE__
    if (mods & WUI_TK_INPUT_MOD_ALT) append_modifier(buf, &pos, "Option+");
#else
    if (mods & WUI_TK_INPUT_MOD_ALT) append_modifier(buf, &pos, "Alt+");
#endif
    if (mods & WUI_TK_INPUT_MOD_SHIFT) append_modifier(buf, &pos, "Shift+");
#ifdef __APPLE__
    if (mods & WUI_TK_INPUT_MOD_SUPER) append_modifier(buf, &pos, "Cmd+");
#else
    if (mods & WUI_TK_INPUT_MOD_SUPER) append_modifier(buf, &pos, "Super+");
#endif
    if (mods & WUI_TK_INPUT_MOD_HYPER) append_modifier(buf, &pos, "Hyper+");
    if (mods & WUI_TK_INPUT_MOD_META) append_modifier(buf, &pos, "Meta+");

    const char *key_str = NULL;
    char char_str[8] = {0};

    if (key >= WUI_TK_INPUT_KEY_F1 && key <= WUI_TK_INPUT_KEY_F35) {
        snprintf(char_str, sizeof(char_str), "F%d", (int)(key - WUI_TK_INPUT_KEY_F1 + 1));
        key_str = char_str;
    } else {
        switch (key) {
        case WUI_TK_INPUT_KEY_RETURN:      key_str = "Enter"; break;
        case WUI_TK_INPUT_KEY_BACKSPACE:   key_str = "Backspace"; break;
        case WUI_TK_INPUT_KEY_TAB:         key_str = "Tab"; break;
        case WUI_TK_INPUT_KEY_ESCAPE:      key_str = "Esc"; break;
        case WUI_TK_INPUT_KEY_UP:          key_str = "Up"; break;
        case WUI_TK_INPUT_KEY_DOWN:        key_str = "Down"; break;
        case WUI_TK_INPUT_KEY_LEFT:        key_str = "Left"; break;
        case WUI_TK_INPUT_KEY_RIGHT:       key_str = "Right"; break;
        case WUI_TK_INPUT_KEY_HOME:        key_str = "Home"; break;
        case WUI_TK_INPUT_KEY_END:         key_str = "End"; break;
        case WUI_TK_INPUT_KEY_PAGE_UP:     key_str = "PageUp"; break;
        case WUI_TK_INPUT_KEY_PAGE_DOWN:   key_str = "PageDown"; break;
        case WUI_TK_INPUT_KEY_INSERT:      key_str = "Insert"; break;
        case WUI_TK_INPUT_KEY_DELETE:      key_str = "Delete"; break;
        case WUI_TK_INPUT_KEY_KP_ADD:      key_str = "KP+"; break;
        case WUI_TK_INPUT_KEY_KP_SUBTRACT: key_str = "KP-"; break;
        case WUI_TK_INPUT_KEY_KP_ENTER:    key_str = "KP Enter"; break;
        default: break;
        }
    }

    if (!key_str) {
        if (codepoint == ' ') {
            key_str = "Space";
        } else if (codepoint >= 'a' && codepoint <= 'z') {
            char_str[0] = (char)(codepoint - 'a' + 'A');
            char_str[1] = '\0';
            key_str = char_str;
        } else if (codepoint >= 33u && codepoint <= 126u) {
            char_str[0] = (char)codepoint;
            char_str[1] = '\0';
            key_str = char_str;
        }
    }

    if (!key_str) {
        return false;
    }

    size_t klen = strlen(key_str);
    if (pos + klen >= sizeof(buf)) {
        return false;
    }
    memcpy(buf + pos, key_str, klen + 1u);

    if (strlen(buf) >= sz) {
        return false;
    }
    memcpy(out, buf, strlen(buf) + 1u);
    return true;
}

bool wui_tk_keymap_format_action_chord_scoped(
    const wui_tk_keymap *km,
    wui_tk_command_id action,
    uint8_t scope,
    char *out,
    size_t sz) {
    if (!km || !out || sz == 0u || action == WUI_TK_COMMAND_NONE ||
        scope >= WUI_TK_COMMAND_SCOPE_COUNT) {
        return false;
    }
    out[0] = '\0';
    for (size_t i = 0; i < km->n; i++) {
        const wui_tk_keybind *b = &km->binds[i];
        if (b->action == (uint16_t)action && b->scope == scope) {
            if (wui_tk_input_format_chord(b->mods, b->codepoint, b->key, out, sz)) {
                return true;
            }
        }
    }
    return false;
}

bool wui_tk_keymap_format_action_chord(
    const wui_tk_keymap *km,
    wui_tk_command_id action,
    char *out,
    size_t sz) {
    return wui_tk_keymap_format_action_chord_scoped(
        km, action, WUI_TK_COMMAND_SCOPE_APP, out, sz);
}

void wui_tk_keymap_free(wui_tk_keymap *km) {
    if (!km) {
        return;
    }
    free(km->hash_chord);
    free(km->hash_action);
    free(km->binds);
    *km = (wui_tk_keymap){0};
}

void wui_tk_keymap_init(wui_tk_keymap *km) {
    if (km) {
        *km = (wui_tk_keymap){0};
    }
}

void wui_tk_keymap_clear(wui_tk_keymap *km) {
    if (km) {
        km->n = 0u;
        km->hash_valid = false;
    }
}

void wui_tk_keymap_clear_scope(wui_tk_keymap *km, uint8_t scope) {
    if (!km) {
        return;
    }
    size_t kept = 0u;
    for (size_t i = 0; i < km->n; i++) {
        if (km->binds[i].scope != scope) {
            km->binds[kept++] = km->binds[i];
        }
    }
    km->n = kept;
    km->hash_valid = false;
}

static uint32_t lower_cp(uint32_t c) {
    return (c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c;
}

static inline uint32_t chord_token(uint32_t codepoint, uint16_t key) {
    return key != WUI_TK_INPUT_KEY_NONE ? 0x110000u + key : lower_cp(codepoint);
}

static inline uint64_t make_chord(uint8_t scope, unsigned mods, uint32_t token) {
    return ((uint64_t)mods << 32) | ((uint64_t)scope << 21) | token;
}

static inline uint32_t hash_chord(uint64_t chord) {
    return (uint32_t)((chord * UINT64_C(0x9e3779b97f4a7c15)) >> 32);
}

static bool rebuild_hash(wui_tk_keymap *km) {
    if (km->n > SIZE_MAX / 2u) {
        return false;
    }
    size_t min_cap = km->n * 2u;
    size_t cap = 256u;
    while (cap < min_cap) {
        if (cap > SIZE_MAX / 2u) {
            return false;
        }
        cap *= 2u;
    }
    if (cap != km->hash_cap) {
        if (cap > SIZE_MAX / sizeof(*km->hash_chord)) {
            return false;
        }
        uint64_t *chord = realloc(km->hash_chord, cap * sizeof(*chord));
        if (!chord) {
            return false;
        }
        km->hash_chord = chord;
        /* Reset hash_cap before reallocating hash_action so an OOM cannot leave mismatched capacities. */
        km->hash_cap = 0u;
        uint16_t *action = realloc(km->hash_action, cap * sizeof(*action));
        if (!action) {
            return false;
        }
        km->hash_action = action;
        km->hash_cap = cap;
    }
    memset(km->hash_chord, 0, km->hash_cap * sizeof(*km->hash_chord));
    size_t mask = km->hash_cap - 1u;
    for (size_t i = 0; i < km->n; i++) {
        const wui_tk_keybind *b = &km->binds[i];
        uint64_t chord = make_chord(b->scope, b->mods,
                                    chord_token(b->codepoint, b->key));
        size_t idx = hash_chord(chord) & mask;
        for (size_t probe = 0; probe <= mask; probe++) {
            if (km->hash_chord[idx] == 0u) {
                km->hash_chord[idx] = chord;
                km->hash_action[idx] = b->action;
                break;
            }
            if (km->hash_chord[idx] == chord) {
                break;
            }
            idx = (idx + 1u) & mask;
        }
    }
    km->hash_valid = true;
    return true;
}

static inline bool hash_lookup(
    const wui_tk_keymap *km,
    uint64_t chord,
    wui_tk_command_id *out) {
    if (!chord || !km->hash_cap) {
        return false;
    }
    size_t mask = km->hash_cap - 1u;
    size_t idx = hash_chord(chord) & mask;
    for (size_t probe = 0; probe <= mask; probe++) {
        uint64_t slot_chord = km->hash_chord[idx];
        if (slot_chord == 0u) {
            return false;
        }
        if (slot_chord == chord) {
            *out = (wui_tk_command_id)km->hash_action[idx];
            return true;
        }
        idx = (idx + 1u) & mask;
    }
    return false;
}

static bool keymap_set(
    wui_tk_keymap *km,
    uint8_t scope,
    unsigned mods,
    uint32_t codepoint,
    uint16_t key,
    uint16_t action) {
    if (!km || scope >= WUI_TK_COMMAND_SCOPE_COUNT ||
        codepoint > 0x10FFFFu ||
        (!codepoint && key == WUI_TK_INPUT_KEY_NONE)) {
        return false;
    }
    for (size_t i = 0; i < km->n; i++) {
        wui_tk_keybind *b = &km->binds[i];
        if (b->scope == scope && b->mods == mods &&
            b->codepoint == codepoint && b->key == key) {
            b->action = action;
            km->hash_valid = false;
            return true;
        }
    }
    if (km->n == km->cap) {
        if (km->cap > SIZE_MAX / 2u) {
            return false;
        }
        size_t cap = km->cap ? km->cap * 2u : WUI_TK_KEYMAP_INITIAL_CAP;
        if (cap > SIZE_MAX / sizeof(*km->binds)) {
            return false;
        }
        wui_tk_keybind *binds = realloc(km->binds, cap * sizeof(*binds));
        if (!binds) {
            return false;
        }
        km->binds = binds;
        km->cap = cap;
    }
    km->binds[km->n++] = (wui_tk_keybind){
        .mods = mods,
        .codepoint = codepoint,
        .key = key,
        .action = action,
        .scope = scope,
    };
    km->hash_valid = false;
    return true;
}

bool wui_tk_keymap_copy_scope(
    wui_tk_keymap *dst,
    const wui_tk_keymap *src,
    uint8_t scope) {
    if (!dst || !src || scope >= WUI_TK_COMMAND_SCOPE_COUNT) {
        return false;
    }
    if (dst == src) {
        return true;
    }
    wui_tk_keymap_clear_scope(dst, scope);
    for (size_t i = 0; i < src->n; i++) {
        const wui_tk_keybind *b = &src->binds[i];
        if (b->scope == scope &&
            !keymap_set(dst, scope, b->mods, b->codepoint, b->key, b->action)) {
            return false;
        }
    }
    return true;
}

bool wui_tk_keymap_apply_spec(wui_tk_keymap *km, const char *spec) {
    return wui_tk_keymap_apply_spec_scoped(km, WUI_TK_COMMAND_SCOPE_APP, spec);
}

bool wui_tk_keymap_apply_spec_scoped(
    wui_tk_keymap *km,
    uint8_t scope,
    const char *spec) {
    return wui_tk_keymap_apply_spec_registry(
        km, wui_tk_command_builtin(), scope, spec);
}

bool wui_tk_keymap_apply_spec_registry(
    wui_tk_keymap *km,
    const wui_tk_command_registry *reg,
    uint8_t scope,
    const char *spec) {
    if (!km || !spec || !reg || scope >= WUI_TK_COMMAND_SCOPE_COUNT) {
        return false;
    }
    if (!ascii_strcasecmp(spec, "clear")) {
        wui_tk_keymap_clear_scope(km, scope);
        return true;
    }
    const char *eq = strrchr(spec, '=');
    if (!eq || eq == spec) {
        return false;
    }

    char chord[128];
    size_t n = (size_t)(eq - spec);
    while (n && (spec[n - 1] == ' ' || spec[n - 1] == '\t')) {
        n--;
    }
    if (!n || n >= sizeof(chord)) {
        return false;
    }
    memcpy(chord, spec, n);
    chord[n] = '\0';

    const char *act = eq + 1;
    while (*act == ' ' || *act == '\t') {
        act++;
    }

    wui_tk_command_id action = WUI_TK_COMMAND_NONE;
    unsigned mods = 0u;
    uint32_t codepoint = 0u;
    uint16_t key = WUI_TK_INPUT_KEY_NONE;
    if (!parse_action_in(reg, scope, act, &action) ||
        !wui_tk_input_parse_chord(chord, &mods, &codepoint, &key)) {
        return false;
    }
    if (action == WUI_TK_COMMAND_NONE) {
        for (size_t i = 0; i < km->n; i++) {
            wui_tk_keybind *b = &km->binds[i];
            if (b->scope == scope && b->mods == mods &&
                b->codepoint == codepoint && b->key == key) {
                km->n--;
                if (i < km->n) {
                    memmove(&km->binds[i], &km->binds[i + 1],
                            (km->n - i) * sizeof(km->binds[0]));
                }
                km->hash_valid = false;
                return true;
            }
        }
        return true;
    }
    return keymap_set(km, scope, mods, codepoint, key, (uint16_t)action);
}

static bool lookup_scope(
    const wui_tk_keymap *km,
    uint8_t scope,
    unsigned mods,
    const wui_tk_input_key_event *ev,
    wui_tk_command_id *out) {
    if (ev->key != WUI_TK_INPUT_KEY_NONE &&
        hash_lookup(km, make_chord(scope, mods, chord_token(0u, (uint16_t)ev->key)), out)) {
        return true;
    }
    if (ev->keypad != WUI_TK_INPUT_KEY_NONE &&
        hash_lookup(km, make_chord(scope, mods, chord_token(0u, (uint16_t)ev->keypad)), out)) {
        return true;
    }
    if (ev->codepoint && ev->codepoint <= 0x10FFFFu &&
        hash_lookup(km, make_chord(scope, mods, chord_token(ev->codepoint, WUI_TK_INPUT_KEY_NONE)), out)) {
        return true;
    }
    if (ev->shifted && ev->shifted <= 0x10FFFFu &&
        lower_cp(ev->shifted) != lower_cp(ev->codepoint) &&
        hash_lookup(km, make_chord(scope, mods, chord_token(ev->shifted, WUI_TK_INPUT_KEY_NONE)), out)) {
        return true;
    }
    if (ev->base && ev->base <= 0x10FFFFu && (!ev->codepoint || ev->codepoint >= 0x80) &&
        hash_lookup(km, make_chord(scope, mods, chord_token(ev->base, WUI_TK_INPUT_KEY_NONE)), out)) {
        return true;
    }
    return false;
}

wui_tk_command_id wui_tk_keymap_lookup(
    const wui_tk_keymap *km,
    const wui_tk_input_key_event *ev) {
    return wui_tk_keymap_lookup_scoped(km, ev, WUI_TK_COMMAND_SCOPE_APP);
}

wui_tk_command_id wui_tk_keymap_lookup_scoped(
    const wui_tk_keymap *km,
    const wui_tk_input_key_event *ev,
    uint8_t scope) {
    if (!km || !ev || scope >= WUI_TK_COMMAND_SCOPE_COUNT) {
        return WUI_TK_COMMAND_NONE;
    }
    unsigned mods = ev->mods & ~(unsigned)(WUI_TK_INPUT_MOD_CAPS | WUI_TK_INPUT_MOD_NUM);
    if (!km->hash_valid && !rebuild_hash((wui_tk_keymap *)km)) {
        return WUI_TK_COMMAND_NONE;
    }

    wui_tk_command_id sc = WUI_TK_COMMAND_NONE;
    if (scope != WUI_TK_COMMAND_SCOPE_APP && lookup_scope(km, scope, mods, ev, &sc)) {
        return sc;
    }
    if (lookup_scope(km, WUI_TK_COMMAND_SCOPE_APP, mods, ev, &sc)) {
        return sc;
    }
    return WUI_TK_COMMAND_NONE;
}

static void add_bind(
    wui_tk_keymap *km,
    unsigned mods,
    uint32_t cp,
    uint16_t key,
    wui_tk_command_id action) {
    keymap_set(km, WUI_TK_COMMAND_SCOPE_APP, mods, cp, key, (uint16_t)action);
}

void wui_tk_keymap_defaults(
    wui_tk_keymap *km,
    const wui_tk_shortcut_policy *p,
    wui_tk_keybind_style style) {
    if (!km || !p) {
        return;
    }
    wui_tk_keymap_init(km);

#ifndef __APPLE__
    unsigned accel = (style == WUI_TK_KEYBIND_MODERN)
        ? WUI_TK_INPUT_MOD_CTRL
        : p->accel;
    unsigned accel_alt = (style == WUI_TK_KEYBIND_MODERN)
        ? (WUI_TK_INPUT_MOD_CTRL | WUI_TK_INPUT_MOD_SHIFT)
        : p->accel_alt;
    const unsigned accels[2] = {accel, accel_alt};
#else
    (void)style;
    const unsigned accels[2] = {p->accel, p->accel_alt};
#endif
    for (int i = 0; i < 2; i++) {
        if (!accels[i]) {
            continue;
        }
        add_bind(km, accels[i], 'c', WUI_TK_INPUT_KEY_NONE, WUI_TK_COMMAND_COPY);
        add_bind(km, accels[i], 'v', WUI_TK_INPUT_KEY_NONE, WUI_TK_COMMAND_PASTE);
    }
#ifdef __APPLE__
    add_bind(km, WUI_TK_INPUT_MOD_SUPER, 'a', WUI_TK_INPUT_KEY_NONE, WUI_TK_COMMAND_SELECT_ALL);
    add_bind(km, WUI_TK_INPUT_MOD_SUPER, 0, WUI_TK_INPUT_KEY_BACKSPACE, WUI_TK_COMMAND_KILL_LINE);
#endif

#ifdef __APPLE__
    add_bind(km, p->zoom, '+', WUI_TK_INPUT_KEY_NONE, WUI_TK_COMMAND_FONT_LARGER);
    add_bind(km, p->zoom, '=', WUI_TK_INPUT_KEY_NONE, WUI_TK_COMMAND_FONT_LARGER);
    add_bind(km, p->zoom, 0, WUI_TK_INPUT_KEY_KP_ADD, WUI_TK_COMMAND_FONT_LARGER);
    add_bind(km, p->zoom, '-', WUI_TK_INPUT_KEY_NONE, WUI_TK_COMMAND_FONT_SMALLER);
    add_bind(km, p->zoom, '_', WUI_TK_INPUT_KEY_NONE, WUI_TK_COMMAND_FONT_SMALLER);
    add_bind(km, p->zoom, 0, WUI_TK_INPUT_KEY_KP_SUBTRACT, WUI_TK_COMMAND_FONT_SMALLER);
#else
    add_bind(km, WUI_TK_INPUT_MOD_CTRL, '=', WUI_TK_INPUT_KEY_NONE,
             WUI_TK_COMMAND_FONT_LARGER);
    add_bind(km, WUI_TK_INPUT_MOD_CTRL, '-', WUI_TK_INPUT_KEY_NONE,
             WUI_TK_COMMAND_FONT_SMALLER);
    add_bind(km, p->zoom, 0, WUI_TK_INPUT_KEY_KP_ADD, WUI_TK_COMMAND_FONT_LARGER);
    add_bind(km, p->zoom, 0, WUI_TK_INPUT_KEY_KP_SUBTRACT,
             WUI_TK_COMMAND_FONT_SMALLER);
#endif

#ifdef __APPLE__
    add_bind(km, WUI_TK_INPUT_MOD_SUPER | WUI_TK_INPUT_MOD_SHIFT, 'p', WUI_TK_INPUT_KEY_NONE,
             WUI_TK_COMMAND_COMMAND_PALETTE);
#else
    add_bind(km, WUI_TK_INPUT_MOD_CTRL | WUI_TK_INPUT_MOD_SHIFT, 'p', WUI_TK_INPUT_KEY_NONE,
             WUI_TK_COMMAND_COMMAND_PALETTE);
#endif

    add_bind(km, WUI_TK_INPUT_MOD_CTRL | WUI_TK_INPUT_MOD_SHIFT, 0, WUI_TK_INPUT_KEY_F12,
             WUI_TK_COMMAND_DEBUG_OVERLAY);
#ifdef __APPLE__
    add_bind(km, WUI_TK_INPUT_MOD_SUPER, ',', WUI_TK_INPUT_KEY_NONE, WUI_TK_COMMAND_SETTINGS);
#else
    add_bind(km, WUI_TK_INPUT_MOD_CTRL | WUI_TK_INPUT_MOD_SHIFT, ',', WUI_TK_INPUT_KEY_NONE,
             WUI_TK_COMMAND_SETTINGS);
#endif

    add_bind(km, WUI_TK_INPUT_MOD_SHIFT, 0, WUI_TK_INPUT_KEY_INSERT, WUI_TK_COMMAND_PASTE);
    add_bind(km, WUI_TK_INPUT_MOD_SHIFT, 0, WUI_TK_INPUT_KEY_PAGE_UP, WUI_TK_COMMAND_SCROLL_UP);
    add_bind(km, WUI_TK_INPUT_MOD_SHIFT, 0, WUI_TK_INPUT_KEY_PAGE_DOWN,
             WUI_TK_COMMAND_SCROLL_DOWN);

    unsigned tab = p->tab_accel ? p->tab_accel : p->accel;
    if (!tab) {
        return;
    }

    add_bind(km, tab, 't', WUI_TK_INPUT_KEY_NONE, WUI_TK_COMMAND_NEW_TAB);
    add_bind(km, tab, 'w', WUI_TK_INPUT_KEY_NONE, WUI_TK_COMMAND_CLOSE_TAB);
    for (int i = 0; i < 8; i++) {
        add_bind(km, tab, (uint32_t)('1' + i), WUI_TK_INPUT_KEY_NONE,
                 (wui_tk_command_id)(WUI_TK_COMMAND_TAB_1 + i));
    }
    add_bind(km, tab, '9', WUI_TK_INPUT_KEY_NONE, WUI_TK_COMMAND_LAST_TAB);

    add_bind(km, WUI_TK_INPUT_MOD_CTRL, 0, WUI_TK_INPUT_KEY_TAB, WUI_TK_COMMAND_NEXT_TAB);
    add_bind(km, WUI_TK_INPUT_MOD_CTRL | WUI_TK_INPUT_MOD_SHIFT, 0, WUI_TK_INPUT_KEY_TAB,
             WUI_TK_COMMAND_PREV_TAB);
    add_bind(km, tab, 0, WUI_TK_INPUT_KEY_PAGE_DOWN, WUI_TK_COMMAND_NEXT_TAB);
    add_bind(km, tab, 0, WUI_TK_INPUT_KEY_PAGE_UP, WUI_TK_COMMAND_PREV_TAB);
    add_bind(km, tab, 0, WUI_TK_INPUT_KEY_F6, WUI_TK_COMMAND_FOCUS_TABS);
}

void wui_tk_keymap_reset(wui_tk_keymap *km, wui_tk_keybind_style style) {
    if (!km) {
        return;
    }
    wui_tk_keymap_clear_scope(km, WUI_TK_COMMAND_SCOPE_APP);
    wui_tk_keymap defaults;
    wui_tk_keymap_defaults(&defaults, &wui_tk_platform_shortcuts, style);
    for (size_t i = 0; i < defaults.n; i++) {
        const wui_tk_keybind *b = &defaults.binds[i];
        keymap_set(km, b->scope, b->mods, b->codepoint, b->key, b->action);
    }
    wui_tk_keymap_free(&defaults);
}
