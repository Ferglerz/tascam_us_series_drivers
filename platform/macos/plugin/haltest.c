// SPDX-License-Identifier: GPL-2.0-only
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hal_model.h"
#include "us144_shm.h"

int main(void)
{
	us144_hal hal;
	uint8_t *mem;
	us144_shm_header *hdr;
	float buf[US144_SHM_CHANNELS * 8];
	int i, n, failures = 0;

	mem = (uint8_t *)calloc(1, US144_SHM_TOTAL_SIZE);
	if (!mem) {
		fprintf(stderr, "RESULT: FAIL\n");
		return 1;
	}
	hdr = (us144_shm_header *)mem;
	hdr->magic = US144_SHM_MAGIC;
	hdr->version = US144_SHM_VERSION;
	hdr->latency_frames = 128;
	hdr->flags = US144_SHM_FLAG_PRESENT | US144_SHM_FLAG_RUNNING;

	if (us144_hal_init(&hal, 48000) != 0)
		failures++;
	if (us144_hal_attach_shm(&hal, hdr) != 0)
		failures++;

	memset(buf, 0, sizeof(buf));
	buf[0] = 0.5f;
	if (us144_hal_io(&hal, US144_HAL_IO_PLAYBACK_WRITE, buf, 1) != 1)
		failures++;

	for (i = 0; i < 8; i++) {
		n = us144_hal_poll(&hal);
		if (n < 0)
			failures++;
	}

	if (us144_hal_io(&hal, US144_HAL_IO_CAPTURE_READ, buf, 4) <= 0)
		failures++;
	if (us144_hal_validate(&hal) != 0)
		failures++;

	us144_hal_shutdown(&hal);
	free(mem);

	if (failures) {
		fprintf(stderr, "RESULT: FAIL\n");
		return 1;
	}
	printf("RESULT: PASS\n");
	return 0;
}
