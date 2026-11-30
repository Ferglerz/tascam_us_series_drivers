// SPDX-License-Identifier: GPL-2.0-only
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "us144/protocol.h"
#include "us144/midi_framing.h"
#include "us144/midi_stream.h"
#include "us144/us122_protocol.h"
#include "us144/ghost_stream.h"
#include "us144/feedback_pll.h"
#include "us144/sample_rate.h"
#include "us144/capture_decode.h"
#include "us144/format_convert.h"
#include "us144_shm.h"
#include "us144_ring.h"
#include "us144_clock.h"

static int failures = 0;

static void expect_int(const char *name, int got, int want)
{
	if (got != want) {
		fprintf(stderr, "FAIL %s: got %d want %d\n", name, got, want);
		failures++;
	}
}

static void expect_uint(const char *name, unsigned int got, unsigned int want)
{
	if (got != want) {
		fprintf(stderr, "FAIL %s: got %u want %u\n", name, got, want);
		failures++;
	}
}

static void expect_size(const char *name, size_t got, size_t want)
{
	if (got != want) {
		fprintf(stderr, "FAIL %s: got %zu want %zu\n", name, got, want);
		failures++;
	}
}

static void expect_near(const char *name, double got, double want, double eps)
{
	if (fabs(got - want) > eps) {
		fprintf(stderr, "FAIL %s: got %g want %g\n", name, got, want);
		failures++;
	}
}

static void test_midi(void)
{
	uint8_t payload[] = { 0x90, 0x40, 0x7f };
	uint8_t pkt[US144_MIDI_PACKET_SIZE];
	uint8_t out[US144_MIDI_PAYLOAD_SIZE];

	us144_midi_pack(payload, 3, pkt);
	expect_int("midi trailer", pkt[8], US144_MIDI_TRAILER);
	expect_size("midi unpack", us144_midi_unpack(pkt, out), 3);
	expect_int("midi byte0", out[0], 0x90);
	expect_int("midi pad pack", pkt[3], US144_MIDI_PAD_BYTE);

	us144_midi_pack(NULL, 0, pkt);
	expect_int("midi empty pad", pkt[0], US144_MIDI_PAD_BYTE);
	expect_size("midi empty unpack", us144_midi_unpack(pkt, out), 0);
}

static uint8_t parsed[2048];
static size_t parsed_n;
static void save_midi(void *ctx, const uint8_t *bytes, size_t n)
{
    (void)ctx;
    if (parsed_n + n <= sizeof(parsed)) { memcpy(parsed + parsed_n, bytes, n); parsed_n += n; }
}
static void test_midi_stream(void)
{
    us144_midi_parser parser = {0};
    const uint8_t input[] = {0x90,60,0xf8,100,61,0,0xc0,12,13,0xf1,2,3,0xf0,0x7d,1,2,0xf7};
    const uint8_t want[] = {0xf8,0x90,60,100,0x90,61,0,0xc0,12,0xc0,13,0xf1,2,0xf0,0x7d,1,2,0xf7};
    parsed_n = 0;
    for (size_t i=0;i<sizeof(input);i++) us144_midi_parse(&parser,input+i,1,save_midi,NULL);
    expect_size("MIDI split/running/realtime size",parsed_n,sizeof(want));
    expect_int("MIDI split/running/realtime bytes",memcmp(parsed,want,sizeof(want)),0);
    uint8_t sysex[600]; memset(sysex, 1, sizeof(sysex)); sysex[0]=0xf0; sysex[599]=0xf7;
    parsed_n=0; memset(&parser,0,sizeof(parser));
    us144_midi_parse(&parser,sysex,sizeof(sysex),save_midi,NULL);
    expect_size("MIDI long SysEx size",parsed_n,sizeof(sysex));
    expect_int("MIDI long SysEx data",memcmp(parsed,sysex,sizeof(sysex)),0);
    us144_midi_queue q = {0}; uint8_t src[4096], dst[4096];
    for (size_t i=0;i<sizeof(src);i++) src[i]=(uint8_t)i;
    q.read=q.write=4090;
    expect_int("MIDI queue enqueue wrapped",us144_midi_queue_write(&q,src,sizeof(src)),1);
    expect_int("MIDI queue refuses overflow",us144_midi_queue_write(&q,src,1),0);
    expect_size("MIDI queue reads full",us144_midi_queue_read(&q,dst,sizeof(dst)),sizeof(dst));
    expect_int("MIDI queue preserves bytes",memcmp(src,dst,sizeof(src)),0);
    expect_size("MIDI queue empty",us144_midi_queue_read(&q,dst,1),0);
}
static void test_us122_packets(void)
{
    us122_packet_clock clock = {0};
    expect_uint("US122 startup clock",us122_clock_next(&clock,48000),36);
    for (unsigned i=0;i<4000;i++) {
        unsigned bytes = i % 7 == 0 ? 42 : 36;
        us122_clock_observe(&clock,bytes);
        expect_uint("US122 follows capture clock",us122_clock_next(&clock,48000),bytes);
    }
    us122_clock_observe(&clock,0); us122_clock_observe(&clock,79); us122_clock_observe(&clock,35);
    expect_uint("US122 ignores malformed feedback",us122_clock_next(&clock,48000),36);

    const unsigned rates[] = {44100,48000,88200,96000};
    for (unsigned r=0;r<4;r++) {
        unsigned phase=0,total=0;
        for (unsigned i=0;i<8000;i++) {
            unsigned bytes=us122_packet_bytes(rates[r],&phase);
            if (bytes > US122_MAX_PACKET_SIZE || bytes % 6) failures++;
            total += bytes;
        }
        expect_uint("US122 one-second wire length",total,rates[r]*6);
        expect_uint("US122 packet phase",phase,0);
    }
}

static void test_ghost(void)
{
	us144_stream_state s;

	us144_stream_state_init(&s);
	expect_int("ghost refs0", s.stream_refs, 0);
	expect_int("ghost silence init", us144_should_send_silence(&s), 0);
	expect_int("ghost urbs0", us144_should_run_out_urbs(&s), 0);

	us144_stream_acquire(&s);
	expect_int("ghost refs1", s.stream_refs, 1);
	expect_int("ghost running", s.ghost_running, 1);
	expect_int("ghost urbs1", us144_should_run_out_urbs(&s), 1);
	expect_int("ghost silence acquire", us144_should_send_silence(&s), 1);

	us144_stream_set_playback_active(&s, 1);
	expect_int("ghost no silence pb", us144_should_send_silence(&s), 0);
	expect_int("ghost no ghost pb", s.ghost_running, 0);

	us144_stream_set_playback_active(&s, 0);
	expect_int("ghost silence rel pb", us144_should_send_silence(&s), 1);

	us144_stream_release(&s);
	expect_int("ghost refs end", s.stream_refs, 0);
	expect_int("ghost stopped", s.ghost_running, 0);
}

static void test_pll(void)
{
	us144_pll pll;
	const uint8_t fb[3] = { 48, 48, 48 };
	unsigned int i;

	us144_pll_reset(&pll, 48000);
	expect_uint("pll freq reset", pll.freq_q16, (48000u << 16) / 8000u);
	expect_int("pll not synced", pll.synced, 0);

	for (i = 0; i < 4; i++)
		us144_pll_on_feedback(&pll, fb, 3);
	expect_int("pll still skip", pll.synced, 0);

	us144_pll_on_feedback(&pll, fb, 3);
	expect_int("pll synced", pll.synced, 1);
	expect_uint("pll freq fb", pll.freq_q16, (144u << 16) / 24u);

	expect_uint("pll packet frames", us144_pll_next_packet_frames(&pll), 6u);
}

static void test_rates(void)
{
	expect_int("rate 44100", us144_rate_is_supported(44100), 1);
	expect_int("rate 48000", us144_rate_is_supported(48000), 1);
	expect_int("rate 88200", us144_rate_is_supported(88200), 1);
	expect_int("rate 96000", us144_rate_is_supported(96000), 1);
	expect_int("rate bad", us144_rate_is_supported(32000), 0);
}

typedef struct mock_ctrl_ctx {
	int count;
	uint8_t last_payload[3];
} mock_ctrl_ctx;

static int mock_ctrl(void *ctx, uint8_t bm_request_type, uint8_t b_request,
		      uint16_t w_value, uint16_t w_index, uint8_t *data,
		      uint16_t w_length)
{
	mock_ctrl_ctx *m = (mock_ctrl_ctx *)ctx;
	(void)bm_request_type;
	(void)b_request;
	(void)w_value;
	(void)w_index;
	m->count++;
	if (data && w_length >= 3)
		memcpy(m->last_payload, data, 3);
	return 0;
}

static void test_sample_rate_mock(void)
{
	mock_ctrl_ctx m = { 0 };
	int err;

	err = us144_configure_rate(mock_ctrl, &m, 48000);
	expect_int("configure err", err, 0);
	expect_int("configure transfers", m.count, 9);
	expect_int("payload b0", m.last_payload[0], 0x80);
	expect_int("payload b1", m.last_payload[1], 0xbb);
	expect_int("payload b2", m.last_payload[2], 0x00);

	m.count = 0;
	err = us144_configure_rate(mock_ctrl, &m, 44100);
	expect_int("configure 44100", err, 0);
	expect_int("44100 transfers", m.count, 9);
	expect_int("44100 payload", m.last_payload[0], 0x44);

	err = us144_configure_rate(mock_ctrl, &m, 12345);
	expect_int("configure bad", err, -22);
}

static void test_decode(void)
{
	uint8_t frame[US144_CAPTURE_BYTES_PER_FRAME];
	int32_t out[US144_NUM_CHANNELS];

	memset(frame, 0, sizeof(frame));
	us144_decode_capture_frames(frame, 1, out);
	expect_int("decode ch0", out[0], 0);
	expect_int("decode ch3", out[3], 0);
}

static void test_format_convert(void)
{
	int32_t s32[4] = { 2147483647, -2147483648, 0, 536870912 };
	float f32[4];
	uint8_t s24[US144_PLAYBACK_FRAME_SIZE];

	us144_s32_to_f32(s32, f32, 4);
	expect_near("s32 max", f32[0], 1.0, 0.01);
	expect_near("s32 min", f32[1], -1.0, 0.01);
	expect_near("s32 zero", f32[2], 0.0, 1e-6);
	expect_near("s32 quarter", f32[3], 0.25, 0.01);

	memset(f32, 0, sizeof(f32));
	f32[0] = 1.0f;
	f32[1] = -1.0f;
	us144_f32_to_s24_3le_4ch(f32, s24, 1);
	expect_int("s24 lo", s24[0], (int)(8388607 & 0xff));
	expect_int("s24 hi sign", (s24[2 + 3] & 0x80) != 0, 1);
}

static void test_shm_rings(void)
{
	uint8_t *mem;
	us144_shm_header *hdr;
	float pb_src[US144_SHM_CHANNELS] = { 0.25f, 0.5f, -0.25f, 0.75f };
	float pb_dst[US144_SHM_CHANNELS];
	float cap_dst[US144_SHM_CHANNELS * 4];
	uint64_t cursor;

	mem = (uint8_t *)calloc(1, US144_SHM_TOTAL_SIZE);
	if (!mem) {
		fprintf(stderr, "FAIL shm alloc\n");
		failures++;
		return;
	}
	hdr = (us144_shm_header *)mem;
	hdr->magic = US144_SHM_MAGIC;
	hdr->version = US144_SHM_VERSION;
	hdr->channels_in = US144_SHM_CHANNELS;
	hdr->channels_out = US144_SHM_CHANNELS;
	hdr->sample_rate = 48000;
	hdr->latency_frames = 256;
	hdr->flags = US144_SHM_FLAG_PRESENT | US144_SHM_FLAG_RUNNING;

	expect_int("shm ok", us144_shm_header_ok(hdr), 1);

	hdr->playback_active = 1;
	hdr->playback_write_frames = 2;
	us144_ring_write_playback(hdr, 0, pb_src, 1);
	us144_ring_write_playback(hdr, 1, pb_src, 1);
	expect_uint("pb read", us144_ring_read_playback(hdr, 0, pb_dst, 1), 1u);
	expect_near("pb sample", pb_dst[0], 0.25, 0.001);

	hdr->capture_write_frames = 4;
	{
		float *cap = us144_shm_capture_ring(hdr);
		cap[0] = 1.0f;
		cap[US144_SHM_CHANNELS] = 2.0f;
	}
	expect_uint("cap read", us144_ring_read_capture(hdr, 0, cap_dst, 2), 2u);
	expect_near("cap s0", cap_dst[0], 1.0, 0.001);

	hdr->capture_write_frames = 512;
	cursor = us144_ring_capture_read_cursor(hdr, 0);
	expect_uint("cursor init", (unsigned int)cursor, 512u - 256u);
    expect_uint("capture cursor never repeats samples", (unsigned)us144_ring_capture_read_cursor(hdr,300),300);
    expect_uint("capture cursor recovers restart", (unsigned)us144_ring_capture_read_cursor(hdr,1000),256);

	expect_int("device live", us144_shm_device_live(hdr, 0, hdr->capture_write_frames), 1);
	hdr->flags &= ~US144_SHM_FLAG_RUNNING;
	expect_int("device dead", us144_shm_device_live(hdr, 0, hdr->capture_write_frames), 0);

	free(mem);
}

static void test_hal_clock(void)
{
    expect_near("Apple Silicon clock conversion", us144_clock_ticks_per_frame(125,3,48000), 500.0, 0.000001);
    expect_near("Intel clock conversion", us144_clock_ticks_per_frame(1,1,48000), 1e9/48000, 0.000001);
    /* A 100 ppm USB clock with alternating 8 ms completion jitter must not
     * make HAL timestamps jump, while its long-term drift is still followed. */
    uint64_t host = 1000000000, start = host;
    double period = 16384.0 * 1e9 / 48000.0;
    for (unsigned i = 1; i <= 3000; i++) {
        uint64_t observed = start + (uint64_t)(i * period * 1.0001) + (i % 2 ? 8000000 : 0);
        uint64_t next = us144_clock_next_host(host, 16384, 1e9 / 48000.0, observed);
        expect_int("HAL clock monotonic", next > host, 1);
        expect_int("HAL clock rejects USB batch jitter", fabs((double)(next-host)-period) <= period*0.000201, 1);
        host = next;
    }
    expect_int("HAL clock follows hardware drift", fabs((double)(host-start)-3000*period*1.0001) < 10000000, 1);
}

int main(void)
{
	test_hal_clock();
	test_midi();
    test_midi_stream();
    test_us122_packets();
	test_ghost();
	test_pll();
	test_rates();
	test_sample_rate_mock();
	test_decode();
	test_format_convert();
	test_shm_rings();

	if (failures) {
		fprintf(stderr, "RESULT: FAIL (%d)\n", failures);
		return 1;
	}
	printf("RESULT: PASS\n");
	return 0;
}
