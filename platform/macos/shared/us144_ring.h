/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef US144_RING_H
#define US144_RING_H
#include "us144_shm.h"
static inline float *us144_shm_capture_ring(us144_shm_header *hdr) {
	return (float *)((uint8_t *)hdr + US144_SHM_CAPTURE_OFFSET);
}
static inline float *us144_shm_playback_ring(us144_shm_header *hdr) {
	return (float *)((uint8_t *)hdr + US144_SHM_PLAYBACK_OFFSET);
}
static inline int us144_shm_header_ok(const us144_shm_header *hdr) {
	return hdr && hdr->magic == US144_SHM_MAGIC && hdr->version == US144_SHM_VERSION;
}
uint32_t us144_ring_read_capture(const us144_shm_header *hdr, uint64_t read_pos, float *dst, uint32_t frames);
void us144_ring_write_playback(us144_shm_header *hdr, uint64_t write_pos, const float *src, uint32_t frames);
uint32_t us144_ring_read_playback(const us144_shm_header *hdr, uint64_t read_pos, float *dst, uint32_t frames);
uint64_t us144_ring_capture_read_cursor(const us144_shm_header *hdr, uint64_t prev_read);
int us144_shm_device_live(const us144_shm_header *hdr, uint64_t last_seen_write, uint64_t now_write);
#endif
