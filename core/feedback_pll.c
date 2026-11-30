// SPDX-License-Identifier: GPL-2.0-only
#include "us144/feedback_pll.h"

void us144_pll_reset(us144_pll *pll, unsigned int rate_hz)
{
	if (!pll)
		return;
	pll->freq_q16 = ((uint32_t)rate_hz << 16) / 8000U;
	pll->phase_accum = 0;
	pll->skip_count = 4;
	pll->synced = 0;
}

void us144_pll_on_feedback(us144_pll *pll, const uint8_t *pkt, size_t len)
{
	uint32_t sum_frames_3ms, target_freq_q16;
	if (!pll || !pkt || len < 1)
		return;
	if (pll->skip_count > 0) {
		pll->skip_count--;
		return;
	}
	if (len >= 3)
		sum_frames_3ms = (uint32_t)pkt[0] + pkt[1] + pkt[2];
	else
		sum_frames_3ms = (uint32_t)pkt[0] * 3U;
	target_freq_q16 = (sum_frames_3ms << 16) / 24U;
	pll->freq_q16 = (pll->freq_q16 * US144_PLL_FILTER_OLD_WEIGHT +
			 target_freq_q16 * US144_PLL_FILTER_NEW_WEIGHT) /
			US144_PLL_FILTER_DIVISOR;
	pll->synced = 1;
}

unsigned int us144_pll_next_packet_frames(us144_pll *pll)
{
	unsigned int frames;
	if (!pll)
		return 0;
	pll->phase_accum += pll->freq_q16;
	frames = pll->phase_accum >> 16;
	pll->phase_accum &= 0xFFFF;
	if (frames > US144_MAX_FRAMES_PER_PACKET)
		frames = US144_MAX_FRAMES_PER_PACKET;
	return frames;
}
