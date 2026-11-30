// SPDX-License-Identifier: GPL-2.0-only
#include "us144/midi_stream.h"

void us144_midi_parse(us144_midi_parser *p, const uint8_t *data, size_t n,
                     us144_midi_emit emit, void *ctx)
{
    for (size_t i = 0; i < n; i++) {
        uint8_t b = data[i];
        if (b >= 0xf8) { emit(ctx, &b, 1); continue; }
        if (p->sysex) {
            if (b < 0x80 || b == 0xf7) {
                p->data[p->used++] = b;
                if (p->used == sizeof(p->data) || b == 0xf7) {
                    emit(ctx, p->data, p->used); p->used = 0;
                }
                if (b == 0xf7) p->sysex = 0;
                continue;
            }
            p->sysex = 0; p->used = 0;
        }
        if (b & 0x80) {
            p->used = 0; p->status = 0; p->needed = 0;
            if (b == 0xf0) { p->sysex = 1; p->data[p->used++] = b; continue; }
            if (b == 0xf6 || b == 0xf7) { emit(ctx, &b, 1); continue; }
            if (b == 0xf4 || b == 0xf5) continue;
            p->status = b;
            p->needed = (b == 0xf1 || b == 0xf3 || (b & 0xe0) == 0xc0) ? 2 : 3;
        } else if (p->status) {
            if (!p->used) p->data[p->used++] = p->status;
            p->data[p->used++] = b;
            if (p->used == p->needed) {
                emit(ctx, p->data, p->used); p->used = 0;
                if (p->status >= 0xf0) p->status = 0;
            }
        }
    }
}
