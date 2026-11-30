/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef US144_GHOST_STREAM_H
#define US144_GHOST_STREAM_H

#include "us144/types.h"

typedef struct us144_stream_state {
	int stream_refs;
	int playback_active;
	int ghost_running;
} us144_stream_state;

void us144_stream_state_init(us144_stream_state *s);
void us144_stream_acquire(us144_stream_state *s);
void us144_stream_release(us144_stream_state *s);
void us144_stream_set_playback_active(us144_stream_state *s, int active);
int us144_should_run_out_urbs(const us144_stream_state *s);
int us144_should_send_silence(const us144_stream_state *s);

#endif
