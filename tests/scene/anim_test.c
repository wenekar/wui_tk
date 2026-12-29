/* Ported easing curve, tween, hover animation, color lerp/alpha, and ripple math tests. */

#include "wui_tk/anim.h"
#include "wui_tk/color.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>

static void test_easing_curves(void) {
    const wui_tk_easing curves[] = {
        WUI_TK_EASING_LINEAR,
        WUI_TK_EASING_EASE_OUT_CUBIC,
        WUI_TK_EASING_EASE_IN_OUT,
        WUI_TK_EASING_SPRING_SNAPPY,
        WUI_TK_EASING_SPRING_BOUNCY,
        WUI_TK_EASING_IN_QUAD,
        WUI_TK_EASING_OUT_QUAD,
        WUI_TK_EASING_IN_OUT_CUBIC,
        WUI_TK_EASING_OUT_EXPO,
        WUI_TK_EASING_OUT_BACK,
    };
    for (size_t i = 0; i < sizeof(curves) / sizeof(curves[0]); i++) {
        wui_tk_easing ease = curves[i];
        assert(fabsf(wui_tk_easing_eval(ease, 0.0f) - 0.0f) < 0.001f);
        assert(fabsf(wui_tk_easing_eval(ease, 1.0f) - 1.0f) < 0.001f);
        assert(wui_tk_easing_eval(ease, -0.5f) == 0.0f);
        assert(wui_tk_easing_eval(ease, 1.5f) == 1.0f);
    }

    assert(wui_tk_easing_eval(WUI_TK_EASING_EASE_OUT_CUBIC, 0.5f) > 0.7f);
    assert(wui_tk_easing_eval(WUI_TK_EASING_IN_QUAD, 0.5f) == 0.25f);
    assert(wui_tk_easing_eval(WUI_TK_EASING_OUT_QUAD, 0.5f) == 0.75f);
    assert(fabsf(wui_tk_easing_eval(WUI_TK_EASING_IN_OUT_CUBIC, 0.5f) - 0.5f) < 1e-5f);
    assert(wui_tk_easing_eval(WUI_TK_EASING_OUT_BACK, 0.7f) > 1.0f);
}

static void test_tweens_and_hover(void) {
    wui_tk_tween t = {
        .from = 10.0f,
        .to = 100.0f,
        .start_ms = 1000u,
        .duration_ms = 500u,
        .easing = WUI_TK_EASING_LINEAR,
    };

    bool finished = false;
    assert(wui_tk_tween_eval(t, 900u, &finished) == 10.0f && !finished);
    assert(wui_tk_tween_eval(t, 1000u, &finished) == 10.0f && !finished);
    assert(fabsf(wui_tk_tween_eval(t, 1250u, &finished) - 55.0f) < 0.001f && !finished);
    assert(wui_tk_tween_eval(t, 1500u, &finished) == 100.0f && finished);
    assert(wui_tk_tween_eval(t, 2000u, &finished) == 100.0f && finished);

    wui_tk_tween instant = { .from = 0.0f, .to = 50.0f, .start_ms = 1000u, .duration_ms = 0u };
    assert(wui_tk_tween_eval(instant, 1000u, &finished) == 50.0f && finished);
    assert(wui_tk_tween_eval(instant, 1001u, &finished) == 50.0f && finished);

    wui_tk_hover_anim ha = {0};
    assert(wui_tk_hover_anim_value(&ha) == 0.0f);
    wui_tk_hover_anim_set_target(&ha, 1.0f, 100u);
    assert(wui_tk_hover_anim_tick(&ha, 150u, 100u, WUI_TK_EASING_LINEAR));
    assert(fabsf(wui_tk_hover_anim_value(&ha) - 0.5f) < 1e-4f);
    assert(!wui_tk_hover_anim_tick(&ha, 200u, 100u, WUI_TK_EASING_LINEAR));
    assert(fabsf(wui_tk_hover_anim_value(&ha) - 1.0f) < 1e-4f);
}

static void test_color_lerp_and_scale_alpha(void) {
    wui_tk_color black = wui_tk_rgb(0u, 0u, 0u);
    wui_tk_color white = wui_tk_rgb(255u, 255u, 255u);
    assert(wui_tk_color_eq(wui_tk_color_lerp(black, white, 0.0f), black));
    assert(wui_tk_color_eq(wui_tk_color_lerp(black, white, 1.0f), white));

    wui_tk_color mid = wui_tk_color_lerp(black, white, 0.5f);
    assert(mid.r >= 127u && mid.r <= 128u);
    assert(mid.g >= 127u && mid.g <= 128u);
    assert(mid.b >= 127u && mid.b <= 128u);

    wui_tk_color semi = wui_tk_rgba(10u, 20u, 30u, 200u);
    assert(wui_tk_color_scale_alpha(semi, 0.5f).a == 100u);
    assert(wui_tk_color_scale_alpha(semi, -1.0f).a == 0u);
    assert(wui_tk_color_scale_alpha(semi, 2.0f).a == 200u);
}

static void test_ripple_math(void) {
    wui_tk_rect2i btn = wui_tk_rect2i_make(10, 20, 100, 40);
    wui_tk_ripple r = {0};

    wui_tk_vec2i click = wui_tk_vec2i_make(20, 30);
    wui_tk_ripple_start(&r, btn, click, wui_tk_rgba(255u, 255u, 255u, 0x80u), 1000u, 300u);
    assert(r.active);
    assert(r.max_radius > 80);

    int32_t radius = 0;
    uint8_t alpha = 0u;

    assert(wui_tk_ripple_eval(&r, 900u, &radius, &alpha));
    assert(radius == 0 && alpha == 0x80u);

    /* The ripple grows and stays fully opaque through its first half. */
    assert(wui_tk_ripple_eval(&r, 1080u, &radius, &alpha));
    int32_t early_radius = radius;
    assert(early_radius > 0 && early_radius < r.max_radius);
    assert(alpha == 0x80u);

    assert(wui_tk_ripple_eval(&r, 1150u, &radius, &alpha));
    assert(radius > early_radius && radius < r.max_radius);
    assert(alpha == 0x80u);

    /* It keeps expanding in the second half and fades only near the end. */
    int32_t mid_radius = radius;
    assert(wui_tk_ripple_eval(&r, 1240u, &radius, &alpha));
    assert(radius > mid_radius && radius <= r.max_radius);
    assert(radius - mid_radius > r.max_radius / 10);
    assert(alpha > 0u && alpha < 0x80u);

    assert(!wui_tk_ripple_eval(&r, 1300u, &radius, &alpha));
}

static void test_extreme_and_nonfinite_guards(void) {
    /* Ripple start/eval must not overflow signed 32-bit integers or float-to-int casts. */
    wui_tk_ripple r = {0};
    wui_tk_rect2i huge = wui_tk_rect2i_make(INT32_MIN / 2, INT32_MIN / 2, INT32_MAX, INT32_MAX);
    wui_tk_ripple_start(&r, huge, wui_tk_vec2i_make(INT32_MAX / 2, INT32_MAX / 2),
                        wui_tk_rgba(255u, 255u, 255u, 200u), 100u, 200u);
    assert(r.active && r.max_radius > 0);
    r.max_radius = INT32_MAX;
    int32_t radius = 0;
    uint8_t alpha = 0u;
    assert(wui_tk_ripple_eval(&r, 299u, &radius, &alpha));
    assert(radius >= 0 && radius <= INT32_MAX);

    /* Non-finite spring inputs keep state finite (dt=NAN clamps to 0 so spring stays active
     * without advancing; finite dt with non-finite desc falls back to defaults). */
    wui_tk_spring_state sp = {
        .position = 1.0f, .target = 2.0f, .velocity = 0.0f, .initialized = 1u
    };
    wui_tk_spring_desc bad_desc = {
        .omega = INFINITY, .zeta = NAN, .settle_epsilon = NAN
    };
    assert(wui_tk_spring_step(&sp, &bad_desc, NAN));
    assert(sp.position == 1.0f && sp.velocity == 0.0f);
    assert(wui_tk_spring_step(&sp, &bad_desc, 0.016f));
    assert(isfinite(sp.position) && isfinite(sp.velocity));
    assert(sp.position > 1.0f);
}

int main(void) {
    test_easing_curves();
    test_tweens_and_hover();
    test_color_lerp_and_scale_alpha();
    test_ripple_math();
    test_extreme_and_nonfinite_guards();
    printf("PASS: anim tests\n");
    return 0;
}
