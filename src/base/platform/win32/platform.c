/* Windows OS platform stub/implementation for wui_tk. */

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "wui_tk/platform.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

int wui_tk_platform_eventfd(int *wr_fd) {
    if (wr_fd) {
        *wr_fd = -1;
    }
    errno = ENOSYS;
    return -1;
}

int wui_tk_platform_exe_path(char *out, size_t n) {
    (void)out;
    (void)n;
    return -1;
}

int wui_tk_platform_resource_dir(char *out, size_t n) {
    (void)out;
    (void)n;
    return -1;
}

void wui_tk_platform_locale_default(char *out, size_t n) {
    if (out && n > 0u) {
        snprintf(out, n, "en_US.UTF-8");
    }
}

bool wui_tk_platform_locale_valid(const char *loc) {
    return loc != NULL && loc[0] != '\0';
}

char **wui_tk_platform_locales_list(size_t *count) {
    if (count) {
        *count = 0u;
    }
    return NULL;
}

void wui_tk_platform_close_fds_from(int first) { (void)first; }
void wui_tk_platform_reserve_fds(void) {}
void wui_tk_platform_thread_interactive(void) {}
void wui_tk_platform_open_url(const char *url) { (void)url; }
void wui_tk_platform_notify(const char *title, const char *body) { (void)title; (void)body; }
void wui_tk_platform_bell(void) {}
bool wui_tk_platform_prefers_high_contrast(void) { return false; }

uint32_t wui_tk_platform_double_click_ms(void) {
    UINT ms = GetDoubleClickTime();
    return (ms > 0u && ms <= 10000u) ? (uint32_t)ms : 0u;
}
