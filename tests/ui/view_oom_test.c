#include "alloc_interpose.h"

#include <assert.h>

#include "wui_tk/audit.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"

static const wui_tk_list_item ITEMS[] = {
    { .label = "One", .action = 1 },
    { .label = "Two", .action = 2 },
};

typedef struct oom_view_fixture {
    wui_tk_node_desc kids[3];
    wui_tk_node_desc root;
    wui_tk_node_desc next_kids[3];
    wui_tk_node_desc next;
} oom_view_fixture;

static void fixture_init(oom_view_fixture *f) {
    memset(f, 0, sizeof(*f));
    f->kids[0] = (wui_tk_node_desc){
        .kind = WUI_TK_NODE_LIST,
        .key = WUI_TK_LIT("choices"),
        .class_name = WUI_TK_LIT("list-a"),
        .props.list = { .items = ITEMS, .count = 2 },
    };
    f->kids[1] = (wui_tk_node_desc){
        .kind = WUI_TK_NODE_LABEL,
        .key = WUI_TK_LIT("status"),
        .class_name = WUI_TK_LIT("label-a"),
        .props.label = { .text = WUI_TK_LIT("Idle") },
    };
    f->kids[2] = (wui_tk_node_desc){
        .kind = WUI_TK_NODE_BUTTON,
        .key = WUI_TK_LIT("go"),
        .class_name = WUI_TK_LIT("button-a"),
        .props.button = { .text = WUI_TK_LIT("Go") },
    };
    f->root = (wui_tk_node_desc){
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("root"),
        .class_name = WUI_TK_LIT("root-a"),
        .children = f->kids,
        .child_count = 3u,
    };
    memcpy(f->next_kids, f->kids, sizeof(f->kids));
    f->next_kids[0].class_name = WUI_TK_LIT("list-b");
    f->next_kids[1].class_name = WUI_TK_LIT("label-b");
    f->next_kids[1].props.label.text = WUI_TK_LIT("Busy with a longer text");
    f->next_kids[2].class_name = WUI_TK_LIT("button-b");
    f->next_kids[2].props.button.text = WUI_TK_LIT("Run the command");
    f->next = f->root;
    f->next.class_name = WUI_TK_LIT("root-b");
    f->next.children = f->next_kids;
}

static bool identity_is_old(struct wui_tk_view *view) {
    const wui_tk_widget *root = wui_tk_view_root(view);
    return wui_tk_debug_find(root, ".root-a") == root &&
           wui_tk_debug_find(root, ".list-a") == wui_tk_view_find_key(view, WUI_TK_LIT("choices")) &&
           wui_tk_debug_find(root, ".label-a") == wui_tk_view_find_key(view, WUI_TK_LIT("status")) &&
           wui_tk_debug_find(root, ".button-a") == wui_tk_view_find_key(view, WUI_TK_LIT("go")) &&
           !wui_tk_debug_find(root, ".list-b") &&
           !wui_tk_debug_find(root, ".label-b") &&
           !wui_tk_debug_find(root, ".button-b") &&
           !wui_tk_debug_find(root, ".root-b") &&
           wui_tk_debug_find(root, "@status") == wui_tk_view_find_key(view, WUI_TK_LIT("status"));
}

static void failed_update_restores_style_identity_test(void) {
    oom_view_fixture f;
    fixture_init(&f);
    struct wui_tk_view *view = wui_tk_view_mount(&f.root, NULL);
    assert(view && identity_is_old(view));
    alloc_interpose_arm(0u);
    bool ok = wui_tk_view_update(view, &f.next, NULL);
    unsigned long total = alloc_interpose_stop();
    assert(ok);
    const wui_tk_widget *root = wui_tk_view_root(view);
    assert(wui_tk_debug_find(root, ".list-b") == wui_tk_view_find_key(view, WUI_TK_LIT("choices")));
    wui_tk_view_destroy(view);

#ifndef WUI_TK_TEST_ALLOC_SANITIZED
    assert(total > 0u);
    int failures = 0;
    for (unsigned long k = 1u; k <= total; k++) {
        fixture_init(&f);
        view = wui_tk_view_mount(&f.root, NULL);
        assert(view);
        alloc_interpose_arm(k);
        ok = wui_tk_view_update(view, &f.next, NULL);
        (void)alloc_interpose_stop();
        if (!ok) {
            failures++;
            assert(identity_is_old(view));
        }
        assert(wui_tk_view_update(view, &f.next, NULL));
        wui_tk_view_destroy(view);
    }
    assert(failures > 0);
#else
    (void)total;
#endif
}

int main(void) {
    failed_update_restores_style_identity_test();
    wui_tk_ui_shutdown();
    return 0;
}
