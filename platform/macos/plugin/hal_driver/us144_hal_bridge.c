// SPDX-License-Identifier: GPL-2.0-only
#include "us144_hal_bridge.h"

#include <stdint.h>
#include <string.h>
#include <unistd.h>

#include "hal_model.h"
#include "us144/sample_rate.h"
#include "us144_shm.h"
#include "us144_shm_client.h"

static us144_hal g_hal;
static int g_bridge_live;
static unsigned int g_wanted_rate_hz;
static int g_hal_inited;
static uint32_t g_generation;

const char *us144_hal_bridge_device_name(void)
{
    us144_shm_mapping map = {0};
    const char *name = "TASCAM US Series";
    if (us144_shm_map_existing(&map, 0) == 0) {
        /* Keep the last model name while unplugged. Do not expose USB serial
         * placeholders as part of the device's public name. */
        if (!strncmp(map.hdr->device_name, "US-122MKII", 10)) name = "TASCAM US-122MKII";
        else if (!strncmp(map.hdr->device_name, "US-144MKII", 10)) name = "TASCAM US-144MKII";
        else if (!strncmp(map.hdr->device_name, "US-144", 6)) name = "TASCAM US-144";
        us144_shm_unmap(&map);
    }
    return name;
}

static void bridge_full_reset(void)
{
	us144_hal_shutdown(&g_hal);
	memset(&g_hal, 0, sizeof(g_hal));
	g_bridge_live = 0;
	g_hal_inited = 0;
}

static void bridge_resync_cursors(void)
{
	uint32_t sr;

	if (!g_hal.shm)
		return;
	uint64_t write = us144_shm_load_u64(&g_hal.shm->capture_write_frames);
    g_hal.capture_read_pos = write > g_hal.shm->latency_frames ? write - g_hal.shm->latency_frames : 0;
    g_generation = us144_shm_load_u32(&g_hal.shm->generation);
	g_hal.playback_write_pos = us144_shm_load_u64(&g_hal.shm->playback_write_frames);
	sr = us144_shm_load_u32(&g_hal.shm->sample_rate);
	if (sr)
		g_hal.sample_rate = sr;
}

static int bridge_try_attach(void)
{
	int err;

	if (!g_hal_inited) {
		if (us144_hal_init(&g_hal, g_wanted_rate_hz) != 0)
			return -1;
		us144_hal_set_capture_simulate(&g_hal, 0);
		g_hal_inited = 1;
	} else if (g_hal.sample_rate != g_wanted_rate_hz && g_wanted_rate_hz != 0) {
		us144_hal_shutdown(&g_hal);
		memset(&g_hal, 0, sizeof(g_hal));
		g_hal_inited = 0;
		if (us144_hal_init(&g_hal, g_wanted_rate_hz) != 0)
			return -1;
		us144_hal_set_capture_simulate(&g_hal, 0);
		g_hal_inited = 1;
	}

	if (g_hal.attached && g_hal.shm) {
		if (!(us144_shm_load_u32(&g_hal.shm->flags) & US144_SHM_FLAG_PRESENT)) {
			us144_hal_detach_existing_shm(&g_hal);
			g_bridge_live = 0;
		} else {
			bridge_resync_cursors();
			g_bridge_live = 1;
			return 0;
		}
	}

	err = us144_hal_attach_existing_shm(&g_hal, 1);
	if (err < 0)
		return err;

	bridge_resync_cursors();
	g_bridge_live = 1;
	return 0;
}

/*
 * Hot path only — never shm_open/mmap.
 * If map still held and daemon returns PRESENT|RUNNING, revive without syscall.
 */
static int bridge_hot_live(void)
{
	uint32_t flags;

	if (!g_hal.attached || !g_hal.shm)
		return 0;

	flags = us144_shm_load_u32(&g_hal.shm->flags);
	if (!(flags & US144_SHM_FLAG_PRESENT) || !(flags & US144_SHM_FLAG_RUNNING)) {
		g_bridge_live = 0;
		return 0;
	}

	if (!g_bridge_live || g_generation != us144_shm_load_u32(&g_hal.shm->generation)) {
		bridge_resync_cursors();
		g_bridge_live = 1;
	}
	return 1;
}

int us144_hal_bridge_start(unsigned int sample_rate_hz)
{
	int err;
	int attempt;

	g_wanted_rate_hz = sample_rate_hz ? sample_rate_hz : 48000U;
	g_bridge_live = 0;
	err = bridge_try_attach();
	if (err < 0) {
		bridge_full_reset();
		return err;
	}

	/*
	 * bind_shm sets PRESENT first; RUNNING arrives ~1ms later in service().
	 * Retry briefly so StartIO right after daemon bind does not flake.
	 */
	for (attempt = 0; attempt < 50; attempt++) {
		uint32_t flags = us144_shm_load_u32(&g_hal.shm->flags);
		uint32_t sr = us144_shm_load_u32(&g_hal.shm->sample_rate);

		if ((flags & US144_SHM_FLAG_PRESENT) && sr != 0 &&
		    (flags & US144_SHM_FLAG_RUNNING)) {
			g_bridge_live = 1;
			return 0;
		}
		if ((flags & US144_SHM_FLAG_PRESENT) && sr != 0 && attempt + 1 < 50)
			usleep(2000);
		else if (!(flags & US144_SHM_FLAG_PRESENT) || sr == 0)
			break;
	}

	bridge_full_reset();
	return -1;
}

void us144_hal_bridge_stop(void)
{
	if (g_hal.shm)
		us144_shm_store_u32(&g_hal.shm->playback_active, 0);
	bridge_full_reset();
}

int us144_hal_bridge_is_live(void)
{
	return bridge_hot_live();
}

int us144_hal_bridge_probe_present(void)
{
	us144_shm_mapping map;
	int present;

	if (bridge_hot_live())
		return 1;

	/* Non-RT property path: brief RO map to see if daemon segment is up. */
	if (us144_shm_map_existing(&map, 0) < 0)
		return 0;
	present = (us144_shm_load_u32(&map.hdr->flags) & US144_SHM_FLAG_PRESENT) != 0;
	us144_shm_unmap(&map);
	return present;
}

unsigned int us144_hal_bridge_sample_rate(void)
{
	if (bridge_hot_live() && g_hal.shm) {
		uint32_t sr = us144_shm_load_u32(&g_hal.shm->sample_rate);
		if (sr)
			return sr;
	}
	return g_wanted_rate_hz;
}

unsigned int us144_hal_bridge_pending_requested_rate(void)
{
	if (g_hal.attached && g_hal.shm)
		return us144_shm_load_u32(&g_hal.shm->requested_sample_rate);
	return 0;
}

int us144_hal_bridge_request_rate(unsigned int rate_hz)
{
	us144_shm_mapping map;

	if (!us144_rate_is_supported(rate_hz))
		return -1;

	g_wanted_rate_hz = rate_hz;

	if (g_hal.attached && g_hal.shm) {
		us144_shm_store_u32(&g_hal.shm->requested_sample_rate, rate_hz);
		return 0;
	}

	if (us144_shm_map_existing(&map, 1) < 0)
		return -1;
	us144_shm_store_u32(&map.hdr->requested_sample_rate, rate_hz);
	us144_shm_unmap(&map);
	return 0;
}

int us144_hal_bridge_capture_write_frames(uint64_t *out_frames)
{
	if (!out_frames || !bridge_hot_live() || !g_hal.shm)
		return -1;
	*out_frames = us144_shm_load_u64(&g_hal.shm->capture_write_frames);
	return 0;
}

void us144_hal_bridge_read_input(float *buf, uint32_t frames)
{
	uint32_t n;

	if (!buf || frames == 0)
		return;

	if (!bridge_hot_live()) {
		memset(buf, 0, (size_t)frames * US144_SHM_CHANNELS * sizeof(float));
		return;
	}

	(void)us144_hal_poll(&g_hal);
	n = (uint32_t)us144_hal_io(&g_hal, US144_HAL_IO_CAPTURE_READ, buf, frames);
	if (n < frames)
		memset(buf + (size_t)n * US144_SHM_CHANNELS, 0,
		       (size_t)(frames - n) * US144_SHM_CHANNELS * sizeof(float));
}

void us144_hal_bridge_write_mix(const float *buf, uint32_t frames)
{
	if (!buf || frames == 0)
		return;

	if (!bridge_hot_live())
		return;
	(void)us144_hal_io(&g_hal, US144_HAL_IO_PLAYBACK_WRITE, (float *)(uintptr_t)buf, frames);
}
