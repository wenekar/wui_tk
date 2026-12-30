#ifndef YASL_PRIVATE_BACKEND_H
#define YASL_PRIVATE_BACKEND_H

#include "common/types.h"
#include "common/private_loop.h"
#include "common/private_native.h"
#include "common/input.h"
#include "common/gl_options.h"
#include "common/timing.h"

#include <stdatomic.h>
#include <string.h>

struct yasl_backend_ops;
struct yasl_private_event_state;

void yasl_private_move_trace(const struct yasl_private_display *d,
                             const struct yasl_surface *s, const char *stage,
                             const char *format, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 4, 5)))
#endif
    ;

struct yasl_private_display {
    /* Cache line 0: hot dispatch pointers. */
    const struct yasl_backend_ops *ops;
    void *native_handle;
    struct yasl_loop *loop;
    /* Backend's copy of yasl_private_display_spec.app_id, or NULL; for desktop services. */
    const char *app_id;
    struct yasl_private_event_state *events;
    struct yasl_surface *surfaces;
    /* Set by the public layer, or NULL. pending: an event is ready that the
     * queue does not hold, such as an owed REFRESH. deliver: hand queued events
     * to the application during the loop step. */
    bool (*pending)(struct yasl_private_display *d);
    void (*deliver)(struct yasl_private_display *d);
    /* Cache line 1: flags and atomic offline marker. */
    /* Set by the backend while a native modal loop (macOS live resize) blocks the
     * event loop; refresh callbacks run only then. */
    bool modal;
    /* Set by the backend: a lost connection comes back (Wayland). */
    bool reconnects;
    /* The drag in progress dropped on one of the display's surfaces. */
    bool drag_dropped;
    bool trace_moves;
    /* Connection lost; native handles are unusable until it is restored. Read by GL
     * rendering threads, so it is atomic. */
    atomic_bool offline;
};

struct yasl_surface {
    /* Cache line 0: hot surface identity, geometry, state, and flags. */
    struct yasl_private_display *display;
    uint64_t id;
    struct yasl_surface *event_next;
    struct yasl_surface *parent;
    struct yasl_private_vector2i size;
    uint32_t scale_120;
    uint32_t state; /* Authoritative YASL_PRIVATE_STATE_* bitmask, maintained by the backend. */
    enum yasl_private_presenter presenter;
    uint32_t reported_scale;
    bool refresh_owed;
    /* yasl_surface_request_frame waits for the next frame shown. Each loop
     * step resolves it after the callbacks that present; see backend.c. */
    bool frame_requested;
    bool popup;
    bool text_input_active;
    bool cpu_acquired;
    bool defer_cpu_restore;

    /* Cache line 1: frame pacing state. */
    uint64_t frame_generation;
    uint64_t frames_skipped;
    /* Written by GL presents on a rendering thread. */
    _Atomic uint64_t presented_ns;
    /* When the last frame request was answered. */
    uint64_t frame_answered_ns;

    /* Cache line 2 and later: handles, queues, and cold state. */
    yasl_private_timer_id frame_timer;
    void (*refresh)(struct yasl_surface *);
    void *native_handle;
    void *userdata;
    struct yasl_vulkan_binding *vulkan;
    struct input_queue input;
    struct yasl_private_frame_clock clock;
    struct yasl_private_framebuffer cpu_frame;
    /* The token of the CPU commit in progress, set by yasl_cpu_commit on the
     * owner thread around the backend call. A backend that attaches it to an
     * object that will report the frame zeroes it to claim it. */
    uint64_t cpu_token;
    char *text_surrounding;
    size_t text_length, text_begin, text_end;
    uint64_t text_revision, text_generation;
    yasl_private_timer_id *timers;
    /* yasl_surface_set_drop_types, best first. NULL means "text/uri-list" only. */
    char **drop_types;
    size_t drop_type_count;

    /* The system title bar of a titlebar-overlay toplevel. The backend sets
     * it through yasl_private_surface_notify_titlebar. */
    struct yasl_private_titlebar titlebar;
    /* The areas that yasl_surface_set_titlebar_areas set. The backend reads
     * them on a primary press. */
    struct yasl_private_area *titlebar_areas;
    size_t titlebar_area_count;

    /* Window values last reported through public WINDOW events. */
    struct yasl_private_titlebar reported_titlebar;
    struct yasl_private_vector2i reported_size;
    uint32_t reported_scale_120, reported_state;
    uint32_t bg_color;
    unsigned creation_flags;
    enum yasl_private_pointer_mode pointer_mode;
    unsigned text_purpose;
    int timer_count;
    int timer_capacity;
};

/* Returns the entry of `offered` that the drop types of `s` take first, or NULL
 * to refuse the drag. Backends call it when a drag enters or offers new types,
 * and copy the result into the DROP and DROP_HOVER events. A drop goes to the
 * root surface, so pass the root. */
const char *yasl_private_surface_pick_drop_type(const struct yasl_surface *s,
                                                const char *const *offered, size_t count);
/* Stores a copy of the drop types of `s`, best first; count 0 restores the
 * default. Returns false with errno set on a bad entry or no memory. The
 * public yasl_surface_set_drop_types calls it; tests can call it directly. */
bool yasl_private_surface_set_drop_types(struct yasl_surface *s, const char *const *types,
                                         size_t count);

bool yasl_private_events_open(struct yasl_private_display *d);
void yasl_private_events_close(struct yasl_private_display *d);
int yasl_private_events_error(struct yasl_private_display *d);
/* Whether an event was lost, without reporting it. */
bool yasl_private_events_failed(struct yasl_private_display *d);
bool yasl_private_events_pending(struct yasl_private_display *d);
struct yasl_surface *yasl_private_events_find(struct yasl_private_display *d, uint64_t id);
bool yasl_private_events_register(struct yasl_surface *s);
void yasl_private_events_unregister(struct yasl_surface *s);
bool yasl_private_events_push(struct yasl_private_display *d, struct yasl_surface *queue_owner,
                      const struct yasl_private_event *event);
void yasl_private_surface_notify_configure(struct yasl_surface *s, struct yasl_private_geometry geometry);
void yasl_private_surface_notify_refresh(struct yasl_surface *s);
/* Asks the application to draw `s` before this call returns, through its
 * refresh callback, so that the frame shows together with a change that the
 * backend made to the native surface, such as a new scale. Without a callback,
 * or inside one, it queues a REFRESH. Call it only while the application
 * waits for events: the callback must not run inside an application call. */
void yasl_private_surface_draw_now(struct yasl_surface *s);
/* Returns true while the refresh callback of a surface runs. The application
 * cannot create or destroy a surface then, so no other callback can run. */
bool yasl_private_surface_refreshing(void);
/* The value of the last yasl_set_quit_ready() call. */
bool yasl_private_quit_ready(void);
/* The system showed the surface's last frame; answers a pending frame request. */
void yasl_private_surface_notify_frame_shown(struct yasl_surface *s);
/* Queues a PRESENTED event that resolves token with outcome, a yasl_presented.
 * Token 0 is a no-op. Any thread can call it; the queue stamps the time it queues the event.
 * Backends call it once per claimed token. The event queue lock is a leaf, so
 * callers can hold their own backend locks. */
void yasl_private_surface_notify_presented(struct yasl_surface *s, uint64_t token, unsigned outcome,
                                           uint64_t presented_ns, uint64_t refresh_ns,
                                           unsigned flags);
void yasl_private_surface_notify_close(struct yasl_surface *s);
void yasl_private_surface_notify_state(struct yasl_surface *s, uint32_t state);
/* Stores the system title bar of `s` and queues a WINDOW event when it
 * changed. Backends call it after each change of size, state, or screen. */
void yasl_private_surface_notify_titlebar(struct yasl_surface *s, struct yasl_private_titlebar titlebar);
/* Returns true when the point at logical (x, y) from the top left of the
 * content of `s` lies in one of its title bar areas. Backends call it on a
 * primary press. */
bool yasl_private_surface_in_titlebar_area(const struct yasl_surface *s, double x, double y);
void yasl_private_surface_notify_drag(struct yasl_surface *s, enum yasl_private_drag_event ev, struct yasl_private_vector2i pos);
void yasl_private_surface_notify_drop(struct yasl_surface *s, enum yasl_private_drop_event ev, struct yasl_private_vector2i pos);
/* Queues a drop hover that reports `mime`, the type that a drop here would
 * deliver. Pass NULL on leave. Call it for each OVER of an accepted drag. */
void yasl_private_surface_notify_drop_mime(struct yasl_surface *s, enum yasl_private_drop_event ev, struct yasl_private_vector2i pos, const char *mime);
void yasl_private_surface_notify_composition(struct yasl_surface *s, const char *text, int begin, int end);
void yasl_private_surface_notify_composition_at(struct yasl_surface *s, const char *text, int begin, int end, uint64_t revision, uint64_t generation);
void yasl_private_display_notify_event(struct yasl_private_display *d, enum yasl_private_event_type type);
void yasl_private_surface_complete_paste(struct yasl_surface *s, uint64_t request_id,
        enum yasl_private_transfer_status status, const char *text, size_t len);
/* Completes a paste of copied files. `paths` lists absolute paths, one per line. */
void yasl_private_surface_complete_paste_files(struct yasl_surface *s, uint64_t request_id,
        const char *paths, size_t len);
uint64_t yasl_private_events_request_id(struct yasl_private_display *d);

/* Reports a presented CPU frame's extent and copies pixels when out fits them. */
static inline bool yasl_private_copy_frame(const uint32_t *pixels, struct yasl_private_vector2i extent,
        uint32_t *out, size_t cap, struct yasl_private_vector2i *size)
{
    *size = extent;
    size_t count = (size_t)extent.x * (size_t)extent.y;
    if (!count || count > cap) return false;
    memcpy(out, pixels, count * sizeof(*pixels));
    return true;
}

bool yasl_private_damage_clip(const struct yasl_private_damage_list *damage,
        struct yasl_private_vector2i size, struct yasl_private_damage_list *out);
static inline uint64_t yasl_private_frame_begin(struct yasl_surface *s)
{
    if (++s->frame_generation == 0) ++s->frame_generation;
    return s->frame_generation;
}

typedef void (*yasl_private_gl_proc)(void);
struct yasl_backend_ops {
    enum yasl_private_backend type;

    struct yasl_private_display *(*display_open)(struct yasl_loop *loop, const struct yasl_private_display_spec *spec);
    void (*display_close)(struct yasl_private_display *d);
    uint32_t (*display_caps)(const struct yasl_private_display *d);
    /* Loop driver hooks; see struct yasl_private_loop_driver. prepare and
     * check are required. wait is optional, for platforms whose events do not
     * arrive on a descriptor. */
    bool (*display_prepare)(struct yasl_private_display *d);
    int (*display_wait)(struct yasl_private_display *d, int timeout_ms);
    void (*display_check)(struct yasl_private_display *d);
    /* Optional; returns zero or less when the system reports no interval. */
    int (*display_double_click_ms)(const struct yasl_private_display *d);
    /* Fills up to capacity monitors and returns how many the display has. */
    int (*display_monitors)(struct yasl_private_display *d,
            struct yasl_monitor_info *out, int capacity);
    void *(*display_get_native_handle)(struct yasl_private_display *d);
    bool (*display_copy_text)(struct yasl_private_display *d, enum yasl_private_selection sel, const char *text);
    bool (*display_request_paste)(struct yasl_private_display *d, enum yasl_private_selection sel,
                                  struct yasl_surface *target, uint64_t request_id);
    bool (*display_drag_start)(struct yasl_private_display *d, struct yasl_surface *origin, const struct yasl_private_drag_image *image, const struct yasl_private_drag_listener *l, void *ud);
    void (*display_drag_cancel)(struct yasl_private_display *d);

    struct yasl_surface *(*surface_create_toplevel)(struct yasl_private_display *d,
            const struct yasl_private_window_spec *spec, void *graphics_device);
    struct yasl_surface *(*surface_create_gl)(struct yasl_private_display *, const struct yasl_private_window_spec *, const int *, struct yasl_surface *share);
    struct yasl_surface *(*surface_create_popup)(struct yasl_surface *parent, const struct yasl_private_popup_spec *spec);
    bool (*surface_popup_reposition)(struct yasl_surface *popup, const struct yasl_private_popup_spec *spec);
    void (*surface_destroy)(struct yasl_surface *s);
    struct input_queue *(*surface_input_queue)(struct yasl_surface *s);
    bool (*surface_set_size)(struct yasl_surface *s, struct yasl_private_vector2i size);
    bool (*surface_set_fullscreen)(struct yasl_surface *s, bool enabled);
    bool (*surface_set_maximized)(struct yasl_surface *s, bool enabled);
    bool (*surface_minimize)(struct yasl_surface *s);
    void (*surface_set_title)(struct yasl_surface *s, const char *title);
    void (*surface_schedule_redraw)(struct yasl_surface *s);
    /* Optional; wakes the gate that answers a frame request, for a backend that
     * answers the request at its next display callback. It must not schedule a
     * raw redraw: that would answer the request at once and bypass the pacing.
     * Without it, a request is paced by surface_frame_in_flight() and the
     * refresh interval. */
    void (*surface_wake_frame_request)(struct yasl_surface *s);
    /* Optional; true while the backend answers the frame request itself, for
     * example at its next display callback. Without it, frame requests are
     * paced by the refresh interval. */
    bool (*surface_frame_in_flight)(const struct yasl_surface *s);
    /* Optional. Arms a native frame before a FIFO present. Only a successful
     * present makes surface_frame_in_flight() true. */
    void (*surface_prepare_fifo)(struct yasl_surface *s);
    /* Optional; called after the application presents a frame to a native surface. */
    void (*surface_note_present)(struct yasl_surface *s);
    bool (*surface_cpu_acquire)(struct yasl_surface *s, struct yasl_private_framebuffer *out);
    bool (*surface_cpu_commit)(struct yasl_surface *s, const struct yasl_private_framebuffer *fb, const struct yasl_private_damage_list *damage);
    void (*surface_cpu_discard)(struct yasl_surface *s);
    /* Optional; NULL means no readback. Fills size only for an available frame. */
    bool (*surface_read_pixels)(struct yasl_surface *s, uint32_t *out, size_t cap,
            struct yasl_private_vector2i *size);
    bool (*gl_make_current)(struct yasl_private_display *, struct yasl_surface *);
    yasl_private_gl_proc (*gl_get_proc_address)(struct yasl_private_display *, const char *);
    bool (*gl_swap_interval)(struct yasl_private_display *, struct yasl_surface *, int);
    /* Swaps on the calling thread. With a nonzero token, a successful swap sets
     * *claimed when it attached the token to an object that will report the
     * frame, which it does only while the display is not lost. A failed swap
     * reports nothing for the token, and the caller ignores *claimed then.
     * Leaving *claimed false makes the caller report the token UNTRACKED after
     * a successful swap. */
    bool (*gl_swap_buffers)(struct yasl_private_display *, struct yasl_surface *, uint64_t token,
                            bool *claimed);
    void *(*surface_get_metal_layer)(struct yasl_surface *);
    /* Optional; NULL means only YASL_PRIVATE_POINTER_NORMAL is supported. Backends that
     * implement RELATIVE push POINTER_MOTION with delta set and pos frozen. */
    bool (*surface_set_pointer_mode)(struct yasl_surface *s, enum yasl_private_pointer_mode mode);
    struct yasl_private_geometry (*surface_geometry)(const struct yasl_surface *s);
    /* Optional; NULL means ENOTSUP. Position is in logical units. */
    bool (*surface_get_position)(const struct yasl_surface *s, struct yasl_private_vector2i *out);
    struct yasl_private_timing (*surface_timing)(const struct yasl_surface *s);
    void (*surface_set_cursor)(struct yasl_surface *s, enum yasl_private_cursor cursor);
    void (*surface_set_background_color)(struct yasl_surface *s, uint32_t bg);
    /* Optional; NULL ignores the declaration. */
    void (*surface_set_opaque)(struct yasl_surface *s, bool opaque);
    /* Optional; NULL means ENOTSUP. Returns false for a toplevel without the
     * title bar overlay. */
    bool (*surface_set_titlebar_style)(struct yasl_surface *s, enum yasl_private_titlebar_style style);
    /* Optional; NULL means ENOTSUP. Start an interactive move when edges is 0
     * or a resize from a YASL_EDGE_* mask using the active press, or return
     * false with errno set (ESTALE without one). */
    bool (*surface_start_interactive_move_resize)(struct yasl_surface *s, unsigned edges);
    bool (*surface_update_text_input)(struct yasl_surface *);
    const char *(*surface_ime_preedit)(const struct yasl_surface *s);
    bool (*surface_ime_preedit_cursor)(const struct yasl_surface *s, int *begin, int *end);
    void (*surface_set_ime_caret)(struct yasl_surface *s, struct yasl_private_rect2i caret);
    bool (*surface_drag_carry)(struct yasl_surface *s, struct yasl_private_vector2i offset);
    bool (*surface_place_under_pointer)(struct yasl_surface *s, struct yasl_private_vector2i at);
    void *(*surface_get_native_handle)(struct yasl_surface *s);
    bool (*surface_get_native_frame)(struct yasl_surface *s,
            const struct yasl_private_framebuffer *target, struct yasl_private_native_frame *out);
};

static inline enum yasl_private_backend yasl_private_display_backend(
    const struct yasl_private_display *d)
{
    return d && d->ops ? d->ops->type : YASL_PRIVATE_BACKEND_AUTO;
}

static inline uint32_t yasl_private_display_caps(const struct yasl_private_display *d)
{
    return d && d->ops && d->ops->display_caps ? d->ops->display_caps(d) : 0;
}

static inline int yasl_private_display_double_click_ms(const struct yasl_private_display *d)
{
    int ms = d && d->ops && d->ops->display_double_click_ms
        ? d->ops->display_double_click_ms(d) : 0;
    /* Reject nonsense from misconfigured settings as well as no answer. */
    return ms > 0 && ms <= 10000 ? ms : YASL_PRIVATE_DOUBLE_CLICK_MS_DEFAULT;
}

static inline struct yasl_private_display *yasl_private_surface_display(
    const struct yasl_surface *s)
{
    return s ? s->display : NULL;
}

static inline uint64_t yasl_private_surface_id(const struct yasl_surface *s)
{
    return s ? s->id : 0;
}

static inline void yasl_private_surface_set_userdata(struct yasl_surface *s, void *ud)
{
    if (s) s->userdata = ud;
}

static inline void *yasl_private_surface_userdata(const struct yasl_surface *s)
{
    return s ? s->userdata : NULL;
}

static inline uint32_t yasl_private_surface_state(const struct yasl_surface *s)
{
    return s ? s->state : 0;
}

static inline void yasl_private_surface_request_shown_frame(struct yasl_surface *s)
{
    if (s) s->frame_requested = true;
}

static inline void yasl_private_surface_set_title(struct yasl_surface *s, const char *title)
{
    if (s && s->display && s->display->ops && s->display->ops->surface_set_title)
        s->display->ops->surface_set_title(s, title);
}

static inline void yasl_private_surface_schedule_redraw(struct yasl_surface *s)
{
    if (s && s->display && s->display->ops && s->display->ops->surface_schedule_redraw)
        s->display->ops->surface_schedule_redraw(s);
}

static inline void yasl_private_surface_set_cursor(struct yasl_surface *s,
                                                   enum yasl_private_cursor cursor)
{
    if (s && s->display && s->display->ops && s->display->ops->surface_set_cursor)
        s->display->ops->surface_set_cursor(s, cursor);
}

static inline const char *yasl_private_surface_ime_preedit(const struct yasl_surface *s)
{
    return s && s->display && s->display->ops && s->display->ops->surface_ime_preedit
        ? s->display->ops->surface_ime_preedit(s) : NULL;
}

static inline bool yasl_private_surface_ime_preedit_cursor(const struct yasl_surface *s,
                                                           int *begin, int *end)
{
    return s && begin && end && s->display && s->display->ops &&
           s->display->ops->surface_ime_preedit_cursor
        ? s->display->ops->surface_ime_preedit_cursor(s, begin, end) : false;
}

static inline void yasl_private_surface_set_ime_caret(struct yasl_surface *s,
                                                      struct yasl_private_rect2i caret)
{
    if (s && s->display && s->display->ops && s->display->ops->surface_set_ime_caret)
        s->display->ops->surface_set_ime_caret(s, caret);
}

static inline bool yasl_private_surface_read_pixels(struct yasl_surface *s, uint32_t *out,
                                                    size_t cap,
                                                    struct yasl_private_vector2i *size)
{
    if (!size) return false;
    *size = (struct yasl_private_vector2i){0};
    if (!s || (!out && cap) || !s->display || !s->display->ops ||
        !s->display->ops->surface_read_pixels)
        return false;
    return s->display->ops->surface_read_pixels(s, out, cap, size);
}

static inline struct yasl_private_geometry yasl_private_surface_geometry(
    const struct yasl_surface *s)
{
    if (!s)
        return (struct yasl_private_geometry){.scale_120 = YASL_PRIVATE_SCALE_UNIT};
    if (s->scale_120)
        return (struct yasl_private_geometry){s->size, s->scale_120};
    if (s->display && s->display->ops && s->display->ops->surface_geometry)
        return s->display->ops->surface_geometry(s);
    return (struct yasl_private_geometry){s->size, YASL_PRIVATE_SCALE_UNIT};
}

#if YASL_HAS_VULKAN
/* Releases the VkSurfaceKHR of a surface whose native window is gone. A missing
 * binding is a no-op. It needs no valid public display. */
void yasl_private_vulkan_surface_release(struct yasl_surface *s);
#endif

#if YASL_HAS_WAYLAND
extern const struct yasl_backend_ops yasl_wayland_backend;
#endif
#if YASL_HAS_X11
extern const struct yasl_backend_ops yasl_x11_backend;
#endif
#if YASL_HAS_WIN32
extern const struct yasl_backend_ops yasl_win32_backend;
#endif
#if YASL_HAS_COCOA
extern const struct yasl_backend_ops yasl_cocoa_backend;
#endif

#endif
