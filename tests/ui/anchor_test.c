#include "wui_tk/view.h"

#include <assert.h>
#include <limits.h>
#include <stdio.h>

#define PT(ax, ay) wui_tk_vec2i_make((ax), (ay))
#define EXT(ax, ay, aw, ah) wui_tk_rect2i_make((ax), (ay), (aw), (ah))

static void test_below_with_room(void) {
    wui_tk_rect2i r = wui_tk_anchor_place_below(
        PT(10, 20), PT(40, 12), 16, 20, EXT(0, 0, 200, 200));
    assert(r.x == 10 && r.y == 36);
    assert(r.width == 40 && r.height == 12);
}

static void test_below_clamps_cross_axis(void) {
    wui_tk_rect2i r = wui_tk_anchor_place_below(
        PT(195, 10), PT(40, 12), 16, 10, EXT(0, 0, 200, 200));
    assert(r.x == 160 && r.y == 26);

    r = wui_tk_anchor_place_below(
        PT(30, 10), PT(80, 12), 16, 10, EXT(5, 0, 50, 200));
    assert(r.x == 5);

    r = wui_tk_anchor_place_below(
        PT(2, 10), PT(40, 12), 16, 10, EXT(5, 0, 200, 200));
    assert(r.x == 5);
}

static void test_below_flips_above(void) {
    wui_tk_rect2i r = wui_tk_anchor_place_below(
        PT(10, 190), PT(40, 12), 16, 190, EXT(0, 0, 200, 200));
    assert(r.y == 178);
    assert(wui_tk_rect2i_end(r).y == 190);

    r = wui_tk_anchor_place_below(
        PT(10, 8), PT(40, 30), 16, 8, EXT(0, 0, 100, 20));
    assert(r.y == 0);

    r = wui_tk_anchor_place_below(
        PT(10, 250), PT(40, 12), 16, 250, EXT(0, 0, 200, 200));
    assert(r.y == 238);
}

static void test_below_empty_extent(void) {
    wui_tk_rect2i r = wui_tk_anchor_place_below(
        PT(500, 500), PT(40, 12), 16, 500, EXT(0, 0, 0, 0));
    assert(r.x == 500 && r.y == 516);

    r = wui_tk_anchor_place_below(
        PT(10, INT_MAX), PT(40, 12), 16, INT_MAX, EXT(0, 0, 0, 0));
    assert(r.y == INT_MAX);
}

static void test_right_with_room(void) {
    wui_tk_rect2i r = wui_tk_anchor_place_right(
        PT(50, 10), PT(30, 20), 0, 50, PT(200, 100));
    assert(r.x == 50 && r.y == 10);

    r = wui_tk_anchor_place_right(
        PT(50, 10), PT(30, 20), 4, -1, PT(200, 100));
    assert(r.x == 54);
}

static void test_right_flips_left(void) {
    wui_tk_rect2i r = wui_tk_anchor_place_right(
        PT(190, 10), PT(60, 20), 0, 180, PT(200, 100));
    assert(r.x == 120);
    assert(wui_tk_rect2i_end(r).x == 180);

    r = wui_tk_anchor_place_right(
        PT(190, 10), PT(60, 20), 0, 30, PT(200, 100));
    assert(r.x == 0);
}

static void test_right_flip_disabled(void) {
    wui_tk_rect2i r = wui_tk_anchor_place_right(
        PT(190, 10), PT(60, 20), 0, -1, PT(200, 100));
    assert(r.x == 140);
}

static void test_right_clamps_axes(void) {
    wui_tk_rect2i r = wui_tk_anchor_place_right(
        PT(50, 90), PT(30, 20), 0, -1, PT(200, 100));
    assert(r.x == 50 && r.y == 80);

    r = wui_tk_anchor_place_right(
        PT(-10, -5), PT(30, 20), 0, -1, PT(200, 100));
    assert(r.x == 0 && r.y == 0);
}

static void test_right_degenerate_extent(void) {
    wui_tk_rect2i r = wui_tk_anchor_place_right(
        PT(50, 50), PT(30, 20), 0, -1, PT(0, 0));
    assert(r.x == 0 && r.y == 0);

    r = wui_tk_anchor_place_right(
        PT(50, 50), PT(30, 20), 0, 40, PT(0, 0));
    assert(r.x == 0 && r.y == 0);

    r = wui_tk_anchor_place_right(
        PT(50, 50), PT(30, 20), 0, -1, PT(200, 0));
    assert(r.x == 50 && r.y == 0);
}

int main(void) {
    test_below_with_room();
    test_below_clamps_cross_axis();
    test_below_flips_above();
    test_below_empty_extent();
    test_right_with_room();
    test_right_flips_left();
    test_right_flip_disabled();
    test_right_clamps_axes();
    test_right_degenerate_extent();

    printf("PASS: anchor tests\n");
    return 0;
}
