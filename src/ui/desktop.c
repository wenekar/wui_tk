/* Exchange resolved colors across processes without exposing a desktop's
 * theme format, configuration, or widget selectors to applications. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#  define _POSIX_C_SOURCE 200809L
#endif

#include "wui_tk/desktop.h"
#include "ui/ui_internal.h"
#include "wui_tk/platform.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __linux__
#  include <fcntl.h>
#  include <sys/stat.h>
#  include <unistd.h>
#endif

enum { CSS_CAPACITY = 4096 };

static const struct {
    const char *name;
    size_t offset;
} colors[] = {
#define COLOR(key, field) {"--" key, offsetof(wui_tk_desktop_theme, field)}
    COLOR("bg", palette.background),
    COLOR("surface", palette.surface),
    COLOR("surface-raised", palette.surface_raised),
    COLOR("surface-hover", palette.surface_hover),
    COLOR("surface-active", surface_active),
    COLOR("border", palette.border),
    COLOR("border-strong", palette.border_strong),
    COLOR("field", palette.field),
    COLOR("text", palette.text_primary),
    COLOR("text-secondary", palette.text_secondary),
    COLOR("text-muted", palette.text_muted),
    COLOR("accent", palette.accent),
    COLOR("accent-hover", palette.accent_hover),
    COLOR("accent-soft", palette.accent_soft),
    COLOR("accent-fg", accent_fg),
    COLOR("action", palette.action),
    COLOR("action-hover", palette.action_hover),
    COLOR("action-active", palette.action_active),
    COLOR("success", palette.success),
    COLOR("warning", palette.warning),
    COLOR("danger", palette.danger),
    COLOR("window-close-hover", palette.window_close_hover),
    COLOR("window-close-active", palette.window_close_active),
    COLOR("selection-bg", selection_bg),
#undef COLOR
};

/* Define the core widget roles here so a light palette never inherits
 * dark controls from core.css. Application geometry stays in its own sheet. */
static const char roles[] =
    "  --fg: var(--text); --muted: var(--text-muted); --dim-fg: var(--text-secondary);\n"
    "  --disabled-fg: color-mix(in srgb, var(--text-muted), var(--bg) 25%);\n"
    "  --section-fg: var(--accent); --caret-color: var(--accent);\n"
    "  --control-bg: var(--surface); --control-hover-bg: var(--surface-hover);\n"
    "  --control-active-bg: var(--surface-active); --control-hover-fg: var(--fg);\n"
    "  --control-disabled-bg: var(--surface); --control-disabled-fg: var(--disabled-fg);\n"
    "  --button-hover: var(--surface-hover); --button-active: var(--surface-active);\n"
    "  --button-focus-fg: var(--fg); --selection-fg: var(--fg);\n"
    "  --menu-bg: var(--surface-raised); --menu-hover-bg: var(--surface-hover);\n"
    "  --menu-border: var(--border); --menu-hover-fg: var(--fg); --shortcut-hover-fg: var(--muted);\n"
    "  --tooltip-bg: var(--surface-raised); --tooltip-fg: var(--fg); --tooltip-border: var(--border);\n"
    "  --tab-bg: var(--bg); --tab-fg: var(--dim-fg); --tab-close-fg: var(--dim-fg);\n"
    "  --tab-hover-bg: var(--surface-hover); --tab-hover-fg: var(--fg);\n"
    "  --tab-active-bg: var(--surface); --tab-active-fg: var(--fg);\n"
    "  --scrollbar-thumb: color-mix(in srgb, var(--surface-active), var(--muted) 35%);\n"
    "  --scrollbar-thumb-hover: var(--muted); --scrollbar-thumb-active: var(--accent);\n"
    "  --scrollbar-track-hover: color-mix(in srgb, transparent, var(--fg) 8%);\n"
    "}\n";

static size_t format_css(const wui_tk_desktop_theme *theme, char css[CSS_CAPACITY]) {
    int n = snprintf(css, CSS_CAPACITY, ":root {\n  --wui-light: %d;\n", theme->light);
    if (n < 0 || n >= CSS_CAPACITY) return 0;
    size_t used = (size_t)n;
    for (size_t i = 0; i < sizeof(colors) / sizeof(colors[0]); ++i) {
        wui_tk_color c;
        memcpy(&c, (const char *)theme + colors[i].offset, sizeof(c));
        n = snprintf(css + used, CSS_CAPACITY - used, "  %s: #%02X%02X%02X%02X;\n",
                     colors[i].name, c.r, c.g, c.b, c.a);
        if (n < 0 || (size_t)n >= CSS_CAPACITY - used) return 0;
        used += (size_t)n;
    }
    if (sizeof(roles) > CSS_CAPACITY - used) return 0;
    memcpy(css + used, roles, sizeof(roles));
    return used + sizeof(roles) - 1u;
}

wui_tk_status wui_tk_css_append_desktop_theme(
    wui_tk_css_sheet *sheet, const wui_tk_desktop_theme *theme) {
    if (!sheet || !theme) return WUI_TK_ERR_INVALID_ARG;
    char css[CSS_CAPACITY];
    size_t len = format_css(theme, css);
    return len ? wui_tk_css_parse(sheet, wui_tk_str_from(css, len)) : WUI_TK_ERR_OVERFLOW;
}

#ifdef __linux__
static wui_tk_status read_css(const char *path, char css[CSS_CAPACITY], size_t *length) {
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return errno == ENOENT ? WUI_TK_ERR_NOT_FOUND : WUI_TK_ERR_IO;
    struct stat info;
    wui_tk_status status = WUI_TK_OK;
    if (fstat(fd, &info) < 0 || !S_ISREG(info.st_mode)) {
        status = WUI_TK_ERR_IO;
    } else if (info.st_size <= 0 || info.st_size >= CSS_CAPACITY) {
        status = WUI_TK_ERR_VALIDATION;
    } else {
        size_t used = 0;
        while (used < (size_t)info.st_size) {
            ssize_t n = read(fd, css + used, (size_t)info.st_size - used);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) {
                status = WUI_TK_ERR_IO;
                break;
            }
            used += (size_t)n;
        }
        css[used] = '\0';
        *length = used;
    }
    close(fd);
    return status;
}

static void invalid_css(const wui_tk_css_diagnostic *diagnostic, void *userdata) {
    (void)diagnostic;
    *(bool *)userdata = true;
}

/* Only import color slots. Rebuild widget rules with the consuming toolkit
 * so different application versions can coexist. */
static wui_tk_status parse_colors(const char *css, size_t length, wui_tk_desktop_theme *out) {
    wui_tk_css_sheet sheet = {0};
    bool invalid = false;
    wui_tk_status status = wui_tk_css_parse_deferred(
        &sheet, wui_tk_str_from(css, length), invalid_css, &invalid);
    if (status == WUI_TK_OK) {
        const char *light = wui_tk_css_raw_variable(&sheet, "--wui-light");
        wui_tk_desktop_theme theme = {0};
        if (!light || (strcmp(light, "0") && strcmp(light, "1"))) invalid = true;
        for (size_t i = 0; !invalid && i < sizeof(colors) / sizeof(colors[0]); ++i) {
            const char *slot = wui_tk_css_raw_variable(&sheet, colors[i].name);
            wui_tk_color color;
            if (!slot || !wui_tk_css_parse_color(wui_tk_cstr(slot), &color)) {
                invalid = true;
                break;
            }
            memcpy((char *)&theme + colors[i].offset, &color, sizeof(color));
        }
        if (invalid) {
            status = WUI_TK_ERR_VALIDATION;
        } else {
            theme.light = *light == '1';
            *out = theme;
        }
    }
    wui_tk_css_sheet_destroy(&sheet);
    return status;
}
#endif

wui_tk_status wui_tk_desktop_theme_load(wui_tk_desktop_theme *atheme) {
    if (!atheme) return WUI_TK_ERR_INVALID_ARG;
#ifdef __linux__
    char path[WUI_TK_APP_IDENTITY_PATH_MAX], css[CSS_CAPACITY];
    if (!wui_tk_path_xdg_config_path(path, sizeof(path), WUI_TK_DESKTOP_PATH)) return WUI_TK_ERR_IO;
    size_t len = 0;
    wui_tk_status status = read_css(path, css, &len);
    if (status != WUI_TK_OK) return status;
    return parse_colors(css, len, atheme);
#else
    return WUI_TK_ERR_UNSUPPORTED;
#endif
}

wui_tk_status wui_tk_desktop_theme_publish(const wui_tk_desktop_theme *theme) {
    if (!theme) return WUI_TK_ERR_INVALID_ARG;
#ifdef __linux__
    char path[WUI_TK_APP_IDENTITY_PATH_MAX], temp[sizeof(path) + 12];
    char css[CSS_CAPACITY], previous[CSS_CAPACITY];
    size_t len = format_css(theme, css), old_len = 0;
    if (!len || !wui_tk_path_xdg_config_path(path, sizeof(path), WUI_TK_DESKTOP_PATH) ||
        !wui_tk_path_mkdir_parents(path)) return WUI_TK_ERR_IO;
    if (read_css(path, previous, &old_len) == WUI_TK_OK && old_len == len &&
        !memcmp(previous, css, len)) return WUI_TK_OK;
    snprintf(temp, sizeof(temp), "%s.XXXXXX", path);
    int fd = mkstemp(temp);
    if (fd < 0) return WUI_TK_ERR_IO;
    size_t used = 0;
    while (used < len) {
        ssize_t n = write(fd, css + used, len - used);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        used += (size_t)n;
    }
    if (close(fd) == 0 && used == len && rename(temp, path) == 0) return WUI_TK_OK;
    unlink(temp);
    return WUI_TK_ERR_IO;
#else
    return WUI_TK_ERR_UNSUPPORTED;
#endif
}
