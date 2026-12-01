#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#include <yasl/yasl.h>
#include <stdio.h>
#include <unistd.h>

/* Keep input local to the test process. AppKit filters repeat events posted
 * via CGEventPostToPid, so enqueue the repeat in the application directly. */
static void key(CGKeyCode code, bool down, bool repeat)
{
    CGEventRef event = CGEventCreateKeyboardEvent(NULL, code, down);
    CGEventSetFlags(event, 0);
    CGEventSetIntegerValueField(event, kCGKeyboardEventAutorepeat, repeat);
    if (repeat)
        [NSApp postEvent:[NSEvent eventWithCGEvent:event] atStart:NO];
    else
        CGEventPostToPid(getpid(), event);
    CFRelease(event);
}

static NSSet *picker_windows(void)
{
    NSArray *windows = [(NSArray *)CGWindowListCopyWindowInfo(
        kCGWindowListOptionOnScreenOnly, kCGNullWindowID) autorelease];
    NSMutableSet *ids = [NSMutableSet set];
    for (NSDictionary *window in windows) {
        NSString *owner = window[(id)kCGWindowOwnerName];
        // Recent macOS hosts the candidate panel inside the client process.
        bool local_panel = [window[(id)kCGWindowOwnerPID] intValue] == getpid() &&
            [[NSApp windowWithWindowNumber:[window[(id)kCGWindowNumber] integerValue]]
                isKindOfClass:[NSPanel class]];
        if (local_panel || [@[@"PressAndHold", @"PAH_Extension", @"TextInputMenuAgent"] containsObject:owner])
            [ids addObject:window[(id)kCGWindowNumber]];
    }
    return ids;
}

static bool run_picker(struct yasl_surface *surface)
{
    struct yasl_native native;
    if (yasl_surface_get_native(surface, &native) || !native.ns_window) {
        fprintf(stderr, "The picker needs a native Cocoa window.\n");
        return false;
    }
    NSWindow *window = (NSWindow *)native.ns_window;
    [NSApp activateIgnoringOtherApps:YES];
    [window makeKeyAndOrderFront:nil];
    struct yasl_text_input input = {.text = "", .caret_x = 40, .caret_y = 40,
                                    .caret_height = 18, .caret_width = 1};
    if (yasl_surface_set_text_input(surface, &input) != 0) return false;

    uint64_t focus_deadline = yasl_time_ns() + 2000000000ull;
    while (!NSApp.active || !window.keyWindow) {
        yasl_event e;
        if (yasl_time_ns() >= focus_deadline || yasl_wait_event(&e, 20) < 0) {
            fprintf(stderr, "The picker test window could not receive keyboard focus.\n");
            return false;
        }
    }
    NSMutableData *document = [NSMutableData data];
    NSSet *before = picker_windows();
    bool typed = false, visible = false;
    uint64_t start = yasl_time_ns();
    uint64_t repeat_at = start + 500000000;
    key(39, true, false);
    while (yasl_time_ns() - start < 6000000000ull) {
        @autoreleasepool {
            yasl_event e;
            int received = yasl_wait_event(&e, 20);
            if (received < 0) goto failed;
            if (received && e.type == YASL_EVENT_TEXT_EDIT) {
                size_t a = e.ime.begin, b = e.ime.end;
                if (a > b || b > document.length) goto failed;
                [document replaceBytesInRange:NSMakeRange(a, b - a)
                                    withBytes:e.text length:e.length];
                NSString *text = [[[NSString alloc] initWithData:document
                    encoding:NSUTF8StringEncoding] autorelease];
                if (!typed && ![text isEqualToString:@"i"]) goto failed;
                typed = true;
                input.text = text.UTF8String;
                input.length = document.length;
                input.selection_begin = input.selection_end = a + e.length;
                input.revision++;
                if (yasl_surface_set_text_input(surface, &input) != 0) goto failed;
            }
            if (visible && [document isEqualToData:[@"ï" dataUsingEncoding:NSUTF8StringEncoding]])
                return true;
            if (visible || !typed) continue;
            NSMutableSet *new_windows = [[picker_windows() mutableCopy] autorelease];
            [new_windows minusSet:before];
            if (new_windows.count) {
                visible = true;
                key(39, false, false);
                key(20, true, false);  /* 3 selects ï in the Turkish picker. */
                key(20, false, false);
            } else if (yasl_time_ns() >= repeat_at) {
                key(39, true, true);
                repeat_at = yasl_time_ns() + 100000000;
            }
        }
    }
failed:
    if (!visible) key(39, false, false);
    fprintf(stderr, "Expected hold i → picker → ï. Initial i: %d, new picker window: %d, final bytes: %s\n",
            typed, visible, document.description.UTF8String);
    return false;
}

int main(void)
{
    @autoreleasepool {
        yasl_surface *surface = yasl_surface_create(&(struct yasl_surface_options){
            .title = "Accent picker test", .width = 320, .height = 180,
        });
        if (!surface) {
            perror("Create accent picker test window");
            return 1;
        }
        bool passed = run_picker(surface);
        yasl_surface_destroy(surface);
        yasl_shutdown();
        return passed ? 0 : 1;
    }
}
