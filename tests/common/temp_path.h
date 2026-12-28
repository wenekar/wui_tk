/* Shared test helpers that create scratch paths under TMPDIR, or in the current working
 * directory when TMPDIR is unset or empty. The leaf argument is a file-name template ending
 * in XXXXXX. */

#ifndef WUI_TK_TESTS_COMMON_TEMP_PATH_H
#define WUI_TK_TESTS_COMMON_TEMP_PATH_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#ifndef _WIN32
#  include <unistd.h>
#endif

static inline bool wui_tk_test_temp_path(char *out, size_t cap, const char *leaf) {
#ifndef _WIN32
    char cwd[PATH_MAX];
#endif
    const char *base = getenv("TMPDIR");
    if (!base || !base[0]) {
#ifndef _WIN32
        base = getcwd(cwd, sizeof(cwd));
        if (!base) {
            base = ".";
        }
#else
        base = ".";
#endif
    }
    int n = snprintf(out, cap, "%s/%s", base, leaf);
    return n > 0 && (size_t)n < cap;
}

static inline bool wui_tk_test_temp_dir(char *out, size_t cap, const char *leaf) {
    return wui_tk_test_temp_path(out, cap, leaf) && mkdtemp(out) != NULL;
}

/* Returns the descriptor of the new file, or -1 when the path does not fit or creation fails. */
static inline int wui_tk_test_temp_file(char *out, size_t cap, const char *leaf) {
    if (!wui_tk_test_temp_path(out, cap, leaf)) {
        return -1;
    }
    return mkstemp(out);
}

#endif /* WUI_TK_TESTS_COMMON_TEMP_PATH_H */
