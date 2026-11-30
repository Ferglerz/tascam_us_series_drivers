// SPDX-License-Identifier: GPL-2.0-only
/*
 * SHM loopback client: copies capture ring → playback ring while the daemon
 * owns USB. Does not open the device (avoids fighting the daemon for libusb).
 */
#include <errno.h>
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "us144_shm.h"
#include "us144_shm_client.h"
#include "us144_ring.h"

int main(int argc, char **argv)
{
	unsigned int seconds = 10;
	us144_shm_mapping shm_map;
	us144_shm_header *shm = NULL;
	uint64_t cap_read = 0;
	uint64_t play_write = 0;
	unsigned int t;
	int err;

	static struct option long_opts[] = {
		{ "seconds", required_argument, NULL, 's' },
		{ "help", no_argument, NULL, 'h' },
		{ NULL, 0, NULL, 0 },
	};

	for (;;) {
		int c = getopt_long(argc, argv, "s:h", long_opts, NULL);
		if (c == -1)
			break;
		switch (c) {
		case 's': {
			long v = strtol(optarg, NULL, 10);
			if (v <= 0 || v > 86400) {
				fprintf(stderr, "invalid --seconds\n");
				return 1;
			}
			seconds = (unsigned int)v;
			break;
		}
		case 'h':
			fprintf(stderr,
				"Usage: %s [--seconds N]\n"
				"  Requires running us144_daemon (USB owner). Loops SHM capture→playback.\n",
				argv[0]);
			return 0;
		default:
			return 1;
		}
	}

	err = us144_shm_map_existing(&shm_map, 1);
	if (err < 0) {
		fprintf(stderr, "attach shm failed: %d (start daemon first)\n", err);
		return 1;
	}
	shm = shm_map.hdr;

	{
		uint32_t flags = us144_shm_load_u32(&shm->flags);
		if (!(flags & US144_SHM_FLAG_PRESENT)) {
			fprintf(stderr, "daemon shm present flag clear; is USB connected?\n");
			us144_shm_unmap(&shm_map);
			return 1;
		}
		if (!(flags & US144_SHM_FLAG_RUNNING)) {
			fprintf(stderr, "daemon not streaming yet (RUNNING clear); wait and retry\n");
			us144_shm_unmap(&shm_map);
			return 1;
		}
	}

	play_write = us144_shm_load_u64(&shm->playback_write_frames);
	{
		uint64_t read = us144_shm_load_u64(&shm->playback_read_frames);
		if (play_write < read)
			play_write = read;
	}
	cap_read = us144_ring_capture_read_cursor(shm, 0);
	us144_shm_store_u32(&shm->playback_active, 1);

	fprintf(stderr, "us144loopback: SHM loop for %u s (rate %u)\n", seconds,
		us144_shm_load_u32(&shm->sample_rate));

	for (t = 0; t < seconds * 100; t++) {
		float cap[US144_SHM_CHANNELS * 256];
		uint32_t n;
		uint32_t flags = us144_shm_load_u32(&shm->flags);

		if (!(flags & US144_SHM_FLAG_PRESENT)) {
			fprintf(stderr, "device/daemon went away\n");
			break;
		}

		cap_read = us144_ring_capture_read_cursor(shm, cap_read);
		n = us144_ring_read_capture(shm, cap_read, cap, 256);
		if (n > 0) {
			uint64_t write = us144_shm_load_u64(&shm->playback_write_frames);
			uint64_t read = us144_shm_load_u64(&shm->playback_read_frames);
			if (play_write < write)
				play_write = write;
			if (play_write < read)
				play_write = read;
			us144_ring_write_playback(shm, play_write, cap, n);
			play_write += n;
			us144_shm_store_u64(&shm->playback_write_frames, play_write);
			cap_read += n;
		}
		usleep(10000);
	}

	us144_shm_store_u32(&shm->playback_active, 0);
	us144_shm_unmap(&shm_map);
	return 0;
}
