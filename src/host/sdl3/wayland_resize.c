/* Wayland interactive resize presentation pacer wrapping SDL3 property contract. */

#include "wui_tk/host_sdl3.h"

#include <SDL3/SDL.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef void (*wr_feedback_fn)(SDL_Window *, Sint64);

typedef struct wr_prop_names {
    const char *feedback_request;
    const char *tracking;
    const char *early;
    const char *interactive;
    const char *presented;
    const char *sampled;
    const char *period;
    const char *unphased;
    const char *missed_target;
} wr_prop_names;

static const wr_prop_names WR_PROPS_WUI_TK = {
    "SDL.window.wayland.wui_tk.resize_feedback_request",
    "SDL.window.wayland.wui_tk.resize_tracking",
    "SDL.window.wayland.wui_tk.resize_early",
    "SDL.window.wayland.wui_tk.resize_interactive",
    "SDL.window.wayland.wui_tk.resize_presented_ns",
    "SDL.window.wayland.wui_tk.resize_sampled_ns",
    "SDL.window.wayland.wui_tk.resize_period_ns",
    "SDL.window.wayland.wui_tk.resize_unphased",
    "SDL.window.wayland.wui_tk.resize_missed_target_ns"
};

static const wr_prop_names WR_PROPS_AUTOEDIT = {
    "SDL.window.wayland.autoedit.resize_feedback_request",
    "SDL.window.wayland.autoedit.resize_tracking",
    "SDL.window.wayland.autoedit.resize_early",
    "SDL.window.wayland.autoedit.resize_interactive",
    "SDL.window.wayland.autoedit.resize_presented_ns",
    "SDL.window.wayland.autoedit.resize_sampled_ns",
    "SDL.window.wayland.autoedit.resize_period_ns",
    "SDL.window.wayland.autoedit.resize_unphased",
    "SDL.window.wayland.autoedit.resize_missed_target_ns"
};

struct wui_tk_wayland_resize_impl {
    SDL_Window *window;
    wr_feedback_fn request_feedback;
    const wr_prop_names *names;
    SDL_PropertiesID properties;
    uint64_t invalidated_at_ns;
    uint64_t ignore_miss_through_ns;
    uint64_t last_period_ns;
    uint64_t cached_display_period_ns;
    uint64_t last_unphased_presentation_ns;
    uint8_t display_period_valid;
    uint8_t legacy_unphased_drag;
    uint8_t early_resize;
    wui_tk_resize_pacer pacer;
};

static uint64_t wr_display_period_ns(SDL_Window *window) {
    if (!window) {
        return 0u;
    }
    const SDL_DisplayMode *mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window));
    if (!mode || !isfinite(mode->refresh_rate) || mode->refresh_rate < 10.0f || mode->refresh_rate > 1000.0f) {
        return 0u;
    }
    double ns = 1e9 / (double)mode->refresh_rate;
    return ns > 0.0 ? (uint64_t)llround(ns) : 0u;
}

static void wr_set_early_resize(struct wui_tk_wayland_resize_impl *im, bool enabled) {
    uint8_t want = enabled ? 1u : 0u;
    if (want != im->early_resize && im->properties && im->names &&
        SDL_SetBooleanProperty(im->properties, im->names->early, enabled)) {
        im->early_resize = want;
    }
}

wui_tk_status wui_tk_wayland_resize_init(
    wui_tk_wayland_resize *wr,
    struct SDL_Window *window,
    bool mailbox) {
    if (!wr) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (wr->impl) {
        wui_tk_wayland_resize_destroy(wr);
    }
    const char *driver = SDL_GetCurrentVideoDriver();
    if (!mailbox || !window || !driver || strcmp(driver, "wayland") != 0) {
        return WUI_TK_OK;
    }
    SDL_PropertiesID props = SDL_GetWindowProperties(window);
    if (!props) {
        return WUI_TK_OK;
    }

    /* Probe primary wui_tk property namespace first, then fall back to AutoEdit patch namespace. */
    const wr_prop_names *chosen = &WR_PROPS_WUI_TK;
    const wr_feedback_fn *req = (const wr_feedback_fn *)SDL_GetPointerProperty(props, chosen->feedback_request, NULL);
    if (!req) {
        chosen = &WR_PROPS_AUTOEDIT;
        req = (const wr_feedback_fn *)SDL_GetPointerProperty(props, chosen->feedback_request, NULL);
    }
    if (!req || !SDL_SetBooleanProperty(props, chosen->tracking, true)) {
        return WUI_TK_OK;
    }

    struct wui_tk_wayland_resize_impl *im =
        (struct wui_tk_wayland_resize_impl *)calloc(1u, sizeof(*im));
    if (!im) {
        SDL_ClearProperty(props, chosen->tracking);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    im->window = window;
    im->request_feedback = *req;
    im->names = chosen;
    im->properties = props;
    wr->impl = im;
    return WUI_TK_OK;
}

void wui_tk_wayland_resize_destroy(wui_tk_wayland_resize *wr) {
    if (!wr || !wr->impl) {
        return;
    }
    struct wui_tk_wayland_resize_impl *im = wr->impl;
    if (im->properties && im->names) {
        wr_set_early_resize(im, false);
        SDL_ClearProperty(im->properties, im->names->tracking);
    }
    free(im);
    wr->impl = NULL;
}

bool wui_tk_wayland_resize_is_active(const wui_tk_wayland_resize *wr) {
    return wr && wr->impl && wr->impl->properties != 0;
}

int32_t wui_tk_wayland_resize_wait_ms(const wui_tk_wayland_resize *wr) {
    if (!wr || !wr->impl || !wr->impl->properties || !wr->impl->pacer.has_cutoff) {
        return 0;
    }
    return wui_tk_resize_pacer_wait_ms(&wr->impl->pacer, (uint64_t)SDL_GetTicksNS());
}

int32_t wui_tk_wayland_resize_update(wui_tk_wayland_resize *wr, bool size_pending) {
    if (!wr || !wr->impl || !wr->impl->properties) {
        return 0;
    }
    struct wui_tk_wayland_resize_impl *im = wr->impl;
    const wr_prop_names *nm = im->names;

    if (!size_pending && !im->early_resize && !im->legacy_unphased_drag && !im->pacer.has_cutoff) {
        if (!SDL_GetBooleanProperty(im->properties, nm->interactive, false)) {
            return 0;
        }
    }

    uint64_t now = (uint64_t)SDL_GetTicksNS();
    Sint64 raw_pres = SDL_GetNumberProperty(im->properties, nm->presented, 0);
    Sint64 raw_per = SDL_GetNumberProperty(im->properties, nm->period, 0);
    Sint64 raw_samp = SDL_GetNumberProperty(im->properties, nm->sampled, 0);

    wui_tk_resize_timing timing = {0};
    timing.presented_ns = raw_pres > 0 ? (uint64_t)raw_pres : 0u;
    timing.period_ns = raw_per > 0 ? (uint64_t)raw_per : 0u;
    timing.sampled_ns = raw_samp > 0 ? (uint64_t)raw_samp : 0u;

    bool current_output = timing.presented_ns > im->invalidated_at_ns &&
        (timing.sampled_ns == 0u || timing.sampled_ns > im->invalidated_at_ns);
    bool interactive = SDL_GetBooleanProperty(im->properties, nm->interactive, false);
    bool unphased = SDL_GetBooleanProperty(im->properties, nm->unphased, false);
    bool legacy_unphased = unphased && timing.period_ns == 0u;
    if (legacy_unphased && current_output) {
        im->last_unphased_presentation_ns = timing.presented_ns;
    }

    bool recent_unphased = im->last_unphased_presentation_ns > im->invalidated_at_ns &&
        now >= im->last_unphased_presentation_ns &&
        (now - im->last_unphased_presentation_ns) < UINT64_C(250000000);
    im->legacy_unphased_drag = (interactive && (im->legacy_unphased_drag ||
        (legacy_unphased && current_output) || recent_unphased)) ? 1u : 0u;

    timing.variable = (unphased || im->legacy_unphased_drag != 0u) ? 1u : 0u;
    if (legacy_unphased || im->legacy_unphased_drag != 0u) {
        if (!im->display_period_valid) {
            im->cached_display_period_ns = wr_display_period_ns(im->window);
            im->display_period_valid = 1u;
        }
        timing.period_ns = im->cached_display_period_ns;
    }

    bool usable = current_output && wui_tk_resize_timing_is_fresh(timing, now) &&
        wui_tk_resize_pacer_has_budget(&im->pacer, timing.period_ns);
    if (timing.period_ns != im->last_period_ns) {
        im->last_period_ns = timing.period_ns;
        wui_tk_resize_pacer_reset(&im->pacer);
        im->ignore_miss_through_ns = now;
    }

    Sint64 raw_missed = SDL_GetNumberProperty(im->properties, nm->missed_target, 0);
    uint64_t missed = raw_missed > 0 ? (uint64_t)raw_missed : 0u;
    if (usable && !timing.variable && missed > im->ignore_miss_through_ns &&
        missed > im->invalidated_at_ns && missed <= timing.presented_ns &&
        (timing.presented_ns - missed) <= 2u * timing.period_ns) {
        wui_tk_resize_pacer_note_missed_refresh(&im->pacer);
        im->ignore_miss_through_ns = now;
    }

    wr_set_early_resize(im, usable && (timing.variable != 0u || wui_tk_resize_pacer_can_schedule(&im->pacer)));
    wui_tk_resize_pacer_update(&im->pacer, now, timing, usable && im->early_resize != 0u && interactive, size_pending);
    return wui_tk_resize_pacer_wait_ms(&im->pacer, now);
}

void wui_tk_wayland_resize_invalidate_timing(wui_tk_wayland_resize *wr) {
    if (!wr || !wr->impl || !wr->impl->properties) {
        return;
    }
    struct wui_tk_wayland_resize_impl *im = wr->impl;
    im->invalidated_at_ns = (uint64_t)SDL_GetTicksNS();
    im->last_period_ns = 0u;
    im->cached_display_period_ns = 0u;
    im->display_period_valid = 0u;
    im->last_unphased_presentation_ns = 0u;
    im->legacy_unphased_drag = 0u;
    wui_tk_resize_pacer_reset(&im->pacer);
    wr_set_early_resize(im, false);
}

const char *wui_tk_wayland_resize_begin_frame(wui_tk_wayland_resize *wr, bool size_pending) {
    if (!wr || !wr->impl || !wr->impl->request_feedback) {
        return NULL;
    }
    struct wui_tk_wayland_resize_impl *im = wr->impl;
    bool scheduled = size_pending && im->pacer.has_cutoff != 0u;
    uint64_t target_ns = 0u;
    bool has_target = size_pending && wui_tk_resize_pacer_begin_frame(&im->pacer, (uint64_t)SDL_GetTicksNS(), &target_ns);
    im->request_feedback(im->window, has_target ? (Sint64)target_ns : (Sint64)0);
    return scheduled ? (im->pacer.variable != 0u ? "resize-vrr-frame" : "resize-fixed-frame") : NULL;
}

void wui_tk_wayland_resize_end_frame(wui_tk_wayland_resize *wr, uint64_t elapsed_ns) {
    if (!wr || !wr->impl || !wr->impl->request_feedback) {
        return;
    }
    wui_tk_resize_pacer_record_cost(&wr->impl->pacer, elapsed_ns);
}
