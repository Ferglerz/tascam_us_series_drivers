// SPDX-License-Identifier: GPL-2.0-only
#include "us144_ring.h"
#include <string.h>

uint32_t us144_ring_read_capture(const us144_shm_header *hdr, uint64_t read_pos, float *dst,
				 uint32_t frames)
{
	const float *ring;
	uint64_t available, write;
	uint32_t i, n;

	if (!hdr || !dst || !us144_shm_header_ok(hdr) || frames == 0)
		return 0;
	ring = us144_shm_capture_ring((us144_shm_header *)hdr);
	write = us144_shm_load_u64(&hdr->capture_write_frames);
	if (write <= read_pos)
		return 0;
	available = write - read_pos;
	n = frames;
	if ((uint64_t)n > available)
		n = (uint32_t)available;
	for (i = 0; i < n; i++) {
		uint64_t idx = (read_pos + i) & US144_SHM_RING_MASK;
		memcpy(&dst[i * US144_SHM_CHANNELS], &ring[idx * US144_SHM_CHANNELS],
		       US144_SHM_CHANNELS * sizeof(float));
	}
	return n;
}

void us144_ring_write_playback(us144_shm_header *hdr, uint64_t write_pos, const float *src,
			       uint32_t frames)
{
	float *ring;
	uint32_t i;

	if (!hdr || !src || !us144_shm_header_ok(hdr) || frames == 0)
		return;
	ring = us144_shm_playback_ring(hdr);
	for (i = 0; i < frames; i++) {
		uint64_t idx = (write_pos + i) & US144_SHM_RING_MASK;
		memcpy(&ring[idx * US144_SHM_CHANNELS], &src[i * US144_SHM_CHANNELS],
		       US144_SHM_CHANNELS * sizeof(float));
	}
}

uint32_t us144_ring_read_playback(const us144_shm_header *hdr, uint64_t read_pos, float *dst,
				  uint32_t frames)
{
	const float *ring;
	uint64_t available, write;
	uint32_t i, n;

	if (!dst || frames == 0)
		return 0;
	memset(dst, 0, (size_t)frames * US144_SHM_CHANNELS * sizeof(float));
	if (!hdr || !us144_shm_header_ok(hdr) || !us144_shm_load_u32(&hdr->playback_active))
		return 0;
	write = us144_shm_load_u64(&hdr->playback_write_frames);
	if (write <= read_pos)
		return 0;
	ring = us144_shm_playback_ring((us144_shm_header *)hdr);
	available = write - read_pos;
	n = frames;
	if ((uint64_t)n > available)
		n = (uint32_t)available;
	for (i = 0; i < n; i++) {
		uint64_t idx = (read_pos + i) & US144_SHM_RING_MASK;
		memcpy(&dst[i * US144_SHM_CHANNELS], &ring[idx * US144_SHM_CHANNELS],
		       US144_SHM_CHANNELS * sizeof(float));
	}
	return n;
}

uint64_t us144_ring_capture_read_cursor(const us144_shm_header *hdr, uint64_t prev_read)
{
	uint64_t write, target;

	if (!hdr || !us144_shm_header_ok(hdr))
		return prev_read;
	write = us144_shm_load_u64(&hdr->capture_write_frames);
	if (write <= hdr->latency_frames)
		return prev_read;
	target = write - hdr->latency_frames;
	if (prev_read == 0 || prev_read + (US144_SHM_RING_FRAMES / 2) < target)
		return target;
	/* Do not rewind a healthy reader: that repeats recorded samples.
	 * A smaller write counter identifies a daemon restart. */
	if (prev_read > write)
		return target;
	return prev_read;
}

int us144_shm_device_live(const us144_shm_header *hdr, uint64_t last_seen_write, uint64_t now_write)
{
	uint32_t flags;

	if (!hdr || !us144_shm_header_ok(hdr))
		return 0;
	flags = us144_shm_load_u32(&hdr->flags);
	if (!(flags & US144_SHM_FLAG_PRESENT))
		return 0;
	(void)last_seen_write;
	return now_write > 0 && (flags & US144_SHM_FLAG_RUNNING);
}
