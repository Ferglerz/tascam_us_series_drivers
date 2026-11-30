// SPDX-License-Identifier: GPL-2.0-only
#include "hal_model.h"

#include <errno.h>
#include <string.h>

#include "us144/feedback_pll.h"
#include "us144/ghost_stream.h"
#include "us144/protocol.h"
#include "us144/sample_rate.h"
#include "us144_ring.h"
#include "us144_shm_client.h"

typedef struct us144_hal_private {
	us144_pll pll;
	us144_stream_state stream;
} us144_hal_private;

static us144_hal_private g_hal_priv;
static us144_shm_mapping g_hal_shm_map;
static us144_hal *g_hal_shm_owner;

static void hal_write_capture_silence(us144_shm_header *hdr, uint64_t pos, uint32_t frames)
{
	float *ring;
	uint32_t i;

	if (!hdr || frames == 0)
		return;
	ring = us144_shm_capture_ring(hdr);
	for (i = 0; i < frames; i++) {
		uint64_t idx = (pos + i) & US144_SHM_RING_MASK;
		memset(&ring[idx * US144_SHM_CHANNELS], 0,
		       US144_SHM_CHANNELS * sizeof(float));
	}
}

static void hal_release_existing_map(us144_hal *hal)
{
	if (!hal)
		return;
	if (g_hal_shm_map.base && hal->shm == g_hal_shm_map.hdr)
		us144_shm_unmap(&g_hal_shm_map);
	if (g_hal_shm_owner == hal)
		g_hal_shm_owner = NULL;
	hal->shm = NULL;
	hal->attached = 0;
	hal->capture_read_pos = 0;
	hal->playback_write_pos = 0;
}

void us144_hal_detach_existing_shm(us144_hal *hal)
{
	hal_release_existing_map(hal);
}

int us144_hal_init(us144_hal *hal, unsigned int sample_rate_hz)
{
	if (!hal || !us144_rate_is_supported(sample_rate_hz))
		return -1;
	memset(hal, 0, sizeof(*hal));
	memset(&g_hal_priv, 0, sizeof(g_hal_priv));
	us144_stream_state_init(&g_hal_priv.stream);
	us144_pll_reset(&g_hal_priv.pll, sample_rate_hz);
	hal->sample_rate = sample_rate_hz;
	hal->initialized = 1;
	hal->simulate_capture = 1;
	return 0;
}

void us144_hal_shutdown(us144_hal *hal)
{
	if (!hal)
		return;
	hal_release_existing_map(hal);
	hal->initialized = 0;
}

int us144_hal_attach_shm(us144_hal *hal, us144_shm_header *hdr)
{
	if (!hal || !hal->initialized || !hdr)
		return -1;
	if (!us144_shm_header_ok(hdr))
		return -1;
	/* Follow daemon-owned rate when present; otherwise publish ours for dry-run/tests. */
	{
		uint32_t sr = us144_shm_load_u32(&hdr->sample_rate);
		if (sr)
			hal->sample_rate = sr;
		else
			us144_shm_store_u32(&hdr->sample_rate, hal->sample_rate);
	}
	if (!hdr->channels_in)
		hdr->channels_in = US144_SHM_CHANNELS;
	if (!hdr->channels_out)
		hdr->channels_out = US144_SHM_CHANNELS;
	if (!hdr->device_name[0])
		memcpy(hdr->device_name, "US-144 MKII", 12);
	hal->shm = hdr;
	hal->attached = 1;
	/* Sync cursors to live timeline — never rewind daemon counters. */
	hal->capture_read_pos = us144_shm_load_u64(&hdr->capture_write_frames);
	hal->playback_write_pos = us144_shm_load_u64(&hdr->playback_write_frames);
	return 0;
}

int us144_hal_attach_existing_shm(us144_hal *hal, int writable)
{
	int err;

	if (!hal || !hal->initialized)
		return -1;

	if (hal->attached && hal->shm == g_hal_shm_map.hdr && g_hal_shm_map.base) {
		if (us144_shm_header_ok(hal->shm) &&
		    (us144_shm_load_u32(&hal->shm->flags) & US144_SHM_FLAG_PRESENT) &&
		    us144_shm_load_u32(&hal->shm->sample_rate) != 0)
			return 0;
		hal_release_existing_map(hal);
	}

	if (g_hal_shm_owner && g_hal_shm_owner != hal)
		hal_release_existing_map(g_hal_shm_owner);

	if (g_hal_shm_map.base)
		us144_shm_unmap(&g_hal_shm_map);

	err = us144_shm_map_existing(&g_hal_shm_map, writable);
	if (err < 0)
		return err;

	if (!(us144_shm_load_u32(&g_hal_shm_map.hdr->flags) & US144_SHM_FLAG_PRESENT) ||
	    us144_shm_load_u32(&g_hal_shm_map.hdr->sample_rate) == 0) {
		us144_shm_unmap(&g_hal_shm_map);
		return -ENODEV;
	}

	err = us144_hal_attach_shm(hal, g_hal_shm_map.hdr);
	if (err != 0) {
		us144_shm_unmap(&g_hal_shm_map);
		return err;
	}
	g_hal_shm_owner = hal;
	hal->simulate_capture = 0; /* daemon owns capture ring */
	return 0;
}

void us144_hal_set_capture_simulate(us144_hal *hal, int enable)
{
	if (!hal)
		return;
	hal->simulate_capture = enable ? 1 : 0;
}

int us144_hal_poll(us144_hal *hal)
{
	static const uint8_t fb[3] = { 48, 48, 48 };
	unsigned int frames;

	if (!hal || !hal->initialized || !hal->attached || !hal->shm)
		return -1;
	if (!(us144_shm_load_u32(&hal->shm->flags) & US144_SHM_FLAG_RUNNING))
		return 0;

	if (!hal->simulate_capture) {
		hal->capture_read_pos =
			us144_ring_capture_read_cursor(hal->shm, hal->capture_read_pos);
		if (us144_shm_load_u32(&hal->shm->flags) & US144_SHM_FLAG_PLL_LOCKED)
			return 1;
		return 0;
	}

	us144_pll_on_feedback(&g_hal_priv.pll, fb, 3);
	frames = us144_pll_next_packet_frames(&g_hal_priv.pll);
	if (frames == 0)
		frames = 1;

	{
		uint64_t base = us144_shm_load_u64(&hal->shm->capture_write_frames);
		hal_write_capture_silence(hal->shm, base, frames);
		us144_shm_add_u64(&hal->shm->capture_write_frames, frames);
	}

	if (g_hal_priv.pll.synced)
		us144_shm_or_flags(&hal->shm->flags, US144_SHM_FLAG_PLL_LOCKED);
	else
		us144_shm_and_flags(&hal->shm->flags, ~US144_SHM_FLAG_PLL_LOCKED);

	hal->capture_read_pos = us144_ring_capture_read_cursor(hal->shm, hal->capture_read_pos);
	return (int)frames;
}

int us144_hal_io(us144_hal *hal, us144_hal_io_dir dir, float *buf, uint32_t frames)
{
	uint32_t n;

	if (!hal || !hal->initialized || !hal->attached || !hal->shm || !buf || frames == 0)
		return -1;

	if (dir == US144_HAL_IO_CAPTURE_READ) {
		n = us144_ring_read_capture(hal->shm, hal->capture_read_pos, buf, frames);
		hal->capture_read_pos += n;
		return (int)n;
	}

	/* Monotonic publish: never assign below daemon read / prior write. */
	{
		uint64_t write = us144_shm_load_u64(&hal->shm->playback_write_frames);
		uint64_t read = us144_shm_load_u64(&hal->shm->playback_read_frames);
		if (hal->playback_write_pos < write)
			hal->playback_write_pos = write;
		if (hal->playback_write_pos < read)
			hal->playback_write_pos = read;
	}

	us144_ring_write_playback(hal->shm, hal->playback_write_pos, buf, frames);
	hal->playback_write_pos += frames;
	us144_shm_store_u64(&hal->shm->playback_write_frames, hal->playback_write_pos);
	/* Mark active only once audio is actually published. */
	us144_shm_store_u32(&hal->shm->playback_active, 1);
	return (int)frames;
}

int us144_hal_validate(const us144_hal *hal)
{
	uint32_t flags;

	if (!hal || !hal->initialized || !hal->attached || !hal->shm)
		return -1;
	if (!us144_shm_header_ok(hal->shm))
		return -1;
	if (us144_shm_load_u32(&hal->shm->sample_rate) != hal->sample_rate)
		return -1;
	flags = us144_shm_load_u32(&hal->shm->flags);
	if (!(flags & US144_SHM_FLAG_PRESENT))
		return -1;
	if (hal->simulate_capture) {
		if (us144_shm_load_u64(&hal->shm->capture_write_frames) == 0)
			return -1;
		if (!g_hal_priv.pll.synced)
			return -1;
	} else if (!(flags & US144_SHM_FLAG_PLL_LOCKED) && !(flags & US144_SHM_FLAG_RUNNING)) {
		return -1;
	}
	return 0;
}
