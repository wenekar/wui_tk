/* Retained tooltips: owner tracking, hover delay and grace period, hide triggers, and the internal label. */

#include "ui_internal.h"
#include "wui_tk/widgets.h"

#include <stdlib.h>
#include <string.h>

/* After a visible tooltip hides because the pointer moved away, a tooltip that the pointer
   reaches within this time appears without the hover delay. */
#define TOOLTIP_GRACE_MS 300u
/* The tooltip starts below the pointer cursor image, which extends about 16 logical pixels
   below its hot spot. */
#define TOOLTIP_BELOW_PX 16
#define TOOLTIP_ABOVE_PX 4

typedef enum tooltip_phase {
    TOOLTIP_IDLE = 0,
    TOOLTIP_PENDING = 1,
    TOOLTIP_VISIBLE = 2,
    /* A dismissal keeps the owner and text so the same tooltip stays hidden until the
       pointer reaches another owner or region. */
    TOOLTIP_SUPPRESSED = 3
} tooltip_phase;

struct wui_tk_surface_tooltip {
    wui_tk_widget *owner;
    wui_tk_label *label;
    char *text;
    size_t len;
    size_t cap;
    uint64_t clock;
    uint64_t show_at;
    uint64_t grace_until;
    wui_tk_vec2i anchor;
    uint8_t phase;
    bool refresh;
};

static void advance_clock(struct wui_tk_surface_tooltip *tip, uint64_t time_ms) {
    /* Event timestamps can trail the last tick, so the clock never moves backward. */
    if (time_ms > tip->clock) {
        tip->clock = time_ms;
    }
}

/* Returns true during a widget pointer capture or a scrollbar press. A scrollbar press lasts
   until the primary button is released, for a thumb drag and for track paging alike. The
   capture or press dismissed the tooltip when it started, and the tooltip code evaluates
   neither pointer motion nor tooltip changes until it ends, so no tooltip appears before
   the release. */
static bool pointer_held(const wui_tk_surface *surface) {
    return surface->impl.captured || surface->impl.scroll_drag;
}

static bool may_have_tooltip(const wui_tk_widget *widget) {
    return widget->impl.tooltip || wui_tk_has_tooltip(widget);
}

static const char *tooltip_at(const wui_tk_widget *widget, wui_tk_vec2i pos) {
    if (widget->impl.tooltip) {
        return widget->impl.tooltip;
    }
    if (wui_tk_has_tooltip(widget)) {
        const char *text = widget->ops->tooltip
            ? widget->ops->tooltip(widget, wui_tk_widget_local(widget, pos))
            : widget->ops->tooltip_px(widget, pos);
        if (text && text[0]) {
            return text;
        }
    }
    return NULL;
}

static wui_tk_widget *tooltip_find_owner(wui_tk_surface *surface, const char **atext) {
    *atext = NULL;
    wui_tk_widget *hovered = surface->impl.hovered;
    if (!hovered || wui_tk_widget_stale(surface, hovered)) {
        return NULL;
    }
    /* Pointer events bubble no further than the active modal, and the hit test reports the
       modal itself for a position outside it, so a widget that the modal blocks never owns
       the tooltip, and its region callback never runs. */
    wui_tk_widget *modal = surface->impl.modal;
    wui_tk_widget *stop = NULL;
    if (modal && wui_tk_widget_is_ancestor(modal, hovered)) {
        if (hovered == modal && !wui_tk_rect2i_contains(modal->bounds, surface->impl.pointer)) {
            return NULL;
        }
        stop = modal;
    }
    for (wui_tk_widget *w = hovered; w; w = w->parent) {
        const char *text = tooltip_at(w, surface->impl.pointer);
        if (text) {
            *atext = text;
            return w;
        }
        if (w == stop) {
            break;
        }
    }
    return NULL;
}

static bool tooltip_text_equals(const struct wui_tk_surface_tooltip *tip, const char *text) {
    size_t len = strlen(text);
    return len == tip->len && memcmp(tip->text, text, len) == 0;
}

static bool tooltip_store_text(struct wui_tk_surface_tooltip *tip, const char *text) {
    size_t len = strlen(text);
    if (len >= tip->cap) {
        size_t cap = tip->cap ? tip->cap : 64u;
        while (cap <= len) {
            cap = cap > SIZE_MAX / 2u ? len + 1u : cap * 2u;
        }
        char *grown = (char *)realloc(tip->text, cap);
        if (!grown) {
            return false;
        }
        tip->text = grown;
        tip->cap = cap;
    }
    memcpy(tip->text, text, len + 1u);
    tip->len = len;
    return true;
}

static uint32_t tooltip_delay(const wui_tk_surface *surface) {
    uint32_t ms = surface->impl.host.tooltip_delay_ms
        ? surface->impl.host.tooltip_delay_ms(surface->impl.host_userdata)
        : 0u;
    return ms ? ms : WUI_TK_TOOLTIP_DELAY_MS;
}

static void tooltip_hide(
    wui_tk_surface *surface,
    struct wui_tk_surface_tooltip *tip,
    tooltip_phase phase,
    bool grace) {
    bool visible = tip->phase == TOOLTIP_VISIBLE;
    if (!grace) {
        tip->grace_until = 0u;
    } else if (visible) {
        tip->grace_until = tip->clock + TOOLTIP_GRACE_MS;
    }
    tip->phase = (uint8_t)phase;
    tip->show_at = 0u;
    tip->refresh = false;
    if (phase == TOOLTIP_IDLE) {
        tip->owner = NULL;
        tip->len = 0u;
    }
    if (visible) {
        wui_tk_surface_request_frame(surface);
    }
}

static void tooltip_show(wui_tk_surface *surface, struct wui_tk_surface_tooltip *tip) {
    if (!tip->label) {
        tip->label = wui_tk_label_new(NULL, NULL);
        if (!tip->label) {
            tooltip_hide(surface, tip, TOOLTIP_SUPPRESSED, false);
            return;
        }
        wui_tk_widget *widget = wui_tk_label_widget(tip->label);
        /* The tooltip matches only .tooltip rules, never application rules for labels. */
        wui_tk_widget_set_builtin_identity(widget, "tooltip", "tooltip");
        wui_tk_widget_set_pointer_transparent(widget, true);
        wui_tk_widget_attach(widget, surface);
    }
    if (wui_tk_label_set_text(tip->label, tip->text) != WUI_TK_OK) {
        tooltip_hide(surface, tip, TOOLTIP_SUPPRESSED, false);
        return;
    }
    tip->anchor = surface->impl.pointer;
    tip->phase = TOOLTIP_VISIBLE;
    tip->show_at = 0u;
    /* Measure on every show: the label keeps its measurement when the text repeats, and
       viewport, theme, and scale changes since the last show invalidate only the widget tree
       and the overlays. The surface restyles the visible label in each prepare pass, before
       it measures, so the label takes up root font changes made while it was hidden. */
    wui_tk_widget_invalidate(wui_tk_label_widget(tip->label));
    wui_tk_surface_request_frame(surface);
}

static void tooltip_evaluate(wui_tk_surface *surface, struct wui_tk_surface_tooltip *tip) {
    tip->refresh = false;
    const char *text = NULL;
    wui_tk_widget *owner = tooltip_find_owner(surface, &text);
    if (!owner) {
        if (tip->phase != TOOLTIP_IDLE) {
            tooltip_hide(surface, tip, TOOLTIP_IDLE, true);
        }
        return;
    }
    if (tip->phase != TOOLTIP_IDLE && owner == tip->owner && tooltip_text_equals(tip, text)) {
        return;
    }
    bool immediate = tip->phase == TOOLTIP_VISIBLE || tip->clock < tip->grace_until;
    if (!tooltip_store_text(tip, text)) {
        tooltip_hide(surface, tip, TOOLTIP_IDLE, false);
        return;
    }
    tip->owner = owner;
    if (immediate) {
        tooltip_show(surface, tip);
        return;
    }
    tip->phase = TOOLTIP_PENDING;
    tip->show_at = tip->clock + tooltip_delay(surface);
    uint64_t deadline = surface->impl.deadline;
    if (!deadline || tip->show_at < deadline) {
        surface->impl.deadline = tip->show_at;
    }
    /* Hosts read wui_tk_surface_next_deadline() after a frame, so arming the delay requests
       one to publish the deadline. */
    wui_tk_surface_request_frame(surface);
}

void wui_tk_surface_tooltip_pointer(wui_tk_surface *surface, uint64_t time_ms) {
    struct wui_tk_surface_tooltip *tip = surface->impl.tooltip;
    if (pointer_held(surface)) {
        return;
    }
    if (!tip) {
        bool wanted = false;
        for (const wui_tk_widget *w = surface->impl.hovered; w && !wanted; w = w->parent) {
            wanted = may_have_tooltip(w);
        }
        if (!wanted) {
            return;
        }
        tip = (struct wui_tk_surface_tooltip *)calloc(1u, sizeof(*tip));
        if (!tip) {
            return;
        }
        surface->impl.tooltip = tip;
    }
    advance_clock(tip, surface->impl.now_ms);
    advance_clock(tip, time_ms);
    tooltip_evaluate(surface, tip);
}

void wui_tk_surface_tooltip_dismiss(wui_tk_surface *surface) {
    struct wui_tk_surface_tooltip *tip = surface ? surface->impl.tooltip : NULL;
    if (tip && (tip->phase == TOOLTIP_PENDING || tip->phase == TOOLTIP_VISIBLE)) {
        tooltip_hide(surface, tip, TOOLTIP_SUPPRESSED, false);
    }
}

void wui_tk_surface_tooltip_cancel(wui_tk_surface *surface) {
    struct wui_tk_surface_tooltip *tip = surface ? surface->impl.tooltip : NULL;
    if (tip && tip->phase != TOOLTIP_IDLE) {
        tooltip_hide(surface, tip, TOOLTIP_IDLE, false);
    }
}

void wui_tk_surface_tooltip_forget(wui_tk_surface *surface, const wui_tk_widget *subtree) {
    struct wui_tk_surface_tooltip *tip = surface ? surface->impl.tooltip : NULL;
    if (tip && tip->owner && wui_tk_widget_is_ancestor(subtree, tip->owner)) {
        tooltip_hide(surface, tip, TOOLTIP_IDLE, false);
    }
}

void wui_tk_surface_tooltip_sync_modal(wui_tk_surface *surface, const wui_tk_widget *modal) {
    struct wui_tk_surface_tooltip *tip = surface ? surface->impl.tooltip : NULL;
    if (tip && tip->owner && modal && !wui_tk_widget_is_ancestor(modal, tip->owner)) {
        tooltip_hide(surface, tip, TOOLTIP_IDLE, false);
    }
}

void wui_tk_surface_tooltip_changed(wui_tk_surface *surface, const wui_tk_widget *widget) {
    struct wui_tk_surface_tooltip *tip = surface->impl.tooltip;
    const wui_tk_widget *hovered = surface->impl.hovered;
    bool affected = (tip && tip->owner == widget) ||
                    (hovered && wui_tk_widget_is_ancestor(widget, hovered));
    if (!affected) {
        return;
    }
    if (!tip) {
        tip = (struct wui_tk_surface_tooltip *)calloc(1u, sizeof(*tip));
        if (!tip) {
            return;
        }
        surface->impl.tooltip = tip;
    }
    /* Defer evaluation to the prepare pass: the setter can run inside an event handler,
       and evaluation can call application tooltip callbacks. */
    tip->refresh = true;
    wui_tk_surface_request_frame(surface);
}

void wui_tk_surface_tooltip_prepare(wui_tk_surface *surface) {
    struct wui_tk_surface_tooltip *tip = surface->impl.tooltip;
    if (!tip || !tip->refresh) {
        return;
    }
    if (pointer_held(surface)) {
        tip->refresh = false;
        return;
    }
    advance_clock(tip, surface->impl.now_ms);
    tooltip_evaluate(surface, tip);
}

wui_tk_widget *wui_tk_surface_tooltip_widget(const wui_tk_surface *surface) {
    const struct wui_tk_surface_tooltip *tip = surface ? surface->impl.tooltip : NULL;
    return (tip && tip->phase == TOOLTIP_VISIBLE && tip->label)
        ? wui_tk_label_widget(tip->label)
        : NULL;
}

void wui_tk_surface_tooltip_layout(wui_tk_surface *surface) {
    wui_tk_widget *widget = wui_tk_surface_tooltip_widget(surface);
    wui_tk_vec2i viewport = surface->impl.viewport;
    if (!widget || viewport.x <= 0 || viewport.y <= 0) {
        return;
    }
    if ((widget->impl.invalidation & WUI_TK_WIDGET_INVALIDATE_MEASURE) != 0u) {
        wui_tk_constraints constraints = { .max = viewport };
        (void)wui_tk_widget_measure(widget, constraints);
    }
    const struct wui_tk_surface_tooltip *tip = surface->impl.tooltip;
    float dpi_scale = wui_tk_surface_scale(surface).dpi_scale;
    wui_tk_vec2i size = wui_tk_vec2i_min(widget->measured_size, viewport);
    wui_tk_rect2i rect = wui_tk_anchor_place_below(
        tip->anchor,
        size,
        wui_tk_px(dpi_scale, TOOLTIP_BELOW_PX),
        wui_tk_sat_i32((int64_t)tip->anchor.y - wui_tk_px(dpi_scale, TOOLTIP_ABOVE_PX)),
        wui_tk_rect2i_from_pos_size(wui_tk_vec2i_make(0, 0), viewport));
    wui_tk_widget_place(widget, rect);
}

uint64_t wui_tk_surface_tooltip_tick(wui_tk_surface *surface, uint64_t now_ms) {
    struct wui_tk_surface_tooltip *tip = surface->impl.tooltip;
    if (!tip) {
        return 0u;
    }
    advance_clock(tip, now_ms);
    if (tip->phase != TOOLTIP_PENDING) {
        return 0u;
    }
    if (tip->show_at > now_ms) {
        return tip->show_at;
    }
    tooltip_show(surface, tip);
    return 0u;
}

uint64_t wui_tk_surface_tooltip_deadline(const wui_tk_surface *surface) {
    const struct wui_tk_surface_tooltip *tip = surface->impl.tooltip;
    return (tip && tip->phase == TOOLTIP_PENDING) ? tip->show_at : 0u;
}

void wui_tk_surface_tooltip_finish(wui_tk_surface *surface) {
    struct wui_tk_surface_tooltip *tip = surface->impl.tooltip;
    if (!tip) {
        return;
    }
    /* Clear the state first: destroying the label runs the surface forget path. */
    surface->impl.tooltip = NULL;
    if (tip->label) {
        wui_tk_widget_destroy(wui_tk_label_widget(tip->label));
    }
    free(tip->text);
    free(tip);
}
