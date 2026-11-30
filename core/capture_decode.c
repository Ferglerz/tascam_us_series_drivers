// SPDX-License-Identifier: GPL-2.0-only
#include "us144/capture_decode.h"
#include "us144/protocol.h"

#ifdef __KERNEL__
#include <asm/unaligned.h>
static inline uint64_t us144_load_le64(const uint8_t *p)
{
	return get_unaligned_le64(p);
}
#else
static inline uint64_t us144_load_le64(const uint8_t *p)
{
	uint64_t v = 0;
	int i;
	for (i = 0; i < 8; i++)
		v |= ((uint64_t)p[i]) << (8 * i);
	return v;
}
#endif

static void us144_unpack_8bytes(const uint8_t *src, uint8_t *out_bit0, uint8_t *out_bit1)
{
	uint64_t val = us144_load_le64(src);
	*out_bit0 = (uint8_t)((((val >> 0) & 1) << 7) | (((val >> 8) & 1) << 6) |
			      (((val >> 16) & 1) << 5) | (((val >> 24) & 1) << 4) |
			      (((val >> 32) & 1) << 3) | (((val >> 40) & 1) << 2) |
			      (((val >> 48) & 1) << 1) | (((val >> 56) & 1) << 0));
	*out_bit1 = (uint8_t)((((val >> 1) & 1) << 7) | (((val >> 9) & 1) << 6) |
			      (((val >> 17) & 1) << 5) | (((val >> 25) & 1) << 4) |
			      (((val >> 33) & 1) << 3) | (((val >> 41) & 1) << 2) |
			      (((val >> 49) & 1) << 1) | (((val >> 57) & 1) << 0));
}

void us144_decode_capture_frames(const uint8_t *src, int frames, int32_t *dst)
{
	int i;
	uint8_t h[4], m[4], l[4];
	for (i = 0; i < frames; i++) {
		const uint8_t *a = src + (i * US144_CAPTURE_BYTES_PER_FRAME);
		const uint8_t *b = a + 32;
		us144_unpack_8bytes(a, &h[0], &h[2]);
		us144_unpack_8bytes(a + 8, &m[0], &m[2]);
		us144_unpack_8bytes(a + 16, &l[0], &l[2]);
		us144_unpack_8bytes(b, &h[1], &h[3]);
		us144_unpack_8bytes(b + 8, &m[1], &m[3]);
		us144_unpack_8bytes(b + 16, &l[1], &l[3]);
		*dst++ = (int32_t)((h[0] << 24) | (m[0] << 16) | (l[0] << 8));
		*dst++ = (int32_t)((h[1] << 24) | (m[1] << 16) | (l[1] << 8));
		*dst++ = (int32_t)((h[2] << 24) | (m[2] << 16) | (l[2] << 8));
		*dst++ = (int32_t)((h[3] << 24) | (m[3] << 16) | (l[3] << 8));
	}
}
