/* Ported pixel-space scene builder, scope hashing, and incremental damage tracker tests. */

#include "wui_tk/damage.h"
#include "wui_tk/scene.h"
#include "wui_tk/ui.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static wui_tk_rect2i r_at(int32_t x, int32_t y, int32_t w, int32_t h) {
    return wui_tk_rect2i_make(x, y, w, h);
}

static wui_tk_color argb(uint32_t v) {
    return wui_tk_color_from_argb32(v);
}

static void scene_builder_bounds_test(void) {
    wui_tk_scene s = {0};
    assert(s.op_count == 0u && !s.overflow);

    assert(wui_tk_scene_push_clip_px(&s, r_at(0, 0, 10, 10)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&s, r_at(1, 1, 4, 4), argb(0xFF00FF00u)) == WUI_TK_OK);
    assert(wui_tk_scene_pop_clip_px(&s) == WUI_TK_OK);
    assert(s.op_count == 3u && !s.overflow && wui_tk_scene_is_valid(&s));

    assert(wui_tk_scene_pop_clip_px(&s) != WUI_TK_OK);
    assert(s.overflow);

    assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    for (int i = 0; i < 20000; i++) {
        assert(wui_tk_scene_add_rect_px(&s, r_at(0, 0, 1, 1), argb(0u)) == WUI_TK_OK);
    }
    assert(s.op_count == 20000u && wui_tk_scene_is_valid(&s));
    assert(!wui_tk_scene_op_draws(&s.ops[0]));

    assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    for (int i = 0; i < 100; i++) {
        assert(wui_tk_scene_push_clip_px(&s, r_at(0, 0, 9, 9)) == WUI_TK_OK);
    }
    for (int i = 0; i < 100; i++) {
        assert(wui_tk_scene_pop_clip_px(&s) == WUI_TK_OK);
    }
    assert(wui_tk_scene_is_valid(&s));

    assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_add_grid_text_px(
        &s, r_at(0, 0, 8, 16),
        (wui_tk_grid_text_style){ .advance = 8, .cell_h = 16 },
        argb(0xFFFFFFFFu), WUI_TK_LIT("ab")) == WUI_TK_OK);
    assert(s.ops[0].kind == WUI_TK_OP_GRID_TEXT && s.ops[0].data_count == 2u);
    wui_tk_str t = wui_tk_scene_op_text(&s, &s.ops[0]);
    assert(wui_tk_str_eq(t, WUI_TK_LIT("ab")));

    assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    static char text[100000];
    memset(text, 'x', sizeof(text));
    assert(wui_tk_scene_add_grid_text_px(
        &s, r_at(0, 0, 1, 1),
        (wui_tk_grid_text_style){ .advance = 1, .cell_h = 1 },
        argb(0u), wui_tk_str_from(text, sizeof(text))) == WUI_TK_OK);
    assert(wui_tk_scene_add_grid_text_px(
        &s, r_at(0, 0, 1, 1),
        (wui_tk_grid_text_style){ .advance = 1, .cell_h = 1 },
        argb(0u), WUI_TK_LIT("y")) == WUI_TK_OK);
    assert(s.text_len == sizeof(text) + 1u && wui_tk_scene_is_valid(&s));
    assert(wui_tk_str_eq(wui_tk_scene_op_text(&s, &s.ops[1]), WUI_TK_LIT("y")));

    assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_push_clip_px(&s, r_at(0, 0, 2, 2)) == WUI_TK_OK);
    assert(!wui_tk_scene_is_valid(&s));
    wui_tk_scene_destroy(&s);
}

static void scene_node_origin_test(void) {
    static int owner;
    wui_tk_scene s = {0};
    assert(wui_tk_scene_begin_node(&s, &owner, wui_tk_vec2i_make(100, 50)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&s, r_at(1, 2, 3, 4), argb(0xFF000000u)) == WUI_TK_OK);
    assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&s, r_at(1, 2, 3, 4), argb(0xFF000000u)) == WUI_TK_OK);
    assert(wui_tk_scene_is_valid(&s));
    assert(s.ops[0].bounds_px.x == 101 && s.ops[0].bounds_px.y == 52);
    assert(s.ops[1].bounds_px.x == 1 && s.ops[1].bounds_px.y == 2);

    assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_begin_node(&s, &owner, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
    assert(!wui_tk_scene_is_valid(&s));
    assert(wui_tk_scene_push_clip_px(&s, r_at(0, 0, 4, 4)) == WUI_TK_OK);
    assert(wui_tk_scene_end_scope(&s) != WUI_TK_OK);
    assert(s.overflow);
    wui_tk_scene_destroy(&s);
}

static bool damage_covers(const wui_tk_damage *d, wui_tk_rect2i r) {
    if (wui_tk_damage_is_all(d)) {
        return true;
    }
    for (int32_t i = 0; i < d->count; i++) {
        wui_tk_rect2i dr = d->rects[i];
        if (dr.x <= r.x && dr.y <= r.y &&
            dr.x + dr.width >= r.x + r.width &&
            dr.y + dr.height >= r.y + r.height) {
            return true;
        }
    }
    return false;
}

static bool damage_touches(const wui_tk_damage *d, wui_tk_rect2i r) {
    return wui_tk_damage_intersects(d, r);
}

static void emit_two(wui_tk_scene *s, wui_tk_rect2i ra, wui_tk_rect2i rb, bool with_b) {
    static int a, b;
    assert(wui_tk_scene_reset(s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_begin_node(s, &a, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(s, ra, argb(0xFF112233u)) == WUI_TK_OK);
    assert(wui_tk_scene_end_scope(s) == WUI_TK_OK);
    if (with_b) {
        assert(wui_tk_scene_begin_node(s, &b, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
        assert(wui_tk_scene_add_rect_px(s, rb, argb(0xFF445566u)) == WUI_TK_OK);
        assert(wui_tk_scene_end_scope(s) == WUI_TK_OK);
    }
    assert(wui_tk_scene_is_valid(s));
}

static void scene_damage_test(void) {
    const wui_tk_rect2i ra = r_at(0, 0, 20, 10);
    const wui_tk_rect2i rb = r_at(40, 30, 10, 5);
    const wui_tk_rect2i rb2 = r_at(44, 34, 10, 5);
    wui_tk_scene s = {0};
    wui_tk_damage_tracker t = {0};
    wui_tk_damage d = {0};

    emit_two(&s, ra, rb, true);
    wui_tk_damage_track(&t, &s, &d);
    assert(wui_tk_damage_is_all(&d));

    emit_two(&s, ra, rb, true);
    wui_tk_damage_track(&t, &s, &d);
    assert(wui_tk_damage_is_empty(&d));

    emit_two(&s, ra, rb2, true);
    wui_tk_damage_track(&t, &s, &d);
    assert(damage_covers(&d, rb) && damage_covers(&d, rb2));
    assert(!damage_touches(&d, ra));

    emit_two(&s, ra, rb2, false);
    wui_tk_damage_track(&t, &s, &d);
    assert(damage_covers(&d, rb2));
    assert(!damage_touches(&d, ra));

    wui_tk_damage_tracker_reset(&t);
    wui_tk_damage_track(&t, &s, &d);
    assert(wui_tk_damage_is_all(&d));

    wui_tk_damage_tracker_destroy(&t);
    wui_tk_scene_destroy(&s);
}

static void emit_tabs(wui_tk_scene *s, const char *second) {
    static int bar;
    const wui_tk_grid_text_style style = { .advance = 8, .cell_h = 16 };
    const char *titles[] = { "one", second, "three" };
    assert(wui_tk_scene_reset(s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_begin_node(s, &bar, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(s, r_at(0, 0, 600, 30), argb(0xFF101010u)) == WUI_TK_OK);
    for (int i = 0; i < 3; i++) {
        assert(wui_tk_scene_begin_part(s, (uint64_t)i) == WUI_TK_OK);
        assert(wui_tk_scene_add_rect_px(s, r_at(i * 200, 4, 190, 22), argb(0xFF202020u)) == WUI_TK_OK);
        assert(wui_tk_scene_add_grid_text_px(
            s, r_at(i * 200 + 16, 7, 150, 16), style,
            argb(0xFFFFFFFFu), wui_tk_cstr(titles[i])) == WUI_TK_OK);
        assert(wui_tk_scene_end_scope(s) == WUI_TK_OK);
    }
    assert(wui_tk_scene_end_scope(s) == WUI_TK_OK);
    assert(wui_tk_scene_is_valid(s));
}

static void scene_part_damage_test(void) {
    wui_tk_scene s = {0};
    wui_tk_damage_tracker t = {0};
    wui_tk_damage d = {0};
    emit_tabs(&s, "two");
    wui_tk_damage_track(&t, &s, &d);
    emit_tabs(&s, "a much longer title");
    wui_tk_damage_track(&t, &s, &d);
    assert(!wui_tk_damage_is_all(&d) && d.count > 0);
    assert(damage_covers(&d, r_at(216, 7, 144, 16)));
    assert(!damage_touches(&d, r_at(200, 4, 8, 22)));
    assert(!damage_touches(&d, r_at(0, 0, 190, 30)));
    assert(!damage_touches(&d, r_at(400, 0, 200, 30)));
    wui_tk_damage_tracker_destroy(&t);
    wui_tk_scene_destroy(&s);
}

static void scene_clip_damage_test(void) {
    static int outer, inner;
    wui_tk_scene s = {0};
    wui_tk_damage_tracker t = {0};
    wui_tk_damage d = {0};
    for (int pass = 0; pass < 2; pass++) {
        assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
        assert(wui_tk_scene_begin_node(&s, &outer, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
        assert(wui_tk_scene_push_clip_px(&s, r_at(0, 0, pass ? 50 : 100, 100)) == WUI_TK_OK);
        assert(wui_tk_scene_begin_node(&s, &inner, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
        assert(wui_tk_scene_add_rect_px(&s, r_at(0, 0, 100, 100), argb(0xFF00FF00u)) == WUI_TK_OK);
        assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
        assert(wui_tk_scene_pop_clip_px(&s) == WUI_TK_OK);
        assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
        wui_tk_damage_track(&t, &s, &d);
    }
    assert(damage_covers(&d, r_at(50, 0, 50, 100)));
    wui_tk_damage_tracker_destroy(&t);
    wui_tk_scene_destroy(&s);
}

static void scene_rounded_clip_damage_test(void) {
    static int outer, inner;
    wui_tk_scene s = {0};
    wui_tk_damage_tracker t = {0};
    wui_tk_damage d = {0};
    wui_tk_rect2i corner = r_at(0, 0, 12, 12);
    wui_tk_rect2i sibling = r_at(50, 0, 8, 8);
    const int radii[] = { 0, 10, 4, 4, 0 };
    for (int pass = 0; pass < 5; ++pass) {
        assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
        assert(wui_tk_scene_begin_node(&s, &outer, wui_tk_vec2i_splat(0)) == WUI_TK_OK);
        assert(wui_tk_scene_push_rounded_clip_px(&s, r_at(0, 0, 40, 40), radii[pass]) == WUI_TK_OK);
        assert(wui_tk_scene_push_clip_px(&s, corner) == WUI_TK_OK);
        assert(wui_tk_scene_begin_node(&s, &inner, wui_tk_vec2i_splat(0)) == WUI_TK_OK);
        assert(wui_tk_scene_add_rect_px(&s, corner, argb(0xFF00FF00u)) == WUI_TK_OK);
        assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
        assert(wui_tk_scene_pop_clip_px(&s) == WUI_TK_OK);
        assert(wui_tk_scene_pop_clip_px(&s) == WUI_TK_OK);
        assert(wui_tk_scene_add_rect_px(&s, sibling, argb(0xFF00FF00u)) == WUI_TK_OK);
        assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
        wui_tk_damage_track(&t, &s, &d);
        if (pass == 3) {
            assert(wui_tk_damage_is_empty(&d));
        } else if (pass > 0) {
            assert(damage_covers(&d, corner));
            assert(!damage_touches(&d, sibling));
        }
    }
    wui_tk_damage_tracker_destroy(&t);
    wui_tk_scene_destroy(&s);
}

static void scene_damage_empty_scene_test(void) {
    static int owner;
    wui_tk_scene s = {0};
    wui_tk_damage_tracker t = {0};
    wui_tk_damage d = {0};

    assert(wui_tk_scene_is_valid(&s));
    wui_tk_damage_track(&t, &s, &d);
    assert(wui_tk_damage_is_all(&d));

    assert(wui_tk_scene_begin_node(&s, &owner, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&s, r_at(0, 0, 4, 4), argb(0xFF101010u)) == WUI_TK_OK);
    assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
    wui_tk_damage_track(&t, &s, &d);
    assert(!wui_tk_damage_is_all(&d) && damage_covers(&d, r_at(0, 0, 4, 4)));

    const wui_tk_scene empty = {0};
    wui_tk_damage_track(&t, &empty, &d);
    assert(!wui_tk_damage_is_all(&d) && damage_covers(&d, r_at(0, 0, 4, 4)));
    wui_tk_damage_track(&t, &s, &d);
    assert(!wui_tk_damage_is_all(&d) && damage_covers(&d, r_at(0, 0, 4, 4)));
    wui_tk_damage_tracker_destroy(&t);
    wui_tk_scene_destroy(&s);
}

static void scene_damage_nested_copy_test(void) {
    static int parent, child;
    wui_tk_scene s = {0}, copy = {0};
    wui_tk_damage_tracker t = {0};
    wui_tk_damage d = {0};
    const wui_tk_rect2i left = r_at(0, 0, 8, 8);
    const wui_tk_rect2i right = r_at(80, 0, 8, 8);
    const wui_tk_rect2i marker = r_at(42, 4, 2, 2);
    for (int pass = 0; pass < 4; ++pass) {
        assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
        assert(wui_tk_scene_begin_node(&s, &parent, (wui_tk_vec2i){0}) == WUI_TK_OK);
        assert(wui_tk_scene_add_rect_px(&s, left, argb(0xff223344u)) == WUI_TK_OK);
        for (int i = 0; i < (pass ? 3 : 2); ++i) {
            assert(wui_tk_scene_begin_node(&s, &child, (wui_tk_vec2i){0}) == WUI_TK_OK);
            if (i == 1 && pass != 2) {
                assert(wui_tk_scene_add_rect_px(&s, marker, argb(0xff885555u)) == WUI_TK_OK);
            }
            assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
        }
        /* Appending after the copy must link the two parent operations
         * across the children's keys without changing the source. */
        assert(wui_tk_scene_copy(&copy, &s) == WUI_TK_OK);
        assert(wui_tk_scene_add_rect_px(&copy, right, argb(0xff445566u)) == WUI_TK_OK);
        assert(wui_tk_scene_end_scope(&copy) == WUI_TK_OK);
        assert(s.op_keys[0].next == -1);
        assert(copy.op_keys[0].next == (int32_t)copy.op_key_count - 1);
        wui_tk_damage_track(&t, &copy, &d);
        if (pass) assert(!wui_tk_damage_is_all(&d));
        if (pass >= 2) {
            assert(damage_covers(&d, marker));
            assert(!damage_touches(&d, left) && !damage_touches(&d, right));
        }
    }
    wui_tk_damage_tracker_destroy(&t);
    wui_tk_scene_destroy(&copy);
    wui_tk_scene_destroy(&s);
}

static void scene_damage_shifted_scope_test(void) {
    static int parent, part, later;
    wui_tk_scene s = {0};
    wui_tk_damage_tracker t = {0};
    const wui_tk_rect2i later_rect = r_at(20, 0, 10, 10);
    wui_tk_damage d = {0};

    for (int pass = 0; pass < 2; pass++) {
        assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
        assert(wui_tk_scene_begin_node(&s, &parent, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
        if (pass) {
            assert(wui_tk_scene_begin_node(&s, &part, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
            assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
        }
        assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
        assert(wui_tk_scene_begin_node(&s, &later, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
        assert(wui_tk_scene_add_rect_px(&s, later_rect, argb(0xFF445566u)) == WUI_TK_OK);
        assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
        assert(wui_tk_scene_is_valid(&s));
        wui_tk_damage_track(&t, &s, &d);
        if (pass) {
            assert(!wui_tk_damage_is_all(&d) && wui_tk_damage_is_empty(&d));
        }
    }
    wui_tk_damage_tracker_destroy(&t);
    wui_tk_scene_destroy(&s);
}

/* A tab gains a dirty indicator while the caret moves inside the editor. */
static void scene_damage_changed_sibling_test(void) {
    static int dot, editor;
    const wui_tk_rect2i marker = r_at(4, 4, 8, 8);
    const wui_tk_rect2i body = r_at(0, 32, 5120, 2800);
    const wui_tk_rect2i caret = r_at(100, 120, 2, 24);
    wui_tk_scene s = {0};
    wui_tk_damage_tracker t = {0};
    wui_tk_damage d = {0};
    for (int pass = 0; pass < 3; pass++) {
        assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
        if (pass == 1) {
            assert(wui_tk_scene_begin_node(&s, &dot, (wui_tk_vec2i){0}) == WUI_TK_OK);
            assert(wui_tk_scene_add_rect_px(&s, marker, argb(0xFF112233u)) == WUI_TK_OK);
            assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
        }
        assert(wui_tk_scene_begin_node(&s, &editor, (wui_tk_vec2i){0}) == WUI_TK_OK);
        assert(wui_tk_scene_add_rect_px(&s, body, argb(0xFF445566u)) == WUI_TK_OK);
        wui_tk_rect2i now = caret;
        now.x += pass * 12;
        assert(wui_tk_scene_add_rect_px(&s, now, argb(0xFFFFFFFFu)) == WUI_TK_OK);
        assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
        wui_tk_damage_track(&t, &s, &d);
        if (pass) {
            assert(damage_covers(&d, marker));
            assert(damage_covers(&d, now));
            now.x -= 12;
            assert(damage_covers(&d, now));
            assert(!damage_touches(&d, r_at(300, 100, 4000, 2600)));
        }
    }
    wui_tk_damage_tracker_destroy(&t);
    wui_tk_scene_destroy(&s);
}

static void scene_damage_reordered_groups_test(void) {
    int group[2], child[2];
    wui_tk_scene s = {0};
    wui_tk_damage_tracker t = {0};
    uint64_t child_hash[2];
    for (int frame = 0; frame < 4; frame++) {
        assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
        for (int i = 0; i < 2; i++) {
            int id = frame < 2 ? i : 1 - i;
            assert(wui_tk_scene_begin_node(&s, &group[id], (wui_tk_vec2i){0}) == WUI_TK_OK);
            assert(wui_tk_scene_begin_node(&s, &child[id], (wui_tk_vec2i){0}) == WUI_TK_OK);
            assert(wui_tk_scene_add_rect_px(&s, r_at(0, 0, 20, 20),
                                            argb(id ? 0xFFFF0000u : 0xFF0000FFu)) == WUI_TK_OK);
            assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
            assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
            uint64_t hash = s.scopes[s.scope_count - 1u].hash;
            if (!frame) {
                child_hash[id] = hash;
            } else {
                assert(hash == child_hash[id]);
            }
        }
        /* Neither group paints on its own, and the children's ink is unchanged.
         * Only their relative order changes which rectangle is on top. */
        wui_tk_damage d;
        wui_tk_damage_track(&t, &s, &d);
        if (frame == 0 || frame == 2) {
            assert(wui_tk_damage_is_all(&d));
        } else {
            assert(wui_tk_damage_is_empty(&d));
        }
    }
    wui_tk_damage_tracker_destroy(&t);
    wui_tk_scene_destroy(&s);
}

/* A node moves from one parent to the next outer one and keeps its place among the nodes. It
 * then paints after the outer node's rectangle instead of before it. */
static void scene_damage_reparented_scope_test(void) {
    int outer = 0, inner = 0, child = 0;
    wui_tk_scene s = {0};
    wui_tk_damage_tracker t = {0};
    for (int frame = 0; frame < 4; frame++) {
        bool nested = frame < 2;
        assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
        assert(wui_tk_scene_begin_node(&s, &outer, (wui_tk_vec2i){0}) == WUI_TK_OK);
        assert(wui_tk_scene_begin_node(&s, &inner, (wui_tk_vec2i){0}) == WUI_TK_OK);
        for (int pass = 0; pass < 2; pass++) {
            if (pass == (nested ? 0 : 1)) {
                assert(wui_tk_scene_begin_node(&s, &child, (wui_tk_vec2i){0}) == WUI_TK_OK);
                assert(wui_tk_scene_add_rect_px(&s, r_at(10, 10, 20, 20), argb(0xFFFF0000u)) == WUI_TK_OK);
                assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
            }
            if (pass == 0) {
                assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
                assert(wui_tk_scene_add_rect_px(&s, r_at(20, 20, 20, 20), argb(0xFF00FF00u)) == WUI_TK_OK);
            }
        }
        assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
        wui_tk_damage d;
        wui_tk_damage_track(&t, &s, &d);
        if (frame == 1 || frame == 3) {
            assert(wui_tk_damage_is_empty(&d));
        } else {
            assert(damage_covers(&d, r_at(20, 20, 10, 10)));
        }
    }
    wui_tk_damage_tracker_destroy(&t);
    wui_tk_scene_destroy(&s);
}

enum { MANY_SCOPES = 300 };

static void emit_row(wui_tk_scene *s, int *owners, int n, int omit, int moved) {
    assert(wui_tk_scene_reset(s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    for (int i = 0; i < n; i++) {
        if (i == omit) {
            continue;
        }
        int32_t y = i == moved ? 40 : 0;
        assert(wui_tk_scene_begin_node(s, &owners[i], wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
        assert(wui_tk_scene_add_rect_px(s, r_at(i * 4, y, 4, 4), argb(0xFF101010u)) == WUI_TK_OK);
        assert(wui_tk_scene_end_scope(s) == WUI_TK_OK);
    }
    assert(wui_tk_scene_is_valid(s));
}

static void scene_damage_many_scopes_test(void) {
    static int owners[MANY_SCOPES];
    wui_tk_scene s = {0};
    wui_tk_damage_tracker t = {0};
    wui_tk_damage d = {0};
    for (int i = 0; i < MANY_SCOPES; i++) {
        owners[i] = i;
    }

    emit_row(&s, owners, MANY_SCOPES, -1, -1);
    wui_tk_damage_track(&t, &s, &d);
    assert(wui_tk_damage_is_all(&d));

    wui_tk_damage_track(&t, &s, &d);
    assert(wui_tk_damage_is_empty(&d));

    emit_row(&s, owners, MANY_SCOPES, -1, 7);
    wui_tk_damage_track(&t, &s, &d);
    assert(damage_covers(&d, r_at(7 * 4, 0, 4, 4)));
    assert(damage_covers(&d, r_at(7 * 4, 40, 4, 4)));
    assert(!damage_touches(&d, r_at(8 * 4, 0, 4, 4)));

    emit_row(&s, owners, MANY_SCOPES, 10, -1);
    wui_tk_damage_track(&t, &s, &d);
    assert(damage_covers(&d, r_at(10 * 4, 0, 4, 4)));
    assert(damage_covers(&d, r_at(7 * 4, 0, 4, 4)));
    assert(damage_covers(&d, r_at(7 * 4, 40, 4, 4)));
    assert(!damage_touches(&d, r_at(11 * 4, 0, (MANY_SCOPES - 11) * 4, 4)));
    assert(!damage_touches(&d, r_at(0, 0, 4, 4)));
    assert(!damage_touches(&d, r_at(9 * 4, 0, 4, 4)));
    wui_tk_damage_tracker_destroy(&t);
    wui_tk_scene_destroy(&s);
}

static void damage_bounds_test(void) {
    wui_tk_damage d = {0};
    wui_tk_rect2i b = wui_tk_damage_bounds(&d);
    assert(wui_tk_rect2i_is_empty(b));

    wui_tk_damage_add(&d, r_at(10, 20, 30, 40));
    b = wui_tk_damage_bounds(&d);
    assert(b.x == 10 && b.y == 20 && b.width == 30 && b.height == 40);

    wui_tk_damage_add(&d, r_at(5, 10, 10, 10));
    b = wui_tk_damage_bounds(&d);
    assert(b.x == 5 && b.y == 10 && b.width == 35 && b.height == 50);

    wui_tk_damage_add(&d, r_at(100, 100, 10, 10));
    assert(d.count == 2);
    b = wui_tk_damage_bounds(&d);
    assert(b.x == 5 && b.y == 10 && b.width == 105 && b.height == 100);
}

static void damage_overflow_test(void) {
    wui_tk_damage d = {0};
    for (int i = 0; i < 4 * WUI_TK_DAMAGE_MAX_RECTS; i++) {
        wui_tk_damage_add(&d, r_at(i * 100, i * 100, 4, 4));
    }
    assert(d.count > 0 && d.count <= WUI_TK_DAMAGE_MAX_RECTS);
    wui_tk_rect2i b = wui_tk_damage_bounds(&d);
    assert(b.x == 0 && b.y == 0);
    assert(b.width >= (4 * WUI_TK_DAMAGE_MAX_RECTS - 1) * 100);

    d.count = -1;
    wui_tk_damage_add(&d, r_at(0, 0, 10, 10));
    assert(d.count == -1);
    assert(wui_tk_rect2i_is_empty(wui_tk_damage_bounds(&d)));
}

static void scene_copy_test(void) {
    const wui_tk_grid_text_style style = { .advance = 8, .cell_h = 16 };
    wui_tk_scene src = {0}, dst = {0};
    assert(wui_tk_scene_reset(&src, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&src, r_at(0, 0, 10, 10), argb(0xFF112233u)) == WUI_TK_OK);
    assert(wui_tk_scene_add_grid_text_px(
        &src, r_at(0, 0, 10, 10), style, argb(0xFFFFFFFFu), WUI_TK_LIT("test")) == WUI_TK_OK);
    const uint32_t pixels[6] = {0};
    const wui_tk_image_ref ref = { .pixels = pixels, .size = { 3, 2 }, .gen = 1u };
    const wui_tk_cpu_image_options crop = { .uv = { 1, 0, 2, 2 } };
    assert(wui_tk_scene_add_cpu_image_rect_px(&src, r_at(2, 2, 8, 8), &ref, &crop) == WUI_TK_OK);
    assert(src.scene_flags & WUI_TK_SCENE_FLAG_NO_GPU_IMAGES);
    const wui_tk_image_handle handle = { .index = 2u, .generation = 5u };
    assert(wui_tk_scene_add_image_px(
        &src, r_at(3, 3, 8, 8), handle, wui_tk_rect2f_make(0.5f, 0.0f, 0.5f, 1.0f),
        argb(0xFFFFFFFFu), 2, true) == WUI_TK_OK);

    static int owner;
    assert(wui_tk_scene_begin_node(&dst, &owner, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&dst, r_at(5, 5, 20, 20), argb(0xFF445566u)) == WUI_TK_OK);

    assert(wui_tk_scene_copy(&dst, &src) == WUI_TK_OK);
    assert(dst.op_count == 4u && wui_tk_scene_is_valid(&dst));
    assert(!(src.scene_flags & WUI_TK_SCENE_FLAG_NO_GPU_IMAGES));
    assert(!(dst.scene_flags & WUI_TK_SCENE_FLAG_NO_GPU_IMAGES));
    assert(memcmp(dst.ops, src.ops, src.op_count * sizeof(*dst.ops)) == 0);
    wui_tk_str text = wui_tk_scene_op_text(&dst, &dst.ops[1]);
    assert(wui_tk_str_eq(text, WUI_TK_LIT("test")));

    assert(wui_tk_scene_reset(&src, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_add_grid_text_px(
        &src, r_at(0, 0, 10, 10), style, argb(0xFF000000u), WUI_TK_LIT("gone")) == WUI_TK_OK);
    assert(dst.op_count == 4u && wui_tk_color_eq(dst.ops[0].color0, argb(0xFF112233u)));
    assert(dst.ops[1].grid_text.advance == style.advance && dst.ops[1].grid_text.cell_h == style.cell_h);
    assert(wui_tk_rect2i_eq(dst.ops[2].uv_px, crop.uv));
    const wui_tk_image_ref *img = wui_tk_scene_op_cpu_image(&dst, &dst.ops[2]);
    assert(img && img->pixels == pixels);
    assert(dst.ops[3].uv.x == 0.5f && dst.ops[3].image.generation == handle.generation);
    text = wui_tk_scene_op_text(&dst, &dst.ops[1]);
    assert(wui_tk_str_eq(text, WUI_TK_LIT("test")));

    assert(wui_tk_scene_copy(&dst, &dst) == WUI_TK_OK);
    assert(dst.op_count == 4u && wui_tk_color_eq(dst.ops[0].color0, argb(0xFF112233u)));

    wui_tk_scene_destroy(&src);
    wui_tk_scene_destroy(&dst);
}

static void scene_border_test(void) {
    wui_tk_scene s = {0};
    assert(wui_tk_scene_add_rect_border_px(
        &s, r_at(10, 10, 10, 10),
        (wui_tk_insets2i){ .top = 2, .right = 3, .bottom = 1, .left = 1 },
        argb(0xFF112233u)) == WUI_TK_OK);
    assert(s.op_count == 4u && wui_tk_scene_is_valid(&s));
    assert(wui_tk_rect2i_eq(s.ops[0].bounds_px, r_at(10, 10, 10, 2)));
    assert(wui_tk_rect2i_eq(s.ops[1].bounds_px, r_at(10, 19, 10, 1)));
    assert(wui_tk_rect2i_eq(s.ops[2].bounds_px, r_at(10, 12, 1, 7)));
    assert(wui_tk_rect2i_eq(s.ops[3].bounds_px, r_at(17, 12, 3, 7)));
    for (uint32_t i = 0u; i < s.op_count; i++) {
        for (uint32_t j = i + 1u; j < s.op_count; j++) {
            assert(wui_tk_rect2i_is_empty(
                wui_tk_rect2i_intersect(s.ops[i].bounds_px, s.ops[j].bounds_px)));
        }
    }

    assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_border_px(
        &s, r_at(0, 0, 4, 4), (wui_tk_insets2i){ .right = 2 }, argb(0xFF112233u)) == WUI_TK_OK);
    assert(s.op_count == 1u && wui_tk_rect2i_eq(s.ops[0].bounds_px, r_at(2, 0, 2, 4)));

    assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_border_px(
        &s, r_at(0, 0, 4, 4),
        (wui_tk_insets2i){ .top = 9, .bottom = 9 }, argb(0xFF112233u)) == WUI_TK_OK);
    assert(s.op_count == 1u && wui_tk_rect2i_eq(s.ops[0].bounds_px, r_at(0, 0, 4, 4)));

    assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_border_px(
        &s, r_at(0, 0, 4, 4), (wui_tk_insets2i){ .left = -1 }, argb(0xFF112233u)) == WUI_TK_OK);
    assert(s.op_count == 0u);
    wui_tk_scene_destroy(&s);
}

static void scene_wavy_underline_test(void) {
    wui_tk_scene s = {0};
    assert(wui_tk_scene_add_wavy_underline_px(&s, r_at(0, 10, 8, 1), 2, 8, 1, argb(0xFF112233u)) == WUI_TK_OK);
    assert(s.op_count == 1u && wui_tk_scene_is_valid(&s));
    assert(s.ops[0].kind == WUI_TK_OP_WAVY_UNDERLINE);
    assert(wui_tk_rect2i_eq(s.ops[0].bounds_px, r_at(0, 10, 8, 2)));
    assert(s.ops[0].wave.half_period == 4 && s.ops[0].wave.steps == 2);
    uint64_t key = s.op_keys[0].hash;
    assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_add_wavy_underline_px(
        &s, r_at(0, 10, 8, 1), 2, 6, 1, argb(0xFF112233u)) == WUI_TK_OK);
    assert(s.op_keys[0].hash != key);

    assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_add_wavy_underline_px(
        &s, r_at(0, 10, 8, 1), 1, 8, 2, argb(0xFF112233u)) == WUI_TK_OK);
    assert(s.op_count == 1u && s.ops[0].kind == WUI_TK_OP_RECT);
    assert(wui_tk_rect2i_eq(s.ops[0].bounds_px, r_at(0, 10, 8, 2)));

    assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_add_wavy_underline_px(
        &s, r_at(-10, -20, INT32_MAX, 1), 2, 8, INT32_MAX, argb(0xFF112233u)) == WUI_TK_OK);
    assert(s.op_count == 2u && s.ops[0].bounds_px.height == INT32_MAX);
    assert(s.ops[1].bounds_px.y == INT32_MAX - 21 && s.ops[1].bounds_px.height == 2);

    assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_add_wavy_underline_px(&s, r_at(0, 0, 0, 1), 2, 8, 1, argb(0xFF112233u)) == WUI_TK_OK);
    assert(s.op_count == 0u && wui_tk_scene_is_valid(&s));
    wui_tk_scene_destroy(&s);
}

static void scene_rect_stroke_test(void) {
    wui_tk_scene s = {0};
    assert(wui_tk_scene_add_rect_stroke_px(&s, r_at(10, 20, 30, 12), 2, argb(0xFF112233u)) == WUI_TK_OK);
    assert(s.op_count == 4u && wui_tk_scene_is_valid(&s));
    for (uint32_t i = 0u; i < s.op_count; i++) {
        assert(s.ops[i].kind == WUI_TK_OP_RECT);
        assert(wui_tk_color_eq(s.ops[i].color0, argb(0xFF112233u)));
        for (uint32_t j = i + 1u; j < s.op_count; j++) {
            assert(wui_tk_rect2i_is_empty(
                wui_tk_rect2i_intersect(s.ops[i].bounds_px, s.ops[j].bounds_px)));
        }
    }
    assert(wui_tk_rect2i_eq(s.ops[0].bounds_px, r_at(10, 20, 30, 2)));
    assert(wui_tk_rect2i_eq(s.ops[1].bounds_px, r_at(10, 30, 30, 2)));
    assert(wui_tk_rect2i_eq(s.ops[2].bounds_px, r_at(10, 22, 2, 8)));
    assert(wui_tk_rect2i_eq(s.ops[3].bounds_px, r_at(38, 22, 2, 8)));

    assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_stroke_px(&s, r_at(1, 2, 4, 10), 2, argb(0xFF445566u)) == WUI_TK_OK);
    assert(s.op_count == 1u && s.ops[0].kind == WUI_TK_OP_RECT);
    assert(wui_tk_rect2i_eq(s.ops[0].bounds_px, r_at(1, 2, 4, 10)));

    assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_stroke_px(&s, r_at(1, 2, 10, 3), 2, argb(0xFF445566u)) == WUI_TK_OK);
    assert(s.op_count == 1u && wui_tk_rect2i_eq(s.ops[0].bounds_px, r_at(1, 2, 10, 3)));

    assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_stroke_px(&s, r_at(0, 0, 10, 10), 0, argb(0xFF112233u)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_stroke_px(&s, r_at(0, 0, 10, 10), -1, argb(0xFF112233u)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_stroke_px(&s, r_at(0, 0, 0, 10), 1, argb(0xFF112233u)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_stroke_px(&s, r_at(0, 0, 10, 10), 1, argb(0x00112233u)) == WUI_TK_OK);
    assert(s.op_count == 0u && wui_tk_scene_is_valid(&s));

    assert(wui_tk_scene_add_rounded_rect_px(&s, r_at(0, 0, 10, 10), 0, argb(0xFF112233u)) == WUI_TK_OK);
    assert(s.op_count == 1u && s.ops[0].kind == WUI_TK_OP_RECT && s.ops[0].corner_radii[0] == 0.0f);
    assert(wui_tk_scene_add_rounded_rect_px(&s, r_at(0, 0, 10, 10), 4, argb(0xFF112233u)) == WUI_TK_OK);
    assert(s.op_count == 2u && s.ops[1].kind == WUI_TK_OP_RECT && s.ops[1].corner_radii[0] == 4.0f);

    wui_tk_scene_destroy(&s);
}

static void scene_px_misc_ops_test(void) {
    wui_tk_scene s = {0};
    assert(wui_tk_scene_add_blend_rect_px(&s, r_at(5, 5, 20, 10), argb(0x00101014u), 200u) == WUI_TK_OK);
    assert(s.ops[0].kind == WUI_TK_OP_BLEND_RECT && wui_tk_scene_op_draws(&s.ops[0]));
    assert(wui_tk_scene_add_blend_rect_px(&s, r_at(5, 5, 20, 10), argb(0x00101014u), 0u) == WUI_TK_OK);
    assert(!wui_tk_scene_op_draws(&s.ops[1]));

    assert(wui_tk_scene_add_circle_px(&s, wui_tk_vec2i_make(50, 50), 10, argb(0x00FF0000u), 128u) == WUI_TK_OK);
    assert(s.ops[2].kind == WUI_TK_OP_CIRCLE && wui_tk_scene_op_draws(&s.ops[2]));
    assert(wui_tk_scene_add_shadow_px(&s, r_at(10, 10, 40, 20), 4, 6, argb(0x80000000u)) == WUI_TK_OK);

    wui_tk_scene_style st = {
        .color = argb(0xFF00AAFFu),
        .blend = WUI_TK_BLEND_ALPHA,
        .xform = wui_tk_xform_translate(10.0f, 20.0f),
    };
    assert(wui_tk_scene_add_rect_f_px(&s, wui_tk_rect2f_make(0.0f, 0.0f, 12.0f, 8.0f), &st) == WUI_TK_OK);
    const wui_tk_vec2f pts[3] = { { 0.0f, 0.0f }, { 10.0f, 0.0f }, { 5.0f, 10.0f } };
    assert(wui_tk_scene_add_path_px(&s, pts, 3u, true, true, 1.5f, &st) == WUI_TK_OK);
    assert(wui_tk_scene_add_linear_gradient_px(
        &s, wui_tk_rect2f_make(0.0f, 0.0f, 20.0f, 10.0f),
        wui_tk_vec2f_make(0.0f, 0.0f), wui_tk_vec2f_make(20.0f, 0.0f),
        argb(0xFF000000u), argb(0xFFFFFFFFu), &st) == WUI_TK_OK);
    assert(wui_tk_scene_add_radial_gradient_px(
        &s, wui_tk_rect2f_make(0.0f, 0.0f, 20.0f, 20.0f),
        wui_tk_vec2f_make(10.0f, 10.0f), 10.0f,
        argb(0xFFFF0000u), argb(0x00FF0000u), NULL) == WUI_TK_OK);

    uint32_t px[4] = { 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
    wui_tk_image_ref img = { .pixels = px, .size = wui_tk_vec2i_make(2, 2), .gen = 1u };
    assert(wui_tk_scene_add_cpu_image_px(&s, wui_tk_vec2i_make(30, 40), &img) == WUI_TK_OK);
    const wui_tk_scene_op *img_op = &s.ops[s.op_count - 1u];
    assert(wui_tk_scene_op_draws(img_op));
    const wui_tk_image_ref *got_img = wui_tk_scene_op_cpu_image(&s, img_op);
    assert(got_img != NULL && got_img->gen == 1u && got_img->pixels == px);

    assert(wui_tk_scene_is_valid(&s));
    assert(!wui_tk_rect2i_is_empty(wui_tk_scene_bounds_px(&s)));
    assert(wui_tk_scene_intersects_rect(&s, r_at(30, 40, 2, 2)));
    assert(!wui_tk_scene_intersects_rect(&s, r_at(1000, 1000, 10, 10)));
    wui_tk_scene_destroy(&s);
}

/* Records one node scope holding a pixel-space text run with style and returns the scope
 * hash. */
static uint64_t text_run_hash(wui_tk_scene *s, const char *text,
                              const wui_tk_scene_text_style *style) {
    static int owner;
    assert(wui_tk_scene_reset(s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_begin_node(s, &owner, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
    assert(wui_tk_scene_add_text_run_px(s, r_at(10, 20, 120, 18), wui_tk_cstr(text), style) ==
           WUI_TK_OK);
    assert(wui_tk_scene_end_scope(s) == WUI_TK_OK);
    assert(wui_tk_scene_is_valid(s) && s->scope_count >= 2u);
    return s->scopes[1].hash;
}

static void scene_text_batch_test(void) {
    char bytes[] = "redblue";
    char family[] = "monospace";
    wui_tk_scene_text_span spans[] = {
        { .width = 20, .text_offset = 3, .text_len = 4, .color = argb(0xff1010eeu),
          .weight = 700, .role = WUI_TK_FONT_MONO_BOLD },
        { .width = 20, .text_len = 3 },
        { .x = 20, .y = 2, .width = 18, .text_len = 3, .color = argb(0xffee1010u),
          .weight = 400, .role = WUI_TK_FONT_MONO, .italic = true },
    };
    wui_tk_scene_text_batch batch = {
        .spans = spans, .count = 3, .text = wui_tk_cstr(bytes), .family = family,
        .offset = { 8, -3 }, .size_px = 13.5f, .line_height_px = 19,
    };
    wui_tk_scene s = {0}, reference = {0};
    spans[2].text_offset = UINT32_MAX;
    assert(wui_tk_scene_add_text_spans_px(&s, &batch) == WUI_TK_ERR_INVALID_ARG);
    assert(!s.op_count && !s.text_len && !s.scope_count && !s.overflow);
    spans[2].text_offset = 0;
    spans[2].weight = 1001;
    assert(wui_tk_scene_add_text_spans_px(&s, &batch) == WUI_TK_ERR_INVALID_ARG);
    spans[2].weight = 400;
    batch.count = SIZE_MAX;
    assert(wui_tk_scene_add_text_spans_px(&s, &batch) == WUI_TK_ERR_INVALID_ARG);
    batch.count = 0;
    assert(wui_tk_scene_add_text_spans_px(&s, &batch) == WUI_TK_OK && !s.scope_count);
    batch.count = 3;
    for (int pass = 0; pass < 2; ++pass) {
        wui_tk_scene *dst = pass ? &reference : &s;
        assert(wui_tk_scene_begin_node(dst, &s, (wui_tk_vec2i){ 5, 9 }) == WUI_TK_OK);
        assert(wui_tk_scene_push_clip_px(dst, r_at(0, 0, 100, 28)) == WUI_TK_OK);
        assert(wui_tk_scene_begin_part(dst, 1u) == WUI_TK_OK);
        assert(wui_tk_scene_add_rect_px(dst, r_at(0, 0, 100, 28), argb(0xff010203u)) == WUI_TK_OK);
        assert(wui_tk_scene_end_scope(dst) == WUI_TK_OK);
        if (!pass) {
            assert(wui_tk_scene_add_text_spans_px(dst, &batch) == WUI_TK_OK);
        } else {
            for (size_t i = 0; i < batch.count; ++i) {
                const wui_tk_scene_text_span *p = &spans[i];
                wui_tk_scene_text_style style = {
                    .family = family, .size_px = batch.size_px, .line_height_px = 19,
                    .role = (wui_tk_font_role)p->role, .weight = p->weight,
                    .color = p->color, .italic = p->italic,
                };
                assert(wui_tk_scene_add_text_run_px(dst, r_at(p->x + 8, p->y - 3, p->width, 19),
                    wui_tk_str_from(bytes + p->text_offset, p->text_len), &style) == WUI_TK_OK);
            }
        }
        assert(wui_tk_scene_pop_clip_px(dst) == WUI_TK_OK);
        assert(wui_tk_scene_end_scope(dst) == WUI_TK_OK);
        assert(wui_tk_scene_is_valid(dst));
    }
    memset(bytes, 0, sizeof(bytes));
    memset(family, 0, sizeof(family));
    assert(s.text_run_count == 2 && s.op_count == 5);
    assert(wui_tk_str_eq(wui_tk_scene_op_text(&s, &s.ops[2]), WUI_TK_LIT("blue")));
    assert(wui_tk_str_eq(wui_tk_scene_op_text(&s, &s.ops[3]), WUI_TK_LIT("red")));
    assert(s.op_key_count == reference.op_key_count && s.scope_count == reference.scope_count);
    assert(s.damage.count == reference.damage.count && s.damage.flags == reference.damage.flags);
    for (int i = 0; i < s.damage.count; ++i)
        assert(wui_tk_rect2i_eq(s.damage.rects[i], reference.damage.rects[i]));
    for (uint32_t i = 0; i < s.op_key_count; ++i) {
        assert(s.op_keys[i].hash == reference.op_keys[i].hash);
        assert(s.op_keys[i].next == reference.op_keys[i].next);
        assert(wui_tk_rect2i_eq(s.op_keys[i].ink, reference.op_keys[i].ink));
    }
    for (uint32_t i = 0; i < s.scope_count; ++i) {
        assert(s.scopes[i].hash == reference.scopes[i].hash);
        assert(s.scopes[i].key_count == reference.scopes[i].key_count);
    }
    wui_tk_scene_destroy(&reference);
    wui_tk_scene_destroy(&s);
}

static void scene_text_run_test(void) {
    wui_tk_scene s = {0};
    const wui_tk_scene_text_style base = {
        .family = "Inter, sans-serif",
        .role = WUI_TK_FONT_REGULAR,
        .weight = 400u,
        .size_px = 16.0f,
        .color = argb(0xFFE0E0E0u),
    };

    /* Recording copies the text and the family list and reports the run back. */
    char text[] = "Hello";
    char family[] = "Inter, sans-serif";
    wui_tk_scene_text_style style = base;
    style.family = family;
    assert(wui_tk_scene_add_text_run_px(&s, r_at(4, 6, 50, 20), wui_tk_cstr(text), &style) ==
           WUI_TK_OK);
    memset(text, 'x', 5);
    memset(family, 'y', 5);
    assert(s.op_count == 1u && wui_tk_scene_is_valid(&s));
    const wui_tk_scene_op *op = &s.ops[0];
    assert(op->kind == WUI_TK_OP_TEXT_RUN && (op->flags & WUI_TK_OP_FLAG_PIXEL_COORDS));
    assert(wui_tk_str_eq(wui_tk_scene_op_text(&s, op), WUI_TK_LIT("Hello")));
    assert(op->data_count == 5u && op->font_role == style.role && wui_tk_color_eq(op->color0, style.color));
    assert(op->param0 == style.size_px && op->param1 == style.wrap_width_px &&
           op->param2 == style.line_height_px);
    wui_tk_scene_op invalid = *op;
    invalid.data_count = UINT32_MAX;
    assert(wui_tk_scene_op_text(&s, &invalid).len == 0u);
    assert(wui_tk_scene_op_draws(op));
    /* The ink box extends the bounds by the font size on every side. */
    assert(wui_tk_rect2i_eq(wui_tk_scene_bounds_px(&s), r_at(4 - 16, 6 - 16, 50 + 32, 20 + 32)));
    assert(wui_tk_scene_intersects_rect(&s, r_at(4 - 10, 6 - 10, 2, 2)));
    assert(!wui_tk_scene_intersects_rect(&s, r_at(4 - 20, 6 - 20, 2, 2)));

    /* A copy owns the text and the style record. */
    wui_tk_scene copy = {0};
    assert(wui_tk_scene_copy(&copy, &s) == WUI_TK_OK);
    assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(copy.op_count == 1u && copy.text_run_count == 1u);
    assert(wui_tk_str_eq(wui_tk_scene_op_text(&copy, &copy.ops[0]), WUI_TK_LIT("Hello")));
    /* Equal family names can share the owned bytes across runs. A caller
     * can also change the bytes of a previously supplied name in place. */
    const wui_tk_rect2i bounds = r_at(4, 6, 50, 20);
    memcpy(family, base.family, sizeof(family));
    assert(wui_tk_scene_add_text_run_px(&copy, bounds, WUI_TK_LIT("Hello"), &style) == WUI_TK_OK);
    assert(copy.text_len == 10u + sizeof(family) - 1u);
    assert(copy.op_keys[0].hash == copy.op_keys[1].hash);
    family[0] = 'X';
    assert(wui_tk_scene_add_text_run_px(&copy, bounds, WUI_TK_LIT("Hello"), &style) == WUI_TK_OK);
    assert(copy.op_keys[1].hash != copy.op_keys[2].hash);
    assert(wui_tk_scene_add_text_run_px(&copy, bounds, WUI_TK_LIT("Hello"), &base) == WUI_TK_OK);
    assert(copy.op_keys[0].hash == copy.op_keys[3].hash);
    assert(wui_tk_str_eq(wui_tk_scene_op_text(&copy, &copy.ops[1]), WUI_TK_LIT("Hello")));
    wui_tk_scene_destroy(&copy);

    /* Empty text, empty bounds, and zero alpha record nothing. */
    assert(wui_tk_scene_add_text_run_px(&s, r_at(0, 0, 10, 10), WUI_TK_LIT(""), &base) ==
           WUI_TK_OK);
    assert(wui_tk_scene_add_text_run_px(&s, r_at(0, 0, 0, 10), WUI_TK_LIT("a"), &base) ==
           WUI_TK_OK);
    style = base;
    style.color = argb(0x00FFFFFFu);
    assert(wui_tk_scene_add_text_run_px(&s, r_at(0, 0, 10, 10), WUI_TK_LIT("a"), &style) ==
           WUI_TK_OK);
    assert(s.op_count == 0u);

    /* Invalid styles fail without changing the scene. The font size has no default: a NULL
     * style and a zero size fail, so a caller cannot draw at a size that differs from the
     * size that the session text helpers measure a zero size with. */
    const wui_tk_scene_text_style bad[] = {
        { .size_px = 0.0f, .color = base.color },
        { .role = WUI_TK_FONT_ROLE_COUNT, .size_px = 16.0f, .color = base.color },
        { .weight = 1001u, .size_px = 16.0f, .color = base.color },
        { .size_px = -1.0f, .color = base.color },
        { .size_px = WUI_TK_SCENE_TEXT_MAX_SIZE_PX * 2.0f, .color = base.color },
        { .size_px = (float)NAN, .color = base.color },
        { .size_px = 16.0f, .line_height_px = -2.0f, .color = base.color },
        { .size_px = 16.0f, .wrap_width_px = (float)INFINITY, .color = base.color },
    };
    for (size_t i = 0u; i < sizeof(bad) / sizeof(bad[0]); i++) {
        assert(wui_tk_scene_add_text_run_px(&s, r_at(0, 0, 10, 10), WUI_TK_LIT("a"), &bad[i]) ==
               WUI_TK_ERR_INVALID_ARG);
    }
    const wui_tk_scene_text_style zero = {0};
    assert(wui_tk_scene_add_text_run_px(&s, r_at(0, 0, 10, 10), WUI_TK_LIT("a"), &zero) ==
           WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_scene_add_text_run_px(&s, r_at(0, 0, 10, 10), WUI_TK_LIT("a"), NULL) ==
           WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_scene_add_text_run_px(&s, r_at(0, 0, 10, 10), wui_tk_str_from(NULL, 3u),
                                        &base) == WUI_TK_ERR_INVALID_ARG);
    assert(s.op_count == 0u && wui_tk_scene_is_valid(&s));

    /* Every style field, the family list, and the text reach the scope hash. */
    const uint64_t h0 = text_run_hash(&s, "Hello", &base);
    assert(text_run_hash(&s, "Hello", &base) == h0);
    assert(text_run_hash(&s, "Hellp", &base) != h0);
    wui_tk_scene_text_style variants[] = {
        base, base, base, base, base, base, base, base, base,
    };
    variants[0].family = "Inter, serif";
    variants[1].family = NULL;
    variants[2].weight = 700u;
    variants[3].italic = true;
    variants[4].size_px = 17.0f;
    variants[5].color = argb(0xFFE0E0E1u);
    variants[6].role = WUI_TK_FONT_MONO;
    variants[7].line_height_px = 24.0f;
    variants[8].wrap_width_px = 40.0f;
    for (size_t i = 0u; i < sizeof(variants) / sizeof(variants[0]); i++) {
        assert(text_run_hash(&s, "Hello", &variants[i]) != h0);
    }
    /* The family's bytes reach the hash, not only its length. */
    wui_tk_scene_text_style v = base;
    v.family = "Inter";
    const uint64_t h_inter = text_run_hash(&s, "Hello", &v);
    v.family = "Arial";
    assert(text_run_hash(&s, "Hello", &v) != h_inter);
    const uint64_t h_line = text_run_hash(&s, "Hello", &variants[7]);
    variants[7].line_height_px = 30.0f;
    assert(text_run_hash(&s, "Hello", &variants[7]) != h_line);
    /* Any nonzero wrap width sets the wrap flag, so two nonzero widths prove the width itself
     * reaches the hash. */
    const uint64_t h_wrap = text_run_hash(&s, "Hello", &variants[8]);
    variants[8].wrap_width_px = 50.0f;
    assert(text_run_hash(&s, "Hello", &variants[8]) != h_wrap);
    /* The family and the text hash with their lengths, so moving a byte between them changes
     * the hash. */
    v = base;
    v.family = "Inter, sans-serifH";
    assert(text_run_hash(&s, "ello", &v) != h0);

    /* A run hashes its contents, not its buffer offsets: a longer run in an earlier scope
     * leaves the hash of a later, unchanged scope intact, and damage covers the changed scope
     * only. */
    static int first, second;
    wui_tk_damage_tracker t = {0};
    wui_tk_damage d = {0};
    uint64_t later[2];
    const char *titles[2] = { "One", "A much longer first title" };
    for (int round = 0; round < 2; round++) {
        assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
        assert(wui_tk_scene_begin_node(&s, &first, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
        assert(wui_tk_scene_add_text_run_px(&s, r_at(0, 0, 200, 20), wui_tk_cstr(titles[round]),
                                            &base) == WUI_TK_OK);
        assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
        assert(wui_tk_scene_begin_node(&s, &second, wui_tk_vec2i_make(0, 100)) == WUI_TK_OK);
        assert(wui_tk_scene_add_text_run_px(&s, r_at(0, 0, 200, 20), WUI_TK_LIT("Two"), &base) ==
               WUI_TK_OK);
        assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
        later[round] = s.scopes[2].hash;
        wui_tk_damage_track(&t, &s, &d);
    }
    assert(later[0] == later[1]);
    assert(damage_covers(&d, r_at(0, 0, 200, 20)));
    assert(!damage_touches(&d, r_at(0, 100, 200, 20)));
    wui_tk_damage_tracker_destroy(&t);
    wui_tk_scene_destroy(&s);
}

static void scene_gpu_image_px_test(void) {
    static int owner;
    wui_tk_scene s = {0};
    wui_tk_image_handle h1 = { .index = 2u, .generation = 5u };
    wui_tk_image_handle h2 = { .index = 2u, .generation = 6u };

    /* Invalid / no-op inputs. */
    assert(wui_tk_scene_add_image_px(
               NULL, r_at(0, 0, 10, 10), h1, (wui_tk_rect2f){0},
               wui_tk_rgb(255, 255, 255), 0, true) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_scene_add_image_px(
               &s, r_at(0, 0, 10, 10), wui_tk_image_handle_nil(), (wui_tk_rect2f){0},
               wui_tk_rgb(255, 255, 255), 0, true) == WUI_TK_OK);
    assert(wui_tk_scene_add_image_px(
               &s, r_at(0, 0, 0, 10), h1, (wui_tk_rect2f){0},
               wui_tk_rgb(255, 255, 255), 0, true) == WUI_TK_OK);
    assert(wui_tk_scene_add_image_px(
               &s, r_at(0, 0, 10, 10), h1, (wui_tk_rect2f){0},
               wui_tk_rgba(255, 255, 255, 0), 0, true) == WUI_TK_OK);
    assert(s.op_count == 0u);
    assert((s.scene_flags & WUI_TK_SCENE_FLAG_HAS_PIXEL_OPS) == 0u);

    /* Zeroed UV defaults to [0, 0, 1, 1]; radius clamps to half min dimension; origin applies. */
    assert(wui_tk_scene_begin_node(&s, &owner, wui_tk_vec2i_make(10, 20)) == WUI_TK_OK);
    assert(wui_tk_scene_add_image_px(
               &s, r_at(4, 6, 20, 12), h1, (wui_tk_rect2f){0},
               wui_tk_rgba(255, 200, 150, 220), 99, true) == WUI_TK_OK);
    assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
    assert(s.op_count == 1u && (s.scene_flags & WUI_TK_SCENE_FLAG_HAS_PIXEL_OPS) != 0u);
    const wui_tk_scene_op *op = &s.ops[0];
    assert(op->kind == WUI_TK_OP_IMAGE);
    assert((op->flags & WUI_TK_OP_FLAG_PIXEL_COORDS) != 0u);
    assert((op->flags & WUI_TK_OP_FLAG_IMAGE_CPU_PIXELS) == 0u);
    assert((op->flags & WUI_TK_OP_FLAG_IMAGE_LINEAR) != 0u);
    assert(wui_tk_rect2i_eq(op->bounds_px, r_at(14, 26, 20, 12)));
    assert(op->uv.x == 0.0f && op->uv.y == 0.0f && op->uv.width == 1.0f && op->uv.height == 1.0f);
    assert(op->corner_radii[0] == 6.0f);
    assert(op->image.index == h1.index && op->image.generation == h1.generation);
    assert(wui_tk_scene_op_draws(op));
    assert(wui_tk_scene_op_cpu_image(&s, op) == NULL);

    /* Generation, UV crop, radius, and filter changes all perturb scope hash. */
    uint64_t h_base = s.scopes[1].hash;
    assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert((s.scene_flags & WUI_TK_SCENE_FLAG_HAS_PIXEL_OPS) == 0u);
    assert(wui_tk_scene_begin_node(&s, &owner, wui_tk_vec2i_make(10, 20)) == WUI_TK_OK);
    assert(wui_tk_scene_add_image_px(
               &s, r_at(4, 6, 20, 12), h2, (wui_tk_rect2f){0},
               wui_tk_rgba(255, 200, 150, 220), 99, true) == WUI_TK_OK);
    assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
    assert(s.scopes[1].hash != h_base);

    assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_begin_node(&s, &owner, wui_tk_vec2i_make(10, 20)) == WUI_TK_OK);
    assert(wui_tk_scene_add_image_px(
               &s, r_at(4, 6, 20, 12), h1, wui_tk_rect2f_make(0.25f, 0.0f, 0.5f, 1.0f),
               wui_tk_rgba(255, 200, 150, 220), 99, false) == WUI_TK_OK);
    assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
    assert(s.scopes[1].hash != h_base);
    assert((s.ops[0].flags & WUI_TK_OP_FLAG_IMAGE_LINEAR) == 0u);

    wui_tk_scene copy = {0};
    assert(wui_tk_scene_copy(&copy, &s) == WUI_TK_OK);
    assert(copy.op_count == 1u && copy.ops[0].image.index == h1.index &&
           copy.ops[0].uv.x == 0.25f && copy.ops[0].uv.width == 0.5f);
    assert((copy.scene_flags & WUI_TK_SCENE_FLAG_HAS_PIXEL_OPS) != 0u);
    assert((copy.scene_flags & WUI_TK_SCENE_FLAG_PIXEL_OPS_KNOWN) != 0u);

    /* Non-finite and out-of-range UVs sanitize safely. */
    assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert((s.scene_flags & WUI_TK_SCENE_FLAG_PIXEL_OPS_KNOWN) != 0u);
    assert((s.scene_flags & WUI_TK_SCENE_FLAG_HAS_PIXEL_OPS) == 0u);
    const struct {
        wui_tk_rect2f in;
        wui_tk_rect2f want;
    } uv_cases[] = {
        { { (float)NAN, 0.0f, 0.5f, 0.5f }, { 0.0f, 0.0f, 1.0f, 1.0f } },
        { { -0.5f, 0.25f, 2.0f, 1.5f }, { 0.0f, 0.25f, 1.0f, 0.75f } },
        { { 1.5f, 0.0f, 0.5f, 1.0f }, { 0.0f, 0.0f, 1.0f, 1.0f } },
        { { 0.0f, 0.0f, (float)INFINITY, 0.5f }, { 0.0f, 0.0f, 1.0f, 1.0f } },
    };
    for (size_t i = 0u; i < sizeof(uv_cases) / sizeof(uv_cases[0]); i++) {
        assert(wui_tk_scene_add_image_px(
                   &s, r_at(0, 0, 10, 10), h1, uv_cases[i].in,
                   wui_tk_rgb(255, 255, 255), 0, true) == WUI_TK_OK);
        assert(s.ops[i].uv.x == uv_cases[i].want.x &&
               s.ops[i].uv.y == uv_cases[i].want.y &&
               s.ops[i].uv.width == uv_cases[i].want.width &&
               s.ops[i].uv.height == uv_cases[i].want.height);
    }

    /* Pure-logical scene marks PIXEL_OPS_KNOWN without HAS_PIXEL_OPS. */
    wui_tk_scene logical = {0};
    assert(wui_tk_scene_add_rect(
               &logical, wui_tk_rect2f_make(0.0f, 0.0f, 10.0f, 10.0f),
               wui_tk_rgb(255, 0, 0), 0.0f, wui_tk_rgba(0, 0, 0, 0), 0.0f,
               WUI_TK_CORNER_NONE) == WUI_TK_OK);
    assert((logical.scene_flags & WUI_TK_SCENE_FLAG_PIXEL_OPS_KNOWN) != 0u);
    assert((logical.scene_flags & WUI_TK_SCENE_FLAG_HAS_PIXEL_OPS) == 0u);
    wui_tk_scene_destroy(&logical);

    wui_tk_scene_destroy(&copy);
    wui_tk_scene_destroy(&s);
}

static void scene_px_circle_and_ripple_test(void) {
    wui_tk_scene s = {0};
    assert(wui_tk_scene_add_circle_px(&s, wui_tk_vec2i_make(20, 20), 10,
                                      argb(0xFFFFFFFFu), 0u) == WUI_TK_OK);
    assert(s.op_count == 0u);

    /* Circle radius (op->param0) contributes to the scope hash. */
    int owner = 1;
    assert(wui_tk_scene_begin_node(&s, &owner, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
    assert(wui_tk_scene_add_circle_px(&s, wui_tk_vec2i_make(20, 20), 10,
                                      argb(0xFFFFFFFFu), 128u) == WUI_TK_OK);
    assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
    uint64_t h10 = s.scopes[1].hash;

    assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_begin_node(&s, &owner, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
    assert(wui_tk_scene_add_circle_px(&s, wui_tk_vec2i_make(20, 20), 14,
                                      argb(0xFFFFFFFFu), 128u) == WUI_TK_OK);
    assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
    assert(s.scopes[1].hash != h10);

    /* wui_tk_scene_ripple skips zero-radius frames and uses rounded clips when active. */
    wui_tk_ripple rip = {0};
    wui_tk_rect2i box = r_at(10, 4, 120, 26);
    wui_tk_ripple_start(&rip, box, wui_tk_vec2i_make(50, 17),
                        wui_tk_rgba(255u, 255u, 255u, 48u), 1000u, 200u);
    assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_ripple(&s, box, 6, &rip, 1000u));
    assert(s.op_count == 0u);

    assert(wui_tk_scene_ripple(&s, box, 6, &rip, 1100u));
    assert(s.op_count == 3u);
    assert(s.ops[0].kind == WUI_TK_OP_PUSH_CLIP);
    assert(wui_tk_rect2i_eq(s.ops[0].bounds_px, box));
    assert(s.ops[0].corner_radii[0] == 6.0f && s.ops[0].corner_radii[3] == 6.0f);
    assert(s.ops[1].kind == WUI_TK_OP_CIRCLE);
    assert(s.ops[2].kind == WUI_TK_OP_POP_CLIP);
    wui_tk_scene_destroy(&s);
}

/* A scene of overlapping opaque rectangles: the parent paints ops before and after a child. */
enum { DIFF_SIDE = 48, DIFF_MAX = 40 };

struct diff_op {
    wui_tk_rect2i rect;
    uint32_t color;
};

struct diff_scene {
    struct diff_op ops[DIFF_MAX];
    int count;
    int child_at; /* The child scope starts before this op. */
    bool extra;
    wui_tk_rect2i child;
};

static void diff_emit(wui_tk_scene *s, const struct diff_scene *in) {
    static int parent, child, extra;
    assert(wui_tk_scene_reset(s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_begin_node(s, &parent, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
    for (int i = 0; i <= in->count; i++) {
        if (in->extra && i == in->count / 2) {
            assert(wui_tk_scene_begin_node(s, &extra, (wui_tk_vec2i){0}) == WUI_TK_OK);
            assert(wui_tk_scene_add_rect_px(s, r_at(10, 10, 20, 20), argb(0xFFCC8844u)) == WUI_TK_OK);
            assert(wui_tk_scene_end_scope(s) == WUI_TK_OK);
        }
        if (i == in->child_at) {
            assert(wui_tk_scene_begin_node(s, &child, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
            assert(wui_tk_scene_add_rect_px(s, in->child, argb(0xFFFFFFFFu)) == WUI_TK_OK);
            assert(wui_tk_scene_end_scope(s) == WUI_TK_OK);
        }
        if (i < in->count) {
            assert(wui_tk_scene_add_rect_px(s, in->ops[i].rect, argb(in->ops[i].color)) == WUI_TK_OK);
        }
    }
    assert(wui_tk_scene_end_scope(s) == WUI_TK_OK);
}

static void diff_paint(uint32_t *px, const wui_tk_scene *s, const wui_tk_damage *d) {
    /* Keep the per-pixel damage check independent of the rectangle rasterization.
     * Scanning every op for every pixel exceeds the timeout under ASan. */
    bool repaint[DIFF_SIDE * DIFF_SIDE];
    for (int i = 0; i < DIFF_SIDE * DIFF_SIDE; i++) {
        repaint[i] = !d || wui_tk_damage_intersects(d, r_at(i % DIFF_SIDE, i / DIFF_SIDE, 1, 1));
        if (repaint[i]) {
            px[i] = 0u;
        }
    }
    for (uint32_t k = 0u; k < s->op_count; k++) {
        wui_tk_rect2i r = wui_tk_rect2i_intersect(s->ops[k].bounds_px, r_at(0, 0, DIFF_SIDE, DIFF_SIDE));
        uint32_t rgb = wui_tk_color_to_argb32(s->ops[k].color0) & 0x00FFFFFFu;
        for (int y = r.y; y < r.y + r.height; y++) {
            for (int x = r.x; x < r.x + r.width; x++) {
                int i = y * DIFF_SIDE + x;
                if (repaint[i]) {
                    px[i] = rgb;
                }
            }
        }
    }
}

static int diff_rand(uint32_t *state, int limit) {
    *state = *state * 1103515245u + 12345u;
    return (int)((*state >> 16) % (uint32_t)limit);
}

static struct diff_op diff_random_op(uint32_t *seed) {
    /* Few positions and colors, so equal ops occur at several places in the list. */
    return (struct diff_op){
        r_at(diff_rand(seed, 6) * 7, diff_rand(seed, 6) * 7, 3 + diff_rand(seed, 3) * 5,
             3 + diff_rand(seed, 3) * 5),
        0xFF000000u | (uint32_t)(diff_rand(seed, 4) + 1) * 0x203040u,
    };
}

/* Repainting only the damage of random insertions, removals, moves, and replacements results
 * in the same pixels as painting the whole scene. */
static void scene_damage_op_diff_random_test(void) {
    static uint32_t kept[DIFF_SIDE * DIFF_SIDE], full[DIFF_SIDE * DIFF_SIDE];
    wui_tk_scene s = {0};
    wui_tk_damage_tracker t = {0};
    struct diff_scene in = { .count = 12, .child_at = 6, .child = r_at(10, 10, 20, 20) };
    uint32_t seed = 7u;
    for (int i = 0; i < in.count; i++) {
        in.ops[i] = diff_random_op(&seed);
    }
    int partial = 0;
    for (int round = 0; round < 3000; round++) {
        for (int edits = round ? diff_rand(&seed, 4) : 0; edits > 0; edits--) {
            int at = diff_rand(&seed, in.count);
            int to = diff_rand(&seed, in.count);
            struct diff_op op = in.ops[at];
            switch (diff_rand(&seed, 5)) {
            case 0:
                if (in.count < DIFF_MAX) {
                    memmove(&in.ops[at + 1], &in.ops[at], (size_t)(in.count++ - at) * sizeof(op));
                    in.ops[at] = diff_random_op(&seed);
                }
                break;
            case 1:
                if (in.count > 1) {
                    memmove(&in.ops[at], &in.ops[at + 1], (size_t)(--in.count - at) * sizeof(op));
                }
                break;
            case 2:
                memmove(&in.ops[at], &in.ops[at + 1], (size_t)(in.count - 1 - at) * sizeof(op));
                memmove(&in.ops[to + 1], &in.ops[to], (size_t)(in.count - 1 - to) * sizeof(op));
                in.ops[to] = op;
                break;
            case 3:
                in.ops[at] = diff_random_op(&seed);
                break;
            default:
                in.child_at = diff_rand(&seed, in.count + 1);
                break;
            }
            if (in.child_at > in.count) {
                in.child_at = in.count;
            }
        }
        in.extra = (round & 4) && in.child_at >= in.count / 2;
        diff_emit(&s, &in);
        wui_tk_damage d;
        wui_tk_damage_track(&t, &s, &d);
        partial += !wui_tk_damage_is_all(&d);
        diff_paint(kept, &s, wui_tk_damage_is_all(&d) ? NULL : &d);
        diff_paint(full, &s, NULL);
        assert(memcmp(kept, full, sizeof(full)) == 0);
    }
    assert(partial == 2999);
    wui_tk_damage_tracker_destroy(&t);
    wui_tk_scene_destroy(&s);
}

/* Text rows with a caret on top, as an editor paints them in a single scope. */
static void emit_editor(wui_tk_scene *s, int edited, const char *text, int caret_x) {
    static int owner;
    const wui_tk_grid_text_style style = { .advance = 8, .cell_h = 16 };
    assert(wui_tk_scene_reset(s, (wui_tk_rect2f){0}) == WUI_TK_OK);
    assert(wui_tk_scene_begin_node(s, &owner, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(s, r_at(0, 0, 400, 400), argb(0xFF101010u)) == WUI_TK_OK);
    for (int row = 0; row < 20; row++) {
        assert(wui_tk_scene_add_grid_text_px(
                   s, r_at(20, row * 20, 160, 16), style, argb(0xFFE0E0E0u),
                   wui_tk_cstr(row == edited ? text : "same text")) == WUI_TK_OK);
    }
    if (caret_x >= 0) {
        assert(wui_tk_scene_add_rect_px(s, r_at(caret_x, 100, 2, 16), argb(0xFFFFFFFFu)) == WUI_TK_OK);
    }
    assert(wui_tk_scene_end_scope(s) == WUI_TK_OK);
}

static void scene_damage_columns_test(void) {
    static int owner;
    wui_tk_scene s = {0};
    wui_tk_damage_tracker t = {0};
    wui_tk_damage d = {0};
    for (int pass = 0; pass < 3; ++pass) {
        assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
        assert(wui_tk_scene_begin_node(&s, &owner, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
        if (pass == 1) {
            for (int i = 0; i < 64; ++i) {
                for (int x = 100; x <= 200; x += 100) {
                    assert(wui_tk_scene_add_rect_px(
                        &s, r_at(x, 42 * i, 56, 40), argb(0x80555555u)) == WUI_TK_OK);
                }
            }
            assert(wui_tk_scene_add_rect_px(
                &s, r_at(100, 42 * 65, 56, 40), argb(0x80555555u)) == WUI_TK_OK);
            assert(wui_tk_scene_add_rect_px(
                &s, r_at(20, 41 * 10, 840, 60), argb(0xFFFFFFFFu)) == WUI_TK_OK);
        }
        assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
        wui_tk_damage_track(&t, &s, &d);
        if (pass > 0) {
            assert(!wui_tk_damage_is_all(&d) && d.count <= 6);
            for (int i = 0; i < 64; ++i) {
                assert(damage_covers(&d, r_at(100, i * 42, 56, 40)));
                assert(damage_covers(&d, r_at(200, i * 42, 56, 40)));
            }
            assert(damage_covers(&d, r_at(100, 42 * 65, 56, 40)));
            assert(damage_covers(&d, r_at(20, 410, 840, 60)));
            assert(!damage_touches(&d, r_at(156, 0, 44, 350)));
            assert(!damage_touches(&d, r_at(156, 510, 44, 42 * 50)));
            assert(!damage_touches(&d, r_at(100, 42 * 64, 56, 40)));
        }
    }
    wui_tk_damage_tracker_destroy(&t);
    wui_tk_scene_destroy(&s);
}

static void scene_damage_highlight_test(void) {
    static int owner;
    wui_tk_scene scene = {0};
    for (int x = 0; x <= 900; x += 900) {
        wui_tk_damage_tracker tracker = {0};
        for (int frame = 0; frame < 3; ++frame) {
            assert(wui_tk_scene_reset(&scene, (wui_tk_rect2f){0}) == WUI_TK_OK);
            assert(wui_tk_scene_begin_node(&scene, &owner, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
            if (frame == 1) {
                for (int row = 0; row < 40; ++row) {
                    assert(wui_tk_scene_add_rect_px(
                        &scene, r_at(x, row * 20, 100, 20), argb(0xFF333333u)) == WUI_TK_OK);
                }
                assert(wui_tk_scene_add_rect_px(
                    &scene, r_at(0, 100, 1000, 20), argb(0x80555555u)) == WUI_TK_OK);
            }
            assert(wui_tk_scene_end_scope(&scene) == WUI_TK_OK);
            wui_tk_damage d;
            wui_tk_damage_track(&tracker, &scene, &d);
            if (!frame) continue;
            assert(!wui_tk_damage_is_all(&d) && d.count == 2);
            assert(!wui_tk_rect2i_overlaps(d.rects[0], d.rects[1]));
            assert(damage_covers(&d, r_at(x, 0, 100, 800)));
            assert(damage_covers(&d, r_at(x ? 0 : 100, 100, 900, 20)));
        }
        wui_tk_damage_tracker_destroy(&tracker);
    }
    wui_tk_scene_destroy(&scene);
}

static void scene_damage_shifted_rows_test(void) {
    wui_tk_scene s = {0};
    wui_tk_damage_tracker t = {0};
    wui_tk_damage d = {0};
    for (int start = 0; start < 2; start++) {
        assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
        for (int i = start; i < start + 6; ++i) {
            assert(wui_tk_scene_add_rect_px(&s, r_at(0, i * 40, 32, 12),
                                             argb(0xFF112233u)) == WUI_TK_OK);
        }
        wui_tk_damage_track(&t, &s, &d);
    }
    assert(d.count == 2 && damage_covers(&d, r_at(0, 0, 32, 12)));
    assert(damage_covers(&d, r_at(0, 240, 32, 12)));
    assert(!damage_touches(&d, r_at(0, 40, 32, 172)));
    wui_tk_damage_tracker_destroy(&t);
    wui_tk_scene_destroy(&s);
}

static void scene_damage_op_diff_test(void) {
    const wui_tk_rect2i caret = r_at(300, 100, 2, 16);
    const wui_tk_rect2i moved = r_at(320, 100, 2, 16);
    wui_tk_scene s = {0};
    wui_tk_damage_tracker t = {0};
    wui_tk_damage d = {0};
    emit_editor(&s, -1, NULL, 300);
    wui_tk_damage_track(&t, &s, &d);

    /* A caret that blinks or moves damages only its own pixels. */
    emit_editor(&s, -1, NULL, -1);
    wui_tk_damage_track(&t, &s, &d);
    assert(!wui_tk_damage_is_all(&d) && d.count == 1 && wui_tk_rect2i_eq(d.rects[0], caret));
    emit_editor(&s, -1, NULL, 300);
    wui_tk_damage_track(&t, &s, &d);
    assert(d.count == 1 && wui_tk_rect2i_eq(d.rects[0], caret));
    emit_editor(&s, -1, NULL, 320);
    wui_tk_damage_track(&t, &s, &d);
    assert(d.count == 2 && damage_covers(&d, caret) && damage_covers(&d, moved));

    /* An edited row damages only that row. */
    emit_editor(&s, 5, "same texts", 320);
    wui_tk_damage_track(&t, &s, &d);
    assert(!wui_tk_damage_is_all(&d) && damage_covers(&d, r_at(20, 100, 80, 16)));
    assert(!damage_touches(&d, r_at(0, 0, 400, 96)) && !damage_touches(&d, r_at(0, 120, 400, 280)));
    wui_tk_damage_tracker_destroy(&t);
    wui_tk_scene_destroy(&s);
}

int main(void) {
    scene_builder_bounds_test();
    scene_copy_test();
    scene_rect_stroke_test();
    scene_border_test();
    scene_wavy_underline_test();
    scene_node_origin_test();
    scene_damage_test();
    damage_bounds_test();
    damage_overflow_test();
    scene_part_damage_test();
    scene_clip_damage_test();
    scene_rounded_clip_damage_test();
    scene_damage_empty_scene_test();
    scene_damage_nested_copy_test();
    scene_damage_shifted_scope_test();
    scene_damage_changed_sibling_test();
    scene_damage_reordered_groups_test();
    scene_damage_reparented_scope_test();
    scene_damage_many_scopes_test();
    scene_damage_columns_test();
    scene_damage_highlight_test();
    scene_damage_shifted_rows_test();
    scene_damage_op_diff_test();
    scene_damage_op_diff_random_test();
    scene_px_misc_ops_test();
    scene_px_circle_and_ripple_test();
    scene_text_run_test();
    scene_text_batch_test();
    scene_gpu_image_px_test();
    printf("PASS: scene_px tests\n");
    return 0;
}
