/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef US144_MIDI_FRAMING_H
#define US144_MIDI_FRAMING_H

#include "us144/types.h"
#include "us144/protocol.h"

void us144_midi_pack(const uint8_t *payload, size_t n, uint8_t out9[US144_MIDI_PACKET_SIZE]);
size_t us144_midi_unpack(const uint8_t in9[US144_MIDI_PACKET_SIZE], uint8_t *payload_out);

#endif
