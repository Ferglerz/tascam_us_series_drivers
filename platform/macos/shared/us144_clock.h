/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef US144_CLOCK_H
#define US144_CLOCK_H
#include <stdint.h>

static inline double us144_clock_ticks_per_frame(uint32_t numer, uint32_t denom, double rate)
{
    return (double)denom / numer * 1000000000.0 / rate;
}

/* USB completions arrive in batches. Do not publish their millisecond-scale
 * scheduling jitter as a discontinuity in Core Audio's clock. Follow long-term
 * drift, limiting each timestamp interval's correction to 200 ppm. */
static inline uint64_t us144_clock_next_host(uint64_t previous, uint64_t frames,
                                            double ticks_per_frame, uint64_t observed)
{
    double interval = frames * ticks_per_frame;
    double expected = previous + interval;
    double correction = ((double)observed - expected) / 64.0;
    double limit = interval * 0.0002;
    if (correction > limit) correction = limit;
    if (correction < -limit) correction = -limit;
    return (uint64_t)(expected + correction);
}
#endif
