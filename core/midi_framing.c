// SPDX-License-Identifier: GPL-2.0-only
#include "us144/midi_framing.h"

void us144_midi_pack(const uint8_t *payload, size_t n, uint8_t out9[US144_MIDI_PACKET_SIZE])
{
	size_t i;
	if (!out9) return;
	if (n > US144_MIDI_PAYLOAD_SIZE) n = US144_MIDI_PAYLOAD_SIZE;
	for (i = 0; i < US144_MIDI_PAYLOAD_SIZE; i++)
		out9[i] = (payload && i < n) ? payload[i] : US144_MIDI_PAD_BYTE;
	out9[8] = US144_MIDI_TRAILER;
}

size_t us144_midi_unpack(const uint8_t in9[US144_MIDI_PACKET_SIZE], uint8_t *payload_out)
{
	size_t len = 0;
	if (!in9) return 0;
	while (len < US144_MIDI_PAYLOAD_SIZE && in9[len] != US144_MIDI_PAD_BYTE)
		len++;
	if (payload_out && len > 0)
		memcpy(payload_out, in9, len);
	return len;
}
