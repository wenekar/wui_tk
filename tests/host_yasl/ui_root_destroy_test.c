/* Regression tests for destroying a YASL UI root while overlays are mounted. */

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>

#include "wui_tk/host_yasl.h"
#include "wui_tk/host_yasl_testing.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

struct window_content {
    wui_tk_widget *root;
    wui_tk_scrollview *scroll;
    wui_tk_tab_preview *preview;
    wui_tk_cmd_palette *palette;
    int destroy_calls;
};

static void content_destroy(wui_tk_yasl_window *w)
{
    struct window_content *c = wui_tk_yasl_ui_content(w);
    assert(c != NULL);
    c->destroy_calls++;

    wui_tk_widget *scroll_w = wui_tk_scrollview_widget(c->scroll);
    wui_tk_widget *preview_w = wui_tk_tab_preview_widget(c->preview);
    wui_tk_widget *palette_w = wui_tk_cmd_palette_widget(c->palette);

    assert(!wui_tk_widget_is_destroyed(c->root));
    assert(c->root->parent == NULL);
    assert(wui_tk_widget_surface(c->root) == NULL);

    /* Removing the heap-owned child inside spec.destroy() catches use-after-free
     * or premature recursive destruction by wui_tk_yasl_ui_root_destroy(). */
    assert(!wui_tk_widget_is_destroyed(scroll_w));
    assert(wui_tk_widget_remove_child(c->root, scroll_w));
    wui_tk_widget_destroy(scroll_w);

    assert(!wui_tk_widget_is_destroyed(preview_w));
    assert(wui_tk_widget_surface(preview_w) == NULL);
    wui_tk_widget_destroy(preview_w);

    assert(!wui_tk_widget_is_destroyed(palette_w));
    assert(wui_tk_widget_surface(palette_w) == NULL);
    wui_tk_widget_destroy(palette_w);

    wui_tk_widget_destroy(c->root);
}

static void destroy_with_overlays_in_spec_destroy_test(bool open_modal_palette)
{
    static const wui_tk_yasl_config config = { .size = { .x = 640, .y = 400 } };
    static const wui_tk_palette_cmd cmds[] = {
        { .label = "New Tab", .shortcut = "Ctrl+T", .action = 1 },
        { .label = "Close Tab", .shortcut = "Ctrl+W", .action = 2 },
    };

    wui_tk_yasl_host host = {0};
    wui_tk_yasl_host_init(&host, NULL, &config, NULL);
    wui_tk_yasl_window *w = wui_tk_yasl_window_create(&host, &(wui_tk_yasl_open_spec){0});
    assert(w != NULL);

    struct window_content content = {0};
    content.root = wui_tk_column_new(NULL);
    assert(content.root != NULL);
    content.scroll = wui_tk_scrollview_new(content.root);
    assert(content.scroll != NULL);
    content.preview = wui_tk_tab_preview_new(NULL);
    assert(content.preview != NULL);
    content.palette = wui_tk_cmd_palette_new(NULL);
    assert(content.palette != NULL);

    assert(wui_tk_yasl_ui_mount(w, &(wui_tk_yasl_ui_spec){
        .name = "overlay-teardown-test",
        .root = content.root,
        .destroy = content_destroy,
        .content = &content,
    }));

    wui_tk_surface *screen = wui_tk_yasl_ui_surface(w);
    assert(screen != NULL);
    wui_tk_surface_resize(screen, wui_tk_vec2i_make(640, 400));
    assert(wui_tk_surface_add_overlay(screen, wui_tk_tab_preview_widget(content.preview)));
    assert(wui_tk_surface_add_overlay(screen, wui_tk_cmd_palette_widget(content.palette)));
    if (open_modal_palette) {
        assert(wui_tk_cmd_palette_open(content.palette, cmds, 2));
    }
    wui_tk_surface_prepare(screen);
    assert(content.root->parent == wui_tk_yasl_ui_root(w));
    assert(wui_tk_surface_overlay_count(screen) == 2u);

    wui_tk_yasl_window_destroy(w);
    assert(content.destroy_calls == 1);
    wui_tk_yasl_host_test_cleanup(&host);
}

static void destroy_with_overlays_released_after_window_test(void)
{
    static const wui_tk_yasl_config config = { .size = { .x = 480, .y = 320 } };

    wui_tk_yasl_host host = {0};
    wui_tk_yasl_host_init(&host, NULL, &config, NULL);
    wui_tk_yasl_window *w = wui_tk_yasl_window_create(&host, &(wui_tk_yasl_open_spec){0});
    assert(w != NULL);

    wui_tk_widget *content_root = wui_tk_column_new(NULL);
    assert(content_root != NULL);
    wui_tk_scrollview *scroll = wui_tk_scrollview_new(content_root);
    assert(scroll != NULL);
    wui_tk_widget *overlay = wui_tk_column_new(NULL);
    assert(overlay != NULL);

    assert(wui_tk_yasl_ui_mount(w, &(wui_tk_yasl_ui_spec){
        .name = "overlay-after-destroy-test",
        .root = content_root,
    }));

    wui_tk_surface *screen = wui_tk_yasl_ui_surface(w);
    assert(screen != NULL);
    wui_tk_surface_resize(screen, wui_tk_vec2i_make(480, 320));
    assert(wui_tk_surface_add_overlay(screen, overlay));
    wui_tk_surface_prepare(screen);
    assert(content_root->parent == wui_tk_yasl_ui_root(w));

    wui_tk_yasl_window_destroy(w);

    wui_tk_widget *scroll_w = wui_tk_scrollview_widget(scroll);
    assert(!wui_tk_widget_is_destroyed(content_root));
    assert(content_root->parent == NULL);
    assert(!wui_tk_widget_is_destroyed(scroll_w));
    assert(wui_tk_widget_remove_child(content_root, scroll_w));
    wui_tk_widget_destroy(scroll_w);
    wui_tk_widget_destroy(content_root);
    assert(!wui_tk_widget_is_destroyed(overlay));
    assert(wui_tk_widget_surface(overlay) == NULL);
    wui_tk_widget_destroy(overlay);

    wui_tk_yasl_host_test_cleanup(&host);
}

static void mount_rejects_attached_content_test(void)
{
    static const wui_tk_yasl_config config = { .size = { .x = 480, .y = 320 } };
    wui_tk_yasl_host host = {0};
    wui_tk_yasl_host_init(&host, NULL, &config, NULL);
    wui_tk_yasl_window *w = wui_tk_yasl_window_create(&host, &(wui_tk_yasl_open_spec){0});
    assert(w);
    wui_tk_surface surface = {0};
    wui_tk_widget *root = wui_tk_column_new(NULL);
    wui_tk_widget *child = wui_tk_column_new(root);
    assert(root && child && wui_tk_surface_set_root(&surface, root));
    assert(!wui_tk_yasl_ui_mount(w, &(wui_tk_yasl_ui_spec){ .root = root }));
    assert(!wui_tk_yasl_ui_mount(w, &(wui_tk_yasl_ui_spec){ .root = child }));
    assert(!wui_tk_yasl_ui_of(w));
    assert(wui_tk_surface_root(&surface) == root && !root->parent);
    assert(wui_tk_widget_surface(root) == &surface && wui_tk_widget_surface(child) == &surface);
    assert(child->parent == root && root->first_child == child);
    wui_tk_surface_destroy(&surface);
    assert(!wui_tk_yasl_ui_mount(w, &(wui_tk_yasl_ui_spec){ .root = child }));
    assert(child->parent == root);
    wui_tk_widget invalid = {0};
    assert(!wui_tk_yasl_ui_mount(w, &(wui_tk_yasl_ui_spec){ .root = &invalid }));
    assert(!wui_tk_yasl_ui_of(w));
    assert(wui_tk_yasl_ui_mount(w, &(wui_tk_yasl_ui_spec){ .root = root }));
    assert(root->parent == wui_tk_yasl_ui_root(w));
    wui_tk_yasl_window_destroy(w);
    wui_tk_widget_destroy(root);
    wui_tk_yasl_host_test_cleanup(&host);
}

int main(void)
{
    mount_rejects_attached_content_test();
    destroy_with_overlays_in_spec_destroy_test(false);
    destroy_with_overlays_in_spec_destroy_test(true);
    destroy_with_overlays_released_after_window_test();
    wui_tk_ui_shutdown();
    return 0;
}
