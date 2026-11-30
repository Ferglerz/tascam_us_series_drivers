/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef US144_HAL_MODEL_H
#define US144_HAL_MODEL_H

#include <stdint.h>
#include "us144_shm.h"

typedef struct us144_hal {
	us144_shm_header *shm;
	unsigned int sample_rate;
	uint64_t capture_read_pos;
	uint64_t playback_write_pos;
	int attached;
	int initialized;
	int simulate_capture;
} us144_hal;

typedef enum us144_hal_io_dir {
	US144_HAL_IO_CAPTURE_READ = 0,
	US144_HAL_IO_PLAYBACK_WRITE = 1,
} us144_hal_io_dir;

int us144_hal_init(us144_hal *hal, unsigned int sample_rate_hz);
void us144_hal_shutdown(us144_hal *hal);
int us144_hal_attach_shm(us144_hal *hal, us144_shm_header *hdr);
int us144_hal_attach_existing_shm(us144_hal *hal, int writable);
void us144_hal_detach_existing_shm(us144_hal *hal);
void us144_hal_set_capture_simulate(us144_hal *hal, int enable);
int us144_hal_poll(us144_hal *hal);
int us144_hal_io(us144_hal *hal, us144_hal_io_dir dir, float *buf, uint32_t frames);
int us144_hal_validate(const us144_hal *hal);

#endif
