/* Regression tests for Wayland keyboard, XKB modifier, and text-input-v3
 * defects exercised through the public YASL API and mock wire compositor. */
#define _GNU_SOURCE
#include "mock_compositor.h"
#include "yasl/yasl.h"

#include <linux/input-event-codes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define CHECK(cond)                                                               \
    do {                                                                          \
        if (!(cond)) {                                                            \
            fprintf(stderr, "  ASSERT FAILED at %s:%d: %s\n", __FILE__, __LINE__, \
                    #cond);                                                       \
            ok = false;                                                           \
            goto cleanup;                                                         \
        }                                                                         \
    } while (0)

struct test_ctx {
    struct mc *mc;
    yasl_surface *surf;
    uint32_t surf_id;
};

static bool ctx_setup(struct test_ctx *ctx, unsigned seat_mask)
{
    *ctx = (struct test_ctx){0};
    ctx->mc = mc_start(NULL);
    if (!ctx->mc)
        return false;
    if (mc_init_yasl(ctx->mc, NULL) != 0)
        return false;
    ctx->surf = yasl_surface_create(&(struct yasl_surface_options){
        .title = "repro-keyboard-ime",
        .width = 320,
        .height = 240,
        .type = YASL_SURFACE_CPU,
    });
    if (!ctx->surf)
        return false;
    if (!mc_wait_seat(ctx->mc, 0, seat_mask, MC_DEFAULT_TIMEOUT_MS, NULL))
        return false;
    ctx->surf_id = mc_surface_id(ctx->surf);
    if (!ctx->surf_id)
        return false;
    mc_drain_events(NULL, 0, 0);
    return true;
}

static void ctx_teardown(struct test_ctx *ctx)
{
    if (ctx->surf) {
        (void)yasl_surface_destroy(ctx->surf);
        ctx->surf = NULL;
    }
    (void)yasl_shutdown();
    if (ctx->mc) {
        mc_stop(ctx->mc);
        ctx->mc = NULL;
    }
}

struct commit_wait_target {
    uint32_t count;
};

static bool seat_ime_commits_reached(struct mc *mc, void *ud)
{
    const struct commit_wait_target *target = ud;
    struct mc_seat_info seat;
    return mc_get_seat(mc, 0, &seat) && seat.ime_commit_count >= target->count;
}

static bool wait_ime_commits(struct mc *mc, yasl_surface *surf, uint32_t count)
{
    if (mc_display_roundtrip(surf) != 0)
        return false;
    mc_display_flush(surf);
    struct commit_wait_target target = {.count = count};
    return mc_wait_until(mc, seat_ime_commits_reached, &target, MC_DEFAULT_TIMEOUT_MS);
}

static bool wait_non_refresh(yasl_event *out)
{
    uint64_t deadline = yasl_time_ns() + (uint64_t)MC_DEFAULT_TIMEOUT_MS * 1000000ull;
    for (;;) {
        uint64_t now = yasl_time_ns();
        int rem = now >= deadline ? 0 : (int)((deadline - now + 999999ull) / 1000000ull);
        int rc = yasl_wait_event(out, rem);
        if (rc <= 0)
            return false;
        if (out->type != YASL_EVENT_REFRESH)
            return true;
    }
}

/* Case 1: An older zwp_text_input_v3.done serial must not stall later commits. */
static bool test_ime_wait_matching_deadlock(void)
{
    bool ok = true;
    struct test_ctx ctx = {0};
    CHECK(ctx_setup(&ctx, MC_SEAT_HAS_KEYBOARD | MC_SEAT_HAS_TEXT_INPUT));

    struct yasl_text_input ti1 = {
        .purpose = YASL_TEXT_NORMAL,
        .text = "abc",
        .length = 3,
        .selection_begin = 3,
        .selection_end = 3,
        .revision = 1,
        .caret_x = 10.0,
        .caret_y = 20.0,
        .caret_width = 1.0,
        .caret_height = 16.0,
    };
    CHECK(yasl_surface_set_text_input(ctx.surf, &ti1) == 0);
    CHECK(mc_send_text_input_enter(ctx.mc, 0, ctx.surf_id));
    CHECK(wait_ime_commits(ctx.mc, ctx.surf, 1));

    struct yasl_text_input ti2 = ti1;
    ti2.caret_x = 20.0;
    CHECK(yasl_surface_set_text_input(ctx.surf, &ti2) == 0);
    mc_display_flush(ctx.surf);
    /* Updating both text input state and caret rectangle emits two commits,
     * advancing the client serial past 1 to 3. */
    CHECK(wait_ime_commits(ctx.mc, ctx.surf, 3));

    /* Compositor acknowledges only serial 1 and omits later serials. */
    CHECK(mc_send_text_input_done(ctx.mc, 0, 1));
    CHECK(mc_display_roundtrip(ctx.surf) == 0);

    uint64_t seq = mc_req_seq(ctx.mc);
    struct yasl_text_input ti3 = ti2;
    ti3.text = "abcd";
    ti3.length = 4;
    ti3.selection_begin = 4;
    ti3.selection_end = 4;
    ti3.revision = 2;
    CHECK(yasl_surface_set_text_input(ctx.surf, &ti3) == 0);
    mc_display_flush(ctx.surf);

    CHECK(mc_wait_request(ctx.mc, MC_OBJ_TEXT_INPUT, MC_OP_TEXT_INPUT_COMMIT,
                          seq, MC_DEFAULT_TIMEOUT_MS, NULL));
    CHECK(mc_count_kind_requests(ctx.mc, MC_OBJ_TEXT_INPUT, MC_OP_TEXT_INPUT_COMMIT, seq) == 1);

    struct mc_seat_info seat;
    CHECK(mc_get_seat(ctx.mc, 0, &seat));
    CHECK(strcmp(seat.ime_surrounding, "abcd") == 0);
    CHECK(seat.ime_cursor == 4 && seat.ime_anchor == 4);

cleanup:
    ctx_teardown(&ctx);
    return ok;
}

/* Case 2a: delete_surrounding_text + commit_string with a mismatched done serial
 * must still emit YASL_EVENT_TEXT_EDIT rather than plain YASL_EVENT_TEXT. */
static bool test_ime_delete_surrounding_dropped(void)
{
    bool ok = true;
    struct test_ctx ctx = {0};
    CHECK(ctx_setup(&ctx, MC_SEAT_HAS_TEXT_INPUT));

    struct yasl_text_input ti = {
        .purpose = YASL_TEXT_NORMAL,
        .text = "hello",
        .length = 5,
        .selection_begin = 5,
        .selection_end = 5,
        .revision = 1,
    };
    CHECK(yasl_surface_set_text_input(ctx.surf, &ti) == 0);
    CHECK(mc_send_text_input_enter(ctx.mc, 0, ctx.surf_id));
    CHECK(wait_ime_commits(ctx.mc, ctx.surf, 1));

    CHECK(mc_send_text_input_delete_surrounding(ctx.mc, 0, 2, 0));
    CHECK(mc_send_text_input_commit_string(ctx.mc, 0, "!"));
    CHECK(mc_send_text_input_done(ctx.mc, 0, 0));

    yasl_event ev;
    CHECK(wait_non_refresh(&ev));
    CHECK(ev.surface == ctx.surf);
    CHECK(ev.type == YASL_EVENT_TEXT_EDIT);
    CHECK(ev.ime.begin == 3 && ev.ime.end == 5);
    CHECK(ev.ime.revision == 1);
    CHECK(ev.length == 1 && strcmp(ev.text, "!") == 0);

cleanup:
    ctx_teardown(&ctx);
    return ok;
}

/* Case 2b: delete_surrounding_text + commit_string after passing text = NULL to
 * yasl_surface_set_text_input must emit YASL_EVENT_TEXT_EDIT cleanly. */
static bool test_ime_delete_surrounding_null_text(void)
{
    bool ok = true;
    struct test_ctx ctx = {0};
    CHECK(ctx_setup(&ctx, MC_SEAT_HAS_TEXT_INPUT));

    struct yasl_text_input ti = {
        .purpose = YASL_TEXT_NORMAL,
        .text = NULL,
        .length = 0,
        .selection_begin = 0,
        .selection_end = 0,
        .revision = 1,
    };
    CHECK(yasl_surface_set_text_input(ctx.surf, &ti) == 0);
    CHECK(mc_send_text_input_enter(ctx.mc, 0, ctx.surf_id));
    CHECK(wait_ime_commits(ctx.mc, ctx.surf, 1));

    CHECK(mc_send_text_input_delete_surrounding(ctx.mc, 0, 2, 0));
    CHECK(mc_send_text_input_commit_string(ctx.mc, 0, "!"));
    CHECK(mc_send_text_input_done(ctx.mc, 0, 1));

    yasl_event ev;
    CHECK(wait_non_refresh(&ev));
    CHECK(ev.surface == ctx.surf);
    CHECK(ev.type == YASL_EVENT_TEXT_EDIT);
    CHECK(ev.ime.begin == 0 && ev.ime.end == 0);
    CHECK(ev.ime.revision == 1);
    CHECK(ev.length == 1 && strcmp(ev.text, "!") == 0);

cleanup:
    ctx_teardown(&ctx);
    return ok;
}

/* Case 3: Destroying the IME-focused surface must send disable + commit on the wire. */
static bool test_seat_forget_surface_disables_ime(void)
{
    bool ok = true;
    struct test_ctx ctx = {0};
    CHECK(ctx_setup(&ctx, MC_SEAT_HAS_TEXT_INPUT));

    struct yasl_text_input ti = {
        .purpose = YASL_TEXT_NORMAL,
        .text = "hi",
        .length = 2,
        .selection_begin = 2,
        .selection_end = 2,
        .revision = 1,
    };
    CHECK(yasl_surface_set_text_input(ctx.surf, &ti) == 0);
    CHECK(mc_send_text_input_enter(ctx.mc, 0, ctx.surf_id));
    CHECK(wait_ime_commits(ctx.mc, ctx.surf, 1));

    struct mc_seat_info seat;
    CHECK(mc_get_seat(ctx.mc, 0, &seat));
    CHECK(seat.ime_enabled);
    CHECK(seat.ime_enable_count == 1);
    CHECK(seat.ime_disable_count == 0);
    CHECK(seat.ime_commit_count == 1);

    uint64_t seq = mc_req_seq(ctx.mc);
    CHECK(yasl_surface_destroy(ctx.surf) == 0);
    ctx.surf = NULL;

    /* Pump once with a zero timeout so libwayland flushes the queued disable and
     * commit requests after the destroyed surface handle is no longer valid. */
    yasl_event ev;
    (void)yasl_wait_event(&ev, 0);

    CHECK(mc_wait_request(ctx.mc, MC_OBJ_TEXT_INPUT, MC_OP_TEXT_INPUT_COMMIT,
                          seq, MC_DEFAULT_TIMEOUT_MS, NULL));
    CHECK(mc_count_kind_requests(ctx.mc, MC_OBJ_TEXT_INPUT, MC_OP_TEXT_INPUT_DISABLE, seq) == 1);
    CHECK(mc_count_kind_requests(ctx.mc, MC_OBJ_TEXT_INPUT, MC_OP_TEXT_INPUT_COMMIT, seq) == 1);

    CHECK(mc_get_seat(ctx.mc, 0, &seat));
    CHECK(!seat.ime_enabled);
    CHECK(seat.ime_disable_count == 1);
    CHECK(seat.ime_commit_count == 2);

cleanup:
    ctx_teardown(&ctx);
    return ok;
}

/* Case 4a: Hyper and ScrollLock at modifier indices >= 8 in the standard "us" keymap. */
static bool test_xkb_virtual_modifiers(void)
{
    bool ok = true;
    struct test_ctx ctx = {0};
    CHECK(ctx_setup(&ctx, MC_SEAT_HAS_KEYBOARD));

    CHECK(mc_send_keyboard_keymap_rmlvo(ctx.mc, 0, NULL, NULL, "us", NULL, NULL));
    CHECK(mc_send_keyboard_enter(ctx.mc, 0, mc_next_serial(ctx.mc), ctx.surf_id, NULL, 0));

    uint32_t hyper_mask = mc_seat_mod_mask(ctx.mc, 0, "Hyper");
    uint32_t scroll_mask = mc_seat_mod_mask(ctx.mc, 0, "ScrollLock");
    CHECK(hyper_mask != 0 && scroll_mask != 0);

    CHECK(mc_send_keyboard_modifiers(ctx.mc, 0, mc_next_serial(ctx.mc),
                                     hyper_mask, 0, scroll_mask, 0));
    CHECK(mc_send_keyboard_key(ctx.mc, 0, mc_next_serial(ctx.mc), 10,
                               KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED));

    yasl_event ev;
    CHECK(mc_wait_event(&ev, YASL_EVENT_KEY, MC_DEFAULT_TIMEOUT_MS));
    CHECK((ev.mods & YASL_MOD_HYPER) != 0);
    CHECK((ev.mods & YASL_MOD_SCROLL_LOCK) != 0);

    CHECK(mc_send_keyboard_key(ctx.mc, 0, mc_next_serial(ctx.mc), 20,
                               KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED));

cleanup:
    ctx_teardown(&ctx);
    return ok;
}

/* Case 4b: Custom XKB keymap with virtual_modifiers Meta=0x100, Hyper=0x200. */
static bool test_xkb_custom_vmod_keymap(void)
{
    static const char custom_keymap[] =
        "xkb_keymap {\n"
        "  xkb_keycodes \"test\" {\n"
        "    minimum = 8; maximum = 255;\n"
        "    <AD01> = 24;\n"
        "  };\n"
        "  xkb_types \"test\" {\n"
        "    virtual_modifiers Meta=0x100, Hyper=0x200;\n"
        "    type \"ONE_LEVEL\" {\n"
        "      modifiers = none;\n"
        "      level_name[Level1] = \"Any\";\n"
        "    };\n"
        "  };\n"
        "  xkb_compatibility \"test\" {\n"
        "    virtual_modifiers Meta=0x100, Hyper=0x200;\n"
        "    interpret Any+AnyOf(all) { action = SetMods(modifiers=modMapMods); };\n"
        "  };\n"
        "  xkb_symbols \"test\" {\n"
        "    name[Group1] = \"Test\";\n"
        "    key <AD01> { [ q, Q ] };\n"
        "  };\n"
        "};\n";

    bool ok = true;
    struct test_ctx ctx = {0};
    CHECK(ctx_setup(&ctx, MC_SEAT_HAS_KEYBOARD));

    CHECK(mc_send_keyboard_keymap_str(ctx.mc, 0, custom_keymap));
    CHECK(mc_send_keyboard_enter(ctx.mc, 0, mc_next_serial(ctx.mc), ctx.surf_id, NULL, 0));

    uint32_t meta_mask = mc_seat_mod_mask(ctx.mc, 0, "Meta");
    uint32_t hyper_mask = mc_seat_mod_mask(ctx.mc, 0, "Hyper");
    CHECK(meta_mask == 0x100u && hyper_mask == 0x200u);

    CHECK(mc_send_keyboard_modifiers(ctx.mc, 0, mc_next_serial(ctx.mc),
                                     meta_mask | hyper_mask, 0, 0, 0));
    CHECK(mc_send_keyboard_key(ctx.mc, 0, mc_next_serial(ctx.mc), 10,
                               KEY_Q, WL_KEYBOARD_KEY_STATE_PRESSED));

    yasl_event ev;
    CHECK(mc_wait_event(&ev, YASL_EVENT_KEY, MC_DEFAULT_TIMEOUT_MS));
    CHECK(ev.mods == (YASL_MOD_META | YASL_MOD_HYPER));

    CHECK(mc_send_keyboard_key(ctx.mc, 0, mc_next_serial(ctx.mc), 20,
                               KEY_Q, WL_KEYBOARD_KEY_STATE_RELEASED));

cleanup:
    ctx_teardown(&ctx);
    return ok;
}

/* Case 5: Key repeat on a held dead key must preserve the active compose sequence. */
static bool test_dead_key_repeat_compose(void)
{
    static const char compose_table[] = "<dead_acute> <e> : \"\xc3\xa9\" U00E9\n";
    bool ok = true;
    struct test_ctx ctx = {0};
    int compose_fd = -1;
    const char *orig_xc = getenv("XCOMPOSEFILE");
    const char *orig_lc = getenv("LC_ALL");
    char *saved_xc = orig_xc ? strdup(orig_xc) : NULL;
    char *saved_lc = orig_lc ? strdup(orig_lc) : NULL;

    compose_fd = memfd_create("yasl-repro-compose", MFD_CLOEXEC);
    CHECK(compose_fd >= 0);
    size_t table_len = sizeof(compose_table) - 1;
    CHECK(write(compose_fd, compose_table, table_len) == (ssize_t)table_len);
    CHECK(lseek(compose_fd, 0, SEEK_SET) == 0);

    char path[64];
    snprintf(path, sizeof(path), "/proc/self/fd/%d", compose_fd);
    CHECK(setenv("XCOMPOSEFILE", path, 1) == 0);
    CHECK(setenv("LC_ALL", "C.UTF-8", 1) == 0);

    CHECK(ctx_setup(&ctx, MC_SEAT_HAS_KEYBOARD));
    CHECK(mc_send_keyboard_keymap_rmlvo(ctx.mc, 0, NULL, NULL, "us", "intl", NULL));
    CHECK(mc_send_keyboard_repeat_info(ctx.mc, 0, 50, 20));
    CHECK(mc_send_keyboard_enter(ctx.mc, 0, mc_next_serial(ctx.mc), ctx.surf_id, NULL, 0));

    CHECK(mc_send_keyboard_key(ctx.mc, 0, mc_next_serial(ctx.mc), 10,
                               KEY_APOSTROPHE, WL_KEYBOARD_KEY_STATE_PRESSED));

    yasl_event ev;
    CHECK(wait_non_refresh(&ev));
    CHECK(ev.type == YASL_EVENT_KEY && ev.action == YASL_KEY_PRESS);
    CHECK(ev.key.key == YASL_KEY_APOSTROPHE && ev.key.text_input == YASL_KEY_TEXT_COMPOSITION);

    CHECK(wait_non_refresh(&ev));
    CHECK(ev.type == YASL_EVENT_COMPOSITION && ev.length > 0);
    CHECK(strcmp(ev.text, "\xc2\xb4") == 0);

    CHECK(wait_non_refresh(&ev));
    CHECK(ev.type == YASL_EVENT_KEY && ev.action == YASL_KEY_REPEAT);
    CHECK(ev.key.key == YASL_KEY_APOSTROPHE && ev.key.text_input == YASL_KEY_TEXT_COMPOSITION);

    CHECK(mc_send_keyboard_repeat_info(ctx.mc, 0, 0, 0));
    CHECK(mc_send_keyboard_key(ctx.mc, 0, mc_next_serial(ctx.mc), 100,
                               KEY_APOSTROPHE, WL_KEYBOARD_KEY_STATE_RELEASED));
    for (;;) {
        CHECK(wait_non_refresh(&ev));
        if (ev.type == YASL_EVENT_KEY && ev.action == YASL_KEY_RELEASE) {
            CHECK(ev.key.key == YASL_KEY_APOSTROPHE);
            break;
        }
        /* Additional repeats might already be queued before the release arrives,
         * but dead-key repeat must never clear the composition preedit. */
        CHECK(ev.type == YASL_EVENT_KEY && ev.action == YASL_KEY_REPEAT &&
              ev.key.key == YASL_KEY_APOSTROPHE &&
              ev.key.text_input == YASL_KEY_TEXT_COMPOSITION);
    }

    CHECK(mc_send_keyboard_key(ctx.mc, 0, mc_next_serial(ctx.mc), 120,
                               KEY_E, WL_KEYBOARD_KEY_STATE_PRESSED));
    CHECK(wait_non_refresh(&ev));
    CHECK(ev.type == YASL_EVENT_KEY && ev.action == YASL_KEY_PRESS);
    CHECK(ev.key.key == YASL_KEY_E && ev.key.text_input == YASL_KEY_TEXT_COMMIT);
    uint64_t key_id = ev.key.text_id;
    CHECK(key_id != 0);

    CHECK(wait_non_refresh(&ev));
    CHECK(ev.type == YASL_EVENT_TEXT && ev.ime.key_id == key_id);
    CHECK(strcmp(ev.text, "\xc3\xa9") == 0);

    CHECK(wait_non_refresh(&ev));
    CHECK(ev.type == YASL_EVENT_COMPOSITION && ev.length == 0);

    CHECK(mc_send_keyboard_key(ctx.mc, 0, mc_next_serial(ctx.mc), 130,
                               KEY_E, WL_KEYBOARD_KEY_STATE_RELEASED));

cleanup:
    ctx_teardown(&ctx);
    if (saved_xc) {
        setenv("XCOMPOSEFILE", saved_xc, 1);
        free(saved_xc);
    } else {
        unsetenv("XCOMPOSEFILE");
    }
    if (saved_lc) {
        setenv("LC_ALL", saved_lc, 1);
        free(saved_lc);
    } else {
        unsetenv("LC_ALL");
    }
    if (compose_fd >= 0)
        close(compose_fd);
    return ok;
}

static int run_subcase(const char *name, bool (*fn)(void))
{
    printf("RUN  %s\n", name);
    fflush(stdout);
    if (fn()) {
        printf("PASS %s\n", name);
        return 0;
    }
    printf("FAIL %s\n", name);
    return 1;
}

int main(void)
{
    alarm(15);

    int failures = 0;
    failures += run_subcase("1_ime_wait_matching_deadlock", test_ime_wait_matching_deadlock);
    failures += run_subcase("2a_ime_delete_surrounding_serial_mismatch",
                            test_ime_delete_surrounding_dropped);
    failures += run_subcase("2b_ime_delete_surrounding_null_text",
                            test_ime_delete_surrounding_null_text);
    failures += run_subcase("3_seat_forget_surface_disables_ime",
                            test_seat_forget_surface_disables_ime);
    failures += run_subcase("4a_xkb_hyper_idx_ge_8", test_xkb_virtual_modifiers);
    failures += run_subcase("4b_xkb_custom_vmod_keymap", test_xkb_custom_vmod_keymap);
    failures += run_subcase("5_dead_key_repeat_compose", test_dead_key_repeat_compose);
    printf("SUMMARY: %d/7 subcases failed\n", failures);
    return failures ? 1 : 0;
}
