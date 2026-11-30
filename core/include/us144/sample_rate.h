/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef US144_SAMPLE_RATE_H
#define US144_SAMPLE_RATE_H

#include "us144/types.h"

typedef int (*us144_ctrl_fn)(void *ctx, uint8_t bm_request_type, uint8_t b_request,
			     uint16_t w_value, uint16_t w_index, uint8_t *data,
			     uint16_t w_length);

int us144_rate_is_supported(unsigned int rate_hz);
int us144_configure_rate(us144_ctrl_fn ctrl, void *ctx, unsigned int rate_hz);

#endif
