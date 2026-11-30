/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef US144_CAPTURE_DECODE_H
#define US144_CAPTURE_DECODE_H

#include "us144/types.h"

void us144_decode_capture_frames(const uint8_t *src, int frames, int32_t *dst);

#endif
