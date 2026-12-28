/* Linux notify-send option and Pango markup hardening tests for wui_tk_platform_notify(). */

#ifndef _POSIX_C_SOURCE
#  define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#  define _DEFAULT_SOURCE
#endif
#ifdef NDEBUG
#  undef NDEBUG
#endif

#include "wui_tk/platform.h"

#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__linux__)

#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

struct notify_capture_env {
    char dir[PATH_MAX];
    char script_path[PATH_MAX];
    char out_path[PATH_MAX];
    char tmp_path[PATH_MAX];
    char *saved_path;
    bool has_dir;
    bool path_modified;
};

static void cleanup_capture_env(struct notify_capture_env *env) {
    wui_tk_app_identity_set_current(NULL);
    unsetenv("WUI_TK_TEST_NOTIFY_OUT");
    if (env->path_modified) {
        if (env->saved_path) {
            setenv("PATH", env->saved_path, 1);
        } else {
            unsetenv("PATH");
        }
        env->path_modified = false;
    }
    free(env->saved_path);
    env->saved_path = NULL;
    if (env->has_dir) {
        unlink(env->out_path);
        unlink(env->tmp_path);
        unlink(env->script_path);
        rmdir(env->dir);
        env->has_dir = false;
    }
}

static bool write_fake_notify_send(const char *path) {
    static const char SCRIPT[] =
        "#!/bin/sh\n"
        "out=\"$WUI_TK_TEST_NOTIFY_OUT\"\n"
        "tmp=\"${out}.tmp\"\n"
        ": > \"$tmp\"\n"
        "for arg in \"$@\"; do\n"
        "    printf '%s\\0' \"$arg\" >> \"$tmp\"\n"
        "done\n"
        "mv \"$tmp\" \"$out\"\n";
    FILE *fp = fopen(path, "wb");
    if (!fp) {
        return false;
    }
    size_t len = sizeof(SCRIPT) - 1u;
    bool ok = fwrite(SCRIPT, 1u, len, fp) == len;
    if (fclose(fp) != 0) {
        ok = false;
    }
    return ok && chmod(path, 0700) == 0;
}

static bool wait_for_file(const char *path, uint64_t timeout_ms) {
    uint64_t deadline = wui_tk_time_now_ns() + WUI_TK_MS_TO_NS(timeout_ms);
    struct stat st;
    while (stat(path, &st) != 0) {
        if (wui_tk_time_now_ns() >= deadline) {
            return false;
        }
        struct timespec ts = { .tv_sec = 0, .tv_nsec = 5000000L };
        nanosleep(&ts, NULL);
    }
    return true;
}

static size_t read_file_bytes(const char *path, char *buf, size_t cap) {
    FILE *fp = fopen(path, "rb");
    assert(fp != NULL);
    size_t n = fread(buf, 1u, cap, fp);
    assert(!ferror(fp));
    assert(fclose(fp) == 0);
    return n;
}

static void dump_args(const char *const *args, size_t count) {
    fprintf(stderr, "notify_test: received %zu argv elements:\n", count);
    for (size_t i = 0; i < count; i++) {
        fprintf(stderr, "  argv[%zu] = \"%s\"\n", i + 1u, args[i]);
    }
}

int main(void) {
    struct notify_capture_env env = {0};

    const char *tmpdir = getenv("TMPDIR");
    if (!tmpdir || !tmpdir[0]) {
        tmpdir = ".";
    }
    int n = snprintf(env.dir, sizeof(env.dir), "%s/wui-tk-notify-test-XXXXXX", tmpdir);
    assert(n > 0 && (size_t)n < sizeof(env.dir));
    assert(mkdtemp(env.dir) != NULL);
    env.has_dir = true;

    n = snprintf(env.script_path, sizeof(env.script_path), "%s/notify-send", env.dir);
    assert(n > 0 && (size_t)n < sizeof(env.script_path));
    n = snprintf(env.out_path, sizeof(env.out_path), "%s/argv.bin", env.dir);
    assert(n > 0 && (size_t)n < sizeof(env.out_path));
    n = snprintf(env.tmp_path, sizeof(env.tmp_path), "%s/argv.bin.tmp", env.dir);
    assert(n > 0 && (size_t)n < sizeof(env.tmp_path));
    assert(write_fake_notify_send(env.script_path));

    const char *orig_path = getenv("PATH");
    if (orig_path) {
        env.saved_path = strdup(orig_path);
        assert(env.saved_path != NULL);
    }
    size_t new_path_cap = strlen(env.dir) + (env.saved_path ? strlen(env.saved_path) + 2u : 1u);
    char *new_path = malloc(new_path_cap);
    assert(new_path != NULL);
    if (env.saved_path) {
        snprintf(new_path, new_path_cap, "%s:%s", env.dir, env.saved_path);
    } else {
        snprintf(new_path, new_path_cap, "%s", env.dir);
    }
    assert(setenv("PATH", new_path, 1) == 0);
    env.path_modified = true;
    free(new_path);

    assert(setenv("WUI_TK_TEST_NOTIFY_OUT", env.out_path, 1) == 0);

    wui_tk_app_identity identity = { .id = "wui_tk_notify_test" };
    wui_tk_app_identity_set_current(&identity);

    static const char TITLE[] = "--icon=/etc/hostname";
    static const char BODY[] = "-w <a href='x'>&amp;";
    static const char EXPECTED_BODY[] =
        "-w <\xe2\x80\x8c" "a href='x'>&\xe2\x80\x8c" "amp;";

    wui_tk_platform_notify(TITLE, BODY);

    if (!wait_for_file(env.out_path, 5000u)) {
        fprintf(stderr, "notify_test: timed out waiting for fake notify-send output\n");
        cleanup_capture_env(&env);
        return 1;
    }

    char raw[4096];
    size_t raw_len = read_file_bytes(env.out_path, raw, sizeof(raw));

    /* Restore PATH and delete the temporary directory before asserting so a failing check
     * never leaves scratch files behind. */
    cleanup_capture_env(&env);

    const char *args[16];
    size_t arg_count = 0u;
    size_t off = 0u;
    while (off < raw_len && arg_count < sizeof(args) / sizeof(args[0])) {
        const char *nul = memchr(raw + off, '\0', raw_len - off);
        if (!nul) {
            fprintf(stderr, "notify_test: unterminated argv record in capture file\n");
            return 1;
        }
        args[arg_count++] = raw + off;
        off = (size_t)(nul - raw) + 1u;
    }

    int app_name_idx = -1;
    int dashdash_idx = -1;
    for (size_t i = 0; i < arg_count; i++) {
        if (dashdash_idx < 0 && strcmp(args[i], "--") == 0) {
            dashdash_idx = (int)i;
        } else if (dashdash_idx < 0 && strncmp(args[i], "--app-name=", 11u) == 0 &&
                   args[i][11] != '\0') {
            app_name_idx = (int)i;
        }
    }

    bool ok = true;
    if (dashdash_idx < 0) {
        fprintf(stderr, "notify_test: missing '--' option terminator before positional arguments\n");
        ok = false;
    }
    if (app_name_idx < 0 || (dashdash_idx >= 0 && app_name_idx >= dashdash_idx)) {
        fprintf(stderr, "notify_test: missing '--app-name=...' option before '--'\n");
        ok = false;
    }
    if (dashdash_idx >= 0) {
        size_t pos_start = (size_t)dashdash_idx + 1u;
        if (arg_count != pos_start + 2u) {
            fprintf(stderr, "notify_test: expected 2 positional arguments after '--', got %zu\n",
                    arg_count - pos_start);
            ok = false;
        } else {
            if (strcmp(args[pos_start], TITLE) != 0) {
                fprintf(stderr, "notify_test: title argument mismatch: got \"%s\", expected \"%s\"\n",
                        args[pos_start], TITLE);
                ok = false;
            }
            if (strcmp(args[pos_start + 1u], EXPECTED_BODY) != 0) {
                fprintf(stderr,
                        "notify_test: body argument did not neutralize '<' and '&' with U+200C: "
                        "got \"%s\"\n",
                        args[pos_start + 1u]);
                ok = false;
            }
        }
    }

    if (!ok) {
        dump_args(args, arg_count);
        return 1;
    }
    return 0;
}

#else

int main(void) {
    return 0;
}

#endif
