#import <AppKit/AppKit.h>

#include "common/desktop.h"
#include "common/private_desktop.h"

uint32_t desktop_appearance(void)
{
    @autoreleasepool {
        uint32_t flags = 0;
        NSAppearanceName name = [NSApp.effectiveAppearance
            bestMatchFromAppearancesWithNames:@[NSAppearanceNameAqua, NSAppearanceNameDarkAqua]];
        if ([name isEqualToString:NSAppearanceNameDarkAqua])
            flags |= YASL_PRIVATE_APPEARANCE_DARK;
        else if (name)
            flags |= YASL_PRIVATE_APPEARANCE_LIGHT;
        if ([NSWorkspace sharedWorkspace].accessibilityDisplayShouldIncreaseContrast)
            flags |= YASL_PRIVATE_APPEARANCE_HIGH_CONTRAST;
        return flags;
    }
}
