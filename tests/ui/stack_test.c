#include "wui_tk/audit.h"
#include "wui_tk/css.h"
#include "wui_tk/icons.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

struct stack_probe {
    wui_tk_widget widget;
    wui_tk_vec2i preferred;
    int destroys;
};

static wui_tk_vec2i probe_measure(const wui_tk_widget *widget, wui_tk_constraints constraints) {
    const struct stack_probe *probe = (const struct stack_probe *)widget->userdata;
    return wui_tk_constraints_clamp(constraints, probe->preferred);
}

static void probe_destroy(wui_tk_widget *widget) {
    struct stack_probe *probe = (struct stack_probe *)widget->userdata;
    probe->destroys++;
}

static const wui_tk_widget_ops PROBE_OPS = {
    .name = "stack-probe",
    .measure = probe_measure,
    .destroy = probe_destroy,
};

static void probe_init(struct stack_probe *probe, wui_tk_vec2i preferred) {
    *probe = (struct stack_probe){ .preferred = preferred };
    wui_tk_widget_init(&probe->widget, &PROBE_OPS, probe);
}

static void stack_null_parent_and_kind_test(void) {
    wui_tk_widget *stack = wui_tk_stack_new(NULL);
    assert(stack != NULL);
    assert(stack->parent == NULL);
    assert(stack->ops != NULL);
    assert(stack->ops->name != NULL && strcmp(stack->ops->name, "box") == 0);
    assert(wui_tk_debug_find(stack, "box") == stack);
    assert(wui_tk_widget_child_count(stack) == 0u);
    assert(!wui_tk_widget_is_destroyed(stack));

    struct stack_probe child = {0};
    probe_init(&child, wui_tk_vec2i_make(24, 12));
    assert(wui_tk_widget_add_child(stack, &child.widget));
    assert(wui_tk_widget_child_count(stack) == 1u);

    wui_tk_widget_destroy(stack);
    assert(child.destroys == 1);
}

static void stack_parent_ownership_and_rejection_test(void) {
    wui_tk_widget *parent = wui_tk_column_new(NULL);
    assert(parent != NULL);

    wui_tk_widget *owned_stack = wui_tk_stack_new(parent);
    assert(owned_stack != NULL);
    assert(owned_stack->parent == parent);
    assert(wui_tk_widget_child_count(parent) == 1u);
    assert(wui_tk_widget_child_at(parent, 0u) == owned_stack);

    struct stack_probe owned_probe = {0};
    probe_init(&owned_probe, wui_tk_vec2i_make(10, 10));
    assert(wui_tk_widget_add_child(owned_stack, &owned_probe.widget));

    wui_tk_widget *detached_stack = wui_tk_stack_new(parent);
    assert(detached_stack != NULL);
    assert(wui_tk_widget_child_count(parent) == 2u);
    struct stack_probe detached_probe = {0};
    probe_init(&detached_probe, wui_tk_vec2i_make(10, 10));
    assert(wui_tk_widget_add_child(detached_stack, &detached_probe.widget));

    /* Removing a constructor-owned child transfers ownership back to the caller. */
    assert(wui_tk_widget_remove_child(parent, detached_stack));
    assert(detached_stack->parent == NULL);
    assert(wui_tk_widget_child_count(parent) == 1u);

    wui_tk_widget_destroy(parent);
    assert(owned_probe.destroys == 1);
    assert(detached_probe.destroys == 0);

    wui_tk_widget_destroy(detached_stack);
    assert(detached_probe.destroys == 1);

    /* A parent at its child limit rejects new stack children and returns NULL. */
    static const wui_tk_widget_ops LIMITED_OPS = {
        .name = "limited",
        .child_limit = 1u,
    };
    wui_tk_widget limited = {0};
    wui_tk_widget_init(&limited, &LIMITED_OPS, NULL);
    wui_tk_widget *first = wui_tk_stack_new(&limited);
    assert(first != NULL);
    assert(wui_tk_stack_new(&limited) == NULL);
    assert(wui_tk_widget_child_count(&limited) == 1u);
    wui_tk_widget_destroy(&limited);
}

static void stack_overlap_layout_test(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".stack { padding: 6px 4px; flex-direction: column; }"
        ".lower { width: 80px; height: 40px; }"
        ".upper { width: 30px; height: 20px; }")) == WUI_TK_OK);

    wui_tk_widget *stack = wui_tk_stack_new(NULL);
    assert(stack != NULL);
    assert(wui_tk_widget_set_class(stack, "stack") == WUI_TK_OK);

    struct stack_probe lower = {0}, upper = {0};
    probe_init(&lower, wui_tk_vec2i_make(80, 40));
    probe_init(&upper, wui_tk_vec2i_make(30, 20));
    assert(wui_tk_widget_set_class(&lower.widget, "lower") == WUI_TK_OK);
    assert(wui_tk_widget_set_class(&upper.widget, "upper") == WUI_TK_OK);
    assert(wui_tk_widget_add_children(
        stack, (wui_tk_widget *[]){ &lower.widget, &upper.widget }, 2u));

    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_sheet(&surface, &sheet);
    assert(wui_tk_surface_set_root(&surface, stack));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(200, 120));

    wui_tk_vec2i natural = wui_tk_widget_measure(
        stack, (wui_tk_constraints){ .max = { .x = 400, .y = 400 } });
    assert(wui_tk_vec2i_eq(natural, wui_tk_vec2i_make(88, 52)));

    /* Stack children share the content origin instead of stacking sequentially. */
    assert(wui_tk_rect2i_eq(lower.widget.bounds, wui_tk_rect2i_make(4, 6, 80, 40)));
    assert(wui_tk_rect2i_eq(upper.widget.bounds, wui_tk_rect2i_make(4, 6, 30, 20)));

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(stack);
    wui_tk_css_sheet_clear(&sheet);
}

static uint32_t decode_utf8_3byte_pua(const char *s) {
    assert(s != NULL);
    assert(s[0] != '\0');
    assert(strlen(s) == 3u);
    const unsigned char b0 = (unsigned char)s[0];
    const unsigned char b1 = (unsigned char)s[1];
    const unsigned char b2 = (unsigned char)s[2];
    assert((b0 & 0xF0u) == 0xE0u);
    assert((b1 & 0xC0u) == 0x80u);
    assert((b2 & 0xC0u) == 0x80u);
    return ((uint32_t)(b0 & 0x0Fu) << 12) |
           ((uint32_t)(b1 & 0x3Fu) << 6) |
           (uint32_t)(b2 & 0x3Fu);
}

static void stack_sizing_and_justify_test(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".stack-pad { padding: 4px 6px; }"
        ".sized { width: 120px; height: 50px; }"
        ".clamped { min-width: 90px; max-height: 24px; }"
        ".j-end-a-center { justify-content: end; align-items: center; }"
        ".j-center-a-end { justify-content: center; align-items: end; }"
        ".j-start-a-stretch { justify-content: start; align-items: stretch; }"
        ".a-center-only { align-items: center; }")) == WUI_TK_OK);

    /* Explicit CSS width/height and min/max bounds govern stack natural measure. */
    wui_tk_widget *stack = wui_tk_stack_new(NULL);
    assert(stack != NULL);
    assert(wui_tk_widget_set_class(stack, "stack-pad") == WUI_TK_OK);

    struct stack_probe a = {0}, b = {0};
    probe_init(&a, wui_tk_vec2i_make(10, 10));
    probe_init(&b, wui_tk_vec2i_make(40, 60));
    assert(wui_tk_widget_set_class(&a.widget, "sized") == WUI_TK_OK);
    assert(wui_tk_widget_set_class(&b.widget, "clamped") == WUI_TK_OK);
    assert(wui_tk_widget_add_children(
        stack, (wui_tk_widget *[]){ &a.widget, &b.widget }, 2u));

    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_sheet(&surface, &sheet);
    assert(wui_tk_surface_set_root(&surface, stack));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(200, 100));

    wui_tk_vec2i natural = wui_tk_widget_measure(
        stack, (wui_tk_constraints){ .max = { .x = 400, .y = 400 } });
    /* max(120, 90) + 12 = 132; max(50, 24) + 8 = 58 */
    assert(wui_tk_vec2i_eq(natural, wui_tk_vec2i_make(132, 58)));

    /* Independent justify-content (X) and align-items (Y) placement. */
    assert(wui_tk_widget_set_class(stack, "j-end-a-center") == WUI_TK_OK);
    wui_tk_surface_prepare(&surface);
    assert(wui_tk_rect2i_eq(a.widget.bounds, wui_tk_rect2i_make(80, 25, 120, 50)));
    assert(wui_tk_rect2i_eq(b.widget.bounds, wui_tk_rect2i_make(110, 38, 90, 24)));

    assert(wui_tk_widget_set_class(stack, "j-center-a-end") == WUI_TK_OK);
    wui_tk_surface_prepare(&surface);
    assert(wui_tk_rect2i_eq(a.widget.bounds, wui_tk_rect2i_make(40, 50, 120, 50)));
    assert(wui_tk_rect2i_eq(b.widget.bounds, wui_tk_rect2i_make(55, 76, 90, 24)));

    struct stack_probe c = {0};
    probe_init(&c, wui_tk_vec2i_make(30, 20));
    assert(wui_tk_widget_add_child(stack, &c.widget));
    assert(wui_tk_widget_set_class(stack, "j-start-a-stretch") == WUI_TK_OK);
    wui_tk_surface_prepare(&surface);
    assert(wui_tk_rect2i_eq(c.widget.bounds, wui_tk_rect2i_make(0, 0, 30, 100)));

    /* Unset justify-content preserves align-items centering on both axes. */
    assert(wui_tk_widget_set_class(stack, "a-center-only") == WUI_TK_OK);
    wui_tk_surface_prepare(&surface);
    assert(wui_tk_rect2i_eq(c.widget.bounds, wui_tk_rect2i_make(85, 40, 30, 20)));

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(stack);
    wui_tk_css_sheet_clear(&sheet);
}

static void lucide_welcome_icons_test(void) {
    static const char *const icons[16] = {
        WUI_TK_ICON_BOOK_OPEN,
        WUI_TK_ICON_CIRCLE,
        WUI_TK_ICON_CIRCLE_HELP,
        WUI_TK_ICON_CIRCLE_PLAY,
        WUI_TK_ICON_CLOCK_4,
        WUI_TK_ICON_EXTERNAL_LINK,
        WUI_TK_ICON_FILE_PLUS,
        WUI_TK_ICON_GRADUATION_CAP,
        WUI_TK_ICON_GRIP_VERTICAL,
        WUI_TK_ICON_HOME,
        WUI_TK_ICON_LAYERS_2,
        WUI_TK_ICON_MONITOR_PLAY,
        WUI_TK_ICON_PIN,
        WUI_TK_ICON_PIN_OFF,
        WUI_TK_ICON_STAR,
        WUI_TK_ICON_WAND,
    };

    uint32_t codepoints[16] = {0};
    for (size_t i = 0u; i < 16u; i++) {
        codepoints[i] = decode_utf8_3byte_pua(icons[i]);
        assert(wui_tk_icon_is_pua(codepoints[i]));
        for (size_t j = 0u; j < i; j++) {
            assert(codepoints[i] != codepoints[j]);
        }
    }
    assert(decode_utf8_3byte_pua(WUI_TK_ICON_CIRCLE) == 0xE076u);
    assert(decode_utf8_3byte_pua(WUI_TK_ICON_GRIP_VERTICAL) == 0xE0EBu);
}

int main(void) {
    stack_null_parent_and_kind_test();
    stack_parent_ownership_and_rejection_test();
    stack_overlap_layout_test();
    stack_sizing_and_justify_test();
    lucide_welcome_icons_test();
    wui_tk_ui_shutdown();
    return 0;
}
