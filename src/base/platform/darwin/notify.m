/* macOS AppKit / UserNotifications helpers for wui_tk. */

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>
#import <UserNotifications/UserNotifications.h>

#include "wui_tk/platform.h"

#include <math.h>

@interface WuiTkNotificationDelegate : NSObject <UNUserNotificationCenterDelegate>
@end

@implementation WuiTkNotificationDelegate
- (void)userNotificationCenter:(UNUserNotificationCenter *)center
       willPresentNotification:(UNNotification *)notification
         withCompletionHandler:(void (^)(UNNotificationPresentationOptions))completionHandler
{
    (void)center;
    (void)notification;
    completionHandler(UNNotificationPresentationOptionBanner);
}
@end

static WuiTkNotificationDelegate *g_notification_delegate;
static bool g_auth_requested;

static bool notifications_available(void) {
    static int available = -1;
    if (available < 0) {
        NSBundle *bundle = [NSBundle mainBundle];
        available = bundle.bundleIdentifier &&
                    [bundle.bundlePath.pathExtension isEqualToString:@"app"];
    }
    return available != 0;
}

void wui_tk_platform_notify(const char *title, const char *body) {
    if (!notifications_available()) {
        return;
    }
    @autoreleasepool {
        NSString *heading = [NSString stringWithUTF8String:title ? title : ""];
        NSString *message = [NSString stringWithUTF8String:body ? body : ""];
        if (!heading || !message) {
            return;
        }
        UNMutableNotificationContent *content = [[UNMutableNotificationContent alloc] init];
        content.title = heading;
        content.body = message;
        UNUserNotificationCenter *center = [UNUserNotificationCenter currentNotificationCenter];
        if (!g_notification_delegate) {
            g_notification_delegate = [[WuiTkNotificationDelegate alloc] init];
            center.delegate = g_notification_delegate;
        }
        if (!g_auth_requested) {
            g_auth_requested = true;
            [center requestAuthorizationWithOptions:UNAuthorizationOptionAlert
                                  completionHandler:^(BOOL granted, NSError *error) {
                (void)granted;
                (void)error;
            }];
        }
        NSString *identifier = [[NSUUID UUID] UUIDString];
        UNNotificationRequest *request =
            [UNNotificationRequest requestWithIdentifier:identifier
                                                 content:content
                                                 trigger:nil];
        [center addNotificationRequest:request withCompletionHandler:nil];
        [content release];
    }
}

void wui_tk_platform_open_url(const char *url) {
    if (!url || !wui_tk_str_url_scheme_allowed(url)) {
        return;
    }
    @autoreleasepool {
        NSString *str = [NSString stringWithUTF8String:url];
        if (!str) {
            return;
        }
        NSURL *ns_url = [NSURL URLWithString:str];
        if (!ns_url) {
            return;
        }
        [[NSWorkspace sharedWorkspace] openURL:ns_url];
    }
}

void wui_tk_platform_bell(void) {
    NSBeep();
}

uint32_t wui_tk_platform_double_click_ms(void) {
    @autoreleasepool {
        NSTimeInterval interval = [NSEvent doubleClickInterval];
        if (!isfinite(interval) || interval <= 0.0) {
            return 0u;
        }
        double ms = interval * 1000.0;
        if (ms > 10000.5) {
            return 0u;
        }
        long long rounded = llround(ms);
        return (rounded > 0 && rounded <= 10000) ? (uint32_t)rounded : 0u;
    }
}
