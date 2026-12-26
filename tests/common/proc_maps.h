/* Shared /proc/self/maps substring helper for Linux dynamic library verification tests. */

#ifndef WUI_TK_TESTS_COMMON_PROC_MAPS_H
#define WUI_TK_TESTS_COMMON_PROC_MAPS_H

#ifdef __linux__

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static inline bool wui_tk_test_proc_maps_contains(const char *needle) {
    FILE *fp = fopen("/proc/self/maps", "r");
    if (!fp) {
        return false;
    }
    char line[1024];
    bool found = false;
    while (fgets(line, sizeof(line), fp)) {
        if (strstr(line, needle) != NULL) {
            found = true;
            break;
        }
    }
    fclose(fp);
    return found;
}

#endif /* __linux__ */

#endif /* WUI_TK_TESTS_COMMON_PROC_MAPS_H */
