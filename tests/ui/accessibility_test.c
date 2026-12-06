#ifndef _POSIX_C_SOURCE
#  define _POSIX_C_SOURCE 200809L
#endif
#include "../../src/ui/widgets_internal.h"

#include "wui_tk/accessibility.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void tree_ids_and_reuse(void) {
    wui_tk_accessibility_tree tree = {0};
    wui_tk_accessibility_node_spec spec = {
        .id = UINT64_MAX,
        .role = WUI_TK_ACCESSIBILITY_ROLE_GROUP,
        .name = "Root",
    };
    assert(wui_tk_accessibility_tree_add(&tree, &spec));
    assert(!wui_tk_accessibility_tree_add(&tree, &spec));
    spec.id = 1u;
    spec.parent_id = 2u;
    assert(!wui_tk_accessibility_tree_add(&tree, &spec));
    spec.parent_id = UINT64_MAX;
    for (uint64_t id = 1u; id <= 4096u; id++) {
        spec.id = id;
        spec.order = (uint32_t)(id - 1u);
        assert(wui_tk_accessibility_tree_add(&tree, &spec));
    }
    for (uint64_t id = 1u; id <= 4096u; id++) {
        const wui_tk_accessibility_node *node = wui_tk_accessibility_tree_find(&tree, id);
        assert(node && node->parent_id == UINT64_MAX);
        assert(node->order == id - 1u);
    }
    assert(!wui_tk_accessibility_tree_find(&tree, 4097u));
    assert(!wui_tk_accessibility_tree_find(&tree, 0u));
    wui_tk_accessibility_tree_clear(&tree);
    assert(!wui_tk_accessibility_tree_find(&tree, 1u));
    spec.id = 1u;
    spec.parent_id = 0u;
    assert(wui_tk_accessibility_tree_add(&tree, &spec));
    assert(wui_tk_accessibility_tree_find(&tree, 1u));
    assert(!wui_tk_accessibility_tree_find(&tree, UINT64_MAX));
    wui_tk_accessibility_tree_destroy(&tree);
    assert(!wui_tk_accessibility_tree_find(&tree, 1u));
    assert(wui_tk_accessibility_tree_add(&tree, &spec));
    wui_tk_accessibility_tree_destroy(&tree);
}

static void text_copy_and_password(void) {
    wui_tk_accessibility_tree tree = {0};
    char value[] = "a\xff" "\xf0\x9f\x98\x80" "z";
    wui_tk_accessibility_node_spec spec = {
        .id = 1u,
        .role = WUI_TK_ACCESSIBILITY_ROLE_TEXT_FIELD,
        .value = value,
        .selection_start = 2u,
        .selection_end = SIZE_MAX,
        .caret_offset = 4u,
    };
    assert(wui_tk_accessibility_tree_add(&tree, &spec));
    value[0] = 'b';
    const wui_tk_accessibility_node *node = wui_tk_accessibility_tree_find(&tree, 1u);
    assert(strcmp(node->value, "a\xf0\x9f\x98\x80z") == 0);
    assert(node->selection_start == 1u && node->selection_end == 6u);
    assert(node->caret_offset == 1u);

    spec.id = 2u;
    spec.states = WUI_TK_ACCESSIBILITY_STATE_PASSWORD;
    assert(wui_tk_accessibility_tree_add(&tree, &spec));
    node = wui_tk_accessibility_tree_find(&tree, 2u);
    assert(!node->value);
    assert(!node->caret_offset && !node->selection_start && !node->selection_end);
    wui_tk_accessibility_tree_destroy(&tree);
}

static struct {
    const char *value;
    size_t caret;
    size_t selection_start;
    size_t selection_end;
} text_source;

static bool text_accessibility(
    const wui_tk_widget *widget,
    wui_tk_accessibility_node_spec *out) {
    (void)widget;
    out->role = WUI_TK_ACCESSIBILITY_ROLE_TERMINAL;
    out->value = text_source.value;
    out->caret_offset = text_source.caret;
    out->selection_start = text_source.selection_start;
    out->selection_end = text_source.selection_end;
    return true;
}

static const wui_tk_widget_ops TEXT_OPS = {
    .name = "text",
    .accessibility = text_accessibility,
};

static void rebuild_keeps_text(void) {
    wui_tk_widget widget = {0};
    wui_tk_widget_init(&widget, &TEXT_OPS, NULL);
    uint64_t id = wui_tk_widget_accessibility_id(&widget);
    wui_tk_accessibility_tree tree = {0};
    const char *values[] = { "a\xf0\x9f\x98\x80z\nn\xc3\xa9", "a\xff\xf0\x9f\x98\x80z" };
    for (size_t v = 0u; v < 2u; v++) {
        size_t length = strlen(values[v]);
        for (size_t caret = 0u; caret <= length + 1u; caret++) {
            text_source.value = values[v];
            text_source.caret = caret;
            text_source.selection_start = caret / 2u;
            text_source.selection_end = caret == length + 1u ? SIZE_MAX : caret;
            wui_tk_accessibility_tree fresh = {0};
            assert(wui_tk_accessibility_tree_build(&widget, &fresh));
            assert(wui_tk_accessibility_tree_build(&widget, &tree));
            const wui_tk_accessibility_node *want = wui_tk_accessibility_tree_find(&fresh, id);
            const wui_tk_accessibility_node *got = wui_tk_accessibility_tree_find(&tree, id);
            assert(want && got && strcmp(want->value, got->value) == 0);
            assert(got->caret_offset == want->caret_offset);
            assert(got->selection_start == want->selection_start);
            assert(got->selection_end == want->selection_end);
            wui_tk_accessibility_tree_destroy(&fresh);
        }
    }
    text_source.value = "new";
    assert(wui_tk_accessibility_tree_build(&widget, &tree));
    assert(strcmp(wui_tk_accessibility_tree_find(&tree, id)->value, "new") == 0);
    wui_tk_accessibility_tree_destroy(&tree);
    wui_tk_widget_destroy(&widget);
}

static bool activated(
    wui_tk_widget *widget,
    const wui_tk_action *action,
    void *userdata) {
    (void)widget;
    if (action->kind != WUI_TK_ACTION_ACTIVATE) {
        return false;
    }
    (*(int *)userdata)++;
    return true;
}

static void live_actions_and_modal_scope(void) {
    wui_tk_box root = {0}, dialog = {0};
    wui_tk_button outside = {0}, inside = {0};
    wui_tk_input input = {0};
    wui_tk_surface surface = {0};
    wui_tk_box_init(&root);
    wui_tk_box_init(&dialog);
    wui_tk_button_init(&outside);
    wui_tk_button_init(&inside);
    wui_tk_input_init(&input);
    wui_tk_widget *root_widget = wui_tk_box_widget(&root);
    wui_tk_widget *dialog_widget = wui_tk_box_widget(&dialog);
    wui_tk_widget *outside_widget = wui_tk_button_widget(&outside);
    wui_tk_widget *inside_widget = wui_tk_button_widget(&inside);
    wui_tk_widget *input_widget = wui_tk_input_widget(&input);
    assert(wui_tk_widget_add_child(root_widget, outside_widget));
    assert(wui_tk_widget_add_child(root_widget, dialog_widget));
    assert(wui_tk_widget_add_child(dialog_widget, inside_widget));
    assert(wui_tk_widget_add_child(dialog_widget, input_widget));
    assert(wui_tk_surface_set_root(&surface, root_widget));
    int calls = 0;
    wui_tk_widget_set_action_handler(outside_widget, activated, &calls);
    wui_tk_widget_set_action_handler(inside_widget, activated, &calls);

    wui_tk_accessibility_action_request request = {
        .node_id = wui_tk_widget_accessibility_id(outside_widget),
        .action = WUI_TK_ACCESSIBILITY_ACTION_INVOKE,
    };
    assert(wui_tk_accessibility_dispatch_action(root_widget, &request));
    wui_tk_button_set_disabled(&outside, true);
    assert(!wui_tk_accessibility_dispatch_action(root_widget, &request));
    wui_tk_button_set_disabled(&outside, false);
    wui_tk_widget_set_modal(dialog_widget, true);
    assert(!wui_tk_accessibility_dispatch_action(root_widget, &request));
    request.node_id = wui_tk_widget_accessibility_id(inside_widget);
    assert(wui_tk_accessibility_dispatch_action(root_widget, &request));
    assert(calls == 2);
    request.action = WUI_TK_ACCESSIBILITY_ACTION_INVOKE | WUI_TK_ACCESSIBILITY_ACTION_FOCUS;
    assert(!wui_tk_accessibility_dispatch_action(root_widget, &request));
    request.action = WUI_TK_ACCESSIBILITY_ACTION_SET_VALUE;
    assert(!wui_tk_accessibility_dispatch_action(root_widget, &request));

    request.node_id = wui_tk_widget_accessibility_id(input_widget);
    request.value = "a\xf0\x9f\x98\x80z";
    request.caret_offset = SIZE_MAX;
    assert(wui_tk_accessibility_dispatch_action(root_widget, &request));
    assert(strcmp(wui_tk_input_text(&input), "a\xf0\x9f\x98\x80z") == 0);
    assert(wui_tk_input_caret(&input) == 6u);
    request.action = WUI_TK_ACCESSIBILITY_ACTION_SET_SELECTION;
    request.selection_start = 2u;
    request.selection_end = 5u;
    assert(wui_tk_accessibility_dispatch_action(root_widget, &request));
    size_t start = 0u, end = 0u;
    assert(wui_tk_input_selection(&input, &start, &end));
    assert(start == 1u && end == 5u);
    wui_tk_widget_set_hidden(dialog_widget, true);
    assert(!wui_tk_accessibility_dispatch_action(root_widget, &request));
    wui_tk_widget_set_hidden(dialog_widget, false);
    wui_tk_widget_set_accessibility_ignored(input_widget, true);
    assert(!wui_tk_accessibility_dispatch_action(root_widget, &request));

    wui_tk_accessibility_tree tree = {0};
    assert(wui_tk_accessibility_tree_build(root_widget, &tree));
    assert(!wui_tk_accessibility_tree_find(&tree, wui_tk_widget_accessibility_id(outside_widget)));
    assert(!wui_tk_accessibility_tree_find(&tree, wui_tk_widget_accessibility_id(input_widget)));
    assert(wui_tk_accessibility_tree_find(&tree, wui_tk_widget_accessibility_id(inside_widget)));
    wui_tk_accessibility_tree_destroy(&tree);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(root_widget);
}

typedef struct synthetic_document {
    char *bytes;
    size_t length;
    size_t line_length;
    size_t reads;
    size_t bytes_read;
} synthetic_document;

static size_t document_length(void *instance) {
    return ((synthetic_document *)instance)->length;
}

static size_t document_read(
    void *instance,
    size_t offset,
    char *out,
    size_t capacity) {
    synthetic_document *document = (synthetic_document *)instance;
    if (offset >= document->length) {
        return 0u;
    }
    size_t count = document->length - offset;
    if (count > capacity) {
        count = capacity;
    }
    memcpy(out, document->bytes + offset, count);
    document->reads++;
    document->bytes_read += count;
    return count;
}

static void overlay_tree_and_modal_scope(void) {
    wui_tk_button outside = {0}, inside = {0};
    wui_tk_widget overlay = {0};
    wui_tk_surface surface = {0};
    wui_tk_button_init(&outside);
    wui_tk_button_init(&inside);
    wui_tk_widget *outside_widget = wui_tk_button_widget(&outside);
    wui_tk_widget *inside_widget = wui_tk_button_widget(&inside);
    wui_tk_widget_init(&overlay, NULL, NULL);
    assert(wui_tk_widget_add_child(&overlay, inside_widget));
    assert(wui_tk_surface_set_root(&surface, outside_widget));
    assert(wui_tk_surface_add_overlay(&surface, &overlay));

    int calls = 0;
    wui_tk_widget_set_action_handler(outside_widget, activated, &calls);
    wui_tk_widget_set_action_handler(inside_widget, activated, &calls);
    wui_tk_accessibility_action_request request = {
        .node_id = wui_tk_widget_accessibility_id(outside_widget),
        .action = WUI_TK_ACCESSIBILITY_ACTION_INVOKE,
    };

    wui_tk_accessibility_tree tree = {0};
    assert(wui_tk_accessibility_tree_build_surface(&surface, &tree));
    assert(wui_tk_accessibility_tree_find(&tree, wui_tk_widget_accessibility_id(outside_widget)));
    assert(wui_tk_accessibility_tree_find(&tree, wui_tk_widget_accessibility_id(inside_widget)));
    size_t roots = 0u;
    for (size_t i = 0u; i < tree.count; i++) {
        const wui_tk_accessibility_node *node = &tree.nodes[i];
        if (!node->parent_id) {
            roots++;
        } else {
            assert(wui_tk_accessibility_tree_find(&tree, node->parent_id));
        }
    }
    assert(roots == 1u);
    assert(wui_tk_accessibility_dispatch_surface_action(&surface, &request));
    assert(calls == 1);
    wui_tk_accessibility_tree_destroy(&tree);

    wui_tk_widget_set_modal(&overlay, true);
    assert(wui_tk_surface_has_modal(&surface));
    assert(wui_tk_accessibility_tree_build_surface(&surface, &tree));
    assert(!wui_tk_accessibility_tree_find(&tree, wui_tk_widget_accessibility_id(outside_widget)));
    assert(wui_tk_accessibility_tree_find(&tree, wui_tk_widget_accessibility_id(inside_widget)));
    assert(!wui_tk_accessibility_dispatch_surface_action(&surface, &request));
    request.node_id = wui_tk_widget_accessibility_id(inside_widget);
    assert(wui_tk_accessibility_dispatch_surface_action(&surface, &request));
    assert(calls == 2);
    wui_tk_accessibility_tree_destroy(&tree);

    assert(wui_tk_surface_remove_overlay(&surface, &overlay));
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&overlay);
    wui_tk_widget_destroy(outside_widget);
}

static void document_make(synthetic_document *document, size_t lines) {
    char line[64];
    int width = snprintf(line, sizeof(line), "%08zu abcdefghijklmnopqrstuv\n", (size_t)0);
    assert(width > 0);
    document->line_length = (size_t)width;
    document->length = (size_t)width * lines;
    document->bytes = (char *)malloc(document->length + 1u);
    assert(document->bytes);
    for (size_t i = 0u; i < lines; i++) {
        snprintf(document->bytes + i * (size_t)width, (size_t)width + 1u,
                 "%08zu abcdefghijklmnopqrstuv\n", i);
    }
    document->bytes[document->length] = '\0';
}

static double elapsed_ms(struct timespec *start) {
    struct timespec end;
    clock_gettime(CLOCK_MONOTONIC, &end);
    return (double)(end.tv_sec - start->tv_sec) * 1000.0 +
           (double)(end.tv_nsec - start->tv_nsec) / 1000000.0;
}

static void large_document_ranges(void) {
    synthetic_document document = {0};
    document_make(&document, 100000u);
    size_t viewport = document.line_length * 50u;
    assert(viewport * 100u < document.length);
    wui_tk_accessibility_text_provider provider = {
        .instance = &document,
        .length = document_length,
        .read = document_read,
    };

    wui_tk_accessibility_tree before = {0};
    struct timespec start;
    clock_gettime(CLOCK_MONOTONIC, &start);
    for (int i = 0; i < 20; i++) {
        wui_tk_accessibility_node_spec whole = {
            .id = 1u,
            .role = WUI_TK_ACCESSIBILITY_ROLE_TERMINAL,
            .value = document.bytes,
        };
        wui_tk_accessibility_tree tree = {0};
        assert(wui_tk_accessibility_tree_add(&tree, &whole));
        assert(wui_tk_accessibility_tree_find(&tree, 1u)->value);
        wui_tk_accessibility_tree_destroy(&tree);
    }
    double whole_ms = elapsed_ms(&start);

    clock_gettime(CLOCK_MONOTONIC, &start);
    wui_tk_accessibility_node_spec spec = {
        .id = 1u,
        .role = WUI_TK_ACCESSIBILITY_ROLE_TERMINAL,
        .text = &provider,
        .text_offset = 0u,
        .text_length = viewport,
        .text_direction = WUI_TK_ACCESSIBILITY_TEXT_DIRECTION_RIGHT_TO_LEFT,
    };
    assert(wui_tk_accessibility_tree_add(&before, &spec));
    const wui_tk_accessibility_node *node = wui_tk_accessibility_tree_find(&before, 1u);
    assert(node->text == &provider && !node->value);
    assert(node->text_direction == WUI_TK_ACCESSIBILITY_TEXT_DIRECTION_RIGHT_TO_LEFT);
    assert(!node->caret_offset && !node->selection_start && !node->selection_end);
    assert(wui_tk_accessibility_node_text_length(node) == viewport);
    assert(document.reads == 0u);
    double add_ms = elapsed_ms(&start);

    wui_tk_accessibility_tree after = {0};
    spec.text_offset = document.line_length;
    spec.caret_offset = viewport - 3u;
    spec.selection_start = 5u;
    spec.selection_end = 9u;
    assert(wui_tk_accessibility_tree_add(&after, &spec));
    assert(document.reads == 0u);
    node = wui_tk_accessibility_tree_find(&after, 1u);
    assert(node->caret_offset == viewport - 3u);
    assert(node->selection_start == 5u && node->selection_end == 9u);

    clock_gettime(CLOCK_MONOTONIC, &start);
    wui_tk_accessibility_publish_set published = {0};
    for (int i = 0; i < 20; i++) {
        assert(wui_tk_accessibility_publish_set_build(&before, &after, &published));
        assert(published.count == 1u);
        assert(wui_tk_accessibility_publish_set_has(&published, 1u));
    }
    double publish_ms = elapsed_ms(&start) / 20.0;
    assert(document.reads == 0u);

    node = wui_tk_accessibility_tree_find(&after, 1u);
    char *text = (char *)malloc(viewport + 1u);
    assert(text);
    size_t read = wui_tk_accessibility_node_text_read(node, 0u, text, viewport);
    text[read] = '\0';
    assert(read == viewport);
    assert(document.reads == 1u && document.bytes_read == viewport);
    assert(document.bytes_read * 100u < document.length);
    assert(text[0] >= '0' && text[0] <= '9');

    wui_tk_accessibility_tree copy = {0};
    wui_tk_accessibility_node_spec whole = {
        .id = 1u, .role = WUI_TK_ACCESSIBILITY_ROLE_TERMINAL, .value = document.bytes,
    };
    assert(wui_tk_accessibility_tree_add(&copy, &whole));
    assert(strlen(wui_tk_accessibility_tree_find(&copy, 1u)->value) == document.length);

    printf("large document: 100000 lines, %zu bytes, viewport %zu bytes, "
           "range add %.3f ms, publish set %.3f ms, whole value copy %.3f ms, "
           "text read %zu bytes\n",
           document.length, viewport, add_ms, publish_ms, whole_ms / 20.0,
           document.bytes_read);

    free(text);
    wui_tk_accessibility_tree_destroy(&copy);
    wui_tk_accessibility_publish_set_destroy(&published);
    wui_tk_accessibility_tree_destroy(&after);
    wui_tk_accessibility_tree_destroy(&before);
    free(document.bytes);
}

static void text_version_marks_the_node_changed_test(void) {
    static const char document[] = "one\ntwo\n";
    wui_tk_accessibility_text_provider provider = {
        .instance = (void *)document,
    };
    wui_tk_accessibility_node_spec spec = {
        .id = 1u,
        .role = WUI_TK_ACCESSIBILITY_ROLE_TERMINAL,
        .text = &provider,
        .text_offset = 0u,
        .text_length = sizeof(document) - 1u,
        .text_version = 7u,
    };
    wui_tk_accessibility_tree before = {0};
    wui_tk_accessibility_tree same = {0};
    wui_tk_accessibility_tree changed = {0};
    assert(wui_tk_accessibility_tree_add(&before, &spec));
    assert(wui_tk_accessibility_tree_add(&same, &spec));
    spec.text_version = 8u;
    assert(wui_tk_accessibility_tree_add(&changed, &spec));

    wui_tk_accessibility_publish_set published = {0};
    assert(wui_tk_accessibility_publish_set_build(&before, &same, &published));
    assert(published.count == 0u);
    wui_tk_accessibility_publish_set_destroy(&published);

    assert(wui_tk_accessibility_publish_set_build(&before, &changed, &published));
    assert(published.count == 1u && wui_tk_accessibility_publish_set_has(&published, 1u));

    wui_tk_accessibility_publish_set_destroy(&published);
    wui_tk_accessibility_tree_destroy(&changed);
    wui_tk_accessibility_tree_destroy(&same);
    wui_tk_accessibility_tree_destroy(&before);
}

int main(void) {
    tree_ids_and_reuse();
    text_copy_and_password();
    rebuild_keeps_text();
    live_actions_and_modal_scope();
    overlay_tree_and_modal_scope();
    large_document_ranges();
    text_version_marks_the_node_changed_test();
    wui_tk_ui_shutdown();
    puts("PASS: accessibility tree and actions");
    return 0;
}
