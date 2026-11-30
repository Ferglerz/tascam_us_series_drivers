/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef US144_SHM_H
#define US144_SHM_H
#include <stddef.h>
#include <stdint.h>

#define US144_SHM_MAGIC 0x55313434u
#define US144_SHM_VERSION 3
#define US144_SHM_NAME "/us144mkii_audio"
#define US144_SHM_RING_FRAMES (1u << 16)
#define US144_SHM_RING_MASK (US144_SHM_RING_FRAMES - 1)
#define US144_SHM_CHANNELS 4
#define US144_SHM_NAME_LEN 64

enum us144_shm_flags {
	US144_SHM_FLAG_PRESENT = 1u << 0,
	US144_SHM_FLAG_RUNNING = 1u << 1,
	US144_SHM_FLAG_XRUN = 1u << 2,
	US144_SHM_FLAG_PLL_LOCKED = 1u << 3,
};

/* One producer and one consumer per queue. Counters never wrap in practice. */
#define US144_MIDI_QUEUE_SIZE 4096u
typedef struct us144_midi_queue {
    uint64_t read, write, dropped;
    uint8_t data[US144_MIDI_QUEUE_SIZE];
} us144_midi_queue;

typedef struct us144_shm_header {
	uint32_t magic, version, sample_rate, channels_in, channels_out;
	uint32_t latency_frames, flags, reserved0; /* reserved0: capture packet completions */
	char device_name[US144_SHM_NAME_LEN];
	uint64_t capture_write_frames, playback_write_frames, playback_read_frames;
	uint32_t playback_active;
	/* HAL → daemon: non-zero requests rate change; daemon clears/echoes via sample_rate. */
	uint32_t requested_sample_rate;
	float capture_rms[US144_SHM_CHANNELS];
    uint64_t midi_rx_packets, midi_rx_bytes, midi_tx_bytes;
    uint32_t midi_ready, generation;
    us144_midi_queue midi_input, midi_output;
} us144_shm_header;

#define US144_SHM_CAPTURE_OFFSET ((size_t)sizeof(us144_shm_header))
#define US144_SHM_PLAYBACK_OFFSET (US144_SHM_CAPTURE_OFFSET + (size_t)US144_SHM_RING_FRAMES * US144_SHM_CHANNELS * sizeof(float))
#define US144_SHM_TOTAL_SIZE (US144_SHM_PLAYBACK_OFFSET + (size_t)US144_SHM_RING_FRAMES * US144_SHM_CHANNELS * sizeof(float))

/* POSIX shm name; keep leading '/' (required on macOS). */
static inline const char *us144_shm_posix_name(void)
{
	return US144_SHM_NAME;
}

/* Cross-process counter/flag access (Apple arm64/x86_64). */
static inline uint64_t us144_shm_load_u64(const uint64_t *p)
{
	return __atomic_load_n(p, __ATOMIC_ACQUIRE);
}

static inline void us144_shm_store_u64(uint64_t *p, uint64_t v)
{
	__atomic_store_n(p, v, __ATOMIC_RELEASE);
}

static inline uint64_t us144_shm_add_u64(uint64_t *p, uint64_t delta)
{
	return __atomic_fetch_add(p, delta, __ATOMIC_ACQ_REL);
}

static inline uint32_t us144_shm_load_u32(const uint32_t *p)
{
	return __atomic_load_n(p, __ATOMIC_ACQUIRE);
}

static inline void us144_shm_store_u32(uint32_t *p, uint32_t v)
{
	__atomic_store_n(p, v, __ATOMIC_RELEASE);
}

static inline void us144_shm_or_flags(uint32_t *flags, uint32_t bits)
{
	__atomic_fetch_or(flags, bits, __ATOMIC_ACQ_REL);
}

static inline void us144_shm_and_flags(uint32_t *flags, uint32_t bits)
{
	__atomic_fetch_and(flags, bits, __ATOMIC_ACQ_REL);
}

/* All-or-nothing enqueue prevents a queue overflow from splitting a MIDI message. */
static inline int us144_midi_queue_write(us144_midi_queue *q, const uint8_t *data, size_t n)
{
    uint64_t w = us144_shm_load_u64(&q->write);
    uint64_t r = us144_shm_load_u64(&q->read);
    if (w < r || n > US144_MIDI_QUEUE_SIZE || w - r > US144_MIDI_QUEUE_SIZE - n) {
        us144_shm_add_u64(&q->dropped, n);
        return 0;
    }
    for (size_t i = 0; i < n; i++) q->data[(w + i) % US144_MIDI_QUEUE_SIZE] = data[i];
    us144_shm_store_u64(&q->write, w + n);
    return 1;
}
static inline size_t us144_midi_queue_read(us144_midi_queue *q, uint8_t *data, size_t n)
{
    uint64_t r = us144_shm_load_u64(&q->read);
    uint64_t w = us144_shm_load_u64(&q->write);
    if (w <= r) return 0;
    if (n > w - r) n = (size_t)(w - r);
    for (size_t i = 0; i < n; i++) data[i] = q->data[(r + i) % US144_MIDI_QUEUE_SIZE];
    us144_shm_store_u64(&q->read, r + n);
    return n;
}
#endif
