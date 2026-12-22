/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef US144_USB_ENGINE_INTERNAL_H
#define US144_USB_ENGINE_INTERNAL_H

#include <libusb.h>
#include <pthread.h>
#include <stdint.h>

#include "us144/feedback_pll.h"
#include "us144/us122_protocol.h"
#include "us144/ghost_stream.h"
#include "us144_shm.h"
#include "us144_ring.h"

enum us144_engine_model {
	US144_ENGINE_US144 = 0,
	US144_ENGINE_US122 = 1,
};

#define US144_MIDI_IN_TRANSFERS 8

struct us144_usb_engine {
	enum us144_engine_model model;
	uint16_t product_id;
	uint8_t bus;
	uint8_t address;
	char serial[64];
	libusb_context *ctx;
	libusb_device_handle *dev;
	unsigned int rate_hz;
	us144_shm_header *shm;
	us144_stream_state streams;
	pthread_mutex_t lock;
	int opened;
	int out_running;
	int capture_running;
	int device_gone;
	int xfers_inflight; /* submitted libusb transfers awaiting callback */
	uint64_t playback_read_frames;
	float capture_rms[US144_SHM_CHANNELS];

	/* US-144 MKII / US-144 */
	us144_pll pll;
	struct libusb_transfer *playback_xfers[4];
	unsigned char *playback_bufs[4];
	struct libusb_transfer *feedback_xfers[4];
	unsigned char *feedback_bufs[4];
	struct libusb_transfer *capture_xfers[8];
	unsigned char *capture_bufs[8];
	int32_t capture_decode_buf[64 * 4];
	float capture_float_buf[64 * 4];

	/* MIDI transfers share the event loop, never block audio callbacks. */
    struct libusb_transfer *midi_in[US144_MIDI_IN_TRANSFERS], *midi_out;
    uint8_t midi_in_buf[US144_MIDI_IN_TRANSFERS][512], midi_out_buf[512];
    unsigned midi_in_pending, midi_in_completed, midi_in_next; /* bitmaps + ordered head */
    int midi_running, midi_recovering, midi_out_pending, midi_in_clear_halt, midi_last_error;
    unsigned midi_out_count;
    uint64_t midi_tx_deadline_ns, midi_retry_at_ns;

    /* US-122 MKII */
	us122_packet_clock us122_clock;
    uint64_t us122_last_capture_ns;
    uint64_t us122_expect_since_ns; /* when streams were last wanted; 0 = not wanted */
	unsigned int us122_iso_in_bytes;
	unsigned int us122_iso_out_bytes;
	unsigned int us122_pump_ok;
	unsigned int us122_pump_err_logged;
	unsigned int us122_cap_err_logged;
	unsigned int us122_start_backoff;
	int us122_capture_armed;
	struct libusb_transfer *us122_pump[US122_NUM_URBS];
	unsigned char *us122_pump_bufs[US122_NUM_URBS];
	struct libusb_transfer *us122_capture[US122_NUM_URBS];
	unsigned char *us122_capture_bufs[US122_NUM_URBS];
};

static inline void us144_eng_xfer_in(struct us144_usb_engine *eng)
{
	if (eng)
		__atomic_fetch_add(&eng->xfers_inflight, 1, __ATOMIC_RELAXED);
}

static inline void us144_eng_xfer_out(struct us144_usb_engine *eng)
{
	if (eng)
		__atomic_fetch_sub(&eng->xfers_inflight, 1, __ATOMIC_RELAXED);
}

static inline int us144_eng_xfers_inflight(const struct us144_usb_engine *eng)
{
	return eng ? __atomic_load_n(&eng->xfers_inflight, __ATOMIC_RELAXED) : 0;
}

int us122_engine_setup(struct us144_usb_engine *eng);
int us122_engine_set_rate(struct us144_usb_engine *eng, unsigned int rate);
void us122_engine_free_transfers(struct us144_usb_engine *eng);
int us122_engine_start_streams(struct us144_usb_engine *eng);
void us122_engine_stop_streams(struct us144_usb_engine *eng);
void us122_engine_service(struct us144_usb_engine *eng);
int us122_engine_stalled(const struct us144_usb_engine *eng, uint64_t limit_ns);

int us144_midi_usb_init(struct us144_usb_engine *eng);
void us144_midi_usb_service(struct us144_usb_engine *eng);
unsigned us144_midi_usb_wait_us(struct us144_usb_engine *eng);
void us144_midi_usb_stop(struct us144_usb_engine *eng);
void us144_midi_usb_free(struct us144_usb_engine *eng);
#endif /* US144_USB_ENGINE_INTERNAL_H */
