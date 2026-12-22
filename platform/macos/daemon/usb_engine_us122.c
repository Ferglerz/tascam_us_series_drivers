// SPDX-License-Identifier: GPL-2.0-only
#include "usb_engine_internal.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include <libusb.h>

#include "us144/us122_protocol.h"
#include "us144/sample_rate.h"

#define US122_ALLOC_BYTES (US122_ISO_PACKETS_PER_URB * US122_MAX_PACKET_SIZE)
#define US122_MAX_FRAMES_PER_PACKET (US122_MAX_PACKET_SIZE / US122_BYTES_PER_FRAME)

static uint64_t monotonic_ns(void)
{
    struct timespec t;
#ifdef CLOCK_UPTIME_RAW
    /* Pauses during system sleep, so the stall watchdog counts awake time only
     * and a device that resumes by itself after wake is not restarted. */
    clock_gettime(CLOCK_UPTIME_RAW, &t);
#else
    clock_gettime(CLOCK_MONOTONIC, &t);
#endif
    return (uint64_t)t.tv_sec * 1000000000ULL + t.tv_nsec;
}

static void us122_mark_gone(struct us144_usb_engine *eng)
{
	if (!eng)
		return;
	eng->device_gone = 1;
	eng->out_running = 0;
	eng->capture_running = 0;
	eng->us122_capture_armed = 0;
}

static void us122_cancel_all(struct us144_usb_engine *eng)
{
	unsigned int i;

	if (!eng)
		return;
	for (i = 0; i < US122_NUM_URBS; i++) {
		if (eng->us122_pump[i])
			libusb_cancel_transfer(eng->us122_pump[i]);
		if (eng->us122_capture[i])
			libusb_cancel_transfer(eng->us122_capture[i]);
	}
}

static unsigned int us122_cap_packet_bytes(const struct us144_usb_engine *eng)
{
	unsigned int len = eng->us122_iso_in_bytes ? eng->us122_iso_in_bytes : US122_MAX_PACKET_SIZE;
	if (len > US122_MAX_PACKET_SIZE)
		len = US122_MAX_PACKET_SIZE;
	return len;
}

static unsigned int us122_out_packet_cap(const struct us144_usb_engine *eng)
{
	unsigned int len = eng->us122_iso_out_bytes ? eng->us122_iso_out_bytes : US122_MAX_PACKET_SIZE;
	if (len > US122_MAX_PACKET_SIZE)
		len = US122_MAX_PACKET_SIZE;
	return len;
}

static int us122_submit_capture_urbs(struct us144_usb_engine *eng)
{
	unsigned int i;
	unsigned int submitted = 0;

	if (!eng || eng->capture_running || !eng->out_running)
		return 0;

	for (i = 0; i < US122_NUM_URBS; i++) {
		unsigned int p;
		unsigned int len = us122_cap_packet_bytes(eng);

		for (p = 0; p < US122_ISO_PACKETS_PER_URB; p++)
			eng->us122_capture[i]->iso_packet_desc[p].length = len;
		eng->us122_capture[i]->length = (int)(len * US122_ISO_PACKETS_PER_URB);
		if (libusb_submit_transfer(eng->us122_capture[i]) != 0) {
			unsigned int j;
			for (j = 0; j < submitted; j++)
				libusb_cancel_transfer(eng->us122_capture[j]);
			eng->us122_capture_armed = 0;
			return -EIO;
		}
		us144_eng_xfer_in(eng);
		submitted++;
	}
	eng->capture_running = 1;
	eng->us122_capture_armed = 1;
	fprintf(stderr, "us122: capture iso URBs started\n");
	return 0;
}

int us122_engine_set_rate(struct us144_usb_engine *eng, unsigned int rate)
{
	uint8_t payload[3];
	int r;

	switch (rate) {
	case 44100:
		payload[0] = 0x44;
		payload[1] = 0xac;
		payload[2] = 0x00;
		break;
	case 48000:
		payload[0] = 0x80;
		payload[1] = 0xbb;
		payload[2] = 0x00;
		break;
	case 88200:
		payload[0] = 0x88;
		payload[1] = 0x58;
		payload[2] = 0x01;
		break;
	case 96000:
		payload[0] = 0x00;
		payload[1] = 0x77;
		payload[2] = 0x01;
		break;
	default:
		return -EINVAL;
	}

	r = libusb_control_transfer(eng->dev, US122_RT_H2D_CLASS_EP, US144_UAC_SET_CUR,
				    US144_UAC_SAMPLING_FREQ_CONTROL, US122_EP_CAPTURE, payload,
				    3, US144_USB_CTRL_TIMEOUT_MS);
	if (r < 0) {
		r = libusb_control_transfer(eng->dev, US122_RT_H2D_CLASS_EP, US144_UAC_SET_CUR,
					    US144_UAC_SAMPLING_FREQ_CONTROL, 0x0100, payload, 3,
					    US144_USB_CTRL_TIMEOUT_MS);
	}
	if (r < 0)
		return r;
	eng->rate_hz = rate;
	memset(&eng->us122_clock, 0, sizeof(eng->us122_clock));
	return 0;
}

static void us122_write_capture(struct us144_usb_engine *eng, const uint8_t *src, unsigned int frames)
{
	us144_shm_header *shm = eng->shm;
	float *ring;
	float block[US122_MAX_FRAMES_PER_PACKET * US144_SHM_CHANNELS];
	unsigned int i, c;

	if (!shm || !us144_shm_header_ok(shm) || frames == 0 || frames > US122_MAX_FRAMES_PER_PACKET)
		return;

	for (i = 0; i < frames; i++) {
		const uint8_t *s = src + i * US122_BYTES_PER_FRAME;
		float *d = &block[i * US144_SHM_CHANNELS];

		/* Wire: 24-bit little-endian stereo */
		d[0] = (float)((int32_t)(((uint32_t)s[2] << 24) | ((uint32_t)s[1] << 16) | ((uint32_t)s[0] << 8)) >> 8) /
		       8388608.0f;
		d[1] = (float)((int32_t)(((uint32_t)s[5] << 24) | ((uint32_t)s[4] << 16) | ((uint32_t)s[3] << 8)) >> 8) /
		       8388608.0f;
		d[2] = 0.0f;
		d[3] = 0.0f;
	}

	ring = us144_shm_capture_ring(shm);
	{
		uint64_t base = us144_shm_load_u64(&shm->capture_write_frames);
		for (i = 0; i < frames; i++) {
			uint64_t idx = (base + i) & US144_SHM_RING_MASK;
			memcpy(&ring[idx * US144_SHM_CHANNELS], &block[i * US144_SHM_CHANNELS],
			       US144_SHM_CHANNELS * sizeof(float));
		}
		us144_shm_add_u64(&shm->capture_write_frames, frames);
		__atomic_fetch_add(&shm->reserved0, 1u, __ATOMIC_RELAXED);
	}

	for (c = 0; c < US144_SHM_CHANNELS; c++) {
		double sum = 0.0;
		unsigned int j;
		for (j = 0; j < frames; j++) {
			double v = block[j * US144_SHM_CHANNELS + c];
			sum += v * v;
		}
		eng->capture_rms[c] = (float)sqrt(sum / (double)frames);
		shm->capture_rms[c] = eng->capture_rms[c];
	}
}

static void us122_fill_playback_urb(struct us144_usb_engine *eng, struct libusb_transfer *xfer)
{
	float f32[US122_MAX_FRAMES_PER_PACKET * US144_SHM_CHANNELS];
	unsigned int p;
	int send_silence;
	unsigned int out_cap = us122_out_packet_cap(eng);
	unsigned int offset = 0;

	pthread_mutex_lock(&eng->lock);
	send_silence = us144_should_send_silence(&eng->streams);

	/* libusb packs packets contiguously; Linux URB offsets are not wire lengths. */
	for (p = 0; p < US122_ISO_PACKETS_PER_URB; p++) {
		unsigned int frames;
		unsigned int bytes;
		unsigned char *dst;
		unsigned int f;

        frames = us122_clock_next(&eng->us122_clock, eng->rate_hz) / US122_BYTES_PER_FRAME;
		if (frames == 0)
			frames = 1;
		bytes = frames * US122_BYTES_PER_FRAME;
		if (bytes > out_cap) {
			frames = out_cap / US122_BYTES_PER_FRAME;
			if (frames == 0)
				frames = 1;
			bytes = frames * US122_BYTES_PER_FRAME;
		}
		if (bytes > US122_MAX_PACKET_SIZE) {
			frames = US122_MAX_PACKET_SIZE / US122_BYTES_PER_FRAME;
			bytes = frames * US122_BYTES_PER_FRAME;
		}

		xfer->iso_packet_desc[p].length = bytes;
		dst = xfer->buffer + offset;
		offset += bytes;
		memset(dst, 0, bytes);

		if (!eng->shm || !us144_shm_header_ok(eng->shm))
			continue;

		if (send_silence) {
			memset(f32, 0, frames * US144_SHM_CHANNELS * sizeof(float));
			/* Freeze read cursor during ghost silence so HAL backlog is not skipped. */
		} else {
			uint32_t active = us144_shm_load_u32(&eng->shm->playback_active);
			uint32_t got = us144_ring_read_playback(eng->shm, eng->playback_read_frames,
								f32, frames);
			if (got < frames) {
				memset(f32 + got * US144_SHM_CHANNELS, 0,
				       (frames - got) * US144_SHM_CHANNELS * sizeof(float));
				if (active)
					us144_shm_or_flags(&eng->shm->flags, US144_SHM_FLAG_XRUN);
			} else {
				us144_shm_and_flags(&eng->shm->flags, ~US144_SHM_FLAG_XRUN);
			}
			eng->playback_read_frames += frames;
			us144_shm_store_u64(&eng->shm->playback_read_frames, eng->playback_read_frames);
		}

		for (f = 0; f < frames; f++) {
			float l = f32[f * US144_SHM_CHANNELS + 0];
			float r = f32[f * US144_SHM_CHANNELS + 1];
			int32_t li, ri;

			if (l > 1.0f)
				l = 1.0f;
			if (l < -1.0f)
				l = -1.0f;
			if (r > 1.0f)
				r = 1.0f;
			if (r < -1.0f)
				r = -1.0f;
			li = (int32_t)(l * 8388607.0f);
			ri = (int32_t)(r * 8388607.0f);

			dst[0] = (uint8_t)(li & 0xff);
			dst[1] = (uint8_t)((li >> 8) & 0xff);
			dst[2] = (uint8_t)((li >> 16) & 0xff);
			dst[3] = (uint8_t)(ri & 0xff);
			dst[4] = (uint8_t)((ri >> 8) & 0xff);
			dst[5] = (uint8_t)((ri >> 16) & 0xff);
			dst += US122_BYTES_PER_FRAME;
		}
	}
	xfer->length = (int)offset;
	pthread_mutex_unlock(&eng->lock);
}

static void us122_pump_cb(struct libusb_transfer *xfer)
{
	struct us144_usb_engine *eng = xfer->user_data;

	if (!eng)
		return;
	us144_eng_xfer_out(eng);
	if (xfer->status == LIBUSB_TRANSFER_CANCELLED) {
		eng->out_running = 0;
		return;
	}
	if (xfer->status == LIBUSB_TRANSFER_NO_DEVICE) {
		us122_mark_gone(eng);
		return;
	}

	if (xfer->status != LIBUSB_TRANSFER_COMPLETED &&
	    xfer->status != LIBUSB_TRANSFER_TIMED_OUT) {
		if (eng->us122_pump_err_logged < 8) {
			fprintf(stderr, "us122: playback URB status %d\n", xfer->status);
			eng->us122_pump_err_logged++;
		}
		/* Refill so resubmit is not stale lengths/samples */
		us122_fill_playback_urb(eng, xfer);
		goto resubmit;
	}
	if (xfer->status == LIBUSB_TRANSFER_TIMED_OUT && eng->us122_pump_err_logged < 4) {
		fprintf(stderr, "us122: playback URB TIMED_OUT (continuing)\n");
		eng->us122_pump_err_logged++;
	}

	eng->us122_pump_ok++;
	us122_fill_playback_urb(eng, xfer);
resubmit:
	if (!eng->out_running)
		return;
	if (libusb_submit_transfer(xfer) != 0)
		us122_mark_gone(eng);
	else
		us144_eng_xfer_in(eng);
}

static void us122_capture_cb(struct libusb_transfer *xfer)
{
	struct us144_usb_engine *eng = xfer->user_data;
	unsigned int p;

	if (!eng)
		return;
	us144_eng_xfer_out(eng);
	if (xfer->status == LIBUSB_TRANSFER_CANCELLED) {
		eng->capture_running = 0;
		return;
	}
	if (xfer->status == LIBUSB_TRANSFER_NO_DEVICE) {
		us122_mark_gone(eng);
		return;
	}

	/*
	 * Darwin sometimes returns TIMED_OUT at URB level while individual
	 * iso packets still carry data — still try to harvest COMPLETED packets.
	 */
	if (xfer->status != LIBUSB_TRANSFER_COMPLETED &&
	    xfer->status != LIBUSB_TRANSFER_TIMED_OUT) {
		if (eng->us122_cap_err_logged < 8) {
			fprintf(stderr, "us122: capture URB status %d\n", xfer->status);
			eng->us122_cap_err_logged++;
		}
		goto resubmit_cap;
	}
	if (xfer->status == LIBUSB_TRANSFER_TIMED_OUT && eng->us122_cap_err_logged < 4) {
		fprintf(stderr, "us122: capture URB TIMED_OUT (harvesting packets)\n");
		eng->us122_cap_err_logged++;
	}

	if (eng->capture_running) {
		unsigned int pkt = us122_cap_packet_bytes(eng);

		pthread_mutex_lock(&eng->lock);
		for (p = 0; p < US122_ISO_PACKETS_PER_URB; p++) {
			unsigned int len = xfer->iso_packet_desc[p].actual_length;
			unsigned int frames;
			unsigned char *src;

			if (xfer->iso_packet_desc[p].status != LIBUSB_TRANSFER_COMPLETED)
				continue;
			if (len < US122_BYTES_PER_FRAME)
				continue;
			us122_clock_observe(&eng->us122_clock, len);
			frames = len / US122_BYTES_PER_FRAME;
			if (frames > US122_MAX_FRAMES_PER_PACKET)
				frames = US122_MAX_FRAMES_PER_PACKET;
			/* Prefer libusb helper; fall back to strided slot. */
			src = libusb_get_iso_packet_buffer_simple(xfer, p);
			if (!src)
				src = xfer->buffer + (size_t)p * pkt;
			{
				static int logged_first_cap;
				if (!logged_first_cap && frames > 0) {
					fprintf(stderr,
						"us122: first capture pkt len=%u bytes=%02x %02x %02x %02x %02x %02x\n",
						len, src[0], src[1], src[2], src[3], src[4], src[5]);
					logged_first_cap = 1;
				}
			}
			us122_write_capture(eng, src, frames);
            eng->us122_last_capture_ns = monotonic_ns();
		}
		pthread_mutex_unlock(&eng->lock);
	}

resubmit_cap:
	if (!eng->capture_running)
		return;

	{
		unsigned int pkt = us122_cap_packet_bytes(eng);
		for (p = 0; p < US122_ISO_PACKETS_PER_URB; p++)
			xfer->iso_packet_desc[p].length = pkt;
		xfer->length = (int)(pkt * US122_ISO_PACKETS_PER_URB);
	}
	if (libusb_submit_transfer(xfer) != 0) {
		eng->capture_running = 0;
		eng->us122_capture_armed = 0;
	} else {
		us144_eng_xfer_in(eng);
	}
}

int us122_engine_setup(struct us144_usb_engine *eng)
{
	int err;
	unsigned int i, j;

	if (!eng || !eng->dev)
		return -EINVAL;

	err = libusb_set_interface_alt_setting(eng->dev, 1, 1);
	if (err < 0)
		return err;

	/* Enable device packet transport (Linux us122l pt_info_set sequence). */
	for (unsigned int mode = 0x11; mode >= 0x10; mode--) {
		err = libusb_control_transfer(eng->dev, 0x40, 0x49, mode, 0, NULL, 0, 1000);
		if (err < 0)
			return err;
	}

	err = us122_engine_set_rate(eng, eng->rate_hz);
	if (err < 0)
		return err;

	{
		struct libusb_device *dev = libusb_get_device(eng->dev);
		int in_sz = libusb_get_max_iso_packet_size(dev, US122_EP_CAPTURE);
		int out_sz = libusb_get_max_iso_packet_size(dev, US122_EP_PLAYBACK);

		if (in_sz > 0)
			eng->us122_iso_in_bytes = (unsigned int)in_sz;
		if (out_sz > 0)
			eng->us122_iso_out_bytes = (unsigned int)out_sz;
		fprintf(stderr, "us122: iso max packet in=%d out=%d\n", in_sz, out_sz);
	}

	for (i = 0; i < US122_NUM_URBS; i++) {
		eng->us122_pump_bufs[i] = malloc(US122_ALLOC_BYTES);
		eng->us122_capture_bufs[i] = malloc(US122_ALLOC_BYTES);
		if (!eng->us122_pump_bufs[i] || !eng->us122_capture_bufs[i])
			return -ENOMEM;

		eng->us122_pump[i] = libusb_alloc_transfer(US122_ISO_PACKETS_PER_URB);
		eng->us122_capture[i] = libusb_alloc_transfer(US122_ISO_PACKETS_PER_URB);
		if (!eng->us122_pump[i] || !eng->us122_capture[i])
			return -ENOMEM;

		/* No timeout: keep the full 8 ms transfer window queued. */
		libusb_fill_iso_transfer(eng->us122_pump[i], eng->dev,
					 US122_EP_PLAYBACK | LIBUSB_ENDPOINT_OUT,
					 eng->us122_pump_bufs[i], (int)US122_ALLOC_BYTES,
					 US122_ISO_PACKETS_PER_URB, us122_pump_cb, eng, 0);
		eng->us122_pump[i]->type = LIBUSB_TRANSFER_TYPE_ISOCHRONOUS;

		libusb_fill_iso_transfer(eng->us122_capture[i], eng->dev,
					 US122_EP_CAPTURE | LIBUSB_ENDPOINT_IN,
					 eng->us122_capture_bufs[i], (int)US122_ALLOC_BYTES,
					 US122_ISO_PACKETS_PER_URB, us122_capture_cb, eng, 0);
		eng->us122_capture[i]->type = LIBUSB_TRANSFER_TYPE_ISOCHRONOUS;

		for (j = 0; j < US122_ISO_PACKETS_PER_URB; j++) {
			eng->us122_pump[i]->iso_packet_desc[j].length = 0;
			eng->us122_capture[i]->iso_packet_desc[j].length = us122_cap_packet_bytes(eng);
		}
	}
	return 0;
}

void us122_engine_free_transfers(struct us144_usb_engine *eng)
{
	unsigned int i;

	if (!eng)
		return;

	for (i = 0; i < US122_NUM_URBS; i++) {
		if (eng->us122_pump[i]) {
			libusb_free_transfer(eng->us122_pump[i]);
			eng->us122_pump[i] = NULL;
		}
		if (eng->us122_capture[i]) {
			libusb_free_transfer(eng->us122_capture[i]);
			eng->us122_capture[i] = NULL;
		}
		free(eng->us122_pump_bufs[i]);
		free(eng->us122_capture_bufs[i]);
		eng->us122_pump_bufs[i] = NULL;
		eng->us122_capture_bufs[i] = NULL;
	}
}

int us122_engine_start_streams(struct us144_usb_engine *eng)
{
	unsigned int i;
	unsigned int submitted = 0;

	if (eng->out_running || eng->device_gone)
		return 0;

	/* setup/retune already selected the interface and rate. */
	eng->us122_pump_ok = 0;
    eng->us122_last_capture_ns = 0;
	eng->us122_capture_armed = 0;
	eng->capture_running = 0;
	eng->us122_pump_err_logged = 0;
	eng->us122_cap_err_logged = 0;

	/* Match Linux: submit playback + capture URBs together. */
	for (i = 0; i < US122_NUM_URBS; i++) {
		us122_fill_playback_urb(eng, eng->us122_pump[i]);
		if (libusb_submit_transfer(eng->us122_pump[i]) != 0) {
			unsigned int j;
			eng->out_running = 0;
			for (j = 0; j < submitted; j++)
				libusb_cancel_transfer(eng->us122_pump[j]);
			for (j = 0; j < 50; j++) {
				struct timeval tv = { 0, 2000 };
				libusb_handle_events_timeout_completed(eng->ctx, &tv, NULL);
			}
			return -EIO;
		}
		us144_eng_xfer_in(eng);
		submitted++;
	}
	eng->out_running = 1;
	eng->us122_start_backoff = 0;
	fprintf(stderr, "us122: playback iso started (%u Hz)\n", eng->rate_hz);

	if (us122_submit_capture_urbs(eng) < 0)
		fprintf(stderr, "us122: capture start failed; will retry from service\n");
	return 0;
}

void us122_engine_stop_streams(struct us144_usb_engine *eng)
{
	if (!eng->out_running && !eng->capture_running)
		return;
	eng->out_running = 0;
	eng->capture_running = 0;
	eng->us122_capture_armed = 0;
	eng->us122_pump_ok = 0;
	eng->us122_expect_since_ns = 0;
	us122_cancel_all(eng);
}

void us122_engine_service(struct us144_usb_engine *eng)
{
	if (!eng || !eng->opened)
		return;

	pthread_mutex_lock(&eng->lock);
	if (eng->shm && us144_shm_header_ok(eng->shm)) {
		us144_stream_set_playback_active(&eng->streams,
						 us144_shm_load_u32(&eng->shm->playback_active) ? 1 : 0);
        /* Submitted transfers alone do not prove that the device sends audio. */
        uint32_t live = US144_SHM_FLAG_RUNNING | US144_SHM_FLAG_PLL_LOCKED;
        if (eng->out_running && eng->capture_running && eng->us122_last_capture_ns &&
            monotonic_ns() - eng->us122_last_capture_ns < 500000000ULL)
            us144_shm_or_flags(&eng->shm->flags, live);
        else us144_shm_and_flags(&eng->shm->flags, ~live);
	}
	pthread_mutex_unlock(&eng->lock);

	if (eng->device_gone)
		return;

	/* Match US144 ghost gating: stop iso when stream refs drop. */
	if (!us144_should_run_out_urbs(&eng->streams)) {
		if (eng->out_running || eng->capture_running)
			us122_engine_stop_streams(eng);
		eng->us122_expect_since_ns = 0;
		return;
	}
	if (!eng->us122_expect_since_ns)
		eng->us122_expect_since_ns = monotonic_ns();

	if (!eng->out_running) {
		if (eng->us122_start_backoff > 0) {
			eng->us122_start_backoff--;
			return;
		}
		if (us122_engine_start_streams(eng) < 0)
			eng->us122_start_backoff = 500; /* ~0.5s at 1ms service */
		return;
	}

	if (!eng->capture_running && !eng->us122_capture_armed)
		(void)us122_submit_capture_urbs(eng);
}

int us122_engine_stalled(const struct us144_usb_engine *eng, uint64_t limit_ns)
{
	uint64_t ref;

	if (!eng || !eng->opened || eng->device_gone || !eng->us122_expect_since_ns)
		return 0;
	ref = eng->us122_last_capture_ns > eng->us122_expect_since_ns ?
		eng->us122_last_capture_ns : eng->us122_expect_since_ns;
	return monotonic_ns() - ref > limit_ns;
}
