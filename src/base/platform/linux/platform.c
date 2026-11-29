/* Linux OS platform implementation for wui_tk. */

#ifndef _GNU_SOURCE
#  define _GNU_SOURCE
#endif

#include "wui_tk/platform.h"

#include <fcntl.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>

static char *dup_cstr(const char *s) {
    size_t len = strlen(s);
    char *copy = malloc(len + 1u);
    if (copy) {
        memcpy(copy, s, len + 1u);
    }
    return copy;
}

int wui_tk_platform_eventfd(int *wr_fd) {
    int fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (fd < 0) {
        if (wr_fd) {
            *wr_fd = -1;
        }
        return -1;
    }
    if (wr_fd) {
        *wr_fd = fd;
    }
    return fd;
}

int wui_tk_platform_exe_path(char *out, size_t n) {
    if (!out || n == 0u) {
        return -1;
    }
    ssize_t len = readlink("/proc/self/exe", out, n);
    if (len <= 0 || (size_t)len >= n) {
        return -1;
    }
    out[len] = '\0';
    return 0;
}

int wui_tk_platform_resource_dir(char *out, size_t n) {
    (void)out;
    (void)n;
    return -1;
}

bool wui_tk_platform_locale_valid(const char *loc) {
    if (!loc || !loc[0]) {
        return false;
    }
    locale_t l = newlocale(LC_CTYPE_MASK, loc, (locale_t)0);
    if (!l) {
        return false;
    }
    freelocale(l);
    return true;
}

void wui_tk_platform_locale_default(char *out, size_t n) {
    if (!out || n == 0u) {
        return;
    }
    snprintf(out, n, "en_US.UTF-8");
}

char **wui_tk_platform_locales_list(size_t *count) {
    if (!count) {
        return NULL;
    }
    *count = 0u;
    static const char *const COMMON[] = {
        "C.UTF-8", "en_US.UTF-8", "en_GB.UTF-8", "de_DE.UTF-8", "fr_FR.UTF-8",
        "es_ES.UTF-8", "it_IT.UTF-8", "pt_BR.UTF-8", "pt_PT.UTF-8", "ru_RU.UTF-8",
        "tr_TR.UTF-8", "zh_CN.UTF-8", "ja_JP.UTF-8", "ko_KR.UTF-8", "nl_NL.UTF-8",
        "pl_PL.UTF-8", "sv_SE.UTF-8", "uk_UA.UTF-8",
    };
    size_t total = sizeof(COMMON) / sizeof(COMMON[0]);
    char **out = calloc(total + 1u, sizeof(*out));
    if (!out) {
        return NULL;
    }
    for (size_t i = 0; i < total; i++) {
        out[*count] = dup_cstr(COMMON[i]);
        if (out[*count]) {
            (*count)++;
        }
    }
    return out;
}

void wui_tk_platform_close_fds_from(int first) {
    close_range((unsigned)first, ~0u, 0);
}

void wui_tk_platform_reserve_fds(void) {
    int fd = open("/dev/null", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return;
    }
    int top = fcntl(fd, F_DUPFD_CLOEXEC, 1023);
    if (top >= 0) {
        close(top);
    }
    close(fd);
}

void wui_tk_platform_thread_interactive(void) {
}

void wui_tk_platform_open_url(const char *url) {
    if (!wui_tk_str_url_scheme_allowed(url)) {
        return;
    }
    char *const argv[] = { "xdg-open", (char *)url, NULL };
    wui_tk_proc_spawn_detached(argv);
}

void wui_tk_platform_notify(const char *title, const char *body) {
    char *const argv[] = { "notify-send", (char *)title, (char *)body, NULL };
    wui_tk_proc_spawn_detached(argv);
}

void wui_tk_platform_bell(void) {
}

bool wui_tk_platform_prefers_high_contrast(void) {
    const char *gtk_theme = getenv("GTK_THEME");
    return (gtk_theme && strstr(gtk_theme, "HighContrast")) ||
           getenv("ACCESSIBILITY_HIGH_CONTRAST");
}
