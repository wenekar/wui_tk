/** @file YASL: desktop windows, input and events for application-owned rendering.
 *
 * Calls return 0 or a negative errno; constructors return NULL and set errno;
 * queries name their fallback. Errors: EINVAL bad argument, ENOTSUP not
 * supported here, EPERM wrong thread, ENODEV not initialized, ENOTCONN display
 * lost, EBUSY not allowed now, ESTALE needs a pointer press in progress.
 * Call from the thread that initialized YASL (the main thread on macOS) unless
 * a function says it is thread-safe. Positions and sizes are logical units;
 * multiply by the scale for pixels. Names with "pixel" are in pixels. */
#ifndef YASL_H
#define YASL_H
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "yasl/keycodes.h"
/* The Universal CRT omits ESTALE. Keep stale-frame retries distinct from
 * invalid arguments and I/O failures. */
#if defined(_WIN32) && !defined(ESTALE)
#define ESTALE 1168
#endif
#if defined(_WIN32) && defined(YASL_BUILD_DLL)
#define YASL_API __declspec(dllexport)
#elif defined(__GNUC__)
#define YASL_API __attribute__((visibility("default")))
#else
#define YASL_API
#endif
#define YASL_VERSION_MAJOR 0
#define YASL_VERSION_MINOR 2
#define YASL_VERSION_PATCH 0
#ifdef __cplusplus
extern "C" {
#endif
typedef struct yasl_surface yasl_surface;
typedef struct yasl_event yasl_event;
typedef struct yasl_loop yasl_loop;

/* Lifecycle */
enum yasl_backend { YASL_BACKEND_AUTO, YASL_BACKEND_WAYLAND, YASL_BACKEND_X11,
                    YASL_BACKEND_COCOA, YASL_BACKEND_WIN32 };
enum yasl_feature {
    YASL_FEATURE_POPUPS = 1, YASL_FEATURE_DRAG = 2, YASL_FEATURE_DRAG_CARRY = 4,
    YASL_FEATURE_PLACE_WINDOW = 8, YASL_FEATURE_PRIMARY_SELECTION = 16, YASL_FEATURE_TABLET = 32,
    YASL_FEATURE_TEXT_INPUT = 64, YASL_FEATURE_LOCKED_CURSOR = 128, YASL_FEATURE_OPENGL = 256,
    YASL_FEATURE_VULKAN = 512,
    YASL_FEATURE_TITLEBAR_OVERLAY = 1024 /**< Support for titlebar_overlay and title bar areas. */
};
/** Default display options: YASL_BACKEND_AUTO, no app ID, and event delivery through
 * yasl_wait_event(). app_id is a reverse-DNS name used for window grouping. Set loop
 * and on_event together to drive the display from an application loop: each
 * yasl_loop_step() then delivers events to on_event, and yasl_wait_event() fails with
 * -EBUSY. */
struct yasl_options {
    enum yasl_backend backend;
    const char *app_id;
    yasl_loop *loop;
    void (*on_event)(void *userdata, const yasl_event *event);
    void *userdata;
};
/** Optional: creating the first surface initializes YASL with the default
 * options, as does a NULL argument. EINVAL when only one of loop and on_event
 * is set; EPERM off the loop's thread. EALREADY once initialized with the same
 * options, EBUSY with others; a failed initialization may be retried. */
YASL_API int yasl_init(const struct yasl_options *options);
/** Destroys every surface; on_event is not called again. EBUSY inside a loop
 * step or while a Vulkan surface exists. */
YASL_API int yasl_shutdown(void);
/** AUTO and 0 before initialization. */
YASL_API enum yasl_backend yasl_get_backend(void);
/** The feature bits that the backend supports. A graphics bit does not prove
 * that the loader and driver are on the machine. Zero before initialization. */
YASL_API unsigned yasl_get_features(void);
/** True when the feature works on this machine. A graphics feature probes the
 * loader on the first call, and the result is cached. A caller that does not
 * ask maps no graphics library. False before initialization. */
YASL_API bool yasl_has_feature(enum yasl_feature feature);
/** Tells the system whether it can end the process at a logout, restart, or
 * shutdown without asking the application. While ready is false, the initial
 * value, macOS gets a refusal, which cancels the logout, and a QUIT event
 * follows. While ready is true, macOS ends the process with exit(), so no QUIT
 * event arrives and yasl_loop_run() does not return. Set it to false while the
 * application contains unsaved work. A quit that the user requests from a menu
 * or the Dock always sends QUIT. Callable before initialization, and the value
 * outlives yasl_shutdown(). Has no effect on Linux. Main thread only. */
YASL_API void yasl_set_quit_ready(bool ready);

/* Surfaces */
enum yasl_surface_type {
    YASL_SURFACE_CPU,   /**< Software surface drawn with yasl_cpu_acquire() and yasl_cpu_commit(). */
    YASL_SURFACE_GL,    /**< OpenGL through EGL; Linux only. */
    YASL_SURFACE_NATIVE /**< Draw with Vulkan, Metal, or the native handles. */
};
/** Zero selects OpenGL 3.2 core (ES 3.0 with es), RGBA8, 24-bit depth, 8-bit stencil. */
struct yasl_gl_options {
    int major, minor, samples;
    bool es, compatibility, debug, srgb, no_depth_stencil;
    yasl_surface *share; /**< A GL surface whose objects the new context shares. */
};
struct yasl_surface_options {
    const char *title;
    int width, height; /**< Required. */
    enum yasl_surface_type type;
    bool undecorated, fixed_size;
    /** Asks the system to show frames as soon as they are ready, which can
     * tear, instead of at the next refresh; the compositor or display server
     * can still wait for the refresh. On Wayland, YASL applies the hint to CPU
     * surfaces and to GL surfaces whose EGL driver is a Mesa DRI driver other
     * than zink. Other Wayland GL surfaces and NATIVE surfaces ignore it,
     * because the swap interval or the Vulkan present mode determines whether
     * frames tear on those surfaces. On X11, the hint sets the initial swap
     * interval of a GL surface to 0, and other X11 surfaces ignore it. On
     * macOS, YASL disables display sync on the Metal layer. */
    bool tearing;
    /** Extends the content under the system title bar
     * (FEATURE_TITLEBAR_OVERLAY). width and height then include the title
     * bar. The system draws its title bar over the content, as on a window
     * without the overlay, until yasl_surface_set_titlebar_style changes it.
     * yasl_surface_get_info reports the title bar height and the button area.
     * Ignored where the feature is missing. */
    bool titlebar_overlay;
    /** Ask for these states at creation; a WINDOW event reports the result. */
    bool fullscreen, maximized, hidden;
    void *userdata;
    /** Called when the window needs drawing while the system blocks the event
     * loop, as during a macOS live resize, and when the window changes scale
     * while the application waits for events; draw and present before
     * returning. The system then shows the frame together with the new size
     * or scale. REFRESH events cover every other case. Events stay queued
     * meanwhile, so apply the size and scale from yasl_surface_get_info,
     * already current here; one WINDOW event reports them once the callback
     * returns. Waiting, creating and destroying fail with EBUSY. */
    void (*refresh)(yasl_surface *surface);
    struct yasl_gl_options gl;
    /** Allows yasl_cpu_acquire() to defer copying preserved pixels until the
     * caller knows which regions it will overwrite. See yasl_cpu_frame.restore. */
    bool defer_cpu_restore;
};
/** The title string is copied. */
YASL_API yasl_surface *yasl_surface_create(const struct yasl_surface_options *options);
/** Also destroys its popups. NULL is a no-op. EBUSY while one has a Vulkan surface. */
YASL_API int yasl_surface_destroy(yasl_surface *surface);

enum yasl_state {
    YASL_STATE_FULLSCREEN = 1,
    YASL_STATE_MAXIMIZED = 2,
    YASL_STATE_ACTIVATED = 4,
    YASL_STATE_SUSPENDED = 8, /**< Hidden from view; skip drawing. */
    YASL_STATE_CSD = 16,      /**< No system title bar: draw your own. */
    YASL_STATE_TILED = 32,
    YASL_STATE_MINIMIZED = 64 /**< Minimized to the taskbar or dock. */
};
struct yasl_surface_info {
    int width, height, pixel_width, pixel_height;
    double scale;
    unsigned state; /**< YASL_STATE_* */
    /** The height of the system title bar over the top of a titlebar_overlay
     * window, and the area of its window buttons, in logical units from the
     * top left of the content. Draw the title bar in that height and leave the
     * button area clear. All zero without the overlay and in fullscreen. A
     * WINDOW event reports each change. */
    int titlebar_height;
    int controls_x, controls_y, controls_width, controls_height;
};
/** Zero sizes and scale 1 for NULL. */
YASL_API struct yasl_surface_info yasl_surface_get_info(const yasl_surface *surface);
YASL_API void *yasl_surface_get_userdata(const yasl_surface *surface);
YASL_API int yasl_surface_set_userdata(yasl_surface *surface, void *userdata);
YASL_API int yasl_surface_set_title(yasl_surface *surface, const char *title);

/** Window requests; the outcome arrives as a WINDOW event. RESTORE leaves
 * fullscreen and maximized. */
enum yasl_request { YASL_REQUEST_RESTORE, YASL_REQUEST_FULLSCREEN, YASL_REQUEST_MAXIMIZE, YASL_REQUEST_MINIMIZE };
YASL_API int yasl_surface_request(yasl_surface *surface, enum yasl_request request);
YASL_API int yasl_surface_request_size(yasl_surface *surface, int width, int height);
/** Writes the logical screen position of the window and returns 0, or returns a
 * negative errno and leaves the outputs unchanged. Returns -ENOTSUP when the
 * position is unavailable. */
YASL_API int yasl_surface_get_position(const yasl_surface *surface, int *x, int *y);
/** Maps a point in the window, in logical units, to logical screen units.
 * Returns 0 on success, or a negative errno with the outputs unchanged. Returns
 * -ENOTSUP when the platform does not report window placement. */
YASL_API int yasl_surface_client_to_screen(const yasl_surface *surface, double x, double y,
                                           double *screen_x, double *screen_y);
/** Requests a REFRESH event after the next frame is shown. A frame committed or
 * presented after the request, in the same callback, counts as that frame, so an
 * animation can request the next frame before drawing. The platform answers at
 * its next display callback, or one refresh interval after the last commit,
 * present, or REFRESH when it lacks a display callback. A request never draws
 * immediately, so it cannot outrun the display. Requests coalesce. */
YASL_API int yasl_surface_request_frame(yasl_surface *surface);
/** Native surfaces support deferring a draw while a FIFO present waits for the compositor. */
#define YASL_HAS_FIFO_PACING 1

/** Before drawing to a native surface, returns true if the previous FIFO present still
 * waits for a frame callback. In that case skip the draw and retry on REFRESH. Repeated
 * requests coalesce. Returns false on other surfaces and backends without this wait. */
YASL_API bool yasl_surface_defer_present(yasl_surface *surface);
/** Arms a frame callback before vkQueuePresentKHR() in FIFO mode on Wayland without
 * the FIFO protocol. Call yasl_surface_note_present() only on success. A failed present
 * leaves the callback available for the next commit and does not defer drawing. */
YASL_API void yasl_surface_prepare_fifo(yasl_surface *surface);
/** Reports that the application presented a frame to a YASL_SURFACE_NATIVE surface. Call it
 * on the owner thread after each successful vkQueuePresentKHR(), and not after a failed one.
 * Such a present does not always wait while the window is hidden, so on a Wayland compositor
 * that does not report hidden windows YASL detects them from these calls and sets
 * YASL_STATE_SUSPENDED. Without these calls the state stays clear there. Does nothing for
 * other surfaces. */
YASL_API void yasl_surface_note_present(yasl_surface *surface);
/** Returns the display frame interval of the surface in nanoseconds. Follows the
 * display that the window is on, falling back to a 60 Hz interval when the
 * platform reports no estimate. Returns 0 for an invalid surface. */
YASL_API uint64_t yasl_surface_frame_interval_ns(const yasl_surface *surface);

enum yasl_cursor {
    YASL_CURSOR_ARROW, YASL_CURSOR_TEXT, YASL_CURSOR_LINK, YASL_CURSOR_CROSSHAIR, YASL_CURSOR_MOVE,
    YASL_CURSOR_RESIZE_NWSE, YASL_CURSOR_RESIZE_NESW, YASL_CURSOR_RESIZE_EW, YASL_CURSOR_RESIZE_NS,
    YASL_CURSOR_HIDDEN,
    /** Hidden and held in place while focused; POINTER events then report
     * unaccelerated motion only in dx/dy (FEATURE_LOCKED_CURSOR). */
    YASL_CURSOR_LOCKED
};
YASL_API int yasl_surface_set_cursor(yasl_surface *surface, enum yasl_cursor cursor);

enum yasl_text_purpose { YASL_TEXT_NORMAL, YASL_TEXT_PASSWORD, YASL_TEXT_NUMBER, YASL_TEXT_TERMINAL };
/** The focused text field, for input methods. text is UTF-8 around the caret,
 * selection offsets are bytes into it, and revision comes back in COMPOSITION
 * and TEXT_EDIT events. The caret rectangle places the candidate window. */
struct yasl_text_input {
    enum yasl_text_purpose purpose;
    const char *text;
    size_t length, selection_begin, selection_end;
    uint64_t revision;
    double caret_x, caret_y, caret_width, caret_height;
};
/** Copied. NULL turns input methods off. */
YASL_API int yasl_surface_set_text_input(yasl_surface *surface, const struct yasl_text_input *input);

enum yasl_edge { YASL_EDGE_TOP = 1, YASL_EDGE_BOTTOM = 2, YASL_EDGE_LEFT = 4, YASL_EDGE_RIGHT = 8 };
/** Starts a system move when edges is 0, or a resize from one edge or a corner
 * (two adjacent YASL_EDGE_* values). Call synchronously on a primary pointer
 * press of a toplevel, because the active press supplies the serial. Returns 0,
 * -EINVAL for a popup or an invalid edge, -ENOTSUP when the backend or window
 * manager does not support the request, or -ESTALE without a press in progress. */
YASL_API int yasl_surface_begin_move_resize(yasl_surface *surface, unsigned edges);
/** A rectangle in logical units from the top left of the content. */
struct yasl_rect {
    double x, y, width, height;
};
/** The parts of its title bar that the system draws over a titlebar_overlay
 * window. */
enum yasl_titlebar_style {
    /** The whole title bar, opaque, as on a window without the overlay. It
     * takes the presses in its height. The style at creation. */
    YASL_TITLEBAR_SYSTEM,
    /** The title text and the window buttons. The background and separator
     * are transparent, so the content shows through, and the content gets the
     * presses outside the title text and the buttons. */
    YASL_TITLEBAR_TRANSPARENT,
    /** The window buttons only. The content shows through and gets the
     * presses outside the buttons; the application draws the title. */
    YASL_TITLEBAR_BUTTONS
};
/** Sets the parts of its title bar that the system draws over a
 * titlebar_overlay window (FEATURE_TITLEBAR_OVERLAY). EINVAL for an unknown
 * style, a popup, or a window without the overlay. */
YASL_API int yasl_surface_set_titlebar_style(yasl_surface *surface, enum yasl_titlebar_style style);
/** Sets the parts of a toplevel that act as its title bar
 * (FEATURE_TITLEBAR_OVERLAY). Call it after each layout change of the title
 * bar that the application draws. A primary press in an area moves the
 * window. A double click zooms or minimizes it, as the system setting asks.
 * yasl consumes these presses, so the application gets no POINTER event for
 * them. Motion, other buttons, a Control press, and presses in fullscreen
 * still arrive. The list is copied and replaces the previous one; count 0
 * clears it. EINVAL for a popup, or for a rectangle with a negative or
 * non-finite value. */
YASL_API int yasl_surface_set_titlebar_areas(yasl_surface *surface,
                                             const struct yasl_rect *areas, size_t count);
/** Sets the surface background color. The bg value uses 0xAARRGGBB or
 * 0x00RRGGBB format. On macOS, this sets the window background color and
 * updates the titlebar. */
YASL_API int yasl_surface_set_background_color(yasl_surface *surface, uint32_t bg);
/** Declares whether every pixel that the application draws into surface is
 * opaque, so the system can skip blending the surface and drawing what lies
 * under it. A surface starts out not opaque. On Wayland, a CPU surface then
 * gets XRGB8888 buffers, whose alpha byte the compositor ignores, from the
 * next yasl_cpu_acquire() on, and false restores premultiplied ARGB8888
 * buffers. Other surface kinds and backends ignore the declaration. Returns 0
 * or a negative errno. */
YASL_API int yasl_surface_set_opaque(yasl_surface *surface, bool opaque);

/* Popups */
enum yasl_popup_adjust {
    YASL_ADJUST_SLIDE_X = 1, YASL_ADJUST_SLIDE_Y = 2, YASL_ADJUST_FLIP_X = 4, YASL_ADJUST_FLIP_Y = 8,
    YASL_ADJUST_RESIZE_X = 16, YASL_ADJUST_RESIZE_Y = 32
};
/** Placed against an anchor rectangle in the parent: anchor picks a point on it
 * and gravity the direction the popup grows, both as YASL_EDGE_* bits (0 is the
 * center). adjust keeps it on screen; with 0, the platform flips the popup and
 * then slides it. */
struct yasl_popup_options {
    int width, height;
    double x, y, anchor_width, anchor_height;
    unsigned anchor, gravity, adjust;
    void *userdata;
    double content_x, content_y, content_width, content_height;
};
/** A CPU surface. Create it while handling the input that opens it; it takes
 * the input grab and gets CLOSE when dismissed. */
YASL_API yasl_surface *yasl_popup_create(yasl_surface *parent, const struct yasl_popup_options *options);
YASL_API int yasl_popup_reposition(yasl_surface *popup, const struct yasl_popup_options *options);

/* Clipboard, drag and drop */
enum yasl_selection { YASL_CLIPBOARD, YASL_PRIMARY };
/** Offers copied UTF-8 text; call while handling input on one of your windows. */
YASL_API int yasl_clipboard_set(enum yasl_selection selection, const char *text);
/** The text arrives as a CLIPBOARD event on target, in request order. */
YASL_API int yasl_clipboard_request(yasl_surface *target, enum yasl_selection selection);
/** Premultiplied 0xAARRGGBB pixels, rows tightly packed; copied. */
struct yasl_drag_image {
    const uint32_t *pixels;
    int pixel_width, pixel_height, hotspot_x, hotspot_y;
};
/** While a pointer button is held on origin: drag it over YASL surfaces, which
 * get DRAG events. image may be NULL. */
YASL_API int yasl_drag_start(yasl_surface *origin, const struct yasl_drag_image *image);
YASL_API int yasl_drag_cancel(void);
/** During a drag: carry this toplevel with (x, y) under the pointer (FEATURE_DRAG_CARRY). */
YASL_API int yasl_drag_carry(yasl_surface *surface, double x, double y);
/** Move the toplevel so (x, y) is under the pointer (FEATURE_PLACE_WINDOW). */
YASL_API int yasl_surface_place_under_pointer(yasl_surface *surface, double x, double y);
/** Next local path in a DROP event's text/uri-list. Returns its length, or 0 at
 * the end. If capacity exceeds the length, writes it with a NUL and advances
 * cursor; otherwise changes nothing, so retry larger. Thread-safe. */
YASL_API size_t yasl_drop_next_path(const char **cursor, char *out, size_t capacity);
/** Sets the data types that external drops on `surface` can deliver, best first.
 * Each entry is a MIME type such as "text/plain;charset=utf-8", or a major type
 * with a star such as "image/" "*". A drag takes the first entry that it offers,
 * and DROP events report the offered type in drop.mime. A drag that offers no
 * entry is refused. Without a call, a surface takes "text/uri-list" only.
 * The list is copied; count 0 restores that default. */
YASL_API int yasl_surface_set_drop_types(yasl_surface *surface, const char *const *types,
                                         size_t count);

/* Events */
enum yasl_event_type {
    YASL_EVENT_NONE,
    YASL_EVENT_CLOSE,       /**< The user asked to close the window; destroy it to comply. */
    YASL_EVENT_QUIT,        /**< The system asked the app to quit; exit to comply. */
    YASL_EVENT_REOPEN,      /**< macOS: the app was activated with no window open. */
    YASL_EVENT_WINDOW,      /**< window: size, scale or state changed. It reports the
                             * current geometry, so changes made since the last
                             * one fold into it. */
    YASL_EVENT_REFRESH,     /**< Draw now: once sized, after every resize, and on expose. */
    YASL_EVENT_KEY,         /**< key; action is a yasl_key_action. */
    YASL_EVENT_TEXT,        /**< text: typed text to insert. ime.key_id links its key. */
    YASL_EVENT_COMPOSITION, /**< text: input method preedit to show at the caret,
                             * ime.begin..end its cursor; empty ends it. */
    YASL_EVENT_TEXT_EDIT,   /**< text: replaces bytes ime.begin..end of the
                             * yasl_text_input text with revision ime.revision. */
    YASL_EVENT_POINTER,     /**< pointer, x, y; action is a yasl_pointer_action. */
    YASL_EVENT_SCROLL,      /**< scroll, x, y. */
    YASL_EVENT_PEN,         /**< pen, x, y; action is a yasl_pen_action. */
    YASL_EVENT_INPUT_RESET, /**< Forget held keys, buttons and strokes. */
    YASL_EVENT_CLIPBOARD,   /**< text, clipboard; action is a yasl_transfer. */
    YASL_EVENT_DROP,        /**< External data: x, y; action is a yasl_drop_action;
                             * drop.mime on OVER and RELEASE; text on RELEASE holds
                             * length bytes of that type, which can include NULs. */
    YASL_EVENT_DRAG,        /**< A yasl_drag_start drag: x, y; action is a yasl_drop_action.
                             * Each drag ends once: RELEASE on the surface it drops on,
                             * or CANCEL on its origin when it ends anywhere else. */
    /** The display server went away; action is a yasl_lost. Before the next
     * wait, or before returning to the loop, destroy Vulkan surfaces and detach
     * GL contexts on every thread; popups close. On RECONNECTING, DISPLAY_RESTORED
     * follows: recreate them (GL contexts are new). After FINAL, yasl_wait_event
     * fails with ENOTCONN once no event is left. */
    YASL_EVENT_DISPLAY_LOST,
    YASL_EVENT_DISPLAY_RESTORED,
    YASL_EVENT_MONITORS_CHANGED, /**< A monitor was added, removed, or changed. It
                                  * has no payload, so query the monitors again. */
    /** present: the outcome of a frame committed or presented with a nonzero
     * token; action is a yasl_presented. time_ns is when YASL queued the event.
     * The event can arrive several frames late, and late for a hidden window.
     * Reports for a surface can arrive out of commit order; match them by token. */
    YASL_EVENT_PRESENTED
};
enum yasl_key_action { YASL_KEY_PRESS, YASL_KEY_RELEASE, YASL_KEY_REPEAT };
enum yasl_mod {
    YASL_MOD_SHIFT = 1, YASL_MOD_ALT = 2, YASL_MOD_CTRL = 4, YASL_MOD_SUPER = 8,
    YASL_MOD_CAPS = 16, YASL_MOD_HYPER = 32, YASL_MOD_META = 64,
    YASL_MOD_NUM_LOCK = 128, YASL_MOD_SCROLL_LOCK = 256,
};
enum yasl_pointer_action { YASL_POINTER_MOVE, YASL_POINTER_DOWN, YASL_POINTER_UP, YASL_POINTER_LEAVE };
enum yasl_button { YASL_BUTTON_PRIMARY, YASL_BUTTON_MIDDLE, YASL_BUTTON_SECONDARY, YASL_BUTTON_BACK, YASL_BUTTON_FORWARD };
#define YASL_BUTTON_BIT(button) (1u << (button))
enum yasl_pen_action { YASL_PEN_ENTER, YASL_PEN_LEAVE, YASL_PEN_MOVE, YASL_PEN_DOWN, YASL_PEN_UP, YASL_PEN_BUTTON, YASL_PEN_CANCEL };
enum yasl_pen_tool { YASL_PEN_UNKNOWN, YASL_PEN_PEN, YASL_PEN_ERASER, YASL_PEN_BRUSH, YASL_PEN_AIRBRUSH, YASL_PEN_PENCIL };
enum yasl_pen_axis {
    YASL_PEN_PRESSURE = 1, YASL_PEN_TILT = 2, YASL_PEN_ROTATION = 4, YASL_PEN_DISTANCE = 8,
    YASL_PEN_TANGENTIAL = 16, YASL_PEN_WHEEL = 32
};
enum yasl_scroll_source { YASL_SCROLL_UNKNOWN, YASL_SCROLL_WHEEL, YASL_SCROLL_FINGER, YASL_SCROLL_CONTINUOUS };
enum yasl_scroll_phase { YASL_SCROLL_PHASE_NONE, YASL_SCROLL_BEGIN, YASL_SCROLL_UPDATE, YASL_SCROLL_END };
enum yasl_transfer { YASL_TRANSFER_OK, YASL_TRANSFER_UNAVAILABLE, YASL_TRANSFER_FAILED };
/** CANCEL ends a drag that dropped on no YASL surface, or was canceled; x and y are 0. */
enum yasl_drop_action { YASL_DROP_OVER, YASL_DROP_LEAVE, YASL_DROP_RELEASE, YASL_DROP_CANCEL };
enum yasl_lost { YASL_LOST_RECONNECTING, YASL_LOST_FINAL };

enum yasl_key_text {
    YASL_KEY_TEXT_UNSPECIFIED, /**< The backend does not report text ownership. */
    YASL_KEY_TEXT_NONE,        /**< Native text input did not insert text. */
    YASL_KEY_TEXT_COMMIT,      /**< Native text input inserted text for this key. */
    YASL_KEY_TEXT_COMPOSITION, /**< The input method owns this key. */
};

/** Physical key, layout labels (codepoint unshifted, shifted; 0 if none) and the
 * native code (evdev, X11 keycode or macOS virtual key). Insert typed text from
 * a TEXT event, not from this one. */
struct yasl_key_event {
    enum yasl_key key;
    uint32_t codepoint, shifted, native_code;
    enum yasl_key_text text_input;
    unsigned consumed_mods; /**< Modifiers used by native text input. */
    uint64_t text_id; /**< Nonzero matches ime.key_id on the text edit for this key. */
};
/** button is the button that changed on DOWN and UP; buttons contains the
 * pressed YASL_BUTTON_BIT()s; click_count is the host-reported consecutive
 * click count on DOWN and UP, or 0 when the backend does not report one. */
struct yasl_pointer_event {
    double dx, dy;
    unsigned button, buttons;
    unsigned click_count;
};
/** Positive right/down; a delta is 0 when the device does not report that unit. */
struct yasl_scroll_event {
    double lines_x, lines_y, pixels_x, pixels_y;
    enum yasl_scroll_source source;
    enum yasl_scroll_phase phase;
    bool momentum;
};
/** pressure and distance 0..1, tangential -1..1, tilt and rotation in degrees.
 * axes holds the valid YASL_PEN_* axes; button changed on BUTTON. */
struct yasl_pen_event {
    uint64_t device_id, tool_id;
    double pressure, tilt_x, tilt_y, rotation, distance, tangential, wheel_degrees;
    enum yasl_pen_tool tool;
    unsigned axes, buttons, button;
    bool in_contact;
};
struct yasl_ime_event {
    size_t begin, end;
    uint64_t revision;
    uint64_t key_id; /**< Zero for input method commits without a physical key. */
};
#define YASL_DROP_MIME_MAX 64
/** TEXT: text is the copied text. FILE_PATHS: the user copied files, and text
 * lists their absolute paths, one per line, without quotes or a final line
 * break. A path that contains a line break is left out. Only macOS reports
 * FILE_PATHS; on Linux, copied files arrive as the text that their source offers. */
enum yasl_clipboard_content { YASL_CLIPBOARD_TEXT, YASL_CLIPBOARD_FILE_PATHS };
struct yasl_clipboard_event {
    enum yasl_clipboard_content content;
};
struct yasl_drop_event {
    /** The offered type that this drop delivers, from yasl_surface_set_drop_types.
     * Empty on LEAVE and CANCEL. A type that does not fit is never picked. */
    char mime[YASL_DROP_MIME_MAX];
};
/** SHOWN: the frame reached the display at present.presented_ns. DISCARDED:
 * the display server dropped the frame, as when a later frame replaced it.
 * UNTRACKED: YASL cannot tell whether or when the frame was shown, because the
 * platform gives no feedback for the surface or the display went away. */
enum yasl_presented { YASL_PRESENTED_SHOWN, YASL_PRESENTED_DISCARDED, YASL_PRESENTED_UNTRACKED };
/** yasl_present_event.flags. The first six equal the Wayland presentation-time
 * kinds, which the compositor sets (headless Weston and sway do not set any);
 * X11 derives them from the Present completion mode. VSYNC: the display showed
 * the frame at a refresh without tearing. FIXED_RATE and VARIABLE_RATE: the
 * display refreshes at a constant or a variable rate. ESTIMATED: presented_ns
 * is when the display server handled the frame, not when the frame reached the
 * display; VSYNC, HW_CLOCK, and HW_COMPLETION are then clear. */
enum yasl_present_flag {
    YASL_PRESENT_VSYNC = 1, YASL_PRESENT_HW_CLOCK = 2, YASL_PRESENT_HW_COMPLETION = 4,
    YASL_PRESENT_ZERO_COPY = 8, YASL_PRESENT_FIXED_RATE = 16, YASL_PRESENT_VARIABLE_RATE = 32,
    YASL_PRESENT_ESTIMATED = 256
};
/** token: the nonzero token passed to yasl_cpu_commit() or yasl_gl_present().
 * presented_ns: the yasl_time_ns() time of a SHOWN frame, otherwise 0.
 * refresh_ns: the refresh interval that the platform reported with the frame,
 * the shortest interval under a variable rate, or yasl_surface_frame_interval_ns()
 * when the platform does not report one. */
struct yasl_present_event {
    uint64_t token, presented_ns, refresh_ns;
    unsigned flags; /**< yasl_present_flag bits; 0 unless SHOWN */
};
struct yasl_event {
    enum yasl_event_type type;
    yasl_surface *surface;
    uint64_t time_ns;
    unsigned action, mods; /**< mods: YASL_MOD_* for KEY, POINTER and SCROLL. */
    double x, y;
    const char *text; /**< NUL-terminated UTF-8, valid until the next wait or
                       * until on_event returns; NULL when the event has no
                       * text. A DROP RELEASE holds length bytes of drop.mime,
                       * which can include NULs. */
    size_t length;
    union {
        struct yasl_surface_info window;
        struct yasl_key_event key;
        struct yasl_pointer_event pointer;
        struct yasl_scroll_event scroll;
        struct yasl_pen_event pen;
        struct yasl_ime_event ime;
        struct yasl_drop_event drop;
        struct yasl_clipboard_event clipboard;
        struct yasl_present_event present;
    };
};
/** Waits up to timeout_ms milliseconds for an event and writes it to out.
 * Returns 1 when an event is delivered, 0 on timeout, or a negative errno.
 * Pass 0 to poll and -1 to wait indefinitely. Sets out->type to YASL_EVENT_NONE
 * on failure. Returns -EBUSY when on_event is set. */
YASL_API int yasl_wait_event(yasl_event *out, int timeout_ms);
/** Monotonic nanoseconds, the clock of event times. Thread-safe. */
YASL_API uint64_t yasl_time_ns(void);

/* Loop: one wait for the whole application. Give it to yasl_init to run the
 * display on it; it also runs descriptors, timers and signals without one.
 * Call it and get its callbacks on the thread that created it. */
/** NULL with errno on failure. */
YASL_API yasl_loop *yasl_loop_create(void);
/** EBUSY while a step runs or the display runs on it. Leaves descriptors open. */
YASL_API int yasl_loop_destroy(yasl_loop *loop);
/** Waits at most timeout_ms (0 polls, -1 waits) and runs what is ready:
 * display events, then descriptors, then due timers, then signals. Returns
 * the number of descriptor and timer callbacks run after platform dispatch.
 * Returns -EBUSY inside a step and -EPERM off the loop's thread. Moving or
 * resizing a window on Windows and resizing a window or opening a menu on
 * macOS can block the step. Display events, descriptors, and timers still
 * run during tracking. Posted callbacks and signals wait until its end. */
YASL_API int yasl_loop_step(yasl_loop *loop, int timeout_ms);
/** Steps until yasl_loop_quit. A quit made before the run ends it at once. */
YASL_API int yasl_loop_run(yasl_loop *loop);
YASL_API void yasl_loop_quit(yasl_loop *loop);
/** Runs callback on the loop's thread during a later step, from any thread.
 * Callbacks run in posting order; one posted while they run waits for a later
 * step. 0 on success, EINVAL for NULL arguments, ENOMEM when the post cannot
 * be allocated. Use it from other threads instead of changing watches or
 * timers, which belong to the loop's thread. */
YASL_API int yasl_loop_post(yasl_loop *loop, void (*callback)(void *userdata),
                            void *userdata);

/* Availability of the allocation-free loop wake function. */
#define YASL_HAS_LOOP_WAKE 1

/* Interrupts a waiting loop step without allocating or enqueueing a callback. Call from
 * any thread while loop is alive. Accepts NULL. */
YASL_API void yasl_loop_wake(yasl_loop *loop);
#ifdef _WIN32
/** Reports a signaled Windows manual-reset event or process handle. */
#define YASL_WAIT_READY 1
#endif
/** Calls callback with the poll(2) revents, errors and hangup included; it
 * must consume them or change the watch. Returns an ID above zero.
 * On Windows, pass HandleToLong(handle) for a manual-reset event or a
 * process handle and YASL_WAIT_READY. Zero events pauses the watch. The
 * loop accepts up to 62 simultaneous watches. */
YASL_API int yasl_loop_add_fd(yasl_loop *loop, int fd, short events,
                              void (*callback)(void *userdata, int fd, short revents),
                              void *userdata);
/** ENOENT for an unknown ID. Leaves the descriptor open. */
YASL_API int yasl_loop_del_fd(yasl_loop *loop, int id);
YASL_API int yasl_loop_set_fd_events(yasl_loop *loop, int id, short events);
/** Calls callback after delay_ns, 0 meaning the next step; callback returns
 * the next delay, or 0 to stop. Returns an ID that is never reused, or 0 with
 * errno. Loop thread only: another thread must post with yasl_loop_post and arm
 * the timer there. */
YASL_API uint64_t yasl_loop_add_timer(yasl_loop *loop, uint64_t delay_ns,
                                      uint64_t (*callback)(void *userdata, uint64_t id,
                                                           uint64_t delay_ns),
                                      void *userdata);
/** True when it cancels an armed timer, also from its own callback. Loop
 * thread only, as for yasl_loop_add_timer. */
YASL_API bool yasl_loop_del_timer(yasl_loop *loop, uint64_t id);
/** Calls callback on the loop's thread for each signal; repeats before the
 * call coalesce. Several loops can watch one signal, and each gets it. A loop
 * has one watch: EBUSY when this loop already watches signals. ENOMEM when too
 * many loops watch one signal. Unwatching restores the previous actions when
 * the last loop stops watching. Call on the loop's thread. */
YASL_API int yasl_loop_watch_signals(yasl_loop *loop, const int *signals, int count,
                                     void (*callback)(void *userdata, int signo),
                                     void *userdata);
YASL_API void yasl_loop_unwatch_signals(yasl_loop *loop);

/* Rendering */
/** Pixel rectangle describing damaged content on a CPU surface. */
struct yasl_damage {
    int x, y, width, height;
};
/** The surface options and CPU frames support deferred restoration. */
#define YASL_HAS_DEFER_CPU_RESTORE 1

/** Restores the last committed frame outside count pixel rectangles that the
 * caller will overwrite completely. Pass NULL or zero to restore every pixel.
 * The backend can also restore pixels inside the rectangles. */
typedef void (*yasl_cpu_restore_fn)(yasl_surface *surface, const struct yasl_damage *overwrite,
                                    int count);
/** Borrowed premultiplied 0xAARRGGBB CPU framebuffer returned by yasl_cpu_acquire(). */
struct yasl_cpu_frame {
    uint32_t *pixels;
    int pixel_width, pixel_height;
    int stride_bytes;
    bool preserved; /**< pixels contains the last committed frame after any pending restore. */
    /** Set only on preserved frames when defer_cpu_restore is enabled. When
     * non-NULL, call once on the acquiring surface before accessing pixels
     * or committing the frame. Discarding the frame requires no restore. */
    yasl_cpu_restore_fn restore;
};
/** Acquires a writable CPU framebuffer for surface and writes its descriptor to out.
 * The caller must write every pixel before calling yasl_cpu_commit(), or every
 * pixel that differs from the last committed frame if out->preserved is true. The borrowed
 * buffer remains valid until yasl_cpu_commit(), yasl_cpu_discard(), surface
 * destruction, or the next event wait; commit or discard the frame before waiting.
 * Returns 0 on success, -EAGAIN when waiting for configure or a free buffer,
 * -ENOTSUP for a non-CPU surface or unsupported backend, -EBUSY when a frame is
 * already acquired, -ENOTCONN when the display is offline, or -EINVAL for invalid
 * arguments. */
YASL_API int yasl_cpu_acquire(yasl_surface *surface, struct yasl_cpu_frame *out);
/** Submits the frame acquired with yasl_cpu_acquire() and releases the acquisition.
 * damage lists count pixel rectangles with nonnegative extents and must cover every
 * pixel that differs from the last committed frame; pass NULL or count 0 for
 * full-surface damage. Returns 0 on success, -EINVAL when no frame is
 * acquired, a restore is pending, or damage fails validation (discarding
 * the acquired frame), -ENOTCONN
 * when the display is offline, -ESTALE if the surface resized while acquired, or
 * another negative errno on backend failure. A nonzero token asks for one
 * PRESENTED event that carries it: when the call returns 0 the event follows
 * exactly once, unless the surface is destroyed first; a call that fails yields
 * no event. Pass 0 for no event. */
YASL_API int yasl_cpu_commit(yasl_surface *surface, const struct yasl_damage *damage, int count,
                             uint64_t token);
/** Cancels an active yasl_cpu_acquire() frame without presenting it. No-op when no
 * frame is acquired or surface is invalid. */
YASL_API void yasl_cpu_discard(yasl_surface *surface);

typedef void (*yasl_gl_proc)(void);
/** These four GL calls can run on a rendering thread; synchronize them with
 * yasl_surface_destroy(). yasl_gl_make_current(NULL) detaches the calling
 * thread's context, also after DISPLAY_LOST. yasl_gl_present() takes a token
 * as yasl_cpu_commit() does. With a nonzero token, draw into the surface after
 * the previous present: an X11 swap without new drawing sends no frame, and
 * later reports then shift by one frame. On Wayland, the first frame drawn
 * after a WINDOW event that changes the pixel size can still have the previous
 * size, which eglQuerySurface() reports while the application draws it, and
 * shows at that size; yasl_gl_present() of that frame resizes the surface, so
 * the next frame has the new size. */
YASL_API int yasl_gl_make_current(yasl_surface *surface);
YASL_API yasl_gl_proc yasl_gl_get_proc_address(const char *name);
YASL_API int yasl_gl_set_swap_interval(yasl_surface *surface, int interval);
YASL_API int yasl_gl_present(yasl_surface *surface, uint64_t token);

struct wl_display;
struct wl_surface;
struct _XDisplay;
/** Borrowed handles of the active backend; the rest are zero. They expire with
 * the surface or on DISPLAY_LOST. Never destroy, dispatch or close them. */
struct yasl_native {
    struct wl_display *wl_display;
    struct wl_surface *wl_surface;
    struct _XDisplay *x11_display;
    unsigned long x11_window;
    void *ns_window, *ns_view; /**< NSWindow *, NSView * */
#ifdef _WIN32
    void *hwnd; /**< Borrowed HWND, valid until surface destruction. */
#endif
};
YASL_API int yasl_surface_get_native(const yasl_surface *surface, struct yasl_native *out);
/** NATIVE surfaces on macOS: the view's CAMetalLayer, reserving the surface for
 * Metal. YASL sizes it; choose the device and format, and present yourself. */
YASL_API void *yasl_metal_get_layer(yasl_surface *surface);

/* Monitors */
/** Clockwise rotation of the content of a monitor, in degrees. */
enum yasl_orientation {
    YASL_ORIENTATION_0, YASL_ORIENTATION_90, YASL_ORIENTATION_180, YASL_ORIENTATION_270
};
#define YASL_MONITOR_NAME_MAX 64
/** Bounds and workareas are in logical screen units. The workarea is the part
 * of the bounds that no system panel or dock covers. A physical size of zero is
 * unknown. dpi is the physical dot density and scale the logical factor. */
struct yasl_monitor_info {
    char name[YASL_MONITOR_NAME_MAX];
    int x, y, width, height;
    int work_x, work_y, work_width, work_height;
    int physical_width_mm, physical_height_mm;
    double scale, dpi, refresh_hz;
    enum yasl_orientation orientation;
    bool primary;
};
/** Counts the monitors of the display. It returns 0 before yasl_init and when
 * the platform reports no monitor. */
YASL_API int yasl_get_monitor_count(void);
/** Writes the monitor at index, from 0 below yasl_get_monitor_count(). It
 * returns 0, or a negative errno: EINVAL for a bad index or a NULL out, ENOTSUP
 * when this platform cannot list monitors. */
YASL_API int yasl_get_monitor(int index, struct yasl_monitor_info *out);
/** Writes the primary monitor. It returns 0, or a negative errno: ENOTSUP when
 * the platform cannot list monitors, ENOENT when it reports no primary one. */
YASL_API int yasl_get_primary_monitor(struct yasl_monitor_info *out);

/* Desktop */
enum yasl_appearance { YASL_APPEARANCE_DARK = 1, YASL_APPEARANCE_LIGHT = 2, YASL_APPEARANCE_HIGH_CONTRAST = 4 };
/** Returns the user's appearance preference flags, or 0 for no preference. */
YASL_API unsigned yasl_get_appearance(void);
/** Returns the system double-click interval in milliseconds, or 400 when unknown. */
YASL_API int yasl_get_double_click_ms(void);
#ifdef __cplusplus
}
#endif
#endif
