/* WCAG-validating theme presets and layout metrics implementations. */

#include "wui_tk/palette.h"

#include <math.h>
#include <stdatomic.h>
#include <stddef.h>
#include <string.h>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
static SRWLOCK g_palette_theme_lock = SRWLOCK_INIT;
static void palette_theme_lock(void) { AcquireSRWLockExclusive(&g_palette_theme_lock); }
static void palette_theme_unlock(void) { ReleaseSRWLockExclusive(&g_palette_theme_lock); }
#else
#  include <pthread.h>
static pthread_mutex_t g_palette_theme_lock = PTHREAD_MUTEX_INITIALIZER;
static void palette_theme_lock(void) { pthread_mutex_lock(&g_palette_theme_lock); }
static void palette_theme_unlock(void) { pthread_mutex_unlock(&g_palette_theme_lock); }
#endif

static wui_tk_palette make_dark_base(void) {
    wui_tk_palette p;
    p.background = wui_tk_rgb(17, 17, 18);
    p.surface = wui_tk_rgb(30, 30, 31);
    p.surface_raised = wui_tk_rgb(39, 39, 41);
    p.surface_hover = wui_tk_rgb(46, 47, 50);

    p.border = wui_tk_rgb(58, 59, 62);
    p.border_strong = wui_tk_rgb(118, 120, 125);
    p.monitor = wui_tk_rgb(13, 13, 14);
    p.field = wui_tk_rgb(22, 22, 24);

    p.text_primary = wui_tk_rgb(232, 233, 235);
    p.text_secondary = wui_tk_rgb(183, 186, 191);
    p.text_muted = wui_tk_rgb(150, 153, 160);

    p.accent = wui_tk_rgb(89, 159, 255);
    p.accent_hover = wui_tk_rgb(132, 186, 255);
    p.accent_soft = wui_tk_rgba(89, 159, 255, 48);

    p.action = wui_tk_rgb(28, 88, 182);
    p.action_hover = wui_tk_rgb(35, 101, 198);
    p.action_active = wui_tk_rgb(23, 72, 149);

    p.success = wui_tk_rgb(64, 210, 140);
    p.warning = wui_tk_rgb(245, 184, 65);
    p.danger = wui_tk_rgb(255, 96, 96);

    p.window_close_hover = wui_tk_rgb(196, 43, 28);
    p.window_close_active = wui_tk_rgb(160, 36, 24);

    p.clip_selected = wui_tk_rgba(255, 255, 255, 235);
    p.clip_full = wui_tk_rgb(42, 91, 154);
    p.clip_split = wui_tk_rgb(123, 82, 46);
    p.clip_material = wui_tk_rgb(99, 66, 137);
    p.clip_sequence = wui_tk_rgb(69, 80, 99);
    p.clip_audio = wui_tk_rgb(39, 83, 68);
    p.clip_caption = wui_tk_rgb(104, 92, 44);
    p.clip_generated = wui_tk_rgb(126, 62, 104);
    p.clip_effect = wui_tk_rgb(150, 92, 40);
    p.clip_nested = wui_tk_rgb(46, 112, 116);

    p.color_labels[0] = wui_tk_rgb(112, 88, 150);
    p.color_labels[1] = wui_tk_rgb(74, 82, 150);
    p.color_labels[2] = wui_tk_rgb(24, 116, 96);
    p.color_labels[3] = wui_tk_rgb(140, 98, 146);
    p.color_labels[4] = wui_tk_rgb(30, 96, 152);
    p.color_labels[5] = wui_tk_rgb(66, 102, 40);
    p.color_labels[6] = wui_tk_rgb(152, 60, 86);
    p.color_labels[7] = wui_tk_rgb(150, 98, 34);
    p.color_labels[8] = wui_tk_rgb(100, 48, 134);
    p.color_labels[9] = wui_tk_rgb(42, 54, 150);
    p.color_labels[10] = wui_tk_rgb(28, 94, 94);
    p.color_labels[11] = wui_tk_rgb(140, 28, 100);
    p.color_labels[12] = wui_tk_rgb(128, 104, 72);
    p.color_labels[13] = wui_tk_rgb(42, 116, 48);
    p.color_labels[14] = wui_tk_rgb(100, 64, 36);
    p.color_labels[15] = wui_tk_rgb(136, 126, 30);

    p.marker_colors[0] = wui_tk_rgb(224, 74, 82);
    p.marker_colors[1] = wui_tk_rgb(235, 139, 61);
    p.marker_colors[2] = wui_tk_rgb(226, 191, 68);
    p.marker_colors[3] = wui_tk_rgb(86, 190, 112);
    p.marker_colors[4] = wui_tk_rgb(78, 187, 205);
    p.marker_colors[5] = wui_tk_rgb(82, 136, 235);
    p.marker_colors[6] = wui_tk_rgb(158, 105, 224);
    p.marker_colors[7] = wui_tk_rgb(226, 105, 168);

    p.marked_range = wui_tk_rgba(89, 159, 255, 60);
    p.waveform = wui_tk_rgb(122, 192, 161);
    return p;
}

static wui_tk_status fail_validation(wui_tk_str *out_error, wui_tk_str msg) {
    if (out_error) {
        *out_error = msg;
    }
    return WUI_TK_ERR_VALIDATION;
}

wui_tk_palette wui_tk_palette_preset(wui_tk_theme_preset preset) {
    wui_tk_palette p = make_dark_base();
    switch (preset) {
        case WUI_TK_THEME_DARK:
            return p;

        case WUI_TK_THEME_MIDNIGHT:
            p.monitor = wui_tk_rgb(10, 12, 16);
            p.background = wui_tk_rgb(14, 16, 22);
            p.surface = wui_tk_rgb(25, 29, 38);
            p.surface_raised = wui_tk_rgb(34, 39, 50);
            p.surface_hover = wui_tk_rgb(42, 48, 60);
            p.field = wui_tk_rgb(18, 21, 28);
            p.border = wui_tk_rgb(54, 62, 78);
            p.border_strong = wui_tk_rgb(122, 132, 148);
            p.text_primary = wui_tk_rgb(234, 238, 245);
            p.text_secondary = wui_tk_rgb(188, 195, 207);
            p.text_muted = wui_tk_rgb(152, 160, 174);
            p.accent = wui_tk_rgb(96, 170, 255);
            p.accent_hover = wui_tk_color_lighten(p.accent, 0.25f);
            p.accent_soft = wui_tk_color_with_alpha(p.accent, 48.0f / 255.0f);
            p.marked_range = wui_tk_color_with_alpha(p.accent, 60.0f / 255.0f);
            p.action = wui_tk_rgb(30, 96, 196);
            p.action_hover = wui_tk_rgb(40, 112, 214);
            p.action_active = wui_tk_rgb(24, 78, 162);
            return p;

        case WUI_TK_THEME_HIGH_CONTRAST:
            p.monitor = wui_tk_rgb(6, 6, 7);
            p.background = wui_tk_rgb(8, 8, 10);
            p.surface = wui_tk_rgb(18, 18, 20);
            p.surface_raised = wui_tk_rgb(26, 26, 29);
            p.surface_hover = wui_tk_rgb(36, 37, 41);
            p.field = wui_tk_rgb(12, 12, 14);
            p.border = wui_tk_rgb(88, 90, 96);
            p.border_strong = wui_tk_rgb(168, 171, 178);
            p.text_primary = wui_tk_rgb(250, 251, 252);
            p.text_secondary = wui_tk_rgb(222, 224, 229);
            p.text_muted = wui_tk_rgb(186, 189, 196);
            p.accent = wui_tk_rgb(112, 180, 255);
            p.accent_hover = wui_tk_color_lighten(p.accent, 0.25f);
            p.accent_soft = wui_tk_color_with_alpha(p.accent, 48.0f / 255.0f);
            p.marked_range = wui_tk_color_with_alpha(p.accent, 60.0f / 255.0f);
            p.action = wui_tk_rgb(34, 104, 210);
            p.action_hover = wui_tk_rgb(48, 122, 230);
            p.action_active = wui_tk_rgb(26, 84, 174);
            p.success = wui_tk_rgb(82, 228, 156);
            p.warning = wui_tk_rgb(255, 202, 82);
            p.danger = wui_tk_rgb(255, 114, 114);
            return p;

        case WUI_TK_THEME_LIGHT:
            p.monitor = wui_tk_rgb(18, 20, 24);
            p.field = wui_tk_rgb(232, 235, 240);
            p.background = wui_tk_rgb(236, 238, 242);
            p.surface = wui_tk_rgb(245, 246, 249);
            p.surface_raised = wui_tk_rgb(251, 252, 254);
            p.surface_hover = wui_tk_rgb(255, 255, 255);
            p.border = wui_tk_rgb(206, 210, 218);
            p.border_strong = wui_tk_rgb(118, 124, 136);
            p.text_primary = wui_tk_rgb(20, 22, 27);
            p.text_secondary = wui_tk_rgb(58, 63, 72);
            p.text_muted = wui_tk_rgb(92, 98, 110);
            p.accent = wui_tk_rgb(34, 108, 216);
            p.accent_hover = wui_tk_rgb(24, 88, 188);
            p.accent_soft = wui_tk_rgba(34, 108, 216, 40);
            p.marked_range = wui_tk_rgba(34, 108, 216, 52);
            p.action = wui_tk_rgb(28, 88, 182);
            p.action_hover = wui_tk_rgb(22, 74, 158);
            p.action_active = wui_tk_rgb(18, 60, 132);
            p.success = wui_tk_rgb(24, 134, 84);
            p.warning = wui_tk_rgb(168, 108, 14);
            p.danger = wui_tk_rgb(196, 48, 48);
            p.waveform = wui_tk_rgb(34, 122, 92);
            return p;
    }
    return p;
}

wui_tk_status wui_tk_palette_validate(const wui_tk_palette *palette, wui_tk_str *out_error) {
    if (!palette) {
        if (out_error) {
            *out_error = WUI_TK_LIT("palette pointer is NULL");
        }
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (out_error) {
        *out_error = wui_tk_str_from(NULL, 0);
    }

    if (palette->background.a == 0u || palette->surface.a == 0u ||
        palette->surface_raised.a == 0u || palette->surface_hover.a == 0u ||
        palette->field.a == 0u || palette->border_strong.a == 0u ||
        palette->text_primary.a == 0u || palette->text_secondary.a == 0u ||
        palette->text_muted.a == 0u) {
        return fail_validation(out_error, WUI_TK_LIT("core palette colors must be opaque"));
    }

    float lum_bg = wui_tk_relative_luminance(palette->background);
    float lum_surf = wui_tk_relative_luminance(palette->surface);
    float lum_raised = wui_tk_relative_luminance(palette->surface_raised);
    float lum_hover = wui_tk_relative_luminance(palette->surface_hover);
    float lum_field = wui_tk_relative_luminance(palette->field);

    if (!(lum_bg < lum_surf)) {
        return fail_validation(out_error, WUI_TK_LIT("background must be darker than surface"));
    }
    if (!(lum_surf < lum_raised)) {
        return fail_validation(out_error, WUI_TK_LIT("surface must be darker than surface_raised"));
    }
    if (!(lum_raised < lum_hover)) {
        return fail_validation(out_error, WUI_TK_LIT("surface_raised must be darker than surface_hover"));
    }
    if (!(lum_field < lum_surf)) {
        return fail_validation(out_error, WUI_TK_LIT("field must be darker than surface"));
    }

    if (wui_tk_contrast_ratio(palette->border_strong, palette->surface_hover) < 3.0f) {
        return fail_validation(out_error, WUI_TK_LIT("border_strong contrast against surface_hover is below 3.0:1"));
    }
    if (wui_tk_contrast_ratio(palette->border_strong, palette->surface_raised) < 3.0f) {
        return fail_validation(out_error, WUI_TK_LIT("border_strong contrast against surface_raised is below 3.0:1"));
    }
    if (wui_tk_contrast_ratio(palette->border_strong, palette->surface) < 3.0f) {
        return fail_validation(out_error, WUI_TK_LIT("border_strong contrast against surface is below 3.0:1"));
    }

    float lum_primary = wui_tk_relative_luminance(palette->text_primary);
    float lum_secondary = wui_tk_relative_luminance(palette->text_secondary);
    float lum_muted = wui_tk_relative_luminance(palette->text_muted);

    if (lum_primary > lum_surf) {
        if (wui_tk_contrast_ratio(palette->text_muted, palette->surface_hover) < 4.5f) {
            return fail_validation(out_error, WUI_TK_LIT("text_muted contrast against surface_hover is below 4.5:1"));
        }
        if (!(lum_muted < lum_secondary)) {
            return fail_validation(out_error, WUI_TK_LIT("text_muted must be darker than text_secondary"));
        }
        if (!(lum_secondary < lum_primary)) {
            return fail_validation(out_error, WUI_TK_LIT("text_secondary must be darker than text_primary"));
        }
    } else if (lum_primary < lum_surf) {
        if (wui_tk_contrast_ratio(palette->text_muted, palette->background) < 4.5f ||
            wui_tk_contrast_ratio(palette->text_muted, palette->surface) < 4.5f ||
            wui_tk_contrast_ratio(palette->text_muted, palette->surface_hover) < 4.5f) {
            return fail_validation(out_error, WUI_TK_LIT("text_muted contrast against light surfaces is below 4.5:1"));
        }
        if (!(lum_primary < lum_secondary)) {
            return fail_validation(out_error, WUI_TK_LIT("text_primary must be darker than text_secondary in light theme"));
        }
        if (!(lum_secondary < lum_muted)) {
            return fail_validation(out_error, WUI_TK_LIT("text_secondary must be darker than text_muted in light theme"));
        }
    } else {
        return fail_validation(out_error, WUI_TK_LIT("text_primary matches surface luminance"));
    }

    const wui_tk_color white = wui_tk_rgb(255, 255, 255);
    const wui_tk_color clip_colors[9] = {
        palette->clip_full,
        palette->clip_split,
        palette->clip_material,
        palette->clip_sequence,
        palette->clip_audio,
        palette->clip_caption,
        palette->clip_generated,
        palette->clip_effect,
        palette->clip_nested
    };
    for (size_t i = 0; i < sizeof(clip_colors) / sizeof(clip_colors[0]); i++) {
        if (wui_tk_contrast_ratio(white, clip_colors[i]) < 4.0f) {
            return fail_validation(out_error, WUI_TK_LIT("clip color contrast against white label is below 4.0:1"));
        }
    }
    for (size_t i = 0; i < sizeof(palette->color_labels) / sizeof(palette->color_labels[0]); i++) {
        if (wui_tk_contrast_ratio(white, palette->color_labels[i]) < 4.0f) {
            return fail_validation(out_error, WUI_TK_LIT("color_labels entry contrast against white label is below 4.0:1"));
        }
    }

    return WUI_TK_OK;
}

wui_tk_str wui_tk_theme_preset_name(wui_tk_theme_preset preset) {
    switch (preset) {
        case WUI_TK_THEME_DARK:
            return WUI_TK_LIT("dark");
        case WUI_TK_THEME_MIDNIGHT:
            return WUI_TK_LIT("midnight");
        case WUI_TK_THEME_HIGH_CONTRAST:
            return WUI_TK_LIT("high-contrast");
        case WUI_TK_THEME_LIGHT:
            return WUI_TK_LIT("light");
    }
    return WUI_TK_LIT("dark");
}

bool wui_tk_theme_preset_parse(wui_tk_str name, wui_tk_theme_preset *out_preset) {
    if (!out_preset) {
        return false;
    }
    wui_tk_str trimmed = wui_tk_str_trim(name);
    if (wui_tk_str_eq_ignore_case(trimmed, WUI_TK_LIT("dark"))) {
        *out_preset = WUI_TK_THEME_DARK;
        return true;
    }
    if (wui_tk_str_eq_ignore_case(trimmed, WUI_TK_LIT("midnight"))) {
        *out_preset = WUI_TK_THEME_MIDNIGHT;
        return true;
    }
    if (wui_tk_str_eq_ignore_case(trimmed, WUI_TK_LIT("high-contrast")) ||
        wui_tk_str_eq_ignore_case(trimmed, WUI_TK_LIT("high_contrast"))) {
        *out_preset = WUI_TK_THEME_HIGH_CONTRAST;
        return true;
    }
    if (wui_tk_str_eq_ignore_case(trimmed, WUI_TK_LIT("light"))) {
        *out_preset = WUI_TK_THEME_LIGHT;
        return true;
    }
    return false;
}

wui_tk_metrics wui_tk_metrics_default(float scale) {
    wui_tk_metrics m;
    m.body_size = 13.0f;
    m.small_size = 12.0f;
    m.title_size = 16.0f;
    m.hero_size = 24.0f;
    m.top_bar_height = 46.0f;
    m.panel_header_height = 32.0f;
    m.panel_gap = 6.0f;
    m.frame_padding_x = 10.0f;
    m.frame_padding_y = 5.0f;
    m.frame_rounding = 5.0f;
    m.scale = (scale > 0.0f) ? scale : 1.0f;
    return m;
}

float wui_tk_metrics_frame_height(const wui_tk_metrics *metrics) {
    wui_tk_metrics m = metrics ? *metrics : wui_tk_metrics_default(1.0f);
    float scale = (m.scale > 0.0f) ? m.scale : 1.0f;
    return roundf(m.body_size * scale) + 2.0f * roundf(m.frame_padding_y * scale);
}

static void palette_builder_ensure_init(wui_tk_palette_builder *b) {
    if (b && !b->initialized) {
        b->palette = make_dark_base();
        b->derive_accent = false;
        b->has_explicit_accent_derived = false;
        b->initialized = true;
    }
}

void wui_tk_palette_builder_init(
    wui_tk_palette_builder *builder,
    const wui_tk_palette *base) {
    if (!builder) {
        return;
    }
    builder->palette = base ? *base : make_dark_base();
    builder->derive_accent = false;
    builder->has_explicit_accent_derived = false;
    builder->initialized = true;
}

wui_tk_palette_builder *wui_tk_palette_builder_surfaces(
    wui_tk_palette_builder *builder,
    wui_tk_color background,
    wui_tk_color surface,
    wui_tk_color surface_raised) {
    if (!builder) {
        return NULL;
    }
    palette_builder_ensure_init(builder);
    builder->palette.background = background;
    builder->palette.surface = surface;
    builder->palette.surface_raised = surface_raised;
    return builder;
}

wui_tk_palette_builder *wui_tk_palette_builder_surface_hover(
    wui_tk_palette_builder *builder,
    wui_tk_color hover) {
    if (!builder) {
        return NULL;
    }
    palette_builder_ensure_init(builder);
    builder->palette.surface_hover = hover;
    return builder;
}

wui_tk_palette_builder *wui_tk_palette_builder_field(
    wui_tk_palette_builder *builder,
    wui_tk_color field) {
    if (!builder) {
        return NULL;
    }
    palette_builder_ensure_init(builder);
    builder->palette.field = field;
    return builder;
}

wui_tk_palette_builder *wui_tk_palette_builder_monitor(
    wui_tk_palette_builder *builder,
    wui_tk_color monitor) {
    if (!builder) {
        return NULL;
    }
    palette_builder_ensure_init(builder);
    builder->palette.monitor = monitor;
    return builder;
}

wui_tk_palette_builder *wui_tk_palette_builder_borders(
    wui_tk_palette_builder *builder,
    wui_tk_color border,
    wui_tk_color border_strong) {
    if (!builder) {
        return NULL;
    }
    palette_builder_ensure_init(builder);
    builder->palette.border = border;
    builder->palette.border_strong = border_strong;
    return builder;
}

wui_tk_palette_builder *wui_tk_palette_builder_text(
    wui_tk_palette_builder *builder,
    wui_tk_color primary,
    wui_tk_color secondary,
    wui_tk_color muted) {
    if (!builder) {
        return NULL;
    }
    palette_builder_ensure_init(builder);
    builder->palette.text_primary = primary;
    builder->palette.text_secondary = secondary;
    builder->palette.text_muted = muted;
    return builder;
}

wui_tk_palette_builder *wui_tk_palette_builder_accent(
    wui_tk_palette_builder *builder,
    wui_tk_color accent) {
    if (!builder) {
        return NULL;
    }
    palette_builder_ensure_init(builder);
    builder->palette.accent = accent;
    builder->derive_accent = true;
    return builder;
}

wui_tk_palette_builder *wui_tk_palette_builder_accent_derived(
    wui_tk_palette_builder *builder,
    wui_tk_color hover,
    wui_tk_color soft,
    wui_tk_color marked_range) {
    if (!builder) {
        return NULL;
    }
    palette_builder_ensure_init(builder);
    builder->palette.accent_hover = hover;
    builder->palette.accent_soft = soft;
    builder->palette.marked_range = marked_range;
    builder->has_explicit_accent_derived = true;
    return builder;
}

wui_tk_palette_builder *wui_tk_palette_builder_actions(
    wui_tk_palette_builder *builder,
    wui_tk_color action,
    wui_tk_color hover,
    wui_tk_color active) {
    if (!builder) {
        return NULL;
    }
    palette_builder_ensure_init(builder);
    builder->palette.action = action;
    builder->palette.action_hover = hover;
    builder->palette.action_active = active;
    return builder;
}

wui_tk_palette_builder *wui_tk_palette_builder_semantics(
    wui_tk_palette_builder *builder,
    wui_tk_color success,
    wui_tk_color warning,
    wui_tk_color danger) {
    if (!builder) {
        return NULL;
    }
    palette_builder_ensure_init(builder);
    builder->palette.success = success;
    builder->palette.warning = warning;
    builder->palette.danger = danger;
    return builder;
}

wui_tk_palette_builder *wui_tk_palette_builder_clip_colors(
    wui_tk_palette_builder *builder,
    wui_tk_color full,
    wui_tk_color split,
    wui_tk_color material,
    wui_tk_color sequence,
    wui_tk_color audio) {
    if (!builder) {
        return NULL;
    }
    palette_builder_ensure_init(builder);
    builder->palette.clip_full = full;
    builder->palette.clip_split = split;
    builder->palette.clip_material = material;
    builder->palette.clip_sequence = sequence;
    builder->palette.clip_audio = audio;
    return builder;
}

wui_tk_palette_builder *wui_tk_palette_builder_color_label(
    wui_tk_palette_builder *builder,
    size_t index,
    wui_tk_color color) {
    if (!builder) {
        return NULL;
    }
    palette_builder_ensure_init(builder);
    if (index < sizeof(builder->palette.color_labels) / sizeof(builder->palette.color_labels[0])) {
        builder->palette.color_labels[index] = color;
    }
    return builder;
}

wui_tk_status wui_tk_palette_builder_build(
    const wui_tk_palette_builder *builder,
    wui_tk_palette *out_palette,
    wui_tk_str *out_error) {
    if (!builder || !out_palette) {
        if (out_error) {
            *out_error = WUI_TK_LIT("invalid palette builder argument");
        }
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_palette p = builder->initialized ? builder->palette : make_dark_base();
    if (builder->derive_accent && !builder->has_explicit_accent_derived) {
        p.accent_hover = wui_tk_color_lighten(p.accent, 0.25f);
        p.accent_soft = wui_tk_color_with_alpha(p.accent, 48.0f / 255.0f);
        p.marked_range = wui_tk_color_with_alpha(p.accent, 60.0f / 255.0f);
    }
    wui_tk_status st = wui_tk_palette_validate(&p, out_error);
    if (st != WUI_TK_OK) {
        return st;
    }
    *out_palette = p;
    return WUI_TK_OK;
}

static wui_tk_palette g_theme_palette;
static bool g_theme_initialized = false;
static atomic_uint_fast64_t g_theme_epoch = 1;
static float g_theme_scale = 1.0f;

static void theme_ensure_init_locked(void) {
    if (!g_theme_initialized) {
        g_theme_palette = make_dark_base();
        g_theme_initialized = true;
    }
}

wui_tk_palette wui_tk_theme_get(void) {
    palette_theme_lock();
    theme_ensure_init_locked();
    wui_tk_palette copy = g_theme_palette;
    palette_theme_unlock();
    return copy;
}

void wui_tk_theme_set(const wui_tk_palette *palette) {
    if (!palette) {
        return;
    }
    palette_theme_lock();
    theme_ensure_init_locked();
    g_theme_palette = *palette;
    atomic_fetch_add_explicit(&g_theme_epoch, 1u, memory_order_release);
    palette_theme_unlock();
}

wui_tk_status wui_tk_theme_apply_palette(
    const wui_tk_palette *palette,
    wui_tk_str *out_error) {
    wui_tk_status st = wui_tk_palette_validate(palette, out_error);
    if (st != WUI_TK_OK) {
        return st;
    }
    wui_tk_theme_set(palette);
    return WUI_TK_OK;
}

void wui_tk_theme_apply_preset(wui_tk_theme_preset preset) {
    wui_tk_palette p = wui_tk_palette_preset(preset);
    wui_tk_theme_set(&p);
}

uint64_t wui_tk_theme_epoch(void) {
    return (uint64_t)atomic_load_explicit(&g_theme_epoch, memory_order_acquire);
}

void wui_tk_theme_set_scale(float scale) {
    palette_theme_lock();
    g_theme_scale = (scale > 0.0f && isfinite(scale)) ? scale : 1.0f;
    palette_theme_unlock();
}

float wui_tk_theme_scale(void) {
    palette_theme_lock();
    float s = g_theme_scale;
    palette_theme_unlock();
    return s;
}

float wui_tk_theme_px(float pixels) {
    return pixels * wui_tk_theme_scale();
}

float wui_tk_theme_frame_height(void) {
    wui_tk_metrics m = wui_tk_metrics_default(wui_tk_theme_scale());
    return wui_tk_metrics_frame_height(&m);
}

wui_tk_metrics wui_tk_theme_metrics(void) {
    return wui_tk_metrics_default(wui_tk_theme_scale());
}
