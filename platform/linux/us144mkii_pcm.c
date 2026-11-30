// SPDX-License-Identifier: GPL-2.0-only
#include "us144mkii_pcm.h"

static int tascam_usb_ctrl(void *ctx, uint8_t bm_request_type, uint8_t b_request,
			   uint16_t w_value, uint16_t w_index, uint8_t *data,
			   uint16_t w_length)
{
	struct tascam_card *tascam = ctx;
	struct usb_device *dev = tascam->dev;
	unsigned int pipe;
	int err;

	if (!dev)
		return -ENODEV;
	pipe = (bm_request_type & USB_DIR_IN) ? usb_rcvctrlpipe(dev, 0)
					     : usb_sndctrlpipe(dev, 0);
	err = usb_control_msg(dev, pipe, b_request, bm_request_type, w_value,
			      w_index, data, w_length, USB_CTRL_TIMEOUT_MS);
	return err >= 0 ? 0 : err;
}

int us144mkii_configure_device_for_rate(struct tascam_card *tascam, int rate)
{
	if (!tascam || !tascam->dev)
		return -ENODEV;
	return us144_configure_rate(tascam_usb_ctrl, tascam, (unsigned int)rate);
}

int tascam_pcm_hw_params(struct snd_pcm_substream *substream,
			 struct snd_pcm_hw_params *params)
{
	struct tascam_card *tascam = snd_pcm_substream_chip(substream);
	unsigned int rate = params_rate(params);
	int err;
	unsigned long flags;

	spin_lock_irqsave(&tascam->lock, flags);
	if (tascam->current_rate == rate) {
		spin_unlock_irqrestore(&tascam->lock, flags);
		return 0;
	}
	if (atomic_read(&tascam->playback_active) ||
	    atomic_read(&tascam->capture_active)) {
		spin_unlock_irqrestore(&tascam->lock, flags);
		return -EBUSY;
	}
	spin_unlock_irqrestore(&tascam->lock, flags);

	usb_kill_anchored_urbs(&tascam->playback_anchor);
	usb_kill_anchored_urbs(&tascam->feedback_anchor);
	usb_kill_anchored_urbs(&tascam->capture_anchor);
	atomic_set(&tascam->active_urbs, 0);

	err = us144mkii_configure_device_for_rate(tascam, rate);
	if (err < 0) {
		spin_lock_irqsave(&tascam->lock, flags);
		tascam->current_rate = 0;
		spin_unlock_irqrestore(&tascam->lock, flags);
		return err;
	}
	spin_lock_irqsave(&tascam->lock, flags);
	tascam->current_rate = rate;
	spin_unlock_irqrestore(&tascam->lock, flags);
	return 0;
}

void tascam_stop_pcm_work_handler(struct work_struct *work)
{
	struct tascam_card *tascam = container_of(work, struct tascam_card, stop_pcm_work);
	if (!tascam->dev)
		return;
	if (tascam->playback_substream)
		snd_pcm_stop(tascam->playback_substream, SNDRV_PCM_STATE_XRUN);
}
