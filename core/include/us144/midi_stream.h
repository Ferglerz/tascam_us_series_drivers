/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef US144_MIDI_STREAM_H
#define US144_MIDI_STREAM_H
#include "us144/types.h"
typedef void (*us144_midi_emit)(void *, const uint8_t *, size_t);
typedef struct us144_midi_parser {
    uint8_t data[256], status, needed;
    size_t used;
    int sysex;
} us144_midi_parser;
void us144_midi_parse(us144_midi_parser *, const uint8_t *, size_t, us144_midi_emit, void *);
#endif
