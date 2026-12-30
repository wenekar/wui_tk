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
#ifdef _WIN32
#  include <direct.h>
#  include <fcntl.h>
#  include <io.h>
#  include <sys/stat.h>
#  ifndef PATH_MAX
#    define PATH_MAX 4096
#  endif
#  define F_OK 0
#  define STDOUT_FILENO 1

/* Sets an environment variable for the current test process. */
static inline int setenv(const char *name, const char *value, int overwrite) {
    return !overwrite && getenv(name) ? 0 : _putenv_s(name, value);
}
#else
#  include <unistd.h>
#endif

/* Builds a scratch path for a file or directory template. */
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

/* Creates an empty directory and returns its path in out. */
static inline bool wui_tk_test_temp_dir(char *out, size_t cap, const char *leaf) {
    if (!wui_tk_test_temp_path(out, cap, leaf)) return false;
#ifdef _WIN32
    return !_mktemp_s(out, cap) && !_mkdir(out);
#else
    return mkdtemp(out) != NULL;
#endif
}

/* Returns the descriptor of the new file, or -1 when the path does not fit or creation fails. */
static inline int wui_tk_test_temp_file(char *out, size_t cap, const char *leaf) {
    if (!wui_tk_test_temp_path(out, cap, leaf)) {
        return -1;
    }
#ifdef _WIN32
    if (_mktemp_s(out, cap)) return -1;
    return _open(out, _O_CREAT | _O_EXCL | _O_RDWR | _O_BINARY, _S_IREAD | _S_IWRITE);
#else
    return mkstemp(out);
#endif
}

#endif /* WUI_TK_TESTS_COMMON_TEMP_PATH_H */
