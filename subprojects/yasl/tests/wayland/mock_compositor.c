#define _GNU_SOURCE
#include "mock_compositor.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon.h>

/* Core and extension event opcodes emitted from compositor to client. */
enum {
    EV_DISPLAY_ERROR = 0,
    EV_DISPLAY_DELETE_ID = 1,

    EV_REGISTRY_GLOBAL = 0,
    EV_REGISTRY_GLOBAL_REMOVE = 1,

    EV_CALLBACK_DONE = 0,
    EV_SHM_FORMAT = 0,
    EV_BUFFER_RELEASE = 0,

    EV_SURFACE_ENTER = 0,
    EV_SURFACE_LEAVE = 1,
    EV_SURFACE_PREFERRED_BUFFER_SCALE = 2,

    EV_OUTPUT_GEOMETRY = 0,
    EV_OUTPUT_MODE = 1,
    EV_OUTPUT_DONE = 2,
    EV_OUTPUT_SCALE = 3,
    EV_OUTPUT_NAME = 4,
    EV_OUTPUT_DESCRIPTION = 5,

    EV_SEAT_CAPABILITIES = 0,
    EV_SEAT_NAME = 1,

    EV_POINTER_ENTER = 0,
    EV_POINTER_LEAVE = 1,
    EV_POINTER_MOTION = 2,
    EV_POINTER_BUTTON = 3,
    EV_POINTER_AXIS = 4,
    EV_POINTER_FRAME = 5,
    EV_POINTER_AXIS_SOURCE = 6,
    EV_POINTER_AXIS_STOP = 7,
    EV_POINTER_AXIS_DISCRETE = 8,
    EV_POINTER_AXIS_VALUE120 = 9,

    EV_KEYBOARD_KEYMAP = 0,
    EV_KEYBOARD_ENTER = 1,
    EV_KEYBOARD_LEAVE = 2,
    EV_KEYBOARD_KEY = 3,
    EV_KEYBOARD_MODIFIERS = 4,
    EV_KEYBOARD_REPEAT_INFO = 5,

    EV_TOUCH_DOWN = 0,
    EV_TOUCH_UP = 1,
    EV_TOUCH_MOTION = 2,
    EV_TOUCH_FRAME = 3,
    EV_TOUCH_CANCEL = 4,

    EV_DATA_DEVICE_DATA_OFFER = 0,
    EV_DATA_DEVICE_ENTER = 1,
    EV_DATA_DEVICE_LEAVE = 2,
    EV_DATA_DEVICE_MOTION = 3,
    EV_DATA_DEVICE_DROP = 4,
    EV_DATA_DEVICE_SELECTION = 5,

    EV_DATA_OFFER_OFFER = 0,
    EV_DATA_OFFER_SOURCE_ACTIONS = 1,
    EV_DATA_OFFER_ACTION = 2,

    EV_DATA_SOURCE_TARGET = 0,
    EV_DATA_SOURCE_SEND = 1,
    EV_DATA_SOURCE_CANCELLED = 2,
    EV_DATA_SOURCE_DND_DROP_PERFORMED = 3,
    EV_DATA_SOURCE_DND_FINISHED = 4,
    EV_DATA_SOURCE_ACTION = 5,

    EV_PRIMARY_DEVICE_DATA_OFFER = 0,
    EV_PRIMARY_DEVICE_SELECTION = 1,
    EV_PRIMARY_OFFER_OFFER = 0,
    EV_PRIMARY_SOURCE_SEND = 0,
    EV_PRIMARY_SOURCE_CANCELLED = 1,

    EV_XDG_WM_BASE_PING = 0,
    EV_XDG_SURFACE_CONFIGURE = 0,
    EV_XDG_TOPLEVEL_CONFIGURE = 0,
    EV_XDG_TOPLEVEL_CLOSE = 1,
    EV_XDG_POPUP_CONFIGURE = 0,
    EV_XDG_POPUP_POPUP_DONE = 1,
    EV_XDG_POPUP_REPOSITIONED = 2,

    EV_DECOR_CONFIGURE = 0,
    EV_FRAC_SCALE_PREFERRED_SCALE = 0,
    EV_REL_PTR_RELATIVE_MOTION = 0,
    EV_LOCKED_PTR_LOCKED = 0,
    EV_LOCKED_PTR_UNLOCKED = 1,

    EV_TABLET_SEAT_TABLET_ADDED = 0,
    EV_TABLET_SEAT_TOOL_ADDED = 1,

    EV_TABLET_NAME = 0,
    EV_TABLET_ID = 1,
    EV_TABLET_PATH = 2,
    EV_TABLET_DONE = 3,
    EV_TABLET_REMOVED = 4,

    EV_TABLET_TOOL_TYPE = 0,
    EV_TABLET_TOOL_HARDWARE_SERIAL = 1,
    EV_TABLET_TOOL_HARDWARE_ID_WACOM = 2,
    EV_TABLET_TOOL_CAPABILITY = 3,
    EV_TABLET_TOOL_DONE = 4,
    EV_TABLET_TOOL_REMOVED = 5,
    EV_TABLET_TOOL_PROXIMITY_IN = 6,
    EV_TABLET_TOOL_PROXIMITY_OUT = 7,
    EV_TABLET_TOOL_DOWN = 8,
    EV_TABLET_TOOL_UP = 9,
    EV_TABLET_TOOL_MOTION = 10,
    EV_TABLET_TOOL_PRESSURE = 11,
    EV_TABLET_TOOL_DISTANCE = 12,
    EV_TABLET_TOOL_TILT = 13,
    EV_TABLET_TOOL_ROTATION = 14,
    EV_TABLET_TOOL_SLIDER = 15,
    EV_TABLET_TOOL_WHEEL = 16,
    EV_TABLET_TOOL_BUTTON = 17,
    EV_TABLET_TOOL_FRAME = 18,

    EV_TEXT_INPUT_ENTER = 0,
    EV_TEXT_INPUT_LEAVE = 1,
    EV_TEXT_INPUT_PREEDIT_STRING = 2,
    EV_TEXT_INPUT_COMMIT_STRING = 3,
    EV_TEXT_INPUT_DELETE_SURROUNDING = 4,
    EV_TEXT_INPUT_DONE = 5,

    EV_PRESENTATION_CLOCK_ID = 0,
    EV_PRESENTATION_FB_SYNC_OUTPUT = 0,
    EV_PRESENTATION_FB_PRESENTED = 1,
    EV_PRESENTATION_FB_DISCARDED = 2,

    EV_XDG_OUTPUT_LOGICAL_POSITION = 0,
    EV_XDG_OUTPUT_LOGICAL_SIZE = 1,
    EV_XDG_OUTPUT_DONE = 2,
    EV_XDG_OUTPUT_NAME = 3,
    EV_XDG_OUTPUT_DESCRIPTION = 4,
};

struct mc_live_obj {
    enum mc_obj_kind kind;
    uint32_t version;
    uint32_t parent_id;
    size_t aux_idx;
    int fd;
};

struct mc_global {
    uint32_t name;
    char interface[64];
    uint32_t version;
    enum mc_obj_kind kind;
    size_t aux_idx;
    uint32_t bound_id;
    uint32_t destroy_count;
    bool removed;
};

struct mc_output {
    uint32_t global_name;
    uint32_t bound_id;
    uint32_t bound_version;
    uint32_t xdg_output_id;
    int32_t x, y;
    int32_t width, height;
    int32_t refresh_mhz;
    int32_t physical_w_mm, physical_h_mm;
    int32_t scale;
    int32_t transform;
    char name[64];
    char make[64];
    char model[64];
    bool removed;
};

struct mc_seat {
    struct mc_seat_info info;
    uint32_t init_caps;
    uint32_t bound_version;
    bool removed;
    struct xkb_keymap *last_keymap;
};

struct mc_reposition {
    uint32_t token;
    struct mc_positioner_state pos;
};

struct mc_feedback_rec {
    uint32_t fb_id;
    /* Index of the commit that the feedback attaches to; UINT32_MAX until that commit. */
    uint32_t commit_index;
};

struct mc_surface {
    struct mc_surface_info info;
    struct mc_feedback_rec *feedbacks;
    size_t n_feedbacks;
    size_t cap_feedbacks;
    uint32_t pending_buffer_id;
    bool has_pending_buffer;
    uint32_t pending_frame_cb_id;
    uint32_t *committed_buffers;
    size_t n_committed_buffers;
    size_t cap_committed_buffers;
    /* Requests that the next commit applies, and one record for each commit so far. */
    struct mc_commit_info pending_commit;
    int32_t committed_scale;
    uint32_t current_buffer_id;
    struct mc_commit_info *commits;
    size_t n_commits;
    size_t cap_commits;
    /* Configure serials sent to the current xdg_surface, in send order. An acknowledgement
     * consumes its serial and every earlier one, so a valid acknowledgement names a serial at
     * index first_unacked or later. xdg_acked is set once the xdg_surface acknowledged a
     * configure. */
    uint32_t *configure_serials;
    size_t n_configure_serials;
    size_t cap_configure_serials;
    size_t first_unacked;
    bool xdg_acked;
    struct mc_reposition *repositions;
    size_t n_repositions;
    size_t cap_repositions;
};

struct mc_positioner_rec {
    uint32_t obj_id;
    struct mc_positioner_state state;
};

struct mc_buffer_rec {
    uint32_t buffer_id;
    int32_t width;
    int32_t height;
    uint32_t format;
};

struct mc_offer {
    struct mc_offer_info info;
    int receive_fd;
    uint8_t *pending_feed_data;
    size_t pending_feed_len;
    bool has_pending_feed;
};

struct mc_source {
    uint32_t source_id;
    bool is_primary;
    bool destroyed;
    char **mimes;
    size_t nmimes;
    size_t cap_mimes;
};

struct mc_feed {
    int fd;
    uint8_t *data;
    size_t len;
    size_t off;
};

struct mc {
    struct mc_config cfg;
    int sock;
    /* A shut-down socket that the compositor thread closes at the top of its loop, or -1. */
    int retired_sock;
    int client_fd;
    bool client_fd_consumed;
    int wake_pipe[2];
    pthread_t thread;
    bool thread_started;

    pthread_mutex_t mu;
    pthread_cond_t cv;
    bool stopping;
    bool sock_eof;
    uint64_t state_gen;

    char *saved_wayland_socket;
    char *saved_wayland_display;

    uint32_t next_global_name;
    uint32_t next_server_id;
    uint32_t next_serial;

    uint32_t registry_id;
    uint32_t wm_base_id;
    uint32_t presentation_id;
    uint32_t last_pong_serial;

    struct xkb_context *xkb_ctx;

    struct mc_live_obj *client_objs;
    size_t client_cap;
    struct mc_live_obj *server_objs;
    size_t server_cap;

    struct mc_global *globals;
    size_t nglobals, cap_globals;

    struct mc_output *outputs;
    size_t noutputs, cap_outputs;

    struct mc_seat *seats;
    size_t nseats, cap_seats;

    struct mc_surface *surfaces;
    size_t nsurfaces, cap_surfaces;

    struct mc_positioner_rec *positioners;
    size_t npositioners, cap_positioners;

    struct mc_buffer_rec *buffers;
    size_t nbuffers, cap_buffers;

    struct mc_offer *offers;
    size_t noffers, cap_offers;

    struct mc_source *sources;
    size_t nsources, cap_sources;

    struct mc_tool_info *tools;
    size_t ntools, cap_tools;

    struct mc_req_view *reqs;
    size_t nreqs, cap_reqs;

    struct mc_feed *feeds;
    size_t nfeeds, cap_feeds;

    uint32_t protocol_errors;

    /* Owned exclusively by the compositor thread. */
    uint8_t *rx_buf;
    size_t rx_len, rx_cap;
    int *rx_fds;
    size_t rx_fd_head, rx_fd_tail, rx_fd_cap;
};

static uint64_t mc_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static struct timespec mc_deadline_ts(int timeout_ms)
{
    int ms = timeout_ms > 0 ? timeout_ms : MC_DEFAULT_TIMEOUT_MS;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t ns = (uint64_t)ts.tv_nsec + (uint64_t)ms * 1000000ull;
    ts.tv_sec += (time_t)(ns / 1000000000ull);
    ts.tv_nsec = (long)(ns % 1000000000ull);
    return ts;
}

static void mc_wake_thread(struct mc *mc)
{
    char b = 1;
    ssize_t wr = write(mc->wake_pipe[1], &b, 1);
    (void)wr;
}

static void mc_bump_locked(struct mc *mc)
{
    mc->state_gen++;
    pthread_cond_broadcast(&mc->cv);
}

static void mc_tune_socket(int fd)
{
    int sz = 512 * 1024;
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sz, sizeof(sz));
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &sz, sizeof(sz));
}

/* Requires mu. Shuts the active socket down, so the client sees the disconnect, and defers
 * closing it to the compositor thread, which can be polling or reading it. A socket installed
 * after the thread last read mc->sock was never polled, so a second retirement before the
 * thread runs again closes that socket at once. */
static void mc_retire_sock_locked(struct mc *mc)
{
    if (mc->sock < 0)
        return;
    shutdown(mc->sock, SHUT_RDWR);
    if (mc->retired_sock < 0)
        mc->retired_sock = mc->sock;
    else
        close(mc->sock);
    mc->sock = -1;
}

static bool mc_send_raw_locked(struct mc *mc, uint32_t obj, uint16_t opcode,
                               const uint8_t *args, size_t args_len, int fd)
{
    if (mc->sock < 0 || mc->sock_eof)
        return false;
    return wire_event_try(mc->sock, obj, opcode, args, args_len, fd);
}

static void mc_send_delete_id_locked(struct mc *mc, uint32_t id)
{
    if (id <= 1 || id >= MC_SERVER_ID_BASE)
        return;
    uint8_t args[4];
    wire_put_u32(args, id);
    (void)mc_send_raw_locked(mc, 1, EV_DISPLAY_DELETE_ID, args, sizeof(args), -1);
}

/* Requires mu. Sends wl_display.error for obj_id, as a compositor does before it disconnects
 * the client, and counts it for mc_protocol_errors(). */
static void mc_post_error_locked(struct mc *mc, uint32_t obj_id, uint32_t code, const char *message)
{
    uint8_t args[8 + 4 + 128];
    wire_put_u32(args, obj_id);
    wire_put_u32(args + 4, code);
    size_t len = 8 + wire_put_string(args + 8, message);
    (void)mc_send_raw_locked(mc, 1, EV_DISPLAY_ERROR, args, len, -1);
    mc->protocol_errors++;
}

static bool mc_buffer_size_locked(const struct mc *mc, uint32_t buffer_id, int32_t *width,
                                  int32_t *height)
{
    for (size_t i = mc->nbuffers; buffer_id && i > 0; i--) {
        if (mc->buffers[i - 1].buffer_id == buffer_id) {
            *width = mc->buffers[i - 1].width;
            *height = mc->buffers[i - 1].height;
            return true;
        }
    }
    return false;
}

/* Requires mu. Sends xdg_surface.configure with serial to the xdg_surface of s and records the
 * serial for the check_configure_serials knob. */
static bool mc_send_xdg_configure_locked(struct mc *mc, struct mc_surface *s, uint32_t serial)
{
    uint8_t args[4];
    wire_put_u32(args, serial);
    if (!mc_send_raw_locked(mc, s->info.xdg_surface_id, EV_XDG_SURFACE_CONFIGURE, args,
                            sizeof(args), -1))
        return false;
    if (s->n_configure_serials == s->cap_configure_serials) {
        size_t cap = s->cap_configure_serials ? s->cap_configure_serials * 2 : 16;
        uint32_t *arr = realloc(s->configure_serials, cap * sizeof(*arr));
        assert(arr);
        s->configure_serials = arr;
        s->cap_configure_serials = cap;
    }
    s->configure_serials[s->n_configure_serials++] = serial;
    return true;
}

/* Requires mu. Records an xdg_surface.ack_configure of serial on xdg_surface_obj and, with
 * check_configure_serials, raises invalid_serial for a serial that the xdg_surface never
 * received or that an earlier acknowledgement already consumed (xdg-shell.xml,
 * xdg_surface.ack_configure). */
static void mc_ack_configure_locked(struct mc *mc, struct mc_surface *s, uint32_t xdg_surface_obj,
                                    uint32_t serial)
{
    s->info.ack_count++;
    s->info.last_ack_serial = serial;
    s->pending_commit.ack_serial = serial;
    s->pending_commit.acked = true;
    size_t i = s->first_unacked;
    while (i < s->n_configure_serials && s->configure_serials[i] != serial)
        i++;
    if (i < s->n_configure_serials) {
        s->first_unacked = i + 1;
        s->xdg_acked = true;
    } else if (mc->cfg.check_configure_serials) {
        mc_post_error_locked(mc, xdg_surface_obj, 4 /* xdg_surface.error.invalid_serial */,
                             "serial was never sent or is already acknowledged");
    }
}

static struct mc_live_obj *mc_obj_slot_locked(struct mc *mc, uint32_t id, bool grow)
{
    if (id == 0)
        return NULL;
    if (id < MC_SERVER_ID_BASE) {
        if (id >= mc->client_cap) {
            if (!grow)
                return NULL;
            size_t cap = mc->client_cap ? mc->client_cap * 2 : 256;
            while (cap <= id)
                cap *= 2;
            struct mc_live_obj *arr = realloc(mc->client_objs, cap * sizeof(*arr));
            assert(arr);
            for (size_t i = mc->client_cap; i < cap; i++)
                arr[i] = (struct mc_live_obj){.fd = -1};
            mc->client_objs = arr;
            mc->client_cap = cap;
        }
        return &mc->client_objs[id];
    }
    size_t idx = (size_t)(id - MC_SERVER_ID_BASE);
    if (idx >= mc->server_cap) {
        if (!grow)
            return NULL;
        size_t cap = mc->server_cap ? mc->server_cap * 2 : 64;
        while (cap <= idx)
            cap *= 2;
        struct mc_live_obj *arr = realloc(mc->server_objs, cap * sizeof(*arr));
        assert(arr);
        for (size_t i = mc->server_cap; i < cap; i++)
            arr[i] = (struct mc_live_obj){.fd = -1};
        mc->server_objs = arr;
        mc->server_cap = cap;
    }
    return &mc->server_objs[idx];
}

static void mc_obj_set_locked(struct mc *mc, uint32_t id, enum mc_obj_kind kind,
                              uint32_t version, uint32_t parent_id, size_t aux_idx, int fd)
{
    struct mc_live_obj *slot = mc_obj_slot_locked(mc, id, true);
    if (!slot) {
        if (fd >= 0)
            close(fd);
        return;
    }
    if (slot->fd >= 0 && slot->fd != fd)
        close(slot->fd);
    *slot = (struct mc_live_obj){
        .kind = kind,
        .version = version,
        .parent_id = parent_id,
        .aux_idx = aux_idx,
        .fd = fd,
    };
}

static struct mc_live_obj *mc_obj_get_locked(struct mc *mc, uint32_t id)
{
    struct mc_live_obj *slot = mc_obj_slot_locked(mc, id, false);
    if (!slot || slot->kind == MC_OBJ_NONE)
        return NULL;
    return slot;
}

static void mc_obj_destroy_locked(struct mc *mc, uint32_t id)
{
    if (id != 0) {
        for (size_t i = 0; i < mc->nglobals; i++) {
            if (mc->globals[i].bound_id == id) {
                mc->globals[i].destroy_count++;
                mc->globals[i].bound_id = 0;
                break;
            }
        }
    }
    struct mc_live_obj *slot = mc_obj_slot_locked(mc, id, false);
    if (slot) {
        if (slot->fd >= 0)
            close(slot->fd);
        *slot = (struct mc_live_obj){.fd = -1};
    }
    mc_send_delete_id_locked(mc, id);
}

static struct mc_surface *mc_find_surface_locked(struct mc *mc, uint32_t surface_id)
{
    for (size_t i = mc->nsurfaces; i > 0; i--) {
        if (mc->surfaces[i - 1].info.surface_id == surface_id)
            return &mc->surfaces[i - 1];
    }
    return NULL;
}

static struct mc_surface *mc_find_surface_by_toplevel_locked(struct mc *mc, uint32_t toplevel_id)
{
    for (size_t i = mc->nsurfaces; i > 0; i--) {
        if (mc->surfaces[i - 1].info.toplevel_id == toplevel_id)
            return &mc->surfaces[i - 1];
    }
    return NULL;
}

static struct mc_surface *mc_find_surface_by_popup_locked(struct mc *mc, uint32_t popup_id)
{
    for (size_t i = mc->nsurfaces; i > 0; i--) {
        if (mc->surfaces[i - 1].info.popup_id == popup_id)
            return &mc->surfaces[i - 1];
    }
    return NULL;
}

static struct mc_offer *mc_find_offer_locked(struct mc *mc, uint32_t offer_id)
{
    for (size_t i = mc->noffers; i > 0; i--) {
        if (mc->offers[i - 1].info.offer_id == offer_id)
            return &mc->offers[i - 1];
    }
    return NULL;
}

static struct mc_source *mc_find_source_locked(struct mc *mc, uint32_t source_id)
{
    for (size_t i = mc->nsources; i > 0; i--) {
        if (mc->sources[i - 1].source_id == source_id)
            return &mc->sources[i - 1];
    }
    return NULL;
}

static struct mc_tool_info *mc_find_tool_locked(struct mc *mc, uint32_t tool_id)
{
    for (size_t i = mc->ntools; i > 0; i--) {
        if (mc->tools[i - 1].tool_id == tool_id)
            return &mc->tools[i - 1];
    }
    return NULL;
}

static struct mc_positioner_rec *mc_find_positioner_locked(struct mc *mc, uint32_t pos_id)
{
    for (size_t i = mc->npositioners; i > 0; i--) {
        if (mc->positioners[i - 1].obj_id == pos_id)
            return &mc->positioners[i - 1];
    }
    return NULL;
}

static size_t mc_add_surface_locked(struct mc *mc, uint32_t surface_id)
{
    if (mc->nsurfaces == mc->cap_surfaces) {
        size_t cap = mc->cap_surfaces ? mc->cap_surfaces * 2 : 16;
        struct mc_surface *arr = realloc(mc->surfaces, cap * sizeof(*arr));
        assert(arr);
        mc->surfaces = arr;
        mc->cap_surfaces = cap;
    }
    size_t idx = mc->nsurfaces++;
    mc->surfaces[idx] = (struct mc_surface){
        .info = {.surface_id = surface_id, .buffer_scale = 1},
        .committed_scale = 1,
    };
    return idx;
}

static size_t mc_add_source_locked(struct mc *mc, uint32_t source_id, bool is_primary)
{
    if (mc->nsources == mc->cap_sources) {
        size_t cap = mc->cap_sources ? mc->cap_sources * 2 : 16;
        struct mc_source *arr = realloc(mc->sources, cap * sizeof(*arr));
        assert(arr);
        mc->sources = arr;
        mc->cap_sources = cap;
    }
    size_t idx = mc->nsources++;
    mc->sources[idx] = (struct mc_source){
        .source_id = source_id,
        .is_primary = is_primary,
    };
    return idx;
}

static size_t mc_add_offer_locked(struct mc *mc, uint32_t offer_id, bool is_primary)
{
    if (mc->noffers == mc->cap_offers) {
        size_t cap = mc->cap_offers ? mc->cap_offers * 2 : 16;
        struct mc_offer *arr = realloc(mc->offers, cap * sizeof(*arr));
        assert(arr);
        mc->offers = arr;
        mc->cap_offers = cap;
    }
    size_t idx = mc->noffers++;
    mc->offers[idx] = (struct mc_offer){
        .info = {.offer_id = offer_id, .is_primary = is_primary},
        .receive_fd = -1,
    };
    return idx;
}

static size_t mc_add_tool_locked(struct mc *mc, uint32_t tool_id)
{
    if (mc->ntools == mc->cap_tools) {
        size_t cap = mc->cap_tools ? mc->cap_tools * 2 : 8;
        struct mc_tool_info *arr = realloc(mc->tools, cap * sizeof(*arr));
        assert(arr);
        mc->tools = arr;
        mc->cap_tools = cap;
    }
    size_t idx = mc->ntools++;
    mc->tools[idx] = (struct mc_tool_info){.tool_id = tool_id};
    return idx;
}

static size_t mc_add_positioner_locked(struct mc *mc, uint32_t pos_id)
{
    if (mc->npositioners == mc->cap_positioners) {
        size_t cap = mc->cap_positioners ? mc->cap_positioners * 2 : 16;
        struct mc_positioner_rec *arr = realloc(mc->positioners, cap * sizeof(*arr));
        assert(arr);
        mc->positioners = arr;
        mc->cap_positioners = cap;
    }
    size_t idx = mc->npositioners++;
    mc->positioners[idx] = (struct mc_positioner_rec){.obj_id = pos_id};
    return idx;
}

static size_t mc_add_buffer_locked(struct mc *mc, uint32_t buffer_id,
                                   int32_t width, int32_t height, uint32_t format)
{
    if (mc->nbuffers == mc->cap_buffers) {
        size_t cap = mc->cap_buffers ? mc->cap_buffers * 2 : 16;
        struct mc_buffer_rec *arr = realloc(mc->buffers, cap * sizeof(*arr));
        assert(arr);
        mc->buffers = arr;
        mc->cap_buffers = cap;
    }
    size_t idx = mc->nbuffers++;
    mc->buffers[idx] = (struct mc_buffer_rec){
        .buffer_id = buffer_id,
        .width = width,
        .height = height,
        .format = format,
    };
    return idx;
}

static uint32_t mc_append_global_locked(struct mc *mc, const char *iface, uint32_t version,
                                        enum mc_obj_kind kind, size_t aux_idx)
{
    if (mc->nglobals == mc->cap_globals) {
        size_t cap = mc->cap_globals ? mc->cap_globals * 2 : 32;
        struct mc_global *arr = realloc(mc->globals, cap * sizeof(*arr));
        assert(arr);
        mc->globals = arr;
        mc->cap_globals = cap;
    }
    uint32_t name = ++mc->next_global_name;
    struct mc_global *g = &mc->globals[mc->nglobals++];
    *g = (struct mc_global){
        .name = name,
        .version = version,
        .kind = kind,
        .aux_idx = aux_idx,
    };
    snprintf(g->interface, sizeof(g->interface), "%s", iface);
    return name;
}

static void mc_send_global_event_locked(struct mc *mc, const struct mc_global *g)
{
    if (!mc->registry_id || g->removed)
        return;
    uint8_t args[128];
    size_t off = 0;
    wire_put_u32(args + off, g->name);
    off += 4;
    off += wire_put_string(args + off, g->interface);
    wire_put_u32(args + off, g->version);
    off += 4;
    (void)mc_send_raw_locked(mc, mc->registry_id, EV_REGISTRY_GLOBAL, args, off, -1);
}

static void mc_init_output_rec(struct mc_output *o, const struct mc_output_config *cfg,
                               size_t idx, uint32_t global_name)
{
    *o = (struct mc_output){
        .global_name = global_name,
        .x = cfg ? cfg->x : 0,
        .y = cfg ? cfg->y : 0,
        .width = (cfg && cfg->width > 0) ? cfg->width : 1920,
        .height = (cfg && cfg->height > 0) ? cfg->height : 1080,
        .refresh_mhz = !cfg ? 60000 : (cfg->refresh_mhz < 0 ? 0 : (cfg->refresh_mhz > 0 ? cfg->refresh_mhz : 60000)),
        .physical_w_mm = cfg ? cfg->physical_w_mm : 0,
        .physical_h_mm = cfg ? cfg->physical_h_mm : 0,
        .scale = (cfg && cfg->scale > 0) ? cfg->scale : 1,
        .transform = cfg ? cfg->transform : WL_OUTPUT_TRANSFORM_NORMAL,
    };
    if (cfg && cfg->name)
        snprintf(o->name, sizeof(o->name), "%s", cfg->name);
    else
        snprintf(o->name, sizeof(o->name), "MOCK-%zu", idx + 1);
    snprintf(o->make, sizeof(o->make), "%s", (cfg && cfg->make) ? cfg->make : "Mock");
    snprintf(o->model, sizeof(o->model), "%s", (cfg && cfg->model) ? cfg->model : "Display");
}

static void mc_populate_globals_locked(struct mc *mc)
{
    const struct mc_config *c = &mc->cfg;
    uint32_t comp_ver = c->compositor_version ? c->compositor_version : 6;
    uint32_t shm_ver = c->shm_version ? c->shm_version : 1;
    uint32_t wm_ver = c->wm_base_version ? c->wm_base_version : 6;
    uint32_t seat_ver = c->seat_version ? c->seat_version : 9;
    uint32_t out_ver = c->output_version ? c->output_version : 4;
    uint32_t data_ver = c->data_mgr_version ? c->data_mgr_version : 3;

    mc_append_global_locked(mc, "wl_compositor", comp_ver, MC_OBJ_COMPOSITOR, 0);
    mc_append_global_locked(mc, "wl_shm", shm_ver, MC_OBJ_SHM, 0);
    mc_append_global_locked(mc, "xdg_wm_base", wm_ver, MC_OBJ_XDG_WM_BASE, 0);

    if (!c->no_initial_output) {
        size_t nout = c->output_count ? c->output_count : 1;
        if (nout > MC_MAX_CONFIG_OUTPUTS)
            nout = MC_MAX_CONFIG_OUTPUTS;
        for (size_t i = 0; i < nout; i++) {
            if (mc->noutputs == mc->cap_outputs) {
                size_t cap = mc->cap_outputs ? mc->cap_outputs * 2 : 8;
                struct mc_output *arr = realloc(mc->outputs, cap * sizeof(*arr));
                assert(arr);
                mc->outputs = arr;
                mc->cap_outputs = cap;
            }
            size_t oidx = mc->noutputs++;
            uint32_t gname = mc_append_global_locked(mc, "wl_output", out_ver, MC_OBJ_OUTPUT, oidx);
            const struct mc_output_config *ocfg = c->output_count ? &c->outputs[i] : NULL;
            mc_init_output_rec(&mc->outputs[oidx], ocfg, oidx, gname);
        }
    }

    if (!c->no_seat) {
        size_t nseat = c->seat_count ? c->seat_count : 1;
        if (nseat > MC_MAX_CONFIG_SEATS)
            nseat = MC_MAX_CONFIG_SEATS;
        for (size_t i = 0; i < nseat; i++) {
            if (mc->nseats == mc->cap_seats) {
                size_t cap = mc->cap_seats ? mc->cap_seats * 2 : 4;
                struct mc_seat *arr = realloc(mc->seats, cap * sizeof(*arr));
                assert(arr);
                mc->seats = arr;
                mc->cap_seats = cap;
            }
            size_t sidx = mc->nseats++;
            uint32_t gname = mc_append_global_locked(mc, "wl_seat", seat_ver, MC_OBJ_SEAT, sidx);
            uint32_t caps = c->seat_caps[i];
            if (caps == 0 && !c->no_seat_caps_on_bind)
                caps = WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD |
                       WL_SEAT_CAPABILITY_TOUCH;
            mc->seats[sidx] = (struct mc_seat){
                .info = {.global_name = gname},
                .init_caps = caps,
            };
        }
    }

    if (!c->no_data_device)
        mc_append_global_locked(mc, "wl_data_device_manager", data_ver, MC_OBJ_DATA_MGR, 0);
    if (!c->no_primary_selection)
        mc_append_global_locked(mc, "zwp_primary_selection_device_manager_v1", 1, MC_OBJ_PRIMARY_MGR, 0);
    if (!c->no_text_input)
        mc_append_global_locked(mc, "zwp_text_input_manager_v3", 1, MC_OBJ_TEXT_INPUT_MGR, 0);
    if (!c->no_fractional_scale)
        mc_append_global_locked(mc, "wp_fractional_scale_manager_v1", 1, MC_OBJ_FRAC_SCALE_MGR, 0);
    if (!c->no_viewporter)
        mc_append_global_locked(mc, "wp_viewporter", 1, MC_OBJ_VIEWPORTER, 0);
    if (!c->no_tablet)
        mc_append_global_locked(mc, "zwp_tablet_manager_v2", 1, MC_OBJ_TABLET_MGR, 0);
    if (!c->no_relative_pointer)
        mc_append_global_locked(mc, "zwp_relative_pointer_manager_v1", 1, MC_OBJ_REL_PTR_MGR, 0);
    if (!c->no_pointer_constraints)
        mc_append_global_locked(mc, "zwp_pointer_constraints_v1", 1, MC_OBJ_PTR_CONSTRAINTS, 0);
    if (!c->no_cursor_shape)
        mc_append_global_locked(mc, "wp_cursor_shape_manager_v1", 1, MC_OBJ_CURSOR_SHAPE_MGR, 0);
    if (!c->no_toplevel_drag)
        mc_append_global_locked(mc, "xdg_toplevel_drag_manager_v1", 1, MC_OBJ_TOPLEVEL_DRAG_MGR, 0);
    if (!c->no_decor)
        mc_append_global_locked(mc, "zxdg_decoration_manager_v1", 1, MC_OBJ_DECOR_MGR, 0);
    if (!c->no_presentation)
        mc_append_global_locked(mc, "wp_presentation",
                                c->presentation_version ? c->presentation_version : 3,
                                MC_OBJ_PRESENTATION, 0);
    if (!c->no_fifo)
        mc_append_global_locked(mc, "wp_fifo_manager_v1", 1, MC_OBJ_FIFO_MGR, 0);
    if (!c->no_commit_timing)
        mc_append_global_locked(mc, "wp_commit_timing_manager_v1", 1, MC_OBJ_COMMIT_TIMING_MGR, 0);
    if (!c->no_tearing)
        mc_append_global_locked(mc, "wp_tearing_control_manager_v1", 1, MC_OBJ_TEARING_MGR, 0);
    if (c->advertise_dmabuf)
        mc_append_global_locked(mc, "zwp_linux_dmabuf_v1", 4, MC_OBJ_UNKNOWN_GLOBAL, 0);
    if (c->advertise_wl_drm)
        mc_append_global_locked(mc, "wl_drm", 2, MC_OBJ_UNKNOWN_GLOBAL, 0);
    if (c->advertise_xdg_output) {
        uint32_t xo_ver = c->xdg_output_version ? c->xdg_output_version : 3;
        mc_append_global_locked(mc, "zxdg_output_manager_v1", xo_ver, MC_OBJ_XDG_OUTPUT_MGR, 0);
    }
    for (size_t i = 0; i < c->extra_global_count && i < MC_MAX_EXTRA_GLOBALS; i++) {
        if (c->extra_globals[i].interface) {
            mc_append_global_locked(mc, c->extra_globals[i].interface,
                                    c->extra_globals[i].version ? c->extra_globals[i].version : 1,
                                    MC_OBJ_UNKNOWN_GLOBAL, 0);
        }
    }
}

static bool mc_queue_feed_locked(struct mc *mc, int fd, uint8_t *owned_data, size_t len)
{
    if (fd < 0) {
        free(owned_data);
        return false;
    }
    if (len == 0) {
        free(owned_data);
        close(fd);
        return true;
    }
    int flags = fcntl(fd, F_GETFL);
    if (flags >= 0)
        (void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    if (mc->nfeeds == mc->cap_feeds) {
        size_t cap = mc->cap_feeds ? mc->cap_feeds * 2 : 8;
        struct mc_feed *arr = realloc(mc->feeds, cap * sizeof(*arr));
        if (!arr) {
            free(owned_data);
            close(fd);
            return false;
        }
        mc->feeds = arr;
        mc->cap_feeds = cap;
    }
    mc->feeds[mc->nfeeds++] = (struct mc_feed){
        .fd = fd,
        .data = owned_data,
        .len = len,
        .off = 0,
    };
    mc_wake_thread(mc);
    return true;
}

static void mc_emit_output_initial_locked(struct mc *mc, struct mc_output *o)
{
    if (!o->bound_id || mc->cfg.manual_output_info)
        return;

    /* geometry(x, y, phys_w, phys_h, subpixel, make, model, transform) */
    uint8_t gargs[256];
    size_t off = 0;
    wire_write_i32(gargs + off, o->x); off += 4;
    wire_write_i32(gargs + off, o->y); off += 4;
    wire_write_i32(gargs + off, o->physical_w_mm); off += 4;
    wire_write_i32(gargs + off, o->physical_h_mm); off += 4;
    wire_write_i32(gargs + off, WL_OUTPUT_SUBPIXEL_UNKNOWN); off += 4;
    off += wire_put_string(gargs + off, o->make);
    off += wire_put_string(gargs + off, o->model);
    wire_write_i32(gargs + off, o->transform); off += 4;
    (void)mc_send_raw_locked(mc, o->bound_id, EV_OUTPUT_GEOMETRY, gargs, off, -1);

    /* mode(flags, width, height, refresh_mhz) */
    uint8_t margs[16];
    wire_put_u32(margs + 0, WL_OUTPUT_MODE_CURRENT | WL_OUTPUT_MODE_PREFERRED);
    wire_write_i32(margs + 4, o->width);
    wire_write_i32(margs + 8, o->height);
    wire_write_i32(margs + 12, o->refresh_mhz);
    (void)mc_send_raw_locked(mc, o->bound_id, EV_OUTPUT_MODE, margs, sizeof(margs), -1);

    if (o->bound_version >= 2) {
        uint8_t sargs[4];
        wire_write_i32(sargs, o->scale);
        (void)mc_send_raw_locked(mc, o->bound_id, EV_OUTPUT_SCALE, sargs, sizeof(sargs), -1);
    }
    if (o->bound_version >= 4 && o->name[0]) {
        uint8_t nargs[128];
        size_t nlen = wire_put_string(nargs, o->name);
        (void)mc_send_raw_locked(mc, o->bound_id, EV_OUTPUT_NAME, nargs, nlen, -1);
    }
    if (o->bound_version >= 2)
        (void)mc_send_raw_locked(mc, o->bound_id, EV_OUTPUT_DONE, NULL, 0, -1);
}

static bool mc_req_expects_fd(enum mc_obj_kind kind, uint16_t opcode)
{
    return (kind == MC_OBJ_SHM && opcode == 0) ||
           (kind == MC_OBJ_DATA_OFFER && opcode == MC_OP_DATA_OFFER_RECEIVE) ||
           (kind == MC_OBJ_PRIMARY_OFFER && opcode == MC_OP_PRIMARY_OFFER_RECEIVE);
}

static void mc_record_request_locked(struct mc *mc, uint32_t obj_id, enum mc_obj_kind kind,
                                     uint16_t opcode, const uint8_t *args, size_t args_len,
                                     bool has_fd)
{
    if (mc->nreqs == mc->cap_reqs) {
        size_t cap = mc->cap_reqs ? mc->cap_reqs * 2 : 128;
        struct mc_req_view *arr = realloc(mc->reqs, cap * sizeof(*arr));
        assert(arr);
        mc->reqs = arr;
        mc->cap_reqs = cap;
    }
    struct mc_req_view *r = &mc->reqs[mc->nreqs++];
    *r = (struct mc_req_view){
        .seq = mc->nreqs,
        .obj_id = obj_id,
        .kind = kind,
        .opcode = opcode,
        .args_len = args_len,
        .has_fd = has_fd,
    };
    size_t copy_len = args_len < sizeof(r->args) ? args_len : sizeof(r->args);
    if (copy_len > 0)
        memcpy(r->args, args, copy_len);
}

/* Requires mu. Applies the pending state of surface s at a wl_surface.commit on surface_obj,
 * records the commit, with check_buffer_scale raises invalid_size for a buffer whose size the
 * buffer scale does not divide (wayland.xml, wl_surface.set_buffer_scale), and with
 * check_configure_serials raises unconfigured_buffer for a buffer on an xdg_surface that
 * acknowledged no configure (xdg-shell.xml, xdg_surface.ack_configure). */
static void mc_record_commit_locked(struct mc *mc, struct mc_surface *s, uint32_t surface_obj)
{
    struct mc_commit_info rec = s->pending_commit;
    s->pending_commit = (struct mc_commit_info){0};
    rec.attached = s->has_pending_buffer;
    if (s->has_pending_buffer)
        s->current_buffer_id = s->pending_buffer_id;
    if (rec.scale_set)
        s->committed_scale = rec.buffer_scale;
    rec.buffer_scale = s->committed_scale;
    rec.buffer_id = s->current_buffer_id;
    if (rec.buffer_id)
        (void)mc_buffer_size_locked(mc, rec.buffer_id, &rec.buffer_width, &rec.buffer_height);
    if (mc->cfg.check_buffer_scale && rec.buffer_id && rec.buffer_scale > 0 &&
        (rec.buffer_width % rec.buffer_scale != 0 || rec.buffer_height % rec.buffer_scale != 0))
        mc_post_error_locked(mc, surface_obj, 2 /* wl_surface.error.invalid_size */,
                             "buffer size is not an integer multiple of the buffer scale");
    if (mc->cfg.check_configure_serials && rec.attached && rec.buffer_id &&
        s->info.xdg_surface_id && !s->xdg_acked)
        mc_post_error_locked(mc, s->info.xdg_surface_id,
                             3 /* xdg_surface.error.unconfigured_buffer */,
                             "buffer committed before any ack_configure");
    if (s->n_commits == s->cap_commits) {
        size_t cap = s->cap_commits ? s->cap_commits * 2 : 16;
        struct mc_commit_info *arr = realloc(s->commits, cap * sizeof(*arr));
        assert(arr);
        s->commits = arr;
        s->cap_commits = cap;
    }
    s->commits[s->n_commits++] = rec;
}

static void mc_handle_message_locked(struct mc *mc, uint32_t obj_id, uint16_t opcode,
                                     const uint8_t *args, size_t args_len, int fd)
{
    struct mc_live_obj *obj = mc_obj_get_locked(mc, obj_id);
    enum mc_obj_kind kind = obj ? obj->kind : MC_OBJ_NONE;
    uint32_t parent_id = obj ? obj->parent_id : 0;
    size_t aux_idx = obj ? obj->aux_idx : 0;
    bool fd_claimed = false;

    mc_record_request_locked(mc, obj_id, kind, opcode, args, args_len, fd >= 0);

    switch (kind) {
    case MC_OBJ_DISPLAY:
        if (opcode == 0 && args_len >= 4) { /* wl_display.sync */
            uint32_t cb_id = wire_u32(args);
            uint8_t dargs[4];
            wire_put_u32(dargs, 0);
            (void)mc_send_raw_locked(mc, cb_id, EV_CALLBACK_DONE, dargs, sizeof(dargs), -1);
            mc_send_delete_id_locked(mc, cb_id);
        } else if (opcode == 1 && args_len >= 4) { /* wl_display.get_registry */
            uint32_t reg_id = wire_u32(args);
            mc_obj_set_locked(mc, reg_id, MC_OBJ_REGISTRY, 1, 0, 0, -1);
            /* Only the first registry of a connection receives global events; a later one,
             * such as the mock EGL's, binds globals by name. */
            if (!mc->registry_id) {
                mc->registry_id = reg_id;
                for (size_t i = 0; i < mc->nglobals; i++)
                    mc_send_global_event_locked(mc, &mc->globals[i]);
            }
        }
        break;

    case MC_OBJ_REGISTRY:
        if (opcode == 0 && args_len >= 12) { /* wl_registry.bind */
            uint32_t name = wire_u32(args);
            size_t off = 4;
            const char *iface = wire_get_nullable_string(args, args_len, &off);
            (void)iface;
            if (off + 8 <= args_len) {
                uint32_t ver = wire_u32(args + off);
                uint32_t new_id = wire_u32(args + off + 4);
                for (size_t i = 0; i < mc->nglobals; i++) {
                    struct mc_global *g = &mc->globals[i];
                    if (g->name != name)
                        continue;
                    g->bound_id = new_id;
                    mc_obj_set_locked(mc, new_id, g->kind, ver, 0, g->aux_idx, -1);
                    if (g->kind == MC_OBJ_XDG_WM_BASE) {
                        mc->wm_base_id = new_id;
                    } else if (g->kind == MC_OBJ_SHM) {
                        uint8_t fargs[4];
                        wire_put_u32(fargs, WL_SHM_FORMAT_ARGB8888);
                        (void)mc_send_raw_locked(mc, new_id, EV_SHM_FORMAT, fargs, 4, -1);
                        wire_put_u32(fargs, WL_SHM_FORMAT_XRGB8888);
                        (void)mc_send_raw_locked(mc, new_id, EV_SHM_FORMAT, fargs, 4, -1);
                    } else if (g->kind == MC_OBJ_OUTPUT && g->aux_idx < mc->noutputs) {
                        struct mc_output *o = &mc->outputs[g->aux_idx];
                        o->bound_id = new_id;
                        o->bound_version = ver;
                        mc_emit_output_initial_locked(mc, o);
                    } else if (g->kind == MC_OBJ_SEAT && g->aux_idx < mc->nseats) {
                        struct mc_seat *s = &mc->seats[g->aux_idx];
                        s->info.seat_id = new_id;
                        s->bound_version = ver;
                        if (!mc->cfg.no_seat_caps_on_bind) {
                            uint8_t cargs[4];
                            wire_put_u32(cargs, s->init_caps);
                            (void)mc_send_raw_locked(mc, new_id, EV_SEAT_CAPABILITIES, cargs, 4, -1);
                        }
                        if (ver >= 2) {
                            char sname[32];
                            snprintf(sname, sizeof(sname), "seat%zu", g->aux_idx);
                            uint8_t nargs[64];
                            size_t nlen = wire_put_string(nargs, sname);
                            (void)mc_send_raw_locked(mc, new_id, EV_SEAT_NAME, nargs, nlen, -1);
                        }
                    } else if (g->kind == MC_OBJ_PRESENTATION) {
                        mc->presentation_id = new_id;
                        if (!mc->cfg.manual_pres_clock) {
                            uint8_t pargs[4];
                            uint32_t clk = mc->cfg.has_pres_clock
                                ? mc->cfg.pres_clock : (uint32_t)CLOCK_MONOTONIC;
                            wire_put_u32(pargs, clk);
                            (void)mc_send_raw_locked(mc, new_id, EV_PRESENTATION_CLOCK_ID,
                                                     pargs, sizeof(pargs), -1);
                        }
                    }
                    break;
                }
            }
        }
        break;

    case MC_OBJ_COMPOSITOR:
        if (opcode == 0 && args_len >= 4) { /* create_surface */
            uint32_t surf_id = wire_u32(args);
            size_t sidx = mc_add_surface_locked(mc, surf_id);
            mc_obj_set_locked(mc, surf_id, MC_OBJ_SURFACE, obj->version, 0, sidx, -1);
        } else if (opcode == 1 && args_len >= 4) { /* create_region */
            uint32_t reg_id = wire_u32(args);
            mc_obj_set_locked(mc, reg_id, MC_OBJ_REGION, obj->version, 0, 0, -1);
        } else if (opcode == 2) { /* release */
            mc_obj_destroy_locked(mc, obj_id);
        }
        break;

    case MC_OBJ_REGION:
        if (opcode == 0)
            mc_obj_destroy_locked(mc, obj_id);
        break;

    case MC_OBJ_SHM:
        if (opcode == 0 && args_len >= 8) { /* create_pool(id, fd, size) */
            uint32_t pool_id = wire_u32(args);
            mc_obj_set_locked(mc, pool_id, MC_OBJ_SHM_POOL, 1, obj_id, 0, fd);
            fd_claimed = true;
        } else if (opcode == 1) { /* release */
            mc_obj_destroy_locked(mc, obj_id);
        }
        break;

    case MC_OBJ_SHM_POOL:
        if (opcode == 0 && args_len >= 24) { /* create_buffer */
            uint32_t buf_id = wire_u32(args + 0);
            int32_t bw = wire_i32(args + 8);
            int32_t bh = wire_i32(args + 12);
            size_t bidx = mc_add_buffer_locked(mc, buf_id, bw, bh, wire_u32(args + 20));
            mc_obj_set_locked(mc, buf_id, MC_OBJ_BUFFER, 1, obj_id, bidx, -1);
        } else if (opcode == 1) { /* destroy */
            mc_obj_destroy_locked(mc, obj_id);
        }
        break;

    case MC_OBJ_BUFFER:
        if (opcode == MC_OP_BUFFER_DESTROY)
            mc_obj_destroy_locked(mc, obj_id);
        break;

    case MC_OBJ_SURFACE:
        if (aux_idx < mc->nsurfaces) {
            struct mc_surface *s = &mc->surfaces[aux_idx];
            if (opcode == MC_OP_SURFACE_DESTROY) {
                s->info.destroyed = true;
                mc_obj_destroy_locked(mc, obj_id);
            } else if (opcode == MC_OP_SURFACE_ATTACH && args_len >= 12) {
                s->pending_buffer_id = wire_u32(args);
                s->has_pending_buffer = true;
            } else if (opcode == MC_OP_SURFACE_DAMAGE && args_len >= 16) {
                s->info.damage_count++;
                s->info.last_damage = (struct mc_damage_rect){
                    wire_i32(args + 0), wire_i32(args + 4),
                    wire_i32(args + 8), wire_i32(args + 12),
                };
                s->info.last_damage_was_buffer = false;
            } else if (opcode == MC_OP_SURFACE_DAMAGE_BUFFER && args_len >= 16) {
                s->info.damage_count++;
                s->info.last_damage = (struct mc_damage_rect){
                    wire_i32(args + 0), wire_i32(args + 4),
                    wire_i32(args + 8), wire_i32(args + 12),
                };
                s->info.last_damage_was_buffer = true;
            } else if (opcode == MC_OP_SURFACE_FRAME && args_len >= 4) {
                uint32_t cb_id = wire_u32(args);
                mc_obj_set_locked(mc, cb_id, MC_OBJ_CALLBACK, 1, obj_id, aux_idx, -1);
                s->pending_frame_cb_id = cb_id;
                s->info.last_frame_cb_id = cb_id;
            } else if (opcode == MC_OP_SURFACE_SET_BUFFER_SCALE && args_len >= 4) {
                s->info.buffer_scale = wire_i32(args);
                s->pending_commit.buffer_scale = wire_i32(args);
                s->pending_commit.scale_set = true;
            } else if (opcode == MC_OP_SURFACE_COMMIT) {
                for (size_t f = 0; f < s->n_feedbacks; f++)
                    if (s->feedbacks[f].commit_index == UINT32_MAX)
                        s->feedbacks[f].commit_index = s->info.commit_count;
                s->info.commit_count++;
                mc_record_commit_locked(mc, s, obj_id);
                if (s->has_pending_buffer) {
                    if (s->n_committed_buffers == s->cap_committed_buffers) {
                        size_t cap = s->cap_committed_buffers ? s->cap_committed_buffers * 2 : 8;
                        uint32_t *arr = realloc(s->committed_buffers, cap * sizeof(*arr));
                        assert(arr);
                        s->committed_buffers = arr;
                        s->cap_committed_buffers = cap;
                    }
                    s->committed_buffers[s->n_committed_buffers++] = s->pending_buffer_id;
                    s->info.last_buffer_id = s->pending_buffer_id;
                    if (s->pending_buffer_id != 0 && !mc->cfg.manual_buffer_release) {
                        (void)mc_send_raw_locked(mc, s->pending_buffer_id, EV_BUFFER_RELEASE,
                                                 NULL, 0, -1);
                    }
                    s->pending_buffer_id = 0;
                    s->has_pending_buffer = false;
                }
                if (s->pending_frame_cb_id != 0) {
                    uint32_t cb_id = s->pending_frame_cb_id;
                    s->pending_frame_cb_id = 0;
                    if (!mc->cfg.manual_frame_done) {
                        uint8_t cargs[4];
                        wire_put_u32(cargs, (uint32_t)(mc_now_ns() / 1000000ull));
                        (void)mc_send_raw_locked(mc, cb_id, EV_CALLBACK_DONE,
                                                 cargs, sizeof(cargs), -1);
                        mc_obj_destroy_locked(mc, cb_id);
                    }
                }
                if (!s->info.configured && !mc->cfg.manual_configure) {
                    if (s->info.toplevel_id != 0) {
                        if (s->info.decor_id != 0 && mc->cfg.auto_decor_mode != 0) {
                            uint8_t dargs[4];
                            wire_put_u32(dargs, mc->cfg.auto_decor_mode);
                            (void)mc_send_raw_locked(mc, s->info.decor_id, EV_DECOR_CONFIGURE,
                                                     dargs, sizeof(dargs), -1);
                        }
                        uint8_t targs[12];
                        wire_write_i32(targs + 0, mc->cfg.init_toplevel_w);
                        wire_write_i32(targs + 4, mc->cfg.init_toplevel_h);
                        wire_put_u32(targs + 8, 0);
                        (void)mc_send_raw_locked(mc, s->info.toplevel_id, EV_XDG_TOPLEVEL_CONFIGURE,
                                                 targs, sizeof(targs), -1);
                        (void)mc_send_xdg_configure_locked(mc, s, ++mc->next_serial);
                        s->info.configured = true;
                    } else if (s->info.popup_id != 0) {
                        int32_t pw = s->info.positioner.width > 0 ? s->info.positioner.width : 100;
                        int32_t ph = s->info.positioner.height > 0 ? s->info.positioner.height : 100;
                        uint8_t pargs[16];
                        wire_write_i32(pargs + 0, 0);
                        wire_write_i32(pargs + 4, 0);
                        wire_write_i32(pargs + 8, pw);
                        wire_write_i32(pargs + 12, ph);
                        (void)mc_send_raw_locked(mc, s->info.popup_id, EV_XDG_POPUP_CONFIGURE,
                                                 pargs, sizeof(pargs), -1);
                        (void)mc_send_xdg_configure_locked(mc, s, ++mc->next_serial);
                        s->info.configured = true;
                    }
                }
            }
        }
        break;

    case MC_OBJ_XDG_WM_BASE:
        if (opcode == 0) { /* destroy */
            if (mc->wm_base_id == obj_id)
                mc->wm_base_id = 0;
            mc_obj_destroy_locked(mc, obj_id);
        } else if (opcode == 1 && args_len >= 4) { /* create_positioner */
            uint32_t pos_id = wire_u32(args);
            size_t pidx = mc_add_positioner_locked(mc, pos_id);
            mc_obj_set_locked(mc, pos_id, MC_OBJ_XDG_POSITIONER, obj->version, obj_id, pidx, -1);
        } else if (opcode == 2 && args_len >= 8) { /* get_xdg_surface */
            uint32_t xs_id = wire_u32(args);
            uint32_t surf_id = wire_u32(args + 4);
            struct mc_live_obj *sobj = mc_obj_get_locked(mc, surf_id);
            size_t sidx = sobj ? sobj->aux_idx : SIZE_MAX;
            mc_obj_set_locked(mc, xs_id, MC_OBJ_XDG_SURFACE, obj->version, surf_id, sidx, -1);
            if (sidx < mc->nsurfaces) {
                struct mc_surface *xs = &mc->surfaces[sidx];
                xs->info.xdg_surface_id = xs_id;
                xs->n_configure_serials = xs->first_unacked = 0;
                xs->xdg_acked = false;
            }
        } else if (opcode == MC_OP_XDG_WM_BASE_PONG && args_len >= 4) {
            mc->last_pong_serial = wire_u32(args);
        }
        break;

    case MC_OBJ_XDG_POSITIONER:
        if (aux_idx < mc->npositioners) {
            struct mc_positioner_state *ps = &mc->positioners[aux_idx].state;
            if (opcode == 0) {
                mc_obj_destroy_locked(mc, obj_id);
            } else if (opcode == 1 && args_len >= 8) { /* set_size */
                ps->width = wire_i32(args + 0);
                ps->height = wire_i32(args + 4);
            } else if (opcode == 2 && args_len >= 16) { /* set_anchor_rect */
                ps->anchor_x = wire_i32(args + 0);
                ps->anchor_y = wire_i32(args + 4);
                ps->anchor_w = wire_i32(args + 8);
                ps->anchor_h = wire_i32(args + 12);
            } else if (opcode == 3 && args_len >= 4) { /* set_anchor */
                ps->anchor = wire_u32(args);
            } else if (opcode == 4 && args_len >= 4) { /* set_gravity */
                ps->gravity = wire_u32(args);
            } else if (opcode == 5 && args_len >= 4) { /* set_constraint_adjustment */
                ps->constraint_adjustment = wire_u32(args);
            } else if (opcode == 6 && args_len >= 8) { /* set_offset */
                ps->offset_x = wire_i32(args + 0);
                ps->offset_y = wire_i32(args + 4);
            } else if (opcode == 7) { /* set_reactive */
                ps->reactive = true;
            } else if (opcode == 8 && args_len >= 8) { /* set_parent_size */
                ps->parent_w = wire_i32(args + 0);
                ps->parent_h = wire_i32(args + 4);
            } else if (opcode == 9 && args_len >= 4) { /* set_parent_configure */
                ps->parent_configure = wire_u32(args);
            }
        }
        break;

    case MC_OBJ_XDG_SURFACE:
        if (opcode == MC_OP_XDG_SURFACE_DESTROY) {
            mc_obj_destroy_locked(mc, obj_id);
        } else if (opcode == MC_OP_XDG_SURFACE_GET_TOPLEVEL && args_len >= 4) {
            uint32_t tl_id = wire_u32(args);
            mc_obj_set_locked(mc, tl_id, MC_OBJ_XDG_TOPLEVEL, obj->version, obj_id, aux_idx, -1);
            if (aux_idx < mc->nsurfaces)
                mc->surfaces[aux_idx].info.toplevel_id = tl_id;
        } else if (opcode == MC_OP_XDG_SURFACE_GET_POPUP && args_len >= 12) {
            uint32_t pop_id = wire_u32(args);
            uint32_t par_xdg = wire_u32(args + 4);
            uint32_t pos_id = wire_u32(args + 8);
            mc_obj_set_locked(mc, pop_id, MC_OBJ_XDG_POPUP, obj->version, obj_id, aux_idx, -1);
            if (aux_idx < mc->nsurfaces) {
                struct mc_surface *s = &mc->surfaces[aux_idx];
                s->info.popup_id = pop_id;
                s->info.parent_xdg_id = par_xdg;
                struct mc_positioner_rec *pr = mc_find_positioner_locked(mc, pos_id);
                if (pr)
                    s->info.positioner = pr->state;
            }
        } else if (opcode == MC_OP_XDG_SURFACE_SET_WINDOW_GEOMETRY && args_len >= 16) {
            if (aux_idx < mc->nsurfaces) {
                struct mc_surface *s = &mc->surfaces[aux_idx];
                s->info.geom_x = wire_i32(args + 0);
                s->info.geom_y = wire_i32(args + 4);
                s->info.geom_w = wire_i32(args + 8);
                s->info.geom_h = wire_i32(args + 12);
                s->info.has_window_geom = true;
            }
        } else if (opcode == MC_OP_XDG_SURFACE_ACK_CONFIGURE && args_len >= 4) {
            if (aux_idx < mc->nsurfaces)
                mc_ack_configure_locked(mc, &mc->surfaces[aux_idx], obj_id, wire_u32(args));
        }
        break;

    case MC_OBJ_XDG_TOPLEVEL:
        if (opcode == MC_OP_XDG_TOPLEVEL_DESTROY) {
            mc_obj_destroy_locked(mc, obj_id);
        } else if (aux_idx < mc->nsurfaces) {
            struct mc_surface *s = &mc->surfaces[aux_idx];
            if (opcode == MC_OP_XDG_TOPLEVEL_SET_TITLE) {
                size_t off = 0;
                const char *t = wire_get_nullable_string(args, args_len, &off);
                if (t)
                    snprintf(s->info.title, sizeof(s->info.title), "%s", t);
            } else if (opcode == MC_OP_XDG_TOPLEVEL_SET_APP_ID) {
                size_t off = 0;
                const char *a = wire_get_nullable_string(args, args_len, &off);
                if (a)
                    snprintf(s->info.app_id, sizeof(s->info.app_id), "%s", a);
            } else if (opcode == MC_OP_XDG_TOPLEVEL_SET_MAX_SIZE && args_len >= 8) {
                s->info.max_w = wire_i32(args + 0);
                s->info.max_h = wire_i32(args + 4);
            } else if (opcode == MC_OP_XDG_TOPLEVEL_SET_MIN_SIZE && args_len >= 8) {
                s->info.min_w = wire_i32(args + 0);
                s->info.min_h = wire_i32(args + 4);
            }
        }
        break;

    case MC_OBJ_XDG_POPUP:
        if (opcode == MC_OP_XDG_POPUP_DESTROY) {
            mc_obj_destroy_locked(mc, obj_id);
        } else if (aux_idx < mc->nsurfaces) {
            struct mc_surface *s = &mc->surfaces[aux_idx];
            if (opcode == MC_OP_XDG_POPUP_GRAB && args_len >= 8) {
                s->info.grab_serial = wire_u32(args + 4);
            } else if (opcode == MC_OP_XDG_POPUP_REPOSITION && args_len >= 8) {
                uint32_t pos_id = wire_u32(args + 0);
                uint32_t token = wire_u32(args + 4);
                struct mc_positioner_rec *pr = mc_find_positioner_locked(mc, pos_id);
                struct mc_positioner_state snap = pr ? pr->state : (struct mc_positioner_state){0};
                s->info.positioner = snap;
                s->info.reposition_count++;
                s->info.last_reposition_token = token;
                if (s->n_repositions == s->cap_repositions) {
                    size_t cap = s->cap_repositions ? s->cap_repositions * 2 : 8;
                    struct mc_reposition *arr = realloc(s->repositions, cap * sizeof(*arr));
                    assert(arr);
                    s->repositions = arr;
                    s->cap_repositions = cap;
                }
                s->repositions[s->n_repositions++] = (struct mc_reposition){
                    .token = token,
                    .pos = snap,
                };
            }
        }
        break;

    case MC_OBJ_DECOR_MGR:
        if (opcode == 0) {
            mc_obj_destroy_locked(mc, obj_id);
        } else if (opcode == 1 && args_len >= 8) { /* get_toplevel_decoration */
            uint32_t dec_id = wire_u32(args);
            uint32_t tl_id = wire_u32(args + 4);
            struct mc_live_obj *tl = mc_obj_get_locked(mc, tl_id);
            size_t sidx = tl ? tl->aux_idx : SIZE_MAX;
            mc_obj_set_locked(mc, dec_id, MC_OBJ_DECOR, 1, tl_id, sidx, -1);
            if (sidx < mc->nsurfaces)
                mc->surfaces[sidx].info.decor_id = dec_id;
        }
        break;

    case MC_OBJ_DECOR:
        if (opcode == 0)
            mc_obj_destroy_locked(mc, obj_id);
        break;

    case MC_OBJ_FRAC_SCALE_MGR:
        if (opcode == 0) {
            mc_obj_destroy_locked(mc, obj_id);
        } else if (opcode == 1 && args_len >= 8) { /* get_fractional_scale */
            uint32_t fs_id = wire_u32(args);
            uint32_t surf_id = wire_u32(args + 4);
            struct mc_live_obj *sobj = mc_obj_get_locked(mc, surf_id);
            size_t sidx = sobj ? sobj->aux_idx : SIZE_MAX;
            mc_obj_set_locked(mc, fs_id, MC_OBJ_FRAC_SCALE, 1, surf_id, sidx, -1);
            if (sidx < mc->nsurfaces)
                mc->surfaces[sidx].info.frac_scale_id = fs_id;
        }
        break;

    case MC_OBJ_FRAC_SCALE:
        if (opcode == 0)
            mc_obj_destroy_locked(mc, obj_id);
        break;

    case MC_OBJ_VIEWPORTER:
        if (opcode == 0) {
            mc_obj_destroy_locked(mc, obj_id);
        } else if (opcode == 1 && args_len >= 8) { /* get_viewport */
            uint32_t vp_id = wire_u32(args);
            uint32_t surf_id = wire_u32(args + 4);
            struct mc_live_obj *sobj = mc_obj_get_locked(mc, surf_id);
            size_t sidx = sobj ? sobj->aux_idx : SIZE_MAX;
            mc_obj_set_locked(mc, vp_id, MC_OBJ_VIEWPORT, 1, surf_id, sidx, -1);
            if (sidx < mc->nsurfaces)
                mc->surfaces[sidx].info.viewport_id = vp_id;
        }
        break;

    case MC_OBJ_VIEWPORT:
        if (opcode == MC_OP_VIEWPORT_DESTROY) {
            mc_obj_destroy_locked(mc, obj_id);
        } else if (opcode == MC_OP_VIEWPORT_SET_DESTINATION && args_len >= 8) {
            if (aux_idx < mc->nsurfaces) {
                struct mc_surface *vs = &mc->surfaces[aux_idx];
                vs->info.viewport_dst_w = vs->pending_commit.viewport_w = wire_i32(args + 0);
                vs->info.viewport_dst_h = vs->pending_commit.viewport_h = wire_i32(args + 4);
                vs->pending_commit.viewport_set = true;
            }
        }
        break;

    case MC_OBJ_OUTPUT:
        if (opcode == 0) { /* release */
            if (aux_idx < mc->noutputs && mc->outputs[aux_idx].bound_id == obj_id)
                mc->outputs[aux_idx].bound_id = 0;
            mc_obj_destroy_locked(mc, obj_id);
        }
        break;

    case MC_OBJ_SEAT:
        if (aux_idx < mc->nseats) {
            struct mc_seat *seat = &mc->seats[aux_idx];
            if (opcode == 0 && args_len >= 4) { /* get_pointer */
                uint32_t pid = wire_u32(args);
                mc_obj_set_locked(mc, pid, MC_OBJ_POINTER, obj->version, obj_id, aux_idx, -1);
                seat->info.pointer_id = pid;
            } else if (opcode == 1 && args_len >= 4) { /* get_keyboard */
                uint32_t kid = wire_u32(args);
                mc_obj_set_locked(mc, kid, MC_OBJ_KEYBOARD, obj->version, obj_id, aux_idx, -1);
                seat->info.keyboard_id = kid;
            } else if (opcode == 2 && args_len >= 4) { /* get_touch */
                uint32_t tid = wire_u32(args);
                mc_obj_set_locked(mc, tid, MC_OBJ_TOUCH, obj->version, obj_id, aux_idx, -1);
                seat->info.touch_id = tid;
            } else if (opcode == 3) { /* release */
                if (seat->info.seat_id == obj_id)
                    seat->info.seat_id = 0;
                mc_obj_destroy_locked(mc, obj_id);
            }
        }
        break;

    case MC_OBJ_POINTER:
        if (opcode == MC_OP_POINTER_SET_CURSOR && args_len >= 16) {
            if (aux_idx < mc->nseats) {
                struct mc_seat *seat = &mc->seats[aux_idx];
                uint32_t serial = wire_u32(args + 0);
                uint32_t surf = wire_u32(args + 4);
                int32_t hx = wire_i32(args + 8);
                int32_t hy = wire_i32(args + 12);
                seat->info.cursor_set_count++;
                seat->info.last_cursor_serial = serial;
                seat->info.last_cursor_surface_id = surf;
                seat->info.last_cursor_hx = hx;
                seat->info.last_cursor_hy = hy;
                if (surf == 0)
                    seat->info.cursor_hide_count++;
            }
        } else if (opcode == MC_OP_POINTER_RELEASE) {
            if (aux_idx < mc->nseats && mc->seats[aux_idx].info.pointer_id == obj_id)
                mc->seats[aux_idx].info.pointer_id = 0;
            mc_obj_destroy_locked(mc, obj_id);
        }
        break;

    case MC_OBJ_KEYBOARD:
        if (opcode == 0) { /* release */
            if (aux_idx < mc->nseats && mc->seats[aux_idx].info.keyboard_id == obj_id)
                mc->seats[aux_idx].info.keyboard_id = 0;
            mc_obj_destroy_locked(mc, obj_id);
        }
        break;

    case MC_OBJ_TOUCH:
        if (opcode == 0) { /* release */
            if (aux_idx < mc->nseats && mc->seats[aux_idx].info.touch_id == obj_id)
                mc->seats[aux_idx].info.touch_id = 0;
            mc_obj_destroy_locked(mc, obj_id);
        }
        break;

    case MC_OBJ_DATA_MGR:
        if (opcode == 0 && args_len >= 4) { /* create_data_source */
            uint32_t src_id = wire_u32(args);
            size_t idx = mc_add_source_locked(mc, src_id, false);
            mc_obj_set_locked(mc, src_id, MC_OBJ_DATA_SOURCE, obj->version, obj_id, idx, -1);
        } else if (opcode == 1 && args_len >= 8) { /* get_data_device */
            uint32_t dev_id = wire_u32(args);
            uint32_t seat_id = wire_u32(args + 4);
            struct mc_live_obj *sobj = mc_obj_get_locked(mc, seat_id);
            size_t sidx = sobj ? sobj->aux_idx : SIZE_MAX;
            mc_obj_set_locked(mc, dev_id, MC_OBJ_DATA_DEVICE, obj->version, seat_id, sidx, -1);
            if (sidx < mc->nseats)
                mc->seats[sidx].info.data_device_id = dev_id;
        } else if (opcode == 2) {
            mc_obj_destroy_locked(mc, obj_id);
        }
        break;

    case MC_OBJ_DATA_DEVICE:
        if (opcode == MC_OP_DATA_DEVICE_START_DRAG && args_len >= 16) {
            if (aux_idx < mc->nseats) {
                struct mc_seat *seat = &mc->seats[aux_idx];
                uint32_t src_id = wire_u32(args + 0);
                seat->info.drag_source_id = src_id;
                seat->info.drag_origin_surface_id = wire_u32(args + 4);
                seat->info.drag_icon_surface_id = wire_u32(args + 8);
                seat->info.drag_serial = wire_u32(args + 12);
                /* Match a toplevel drag object created before start_drag on the same source. */
                for (size_t id = 1; id < mc->client_cap; id++) {
                    if (mc->client_objs[id].kind == MC_OBJ_TOPLEVEL_DRAG &&
                        mc->client_objs[id].parent_id == src_id) {
                        seat->info.toplevel_drag_id = (uint32_t)id;
                        mc->client_objs[id].aux_idx = aux_idx;
                        break;
                    }
                }
            }
        } else if (opcode == MC_OP_DATA_DEVICE_SET_SELECTION && args_len >= 8) {
            if (aux_idx < mc->nseats) {
                mc->seats[aux_idx].info.selection_source_id = wire_u32(args + 0);
                mc->seats[aux_idx].info.selection_serial = wire_u32(args + 4);
            }
        } else if (opcode == MC_OP_DATA_DEVICE_RELEASE) {
            if (aux_idx < mc->nseats && mc->seats[aux_idx].info.data_device_id == obj_id)
                mc->seats[aux_idx].info.data_device_id = 0;
            mc_obj_destroy_locked(mc, obj_id);
        }
        break;

    case MC_OBJ_DATA_SOURCE:
        if (opcode == MC_OP_DATA_SOURCE_OFFER) {
            size_t off = 0;
            const char *mime = wire_get_nullable_string(args, args_len, &off);
            if (mime && aux_idx < mc->nsources) {
                struct mc_source *src = &mc->sources[aux_idx];
                if (src->nmimes == src->cap_mimes) {
                    size_t cap = src->cap_mimes ? src->cap_mimes * 2 : 8;
                    char **arr = realloc(src->mimes, cap * sizeof(*arr));
                    assert(arr);
                    src->mimes = arr;
                    src->cap_mimes = cap;
                }
                src->mimes[src->nmimes++] = strdup(mime);
            }
        } else if (opcode == MC_OP_DATA_SOURCE_DESTROY) {
            if (aux_idx < mc->nsources)
                mc->sources[aux_idx].destroyed = true;
            mc_obj_destroy_locked(mc, obj_id);
        }
        break;

    case MC_OBJ_DATA_OFFER:
        if (aux_idx < mc->noffers) {
            struct mc_offer *o = &mc->offers[aux_idx];
            if (opcode == MC_OP_DATA_OFFER_ACCEPT && args_len >= 8) {
                o->info.accept_called = true;
                o->info.accept_count++;
                o->info.last_accept_serial = wire_u32(args);
                size_t off = 4;
                const char *mime = wire_get_nullable_string(args, args_len, &off);
                if (mime) {
                    o->info.accepted = true;
                    snprintf(o->info.accept_mime, sizeof(o->info.accept_mime), "%s", mime);
                } else {
                    o->info.accepted = false;
                    o->info.accept_mime[0] = '\0';
                }
            } else if (opcode == MC_OP_DATA_OFFER_RECEIVE) {
                size_t off = 0;
                const char *mime = wire_get_nullable_string(args, args_len, &off);
                o->info.receive_called = true;
                o->info.receive_count++;
                snprintf(o->info.receive_mime, sizeof(o->info.receive_mime), "%s",
                         mime ? mime : "");
                if (o->has_pending_feed) {
                    o->has_pending_feed = false;
                    uint8_t *data = o->pending_feed_data;
                    size_t len = o->pending_feed_len;
                    o->pending_feed_data = NULL;
                    o->pending_feed_len = 0;
                    (void)mc_queue_feed_locked(mc, fd, data, len);
                    fd_claimed = true;
                } else if (fd >= 0) {
                    if (o->receive_fd >= 0)
                        close(o->receive_fd);
                    o->receive_fd = fd;
                    o->info.has_receive_fd = true;
                    fd_claimed = true;
                }
            } else if (opcode == MC_OP_DATA_OFFER_FINISH) {
                o->info.finish_count++;
            } else if (opcode == MC_OP_DATA_OFFER_DESTROY) {
                o->info.destroy_count++;
                o->info.destroyed = true;
                mc_obj_destroy_locked(mc, obj_id);
            }
        }
        break;

    case MC_OBJ_PRIMARY_MGR:
        if (opcode == 0 && args_len >= 4) { /* create_source */
            uint32_t src_id = wire_u32(args);
            size_t idx = mc_add_source_locked(mc, src_id, true);
            mc_obj_set_locked(mc, src_id, MC_OBJ_PRIMARY_SOURCE, 1, obj_id, idx, -1);
        } else if (opcode == 1 && args_len >= 8) { /* get_device */
            uint32_t dev_id = wire_u32(args);
            uint32_t seat_id = wire_u32(args + 4);
            struct mc_live_obj *sobj = mc_obj_get_locked(mc, seat_id);
            size_t sidx = sobj ? sobj->aux_idx : SIZE_MAX;
            mc_obj_set_locked(mc, dev_id, MC_OBJ_PRIMARY_DEVICE, 1, seat_id, sidx, -1);
            if (sidx < mc->nseats)
                mc->seats[sidx].info.primary_device_id = dev_id;
        } else if (opcode == 2) { /* destroy */
            mc_obj_destroy_locked(mc, obj_id);
        }
        break;

    case MC_OBJ_PRIMARY_DEVICE:
        if (opcode == MC_OP_PRIMARY_DEVICE_SET_SELECTION && args_len >= 8) {
            if (aux_idx < mc->nseats) {
                mc->seats[aux_idx].info.primary_source_id = wire_u32(args + 0);
                mc->seats[aux_idx].info.primary_serial = wire_u32(args + 4);
            }
        } else if (opcode == MC_OP_PRIMARY_DEVICE_DESTROY) {
            if (aux_idx < mc->nseats && mc->seats[aux_idx].info.primary_device_id == obj_id)
                mc->seats[aux_idx].info.primary_device_id = 0;
            mc_obj_destroy_locked(mc, obj_id);
        }
        break;

    case MC_OBJ_PRIMARY_SOURCE:
        if (opcode == MC_OP_PRIMARY_SOURCE_OFFER) {
            size_t off = 0;
            const char *mime = wire_get_nullable_string(args, args_len, &off);
            if (mime && aux_idx < mc->nsources) {
                struct mc_source *src = &mc->sources[aux_idx];
                if (src->nmimes == src->cap_mimes) {
                    size_t cap = src->cap_mimes ? src->cap_mimes * 2 : 8;
                    char **arr = realloc(src->mimes, cap * sizeof(*arr));
                    assert(arr);
                    src->mimes = arr;
                    src->cap_mimes = cap;
                }
                src->mimes[src->nmimes++] = strdup(mime);
            }
        } else if (opcode == MC_OP_PRIMARY_SOURCE_DESTROY) {
            if (aux_idx < mc->nsources)
                mc->sources[aux_idx].destroyed = true;
            mc_obj_destroy_locked(mc, obj_id);
        }
        break;

    case MC_OBJ_PRIMARY_OFFER:
        if (aux_idx < mc->noffers) {
            struct mc_offer *o = &mc->offers[aux_idx];
            if (opcode == MC_OP_PRIMARY_OFFER_RECEIVE) {
                size_t off = 0;
                const char *mime = wire_get_nullable_string(args, args_len, &off);
                o->info.receive_called = true;
                o->info.receive_count++;
                snprintf(o->info.receive_mime, sizeof(o->info.receive_mime), "%s",
                         mime ? mime : "");
                if (o->has_pending_feed) {
                    o->has_pending_feed = false;
                    uint8_t *data = o->pending_feed_data;
                    size_t len = o->pending_feed_len;
                    o->pending_feed_data = NULL;
                    o->pending_feed_len = 0;
                    (void)mc_queue_feed_locked(mc, fd, data, len);
                    fd_claimed = true;
                } else if (fd >= 0) {
                    if (o->receive_fd >= 0)
                        close(o->receive_fd);
                    o->receive_fd = fd;
                    o->info.has_receive_fd = true;
                    fd_claimed = true;
                }
            } else if (opcode == MC_OP_PRIMARY_OFFER_DESTROY) {
                o->info.destroy_count++;
                o->info.destroyed = true;
                mc_obj_destroy_locked(mc, obj_id);
            }
        }
        break;

    case MC_OBJ_TOPLEVEL_DRAG_MGR:
        if (opcode == 0) {
            mc_obj_destroy_locked(mc, obj_id);
        } else if (opcode == 1 && args_len >= 8) { /* get_xdg_toplevel_drag(id, source) */
            uint32_t td_id = wire_u32(args);
            uint32_t src_id = wire_u32(args + 4);
            size_t sidx = SIZE_MAX;
            for (size_t i = 0; i < mc->nseats; i++) {
                if (mc->seats[i].info.drag_source_id == src_id) {
                    sidx = i;
                    mc->seats[i].info.toplevel_drag_id = td_id;
                    break;
                }
            }
            if (sidx == SIZE_MAX && mc->nseats == 1) {
                sidx = 0;
                mc->seats[0].info.toplevel_drag_id = td_id;
            }
            mc_obj_set_locked(mc, td_id, MC_OBJ_TOPLEVEL_DRAG, 1, src_id, sidx, -1);
        }
        break;

    case MC_OBJ_TOPLEVEL_DRAG:
        if (opcode == MC_OP_TOPLEVEL_DRAG_DESTROY) {
            if (aux_idx < mc->nseats)
                mc->seats[aux_idx].info.toplevel_drag_destroy_count++;
            mc_obj_destroy_locked(mc, obj_id);
        } else if (opcode == MC_OP_TOPLEVEL_DRAG_ATTACH) {
            if (aux_idx < mc->nseats)
                mc->seats[aux_idx].info.toplevel_drag_attach_count++;
        }
        break;

    case MC_OBJ_TEXT_INPUT_MGR:
        if (opcode == 0) {
            mc_obj_destroy_locked(mc, obj_id);
        } else if (opcode == 1 && args_len >= 8) { /* get_text_input */
            uint32_t ti_id = wire_u32(args);
            uint32_t seat_id = wire_u32(args + 4);
            struct mc_live_obj *sobj = mc_obj_get_locked(mc, seat_id);
            size_t sidx = sobj ? sobj->aux_idx : SIZE_MAX;
            mc_obj_set_locked(mc, ti_id, MC_OBJ_TEXT_INPUT, 1, seat_id, sidx, -1);
            if (sidx < mc->nseats)
                mc->seats[sidx].info.text_input_id = ti_id;
        }
        break;

    case MC_OBJ_TEXT_INPUT:
        if (opcode == MC_OP_TEXT_INPUT_DESTROY) {
            if (aux_idx < mc->nseats && mc->seats[aux_idx].info.text_input_id == obj_id)
                mc->seats[aux_idx].info.text_input_id = 0;
            mc_obj_destroy_locked(mc, obj_id);
        } else if (aux_idx < mc->nseats) {
            struct mc_seat_info *si = &mc->seats[aux_idx].info;
            if (opcode == MC_OP_TEXT_INPUT_ENABLE) {
                si->ime_enable_count++;
                si->ime_enabled = true;
            } else if (opcode == MC_OP_TEXT_INPUT_DISABLE) {
                si->ime_disable_count++;
                si->ime_enabled = false;
            } else if (opcode == MC_OP_TEXT_INPUT_SET_SURROUNDING_TEXT) {
                size_t off = 0;
                const char *txt = wire_get_nullable_string(args, args_len, &off);
                snprintf(si->ime_surrounding, sizeof(si->ime_surrounding), "%s", txt ? txt : "");
                if (off + 8 <= args_len) {
                    si->ime_cursor = wire_i32(args + off);
                    si->ime_anchor = wire_i32(args + off + 4);
                }
            } else if (opcode == MC_OP_TEXT_INPUT_SET_CONTENT_TYPE && args_len >= 8) {
                si->ime_content_hint = wire_u32(args + 0);
                si->ime_content_purpose = wire_u32(args + 4);
            } else if (opcode == MC_OP_TEXT_INPUT_SET_CURSOR_RECTANGLE && args_len >= 16) {
                si->ime_rect_x = wire_i32(args + 0);
                si->ime_rect_y = wire_i32(args + 4);
                si->ime_rect_w = wire_i32(args + 8);
                si->ime_rect_h = wire_i32(args + 12);
            } else if (opcode == MC_OP_TEXT_INPUT_COMMIT) {
                si->ime_commit_count++;
            }
        }
        break;

    case MC_OBJ_TABLET_MGR:
        if (opcode == 0 && args_len >= 8) { /* get_tablet_seat */
            uint32_t ts_id = wire_u32(args);
            uint32_t seat_id = wire_u32(args + 4);
            struct mc_live_obj *sobj = mc_obj_get_locked(mc, seat_id);
            size_t sidx = sobj ? sobj->aux_idx : SIZE_MAX;
            mc_obj_set_locked(mc, ts_id, MC_OBJ_TABLET_SEAT, 1, seat_id, sidx, -1);
            if (sidx < mc->nseats)
                mc->seats[sidx].info.tablet_seat_id = ts_id;
        } else if (opcode == 1) { /* destroy */
            mc_obj_destroy_locked(mc, obj_id);
        }
        break;

    case MC_OBJ_TABLET_SEAT:
        if (opcode == 0) {
            if (aux_idx < mc->nseats && mc->seats[aux_idx].info.tablet_seat_id == obj_id)
                mc->seats[aux_idx].info.tablet_seat_id = 0;
            mc_obj_destroy_locked(mc, obj_id);
        }
        break;

    case MC_OBJ_TABLET:
        if (opcode == 0)
            mc_obj_destroy_locked(mc, obj_id);
        break;

    case MC_OBJ_TABLET_TOOL:
        if (aux_idx < mc->ntools) {
            struct mc_tool_info *ti = &mc->tools[aux_idx];
            if (opcode == MC_OP_TABLET_TOOL_SET_CURSOR && args_len >= 16) {
                uint32_t serial = wire_u32(args + 0);
                uint32_t surf = wire_u32(args + 4);
                ti->cursor_set_count++;
                ti->last_cursor_serial = serial;
                ti->last_cursor_surface_id = surf;
                if (surf == 0)
                    ti->cursor_hide_count++;
            } else if (opcode == MC_OP_TABLET_TOOL_DESTROY) {
                ti->destroyed = true;
                mc_obj_destroy_locked(mc, obj_id);
            }
        }
        break;

    case MC_OBJ_REL_PTR_MGR:
        if (opcode == 0) {
            mc_obj_destroy_locked(mc, obj_id);
        } else if (opcode == 1 && args_len >= 8) { /* get_relative_pointer */
            uint32_t rp_id = wire_u32(args);
            uint32_t ptr_id = wire_u32(args + 4);
            struct mc_live_obj *pobj = mc_obj_get_locked(mc, ptr_id);
            size_t sidx = pobj ? pobj->aux_idx : SIZE_MAX;
            mc_obj_set_locked(mc, rp_id, MC_OBJ_REL_PTR, 1, ptr_id, sidx, -1);
            if (sidx < mc->nseats)
                mc->seats[sidx].info.rel_pointer_id = rp_id;
        }
        break;

    case MC_OBJ_REL_PTR:
        if (opcode == 0) {
            if (aux_idx < mc->nseats && mc->seats[aux_idx].info.rel_pointer_id == obj_id)
                mc->seats[aux_idx].info.rel_pointer_id = 0;
            mc_obj_destroy_locked(mc, obj_id);
        }
        break;

    case MC_OBJ_PTR_CONSTRAINTS:
        if (opcode == 0) {
            mc_obj_destroy_locked(mc, obj_id);
        } else if (opcode == MC_OP_PTR_CONSTRAINTS_LOCK_POINTER && args_len >= 20) {
            uint32_t lock_id = wire_u32(args + 0);
            uint32_t surf_id = wire_u32(args + 4);
            uint32_t ptr_id = wire_u32(args + 8);
            uint32_t lifetime = wire_u32(args + 16);
            struct mc_live_obj *pobj = mc_obj_get_locked(mc, ptr_id);
            size_t sidx = pobj ? pobj->aux_idx : SIZE_MAX;
            mc_obj_set_locked(mc, lock_id, MC_OBJ_LOCKED_PTR, 1, ptr_id, sidx, -1);
            if (sidx < mc->nseats) {
                struct mc_seat_info *si = &mc->seats[sidx].info;
                si->active_lock_id = lock_id;
                si->lock_create_count++;
                si->last_lock_surface_id = surf_id;
                si->last_lock_lifetime = lifetime;
            }
        } else if (opcode == 2 && args_len >= 20) { /* confine_pointer */
            uint32_t conf_id = wire_u32(args + 0);
            uint32_t ptr_id = wire_u32(args + 8);
            struct mc_live_obj *pobj = mc_obj_get_locked(mc, ptr_id);
            size_t sidx = pobj ? pobj->aux_idx : SIZE_MAX;
            mc_obj_set_locked(mc, conf_id, MC_OBJ_CONFINED_PTR, 1, ptr_id, sidx, -1);
        }
        break;

    case MC_OBJ_LOCKED_PTR:
        if (opcode == MC_OP_LOCKED_POINTER_DESTROY) {
            if (aux_idx < mc->nseats) {
                mc->seats[aux_idx].info.lock_destroy_count++;
                if (mc->seats[aux_idx].info.active_lock_id == obj_id)
                    mc->seats[aux_idx].info.active_lock_id = 0;
            }
            mc_obj_destroy_locked(mc, obj_id);
        }
        break;

    case MC_OBJ_CONFINED_PTR:
        if (opcode == 0)
            mc_obj_destroy_locked(mc, obj_id);
        break;

    case MC_OBJ_CURSOR_SHAPE_MGR:
        if (opcode == 0) {
            mc_obj_destroy_locked(mc, obj_id);
        } else if (opcode == 1 && args_len >= 8) { /* get_pointer */
            uint32_t dev_id = wire_u32(args);
            uint32_t ptr_id = wire_u32(args + 4);
            struct mc_live_obj *pobj = mc_obj_get_locked(mc, ptr_id);
            size_t sidx = pobj ? pobj->aux_idx : SIZE_MAX;
            mc_obj_set_locked(mc, dev_id, MC_OBJ_CURSOR_SHAPE_DEV, 1, ptr_id, sidx, -1);
            if (sidx < mc->nseats)
                mc->seats[sidx].info.pointer_shape_dev_id = dev_id;
        } else if (opcode == 2 && args_len >= 8) { /* get_tablet_tool_v2 */
            uint32_t dev_id = wire_u32(args);
            uint32_t tool_id = wire_u32(args + 4);
            struct mc_live_obj *tobj = mc_obj_get_locked(mc, tool_id);
            size_t tidx = tobj ? tobj->aux_idx : SIZE_MAX;
            mc_obj_set_locked(mc, dev_id, MC_OBJ_CURSOR_SHAPE_DEV, 1, tool_id, tidx, -1);
            if (tidx < mc->ntools)
                mc->tools[tidx].shape_dev_id = dev_id;
        }
        break;

    case MC_OBJ_CURSOR_SHAPE_DEV:
        if (opcode == MC_OP_CURSOR_SHAPE_DESTROY) {
            if (parent_id < MC_SERVER_ID_BASE && aux_idx < mc->nseats &&
                mc->seats[aux_idx].info.pointer_shape_dev_id == obj_id) {
                mc->seats[aux_idx].info.pointer_shape_dev_id = 0;
            } else if (parent_id >= MC_SERVER_ID_BASE && aux_idx < mc->ntools &&
                       mc->tools[aux_idx].shape_dev_id == obj_id) {
                mc->tools[aux_idx].shape_dev_id = 0;
            }
            mc_obj_destroy_locked(mc, obj_id);
        } else if (opcode == MC_OP_CURSOR_SHAPE_SET_SHAPE && args_len >= 8) {
            uint32_t serial = wire_u32(args + 0);
            uint32_t shape = wire_u32(args + 4);
            if (parent_id >= MC_SERVER_ID_BASE) {
                if (aux_idx < mc->ntools) {
                    mc->tools[aux_idx].cursor_shape_count++;
                    mc->tools[aux_idx].last_cursor_shape = shape;
                    mc->tools[aux_idx].last_cursor_shape_serial = serial;
                }
            } else if (aux_idx < mc->nseats) {
                mc->seats[aux_idx].info.cursor_shape_count++;
                mc->seats[aux_idx].info.last_cursor_shape = shape;
                mc->seats[aux_idx].info.last_cursor_shape_serial = serial;
            }
        }
        break;

    case MC_OBJ_PRESENTATION:
        if (opcode == 0) {
            if (mc->presentation_id == obj_id)
                mc->presentation_id = 0;
            mc_obj_destroy_locked(mc, obj_id);
        } else if (opcode == MC_OP_PRESENTATION_FEEDBACK && args_len >= 8) {
            /* wp_presentation.feedback takes (surface, new_id callback) in that order. */
            uint32_t surf_id = wire_u32(args + 0);
            uint32_t fb_id = wire_u32(args + 4);
            struct mc_live_obj *sobj = mc_obj_get_locked(mc, surf_id);
            size_t sidx = sobj ? sobj->aux_idx : SIZE_MAX;
            mc_obj_set_locked(mc, fb_id, MC_OBJ_PRESENTATION_FB, 1, surf_id, sidx, -1);
            if (sidx < mc->nsurfaces) {
                struct mc_surface *ps = &mc->surfaces[sidx];
                ps->info.last_pres_fb_id = fb_id;
                if (ps->n_feedbacks == ps->cap_feedbacks) {
                    size_t cap = ps->cap_feedbacks ? ps->cap_feedbacks * 2 : 16;
                    struct mc_feedback_rec *arr = realloc(ps->feedbacks, cap * sizeof(*arr));
                    assert(arr);
                    ps->feedbacks = arr;
                    ps->cap_feedbacks = cap;
                }
                ps->feedbacks[ps->n_feedbacks++] = (struct mc_feedback_rec){fb_id, UINT32_MAX};
            }
        }
        break;

    case MC_OBJ_FIFO_MGR:
        if (opcode == 0) {
            mc_obj_destroy_locked(mc, obj_id);
        } else if (opcode == 1 && args_len >= 8) { /* get_fifo */
            uint32_t fifo_id = wire_u32(args);
            uint32_t surf_id = wire_u32(args + 4);
            struct mc_live_obj *sobj = mc_obj_get_locked(mc, surf_id);
            size_t sidx = sobj ? sobj->aux_idx : SIZE_MAX;
            mc_obj_set_locked(mc, fifo_id, MC_OBJ_FIFO, 1, surf_id, sidx, -1);
            if (sidx < mc->nsurfaces) {
                mc->surfaces[sidx].info.fifo_id = fifo_id;
                mc->surfaces[sidx].info.fifo_create_count++;
            }
        }
        break;

    case MC_OBJ_FIFO:
        if (opcode == MC_OP_FIFO_SET_BARRIER) {
            if (aux_idx < mc->nsurfaces)
                mc->surfaces[aux_idx].info.fifo_set_barrier_count++;
        } else if (opcode == MC_OP_FIFO_WAIT_BARRIER) {
            if (aux_idx < mc->nsurfaces)
                mc->surfaces[aux_idx].info.fifo_wait_barrier_count++;
        } else if (opcode == MC_OP_FIFO_DESTROY) {
            if (aux_idx < mc->nsurfaces && mc->surfaces[aux_idx].info.fifo_id == obj_id)
                mc->surfaces[aux_idx].info.fifo_id = 0;
            mc_obj_destroy_locked(mc, obj_id);
        }
        break;

    case MC_OBJ_COMMIT_TIMING_MGR:
        if (opcode == 0) {
            mc_obj_destroy_locked(mc, obj_id);
        } else if (opcode == 1 && args_len >= 8) { /* get_timer */
            uint32_t timer_id = wire_u32(args);
            uint32_t surf_id = wire_u32(args + 4);
            struct mc_live_obj *sobj = mc_obj_get_locked(mc, surf_id);
            size_t sidx = sobj ? sobj->aux_idx : SIZE_MAX;
            mc_obj_set_locked(mc, timer_id, MC_OBJ_COMMIT_TIMER, 1, surf_id, sidx, -1);
            if (sidx < mc->nsurfaces) {
                mc->surfaces[sidx].info.commit_timer_id = timer_id;
                mc->surfaces[sidx].info.commit_timer_create_count++;
            }
        }
        break;

    case MC_OBJ_COMMIT_TIMER:
        if (opcode == MC_OP_COMMIT_TIMER_SET_TIMESTAMP && args_len >= 12) {
            if (aux_idx < mc->nsurfaces) {
                uint64_t sec = ((uint64_t)wire_u32(args + 0) << 32) | wire_u32(args + 4);
                uint32_t nsec = wire_u32(args + 8);
                mc->surfaces[aux_idx].info.last_commit_timer_ns = sec * 1000000000ull + nsec;
                mc->surfaces[aux_idx].info.commit_timer_set_count++;
            }
        } else if (opcode == MC_OP_COMMIT_TIMER_DESTROY) {
            if (aux_idx < mc->nsurfaces && mc->surfaces[aux_idx].info.commit_timer_id == obj_id)
                mc->surfaces[aux_idx].info.commit_timer_id = 0;
            mc_obj_destroy_locked(mc, obj_id);
        }
        break;

    case MC_OBJ_TEARING_MGR:
        if (opcode == 0) {
            mc_obj_destroy_locked(mc, obj_id);
        } else if (opcode == 1 && args_len >= 8) { /* get_tearing_control */
            uint32_t tc_id = wire_u32(args);
            uint32_t surf_id = wire_u32(args + 4);
            struct mc_live_obj *sobj = mc_obj_get_locked(mc, surf_id);
            size_t sidx = sobj ? sobj->aux_idx : SIZE_MAX;
            mc_obj_set_locked(mc, tc_id, MC_OBJ_TEARING_CONTROL, 1, surf_id, sidx, -1);
            if (sidx < mc->nsurfaces) {
                mc->surfaces[sidx].info.tearing_id = tc_id;
                mc->surfaces[sidx].info.tearing_create_count++;
            }
        }
        break;

    case MC_OBJ_TEARING_CONTROL:
        if (opcode == MC_OP_TEARING_SET_HINT && args_len >= 4) {
            if (aux_idx < mc->nsurfaces) {
                mc->surfaces[aux_idx].info.tearing_hint = wire_u32(args);
                mc->surfaces[aux_idx].info.tearing_set_count++;
            }
        } else if (opcode == MC_OP_TEARING_DESTROY) {
            if (aux_idx < mc->nsurfaces && mc->surfaces[aux_idx].info.tearing_id == obj_id)
                mc->surfaces[aux_idx].info.tearing_id = 0;
            mc_obj_destroy_locked(mc, obj_id);
        }
        break;

    case MC_OBJ_XDG_OUTPUT_MGR:
        if (opcode == MC_OP_XDG_OUTPUT_MGR_DESTROY) {
            mc_obj_destroy_locked(mc, obj_id);
        } else if (opcode == MC_OP_XDG_OUTPUT_MGR_GET_XDG_OUTPUT && args_len >= 8) {
            uint32_t xo_id = wire_u32(args + 0);
            uint32_t out_id = wire_u32(args + 4);
            struct mc_live_obj *oobj = mc_obj_get_locked(mc, out_id);
            size_t oidx = (oobj && oobj->kind == MC_OBJ_OUTPUT) ? oobj->aux_idx : SIZE_MAX;
            mc_obj_set_locked(mc, xo_id, MC_OBJ_XDG_OUTPUT, obj->version, out_id, oidx, -1);
            if (oidx < mc->noutputs)
                mc->outputs[oidx].xdg_output_id = xo_id;
        }
        break;

    case MC_OBJ_XDG_OUTPUT:
        if (opcode == MC_OP_XDG_OUTPUT_DESTROY) {
            if (aux_idx < mc->noutputs && mc->outputs[aux_idx].xdg_output_id == obj_id)
                mc->outputs[aux_idx].xdg_output_id = 0;
            mc_obj_destroy_locked(mc, obj_id);
        }
        break;

    case MC_OBJ_SYSTEM_BELL:
        if (opcode == 0)
            mc_obj_destroy_locked(mc, obj_id);
        break;

    default:
        break;
    }

    if (fd >= 0 && !fd_claimed)
        close(fd);
    mc_bump_locked(mc);
}

static void mc_rx_push_fd(struct mc *mc, int fd)
{
    if (mc->rx_fd_tail == mc->rx_fd_cap) {
        if (mc->rx_fd_head > 0) {
            size_t avail = mc->rx_fd_tail - mc->rx_fd_head;
            if (avail > 0)
                memmove(mc->rx_fds, mc->rx_fds + mc->rx_fd_head, avail * sizeof(int));
            mc->rx_fd_head = 0;
            mc->rx_fd_tail = avail;
        }
        if (mc->rx_fd_tail == mc->rx_fd_cap) {
            size_t cap = mc->rx_fd_cap ? mc->rx_fd_cap * 2 : 32;
            int *arr = realloc(mc->rx_fds, cap * sizeof(int));
            assert(arr);
            mc->rx_fds = arr;
            mc->rx_fd_cap = cap;
        }
    }
    mc->rx_fds[mc->rx_fd_tail++] = fd;
}

static int mc_rx_pop_fd(struct mc *mc)
{
    if (mc->rx_fd_head == mc->rx_fd_tail)
        return -1;
    int fd = mc->rx_fds[mc->rx_fd_head++];
    if (mc->rx_fd_head == mc->rx_fd_tail)
        mc->rx_fd_head = mc->rx_fd_tail = 0;
    return fd;
}

static void mc_rx_clear(struct mc *mc)
{
    while (mc->rx_fd_head < mc->rx_fd_tail)
        close(mc->rx_fds[mc->rx_fd_head++]);
    mc->rx_fd_head = mc->rx_fd_tail = 0;
    mc->rx_len = 0;
}

static void mc_service_feeds_locked(struct mc *mc)
{
    for (size_t i = 0; i < mc->nfeeds; ) {
        struct mc_feed *f = &mc->feeds[i];
        bool done = false;
        while (f->off < f->len) {
            ssize_t n = write(f->fd, f->data + f->off, f->len - f->off);
            if (n > 0) {
                f->off += (size_t)n;
                continue;
            }
            if (n < 0 && errno == EINTR)
                continue;
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
                break;
            done = true;
            break;
        }
        if (f->off >= f->len)
            done = true;
        if (done) {
            close(f->fd);
            free(f->data);
            mc->feeds[i] = mc->feeds[--mc->nfeeds];
            mc_bump_locked(mc);
        } else {
            i++;
        }
    }
}

static void *mc_thread_main(void *arg)
{
    struct mc *mc = arg;

    /* Block SIGPIPE on the compositor thread so broken clipboard/drop pipes return EPIPE
     * without affecting the test thread's signal mask. */
    sigset_t sigpipe_set;
    sigemptyset(&sigpipe_set);
    sigaddset(&sigpipe_set, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &sigpipe_set, NULL);

    struct pollfd *pfds = NULL;
    size_t pfds_cap = 0;

    for (;;) {
        pthread_mutex_lock(&mc->mu);
        if (mc->stopping) {
            pthread_mutex_unlock(&mc->mu);
            break;
        }
        mc_service_feeds_locked(mc);
        if (mc->retired_sock >= 0) {
            close(mc->retired_sock);
            mc->retired_sock = -1;
        }

        int sock = mc->sock_eof ? -1 : mc->sock;
        size_t need = 1 + (sock >= 0 ? 1 : 0) + mc->nfeeds;
        if (need > pfds_cap) {
            size_t cap = pfds_cap ? pfds_cap * 2 : 16;
            while (cap < need)
                cap *= 2;
            struct pollfd *np = realloc(pfds, cap * sizeof(*np));
            assert(np);
            pfds = np;
            pfds_cap = cap;
        }
        size_t nfds = 0;
        pfds[nfds++] = (struct pollfd){.fd = mc->wake_pipe[0], .events = POLLIN};
        size_t sock_slot = SIZE_MAX;
        if (sock >= 0) {
            sock_slot = nfds;
            pfds[nfds++] = (struct pollfd){.fd = sock, .events = POLLIN};
        }
        for (size_t i = 0; i < mc->nfeeds; i++)
            pfds[nfds++] = (struct pollfd){.fd = mc->feeds[i].fd, .events = POLLOUT};
        pthread_mutex_unlock(&mc->mu);

        int pr = poll(pfds, (nfds_t)nfds, -1);
        if (pr < 0) {
            if (errno == EINTR)
                continue;
            break;
        }

        if (pfds[0].revents & POLLIN) {
            char drain[64];
            while (read(mc->wake_pipe[0], drain, sizeof(drain)) > 0)
                ;
            pthread_mutex_lock(&mc->mu);
            if (mc->stopping) {
                pthread_mutex_unlock(&mc->mu);
                break;
            }
            if (mc->sock >= 0 && !mc->sock_eof && mc->sock != sock)
                mc_rx_clear(mc);
            pthread_mutex_unlock(&mc->mu);
        }

        if (sock_slot != SIZE_MAX && (pfds[sock_slot].revents & (POLLIN | POLLHUP | POLLERR))) {
            for (;;) {
                if (mc->rx_cap - mc->rx_len < 16384) {
                    size_t cap = mc->rx_cap ? mc->rx_cap * 2 : 65536;
                    while (cap - mc->rx_len < 16384)
                        cap *= 2;
                    uint8_t *nb = realloc(mc->rx_buf, cap);
                    assert(nb);
                    mc->rx_buf = nb;
                    mc->rx_cap = cap;
                }
                char control[CMSG_SPACE(sizeof(int) * 64)];
                struct iovec iov = {
                    .iov_base = mc->rx_buf + mc->rx_len,
                    .iov_len = mc->rx_cap - mc->rx_len,
                };
                struct msghdr msg = {
                    .msg_iov = &iov,
                    .msg_iovlen = 1,
                    .msg_control = control,
                    .msg_controllen = sizeof(control),
                };
                ssize_t n = recvmsg(sock, &msg, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
                if (n < 0) {
                    if (errno == EINTR)
                        continue;
                    if (errno == EAGAIN || errno == EWOULDBLOCK)
                        break;
                    pthread_mutex_lock(&mc->mu);
                    if (mc->sock == sock) {
                        mc->sock_eof = true;
                        mc_bump_locked(mc);
                    }
                    pthread_mutex_unlock(&mc->mu);
                    mc_rx_clear(mc);
                    break;
                }
                for (struct cmsghdr *cm = CMSG_FIRSTHDR(&msg); cm; cm = CMSG_NXTHDR(&msg, cm)) {
                    if (cm->cmsg_level != SOL_SOCKET || cm->cmsg_type != SCM_RIGHTS)
                        continue;
                    size_t count = (cm->cmsg_len - CMSG_LEN(0)) / sizeof(int);
                    for (size_t i = 0; i < count; i++) {
                        int rfd = -1;
                        memcpy(&rfd, (char *)CMSG_DATA(cm) + i * sizeof(int), sizeof(int));
                        if (rfd >= 0)
                            mc_rx_push_fd(mc, rfd);
                    }
                }
                if (n == 0) {
                    pthread_mutex_lock(&mc->mu);
                    if (mc->sock == sock) {
                        mc->sock_eof = true;
                        mc_bump_locked(mc);
                    }
                    pthread_mutex_unlock(&mc->mu);
                    mc_rx_clear(mc);
                    break;
                }
                mc->rx_len += (size_t)n;

                size_t pos = 0;
                while (mc->rx_len - pos >= 8) {
                    uint32_t hdr[2];
                    memcpy(hdr, mc->rx_buf + pos, sizeof(hdr));
                    size_t size = hdr[1] >> 16;
                    if (size < 8 || size > mc->rx_len - pos)
                        break;
                    uint32_t obj_id = hdr[0];
                    uint16_t opcode = (uint16_t)(hdr[1] & 0xffffu);

                    pthread_mutex_lock(&mc->mu);
                    struct mc_live_obj *lo = mc_obj_get_locked(mc, obj_id);
                    int req_fd = (lo && mc_req_expects_fd(lo->kind, opcode))
                        ? mc_rx_pop_fd(mc) : -1;
                    mc_handle_message_locked(mc, obj_id, opcode,
                                             mc->rx_buf + pos + 8, size - 8, req_fd);
                    pthread_mutex_unlock(&mc->mu);
                    pos += size;
                }
                if (pos > 0) {
                    if (pos < mc->rx_len)
                        memmove(mc->rx_buf, mc->rx_buf + pos, mc->rx_len - pos);
                    mc->rx_len -= pos;
                }
            }
        }
    }

    mc_rx_clear(mc);
    free(mc->rx_buf);
    mc->rx_buf = NULL;
    free(mc->rx_fds);
    mc->rx_fds = NULL;
    free(pfds);
    return NULL;
}

static void mc_restore_env(const struct mc *mc)
{
    if (mc->saved_wayland_socket)
        setenv("WAYLAND_SOCKET", mc->saved_wayland_socket, 1);
    else
        unsetenv("WAYLAND_SOCKET");
    if (mc->saved_wayland_display)
        setenv("WAYLAND_DISPLAY", mc->saved_wayland_display, 1);
    else
        unsetenv("WAYLAND_DISPLAY");
}

struct mc *mc_start(const struct mc_config *cfg)
{
    struct mc *mc = calloc(1, sizeof(*mc));
    assert(mc);
    if (cfg)
        mc->cfg = *cfg;
    mc->sock = -1;
    mc->retired_sock = -1;
    mc->client_fd = -1;
    mc->wake_pipe[0] = mc->wake_pipe[1] = -1;
    mc->next_server_id = MC_SERVER_ID_BASE;
    mc->next_serial = 100;

    const char *ws = getenv("WAYLAND_SOCKET");
    const char *wd = getenv("WAYLAND_DISPLAY");
    if (ws)
        mc->saved_wayland_socket = strdup(ws);
    if (wd)
        mc->saved_wayland_display = strdup(wd);

    int fds[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) == 0);
    mc_tune_socket(fds[0]);
    mc_tune_socket(fds[1]);
    mc->client_fd = fds[0];
    mc->sock = fds[1];

    assert(pipe2(mc->wake_pipe, O_CLOEXEC | O_NONBLOCK) == 0);
    assert(pthread_mutex_init(&mc->mu, NULL) == 0);
    pthread_condattr_t cattr;
    assert(pthread_condattr_init(&cattr) == 0);
    assert(pthread_condattr_setclock(&cattr, CLOCK_MONOTONIC) == 0);
    assert(pthread_cond_init(&mc->cv, &cattr) == 0);
    pthread_condattr_destroy(&cattr);

    mc->xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    assert(mc->xkb_ctx);

    pthread_mutex_lock(&mc->mu);
    mc_obj_set_locked(mc, 1, MC_OBJ_DISPLAY, 1, 0, 0, -1);
    mc_populate_globals_locked(mc);
    pthread_mutex_unlock(&mc->mu);

    assert(pthread_create(&mc->thread, NULL, mc_thread_main, mc) == 0);
    mc->thread_started = true;
    return mc;
}

static void mc_free_connection_objs_locked(struct mc *mc)
{
    for (size_t i = 0; i < mc->client_cap; i++) {
        if (mc->client_objs[i].fd >= 0) {
            close(mc->client_objs[i].fd);
            mc->client_objs[i].fd = -1;
        }
        mc->client_objs[i].kind = MC_OBJ_NONE;
    }
    for (size_t i = 0; i < mc->server_cap; i++) {
        if (mc->server_objs[i].fd >= 0) {
            close(mc->server_objs[i].fd);
            mc->server_objs[i].fd = -1;
        }
        mc->server_objs[i].kind = MC_OBJ_NONE;
    }
    for (size_t i = 0; i < mc->nfeeds; i++) {
        close(mc->feeds[i].fd);
        free(mc->feeds[i].data);
    }
    mc->nfeeds = 0;
}

void mc_stop(struct mc *mc)
{
    if (!mc)
        return;
    if (mc->thread_started) {
        pthread_mutex_lock(&mc->mu);
        mc->stopping = true;
        pthread_cond_broadcast(&mc->cv);
        pthread_mutex_unlock(&mc->mu);
        mc_wake_thread(mc);
        pthread_join(mc->thread, NULL);
        mc->thread_started = false;
    }

    mc_free_connection_objs_locked(mc);
    free(mc->client_objs);
    free(mc->server_objs);
    free(mc->feeds);

    if (mc->sock >= 0)
        close(mc->sock);
    if (mc->retired_sock >= 0)
        close(mc->retired_sock);
    if (mc->client_fd >= 0 && !mc->client_fd_consumed)
        close(mc->client_fd);
    if (mc->wake_pipe[0] >= 0)
        close(mc->wake_pipe[0]);
    if (mc->wake_pipe[1] >= 0)
        close(mc->wake_pipe[1]);

    for (size_t i = 0; i < mc->nsurfaces; i++) {
        free(mc->surfaces[i].committed_buffers);
        free(mc->surfaces[i].commits);
        free(mc->surfaces[i].configure_serials);
        free(mc->surfaces[i].repositions);
        free(mc->surfaces[i].feedbacks);
    }
    free(mc->surfaces);

    for (size_t i = 0; i < mc->noffers; i++) {
        if (mc->offers[i].receive_fd >= 0)
            close(mc->offers[i].receive_fd);
        free(mc->offers[i].pending_feed_data);
    }
    free(mc->offers);

    for (size_t i = 0; i < mc->nsources; i++) {
        for (size_t j = 0; j < mc->sources[i].nmimes; j++)
            free(mc->sources[i].mimes[j]);
        free(mc->sources[i].mimes);
    }
    free(mc->sources);

    for (size_t i = 0; i < mc->nseats; i++) {
        if (mc->seats[i].last_keymap)
            xkb_keymap_unref(mc->seats[i].last_keymap);
    }
    free(mc->seats);

    free(mc->outputs);
    free(mc->globals);
    free(mc->positioners);
    free(mc->buffers);
    free(mc->tools);
    free(mc->reqs);

    if (mc->xkb_ctx)
        xkb_context_unref(mc->xkb_ctx);

    pthread_cond_destroy(&mc->cv);
    pthread_mutex_destroy(&mc->mu);

    mc_restore_env(mc);
    free(mc->saved_wayland_socket);
    free(mc->saved_wayland_display);
    free(mc);
}

int mc_client_fd(const struct mc *mc)
{
    return mc ? mc->client_fd : -1;
}

int mc_init_yasl(struct mc *mc, const struct yasl_options *opts)
{
    if (!mc || mc->client_fd < 0)
        return -EINVAL;
    char fd_str[32];
    snprintf(fd_str, sizeof(fd_str), "%d", mc->client_fd);
    setenv("WAYLAND_SOCKET", fd_str, 1);
    unsetenv("WAYLAND_DISPLAY");

    struct yasl_options local = opts ? *opts : (struct yasl_options){0};
    local.backend = YASL_BACKEND_WAYLAND;
    int rc = yasl_init(&local);

    mc_restore_env(mc);
    if (rc == 0 || fcntl(mc->client_fd, F_GETFD) < 0) {
        mc->client_fd = -1;
        mc->client_fd_consumed = true;
    }
    return rc;
}

void mc_disconnect(struct mc *mc)
{
    if (!mc)
        return;
    pthread_mutex_lock(&mc->mu);
    mc_retire_sock_locked(mc);
    mc->sock_eof = true;
    mc_bump_locked(mc);
    pthread_mutex_unlock(&mc->mu);
    mc_wake_thread(mc);
}

int mc_prepare_reconnect(struct mc *mc)
{
    if (!mc)
        return -1;
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) != 0)
        return -1;
    mc_tune_socket(fds[0]);
    mc_tune_socket(fds[1]);

    pthread_mutex_lock(&mc->mu);
    mc_retire_sock_locked(mc);
    if (mc->client_fd >= 0 && !mc->client_fd_consumed)
        close(mc->client_fd);
    mc_free_connection_objs_locked(mc);
    mc_obj_set_locked(mc, 1, MC_OBJ_DISPLAY, 1, 0, 0, -1);

    mc->registry_id = 0;
    mc->wm_base_id = 0;
    mc->presentation_id = 0;
    for (size_t i = 0; i < mc->nglobals; i++) {
        mc->globals[i].bound_id = 0;
        mc->globals[i].destroy_count = 0;
    }
    for (size_t i = 0; i < mc->noutputs; i++) {
        mc->outputs[i].bound_id = 0;
        mc->outputs[i].bound_version = 0;
        mc->outputs[i].xdg_output_id = 0;
    }
    mc->nbuffers = 0;
    for (size_t i = 0; i < mc->nseats; i++) {
        uint32_t gname = mc->seats[i].info.global_name;
        mc->seats[i].info = (struct mc_seat_info){.global_name = gname};
        mc->seats[i].bound_version = 0;
    }

    mc->sock = fds[1];
    mc->client_fd = fds[0];
    mc->client_fd_consumed = false;
    mc->sock_eof = false;

    char fd_str[32];
    snprintf(fd_str, sizeof(fd_str), "%d", fds[0]);
    setenv("WAYLAND_SOCKET", fd_str, 1);
    unsetenv("WAYLAND_DISPLAY");

    mc_bump_locked(mc);
    pthread_mutex_unlock(&mc->mu);
    mc_wake_thread(mc);
    return fds[0];
}

uint32_t mc_surface_id(const yasl_surface *surface)
{
    struct yasl_native nat = {0};
    if (!surface || yasl_surface_get_native(surface, &nat) != 0 || !nat.wl_surface)
        return 0;
    return wl_proxy_get_id((struct wl_proxy *)nat.wl_surface);
}

void mc_display_flush(const yasl_surface *surface)
{
    struct yasl_native nat = {0};
    if (surface && yasl_surface_get_native(surface, &nat) == 0 && nat.wl_display)
        (void)wl_display_flush(nat.wl_display);
}

int mc_display_roundtrip(const yasl_surface *surface)
{
    struct yasl_native nat = {0};
    if (!surface || yasl_surface_get_native(surface, &nat) != 0 || !nat.wl_display)
        return -1;
    return wl_display_roundtrip(nat.wl_display) >= 0 ? 0 : -1;
}

uint32_t mc_next_serial(struct mc *mc)
{
    if (!mc)
        return 0;
    pthread_mutex_lock(&mc->mu);
    uint32_t s = ++mc->next_serial;
    pthread_mutex_unlock(&mc->mu);
    return s;
}

uint64_t mc_req_seq(struct mc *mc)
{
    if (!mc)
        return 0;
    pthread_mutex_lock(&mc->mu);
    uint64_t n = mc->nreqs;
    pthread_mutex_unlock(&mc->mu);
    return n;
}

size_t mc_count_requests(struct mc *mc, uint32_t obj_id, uint16_t opcode, uint64_t after_seq)
{
    if (!mc)
        return 0;
    pthread_mutex_lock(&mc->mu);
    size_t count = 0;
    for (size_t i = (size_t)after_seq; i < mc->nreqs; i++) {
        if (mc->reqs[i].obj_id == obj_id && mc->reqs[i].opcode == opcode)
            count++;
    }
    pthread_mutex_unlock(&mc->mu);
    return count;
}

size_t mc_count_kind_requests(struct mc *mc, enum mc_obj_kind kind, uint16_t opcode,
                              uint64_t after_seq)
{
    if (!mc)
        return 0;
    pthread_mutex_lock(&mc->mu);
    size_t count = 0;
    for (size_t i = (size_t)after_seq; i < mc->nreqs; i++) {
        if (mc->reqs[i].kind == kind && mc->reqs[i].opcode == opcode)
            count++;
    }
    pthread_mutex_unlock(&mc->mu);
    return count;
}

bool mc_get_request(struct mc *mc, uint64_t seq, struct mc_req_view *out)
{
    if (!mc || seq == 0 || !out)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = seq <= mc->nreqs;
    if (ok)
        *out = mc->reqs[seq - 1];
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_wait_request(struct mc *mc, enum mc_obj_kind kind, uint16_t opcode,
                     uint64_t after_seq, int timeout_ms, struct mc_req_view *out)
{
    if (!mc)
        return false;
    struct timespec dl = mc_deadline_ts(timeout_ms);
    pthread_mutex_lock(&mc->mu);
    for (;;) {
        for (size_t i = (size_t)after_seq; i < mc->nreqs; i++) {
            if (mc->reqs[i].kind == kind && mc->reqs[i].opcode == opcode) {
                if (out)
                    *out = mc->reqs[i];
                pthread_mutex_unlock(&mc->mu);
                return true;
            }
        }
        if (mc->stopping || pthread_cond_timedwait(&mc->cv, &mc->mu, &dl) == ETIMEDOUT) {
            pthread_mutex_unlock(&mc->mu);
            return false;
        }
    }
}

bool mc_wait_obj_request(struct mc *mc, uint32_t obj_id, uint16_t opcode,
                         uint64_t after_seq, int timeout_ms, struct mc_req_view *out)
{
    if (!mc)
        return false;
    struct timespec dl = mc_deadline_ts(timeout_ms);
    pthread_mutex_lock(&mc->mu);
    for (;;) {
        for (size_t i = (size_t)after_seq; i < mc->nreqs; i++) {
            if (mc->reqs[i].obj_id == obj_id && mc->reqs[i].opcode == opcode) {
                if (out)
                    *out = mc->reqs[i];
                pthread_mutex_unlock(&mc->mu);
                return true;
            }
        }
        if (mc->stopping || pthread_cond_timedwait(&mc->cv, &mc->mu, &dl) == ETIMEDOUT) {
            pthread_mutex_unlock(&mc->mu);
            return false;
        }
    }
}

bool mc_wait_until(struct mc *mc, bool (*pred)(struct mc *mc, void *ud), void *ud,
                   int timeout_ms)
{
    if (!mc || !pred)
        return false;
    struct timespec dl = mc_deadline_ts(timeout_ms);
    for (;;) {
        pthread_mutex_lock(&mc->mu);
        uint64_t gen = mc->state_gen;
        pthread_mutex_unlock(&mc->mu);

        if (pred(mc, ud))
            return true;

        pthread_mutex_lock(&mc->mu);
        while (mc->state_gen == gen && !mc->stopping) {
            if (pthread_cond_timedwait(&mc->cv, &mc->mu, &dl) == ETIMEDOUT) {
                pthread_mutex_unlock(&mc->mu);
                return pred(mc, ud);
            }
        }
        bool stopped = mc->stopping;
        pthread_mutex_unlock(&mc->mu);
        if (stopped)
            return pred(mc, ud);
    }
}

bool mc_get_surface(struct mc *mc, uint32_t surface_id, struct mc_surface_info *out)
{
    if (!mc || !surface_id || !out)
        return false;
    pthread_mutex_lock(&mc->mu);
    struct mc_surface *s = mc_find_surface_locked(mc, surface_id);
    if (s)
        *out = s->info;
    pthread_mutex_unlock(&mc->mu);
    return s != NULL;
}

bool mc_wait_toplevel(struct mc *mc, size_t index, int timeout_ms, struct mc_surface_info *out)
{
    if (!mc)
        return false;
    struct timespec dl = mc_deadline_ts(timeout_ms);
    pthread_mutex_lock(&mc->mu);
    for (;;) {
        size_t seen = 0;
        for (size_t i = 0; i < mc->nsurfaces; i++) {
            if (mc->surfaces[i].info.toplevel_id != 0) {
                if (seen == index) {
                    if (out)
                        *out = mc->surfaces[i].info;
                    pthread_mutex_unlock(&mc->mu);
                    return true;
                }
                seen++;
            }
        }
        if (mc->stopping || pthread_cond_timedwait(&mc->cv, &mc->mu, &dl) == ETIMEDOUT) {
            pthread_mutex_unlock(&mc->mu);
            return false;
        }
    }
}

bool mc_wait_popup(struct mc *mc, size_t index, int timeout_ms, struct mc_surface_info *out)
{
    if (!mc)
        return false;
    struct timespec dl = mc_deadline_ts(timeout_ms);
    pthread_mutex_lock(&mc->mu);
    for (;;) {
        size_t seen = 0;
        for (size_t i = 0; i < mc->nsurfaces; i++) {
            if (mc->surfaces[i].info.popup_id != 0) {
                if (seen == index) {
                    if (out)
                        *out = mc->surfaces[i].info;
                    pthread_mutex_unlock(&mc->mu);
                    return true;
                }
                seen++;
            }
        }
        if (mc->stopping || pthread_cond_timedwait(&mc->cv, &mc->mu, &dl) == ETIMEDOUT) {
            pthread_mutex_unlock(&mc->mu);
            return false;
        }
    }
}

bool mc_popup_get_reposition(struct mc *mc, uint32_t popup_id, size_t index,
                             uint32_t *token_out, struct mc_positioner_state *pos_out)
{
    if (!mc || !popup_id)
        return false;
    pthread_mutex_lock(&mc->mu);
    struct mc_surface *s = mc_find_surface_by_popup_locked(mc, popup_id);
    bool ok = s && index < s->n_repositions;
    if (ok) {
        if (token_out)
            *token_out = s->repositions[index].token;
        if (pos_out)
            *pos_out = s->repositions[index].pos;
    }
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

uint32_t mc_surface_buffer_at(struct mc *mc, uint32_t surface_id, size_t commit_index)
{
    if (!mc || !surface_id)
        return 0;
    pthread_mutex_lock(&mc->mu);
    struct mc_surface *s = mc_find_surface_locked(mc, surface_id);
    uint32_t buf = (s && commit_index < s->n_committed_buffers)
        ? s->committed_buffers[commit_index] : 0;
    pthread_mutex_unlock(&mc->mu);
    return buf;
}

bool mc_surface_commit_at(struct mc *mc, uint32_t surface_id, size_t commit_index,
                          struct mc_commit_info *out)
{
    if (!mc || !surface_id || !out)
        return false;
    pthread_mutex_lock(&mc->mu);
    struct mc_surface *s = mc_find_surface_locked(mc, surface_id);
    bool ok = s && commit_index < s->n_commits;
    if (ok)
        *out = s->commits[commit_index];
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

uint32_t mc_protocol_errors(struct mc *mc)
{
    if (!mc)
        return 0;
    pthread_mutex_lock(&mc->mu);
    uint32_t n = mc->protocol_errors;
    pthread_mutex_unlock(&mc->mu);
    return n;
}

uint32_t mc_surface_feedback_at(struct mc *mc, uint32_t surface_id, size_t commit_index)
{
    if (!mc || !surface_id)
        return 0;
    pthread_mutex_lock(&mc->mu);
    struct mc_surface *s = mc_find_surface_locked(mc, surface_id);
    uint32_t fb = 0;
    for (size_t i = 0; s && i < s->n_feedbacks && !fb; i++)
        if (s->feedbacks[i].commit_index == commit_index)
            fb = s->feedbacks[i].fb_id;
    pthread_mutex_unlock(&mc->mu);
    return fb;
}

uint32_t mc_presentation_version(struct mc *mc)
{
    if (!mc)
        return 0;
    pthread_mutex_lock(&mc->mu);
    struct mc_live_obj *obj = mc->presentation_id ? mc_obj_get_locked(mc, mc->presentation_id) : NULL;
    uint32_t version = obj ? obj->version : 0;
    pthread_mutex_unlock(&mc->mu);
    return version;
}

bool mc_get_buffer_size(struct mc *mc, uint32_t buffer_id,
                        int32_t *width_out, int32_t *height_out)
{
    if (!mc || !buffer_id)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool found = false;
    for (size_t i = mc->nbuffers; i > 0; i--) {
        if (mc->buffers[i - 1].buffer_id == buffer_id) {
            if (width_out)
                *width_out = mc->buffers[i - 1].width;
            if (height_out)
                *height_out = mc->buffers[i - 1].height;
            found = true;
            break;
        }
    }
    pthread_mutex_unlock(&mc->mu);
    return found;
}

bool mc_get_buffer_format(struct mc *mc, uint32_t buffer_id, uint32_t *format_out)
{
    if (!mc || !buffer_id)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool found = false;
    for (size_t i = mc->nbuffers; i > 0; i--) {
        if (mc->buffers[i - 1].buffer_id == buffer_id) {
            if (format_out)
                *format_out = mc->buffers[i - 1].format;
            found = true;
            break;
        }
    }
    pthread_mutex_unlock(&mc->mu);
    return found;
}

bool mc_get_seat(struct mc *mc, size_t seat_idx, struct mc_seat_info *out)
{
    if (!mc || !out)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = seat_idx < mc->nseats;
    if (ok)
        *out = mc->seats[seat_idx].info;
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

static bool mc_seat_matches_mask(const struct mc_seat_info *si, unsigned mask)
{
    if ((mask & MC_SEAT_HAS_SEAT) && !si->seat_id) return false;
    if ((mask & MC_SEAT_HAS_POINTER) && !si->pointer_id) return false;
    if ((mask & MC_SEAT_HAS_KEYBOARD) && !si->keyboard_id) return false;
    if ((mask & MC_SEAT_HAS_TOUCH) && !si->touch_id) return false;
    if ((mask & MC_SEAT_HAS_DATA_DEVICE) && !si->data_device_id) return false;
    if ((mask & MC_SEAT_HAS_PRIMARY_DEVICE) && !si->primary_device_id) return false;
    if ((mask & MC_SEAT_HAS_TEXT_INPUT) && !si->text_input_id) return false;
    if ((mask & MC_SEAT_HAS_TABLET_SEAT) && !si->tablet_seat_id) return false;
    if ((mask & MC_SEAT_HAS_REL_POINTER) && !si->rel_pointer_id) return false;
    if ((mask & MC_SEAT_HAS_CURSOR_SHAPE) && !si->pointer_shape_dev_id) return false;
    return true;
}

bool mc_wait_seat(struct mc *mc, size_t seat_idx, unsigned obj_mask, int timeout_ms,
                  struct mc_seat_info *out)
{
    if (!mc)
        return false;
    struct timespec dl = mc_deadline_ts(timeout_ms);
    pthread_mutex_lock(&mc->mu);
    for (;;) {
        if (seat_idx < mc->nseats && mc_seat_matches_mask(&mc->seats[seat_idx].info, obj_mask)) {
            if (out)
                *out = mc->seats[seat_idx].info;
            pthread_mutex_unlock(&mc->mu);
            return true;
        }
        if (mc->stopping || pthread_cond_timedwait(&mc->cv, &mc->mu, &dl) == ETIMEDOUT) {
            pthread_mutex_unlock(&mc->mu);
            return false;
        }
    }
}

bool mc_get_tool(struct mc *mc, uint32_t tool_id, struct mc_tool_info *out)
{
    if (!mc || !tool_id || !out)
        return false;
    pthread_mutex_lock(&mc->mu);
    struct mc_tool_info *ti = mc_find_tool_locked(mc, tool_id);
    if (ti)
        *out = *ti;
    pthread_mutex_unlock(&mc->mu);
    return ti != NULL;
}

bool mc_get_offer(struct mc *mc, uint32_t offer_id, struct mc_offer_info *out)
{
    if (!mc || !offer_id || !out)
        return false;
    pthread_mutex_lock(&mc->mu);
    struct mc_offer *o = mc_find_offer_locked(mc, offer_id);
    if (o)
        *out = o->info;
    pthread_mutex_unlock(&mc->mu);
    return o != NULL;
}

bool mc_wait_offer_receive(struct mc *mc, uint32_t offer_id, int timeout_ms,
                           struct mc_offer_info *out)
{
    if (!mc || !offer_id)
        return false;
    struct timespec dl = mc_deadline_ts(timeout_ms);
    pthread_mutex_lock(&mc->mu);
    for (;;) {
        struct mc_offer *o = mc_find_offer_locked(mc, offer_id);
        if (o && o->info.receive_called) {
            if (out)
                *out = o->info;
            pthread_mutex_unlock(&mc->mu);
            return true;
        }
        if (mc->stopping || pthread_cond_timedwait(&mc->cv, &mc->mu, &dl) == ETIMEDOUT) {
            pthread_mutex_unlock(&mc->mu);
            return false;
        }
    }
}

int mc_take_offer_receive_fd(struct mc *mc, uint32_t offer_id)
{
    if (!mc || !offer_id)
        return -1;
    pthread_mutex_lock(&mc->mu);
    struct mc_offer *o = mc_find_offer_locked(mc, offer_id);
    int fd = -1;
    if (o && o->receive_fd >= 0) {
        fd = o->receive_fd;
        o->receive_fd = -1;
        o->info.has_receive_fd = false;
    }
    pthread_mutex_unlock(&mc->mu);
    return fd;
}

bool mc_offer_feed(struct mc *mc, uint32_t offer_id, const void *data, size_t len)
{
    if (!mc || !offer_id || (len > 0 && !data))
        return false;
    uint8_t *copy = NULL;
    if (len > 0) {
        copy = malloc(len);
        if (!copy)
            return false;
        memcpy(copy, data, len);
    }
    pthread_mutex_lock(&mc->mu);
    struct mc_offer *o = mc_find_offer_locked(mc, offer_id);
    if (!o) {
        pthread_mutex_unlock(&mc->mu);
        free(copy);
        return false;
    }
    bool ok = true;
    if (o->receive_fd >= 0) {
        int fd = o->receive_fd;
        o->receive_fd = -1;
        o->info.has_receive_fd = false;
        ok = mc_queue_feed_locked(mc, fd, copy, len);
    } else {
        free(o->pending_feed_data);
        o->pending_feed_data = copy;
        o->pending_feed_len = len;
        o->has_pending_feed = true;
    }
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_feed_fd(struct mc *mc, int fd, const void *data, size_t len)
{
    if (!mc || fd < 0 || (len > 0 && !data))
        return false;
    uint8_t *copy = NULL;
    if (len > 0) {
        copy = malloc(len);
        if (!copy) {
            close(fd);
            return false;
        }
        memcpy(copy, data, len);
    }
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_queue_feed_locked(mc, fd, copy, len);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_source_has_mime(struct mc *mc, uint32_t source_id, const char *mime)
{
    if (!mc || !source_id || !mime)
        return false;
    pthread_mutex_lock(&mc->mu);
    struct mc_source *src = mc_find_source_locked(mc, source_id);
    bool found = false;
    if (src) {
        for (size_t i = 0; i < src->nmimes; i++) {
            if (strcmp(src->mimes[i], mime) == 0) {
                found = true;
                break;
            }
        }
    }
    pthread_mutex_unlock(&mc->mu);
    return found;
}

uint32_t mc_last_pong_serial(struct mc *mc)
{
    if (!mc)
        return 0;
    pthread_mutex_lock(&mc->mu);
    uint32_t s = mc->last_pong_serial;
    pthread_mutex_unlock(&mc->mu);
    return s;
}

uint32_t mc_output_id(struct mc *mc, size_t output_idx)
{
    if (!mc)
        return 0;
    pthread_mutex_lock(&mc->mu);
    uint32_t id = output_idx < mc->noutputs ? mc->outputs[output_idx].bound_id : 0;
    pthread_mutex_unlock(&mc->mu);
    return id;
}

uint32_t mc_xdg_output_id(struct mc *mc, size_t output_idx)
{
    if (!mc)
        return 0;
    pthread_mutex_lock(&mc->mu);
    uint32_t id = output_idx < mc->noutputs ? mc->outputs[output_idx].xdg_output_id : 0;
    pthread_mutex_unlock(&mc->mu);
    return id;
}

bool mc_wait_xdg_output(struct mc *mc, size_t output_idx, int timeout_ms)
{
    if (!mc)
        return false;
    struct timespec dl = mc_deadline_ts(timeout_ms);
    pthread_mutex_lock(&mc->mu);
    for (;;) {
        if (output_idx < mc->noutputs && mc->outputs[output_idx].xdg_output_id != 0) {
            pthread_mutex_unlock(&mc->mu);
            return true;
        }
        if (mc->stopping || pthread_cond_timedwait(&mc->cv, &mc->mu, &dl) == ETIMEDOUT) {
            pthread_mutex_unlock(&mc->mu);
            return false;
        }
    }
}

uint32_t mc_output_global_name(struct mc *mc, size_t output_idx)
{
    if (!mc)
        return 0;
    pthread_mutex_lock(&mc->mu);
    uint32_t name = output_idx < mc->noutputs ? mc->outputs[output_idx].global_name : 0;
    pthread_mutex_unlock(&mc->mu);
    return name;
}

uint32_t mc_seat_global_name(struct mc *mc, size_t seat_idx)
{
    if (!mc)
        return 0;
    pthread_mutex_lock(&mc->mu);
    uint32_t name = seat_idx < mc->nseats ? mc->seats[seat_idx].info.global_name : 0;
    pthread_mutex_unlock(&mc->mu);
    return name;
}

uint32_t mc_global_name(struct mc *mc, enum mc_obj_kind kind)
{
    if (!mc || kind == MC_OBJ_NONE)
        return 0;
    pthread_mutex_lock(&mc->mu);
    uint32_t name = 0;
    for (size_t i = 0; i < mc->nglobals; i++) {
        if (mc->globals[i].kind == kind) {
            name = mc->globals[i].name;
            break;
        }
    }
    pthread_mutex_unlock(&mc->mu);
    return name;
}

uint32_t mc_global_destroy_count(struct mc *mc, uint32_t global_name)
{
    if (!mc || !global_name)
        return 0;
    pthread_mutex_lock(&mc->mu);
    uint32_t count = 0;
    for (size_t i = 0; i < mc->nglobals; i++) {
        if (mc->globals[i].name == global_name) {
            count = mc->globals[i].destroy_count;
            break;
        }
    }
    pthread_mutex_unlock(&mc->mu);
    return count;
}

uint32_t mc_add_global(struct mc *mc, const char *interface, uint32_t version)
{
    if (!mc || !interface)
        return 0;
    enum mc_obj_kind kind = strcmp(interface, "wp_presentation") == 0
        ? MC_OBJ_PRESENTATION : MC_OBJ_UNKNOWN_GLOBAL;
    pthread_mutex_lock(&mc->mu);
    uint32_t name = mc_append_global_locked(mc, interface, version ? version : 1, kind, 0);
    mc_send_global_event_locked(mc, &mc->globals[mc->nglobals - 1]);
    mc_bump_locked(mc);
    pthread_mutex_unlock(&mc->mu);
    return name;
}

uint32_t mc_add_output(struct mc *mc, const struct mc_output_config *cfg, size_t *out_idx)
{
    if (!mc)
        return 0;
    pthread_mutex_lock(&mc->mu);
    if (mc->noutputs == mc->cap_outputs) {
        size_t cap = mc->cap_outputs ? mc->cap_outputs * 2 : 8;
        struct mc_output *arr = realloc(mc->outputs, cap * sizeof(*arr));
        assert(arr);
        mc->outputs = arr;
        mc->cap_outputs = cap;
    }
    size_t oidx = mc->noutputs++;
    uint32_t out_ver = mc->cfg.output_version ? mc->cfg.output_version : 4;
    uint32_t name = mc_append_global_locked(mc, "wl_output", out_ver, MC_OBJ_OUTPUT, oidx);
    mc_init_output_rec(&mc->outputs[oidx], cfg, oidx, name);
    mc_send_global_event_locked(mc, &mc->globals[mc->nglobals - 1]);
    mc_bump_locked(mc);
    pthread_mutex_unlock(&mc->mu);
    if (out_idx)
        *out_idx = oidx;
    return name;
}

bool mc_send_global_remove(struct mc *mc, uint32_t global_name)
{
    if (!mc || !global_name)
        return false;
    pthread_mutex_lock(&mc->mu);
    for (size_t i = 0; i < mc->nglobals; i++) {
        if (mc->globals[i].name == global_name) {
            mc->globals[i].removed = true;
            if (mc->globals[i].kind == MC_OBJ_OUTPUT && mc->globals[i].aux_idx < mc->noutputs)
                mc->outputs[mc->globals[i].aux_idx].removed = true;
            if (mc->globals[i].kind == MC_OBJ_SEAT && mc->globals[i].aux_idx < mc->nseats)
                mc->seats[mc->globals[i].aux_idx].removed = true;
            break;
        }
    }
    bool ok = false;
    if (mc->registry_id) {
        uint8_t args[4];
        wire_put_u32(args, global_name);
        ok = mc_send_raw_locked(mc, mc->registry_id, EV_REGISTRY_GLOBAL_REMOVE,
                                args, sizeof(args), -1);
    }
    mc_bump_locked(mc);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_remove_output(struct mc *mc, size_t output_idx)
{
    uint32_t name = mc_output_global_name(mc, output_idx);
    return name ? mc_send_global_remove(mc, name) : false;
}

bool mc_remove_seat(struct mc *mc, size_t seat_idx)
{
    uint32_t name = mc_seat_global_name(mc, seat_idx);
    return name ? mc_send_global_remove(mc, name) : false;
}

bool mc_send_output_geometry(struct mc *mc, size_t output_idx, int32_t x, int32_t y,
                             int32_t phys_w, int32_t phys_h, int32_t subpixel,
                             const char *make, const char *model, int32_t transform)
{
    if (!mc)
        return false;
    const char *mk = make ? make : "Mock";
    const char *md = model ? model : "Display";
    size_t need = 24 + 4 + wire_pad4(strlen(mk) + 1) + 4 + wire_pad4(strlen(md) + 1);
    uint8_t stack[256];
    uint8_t *buf = need <= sizeof(stack) ? stack : malloc(need);
    if (!buf)
        return false;
    size_t off = 0;
    wire_write_i32(buf + off, x); off += 4;
    wire_write_i32(buf + off, y); off += 4;
    wire_write_i32(buf + off, phys_w); off += 4;
    wire_write_i32(buf + off, phys_h); off += 4;
    wire_write_i32(buf + off, subpixel); off += 4;
    off += wire_put_string(buf + off, mk);
    off += wire_put_string(buf + off, md);
    wire_write_i32(buf + off, transform); off += 4;

    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (output_idx < mc->noutputs && mc->outputs[output_idx].bound_id)
        ok = mc_send_raw_locked(mc, mc->outputs[output_idx].bound_id, EV_OUTPUT_GEOMETRY, buf, off, -1);
    pthread_mutex_unlock(&mc->mu);
    if (buf != stack)
        free(buf);
    return ok;
}

bool mc_send_output_mode(struct mc *mc, size_t output_idx, uint32_t flags,
                         int32_t width, int32_t height, int32_t refresh_mhz)
{
    if (!mc)
        return false;
    uint8_t args[16];
    wire_put_u32(args + 0, flags);
    wire_write_i32(args + 4, width);
    wire_write_i32(args + 8, height);
    wire_write_i32(args + 12, refresh_mhz);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (output_idx < mc->noutputs && mc->outputs[output_idx].bound_id)
        ok = mc_send_raw_locked(mc, mc->outputs[output_idx].bound_id, EV_OUTPUT_MODE,
                                args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_output_scale(struct mc *mc, size_t output_idx, int32_t factor)
{
    if (!mc)
        return false;
    uint8_t args[4];
    wire_write_i32(args, factor);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (output_idx < mc->noutputs && mc->outputs[output_idx].bound_id)
        ok = mc_send_raw_locked(mc, mc->outputs[output_idx].bound_id, EV_OUTPUT_SCALE,
                                args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_output_name(struct mc *mc, size_t output_idx, const char *name)
{
    if (!mc || !name)
        return false;
    size_t need = 4 + wire_pad4(strlen(name) + 1);
    uint8_t stack[128];
    uint8_t *buf = need <= sizeof(stack) ? stack : malloc(need);
    if (!buf)
        return false;
    size_t len = wire_put_string(buf, name);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (output_idx < mc->noutputs && mc->outputs[output_idx].bound_id)
        ok = mc_send_raw_locked(mc, mc->outputs[output_idx].bound_id, EV_OUTPUT_NAME, buf, len, -1);
    pthread_mutex_unlock(&mc->mu);
    if (buf != stack)
        free(buf);
    return ok;
}

bool mc_send_output_description(struct mc *mc, size_t output_idx, const char *desc)
{
    if (!mc || !desc)
        return false;
    size_t need = 4 + wire_pad4(strlen(desc) + 1);
    uint8_t stack[128];
    uint8_t *buf = need <= sizeof(stack) ? stack : malloc(need);
    if (!buf)
        return false;
    size_t len = wire_put_string(buf, desc);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (output_idx < mc->noutputs && mc->outputs[output_idx].bound_id)
        ok = mc_send_raw_locked(mc, mc->outputs[output_idx].bound_id, EV_OUTPUT_DESCRIPTION, buf, len, -1);
    pthread_mutex_unlock(&mc->mu);
    if (buf != stack)
        free(buf);
    return ok;
}

bool mc_send_output_done(struct mc *mc, size_t output_idx)
{
    if (!mc)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (output_idx < mc->noutputs && mc->outputs[output_idx].bound_id)
        ok = mc_send_raw_locked(mc, mc->outputs[output_idx].bound_id, EV_OUTPUT_DONE, NULL, 0, -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_xdg_output_logical_position(struct mc *mc, size_t output_idx,
                                         int32_t x, int32_t y)
{
    if (!mc)
        return false;
    uint8_t args[8];
    wire_write_i32(args + 0, x);
    wire_write_i32(args + 4, y);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (output_idx < mc->noutputs && mc->outputs[output_idx].xdg_output_id)
        ok = mc_send_raw_locked(mc, mc->outputs[output_idx].xdg_output_id,
                                EV_XDG_OUTPUT_LOGICAL_POSITION, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_xdg_output_logical_size(struct mc *mc, size_t output_idx,
                                     int32_t width, int32_t height)
{
    if (!mc)
        return false;
    uint8_t args[8];
    wire_write_i32(args + 0, width);
    wire_write_i32(args + 4, height);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (output_idx < mc->noutputs && mc->outputs[output_idx].xdg_output_id)
        ok = mc_send_raw_locked(mc, mc->outputs[output_idx].xdg_output_id,
                                EV_XDG_OUTPUT_LOGICAL_SIZE, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_xdg_output_done(struct mc *mc, size_t output_idx)
{
    if (!mc)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (output_idx < mc->noutputs && mc->outputs[output_idx].xdg_output_id)
        ok = mc_send_raw_locked(mc, mc->outputs[output_idx].xdg_output_id,
                                EV_XDG_OUTPUT_DONE, NULL, 0, -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_xdg_output_name(struct mc *mc, size_t output_idx, const char *name)
{
    if (!mc || !name)
        return false;
    size_t need = 4 + wire_pad4(strlen(name) + 1);
    uint8_t stack[128];
    uint8_t *buf = need <= sizeof(stack) ? stack : malloc(need);
    if (!buf)
        return false;
    size_t len = wire_put_string(buf, name);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (output_idx < mc->noutputs && mc->outputs[output_idx].xdg_output_id)
        ok = mc_send_raw_locked(mc, mc->outputs[output_idx].xdg_output_id,
                                EV_XDG_OUTPUT_NAME, buf, len, -1);
    pthread_mutex_unlock(&mc->mu);
    if (buf != stack)
        free(buf);
    return ok;
}

bool mc_send_xdg_output_description(struct mc *mc, size_t output_idx, const char *desc)
{
    if (!mc || !desc)
        return false;
    size_t need = 4 + wire_pad4(strlen(desc) + 1);
    uint8_t stack[128];
    uint8_t *buf = need <= sizeof(stack) ? stack : malloc(need);
    if (!buf)
        return false;
    size_t len = wire_put_string(buf, desc);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (output_idx < mc->noutputs && mc->outputs[output_idx].xdg_output_id)
        ok = mc_send_raw_locked(mc, mc->outputs[output_idx].xdg_output_id,
                                EV_XDG_OUTPUT_DESCRIPTION, buf, len, -1);
    pthread_mutex_unlock(&mc->mu);
    if (buf != stack)
        free(buf);
    return ok;
}

bool mc_send_xdg_surface_configure(struct mc *mc, uint32_t xdg_surface_id, uint32_t serial)
{
    if (!mc || !xdg_surface_id)
        return false;
    pthread_mutex_lock(&mc->mu);
    struct mc_surface *s = NULL;
    for (size_t i = mc->nsurfaces; i > 0 && !s; i--)
        if (mc->surfaces[i - 1].info.xdg_surface_id == xdg_surface_id)
            s = &mc->surfaces[i - 1];
    bool ok;
    if (s) {
        ok = mc_send_xdg_configure_locked(mc, s, serial);
    } else {
        uint8_t args[4];
        wire_put_u32(args, serial);
        ok = mc_send_raw_locked(mc, xdg_surface_id, EV_XDG_SURFACE_CONFIGURE, args, sizeof(args),
                                -1);
    }
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_toplevel_configure(struct mc *mc, uint32_t toplevel_id, int32_t w, int32_t h,
                                const uint32_t *states, size_t nstates, uint32_t serial)
{
    if (!mc || !toplevel_id)
        return false;
    size_t arr_bytes = nstates * sizeof(uint32_t);
    size_t need = 8 + 4 + wire_pad4(arr_bytes);
    uint8_t stack[128];
    uint8_t *buf = need <= sizeof(stack) ? stack : malloc(need);
    if (!buf)
        return false;
    wire_write_i32(buf + 0, w);
    wire_write_i32(buf + 4, h);
    size_t off = 8 + wire_put_array(buf + 8, states, arr_bytes);

    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, toplevel_id, EV_XDG_TOPLEVEL_CONFIGURE, buf, off, -1);
    if (ok && serial != 0) {
        struct mc_surface *s = mc_find_surface_by_toplevel_locked(mc, toplevel_id);
        if (s && s->info.xdg_surface_id) {
            ok = mc_send_xdg_configure_locked(mc, s, serial);
            if (ok)
                s->info.configured = true;
        }
    }
    pthread_mutex_unlock(&mc->mu);
    if (buf != stack)
        free(buf);
    return ok;
}

bool mc_send_toplevel_close(struct mc *mc, uint32_t toplevel_id)
{
    if (!mc || !toplevel_id)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, toplevel_id, EV_XDG_TOPLEVEL_CLOSE, NULL, 0, -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_popup_configure(struct mc *mc, uint32_t popup_id, int32_t x, int32_t y,
                             int32_t w, int32_t h, uint32_t serial)
{
    if (!mc || !popup_id)
        return false;
    uint8_t args[16];
    wire_write_i32(args + 0, x);
    wire_write_i32(args + 4, y);
    wire_write_i32(args + 8, w);
    wire_write_i32(args + 12, h);

    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, popup_id, EV_XDG_POPUP_CONFIGURE, args, sizeof(args), -1);
    if (ok && serial != 0) {
        struct mc_surface *s = mc_find_surface_by_popup_locked(mc, popup_id);
        if (s && s->info.xdg_surface_id) {
            ok = mc_send_xdg_configure_locked(mc, s, serial);
            if (ok)
                s->info.configured = true;
        }
    }
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_popup_repositioned(struct mc *mc, uint32_t popup_id, uint32_t token)
{
    if (!mc || !popup_id)
        return false;
    uint8_t args[4];
    wire_put_u32(args, token);
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, popup_id, EV_XDG_POPUP_REPOSITIONED, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_popup_done(struct mc *mc, uint32_t popup_id)
{
    if (!mc || !popup_id)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, popup_id, EV_XDG_POPUP_POPUP_DONE, NULL, 0, -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_surface_enter(struct mc *mc, uint32_t surface_id, size_t output_idx)
{
    if (!mc || !surface_id)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (output_idx < mc->noutputs && mc->outputs[output_idx].bound_id) {
        uint8_t args[4];
        wire_put_u32(args, mc->outputs[output_idx].bound_id);
        ok = mc_send_raw_locked(mc, surface_id, EV_SURFACE_ENTER, args, sizeof(args), -1);
    }
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_surface_leave(struct mc *mc, uint32_t surface_id, size_t output_idx)
{
    if (!mc || !surface_id)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (output_idx < mc->noutputs && mc->outputs[output_idx].bound_id) {
        uint8_t args[4];
        wire_put_u32(args, mc->outputs[output_idx].bound_id);
        ok = mc_send_raw_locked(mc, surface_id, EV_SURFACE_LEAVE, args, sizeof(args), -1);
    }
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_surface_preferred_scale(struct mc *mc, uint32_t surface_id, int32_t factor)
{
    if (!mc || !surface_id)
        return false;
    uint8_t args[4];
    wire_write_i32(args, factor);
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, surface_id, EV_SURFACE_PREFERRED_BUFFER_SCALE,
                                 args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_fractional_scale(struct mc *mc, uint32_t frac_scale_id, uint32_t scale_120)
{
    if (!mc || !frac_scale_id)
        return false;
    uint8_t args[4];
    wire_put_u32(args, scale_120);
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, frac_scale_id, EV_FRAC_SCALE_PREFERRED_SCALE,
                                 args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_decor_configure(struct mc *mc, uint32_t decor_id, uint32_t mode)
{
    if (!mc || !decor_id)
        return false;
    uint8_t args[4];
    wire_put_u32(args, mode);
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, decor_id, EV_DECOR_CONFIGURE, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_buffer_release(struct mc *mc, uint32_t buffer_id)
{
    if (!mc || !buffer_id)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, buffer_id, EV_BUFFER_RELEASE, NULL, 0, -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_frame_done(struct mc *mc, uint32_t callback_id, uint32_t time_ms)
{
    if (!mc || !callback_id)
        return false;
    uint8_t args[4];
    wire_put_u32(args, time_ms);
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, callback_id, EV_CALLBACK_DONE, args, sizeof(args), -1);
    if (ok)
        mc_obj_destroy_locked(mc, callback_id);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_wm_ping(struct mc *mc, uint32_t serial)
{
    if (!mc)
        return false;
    uint8_t args[4];
    wire_put_u32(args, serial);
    pthread_mutex_lock(&mc->mu);
    bool ok = mc->wm_base_id &&
              mc_send_raw_locked(mc, mc->wm_base_id, EV_XDG_WM_BASE_PING, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_seat_capabilities(struct mc *mc, size_t seat_idx, uint32_t caps)
{
    if (!mc)
        return false;
    uint8_t args[4];
    wire_put_u32(args, caps);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.seat_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.seat_id, EV_SEAT_CAPABILITIES,
                                args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_pointer_enter(struct mc *mc, size_t seat_idx, uint32_t serial,
                           uint32_t surface_id, double x, double y)
{
    if (!mc)
        return false;
    uint8_t args[16];
    wire_put_u32(args + 0, serial);
    wire_put_u32(args + 4, surface_id);
    wire_write_fixed(args + 8, wl_fixed_from_double(x));
    wire_write_fixed(args + 12, wl_fixed_from_double(y));
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.pointer_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.pointer_id, EV_POINTER_ENTER,
                                args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_pointer_leave(struct mc *mc, size_t seat_idx, uint32_t serial,
                           uint32_t surface_id)
{
    if (!mc)
        return false;
    uint8_t args[8];
    wire_put_u32(args + 0, serial);
    wire_put_u32(args + 4, surface_id);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.pointer_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.pointer_id, EV_POINTER_LEAVE,
                                args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_pointer_motion(struct mc *mc, size_t seat_idx, uint32_t time_ms,
                            double x, double y)
{
    if (!mc)
        return false;
    uint8_t args[12];
    wire_put_u32(args + 0, time_ms);
    wire_write_fixed(args + 4, wl_fixed_from_double(x));
    wire_write_fixed(args + 8, wl_fixed_from_double(y));
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.pointer_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.pointer_id, EV_POINTER_MOTION,
                                args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_pointer_button(struct mc *mc, size_t seat_idx, uint32_t serial,
                            uint32_t time_ms, uint32_t button, uint32_t state)
{
    if (!mc)
        return false;
    uint8_t args[16];
    wire_put_u32(args + 0, serial);
    wire_put_u32(args + 4, time_ms);
    wire_put_u32(args + 8, button);
    wire_put_u32(args + 12, state);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.pointer_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.pointer_id, EV_POINTER_BUTTON,
                                args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_pointer_axis(struct mc *mc, size_t seat_idx, uint32_t time_ms,
                          uint32_t axis, double value)
{
    if (!mc)
        return false;
    uint8_t args[12];
    wire_put_u32(args + 0, time_ms);
    wire_put_u32(args + 4, axis);
    wire_write_fixed(args + 8, wl_fixed_from_double(value));
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.pointer_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.pointer_id, EV_POINTER_AXIS,
                                args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_pointer_axis_source(struct mc *mc, size_t seat_idx, uint32_t source)
{
    if (!mc)
        return false;
    uint8_t args[4];
    wire_put_u32(args, source);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.pointer_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.pointer_id, EV_POINTER_AXIS_SOURCE,
                                args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_pointer_axis_stop(struct mc *mc, size_t seat_idx, uint32_t time_ms, uint32_t axis)
{
    if (!mc)
        return false;
    uint8_t args[8];
    wire_put_u32(args + 0, time_ms);
    wire_put_u32(args + 4, axis);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.pointer_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.pointer_id, EV_POINTER_AXIS_STOP,
                                args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_pointer_axis_discrete(struct mc *mc, size_t seat_idx, uint32_t axis,
                                   int32_t discrete)
{
    if (!mc)
        return false;
    uint8_t args[8];
    wire_put_u32(args + 0, axis);
    wire_write_i32(args + 4, discrete);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.pointer_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.pointer_id, EV_POINTER_AXIS_DISCRETE,
                                args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_pointer_axis_value120(struct mc *mc, size_t seat_idx, uint32_t axis,
                                   int32_t value120)
{
    if (!mc)
        return false;
    uint8_t args[8];
    wire_put_u32(args + 0, axis);
    wire_write_i32(args + 4, value120);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.pointer_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.pointer_id, EV_POINTER_AXIS_VALUE120,
                                args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_pointer_frame(struct mc *mc, size_t seat_idx)
{
    if (!mc)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.pointer_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.pointer_id, EV_POINTER_FRAME,
                                NULL, 0, -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_relative_motion(struct mc *mc, size_t seat_idx, uint64_t time_us,
                             double dx, double dy, double dx_unaccel, double dy_unaccel)
{
    if (!mc)
        return false;
    uint8_t args[24];
    wire_put_u32(args + 0, (uint32_t)(time_us >> 32));
    wire_put_u32(args + 4, (uint32_t)(time_us & 0xffffffffu));
    wire_write_fixed(args + 8, wl_fixed_from_double(dx));
    wire_write_fixed(args + 12, wl_fixed_from_double(dy));
    wire_write_fixed(args + 16, wl_fixed_from_double(dx_unaccel));
    wire_write_fixed(args + 20, wl_fixed_from_double(dy_unaccel));
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.rel_pointer_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.rel_pointer_id,
                                EV_REL_PTR_RELATIVE_MOTION, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_locked_pointer_locked(struct mc *mc, uint32_t lock_id)
{
    if (!mc || !lock_id)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, lock_id, EV_LOCKED_PTR_LOCKED, NULL, 0, -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_locked_pointer_unlocked(struct mc *mc, uint32_t lock_id)
{
    if (!mc || !lock_id)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, lock_id, EV_LOCKED_PTR_UNLOCKED, NULL, 0, -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_touch_down(struct mc *mc, size_t seat_idx, uint32_t serial, uint32_t time_ms,
                        uint32_t surface_id, int32_t touch_id, double x, double y)
{
    if (!mc)
        return false;
    uint8_t args[24];
    wire_put_u32(args + 0, serial);
    wire_put_u32(args + 4, time_ms);
    wire_put_u32(args + 8, surface_id);
    wire_write_i32(args + 12, touch_id);
    wire_write_fixed(args + 16, wl_fixed_from_double(x));
    wire_write_fixed(args + 20, wl_fixed_from_double(y));
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.touch_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.touch_id, EV_TOUCH_DOWN,
                                args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_touch_up(struct mc *mc, size_t seat_idx, uint32_t serial, uint32_t time_ms,
                      int32_t touch_id)
{
    if (!mc)
        return false;
    uint8_t args[12];
    wire_put_u32(args + 0, serial);
    wire_put_u32(args + 4, time_ms);
    wire_write_i32(args + 8, touch_id);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.touch_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.touch_id, EV_TOUCH_UP,
                                args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_touch_motion(struct mc *mc, size_t seat_idx, uint32_t time_ms,
                          int32_t touch_id, double x, double y)
{
    if (!mc)
        return false;
    uint8_t args[16];
    wire_put_u32(args + 0, time_ms);
    wire_write_i32(args + 4, touch_id);
    wire_write_fixed(args + 8, wl_fixed_from_double(x));
    wire_write_fixed(args + 12, wl_fixed_from_double(y));
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.touch_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.touch_id, EV_TOUCH_MOTION,
                                args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_touch_frame(struct mc *mc, size_t seat_idx)
{
    if (!mc)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.touch_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.touch_id, EV_TOUCH_FRAME, NULL, 0, -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_touch_cancel(struct mc *mc, size_t seat_idx)
{
    if (!mc)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.touch_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.touch_id, EV_TOUCH_CANCEL, NULL, 0, -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

uint32_t mc_send_tablet_added(struct mc *mc, size_t seat_idx, const char *name,
                              uint32_t vid, uint32_t pid, const char *path)
{
    if (!mc)
        return 0;
    pthread_mutex_lock(&mc->mu);
    if (seat_idx >= mc->nseats || !mc->seats[seat_idx].info.tablet_seat_id) {
        pthread_mutex_unlock(&mc->mu);
        return 0;
    }
    uint32_t ts_id = mc->seats[seat_idx].info.tablet_seat_id;
    uint32_t tab_id = mc->next_server_id++;
    mc_obj_set_locked(mc, tab_id, MC_OBJ_TABLET, 1, ts_id, seat_idx, -1);

    uint8_t args[256];
    wire_put_u32(args, tab_id);
    bool ok = mc_send_raw_locked(mc, ts_id, EV_TABLET_SEAT_TABLET_ADDED, args, 4, -1);
    if (ok && name) {
        size_t len = wire_put_string(args, name);
        ok = mc_send_raw_locked(mc, tab_id, EV_TABLET_NAME, args, len, -1);
    }
    if (ok && (vid || pid)) {
        wire_put_u32(args + 0, vid);
        wire_put_u32(args + 4, pid);
        ok = mc_send_raw_locked(mc, tab_id, EV_TABLET_ID, args, 8, -1);
    }
    if (ok && path) {
        size_t len = wire_put_string(args, path);
        ok = mc_send_raw_locked(mc, tab_id, EV_TABLET_PATH, args, len, -1);
    }
    if (ok)
        ok = mc_send_raw_locked(mc, tab_id, EV_TABLET_DONE, NULL, 0, -1);
    pthread_mutex_unlock(&mc->mu);
    return ok ? tab_id : 0;
}

bool mc_send_tablet_removed(struct mc *mc, uint32_t tablet_id)
{
    if (!mc || !tablet_id)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, tablet_id, EV_TABLET_REMOVED, NULL, 0, -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

uint32_t mc_send_tablet_tool_added(struct mc *mc, size_t seat_idx, uint32_t type,
                                   uint64_t hw_serial, uint64_t hw_id,
                                   const uint32_t *caps, size_t ncaps)
{
    if (!mc)
        return 0;
    pthread_mutex_lock(&mc->mu);
    if (seat_idx >= mc->nseats || !mc->seats[seat_idx].info.tablet_seat_id) {
        pthread_mutex_unlock(&mc->mu);
        return 0;
    }
    uint32_t ts_id = mc->seats[seat_idx].info.tablet_seat_id;
    uint32_t tool_id = mc->next_server_id++;
    size_t tidx = mc_add_tool_locked(mc, tool_id);
    mc_obj_set_locked(mc, tool_id, MC_OBJ_TABLET_TOOL, 1, ts_id, tidx, -1);

    uint8_t args[8];
    wire_put_u32(args, tool_id);
    bool ok = mc_send_raw_locked(mc, ts_id, EV_TABLET_SEAT_TOOL_ADDED, args, 4, -1);
    if (ok) {
        wire_put_u32(args, type ? type : MC_TABLET_TOOL_PEN);
        ok = mc_send_raw_locked(mc, tool_id, EV_TABLET_TOOL_TYPE, args, 4, -1);
    }
    if (ok && hw_serial) {
        wire_put_u32(args + 0, (uint32_t)(hw_serial >> 32));
        wire_put_u32(args + 4, (uint32_t)(hw_serial & 0xffffffffu));
        ok = mc_send_raw_locked(mc, tool_id, EV_TABLET_TOOL_HARDWARE_SERIAL, args, 8, -1);
    }
    if (ok && hw_id) {
        wire_put_u32(args + 0, (uint32_t)(hw_id >> 32));
        wire_put_u32(args + 4, (uint32_t)(hw_id & 0xffffffffu));
        ok = mc_send_raw_locked(mc, tool_id, EV_TABLET_TOOL_HARDWARE_ID_WACOM, args, 8, -1);
    }
    for (size_t i = 0; ok && i < ncaps; i++) {
        wire_put_u32(args, caps[i]);
        ok = mc_send_raw_locked(mc, tool_id, EV_TABLET_TOOL_CAPABILITY, args, 4, -1);
    }
    if (ok)
        ok = mc_send_raw_locked(mc, tool_id, EV_TABLET_TOOL_DONE, NULL, 0, -1);
    pthread_mutex_unlock(&mc->mu);
    return ok ? tool_id : 0;
}

bool mc_send_tablet_tool_type(struct mc *mc, uint32_t tool_id, uint32_t type)
{
    if (!mc || !tool_id)
        return false;
    uint8_t args[4];
    wire_put_u32(args, type);
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, tool_id, EV_TABLET_TOOL_TYPE, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_tablet_tool_removed(struct mc *mc, uint32_t tool_id)
{
    if (!mc || !tool_id)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, tool_id, EV_TABLET_TOOL_REMOVED, NULL, 0, -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_tablet_proximity_in(struct mc *mc, uint32_t tool_id, uint32_t serial,
                                 uint32_t tablet_id, uint32_t surface_id)
{
    if (!mc || !tool_id)
        return false;
    uint8_t args[12];
    wire_put_u32(args + 0, serial);
    wire_put_u32(args + 4, tablet_id);
    wire_put_u32(args + 8, surface_id);
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, tool_id, EV_TABLET_TOOL_PROXIMITY_IN, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_tablet_proximity_out(struct mc *mc, uint32_t tool_id)
{
    if (!mc || !tool_id)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, tool_id, EV_TABLET_TOOL_PROXIMITY_OUT, NULL, 0, -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_tablet_down(struct mc *mc, uint32_t tool_id, uint32_t serial)
{
    if (!mc || !tool_id)
        return false;
    uint8_t args[4];
    wire_put_u32(args, serial);
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, tool_id, EV_TABLET_TOOL_DOWN, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_tablet_up(struct mc *mc, uint32_t tool_id)
{
    if (!mc || !tool_id)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, tool_id, EV_TABLET_TOOL_UP, NULL, 0, -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_tablet_motion(struct mc *mc, uint32_t tool_id, double x, double y)
{
    if (!mc || !tool_id)
        return false;
    uint8_t args[8];
    wire_write_fixed(args + 0, wl_fixed_from_double(x));
    wire_write_fixed(args + 4, wl_fixed_from_double(y));
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, tool_id, EV_TABLET_TOOL_MOTION, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_tablet_pressure(struct mc *mc, uint32_t tool_id, uint32_t pressure)
{
    if (!mc || !tool_id)
        return false;
    uint8_t args[4];
    wire_put_u32(args, pressure);
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, tool_id, EV_TABLET_TOOL_PRESSURE, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_tablet_distance(struct mc *mc, uint32_t tool_id, uint32_t distance)
{
    if (!mc || !tool_id)
        return false;
    uint8_t args[4];
    wire_put_u32(args, distance);
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, tool_id, EV_TABLET_TOOL_DISTANCE, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_tablet_tilt(struct mc *mc, uint32_t tool_id, double tilt_x, double tilt_y)
{
    if (!mc || !tool_id)
        return false;
    uint8_t args[8];
    wire_write_fixed(args + 0, wl_fixed_from_double(tilt_x));
    wire_write_fixed(args + 4, wl_fixed_from_double(tilt_y));
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, tool_id, EV_TABLET_TOOL_TILT, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_tablet_rotation(struct mc *mc, uint32_t tool_id, double degrees)
{
    if (!mc || !tool_id)
        return false;
    uint8_t args[4];
    wire_write_fixed(args, wl_fixed_from_double(degrees));
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, tool_id, EV_TABLET_TOOL_ROTATION, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_tablet_slider(struct mc *mc, uint32_t tool_id, int32_t position)
{
    if (!mc || !tool_id)
        return false;
    uint8_t args[4];
    wire_write_i32(args, position);
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, tool_id, EV_TABLET_TOOL_SLIDER, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_tablet_wheel(struct mc *mc, uint32_t tool_id, double degrees, int32_t clicks)
{
    if (!mc || !tool_id)
        return false;
    uint8_t args[8];
    wire_write_fixed(args + 0, wl_fixed_from_double(degrees));
    wire_write_i32(args + 4, clicks);
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, tool_id, EV_TABLET_TOOL_WHEEL, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_tablet_button(struct mc *mc, uint32_t tool_id, uint32_t serial,
                           uint32_t button, uint32_t state)
{
    if (!mc || !tool_id)
        return false;
    uint8_t args[12];
    wire_put_u32(args + 0, serial);
    wire_put_u32(args + 4, button);
    wire_put_u32(args + 8, state);
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, tool_id, EV_TABLET_TOOL_BUTTON, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_tablet_frame(struct mc *mc, uint32_t tool_id, uint32_t time_ms)
{
    if (!mc || !tool_id)
        return false;
    uint8_t args[4];
    wire_put_u32(args, time_ms);
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, tool_id, EV_TABLET_TOOL_FRAME, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

static bool mc_send_keymap_fd(struct mc *mc, size_t seat_idx, const char *str,
                              struct xkb_keymap *compiled, bool sealed)
{
    size_t size = strlen(str) + 1;
    int fd = memfd_create(sealed ? "keymap" : "mc-keymap",
                          sealed ? (MFD_CLOEXEC | MFD_ALLOW_SEALING) : MFD_CLOEXEC);
    if (fd < 0)
        return false;
    size_t off = 0;
    while (off < size) {
        ssize_t n = write(fd, str + off, size - off);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            close(fd);
            return false;
        }
        off += (size_t)n;
    }

    int send_fd = fd;
    if (sealed) {
        if (lseek(fd, 0, SEEK_SET) != 0 ||
            fcntl(fd, F_ADD_SEALS,
                  F_SEAL_WRITE | F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL) < 0) {
            close(fd);
            return false;
        }
        /* Reopen through /proc/self/fd as read-only so the descriptor matches
         * sealed read-only keymaps sent by compositors under wl_keyboard v7+. */
        char proc_path[64];
        snprintf(proc_path, sizeof(proc_path), "/proc/self/fd/%d", fd);
        int ro_fd = open(proc_path, O_RDONLY | O_CLOEXEC);
        if (ro_fd >= 0) {
            close(fd);
            send_fd = ro_fd;
        }
    }

    uint8_t args[8];
    wire_put_u32(args + 0, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1);
    wire_put_u32(args + 4, (uint32_t)size);

    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.keyboard_id) {
        if (compiled) {
            if (mc->seats[seat_idx].last_keymap)
                xkb_keymap_unref(mc->seats[seat_idx].last_keymap);
            mc->seats[seat_idx].last_keymap = xkb_keymap_ref(compiled);
        }
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.keyboard_id,
                                EV_KEYBOARD_KEYMAP, args, sizeof(args), send_fd);
    }
    pthread_mutex_unlock(&mc->mu);
    close(send_fd);
    return ok;
}

bool mc_send_keyboard_keymap_str(struct mc *mc, size_t seat_idx, const char *keymap_str)
{
    if (!mc || !keymap_str)
        return false;
    struct xkb_keymap *km = xkb_keymap_new_from_string(
        mc->xkb_ctx, keymap_str, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
    bool ok = mc_send_keymap_fd(mc, seat_idx, keymap_str, km, false);
    if (km)
        xkb_keymap_unref(km);
    return ok;
}

bool mc_send_keyboard_keymap_sealed(struct mc *mc, size_t seat_idx, const char *keymap_str)
{
    if (!mc || !keymap_str)
        return false;
    struct xkb_keymap *km = xkb_keymap_new_from_string(
        mc->xkb_ctx, keymap_str, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
    bool ok = mc_send_keymap_fd(mc, seat_idx, keymap_str, km, true);
    if (km)
        xkb_keymap_unref(km);
    return ok;
}

bool mc_send_keyboard_keymap_rmlvo(struct mc *mc, size_t seat_idx,
                                   const char *rules, const char *model,
                                   const char *layout, const char *variant,
                                   const char *options)
{
    if (!mc)
        return false;
    struct xkb_rule_names names = {
        .rules = rules,
        .model = model,
        .layout = layout,
        .variant = variant,
        .options = options,
    };
    struct xkb_keymap *km = xkb_keymap_new_from_names(
        mc->xkb_ctx, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
    if (!km)
        return false;
    char *str = xkb_keymap_get_as_string(km, XKB_KEYMAP_FORMAT_TEXT_V1);
    if (!str) {
        xkb_keymap_unref(km);
        return false;
    }
    bool ok = mc_send_keymap_fd(mc, seat_idx, str, km, false);
    free(str);
    xkb_keymap_unref(km);
    return ok;
}

uint32_t mc_seat_mod_mask(struct mc *mc, size_t seat_idx, const char *mod_name)
{
    if (!mc || !mod_name)
        return 0;
    pthread_mutex_lock(&mc->mu);
    uint32_t mask = 0;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].last_keymap) {
        struct xkb_keymap *km = mc->seats[seat_idx].last_keymap;
        mask = xkb_keymap_mod_get_mask(km, mod_name);
        if (mask == 0) {
            xkb_mod_index_t idx = xkb_keymap_mod_get_index(km, mod_name);
            if (idx != XKB_MOD_INVALID && idx < 32)
                mask = 1u << idx;
        }
    }
    pthread_mutex_unlock(&mc->mu);
    return mask;
}

bool mc_send_keyboard_enter(struct mc *mc, size_t seat_idx, uint32_t serial,
                            uint32_t surface_id, const uint32_t *keys, size_t nkeys)
{
    if (!mc)
        return false;
    size_t arr_bytes = nkeys * sizeof(uint32_t);
    size_t need = 8 + 4 + wire_pad4(arr_bytes);
    uint8_t stack[128];
    uint8_t *buf = need <= sizeof(stack) ? stack : malloc(need);
    if (!buf)
        return false;
    wire_put_u32(buf + 0, serial);
    wire_put_u32(buf + 4, surface_id);
    size_t off = 8 + wire_put_array(buf + 8, keys, arr_bytes);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.keyboard_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.keyboard_id, EV_KEYBOARD_ENTER,
                                buf, off, -1);
    pthread_mutex_unlock(&mc->mu);
    if (buf != stack)
        free(buf);
    return ok;
}

bool mc_send_keyboard_leave(struct mc *mc, size_t seat_idx, uint32_t serial,
                            uint32_t surface_id)
{
    if (!mc)
        return false;
    uint8_t args[8];
    wire_put_u32(args + 0, serial);
    wire_put_u32(args + 4, surface_id);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.keyboard_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.keyboard_id, EV_KEYBOARD_LEAVE,
                                args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_keyboard_key(struct mc *mc, size_t seat_idx, uint32_t serial,
                          uint32_t time_ms, uint32_t key, uint32_t state)
{
    if (!mc)
        return false;
    uint8_t args[16];
    wire_put_u32(args + 0, serial);
    wire_put_u32(args + 4, time_ms);
    wire_put_u32(args + 8, key);
    wire_put_u32(args + 12, state);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.keyboard_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.keyboard_id, EV_KEYBOARD_KEY,
                                args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_keyboard_modifiers(struct mc *mc, size_t seat_idx, uint32_t serial,
                                uint32_t depressed, uint32_t latched,
                                uint32_t locked, uint32_t group)
{
    if (!mc)
        return false;
    uint8_t args[20];
    wire_put_u32(args + 0, serial);
    wire_put_u32(args + 4, depressed);
    wire_put_u32(args + 8, latched);
    wire_put_u32(args + 12, locked);
    wire_put_u32(args + 16, group);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.keyboard_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.keyboard_id, EV_KEYBOARD_MODIFIERS,
                                args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_keyboard_repeat_info(struct mc *mc, size_t seat_idx, int32_t rate, int32_t delay)
{
    if (!mc)
        return false;
    uint8_t args[8];
    wire_write_i32(args + 0, rate);
    wire_write_i32(args + 4, delay);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.keyboard_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.keyboard_id, EV_KEYBOARD_REPEAT_INFO,
                                args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_text_input_enter(struct mc *mc, size_t seat_idx, uint32_t surface_id)
{
    if (!mc)
        return false;
    uint8_t args[4];
    wire_put_u32(args, surface_id);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.text_input_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.text_input_id, EV_TEXT_INPUT_ENTER,
                                args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_text_input_leave(struct mc *mc, size_t seat_idx, uint32_t surface_id)
{
    if (!mc)
        return false;
    uint8_t args[4];
    wire_put_u32(args, surface_id);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.text_input_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.text_input_id, EV_TEXT_INPUT_LEAVE,
                                args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_text_input_preedit(struct mc *mc, size_t seat_idx, const char *text,
                                int32_t cursor_begin, int32_t cursor_end)
{
    if (!mc)
        return false;
    size_t str_wire = text ? 4 + wire_pad4(strlen(text) + 1) : 4;
    size_t need = str_wire + 8;
    uint8_t stack[256];
    uint8_t *buf = need <= sizeof(stack) ? stack : malloc(need);
    if (!buf)
        return false;
    size_t off = wire_put_nullable_string(buf, text);
    wire_write_i32(buf + off, cursor_begin); off += 4;
    wire_write_i32(buf + off, cursor_end); off += 4;
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.text_input_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.text_input_id,
                                EV_TEXT_INPUT_PREEDIT_STRING, buf, off, -1);
    pthread_mutex_unlock(&mc->mu);
    if (buf != stack)
        free(buf);
    return ok;
}

bool mc_send_text_input_commit_string(struct mc *mc, size_t seat_idx, const char *text)
{
    if (!mc)
        return false;
    size_t need = text ? 4 + wire_pad4(strlen(text) + 1) : 4;
    uint8_t stack[256];
    uint8_t *buf = need <= sizeof(stack) ? stack : malloc(need);
    if (!buf)
        return false;
    size_t off = wire_put_nullable_string(buf, text);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.text_input_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.text_input_id,
                                EV_TEXT_INPUT_COMMIT_STRING, buf, off, -1);
    pthread_mutex_unlock(&mc->mu);
    if (buf != stack)
        free(buf);
    return ok;
}

bool mc_send_text_input_delete_surrounding(struct mc *mc, size_t seat_idx,
                                           uint32_t before_len, uint32_t after_len)
{
    if (!mc)
        return false;
    uint8_t args[8];
    wire_put_u32(args + 0, before_len);
    wire_put_u32(args + 4, after_len);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.text_input_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.text_input_id,
                                EV_TEXT_INPUT_DELETE_SURROUNDING, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_text_input_done(struct mc *mc, size_t seat_idx, uint32_t serial)
{
    if (!mc)
        return false;
    uint8_t args[4];
    wire_put_u32(args, serial);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.text_input_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.text_input_id,
                                EV_TEXT_INPUT_DONE, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

uint32_t mc_send_data_offer_new(struct mc *mc, size_t seat_idx)
{
    if (!mc)
        return 0;
    pthread_mutex_lock(&mc->mu);
    if (seat_idx >= mc->nseats || !mc->seats[seat_idx].info.data_device_id) {
        pthread_mutex_unlock(&mc->mu);
        return 0;
    }
    uint32_t dev_id = mc->seats[seat_idx].info.data_device_id;
    uint32_t offer_id = mc->next_server_id++;
    size_t oidx = mc_add_offer_locked(mc, offer_id, false);
    mc_obj_set_locked(mc, offer_id, MC_OBJ_DATA_OFFER, 3, dev_id, oidx, -1);

    uint8_t args[4];
    wire_put_u32(args, offer_id);
    bool ok = mc_send_raw_locked(mc, dev_id, EV_DATA_DEVICE_DATA_OFFER, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok ? offer_id : 0;
}

bool mc_send_data_offer_offer(struct mc *mc, uint32_t offer_id, const char *mime)
{
    if (!mc || !offer_id || !mime)
        return false;
    size_t need = 4 + wire_pad4(strlen(mime) + 1);
    uint8_t stack[128];
    uint8_t *buf = need <= sizeof(stack) ? stack : malloc(need);
    if (!buf)
        return false;
    size_t len = wire_put_string(buf, mime);
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, offer_id, EV_DATA_OFFER_OFFER, buf, len, -1);
    pthread_mutex_unlock(&mc->mu);
    if (buf != stack)
        free(buf);
    return ok;
}

bool mc_send_data_offer_source_actions(struct mc *mc, uint32_t offer_id, uint32_t actions)
{
    if (!mc || !offer_id)
        return false;
    uint8_t args[4];
    wire_put_u32(args, actions);
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, offer_id, EV_DATA_OFFER_SOURCE_ACTIONS, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_data_offer_action(struct mc *mc, uint32_t offer_id, uint32_t action)
{
    if (!mc || !offer_id)
        return false;
    uint8_t args[4];
    wire_put_u32(args, action);
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, offer_id, EV_DATA_OFFER_ACTION, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_data_device_selection(struct mc *mc, size_t seat_idx, uint32_t offer_id)
{
    if (!mc)
        return false;
    uint8_t args[4];
    wire_put_u32(args, offer_id);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.data_device_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.data_device_id,
                                EV_DATA_DEVICE_SELECTION, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_data_device_enter(struct mc *mc, size_t seat_idx, uint32_t serial,
                               uint32_t surface_id, double x, double y, uint32_t offer_id)
{
    if (!mc)
        return false;
    uint8_t args[20];
    wire_put_u32(args + 0, serial);
    wire_put_u32(args + 4, surface_id);
    wire_write_fixed(args + 8, wl_fixed_from_double(x));
    wire_write_fixed(args + 12, wl_fixed_from_double(y));
    wire_put_u32(args + 16, offer_id);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.data_device_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.data_device_id,
                                EV_DATA_DEVICE_ENTER, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_data_device_motion(struct mc *mc, size_t seat_idx, uint32_t time_ms,
                                double x, double y)
{
    if (!mc)
        return false;
    uint8_t args[12];
    wire_put_u32(args + 0, time_ms);
    wire_write_fixed(args + 4, wl_fixed_from_double(x));
    wire_write_fixed(args + 8, wl_fixed_from_double(y));
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.data_device_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.data_device_id,
                                EV_DATA_DEVICE_MOTION, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_data_device_leave(struct mc *mc, size_t seat_idx)
{
    if (!mc)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.data_device_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.data_device_id,
                                EV_DATA_DEVICE_LEAVE, NULL, 0, -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_data_device_drop(struct mc *mc, size_t seat_idx)
{
    if (!mc)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.data_device_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.data_device_id,
                                EV_DATA_DEVICE_DROP, NULL, 0, -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_data_source_target(struct mc *mc, uint32_t source_id, const char *mime)
{
    if (!mc || !source_id)
        return false;
    size_t need = mime ? 4 + wire_pad4(strlen(mime) + 1) : 4;
    uint8_t stack[128];
    uint8_t *buf = need <= sizeof(stack) ? stack : malloc(need);
    if (!buf)
        return false;
    size_t len = wire_put_nullable_string(buf, mime);
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, source_id, EV_DATA_SOURCE_TARGET, buf, len, -1);
    pthread_mutex_unlock(&mc->mu);
    if (buf != stack)
        free(buf);
    return ok;
}

bool mc_send_data_source_send(struct mc *mc, uint32_t source_id, const char *mime, int write_fd)
{
    if (!mc || !source_id || !mime || write_fd < 0)
        return false;
    size_t need = 4 + wire_pad4(strlen(mime) + 1);
    uint8_t stack[128];
    uint8_t *buf = need <= sizeof(stack) ? stack : malloc(need);
    if (!buf)
        return false;
    size_t len = wire_put_string(buf, mime);
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, source_id, EV_DATA_SOURCE_SEND, buf, len, write_fd);
    pthread_mutex_unlock(&mc->mu);
    if (buf != stack)
        free(buf);
    return ok;
}

bool mc_send_data_source_cancelled(struct mc *mc, uint32_t source_id)
{
    if (!mc || !source_id)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, source_id, EV_DATA_SOURCE_CANCELLED, NULL, 0, -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_data_source_dnd_drop_performed(struct mc *mc, uint32_t source_id)
{
    if (!mc || !source_id)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, source_id, EV_DATA_SOURCE_DND_DROP_PERFORMED, NULL, 0, -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_data_source_dnd_finished(struct mc *mc, uint32_t source_id)
{
    if (!mc || !source_id)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, source_id, EV_DATA_SOURCE_DND_FINISHED, NULL, 0, -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_data_source_action(struct mc *mc, uint32_t source_id, uint32_t action)
{
    if (!mc || !source_id)
        return false;
    uint8_t args[4];
    wire_put_u32(args, action);
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, source_id, EV_DATA_SOURCE_ACTION, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

uint32_t mc_send_primary_offer_new(struct mc *mc, size_t seat_idx)
{
    if (!mc)
        return 0;
    pthread_mutex_lock(&mc->mu);
    if (seat_idx >= mc->nseats || !mc->seats[seat_idx].info.primary_device_id) {
        pthread_mutex_unlock(&mc->mu);
        return 0;
    }
    uint32_t dev_id = mc->seats[seat_idx].info.primary_device_id;
    uint32_t offer_id = mc->next_server_id++;
    size_t oidx = mc_add_offer_locked(mc, offer_id, true);
    mc_obj_set_locked(mc, offer_id, MC_OBJ_PRIMARY_OFFER, 1, dev_id, oidx, -1);

    uint8_t args[4];
    wire_put_u32(args, offer_id);
    bool ok = mc_send_raw_locked(mc, dev_id, EV_PRIMARY_DEVICE_DATA_OFFER, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok ? offer_id : 0;
}

bool mc_send_primary_offer_offer(struct mc *mc, uint32_t offer_id, const char *mime)
{
    if (!mc || !offer_id || !mime)
        return false;
    size_t need = 4 + wire_pad4(strlen(mime) + 1);
    uint8_t stack[128];
    uint8_t *buf = need <= sizeof(stack) ? stack : malloc(need);
    if (!buf)
        return false;
    size_t len = wire_put_string(buf, mime);
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, offer_id, EV_PRIMARY_OFFER_OFFER, buf, len, -1);
    pthread_mutex_unlock(&mc->mu);
    if (buf != stack)
        free(buf);
    return ok;
}

bool mc_send_primary_selection(struct mc *mc, size_t seat_idx, uint32_t offer_id)
{
    if (!mc)
        return false;
    uint8_t args[4];
    wire_put_u32(args, offer_id);
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (seat_idx < mc->nseats && mc->seats[seat_idx].info.primary_device_id)
        ok = mc_send_raw_locked(mc, mc->seats[seat_idx].info.primary_device_id,
                                EV_PRIMARY_DEVICE_SELECTION, args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_primary_source_send(struct mc *mc, uint32_t source_id, const char *mime, int write_fd)
{
    if (!mc || !source_id || !mime || write_fd < 0)
        return false;
    size_t need = 4 + wire_pad4(strlen(mime) + 1);
    uint8_t stack[128];
    uint8_t *buf = need <= sizeof(stack) ? stack : malloc(need);
    if (!buf)
        return false;
    size_t len = wire_put_string(buf, mime);
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, source_id, EV_PRIMARY_SOURCE_SEND, buf, len, write_fd);
    pthread_mutex_unlock(&mc->mu);
    if (buf != stack)
        free(buf);
    return ok;
}

bool mc_send_primary_source_cancelled(struct mc *mc, uint32_t source_id)
{
    if (!mc || !source_id)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, source_id, EV_PRIMARY_SOURCE_CANCELLED, NULL, 0, -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

int mc_request_source_data(struct mc *mc, uint32_t source_id, bool is_primary, const char *mime)
{
    if (!mc || !source_id || !mime)
        return -1;
    int pfds[2];
    if (pipe2(pfds, O_CLOEXEC) != 0)
        return -1;
    int flags = fcntl(pfds[0], F_GETFL);
    if (flags >= 0)
        (void)fcntl(pfds[0], F_SETFL, flags | O_NONBLOCK);
    bool ok = is_primary
        ? mc_send_primary_source_send(mc, source_id, mime, pfds[1])
        : mc_send_data_source_send(mc, source_id, mime, pfds[1]);
    close(pfds[1]);
    if (!ok) {
        close(pfds[0]);
        return -1;
    }
    return pfds[0];
}

bool mc_send_presentation_clock_id(struct mc *mc, uint32_t clk_id)
{
    if (!mc)
        return false;
    uint8_t args[4];
    wire_put_u32(args, clk_id);
    pthread_mutex_lock(&mc->mu);
    bool ok = mc->presentation_id &&
              mc_send_raw_locked(mc, mc->presentation_id, EV_PRESENTATION_CLOCK_ID,
                                 args, sizeof(args), -1);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_presentation_sync_output(struct mc *mc, uint32_t fb_id, size_t output_idx)
{
    if (!mc || !fb_id)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = false;
    if (output_idx < mc->noutputs && mc->outputs[output_idx].bound_id) {
        uint8_t args[4];
        wire_put_u32(args, mc->outputs[output_idx].bound_id);
        ok = mc_send_raw_locked(mc, fb_id, EV_PRESENTATION_FB_SYNC_OUTPUT, args, sizeof(args), -1);
    }
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_presentation_presented(struct mc *mc, uint32_t fb_id, uint64_t tv_sec,
                                    uint32_t tv_nsec, uint32_t refresh_ns,
                                    uint64_t seq, uint32_t flags)
{
    if (!mc || !fb_id)
        return false;
    uint8_t args[28];
    wire_put_u32(args + 0, (uint32_t)(tv_sec >> 32));
    wire_put_u32(args + 4, (uint32_t)(tv_sec & 0xffffffffu));
    wire_put_u32(args + 8, tv_nsec);
    wire_put_u32(args + 12, refresh_ns);
    wire_put_u32(args + 16, (uint32_t)(seq >> 32));
    wire_put_u32(args + 20, (uint32_t)(seq & 0xffffffffu));
    wire_put_u32(args + 24, flags);
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, fb_id, EV_PRESENTATION_FB_PRESENTED, args, sizeof(args), -1);
    if (ok)
        mc_obj_destroy_locked(mc, fb_id);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

bool mc_send_presentation_discarded(struct mc *mc, uint32_t fb_id)
{
    if (!mc || !fb_id)
        return false;
    pthread_mutex_lock(&mc->mu);
    bool ok = mc_send_raw_locked(mc, fb_id, EV_PRESENTATION_FB_DISCARDED, NULL, 0, -1);
    if (ok)
        mc_obj_destroy_locked(mc, fb_id);
    pthread_mutex_unlock(&mc->mu);
    return ok;
}

size_t mc_drain_events(yasl_event *out, size_t max, int timeout_ms)
{
    size_t count = 0;
    int wait = timeout_ms;
    for (;;) {
        yasl_event ev;
        int rc = yasl_wait_event(&ev, wait);
        if (rc <= 0)
            break;
        if (out && count < max)
            out[count] = ev;
        count++;
        wait = 0;
        if (out && max > 0 && count == max)
            break;
    }
    return count;
}

bool mc_wait_event(yasl_event *out, enum yasl_event_type type, int timeout_ms)
{
    int ms = timeout_ms > 0 ? timeout_ms : MC_DEFAULT_TIMEOUT_MS;
    uint64_t deadline = yasl_time_ns() + (uint64_t)ms * 1000000ull;
    for (;;) {
        uint64_t now = yasl_time_ns();
        int rem = now >= deadline ? 0 : (int)((deadline - now + 999999ull) / 1000000ull);
        yasl_event ev;
        int rc = yasl_wait_event(&ev, rem);
        if (rc <= 0) {
            if (out)
                *out = (yasl_event){.type = YASL_EVENT_NONE};
            return false;
        }
        if (type == YASL_EVENT_NONE || ev.type == type) {
            if (out)
                *out = ev;
            return true;
        }
    }
}

bool mc_wait_event_matching(yasl_event *out, bool (*pred)(const yasl_event *ev, void *ud),
                            void *ud, int timeout_ms)
{
    if (!pred)
        return false;
    int ms = timeout_ms > 0 ? timeout_ms : MC_DEFAULT_TIMEOUT_MS;
    uint64_t deadline = yasl_time_ns() + (uint64_t)ms * 1000000ull;
    for (;;) {
        uint64_t now = yasl_time_ns();
        int rem = now >= deadline ? 0 : (int)((deadline - now + 999999ull) / 1000000ull);
        yasl_event ev;
        int rc = yasl_wait_event(&ev, rem);
        if (rc <= 0) {
            if (out)
                *out = (yasl_event){.type = YASL_EVENT_NONE};
            return false;
        }
        if (pred(&ev, ud)) {
            if (out)
                *out = ev;
            return true;
        }
    }
}

bool mc_read_fd_pumping(int fd, yasl_loop *loop, void *buf, size_t cap,
                        size_t *len_out, int timeout_ms)
{
    if (fd < 0 || (!buf && cap > 0))
        return false;
    int ms = timeout_ms > 0 ? timeout_ms : MC_DEFAULT_TIMEOUT_MS;
    uint64_t deadline = yasl_time_ns() + (uint64_t)ms * 1000000ull;
    uint8_t *dst = buf;
    size_t len = 0;

    for (;;) {
        if (loop) {
            if (yasl_loop_step(loop, 0) < 0)
                return false;
        } else {
            yasl_event ev;
            (void)yasl_wait_event(&ev, 0);
        }

        for (;;) {
            if (len == cap) {
                uint8_t probe;
                ssize_t n = read(fd, &probe, 1);
                if (n == 0) {
                    if (len_out)
                        *len_out = len;
                    return true;
                }
                if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
                    break;
                return false;
            }
            ssize_t n = read(fd, dst + len, cap - len);
            if (n == 0) {
                if (len_out)
                    *len_out = len;
                return true;
            }
            if (n > 0) {
                len += (size_t)n;
                continue;
            }
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                break;
            return false;
        }

        uint64_t now = yasl_time_ns();
        if (now >= deadline)
            return false;
        int rem = (int)((deadline - now + 999999ull) / 1000000ull);
        if (rem > 5)
            rem = 5;
        if (loop) {
            if (yasl_loop_step(loop, rem) < 0)
                return false;
        } else {
            yasl_event ev;
            (void)yasl_wait_event(&ev, rem);
        }
    }
}
