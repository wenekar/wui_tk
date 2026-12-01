// Zig translate-c FFI smoke tests for wui_tk C17 headers and static libraries.

const std = @import("std");
const c = @import("wui_tk_c");

test "wui_tk_str empty and literal contracts" {
    const empty = std.mem.zeroes(c.wui_tk_str);
    try std.testing.expect(c.wui_tk_str_is_empty(empty));
    try std.testing.expectEqual(@as(usize, 0), empty.len);

    const poisoned = c.wui_tk_str_from(@ptrFromInt(1), 0);
    try std.testing.expect(c.wui_tk_str_is_empty(poisoned));
    try std.testing.expect(c.wui_tk_str_eq(empty, poisoned));

    const hello = c.wui_tk_str_from("AutoEdit", 8);
    const same = c.wui_tk_str_from("AutoEdit", 8);
    try std.testing.expect(!c.wui_tk_str_is_empty(hello));
    try std.testing.expect(c.wui_tk_str_eq(hello, same));
}

test "wui_tk_color and wui_tk_palette_preset" {
    const col = c.wui_tk_rgba(32, 64, 128, 255);
    try std.testing.expectEqual(@as(u8, 32), col.r);
    try std.testing.expectEqual(@as(u8, 64), col.g);
    try std.testing.expectEqual(@as(u8, 128), col.b);
    try std.testing.expectEqual(@as(u8, 255), col.a);

    const pal = c.wui_tk_palette_preset(c.WUI_TK_THEME_DARK);
    try std.testing.expectEqual(@as(u8, 255), pal.background.a);
    try std.testing.expectEqual(@as(c.wui_tk_status, c.WUI_TK_OK), c.wui_tk_palette_validate(&pal, null));
}

test "wui_tk_xform zero initialization and translation" {
    const identity = std.mem.zeroes(c.wui_tk_xform);
    try std.testing.expectApproxEqAbs(@as(f32, 1.0), c.wui_tk_xform_opacity(identity), 1e-6);

    const p = c.wui_tk_vec2f_make(12.0, -5.0);
    const q = c.wui_tk_xform_apply(identity, p);
    try std.testing.expectApproxEqAbs(@as(f32, 12.0), q.x, 1e-6);
    try std.testing.expectApproxEqAbs(@as(f32, -5.0), q.y, 1e-6);

    const tr = c.wui_tk_xform_translate(4.0, 9.0);
    const moved = c.wui_tk_xform_apply(tr, p);
    try std.testing.expectApproxEqAbs(@as(f32, 16.0), moved.x, 1e-6);
    try std.testing.expectApproxEqAbs(@as(f32, 4.0), moved.y, 1e-6);
}

test "wui_tk version, uax29, chrome, and flex" {
    var buf: [32]u8 = undefined;
    const formatted = try std.fmt.bufPrint(&buf, "{d}.{d}.{d}", .{
        c.WUI_TK_VERSION_MAJOR,
        c.WUI_TK_VERSION_MINOR,
        c.WUI_TK_VERSION_PATCH,
    });
    try std.testing.expectEqualStrings(std.mem.span(c.wui_tk_version_string()), formatted);
    try std.testing.expectEqualStrings(c.WUI_TK_VERSION_STRING, formatted);

    const sample = c.wui_tk_str_from("hello world", 11);
    try std.testing.expectEqual(@as(usize, 6), c.wui_tk_utf8_next_word(sample, 0));

    var items = [_]c.wui_tk_flex_item{
        .{ .size = 20.0, .min_size = 10.0, .max_size = 80.0, .grow = 1.0, .shrink = 1.0, .can_grow = 1, .can_shrink = 1, .reserved = .{ 0, 0 } },
        .{ .size = 20.0, .min_size = 10.0, .max_size = 80.0, .grow = 1.0, .shrink = 1.0, .can_grow = 1, .can_shrink = 1, .reserved = .{ 0, 0 } },
    };
    const rem = c.wui_tk_flex_distribute_space(&items, items.len, 40.0, null);
    try std.testing.expectApproxEqAbs(@as(f32, 0.0), rem, 1e-4);
    try std.testing.expectApproxEqAbs(@as(f32, 40.0), items[0].size, 1e-4);

    const layout = c.wui_tk_chrome_resolve_layout(c.WUI_TK_PLATFORM_MACOS, null);
    try std.testing.expectEqual(@as(u8, 1), layout.on_left);
}

test "wui_tk_arena and wui_tk_scene lifecycle" {
    var arena = std.mem.zeroes(c.wui_tk_arena);
    try std.testing.expectEqual(@as(c.wui_tk_status, c.WUI_TK_OK), c.wui_tk_arena_init(&arena, 2048));
    defer c.wui_tk_arena_destroy(&arena);

    const copied = c.wui_tk_arena_dup_str(&arena, c.wui_tk_str_from("wui_tk", 6));
    try std.testing.expectEqual(@as(usize, 6), copied.len);

    var scene = std.mem.zeroes(c.wui_tk_scene);
    const viewport = c.wui_tk_rect2f_make(0.0, 0.0, 640.0, 480.0);
    try std.testing.expectEqual(@as(c.wui_tk_status, c.WUI_TK_OK), c.wui_tk_scene_reset(&scene, viewport));
    defer c.wui_tk_scene_destroy(&scene);

    try std.testing.expectEqual(
        @as(c.wui_tk_status, c.WUI_TK_OK),
        c.wui_tk_scene_add_rect(
            &scene,
            c.wui_tk_rect2f_make(8.0, 8.0, 120.0, 32.0),
            c.wui_tk_rgba(48, 96, 200, 255),
            6.0,
            c.wui_tk_rgba(255, 255, 255, 255),
            1.0,
            c.WUI_TK_CORNER_ALL,
        ),
    );
    try std.testing.expect(scene.op_count >= 1);
    try std.testing.expect(scene.instance_count == 1);
}
