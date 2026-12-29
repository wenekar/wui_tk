#define _GNU_SOURCE

#include "host/yasl/accessibility_internal.h"

#include <wui_tk/accessibility.h>
#include <wui_tk/types.h>
#include <wui_tk/unicode.h>
#include <wui_tk/view.h>
#include <yasl/yasl.h>

#include <accesskit.h>
#include <limits.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#if defined(__linux__)
#ifdef WUI_TK_ACCESSKIT_DLOPEN
#include <dlfcn.h>
#endif
#include <errno.h>
#include <poll.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

#ifdef WUI_TK_ACCESSKIT_DLOPEN
#ifndef WUI_TK_ACCESSKIT_SONAME
#define WUI_TK_ACCESSKIT_SONAME "libaccesskit-c-0.23.so.0"
#endif

struct accesskit_api {
    void (*action_request_free)(accesskit_action_request *);
    void (*node_add_action)(accesskit_node *, accesskit_action);
    void (*node_free)(accesskit_node *);
    accesskit_node *(*node_new)(accesskit_role);
    void (*node_push_child)(accesskit_node *, accesskit_node_id);
    void (*node_set_bounds)(accesskit_node *, accesskit_rect);
    void (*node_set_busy)(accesskit_node *);
    void (*node_set_character_lengths)(accesskit_node *, size_t, const uint8_t *);
    void (*node_set_description)(accesskit_node *, const char *);
    void (*node_set_disabled)(accesskit_node *);
    void (*node_set_expanded)(accesskit_node *, bool);
    void (*node_set_hidden)(accesskit_node *);
    void (*node_set_invalid)(accesskit_node *, accesskit_invalid);
    void (*node_set_label)(accesskit_node *, const char *);
    void (*node_set_read_only)(accesskit_node *);
    void (*node_set_required)(accesskit_node *);
    void (*node_set_selected)(accesskit_node *, bool);
    void (*node_set_text_direction)(accesskit_node *, accesskit_text_direction);
    void (*node_set_text_selection)(accesskit_node *, accesskit_text_selection);
    void (*node_set_toggled)(accesskit_node *, accesskit_toggled);
    void (*node_set_value)(accesskit_node *, const char *);
    void (*node_set_value_with_length)(accesskit_node *, const char *, size_t);
    void (*node_set_word_starts)(accesskit_node *, size_t, const uint8_t *);
    accesskit_tree_info *(*tree_info_new)(accesskit_node_id);
    void (*tree_info_set_toolkit_name)(accesskit_tree_info *, const char *);
    void (*tree_update_free)(accesskit_tree_update *);
    void (*tree_update_push_node)(accesskit_tree_update *, accesskit_node_id,
                                  accesskit_node *);
    void (*tree_update_set_tree_info)(accesskit_tree_update *,
                                      accesskit_tree_info *);
    accesskit_tree_update *(*tree_update_with_capacity_and_focus)(
        size_t, accesskit_node_id);
    void (*unix_adapter_free)(accesskit_unix_adapter *);
    accesskit_unix_adapter *(*unix_adapter_new)(
        accesskit_activation_handler_callback, void *,
        accesskit_action_handler_callback, void *,
        accesskit_deactivation_handler_callback, void *);
    void (*unix_adapter_update_if_active)(
        accesskit_unix_adapter *, accesskit_tree_update_factory, void *);
    void (*unix_adapter_update_window_focus_state)(
        accesskit_unix_adapter *, bool);
};

/* Guarded by accesskit_load_mutex until loaded; immutable once loaded because
 * the sidecar library stays mapped for the lifetime of the process. */
static pthread_mutex_t accesskit_load_mutex = PTHREAD_MUTEX_INITIALIZER;
static struct accesskit_api ak_api;
static void *ak_lib;

static void *accesskit_open_relative(const char *dir, const char *rel,
                                     const char *name)
{
    size_t need = strlen(dir) + strlen(rel) + strlen(name) + 1;
    char *path = malloc(need);
    if (!path)
        return NULL;
    snprintf(path, need, "%s%s%s", dir, rel, name);
    void *lib = dlopen(path, RTLD_LAZY | RTLD_LOCAL);
    free(path);
    return lib;
}

static void *accesskit_open_library(void)
{
    const char *override = getenv("WUI_TK_ACCESSKIT_LIB");
    if (override && override[0])
        return dlopen(override, RTLD_LAZY | RTLD_LOCAL);

    static const char *const names[] = {
        WUI_TK_ACCESSKIT_SONAME,
        "libaccesskit-c-0.23.so",
    };

    char exe[4096];
    ssize_t len = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (len > 0) {
        exe[len] = '\0';
        char *slash = strrchr(exe, '/');
        if (slash) {
            *slash = '\0';
            const char *dir = exe[0] ? exe : "";
            for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
                if (i > 0 && strcmp(names[i], names[0]) == 0)
                    continue;
                void *lib = accesskit_open_relative(dir, "/", names[i]);
                if (lib)
                    return lib;
            }
            for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
                if (i > 0 && strcmp(names[i], names[0]) == 0)
                    continue;
                void *lib = accesskit_open_relative(dir, "/../lib/", names[i]);
                if (lib)
                    return lib;
            }
        }
    }

    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (i > 0 && strcmp(names[i], names[0]) == 0)
            continue;
        void *lib = dlopen(names[i], RTLD_LAZY | RTLD_LOCAL);
        if (lib)
            return lib;
    }

#ifdef WUI_TK_ACCESSKIT_BUILD_PATH
    {
        void *lib = dlopen(WUI_TK_ACCESSKIT_BUILD_PATH, RTLD_LAZY | RTLD_LOCAL);
        if (lib)
            return lib;
    }
#endif
    return NULL;
}

static bool accesskit_ensure_loaded(void)
{
    pthread_mutex_lock(&accesskit_load_mutex);
    if (ak_lib) {
        pthread_mutex_unlock(&accesskit_load_mutex);
        return true;
    }

#define AK_SYM(field) \
    { .name = "accesskit_" #field, .offset = offsetof(struct accesskit_api, field) }
    static const struct {
        const char *name;
        size_t offset;
    } syms[] = {
        AK_SYM(action_request_free),
        AK_SYM(node_add_action),
        AK_SYM(node_free),
        AK_SYM(node_new),
        AK_SYM(node_push_child),
        AK_SYM(node_set_bounds),
        AK_SYM(node_set_busy),
        AK_SYM(node_set_character_lengths),
        AK_SYM(node_set_description),
        AK_SYM(node_set_disabled),
        AK_SYM(node_set_expanded),
        AK_SYM(node_set_hidden),
        AK_SYM(node_set_invalid),
        AK_SYM(node_set_label),
        AK_SYM(node_set_read_only),
        AK_SYM(node_set_required),
        AK_SYM(node_set_selected),
        AK_SYM(node_set_text_direction),
        AK_SYM(node_set_text_selection),
        AK_SYM(node_set_toggled),
        AK_SYM(node_set_value),
        AK_SYM(node_set_value_with_length),
        AK_SYM(node_set_word_starts),
        AK_SYM(tree_info_new),
        AK_SYM(tree_info_set_toolkit_name),
        AK_SYM(tree_update_free),
        AK_SYM(tree_update_push_node),
        AK_SYM(tree_update_set_tree_info),
        AK_SYM(tree_update_with_capacity_and_focus),
        AK_SYM(unix_adapter_free),
        AK_SYM(unix_adapter_new),
        AK_SYM(unix_adapter_update_if_active),
        AK_SYM(unix_adapter_update_window_focus_state),
    };
#undef AK_SYM

    void *lib = accesskit_open_library();
    if (!lib) {
        pthread_mutex_unlock(&accesskit_load_mutex);
        return false;
    }

    struct accesskit_api tmp = {0};
    for (size_t i = 0; i < sizeof(syms) / sizeof(syms[0]); i++) {
        void *fn = dlsym(lib, syms[i].name);
        if (!fn) {
            dlclose(lib);
            pthread_mutex_unlock(&accesskit_load_mutex);
            return false;
        }
        memcpy((char *)&tmp + syms[i].offset, &fn, sizeof(fn));
    }

    ak_api = tmp;
    ak_lib = lib;
    pthread_mutex_unlock(&accesskit_load_mutex);
    return true;
}

#define accesskit_action_request_free ak_api.action_request_free
#define accesskit_node_add_action ak_api.node_add_action
#define accesskit_node_free ak_api.node_free
#define accesskit_node_new ak_api.node_new
#define accesskit_node_push_child ak_api.node_push_child
#define accesskit_node_set_bounds ak_api.node_set_bounds
#define accesskit_node_set_busy ak_api.node_set_busy
#define accesskit_node_set_character_lengths ak_api.node_set_character_lengths
#define accesskit_node_set_description ak_api.node_set_description
#define accesskit_node_set_disabled ak_api.node_set_disabled
#define accesskit_node_set_expanded ak_api.node_set_expanded
#define accesskit_node_set_hidden ak_api.node_set_hidden
#define accesskit_node_set_invalid ak_api.node_set_invalid
#define accesskit_node_set_label ak_api.node_set_label
#define accesskit_node_set_read_only ak_api.node_set_read_only
#define accesskit_node_set_required ak_api.node_set_required
#define accesskit_node_set_selected ak_api.node_set_selected
#define accesskit_node_set_text_direction ak_api.node_set_text_direction
#define accesskit_node_set_text_selection ak_api.node_set_text_selection
#define accesskit_node_set_toggled ak_api.node_set_toggled
#define accesskit_node_set_value ak_api.node_set_value
#define accesskit_node_set_value_with_length ak_api.node_set_value_with_length
#define accesskit_node_set_word_starts ak_api.node_set_word_starts
#define accesskit_tree_info_new ak_api.tree_info_new
#define accesskit_tree_info_set_toolkit_name ak_api.tree_info_set_toolkit_name
#define accesskit_tree_update_free ak_api.tree_update_free
#define accesskit_tree_update_push_node ak_api.tree_update_push_node
#define accesskit_tree_update_set_tree_info ak_api.tree_update_set_tree_info
#define accesskit_tree_update_with_capacity_and_focus ak_api.tree_update_with_capacity_and_focus
#define accesskit_unix_adapter_free ak_api.unix_adapter_free
#define accesskit_unix_adapter_new ak_api.unix_adapter_new
#define accesskit_unix_adapter_update_if_active ak_api.unix_adapter_update_if_active
#define accesskit_unix_adapter_update_window_focus_state ak_api.unix_adapter_update_window_focus_state
#elif defined(__linux__)
static bool accesskit_ensure_loaded(void)
{
    return true;
}
#endif

#define RUN_CHARACTERS 255

struct text_run {
    uint64_t id, owner;
    size_t ordinal, offset, length;
    uint8_t lengths[RUN_CHARACTERS];
    uint8_t words[RUN_CHARACTERS];
    uint8_t characters, word_count;
};

struct text_model {
    struct text_run *runs;
    int count, capacity;
};

struct provider_window {
    struct provider_window *next;
    uintptr_t token;
    struct yasl_surface *surface;
    wui_tk_accessibility_action_sink_fn action_sink;
    void *action_userdata;
    wui_tk_accessibility_tree snapshot;
    struct text_model text;
    uint64_t activation_generation, published_generation;
#ifdef __APPLE__
    accesskit_macos_subclassing_adapter *adapter;
#else
    accesskit_unix_adapter *adapter;
#endif
    bool active, eager, disabled, popup, focus_known, window_focused;
};

/* Unix adapter removal is asynchronous. Late callbacks use a token, not a
 * pointer to storage that the window can release. */
static pthread_mutex_t providers_mutex = PTHREAD_MUTEX_INITIALIZER;
static struct provider_window *providers;
static uintptr_t next_token;

static struct provider_window *provider_for_token(void *userdata)
{
    uintptr_t token = (uintptr_t)userdata;
    for (struct provider_window *window = providers; window; window = window->next)
        if (window->token == token)
            return window;
    return NULL;
}

static accesskit_role role_for_node(const wui_tk_accessibility_node *node)
{
    switch (node->role) {
    case WUI_TK_ACCESSIBILITY_ROLE_WINDOW: return ACCESSKIT_ROLE_WINDOW;
    case WUI_TK_ACCESSIBILITY_ROLE_GROUP: return ACCESSKIT_ROLE_GROUP;
    case WUI_TK_ACCESSIBILITY_ROLE_DIALOG: return ACCESSKIT_ROLE_DIALOG;
    case WUI_TK_ACCESSIBILITY_ROLE_LABEL: return ACCESSKIT_ROLE_LABEL;
    case WUI_TK_ACCESSIBILITY_ROLE_HEADING: return ACCESSKIT_ROLE_HEADING;
    case WUI_TK_ACCESSIBILITY_ROLE_BUTTON:
    case WUI_TK_ACCESSIBILITY_ROLE_TOGGLE_BUTTON: return ACCESSKIT_ROLE_BUTTON;
    case WUI_TK_ACCESSIBILITY_ROLE_CHECKBOX: return ACCESSKIT_ROLE_CHECK_BOX;
    case WUI_TK_ACCESSIBILITY_ROLE_RADIO_BUTTON: return ACCESSKIT_ROLE_RADIO_BUTTON;
    case WUI_TK_ACCESSIBILITY_ROLE_TAB_LIST: return ACCESSKIT_ROLE_TAB_LIST;
    case WUI_TK_ACCESSIBILITY_ROLE_TAB: return ACCESSKIT_ROLE_TAB;
    case WUI_TK_ACCESSIBILITY_ROLE_TEXT_FIELD:
        if (node->states & WUI_TK_ACCESSIBILITY_STATE_PASSWORD)
            return ACCESSKIT_ROLE_PASSWORD_INPUT;
        return node->states & WUI_TK_ACCESSIBILITY_STATE_MULTILINE
            ? ACCESSKIT_ROLE_MULTILINE_TEXT_INPUT : ACCESSKIT_ROLE_TEXT_INPUT;
    case WUI_TK_ACCESSIBILITY_ROLE_SEARCH_FIELD: return ACCESSKIT_ROLE_SEARCH_INPUT;
    case WUI_TK_ACCESSIBILITY_ROLE_LINK: return ACCESSKIT_ROLE_LINK;
    case WUI_TK_ACCESSIBILITY_ROLE_LIST: return ACCESSKIT_ROLE_LIST;
    case WUI_TK_ACCESSIBILITY_ROLE_LIST_ITEM: return ACCESSKIT_ROLE_LIST_ITEM;
    case WUI_TK_ACCESSIBILITY_ROLE_MENU: return ACCESSKIT_ROLE_MENU;
    case WUI_TK_ACCESSIBILITY_ROLE_MENU_ITEM: return ACCESSKIT_ROLE_MENU_ITEM;
    case WUI_TK_ACCESSIBILITY_ROLE_SLIDER: return ACCESSKIT_ROLE_SLIDER;
    case WUI_TK_ACCESSIBILITY_ROLE_PROGRESS_INDICATOR: return ACCESSKIT_ROLE_PROGRESS_INDICATOR;
    case WUI_TK_ACCESSIBILITY_ROLE_SCROLL_BAR: return ACCESSKIT_ROLE_SCROLL_BAR;
    case WUI_TK_ACCESSIBILITY_ROLE_IMAGE: return ACCESSKIT_ROLE_IMAGE;
    case WUI_TK_ACCESSIBILITY_ROLE_TERMINAL: return ACCESSKIT_ROLE_TERMINAL;
    case WUI_TK_ACCESSIBILITY_ROLE_COMBO_BOX:
        return node->states & WUI_TK_ACCESSIBILITY_STATE_EDITABLE
            ? ACCESSKIT_ROLE_EDITABLE_COMBO_BOX : ACCESSKIT_ROLE_COMBO_BOX;
    default: return ACCESSKIT_ROLE_UNKNOWN;
    }
}

static bool has_text(const wui_tk_accessibility_node *node)
{
    return !(node->states & WUI_TK_ACCESSIBILITY_STATE_PASSWORD) &&
           (node->value || node->text) &&
           (node->role == WUI_TK_ACCESSIBILITY_ROLE_TEXT_FIELD ||
            node->role == WUI_TK_ACCESSIBILITY_ROLE_SEARCH_FIELD ||
            node->role == WUI_TK_ACCESSIBILITY_ROLE_TERMINAL ||
            (node->actions & WUI_TK_ACCESSIBILITY_ACTION_SET_SELECTION));
}

static int compare_text_runs(const void *a, const void *b)
{
    const struct text_run *left = a, *right = b;
    if (left->owner != right->owner)
        return left->owner < right->owner ? -1 : 1;
    return left->ordinal < right->ordinal ? -1 : left->ordinal > right->ordinal;
}

static int find_owner_first_run(const struct text_model *model, uint64_t owner)
{
    int lo = 0, hi = model->count;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (model->runs[mid].owner < owner)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

static struct text_run *new_run(struct text_model *model,
                                const struct text_model *previous,
                                const wui_tk_accessibility_tree *snapshot,
                                uint64_t owner, size_t ordinal, size_t offset)
{
    if (model->count == INT_MAX ||
        !WUI_TK_GROW_I32(model->runs, model->capacity, model->count + 1))
        return NULL;
    struct text_run *run = &model->runs[model->count++];
    *run = (struct text_run){ .owner = owner, .ordinal = ordinal, .offset = offset };
    int lo = 0, hi = previous->count;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        const struct text_run *pr = &previous->runs[mid];
        if (pr->owner < owner || (pr->owner == owner && pr->ordinal < ordinal))
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo < previous->count &&
        previous->runs[lo].owner == owner &&
        previous->runs[lo].ordinal == ordinal)
        run->id = previous->runs[lo].id;
    if (run->id && wui_tk_accessibility_tree_find(snapshot, run->id))
        run->id = 0;
    while (!run->id) {
        run->id = wui_tk_widget_accessibility_id_allocate();
        if (wui_tk_accessibility_tree_find(snapshot, run->id))
            run->id = 0;
    }
    return run;
}

static const struct text_run *run_for_position(const struct text_model *model,
                                              uint64_t owner, size_t offset)
{
    int first = find_owner_first_run(model, owner);
    if (first >= model->count || model->runs[first].owner != owner)
        return NULL;
    int end = first;
    while (end < model->count && model->runs[end].owner == owner)
        end++;
    int lo = first, hi = end;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        const struct text_run *run = &model->runs[mid];
        if (offset < run->offset + run->length)
            hi = mid;
        else
            lo = mid + 1;
    }
    return lo < end ? &model->runs[lo] : &model->runs[end - 1];
}

static accesskit_text_position text_position(const struct text_model *model,
                                             uint64_t owner, size_t offset)
{
    const struct text_run *run = run_for_position(model, owner, offset);
    if (!run)
        return (accesskit_text_position){0};
    size_t index = 0, byte = run->offset;
    while (index < run->characters && byte + run->lengths[index] <= offset)
        byte += run->lengths[index++];
    return (accesskit_text_position){ .node = run->id, .character_index = index };
}

static bool text_offset(const struct text_model *model, uint64_t owner,
                         accesskit_text_position position, size_t *offset)
{
    for (int i = 0; i < model->count; i++) {
        const struct text_run *run = &model->runs[i];
        if (run->id != position.node || run->owner != owner ||
            position.character_index > run->characters)
            continue;
        *offset = run->offset;
        for (size_t c = 0; c < position.character_index; c++)
            *offset += run->lengths[c];
        return true;
    }
    return false;
}

struct build_grapheme_ctx {
    struct text_model *model;
    const struct text_model *previous;
    const wui_tk_accessibility_tree *snapshot;
    uint64_t node_id;
    const char *value;
    size_t length;
    struct text_run *run;
    size_t ordinal;
    bool ok;
};

static bool build_grapheme_cb(size_t start, size_t end, void *userdata)
{
    struct build_grapheme_ctx *ctx = userdata;
    size_t off = start;
    while (ctx->ok && off < end) {
        size_t bytes = end - off;
        /* AccessKit stores one character's byte count in a uint8_t. */
        if (bytes > UINT8_MAX) {
            uint32_t cp;
            int dec = wui_tk_utf8_decode_one(
                wui_tk_str_from(ctx->value + off, ctx->length - off), &cp);
            bytes = dec > 0 ? (size_t)dec : 1u;
        }
        if (ctx->run->characters == RUN_CHARACTERS ||
            (ctx->run->length &&
             ctx->value[ctx->run->offset + ctx->run->length - 1] == '\n'))
            ctx->run = new_run(ctx->model, ctx->previous, ctx->snapshot,
                               ctx->node_id, ctx->ordinal++, off);
        if (!ctx->run) {
            ctx->ok = false;
            return false;
        }
        ctx->run->lengths[ctx->run->characters++] = (uint8_t)bytes;
        ctx->run->length += bytes;
        off += bytes;
    }
    return ctx->ok;
}

struct build_word_ctx {
    struct text_model *model;
    uint64_t node_id;
    /* The index of the run of the word found last. */
    int run;
};

/* Returns the run of `owner` that holds `offset`, and moves `hint` forward to
 * it. The words of a node come in increasing offset order, and the runs of a
 * node hold increasing offsets, so the scan starts at the run it found last.
 * This keeps the text build linear in the number of runs. */
static const struct text_run *run_from(const struct text_model *model,
                                       uint64_t owner, size_t offset, int *hint)
{
    const struct text_run *last = NULL;
    for (int i = *hint; i < model->count; i++) {
        const struct text_run *run = &model->runs[i];
        if (run->owner != owner)
            continue;
        last = run;
        if (offset < run->offset + run->length) {
            *hint = i;
            return run;
        }
    }
    return last;
}

static bool build_word_cb(size_t start, size_t end, bool is_word, void *userdata)
{
    (void)end;
    if (!is_word)
        return true;
    struct build_word_ctx *ctx = userdata;
    struct text_run *run = (struct text_run *)run_from(
        ctx->model, ctx->node_id, start, &ctx->run);
    if (!run)
        return true;
    size_t index = 0, byte = run->offset;
    while (index < run->characters && byte + run->lengths[index] <= start)
        byte += run->lengths[index++];
    if (index < RUN_CHARACTERS && run->word_count < RUN_CHARACTERS)
        run->words[run->word_count++] = (uint8_t)index;
    return true;
}

/* Reads the text range of `node` and makes it valid UTF-8. A provider node
 * reads only its range, so a large document costs one viewport. */
static char *read_node_text(const wui_tk_accessibility_node *node,
                            size_t *out_length)
{
    size_t length = wui_tk_accessibility_node_text_length(node);
    if (length > INT_MAX)
        return NULL;
    char *raw = malloc(length + 1);
    if (!raw)
        return NULL;
    size_t read = wui_tk_accessibility_node_text_read(node, 0, raw, length);
    if (read > length)
        read = length;
    raw[read] = '\0';
    char *text = wui_tk_utf8_sanitize_dup(wui_tk_cstr(raw));
    free(raw);
    if (!text)
        return NULL;
    *out_length = strlen(text);
    return text;
}

static bool build_text(struct text_model *model,
                         const struct text_model *previous,
                         const wui_tk_accessibility_tree *snapshot,
                         const wui_tk_accessibility_node *node)
{
    size_t length = 0;
    char *value = read_node_text(node, &length);
    if (!value)
        return false;
    if (length > INT_MAX) {
        free(value);
        return false;
    }
    int first_run = model->count;
    struct text_run *run = new_run(model, previous, snapshot, node->id, 0, 0);
    if (!run) {
        free(value);
        return false;
    }
    struct build_grapheme_ctx gctx = {
        .model = model,
        .previous = previous,
        .snapshot = snapshot,
        .node_id = node->id,
        .value = value,
        .length = length,
        .run = run,
        .ordinal = 1,
        .ok = true,
    };
    wui_tk_str value_s = wui_tk_str_from(value, length);
    wui_tk_utf8_each_grapheme(value_s, build_grapheme_cb, &gctx);
    if (!gctx.ok) {
        free(value);
        return false;
    }
    if (length && value[length - 1] == '\n' &&
        !new_run(model, previous, snapshot, node->id, gctx.ordinal, length)) {
        free(value);
        return false;
    }

    struct build_word_ctx wctx = {
        .model = model,
        .node_id = node->id,
        .run = first_run,
    };
    wui_tk_utf8_each_word(value_s, build_word_cb, &wctx);
    free(value);
    return true;
}

static accesskit_text_direction text_direction_for_node(
    const wui_tk_accessibility_node *node)
{
    switch (node->text_direction) {
    case WUI_TK_ACCESSIBILITY_TEXT_DIRECTION_LEFT_TO_RIGHT:
        return ACCESSKIT_TEXT_DIRECTION_LEFT_TO_RIGHT;
    case WUI_TK_ACCESSIBILITY_TEXT_DIRECTION_RIGHT_TO_LEFT:
        return ACCESSKIT_TEXT_DIRECTION_RIGHT_TO_LEFT;
    case WUI_TK_ACCESSIBILITY_TEXT_DIRECTION_TOP_TO_BOTTOM:
        return ACCESSKIT_TEXT_DIRECTION_TOP_TO_BOTTOM;
    case WUI_TK_ACCESSIBILITY_TEXT_DIRECTION_BOTTOM_TO_TOP:
        return ACCESSKIT_TEXT_DIRECTION_BOTTOM_TO_TOP;
    default:
        return ACCESSKIT_TEXT_DIRECTION_LEFT_TO_RIGHT;
    }
}

static accesskit_rect node_bounds(const wui_tk_accessibility_node *node)
{
    return (accesskit_rect){ .x0 = node->bounds.x, .y0 = node->bounds.y,
        .x1 = (double)node->bounds.x + node->bounds.width,
        .y1 = (double)node->bounds.y + node->bounds.height };
}

static accesskit_node *build_node(const struct provider_window *window,
                                  const wui_tk_accessibility_node *source,
                                  const struct text_model *text)
{
    accesskit_node *node = accesskit_node_new(role_for_node(source));
    accesskit_node_set_bounds(node, node_bounds(source));
    if (source->name)
        accesskit_node_set_label(node, source->name);
    if (source->description)
        accesskit_node_set_description(node, source->description);
    if (source->value)
        accesskit_node_set_value(node, source->value);
    if (source->states & WUI_TK_ACCESSIBILITY_STATE_HIDDEN)
        accesskit_node_set_hidden(node);
    if (source->states & WUI_TK_ACCESSIBILITY_STATE_DISABLED)
        accesskit_node_set_disabled(node);
    if (!window->action_sink || (source->states & WUI_TK_ACCESSIBILITY_STATE_READ_ONLY))
        accesskit_node_set_read_only(node);
    if (source->states & WUI_TK_ACCESSIBILITY_STATE_REQUIRED)
        accesskit_node_set_required(node);
    if (source->states & WUI_TK_ACCESSIBILITY_STATE_BUSY)
        accesskit_node_set_busy(node);
    if (source->states & WUI_TK_ACCESSIBILITY_STATE_INVALID)
        accesskit_node_set_invalid(node, ACCESSKIT_INVALID_TRUE);
    if (source->role == WUI_TK_ACCESSIBILITY_ROLE_CHECKBOX ||
        source->role == WUI_TK_ACCESSIBILITY_ROLE_RADIO_BUTTON ||
        source->role == WUI_TK_ACCESSIBILITY_ROLE_TOGGLE_BUTTON)
        accesskit_node_set_toggled(node, source->states & WUI_TK_ACCESSIBILITY_STATE_CHECKED
            ? ACCESSKIT_TOGGLED_TRUE : ACCESSKIT_TOGGLED_FALSE);
    if ((source->states & WUI_TK_ACCESSIBILITY_STATE_SELECTED) ||
        source->role == WUI_TK_ACCESSIBILITY_ROLE_TAB ||
        source->role == WUI_TK_ACCESSIBILITY_ROLE_MENU_ITEM ||
        source->role == WUI_TK_ACCESSIBILITY_ROLE_LIST_ITEM)
        accesskit_node_set_selected(node, (source->states & WUI_TK_ACCESSIBILITY_STATE_SELECTED) != 0);
    if (source->role == WUI_TK_ACCESSIBILITY_ROLE_COMBO_BOX ||
        (source->states & WUI_TK_ACCESSIBILITY_STATE_EXPANDED))
        accesskit_node_set_expanded(node, (source->states & WUI_TK_ACCESSIBILITY_STATE_EXPANDED) != 0);

    if (window->action_sink) {
        static const struct { uint32_t ui; accesskit_action native; } actions[] = {
            { WUI_TK_ACCESSIBILITY_ACTION_INVOKE, ACCESSKIT_ACTION_CLICK },
            { WUI_TK_ACCESSIBILITY_ACTION_FOCUS, ACCESSKIT_ACTION_FOCUS },
            { WUI_TK_ACCESSIBILITY_ACTION_SET_VALUE, ACCESSKIT_ACTION_SET_VALUE },
            { WUI_TK_ACCESSIBILITY_ACTION_SET_SELECTION, ACCESSKIT_ACTION_SET_TEXT_SELECTION },
            { WUI_TK_ACCESSIBILITY_ACTION_INCREMENT, ACCESSKIT_ACTION_INCREMENT },
            { WUI_TK_ACCESSIBILITY_ACTION_DECREMENT, ACCESSKIT_ACTION_DECREMENT },
        };
        for (size_t i = 0; i < sizeof(actions) / sizeof(actions[0]); i++)
            if (source->actions & actions[i].ui)
                accesskit_node_add_action(node, actions[i].native);
    }
    if (has_text(source)) {
        int first = find_owner_first_run(text, source->id);
        for (int i = first; i < text->count && text->runs[i].owner == source->id; i++)
            accesskit_node_push_child(node, text->runs[i].id);
        size_t start = source->selection_start, end = source->selection_end;
        if (start == end)
            start = end = source->caret_offset;
        else if (source->caret_offset == start) {
            size_t swap = start;
            start = end;
            end = swap;
        }
        size_t length = wui_tk_accessibility_node_text_length(source);
        accesskit_node_set_text_selection(node, (accesskit_text_selection){
            .anchor = text_position(text, source->id, start < length ? start : length),
            .focus = text_position(text, source->id, end < length ? end : length),
        });
    }
    return node;
}

struct child_ref {
    uint64_t parent, id;
    uint32_t order;
};

static int compare_children(const void *a, const void *b)
{
    const struct child_ref *left = a, *right = b;
    if (left->parent != right->parent)
        return left->parent < right->parent ? -1 : 1;
    if (left->order != right->order)
        return left->order < right->order ? -1 : 1;
    return left->id < right->id ? -1 : left->id > right->id;
}

static accesskit_tree_update *build_update(
    const struct provider_window *window,
    const wui_tk_accessibility_tree *snapshot,
    const struct text_model *text,
    const wui_tk_accessibility_publish_set *published)
{
    if (!snapshot->count)
        return NULL;
    struct child_ref *children = calloc(snapshot->count, sizeof(*children));
    if (!children)
        return NULL;
    uint64_t root = snapshot->nodes[0].id, focus = root;
    for (size_t i = 0; i < snapshot->count; i++) {
        const wui_tk_accessibility_node *node = &snapshot->nodes[i];
        children[i] = (struct child_ref){ .parent = node->parent_id,
                                         .id = node->id, .order = node->order };
        if (node->states & WUI_TK_ACCESSIBILITY_STATE_FOCUSED)
            focus = node->id;
    }
    qsort(children, snapshot->count, sizeof(*children), compare_children);
    bool full = !published;
    /* Every update names the focused node, and AccessKit aborts when that node
     * is not in the tree. A partial update can name a node that an earlier
     * update published. */
    accesskit_tree_update *update = accesskit_tree_update_with_capacity_and_focus(
        (full ? snapshot->count : published->count) + (size_t)text->count, focus);
    accesskit_tree_info *info = accesskit_tree_info_new(root);
    accesskit_tree_info_set_toolkit_name(info, "wui_tk");
    accesskit_tree_update_set_tree_info(update, info);
    for (size_t i = 0; i < snapshot->count; i++) {
        const wui_tk_accessibility_node *source = &snapshot->nodes[i];
        if (!full && !wui_tk_accessibility_publish_set_has(published, source->id))
            continue;
        accesskit_node *node = build_node(window, source, text);
        size_t low = 0, high = snapshot->count;
        while (low < high) {
            size_t mid = low + (high - low) / 2;
            if (children[mid].parent < source->id)
                low = mid + 1;
            else
                high = mid;
        }
        while (low < snapshot->count && children[low].parent == source->id)
            accesskit_node_push_child(node, children[low++].id);
        accesskit_tree_update_push_node(update, source->id, node);
    }
    uint64_t cached_owner = 0;
    char *cached_text = NULL;
    size_t cached_len = 0;
    for (int i = 0; i < text->count; i++) {
        const struct text_run *run = &text->runs[i];
        if (!full && !wui_tk_accessibility_publish_set_has(published, run->owner))
            continue;
        const wui_tk_accessibility_node *source = wui_tk_accessibility_tree_find(snapshot, run->owner);
        if (!source)
            continue;
        if (!cached_text || cached_owner != run->owner) {
            free(cached_text);
            cached_text = read_node_text(source, &cached_len);
            cached_owner = run->owner;
            if (!cached_text) {
                free(children);
                accesskit_tree_update_free(update);
                return NULL;
            }
        }
        accesskit_node *node = accesskit_node_new(ACCESSKIT_ROLE_TEXT_RUN);
        size_t start = run->offset <= cached_len ? run->offset : cached_len;
        size_t avail = cached_len - start;
        size_t length = run->length <= avail ? run->length : avail;
        accesskit_node_set_value_with_length(node, cached_text + start, length);
        accesskit_node_set_character_lengths(node, run->characters, run->lengths);
        accesskit_node_set_word_starts(node, run->word_count, run->words);
        accesskit_node_set_bounds(node, node_bounds(source));
        accesskit_node_set_text_direction(
            node, text_direction_for_node(source));
        accesskit_tree_update_push_node(update, run->id, node);
    }
    free(cached_text);
    free(children);
    return update;
}

static accesskit_tree_update *activate(void *userdata)
{
    pthread_mutex_lock(&providers_mutex);
    struct provider_window *window = provider_for_token(userdata);
    if (window) {
        window->active = true;
        window->activation_generation++;
        if (window->action_sink)
            window->action_sink(window->action_userdata,
                                 &(wui_tk_accessibility_action_request){0});
    }
    pthread_mutex_unlock(&providers_mutex);
    return NULL;
}

#ifndef __APPLE__
static void deactivate(void *userdata)
{
    pthread_mutex_lock(&providers_mutex);
    struct provider_window *window = provider_for_token(userdata);
    if (window)
        window->active = false;
    pthread_mutex_unlock(&providers_mutex);
}
#endif

static void perform_action(accesskit_action_request *native, void *userdata)
{
    pthread_mutex_lock(&providers_mutex);
    struct provider_window *window = provider_for_token(userdata);
    if (!window || !window->action_sink)
        goto done;
    const wui_tk_accessibility_node *node =
        wui_tk_accessibility_tree_find(&window->snapshot, native->target_node);
    if (!node || (node->states & (WUI_TK_ACCESSIBILITY_STATE_DISABLED | WUI_TK_ACCESSIBILITY_STATE_HIDDEN)))
        goto done;
    wui_tk_accessibility_action_request request = { .node_id = node->id };
    switch (native->action) {
    case ACCESSKIT_ACTION_CLICK: request.action = WUI_TK_ACCESSIBILITY_ACTION_INVOKE; break;
    case ACCESSKIT_ACTION_FOCUS: request.action = WUI_TK_ACCESSIBILITY_ACTION_FOCUS; break;
    case ACCESSKIT_ACTION_INCREMENT: request.action = WUI_TK_ACCESSIBILITY_ACTION_INCREMENT; break;
    case ACCESSKIT_ACTION_DECREMENT: request.action = WUI_TK_ACCESSIBILITY_ACTION_DECREMENT; break;
    case ACCESSKIT_ACTION_SET_VALUE:
        if (!native->data.has_value || native->data.value.tag != ACCESSKIT_ACTION_DATA_VALUE)
            goto done;
        request.action = WUI_TK_ACCESSIBILITY_ACTION_SET_VALUE;
        request.value = native->data.value.value;
        request.caret_offset = SIZE_MAX;
        break;
    case ACCESSKIT_ACTION_SET_TEXT_SELECTION: {
        if (!native->data.has_value || native->data.value.tag != ACCESSKIT_ACTION_DATA_SET_TEXT_SELECTION)
            goto done;
        accesskit_text_selection selection = native->data.value.set_text_selection;
        size_t anchor, focus;
        if (!text_offset(&window->text, node->id, selection.anchor, &anchor) ||
            !text_offset(&window->text, node->id, selection.focus, &focus))
            goto done;
        request.action = WUI_TK_ACCESSIBILITY_ACTION_SET_SELECTION;
        request.selection_start = anchor < focus ? anchor : focus;
        request.selection_end = anchor < focus ? focus : anchor;
        request.caret_offset = focus;
        break;
    }
    default: goto done;
    }
    if (node->actions & request.action)
        window->action_sink(window->action_userdata, &request);
done:
    pthread_mutex_unlock(&providers_mutex);
    accesskit_action_request_free(native);
}

static void update_focus(struct provider_window *window);

#if defined(__linux__)
enum {
    DBUS_MAX_MSG_SIZE = 256u * 1024u,
    DBUS_MAX_RX_BUF = 512u * 1024u,
    DBUS_MAX_TX_BUF = 64u * 1024u,
    DBUS_MAX_SASL_LINE = 1024u,
    DBUS_MAX_DEPTH = 32,
    DBUS_MSG_METHOD_CALL = 1,
    DBUS_MSG_METHOD_RETURN = 2,
    DBUS_MSG_ERROR = 3,
    DBUS_MSG_SIGNAL = 4,
    DBUS_FLAG_NO_AUTO_START = 0x02,
    DBUS_HDR_PATH = 1,
    DBUS_HDR_INTERFACE = 2,
    DBUS_HDR_MEMBER = 3,
    DBUS_HDR_REPLY_SERIAL = 5,
    DBUS_HDR_DESTINATION = 6,
    DBUS_HDR_SIGNATURE = 8,
};

enum monitor_state {
    MONITOR_STATE_SASL = 0,
    MONITOR_STATE_ACTIVE = 1,
};

struct a11y_dbus_monitor {
    struct yasl_loop *loop;
    int fd;
    int fd_id;
    short fd_events;
    enum monitor_state state;
    uint8_t *tx_buf;
    size_t tx_len, tx_off, tx_cap;
    uint8_t *rx_buf;
    size_t rx_len, rx_cap;
    uint32_t next_serial;
    uint32_t hello_serial;
    uint32_t is_enabled_serial;
    uint32_t screen_reader_serial;
    bool started;
    bool connecting;
    bool is_enabled;
    bool screen_reader_enabled;
    bool enabled;
};

static struct a11y_dbus_monitor a11y_monitor = { .fd = -1 };

static void monitor_stop(void);

static void activate_live_providers(void)
{
    pthread_mutex_lock(&providers_mutex);
    size_t count = 0;
    for (struct provider_window *w = providers; w; w = w->next)
        if (!w->disabled)
            count++;
    uintptr_t *tokens = count ? calloc(count, sizeof(*tokens)) : NULL;
    if (tokens) {
        size_t i = 0;
        for (struct provider_window *w = providers; w; w = w->next)
            if (!w->disabled)
                tokens[i++] = w->token;
    }
    pthread_mutex_unlock(&providers_mutex);
    if (!tokens)
        return;

    if (!accesskit_ensure_loaded()) {
        free(tokens);
        return;
    }

    for (size_t i = 0; i < count; i++) {
        void *token = (void *)tokens[i];
        pthread_mutex_lock(&providers_mutex);
        struct provider_window *w = provider_for_token(token);
        bool needs_adapter = w && !w->adapter;
        pthread_mutex_unlock(&providers_mutex);
        if (!w)
            continue;

        if (needs_adapter) {
            accesskit_unix_adapter *adapter = accesskit_unix_adapter_new(
                activate, token, perform_action, token, deactivate, token);
            if (!adapter)
                continue;
            pthread_mutex_lock(&providers_mutex);
            w = provider_for_token(token);
            if (w && !w->adapter) {
                w->adapter = adapter;
                adapter = NULL;
            }
            pthread_mutex_unlock(&providers_mutex);
            if (adapter) {
                accesskit_unix_adapter_free(adapter);
                continue;
            }
        }

        pthread_mutex_lock(&providers_mutex);
        w = provider_for_token(token);
        wui_tk_accessibility_action_sink_fn sink = NULL;
        void *userdata = NULL;
        bool ready = w && w->adapter;
        if (ready) {
            w->active = true;
            w->activation_generation++;
            sink = w->action_sink;
            userdata = w->action_userdata;
        }
        pthread_mutex_unlock(&providers_mutex);
        if (!ready)
            continue;

        update_focus(w);
        if (sink)
            sink(userdata, &(wui_tk_accessibility_action_request){0});
    }
    free(tokens);
}

static void deactivate_live_providers(void)
{
    pthread_mutex_lock(&providers_mutex);
    for (struct provider_window *w = providers; w; w = w->next) {
        if (!w->eager)
            w->active = false;
    }
    pthread_mutex_unlock(&providers_mutex);
}

static void monitor_set_enabled(struct a11y_dbus_monitor *m, bool enabled)
{
    bool was_enabled = m->enabled;
    m->enabled = enabled;
    if (enabled && !was_enabled)
        activate_live_providers();
    else if (!enabled && was_enabled)
        deactivate_live_providers();
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F')
        return 10 + (c - 'A');
    return -1;
}

static bool unescape_dbus_addr_value(const char *src, size_t src_len,
                                     char *dst, size_t dst_cap,
                                     bool allow_nul, size_t *out_len)
{
    size_t out = 0;
    for (size_t i = 0; i < src_len; i++) {
        unsigned char b;
        if (src[i] == '%') {
            if (i + 2 >= src_len)
                return false;
            int hi = hex_nibble(src[i + 1]);
            int lo = hex_nibble(src[i + 2]);
            if (hi < 0 || lo < 0)
                return false;
            b = (unsigned char)((hi << 4) | lo);
            i += 2;
        } else {
            b = (unsigned char)src[i];
        }
        if (!allow_nul && b == 0)
            return false;
        if (out >= dst_cap)
            return false;
        dst[out++] = (char)b;
    }
    *out_len = out;
    return out > 0;
}

static int try_connect_unix(const char *val, size_t val_len,
                            bool abstract, bool *out_connecting)
{
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    socklen_t addrlen;
    if (abstract) {
        if (val_len == 0 || val_len + 1 > sizeof(sa.sun_path))
            return -1;
        sa.sun_path[0] = '\0';
        memcpy(sa.sun_path + 1, val, val_len);
        addrlen = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + val_len);
    } else {
        if (val_len == 0 || val_len >= sizeof(sa.sun_path))
            return -1;
        memcpy(sa.sun_path, val, val_len);
        sa.sun_path[val_len] = '\0';
        addrlen = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + val_len + 1);
    }

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0)
        return -1;
    int rc;
    do {
        rc = connect(fd, (const struct sockaddr *)&sa, addrlen);
    } while (rc < 0 && errno == EINTR);
    if (rc == 0) {
        *out_connecting = false;
        return fd;
    }
    if (errno == EINPROGRESS) {
        *out_connecting = true;
        return fd;
    }
    close(fd);
    return -1;
}

static int dbus_connect_session(bool *out_connecting)
{
    const char *env = getenv("DBUS_SESSION_BUS_ADDRESS");
    if (env && env[0]) {
        const char *p = env;
        while (*p) {
            const char *semi = strchr(p, ';');
            const char *entry_end = semi ? semi : p + strlen(p);
            size_t entry_len = (size_t)(entry_end - p);
            if (entry_len > 5 && memcmp(p, "unix:", 5) == 0) {
                const char *kv = p + 5;
                while (kv < entry_end) {
                    const char *comma = memchr(kv, ',', (size_t)(entry_end - kv));
                    const char *kv_end = comma ? comma : entry_end;
                    const char *eq = memchr(kv, '=', (size_t)(kv_end - kv));
                    if (eq) {
                        size_t klen = (size_t)(eq - kv);
                        bool is_path = (klen == 4 && memcmp(kv, "path", 4) == 0);
                        bool is_abstract = (klen == 8 && memcmp(kv, "abstract", 8) == 0);
                        if (is_path || is_abstract) {
                            char addr[sizeof(((struct sockaddr_un *)0)->sun_path)];
                            size_t alen = 0;
                            if (unescape_dbus_addr_value(
                                    eq + 1, (size_t)(kv_end - (eq + 1)),
                                    addr, sizeof(addr), is_abstract, &alen)) {
                                int fd = try_connect_unix(addr, alen, is_abstract,
                                                          out_connecting);
                                if (fd >= 0)
                                    return fd;
                            }
                            break;
                        }
                    }
                    kv = comma ? comma + 1 : entry_end;
                }
            }
            p = semi ? semi + 1 : entry_end;
        }
        return -1;
    }

    const char *runtime = getenv("XDG_RUNTIME_DIR");
    if (!runtime || runtime[0] != '/')
        return -1;
    char path[sizeof(((struct sockaddr_un *)0)->sun_path)];
    int n = snprintf(path, sizeof(path), "%s/bus", runtime);
    if (n <= 0 || (size_t)n >= sizeof(path))
        return -1;
    return try_connect_unix(path, (size_t)n, false, out_connecting);
}

static bool monitor_tx_append(struct a11y_dbus_monitor *m,
                              const void *data, size_t len)
{
    if (len == 0)
        return true;
    size_t pending = m->tx_len - m->tx_off;
    if (len > DBUS_MAX_TX_BUF || pending > DBUS_MAX_TX_BUF - len)
        return false;
    if (m->tx_off > 0) {
        if (pending > 0)
            memmove(m->tx_buf, m->tx_buf + m->tx_off, pending);
        m->tx_len = pending;
        m->tx_off = 0;
    }
    if (m->tx_len + len > m->tx_cap) {
        size_t next_cap = m->tx_cap ? m->tx_cap : 512u;
        while (next_cap < m->tx_len + len) {
            if (next_cap >= DBUS_MAX_TX_BUF) {
                next_cap = DBUS_MAX_TX_BUF;
                break;
            }
            next_cap *= 2u;
        }
        if (next_cap < m->tx_len + len)
            next_cap = m->tx_len + len;
        uint8_t *grown = realloc(m->tx_buf, next_cap);
        if (!grown)
            return false;
        m->tx_buf = grown;
        m->tx_cap = next_cap;
    }
    memcpy(m->tx_buf + m->tx_len, data, len);
    m->tx_len += len;
    return true;
}

static bool monitor_rx_append(struct a11y_dbus_monitor *m,
                              const void *data, size_t len)
{
    if (len == 0)
        return true;
    if (len > DBUS_MAX_RX_BUF || m->rx_len > DBUS_MAX_RX_BUF - len)
        return false;
    if (m->rx_len + len > m->rx_cap) {
        size_t next_cap = m->rx_cap ? m->rx_cap : 4096u;
        while (next_cap < m->rx_len + len) {
            if (next_cap >= DBUS_MAX_RX_BUF) {
                next_cap = DBUS_MAX_RX_BUF;
                break;
            }
            next_cap *= 2u;
        }
        if (next_cap < m->rx_len + len)
            next_cap = m->rx_len + len;
        uint8_t *grown = realloc(m->rx_buf, next_cap);
        if (!grown)
            return false;
        m->rx_buf = grown;
        m->rx_cap = next_cap;
    }
    memcpy(m->rx_buf + m->rx_len, data, len);
    m->rx_len += len;
    return true;
}

static void write_u32_le_at(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static uint32_t read_u32_raw(const uint8_t *p, bool big_endian)
{
    if (big_endian)
        return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
               ((uint32_t)p[2] << 8) | (uint32_t)p[3];
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

struct dbus_writer {
    uint8_t *data;
    size_t len, cap;
    bool oom;
};

static bool dbus_w_reserve(struct dbus_writer *w, size_t extra)
{
    if (w->oom)
        return false;
    if (extra > SIZE_MAX - w->len) {
        w->oom = true;
        return false;
    }
    size_t need = w->len + extra;
    if (need <= w->cap)
        return true;
    size_t next_cap = w->cap ? w->cap : 256u;
    while (next_cap < need) {
        if (next_cap > SIZE_MAX / 2u) {
            next_cap = need;
            break;
        }
        next_cap *= 2u;
    }
    uint8_t *grown = realloc(w->data, next_cap);
    if (!grown) {
        w->oom = true;
        return false;
    }
    w->data = grown;
    w->cap = next_cap;
    return true;
}

static void dbus_w_bytes(struct dbus_writer *w, const void *src, size_t len)
{
    if (!len || !dbus_w_reserve(w, len))
        return;
    memcpy(w->data + w->len, src, len);
    w->len += len;
}

static void dbus_w_align(struct dbus_writer *w, size_t align)
{
    size_t rem = w->len & (align - 1u);
    if (!rem)
        return;
    static const uint8_t zeros[8] = {0};
    dbus_w_bytes(w, zeros, align - rem);
}

static void dbus_w_u32_le(struct dbus_writer *w, uint32_t v)
{
    dbus_w_align(w, 4u);
    uint8_t b[4];
    write_u32_le_at(b, v);
    dbus_w_bytes(w, b, 4u);
}

static void dbus_w_string(struct dbus_writer *w, const char *s)
{
    size_t len = strlen(s);
    if (len > UINT32_MAX) {
        w->oom = true;
        return;
    }
    dbus_w_u32_le(w, (uint32_t)len);
    dbus_w_bytes(w, s, len + 1u);
}

static void dbus_w_hdr_str(struct dbus_writer *w, uint8_t code,
                           char sig_char, const char *val)
{
    dbus_w_align(w, 8u);
    uint8_t hdr[4] = { code, 1u, (uint8_t)sig_char, 0u };
    dbus_w_bytes(w, hdr, sizeof(hdr));
    dbus_w_string(w, val);
}

static void dbus_w_hdr_sig(struct dbus_writer *w, const char *sig)
{
    size_t len = strlen(sig);
    if (len > 255u) {
        w->oom = true;
        return;
    }
    dbus_w_align(w, 8u);
    uint8_t hdr[5] = { DBUS_HDR_SIGNATURE, 1u, (uint8_t)'g', 0u, (uint8_t)len };
    dbus_w_bytes(w, hdr, sizeof(hdr));
    dbus_w_bytes(w, sig, len + 1u);
}

static bool dbus_queue_method_call(struct a11y_dbus_monitor *m,
                                   uint32_t serial, uint8_t flags,
                                   const char *dest, const char *path,
                                   const char *iface, const char *member,
                                   const char *sig, const char *arg0,
                                   const char *arg1)
{
    struct dbus_writer w = {0};
    uint8_t fixed[16] = {
        (uint8_t)'l', DBUS_MSG_METHOD_CALL, flags, 1u,
        0, 0, 0, 0,
        0, 0, 0, 0,
        0, 0, 0, 0,
    };
    write_u32_le_at(fixed + 8, serial);
    dbus_w_bytes(&w, fixed, sizeof(fixed));

    dbus_w_hdr_str(&w, DBUS_HDR_PATH, 'o', path);
    if (iface)
        dbus_w_hdr_str(&w, DBUS_HDR_INTERFACE, 's', iface);
    dbus_w_hdr_str(&w, DBUS_HDR_MEMBER, 's', member);
    if (dest)
        dbus_w_hdr_str(&w, DBUS_HDR_DESTINATION, 's', dest);
    if (sig && sig[0])
        dbus_w_hdr_sig(&w, sig);

    if (!w.oom) {
        uint32_t fields_len = (uint32_t)(w.len - 16u);
        write_u32_le_at(w.data + 12, fields_len);
    }
    dbus_w_align(&w, 8u);
    size_t body_start = w.len;

    if (arg0)
        dbus_w_string(&w, arg0);
    if (arg1)
        dbus_w_string(&w, arg1);

    bool ok = false;
    if (!w.oom) {
        uint32_t body_len = (uint32_t)(w.len - body_start);
        write_u32_le_at(w.data + 4, body_len);
        ok = monitor_tx_append(m, w.data, w.len);
    }
    free(w.data);
    return ok;
}

static bool monitor_queue_sasl_auth(struct a11y_dbus_monitor *m)
{
    static const char hex[] = "0123456789abcdef";
    char uid_dec[32];
    int uid_len = snprintf(uid_dec, sizeof(uid_dec), "%lu",
                           (unsigned long)geteuid());
    if (uid_len <= 0 || (size_t)uid_len >= sizeof(uid_dec))
        return false;
    uint8_t msg[1 + 14 + 64 + 2];
    size_t n = 0;
    msg[n++] = '\0';
    memcpy(msg + n, "AUTH EXTERNAL ", 14);
    n += 14;
    for (int i = 0; i < uid_len; i++) {
        unsigned char c = (unsigned char)uid_dec[i];
        msg[n++] = (uint8_t)hex[c >> 4];
        msg[n++] = (uint8_t)hex[c & 0x0f];
    }
    msg[n++] = '\r';
    msg[n++] = '\n';
    return monitor_tx_append(m, msg, n);
}

static bool monitor_queue_get_prop(struct a11y_dbus_monitor *m,
                                   const char *prop, uint32_t *serial_out)
{
    uint32_t serial = m->next_serial++;
    if (serial == 0)
        serial = m->next_serial++;
    *serial_out = serial;
    /* Do not auto-launch at-spi-bus-launcher when idle. */
    return dbus_queue_method_call(
        m, serial, DBUS_FLAG_NO_AUTO_START,
        "org.a11y.Bus", "/org/a11y/bus",
        "org.freedesktop.DBus.Properties", "Get",
        "ss", "org.a11y.Status", prop);
}

static bool monitor_queue_initial_calls(struct a11y_dbus_monitor *m)
{
    if (!monitor_tx_append(m, "BEGIN\r\n", 7u))
        return false;
    m->hello_serial = m->next_serial++;
    if (!dbus_queue_method_call(
            m, m->hello_serial, 0u,
            "org.freedesktop.DBus", "/org/freedesktop/DBus",
            "org.freedesktop.DBus", "Hello",
            NULL, NULL, NULL))
        return false;
    uint32_t match_serial = m->next_serial++;
    if (!dbus_queue_method_call(
            m, match_serial, 0u,
            "org.freedesktop.DBus", "/org/freedesktop/DBus",
            "org.freedesktop.DBus", "AddMatch",
            "s",
            "type='signal',interface='org.freedesktop.DBus.Properties',"
            "member='PropertiesChanged',path='/org/a11y/bus',arg0='org.a11y.Status'",
            NULL))
        return false;
    if (!monitor_queue_get_prop(m, "IsEnabled", &m->is_enabled_serial))
        return false;
    if (!monitor_queue_get_prop(m, "ScreenReaderEnabled", &m->screen_reader_serial))
        return false;
    uint32_t owner_match_serial = m->next_serial++;
    if (!dbus_queue_method_call(
            m, owner_match_serial, 0u,
            "org.freedesktop.DBus", "/org/freedesktop/DBus",
            "org.freedesktop.DBus", "AddMatch",
            "s",
            "type='signal',sender='org.freedesktop.DBus',"
            "interface='org.freedesktop.DBus',member='NameOwnerChanged',"
            "path='/org/freedesktop/DBus',arg0='org.a11y.Bus'",
            NULL))
        return false;
    return true;
}

struct dbus_reader {
    const uint8_t *buf;
    size_t pos, end;
    bool big_endian;
};

static bool dbus_r_align(struct dbus_reader *r, size_t align)
{
    size_t rem = r->pos & (align - 1u);
    if (!rem)
        return true;
    size_t pad = align - rem;
    if (pad > r->end - r->pos)
        return false;
    r->pos += pad;
    return true;
}

static bool dbus_r_u8(struct dbus_reader *r, uint8_t *out)
{
    if (r->pos >= r->end)
        return false;
    *out = r->buf[r->pos++];
    return true;
}

static bool dbus_r_u32(struct dbus_reader *r, uint32_t *out)
{
    if (!dbus_r_align(r, 4u) || r->end - r->pos < 4u)
        return false;
    *out = read_u32_raw(r->buf + r->pos, r->big_endian);
    r->pos += 4u;
    return true;
}

static bool dbus_r_bool(struct dbus_reader *r, bool *out)
{
    uint32_t v = 0;
    if (!dbus_r_u32(r, &v))
        return false;
    *out = v != 0u;
    return true;
}

static bool dbus_r_string(struct dbus_reader *r,
                          const char **out_ptr, size_t *out_len)
{
    uint32_t len = 0;
    if (!dbus_r_u32(r, &len))
        return false;
    if (r->pos >= r->end || len >= r->end - r->pos)
        return false;
    if (r->buf[r->pos + len] != '\0')
        return false;
    *out_ptr = (const char *)(r->buf + r->pos);
    *out_len = len;
    r->pos += (size_t)len + 1u;
    return true;
}

static bool dbus_r_signature(struct dbus_reader *r,
                             const char **out_ptr, size_t *out_len)
{
    uint8_t len = 0;
    if (!dbus_r_u8(r, &len))
        return false;
    if (r->pos >= r->end || len >= r->end - r->pos)
        return false;
    if (r->buf[r->pos + len] != '\0')
        return false;
    *out_ptr = (const char *)(r->buf + r->pos);
    *out_len = len;
    r->pos += (size_t)len + 1u;
    return true;
}

static bool dbus_is_basic_type(char c)
{
    switch (c) {
    case 'y': case 'b': case 'n': case 'q':
    case 'i': case 'u': case 'x': case 't':
    case 'd': case 'h': case 's': case 'o':
    case 'g':
        return true;
    default:
        return false;
    }
}

static size_t dbus_type_align(char c)
{
    switch (c) {
    case 'y': case 'g': case 'v':
        return 1u;
    case 'n': case 'q':
        return 2u;
    case 'b': case 'i': case 'u': case 'h':
    case 's': case 'o': case 'a':
        return 4u;
    case 'x': case 't': case 'd': case '(': case '{':
        return 8u;
    default:
        return 0u;
    }
}

static const char *dbus_sig_next_complete(const char *p, const char *end,
                                          int depth)
{
    if (depth > DBUS_MAX_DEPTH || p >= end)
        return NULL;
    char c = *p;
    if (dbus_is_basic_type(c) || c == 'v')
        return p + 1;
    if (c == 'a')
        return dbus_sig_next_complete(p + 1, end, depth + 1);
    if (c == '(') {
        const char *q = p + 1;
        if (q >= end || *q == ')')
            return NULL;
        while (q < end && *q != ')') {
            q = dbus_sig_next_complete(q, end, depth + 1);
            if (!q)
                return NULL;
        }
        return (q < end && *q == ')') ? q + 1 : NULL;
    }
    if (c == '{') {
        const char *q = p + 1;
        if (q >= end || !dbus_is_basic_type(*q))
            return NULL;
        q = dbus_sig_next_complete(q + 1, end, depth + 1);
        return (q && q < end && *q == '}') ? q + 1 : NULL;
    }
    return NULL;
}

static bool dbus_r_skip_value(struct dbus_reader *r,
                              const char **sig, const char *sig_end,
                              int depth)
{
    if (depth > DBUS_MAX_DEPTH || *sig >= sig_end)
        return false;
    char c = **sig;
    switch (c) {
    case 'y':
        if (r->end - r->pos < 1u)
            return false;
        r->pos += 1u;
        *sig += 1;
        return true;
    case 'n':
    case 'q':
        if (!dbus_r_align(r, 2u) || r->end - r->pos < 2u)
            return false;
        r->pos += 2u;
        *sig += 1;
        return true;
    case 'b':
    case 'i':
    case 'u':
    case 'h':
        if (!dbus_r_align(r, 4u) || r->end - r->pos < 4u)
            return false;
        r->pos += 4u;
        *sig += 1;
        return true;
    case 'x':
    case 't':
    case 'd':
        if (!dbus_r_align(r, 8u) || r->end - r->pos < 8u)
            return false;
        r->pos += 8u;
        *sig += 1;
        return true;
    case 's':
    case 'o': {
        const char *s = NULL;
        size_t len = 0;
        if (!dbus_r_string(r, &s, &len))
            return false;
        *sig += 1;
        return true;
    }
    case 'g': {
        const char *g = NULL;
        size_t len = 0;
        if (!dbus_r_signature(r, &g, &len))
            return false;
        *sig += 1;
        return true;
    }
    case 'v': {
        const char *vsig = NULL;
        size_t vlen = 0;
        if (!dbus_r_signature(r, &vsig, &vlen) || vlen == 0)
            return false;
        const char *vp = vsig;
        const char *vend = vsig + vlen;
        if (dbus_sig_next_complete(vp, vend, depth + 1) != vend)
            return false;
        if (!dbus_r_skip_value(r, &vp, vend, depth + 1) || vp != vend)
            return false;
        *sig += 1;
        return true;
    }
    case 'a': {
        const char *elem = *sig + 1;
        if (elem >= sig_end)
            return false;
        const char *after = dbus_sig_next_complete(elem, sig_end, depth + 1);
        if (!after)
            return false;
        size_t elem_align = dbus_type_align(*elem);
        if (!elem_align)
            return false;
        uint32_t array_len = 0;
        if (!dbus_r_u32(r, &array_len))
            return false;
        /* D-Bus requires element alignment padding even for empty arrays. */
        if (!dbus_r_align(r, elem_align) || array_len > r->end - r->pos)
            return false;
        r->pos += array_len;
        *sig = after;
        return true;
    }
    case '(':
    case '{': {
        const char *after = dbus_sig_next_complete(*sig, sig_end, depth);
        if (!after)
            return false;
        if (!dbus_r_align(r, 8u))
            return false;
        const char *fp = *sig + 1;
        const char *fend = after - 1;
        while (fp < fend) {
            if (!dbus_r_skip_value(r, &fp, fend, depth + 1))
                return false;
        }
        *sig = after;
        return true;
    }
    default:
        return false;
    }
}

static bool dbus_r_skip_variant(struct dbus_reader *r,
                                const char *vsig, size_t vlen)
{
    if (vlen == 0)
        return false;
    const char *vp = vsig;
    const char *vend = vsig + vlen;
    if (dbus_sig_next_complete(vp, vend, 0) != vend)
        return false;
    return dbus_r_skip_value(r, &vp, vend, 0) && vp == vend;
}

static bool dbus_str_eq(const char *s, size_t len, const char *lit)
{
    size_t lit_len = strlen(lit);
    return s && len == lit_len && memcmp(s, lit, lit_len) == 0;
}

struct dbus_msg_effect {
    int is_enabled;    /* -1 unchanged, 0 false, 1 true */
    int screen_reader; /* -1 unchanged, 0 false, 1 true */
    bool requery_is_enabled;
    bool requery_screen_reader;
    bool fatal;
};

static void monitor_parse_message(const struct a11y_dbus_monitor *m,
                                  const uint8_t *msg, size_t total,
                                  size_t fields_len, size_t body_off,
                                  bool big_endian,
                                  struct dbus_msg_effect *effect)
{
    *effect = (struct dbus_msg_effect){
        .is_enabled = -1,
        .screen_reader = -1,
    };
    uint8_t msg_type = msg[1];

    struct dbus_reader hr = {
        .buf = msg,
        .pos = 16u,
        .end = 16u + fields_len,
        .big_endian = big_endian,
    };
    const char *path = NULL;
    size_t path_len = 0;
    const char *iface = NULL;
    size_t iface_len = 0;
    const char *member = NULL;
    size_t member_len = 0;
    uint32_t reply_serial = 0;
    bool has_reply_serial = false;

    while (hr.pos < hr.end) {
        uint8_t code = 0;
        const char *vsig = NULL;
        size_t vlen = 0;
        if (!dbus_r_align(&hr, 8u) || !dbus_r_u8(&hr, &code) ||
            !dbus_r_signature(&hr, &vsig, &vlen))
            return;
        if (code == DBUS_HDR_PATH && vlen == 1 && vsig[0] == 'o') {
            if (!dbus_r_string(&hr, &path, &path_len))
                return;
        } else if (code == DBUS_HDR_INTERFACE && vlen == 1 && vsig[0] == 's') {
            if (!dbus_r_string(&hr, &iface, &iface_len))
                return;
        } else if (code == DBUS_HDR_MEMBER && vlen == 1 && vsig[0] == 's') {
            if (!dbus_r_string(&hr, &member, &member_len))
                return;
        } else if (code == DBUS_HDR_REPLY_SERIAL && vlen == 1 && vsig[0] == 'u') {
            if (!dbus_r_u32(&hr, &reply_serial))
                return;
            has_reply_serial = true;
        } else if (code == DBUS_HDR_SIGNATURE && vlen == 1 && vsig[0] == 'g') {
            const char *sig = NULL;
            size_t sig_len = 0;
            if (!dbus_r_signature(&hr, &sig, &sig_len))
                return;
        } else {
            if (!dbus_r_skip_variant(&hr, vsig, vlen))
                return;
        }
    }

    struct dbus_reader br = {
        .buf = msg,
        .pos = body_off,
        .end = total,
        .big_endian = big_endian,
    };

    if (msg_type == DBUS_MSG_METHOD_RETURN && has_reply_serial) {
        if ((m->is_enabled_serial && reply_serial == m->is_enabled_serial) ||
            (m->screen_reader_serial && reply_serial == m->screen_reader_serial)) {
            const char *vsig = NULL;
            size_t vlen = 0;
            bool val = false;
            if (dbus_r_signature(&br, &vsig, &vlen) &&
                vlen == 1 && vsig[0] == 'b' && dbus_r_bool(&br, &val)) {
                if (reply_serial == m->is_enabled_serial)
                    effect->is_enabled = val ? 1 : 0;
                else
                    effect->screen_reader = val ? 1 : 0;
            }
        }
        return;
    }

    if (msg_type == DBUS_MSG_ERROR && has_reply_serial) {
        if (m->hello_serial && reply_serial == m->hello_serial)
            effect->fatal = true;
        else if (m->is_enabled_serial && reply_serial == m->is_enabled_serial)
            effect->is_enabled = 0;
        else if (m->screen_reader_serial && reply_serial == m->screen_reader_serial)
            effect->screen_reader = 0;
        return;
    }

    if (msg_type != DBUS_MSG_SIGNAL)
        return;

    if (dbus_str_eq(iface, iface_len, "org.freedesktop.DBus.Properties") &&
        dbus_str_eq(member, member_len, "PropertiesChanged") &&
        dbus_str_eq(path, path_len, "/org/a11y/bus")) {
        const char *prop_iface = NULL;
        size_t prop_iface_len = 0;
        if (!dbus_r_string(&br, &prop_iface, &prop_iface_len) ||
            !dbus_str_eq(prop_iface, prop_iface_len, "org.a11y.Status"))
            return;

        uint32_t dict_len = 0;
        if (!dbus_r_u32(&br, &dict_len) || !dbus_r_align(&br, 8u) ||
            dict_len > br.end - br.pos)
            return;
        struct dbus_reader dr = {
            .buf = br.buf,
            .pos = br.pos,
            .end = br.pos + dict_len,
            .big_endian = big_endian,
        };
        while (dr.pos < dr.end) {
            const char *key = NULL;
            size_t key_len = 0;
            const char *vsig = NULL;
            size_t vlen = 0;
            if (!dbus_r_align(&dr, 8u) ||
                !dbus_r_string(&dr, &key, &key_len) ||
                !dbus_r_signature(&dr, &vsig, &vlen))
                return;
            if (dbus_str_eq(key, key_len, "IsEnabled") &&
                vlen == 1 && vsig[0] == 'b') {
                bool val = false;
                if (!dbus_r_bool(&dr, &val))
                    return;
                effect->is_enabled = val ? 1 : 0;
            } else if (dbus_str_eq(key, key_len, "ScreenReaderEnabled") &&
                       vlen == 1 && vsig[0] == 'b') {
                bool val = false;
                if (!dbus_r_bool(&dr, &val))
                    return;
                effect->screen_reader = val ? 1 : 0;
            } else {
                if (!dbus_r_skip_variant(&dr, vsig, vlen))
                    return;
            }
        }
        br.pos += dict_len;

        if (br.pos < br.end) {
            uint32_t inv_len = 0;
            if (!dbus_r_u32(&br, &inv_len) || !dbus_r_align(&br, 4u) ||
                inv_len > br.end - br.pos)
                return;
            struct dbus_reader ir = {
                .buf = br.buf,
                .pos = br.pos,
                .end = br.pos + inv_len,
                .big_endian = big_endian,
            };
            while (ir.pos < ir.end) {
                const char *key = NULL;
                size_t key_len = 0;
                if (!dbus_r_string(&ir, &key, &key_len))
                    return;
                if (dbus_str_eq(key, key_len, "IsEnabled"))
                    effect->requery_is_enabled = true;
                else if (dbus_str_eq(key, key_len, "ScreenReaderEnabled"))
                    effect->requery_screen_reader = true;
            }
        }
        return;
    }

    if (dbus_str_eq(iface, iface_len, "org.freedesktop.DBus") &&
        dbus_str_eq(member, member_len, "NameOwnerChanged")) {
        const char *name = NULL, *old_owner = NULL, *new_owner = NULL;
        size_t name_len = 0, old_len = 0, new_len = 0;
        if (!dbus_r_string(&br, &name, &name_len) ||
            !dbus_r_string(&br, &old_owner, &old_len) ||
            !dbus_r_string(&br, &new_owner, &new_len))
            return;
        if (!dbus_str_eq(name, name_len, "org.a11y.Bus"))
            return;
        if (new_len > 0) {
            effect->requery_is_enabled = true;
            effect->requery_screen_reader = true;
        } else {
            effect->is_enabled = 0;
            effect->screen_reader = 0;
        }
    }
}

static bool monitor_flush_tx(struct a11y_dbus_monitor *m)
{
    while (m->tx_off < m->tx_len) {
        ssize_t sent = send(m->fd, m->tx_buf + m->tx_off,
                            m->tx_len - m->tx_off, MSG_NOSIGNAL);
        if (sent > 0) {
            m->tx_off += (size_t)sent;
            continue;
        }
        if (sent < 0 && errno == EINTR)
            continue;
        if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            return true;
        return false;
    }
    m->tx_off = 0;
    m->tx_len = 0;
    return true;
}

static void monitor_update_events(struct a11y_dbus_monitor *m)
{
    if (!m->loop || m->fd_id <= 0)
        return;
    short events = POLLIN;
    if (m->connecting || m->tx_off < m->tx_len)
        events |= POLLOUT;
    if (m->fd_events != events) {
        yasl_loop_set_fd_events(m->loop, m->fd_id, events);
        m->fd_events = events;
    }
}

static void monitor_consume_rx(struct a11y_dbus_monitor *m, size_t n)
{
    if (n >= m->rx_len) {
        m->rx_len = 0;
        return;
    }
    memmove(m->rx_buf, m->rx_buf + n, m->rx_len - n);
    m->rx_len -= n;
}

static bool monitor_process_rx(struct a11y_dbus_monitor *m)
{
    while (m->started && m->fd >= 0) {
        if (m->state == MONITOR_STATE_SASL) {
            size_t crlf = SIZE_MAX;
            for (size_t i = 0; i + 1 < m->rx_len; i++) {
                if (m->rx_buf[i] == '\r' && m->rx_buf[i + 1] == '\n') {
                    crlf = i;
                    break;
                }
            }
            if (crlf == SIZE_MAX)
                return m->rx_len <= DBUS_MAX_SASL_LINE;
            bool ok = (crlf >= 2u && memcmp(m->rx_buf, "OK", 2u) == 0 &&
                       (crlf == 2u || m->rx_buf[2] == ' '));
            monitor_consume_rx(m, crlf + 2u);
            if (!ok)
                return false;
            m->state = MONITOR_STATE_ACTIVE;
            if (!monitor_queue_initial_calls(m))
                return false;
            continue;
        }

        if (m->rx_len < 16u)
            break;
        uint8_t endian = m->rx_buf[0];
        if ((endian != (uint8_t)'l' && endian != (uint8_t)'B') ||
            m->rx_buf[3] != 1u)
            return false;
        bool big_endian = (endian == (uint8_t)'B');
        uint32_t body_len = read_u32_raw(m->rx_buf + 4, big_endian);
        uint32_t serial = read_u32_raw(m->rx_buf + 8, big_endian);
        uint32_t fields_len = read_u32_raw(m->rx_buf + 12, big_endian);
        if (serial == 0 || fields_len > DBUS_MAX_MSG_SIZE ||
            body_len > DBUS_MAX_MSG_SIZE)
            return false;
        size_t header_end = 16u + (size_t)fields_len;
        size_t body_off = (header_end + 7u) & ~(size_t)7u;
        size_t total = body_off + (size_t)body_len;
        if (total > DBUS_MAX_MSG_SIZE)
            return false;
        if (m->rx_len < total)
            break;

        struct dbus_msg_effect effect;
        monitor_parse_message(m, m->rx_buf, total, fields_len, body_off,
                              big_endian, &effect);
        monitor_consume_rx(m, total);

        if (effect.fatal)
            return false;
        if (effect.is_enabled >= 0)
            m->is_enabled = effect.is_enabled != 0;
        if (effect.screen_reader >= 0)
            m->screen_reader_enabled = effect.screen_reader != 0;
        if (effect.requery_is_enabled &&
            !monitor_queue_get_prop(m, "IsEnabled", &m->is_enabled_serial))
            return false;
        if (effect.requery_screen_reader &&
            !monitor_queue_get_prop(m, "ScreenReaderEnabled",
                                    &m->screen_reader_serial))
            return false;
        if (effect.is_enabled >= 0 || effect.screen_reader >= 0) {
            monitor_set_enabled(m, m->is_enabled || m->screen_reader_enabled);
            if (!m->started || m->fd < 0)
                return true;
        }
    }
    return true;
}

static void monitor_fd_ready(void *userdata, int fd, short revents)
{
    struct a11y_dbus_monitor *m = userdata;
    if (!m || !m->started || m->fd != fd)
        return;

    if (m->connecting && (revents & (POLLOUT | POLLERR | POLLHUP))) {
        int so_err = 0;
        socklen_t len = sizeof(so_err);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &len) < 0 ||
            so_err != 0) {
            monitor_stop();
            return;
        }
        m->connecting = false;
    }

    if (!m->connecting && (revents & POLLOUT) && m->tx_off < m->tx_len) {
        if (!monitor_flush_tx(m)) {
            monitor_stop();
            return;
        }
    }

    if (revents & (POLLIN | POLLHUP)) {
        for (;;) {
            uint8_t tmp[4096];
            ssize_t n = recv(fd, tmp, sizeof(tmp), 0);
            if (n > 0) {
                if (!monitor_rx_append(m, tmp, (size_t)n) ||
                    !monitor_process_rx(m)) {
                    monitor_stop();
                    return;
                }
                if (!m->started || m->fd < 0)
                    return;
                continue;
            }
            if (n == 0) {
                monitor_stop();
                return;
            }
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                break;
            monitor_stop();
            return;
        }
    }

    if (revents & POLLERR) {
        monitor_stop();
        return;
    }

    if (!m->connecting && m->tx_off < m->tx_len) {
        if (!monitor_flush_tx(m)) {
            monitor_stop();
            return;
        }
    }

    monitor_update_events(m);
}

static void monitor_stop(void)
{
    struct a11y_dbus_monitor *m = &a11y_monitor;
    struct yasl_loop *loop = m->loop;
    if (m->fd_id > 0 && loop) {
        yasl_loop_del_fd(loop, m->fd_id);
        m->fd_id = 0;
    }
    if (m->fd >= 0) {
        close(m->fd);
        m->fd = -1;
    }
    free(m->tx_buf);
    free(m->rx_buf);
    *m = (struct a11y_dbus_monitor){ .loop = loop, .fd = -1 };
}

static void monitor_start(void)
{
    struct a11y_dbus_monitor *m = &a11y_monitor;
    if (m->started || !m->loop)
        return;
    m->started = true;

    bool connecting = false;
    int fd = dbus_connect_session(&connecting);
    if (fd < 0)
        return;

    m->fd = fd;
    m->connecting = connecting;
    m->state = MONITOR_STATE_SASL;
    m->next_serial = 1u;

    if (!monitor_queue_sasl_auth(m)) {
        monitor_stop();
        return;
    }
    if (!m->connecting && !monitor_flush_tx(m)) {
        monitor_stop();
        return;
    }

    short events = POLLIN;
    if (m->connecting || m->tx_off < m->tx_len)
        events |= POLLOUT;
    int id = yasl_loop_add_fd(m->loop, m->fd, events, monitor_fd_ready, m);
    if (id <= 0) {
        monitor_stop();
        return;
    }
    m->fd_id = id;
    m->fd_events = events;
}
#endif

static void *provider_attach(void *native_handle,
                             wui_tk_accessibility_action_sink_fn sink, void *userdata)
{
    if (!native_handle)
        return NULL;
    struct provider_window *window = calloc(1, sizeof(*window));
    if (!window)
        return NULL;
    window->surface = native_handle;
    window->action_sink = sink;
    window->action_userdata = userdata;
    const char *env = getenv("WUI_TK_ACCESSIBILITY");
    window->disabled = env && strcmp(env, "0") == 0;
    window->eager = env && strcmp(env, "1") == 0;
    pthread_mutex_lock(&providers_mutex);
    do { window->token = ++next_token; } while (!window->token);
    window->next = providers;
    providers = window;
    pthread_mutex_unlock(&providers_mutex);
#ifdef __APPLE__
    struct yasl_native native = {0};
    if (yasl_surface_get_native(window->surface, &native) == 0 && native.ns_view)
        window->adapter = accesskit_macos_subclassing_adapter_new(
            native.ns_view, activate, (void *)window->token, perform_action,
            (void *)window->token);
    if (!window->adapter)
        goto fail;
#elif defined(__linux__)
    if (window->disabled)
        return window;
    if (!window->eager && !a11y_monitor.enabled) {
        monitor_start();
        return window;
    }
    if (!accesskit_ensure_loaded())
        goto fail;
    window->adapter = accesskit_unix_adapter_new(
        activate, (void *)window->token, perform_action, (void *)window->token,
        deactivate, (void *)window->token);
    if (!window->adapter)
        goto fail;
    if (a11y_monitor.enabled) {
        pthread_mutex_lock(&providers_mutex);
        window->active = true;
        window->activation_generation++;
        pthread_mutex_unlock(&providers_mutex);
        update_focus(window);
    }
#else
    window->adapter = accesskit_unix_adapter_new(
        activate, (void *)window->token, perform_action, (void *)window->token,
        deactivate, (void *)window->token);
    if (!window->adapter)
        goto fail;
#endif
    return window;

fail:
    pthread_mutex_lock(&providers_mutex);
    struct provider_window **link = &providers;
    while (*link != window)
        link = &(*link)->next;
    *link = window->next;
    pthread_mutex_unlock(&providers_mutex);
    free(window);
    return NULL;
}

static bool copy_snapshot(wui_tk_accessibility_tree *copy,
                           const wui_tk_accessibility_tree *snapshot)
{
    for (size_t i = 0; i < snapshot->count; i++) {
        const wui_tk_accessibility_node *node = &snapshot->nodes[i];
        if (!wui_tk_accessibility_tree_add(copy, &(wui_tk_accessibility_node_spec){
                .id = node->id, .parent_id = node->parent_id, .order = node->order,
                .role = node->role, .states = node->states, .actions = node->actions,
                .bounds = node->bounds, .name = node->name, .description = node->description,
                .value = node->value, .caret_offset = node->caret_offset,
                .selection_start = node->selection_start, .selection_end = node->selection_end,
                .text = node->text, .text_offset = node->text_offset,
                .text_length = node->text_length,
                .text_direction = node->text_direction,
                .text_version = node->text_version }))
            return false;
    }
    return true;
}

static accesskit_tree_update *take_update(void *userdata)
{
    accesskit_tree_update **update = userdata;
    accesskit_tree_update *result = *update;
    *update = NULL;
    return result;
}

static bool same_string(const char *a, const char *b)
{
    return a == b || (a && b && strcmp(a, b) == 0);
}

static bool same_snapshot(const wui_tk_accessibility_tree *a,
                           const wui_tk_accessibility_tree *b)
{
    if (a->count != b->count)
        return false;
    for (size_t i = 0; i < a->count; i++) {
        const wui_tk_accessibility_node *left = &a->nodes[i], *right = &b->nodes[i];
        if (left->id != right->id || left->parent_id != right->parent_id ||
            left->order != right->order || left->role != right->role ||
            left->states != right->states || left->actions != right->actions ||
            !wui_tk_rect2i_eq(left->bounds, right->bounds) ||
            left->caret_offset != right->caret_offset ||
            left->selection_start != right->selection_start ||
            left->selection_end != right->selection_end ||
            left->text != right->text ||
            left->text_offset != right->text_offset ||
            left->text_length != right->text_length ||
            left->text_direction != right->text_direction ||
            left->text_version != right->text_version ||
            !same_string(left->name, right->name) ||
            !same_string(left->description, right->description) ||
            !same_string(left->value, right->value))
            return false;
    }
    return true;
}

static void update_focus(struct provider_window *window)
{
    if (!window->adapter)
        return;
    struct yasl_surface_info info = yasl_surface_get_info(window->surface);
    bool focused = window->popup || (info.state & YASL_STATE_ACTIVATED);
    if (window->focus_known && window->window_focused == focused)
        return;
    window->focus_known = true;
    window->window_focused = focused;
#ifdef __APPLE__
    accesskit_macos_queued_events *events =
        accesskit_macos_subclassing_adapter_update_view_focus_state(window->adapter, focused);
    if (events)
        accesskit_macos_queued_events_raise(events);
#else
    accesskit_unix_adapter_update_window_focus_state(window->adapter, focused);
#endif
}

/* Copies the text runs of the live nodes that the publish set leaves out. The
 * host keeps those runs. A one-line change then costs one viewport. */
static bool keep_text_runs(const struct text_model *previous,
                           const wui_tk_accessibility_tree *snapshot,
                           const wui_tk_accessibility_publish_set *published,
                           struct text_model *text)
{
    for (int i = 0; i < previous->count; i++) {
        uint64_t owner = previous->runs[i].owner;
        if (wui_tk_accessibility_publish_set_has(published, owner))
            continue;
        const wui_tk_accessibility_node *node =
            wui_tk_accessibility_tree_find(snapshot, owner);
        if (!node || !has_text(node))
            continue;
        if (text->count == INT_MAX ||
            !WUI_TK_GROW_I32(text->runs, text->capacity, text->count + 1))
            return false;
        text->runs[text->count++] = previous->runs[i];
    }
    return true;
}

struct provider_lock_set {
    const wui_tk_accessibility_text_provider *inline_items[8];
    const wui_tk_accessibility_text_provider **items;
    size_t count;
    size_t cap;
};

static void unlock_providers(struct provider_lock_set *set)
{
    for (size_t i = 0; i < set->count; i++)
        if (set->items[i]->unlock)
            set->items[i]->unlock(set->items[i]->instance);
    if (set->items != set->inline_items)
        free(set->items);
    set->items = NULL;
    set->count = 0;
    set->cap = 0;
}

/* Takes the lock of each distinct provider that the publish reads. The
 * caller holds the locks until it built the text and the update, so the
 * length and the bytes of a publish come from one document. */
static bool lock_providers(const wui_tk_accessibility_tree *snapshot,
                           struct provider_lock_set *set)
{
    set->items = set->inline_items;
    set->count = 0;
    set->cap = sizeof(set->inline_items) / sizeof(set->inline_items[0]);
    for (size_t i = 0; i < snapshot->count; i++) {
        const wui_tk_accessibility_text_provider *provider =
            snapshot->nodes[i].text;
        if (!provider || !provider->lock)
            continue;
        bool seen = false;
        for (size_t k = 0; k < set->count; k++)
            if (set->items[k] == provider) {
                seen = true;
                break;
            }
        if (seen)
            continue;
        if (set->count == set->cap) {
            if (set->cap > SIZE_MAX / 2u || set->cap * 2u > SIZE_MAX / sizeof(*set->items)) {
                unlock_providers(set);
                return false;
            }
            size_t next_cap = set->cap * 2u;
            const wui_tk_accessibility_text_provider **grown = NULL;
            if (set->items == set->inline_items) {
                grown = malloc(next_cap * sizeof(*grown));
                if (grown)
                    memcpy(grown, set->inline_items, set->count * sizeof(*grown));
            } else {
                grown = realloc(set->items, next_cap * sizeof(*grown));
            }
            if (!grown) {
                unlock_providers(set);
                return false;
            }
            set->items = grown;
            set->cap = next_cap;
        }
        provider->lock(provider->instance);
        set->items[set->count++] = provider;
    }
    return true;
}

static bool provider_publish(void *instance,
                              const wui_tk_accessibility_tree *snapshot)
{
    struct provider_window *window = instance;
    if (!window || !window->adapter || !snapshot || !snapshot->count)
        return false;
    pthread_mutex_lock(&providers_mutex);
    uint64_t generation = window->activation_generation;
    bool unchanged = generation == window->published_generation &&
                     same_snapshot(&window->snapshot, snapshot);
    pthread_mutex_unlock(&providers_mutex);
    if (unchanged) {
        update_focus(window);
        return true;
    }
    wui_tk_accessibility_tree copy = {0};
    struct text_model text = {0};
    wui_tk_accessibility_publish_set published = {0};
    struct provider_lock_set held = {0};
    if (!copy_snapshot(&copy, snapshot))
        goto fail;
    /* A new activation sends the whole tree again. */
    const wui_tk_accessibility_tree *previous =
        generation == window->published_generation ? &window->snapshot : NULL;
    if (!wui_tk_accessibility_publish_set_build(previous, &copy, &published))
        goto fail;
    if (!lock_providers(&copy, &held))
        goto fail;
    for (size_t i = 0; i < copy.count; i++)
        if (has_text(&copy.nodes[i]) &&
            wui_tk_accessibility_publish_set_has(&published, copy.nodes[i].id) &&
            !build_text(&text, &window->text, &copy, &copy.nodes[i]))
            goto fail;
    if (!keep_text_runs(&window->text, &copy, &published, &text))
        goto fail;
    if (text.count > 1)
        qsort(text.runs, (size_t)text.count, sizeof(*text.runs), compare_text_runs);
    accesskit_tree_update *update = build_update(window, &copy, &text, &published);
    unlock_providers(&held);
    if (!update)
        goto fail;
    wui_tk_accessibility_publish_set_destroy(&published);
    pthread_mutex_lock(&providers_mutex);
    wui_tk_accessibility_tree old_snapshot = window->snapshot;
    struct text_model old_text = window->text;
    window->snapshot = copy;
    window->text = text;
    pthread_mutex_unlock(&providers_mutex);
    wui_tk_accessibility_tree_destroy(&old_snapshot);
    free(old_text.runs);
#ifdef __APPLE__
    accesskit_macos_queued_events *events =
        accesskit_macos_subclassing_adapter_update_if_active(window->adapter, take_update, &update);
    if (events)
        accesskit_macos_queued_events_raise(events);
#else
    accesskit_unix_adapter_update_if_active(window->adapter, take_update, &update);
#endif
    if (!update) {
        pthread_mutex_lock(&providers_mutex);
        window->published_generation = generation;
        pthread_mutex_unlock(&providers_mutex);
    }
    if (update)
        accesskit_tree_update_free(update);
    update_focus(window);
    return true;
fail:
    unlock_providers(&held);
    wui_tk_accessibility_publish_set_destroy(&published);
    wui_tk_accessibility_tree_destroy(&copy);
    free(text.runs);
    return false;
}

static void provider_detach(void *instance)
{
    struct provider_window *window = instance;
    if (!window)
        return;
    pthread_mutex_lock(&providers_mutex);
    struct provider_window **link = &providers;
    while (*link && *link != window)
        link = &(*link)->next;
    if (*link)
        *link = window->next;
    bool empty = providers == NULL;
    pthread_mutex_unlock(&providers_mutex);
    if (window->adapter) {
#ifdef __APPLE__
        accesskit_macos_subclassing_adapter_free(window->adapter);
#else
        accesskit_unix_adapter_free(window->adapter);
#endif
    }
#if defined(__linux__)
    if (empty) {
        monitor_stop();
        a11y_monitor.loop = NULL;
    }
#else
    (void)empty;
#endif
    wui_tk_accessibility_tree_destroy(&window->snapshot);
    free(window->text.runs);
    free(window);
}

static bool provider_is_active(void *instance)
{
    struct provider_window *window = instance;
    pthread_mutex_lock(&providers_mutex);
    bool active = window && window->adapter && (window->active || window->eager);
    pthread_mutex_unlock(&providers_mutex);
    return active;
}

static const wui_tk_accessibility_provider_ops provider_ops = {
    .attach = provider_attach,
    .publish_snapshot = provider_publish,
    .detach = provider_detach,
    .is_active = provider_is_active,
};

const wui_tk_accessibility_provider_ops *wui_tk_yasl_accessibility_provider_ops(void)
{
    return &provider_ops;
}

void wui_tk_yasl_accessibility_set_loop(struct yasl_loop *loop)
{
#if defined(__linux__)
    if (a11y_monitor.loop == loop)
        return;
    if (a11y_monitor.started)
        monitor_stop();
    a11y_monitor.loop = loop;
#else
    (void)loop;
#endif
}

void *wui_tk_yasl_accessibility_native_handle(struct yasl_surface *surface)
{
    return surface;
}

void wui_tk_yasl_accessibility_set_menu_popup_depth(
    const wui_tk_accessibility_provider *provider, int depth)
{
    if (provider && provider->ops == &provider_ops && provider->instance)
        ((struct provider_window *)provider->instance)->popup = depth >= 0;
}
