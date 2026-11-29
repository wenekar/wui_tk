#ifndef _GNU_SOURCE
#  define _GNU_SOURCE
#endif
#include <assert.h>
#include <dlfcn.h>
#include <errno.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "wui_tk/audit.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"

#ifndef __has_feature
#  define __has_feature(x) 0
#endif

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#  define SANITIZED 1
#elif __has_feature(address_sanitizer) || __has_feature(memory_sanitizer) || \
    __has_feature(thread_sanitizer)
#  define SANITIZED 1
#endif

static _Atomic unsigned long alloc_count;
static _Atomic unsigned long fail_on;
static _Atomic int armed;

#ifndef SANITIZED

static void *(*real_malloc)(size_t);
static void *(*real_realloc)(void *, size_t);

static bool consume_alloc(void) {
    if (!atomic_load_explicit(&armed, memory_order_relaxed)) {
        return false;
    }
    unsigned long n =
        atomic_fetch_add_explicit(&alloc_count, 1u, memory_order_relaxed) + 1u;
    return atomic_load_explicit(&fail_on, memory_order_relaxed) == n;
}

void *malloc(size_t n) {
    if (!real_malloc) {
        void *sym = dlsym(RTLD_NEXT, "malloc");
        memcpy(&real_malloc, &sym, sizeof(real_malloc));
    }
    if (consume_alloc()) {
        errno = ENOMEM;
        return NULL;
    }
    return real_malloc(n);
}

void *calloc(size_t count, size_t size) {
    if (size && count > SIZE_MAX / size) {
        errno = ENOMEM;
        return NULL;
    }
    void *p = malloc(count * size);
    if (p) {
        memset(p, 0, count * size);
    }
    return p;
}

void *realloc(void *p, size_t n) {
    if (!real_realloc) {
        void *sym = dlsym(RTLD_NEXT, "realloc");
        memcpy(&real_realloc, &sym, sizeof(real_realloc));
    }
    if (consume_alloc()) {
        errno = ENOMEM;
        return NULL;
    }
    return real_realloc(p, n);
}

#endif

static void arm(unsigned long k) {
    atomic_store_explicit(&alloc_count, 0u, memory_order_relaxed);
    atomic_store_explicit(&fail_on, k, memory_order_relaxed);
    atomic_store_explicit(&armed, 1, memory_order_relaxed);
}

static unsigned long disarm(void) {
    atomic_store_explicit(&armed, 0, memory_order_relaxed);
    atomic_store_explicit(&fail_on, 0u, memory_order_relaxed);
    return atomic_load_explicit(&alloc_count, memory_order_relaxed);
}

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
           wui_tk_debug_find(root, ".list-a menu-list") == wui_tk_view_find_key(view, WUI_TK_LIT("choices")) &&
           wui_tk_debug_find(root, ".label-a") == wui_tk_view_find_key(view, WUI_TK_LIT("status")) &&
           wui_tk_debug_find(root, ".button-a") == wui_tk_view_find_key(view, WUI_TK_LIT("go")) &&
           !wui_tk_debug_find(root, ".list-b menu-list") &&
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
    arm(0u);
    bool ok = wui_tk_view_update(view, &f.next, NULL);
    unsigned long total = disarm();
    assert(ok);
    const wui_tk_widget *root = wui_tk_view_root(view);
    assert(wui_tk_debug_find(root, ".list-b menu-list") == wui_tk_view_find_key(view, WUI_TK_LIT("choices")));
    wui_tk_view_destroy(view);

#ifndef SANITIZED
    assert(total > 0u);
    int failures = 0;
    for (unsigned long k = 1u; k <= total; k++) {
        fixture_init(&f);
        view = wui_tk_view_mount(&f.root, NULL);
        assert(view);
        arm(k);
        ok = wui_tk_view_update(view, &f.next, NULL);
        disarm();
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
