// SPDX-License-Identifier: GPL-2.0-only
#include "usb_engine.h"
#include "usb_engine_internal.h"

#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include <libusb.h>

#include "us144/capture_decode.h"
#include "us144/format_convert.h"
#include "us144/ghost_stream.h"
#include "us144/protocol.h"
#include "us144/sample_rate.h"
#include "us144/feedback_pll.h"
#include "us144_ring.h"

#define NUM_PLAYBACK_XFERS 4
#define PLAYBACK_PACKETS 8
#define NUM_FEEDBACK_XFERS 4
#define FEEDBACK_PACKETS 1
#define NUM_CAPTURE_XFERS 8

#define PLAYBACK_BUF_BYTES (PLAYBACK_PACKETS * US144_MAX_FRAMES_PER_PACKET * US144_PLAYBACK_FRAME_SIZE)
#define FEEDBACK_BUF_BYTES (FEEDBACK_PACKETS * US144_FEEDBACK_PACKET_SIZE)

static int usb_ctrl(void *ctx, uint8_t bm_request_type, uint8_t b_request,
		    uint16_t w_value, uint16_t w_index, uint8_t *data, uint16_t w_length)
{
	struct us144_usb_engine *eng = ctx;
	int r;

	if (!eng || !eng->dev)
		return -ENODEV;
	r = libusb_control_transfer(eng->dev, bm_request_type, b_request, w_value, w_index,
				    data, w_length, US144_USB_CTRL_TIMEOUT_MS);
	if (r < 0)
		return r;
	return 0;
}

static int engine_handshake_and_setup(struct us144_usb_engine *eng)
{
	unsigned char scratch[1];
	int err;

	err = libusb_control_transfer(eng->dev, US144_RT_D2H_VENDOR_DEV,
				      US144_VENDOR_REQ_MODE_CONTROL, US144_MODE_HANDSHAKE_READ,
				      0, scratch, 1, US144_USB_CTRL_TIMEOUT_MS);
	if (err != 1)
		return err < 0 ? err : -EIO;

	err = libusb_set_interface_alt_setting(eng->dev, 0, 1);
	if (err < 0)
		return err;
	err = libusb_set_interface_alt_setting(eng->dev, 1, 1);
	if (err < 0)
		return err;

	err = us144_configure_rate(usb_ctrl, eng, eng->rate_hz);
	if (err < 0)
		return err;

	us144_pll_reset(&eng->pll, eng->rate_hz);
	return 0;
}

static void engine_write_capture_frames(struct us144_usb_engine *eng, const float *src, uint32_t frames)
{
	us144_shm_header *shm = eng->shm;
	float *ring;
	uint64_t base;
	uint32_t i, c;

	if (!shm || !us144_shm_header_ok(shm) || frames == 0)
		return;

	ring = us144_shm_capture_ring(shm);
	base = us144_shm_load_u64(&shm->capture_write_frames);
	for (i = 0; i < frames; i++) {
		uint64_t idx = (base + i) & US144_SHM_RING_MASK;
		memcpy(&ring[idx * US144_SHM_CHANNELS],
		       &src[i * US144_SHM_CHANNELS], US144_SHM_CHANNELS * sizeof(float));
	}
	us144_shm_add_u64(&shm->capture_write_frames, frames);
	__atomic_fetch_add(&shm->reserved0, 1u, __ATOMIC_RELAXED);

	for (c = 0; c < US144_SHM_CHANNELS; c++) {
		double sum = 0.0;
		uint32_t n = frames;
		uint32_t j;
		if (n == 0)
			continue;
		for (j = 0; j < n; j++) {
			double s = src[j * US144_SHM_CHANNELS + c];
			sum += s * s;
		}
		eng->capture_rms[c] = (float)sqrt(sum / (double)n);
		shm->capture_rms[c] = eng->capture_rms[c];
	}
}

static void engine_fill_playback_iso(struct us144_usb_engine *eng, struct libusb_transfer *xfer)
{
	size_t total = 0;
	unsigned int p;
	float f32_buf[PLAYBACK_PACKETS * US144_MAX_FRAMES_PER_PACKET * US144_NUM_CHANNELS];
	uint32_t total_frames = 0;
	int send_silence;

	pthread_mutex_lock(&eng->lock);
	send_silence = us144_should_send_silence(&eng->streams);
	for (p = 0; p < (unsigned int)xfer->num_iso_packets; p++) {
		unsigned int frame_count = us144_pll_next_packet_frames(&eng->pll);
		unsigned int bytes;

		if (frame_count == 0)
			frame_count = 1;
		if (frame_count > US144_MAX_FRAMES_PER_PACKET)
			frame_count = US144_MAX_FRAMES_PER_PACKET;
		bytes = frame_count * US144_PLAYBACK_FRAME_SIZE;
		xfer->iso_packet_desc[p].length = bytes;
		total += bytes;
		total_frames += frame_count;
	}
	xfer->length = (int)total;

	if (total_frames > 0 && eng->shm && us144_shm_header_ok(eng->shm)) {
		uint32_t active = us144_shm_load_u32(&eng->shm->playback_active);
		us144_stream_set_playback_active(&eng->streams, active ? 1 : 0);
		if (send_silence) {
			memset(f32_buf, 0, total_frames * US144_SHM_CHANNELS * sizeof(float));
			/* Freeze read cursor during ghost silence — do not skip HAL backlog. */
		} else {
			uint32_t got = us144_ring_read_playback(eng->shm, eng->playback_read_frames,
								f32_buf, total_frames);
			if (got < total_frames) {
				memset(f32_buf + got * US144_SHM_CHANNELS, 0,
				       (total_frames - got) * US144_SHM_CHANNELS * sizeof(float));
				if (active)
					us144_shm_or_flags(&eng->shm->flags, US144_SHM_FLAG_XRUN);
			} else {
				us144_shm_and_flags(&eng->shm->flags, ~US144_SHM_FLAG_XRUN);
			}
			/* Advance only when consuming the ring (active / underrun path). */
			eng->playback_read_frames += total_frames;
			us144_shm_store_u64(&eng->shm->playback_read_frames, eng->playback_read_frames);
		}
		us144_f32_to_s24_3le_4ch(f32_buf, xfer->buffer, total_frames);
	} else if (total > 0)
		memset(xfer->buffer, 0, total);

	pthread_mutex_unlock(&eng->lock);
}

static void playback_cb(struct libusb_transfer *xfer)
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
		eng->device_gone = 1;
		eng->out_running = 0;
		return;
	}

	pthread_mutex_lock(&eng->lock);
	if (!eng->out_running || !us144_should_run_out_urbs(&eng->streams)) {
		pthread_mutex_unlock(&eng->lock);
		return;
	}
	pthread_mutex_unlock(&eng->lock);

	engine_fill_playback_iso(eng, xfer);
	if (libusb_submit_transfer(xfer) != 0) {
		eng->device_gone = 1;
		eng->out_running = 0;
	} else {
		us144_eng_xfer_in(eng);
	}
}

static void feedback_cb(struct libusb_transfer *xfer)
{
	struct us144_usb_engine *eng = xfer->user_data;
	unsigned int p;

	if (!eng)
		return;
	us144_eng_xfer_out(eng);

	if (xfer->status == LIBUSB_TRANSFER_NO_DEVICE) {
		eng->device_gone = 1;
		eng->out_running = 0;
		return;
	}
	if (xfer->status != LIBUSB_TRANSFER_COMPLETED || !eng->out_running)
		return;

	pthread_mutex_lock(&eng->lock);
	for (p = 0; p < (unsigned int)xfer->num_iso_packets; p++) {
		unsigned int off = 0;
		unsigned int q;
		for (q = 0; q < p; q++)
			off += xfer->iso_packet_desc[q].length;
		if (xfer->iso_packet_desc[p].status == LIBUSB_TRANSFER_COMPLETED &&
		    xfer->iso_packet_desc[p].actual_length >= 1) {
			unsigned char *data = xfer->buffer + off;
			us144_pll_on_feedback(&eng->pll, data, xfer->iso_packet_desc[p].actual_length);
		}
	}
	if (eng->shm && us144_shm_header_ok(eng->shm)) {
		if (eng->pll.synced)
			us144_shm_or_flags(&eng->shm->flags, US144_SHM_FLAG_PLL_LOCKED);
		else
			us144_shm_and_flags(&eng->shm->flags, ~US144_SHM_FLAG_PLL_LOCKED);
	}
	pthread_mutex_unlock(&eng->lock);

	if (libusb_submit_transfer(xfer) != 0) {
		eng->device_gone = 1;
		eng->out_running = 0;
	} else {
		us144_eng_xfer_in(eng);
	}
}

static void capture_cb(struct libusb_transfer *xfer)
{
	struct us144_usb_engine *eng = xfer->user_data;
	int frames;

	if (!eng)
		return;
	us144_eng_xfer_out(eng);

	if (xfer->status == LIBUSB_TRANSFER_CANCELLED) {
		eng->capture_running = 0;
		return;
	}
	if (xfer->status == LIBUSB_TRANSFER_NO_DEVICE) {
		eng->device_gone = 1;
		eng->capture_running = 0;
		return;
	}

	if (xfer->status != LIBUSB_TRANSFER_COMPLETED)
		goto resubmit;

	if (xfer->actual_length < US144_CAPTURE_BYTES_PER_FRAME)
		goto resubmit;

	frames = xfer->actual_length / US144_CAPTURE_BYTES_PER_FRAME;
	if (frames > 64)
		frames = 64;

	us144_decode_capture_frames(xfer->buffer, frames, eng->capture_decode_buf);
	us144_s32_to_f32(eng->capture_decode_buf, eng->capture_float_buf,
			 (size_t)frames * US144_NUM_CHANNELS);

	pthread_mutex_lock(&eng->lock);
	engine_write_capture_frames(eng, eng->capture_float_buf, (uint32_t)frames);
	pthread_mutex_unlock(&eng->lock);

resubmit:
	if (!eng->capture_running)
		return;
	xfer->length = US144_CAPTURE_PACKET_SIZE;
	if (libusb_submit_transfer(xfer) != 0)
		eng->capture_running = 0;
	else
		us144_eng_xfer_in(eng);
}

static int engine_start_out(struct us144_usb_engine *eng)
{
	int i;
	int fb_submitted = 0;
	int pb_submitted = 0;

	if (eng->out_running)
		return 0;

	for (i = 0; i < NUM_FEEDBACK_XFERS; i++) {
		struct libusb_transfer *xfer = eng->feedback_xfers[i];
		unsigned int p;

		for (p = 0; p < FEEDBACK_PACKETS; p++)
			xfer->iso_packet_desc[p].length = US144_FEEDBACK_PACKET_SIZE;
		libusb_set_iso_packet_lengths(xfer, US144_FEEDBACK_PACKET_SIZE);
		if (libusb_submit_transfer(xfer) != 0)
			goto fail_start_out;
		us144_eng_xfer_in(eng);
		fb_submitted++;
	}

	for (i = 0; i < NUM_PLAYBACK_XFERS; i++) {
		struct libusb_transfer *xfer = eng->playback_xfers[i];
		engine_fill_playback_iso(eng, xfer);
		if (libusb_submit_transfer(xfer) != 0)
			goto fail_start_out;
		us144_eng_xfer_in(eng);
		pb_submitted++;
	}

	eng->out_running = 1;
	return 0;

fail_start_out:
	for (i = 0; i < pb_submitted; i++)
		libusb_cancel_transfer(eng->playback_xfers[i]);
	for (i = 0; i < fb_submitted; i++)
		libusb_cancel_transfer(eng->feedback_xfers[i]);
	/* Pump cancels before caller retries start_out */
	for (i = 0; i < 50; i++) {
		struct timeval tv = { 0, 2000 };
		libusb_handle_events_timeout_completed(eng->ctx, &tv, NULL);
	}
	eng->out_running = 0;
	return -EIO;
}

static void engine_stop_out(struct us144_usb_engine *eng)
{
	int i;

	if (!eng->out_running)
		return;
	eng->out_running = 0;
	for (i = 0; i < NUM_PLAYBACK_XFERS; i++)
		if (eng->playback_xfers[i])
			libusb_cancel_transfer(eng->playback_xfers[i]);
	for (i = 0; i < NUM_FEEDBACK_XFERS; i++)
		if (eng->feedback_xfers[i])
			libusb_cancel_transfer(eng->feedback_xfers[i]);
	if (eng->shm && us144_shm_header_ok(eng->shm))
		us144_shm_and_flags(&eng->shm->flags, ~US144_SHM_FLAG_PLL_LOCKED);
}

static int engine_start_capture(struct us144_usb_engine *eng)
{
	int i;
	int submitted = 0;

	if (eng->capture_running)
		return 0;

	for (i = 0; i < NUM_CAPTURE_XFERS; i++) {
		struct libusb_transfer *xfer = eng->capture_xfers[i];
		xfer->length = US144_CAPTURE_PACKET_SIZE;
		if (libusb_submit_transfer(xfer) != 0) {
			int j;
			for (j = 0; j < submitted; j++)
				libusb_cancel_transfer(eng->capture_xfers[j]);
			return -EIO;
		}
		us144_eng_xfer_in(eng);
		submitted++;
	}
	eng->capture_running = 1;
	return 0;
}

static void engine_stop_capture(struct us144_usb_engine *eng)
{
	int i;

	if (!eng->capture_running)
		return;
	eng->capture_running = 0;
	for (i = 0; i < NUM_CAPTURE_XFERS; i++)
		if (eng->capture_xfers[i])
			libusb_cancel_transfer(eng->capture_xfers[i]);
}

static int engine_alloc_transfers(struct us144_usb_engine *eng)
{
	int i;

	for (i = 0; i < NUM_PLAYBACK_XFERS; i++) {
		eng->playback_bufs[i] = malloc(PLAYBACK_BUF_BYTES);
		if (!eng->playback_bufs[i])
			return -ENOMEM;
		eng->playback_xfers[i] = libusb_alloc_transfer(PLAYBACK_PACKETS);
		if (!eng->playback_xfers[i])
			return -ENOMEM;
		libusb_fill_iso_transfer(eng->playback_xfers[i], eng->dev,
					 US144_EP_AUDIO_OUT | LIBUSB_ENDPOINT_OUT,
					 eng->playback_bufs[i], PLAYBACK_BUF_BYTES, PLAYBACK_PACKETS,
					 playback_cb, eng, 0);
	}

	for (i = 0; i < NUM_FEEDBACK_XFERS; i++) {
		eng->feedback_bufs[i] = malloc(FEEDBACK_BUF_BYTES);
		if (!eng->feedback_bufs[i])
			return -ENOMEM;
		eng->feedback_xfers[i] = libusb_alloc_transfer(FEEDBACK_PACKETS);
		if (!eng->feedback_xfers[i])
			return -ENOMEM;
		libusb_fill_iso_transfer(eng->feedback_xfers[i], eng->dev,
					 US144_EP_PLAYBACK_FEEDBACK | LIBUSB_ENDPOINT_IN,
					 eng->feedback_bufs[i], FEEDBACK_BUF_BYTES, FEEDBACK_PACKETS,
					 feedback_cb, eng, 4);
	}

	for (i = 0; i < NUM_CAPTURE_XFERS; i++) {
		eng->capture_bufs[i] = malloc(US144_CAPTURE_PACKET_SIZE);
		if (!eng->capture_bufs[i])
			return -ENOMEM;
		eng->capture_xfers[i] = libusb_alloc_transfer(0);
		if (!eng->capture_xfers[i])
			return -ENOMEM;
		libusb_fill_bulk_transfer(eng->capture_xfers[i], eng->dev,
					  US144_EP_AUDIO_IN | LIBUSB_ENDPOINT_IN,
					  eng->capture_bufs[i], US144_CAPTURE_PACKET_SIZE,
					  capture_cb, eng, 0);
	}
	return 0;
}

static void engine_free_transfers(struct us144_usb_engine *eng)
{
	int i;

	for (i = 0; i < NUM_PLAYBACK_XFERS; i++) {
		if (eng->playback_xfers[i]) {
			libusb_free_transfer(eng->playback_xfers[i]);
			eng->playback_xfers[i] = NULL;
		}
		free(eng->playback_bufs[i]);
		eng->playback_bufs[i] = NULL;
	}
	for (i = 0; i < NUM_FEEDBACK_XFERS; i++) {
		if (eng->feedback_xfers[i]) {
			libusb_free_transfer(eng->feedback_xfers[i]);
			eng->feedback_xfers[i] = NULL;
		}
		free(eng->feedback_bufs[i]);
		eng->feedback_bufs[i] = NULL;
	}
	for (i = 0; i < NUM_CAPTURE_XFERS; i++) {
		if (eng->capture_xfers[i]) {
			libusb_free_transfer(eng->capture_xfers[i]);
			eng->capture_xfers[i] = NULL;
		}
		free(eng->capture_bufs[i]);
		eng->capture_bufs[i] = NULL;
	}
}

static int engine_claim_interface(struct us144_usb_engine *eng, int iface)
{
	int err;
	int active;

	if (!eng || !eng->dev)
		return LIBUSB_ERROR_INVALID_PARAM;

	active = libusb_kernel_driver_active(eng->dev, iface);
	if (active == 1) {
		err = libusb_detach_kernel_driver(eng->dev, iface);
		if (err < 0 && err != LIBUSB_ERROR_NOT_FOUND && err != LIBUSB_ERROR_NOT_SUPPORTED)
			return err;
	} else if (active < 0 && active != LIBUSB_ERROR_NOT_SUPPORTED) {
		return active;
	}

	return libusb_claim_interface(eng->dev, iface);
}

static void engine_release_interface(struct us144_usb_engine *eng, int iface)
{
	int err;

	if (!eng || !eng->dev)
		return;

	libusb_release_interface(eng->dev, iface);

	err = libusb_attach_kernel_driver(eng->dev, iface);
	if (err < 0 && err != LIBUSB_ERROR_NOT_FOUND && err != LIBUSB_ERROR_NOT_SUPPORTED &&
	    err != LIBUSB_ERROR_BUSY)
		(void)err;
}

static const char *engine_product_name(uint16_t pid)
{
	if (pid == US144_USB_PID_US122MKII)
		return "US-122MKII";
	if (pid == US144_USB_PID_US144)
		return "US-144";
	return "US-144MKII";
}

static void engine_fill_device_identity(libusb_device_handle *handle, libusb_device *dev,
					struct libusb_device_descriptor *desc,
					us144_usb_device_info *info)
{
	memset(info, 0, sizeof(*info));
	info->product_id = desc->idProduct;
	info->bus = libusb_get_bus_number(dev);
	info->address = libusb_get_device_address(dev);
	strncpy(info->product_name, engine_product_name(desc->idProduct),
		sizeof(info->product_name) - 1);
	if (handle && desc->iSerialNumber) {
		unsigned char serial[US144_USB_SERIAL_MAX];
		int n = libusb_get_string_descriptor_ascii(handle, desc->iSerialNumber, serial,
							   sizeof(serial));
		if (n > 0)
			memcpy(info->serial, serial, (size_t)n < sizeof(info->serial)
							 ? (size_t)n
							 : sizeof(info->serial) - 1);
	}
}

static int engine_match_opts(const us144_usb_device_info *info, const us144_usb_open_opts *opts)
{
	if (!opts)
		return 1;
	if (opts->product_id != 0 && info->product_id != opts->product_id)
		return 0;
	if (opts->bus >= 0 && (int)info->bus != opts->bus)
		return 0;
	if (opts->address >= 0 && (int)info->address != opts->address)
		return 0;
	if (opts->serial && opts->serial[0]) {
		if (!info->serial[0] || strcmp(info->serial, opts->serial) != 0)
			return 0;
	}
	return 1;
}

int us144_usb_engine_list(us144_usb_device_info *out, size_t max, size_t *count_out)
{
	libusb_context *ctx = NULL;
	libusb_device **list = NULL;
	ssize_t cnt;
	size_t found = 0;
	int i, err;

	if (!count_out)
		return -EINVAL;
	*count_out = 0;

	err = libusb_init(&ctx);
	if (err < 0)
		return err;

	cnt = libusb_get_device_list(ctx, &list);
	if (cnt < 0) {
		libusb_exit(ctx);
		return (int)cnt;
	}

	for (i = 0; i < cnt; i++) {
		struct libusb_device_descriptor desc;
		libusb_device_handle *handle = NULL;
		us144_usb_device_info info;

		if (libusb_get_device_descriptor(list[i], &desc) != 0)
			continue;
		if (desc.idVendor != US144_USB_VID_TASCAM)
			continue;
		if (!us144_usb_pid_supported(desc.idProduct))
			continue;

		(void)libusb_open(list[i], &handle);
		engine_fill_device_identity(handle, list[i], &desc, &info);
		if (handle)
			libusb_close(handle);

		if (out && found < max)
			out[found] = info;
		found++;
	}

	libusb_free_device_list(list, 1);
	libusb_exit(ctx);
	*count_out = found;
	return 0;
}

int us144_usb_engine_open(us144_usb_engine **eng_out, unsigned int rate_hz)
{
	us144_usb_open_opts opts;

	memset(&opts, 0, sizeof(opts));
	opts.rate_hz = rate_hz;
	opts.bus = -1;
	opts.address = -1;
	return us144_usb_engine_open_ex(eng_out, &opts);
}

int us144_usb_engine_open_ex(us144_usb_engine **eng_out, const us144_usb_open_opts *opts)
{
	struct us144_usb_engine *eng;
	libusb_device **list;
	ssize_t cnt;
	int i, err;
	libusb_device_handle *handle = NULL;
	us144_usb_device_info found;
	unsigned int rate_hz;

	memset(&found, 0, sizeof(found));

	if (!eng_out || !opts || !us144_rate_is_supported(opts->rate_hz))
		return -EINVAL;
	rate_hz = opts->rate_hz;

	eng = calloc(1, sizeof(*eng));
	if (!eng)
		return -ENOMEM;

	eng->rate_hz = rate_hz;
	eng->model = US144_ENGINE_US144;
	us144_stream_state_init(&eng->streams);
	pthread_mutex_init(&eng->lock, NULL);

	err = libusb_init(&eng->ctx);
	if (err < 0)
		goto fail;

	cnt = libusb_get_device_list(eng->ctx, &list);
	if (cnt < 0) {
		err = (int)cnt;
		goto fail;
	}

	for (i = 0; i < cnt; i++) {
		struct libusb_device_descriptor desc;
		us144_usb_device_info info;
		libusb_device_handle *try_handle = NULL;

		if (libusb_get_device_descriptor(list[i], &desc) != 0)
			continue;
		if (desc.idVendor != US144_USB_VID_TASCAM)
			continue;
		if (!us144_usb_pid_supported(desc.idProduct))
			continue;

		err = libusb_open(list[i], &try_handle);
		if (err != 0) {
			try_handle = NULL;
			continue;
		}
		engine_fill_device_identity(try_handle, list[i], &desc, &info);
		if (!engine_match_opts(&info, opts)) {
			libusb_close(try_handle);
			continue;
		}
		handle = try_handle;
		found = info;
		break;
	}
	libusb_free_device_list(list, 1);

	if (!handle) {
		err = -ENODEV;
		goto fail;
	}

	eng->dev = handle;
	eng->product_id = found.product_id;
	eng->bus = found.bus;
	eng->address = found.address;
	strncpy(eng->serial, found.serial, sizeof(eng->serial) - 1);

	if (us144_usb_pid_is_us122(found.product_id)) {
		eng->model = US144_ENGINE_US122;
		err = libusb_set_configuration(eng->dev, 1);
		if (err < 0 && err != LIBUSB_ERROR_BUSY)
			goto fail;
		/* Linux us122mkii only binds interface 1 (streaming). */
		err = engine_claim_interface(eng, 1);
		if (err < 0)
			goto fail;
		err = us122_engine_setup(eng);
		if (err < 0)
			goto fail;
	} else {
		err = engine_claim_interface(eng, 0);
		if (err < 0)
			goto fail;
		err = engine_claim_interface(eng, 1);
		if (err < 0)
			goto fail;

		err = engine_handshake_and_setup(eng);
		if (err < 0)
			goto fail;

		err = engine_alloc_transfers(eng);
		if (err < 0)
			goto fail;
	}

	err = us144_midi_usb_init(eng);
	if (err < 0) goto fail;
	eng->opened = 1;
	*eng_out = eng;
	return 0;

fail:
	us144_midi_usb_free(eng);
	if (eng->model == US144_ENGINE_US122)
		us122_engine_free_transfers(eng);
	else
		engine_free_transfers(eng);
	if (eng->dev) {
		engine_release_interface(eng, 1);
		engine_release_interface(eng, 0);
		libusb_close(eng->dev);
	}
	if (eng->ctx)
		libusb_exit(eng->ctx);
	pthread_mutex_destroy(&eng->lock);
	free(eng);
	return err;
}

static void engine_drain_transfers(struct us144_usb_engine *eng)
{
	int spins;

	/*
	 * stop_* clears out_running/capture_running before cancel completes.
	 * Drain until inflight hits zero (or timeout) so free_transfer is safe.
	 */
	for (spins = 0; spins < 500 && us144_eng_xfers_inflight(eng) > 0; spins++) {
		struct timeval tv = { 0, 2000 };
		libusb_handle_events_timeout_completed(eng->ctx, &tv, NULL);
	}
	if (us144_eng_xfers_inflight(eng) > 0)
		fprintf(stderr, "us144: transfer drain timeout (inflight=%d)\n",
			us144_eng_xfers_inflight(eng));
	eng->out_running = 0;
	eng->capture_running = 0;
}

void us144_usb_engine_close(us144_usb_engine *eng)
{
	if (!eng)
		return;

	if (eng->model == US144_ENGINE_US122)
		us122_engine_stop_streams(eng);
	else {
		engine_stop_out(eng);
		engine_stop_capture(eng);
	}
	us144_midi_usb_stop(eng);
	engine_drain_transfers(eng);
	us144_midi_usb_free(eng);

	if (eng->model == US144_ENGINE_US122)
		us122_engine_free_transfers(eng);
	else
		engine_free_transfers(eng);

	if (eng->dev) {
		engine_release_interface(eng, 1);
		engine_release_interface(eng, 0);
		libusb_close(eng->dev);
		eng->dev = NULL;
	}
	if (eng->ctx) {
		libusb_exit(eng->ctx);
		eng->ctx = NULL;
	}
	if (eng->shm && us144_shm_header_ok(eng->shm)) {
		us144_shm_and_flags(&eng->shm->flags,
				   ~(US144_SHM_FLAG_RUNNING | US144_SHM_FLAG_PRESENT |
				     US144_SHM_FLAG_PLL_LOCKED));
	}
	pthread_mutex_destroy(&eng->lock);
	free(eng);
}

int us144_usb_engine_bind_shm(us144_usb_engine *eng, us144_shm_header *shm)
{
	char name[US144_SHM_NAME_LEN];

	if (!eng || !shm)
		return -EINVAL;
	if (!us144_shm_header_ok(shm))
		return -EINVAL;

	pthread_mutex_lock(&eng->lock);
	eng->shm = shm;
	eng->playback_read_frames = us144_shm_load_u64(&shm->playback_read_frames);
	us144_shm_store_u32(&shm->sample_rate, eng->rate_hz);
	us144_shm_store_u32(&shm->requested_sample_rate, 0);
	shm->channels_in = US144_SHM_CHANNELS;
	shm->channels_out = US144_SHM_CHANNELS;
	if (eng->serial[0])
		snprintf(name, sizeof(name), "%s (%s)", engine_product_name(eng->product_id),
			 eng->serial);
	else
		snprintf(name, sizeof(name), "%s %u:%u", engine_product_name(eng->product_id),
			 eng->bus, eng->address);
	strncpy(shm->device_name, name, sizeof(shm->device_name) - 1);
	shm->device_name[sizeof(shm->device_name) - 1] = '\0';
	us144_shm_or_flags(&shm->flags, US144_SHM_FLAG_PRESENT);
	pthread_mutex_unlock(&eng->lock);
	return 0;
}

int us144_usb_engine_set_rate(us144_usb_engine *eng, unsigned int rate_hz)
{
	int err;

	if (!eng || !eng->opened || eng->device_gone)
		return -ENODEV;
	if (!us144_rate_is_supported(rate_hz))
		return -EINVAL;
	if (rate_hz == eng->rate_hz) {
		if (eng->shm && us144_shm_header_ok(eng->shm))
			us144_shm_store_u32(&eng->shm->requested_sample_rate, 0);
		return 0;
	}

	/* Stop iso, drain callbacks, retune, let service() re-arm URBs. */
	if (eng->model == US144_ENGINE_US122)
		us122_engine_stop_streams(eng);
	else {
		engine_stop_out(eng);
		engine_stop_capture(eng);
	}
	us144_midi_usb_stop(eng);
	engine_drain_transfers(eng);

	pthread_mutex_lock(&eng->lock);
	if (eng->model == US144_ENGINE_US122)
		err = us122_engine_set_rate(eng, rate_hz);
	else {
		err = us144_configure_rate(usb_ctrl, eng, rate_hz);
		if (err >= 0) {
			eng->rate_hz = rate_hz;
			us144_pll_reset(&eng->pll, rate_hz);
		}
	}
	if (err >= 0) {
		eng->rate_hz = rate_hz;
		if (eng->shm && us144_shm_header_ok(eng->shm)) {
			us144_shm_store_u32(&eng->shm->sample_rate, rate_hz);
			us144_shm_store_u32(&eng->shm->requested_sample_rate, 0);
			us144_shm_and_flags(&eng->shm->flags, ~US144_SHM_FLAG_PLL_LOCKED);
		}
	}
	pthread_mutex_unlock(&eng->lock);
	return err;
}

void us144_usb_engine_service(us144_usb_engine *eng)
{
	struct timeval tv = { 0, 20000 };
	int need_start_out = 0;
	int need_stop_out = 0;

	if (!eng || !eng->ctx)
		return;

	tv.tv_usec = us144_midi_usb_wait_us(eng);
	libusb_handle_events_timeout_completed(eng->ctx, &tv, NULL);

	if (eng->model == US144_ENGINE_US122) {
		us122_engine_service(eng);
		us144_midi_usb_service(eng);
		return;
	}

	pthread_mutex_lock(&eng->lock);
	if (eng->shm && us144_shm_header_ok(eng->shm)) {
		us144_stream_set_playback_active(&eng->streams,
						 us144_shm_load_u32(&eng->shm->playback_active) ? 1 : 0);
		if (us144_should_run_out_urbs(&eng->streams) && !eng->out_running)
			need_start_out = 1;
		else if (!us144_should_run_out_urbs(&eng->streams) && eng->out_running)
			need_stop_out = 1;
		us144_shm_or_flags(&eng->shm->flags, US144_SHM_FLAG_RUNNING);
	}
	pthread_mutex_unlock(&eng->lock);

	if (need_stop_out)
		engine_stop_out(eng);
	if (need_start_out) {
		if (engine_start_out(eng) < 0)
			fprintf(stderr, "us144: engine_start_out failed\n");
	}

	if (eng->opened && !eng->capture_running && !eng->device_gone) {
		if (engine_start_capture(eng) < 0)
			fprintf(stderr, "us144: engine_start_capture failed\n");
	}

	us144_midi_usb_service(eng);
	if (eng->shm && us144_shm_header_ok(eng->shm) && !eng->out_running)
		us144_shm_and_flags(&eng->shm->flags, ~US144_SHM_FLAG_PLL_LOCKED);
}

void us144_usb_engine_streams_acquire(us144_usb_engine *eng)
{
	if (!eng)
		return;
	pthread_mutex_lock(&eng->lock);
	us144_stream_acquire(&eng->streams);
	pthread_mutex_unlock(&eng->lock);
}

void us144_usb_engine_streams_release(us144_usb_engine *eng)
{
	if (!eng)
		return;
	pthread_mutex_lock(&eng->lock);
	us144_stream_release(&eng->streams);
	pthread_mutex_unlock(&eng->lock);
}

float us144_usb_engine_capture_rms(const us144_usb_engine *eng, unsigned int channel)
{
	if (!eng || channel >= US144_SHM_CHANNELS)
		return 0.0f;
	return eng->capture_rms[channel];
}

int us144_usb_engine_device_present(const us144_usb_engine *eng)
{
	struct libusb_device *dev;
	struct libusb_device_descriptor desc;

	if (!eng || !eng->opened || !eng->dev || eng->device_gone)
		return 0;
	dev = libusb_get_device(eng->dev);
	if (!dev)
		return 0;
	if (libusb_get_device_descriptor(dev, &desc) != 0)
		return 0;
	return desc.idVendor == US144_USB_VID_TASCAM &&
	       us144_usb_pid_supported(desc.idProduct);
}

int us144_usb_engine_stalled(const us144_usb_engine *eng)
{
	if (!eng || eng->model != US144_ENGINE_US122)
		return 0;
	return us122_engine_stalled(eng, (uint64_t)US144_USB_STALL_SECONDS * 1000000000ULL);
}

uint16_t us144_usb_engine_product_id(const us144_usb_engine *eng)
{
	if (!eng)
		return 0;
	return eng->product_id;
}

uint8_t us144_usb_engine_bus(const us144_usb_engine *eng)
{
	return eng ? eng->bus : 0;
}

uint8_t us144_usb_engine_address(const us144_usb_engine *eng)
{
	return eng ? eng->address : 0;
}

const char *us144_usb_engine_serial(const us144_usb_engine *eng)
{
	if (!eng || !eng->serial[0])
		return "";
	return eng->serial;
}

const char *us144_usb_engine_open_strerror(int err)
{
	switch (err) {
	case -ENODEV:
		return "TASCAM US-144 / US-122 MKII not found on USB";
	case -EINVAL:
		return "invalid parameters (unsupported rate / device filter?)";
	case -ENOMEM:
		return "out of memory";
	default:
		if (err < 0)
			return libusb_strerror(err);
		return "unknown error";
	}
}
