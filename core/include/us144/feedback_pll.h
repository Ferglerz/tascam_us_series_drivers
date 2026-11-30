/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef US144_FEEDBACK_PLL_H
#define US144_FEEDBACK_PLL_H

#include "us144/types.h"
#include "us144/protocol.h"

typedef struct us144_pll {
	uint32_t freq_q16;
	uint32_t phase_accum;
	unsigned int skip_count;
	int synced;
} us144_pll;

void us144_pll_reset(us144_pll *pll, unsigned int rate_hz);
void us144_pll_on_feedback(us144_pll *pll, const uint8_t *pkt, size_t len);
unsigned int us144_pll_next_packet_frames(us144_pll *pll);

#endif
