#ifndef YASL_PRIVATE_COMMON_SCALE_H
#define YASL_PRIVATE_COMMON_SCALE_H

#include <limits.h>
#include <math.h>
#include <stdint.h>

#ifndef YASL_PRIVATE_SCALE_UNIT
#define YASL_PRIVATE_SCALE_UNIT 120
#endif

static inline int yasl_scale_device_px(int logical, uint32_t scale_120)
{
    /* Treat an unset scale as 1x so positive logical extents remain valid. */
    uint32_t scale = scale_120 ? scale_120 : YASL_PRIVATE_SCALE_UNIT;
    if (logical == 0)
        return 0;
    if (scale == YASL_PRIVATE_SCALE_UNIT)
        return logical;
    int64_t num = (int64_t)logical * (int64_t)scale;
    int64_t half = YASL_PRIVATE_SCALE_UNIT / 2;
    int64_t px = (num + (num < 0 ? -half : half)) / YASL_PRIVATE_SCALE_UNIT;
    if (logical > 0 && px < 1)
        px = 1;
    if (px > INT_MAX)
        return INT_MAX;
    if (px < INT_MIN)
        return INT_MIN;
    return (int)px;
}

static inline int yasl_scale_logical_px(int device, uint32_t scale_120)
{
    uint32_t scale = scale_120 ? scale_120 : YASL_PRIVATE_SCALE_UNIT;
    if (device == 0)
        return 0;
    if (scale == YASL_PRIVATE_SCALE_UNIT)
        return device;
    int64_t num = (int64_t)device * YASL_PRIVATE_SCALE_UNIT;
    int64_t half = (int64_t)(scale / 2);
    int64_t logical = (num + (num < 0 ? -half : half)) / (int64_t)scale;
    if (device > 0 && logical < 1)
        logical = 1;
    if (logical > INT_MAX)
        return INT_MAX;
    if (logical < INT_MIN)
        return INT_MIN;
    return (int)logical;
}

static inline double yasl_scale_to_double(uint32_t scale_120)
{
    return (double)scale_120 / (double)YASL_PRIVATE_SCALE_UNIT;
}

static inline int yasl_scale_ceil_int(uint32_t scale_120)
{
    if (scale_120 <= YASL_PRIVATE_SCALE_UNIT)
        return 1;
    uint64_t scaled = ((uint64_t)scale_120 + (YASL_PRIVATE_SCALE_UNIT - 1)) /
                      YASL_PRIVATE_SCALE_UNIT;
    return scaled > (uint64_t)INT_MAX ? INT_MAX : (int)scaled;
}

static inline uint32_t yasl_scale_from_double(double s)
{
    if (!isfinite(s) || s <= 1.0)
        return YASL_PRIVATE_SCALE_UNIT;
    double scaled = s * (double)YASL_PRIVATE_SCALE_UNIT;
    if (scaled >= (double)UINT32_MAX - 0.5)
        return UINT32_MAX;
    uint32_t out = (uint32_t)(scaled + 0.5);
    return out < YASL_PRIVATE_SCALE_UNIT ? YASL_PRIVATE_SCALE_UNIT : out;
}

#endif
