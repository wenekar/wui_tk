#define _POSIX_C_SOURCE 200809L

#include "wui_tk/arena.h"
#include "wui_tk/css.h"
#include "wui_tk/look.h"
#include "wui_tk/str.h"
#include "../common/temp_path.h"

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_listener_calls = 0;

static void on_look_changed(void *userdata) {
    (void)userdata;
    g_listener_calls++;
}

static void write_file_str(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    assert(f != NULL);
    assert(fputs(text, f) >= 0);
    assert(fclose(f) == 0);
}

static void catalog_load_preview_commit_and_rescan_test(void) {
    char dir[PATH_MAX];
    assert(wui_tk_test_temp_dir(dir, sizeof(dir), "wui_tk_look_cat_XXXXXX"));

    char css_a[PATH_MAX + 32], theme_a[PATH_MAX + 32], css_b[PATH_MAX + 32], theme_b[PATH_MAX + 32];
    snprintf(css_a, sizeof(css_a), "%s/ocean.css", dir);
    snprintf(theme_a, sizeof(theme_a), "%s/ocean.theme", dir);
    snprintf(css_b, sizeof(css_b), "%s/sand.css", dir);
    snprintf(theme_b, sizeof(theme_b), "%s/sand.theme", dir);

    write_file_str(
        css_a,
        ":root { --test-accent: #123456; }\n"
        ".catalog-probe { color: var(--test-accent); background: var(--surface); }\n");
    write_file_str(
        theme_a,
        "label = Ocean Breeze\n"
        "polarity = dark\n"
        "[palette]\n"
        "bg = #102030\n");

    write_file_str(
        css_b,
        ".catalog-probe { color: #abcdef; }\n");
    write_file_str(
        theme_b,
        "label = Warm Sand\n"
        "polarity = light\n"
        "[palette]\n"
        "bg = #f4ecd8\n");

    wui_tk_look look = {0};
    wui_tk_app_identity id = { .id = "wui_tk_catalog_test" };
    assert(wui_tk_look_init_catalog(&look, WUI_TK_LIT(""), NULL) == WUI_TK_OK);
    wui_tk_look_set_identity(&look, &id);
    wui_tk_look_set_dev_themes_dir(&look, wui_tk_cstr(dir));
    g_listener_calls = 0;
    wui_tk_look_set_listener(&look, on_look_changed, NULL);

    size_t n = wui_tk_look_rescan(&look);
    assert(n >= 2u);

    size_t ocean_idx = SIZE_MAX;
    size_t sand_idx = SIZE_MAX;
    for (size_t i = 0u; i < n; i++) {
        wui_tk_look_theme t = {0};
        assert(wui_tk_look_theme_at(&look, i, &t));
        if (wui_tk_str_eq(t.name, WUI_TK_LIT("ocean"))) {
            ocean_idx = i;
            assert(wui_tk_str_eq(t.label, WUI_TK_LIT("Ocean Breeze")));
            assert(t.polarity == WUI_TK_POLARITY_DARK);
        } else if (wui_tk_str_eq(t.name, WUI_TK_LIT("sand"))) {
            sand_idx = i;
            assert(wui_tk_str_eq(t.label, WUI_TK_LIT("Warm Sand")));
            assert(t.polarity == WUI_TK_POLARITY_LIGHT);
        }
    }
    assert(ocean_idx != SIZE_MAX && sand_idx != SIZE_MAX);

    assert(wui_tk_look_apply_name(&look, WUI_TK_LIT("ocean")) == WUI_TK_OK);
    assert(g_listener_calls == 1);
    assert(wui_tk_look_is_committed(&look, ocean_idx));
    assert(!wui_tk_look_is_committed(&look, sand_idx));
    assert(wui_tk_str_eq(wui_tk_look_committed_name(&look), WUI_TK_LIT("ocean")));

    const char *bg = wui_tk_look_theme_value(&look, "palette", "bg");
    assert(bg != NULL && strcmp(bg, "#102030") == 0);
    assert(wui_tk_look_theme_value(&look, "palette", "missing") == NULL);

    const wui_tk_css_sheet *sh = wui_tk_look_sheet(&look);
    assert(sh != NULL);
    assert(!wui_tk_css_sheet_has_defaults(sh));

    wui_tk_css_sheet merged = {0};
    wui_tk_css_init_default(&merged);
    assert(wui_tk_css_sheet_append(&merged, sh) == WUI_TK_OK);
    wui_tk_css_style st = {0};
    wui_tk_css_style_resolve(&merged, WUI_TK_LIT("catalog-probe"), (wui_tk_str){0}, (wui_tk_str){0}, 0u, &st);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u);
    assert((wui_tk_color_to_argb32(st.text_color) & 0xFFFFFFu) == 0x123456u);
    assert((st.has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u);
    wui_tk_css_sheet_clear(&merged);

    /* Preview sand, then cancel -> restores ocean. */
    assert(wui_tk_look_preview(&look, sand_idx));
    assert(wui_tk_look_previewed(&look) == (int32_t)sand_idx);
    assert(wui_tk_look_is_committed(&look, ocean_idx));
    const char *sand_bg = wui_tk_look_theme_value(&look, "palette", "bg");
    assert(sand_bg != NULL && strcmp(sand_bg, "#f4ecd8") == 0);

    wui_tk_look_cancel(&look);
    assert(wui_tk_look_previewed(&look) == -1);
    bg = wui_tk_look_theme_value(&look, "palette", "bg");
    assert(bg != NULL && strcmp(bg, "#102030") == 0);

    /* Preview sand, then commit -> sand becomes committed. */
    assert(wui_tk_look_preview(&look, sand_idx));
    wui_tk_look_commit(&look);
    assert(wui_tk_look_previewed(&look) == -1);
    assert(wui_tk_look_is_committed(&look, sand_idx));

#ifdef WUI_TK_ENABLE_JSON
    wui_tk_arena scratch = {0};
    wui_tk_str exported = wui_tk_look_export_json(&look, &scratch);
    assert(exported.data != NULL && exported.len > 0u);
    assert(strstr(exported.data, "\"committed\":\"sand\"") != NULL);
    assert(strstr(exported.data, "\"preview_index\":-1") != NULL);
    assert(strstr(exported.data, "\"palette\":{") != NULL);
    wui_tk_arena_destroy(&scratch);
#endif

    wui_tk_look_destroy(&look);
    wui_tk_css_shutdown();

    (void)unlink(css_a);
    (void)unlink(theme_a);
    (void)unlink(css_b);
    (void)unlink(theme_b);
    (void)rmdir(dir);
}

int main(void) {
    catalog_load_preview_commit_and_rescan_test();
    return 0;
}
