/* Stream Chrome Trace Event JSON without allocating a second recording. */

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "base/session/internal.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include "base/platform/win32/utf8.h"
#include <wchar.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

/* Integer formatting preserves nanoseconds in locales with a decimal comma. */
static void microseconds(FILE *out, uint64_t ns) {
    fprintf(out, "%" PRIu64 ".%03u", ns / 1000u, (unsigned)(ns % 1000u));
}

static void string_value(FILE *out, const char *text) {
    fputc('"', out);
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        if (*p == '"' || *p == '\\') {
            fputc('\\', out);
        }
        if (*p < 32u) {
            fprintf(out, "\\u%04x", (unsigned)*p);
        } else {
            fputc(*p, out);
        }
    }
    fputc('"', out);
}

static void field(FILE *out, bool *first, const char *key) {
    fprintf(out, "%s\"%s\":", *first ? "" : ",", key);
    *first = false;
}

/* Trace readers expect nested or disjoint spans on one thread. A late
 * timer can overlap the callback that delayed it, and display reports
 * can arrive out of order. Assign lanes only when saving. */
static unsigned trace_lane(const struct session_event *e, uint64_t *stall_ends, unsigned index) {
    if (e->category == SESSION_DISPLAY) {
        return 10u + e->lane;
    }
    if (e->category == SESSION_STALL) {
        const unsigned base = 10u + SESSION_IN_FLIGHT;
        for (unsigned lane = 0; lane < SESSION_IN_FLIGHT; ++lane) {
            if (e->start_ns >= stall_ends[lane]) {
                stall_ends[lane] = e->start_ns + e->duration_ns;
                return base + lane;
            }
        }
        return base + SESSION_IN_FLIGHT + index;
    }
    return 1u + e->category;
}

static void write_event(FILE *out, const struct session_event *e, uint64_t start_ns, unsigned tid) {
    static const char *const categories[] = {
        "input", "frame", "render", "present", "display", "skip", "stall", "marker",
    };
    fputs("{\"name\":", out);
    string_value(out, e->name);
    fprintf(out, ",\"cat\":\"%s\",\"ph\":\"%c\",\"ts\":",
            categories[e->category], e->instant ? 'i' : 'X');
    microseconds(out, e->start_ns - start_ns);
    if (e->instant) {
        fputs(",\"s\":\"t\"", out);
    } else {
        fputs(",\"dur\":", out);
        microseconds(out, e->duration_ns);
    }
    fprintf(out, ",\"pid\":1,\"tid\":%u,\"args\":{", tid);
    bool first = true;
    if (e->id.window) {
        field(out, &first, "window");
        fprintf(out, "%" PRIu32, e->id.window);
    }
    if (e->id.frame) {
        field(out, &first, "frame");
        fprintf(out, "%" PRIu32, e->id.frame);
    }
    if (e->cpu_ns) {
        field(out, &first, "cpu_us");
        microseconds(out, e->cpu_ns);
    }
    if (e->category == SESSION_FRAME) {
        if (e->planned_start_ns && e->planned_start_ns >= start_ns) {
            field(out, &first, "planned_start_us");
            microseconds(out, e->planned_start_ns - start_ns);
        }
    } else if (e->reason) {
        field(out, &first, "reason");
        string_value(out, e->reason);
    }
    if (e->category == SESSION_RENDER) {
        if (e->detail.renderer) {
            field(out, &first, "renderer");
            string_value(out, e->detail.renderer);
        }
    } else if (e->detail.input_ns && e->detail.input_ns >= start_ns) {
        field(out, &first, "input_us");
        microseconds(out, e->detail.input_ns - start_ns);
        if (e->category == SESSION_PRESENT) {
            field(out, &first, "input_to_present_us");
            microseconds(out, e->start_ns - e->detail.input_ns);
        } else if (e->category == SESSION_DISPLAY) {
            field(out, &first, "input_to_screen_us");
            microseconds(out, e->start_ns - e->detail.input_ns + e->duration_ns);
        }
    }
    if (e->refresh_ns) {
        field(out, &first, "refresh_us");
        microseconds(out, e->refresh_ns);
    }
    if (e->estimated) {
        field(out, &first, "estimated");
        fputs("true", out);
    }
    fputs("}}", out);
}

static bool write_recording(FILE *out, const struct session_recording *r) {
    fputs("{\"wui_tk\":{\"version\":1,\"duration_us\":", out);
    microseconds(out, r->duration_ns);
    fprintf(out, ",\"capacity\":%zu,\"dropped\":%" PRIu64 "},\"traceEvents\":[",
            r->capacity, r->dropped);
    uint64_t stall_ends[SESSION_IN_FLIGHT] = {0};
    for (size_t i = 0, index = r->first; i < r->count; ++i) {
        fputs(i ? ",\n" : "\n", out);
        const struct session_event *e = &r->events[index];
        write_event(out, e, r->start_ns, trace_lane(e, stall_ends, (unsigned)i));
        if (ferror(out)) {
            return false;
        }
        if (++index == r->capacity) {
            index = 0;
        }
    }
    return fputs("\n]}\n", out) >= 0 && !ferror(out);
}

#ifndef _WIN32
/* Gives the finished file temp the name path unless path exists. */
static bool publish_new(const char *temp, const char *path) {
    if (link(temp, path) == 0) {
        unlink(temp);
        return true;
    }
    if (errno != EPERM && errno != EOPNOTSUPP && errno != ENOSYS) {
        return false;
    }
    /* FAT, exFAT, and some network file systems have no hard links. Reserve the name first, so
     * that the rename can only replace the empty file created here. */
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) {
        return false;
    }
    close(fd);
    if (rename(temp, path) == 0) {
        return true;
    }
    int error = errno;
    unlink(path);
    errno = error;
    return false;
}
#endif

/* Publish the complete file in its destination directory without a
 * check-then-replace race. A failed write leaves the recording available. */
static bool save_new(const char *path, char *temp, const struct session_recording *r) {
#ifdef _WIN32
    wchar_t *name = wui_tk_win32_wide(path);
    wchar_t *part = wui_tk_win32_wide(temp);
    FILE *out = NULL;
    if (name && part && _wmktemp_s(part, wcslen(part) + 1u) == 0) {
        (void)_wfopen_s(&out, part, L"wbx");
    }
#else
    int fd = mkstemp(temp);
    FILE *out = fd < 0 ? NULL : fdopen(fd, "wb");
    if (!out && fd >= 0) {
        int error = errno;
        close(fd);
        unlink(temp);
        errno = error;
    }
#endif
    bool ok = false;
    if (out) {
        ok = write_recording(out, r);
        int error = ok ? 0 : errno;
        if (fclose(out) != 0 && ok) {
            ok = false;
            error = errno;
        }
#ifdef _WIN32
        if (ok && _wrename(part, name) != 0) {
            ok = false;
            error = errno;
        }
        if (!ok) {
            _wremove(part);
        }
#else
        if (ok && !publish_new(temp, path)) {
            ok = false;
            error = errno;
        }
        if (!ok) {
            unlink(temp);
        }
#endif
        if (!ok) {
            errno = error;
        }
    }
#ifdef _WIN32
    free(part);
    free(name);
#endif
    return ok;
}

wui_tk_status wui_tk_session_save(const wui_tk_session *s, const char *path) {
    if (!s || !path || !*path || s->recording.running || !s->recording.events) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    static const char suffix[] = ".part-XXXXXX";
    size_t n = strlen(path);
    if (n > SIZE_MAX - sizeof(suffix)) {
        return WUI_TK_ERR_OVERFLOW;
    }
    char *temp = malloc(n + sizeof(suffix));
    if (!temp) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    memcpy(temp, path, n);
    memcpy(temp + n, suffix, sizeof(suffix));
    bool ok = save_new(path, temp, &s->recording);
    free(temp);
    return ok ? WUI_TK_OK : WUI_TK_ERR_IO;
}
