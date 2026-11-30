/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef US144_HAL_BRIDGE_H
#define US144_HAL_BRIDGE_H

#include <stdint.h>

int us144_hal_bridge_start(unsigned int sample_rate_hz);
void us144_hal_bridge_stop(void);
int us144_hal_bridge_is_live(void);
/* Non-RT: check daemon SHM PRESENT (may briefly mmap). */
int us144_hal_bridge_probe_present(void);
/* Non-RT: model-specific display name from daemon identity; static string. */
const char *us144_hal_bridge_device_name(void);
unsigned int us144_hal_bridge_sample_rate(void);
/* Non-zero while HAL asked daemon to retune and sample_rate not yet echoed. */
unsigned int us144_hal_bridge_pending_requested_rate(void);
/* Non-RT: ask daemon to reopen USB at rate_hz (SHM requested_sample_rate). */
int us144_hal_bridge_request_rate(unsigned int rate_hz);
/* Hot path: capture write cursor when live; returns 0 on success. */
int us144_hal_bridge_capture_write_frames(uint64_t *out_frames);
void us144_hal_bridge_read_input(float *buf, uint32_t frames);
void us144_hal_bridge_write_mix(const float *buf, uint32_t frames);

#endif
