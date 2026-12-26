/* Shared system font lookup, file reading, and fixture path helpers for font and render tests. */

#ifndef WUI_TK_TESTS_FONT_HELPERS_H
#define WUI_TK_TESTS_FONT_HELPERS_H

#include <assert.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static inline const char *wui_tk_test_first_existing(const char *const *paths, size_t count) {
    for (size_t i = 0u; i < count; i++) {
        FILE *fp = fopen(paths[i], "rb");
        if (fp != NULL) {
            fclose(fp);
            return paths[i];
        }
    }
    return NULL;
}

static inline const char *wui_tk_test_system_ttf(bool bold) {
    static const char *const k_reg[] = {
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "C:/Windows/Fonts/segoeui.ttf",
        "C:/Windows/Fonts/arial.ttf",
    };
    static const char *const k_bold[] = {
        "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Bold.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
        "/usr/share/fonts/noto/NotoSans-Bold.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf",
        "/System/Library/Fonts/Supplemental/Arial Bold.ttf",
        "C:/Windows/Fonts/segoeuib.ttf",
        "C:/Windows/Fonts/arialbd.ttf",
    };
    return bold
        ? wui_tk_test_first_existing(k_bold, sizeof(k_bold) / sizeof(k_bold[0]))
        : wui_tk_test_first_existing(k_reg, sizeof(k_reg) / sizeof(k_reg[0]));
}

static inline const char *wui_tk_test_resolve_ttf_env(const char *env_name, bool bold,
                                                      bool *out_from_env) {
    const char *env = env_name ? getenv(env_name) : NULL;
    if (env != NULL && env[0] != '\0') {
        if (out_from_env) {
            *out_from_env = true;
        }
        return env;
    }
    if (out_from_env) {
        *out_from_env = false;
    }
    return wui_tk_test_system_ttf(bold);
}

static inline uint8_t *wui_tk_test_read_file(const char *path, size_t *out_len) {
    *out_len = 0u;
    FILE *fp = fopen(path, "rb");
    assert(fp != NULL);
    assert(fseek(fp, 0, SEEK_END) == 0);
    long sz = ftell(fp);
    assert(sz > 0);
    assert(fseek(fp, 0, SEEK_SET) == 0);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    assert(buf != NULL);
    size_t got = fread(buf, 1u, (size_t)sz, fp);
    fclose(fp);
    assert(got == (size_t)sz);
    *out_len = got;
    return buf;
}

static inline const char *wui_tk_test_uninstalled_fixture_dir(char *buf, size_t cap) {
    const char *ttf = getenv("WUI_TK_TEST_UNINSTALLED_TTF");
    if (!ttf || ttf[0] == '\0') {
        return NULL;
    }
    const char *slash = strrchr(ttf, '/');
    if (!slash || slash == ttf) {
        return NULL;
    }
    size_t len = (size_t)(slash - ttf);
    if (len >= cap) {
        return NULL;
    }
    memcpy(buf, ttf, len);
    buf[len] = '\0';
    return buf;
}

#endif /* WUI_TK_TESTS_FONT_HELPERS_H */
