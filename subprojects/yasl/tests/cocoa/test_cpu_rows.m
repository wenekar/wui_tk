#import <Metal/Metal.h>

#include "platform/cocoa/cpu_rows.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

/* The Format and Help popup widths require padding for texture import.
 * No window, display loop, or presentation is needed to verify the bytes. */
static void check_width(id<MTLDevice> device, size_t width)
{
    enum { ROWS = 4, MAX_WIDTH = 442 };
    assert(width <= MAX_WIDTH);
    size_t packed = width * sizeof(uint32_t);
    size_t stride = cocoa_cpu_row_stride(packed);
    IOSurfaceRef surface = IOSurfaceCreate((__bridge CFDictionaryRef)@{
        (id)kIOSurfaceWidth: @(width),
        (id)kIOSurfaceHeight: @(ROWS),
        (id)kIOSurfaceBytesPerElement: @4,
        (id)kIOSurfaceBytesPerRow: @(stride),
        (id)kIOSurfacePixelFormat: @((uint32_t)'BGRA'),
    });
    assert(surface);
    stride = IOSurfaceGetBytesPerRow(surface);
    assert(stride > packed);
    uint32_t in[ROWS * MAX_WIDTH], out[ROWS * MAX_WIDTH];
    for (size_t i = 0; i < ROWS * width; i++)
        in[i] = 0xff000000u | (uint32_t)i;
    assert(IOSurfaceLock(surface, 0, NULL) == kIOReturnSuccess);
    cocoa_cpu_copy_rows(IOSurfaceGetBaseAddress(surface), stride, in, packed, ROWS, packed);
    assert(IOSurfaceUnlock(surface, 0, NULL) == kIOReturnSuccess);

    MTLTextureDescriptor *desc = [MTLTextureDescriptor
        texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
        width:width height:ROWS mipmapped:NO];
    desc.storageMode = MTLStorageModeShared;
    id<MTLTexture> texture = [device newTextureWithDescriptor:desc iosurface:surface plane:0];
    assert(texture);
    [texture getBytes:out bytesPerRow:packed fromRegion:MTLRegionMake2D(0, 0, width, ROWS)
          mipmapLevel:0];
    assert(memcmp(in, out, packed * ROWS) == 0);

    assert(IOSurfaceLock(surface, kIOSurfaceLockReadOnly, NULL) == kIOReturnSuccess);
    memset(out, 0, packed * ROWS);
    cocoa_cpu_copy_rows(out, packed, IOSurfaceGetBaseAddress(surface), stride, ROWS, packed);
    assert(memcmp(in, out, packed * ROWS) == 0);
    assert(IOSurfaceUnlock(surface, kIOSurfaceLockReadOnly, NULL) == kIOReturnSuccess);
    [texture release];
    CFRelease(surface);
}

int main(void)
{
    @autoreleasepool {
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        if (!device) {
            fprintf(stderr, "skip: no Metal device\n");
            return 77;
        }
        check_width(device, 306);
        check_width(device, 442);
        [device release];
    }
    return 0;
}
