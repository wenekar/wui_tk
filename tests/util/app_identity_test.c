#ifndef _POSIX_C_SOURCE
#  define _POSIX_C_SOURCE 200809L
#endif
#ifdef NDEBUG
#  undef NDEBUG
#endif

#include "wui_tk/platform.h"
#include "../common/temp_path.h"

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__linux__)
static void copy_self(const char *dest) {
    char self[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
    assert(n > 0);
    self[n] = '\0';
    FILE *in = fopen(self, "rb");
    assert(in);
    FILE *out = fopen(dest, "wb");
    assert(out);
    char buf[65536];
    size_t got;
    while ((got = fread(buf, 1, sizeof(buf), in)) > 0) {
        assert(fwrite(buf, 1, got, out) == got);
    }
    fclose(in);
    fclose(out);
    assert(chmod(dest, 0700) == 0);
}

static void test_data_dir_follows_the_executable(void) {
    char base[PATH_MAX];
    assert(wui_tk_test_temp_dir(base, sizeof(base), "wui-tk-app-identity-data-XXXXXX"));
    char bin[PATH_MAX + 32], share[PATH_MAX + 32], app[PATH_MAX + 64];
    snprintf(bin, sizeof(bin), "%s/bin", base);
    snprintf(share, sizeof(share), "%s/share/demo", base);
    assert(snprintf(app, sizeof(app), "%s/app-identity-test", bin) < (int)sizeof(app));
    assert(mkdir(bin, 0700) == 0);
    char share_root[PATH_MAX + 32];
    snprintf(share_root, sizeof(share_root), "%s/share", base);
    assert(mkdir(share_root, 0700) == 0);
    assert(mkdir(share, 0700) == 0);
    copy_self(app);

    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        char value[PATH_MAX];
        snprintf(value, sizeof(value), "%s", base);
        setenv("WUI_TK_APP_IDENTITY_PREFIX", value, 1);
        execl(app, app, NULL);
        _exit(127);
    }
    int status = 0;
    assert(waitpid(pid, &status, 0) == pid);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    unlink(app);
    rmdir(bin);
    rmdir(share);
    rmdir(share_root);
    rmdir(base);
}
#endif

int main(void) {
#if defined(__linux__)
    const char *prefix = getenv("WUI_TK_APP_IDENTITY_PREFIX");
    if (prefix && prefix[0]) {
        wui_tk_app_identity installed;
        assert(wui_tk_app_identity_init(&installed, "demo"));
        char expect[PATH_MAX];
        snprintf(expect, sizeof(expect), "%s/share/demo", prefix);
        assert(!strcmp(installed.data_dir, expect));
        return 0;
    }
#endif
    char base[PATH_MAX];
    assert(wui_tk_test_temp_dir(base, sizeof(base), "wui-tk-app-identity-test-XXXXXX"));
    char config_home[PATH_MAX + 32], cache_home[PATH_MAX + 32];
    snprintf(config_home, sizeof(config_home), "%s/config", base);
    snprintf(cache_home, sizeof(cache_home), "%s/cache", base);
    assert(setenv("XDG_CONFIG_HOME", config_home, 1) == 0);
    assert(setenv("XDG_CACHE_HOME", cache_home, 1) == 0);

    wui_tk_app_identity one, two;
    assert(wui_tk_app_identity_init(&one, "alpha"));
    assert(wui_tk_app_identity_init(&two, "beta"));
    assert(!strcmp(one.id, "alpha"));
    assert(!strcmp(two.id, "beta"));

    char one_config[WUI_TK_APP_IDENTITY_PATH_MAX], two_config[WUI_TK_APP_IDENTITY_PATH_MAX];
    char one_cache[WUI_TK_APP_IDENTITY_PATH_MAX], two_cache[WUI_TK_APP_IDENTITY_PATH_MAX];
    assert(wui_tk_app_identity_config_path(&one, one_config, sizeof(one_config),
                                           "input.conf"));
    assert(wui_tk_app_identity_config_path(&two, two_config, sizeof(two_config),
                                           "input.conf"));
    assert(wui_tk_app_identity_cache_path(&one, one_cache, sizeof(one_cache),
                                          "fonts"));
    assert(wui_tk_app_identity_cache_path(&two, two_cache, sizeof(two_cache),
                                          "fonts"));
    assert(strcmp(one_config, two_config));
    assert(strcmp(one_cache, two_cache));

    char expect[PATH_MAX + 64];
    assert(snprintf(expect, sizeof(expect), "%s/alpha/input.conf", config_home) < (int)sizeof(expect));
    assert(!strcmp(one_config, expect));
    assert(snprintf(expect, sizeof(expect), "%s/beta/input.conf", config_home) < (int)sizeof(expect));
    assert(!strcmp(two_config, expect));
    assert(snprintf(expect, sizeof(expect), "%s/alpha/fonts", cache_home) < (int)sizeof(expect));
    assert(!strcmp(one_cache, expect));
    assert(snprintf(expect, sizeof(expect), "%s/beta/fonts", cache_home) < (int)sizeof(expect));
    assert(!strcmp(two_cache, expect));

    char small[8];
    assert(!wui_tk_app_identity_config_path(&one, small, sizeof(small), "input.conf"));

    wui_tk_app_identity none = {0};
    assert(!wui_tk_app_identity_config_path(&none, one_config, sizeof(one_config),
                                            "input.conf"));
    assert(!wui_tk_app_identity_init(&none, ""));

    wui_tk_app_identity_set_current(&one);
    assert(wui_tk_app_identity_current() == &one);
    wui_tk_app_identity_set_current(&two);
    assert(!strcmp(wui_tk_app_identity_current()->id, "beta"));

    rmdir(base);
#if defined(__linux__)
    test_data_dir_follows_the_executable();
#endif
    return 0;
}
