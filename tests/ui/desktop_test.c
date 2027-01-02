#define _POSIX_C_SOURCE 200809L
#include "wui_tk/desktop.h"
#include "wui_tk/css.h"
#include "../common/temp_path.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void check_read_error(const char *path, const char *bad) {
    FILE *file = fopen(path, "w");
    assert(file && fputs(bad, file) >= 0 && fclose(file) == 0);
    wui_tk_desktop_theme old = {.light = true, .palette = wui_tk_palette_preset(WUI_TK_THEME_LIGHT)};
    wui_tk_desktop_theme theme = old;
    assert(wui_tk_desktop_theme_load(&theme) == WUI_TK_ERR_VALIDATION);
    assert(memcmp(&theme, &old, sizeof(old)) == 0);
}

int main(void) {
    char home[4096], path[4150];
    assert(wui_tk_test_temp_dir(home, sizeof(home), "desktop-XXXXXX"));
    assert(setenv("XDG_CONFIG_HOME", home, 1) == 0);
    snprintf(path, sizeof(path), "%s/wui_tk/desktop.css", home);
    wui_tk_desktop_theme theme = {
        .palette = wui_tk_palette_preset(WUI_TK_THEME_LIGHT),
        .accent_fg = wui_tk_rgb(4, 5, 6),
        .surface_active = wui_tk_rgb(18, 19, 20),
        .selection_bg = wui_tk_rgb(11, 12, 13),
        .light = true,
    };
    theme.palette.accent_soft = wui_tk_rgba(3, 7, 9, 60);
    wui_tk_desktop_theme copy = {0};
    assert(wui_tk_desktop_theme_load(NULL) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_desktop_theme_publish(NULL) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_desktop_theme_load(&copy) == WUI_TK_ERR_NOT_FOUND);
    assert(wui_tk_desktop_theme_publish(&theme) == WUI_TK_OK);
    assert(wui_tk_desktop_theme_load(&copy) == WUI_TK_OK);
    assert(!memcmp(&copy, &theme, sizeof(copy)));
    struct stat before, after;
    assert(stat(path, &before) == 0 && (before.st_mode & 077) == 0);
    assert(wui_tk_desktop_theme_publish(&theme) == WUI_TK_OK);
    assert(stat(path, &after) == 0 && after.st_ino == before.st_ino);

    FILE *file = fopen(path, "r");
    char css[8192];
    assert(file && before.st_size > 0 && (size_t)before.st_size < sizeof(css));
    size_t len = fread(css, 1, sizeof(css) - 1u, file);
    assert(fclose(file) == 0 && len == (size_t)before.st_size);
    css[len] = '\0';
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, wui_tk_cstr(css)) == WUI_TK_OK);
    wui_tk_css_sheet_destroy(&sheet);
    /* Different toolkit versions can emit the same slots with different indentation. */
    char *indent = strstr(css, "  --bg:");
    assert(indent);
    *indent = '\t';
    file = fopen(path, "w");
    assert(file && fputs(css, file) >= 0 && fclose(file) == 0);
    assert(wui_tk_desktop_theme_load(&copy) == WUI_TK_OK);
    assert(!memcmp(&copy, &theme, sizeof(copy)));
    check_read_error(path, ":root { --accent: #ffffff; }\n");
    assert(css[len - 2u] == '}');
    css[len - 2u] = '\0';
    check_read_error(path, css);
    css[len - 2u] = '}';
    char *accent = strstr(css, "--accent:");
    assert(accent);
    char *hash = strchr(accent, '#');
    assert(hash);
    *hash = '?';
    check_read_error(path, css);
    css[sizeof(css) - 1u] = '\0';
    memset(css, 'a', sizeof(css) - 1u);
    check_read_error(path, css);

    theme.light = false;
    theme.palette = wui_tk_palette_preset(WUI_TK_THEME_MIDNIGHT);
    assert(wui_tk_desktop_theme_publish(&theme) == WUI_TK_OK);
    assert(wui_tk_desktop_theme_load(&copy) == WUI_TK_OK);
    assert(!memcmp(&copy, &theme, sizeof(copy)));
    assert(unlink(path) == 0);
    assert(mkdir(path, 0700) == 0);
    assert(wui_tk_desktop_theme_publish(&theme) == WUI_TK_ERR_IO);
    assert(rmdir(path) == 0);
    snprintf(path, sizeof(path), "%s/wui_tk", home);
    assert(rmdir(path) == 0 && rmdir(home) == 0);
    return 0;
}
