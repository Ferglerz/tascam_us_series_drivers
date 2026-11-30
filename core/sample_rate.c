// SPDX-License-Identifier: GPL-2.0-only
#include "us144/sample_rate.h"
#include "us144/protocol.h"

int us144_rate_is_supported(unsigned int rate_hz)
{
	return rate_hz == 44100 || rate_hz == 48000 || rate_hz == 88200 ||
	       rate_hz == 96000;
}

static int write_regs(us144_ctrl_fn ctrl, void *ctx, const uint16_t *regs, size_t count)
{
	size_t i;
	int err;
	for (i = 0; i < count; i++) {
		err = ctrl(ctx, US144_RT_H2D_VENDOR_DEV, US144_VENDOR_REQ_REGISTER_WRITE,
			   regs[i], US144_REG_VAL_ENABLE, NULL, 0);
		if (err < 0)
			return err;
	}
	return 0;
}

int us144_configure_rate(us144_ctrl_fn ctrl, void *ctx, unsigned int rate_hz)
{
	const uint8_t *payload_src;
	uint8_t rate_payload[3];
	uint16_t rate_reg, regs[5];
	int err;
	static const uint8_t payload_44100[] = { 0x44, 0xac, 0x00 };
	static const uint8_t payload_48000[] = { 0x80, 0xbb, 0x00 };
	static const uint8_t payload_88200[] = { 0x88, 0x58, 0x01 };
	static const uint8_t payload_96000[] = { 0x00, 0x77, 0x01 };

	if (!ctrl || !us144_rate_is_supported(rate_hz))
		return -22;

	switch (rate_hz) {
	case 44100: payload_src = payload_44100; rate_reg = US144_REG_RATE_44100; break;
	case 48000: payload_src = payload_48000; rate_reg = US144_REG_RATE_48000; break;
	case 88200: payload_src = payload_88200; rate_reg = US144_REG_RATE_88200; break;
	default: payload_src = payload_96000; rate_reg = US144_REG_RATE_96000; break;
	}
	memcpy(rate_payload, payload_src, 3);

	err = ctrl(ctx, US144_RT_H2D_VENDOR_DEV, US144_VENDOR_REQ_MODE_CONTROL,
		   US144_MODE_CONFIG, 0, NULL, 0);
	if (err < 0) return err;
	err = ctrl(ctx, US144_RT_H2D_CLASS_EP, US144_UAC_SET_CUR,
		   US144_UAC_SAMPLING_FREQ_CONTROL, US144_EP_AUDIO_IN, rate_payload, 3);
	if (err < 0) return err;
	err = ctrl(ctx, US144_RT_H2D_CLASS_EP, US144_UAC_SET_CUR,
		   US144_UAC_SAMPLING_FREQ_CONTROL, US144_EP_AUDIO_OUT, rate_payload, 3);
	if (err < 0) return err;

	regs[0] = US144_REG_INIT_0D; regs[1] = US144_REG_INIT_0E; regs[2] = US144_REG_INIT_0F;
	regs[3] = rate_reg; regs[4] = US144_REG_INIT_11;
	err = write_regs(ctrl, ctx, regs, 5);
	if (err < 0) return err;
	return ctrl(ctx, US144_RT_H2D_VENDOR_DEV, US144_VENDOR_REQ_MODE_CONTROL,
		    US144_MODE_STREAM_START, 0, NULL, 0);
}
