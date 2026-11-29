/* File creation with parent directory creation for wui_tk. */

#include "wui_tk/platform.h"

#include <errno.h>
#include <string.h>

FILE *wui_tk_fs_create(const char *tag, const char *path) {
    if (!tag || !path) {
        errno = EINVAL;
        return NULL;
    }
    if (!wui_tk_path_mkdir_parents(path)) {
        fprintf(stderr, "[%s] cannot create %s: %s\n", tag, path,
                strerror(errno));
        return NULL;
    }
    FILE *f = fopen(path, "w");
    if (!f) {
        fprintf(stderr, "[%s] cannot create %s: %s\n", tag, path,
                strerror(errno));
    }
    return f;
}
