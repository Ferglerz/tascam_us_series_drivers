/* SPDX-License-Identifier: GPL-2.0-only */
// Copyright (c) 2025 Šerif Rami <ramiserifpersia@gmail.com>

#ifndef __US144MKII_H
#define __US144MKII_H

#include <linux/timer.h>
#include <linux/usb.h>
#include <linux/workqueue.h>
#include <linux/atomic.h>
#include <sound/core.h>
#include <sound/initval.h>
#include <sound/pcm.h>
#include <sound/rawmidi.h>

#include "us144/protocol.h"
#include "us144/feedback_pll.h"
#include "us144/sample_rate.h"
#include "us144/capture_decode.h"
#include "us144/midi_framing.h"

#define DRIVER_NAME "us144mkii"

#define USB_VID_TASCAM US144_USB_VID_TASCAM
#define USB_PID_TASCAM_US144 US144_USB_PID_US144
#define USB_PID_TASCAM_US144MKII US144_USB_PID_US144MKII
#define EP_PLAYBACK_FEEDBACK US144_EP_PLAYBACK_FEEDBACK
#define EP_AUDIO_OUT US144_EP_AUDIO_OUT
#define EP_MIDI_IN US144_EP_MIDI_IN
#define EP_MIDI_OUT US144_EP_MIDI_OUT
#define EP_AUDIO_IN US144_EP_AUDIO_IN
#define RT_H2D_CLASS_EP US144_RT_H2D_CLASS_EP
#define RT_D2H_CLASS_EP (USB_DIR_IN | USB_TYPE_CLASS | USB_RECIP_ENDPOINT)
#define RT_H2D_VENDOR_DEV US144_RT_H2D_VENDOR_DEV
#define RT_D2H_VENDOR_DEV US144_RT_D2H_VENDOR_DEV
#define UAC_SET_CUR US144_UAC_SET_CUR
#define UAC_SAMPLING_FREQ_CONTROL US144_UAC_SAMPLING_FREQ_CONTROL
#define VENDOR_REQ_REGISTER_WRITE US144_VENDOR_REQ_REGISTER_WRITE
#define VENDOR_REQ_MODE_CONTROL US144_VENDOR_REQ_MODE_CONTROL
#define MODE_VAL_HANDSHAKE_READ US144_MODE_HANDSHAKE_READ
#define MODE_VAL_CONFIG US144_MODE_CONFIG
#define MODE_VAL_STREAM_START US144_MODE_STREAM_START
#define REG_ADDR_INIT_0D US144_REG_INIT_0D
#define REG_ADDR_INIT_0E US144_REG_INIT_0E
#define REG_ADDR_INIT_0F US144_REG_INIT_0F
#define REG_ADDR_RATE_44100 US144_REG_RATE_44100
#define REG_ADDR_RATE_48000 US144_REG_RATE_48000
#define REG_ADDR_RATE_88200 US144_REG_RATE_88200
#define REG_ADDR_RATE_96000 US144_REG_RATE_96000
#define REG_ADDR_INIT_11 US144_REG_INIT_11
#define REG_VAL_ENABLE US144_REG_VAL_ENABLE
#define NUM_PLAYBACK_URBS 4
#define PLAYBACK_URB_PACKETS 8
#define NUM_FEEDBACK_URBS 4
#define FEEDBACK_URB_PACKETS 1
#define FEEDBACK_PACKET_SIZE US144_FEEDBACK_PACKET_SIZE
#define NUM_CAPTURE_URBS 8
#define CAPTURE_PACKET_SIZE US144_CAPTURE_PACKET_SIZE
#define MIDI_PACKET_SIZE US144_MIDI_PACKET_SIZE
#define MIDI_PAYLOAD_SIZE US144_MIDI_PAYLOAD_SIZE
#define BYTES_PER_SAMPLE US144_BYTES_PER_SAMPLE_PLAYBACK
#define NUM_CHANNELS US144_NUM_CHANNELS
#define PLAYBACK_FRAME_SIZE US144_PLAYBACK_FRAME_SIZE
#define MAX_FRAMES_PER_PACKET US144_MAX_FRAMES_PER_PACKET
#define PLL_FILTER_OLD_WEIGHT US144_PLL_FILTER_OLD_WEIGHT
#define PLL_FILTER_NEW_WEIGHT US144_PLL_FILTER_NEW_WEIGHT
#define PLL_FILTER_DIVISOR US144_PLL_FILTER_DIVISOR
#define USB_CTRL_TIMEOUT_MS US144_USB_CTRL_TIMEOUT_MS

/**
 * struct tascam_card - private data for the TASCAM US-144MKII driver
 * @dev: pointer to the USB device
 * @iface0: pointer to the first interface
 * @card: pointer to the ALSA sound card
 * @pcm: pointer to the ALSA PCM device
 * @rmidi: pointer to the ALSA raw MIDI device
 * @scratch_buf: temporary buffer for control messages
 * @playback_substream: pointer to the PCM playback substream
 * @capture_substream: pointer to the PCM capture substream
 * @playback_urbs: array of URBs for PCM playback
 * @playback_urb_alloc_size: allocated size of each playback URB
 * @feedback_urbs: array of URBs for feedback
 * @feedback_urb_alloc_size: allocated size of each feedback URB
 * @capture_urbs: array of URBs for PCM capture
 * @playback_anchor: anchor for playback URBs
 * @feedback_anchor: anchor for feedback URBs
 * @capture_anchor: anchor for capture URBs
 * @midi_input: pointer to the MIDI input substream
 * @midi_output: pointer to the MIDI output substream
 * @midi_in_urb: URB for MIDI input
 * @midi_out_urb: URB for MIDI output
 * @midi_in_buf: buffer for MIDI input
 * @midi_out_buf: buffer for MIDI output
 * @midi_anchor: anchor for MIDI URBs
 * @midi_out_active: flag indicating if MIDI output is active
 * @midi_lock: spinlock for MIDI operations
 * @lock: spinlock for PCM operations
 * @playback_active: atomic flag indicating if PCM playback is active
 * @capture_active: atomic flag indicating if PCM capture is active
 * @active_urbs: atomic counter for active URBs
 * @current_rate: current sample rate
 * @playback_frames_consumed: number of frames consumed by the playback device
 * @driver_playback_pos: playback position in the ring buffer
 * @last_pb_period_pos: last playback period position
 * @capture_frames_processed: number of frames processed from the capture device
 * @driver_capture_pos: capture position in the ring buffer
 * @last_cap_period_pos: last capture period position
 * @phase_accum: phase accumulator for the playback PLL
 * @freq_q16: current frequency for the playback PLL in Q16.16 format
 * @feedback_synced: flag indicating if feedback is synced
 * @feedback_urb_skip_count: number of feedback URBs to skip at startup
 * @stop_work: work struct for stopping all streams
 * @stop_pcm_work: work struct for stopping PCM streams
 */
struct tascam_card {
	struct usb_device *dev;
	struct usb_interface *iface0;
	struct snd_card *card;
	struct snd_pcm *pcm;
	struct snd_rawmidi *rmidi;

	u16 dev_id;

	u8 *scratch_buf;

	struct snd_pcm_substream *playback_substream;
	struct snd_pcm_substream *capture_substream;

	struct urb *playback_urbs[NUM_PLAYBACK_URBS];
	size_t playback_urb_alloc_size;
	struct urb *feedback_urbs[NUM_FEEDBACK_URBS];
	size_t feedback_urb_alloc_size;
	struct urb *capture_urbs[NUM_CAPTURE_URBS];

	struct usb_anchor playback_anchor;
	struct usb_anchor feedback_anchor;
	struct usb_anchor capture_anchor;

	struct snd_rawmidi_substream *midi_input;
	struct snd_rawmidi_substream *midi_output;
	struct urb *midi_in_urb;
	struct urb *midi_out_urb;
	u8 *midi_in_buf;
	u8 *midi_out_buf;
	struct usb_anchor midi_anchor;
	bool midi_out_active;
	spinlock_t midi_lock;

	spinlock_t lock;
	atomic_t playback_active;
	atomic_t capture_active;
	atomic_t active_urbs;
	int current_rate;

	u64 playback_frames_consumed;
	snd_pcm_uframes_t driver_playback_pos;
	u64 last_pb_period_pos;

	u64 capture_frames_processed;
	snd_pcm_uframes_t driver_capture_pos;
	u64 last_cap_period_pos;

	us144_pll pll;

	struct work_struct stop_work;
	struct work_struct stop_pcm_work;
};

void tascam_free_urbs(struct tascam_card *tascam);
int tascam_alloc_urbs(struct tascam_card *tascam);
void tascam_stop_work_handler(struct work_struct *work);

#include "us144mkii_pcm.h"

int tascam_create_midi(struct tascam_card *tascam);

#endif /* __US144MKII_H */
