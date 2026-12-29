/* Flat key=value configuration file parser for wui_tk. */

#ifndef _WIN32
#  ifndef _POSIX_C_SOURCE
#    define _POSIX_C_SOURCE 200809L
#  endif
#endif

#include "wui_tk/platform.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

#ifndef _WIN32
#  include <fcntl.h>
#  include <sys/stat.h>
#  include <unistd.h>
#endif

static char *trim_cstr(char *s) {
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') {
        s++;
    }
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) {
        *--e = '\0';
    }
    return s;
}

bool wui_tk_config_parse_file(const char *path, wui_tk_config_kv_fn fn, void *ctx) {
    if (!path || !fn) {
        errno = EINVAL;
        return false;
    }
#ifndef _WIN32
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) {
        return false;
    }
    struct stat st;
    if (fstat(fd, &st) < 0) {
        int err = errno;
        close(fd);
        errno = err;
        return false;
    }
    if (!S_ISREG(st.st_mode)) {
        close(fd);
        errno = EINVAL;
        return false;
    }
    FILE *f = fdopen(fd, "r");
    if (!f) {
        int err = errno;
        close(fd);
        errno = err;
        return false;
    }
#else
    FILE *f = fopen(path, "r");
    if (!f) {
        return false;
    }
#endif
    char buf[1024];
    int line = 0;
    while (fgets(buf, (int)sizeof(buf), f)) {
        if (line < INT_MAX) {
            line++;
        }
        if (!strchr(buf, '\n') && !feof(f)) {
            bool overlong = false;
            int c;
            while ((c = fgetc(f)) != EOF && c != '\n') {
                overlong = true;
            }
            if (overlong) {
                continue;
            }
        }
        char *p = trim_cstr(buf);
        if (!*p || *p == '#') {
            continue;
        }
        char *eq = strchr(p, '=');
        if (!eq) {
            fn(ctx, path, line, p, NULL);
            continue;
        }
        *eq = '\0';
        fn(ctx, path, line, trim_cstr(p), trim_cstr(eq + 1));
    }
    fclose(f);
    return true;
}
