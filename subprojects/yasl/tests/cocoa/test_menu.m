#import <AppKit/AppKit.h>
#include <common/private_native.h>
#include <common/private_native_cocoa.h>
#include <common/backend.h>
#import <objc/runtime.h>
#include <assert.h>

static NSWindow *key_window;

/* Replaces -[NSApplication keyWindow], because a test process cannot rely on
 * becoming the active application. */
static NSWindow *get_key_window(id app, SEL selector)
{
    (void)app;
    (void)selector;
    return key_window;
}

static NSMenuItem *find_item(NSMenu *menu, SEL action)
{
    for (NSMenuItem *item in menu.itemArray) {
        if (item.action == action)
            return item;
        NSMenuItem *found = item.submenu ? find_item(item.submenu, action) : nil;
        if (found)
            return found;
    }
    return nil;
}

static NSString *shortcut(SEL action)
{
    NSMenuItem *item = find_item(NSApp.mainMenu, action);
    assert(item);
    if ([item.menu.delegate respondsToSelector:@selector(menuNeedsUpdate:)])
        [item.menu.delegate menuNeedsUpdate:item.menu];
    return item.keyEquivalent;
}

int main(void)
{
    @autoreleasepool {
        struct yasl_private_display *display = yasl_private_display_open(NULL, NULL);
        assert(display);
        struct yasl_private_window_spec spec = {.title = "Menu test", .size = {320, 240}};
        struct yasl_surface *surface = yasl_private_surface_create_toplevel(display, &spec);
        assert(surface);
        assert(NSApp.windowsMenu && NSApp.windowsMenu.supermenu == NSApp.mainMenu);

        Method method = class_getInstanceMethod([NSApp class], @selector(keyWindow));
        IMP saved = method_setImplementation(method, (IMP)get_key_window);
        struct {
            SEL action;
            NSString *key;
        } items[] = {
            {@selector(hide:), @"h"}, {@selector(performMiniaturize:), @"m"},
            {@selector(cut:), @"x"},  {@selector(copy:), @"c"},
            {@selector(paste:), @"v"}, {@selector(selectAll:), @"a"},
        };
        /* A native window, such as a file dialog, uses the menu shortcuts. A
         * YASL window receives the same keys itself. */
        for (size_t i = 0; i < sizeof(items) / sizeof(items[0]); i++) {
            key_window = nil;
            assert([shortcut(items[i].action) isEqualToString:items[i].key]);
            key_window = yasl_private_cocoa_surface_get_window(surface);
            assert(shortcut(items[i].action).length == 0);
            assert([shortcut(@selector(terminate:)) isEqualToString:@"q"]);
        }
        method_setImplementation(method, saved);
        yasl_private_surface_destroy(surface);
        yasl_private_display_close(display);

        /* The menu of the application stays when the display opens again. */
        NSMenu *own = [[[NSMenu alloc] initWithTitle:@""] autorelease];
        [own addItemWithTitle:@"Own" action:NULL keyEquivalent:@""];
        NSApp.mainMenu = own;
        display = yasl_private_display_open(NULL, NULL);
        assert(display && NSApp.mainMenu == own && own.numberOfItems == 1);
        yasl_private_display_close(display);
    }
    return 0;
}
