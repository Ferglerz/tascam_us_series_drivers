// SPDX-License-Identifier: GPL-2.0-only
#include "us144/ghost_stream.h"

void us144_stream_state_init(us144_stream_state *s)
{
	if (!s) return;
	s->stream_refs = 0;
	s->playback_active = 0;
	s->ghost_running = 0;
}

void us144_stream_acquire(us144_stream_state *s)
{
	if (!s) return;
	s->stream_refs++;
	if (!s->playback_active)
		s->ghost_running = 1;
}

void us144_stream_release(us144_stream_state *s)
{
	if (!s || s->stream_refs <= 0) return;
	s->stream_refs--;
	if (s->stream_refs == 0 && !s->playback_active)
		s->ghost_running = 0;
}

void us144_stream_set_playback_active(us144_stream_state *s, int active)
{
	if (!s) return;
	s->playback_active = active ? 1 : 0;
	if (s->playback_active)
		s->ghost_running = 0;
	else if (s->stream_refs > 0)
		s->ghost_running = 1;
}

int us144_should_run_out_urbs(const us144_stream_state *s)
{
	return s && (s->playback_active || s->ghost_running);
}

int us144_should_send_silence(const us144_stream_state *s)
{
	if (!s) return 1;
	return !s->playback_active && s->ghost_running;
}
