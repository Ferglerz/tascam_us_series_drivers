// SPDX-License-Identifier: GPL-2.0-only
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/mman.h>

#include "us144_shm.h"
#include "us144_shm_client.h"
#include "us144_ring.h"

static const char *flag_yesno(uint32_t flags, uint32_t bit)
{
	return (flags & bit) ? "yes" : "no";
}

static double rms_to_dbfs(float rms)
{
	if (rms <= 0.0f)
		return -INFINITY;
	return 20.0 * log10((double)rms);
}

static void print_line(const char *label, const char *value)
{
	printf("  %-22s %s\n", label, value);
}

static void print_u64_line(const char *label, uint64_t v)
{
	printf("  %-22s %llu frames\n", label, (unsigned long long)v);
}

static void print_status_block(us144_shm_header *shm)
{
	uint32_t flags = us144_shm_load_u32(&shm->flags);
	uint32_t req = us144_shm_load_u32(&shm->requested_sample_rate);

	printf("\nStatus\n");
	print_line("USB device present", flag_yesno(flags, US144_SHM_FLAG_PRESENT));
	print_line("Daemon streaming", flag_yesno(flags, US144_SHM_FLAG_RUNNING));
	print_line("Clock PLL locked", flag_yesno(flags, US144_SHM_FLAG_PLL_LOCKED));
	print_line("Buffer overrun (XRUN)", flag_yesno(flags, US144_SHM_FLAG_XRUN));
	print_line("DAW playback active",
		   us144_shm_load_u32(&shm->playback_active) ? "yes" : "no");
	if (req != 0)
		printf("  %-22s %u Hz (pending)\n", "Requested rate", req);
}

static void print_capture_block(us144_shm_header *shm)
{
	unsigned int c;
	static const char *ch_label[] = { "Input 1 (L)", "Input 2 (R)", "Input 3", "Input 4" };
	uint32_t completions = us144_shm_load_u32(&shm->reserved0);

	printf("\nCapture (device → daemon)\n");
	print_u64_line("Total frames written", us144_shm_load_u64(&shm->capture_write_frames));
	if (completions != 0)
		printf("  %-22s %u (capture packet completions)\n", "Capture completions",
		       completions);
	printf("\n  %-14s %12s %10s\n", "Channel", "RMS (linear)", "Level dBFS");
	for (c = 0; c < US144_SHM_CHANNELS; c++)
		printf("  %-14s %12.6f %10.1f\n", ch_label[c], shm->capture_rms[c],
		       rms_to_dbfs(shm->capture_rms[c]));
}

static void print_playback_block(us144_shm_header *shm)
{
	uint64_t write = us144_shm_load_u64(&shm->playback_write_frames);
	uint64_t read = us144_shm_load_u64(&shm->playback_read_frames);

	printf("\nPlayback (DAW → device)\n");
	print_u64_line("Frames written by DAW", write);
	print_u64_line("Frames sent to USB", read);
	if (write > read) {
		uint64_t backlog = write - read;
		printf("  %-22s %llu frames\n", "Playback backlog", (unsigned long long)backlog);
	}
}

int main(int argc, char **argv)
{
	us144_shm_header *shm;
	int fd;
	void *map;
	size_t map_bytes;
	char dev_name[US144_SHM_NAME_LEN + 1];
	unsigned int latency_ms;
	int err;
    unsigned int seconds = 0;
    int check = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--check")) { check = 1; if (!seconds) seconds = 1; }
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) {
            char *end; long n = strtol(argv[++i], &end, 10);
            if (*end || n < 1 || n > 3600) return 1;
            seconds = (unsigned)n;
        } else { fprintf(stderr, "Usage: %s [--seconds N] [--check]\n", argv[0]); return 1; }
    }

	fd = shm_open(us144_shm_posix_name(), O_RDONLY, 0);
	if (fd < 0) {
		fprintf(stderr, "shm_monitor: cannot open %s: %s\n", us144_shm_posix_name(),
			strerror(errno));
		return 1;
	}

	err = us144_shm_query_map_size(fd, &map_bytes);
	if (err < 0) {
		fprintf(stderr, "shm_monitor: %s: %s\n", us144_shm_posix_name(), strerror(-err));
		close(fd);
		return 1;
	}

	map = mmap(NULL, map_bytes, PROT_READ, MAP_SHARED, fd, 0);
	close(fd);
	if (map == MAP_FAILED) {
		fprintf(stderr, "shm_monitor: mmap failed: %s\n", strerror(errno));
		return 1;
	}

	shm = (us144_shm_header *)map;
	if (!us144_shm_header_ok(shm)) {
		fprintf(stderr, "shm_monitor: invalid or uninitialized header\n");
		munmap(map, map_bytes);
		return 1;
	}

	memcpy(dev_name, shm->device_name, US144_SHM_NAME_LEN);
	dev_name[US144_SHM_NAME_LEN] = '\0';
	if (!dev_name[0])
		strcpy(dev_name, "(unknown)");

	{
		uint32_t sample_rate = us144_shm_load_u32(&shm->sample_rate);

		latency_ms = 0;
		if (sample_rate > 0)
			latency_ms = (shm->latency_frames * 1000U) / sample_rate;

		printf("Tascam US Series — shared memory monitor\n");
		printf("===================================\n");
		print_line("Segment", us144_shm_posix_name());
		print_line("Device", dev_name);
		printf("  %-22s %u Hz\n", "Sample rate", sample_rate);
		printf("  %-22s %u frames (~%u ms)\n", "Latency", shm->latency_frames, latency_ms);
		printf("  %-22s %u in / %u out\n", "HAL channels", shm->channels_in,
		       shm->channels_out);
	}

    uint64_t initial_frames = us144_shm_load_u64(&shm->capture_write_frames);
    for (unsigned int tick = 0; tick <= seconds; tick++) {
        if (tick) sleep(1);
	print_status_block(shm);
	print_capture_block(shm);
	print_playback_block(shm);
    printf("\nMIDI USB ready=%u packets=%llu received=%llu sent=%llu input_dropped=%llu output_dropped=%llu\n",
        us144_shm_load_u32(&shm->midi_ready),
        (unsigned long long)us144_shm_load_u64(&shm->midi_rx_packets),
        (unsigned long long)us144_shm_load_u64(&shm->midi_rx_bytes),
        (unsigned long long)us144_shm_load_u64(&shm->midi_tx_bytes),
        (unsigned long long)us144_shm_load_u64(&shm->midi_input.dropped),
        (unsigned long long)us144_shm_load_u64(&shm->midi_output.dropped));
        fflush(stdout);
    }
	printf("\nTip: US-122 MKII uses input/output 1–2 only.\n");
    int failed = check && (!(us144_shm_load_u32(&shm->flags) & US144_SHM_FLAG_RUNNING) ||
                          us144_shm_load_u64(&shm->capture_write_frames) <= initial_frames);

	munmap(map, map_bytes);
	return failed;
}
