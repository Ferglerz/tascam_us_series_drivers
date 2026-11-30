/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef US144_FORMAT_CONVERT_H
#define US144_FORMAT_CONVERT_H

#include "us144/types.h"

void us144_s32_to_f32(const int32_t *src, float *dst, size_t samples);
void us144_f32_to_s24_3le_4ch(const float *src, uint8_t *dst, size_t frames);

#endif
