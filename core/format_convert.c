// SPDX-License-Identifier: GPL-2.0-only
#include "us144/format_convert.h"
#include "us144/protocol.h"

void us144_s32_to_f32(const int32_t *src, float *dst, size_t samples)
{
	size_t i;
	const float scale = 1.0f / 2147483648.0f;
	if (!src || !dst) return;
	for (i = 0; i < samples; i++)
		dst[i] = (float)src[i] * scale;
}

void us144_f32_to_s24_3le_4ch(const float *src, uint8_t *dst, size_t frames)
{
	size_t f, c;
	if (!src || !dst) return;
	for (f = 0; f < frames; f++) {
		for (c = 0; c < US144_NUM_CHANNELS; c++) {
			float x = src[f * US144_NUM_CHANNELS + c];
			int32_t s;
			if (x > 1.0f) x = 1.0f;
			if (x < -1.0f) x = -1.0f;
			s = (int32_t)(x * 8388607.0f);
			*dst++ = (uint8_t)(s & 0xff);
			*dst++ = (uint8_t)((s >> 8) & 0xff);
			*dst++ = (uint8_t)((s >> 16) & 0xff);
		}
	}
}
