/* Pure C window decoration resolution and border/title-bar hit testing. */

#include "wui_tk/chrome.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const float CHR_RESIZE_CORNER_FACTOR = 3.0f;
static const float CHR_WINDOWS_CTRL_WIDTH = 46.0f;
static const float CHR_MAC_CTRL_DIAMETER = 12.0f;
static const float CHR_MAC_CTRL_GAP = 8.0f;
static const float CHR_MAC_CTRL_EDGE_PAD = 14.0f;
static const float CHR_GTK_CTRL_DIAMETER = 24.0f;
static const float CHR_GTK_CTRL_GAP = 8.0f;
static const float CHR_GTK_CTRL_EDGE_PAD = 10.0f;
static const float CHR_QT_CTRL_DIAMETER = 22.0f;
static const float CHR_QT_CTRL_GAP = 8.0f;
static const float CHR_QT_CTRL_EDGE_PAD = 12.0f;

static const uint8_t CHR_RIGHT_DEFAULT_ORDER[3] = {
    (uint8_t)WUI_TK_WIN_CTRL_MINIMIZE,
    (uint8_t)WUI_TK_WIN_CTRL_MAXIMIZE,
    (uint8_t)WUI_TK_WIN_CTRL_CLOSE
};
static const uint8_t CHR_LEFT_DEFAULT_ORDER[3] = {
    (uint8_t)WUI_TK_WIN_CTRL_CLOSE,
    (uint8_t)WUI_TK_WIN_CTRL_MINIMIZE,
    (uint8_t)WUI_TK_WIN_CTRL_MAXIMIZE
};

static wui_tk_str chr_trim(wui_tk_str text) {
    while (text.len > 0u) {
        char c = text.data[0];
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
            break;
        }
        text.data++;
        text.len--;
    }
    while (text.len > 0u) {
        char c = text.data[text.len - 1u];
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
            break;
        }
        text.len--;
    }
    return text;
}

static bool chr_eq_ci(wui_tk_str a, const char *b_lit) {
    size_t blen = strlen(b_lit);
    if (a.len != blen) {
        return false;
    }
    for (size_t i = 0u; i < blen; i++) {
        if ((char)tolower((unsigned char)a.data[i]) != (char)tolower((unsigned char)b_lit[i])) {
            return false;
        }
    }
    return true;
}

static bool chr_contains_ci(wui_tk_str hay, const char *needle) {
    size_t nlen = strlen(needle);
    if (nlen == 0u) {
        return true;
    }
    if (!hay.data || hay.len < nlen) {
        return false;
    }
    for (size_t i = 0u; i + nlen <= hay.len; i++) {
        bool match = true;
        for (size_t j = 0u; j < nlen; j++) {
            if ((char)tolower((unsigned char)hay.data[i + j]) !=
                (char)tolower((unsigned char)needle[j])) {
                match = false;
                break;
            }
        }
        if (match) {
            return true;
        }
    }
    return false;
}

static bool chr_classify_desktop_token(wui_tk_str raw_token, wui_tk_window_decoration_style *out_style) {
    wui_tk_str tok = chr_trim(raw_token);
    if (tok.len == 0u) {
        return false;
    }
    if (chr_eq_ci(tok, "kde") || chr_eq_ci(tok, "plasma") ||
        chr_eq_ci(tok, "lxqt") || chr_eq_ci(tok, "trinity")) {
        *out_style = WUI_TK_DECOR_QT;
        return true;
    }
    static const char *const gtk_names[] = {
        "gnome", "ubuntu", "unity", "cinnamon", "x-cinnamon",
        "mate", "xfce", "budgie", "pantheon", "lxde", "cosmic", "endless"
    };
    for (size_t i = 0u; i < sizeof(gtk_names) / sizeof(gtk_names[0]); i++) {
        if (chr_eq_ci(tok, gtk_names[i])) {
            *out_style = WUI_TK_DECOR_GTK;
            return true;
        }
    }
    return false;
}

static bool chr_classify_desktop_list(wui_tk_str list, wui_tk_window_decoration_style *out_style) {
    if (!list.data || list.len == 0u) {
        return false;
    }
    size_t start = 0u;
    while (start < list.len) {
        size_t end = start;
        while (end < list.len) {
            char c = list.data[end];
            if (c == ':' || c == ',' || c == ';' || c == ' ' || c == '\t') {
                break;
            }
            end++;
        }
        wui_tk_str tok = wui_tk_str_slice(list, start, end);
        if (chr_classify_desktop_token(tok, out_style)) {
            return true;
        }
        start = end + 1u;
    }
    return false;
}

static wui_tk_window_decoration_style chr_detect_linux_style(const wui_tk_platform_decoration_env *env) {
    wui_tk_window_decoration_style style = WUI_TK_DECOR_GTK;
    const wui_tk_str candidates[3] = {
        env->xdg_current_desktop,
        env->xdg_session_desktop,
        env->desktop_session
    };
    for (size_t i = 0u; i < 3u; i++) {
        if (chr_classify_desktop_list(candidates[i], &style)) {
            return style;
        }
    }
    wui_tk_str kde_sess = chr_trim(env->kde_full_session);
    if (chr_eq_ci(kde_sess, "true") || chr_eq_ci(kde_sess, "1")) {
        return WUI_TK_DECOR_QT;
    }

    if (env->qt_platform_theme.len > 0u) {
        if (chr_contains_ci(env->qt_platform_theme, "kde") ||
            chr_contains_ci(env->qt_platform_theme, "breeze") ||
            chr_contains_ci(env->qt_platform_theme, "qt5ct") ||
            chr_contains_ci(env->qt_platform_theme, "qt6ct") ||
            chr_contains_ci(env->qt_platform_theme, "lxqt")) {
            return WUI_TK_DECOR_QT;
        }
        if (chr_contains_ci(env->qt_platform_theme, "gtk") ||
            chr_contains_ci(env->qt_platform_theme, "gnome")) {
            return WUI_TK_DECOR_GTK;
        }
    }

    if (env->qt_style_override.len > 0u) {
        if (chr_contains_ci(env->qt_style_override, "breeze") ||
            chr_contains_ci(env->qt_style_override, "oxygen") ||
            chr_contains_ci(env->qt_style_override, "fusion") ||
            chr_contains_ci(env->qt_style_override, "qt")) {
            return WUI_TK_DECOR_QT;
        }
        if (chr_contains_ci(env->qt_style_override, "gtk") ||
            chr_contains_ci(env->qt_style_override, "adwaita")) {
            return WUI_TK_DECOR_GTK;
        }
    }
    return WUI_TK_DECOR_GTK;
}

static bool chr_arr_contains(const uint8_t *arr, size_t n, uint8_t val, size_t *out_idx) {
    for (size_t i = 0u; i < n; i++) {
        if (arr[i] == val) {
            if (out_idx) *out_idx = i;
            return true;
        }
    }
    return false;
}

static void chr_complete_button_order(
    const uint8_t *partial,
    size_t partial_count,
    bool on_left,
    uint8_t out_order[3]) {
    uint8_t ordered[3] = {0};
    size_t count = 0u;
    for (size_t i = 0u; i < partial_count; i++) {
        if (!chr_arr_contains(ordered, count, partial[i], NULL) && count < 3u) {
            ordered[count++] = partial[i];
        }
    }
    const uint8_t *defaults = on_left ? CHR_LEFT_DEFAULT_ORDER : CHR_RIGHT_DEFAULT_ORDER;
    if (!on_left) {
        size_t close_idx = 0u;
        if (chr_arr_contains(ordered, count, (uint8_t)WUI_TK_WIN_CTRL_CLOSE, &close_idx) &&
            close_idx + 1u == count) {
            uint8_t missing[3] = {0};
            size_t mcount = 0u;
            for (size_t d = 0u; d < 3u; d++) {
                if (!chr_arr_contains(ordered, count, defaults[d], NULL)) {
                    missing[mcount++] = defaults[d];
                }
            }
            for (size_t m = 0u; m < mcount && count < 3u; m++) {
                /* Shift close right by 1 and insert missing button ahead of close. */
                ordered[count] = ordered[count - 1u];
                ordered[count - 1u] = missing[m];
                count++;
            }
        }
    }
    for (size_t d = 0u; d < 3u; d++) {
        if (!chr_arr_contains(ordered, count, defaults[d], NULL) && count < 3u) {
            ordered[count++] = defaults[d];
        }
    }
    out_order[0] = ordered[0];
    out_order[1] = ordered[1];
    out_order[2] = ordered[2];
}

static size_t chr_parse_gtk_side(wui_tk_str side, uint8_t out_ctrls[3]) {
    size_t count = 0u;
    size_t start = 0u;
    while (start < side.len && count < 3u) {
        size_t end = start;
        while (end < side.len && side.data[end] != ',') {
            end++;
        }
        wui_tk_str tok = chr_trim(wui_tk_str_slice(side, start, end));
        if (chr_eq_ci(tok, "minimize")) {
            out_ctrls[count++] = (uint8_t)WUI_TK_WIN_CTRL_MINIMIZE;
        } else if (chr_eq_ci(tok, "maximize")) {
            out_ctrls[count++] = (uint8_t)WUI_TK_WIN_CTRL_MAXIMIZE;
        } else if (chr_eq_ci(tok, "close")) {
            out_ctrls[count++] = (uint8_t)WUI_TK_WIN_CTRL_CLOSE;
        }
        start = end + 1u;
    }
    return count;
}

static size_t chr_parse_kwin_tokens(wui_tk_str spec, uint8_t out_ctrls[3]) {
    size_t count = 0u;
    for (size_t i = 0u; i < spec.len && count < 3u; i++) {
        char c = spec.data[i];
        if (c == 'I' || c == 'i') {
            out_ctrls[count++] = (uint8_t)WUI_TK_WIN_CTRL_MINIMIZE;
        } else if (c == 'A' || c == 'a') {
            out_ctrls[count++] = (uint8_t)WUI_TK_WIN_CTRL_MAXIMIZE;
        } else if (c == 'X' || c == 'x') {
            out_ctrls[count++] = (uint8_t)WUI_TK_WIN_CTRL_CLOSE;
        }
    }
    return count;
}

static void chr_apply_sides(
    const uint8_t *left_ctrls,
    size_t left_count,
    const uint8_t *right_ctrls,
    size_t right_count,
    wui_tk_window_decoration_layout *out) {
    bool close_left = chr_arr_contains(left_ctrls, left_count, (uint8_t)WUI_TK_WIN_CTRL_CLOSE, NULL);
    bool close_right = chr_arr_contains(right_ctrls, right_count, (uint8_t)WUI_TK_WIN_CTRL_CLOSE, NULL);
    if (close_left || (!close_right && left_count > 0u && right_count == 0u)) {
        out->on_left = 1u;
        chr_complete_button_order(left_ctrls, left_count, true, out->order);
    } else if (right_count > 0u) {
        out->on_left = 0u;
        chr_complete_button_order(right_ctrls, right_count, false, out->order);
    }
}

static void chr_apply_gtk_layout(wui_tk_str spec, wui_tk_window_decoration_layout *out) {
    spec = chr_trim(spec);
    if (spec.len == 0u) {
        return;
    }
    size_t colon = spec.len;
    for (size_t i = 0u; i < spec.len; i++) {
        if (spec.data[i] == ':') {
            colon = i;
            break;
        }
    }
    uint8_t left_ctrls[3] = {0};
    uint8_t right_ctrls[3] = {0};
    size_t left_count = 0u;
    size_t right_count = 0u;
    if (colon == spec.len) {
        left_count = chr_parse_gtk_side(spec, left_ctrls);
    } else {
        left_count = chr_parse_gtk_side(wui_tk_str_slice(spec, 0u, colon), left_ctrls);
        right_count = chr_parse_gtk_side(wui_tk_str_slice(spec, colon + 1u, spec.len), right_ctrls);
    }
    chr_apply_sides(left_ctrls, left_count, right_ctrls, right_count, out);
}

static void chr_apply_kwin_layout(
    wui_tk_str left_spec,
    wui_tk_str right_spec,
    wui_tk_window_decoration_layout *out) {
    uint8_t left_ctrls[3] = {0};
    uint8_t right_ctrls[3] = {0};
    size_t left_count = chr_parse_kwin_tokens(left_spec, left_ctrls);
    size_t right_count = chr_parse_kwin_tokens(right_spec, right_ctrls);
    chr_apply_sides(left_ctrls, left_count, right_ctrls, right_count, out);
}

static void chr_read_ini_value(
    const char *path,
    const char *target_section,
    const char *target_key,
    char *out_buf,
    size_t out_cap) {
    out_buf[0] = '\0';
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        return;
    }
    char line[512];
    bool in_section = false;
    for (int line_count = 0; line_count < 512 && fgets(line, (int)sizeof(line), fp); line_count++) {
        wui_tk_str view = chr_trim(wui_tk_cstr(line));
        if (view.len == 0u || view.data[0] == '#' || view.data[0] == ';') {
            continue;
        }
        if (view.len >= 2u && view.data[0] == '[' && view.data[view.len - 1u] == ']') {
            wui_tk_str sec = chr_trim(wui_tk_str_slice(view, 1u, view.len - 1u));
            in_section = chr_eq_ci(sec, target_section);
            continue;
        }
        if (!in_section) {
            continue;
        }
        size_t eq = view.len;
        for (size_t i = 0u; i < view.len; i++) {
            if (view.data[i] == '=') {
                eq = i;
                break;
            }
        }
        if (eq == view.len) {
            continue;
        }
        wui_tk_str k = chr_trim(wui_tk_str_slice(view, 0u, eq));
        if (chr_eq_ci(k, target_key)) {
            wui_tk_str val = chr_trim(wui_tk_str_slice(view, eq + 1u, view.len));
            size_t copy_n = val.len < out_cap - 1u ? val.len : out_cap - 1u;
            if (copy_n > 0u) {
                memcpy(out_buf, val.data, copy_n);
            }
            out_buf[copy_n] = '\0';
            break;
        }
    }
    fclose(fp);
}

static wui_tk_str chr_env_or_empty(const char *name) {
    const char *val = getenv(name);
    return val ? wui_tk_cstr(val) : wui_tk_str_from(NULL, 0u);
}

wui_tk_host_platform wui_tk_chrome_current_platform(void) {
#if defined(_WIN32)
    return WUI_TK_PLATFORM_WINDOWS;
#elif defined(__APPLE__)
    return WUI_TK_PLATFORM_MACOS;
#else
    return WUI_TK_PLATFORM_LINUX;
#endif
}

const char *wui_tk_chrome_decoration_style_name(wui_tk_window_decoration_style style) {
    switch (style) {
    case WUI_TK_DECOR_WINDOWS: return "Windows";
    case WUI_TK_DECOR_MACOS: return "macOS";
    case WUI_TK_DECOR_GTK: return "GTK";
    case WUI_TK_DECOR_QT: return "Qt";
    default: return "Windows";
    }
}

wui_tk_window_decoration_layout wui_tk_chrome_resolve_layout(
    wui_tk_host_platform platform,
    const wui_tk_platform_decoration_env *env) {
    wui_tk_platform_decoration_env empty_env = {0};
    const wui_tk_platform_decoration_env *e = env ? env : &empty_env;
    wui_tk_window_decoration_layout layout = {0};

    switch (platform) {
    case WUI_TK_PLATFORM_WINDOWS:
        layout.style = WUI_TK_DECOR_WINDOWS;
        layout.on_left = 0u;
        memcpy(layout.order, CHR_RIGHT_DEFAULT_ORDER, 3u);
        layout.width = CHR_WINDOWS_CTRL_WIDTH * 3.0f;
        return layout;
    case WUI_TK_PLATFORM_MACOS:
        layout.style = WUI_TK_DECOR_MACOS;
        layout.on_left = 1u;
        memcpy(layout.order, CHR_LEFT_DEFAULT_ORDER, 3u);
        layout.width = CHR_MAC_CTRL_EDGE_PAD + CHR_MAC_CTRL_DIAMETER * 3.0f + CHR_MAC_CTRL_GAP * 2.0f;
        return layout;
    case WUI_TK_PLATFORM_LINUX:
    default:
        layout.style = (uint32_t)chr_detect_linux_style(e);
        layout.on_left = 0u;
        memcpy(layout.order, CHR_RIGHT_DEFAULT_ORDER, 3u);
        if (layout.style == WUI_TK_DECOR_QT) {
            layout.width = CHR_QT_CTRL_EDGE_PAD + CHR_QT_CTRL_DIAMETER * 3.0f + CHR_QT_CTRL_GAP * 2.0f;
            chr_apply_kwin_layout(e->kwin_buttons_on_left, e->kwin_buttons_on_right, &layout);
        } else {
            layout.width = CHR_GTK_CTRL_EDGE_PAD + CHR_GTK_CTRL_DIAMETER * 3.0f + CHR_GTK_CTRL_GAP * 2.0f;
            chr_apply_gtk_layout(e->gtk_decoration_layout, &layout);
        }
        return layout;
    }
}

wui_tk_window_decoration_layout wui_tk_chrome_detect_layout(void) {
    wui_tk_host_platform platform = wui_tk_chrome_current_platform();
    wui_tk_platform_decoration_env env = {0};
    char gtk_layout[256] = {0};
    char kwin_left[64] = {0};
    char kwin_right[64] = {0};

    if (platform == WUI_TK_PLATFORM_LINUX) {
        env.xdg_current_desktop = chr_env_or_empty("XDG_CURRENT_DESKTOP");
        env.xdg_session_desktop = chr_env_or_empty("XDG_SESSION_DESKTOP");
        env.desktop_session = chr_env_or_empty("DESKTOP_SESSION");
        env.kde_full_session = chr_env_or_empty("KDE_FULL_SESSION");
        env.qt_platform_theme = chr_env_or_empty("QT_QPA_PLATFORMTHEME");
        env.qt_style_override = chr_env_or_empty("QT_STYLE_OVERRIDE");
        env.gtk_theme = chr_env_or_empty("GTK_THEME");

        char config_root[1024] = {0};
        wui_tk_str xdg_cfg = chr_env_or_empty("XDG_CONFIG_HOME");
        wui_tk_str home = chr_env_or_empty("HOME");
        if (xdg_cfg.len > 0u && xdg_cfg.len < sizeof(config_root) - 64u) {
            memcpy(config_root, xdg_cfg.data, xdg_cfg.len);
            config_root[xdg_cfg.len] = '\0';
        } else if (home.len > 0u && home.len < sizeof(config_root) - 80u) {
            snprintf(config_root, sizeof(config_root), "%.*s/.config", (int)home.len, home.data);
        }

        if (config_root[0] != '\0') {
            char path_buf[1152];
            snprintf(path_buf, sizeof(path_buf), "%s/gtk-4.0/settings.ini", config_root);
            chr_read_ini_value(path_buf, "Settings", "gtk-decoration-layout", gtk_layout, sizeof(gtk_layout));
            if (gtk_layout[0] == '\0') {
                snprintf(path_buf, sizeof(path_buf), "%s/gtk-3.0/settings.ini", config_root);
                chr_read_ini_value(path_buf, "Settings", "gtk-decoration-layout", gtk_layout, sizeof(gtk_layout));
            }
            snprintf(path_buf, sizeof(path_buf), "%s/kwinrc", config_root);
            chr_read_ini_value(path_buf, "org.kde.kdecoration2", "ButtonsOnLeft", kwin_left, sizeof(kwin_left));
            chr_read_ini_value(path_buf, "org.kde.kdecoration2", "ButtonsOnRight", kwin_right, sizeof(kwin_right));
            env.gtk_decoration_layout = wui_tk_cstr(gtk_layout);
            env.kwin_buttons_on_left = wui_tk_cstr(kwin_left);
            env.kwin_buttons_on_right = wui_tk_cstr(kwin_right);
        }
    }
    return wui_tk_chrome_resolve_layout(platform, &env);
}

wui_tk_window_hit_area wui_tk_chrome_compute_hit_area(
    const wui_tk_window_hit_test_input *input,
    float x,
    float y) {
    if (!input || x < 0.0f || y < 0.0f || x >= input->width || y >= input->height) {
        return WUI_TK_HIT_NORMAL;
    }

    float border = input->resize_border;
    if (border > 0.0f) {
        float corner = border * CHR_RESIZE_CORNER_FACTOR;
        bool left = x < border;
        bool right = x >= input->width - border;
        bool top = y < border;
        bool bottom = y >= input->height - border;
        bool near_left = x < corner;
        bool near_right = x >= input->width - corner;
        bool near_top = y < corner;
        bool near_bottom = y >= input->height - corner;
        if ((top && near_left) || (left && near_top)) {
            return WUI_TK_HIT_RESIZE_TOP_LEFT;
        }
        if ((top && near_right) || (right && near_top)) {
            return WUI_TK_HIT_RESIZE_TOP_RIGHT;
        }
        if ((bottom && near_left) || (left && near_bottom)) {
            return WUI_TK_HIT_RESIZE_BOTTOM_LEFT;
        }
        if ((bottom && near_right) || (right && near_bottom)) {
            return WUI_TK_HIT_RESIZE_BOTTOM_RIGHT;
        }
        if (top) {
            return WUI_TK_HIT_RESIZE_TOP;
        }
        if (bottom) {
            return WUI_TK_HIT_RESIZE_BOTTOM;
        }
        if (left) {
            return WUI_TK_HIT_RESIZE_LEFT;
        }
        if (right) {
            return WUI_TK_HIT_RESIZE_RIGHT;
        }
    }

    if (y >= input->title_bar_height || input->title_bar_draggable == 0u) {
        return WUI_TK_HIT_NORMAL;
    }
    if (input->interactive && input->interactive_count > 0u) {
        for (size_t i = 0u; i < input->interactive_count; i++) {
            const wui_tk_chrome_rect *r = &input->interactive[i];
            if (x >= r->min_x && x < r->max_x && y >= r->min_y && y < r->max_y) {
                return WUI_TK_HIT_NORMAL;
            }
        }
    }
    return WUI_TK_HIT_DRAGGABLE;
}
