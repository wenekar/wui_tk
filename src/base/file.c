/* Small regular-file reader helper for wui_tk. */

#ifndef _WIN32
#  ifndef _POSIX_C_SOURCE
#    define _POSIX_C_SOURCE 200809L
#  endif
#endif

#include "wui_tk/platform.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#  include <fcntl.h>
#  include <sys/stat.h>
#  include <unistd.h>
#endif

char *wui_tk_file_read(const char *path, const char *what) {
    if (!path || !what) {
        errno = EINVAL;
        return NULL;
    }
#ifndef _WIN32
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) {
        fprintf(stderr, "[%s] cannot open %s: %s\n",
                what, path, strerror(errno));
        return NULL;
    }
    struct stat st;
    FILE *f = NULL;
    int err = 0;
    if (fstat(fd, &st) != 0) {
        err = errno;
    } else if (!S_ISREG(st.st_mode)) {
        err = EINVAL;
    } else {
        f = fdopen(fd, "r");
        if (!f) {
            err = errno;
        }
    }
    if (!f) {
        close(fd);
        errno = err ? err : EINVAL;
        fprintf(stderr, "[%s] cannot open %s: %s\n",
                what, path, strerror(errno));
        return NULL;
    }
    char *buf = NULL;
    if (st.st_size > 0 && st.st_size < (off_t)(1024 * 1024)) {
        size_t sz = (size_t)st.st_size;
        buf = malloc(sz + 1u);
        if (buf) {
            size_t rd = fread(buf, 1u, sz, f);
            buf[rd] = '\0';
        }
    }
    fclose(f);
    return buf;
#else
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "[%s] cannot open %s: %s\n",
                what, path, strerror(errno));
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    rewind(f);
    char *buf = NULL;
    if (sz > 0 && sz < 1024 * 1024) {
        buf = malloc((size_t)sz + 1u);
        if (buf) {
            size_t rd = fread(buf, 1u, (size_t)sz, f);
            buf[rd] = '\0';
        }
    }
    fclose(f);
    return buf;
#endif
}
