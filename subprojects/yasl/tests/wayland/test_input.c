#define _GNU_SOURCE
#include "mock_compositor.h"
#include "yasl/yasl.h"

#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    TI_PURPOSE_PASSWORD = 8,
};

static yasl_surface *create_window(int width, int height)
{
    yasl_surface *surf = yasl_surface_create(&(struct yasl_surface_options){
        .title = "input-test",
        .width = width,
        .height = height,
        .type = YASL_SURFACE_CPU,
    });
    assert(surf != NULL);
    mc_drain_events(NULL, 0, 0);
    return surf;
}

static void sync_client_and_server(const yasl_surface *surf)
{
    /* First roundtrip dispatches pending server events; second ensures any
     * requests queued by those callbacks reach the mock compositor. */
    assert(mc_display_roundtrip(surf) == 0);
    assert(mc_display_roundtrip(surf) == 0);
}

static void assert_no_event_of_type(const yasl_surface *surf, enum yasl_event_type forbidden)
{
    assert(mc_display_roundtrip(surf) == 0);
    yasl_event ev;
    while (yasl_wait_event(&ev, 0) > 0)
        assert(ev.type != forbidden);
}

static void test_ime_capability(void)
{
    struct mc_config no_ti = {.no_text_input = true};
    struct mc *mc = mc_start(&no_ti);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);
    assert(!yasl_has_feature(YASL_FEATURE_TEXT_INPUT));
    assert(!(yasl_get_features() & YASL_FEATURE_TEXT_INPUT));

    yasl_surface *surf = create_window(200, 150);
    struct yasl_text_input req = {
        .purpose = YASL_TEXT_PASSWORD,
        .text = "secret",
        .length = 6,
        .selection_begin = 6,
        .selection_end = 6,
        .revision = 1,
    };
    assert(yasl_surface_set_text_input(surf, &req) == -ENOTSUP);
    assert(yasl_surface_destroy(surf) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);

    mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);
    assert(yasl_has_feature(YASL_FEATURE_TEXT_INPUT));

    surf = create_window(200, 150);
    struct mc_seat_info si;
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_TEXT_INPUT, 0, &si));
    uint32_t surf_id = mc_surface_id(surf);
    assert(surf_id != 0);

    /* A compositor with text-input-v3 must accept configuration before focus
     * arrives and apply the stored state once enter is delivered. */
    assert(yasl_surface_set_text_input(surf, &req) == 0);
    assert(mc_display_roundtrip(surf) == 0);
    assert(mc_get_seat(mc, 0, &si));
    assert(!si.ime_enabled && si.ime_commit_count == 0);

    assert(mc_send_text_input_enter(mc, 0, surf_id));
    sync_client_and_server(surf);
    assert(mc_get_seat(mc, 0, &si));
    assert(si.ime_enabled);
    assert(si.ime_enable_count == 1);
    assert(si.ime_commit_count == 1);
    assert(si.ime_content_purpose == TI_PURPOSE_PASSWORD);

    assert(yasl_surface_destroy(surf) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

static void test_ime_forward_delete_at_window_end(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    yasl_surface *surf = create_window(200, 150);
    struct mc_seat_info si;
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_TEXT_INPUT, 0, &si));
    uint32_t surf_id = mc_surface_id(surf);
    assert(surf_id != 0);
    assert(mc_send_text_input_enter(mc, 0, surf_id));
    sync_client_and_server(surf);

    /* With the caret at the end of a 3000-byte document, the surrounding window
     * spans bytes 1000..3000, placing the cursor at the window end (2000). */
    char *doc3000 = malloc(3001);
    assert(doc3000 != NULL);
    memset(doc3000, 'a', 3000);
    doc3000[3000] = '\0';

    struct yasl_text_input in = {
        .purpose = YASL_TEXT_NORMAL,
        .text = doc3000,
        .length = 3000,
        .selection_begin = 3000,
        .selection_end = 3000,
        .revision = 7,
    };
    assert(yasl_surface_set_text_input(surf, &in) == 0);
    assert(mc_display_roundtrip(surf) == 0);
    assert(mc_get_seat(mc, 0, &si));
    assert(si.ime_cursor == 2000 && si.ime_anchor == 2000);
    uint32_t s_doc3000 = si.ime_commit_count;

    assert(mc_send_text_input_delete_surrounding(mc, 0, 0, 1));
    assert(mc_send_text_input_done(mc, 0, s_doc3000));

    yasl_event ev;
    assert(mc_wait_event(&ev, YASL_EVENT_TEXT_EDIT, 0));
    assert(ev.surface == surf);
    assert(ev.ime.begin == 3000 && ev.ime.end == 3000);
    assert(ev.length == 0 && ev.ime.revision == 7);

    /* A full 4000-byte window fills the snapshot text array with no terminator;
     * forward deletion past the end must clamp to the 4000-byte window length. */
    char *doc4000 = malloc(4001);
    assert(doc4000 != NULL);
    memset(doc4000, 'b', 4000);
    doc4000[4000] = '\0';

    in.text = doc4000;
    in.length = 4000;
    in.selection_begin = 2000;
    in.selection_end = 2000;
    in.revision = 8;
    assert(yasl_surface_set_text_input(surf, &in) == 0);
    assert(mc_display_roundtrip(surf) == 0);
    assert(mc_get_seat(mc, 0, &si));
    uint32_t s_doc4000 = si.ime_commit_count;

    assert(mc_send_text_input_delete_surrounding(mc, 0, 0, 2500));
    assert(mc_send_text_input_done(mc, 0, s_doc4000));

    assert(mc_wait_event(&ev, YASL_EVENT_TEXT_EDIT, 0));
    assert(ev.surface == surf);
    assert(ev.ime.begin == 2000 && ev.ime.end == 4000);
    assert(ev.length == 0 && ev.ime.revision == 8);

    free(doc4000);
    free(doc3000);
    assert(yasl_surface_destroy(surf) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

static void test_ime_commits_edits_and_barrier(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    yasl_surface *surf = create_window(200, 150);
    struct mc_seat_info si;
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_TEXT_INPUT, 0, &si));
    uint32_t surf_id = mc_surface_id(surf);
    assert(surf_id != 0);

    struct yasl_text_input init_in = {
        .purpose = YASL_TEXT_NORMAL,
        .text = "",
        .length = 0,
        .selection_begin = 0,
        .selection_end = 0,
        .revision = 1,
    };
    assert(yasl_surface_set_text_input(surf, &init_in) == 0);
    assert(mc_send_text_input_enter(mc, 0, surf_id));
    sync_client_and_server(surf);
    mc_drain_events(NULL, 0, 0);

    /* Serial 0 matches no recorded commit snapshot, so commit_string produces
     * plain YASL_EVENT_TEXT events across a long burst. */
    for (int i = 0; i < 600; i++) {
        char text[32];
        snprintf(text, sizeof(text), "commit-%d", i);
        assert(mc_send_text_input_commit_string(mc, 0, text));
        assert(mc_send_text_input_done(mc, 0, 0));
    }
    for (int i = 0; i < 600; i++) {
        char text[32];
        snprintf(text, sizeof(text), "commit-%d", i);
        yasl_event ev;
        assert(mc_wait_event(&ev, YASL_EVENT_TEXT, 0));
        assert(ev.surface == surf);
        assert(ev.text != NULL && strcmp(ev.text, text) == 0);
    }

    /* Reversed preedit cursor bounds normalize to begin <= end. */
    assert(mc_send_text_input_preedit(mc, 0, "abcd", 3, 1));
    assert(mc_send_text_input_done(mc, 0, 0));
    yasl_event ev;
    assert(mc_wait_event(&ev, YASL_EVENT_COMPOSITION, 0));
    assert(ev.surface == surf);
    assert(ev.text != NULL && strcmp(ev.text, "abcd") == 0);
    assert(ev.ime.begin == 1 && ev.ime.end == 3);

    /* Leaving text input resets the active composition. */
    assert(mc_send_text_input_leave(mc, 0, surf_id));
    assert(mc_wait_event(&ev, YASL_EVENT_COMPOSITION, 0));
    assert(ev.surface == surf && ev.length == 0);
    assert(ev.text != NULL && ev.text[0] == '\0');

    assert(mc_send_text_input_enter(mc, 0, surf_id));
    sync_client_and_server(surf);
    mc_drain_events(NULL, 0, 0);

    /* Deletion offsets that land inside a 4-byte UTF-8 sequence must expand to
     * codepoint boundaries, and delete+commit must emit one TEXT_EDIT only. */
    const char *utf8_doc = "ab\xf0\x9f\x98\x80" "cd";
    struct yasl_text_input in = {
        .purpose = YASL_TEXT_NORMAL,
        .text = utf8_doc,
        .length = 8,
        .selection_begin = 2,
        .selection_end = 6,
        .revision = 41,
    };
    assert(yasl_surface_set_text_input(surf, &in) == 0);
    assert(mc_display_roundtrip(surf) == 0);
    assert(mc_get_seat(mc, 0, &si));
    uint32_t s1 = si.ime_commit_count;

    assert(mc_send_text_input_delete_surrounding(mc, 0, 2, 2));
    assert(mc_send_text_input_commit_string(mc, 0, "X"));
    assert(mc_send_text_input_done(mc, 0, s1));

    assert(mc_wait_event(&ev, YASL_EVENT_TEXT_EDIT, 0));
    assert(ev.surface == surf);
    assert(ev.text != NULL && strcmp(ev.text, "X") == 0 && ev.length == 1);
    assert(ev.ime.begin == 2 && ev.ime.end == 8);
    assert(ev.ime.revision == 41);
    assert_no_event_of_type(surf, YASL_EVENT_TEXT);

    /* Deletion without a commit replaces the range with an empty string. */
    assert(mc_send_text_input_delete_surrounding(mc, 0, 2, 2));
    assert(mc_send_text_input_done(mc, 0, s1));
    assert(mc_wait_event(&ev, YASL_EVENT_TEXT_EDIT, 0));
    assert(ev.length == 0 && ev.text != NULL && ev.text[0] == '\0');
    assert(ev.ime.begin == 2 && ev.ime.end == 8 && ev.ime.revision == 41);
    assert_no_event_of_type(surf, YASL_EVENT_TEXT);

    /* Updating the document while an older compositor edit is in flight keeps
     * the older snapshot's range and revision for done(s1). */
    in.revision = 42;
    in.selection_begin = 0;
    in.selection_end = 0;
    assert(yasl_surface_set_text_input(surf, &in) == 0);
    assert(mc_display_roundtrip(surf) == 0);
    assert(mc_get_seat(mc, 0, &si));
    uint32_t s2 = si.ime_commit_count;
    assert(s2 == s1 + 1);

    assert(mc_send_text_input_delete_surrounding(mc, 0, 2, 2));
    assert(mc_send_text_input_commit_string(mc, 0, "Y"));
    assert(mc_send_text_input_done(mc, 0, s1));
    assert(mc_wait_event(&ev, YASL_EVENT_TEXT_EDIT, 0));
    assert(ev.ime.begin == 2 && ev.ime.end == 8);
    assert(ev.ime.revision == 41);
    assert(ev.text != NULL && strcmp(ev.text, "Y") == 0);

    assert(mc_send_text_input_preedit(mc, 0, "compose", 2, 2));
    assert(mc_send_text_input_done(mc, 0, s1));
    assert(mc_wait_event(&ev, YASL_EVENT_COMPOSITION, 0));
    assert(ev.text != NULL && strcmp(ev.text, "compose") == 0);
    assert(ev.ime.begin == 2 && ev.ime.end == 2 && ev.ime.revision == 41);

    assert(mc_send_text_input_preedit(mc, 0, "compose", 2, 2));
    assert(mc_send_text_input_done(mc, 0, s2));
    assert(mc_wait_event(&ev, YASL_EVENT_COMPOSITION, 0));
    assert(ev.ime.revision == 42);

    assert(mc_send_text_input_preedit(mc, 0, NULL, 0, 0));
    assert(mc_send_text_input_done(mc, 0, s2));
    assert(mc_wait_event(&ev, YASL_EVENT_COMPOSITION, 0));
    assert(ev.length == 0);

    /* Switching purpose starts a new text generation; stale edits referencing
     * the previous generation must be dropped before delivery. */
    in.purpose = YASL_TEXT_NUMBER;
    in.revision = 50;
    assert(yasl_surface_set_text_input(surf, &in) == 0);
    assert(mc_display_roundtrip(surf) == 0);
    assert(mc_get_seat(mc, 0, &si));
    uint32_t s3 = si.ime_commit_count;

    assert(mc_send_text_input_delete_surrounding(mc, 0, 0, 1));
    assert(mc_send_text_input_commit_string(mc, 0, "STALE"));
    assert(mc_send_text_input_done(mc, 0, s2));
    assert(mc_send_text_input_commit_string(mc, 0, "FRESH"));
    assert(mc_send_text_input_done(mc, 0, s3));

    assert(mc_wait_event(&ev, YASL_EVENT_TEXT_EDIT, 0));
    assert(ev.ime.revision == 50);
    assert(ev.text != NULL && strcmp(ev.text, "FRESH") == 0);

    /* Bursting past the snapshot ring triggers a wl_display.sync barrier that
     * coalesces deferred updates until the barrier completes. */
    uint32_t commits_before = si.ime_commit_count;
    for (int i = 0; i < 80; i++) {
        in.revision = 100 + (uint64_t)i;
        assert(yasl_surface_set_text_input(surf, &in) == 0);
    }
    sync_client_and_server(surf);
    assert(mc_get_seat(mc, 0, &si));
    assert(si.ime_commit_count > commits_before);
    assert(si.ime_commit_count < commits_before + 80);

    assert(mc_send_text_input_commit_string(mc, 0, "Z"));
    assert(mc_send_text_input_done(mc, 0, si.ime_commit_count));
    assert(mc_wait_event(&ev, YASL_EVENT_TEXT_EDIT, 0));
    assert(ev.ime.revision == 179);
    assert(ev.text != NULL && strcmp(ev.text, "Z") == 0);

    assert(yasl_surface_destroy(surf) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

static void test_popup_bounds_routing_and_dismissal(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    yasl_surface *parent = create_window(400, 300);
    struct mc_seat_info si;
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_POINTER, 0, &si));
    uint32_t parent_id = mc_surface_id(parent);
    assert(parent_id != 0);

    /* Give the seat an input serial so popup creation can take a grab. */
    assert(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), parent_id, 50.0, 50.0));
    assert(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 100, BTN_LEFT,
                                  WL_POINTER_BUTTON_STATE_PRESSED));
    assert(mc_send_pointer_frame(mc, 0));
    yasl_event ev;
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_MOVE);
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_DOWN);

    struct yasl_popup_options invalid_opts[] = {
        {.width = 100, .height = 100, .content_x = (double)INT_MAX, .content_width = 1},
        {.width = 100, .height = 100, .content_y = (double)INT_MAX, .content_height = 1},
        {.width = 100, .height = 100, .content_x = 1, .content_width = (double)INT_MAX},
        {.width = 100, .height = 100, .content_y = 1, .content_height = (double)INT_MAX},
        {.width = 100, .height = 100, .x = (double)INT_MIN, .anchor_width = 1, .anchor_height = 1},
        {.width = 100, .height = 100, .y = (double)INT_MIN, .anchor_width = 1, .anchor_height = 1},
        {.width = 100, .height = 100, .content_x = -10, .content_width = 20},
        {.width = 100, .height = 100, .content_x = 100, .content_width = 0},
        {.width = 0, .height = 100},
        {.width = 100, .height = 100, .anchor = YASL_EDGE_LEFT | YASL_EDGE_RIGHT},
        {.width = 100, .height = 100, .gravity = YASL_EDGE_TOP | YASL_EDGE_BOTTOM},
        {.width = 100, .height = 100, .adjust = 128u},
    };
    uint64_t seq = mc_req_seq(mc);
    for (size_t i = 0; i < sizeof(invalid_opts) / sizeof(invalid_opts[0]); i++)
        assert(yasl_popup_create(parent, &invalid_opts[i]) == NULL);
    assert(mc_display_roundtrip(parent) == 0);
    assert(mc_count_kind_requests(mc, MC_OBJ_XDG_SURFACE, MC_OP_XDG_SURFACE_GET_POPUP, seq) == 0);

    struct yasl_popup_options valid = {
        .width = 120,
        .height = 80,
        .x = 20,
        .y = 30,
        .anchor_width = 10,
        .anchor_height = 10,
        .anchor = YASL_EDGE_BOTTOM | YASL_EDGE_LEFT,
        .gravity = YASL_EDGE_BOTTOM | YASL_EDGE_RIGHT,
    };
    yasl_surface *popup = yasl_popup_create(parent, &valid);
    assert(popup != NULL);
    mc_display_flush(popup);

    struct mc_surface_info pinfo;
    assert(mc_wait_popup(mc, 0, 0, &pinfo));
    assert(pinfo.popup_id != 0 && pinfo.surface_id == mc_surface_id(popup));
    mc_drain_events(NULL, 0, 0);

    seq = mc_req_seq(mc);
    for (size_t i = 0; i < sizeof(invalid_opts) / sizeof(invalid_opts[0]); i++)
        assert(yasl_popup_reposition(popup, &invalid_opts[i]) < 0);
    assert(mc_display_roundtrip(parent) == 0);
    assert(mc_count_kind_requests(mc, MC_OBJ_XDG_POPUP, MC_OP_XDG_POPUP_REPOSITION, seq) == 0);

    /* Route pointer input onto the popup, then dismiss via xdg_popup.popup_done. */
    assert(mc_send_pointer_leave(mc, 0, mc_next_serial(mc), parent_id));
    assert(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), pinfo.surface_id, 15.0, 25.0));
    assert(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 200, BTN_RIGHT,
                                  WL_POINTER_BUTTON_STATE_PRESSED));
    assert(mc_send_pointer_frame(mc, 0));

    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.surface == parent && ev.action == YASL_POINTER_LEAVE);
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.surface == popup && ev.action == YASL_POINTER_MOVE);
    assert(ev.x == 15.0 && ev.y == 25.0);
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.surface == popup && ev.action == YASL_POINTER_DOWN);
    assert(ev.pointer.button == YASL_BUTTON_SECONDARY);

    assert(mc_send_popup_done(mc, pinfo.popup_id));
    assert(mc_wait_event(&ev, YASL_EVENT_CLOSE, 0));
    assert(ev.surface == popup);

    assert(yasl_surface_destroy(popup) == 0);
    assert(yasl_surface_destroy(parent) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

static void test_pointer_touch_and_seat_capabilities(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    yasl_surface *surf = create_window(320, 240);
    struct mc_seat_info si;
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_POINTER | MC_SEAT_HAS_KEYBOARD | MC_SEAT_HAS_TOUCH,
                        0, &si));
    uint32_t surf_id = mc_surface_id(surf);
    assert(surf_id != 0);

    /* Pointer enter, motion, multi-button tracking, and leave. */
    assert(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), surf_id, 10.0, 20.0));
    assert(mc_send_pointer_frame(mc, 0));
    yasl_event ev;
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.surface == surf && ev.action == YASL_POINTER_MOVE);
    assert(ev.x == 10.0 && ev.y == 20.0);
    assert(ev.pointer.dx == 0.0 && ev.pointer.dy == 0.0 && ev.pointer.buttons == 0);

    assert(mc_send_pointer_motion(mc, 0, 100, 15.0, 25.0));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_MOVE && ev.x == 15.0 && ev.y == 25.0);
    assert(ev.pointer.dx == 5.0 && ev.pointer.dy == 5.0);

    assert(mc_send_pointer_motion(mc, 0, 110, 16.5, 27.25));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_MOVE && fabs(ev.x - 16.5) < 1e-3 && fabs(ev.y - 27.25) < 1e-3);

    assert(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 120, BTN_LEFT,
                                  WL_POINTER_BUTTON_STATE_PRESSED));
    assert(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 130, BTN_RIGHT,
                                  WL_POINTER_BUTTON_STATE_PRESSED));
    assert(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 140, BTN_LEFT,
                                  WL_POINTER_BUTTON_STATE_RELEASED));
    assert(mc_send_pointer_frame(mc, 0));

    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_DOWN && ev.pointer.button == YASL_BUTTON_PRIMARY);
    assert(ev.pointer.buttons == YASL_BUTTON_BIT(YASL_BUTTON_PRIMARY));

    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_DOWN && ev.pointer.button == YASL_BUTTON_SECONDARY);
    assert(ev.pointer.buttons == (YASL_BUTTON_BIT(YASL_BUTTON_PRIMARY) |
                                  YASL_BUTTON_BIT(YASL_BUTTON_SECONDARY)));

    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_UP && ev.pointer.button == YASL_BUTTON_PRIMARY);
    assert(ev.pointer.buttons == YASL_BUTTON_BIT(YASL_BUTTON_SECONDARY));

    assert(mc_send_pointer_leave(mc, 0, mc_next_serial(mc), surf_id));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_LEAVE && ev.pointer.buttons == 0);

    /* Touch single-finger drag, two-finger scroll gesture, and cancellation. */
    assert(mc_send_touch_down(mc, 0, mc_next_serial(mc), 200, surf_id, 0, 40.0, 60.0));
    assert(mc_send_touch_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_DOWN && ev.pointer.button == YASL_BUTTON_PRIMARY);
    assert(ev.x == 40.0 && ev.y == 60.0);

    assert(mc_send_touch_motion(mc, 0, 210, 0, 45.0, 70.0));
    assert(mc_send_touch_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_MOVE && ev.x == 45.0 && ev.y == 70.0);

    assert(mc_send_touch_down(mc, 0, mc_next_serial(mc), 220, surf_id, 1, 45.0, 90.0));
    assert(mc_send_touch_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_UP && ev.pointer.button == YASL_BUTTON_PRIMARY);

    assert(mc_send_touch_motion(mc, 0, 230, 0, 45.0, 80.0));
    assert(mc_send_touch_motion(mc, 0, 230, 1, 45.0, 100.0));
    assert(mc_send_touch_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_SCROLL, 0));
    assert(ev.surface == surf && fabs(ev.scroll.lines_y - (-1.0)) < 1e-6);

    assert(mc_send_touch_up(mc, 0, mc_next_serial(mc), 240, 0));
    assert(mc_send_touch_up(mc, 0, mc_next_serial(mc), 240, 1));
    assert(mc_send_touch_frame(mc, 0));
    assert(mc_display_roundtrip(surf) == 0);

    assert(mc_send_touch_down(mc, 0, mc_next_serial(mc), 250, surf_id, 2, 20.0, 30.0));
    assert(mc_send_touch_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_DOWN);

    assert(mc_send_touch_cancel(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_UP && ev.pointer.button == YASL_BUTTON_PRIMARY);

    /* Seat capability removal drops pointer and touch; re-adding restores them. */
    assert(mc_send_seat_capabilities(mc, 0, WL_SEAT_CAPABILITY_KEYBOARD));
    sync_client_and_server(surf);
    assert(mc_get_seat(mc, 0, &si));
    assert(si.pointer_id == 0 && si.touch_id == 0 && si.keyboard_id != 0);

    assert(mc_send_seat_capabilities(mc, 0, WL_SEAT_CAPABILITY_POINTER |
                                            WL_SEAT_CAPABILITY_KEYBOARD |
                                            WL_SEAT_CAPABILITY_TOUCH));
    sync_client_and_server(surf);
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_POINTER | MC_SEAT_HAS_KEYBOARD | MC_SEAT_HAS_TOUCH,
                        0, &si));
    assert(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), surf_id, 30.0, 40.0));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_MOVE && ev.x == 30.0 && ev.y == 40.0);

    assert(yasl_surface_destroy(surf) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

int main(void)
{
    test_ime_capability();
    test_ime_forward_delete_at_window_end();
    test_ime_commits_edits_and_barrier();
    test_popup_bounds_routing_and_dismissal();
    test_pointer_touch_and_seat_capabilities();
    return 0;
}
