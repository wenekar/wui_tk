#ifndef WUI_TK_METAL_FRAME_LOG_H
#define WUI_TK_METAL_FRAME_LOG_H

#import <Metal/Metal.h>
#include "render/internal/metal_target.h"

@interface WuiTkMetalFrameLog : NSObject
- (instancetype)initWithPath:(const char *)path;
- (void)recordFrame:(wui_tk_metal_frame_timing)timing
             result:(const char *)result
             status:(wui_tk_status)status;
- (void)watchFrame:(uint64_t)frame
           command:(id<MTLCommandBuffer>)command
          drawable:(id<MTLDrawable>)drawable;
- (void)close;
@end

#endif
