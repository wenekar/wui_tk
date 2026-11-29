/* Retained widget accessibility tree, diffing publish set, text providers, and action dispatch. */

#ifndef WUI_TK_ACCESSIBILITY_H
#define WUI_TK_ACCESSIBILITY_H

#include "wui_tk/geom.h"
#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

struct wui_tk_widget;
struct wui_tk_surface;

/* Semantic role of an accessibility node. */
typedef enum wui_tk_accessibility_role {
    WUI_TK_ACCESSIBILITY_ROLE_UNKNOWN = 0,
    WUI_TK_ACCESSIBILITY_ROLE_WINDOW = 1,
    WUI_TK_ACCESSIBILITY_ROLE_GROUP = 2,
    WUI_TK_ACCESSIBILITY_ROLE_DIALOG = 3,
    WUI_TK_ACCESSIBILITY_ROLE_LABEL = 4,
    WUI_TK_ACCESSIBILITY_ROLE_HEADING = 5,
    WUI_TK_ACCESSIBILITY_ROLE_BUTTON = 6,
    WUI_TK_ACCESSIBILITY_ROLE_TOGGLE_BUTTON = 7,
    WUI_TK_ACCESSIBILITY_ROLE_CHECKBOX = 8,
    WUI_TK_ACCESSIBILITY_ROLE_RADIO_BUTTON = 9,
    WUI_TK_ACCESSIBILITY_ROLE_TAB_LIST = 10,
    WUI_TK_ACCESSIBILITY_ROLE_TAB = 11,
    WUI_TK_ACCESSIBILITY_ROLE_TEXT_FIELD = 12,
    WUI_TK_ACCESSIBILITY_ROLE_SEARCH_FIELD = 13,
    WUI_TK_ACCESSIBILITY_ROLE_LINK = 14,
    WUI_TK_ACCESSIBILITY_ROLE_LIST = 15,
    WUI_TK_ACCESSIBILITY_ROLE_LIST_ITEM = 16,
    WUI_TK_ACCESSIBILITY_ROLE_MENU = 17,
    WUI_TK_ACCESSIBILITY_ROLE_MENU_ITEM = 18,
    WUI_TK_ACCESSIBILITY_ROLE_SLIDER = 19,
    WUI_TK_ACCESSIBILITY_ROLE_PROGRESS_INDICATOR = 20,
    WUI_TK_ACCESSIBILITY_ROLE_SCROLL_BAR = 21,
    WUI_TK_ACCESSIBILITY_ROLE_IMAGE = 22,
    WUI_TK_ACCESSIBILITY_ROLE_TERMINAL = 23,
    WUI_TK_ACCESSIBILITY_ROLE_COMBO_BOX = 24
} wui_tk_accessibility_role;

/* State bit flags carried on an accessibility node. */
typedef enum wui_tk_accessibility_state {
    WUI_TK_ACCESSIBILITY_STATE_FOCUSABLE = 1u << 0,
    WUI_TK_ACCESSIBILITY_STATE_FOCUSED   = 1u << 1,
    WUI_TK_ACCESSIBILITY_STATE_SELECTED  = 1u << 2,
    WUI_TK_ACCESSIBILITY_STATE_DISABLED  = 1u << 3,
    WUI_TK_ACCESSIBILITY_STATE_HIDDEN    = 1u << 4,
    WUI_TK_ACCESSIBILITY_STATE_EXPANDED  = 1u << 5,
    WUI_TK_ACCESSIBILITY_STATE_CHECKED   = 1u << 6,
    WUI_TK_ACCESSIBILITY_STATE_EDITABLE  = 1u << 7,
    WUI_TK_ACCESSIBILITY_STATE_READ_ONLY = 1u << 8,
    WUI_TK_ACCESSIBILITY_STATE_MULTILINE = 1u << 9,
    WUI_TK_ACCESSIBILITY_STATE_BUSY      = 1u << 10,
    WUI_TK_ACCESSIBILITY_STATE_REQUIRED  = 1u << 11,
    WUI_TK_ACCESSIBILITY_STATE_INVALID   = 1u << 12,
    WUI_TK_ACCESSIBILITY_STATE_PASSWORD  = 1u << 13
} wui_tk_accessibility_state;

/* Interactive action bit flags supported by an accessibility node. */
typedef enum wui_tk_accessibility_action {
    WUI_TK_ACCESSIBILITY_ACTION_INVOKE        = 1u << 0,
    WUI_TK_ACCESSIBILITY_ACTION_FOCUS         = 1u << 1,
    WUI_TK_ACCESSIBILITY_ACTION_SET_VALUE     = 1u << 2,
    WUI_TK_ACCESSIBILITY_ACTION_SET_SELECTION = 1u << 3,
    WUI_TK_ACCESSIBILITY_ACTION_INCREMENT     = 1u << 4,
    WUI_TK_ACCESSIBILITY_ACTION_DECREMENT     = 1u << 5
} wui_tk_accessibility_action;

/* Reading direction of document text exposed through a provider. */
typedef enum wui_tk_accessibility_text_direction {
    WUI_TK_ACCESSIBILITY_TEXT_DIRECTION_UNKNOWN = 0,
    WUI_TK_ACCESSIBILITY_TEXT_DIRECTION_LEFT_TO_RIGHT = 1,
    WUI_TK_ACCESSIBILITY_TEXT_DIRECTION_RIGHT_TO_LEFT = 2,
    WUI_TK_ACCESSIBILITY_TEXT_DIRECTION_TOP_TO_BOTTOM = 3,
    WUI_TK_ACCESSIBILITY_TEXT_DIRECTION_BOTTOM_TO_TOP = 4
} wui_tk_accessibility_text_direction;

/* Demand-paged text provider answering document slices without copying whole buffers. */
typedef struct wui_tk_accessibility_text_provider {
    void *instance;
    size_t (*length)(void *instance);
    size_t (*read)(void *instance, size_t offset, char *out, size_t capacity);
    void (*lock)(void *instance);
    void (*unlock)(void *instance);
} wui_tk_accessibility_text_provider;

/* Owned snapshot node inside a wui_tk_accessibility_tree. */
typedef struct wui_tk_accessibility_node {
    uint64_t id;
    uint64_t parent_id;
    uint32_t order;
    wui_tk_accessibility_role role;
    uint32_t states;
    uint32_t actions;
    wui_tk_rect2i bounds;
    char *name;
    char *description;
    char *value;
    size_t caret_offset;
    size_t selection_start;
    size_t selection_end;
    const wui_tk_accessibility_text_provider *text;
    size_t text_offset;
    size_t text_length;
    wui_tk_accessibility_text_direction text_direction;
    uint64_t text_version;
    uint32_t child_count;
} wui_tk_accessibility_node;

/* Borrowed specification passed when adding or describing an accessibility node. */
typedef struct wui_tk_accessibility_node_spec {
    uint64_t id;
    uint64_t parent_id;
    uint32_t order;
    wui_tk_accessibility_role role;
    uint32_t states;
    uint32_t actions;
    wui_tk_rect2i bounds;
    const char *name;
    const char *description;
    const char *value;
    size_t caret_offset;
    size_t selection_start;
    size_t selection_end;
    const wui_tk_accessibility_text_provider *text;
    size_t text_offset;
    size_t text_length;
    wui_tk_accessibility_text_direction text_direction;
    uint64_t text_version;
} wui_tk_accessibility_node_spec;

/* Indexed collection of accessibility nodes. Zero-initialized {0} is a valid empty tree. */
typedef struct wui_tk_accessibility_tree {
    wui_tk_accessibility_node *nodes;
    size_t count;
    size_t capacity;
    size_t *id_index;
    size_t id_index_capacity;
} wui_tk_accessibility_tree;

/* Appends a node described by spec to tree. Rejects duplicate IDs or missing parent IDs. */
WUI_TK_EXPORT bool wui_tk_accessibility_tree_add(
    wui_tk_accessibility_tree *tree,
    const wui_tk_accessibility_node_spec *spec);

/* Clears all nodes from tree while keeping backing storage capacity. */
WUI_TK_EXPORT void wui_tk_accessibility_tree_clear(wui_tk_accessibility_tree *tree);

/* Releases all allocations owned by tree and resets *tree to zero. */
WUI_TK_EXPORT void wui_tk_accessibility_tree_destroy(wui_tk_accessibility_tree *tree);

/* Looks up node id in tree in O(1) expected time, returning NULL when absent. */
WUI_TK_EXPORT const wui_tk_accessibility_node *wui_tk_accessibility_tree_find(
    const wui_tk_accessibility_tree *tree,
    uint64_t id);

/* Returns the UTF-8 byte length of node's value or provider range. */
WUI_TK_EXPORT size_t wui_tk_accessibility_node_text_length(
    const wui_tk_accessibility_node *node);

/* Copies up to capacity bytes starting at offset from node's text or provider range into out. */
WUI_TK_EXPORT size_t wui_tk_accessibility_node_text_read(
    const wui_tk_accessibility_node *node,
    size_t offset,
    char *out,
    size_t capacity);

/* Hash-indexed set of node IDs requiring publication on the next snapshot update. */
typedef struct wui_tk_accessibility_publish_set {
    uint64_t *ids;
    size_t count;
    size_t capacity;
    size_t *index;
    size_t index_capacity;
} wui_tk_accessibility_publish_set;

/* Computes node IDs added or changed between previous (may be NULL) and next into set. */
WUI_TK_EXPORT bool wui_tk_accessibility_publish_set_build(
    const wui_tk_accessibility_tree *previous,
    const wui_tk_accessibility_tree *next,
    wui_tk_accessibility_publish_set *set);

/* Returns true when id is contained in set. */
WUI_TK_EXPORT bool wui_tk_accessibility_publish_set_has(
    const wui_tk_accessibility_publish_set *set,
    uint64_t id);

/* Releases set storage and resets *set to zero. */
WUI_TK_EXPORT void wui_tk_accessibility_publish_set_destroy(
    wui_tk_accessibility_publish_set *set);

/* Rebuilds tree from root widget subtree (respecting modal scoping). */
WUI_TK_EXPORT bool wui_tk_accessibility_tree_build(
    const struct wui_tk_widget *root,
    wui_tk_accessibility_tree *tree);

/* Rebuilds tree from surface root and its active overlays (modal-scoped when applicable). */
WUI_TK_EXPORT bool wui_tk_accessibility_tree_build_surface(
    const struct wui_tk_surface *surface,
    wui_tk_accessibility_tree *tree);

/* Incoming accessibility action request routed from platform AT providers. */
typedef struct wui_tk_accessibility_action_request {
    uint64_t node_id;
    const char *value;
    size_t caret_offset;
    size_t selection_start;
    size_t selection_end;
    wui_tk_accessibility_action action;
} wui_tk_accessibility_action_request;

/* Dispatches request to the target node inside root's visible/modal-scoped tree. */
WUI_TK_EXPORT bool wui_tk_accessibility_dispatch_action(
    struct wui_tk_widget *root,
    const wui_tk_accessibility_action_request *request);

/* Dispatches request across surface root and overlays (respecting topmost modal scope). */
WUI_TK_EXPORT bool wui_tk_accessibility_dispatch_surface_action(
    struct wui_tk_surface *surface,
    const wui_tk_accessibility_action_request *request);

/* Callback invoked by a platform provider when an assistive technology client sends an action. */
typedef void (*wui_tk_accessibility_action_sink_fn)(
    void *userdata,
    const wui_tk_accessibility_action_request *request);

/* Platform accessibility adapter vtable (e.g., AccessKit or AT-SPI). */
typedef struct wui_tk_accessibility_provider_ops {
    void *(*attach)(
        void *native_handle,
        wui_tk_accessibility_action_sink_fn action_sink,
        void *action_userdata);
    bool (*publish_snapshot)(
        void *instance,
        const wui_tk_accessibility_tree *snapshot);
    void (*detach)(void *instance);
    bool (*is_active)(void *instance);
} wui_tk_accessibility_provider_ops;

/* Attached platform accessibility provider handle. Zero-initialized {0} is detached. */
typedef struct wui_tk_accessibility_provider {
    const wui_tk_accessibility_provider_ops *ops;
    void *instance;
} wui_tk_accessibility_provider;

/* Attaches provider using ops to native_handle with action_sink callback. */
WUI_TK_EXPORT bool wui_tk_accessibility_provider_attach(
    wui_tk_accessibility_provider *provider,
    const wui_tk_accessibility_provider_ops *ops,
    void *native_handle,
    wui_tk_accessibility_action_sink_fn action_sink,
    void *action_userdata);

/* Publishes snapshot through provider. */
WUI_TK_EXPORT bool wui_tk_accessibility_provider_publish_snapshot(
    const wui_tk_accessibility_provider *provider,
    const wui_tk_accessibility_tree *snapshot);

/* Returns true when provider is attached and active. */
WUI_TK_EXPORT bool wui_tk_accessibility_provider_is_active(
    const wui_tk_accessibility_provider *provider);

/* Detaches provider and clears *provider to zero. */
WUI_TK_EXPORT void wui_tk_accessibility_provider_detach(
    wui_tk_accessibility_provider *provider);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_ACCESSIBILITY_H */
