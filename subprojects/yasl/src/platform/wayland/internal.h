#ifndef YASL_PRIVATE_WAYLAND_INTERNAL_H
#define YASL_PRIVATE_WAYLAND_INTERNAL_H

#define _GNU_SOURCE

#include "common/backend.h"
#include "common/scale.h"
#include "common/timing.h"
#include "clipboard.h"
#include "platform/linux/xkb_compose.h"

#include <wayland-client.h>
#include <wayland-cursor.h>
#if YASL_HAS_WAYLAND_EGL
#include "platform/linux/egl.h"
#endif
#include "protocols/xdg-shell-client-protocol.h"
#include "protocols/xdg-decoration-client-protocol.h"
#include "protocols/cursor-shape-v1-client-protocol.h"
#include "protocols/fractional-scale-v1-client-protocol.h"
#include "protocols/viewporter-client-protocol.h"
#include "protocols/tablet-v2-client-protocol.h"
#include "protocols/text-input-unstable-v3-client-protocol.h"
#include "protocols/tearing-control-v1-client-protocol.h"
#include "protocols/presentation-time-client-protocol.h"
#include "protocols/fifo-v1-client-protocol.h"
#include "protocols/commit-timing-v1-client-protocol.h"
#include "protocols/xdg-toplevel-drag-v1-client-protocol.h"
#include "protocols/primary-selection-unstable-v1-client-protocol.h"
#include "protocols/relative-pointer-unstable-v1-client-protocol.h"
#include "protocols/pointer-constraints-unstable-v1-client-protocol.h"
#include "protocols/xdg-output-unstable-v1-client-protocol.h"

#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <time.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/timerfd.h>
#include <unistd.h>

#define NBUF 3

struct wayland_surface;
struct tablet_tool;
struct tablet_device;
struct tablet_pad;

struct buffer {
    struct wayland_surface *owner;
    struct wl_shm_pool *pool;
    struct wl_buffer *proxy;
    uint32_t *pixels;
    size_t capacity;
    int width, height;
    /* WL_SHM_FORMAT_* of proxy. */
    uint32_t format;
    bool busy;
    bool presented;
    /* The regions where pixels differs from the last committed frame: n is -1 when any
     * pixel can differ, and 0 when pixels contains that frame. */
    struct yasl_private_damage_list stale;
};

struct wl_conn_output {
    struct wayland_display *conn;
    struct wl_output *proxy;
    struct zxdg_output_v1 *xdg_output;
    struct wl_conn_output *next;
    uint64_t mask;
    uint32_t name;
    int32_t scale, pending_scale;
    uint32_t refresh_ns, pending_refresh_ns;
    /* Geometry and mode of the output, for the monitor queries. */
    int32_t x, y, physical_width_mm, physical_height_mm;
    int32_t width, height, transform;
    /* Fractional logical bounds from zxdg_output_v1, when advertised. */
    int32_t logical_x, logical_y, logical_width, logical_height;
    bool has_logical_pos, has_logical_size;
    /* A done event commits the fields above; this marks them as changed. */
    bool geometry_changed;
    /* The compositor sent the state of the output, so the queries list it. */
    bool ready;
    char label[YASL_MONITOR_NAME_MAX];
};

struct pending_press {
    struct wayland_surface *surface;
    struct yasl_private_vector2i pos;
    struct yasl_private_vector2d precise;
    uint64_t time_ns;
    int button;
    bool release;
};

struct press_queue {
    struct pending_press *ev;
    size_t n, capacity;
};

struct drag_icon {
    struct wl_surface *surface;
    struct wl_buffer *buffer;
    struct wl_shm_pool *pool;
    struct wp_viewport *viewport;
    void *mapping;
    size_t size;
    int fd;
};

#ifndef likely
#define likely(x)   __builtin_expect(!!(x), 1)
#endif
#ifndef unlikely
#define unlikely(x) __builtin_expect(!!(x), 0)
#endif

struct conn_drag {
    struct wl_data_source *source;
    struct xdg_toplevel_drag_v1 *toplevel;
    struct drag_icon icon;
    struct yasl_private_drag_listener listener;
    void *ud;
    struct seat *seat;
    uint32_t scale_120;
    bool dropped;
    bool carrying;
};

struct tablet_tool {
    struct tablet_tool *next;
    struct seat *seat;
    struct zwp_tablet_tool_v2 *proxy;
    struct wp_cursor_shape_device_v1 *shape_dev;
    uint64_t device_id, tool_id;
    double x, y;
    double pressure, tilt_x, tilt_y, rotation, distance, tangential, wheel_degrees;
    uint32_t proximity_serial;
    uint32_t axes_valid, axes_changed, capability_mask;
    unsigned changed_button;
    uint8_t pending_actions[8], pending_buttons[8];
    bool pending_contacts[8];
    uint8_t pending_action_count;
    uint8_t kind;
    bool in_contact, pen_in_proximity;
    bool eraser;
    bool awaiting_motion;
};

struct tablet_device {
    struct tablet_device *next;
    struct zwp_tablet_v2 *proxy;
    uint64_t id;
};

struct tablet_pad {
    struct tablet_pad *next;
    struct zwp_tablet_pad_v2 *proxy;
};

#define SEAT_TOUCH_POINTS 10

struct touch_point {
    struct wayland_surface *surface;
    double x, y;
    int32_t id;
    bool active;
    bool down;
    bool moved;
    bool up;
};

#define IME_SNAPSHOT_COUNT 64
struct ime_snapshot {
    struct wayland_surface *surface;
    char *text;
    uint64_t revision, generation;
    uint32_t serial;
    uint32_t offset, begin, end;
    uint16_t length, cursor;
    bool valid, surrounding;
};

struct seat {
    /* Hot pointers and 64-bit state */
    struct wayland_display *conn;
    struct seat *next;
    struct wl_seat *proxy;
    struct wl_keyboard *keyboard;
    struct wl_pointer *pointer;
    struct wl_touch *touch;
    struct wp_cursor_shape_device_v1 *cursor_shape_dev;
    struct zwp_relative_pointer_v1 *relative_pointer;
    struct wl_surface *cursor_surface;
    struct wp_viewport *cursor_viewport;
    struct zwp_tablet_seat_v2 *tablet_seat;
    struct tablet_tool *tablet_tools;
    struct tablet_device *tablet_devices;
    struct tablet_pad *tablet_pads;
    struct zwp_text_input_v3 *text_input;
    struct ime_snapshot *ime_snapshots;
    struct wl_callback *ime_barrier;
    struct clipboard *clipboard;
    struct xkb_keymap *xkb_keymap;
    struct xkb_state *xkb_state;
    struct yasl_linux_xkb_compose compose;
    uint64_t repeat_started_ns;
    /* Time of the last compositor input event. Zero means no source time. */
    uint64_t event_time_ns;
    uint64_t last_ms_mono_ns;
    uint64_t last_us;
    uint64_t last_us_mono_ns;
    struct wayland_surface *pointer_focus;
    struct wayland_surface *keyboard_focus;
    struct wayland_surface *tablet_focus;
    struct wayland_surface *ime_focus;
    struct wayland_surface *focus_leaving;
    struct wayland_surface *compose_surface;
    struct wayland_surface *press_surface;
    struct wayland_surface *ptr_left;
    struct tablet_tool *tool;
    struct touch_point *touch_primary;
    uint64_t pointer_buttons;
    uint64_t tool_buttons;
    double axis[2], axis_value120[2];
    double axis_pixels[2];
    int64_t axis_discrete[2];
    double touch_scroll_y;

    /* Unrounded device-pixel positions and press queues */
    struct yasl_private_vector2d pointer_precise, ptr_left_precise, tool_precise;
    struct press_queue ptr_presses;
    struct press_queue tool_presses;

    /* 4-byte integers and 4-byte aligned arrays */
    xkb_mod_mask_t input_mod_masks[9];
    struct yasl_private_vector2i pointer_pos;
    struct yasl_private_vector2i ptr_left_pos;
    struct yasl_private_vector2i tool_pos;
    uint32_t ime_serial;
    unsigned ime_history_count;
    uint32_t ime_barrier_serial;
    uint32_t axis_source;
    unsigned axis_phase;
    uint32_t name;
    xkb_mod_index_t mod_alt;
    int repeat_fd, repeat_watch;
    int32_t repeat_rate, repeat_delay;
    uint32_t repeat_key;
    uint32_t input_serial;
    /* Serial of the last key press, or of the press that began the current or last implicit
     * grab. Compositors accept no other serial for a popup grab. */
    uint32_t grab_serial;
    /* Text ownership of the last press of each key, reported on its release. */
    enum yasl_key_text key_text_input[KEY_CNT];
    uint32_t key_consumed_mods[KEY_CNT];
    uint32_t press_serial;
    uint32_t pointer_serial;
    uint32_t last_ms;
    int cursor_shape;
    struct yasl_private_pointer_pen pen;
    int tool_wheel;

    /* Multi-touch state after hot pointer and keyboard state */
    struct touch_point touch_points[SEAT_TOUCH_POINTS];

    /* 1-byte booleans grouped tightly */
    bool ime_deferred, ime_wait_matching;
    bool compose_attempted;
    bool scroll_gesture, axis_stop_pending;
    bool ime_enabled, ime_no_surrounding;
    bool axis_has_value120[2], axis_has_discrete[2];
    bool input_mods_ready;
    bool repeat_held;
    bool motion_pending;
    bool ptr_left_motion;
    bool tool_motion;
    bool touch_pressed;
    bool touch_scrolling;
    bool has_ms_epoch;
    bool has_us_epoch;
};

#include "common/input.h"

struct wayland_display {
    struct yasl_private_display base;
    /* 8-byte pointers & 64-bit masks */
    struct wl_display *wl;
    /* Short lock for egl and for presentation, fifo_mgr, commit_timing_mgr, tearing_mgr, and
     * the presentation clock, which the owner thread writes under this lock. A GL swap on a
     * rendering thread reads the globals, the clock, and egl.mesa_dri under it, and reads the
     * rest of egl under its surface's gl_swap_mutex (gl_make_current_locked explains the
     * ordering). A swap releases this lock before eglSwapBuffers, so the owner thread never
     * waits on native_mutex for a swap to finish. When a thread holds native_mutex together
     * with surface locks, it takes native_mutex after gl_swap_mutex and before fb_mutex, and
     * never together with gl_state_mutex. */
    pthread_mutex_t native_mutex;
#if YASL_HAS_WAYLAND_EGL
    struct yasl_linux_egl_display egl;
#endif
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct wl_conn_output *outputs;
    uint64_t output_masks;
    struct xdg_wm_base *wm_base;
    struct zxdg_decoration_manager_v1 *decor_mgr;
    struct wp_fractional_scale_manager_v1 *scale_mgr;
    struct wp_viewporter *viewporter;
    struct seat *seats;
    struct seat *active_seat;
    struct wl_data_device_manager *data_manager;
    struct zwp_primary_selection_device_manager_v1 *primary_selection_mgr;
    struct wp_cursor_shape_manager_v1 *cursor_shape_mgr;
    struct zwp_relative_pointer_manager_v1 *relative_pointer_mgr;
    struct zwp_pointer_constraints_v1 *pointer_constraints;
    struct wl_cursor_theme *cursor_theme;
    char *cursor_theme_name;
    void *cursor_lib;
    struct {
        struct wl_cursor_theme *(*theme_load)(const char *name, int size, struct wl_shm *shm);
        void (*theme_destroy)(struct wl_cursor_theme *theme);
        struct wl_cursor *(*theme_get_cursor)(struct wl_cursor_theme *theme, const char *name);
        struct wl_buffer *(*image_get_buffer)(struct wl_cursor_image *image);
    } cursor_api;
    struct zwp_tablet_manager_v2 *tablet_mgr;
    struct zwp_text_input_manager_v3 *text_input_mgr;
    struct wp_tearing_control_manager_v1 *tearing_mgr;
    struct wp_presentation *presentation;
    struct wp_fifo_manager_v1 *fifo_mgr;
    struct wp_commit_timing_manager_v1 *commit_timing_mgr;
    struct xkb_context *xkb_ctx;
    struct yasl_loop *loop;
    char *app_id;
    struct xdg_toplevel_drag_manager_v1 *toplevel_drag_mgr;
    struct zxdg_output_manager_v1 *xdg_output_mgr;
    /* Registry names for optional singleton globals so global_remove destroys them cleanly. */
    struct {
        uint32_t decor, scale, viewporter, data, primary, cursor_shape;
        uint32_t rel_ptr, ptr_constraints, tablet, text_input, tearing;
        uint32_t presentation, fifo, commit_timing, toplevel_drag, xdg_output;
    } global_names;
    struct conn_drag drag;
    struct wayland_surface *surfaces;
    struct wayland_surface *dead;
    /* Retries the connection while lost; stale records that the objects still
     * belong to the dead connection until the retry releases them. */
    yasl_private_timer_id reconnect_timer;
    uint64_t reconnect_delay_ns;
    uint64_t next_tool_id;

    /* 4-byte integers */
    int cursor_size;
    int cursor_theme_scale;
    clockid_t pres_clock;
    int watch;
    int depth;

    /* 1-byte booleans */
    bool stale;
    bool owns_loop;
    bool pres_clock_known;
    bool has_dmabuf;
    bool reading;
    bool lost;
    bool cursor_lib_tried;
};

#define FEEDBACK_POOL 16

struct feedback_result {
    uint64_t presented_ns, refresh_ns;
    uint32_t flags;
    uint8_t outcome;
    bool ready;
};

/* A slot of wayland_surface.latency_pool. window is set once at surface creation and is not
 * stored again while the surface exists, so a feedback handler can read it without fb_mutex
 * to reach that lock, even through a slot that another thread reused. proxy is NULL while
 * the slot is free. token is the caller's token, 0 for pacing only. A GL swap creates its
 * entry in_swap: handlers then store the outcome in result for the settle after
 * eglSwapBuffers, which delivers it. */
struct latency_feedback {
    struct wayland_surface *window;
    struct wp_presentation_feedback *proxy;
    struct latency_feedback *next;
    uint64_t token;
    struct feedback_result result;
    bool in_swap;
};

/* The geometry that a GL surface's wl_egl_window has. Mesa allocates a back buffer at the
 * first draw after a swap, at the window's size at that moment, so the buffer of the next swap
 * has this size. That swap acknowledges serial when ack is set and publishes the scale and
 * logical size when publish is set, so neither reaches the compositor with a buffer of another
 * size, with one exception. acked is set once a swap acknowledged a configure of the current
 * xdg_surface; until then, a swap acknowledges a pending configure of another size with this
 * geometry's buffer, because xdg-shell.xml (xdg_surface.error.unconfigured_buffer) forbids a
 * buffer on an xdg_surface that acknowledged no configure. */
struct gl_window_geometry {
    int width, height, logical_width, logical_height;
    uint32_t scale_120, serial;
    bool ack, publish, acked;
};

struct wayland_surface {
    struct yasl_surface base;
    /* 8-byte pointers & 64-bit values */
    struct wayland_display *conn;
    struct wayland_surface *conn_next;
    struct wayland_surface *dead_next;
    struct wayland_surface *parent;
    struct wl_surface *surface;
#if YASL_HAS_WAYLAND_EGL
    struct wl_egl_window *egl_window;
    EGLSurface egl_surface;
    EGLContext egl_context;
    EGLConfig egl_config;
    struct wayland_surface *gl_share;
#endif
    char *title;
    struct xdg_surface *xdg_surface;
    struct xdg_toplevel *toplevel;
    struct xdg_popup *popup;
    struct zxdg_toplevel_decoration_v1 *toplevel_decor;
    struct wp_fractional_scale_v1 *frac_scale;
    struct wp_viewport *viewport;
    char *ime_preedit;
    char *ime_commit;
    char *ime_shown;
    uint64_t ime_shown_revision, ime_shown_generation;
    struct seat *ime_seat;
    struct wp_tearing_control_v1 *tearing_control;
    struct latency_feedback *latency_feedbacks;
    struct wp_fifo_v1 *fifo;
    struct wp_commit_timer_v1 *commit_timer;
    struct wl_callback *frame_cb;
    /* Persistent lock held while relative; lock_seat owns the locked wl_pointer. */
    struct zwp_locked_pointer_v1 *pointer_lock;
    struct seat *lock_seat;
    uint64_t frames_skipped;
    uint64_t outputs;
    uint64_t text_key_id;
    double scale_factor;

    /* 8-byte aligned sub-structures */
    struct input_queue input;
    struct yasl_private_frame_clock clock;
    struct buffer buffers[NBUF];
    struct latency_feedback latency_pool[FEEDBACK_POOL];
    /* Leaf lock for latency_feedbacks, the pool, and, on GL surfaces, the frame clock and
     * variable_rate, which owner-thread handlers write and a GL swap reads. A GL swap takes it
     * briefly and never across eglSwapBuffers, so a swap that blocks in EGL cannot stall the
     * handlers. */
    pthread_mutex_t fb_mutex;
    /* Only GL surfaces use this lock. A swap holds it across eglSwapBuffers; it guards the
     * EGL objects, gl_window, gl_swap_interval, fifo, commit_timer, and tearing_control, so
     * creating or destroying them waits for the swap. Owner-thread event handlers never take
     * it, and no thread holds another YASL lock when it takes this one. */
    pthread_mutex_t gl_swap_mutex;
    /* Only GL surfaces use this lock. It guards closed, configured, the pending configure
     * serial and geometry, gl_geometry_pending, frame_cb, and sample_refresh, which
     * owner-thread handlers and GL swaps both access; no thread holds it across a blocking
     * call. When a thread holds gl_state_mutex together with other locks, it takes
     * gl_state_mutex after gl_swap_mutex and before fb_mutex. */
    pthread_mutex_t gl_state_mutex;

    /* 4-byte aligned sub-structures and integers */
#if YASL_HAS_WAYLAND_EGL
    struct yasl_private_gl_options gl_options;
    struct gl_window_geometry gl_window;
    int gl_swap_interval;
#endif
    struct yasl_private_rect2i content;
    struct yasl_private_rect2i ime_caret;
    struct yasl_private_popup_spec popup_pending_spec;
    uint32_t ime_delete_before, ime_delete_after;
    int ime_cursor_begin;
    enum yasl_private_cursor cursor;
    int ime_cursor_end;
    int ime_shown_begin, ime_shown_end;
    int floating_width, floating_height;
    int cur;
    /* Index of the buffer that holds the last presented frame; valid while
     * has_shown is set. */
    int shown;
    int width, height;
    int logical_width, logical_height;
    int req_width, req_height;
    int bound_width, bound_height;
    uint32_t scale_120;
    uint32_t pending_scale_120;
    uint32_t pending_serial;
    uint32_t popup_pending_token;
    /* Acquires left that skip a large copy, and the length of the last such run. */
    uint8_t sync_skip, sync_backoff;

    /* The visibility probe of a native toplevel: its pending frame callback, the timer that
     * runs after a present committed that callback, and the time of the last callback. */
    struct wl_callback *probe_cb;
    yasl_private_timer_id probe_timer;
    uint64_t probe_done_ns;

    /* 1-byte booleans packed tightly */
    /* The probe found the window hidden. */
    bool probe_hidden;
    bool synced_large;
#if YASL_HAS_WAYLAND_EGL
    bool gl_built;
    /* Held under gl_swap_mutex until a successful swap or surface replacement. */
    bool gl_timestamp_pending;
    /* True when the geometry changed after surface_gl_take_geometry last copied it into
     * gl_window. A swap takes the new geometry before eglSwapBuffers when it preserves the
     * window's size, and otherwise right after eglSwapBuffers, where it also resizes the
     * wl_egl_window. */
    bool gl_geometry_pending;
#endif
    bool tearing;
    /* The last presentation feedback with a converted time reported the variable_rate kind.
     * Written under fb_mutex. */
    bool variable_rate;
    bool has_shown;
    bool size_pending;
    bool popup_spec_pending;
    bool popup_spec_ready;
    bool popup_repositioned;
    bool sample_refresh;
    bool has_pending_serial;
    bool configured;
    bool closed;
    bool destroyed;
    bool opaque;
    /* The application declared every pixel of the CPU buffers opaque
     * (yasl_surface_set_opaque), so they use XRGB8888. */
    bool cpu_opaque;
    bool want_draw;
    bool relative;
    bool pointer_locked;
    bool ime_delete_pending;
    bool direct_acquired;
    atomic_bool frame_in_flight;
};


/* Vtable entry points implemented across Wayland modules and wired in display.c. */
struct yasl_private_display *wayland_display_open(struct yasl_loop *loop,
                                                  const struct yasl_private_display_spec *spec);
void wayland_display_close(struct yasl_private_display *d);
uint32_t wayland_display_caps(const struct yasl_private_display *d);
bool wayland_display_prepare(struct yasl_private_display *d);
void wayland_display_check(struct yasl_private_display *d);
int wayland_display_double_click_ms(const struct yasl_private_display *d);
void *wayland_display_get_native_handle(struct yasl_private_display *d);
int conn_display_monitors(struct yasl_private_display *base, struct yasl_monitor_info *out, int capacity);
bool wayland_display_copy_text(struct yasl_private_display *d, enum yasl_private_selection sel, const char *text);
bool wayland_display_request_paste(struct yasl_private_display *d, enum yasl_private_selection sel,
                                   struct yasl_surface *target, uint64_t request_id);
bool wayland_display_drag_start(struct yasl_private_display *d, struct yasl_surface *origin,
                                const struct yasl_private_drag_image *image,
                                const struct yasl_private_drag_listener *l, void *ud);
void wayland_display_drag_cancel(struct yasl_private_display *d);

struct yasl_surface *wayland_surface_create_toplevel(struct yasl_private_display *d,
                                                     const struct yasl_private_window_spec *spec,
                                                     void *graphics_device);
struct yasl_surface *wayland_surface_create_popup(struct yasl_surface *parent,
                                                  const struct yasl_private_popup_spec *spec);
bool wayland_surface_popup_reposition(struct yasl_surface *popup,
                                      const struct yasl_private_popup_spec *spec);
void wayland_surface_destroy(struct yasl_surface *s);
struct input_queue *wayland_surface_input_queue(struct yasl_surface *s);
bool wayland_surface_set_size(struct yasl_surface *s, struct yasl_private_vector2i size);
bool wayland_surface_set_fullscreen(struct yasl_surface *s, bool enabled);
bool wayland_surface_set_maximized(struct yasl_surface *s, bool enabled);
bool wayland_surface_minimize(struct yasl_surface *s);
bool wayland_surface_start_interactive_move_resize(struct yasl_surface *s, unsigned edges);
void wayland_surface_set_title(struct yasl_surface *s, const char *title);
void wayland_surface_schedule_redraw(struct yasl_surface *s);
bool wayland_surface_frame_in_flight(const struct yasl_surface *s);
/* Arms the compositor callback that paces native FIFO presents without wp_fifo_v1. */
void wayland_surface_prepare_fifo(struct yasl_surface *s);
void wayland_surface_note_present(struct yasl_surface *s);
bool wayland_surface_cpu_acquire(struct yasl_surface *s, struct yasl_private_framebuffer *out);
bool wayland_surface_cpu_commit(struct yasl_surface *s, const struct yasl_private_framebuffer *fb,
                                const struct yasl_private_damage_list *damage);
void wayland_surface_cpu_discard(struct yasl_surface *s);
bool wayland_surface_set_pointer_mode(struct yasl_surface *s, enum yasl_private_pointer_mode mode);
struct yasl_private_geometry wayland_surface_geometry(const struct yasl_surface *s);
struct yasl_private_timing wayland_surface_timing(const struct yasl_surface *s);
void wayland_surface_set_cursor(struct yasl_surface *s, enum yasl_private_cursor cursor);
void wayland_surface_set_background_color(struct yasl_surface *s, uint32_t bg);
void wayland_surface_set_opaque(struct yasl_surface *s, bool opaque);
const char *wayland_surface_ime_preedit(const struct yasl_surface *s);
bool wayland_surface_ime_preedit_cursor(const struct yasl_surface *s, int *begin, int *end);
void wayland_surface_set_ime_caret(struct yasl_surface *s, struct yasl_private_rect2i caret);
bool wayland_surface_update_text_input(struct yasl_surface *s);
bool wayland_surface_drag_carry(struct yasl_surface *s, struct yasl_private_vector2i offset);
bool wayland_surface_place_under_pointer(struct yasl_surface *s, struct yasl_private_vector2i at);
bool wayland_surface_read_pixels(struct yasl_surface *s, uint32_t *out, size_t cap,
                                 struct yasl_private_vector2i *size);
void *wayland_surface_get_native_handle(struct yasl_surface *s);

#if YASL_HAS_WAYLAND_EGL
struct yasl_surface *wayland_surface_create_gl(struct yasl_private_display *d,
                                               const struct yasl_private_window_spec *spec,
                                               const int *attribs, struct yasl_surface *share);
bool wayland_gl_make_current(struct yasl_private_display *d, struct yasl_surface *s);
yasl_private_gl_proc wayland_gl_get_proc_address(struct yasl_private_display *d, const char *name);
bool wayland_gl_swap_interval(struct yasl_private_display *d, struct yasl_surface *s, int interval);
bool wayland_gl_swap_buffers(struct yasl_private_display *d, struct yasl_surface *s, uint64_t token,
                             bool *claimed);
bool wayland_egl_ensure(struct wayland_display *d);
void wayland_egl_display_release(struct wayland_display *d);
void wayland_egl_surface_release(struct wayland_surface *w);
void wayland_egl_window_resize(struct wayland_surface *w, int width, int height);
bool surface_gl_take_geometry(struct wayland_surface *w);
bool surface_build_gl(struct wayland_surface *w);
#endif

/* Display and connection helpers (display.c). */
void wayland_conn_flush(struct wayland_display *c);
void display_arm(struct wayland_display *c);
void display_cancel_read(struct wayland_display *c);
void display_leave(struct wayland_display *c);
void display_flush_surfaces(struct wayland_display *c);
struct wayland_surface *display_find_surface(struct wayland_display *c, struct wl_surface *wl);

/* Output and presentation clock helpers (output.c). */
void output_bind(struct wayland_display *c, struct wl_registry *registry, uint32_t name, uint32_t version);
void output_bind_xdg(struct wayland_display *c, struct wl_conn_output *o);
void output_release_xdg_all(struct wayland_display *c);
bool output_remove(struct wayland_display *c, uint32_t name);
uint64_t conn_output_mask(const struct wayland_display *c, const struct wl_output *proxy);
void conn_destroy_outputs(struct wayland_display *c);
void surface_follow_outputs(struct wayland_surface *w);
void surface_publish_scale(struct wayland_surface *w, int logical_width, int logical_height,
                           uint32_t scale_120);
uint64_t conn_pres_to_mono(const struct wayland_display *c, uint64_t ns);
uint64_t conn_mono_to_pres(const struct wayland_display *c, uint64_t ns);
extern const struct wp_presentation_listener presentation_listener;

/* Surface, shell, and popup helpers (surface.c, popup.c). */
int surface_locks_init(struct wayland_surface *w);
void surface_locks_fini(struct wayland_surface *w);
int surface_build_toplevel(struct wayland_surface *w, bool fullscreen);
void surface_attach_pacing(struct wayland_surface *w);
void surface_release_native(struct wayland_surface *w);
void surface_fail(struct wayland_surface *w);
void surface_apply_size_limits(struct wayland_surface *w);
int surface_init_scaling(struct wayland_surface *w);
void surface_update_opaque_region(struct wayland_surface *w);
int apply_pending_geometry(struct wayland_surface *w);
int surface_apply_configure(struct wayland_surface *w, struct xdg_surface *xdg_surface, uint32_t serial);
bool popup_apply_pending_spec(struct wayland_surface *w);
extern const struct xdg_surface_listener shell_surface_listener;
extern const struct xdg_wm_base_listener wm_base_listener;

/* SHM buffer, frame callback, and presentation feedback helpers (buffer.c). */
bool buffer_size(int width, int height, size_t *bytes);
void buffer_destroy(struct buffer *b);
int buffer_pick_free_index(const struct buffer *bufs, int cur);
bool wayland_surface_arm_frame(struct wayland_surface *w);
/* Returns true if the next commit now has a presentation timestamp. */
bool surface_time_commit(struct wayland_surface *w);
int surface_feedback_init(struct wayland_surface *w);
void surface_feedback_fini(struct wayland_surface *w);
void surface_feedback_destroy(struct wayland_surface *w);
void surface_feedback_lose(struct wayland_surface *w);
void surface_feedback_settle(struct wayland_surface *w, struct latency_feedback *fb, bool swapped);
struct latency_feedback *surface_request_presentation_feedback(struct wayland_surface *w,
                                                               uint64_t token, bool in_swap);

static inline void wl_damage_list(struct wl_surface *s, const struct yasl_private_damage_list *d)
{
    if (d->n < 0) {
        wl_surface_damage_buffer(s, d->bounds.x, d->bounds.y,
                                 d->bounds.width, d->bounds.height);
        return;
    }
    for (int i = 0; i < d->n; i++)
        wl_surface_damage_buffer(s, d->rects[i].x, d->rects[i].y,
                                 d->rects[i].width, d->rects[i].height);
}

static inline struct wayland_surface *surface_root(struct wayland_surface *w)
{
    while (w && w->parent)
        w = w->parent;
    return w;
}

static inline struct yasl_private_vector2d device_precise(const struct wayland_surface *w,
                                                          wl_fixed_t x, wl_fixed_t y)
{
    return (struct yasl_private_vector2d){
        .x = wl_fixed_to_double(x) * w->scale_factor,
        .y = wl_fixed_to_double(y) * w->scale_factor,
    };
}

static inline struct yasl_private_vector2i device_round(struct yasl_private_vector2d p)
{
    return (struct yasl_private_vector2i){.x = (int)lrint(p.x), .y = (int)lrint(p.y)};
}

/* Drag and clipboard callbacks (drag.c, clipboard.c). */
void conn_drag_end(struct wayland_display *c);
void conn_drop_target(struct wayland_display *c, enum yasl_private_drop_event ev,
                      struct wl_surface *on, double x, double y, const char *mime);
void conn_drag_target(struct wayland_display *c, enum yasl_private_drag_event ev,
                      struct wl_surface *on, double x, double y);

/* Seat, pointer, cursor, touch, and tablet helpers (seat.c, pointer.c, cursor.c, touch.c, tablet.c). */
void seat_bind(struct wayland_display *c, struct wl_registry *registry,
               uint32_t name, uint32_t version);
bool seat_remove(struct wayland_display *c, uint32_t name);
void seat_destroy(struct seat *s);
void seat_note_input(struct seat *s, uint32_t serial);
/* Records serial for popup grabs unless another button or contact already holds the implicit
 * grab. Call before registering the press. */
void seat_note_press(struct seat *s, uint32_t serial);
uint64_t seat_time_ms_to_ns(struct seat *s, uint32_t time_ms);
uint64_t seat_time_us_to_ns(struct seat *s, uint64_t time_us);
uint32_t seat_held_press_serial(const struct seat *s);
struct seat *seat_with_held_press(struct wayland_display *c, struct wayland_surface *surface);
void seat_clear_press_if_idle(struct seat *s);
void seat_ensure_text_input(struct seat *s);
void seat_forget_surface(struct seat *s, struct wayland_surface *w);
void seat_clipboard_ensure(struct seat *s);
int display_input_init(struct wayland_display *c);
void push_pointer_at(struct seat *s, struct wayland_surface *w,
                     enum yasl_private_event_type type,
                     struct yasl_private_pointer_event ev, uint64_t time_ns);
void push_pointer(struct seat *s, struct wayland_surface *w,
                  enum yasl_private_event_type type, struct yasl_private_pointer_event ev);

void press_queue_push(struct press_queue *q, struct pending_press ev);
void press_queue_forget(struct press_queue *q, struct wayland_surface *w);
void press_queue_clear(struct press_queue *q);
void seat_pointer_reset(struct seat *s);
void seat_lock_surfaces(struct seat *s);
void surface_lock_preferred(struct wayland_surface *w);
void surface_unlock_pointer(struct wayland_surface *w);
extern const struct wl_pointer_listener pointer_listener;
extern const struct zwp_relative_pointer_v1_listener relative_pointer_listener;

void surface_init_cursor(struct wayland_display *c);
void cursor_theme_release(struct wayland_display *c);
void seat_set_cursor(struct seat *s, struct wayland_surface *w);
void tool_set_cursor(struct tablet_tool *t, enum yasl_private_cursor shape);
void wayland_surface_refresh_cursor(struct wayland_surface *w);

extern const struct wl_touch_listener touch_listener;

void seat_destroy_tablet(struct seat *s);
extern const struct zwp_tablet_seat_v2_listener tablet_seat_listener;

/* Keyboard and IME helpers (keyboard.c, ime.c). */
void keyboard_repeat_stop(struct seat *s);
void keyboard_repeat_sync(struct seat *s);
int keyboard_repeat_init(struct seat *s);
void keyboard_settle_focus(struct wayland_display *c);
bool conn_keyboard_on(const struct wayland_display *c, const struct wayland_surface *w,
                      const struct seat *except);
extern const struct wl_keyboard_listener keyboard_listener;
int seat_modifiers(struct seat *s);
void keyboard_text_reset(struct seat *s);

extern const struct zwp_text_input_v3_listener text_input_listener;
void ime_reset(struct wayland_surface *w);
void ime_snapshots_clear(struct seat *s);

#endif
