/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef US122_PROTOCOL_H
#define US122_PROTOCOL_H

#include "us144/protocol.h"

#define US122_EP_PLAYBACK 0x02
#define US122_EP_CAPTURE 0x81

#define US122_NUM_CHANNELS 2
#define US122_BYTES_PER_FRAME 6
#define US122_MAX_PACKET_SIZE 78
/* 8 ms per transfer at high speed, 32 ms queued. */
#define US122_ISO_PACKETS_PER_URB 64
#define US122_NUM_URBS 4

#define US122_RT_H2D_CLASS_EP US144_RT_H2D_CLASS_EP

static inline unsigned int us122_packet_bytes(unsigned int rate, unsigned int *phase)
{
    *phase += rate;
    unsigned int frames = *phase / 8000u;
    *phase %= 8000u;
    return frames * US122_BYTES_PER_FRAME;
}
/* The capture stream is the clock reference for this asynchronous device.
 * Replay its packet lengths on OUT, using nominal pacing only during startup. */
#define US122_CLOCK_PACKETS 1024u
typedef struct us122_packet_clock {
    unsigned int phase, read, write;
    uint8_t bytes[US122_CLOCK_PACKETS];
} us122_packet_clock;
static inline void us122_clock_observe(us122_packet_clock *clock, unsigned int bytes)
{
    if (!bytes || bytes > US122_MAX_PACKET_SIZE || bytes % US122_BYTES_PER_FRAME) return;
    if (clock->write - clock->read == US122_CLOCK_PACKETS) clock->read++;
    clock->bytes[clock->write++ % US122_CLOCK_PACKETS] = (uint8_t)bytes;
}
static inline unsigned int us122_clock_next(us122_packet_clock *clock, unsigned int rate)
{
    unsigned int nominal = us122_packet_bytes(rate, &clock->phase);
    if (clock->write != clock->read) return clock->bytes[clock->read++ % US122_CLOCK_PACKETS];
    return nominal;
}
#endif /* US122_PROTOCOL_H */
