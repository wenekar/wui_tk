#define WUI_TK_TEST_ALLOC_INTERPOSE_NO_CALLOC 1
#include "../alloc_interpose.h"
#include "../../../src/ui/widgets_internal.h"

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"
#include "../ui_test_helpers.h"

struct oom_fixture {
    wui_tk_surface surface;
    wui_tk_input in;
    char copied[128];
};

static void keep_copied(void *userdata, wui_tk_str text) {
    struct oom_fixture *f = userdata;
    assert(text.len < sizeof(f->copied));
    if (text.len > 0u) {
        memcpy(f->copied, text.data, text.len);
    }
    f->copied[text.len] = '\0';
}

static void setup_history(struct oom_fixture *f) {
    *f = (struct oom_fixture){0};
    static const wui_tk_surface_host host = { .copy_text = keep_copied };
    wui_tk_surface_init(&f->surface, &host, f);
    wui_tk_surface_set_scale(
        &f->surface, (wui_tk_css_scale_ctx){ .dpi_scale = 1, .cell_w = 8, .cell_h = 16 });
    wui_tk_input_init(&f->in);
    assert(wui_tk_input_set_text(&f->in, "aa bb cc") == WUI_TK_OK);
    assert(wui_tk_surface_set_root(&f->surface, wui_tk_input_widget(&f->in)));
    wui_tk_surface_resize(&f->surface, wui_tk_vec2i_make(200, 24));
    wui_tk_surface_focus(&f->surface, wui_tk_input_widget(&f->in));

    assert(wui_tk_input_insert_text(&f->in, " 1"));
    assert(wui_tk_input_insert_text(&f->in, " 2"));
    assert(wui_tk_input_command(&f->in, WUI_TK_EDIT_UNDO));
    assert(!strcmp(wui_tk_input_text(&f->in), "aa bb cc 1"));
    assert(wui_tk_input_can_command(&f->in, WUI_TK_EDIT_UNDO));
    assert(wui_tk_input_can_command(&f->in, WUI_TK_EDIT_REDO));
}

static void teardown(struct oom_fixture *f) {
    wui_tk_surface_destroy(&f->surface);
    wui_tk_widget_destroy(wui_tk_input_widget(&f->in));
}

static void arm_fail_at(unsigned long k) {
    alloc_interpose_arm(k);
}

static unsigned long disarm(void) {
    return alloc_interpose_stop();
}

static void submitted(wui_tk_input *input, void *userdata) {
    assert(input);
    ++*(int *)userdata;
}

static void submit_without_allocation_test(void) {
    struct oom_fixture f;
    setup_history(&f);
    int submits = 0;
    wui_tk_input_on_submit(&f.in, submitted, &submits);
    wui_tk_ui_event enter = wui_tk_ui_event_key((wui_tk_key_event){ .key = WUI_TK_UI_KEY_ENTER }, 0);
    arm_fail_at(0);
    assert(wui_tk_widget_event(wui_tk_input_widget(&f.in), &enter));
    assert(disarm() == 0 && submits == 1);
    teardown(&f);
}

static void verify_dropped_history_sweep(
    void (*prepare)(struct oom_fixture *f),
    bool (*run)(struct oom_fixture *f),
    const char *before_text,
    const char *after_text) {
    struct oom_fixture base;
    prepare(&base);
    arm_fail_at(0);
    bool base_ok = run(&base);
    unsigned long total = disarm();
    assert(base_ok);
    assert(!strcmp(wui_tk_input_text(&base.in), after_text));
    teardown(&base);

#ifndef WUI_TK_TEST_ALLOC_SANITIZED
    assert(total > 0);
    bool saw_dropped = false;
    for (unsigned long k = 1; k <= total; k++) {
        struct oom_fixture f;
        prepare(&f);
        arm_fail_at(k);
        bool ok = run(&f);
        disarm();

        const char *got = wui_tk_input_text(&f.in);
        if (!strcmp(got, before_text)) {
            assert(wui_tk_input_can_command(&f.in, WUI_TK_EDIT_UNDO));
            assert(wui_tk_input_can_command(&f.in, WUI_TK_EDIT_REDO));
        } else {
            assert(ok);
            assert(!strcmp(got, after_text));
            assert(!wui_tk_input_can_command(&f.in, WUI_TK_EDIT_UNDO));
            assert(!wui_tk_input_can_command(&f.in, WUI_TK_EDIT_REDO));
            saw_dropped = true;
            assert(wui_tk_input_insert_text(&f.in, "+"));
            assert(wui_tk_input_can_command(&f.in, WUI_TK_EDIT_UNDO));
        }
        teardown(&f);
    }
    assert(saw_dropped);
#else
    (void)total;
    (void)before_text;
#endif
}

static bool op_insert_bang(struct oom_fixture *f) {
    return wui_tk_input_insert_text(&f->in, "!");
}

static bool op_delete_back(struct oom_fixture *f) {
    return wui_tk_input_command(&f->in, WUI_TK_EDIT_DELETE_BACK);
}

static bool op_clear(struct oom_fixture *f) {
    wui_tk_input_clear(&f->in);
    return true;
}

static bool op_kill_word(struct oom_fixture *f) {
    return wui_tk_input_command(&f->in, WUI_TK_EDIT_KILL_WORD);
}

static void prepare_kill_test(struct oom_fixture *f) {
    setup_history(f);
    assert(!strcmp(wui_tk_input_text(&f->in), "aa bb cc 1"));
    assert(wui_tk_input_command(&f->in, WUI_TK_EDIT_DELETE_BACK));
    assert(wui_tk_input_command(&f->in, WUI_TK_EDIT_DELETE_BACK));
    assert(wui_tk_input_insert_text(&f->in, " dd"));
    assert(wui_tk_input_command(&f->in, WUI_TK_EDIT_UNDO));
    assert(!strcmp(wui_tk_input_text(&f->in), "aa bb cc"));
}

static void prepare_transpose_test(struct oom_fixture *f) {
    *f = (struct oom_fixture){0};
    wui_tk_surface_init(&f->surface, &(const wui_tk_surface_host){0}, NULL);
    wui_tk_input_init(&f->in);
    assert(wui_tk_input_set_text(&f->in, "a") == WUI_TK_OK);
    assert(wui_tk_surface_set_root(&f->surface, wui_tk_input_widget(&f->in)));
    assert(wui_tk_input_insert_text(&f->in, "b\xc3\xa9"));
    assert(wui_tk_input_insert_text(&f->in, "c"));
    assert(wui_tk_input_command(&f->in, WUI_TK_EDIT_UNDO));
    assert(!strcmp(wui_tk_input_text(&f->in), "ab\xc3\xa9"));
    assert(wui_tk_input_can_command(&f->in, WUI_TK_EDIT_UNDO));
    assert(wui_tk_input_can_command(&f->in, WUI_TK_EDIT_REDO));
}

static bool op_transpose(struct oom_fixture *f) {
    return wui_tk_input_command(&f->in, WUI_TK_EDIT_TRANSPOSE);
}

static void prepare_cut_test(struct oom_fixture *f) {
    setup_history(f);
    wui_tk_input_select_all(&f->in);
}

static bool op_cut(struct oom_fixture *f) {
    return wui_tk_input_command(&f->in, WUI_TK_EDIT_CUT);
}

static void undo_redo_oom_keeps_history_test(void) {
    struct oom_fixture f;
    setup_history(&f);
    arm_fail_at(1);
    bool undo_ok = wui_tk_input_command(&f.in, WUI_TK_EDIT_UNDO);
    disarm();

#ifndef WUI_TK_TEST_ALLOC_SANITIZED
    assert(!undo_ok);
    assert(!strcmp(wui_tk_input_text(&f.in), "aa bb cc 1"));
    assert(wui_tk_input_can_command(&f.in, WUI_TK_EDIT_UNDO));
    assert(wui_tk_input_can_command(&f.in, WUI_TK_EDIT_REDO));

    assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_UNDO));
    assert(!strcmp(wui_tk_input_text(&f.in), "aa bb cc"));

    arm_fail_at(1);
    bool redo_ok = wui_tk_input_command(&f.in, WUI_TK_EDIT_REDO);
    disarm();

    assert(!redo_ok);
    assert(!strcmp(wui_tk_input_text(&f.in), "aa bb cc"));
    assert(wui_tk_input_can_command(&f.in, WUI_TK_EDIT_REDO));

    assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_REDO));
    assert(!strcmp(wui_tk_input_text(&f.in), "aa bb cc 1"));
#else
    (void)undo_ok;
#endif
    teardown(&f);
}

static void kill_oom_keeps_kill_buffer_test(void) {
    struct oom_fixture f;
    setup_history(&f);
    assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_KILL_WORD));
    assert(!strcmp(wui_tk_input_text(&f.in), "aa bb cc "));

    arm_fail_at(1);
    assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_KILL_WORD));
    disarm();

#ifndef WUI_TK_TEST_ALLOC_SANITIZED
    assert(!strcmp(wui_tk_input_text(&f.in), "aa bb cc "));
    assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_YANK));
    assert(!strcmp(wui_tk_input_text(&f.in), "aa bb cc 1"));
#endif
    teardown(&f);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
#ifndef WUI_TK_TEST_ALLOC_SANITIZED
    {
        void *sym = dlsym(RTLD_NEXT, "malloc");
        memcpy(&g_real_malloc, &sym, sizeof(g_real_malloc));
        sym = dlsym(RTLD_NEXT, "realloc");
        memcpy(&g_real_realloc, &sym, sizeof(g_real_realloc));
    }
    assert(g_real_malloc && g_real_realloc);
#endif

    submit_without_allocation_test();
    verify_dropped_history_sweep(setup_history, op_insert_bang, "aa bb cc 1", "aa bb cc 1!");
    verify_dropped_history_sweep(setup_history, op_delete_back, "aa bb cc 1", "aa bb cc ");
    verify_dropped_history_sweep(setup_history, op_clear, "aa bb cc 1", "");
    verify_dropped_history_sweep(prepare_kill_test, op_kill_word, "aa bb cc", "aa bb ");
    verify_dropped_history_sweep(prepare_transpose_test, op_transpose, "ab\xc3\xa9", "a\xc3\xa9" "b");
    verify_dropped_history_sweep(prepare_cut_test, op_cut, "aa bb cc 1", "");
    undo_redo_oom_keeps_history_test();
    kill_oom_keeps_kill_buffer_test();
    wui_tk_ui_shutdown();

#ifdef WUI_TK_TEST_ALLOC_SANITIZED
    puts("PASS: input OOM tests (fault injection skipped under sanitizer)");
#else
    puts("PASS: input OOM tests");
#endif
    return 0;
}
