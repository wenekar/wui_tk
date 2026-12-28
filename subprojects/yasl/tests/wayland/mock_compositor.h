/* Reusable in-process mock Wayland wire compositor for public-API Wayland tests. */
#ifndef YASL_TEST_WAYLAND_MOCK_COMPOSITOR_H
#define YASL_TEST_WAYLAND_MOCK_COMPOSITOR_H

#include "wire.h"
#include "yasl/yasl.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <wayland-client.h>

/* Base object ID for server-allocated objects per the Wayland wire specification. */
#define MC_SERVER_ID_BASE 0xff000000u

/* Default timeout in milliseconds used when a wait call receives timeout_ms <= 0. */
#define MC_DEFAULT_TIMEOUT_MS 2000

/* Capacity limits for static configuration arrays. */
#define MC_MAX_CONFIG_OUTPUTS 8
#define MC_MAX_CONFIG_SEATS   4
#define MC_MAX_EXTRA_GLOBALS  8

/* xdg_toplevel state enum values from xdg-shell. */
enum mc_xdg_toplevel_state {
    MC_XDG_TOPLEVEL_STATE_MAXIMIZED = 1,
    MC_XDG_TOPLEVEL_STATE_FULLSCREEN = 2,
    MC_XDG_TOPLEVEL_STATE_RESIZING = 3,
    MC_XDG_TOPLEVEL_STATE_ACTIVATED = 4,
    MC_XDG_TOPLEVEL_STATE_TILED_LEFT = 5,
    MC_XDG_TOPLEVEL_STATE_TILED_RIGHT = 6,
    MC_XDG_TOPLEVEL_STATE_TILED_TOP = 7,
    MC_XDG_TOPLEVEL_STATE_TILED_BOTTOM = 8,
    MC_XDG_TOPLEVEL_STATE_SUSPENDED = 9,
};

/* xdg_positioner anchor enum values from xdg-shell. */
enum mc_xdg_positioner_anchor {
    MC_POS_ANCHOR_NONE = 0,
    MC_POS_ANCHOR_TOP = 1,
    MC_POS_ANCHOR_BOTTOM = 2,
    MC_POS_ANCHOR_LEFT = 3,
    MC_POS_ANCHOR_RIGHT = 4,
    MC_POS_ANCHOR_TOP_LEFT = 5,
    MC_POS_ANCHOR_BOTTOM_LEFT = 6,
    MC_POS_ANCHOR_TOP_RIGHT = 7,
    MC_POS_ANCHOR_BOTTOM_RIGHT = 8,
};

/* xdg_positioner gravity enum values from xdg-shell. */
enum mc_xdg_positioner_gravity {
    MC_POS_GRAVITY_NONE = 0,
    MC_POS_GRAVITY_TOP = 1,
    MC_POS_GRAVITY_BOTTOM = 2,
    MC_POS_GRAVITY_LEFT = 3,
    MC_POS_GRAVITY_RIGHT = 4,
    MC_POS_GRAVITY_TOP_LEFT = 5,
    MC_POS_GRAVITY_BOTTOM_LEFT = 6,
    MC_POS_GRAVITY_TOP_RIGHT = 7,
    MC_POS_GRAVITY_BOTTOM_RIGHT = 8,
};

/* xdg_positioner constraint adjustment bit flags from xdg-shell. */
enum mc_xdg_positioner_constraint {
    MC_POS_CONSTRAINT_NONE = 0,
    MC_POS_CONSTRAINT_SLIDE_X = 1,
    MC_POS_CONSTRAINT_SLIDE_Y = 2,
    MC_POS_CONSTRAINT_FLIP_X = 4,
    MC_POS_CONSTRAINT_FLIP_Y = 8,
    MC_POS_CONSTRAINT_RESIZE_X = 16,
    MC_POS_CONSTRAINT_RESIZE_Y = 32,
};

/* Decoration modes from xdg-decoration-unstable-v1. */
enum mc_decor_mode {
    MC_DECOR_MODE_CLIENT_SIDE = 1,
    MC_DECOR_MODE_SERVER_SIDE = 2,
};

/* Cursor shape enum values from cursor-shape-v1. */
enum mc_cursor_shape {
    MC_CURSOR_SHAPE_DEFAULT = 1,
    MC_CURSOR_SHAPE_POINTER = 4,
    MC_CURSOR_SHAPE_CROSSHAIR = 8,
    MC_CURSOR_SHAPE_TEXT = 9,
    MC_CURSOR_SHAPE_MOVE = 13,
    MC_CURSOR_SHAPE_EW_RESIZE = 26,
    MC_CURSOR_SHAPE_NS_RESIZE = 27,
    MC_CURSOR_SHAPE_NESW_RESIZE = 28,
    MC_CURSOR_SHAPE_NWSE_RESIZE = 29,
};

/* Pointer lock lifetime enum values from pointer-constraints-unstable-v1. */
enum mc_lock_lifetime {
    MC_LOCK_LIFETIME_ONESHOT = 1,
    MC_LOCK_LIFETIME_PERSISTENT = 2,
};

/* Tablet tool type enum values from tablet-v2. */
enum mc_tablet_tool_type {
    MC_TABLET_TOOL_PEN = 0x140,
    MC_TABLET_TOOL_ERASER = 0x141,
    MC_TABLET_TOOL_BRUSH = 0x142,
    MC_TABLET_TOOL_PENCIL = 0x143,
    MC_TABLET_TOOL_AIRBRUSH = 0x144,
    MC_TABLET_TOOL_FINGER = 0x145,
    MC_TABLET_TOOL_MOUSE = 0x146,
    MC_TABLET_TOOL_LENS = 0x147,
};

/* Tablet tool capability enum values from tablet-v2. */
enum mc_tablet_capability {
    MC_TABLET_CAP_TILT = 1,
    MC_TABLET_CAP_PRESSURE = 2,
    MC_TABLET_CAP_DISTANCE = 3,
    MC_TABLET_CAP_ROTATION = 4,
    MC_TABLET_CAP_SLIDER = 5,
    MC_TABLET_CAP_WHEEL = 6,
};

/* Tablet tool button states from tablet-v2. */
enum mc_tablet_button_state {
    MC_TABLET_BUTTON_RELEASED = 0,
    MC_TABLET_BUTTON_PRESSED = 1,
};

/* Tearing presentation hints from tearing-control-v1. */
enum mc_tearing_hint {
    MC_TEARING_HINT_VSYNC = 0,
    MC_TEARING_HINT_ASYNC = 1,
};

/* Presentation feedback kind flags from presentation-time. */
enum mc_presentation_kind {
    MC_PRES_KIND_VSYNC = 0x1,
    MC_PRES_KIND_HW_CLOCK = 0x2,
    MC_PRES_KIND_HW_COMPLETION = 0x4,
    MC_PRES_KIND_ZERO_COPY = 0x8,
    MC_PRES_KIND_FIXED_RATE = 0x10,
    MC_PRES_KIND_VARIABLE_RATE = 0x20,
};

/* Client-to-server request opcodes for request matching and assertions. */
enum mc_request_opcode {
    MC_OP_SURFACE_DESTROY = 0,
    MC_OP_SURFACE_ATTACH = 1,
    MC_OP_SURFACE_DAMAGE = 2,
    MC_OP_SURFACE_FRAME = 3,
    MC_OP_SURFACE_SET_OPAQUE_REGION = 4,
    MC_OP_SURFACE_SET_INPUT_REGION = 5,
    MC_OP_SURFACE_COMMIT = 6,
    MC_OP_SURFACE_SET_BUFFER_TRANSFORM = 7,
    MC_OP_SURFACE_SET_BUFFER_SCALE = 8,
    MC_OP_SURFACE_DAMAGE_BUFFER = 9,
    MC_OP_SURFACE_OFFSET = 10,

    MC_OP_BUFFER_DESTROY = 0,

    MC_OP_XDG_WM_BASE_PONG = 3,

    MC_OP_XDG_SURFACE_DESTROY = 0,
    MC_OP_XDG_SURFACE_GET_TOPLEVEL = 1,
    MC_OP_XDG_SURFACE_GET_POPUP = 2,
    MC_OP_XDG_SURFACE_SET_WINDOW_GEOMETRY = 3,
    MC_OP_XDG_SURFACE_ACK_CONFIGURE = 4,

    MC_OP_XDG_TOPLEVEL_DESTROY = 0,
    MC_OP_XDG_TOPLEVEL_SET_PARENT = 1,
    MC_OP_XDG_TOPLEVEL_SET_TITLE = 2,
    MC_OP_XDG_TOPLEVEL_SET_APP_ID = 3,
    MC_OP_XDG_TOPLEVEL_MOVE = 5,
    MC_OP_XDG_TOPLEVEL_RESIZE = 6,
    MC_OP_XDG_TOPLEVEL_SET_MAX_SIZE = 7,
    MC_OP_XDG_TOPLEVEL_SET_MIN_SIZE = 8,
    MC_OP_XDG_TOPLEVEL_SET_MAXIMIZED = 9,
    MC_OP_XDG_TOPLEVEL_UNSET_MAXIMIZED = 10,
    MC_OP_XDG_TOPLEVEL_SET_FULLSCREEN = 11,
    MC_OP_XDG_TOPLEVEL_UNSET_FULLSCREEN = 12,
    MC_OP_XDG_TOPLEVEL_SET_MINIMIZED = 13,

    MC_OP_XDG_POPUP_DESTROY = 0,
    MC_OP_XDG_POPUP_GRAB = 1,
    MC_OP_XDG_POPUP_REPOSITION = 2,

    MC_OP_VIEWPORT_DESTROY = 0,
    MC_OP_VIEWPORT_SET_SOURCE = 1,
    MC_OP_VIEWPORT_SET_DESTINATION = 2,

    MC_OP_POINTER_SET_CURSOR = 0,
    MC_OP_POINTER_RELEASE = 1,

    MC_OP_CURSOR_SHAPE_DESTROY = 0,
    MC_OP_CURSOR_SHAPE_SET_SHAPE = 1,

    MC_OP_PTR_CONSTRAINTS_LOCK_POINTER = 1,
    MC_OP_LOCKED_POINTER_DESTROY = 0,

    MC_OP_DATA_DEVICE_START_DRAG = 0,
    MC_OP_DATA_DEVICE_SET_SELECTION = 1,
    MC_OP_DATA_DEVICE_RELEASE = 2,

    MC_OP_DATA_SOURCE_OFFER = 0,
    MC_OP_DATA_SOURCE_DESTROY = 1,
    MC_OP_DATA_SOURCE_SET_ACTIONS = 2,

    MC_OP_DATA_OFFER_ACCEPT = 0,
    MC_OP_DATA_OFFER_RECEIVE = 1,
    MC_OP_DATA_OFFER_DESTROY = 2,
    MC_OP_DATA_OFFER_FINISH = 3,
    MC_OP_DATA_OFFER_SET_ACTIONS = 4,

    MC_OP_PRIMARY_DEVICE_SET_SELECTION = 0,
    MC_OP_PRIMARY_DEVICE_DESTROY = 1,
    MC_OP_PRIMARY_SOURCE_OFFER = 0,
    MC_OP_PRIMARY_SOURCE_DESTROY = 1,
    MC_OP_PRIMARY_OFFER_RECEIVE = 0,
    MC_OP_PRIMARY_OFFER_DESTROY = 1,

    MC_OP_TOPLEVEL_DRAG_DESTROY = 0,
    MC_OP_TOPLEVEL_DRAG_ATTACH = 1,

    MC_OP_TEXT_INPUT_DESTROY = 0,
    MC_OP_TEXT_INPUT_ENABLE = 1,
    MC_OP_TEXT_INPUT_DISABLE = 2,
    MC_OP_TEXT_INPUT_SET_SURROUNDING_TEXT = 3,
    MC_OP_TEXT_INPUT_SET_TEXT_CHANGE_CAUSE = 4,
    MC_OP_TEXT_INPUT_SET_CONTENT_TYPE = 5,
    MC_OP_TEXT_INPUT_SET_CURSOR_RECTANGLE = 6,
    MC_OP_TEXT_INPUT_COMMIT = 7,

    MC_OP_TABLET_TOOL_SET_CURSOR = 0,
    MC_OP_TABLET_TOOL_DESTROY = 1,

    MC_OP_FIFO_SET_BARRIER = 0,
    MC_OP_FIFO_WAIT_BARRIER = 1,
    MC_OP_FIFO_DESTROY = 2,

    MC_OP_COMMIT_TIMER_SET_TIMESTAMP = 0,
    MC_OP_COMMIT_TIMER_DESTROY = 1,

    MC_OP_TEARING_SET_HINT = 0,
    MC_OP_TEARING_DESTROY = 1,

    MC_OP_PRESENTATION_DESTROY = 0,
    MC_OP_PRESENTATION_FEEDBACK = 1,

    MC_OP_DECOR_MGR_DESTROY = 0,
    MC_OP_FRAC_SCALE_MGR_DESTROY = 0,
    MC_OP_VIEWPORTER_DESTROY = 0,
    MC_OP_CURSOR_SHAPE_MGR_DESTROY = 0,
    MC_OP_TEARING_MGR_DESTROY = 0,
    MC_OP_FIFO_MGR_DESTROY = 0,
    MC_OP_COMMIT_TIMING_MGR_DESTROY = 0,
    MC_OP_TOPLEVEL_DRAG_MGR_DESTROY = 0,
    MC_OP_PRIMARY_MGR_DESTROY = 2,
    MC_OP_TABLET_MGR_DESTROY = 1,
    MC_OP_TEXT_INPUT_MGR_DESTROY = 0,
    MC_OP_REL_PTR_MGR_DESTROY = 0,
    MC_OP_PTR_CONSTRAINTS_DESTROY = 0,

    MC_OP_XDG_OUTPUT_MGR_DESTROY = 0,
    MC_OP_XDG_OUTPUT_MGR_GET_XDG_OUTPUT = 1,
    MC_OP_XDG_OUTPUT_DESTROY = 0,
};

/* Protocol object kinds tracked by the mock compositor. */
enum mc_obj_kind {
    MC_OBJ_NONE = 0,
    MC_OBJ_DISPLAY,
    MC_OBJ_REGISTRY,
    MC_OBJ_CALLBACK,
    MC_OBJ_COMPOSITOR,
    MC_OBJ_REGION,
    MC_OBJ_SHM,
    MC_OBJ_SHM_POOL,
    MC_OBJ_BUFFER,
    MC_OBJ_SURFACE,
    MC_OBJ_XDG_WM_BASE,
    MC_OBJ_XDG_SURFACE,
    MC_OBJ_XDG_TOPLEVEL,
    MC_OBJ_XDG_POPUP,
    MC_OBJ_XDG_POSITIONER,
    MC_OBJ_DECOR_MGR,
    MC_OBJ_DECOR,
    MC_OBJ_FRAC_SCALE_MGR,
    MC_OBJ_FRAC_SCALE,
    MC_OBJ_VIEWPORTER,
    MC_OBJ_VIEWPORT,
    MC_OBJ_OUTPUT,
    MC_OBJ_SEAT,
    MC_OBJ_POINTER,
    MC_OBJ_KEYBOARD,
    MC_OBJ_TOUCH,
    MC_OBJ_DATA_MGR,
    MC_OBJ_DATA_DEVICE,
    MC_OBJ_DATA_SOURCE,
    MC_OBJ_DATA_OFFER,
    MC_OBJ_PRIMARY_MGR,
    MC_OBJ_PRIMARY_DEVICE,
    MC_OBJ_PRIMARY_SOURCE,
    MC_OBJ_PRIMARY_OFFER,
    MC_OBJ_TEXT_INPUT_MGR,
    MC_OBJ_TEXT_INPUT,
    MC_OBJ_TABLET_MGR,
    MC_OBJ_TABLET_SEAT,
    MC_OBJ_TABLET,
    MC_OBJ_TABLET_TOOL,
    MC_OBJ_TABLET_PAD,
    MC_OBJ_REL_PTR_MGR,
    MC_OBJ_REL_PTR,
    MC_OBJ_PTR_CONSTRAINTS,
    MC_OBJ_LOCKED_PTR,
    MC_OBJ_CONFINED_PTR,
    MC_OBJ_CURSOR_SHAPE_MGR,
    MC_OBJ_CURSOR_SHAPE_DEV,
    MC_OBJ_TOPLEVEL_DRAG_MGR,
    MC_OBJ_TOPLEVEL_DRAG,
    MC_OBJ_PRESENTATION,
    MC_OBJ_PRESENTATION_FB,
    MC_OBJ_FIFO_MGR,
    MC_OBJ_FIFO,
    MC_OBJ_COMMIT_TIMING_MGR,
    MC_OBJ_COMMIT_TIMER,
    MC_OBJ_TEARING_MGR,
    MC_OBJ_TEARING_CONTROL,
    MC_OBJ_XDG_OUTPUT_MGR,
    MC_OBJ_XDG_OUTPUT,
    MC_OBJ_SYSTEM_BELL,
    MC_OBJ_UNKNOWN_GLOBAL,
};

/* Bitmask of per-seat child objects used by mc_wait_seat(). */
enum mc_seat_obj_mask {
    MC_SEAT_HAS_SEAT = 1u << 0,
    MC_SEAT_HAS_POINTER = 1u << 1,
    MC_SEAT_HAS_KEYBOARD = 1u << 2,
    MC_SEAT_HAS_TOUCH = 1u << 3,
    MC_SEAT_HAS_DATA_DEVICE = 1u << 4,
    MC_SEAT_HAS_PRIMARY_DEVICE = 1u << 5,
    MC_SEAT_HAS_TEXT_INPUT = 1u << 6,
    MC_SEAT_HAS_TABLET_SEAT = 1u << 7,
    MC_SEAT_HAS_REL_POINTER = 1u << 8,
    MC_SEAT_HAS_CURSOR_SHAPE = 1u << 9,
};

/* Initial attributes of one mock wl_output global. Zero fields use 1920x1080 @ 60 Hz,
 * scale 1, normal transform, and generated names. Set refresh_mhz to -1 to emit 0 mHz. */
struct mc_output_config {
    int32_t x, y;
    int32_t width, height;
    int32_t refresh_mhz;
    int32_t physical_w_mm, physical_h_mm;
    int32_t scale;
    int32_t transform;
    const char *name;
    const char *make;
    const char *model;
};

/* Extra global advertised verbatim by wl_registry.global. */
struct mc_extra_global {
    const char *interface;
    uint32_t version;
};

/* Configuration for mc_start(). A zero-initialized struct enables a full modern desktop
 * compositor with one 1920x1080@60Hz output, one seat (pointer+keyboard+touch), all
 * extension globals, and automatic configure, buffer release, and frame callbacks. */
struct mc_config {
    size_t output_count;
    struct mc_output_config outputs[MC_MAX_CONFIG_OUTPUTS];
    uint32_t output_version;
    bool no_initial_output;
    bool manual_output_info;

    size_t seat_count;
    uint32_t seat_caps[MC_MAX_CONFIG_SEATS];
    bool no_seat;
    bool no_seat_caps_on_bind;

    uint32_t compositor_version;
    uint32_t shm_version;
    uint32_t wm_base_version;
    uint32_t seat_version;
    uint32_t data_mgr_version;

    bool no_data_device;
    bool no_primary_selection;
    bool no_text_input;
    bool no_fractional_scale;
    bool no_viewporter;
    bool no_tablet;
    bool no_relative_pointer;
    bool no_pointer_constraints;
    bool no_cursor_shape;
    bool no_toplevel_drag;
    bool no_decor;
    bool no_presentation;
    bool no_fifo;
    bool no_commit_timing;
    bool no_tearing;

    bool advertise_dmabuf;
    bool advertise_wl_drm;
    bool advertise_xdg_output;
    uint32_t xdg_output_version;
    size_t extra_global_count;
    struct mc_extra_global extra_globals[MC_MAX_EXTRA_GLOBALS];

    bool has_pres_clock;
    uint32_t pres_clock;
    bool manual_pres_clock;
    /* Version of the advertised wp_presentation global, 1 to 3; 0 advertises version 3. */
    uint32_t presentation_version;

    bool manual_configure;
    bool manual_buffer_release;
    bool manual_frame_done;
    /* Checks at each wl_surface.commit that the width and height of the surface's buffer are
     * multiples of its buffer scale, and otherwise sends the invalid_size protocol error, as a
     * compositor does for a surface without a viewport destination. */
    bool check_buffer_scale;
    /* Sends the xdg_surface protocol errors for configure acknowledgements: unconfigured_buffer
     * for a commit that carries a buffer before the xdg_surface acknowledged any configure, and
     * invalid_serial for an ack_configure of a serial that the xdg_surface never received or
     * that an earlier acknowledgement consumed. */
    bool check_configure_serials;
    uint32_t auto_decor_mode;
    int32_t init_toplevel_w;
    int32_t init_toplevel_h;
};

/* Requests that one wl_surface.commit applied, recorded in commit order. */
struct mc_commit_info {
    /* Buffer that the surface has after the commit, 0 for none, and its size; attached is
     * set when the commit carried wl_surface.attach. */
    uint32_t buffer_id;
    int32_t buffer_width, buffer_height;
    bool attached;
    /* Buffer scale after the commit; scale_set when the commit carried set_buffer_scale. */
    int32_t buffer_scale;
    bool scale_set;
    /* Serial of the last xdg_surface.ack_configure before the commit, when acked is set. */
    uint32_t ack_serial;
    bool acked;
    /* Viewport destination that the commit carried, when viewport_set is set. */
    int32_t viewport_w, viewport_h;
    bool viewport_set;
};

/* Damage rectangle recorded from wl_surface.damage or wl_surface.damage_buffer. */
struct mc_damage_rect {
    int32_t x, y, width, height;
};

/* Recorded state of an xdg_positioner captured when attached to a popup or reposition. */
struct mc_positioner_state {
    int32_t width, height;
    int32_t anchor_x, anchor_y, anchor_w, anchor_h;
    uint32_t anchor, gravity, constraint_adjustment;
    int32_t offset_x, offset_y;
    bool reactive;
    int32_t parent_w, parent_h;
    uint32_t parent_configure;
};

/* Snapshot of a tracked wl_surface and its associated shell, scaling, and pacing objects. */
struct mc_surface_info {
    uint32_t surface_id;
    uint32_t xdg_surface_id;
    uint32_t toplevel_id;
    uint32_t popup_id;
    uint32_t parent_xdg_id;
    uint32_t decor_id;
    uint32_t frac_scale_id;
    uint32_t viewport_id;
    uint32_t fifo_id;
    uint32_t commit_timer_id;
    uint32_t tearing_id;
    uint32_t last_buffer_id;
    uint32_t last_frame_cb_id;
    uint32_t last_pres_fb_id;
    uint32_t commit_count;
    uint32_t ack_count;
    uint32_t last_ack_serial;
    int32_t buffer_scale;
    int32_t viewport_dst_w, viewport_dst_h;
    int32_t min_w, min_h, max_w, max_h;
    int32_t geom_x, geom_y, geom_w, geom_h;
    bool has_window_geom;
    char title[128];
    char app_id[128];
    bool configured;
    bool destroyed;
    uint32_t damage_count;
    struct mc_damage_rect last_damage;
    bool last_damage_was_buffer;
    uint32_t fifo_set_barrier_count;
    uint32_t fifo_wait_barrier_count;
    uint64_t last_commit_timer_ns;
    uint32_t commit_timer_set_count;
    uint32_t tearing_hint;
    uint32_t tearing_set_count;
    /* Numbers of wp_fifo_v1, wp_commit_timer_v1, and wp_tearing_control_v1 objects that the
     * client created for the surface, destroyed objects included. */
    uint32_t fifo_create_count;
    uint32_t commit_timer_create_count;
    uint32_t tearing_create_count;
    struct mc_positioner_state positioner;
    uint32_t reposition_count;
    uint32_t last_reposition_token;
    uint32_t grab_serial;
};

/* Snapshot of a tracked wl_seat and its bound devices, cursor, lock, drag, and IME state. */
struct mc_seat_info {
    uint32_t global_name;
    uint32_t seat_id;
    uint32_t pointer_id;
    uint32_t keyboard_id;
    uint32_t touch_id;
    uint32_t data_device_id;
    uint32_t primary_device_id;
    uint32_t text_input_id;
    uint32_t tablet_seat_id;
    uint32_t rel_pointer_id;
    uint32_t pointer_shape_dev_id;

    uint32_t active_lock_id;
    uint32_t lock_create_count;
    uint32_t lock_destroy_count;
    uint32_t last_lock_surface_id;
    uint32_t last_lock_lifetime;

    uint32_t cursor_set_count;
    uint32_t cursor_hide_count;
    uint32_t last_cursor_surface_id;
    uint32_t last_cursor_serial;
    int32_t last_cursor_hx, last_cursor_hy;
    uint32_t cursor_shape_count;
    uint32_t last_cursor_shape;
    uint32_t last_cursor_shape_serial;

    uint32_t selection_source_id;
    uint32_t selection_serial;
    uint32_t primary_source_id;
    uint32_t primary_serial;

    uint32_t drag_source_id;
    uint32_t drag_origin_surface_id;
    uint32_t drag_icon_surface_id;
    uint32_t drag_serial;
    uint32_t toplevel_drag_id;
    uint32_t toplevel_drag_destroy_count;
    uint32_t toplevel_drag_attach_count;

    uint32_t ime_enable_count;
    uint32_t ime_disable_count;
    uint32_t ime_commit_count;
    bool ime_enabled;
    char ime_surrounding[256];
    int32_t ime_cursor, ime_anchor;
    uint32_t ime_content_hint, ime_content_purpose;
    int32_t ime_rect_x, ime_rect_y, ime_rect_w, ime_rect_h;
};

/* Snapshot of a server-created tablet tool and its cursor requests. */
struct mc_tool_info {
    uint32_t tool_id;
    uint32_t shape_dev_id;
    uint32_t cursor_set_count;
    uint32_t cursor_hide_count;
    uint32_t last_cursor_surface_id;
    uint32_t last_cursor_serial;
    uint32_t cursor_shape_count;
    uint32_t last_cursor_shape;
    uint32_t last_cursor_shape_serial;
    bool destroyed;
};

/* Snapshot of a server-created data or primary selection offer. */
struct mc_offer_info {
    uint32_t offer_id;
    bool is_primary;
    bool accept_called;
    bool accepted;
    uint32_t accept_count;
    uint32_t last_accept_serial;
    char accept_mime[128];
    bool receive_called;
    uint32_t receive_count;
    char receive_mime[128];
    bool has_receive_fd;
    uint32_t finish_count;
    uint32_t destroy_count;
    bool destroyed;
};

/* Value copy of a recorded client request for thread-safe inspection. */
struct mc_req_view {
    uint64_t seq;
    uint32_t obj_id;
    enum mc_obj_kind kind;
    uint16_t opcode;
    uint8_t args[256];
    size_t args_len;
    bool has_fd;
};

/* Opaque mock Wayland compositor instance running on a background thread. */
struct mc;

/* Starts a mock Wayland compositor with cfg (or defaults when NULL) and returns the
 * owned handle. Release it with mc_stop(). */
struct mc *mc_start(const struct mc_config *cfg);

/* Stops the compositor thread, closes all open file descriptors, restores environment
 * variables saved by mc_start(), and frees all memory. NULL is a no-op. */
void mc_stop(struct mc *mc);

/* Returns the client socket descriptor created by mc_start(), or -1 if already handed
 * off to yasl_init(). */
int mc_client_fd(const struct mc *mc);

/* Connects YASL to mc using WAYLAND_SOCKET with backend forced to YASL_BACKEND_WAYLAND
 * and restores WAYLAND_SOCKET and WAYLAND_DISPLAY immediately after yasl_init() returns.
 * Returns the status code from yasl_init(). */
int mc_init_yasl(struct mc *mc, const struct yasl_options *opts);

/* Shuts down the compositor end of the active socket to trigger YASL_EVENT_DISPLAY_LOST;
 * the compositor thread closes it. */
void mc_disconnect(struct mc *mc);

/* Creates a fresh socketpair, resets per-connection wire object state while preserving
 * the configured globals, sets WAYLAND_SOCKET to the new client descriptor, and resumes
 * polling the new server descriptor. Returns the new client descriptor, or -1 on error. */
int mc_prepare_reconnect(struct mc *mc);

/* Returns the wl_surface wire object ID of a YASL surface using public yasl_surface_get_native(),
 * or 0 if unavailable. */
uint32_t mc_surface_id(const yasl_surface *surface);

/* Flushes buffered outbound Wayland requests for surface's display without consuming
 * YASL events. */
void mc_display_flush(const yasl_surface *surface);

/* Runs wl_display_roundtrip() on surface's native display. Returns 0 on success or -1. */
int mc_display_roundtrip(const yasl_surface *surface);

/* Allocates and returns a unique nonzero protocol serial. */
uint32_t mc_next_serial(struct mc *mc);

/* Returns the sequence number of the latest client request recorded by mc. */
uint64_t mc_req_seq(struct mc *mc);

/* Counts recorded requests matching obj_id and opcode with seq > after_seq. */
size_t mc_count_requests(struct mc *mc, uint32_t obj_id, uint16_t opcode, uint64_t after_seq);

/* Counts recorded requests matching kind and opcode with seq > after_seq. */
size_t mc_count_kind_requests(struct mc *mc, enum mc_obj_kind kind, uint16_t opcode,
                              uint64_t after_seq);

/* Copies the recorded request at 1-based sequence number seq into out. Returns false
 * if seq is out of range. */
bool mc_get_request(struct mc *mc, uint64_t seq, struct mc_req_view *out);

/* Waits up to timeout_ms (defaulting to MC_DEFAULT_TIMEOUT_MS when <= 0) for a request
 * matching kind and opcode with seq > after_seq. Writes the match to out when non-NULL
 * and returns false on timeout. */
bool mc_wait_request(struct mc *mc, enum mc_obj_kind kind, uint16_t opcode,
                     uint64_t after_seq, int timeout_ms, struct mc_req_view *out);

/* Waits up to timeout_ms for a request matching obj_id and opcode with seq > after_seq.
 * Writes the match to out when non-NULL and returns false on timeout. */
bool mc_wait_obj_request(struct mc *mc, uint32_t obj_id, uint16_t opcode,
                         uint64_t after_seq, int timeout_ms, struct mc_req_view *out);

/* Waits up to timeout_ms until pred(mc, ud) returns true, re-checking whenever
 * compositor state changes. pred may call any mc_get_* or mc_count_* helper. */
bool mc_wait_until(struct mc *mc, bool (*pred)(struct mc *mc, void *ud), void *ud,
                   int timeout_ms);

/* Copies the snapshot of surface_id into out. Returns false if surface_id is unknown. */
bool mc_get_surface(struct mc *mc, uint32_t surface_id, struct mc_surface_info *out);

/* Copies up to cap - 1 bytes of the full title last received via xdg_toplevel.set_title for
 * surface_id into out (NUL-terminated when cap > 0) and writes the full byte length to len_out
 * when len_out is not NULL. Returns false if surface_id is unknown or has not received a title. */
bool mc_get_surface_title(struct mc *mc, uint32_t surface_id,
                          char *out, size_t cap, size_t *len_out);

/* Waits up to timeout_ms for the index-th (0-based) toplevel to be created and writes
 * its snapshot to out when non-NULL. */
bool mc_wait_toplevel(struct mc *mc, size_t index, int timeout_ms, struct mc_surface_info *out);

/* Waits up to timeout_ms for the index-th (0-based) popup to be created and writes
 * its snapshot to out when non-NULL. */
bool mc_wait_popup(struct mc *mc, size_t index, int timeout_ms, struct mc_surface_info *out);

/* Copies the index-th (0-based) xdg_popup.reposition token and positioner snapshot for
 * popup_id into token_out and pos_out. Returns false if index is out of range. */
bool mc_popup_get_reposition(struct mc *mc, uint32_t popup_id, size_t index,
                             uint32_t *token_out, struct mc_positioner_state *pos_out);

/* Returns the wl_buffer ID attached on the commit_index-th (0-based) commit of
 * surface_id, or 0 if out of range or no buffer was attached. */
uint32_t mc_surface_buffer_at(struct mc *mc, uint32_t surface_id, size_t commit_index);

/* Copies the record of the commit_index-th (0-based) wl_surface.commit of surface_id to out.
 * Returns false when the surface has no such commit. */
bool mc_surface_commit_at(struct mc *mc, uint32_t surface_id, size_t commit_index,
                          struct mc_commit_info *out);

/* Returns the number of protocol errors that the compositor sent to the client. */
uint32_t mc_protocol_errors(struct mc *mc);

/* Returns the ID of the first wp_presentation_feedback of surface_id that attaches to its
 * commit_index-th (0-based) wl_surface.commit, counting every commit, or 0 when no feedback
 * attaches to that commit. A feedback attaches to the first commit after its request. */
uint32_t mc_surface_feedback_at(struct mc *mc, uint32_t surface_id, size_t commit_index);

/* Returns the version at which the client bound the current wp_presentation, or 0 when no
 * wp_presentation is bound. */
uint32_t mc_presentation_version(struct mc *mc);

/* Copies the width and height recorded from wl_shm_pool.create_buffer for buffer_id
 * into width_out and height_out when non-NULL. Returns false if buffer_id is unknown. */
bool mc_get_buffer_size(struct mc *mc, uint32_t buffer_id,
                        int32_t *width_out, int32_t *height_out);

/* Copies the WL_SHM_FORMAT_* value recorded from wl_shm_pool.create_buffer for buffer_id into
 * format_out when non-NULL. Returns false if buffer_id is unknown. */
bool mc_get_buffer_format(struct mc *mc, uint32_t buffer_id, uint32_t *format_out);

/* Copies the snapshot of seat_idx into out. Returns false if seat_idx is out of range. */
bool mc_get_seat(struct mc *mc, size_t seat_idx, struct mc_seat_info *out);

/* Waits up to timeout_ms until all objects specified by obj_mask (enum mc_seat_obj_mask)
 * exist on seat_idx. Writes the seat snapshot to out when non-NULL. */
bool mc_wait_seat(struct mc *mc, size_t seat_idx, unsigned obj_mask, int timeout_ms,
                  struct mc_seat_info *out);

/* Copies the snapshot of server-created tablet tool_id into out. Returns false if unknown. */
bool mc_get_tool(struct mc *mc, uint32_t tool_id, struct mc_tool_info *out);

/* Copies the snapshot of server-created offer_id into out. Returns false if unknown. */
bool mc_get_offer(struct mc *mc, uint32_t offer_id, struct mc_offer_info *out);

/* Waits up to timeout_ms until the client sends receive() on offer_id. Writes the offer
 * snapshot to out when non-NULL. */
bool mc_wait_offer_receive(struct mc *mc, uint32_t offer_id, int timeout_ms,
                           struct mc_offer_info *out);

/* Transfers ownership of the pipe file descriptor received from wl_data_offer.receive or
 * zwp_primary_selection_offer_v1.receive for offer_id to the caller. Returns -1 if none. */
int mc_take_offer_receive_fd(struct mc *mc, uint32_t offer_id);

/* Queues a copy of data (len bytes) to be written nonblockingly into offer_id's receive
 * pipe by the compositor thread, closing the pipe when done. Safe to call either before
 * or after the client sends receive(). Returns false if offer_id is unknown or OOM. */
bool mc_offer_feed(struct mc *mc, uint32_t offer_id, const void *data, size_t len);

/* Takes ownership of fd and writes a copy of data (len bytes) to it nonblockingly on the
 * compositor thread, closing fd on completion or error. Returns false on invalid fd or OOM. */
bool mc_feed_fd(struct mc *mc, int fd, const void *data, size_t len);

/* Returns true if the client offered mime on data source or primary source source_id. */
bool mc_source_has_mime(struct mc *mc, uint32_t source_id, const char *mime);

/* Returns the latest serial received via xdg_wm_base.pong, or 0 if none arrived. */
uint32_t mc_last_pong_serial(struct mc *mc);

/* Returns the client-bound wl_output object ID for output_idx, or 0 if unbound. */
uint32_t mc_output_id(struct mc *mc, size_t output_idx);

/* Returns the client-bound zxdg_output_v1 object ID for output_idx, or 0 if unbound. */
uint32_t mc_xdg_output_id(struct mc *mc, size_t output_idx);

/* Waits up to timeout_ms (defaulting to MC_DEFAULT_TIMEOUT_MS when <= 0) until the
 * client binds a zxdg_output_v1 object for output_idx. Returns false on timeout. */
bool mc_wait_xdg_output(struct mc *mc, size_t output_idx, int timeout_ms);

/* Returns the wl_registry global name for output_idx, or 0 if out of range. */
uint32_t mc_output_global_name(struct mc *mc, size_t output_idx);

/* Returns the wl_registry global name for seat_idx, or 0 if out of range. */
uint32_t mc_seat_global_name(struct mc *mc, size_t seat_idx);

/* Returns the wl_registry global name advertised for the first global matching kind,
 * or 0 if no global of that kind was advertised. */
uint32_t mc_global_name(struct mc *mc, enum mc_obj_kind kind);

/* Returns the number of client destructor requests received on objects bound to
 * global_name, or 0 if global_name is unknown or was not destroyed. */
uint32_t mc_global_destroy_count(struct mc *mc, uint32_t global_name);

/* Announces a new global over wl_registry.global and returns its global name. A
 * wp_presentation global behaves as the initial one does: the mock sends clock_id on bind
 * unless manual_pres_clock is set, and records feedback requests. Any other interface is
 * inert. */
uint32_t mc_add_global(struct mc *mc, const char *interface, uint32_t version);

/* Appends a new wl_output with cfg (or defaults when NULL), announces it via
 * wl_registry.global, writes its output index to out_idx when non-NULL, and returns its
 * global name. */
uint32_t mc_add_output(struct mc *mc, const struct mc_output_config *cfg, size_t *out_idx);

/* Sends wl_registry.global_remove(global_name) and marks the global removed. */
bool mc_send_global_remove(struct mc *mc, uint32_t global_name);

/* Sends wl_registry.global_remove for output_idx. */
bool mc_remove_output(struct mc *mc, size_t output_idx);

/* Sends wl_registry.global_remove for seat_idx. */
bool mc_remove_seat(struct mc *mc, size_t seat_idx);

/* Sends wl_output.geometry on output_idx. */
bool mc_send_output_geometry(struct mc *mc, size_t output_idx, int32_t x, int32_t y,
                             int32_t phys_w, int32_t phys_h, int32_t subpixel,
                             const char *make, const char *model, int32_t transform);

/* Sends wl_output.mode on output_idx. */
bool mc_send_output_mode(struct mc *mc, size_t output_idx, uint32_t flags,
                         int32_t width, int32_t height, int32_t refresh_mhz);

/* Sends wl_output.scale on output_idx. */
bool mc_send_output_scale(struct mc *mc, size_t output_idx, int32_t factor);

/* Sends wl_output.name on output_idx. */
bool mc_send_output_name(struct mc *mc, size_t output_idx, const char *name);

/* Sends wl_output.description on output_idx. */
bool mc_send_output_description(struct mc *mc, size_t output_idx, const char *desc);

/* Sends wl_output.done on output_idx. */
bool mc_send_output_done(struct mc *mc, size_t output_idx);

/* Sends zxdg_output_v1.logical_position(x, y) on output_idx. */
bool mc_send_xdg_output_logical_position(struct mc *mc, size_t output_idx,
                                         int32_t x, int32_t y);

/* Sends zxdg_output_v1.logical_size(width, height) on output_idx. */
bool mc_send_xdg_output_logical_size(struct mc *mc, size_t output_idx,
                                     int32_t width, int32_t height);

/* Sends zxdg_output_v1.done on output_idx. */
bool mc_send_xdg_output_done(struct mc *mc, size_t output_idx);

/* Sends zxdg_output_v1.name(name) on output_idx. */
bool mc_send_xdg_output_name(struct mc *mc, size_t output_idx, const char *name);

/* Sends zxdg_output_v1.description(desc) on output_idx. */
bool mc_send_xdg_output_description(struct mc *mc, size_t output_idx, const char *desc);

/* Sends xdg_surface.configure(serial). */
bool mc_send_xdg_surface_configure(struct mc *mc, uint32_t xdg_surface_id, uint32_t serial);

/* Sends xdg_toplevel.configure(w, h, states[0..nstates-1]). When serial != 0, also sends
 * xdg_surface.configure(serial) on the associated xdg_surface. */
bool mc_send_toplevel_configure(struct mc *mc, uint32_t toplevel_id, int32_t w, int32_t h,
                                const uint32_t *states, size_t nstates, uint32_t serial);

/* Sends xdg_toplevel.close on toplevel_id. */
bool mc_send_toplevel_close(struct mc *mc, uint32_t toplevel_id);

/* Sends xdg_popup.configure(x, y, w, h). When serial != 0, also sends
 * xdg_surface.configure(serial) on the associated xdg_surface. */
bool mc_send_popup_configure(struct mc *mc, uint32_t popup_id, int32_t x, int32_t y,
                             int32_t w, int32_t h, uint32_t serial);

/* Sends xdg_popup.repositioned(token) on popup_id. */
bool mc_send_popup_repositioned(struct mc *mc, uint32_t popup_id, uint32_t token);

/* Sends xdg_popup.popup_done on popup_id. */
bool mc_send_popup_done(struct mc *mc, uint32_t popup_id);

/* Sends wl_surface.enter(output) for surface_id and output_idx. */
bool mc_send_surface_enter(struct mc *mc, uint32_t surface_id, size_t output_idx);

/* Sends wl_surface.leave(output) for surface_id and output_idx. */
bool mc_send_surface_leave(struct mc *mc, uint32_t surface_id, size_t output_idx);

/* Sends wl_surface.preferred_buffer_scale(factor) on surface_id. */
bool mc_send_surface_preferred_scale(struct mc *mc, uint32_t surface_id, int32_t factor);

/* Sends wp_fractional_scale_v1.preferred_scale(scale_120) on frac_scale_id. */
bool mc_send_fractional_scale(struct mc *mc, uint32_t frac_scale_id, uint32_t scale_120);

/* Sends zxdg_toplevel_decoration_v1.configure(mode) on decor_id. */
bool mc_send_decor_configure(struct mc *mc, uint32_t decor_id, uint32_t mode);

/* Sends wl_buffer.release on buffer_id. */
bool mc_send_buffer_release(struct mc *mc, uint32_t buffer_id);

/* Sends wl_callback.done(time_ms) and wl_display.delete_id(callback_id). */
bool mc_send_frame_done(struct mc *mc, uint32_t callback_id, uint32_t time_ms);

/* Sends xdg_wm_base.ping(serial). */
bool mc_send_wm_ping(struct mc *mc, uint32_t serial);

/* Sends wl_seat.capabilities(caps) on seat_idx. */
bool mc_send_seat_capabilities(struct mc *mc, size_t seat_idx, uint32_t caps);

/* Sends wl_pointer.enter(serial, surface_id, x, y) on seat_idx. */
bool mc_send_pointer_enter(struct mc *mc, size_t seat_idx, uint32_t serial,
                           uint32_t surface_id, double x, double y);

/* Sends wl_pointer.leave(serial, surface_id) on seat_idx. */
bool mc_send_pointer_leave(struct mc *mc, size_t seat_idx, uint32_t serial,
                           uint32_t surface_id);

/* Sends wl_pointer.motion(time_ms, x, y) on seat_idx. */
bool mc_send_pointer_motion(struct mc *mc, size_t seat_idx, uint32_t time_ms,
                            double x, double y);

/* Sends wl_pointer.button(serial, time_ms, button, state) on seat_idx. */
bool mc_send_pointer_button(struct mc *mc, size_t seat_idx, uint32_t serial,
                            uint32_t time_ms, uint32_t button, uint32_t state);

/* Sends wl_pointer.axis(time_ms, axis, value) on seat_idx. */
bool mc_send_pointer_axis(struct mc *mc, size_t seat_idx, uint32_t time_ms,
                          uint32_t axis, double value);

/* Sends wl_pointer.axis_source(source) on seat_idx. */
bool mc_send_pointer_axis_source(struct mc *mc, size_t seat_idx, uint32_t source);

/* Sends wl_pointer.axis_stop(time_ms, axis) on seat_idx. */
bool mc_send_pointer_axis_stop(struct mc *mc, size_t seat_idx, uint32_t time_ms, uint32_t axis);

/* Sends wl_pointer.axis_discrete(axis, discrete) on seat_idx. */
bool mc_send_pointer_axis_discrete(struct mc *mc, size_t seat_idx, uint32_t axis,
                                   int32_t discrete);

/* Sends wl_pointer.axis_value120(axis, value120) on seat_idx. */
bool mc_send_pointer_axis_value120(struct mc *mc, size_t seat_idx, uint32_t axis,
                                   int32_t value120);

/* Sends wl_pointer.frame on seat_idx. */
bool mc_send_pointer_frame(struct mc *mc, size_t seat_idx);

/* Sends zwp_relative_pointer_v1.relative_motion on seat_idx. */
bool mc_send_relative_motion(struct mc *mc, size_t seat_idx, uint64_t time_us,
                             double dx, double dy, double dx_unaccel, double dy_unaccel);

/* Sends zwp_locked_pointer_v1.locked on lock_id. */
bool mc_send_locked_pointer_locked(struct mc *mc, uint32_t lock_id);

/* Sends zwp_locked_pointer_v1.unlocked on lock_id. */
bool mc_send_locked_pointer_unlocked(struct mc *mc, uint32_t lock_id);

/* Sends wl_touch.down on seat_idx. */
bool mc_send_touch_down(struct mc *mc, size_t seat_idx, uint32_t serial, uint32_t time_ms,
                        uint32_t surface_id, int32_t touch_id, double x, double y);

/* Sends wl_touch.up on seat_idx. */
bool mc_send_touch_up(struct mc *mc, size_t seat_idx, uint32_t serial, uint32_t time_ms,
                      int32_t touch_id);

/* Sends wl_touch.motion on seat_idx. */
bool mc_send_touch_motion(struct mc *mc, size_t seat_idx, uint32_t time_ms,
                          int32_t touch_id, double x, double y);

/* Sends wl_touch.frame on seat_idx. */
bool mc_send_touch_frame(struct mc *mc, size_t seat_idx);

/* Sends wl_touch.cancel on seat_idx. */
bool mc_send_touch_cancel(struct mc *mc, size_t seat_idx);

/* Allocates a server-side zwp_tablet_v2 ID (>= MC_SERVER_ID_BASE), emits tablet_added,
 * name, id, path, and done on seat_idx's tablet seat, and returns the tablet ID (0 on error). */
uint32_t mc_send_tablet_added(struct mc *mc, size_t seat_idx, const char *name,
                              uint32_t vid, uint32_t pid, const char *path);

/* Sends zwp_tablet_v2.removed on tablet_id. */
bool mc_send_tablet_removed(struct mc *mc, uint32_t tablet_id);

/* Allocates a server-side zwp_tablet_tool_v2 ID (>= MC_SERVER_ID_BASE), emits tool_added,
 * type, hardware_serial, hardware_id_wacom, each capability, and done on seat_idx's tablet
 * seat, and returns the tool ID (0 on error). */
uint32_t mc_send_tablet_tool_added(struct mc *mc, size_t seat_idx, uint32_t type,
                                   uint64_t hw_serial, uint64_t hw_id,
                                   const uint32_t *caps, size_t ncaps);

/* Sends zwp_tablet_tool_v2.type on tool_id. */
bool mc_send_tablet_tool_type(struct mc *mc, uint32_t tool_id, uint32_t type);

/* Sends zwp_tablet_tool_v2.removed on tool_id. */
bool mc_send_tablet_tool_removed(struct mc *mc, uint32_t tool_id);

/* Sends zwp_tablet_tool_v2.proximity_in(serial, tablet_id, surface_id) on tool_id. */
bool mc_send_tablet_proximity_in(struct mc *mc, uint32_t tool_id, uint32_t serial,
                                 uint32_t tablet_id, uint32_t surface_id);

/* Sends zwp_tablet_tool_v2.proximity_out on tool_id. */
bool mc_send_tablet_proximity_out(struct mc *mc, uint32_t tool_id);

/* Sends zwp_tablet_tool_v2.down(serial) on tool_id. */
bool mc_send_tablet_down(struct mc *mc, uint32_t tool_id, uint32_t serial);

/* Sends zwp_tablet_tool_v2.up on tool_id. */
bool mc_send_tablet_up(struct mc *mc, uint32_t tool_id);

/* Sends zwp_tablet_tool_v2.motion(x, y) on tool_id. */
bool mc_send_tablet_motion(struct mc *mc, uint32_t tool_id, double x, double y);

/* Sends zwp_tablet_tool_v2.pressure(pressure) on tool_id. */
bool mc_send_tablet_pressure(struct mc *mc, uint32_t tool_id, uint32_t pressure);

/* Sends zwp_tablet_tool_v2.distance(distance) on tool_id. */
bool mc_send_tablet_distance(struct mc *mc, uint32_t tool_id, uint32_t distance);

/* Sends zwp_tablet_tool_v2.tilt(tilt_x, tilt_y) on tool_id. */
bool mc_send_tablet_tilt(struct mc *mc, uint32_t tool_id, double tilt_x, double tilt_y);

/* Sends zwp_tablet_tool_v2.rotation(degrees) on tool_id. */
bool mc_send_tablet_rotation(struct mc *mc, uint32_t tool_id, double degrees);

/* Sends zwp_tablet_tool_v2.slider(position) on tool_id. */
bool mc_send_tablet_slider(struct mc *mc, uint32_t tool_id, int32_t position);

/* Sends zwp_tablet_tool_v2.wheel(degrees, clicks) on tool_id. */
bool mc_send_tablet_wheel(struct mc *mc, uint32_t tool_id, double degrees, int32_t clicks);

/* Sends zwp_tablet_tool_v2.button(serial, button, state) on tool_id. */
bool mc_send_tablet_button(struct mc *mc, uint32_t tool_id, uint32_t serial,
                           uint32_t button, uint32_t state);

/* Sends zwp_tablet_tool_v2.frame(time_ms) on tool_id. */
bool mc_send_tablet_frame(struct mc *mc, uint32_t tool_id, uint32_t time_ms);

/* Sends wl_keyboard.keymap on seat_idx using a memfd containing keymap_str, and caches
 * the compiled keymap for mc_seat_mod_mask(). */
bool mc_send_keyboard_keymap_str(struct mc *mc, size_t seat_idx, const char *keymap_str);

/* Sends wl_keyboard.keymap on seat_idx using a read-only memfd sealed with
 * F_SEAL_WRITE | F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL, and caches the compiled
 * keymap for mc_seat_mod_mask(). */
bool mc_send_keyboard_keymap_sealed(struct mc *mc, size_t seat_idx, const char *keymap_str);

/* Compiles an XKB keymap from RMLVO names and sends it via wl_keyboard.keymap on seat_idx. */
bool mc_send_keyboard_keymap_rmlvo(struct mc *mc, size_t seat_idx,
                                   const char *rules, const char *model,
                                   const char *layout, const char *variant,
                                   const char *options);

/* Returns the XKB modifier mask for mod_name in the keymap most recently sent on seat_idx,
 * or 0 if no keymap was sent or mod_name is unknown. */
uint32_t mc_seat_mod_mask(struct mc *mc, size_t seat_idx, const char *mod_name);

/* Sends wl_keyboard.enter(serial, surface_id, keys[0..nkeys-1]) on seat_idx. */
bool mc_send_keyboard_enter(struct mc *mc, size_t seat_idx, uint32_t serial,
                            uint32_t surface_id, const uint32_t *keys, size_t nkeys);

/* Sends wl_keyboard.leave(serial, surface_id) on seat_idx. */
bool mc_send_keyboard_leave(struct mc *mc, size_t seat_idx, uint32_t serial,
                            uint32_t surface_id);

/* Sends wl_keyboard.key(serial, time_ms, key, state) on seat_idx. */
bool mc_send_keyboard_key(struct mc *mc, size_t seat_idx, uint32_t serial,
                          uint32_t time_ms, uint32_t key, uint32_t state);

/* Sends wl_keyboard.modifiers on seat_idx. */
bool mc_send_keyboard_modifiers(struct mc *mc, size_t seat_idx, uint32_t serial,
                                uint32_t depressed, uint32_t latched,
                                uint32_t locked, uint32_t group);

/* Sends wl_keyboard.repeat_info(rate, delay) on seat_idx. */
bool mc_send_keyboard_repeat_info(struct mc *mc, size_t seat_idx, int32_t rate, int32_t delay);

/* Sends zwp_text_input_v3.enter(surface_id) on seat_idx. */
bool mc_send_text_input_enter(struct mc *mc, size_t seat_idx, uint32_t surface_id);

/* Sends zwp_text_input_v3.leave(surface_id) on seat_idx. */
bool mc_send_text_input_leave(struct mc *mc, size_t seat_idx, uint32_t surface_id);

/* Sends zwp_text_input_v3.preedit_string(text, cursor_begin, cursor_end) on seat_idx.
 * Pass NULL for text to clear preedit. */
bool mc_send_text_input_preedit(struct mc *mc, size_t seat_idx, const char *text,
                                int32_t cursor_begin, int32_t cursor_end);

/* Sends zwp_text_input_v3.commit_string(text) on seat_idx. Pass NULL for an empty commit. */
bool mc_send_text_input_commit_string(struct mc *mc, size_t seat_idx, const char *text);

/* Sends zwp_text_input_v3.delete_surrounding_text(before_len, after_len) on seat_idx. */
bool mc_send_text_input_delete_surrounding(struct mc *mc, size_t seat_idx,
                                           uint32_t before_len, uint32_t after_len);

/* Sends zwp_text_input_v3.done(serial) on seat_idx. */
bool mc_send_text_input_done(struct mc *mc, size_t seat_idx, uint32_t serial);

/* Allocates a server-side wl_data_offer ID (>= MC_SERVER_ID_BASE), sends
 * wl_data_device.data_offer on seat_idx, and returns the offer ID (0 on error). */
uint32_t mc_send_data_offer_new(struct mc *mc, size_t seat_idx);

/* Sends wl_data_offer.offer(mime) on offer_id. */
bool mc_send_data_offer_offer(struct mc *mc, uint32_t offer_id, const char *mime);

/* Sends wl_data_offer.source_actions(actions) on offer_id. */
bool mc_send_data_offer_source_actions(struct mc *mc, uint32_t offer_id, uint32_t actions);

/* Sends wl_data_offer.action(action) on offer_id. */
bool mc_send_data_offer_action(struct mc *mc, uint32_t offer_id, uint32_t action);

/* Sends wl_data_device.selection(offer_id) on seat_idx. Pass 0 to clear selection. */
bool mc_send_data_device_selection(struct mc *mc, size_t seat_idx, uint32_t offer_id);

/* Sends wl_data_device.enter on seat_idx. Pass 0 for offer_id when no offer is present. */
bool mc_send_data_device_enter(struct mc *mc, size_t seat_idx, uint32_t serial,
                               uint32_t surface_id, double x, double y, uint32_t offer_id);

/* Sends wl_data_device.motion(time_ms, x, y) on seat_idx. */
bool mc_send_data_device_motion(struct mc *mc, size_t seat_idx, uint32_t time_ms,
                                double x, double y);

/* Sends wl_data_device.leave on seat_idx. */
bool mc_send_data_device_leave(struct mc *mc, size_t seat_idx);

/* Sends wl_data_device.drop on seat_idx. */
bool mc_send_data_device_drop(struct mc *mc, size_t seat_idx);

/* Sends wl_data_source.target(mime) on source_id. Pass NULL for no target. */
bool mc_send_data_source_target(struct mc *mc, uint32_t source_id, const char *mime);

/* Sends wl_data_source.send(mime, write_fd) on source_id. The caller retains ownership
 * of write_fd and must close it after this call returns. */
bool mc_send_data_source_send(struct mc *mc, uint32_t source_id, const char *mime, int write_fd);

/* Sends wl_data_source.cancelled on source_id. */
bool mc_send_data_source_cancelled(struct mc *mc, uint32_t source_id);

/* Sends wl_data_source.dnd_drop_performed on source_id. */
bool mc_send_data_source_dnd_drop_performed(struct mc *mc, uint32_t source_id);

/* Sends wl_data_source.dnd_finished on source_id. */
bool mc_send_data_source_dnd_finished(struct mc *mc, uint32_t source_id);

/* Sends wl_data_source.action(action) on source_id. */
bool mc_send_data_source_action(struct mc *mc, uint32_t source_id, uint32_t action);

/* Allocates a server-side zwp_primary_selection_offer_v1 ID (>= MC_SERVER_ID_BASE), sends
 * zwp_primary_selection_device_v1.data_offer on seat_idx, and returns the offer ID (0 on error). */
uint32_t mc_send_primary_offer_new(struct mc *mc, size_t seat_idx);

/* Sends zwp_primary_selection_offer_v1.offer(mime) on offer_id. */
bool mc_send_primary_offer_offer(struct mc *mc, uint32_t offer_id, const char *mime);

/* Sends zwp_primary_selection_device_v1.selection(offer_id) on seat_idx. Pass 0 to clear. */
bool mc_send_primary_selection(struct mc *mc, size_t seat_idx, uint32_t offer_id);

/* Sends zwp_primary_selection_source_v1.send(mime, write_fd) on source_id. The caller
 * retains ownership of write_fd and must close it after this call returns. */
bool mc_send_primary_source_send(struct mc *mc, uint32_t source_id, const char *mime, int write_fd);

/* Sends zwp_primary_selection_source_v1.cancelled on source_id. */
bool mc_send_primary_source_cancelled(struct mc *mc, uint32_t source_id);

/* Creates a nonblocking pipe, sends a data_source or primary_source send event with the
 * write end, closes the write end, and returns the readable pipe descriptor (-1 on error). */
int mc_request_source_data(struct mc *mc, uint32_t source_id, bool is_primary, const char *mime);

/* Sends wp_presentation.clock_id(clk_id). */
bool mc_send_presentation_clock_id(struct mc *mc, uint32_t clk_id);

/* Sends wp_presentation_feedback.sync_output on fb_id for output_idx. */
bool mc_send_presentation_sync_output(struct mc *mc, uint32_t fb_id, size_t output_idx);

/* Sends wp_presentation_feedback.presented and wl_display.delete_id(fb_id). */
bool mc_send_presentation_presented(struct mc *mc, uint32_t fb_id, uint64_t tv_sec,
                                    uint32_t tv_nsec, uint32_t refresh_ns,
                                    uint64_t seq, uint32_t flags);

/* Sends wp_presentation_feedback.discarded and wl_display.delete_id(fb_id). */
bool mc_send_presentation_discarded(struct mc *mc, uint32_t fb_id);

/* Drains pending public YASL events into out[0..max-1], waiting up to timeout_ms for the
 * first event and polling with 0 ms for subsequent events. Returns the total count drained.
 * Pass NULL or 0 to discard all queued events. Because yasl_wait_event() reuses its text
 * buffer on every call, do not read out[i].text for events before the last drained event. */
size_t mc_drain_events(yasl_event *out, size_t max, int timeout_ms);

/* Waits up to timeout_ms (defaulting to MC_DEFAULT_TIMEOUT_MS when <= 0) for a public
 * YASL event matching type (or any event when type == YASL_EVENT_NONE), discarding earlier
 * non-matching events. Writes the match to out and preserves out->text until the next wait. */
bool mc_wait_event(yasl_event *out, enum yasl_event_type type, int timeout_ms);

/* Waits up to timeout_ms until pred(ev, ud) returns true on an event from yasl_wait_event().
 * Writes the match to out and returns false on timeout or error. */
bool mc_wait_event_matching(yasl_event *out, bool (*pred)(const yasl_event *ev, void *ud),
                            void *ud, int timeout_ms);

/* Reads from a nonblocking pipe fd until EOF into buf[0..cap-1] while pumping either loop
 * (when non-NULL) or yasl_wait_event() (when loop is NULL). Writes the byte count to
 * len_out and returns false on timeout, overflow, or read error. */
bool mc_read_fd_pumping(int fd, yasl_loop *loop, void *buf, size_t cap,
                        size_t *len_out, int timeout_ms);

/* Waits up to timeout_ms (defaulting to MC_DEFAULT_TIMEOUT_MS when <= 0) until all queued
 * mc_feed_fd() and mc_offer_feed() writes complete and close their pipe descriptors. Returns
 * false on timeout or shutdown. */
bool mc_wait_feeds_idle(struct mc *mc, int timeout_ms);

/* Runs two wl_display_roundtrip() calls on surface's display so pending compositor events are
 * dispatched and any client requests queued by those callbacks reach mc. Aborts on failure. */
void mc_sync_wire(const yasl_surface *surface);

/* Fills every pixel in frame with pixel. Requires non-NULL pixels, positive dimensions, and a
 * 4-byte-aligned stride covering pixel_width. */
void mc_fill_cpu_frame(const struct yasl_cpu_frame *frame, uint32_t pixel);

/* Creates a data or primary offer on seat_idx and advertises mimes[0..count-1]. Returns the
 * offer ID, or 0 if offer creation or any MIME event fails. */
uint32_t mc_send_offer_mimes(struct mc *mc, size_t seat_idx, bool is_primary,
                             const char *const *mimes, size_t count);

/* Waits up to timeout_ms (defaulting to MC_DEFAULT_TIMEOUT_MS when <= 0) for the next public
 * YASL event that is not YASL_EVENT_REFRESH. Writes the event to out and returns false on
 * timeout, error, or when type != YASL_EVENT_NONE (or surface != NULL) does not match. */
bool mc_wait_non_refresh(yasl_event *out, const yasl_surface *surface,
                         enum yasl_event_type type, int timeout_ms);

/* Waits up to timeout_ms (defaulting to MC_DEFAULT_TIMEOUT_MS when <= 0) for a
 * YASL_EVENT_WINDOW on surface whose scale matches scale within 1e-6. Returns false on
 * timeout or error. */
bool mc_wait_window_scale(const yasl_surface *surface, double scale, int timeout_ms);

#endif
