/* Platform, filesystem, process, options, JSON writer, signals, and host observer APIs. */

#ifndef WUI_TK_PLATFORM_H
#define WUI_TK_PLATFORM_H

#include "wui_tk/geom.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"

#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifndef _WIN32
#  include <sys/types.h>
typedef pid_t wui_tk_pid_t;
#else
typedef intptr_t wui_tk_pid_t;
#endif

#ifdef __cplusplus
extern "C" {
#endif


#define WUI_TK_TEXT_LIMIT_INPUT (16u * 1024u * 1024u)
#define WUI_TK_TEXT_LIMIT_INPUT_MAX WUI_TK_TEXT_LIMIT_INPUT


#define WUI_TK_APP_IDENTITY_PATH_MAX 4096

/* Identity of one application: its app ID, config/cache directories, and installed data directory.
 * Zero-initialized {0} is valid and names nothing. */
typedef struct wui_tk_app_identity {
    char id[128];
    char config_dir[WUI_TK_APP_IDENTITY_PATH_MAX];
    char cache_dir[WUI_TK_APP_IDENTITY_PATH_MAX];
    char data_dir[WUI_TK_APP_IDENTITY_PATH_MAX];
} wui_tk_app_identity;

/* Fills out for app_id after zeroing it. Returns false when app_id is NULL/empty or paths fail. */
WUI_TK_EXPORT bool wui_tk_app_identity_init(wui_tk_app_identity *out, const char *app_id);

/* Builds "<config_dir>/<rel>" into out. Returns false when config_dir is empty or path overflows. */
WUI_TK_EXPORT bool wui_tk_app_identity_config_path(
    const wui_tk_app_identity *identity,
    char *out,
    size_t sz,
    const char *rel);

/* Builds "<cache_dir>/<rel>" into out. Returns false when cache_dir is empty or path overflows. */
WUI_TK_EXPORT bool wui_tk_app_identity_cache_path(
    const wui_tk_app_identity *identity,
    char *out,
    size_t sz,
    const char *rel);

/* Builds "<data_dir>/<rel>" into out. Returns false when data_dir is empty or path overflows. */
WUI_TK_EXPORT bool wui_tk_app_identity_data_path(
    const wui_tk_app_identity *identity,
    char *out,
    size_t sz,
    const char *rel);

/* Borrows identity as the process-wide current application identity (must outlive process use). */
WUI_TK_EXPORT void wui_tk_app_identity_set_current(const wui_tk_app_identity *identity);

/* Returns the current borrowed application identity, or NULL if unset. */
WUI_TK_EXPORT const wui_tk_app_identity *wui_tk_app_identity_current(void);


/* Reads a regular file (< 1 MiB) into a heap-allocated NUL-terminated buffer; caller frees. */
WUI_TK_EXPORT char *wui_tk_file_read(const char *path, const char *what);

/* Creates path and its parent directories for writing; logs errors with tag prefix. */
WUI_TK_EXPORT FILE *wui_tk_fs_create(const char *tag, const char *path);

/* Resolves XDG_CONFIG_HOME (falling back to "<home>/.config"). */
WUI_TK_EXPORT bool wui_tk_path_xdg_config_home(char *out, size_t sz);

/* Resolves XDG_CACHE_HOME (falling back to "<home>/.cache"). */
WUI_TK_EXPORT bool wui_tk_path_xdg_cache_home(char *out, size_t sz);

/* Builds "<xdg_config_home>/<file>" into out. */
WUI_TK_EXPORT bool wui_tk_path_xdg_config_path(char *out, size_t sz, const char *file);

/* Creates all missing parent directories of path. */
WUI_TK_EXPORT bool wui_tk_path_mkdir_parents(const char *path);

/* Callback invoked for each non-empty, non-comment line in a flat key=value config file. */
typedef void (*wui_tk_config_kv_fn)(
    void *ctx,
    const char *path,
    int line,
    const char *key,
    const char *val);

/* Parses a flat key=value config file, invoking fn for each entry. */
WUI_TK_EXPORT bool wui_tk_config_parse_file(const char *path, wui_tk_config_kv_fn fn, void *ctx);


struct wui_tk_opt;

typedef enum wui_tk_opt_kind {
    WUI_TK_OPT_KIND_TEXT = 0,
    WUI_TK_OPT_KIND_NUMBER = 1,
    WUI_TK_OPT_KIND_COLOR = 2,
    WUI_TK_OPT_KIND_CHOICE = 3
} wui_tk_opt_kind;

typedef struct wui_tk_opt_type {
    bool (*parse)(const struct wui_tk_opt *o, const char *val, void *field);
    void (*format)(const struct wui_tk_opt *o, const void *field, char *buf, size_t n);
    void (*release)(void *field);
    const char *(*choice)(const struct wui_tk_opt *o, size_t index);
    size_t size;
    wui_tk_opt_kind kind;
} wui_tk_opt_type;

typedef struct wui_tk_opt {
    const char *key;
    const char *doc;
    const char *example;
    const wui_tk_opt_type *type;
    size_t off;
    int min;
    int max;
    const wui_tk_enum_name *names;
    bool unlisted;
} wui_tk_opt;

/* Option type for a const char * field: parsing copies the value string into the field and release frees the copy. */
WUI_TK_EXPORT extern const wui_tk_opt_type WUI_TK_OPT_TYPE_TEXT;
/* Option type for an int field: parsing accepts a decimal integer within the option minimum and maximum. */
WUI_TK_EXPORT extern const wui_tk_opt_type WUI_TK_OPT_TYPE_INT;
/* Option type for a size field stored as int: parsing accepts 0 regardless of range and any other decimal integer
 * within the option minimum and maximum. */
WUI_TK_EXPORT extern const wui_tk_opt_type WUI_TK_OPT_TYPE_SIZE;
/* Option type for a bool field: parsing accepts true, yes, on, and 1 as true and false, no, off, and 0 as false. */
WUI_TK_EXPORT extern const wui_tk_opt_type WUI_TK_OPT_TYPE_BOOL;
/* Option type for a bool field storing the negation of the parsed boolean word, formatted as the opposite word. */
WUI_TK_EXPORT extern const wui_tk_opt_type WUI_TK_OPT_TYPE_NOT_BOOL;
/* Option type for an int field: parsing matches a name in the option names table case-insensitively and stores
 * the associated value. */
WUI_TK_EXPORT extern const wui_tk_opt_type WUI_TK_OPT_TYPE_ENUM;

typedef struct wui_tk_opts_spec {
    const wui_tk_opt *table;
    size_t count;
    size_t size;
    void (*defaults)(void *base);
    const char *(*name)(void);
    const char *env_prefix;
    const char *config_env;
    const char *config_file;
    const char *file_note;
    const char *usage_tail;
} wui_tk_opts_spec;

typedef struct wui_tk_opts_option {
    const char *key;
    const char *doc;
    wui_tk_opt_kind kind;
    int min;
    int max;
} wui_tk_opts_option;

/* Loads options from defaults, config file, environment, and argv. Returns 0, 1 (help), or 2 (error). */
WUI_TK_EXPORT int wui_tk_options_load(
    const wui_tk_opts_spec *spec,
    void *base,
    int argc,
    char **argv,
    char **config_path);

/* Releases heap-allocated option fields in base. */
WUI_TK_EXPORT void wui_tk_options_destroy(const wui_tk_opts_spec *spec, void *base);

/* Deep-copies option struct src into dst. */
WUI_TK_EXPORT bool wui_tk_options_copy(const wui_tk_opts_spec *spec, void *dst, const void *src);

/* Parses and sets a single option key in base. */
WUI_TK_EXPORT bool wui_tk_options_set(
    const wui_tk_opts_spec *spec,
    void *base,
    const char *key,
    const char *val);

/* Validates a string value for key without mutating an option struct. */
WUI_TK_EXPORT bool wui_tk_options_validate(
    const wui_tk_opts_spec *spec,
    const char *key,
    const char *val);

/* Formats the current value of key in base into out. */
WUI_TK_EXPORT bool wui_tk_options_format(
    const wui_tk_opts_spec *spec,
    const void *base,
    const char *key,
    char *out,
    size_t size);

/* Atomically updates or appends the given keys in path while preserving comments and other keys. */
WUI_TK_EXPORT bool wui_tk_options_save(
    const wui_tk_opts_spec *spec,
    const void *base,
    const char *path,
    const char *const *keys,
    size_t count);

/* Writes a commented default config file to out. */
WUI_TK_EXPORT void wui_tk_options_write_default(
    const wui_tk_opts_spec *spec,
    const void *base,
    FILE *out);

/* Returns the count of non-unlisted options in spec. */
WUI_TK_EXPORT size_t wui_tk_options_count(const wui_tk_opts_spec *spec);

/* Retrieves metadata for the index-th non-unlisted option. */
WUI_TK_EXPORT bool wui_tk_options_at(
    const wui_tk_opts_spec *spec,
    size_t index,
    wui_tk_opts_option *out);

/* Returns the index-th valid choice string for key, or NULL when out of range. */
WUI_TK_EXPORT const char *wui_tk_options_choice_at(
    const wui_tk_opts_spec *spec,
    const char *key,
    size_t index);


/* Incremental JSON document writer. Zero-initialized {0} is valid. */
typedef struct wui_tk_json_writer {
    char *buf;
    size_t len;
    size_t cap;
    uint8_t *stack;
    int depth;
    int depth_cap;
    bool has_root;
    bool expect_val;
    bool failed;
} wui_tk_json_writer;

/* Appends the start of a JSON object as the next value in j. */
WUI_TK_EXPORT void wui_tk_json_obj_begin(wui_tk_json_writer *j);
/* Appends the end of the current JSON object in j. */
WUI_TK_EXPORT void wui_tk_json_obj_end(wui_tk_json_writer *j);
/* Appends the start of a JSON array as the next value in j. */
WUI_TK_EXPORT void wui_tk_json_arr_begin(wui_tk_json_writer *j);
/* Appends the end of the current JSON array in j. */
WUI_TK_EXPORT void wui_tk_json_arr_end(wui_tk_json_writer *j);
/* Appends the escaped member name key and ':' to the current object in j in preparation for a member value.
 * A NULL key is written as an empty string. */
WUI_TK_EXPORT void wui_tk_json_key(wui_tk_json_writer *j, const char *key);

/* Appends s as an escaped JSON string value in j. A NULL s appends a JSON null. */
WUI_TK_EXPORT void wui_tk_json_str(wui_tk_json_writer *j, const char *s);
/* Appends len bytes of s as an escaped JSON string value in j. A NULL s appends a JSON null.
 * Invalid UTF-8 in s marks j as failed. */
WUI_TK_EXPORT void wui_tk_json_strn(wui_tk_json_writer *j, const char *s, size_t len);
/* Appends v as a decimal JSON number in j. */
WUI_TK_EXPORT void wui_tk_json_int(wui_tk_json_writer *j, int64_t v);
/* Appends v as a decimal JSON number in j. */
WUI_TK_EXPORT void wui_tk_json_uint(wui_tk_json_writer *j, uint64_t v);
/* Appends v as a JSON string containing '0x' followed by the lowercase hexadecimal digits of v in j. */
WUI_TK_EXPORT void wui_tk_json_hex(wui_tk_json_writer *j, uint64_t v);
/* Appends a finite v as a JSON number in j and a non-finite v as a JSON null. */
WUI_TK_EXPORT void wui_tk_json_double(wui_tk_json_writer *j, double v);
/* Appends true or false as a JSON boolean value in j according to v. */
WUI_TK_EXPORT void wui_tk_json_bool(wui_tk_json_writer *j, bool v);
/* Appends a JSON null value in j. */
WUI_TK_EXPORT void wui_tk_json_null(wui_tk_json_writer *j);
/* Appends the completed document in source as the next value in j and resets source to empty.
 * Appends a JSON null when source has no root value. */
WUI_TK_EXPORT void wui_tk_json_append(wui_tk_json_writer *j, wui_tk_json_writer *source);

/* Appends r as a JSON array [x, y, width, height] in j. */
WUI_TK_EXPORT void wui_tk_json_rect(wui_tk_json_writer *j, wui_tk_rect2i r);
/* Appends v as a JSON array [x, y] in j. */
WUI_TK_EXPORT void wui_tk_json_vec(wui_tk_json_writer *j, wui_tk_vec2i v);
/* Appends i as a JSON object with keys 't', 'r', 'b', and 'l' holding top, right, bottom, and left in j. */
WUI_TK_EXPORT void wui_tk_json_insets(wui_tk_json_writer *j, wui_tk_insets2i i);

/* Serializes the completed JSON document into a heap string (caller frees) and resets j. */
WUI_TK_EXPORT char *wui_tk_json_take(wui_tk_json_writer *j, size_t *len);

/* Frees all resources owned by j and resets it to {0}. */
WUI_TK_EXPORT void wui_tk_json_reset(wui_tk_json_writer *j);


/* On POSIX platforms, clears the signal mask of the calling thread and restores the default dispositions
 * of SIGPIPE and SIGHUP. */
WUI_TK_EXPORT void wui_tk_proc_child_unblock_signals(void);
/* On POSIX platforms, runs argv[0] with arguments argv in a new session detached from the caller.
 * Does nothing when argv or argv[0] is NULL. */
WUI_TK_EXPORT void wui_tk_proc_spawn_detached(char *const argv[]);
/* Creates a pipe in fds with close-on-exec and nonblocking flags on both ends. Returns 0 on success and -1 on
 * failure. */
WUI_TK_EXPORT int wui_tk_proc_nonblocking_pipe(int fds[2]);
/* Closes rd_fd and wr_fd when nonnegative, closing a shared descriptor only once. */
WUI_TK_EXPORT void wui_tk_proc_eventfd_close(int rd_fd, int wr_fd);
/* Returns the home directory path from the environment, falling back to the password entry on POSIX platforms.
 * The returned pointer is borrowed and must not be freed. Returns NULL when no home directory is available. */
WUI_TK_EXPORT const char *wui_tk_proc_home_dir(void);

/* Child process with nonblocking close-on-exec standard stream pipes. Zero-initialized {0} is empty. */
typedef struct wui_tk_proc_child {
    wui_tk_pid_t pid;
    int in_fd;
    int out_fd;
    int err_fd;
} wui_tk_proc_child;

/* On POSIX platforms, spawns argv[0] with arguments argv with pipes for the standard streams of the child and
 * stores the child pid and the parent ends of the pipes in child. Returns 0 on success and -1 with errno set on
 * failure. */
WUI_TK_EXPORT int wui_tk_proc_spawn(char *const argv[], wui_tk_proc_child *child);
/* Waits for the child process in child to terminate, storing the wait status in *status when status is not NULL.
 * Returns 0 when the child is reaped and -1 on failure. */
WUI_TK_EXPORT int wui_tk_proc_wait(wui_tk_proc_child *child, int *status);
/* Polls the child process in child without blocking, storing the wait status in *status when status is not NULL
 * and the child has terminated. Returns 1 when the child is reaped, 0 while the child is still running, and -1
 * on failure. */
WUI_TK_EXPORT int wui_tk_proc_reap(wui_tk_proc_child *child, int *status);
/* Closes the standard-stream pipe descriptors held in child and sets them to -1, without waiting for or
 * terminating the child process. Does nothing when child is NULL or holds no valid pid. */
WUI_TK_EXPORT void wui_tk_proc_child_close(wui_tk_proc_child *child);


#ifdef __linux__
#  define wui_tk_platform_madv_dontfork(p, n) madvise((p), (n), MADV_DONTFORK)
#  define wui_tk_platform_madv_nohugepage(p, n) madvise((p), (n), MADV_NOHUGEPAGE)
#  define WUI_TK_PLATFORM_CLOCK_COARSE CLOCK_MONOTONIC_COARSE
#else
#  define wui_tk_platform_madv_dontfork(p, n) ((void)(p), (void)(n))
#  define wui_tk_platform_madv_nohugepage(p, n) ((void)(p), (void)(n))
#  define WUI_TK_PLATFORM_CLOCK_COARSE CLOCK_MONOTONIC
#endif

#ifndef MAP_ANONYMOUS
#  ifdef MAP_ANON
#    define WUI_TK_MAP_ANONYMOUS MAP_ANON
#  else
#    define WUI_TK_MAP_ANONYMOUS 0x1000
#  endif
#else
#  define WUI_TK_MAP_ANONYMOUS MAP_ANONYMOUS
#endif

/* Returns the readable wakeup descriptor and stores the writable one in *wr_fd
 * if supplied. On Windows both are the same manual-reset event. Convert with
 * LongToHandle and call SetEvent or ResetEvent. Close the pair with
 * wui_tk_proc_eventfd_close. Both values are -1 on failure. */
WUI_TK_EXPORT int wui_tk_platform_eventfd(int *wr_fd);
/* Writes the NUL-terminated path of the running executable into out with size n. Returns 0 on success and -1
 * when out is NULL, n is 0, the path is unavailable, or n is too small. */
WUI_TK_EXPORT int wui_tk_platform_exe_path(char *out, size_t n);
/* Writes the NUL-terminated platform resource directory into out with size n. Returns 0 on success and -1 when
 * out is NULL, n is 0, no resource directory is available, or n is too small. */
WUI_TK_EXPORT int wui_tk_platform_resource_dir(char *out, size_t n);
/* Writes the platform default locale name into out with size n, truncating to fit when n is too small for the name. */
WUI_TK_EXPORT void wui_tk_platform_locale_default(char *out, size_t n);
/* Returns true when loc is a nonempty locale name accepted by the platform locale lookup. */
WUI_TK_EXPORT bool wui_tk_platform_locale_valid(const char *loc);
/* Returns a heap array of heap locale name strings and stores the count in *count when count is not NULL.
 * The caller frees each string and then the array. Returns NULL when count is NULL or no list can be built. */
WUI_TK_EXPORT char **wui_tk_platform_locales_list(size_t *count);
/* Closes every file descriptor numbered at least first that the platform can close. */
WUI_TK_EXPORT void wui_tk_platform_close_fds_from(int first);
/* Requests platform-specific reservation of high-numbered file descriptors. */
WUI_TK_EXPORT void wui_tk_platform_reserve_fds(void);
/* Marks the calling thread interactive on platforms that support a thread priority hint. */
WUI_TK_EXPORT void wui_tk_platform_thread_interactive(void);
/* Opens url with the platform default handler when the scheme of url is http, https, ftp, or mailto.
 * Does nothing when url is NULL or has any other scheme. */
WUI_TK_EXPORT void wui_tk_platform_open_url(const char *url);
/* Posts a platform desktop notification with title title and body body. */
WUI_TK_EXPORT void wui_tk_platform_notify(const char *title, const char *body);
/* Plays the platform system bell sound where the platform provides one. */
WUI_TK_EXPORT void wui_tk_platform_bell(void);
/* Returns true when the platform reports a high-contrast preference and false when no such preference is reported. */
WUI_TK_EXPORT bool wui_tk_platform_prefers_high_contrast(void);

/* Returns the operating system double-click interval in milliseconds, within
 * the inclusive range 1 to 10000. Returns 0 when the system setting is
 * unavailable or outside that range. */
WUI_TK_EXPORT uint32_t wui_tk_platform_double_click_ms(void);


struct sigaction;

/* Sets signal disposition to SIG_IGN, optionally saving previous action in *old. */
WUI_TK_EXPORT bool wui_tk_signal_ignore(int signo, struct sigaction *old);

/* Restores signal disposition from *old. */
WUI_TK_EXPORT void wui_tk_signal_restore(int signo, const struct sigaction *old);


/* Presentation synchronized to the display vertical blanking interval: presented_ns is a
 * vertical-blank-aligned display time, and the frame did not tear. */
#define WUI_TK_HOST_PRESENT_VSYNC         (1u << 0)
/* Presentation timestamp derived from a hardware display clock. */
#define WUI_TK_HOST_PRESENT_HW_CLOCK      (1u << 1)
/* Presentation completion confirmed by hardware scanout feedback. */
#define WUI_TK_HOST_PRESENT_HW_COMPLETION (1u << 2)
/* Frame buffer scanned out directly without compositor composition copies. */
#define WUI_TK_HOST_PRESENT_ZERO_COPY     (1u << 3)
/* Content shown at a constant refresh rate; refresh_ns is its refresh interval. */
#define WUI_TK_HOST_PRESENT_FIXED_RATE    (1u << 4)
/* Content shown at a variable refresh rate; refresh_ns is the shortest interval. */
#define WUI_TK_HOST_PRESENT_VARIABLE_RATE (1u << 5)
/* Estimated presentation timestamp: presented_ns is when the platform handled the frame, not
 * when the frame reached the display, and VSYNC, HW_CLOCK, and HW_COMPLETION are clear. */
#define WUI_TK_HOST_PRESENT_ESTIMATED     (1u << 8)
/* Frame that the host stopped tracking without a display report, because the platform gives
 * no feedback, the present failed or did not complete in time, or the window, swapchain, or
 * display was destroyed or lost; discarded is true. */
#define WUI_TK_HOST_PRESENT_UNTRACKED     (1u << 9)

/* Display presentation report delivered to wui_tk_host_observer.on_presented. Both
 * presented_ns and received_ns are nanoseconds in the wui_tk_time_now_ns() clock:
 * CLOCK_MONOTONIC on Linux and macOS, and QueryPerformanceCounter on Windows. discarded is
 * true exactly when presented_ns is 0. */
typedef struct wui_tk_host_presentation {
    /* Value that begin_present() returned for the frame, or 0 when begin_present() returned
     * 0 or is NULL. */
    uint64_t token;
    /* Time when the frame's first pixels reached the display, or 0 when discarded is true.
     * With WUI_TK_HOST_PRESENT_ESTIMATED, the time when the platform handled the frame. */
    uint64_t presented_ns;
    /* Time when the presentation feedback arrived. */
    uint64_t received_ns;
    /* Refresh interval in nanoseconds reported with the frame, which is the shortest interval
     * under a variable refresh rate; the window's frame interval when the platform reports no
     * interval; 0 when neither is known. */
    uint32_t refresh_ns;
    /* Bitmask of WUI_TK_HOST_PRESENT_* presentation properties. */
    uint32_t flags;
    /* True when the frame has no presentation time: the platform dropped the frame (flags
     * omit WUI_TK_HOST_PRESENT_UNTRACKED), or the host stopped tracking the frame (flags
     * include WUI_TK_HOST_PRESENT_UNTRACKED). */
    bool discarded;
} wui_tk_host_presentation;

/* Host-agnostic telemetry callback table for window state, key press, and display
 * presentation events. Zero-initialized {0} disables all notifications. Every callback
 * pointer is optional; a NULL callback skips that notification. Keep userdata valid until
 * the observer is detached or replaced, or until the host or application runner exits. */
typedef struct wui_tk_host_observer {
    /* Runs on the UI thread once with focused == true when a window opens already focused,
     * and on subsequent focus transitions. Does not run when a window opens unfocused or
     * when a repeated event reports the current focus state. */
    void (*on_focus)(void *userdata, bool focused);
    /* Runs on the UI thread when a window opens and on window state updates; callbacks can
     * receive repeated notifications with the same fullscreen value. */
    void (*on_fullscreen)(void *userdata, bool fullscreen);
    /* Runs on the UI thread on an initial key press only (excludes key repeat and release). */
    void (*on_key_input)(void *userdata);
    /* Runs on the UI thread once for each frame that the host tracks, after the application
     * built the frame and before the host or renderer queues the frame for display, and
     * returns an opaque caller token that the matching on_presented report carries. Frames
     * for which begin_present returns 0 or is NULL still report. */
    uint64_t (*begin_present)(void *userdata);
    /* Runs once for each frame that the host tracks, while the observer that was current
     * when the host began tracking the frame stays installed, on the UI thread or on a
     * presentation feedback thread. On macOS, a drawable that Core Animation releases
     * without running its presented handler produces no report. Must be thread-safe, must
     * return promptly, and must not call host, window, or renderer APIs, including the call
     * that replaces or detaches this observer. */
    void (*on_presented)(void *userdata, const wui_tk_host_presentation *info);
    /* Caller-owned context pointer passed as the first argument to every callback. */
    void *userdata;
} wui_tk_host_observer;

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_PLATFORM_H */
