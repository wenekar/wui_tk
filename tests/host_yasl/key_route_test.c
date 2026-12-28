#define _GNU_SOURCE
#include "../../src/ui/widgets_internal.h"
#include "../common/temp_path.h"

#include <assert.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <yasl/yasl.h>
#include "wui_tk/host_yasl.h"
#include "wui_tk/host_yasl_testing.h"
#include "wui_tk/input.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

/*
 * The key route reads the command scope of the focus chain.
 * A binding in a widget scope wins over an app binding.
 * A widget with no scope keeps the app binding.
 */

/* The two scopes of the fixture. Each fixture takes them and releases them. */
static uint8_t SCOPE_A, SCOPE_B;

struct probe {
    wui_tk_widget widget;
    /* A probe with `take` false lets the shortcut bubble to its parent. */
    bool take;
    /* A probe with `take_keys` true handles each key and keeps its text. */
    bool take_keys;
    int shortcuts;
    int last_action;
    int texts;
};

static wui_tk_yasl_host host;

static bool probe_event(wui_tk_widget *widget, const wui_tk_ui_event *event);

static const wui_tk_widget_ops PROBE_OPS = {
    .name = "key-route-probe",
    .event_px = probe_event,
};

/* A probe keeps the shortcut that it takes, so a test sees which widget the
 * route reached. */
static bool probe_event(wui_tk_widget *widget, const wui_tk_ui_event *event)
{
    struct probe *p = widget->userdata;
    if (event->kind == WUI_TK_EVENT_TEXT) {
        p->texts++;
        return true;
    }
    if (event->kind == WUI_TK_EVENT_KEY && p->take_keys) {
        wui_tk_surface_keep_key_text(wui_tk_widget_surface(widget));
        return true;
    }
    if (event->kind != WUI_TK_EVENT_SHORTCUT || !p->take) {
        return false;
    }
    p->shortcuts++;
    p->last_action = event->data.shortcut.action;
    return true;
}

static void probe_init(struct probe *p, uint8_t scope, bool take)
{
    *p = (struct probe){ .take = take };
    wui_tk_widget_init(&p->widget, &PROBE_OPS, p);
    wui_tk_widget_set_focusable(&p->widget, true);
    p->widget.command_scope = scope;
}

struct fixture {
    wui_tk_widget root;
    /* Two widgets own one scope each, and each scope binds one chord. */
    struct probe a, b;
    /* The leaf has scope zero and sits in the scope of its parent. */
    struct probe leaf;
    /* The plain widget has scope zero and no scoped ancestor. */
    struct probe plain;
    wui_tk_command_registry reg_a, reg_b;
    wui_tk_command_id id_a, id_b;
    wui_tk_yasl_window *window;
};

static void show(struct fixture *f)
{
    *f = (struct fixture){0};
    SCOPE_A = wui_tk_command_scope_new();
    SCOPE_B = wui_tk_command_scope_new();
    assert(SCOPE_A && SCOPE_B);
    /* The host borrows the config, so it must outlive the host. */
    static const wui_tk_yasl_config config = { .size = { .x = 320, .y = 200 } };
    wui_tk_yasl_host_init(&host, NULL, &config, NULL);
    f->window = wui_tk_yasl_window_create(&host, &(wui_tk_yasl_open_spec){0});
    assert(f->window);
    wui_tk_widget_init(&f->root, NULL, NULL);
    probe_init(&f->a, SCOPE_A, true);
    probe_init(&f->b, SCOPE_B, true);
    probe_init(&f->leaf, WUI_TK_COMMAND_SCOPE_APP, false);
    probe_init(&f->plain, WUI_TK_COMMAND_SCOPE_APP, true);
    /* The top half holds scope A, and the bottom half holds scope B. */
    wui_tk_widget_set_fixed_size(&f->a.widget, (wui_tk_vec2i){ .x = 320, .y = 100 });
    wui_tk_widget_set_fixed_size(&f->b.widget, (wui_tk_vec2i){ .x = 320, .y = 100 });
    wui_tk_widget_set_placement(&f->a.widget, (wui_tk_placement){
        .kind = WUI_TK_PLACE_AT,
    });
    wui_tk_widget_set_placement(&f->b.widget, (wui_tk_placement){
        .kind = WUI_TK_PLACE_AT,
        .anchor = { .y = 100 },
    });
    wui_tk_widget_set_placement(&f->plain.widget, (wui_tk_placement){
        .kind = WUI_TK_PLACE_AT,
    });
    assert(wui_tk_widget_add_child(&f->root, &f->a.widget));
    assert(wui_tk_widget_add_child(&f->root, &f->b.widget));
    assert(wui_tk_widget_add_child(&f->root, &f->plain.widget));
    assert(wui_tk_widget_add_child(&f->a.widget, &f->leaf.widget));
    assert(wui_tk_yasl_ui_mount(
        f->window, &(wui_tk_yasl_ui_spec){ .root = &f->root }));
    /* A window with no native surface gets no relayout, so the test sizes the
     * screen itself. */
    wui_tk_surface_resize(
        wui_tk_yasl_ui_key_surface(f->window),
        (wui_tk_vec2i){ .x = 320, .y = 200 });

    wui_tk_command_registry_init(&f->reg_a);
    wui_tk_command_registry_init(&f->reg_b);
    f->id_a = wui_tk_command_add(&f->reg_a, SCOPE_A, "probe_a", "Probe A");
    f->id_b = wui_tk_command_add(&f->reg_b, SCOPE_B, "probe_b", "Probe B");
    assert(f->id_a != WUI_TK_COMMAND_NONE && f->id_b != WUI_TK_COMMAND_NONE);
    assert(wui_tk_keymap_apply_spec_registry(
        wui_tk_yasl_window_keymap_mut(f->window),
        &f->reg_a, SCOPE_A, "ctrl+j = probe_a"));
    assert(wui_tk_keymap_apply_spec_registry(
        wui_tk_yasl_window_keymap_mut(f->window),
        &f->reg_b, SCOPE_B, "ctrl+k = probe_b"));
    assert(wui_tk_keymap_apply_spec(
        wui_tk_yasl_window_keymap_mut(f->window),
        "ctrl+u = scroll_up"));
}

static void teardown(struct fixture *f)
{
    wui_tk_yasl_window_destroy(f->window);
    wui_tk_yasl_host_test_cleanup(&host);
    wui_tk_widget_destroy(&f->root);
    wui_tk_command_registry_free(&f->reg_a);
    wui_tk_command_registry_free(&f->reg_b);
    wui_tk_command_scope_release(SCOPE_A);
    wui_tk_command_scope_release(SCOPE_B);
}

static void focus(struct fixture *f, struct probe *p)
{
    wui_tk_surface_focus(wui_tk_yasl_ui_key_surface(f->window), &p->widget);
    assert(wui_tk_surface_focused(wui_tk_yasl_ui_key_surface(f->window)) == &p->widget);
}

/* Sends one Ctrl chord to the window, as the router receives it. */
static void press(struct fixture *f, uint32_t codepoint)
{
    wui_tk_input_event ev = {
        .kind = WUI_TK_INPUT_KIND_KEY,
        .key = {
            .key = WUI_TK_INPUT_KEY_NONE,
            .codepoint = codepoint,
            .base = codepoint,
            .mods = WUI_TK_INPUT_MOD_CTRL,
            .action = WUI_TK_INPUT_PRESS,
        },
    };
    wui_tk_yasl_ui_test_route(f->window, &ev);
}

/* Takes the shortcut event that the route queued. Returns false when it
 * queued none. */
static bool take_shortcut(struct fixture *f, int *action)
{
    wui_tk_input_event ev;
    if (!wui_tk_input_queue_take(wui_tk_yasl_window_input_queue(f->window), &ev)) {
        return false;
    }
    assert(ev.kind == WUI_TK_INPUT_KIND_SHORTCUT);
    *action = ev.shortcut.action;
    return true;
}

/* Sends the queued shortcut to the window, as the drain loop does. Returns
 * true when `p` took it. */
static bool deliver_shortcut(struct fixture *f, int action, struct probe *p)
{
    int before = p->shortcuts;
    wui_tk_input_event ev = {
        .kind = WUI_TK_INPUT_KIND_SHORTCUT,
        .shortcut = { .action = (wui_tk_command_id)action },
    };
    wui_tk_yasl_ui_test_route(f->window, &ev);
    return p->shortcuts == before + 1 && p->last_action == action;
}

/* Each scope binds its own chord. Each chord reaches the widget with that
 * scope, and no chord reaches the other widget. */
static void two_scopes_test(void)
{
    struct fixture f;
    show(&f);
    int action = 0;

    focus(&f, &f.a);
    press(&f, 'j');
    assert(take_shortcut(&f, &action) && action == f.id_a);
    assert(deliver_shortcut(&f, action, &f.a));
    assert(f.b.shortcuts == 0);

    press(&f, 'k');
    assert(!take_shortcut(&f, &action));

    focus(&f, &f.b);
    press(&f, 'k');
    assert(take_shortcut(&f, &action) && action == f.id_b);
    assert(deliver_shortcut(&f, action, &f.b));
    assert(f.a.shortcuts == 1);

    press(&f, 'j');
    assert(!take_shortcut(&f, &action));
    teardown(&f);
}

static void zero_scope_app_binding_test(void)
{
    struct fixture f;
    show(&f);
    int action = 0;
    focus(&f, &f.plain);
    press(&f, 'u');
    assert(take_shortcut(&f, &action) && action == WUI_TK_COMMAND_SCROLL_UP);
    assert(deliver_shortcut(&f, action, &f.plain));
    teardown(&f);
}

/* A widget with a scope out of range counts as a widget with no scope, so
 * the app chords still work in its subtree. */
static void bad_scope_keeps_app_bindings_test(void)
{
    struct fixture f;
    show(&f);
    int action = 0;
    f.plain.widget.command_scope = 200;
    focus(&f, &f.plain);
    press(&f, 'u');
    assert(take_shortcut(&f, &action) && action == WUI_TK_COMMAND_SCROLL_UP);
    teardown(&f);
}

static void focus_chain_scope_test(void)
{
    struct fixture f;
    show(&f);
    int action = 0;
    focus(&f, &f.leaf);
    press(&f, 'j');
    assert(take_shortcut(&f, &action) && action == f.id_a);
    assert(deliver_shortcut(&f, action, &f.a));
    assert(f.leaf.shortcuts == 0);
    teardown(&f);
}

/* Routes the queued events, as the drain loop does. */
static void drain(struct fixture *f)
{
    wui_tk_input_event ev;
    while (wui_tk_input_queue_take(wui_tk_yasl_window_input_queue(f->window), &ev)) {
        wui_tk_yasl_ui_test_route(f->window, &ev);
        wui_tk_input_event_release(&ev);
    }
}

/* Converts an Alt key that commits `text`, as a layout that types a symbol
 * with Alt does. The events stay in the queue. */
static void queue_alt_text_key(
    struct fixture *f,
    enum yasl_key code,
    uint32_t label,
    const char *text)
{
    static uint64_t text_id;
    struct yasl_event key = {
        .type = YASL_EVENT_KEY,
        .action = YASL_KEY_PRESS,
        .mods = YASL_MOD_ALT,
        .key = {
            .key = code,
            .codepoint = label,
            .text_input = YASL_KEY_TEXT_COMMIT,
            .text_id = ++text_id,
            .consumed_mods = YASL_MOD_ALT,
        },
    };
    wui_tk_yasl_window_native_input(f->window, &key);
    wui_tk_yasl_window_native_input(f->window, &(struct yasl_event){
        .type = YASL_EVENT_TEXT,
        .text = text,
        .length = strlen(text),
        .ime = { .key_id = key.key.text_id },
    });
    key.action = YASL_KEY_RELEASE;
    key.key.text_id = 0;
    wui_tk_yasl_window_native_input(f->window, &key);
}

/* Converts an Alt key that commits `text` and routes it. */
static void alt_text_key(
    struct fixture *f,
    enum yasl_key code,
    uint32_t label,
    const char *text)
{
    queue_alt_text_key(f, code, label, text);
    drain(f);
}

/* With no focused widget, the keys go to the default focus. The scope of
 * the default focus applies. */
static void default_focus_scope_test(void)
{
    struct fixture f;
    show(&f);
    int action = 0;
    wui_tk_surface *keys = wui_tk_yasl_ui_key_surface(f.window);
    wui_tk_surface_focus(keys, NULL);
    wui_tk_surface_set_default_focus(keys, &f.a.widget);
    press(&f, 'j');
    assert(take_shortcut(&f, &action) && action == f.id_a);
    assert(deliver_shortcut(&f, action, &f.a));
    wui_tk_surface_set_default_focus(keys, NULL);
    teardown(&f);
}

/* A modal with a scope and no focusable child gets the keys. Its scope
 * applies. */
static void modal_scope_test(void)
{
    struct fixture f;
    show(&f);
    int action = 0;
    struct probe modal;
    probe_init(&modal, SCOPE_B, true);
    wui_tk_widget_set_focusable(&modal.widget, false);
    focus(&f, &f.plain);
    assert(wui_tk_widget_add_child(&f.root, &modal.widget));
    wui_tk_widget_set_modal(&modal.widget, true);
    press(&f, 'k');
    assert(take_shortcut(&f, &action) && action == f.id_b);
    assert(deliver_shortcut(&f, action, &modal));
    wui_tk_widget_set_modal(&modal.widget, false);
    wui_tk_widget_destroy(&modal.widget);
    teardown(&f);
}

/* A scoped chord that types text runs its command. Its text does not also
 * reach the widget. */
static void scoped_text_chord_test(void)
{
    struct fixture f;
    show(&f);
    wui_tk_command_id id = wui_tk_command_add(&f.reg_a, SCOPE_A, "probe_a8", "A8");
    assert(wui_tk_keymap_apply_spec_registry(
        wui_tk_yasl_window_keymap_mut(f.window),
        &f.reg_a, SCOPE_A, "alt+8 = probe_a8"));
    focus(&f, &f.a);
    alt_text_key(&f, YASL_KEY_8, '8', "[");
    assert(f.a.shortcuts == 1 && f.a.last_action == (int)id);
    assert(f.a.texts == 0);
    teardown(&f);
}

/* A widget that takes a bound key gets the text of the key. The keymap
 * does not run the command. */
static void taken_bound_key_keeps_text_test(void)
{
    struct fixture f;
    show(&f);
    assert(wui_tk_keymap_apply_spec(
        wui_tk_yasl_window_keymap_mut(f.window),
        "alt+9 = scroll_down"));
    f.plain.take_keys = true;
    focus(&f, &f.plain);
    alt_text_key(&f, YASL_KEY_9, '9', "]");
    assert(f.plain.texts == 1);
    assert(f.plain.shortcuts == 0);

    /* A widget that does not take the key leaves it to the keymap. The
     * command runs, and the text is dropped. */
    f.plain.take_keys = false;
    alt_text_key(&f, YASL_KEY_9, '9', "]");
    assert(f.plain.texts == 1);
    assert(f.plain.shortcuts == 1 &&
           f.plain.last_action == WUI_TK_COMMAND_SCROLL_DOWN);
    teardown(&f);
}

/* A widget follows the scope workflow of command.h with the public calls
 * only. It takes a scope, adds a command, and binds a chord in the host.
 * The chord runs the command, also in a window that opens later and after
 * an input.conf reload. After a clear spec, the chord runs nothing. */
static void public_scope_workflow_test(void)
{
    struct fixture f;
    show(&f);
    int action = 0;
    uint8_t scope = wui_tk_command_scope_new();
    assert(scope != WUI_TK_COMMAND_SCOPE_APP);
    wui_tk_command_registry reg;
    wui_tk_command_registry_init(&reg);
    wui_tk_command_id id = wui_tk_command_add(&reg, scope, "probe_new", "New");
    assert(id != WUI_TK_COMMAND_NONE);
    f.plain.widget.command_scope = scope;

    assert(wui_tk_yasl_host_bind_scope(&host, &reg, scope, "ctrl+k = probe_new"));
    assert(!wui_tk_yasl_host_bind_scope(
        &host, &reg, WUI_TK_COMMAND_SCOPE_APP, "ctrl+k = probe_new"));
    assert(!wui_tk_yasl_host_bind_scope(
        &host, &reg, WUI_TK_COMMAND_SCOPE_COUNT, "ctrl+k = probe_new"));
    assert(!wui_tk_yasl_host_bind_scope(&host, &reg, scope, "ctrl+k = no_such"));
    assert(!wui_tk_yasl_host_bind_scope(&host, &reg, scope, "ctrl+"));

    focus(&f, &f.plain);
    press(&f, 'k');
    assert(take_shortcut(&f, &action) && action == id);
    assert(deliver_shortcut(&f, action, &f.plain));

    /* A window that opens later, such as a torn-off tab, has the chord. */
    wui_tk_input_key_event ctrl_k = { .codepoint = 'k', .mods = WUI_TK_INPUT_MOD_CTRL };
    wui_tk_yasl_window *two = wui_tk_yasl_window_create(&host, &(wui_tk_yasl_open_spec){0});
    assert(two);
    assert(wui_tk_keymap_lookup_scoped(wui_tk_yasl_window_keymap(two), &ctrl_k, scope) == id);

    /* A reload with a clear line replaces the app bindings only. */
    char path[PATH_MAX];
    int fd = wui_tk_test_temp_file(path, sizeof(path), "wui-tk-key-route-XXXXXX");
    assert(fd >= 0);
    FILE *file = fdopen(fd, "w");
    assert(file);
    fputs("clear\nctrl+y = scroll_down\n", file);
    assert(fclose(file) == 0);
    assert(setenv("WUI_TK_INPUT_CONFIG", path, 1) == 0);
    wui_tk_input_config_init(NULL);
    wui_tk_yasl_host_reload_input(&host);
    press(&f, 'y');
    assert(take_shortcut(&f, &action) && action == WUI_TK_COMMAND_SCROLL_DOWN);
    press(&f, 'k');
    assert(take_shortcut(&f, &action) && action == id);
    assert(deliver_shortcut(&f, action, &f.plain));
    assert(wui_tk_keymap_lookup_scoped(wui_tk_yasl_window_keymap(two), &ctrl_k, scope) == id);

    /* The owner clears its scope. The chord runs nothing in any window, and
     * the app binding stays. A new window does not get the chord. */
    assert(wui_tk_yasl_host_bind_scope(&host, &reg, scope, "clear"));
    press(&f, 'k');
    assert(!take_shortcut(&f, &action));
    press(&f, 'y');
    assert(take_shortcut(&f, &action) && action == WUI_TK_COMMAND_SCROLL_DOWN);
    assert(wui_tk_keymap_lookup_scoped(wui_tk_yasl_window_keymap(two), &ctrl_k, scope) ==
           WUI_TK_COMMAND_NONE);
    wui_tk_yasl_window *three = wui_tk_yasl_window_create(&host, &(wui_tk_yasl_open_spec){0});
    assert(three);
    assert(wui_tk_keymap_lookup_scoped(wui_tk_yasl_window_keymap(three), &ctrl_k, scope) ==
           WUI_TK_COMMAND_NONE);

    wui_tk_command_registry_free(&reg);
    wui_tk_yasl_host_release_scope(&host, scope);
    wui_tk_yasl_window_destroy(three);
    wui_tk_yasl_window_destroy(two);
    unlink(path);
    assert(setenv("WUI_TK_INPUT_CONFIG", "NONE", 1) == 0);
    wui_tk_input_config_init(NULL);
    teardown(&f);
}

/* The focus moves after a key is converted and before it is routed. The
 * scope at the route decides the command and the text. */
static void focus_moves_before_route_test(void)
{
    struct fixture f;
    show(&f);
    wui_tk_command_id id = wui_tk_command_add(&f.reg_a, SCOPE_A, "probe_a8", "A8");
    assert(wui_tk_keymap_apply_spec_registry(
        wui_tk_yasl_window_keymap_mut(f.window),
        &f.reg_a, SCOPE_A, "alt+8 = probe_a8"));
    /* The key is bound only in the new scope. The command runs, and the
     * text is dropped. */
    focus(&f, &f.plain);
    queue_alt_text_key(&f, YASL_KEY_8, '8', "[");
    focus(&f, &f.a);
    drain(&f);
    assert(f.a.shortcuts == 1 && f.a.last_action == (int)id);
    assert(f.a.texts == 0);

    /* The key is bound only in the old scope. No command runs, and the
     * text is typed once. */
    queue_alt_text_key(&f, YASL_KEY_8, '8', "[");
    focus(&f, &f.plain);
    drain(&f);
    assert(f.a.shortcuts == 1 && f.plain.shortcuts == 0);
    assert(f.plain.texts == 1);
    teardown(&f);
}

/* A Tab and a scoped chord arrive in one batch. The Tab moves the focus
 * into the scope, so the chord runs its command and types no text. */
static void tab_then_scoped_text_chord_test(void)
{
    struct fixture f;
    show(&f);
    wui_tk_command_id id = wui_tk_command_add(&f.reg_a, SCOPE_A, "probe_a8", "A8");
    assert(wui_tk_keymap_apply_spec_registry(
        wui_tk_yasl_window_keymap_mut(f.window),
        &f.reg_a, SCOPE_A, "alt+8 = probe_a8"));
    focus(&f, &f.plain);
    struct yasl_event tab = {
        .type = YASL_EVENT_KEY,
        .action = YASL_KEY_PRESS,
        .key = { .key = YASL_KEY_TAB, .text_input = YASL_KEY_TEXT_NONE },
    };
    wui_tk_yasl_window_native_input(f.window, &tab);
    tab.action = YASL_KEY_RELEASE;
    wui_tk_yasl_window_native_input(f.window, &tab);
    queue_alt_text_key(&f, YASL_KEY_8, '8', "[");
    drain(&f);
    assert(wui_tk_surface_focused(wui_tk_yasl_ui_key_surface(f.window)) == &f.a.widget);
    assert(f.a.shortcuts == 1 && f.a.last_action == (int)id);
    assert(f.a.texts == 0 && f.leaf.texts == 0 && f.plain.texts == 0);
    teardown(&f);
}

/* A key can send its text later, in a TEXT event with no key ID. A bound
 * key that runs its command types no text. */
static void deferred_text_bound_key_test(void)
{
    struct fixture f;
    show(&f);
    assert(wui_tk_keymap_apply_spec(
        wui_tk_yasl_window_keymap_mut(f.window),
        "alt+9 = scroll_down"));
    focus(&f, &f.plain);
    struct yasl_event key = {
        .type = YASL_EVENT_KEY,
        .action = YASL_KEY_PRESS,
        .mods = YASL_MOD_ALT,
        .key = { .key = YASL_KEY_9, .codepoint = '9', .shifted = ')' },
    };
    wui_tk_yasl_window_native_input(f.window, &key);
    wui_tk_yasl_window_native_input(f.window, &(struct yasl_event){
        .type = YASL_EVENT_TEXT,
        .text = "]",
        .length = 1,
    });
    key.action = YASL_KEY_RELEASE;
    wui_tk_yasl_window_native_input(f.window, &key);
    drain(&f);
    assert(f.plain.shortcuts == 1 &&
           f.plain.last_action == WUI_TK_COMMAND_SCROLL_DOWN);
    assert(f.plain.texts == 0);
    teardown(&f);
}

/* The shortcut queue is full, so the command of a bound key is lost. The
 * text of the key is typed, so the key does not lose both. */
static void full_queue_types_text_test(void)
{
    struct fixture f;
    show(&f);
    assert(wui_tk_keymap_apply_spec(
        wui_tk_yasl_window_keymap_mut(f.window),
        "alt+9 = scroll_down"));
    focus(&f, &f.plain);
    while (wui_tk_input_queue_add(
               wui_tk_yasl_window_input_queue(f.window),
               &(wui_tk_input_event){ .kind = WUI_TK_INPUT_KIND_SHORTCUT }) !=
           WUI_TK_INPUT_PUSH_DROPPED) {
    }
    wui_tk_input_event key = {
        .kind = WUI_TK_INPUT_KIND_KEY,
        .key = {
            .codepoint = '9',
            .base = '9',
            .mods = WUI_TK_INPUT_MOD_ALT,
            .action = WUI_TK_INPUT_PRESS,
        },
    };
    wui_tk_yasl_ui_test_route(f.window, &key);
    wui_tk_input_event text = {
        .kind = WUI_TK_INPUT_KIND_TEXT,
        .text = { .utf8 = "]", .len = 1, .source = WUI_TK_INPUT_TEXT_KEY },
    };
    wui_tk_yasl_ui_test_route(f.window, &text);
    assert(f.plain.texts == 1);
    assert(f.plain.shortcuts == 0);
    wui_tk_input_event ev;
    while (wui_tk_input_queue_take(wui_tk_yasl_window_input_queue(f.window), &ev)) {
        wui_tk_input_event_release(&ev);
    }
    teardown(&f);
}

/* The release path drops the chords of a scope in every window. A later
 * owner of the same scope gets none of the old chords. */
static void release_scope_test(void)
{
    struct fixture f;
    show(&f);
    int action = 0;
    wui_tk_yasl_window *two = wui_tk_yasl_window_create(&host, &(wui_tk_yasl_open_spec){0});
    assert(two);
    uint8_t scope = wui_tk_command_scope_new();
    assert(scope != WUI_TK_COMMAND_SCOPE_APP);
    wui_tk_command_registry reg;
    wui_tk_command_registry_init(&reg);
    wui_tk_command_id old = wui_tk_command_add(&reg, scope, "probe_old", "Old");
    assert(old != WUI_TK_COMMAND_NONE);
    assert(wui_tk_yasl_host_bind_scope(&host, &reg, scope, "ctrl+k = probe_old"));
    wui_tk_input_key_event ctrl_k = { .codepoint = 'k', .mods = WUI_TK_INPUT_MOD_CTRL };
    assert(wui_tk_keymap_lookup_scoped(wui_tk_yasl_window_keymap(two), &ctrl_k, scope) == old);
    f.plain.widget.command_scope = scope;
    focus(&f, &f.plain);
    press(&f, 'k');
    assert(take_shortcut(&f, &action) && action == old);

    wui_tk_command_registry_free(&reg);
    wui_tk_yasl_host_release_scope(&host, scope);
    assert(wui_tk_keymap_lookup_scoped(wui_tk_yasl_window_keymap(two), &ctrl_k, scope) ==
           WUI_TK_COMMAND_NONE);
    /* A window that opens after the release does not get the chord. */
    wui_tk_yasl_window *three = wui_tk_yasl_window_create(&host, &(wui_tk_yasl_open_spec){0});
    assert(three);
    assert(wui_tk_keymap_lookup_scoped(wui_tk_yasl_window_keymap(three), &ctrl_k, scope) ==
           WUI_TK_COMMAND_NONE);
    wui_tk_yasl_window_destroy(three);

    /* A new owner takes the scope and adds a command. The old chord does
     * not run it. */
    uint8_t again = wui_tk_command_scope_new();
    assert(again != WUI_TK_COMMAND_SCOPE_APP);
    wui_tk_command_registry next;
    wui_tk_command_registry_init(&next);
    assert(wui_tk_command_add(&next, again, "probe_next", "Next") !=
           WUI_TK_COMMAND_NONE);
    f.plain.widget.command_scope = again;
    press(&f, 'k');
    assert(!take_shortcut(&f, &action));

    wui_tk_command_registry_free(&next);
    wui_tk_yasl_host_release_scope(&host, again);
    wui_tk_yasl_window_destroy(two);
    teardown(&f);
}

static bool count_window_focus(wui_tk_widget *widget, const wui_tk_ui_event *event, void *userdata)
{
    (void)widget;
    if (event->kind == WUI_TK_EVENT_WINDOW_FOCUS) {
        (*(int *)userdata)++;
    }
    return false;
}

static void route_window_focus(wui_tk_yasl_window *window, bool focused)
{
    wui_tk_input_event ev = {
        .kind = WUI_TK_INPUT_KIND_FOCUS,
        .focus = { .focused = focused },
    };
    wui_tk_yasl_ui_test_route(window, &ev);
}

/* yasl reports a deactivation instead of releasing held keys. The route
 * sends the change to the focused control, so a held Space key does not
 * leave the button pressed, and the root still receives it once. */
static void window_focus_reaches_focused_control_test(void)
{
    static const wui_tk_yasl_config config = { .size = { .x = 320, .y = 200 } };
    wui_tk_yasl_host_init(&host, NULL, &config, NULL);
    wui_tk_yasl_window *window = wui_tk_yasl_window_create(&host, &(wui_tk_yasl_open_spec){0});
    assert(window);
    wui_tk_widget root;
    wui_tk_button button;
    int root_events = 0;
    wui_tk_widget_init(&root, NULL, NULL);
    wui_tk_widget_set_event_handler(&root, count_window_focus, &root_events);
    wui_tk_button_init(&button);
    wui_tk_button_set_text(&button, "OK");
    assert(wui_tk_widget_add_child(&root, &button.widget));
    assert(wui_tk_yasl_ui_mount(window, &(wui_tk_yasl_ui_spec){ .root = &root }));
    wui_tk_surface *surface = wui_tk_yasl_ui_key_surface(window);
    wui_tk_surface_resize(surface, (wui_tk_vec2i){ .x = 320, .y = 200 });
    wui_tk_surface_focus(surface, &button.widget);

    wui_tk_input_event space = {
        .kind = WUI_TK_INPUT_KIND_KEY,
        .key = { .codepoint = ' ', .base = ' ', .action = WUI_TK_INPUT_PRESS },
    };
    wui_tk_yasl_ui_test_route(window, &space);
    assert((wui_tk_widget_style_pseudo(&button.widget) & WUI_TK_CSS_PSEUDO_ACTIVE) != 0u);
    route_window_focus(window, false);
    assert((wui_tk_widget_style_pseudo(&button.widget) & WUI_TK_CSS_PSEUDO_ACTIVE) == 0u);
    assert(root_events == 1);

    wui_tk_widget_set_focusable(&root, true);
    wui_tk_surface_focus(surface, &root);
    route_window_focus(window, true);
    assert(root_events == 2);

    wui_tk_yasl_window_destroy(window);
    wui_tk_yasl_host_test_cleanup(&host);
    wui_tk_widget_destroy(&root);
}

int main(void)
{
    window_focus_reaches_focused_control_test();
    two_scopes_test();
    zero_scope_app_binding_test();
    focus_chain_scope_test();
    bad_scope_keeps_app_bindings_test();
    default_focus_scope_test();
    modal_scope_test();
    scoped_text_chord_test();
    taken_bound_key_keeps_text_test();
    public_scope_workflow_test();
    focus_moves_before_route_test();
    tab_then_scoped_text_chord_test();
    deferred_text_bound_key_test();
    full_queue_types_text_test();
    release_scope_test();
    return 0;
}
