// SPDX-License-Identifier: GPL-2.0-only
/* Run the production USB MIDI callbacks against a delayed-completion USB host.
 * No device, CoreMIDI server, shared-memory segment, or installed service is used. */
#include "usb_engine_internal.h"
#include "us144/midi_framing.h"
#include "us144/midi_stream.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(test, condition) do { if (!(condition)) { \
    fprintf(stderr, "FAIL %s: %s\n", test, #condition); failures++; } } while (0)

typedef struct fake_transfer {
    struct libusb_transfer *x;
    unsigned order;
    int pending, completed;
} fake_transfer;
static fake_transfer transfers[32];
static unsigned serial, lost_packets, clears, callback_depth;
static int fail_submit_after = -1, fail_alloc_after = -1, pipe_halted;

static fake_transfer *lookup(struct libusb_transfer *x)
{
    for (unsigned i = 0; i < 32; i++) if (transfers[i].x == x) return &transfers[i];
    abort();
}
struct libusb_transfer *LIBUSB_CALL libusb_alloc_transfer(int packets)
{
    (void)packets;
    if (fail_alloc_after == 0) return NULL;
    if (fail_alloc_after > 0) fail_alloc_after--;
    for (unsigned i = 0; i < 32; i++) if (!transfers[i].x) {
        transfers[i].x = calloc(1, sizeof(struct libusb_transfer));
        return transfers[i].x;
    }
    abort();
}
void LIBUSB_CALL libusb_free_transfer(struct libusb_transfer *x)
{
    if (!x) return;
    fake_transfer *t = lookup(x);
    CHECK("free waits for cancellation callbacks", !t->pending && !t->completed);
    free(x); memset(t, 0, sizeof(*t));
}
int LIBUSB_CALL libusb_submit_transfer(struct libusb_transfer *x)
{
    fake_transfer *t = lookup(x);
    CHECK("transfer is never submitted twice", !t->pending && !t->completed);
    if (x->endpoint == 0x83 && (pipe_halted || fail_submit_after == 0)) {
        fail_submit_after = -1; pipe_halted = 1; return LIBUSB_ERROR_PIPE;
    }
    if (fail_submit_after > 0 && x->endpoint == 0x83) fail_submit_after--;
    t->pending = 1; t->order = ++serial; x->actual_length = 0;
    return 0;
}
int LIBUSB_CALL libusb_cancel_transfer(struct libusb_transfer *x)
{
    fake_transfer *t = lookup(x);
    if (!t->pending) return LIBUSB_ERROR_NOT_FOUND;
    for (unsigned i = 0; i < 32; i++) {
        fake_transfer *p = &transfers[i];
        if (!p->pending) continue;
#ifdef __APPLE__
        if (p->x->endpoint != x->endpoint) continue;
#else
        if (p != t) continue;
#endif
        p->pending = 0; p->completed = 1; p->x->actual_length = 0;
        p->x->status = LIBUSB_TRANSFER_CANCELLED;
    }
    return 0;
}
int LIBUSB_CALL libusb_clear_halt(libusb_device_handle *dev, unsigned char endpoint)
{
    (void)dev;
    CHECK("pipe recovery stays outside callbacks", callback_depth == 0);
    for (unsigned i = 0; i < 32; i++) if (transfers[i].x && transfers[i].x->endpoint == endpoint)
        CHECK("pipe recovery drains every queued read", !transfers[i].pending && !transfers[i].completed);
    pipe_halted = 0; clears++; return 0;
}
const char *LIBUSB_CALL libusb_error_name(int error)
{
    (void)error; return "injected USB error";
}
static fake_transfer *oldest(unsigned endpoint)
{
    fake_transfer *oldest = NULL;
    for (unsigned i = 0; i < 32; i++) {
        fake_transfer *t = &transfers[i];
        if (t->pending && t->x->endpoint == endpoint && (!oldest || t->order < oldest->order)) oldest = t;
    }
    return oldest;
}
static void dispatch(fake_transfer *t)
{
    t->completed = 0; callback_depth++;
    t->x->callback(t->x);
    callback_depth--;
}
static void dispatch_all(void)
{
    /* Deliberately deliver callbacks in reverse order. USB packet order is
     * defined by posted reads, not by when the host dispatches completions. */
    for (int i = 31; i >= 0; i--) if (transfers[i].completed) dispatch(&transfers[i]);
}
static void arrive(const uint8_t *data, size_t n, enum libusb_transfer_status status)
{
    fake_transfer *t = oldest(0x83);
    if (!t) { lost_packets++; return; }
    us144_midi_pack(data, n, t->x->buffer);
    t->x->actual_length = US144_MIDI_PACKET_SIZE;
    t->x->status = status;
    t->pending = 0; t->completed = 1;
}
static struct us144_usb_engine *setup(void)
{
    memset(transfers, 0, sizeof(transfers));
    serial = lost_packets = clears = callback_depth = 0;
    fail_submit_after = fail_alloc_after = -1; pipe_halted = 0;
    struct us144_usb_engine *e = calloc(1, sizeof(*e));
    e->model = US144_ENGINE_US122;
    e->shm = calloc(1, US144_SHM_TOTAL_SIZE);
    e->shm->magic = US144_SHM_MAGIC; e->shm->version = US144_SHM_VERSION;
    e->out_running = 1;
    CHECK("MIDI init", us144_midi_usb_init(e) == 0);
    return e;
}
static void teardown(struct us144_usb_engine *e)
{
    us144_midi_usb_stop(e); dispatch_all();
    CHECK("stop drains all transfers", us144_eng_xfers_inflight(e) == 0);
    CHECK("stop clears ready", e->shm->midi_ready == 0);
    us144_midi_usb_free(e);
    free(e->shm); free(e);
}
typedef struct { uint8_t bytes[12000]; size_t size; } result;
static void save(void *ctx, const uint8_t *data, size_t n)
{
    result *r = ctx;
    if (r->size + n > sizeof(r->bytes)) abort();
    memcpy(r->bytes + r->size, data, n); r->size += n;
}
static void test_delayed_sysex(void)
{
    struct us144_usb_engine *e = setup();
    us144_midi_usb_service(e);
    uint8_t sent[6000]; result got = {0}; us144_midi_parser parser = {0};
    for (size_t i = 0; i < sizeof(sent); i++) sent[i] = (uint8_t)(i % 128);
    sent[0] = 0xf0; sent[1] = 0x7d; sent[sizeof(sent)-1] = 0xf7;
    for (size_t i = 0; i < sizeof(sent); i += 8) {
        /* Eight DIN bytes arrive during 2.56 ms without an event callback.
         * A single posted read drops seven; the pipelined reader keeps them. */
        for (unsigned j = 0; j < 8; j++) arrive(sent+i+j, 1, LIBUSB_TRANSFER_COMPLETED);
        dispatch_all();
        uint8_t data[64]; size_t n = us144_midi_queue_read(&e->shm->midi_input, data, sizeof(data));
        us144_midi_parse(&parser, data, n, save, &got);
    }
    CHECK("delayed SysEx retains every USB packet", lost_packets == 0);
    CHECK("delayed SysEx preserves exact byte order", got.size == sizeof(sent) && !memcmp(sent, got.bytes, sizeof(sent)));
    CHECK("delayed SysEx has no shared queue overflow", e->shm->midi_input.dropped == 0);
    teardown(e);
}
static void test_timeout_payload(void)
{
    struct us144_usb_engine *e = setup(); us144_midi_usb_service(e);
    const uint8_t sent[] = {0xf0, 0x7d, 1, 2, 3, 0xf7}; uint8_t got[8];
    arrive(sent, sizeof(sent), LIBUSB_TRANSFER_TIMED_OUT); dispatch_all();
    size_t n = us144_midi_queue_read(&e->shm->midi_input, got, sizeof(got));
    CHECK("timeout preserves transferred SysEx bytes", n == sizeof(sent) && !memcmp(sent, got, n));
    teardown(e);
}

static void test_recovery(int at_start)
{
    struct us144_usb_engine *e = setup();
    if (at_start) fail_submit_after = 3;
    us144_midi_usb_service(e);
    if (!at_start) {
        arrive(NULL, 0, LIBUSB_TRANSFER_STALL);
        fake_transfer *t = NULL;
        for (unsigned i = 0; i < 32; i++) if (transfers[i].completed) { t = &transfers[i]; break; }
        if (!t) abort();
        pipe_halted = 1; dispatch(t);
    }
    e->midi_retry_at_ns = 0; /* Advance the fake recovery deadline without sleeping. */
    us144_midi_usb_service(e);
    CHECK("recovery waits for pending callbacks", clears == 0 && !e->midi_running);
    dispatch_all();
    CHECK("recovery accounts for all cancelled reads", us144_eng_xfers_inflight(e) == 0);
    us144_midi_usb_service(e);
    if (at_start) { /* A persistent PIPE requires a halt clear on the retry. */
        e->midi_retry_at_ns = 0; us144_midi_usb_service(e);
    }
    CHECK("recovery resets halted pipe once", clears == 1 && e->shm->midi_ready == 1);
    const uint8_t sent[] = {0x90, 60, 100}; uint8_t got[8];
    arrive(sent, sizeof(sent), LIBUSB_TRANSFER_COMPLETED); dispatch_all();
    size_t n = us144_midi_queue_read(&e->shm->midi_input, got, sizeof(got));
    CHECK("recovered input delivers bytes once", n == sizeof(sent) && !memcmp(sent, got, n));
    teardown(e);
}

static void test_resubmit_failure(void)
{
    struct us144_usb_engine *e = setup(); us144_midi_usb_service(e);
    const uint8_t sent[] = {0x90, 60, 100}; uint8_t got[8];
    arrive(sent, sizeof(sent), LIBUSB_TRANSFER_COMPLETED);
    fail_submit_after = 0; dispatch_all();
    CHECK("failed repost preserves the bridge stream", e->shm->midi_ready == 1 && !e->midi_running);
    size_t n = us144_midi_queue_read(&e->shm->midi_input, got, sizeof(got));
    CHECK("failed repost preserves completed bytes", n == sizeof(sent) && !memcmp(sent, got, n));
    dispatch_all(); e->midi_retry_at_ns = 0; us144_midi_usb_service(e);
    e->midi_retry_at_ns = 0; us144_midi_usb_service(e);
    CHECK("failed repost recovers the whole pool", e->shm->midi_ready == 1 && clears == 1);
    teardown(e);
}

static void test_recovery_completed_payload(void)
{
    struct us144_usb_engine *e = setup(); us144_midi_usb_service(e);
    const uint8_t sent[] = {0x90, 60, 100}; uint8_t got[8];
    /* The host has finished later reads before dispatching the failing read.
     * Recovery must drain their callbacks without throwing away their bytes. */
    arrive(NULL, 0, LIBUSB_TRANSFER_STALL);
    for (unsigned i = 0; i < sizeof(sent); i++)
        arrive(sent + i, 1, LIBUSB_TRANSFER_COMPLETED);
    pipe_halted = 1;
    dispatch_all(); dispatch_all();
    e->midi_retry_at_ns = 0; us144_midi_usb_service(e);
    size_t n = us144_midi_queue_read(&e->shm->midi_input, got, sizeof(got));
    CHECK("recovery preserves already completed reads in order", n == sizeof(sent) && !memcmp(sent, got, n));
    CHECK("recovery rearms after completed and cancelled reads", e->shm->midi_ready == 1 && clears == 1);
    teardown(e);
}

static void test_transaction_error_sysex(void)
{
    struct us144_usb_engine *e = setup(); us144_midi_usb_service(e);
    uint8_t sent[600]; result got = {0}; us144_midi_parser parser = {0};
    for (unsigned i = 0; i < sizeof(sent); i++) sent[i] = (uint8_t)(i % 128);
    sent[0] = 0xf0; sent[1] = 0x7d; sent[sizeof(sent)-1] = 0xf7;
    for (unsigned i = 0; i < sizeof(sent); i++) {
        if (i == 300) {
            arrive(NULL, 0, LIBUSB_TRANSFER_ERROR);
            arrive(sent + i++, 1, LIBUSB_TRANSFER_COMPLETED);
            /* An asynchronous cancellation may return a partial payload too. */
            arrive(sent + i, 1, LIBUSB_TRANSFER_CANCELLED);
            dispatch_all(); dispatch_all();
            CHECK("transaction recovery preserves parser readiness", e->shm->midi_ready == 1);
            e->midi_retry_at_ns = 0; us144_midi_usb_service(e);
            CHECK("transaction error does not reset device data toggle", clears == 0 && e->midi_running);
        } else {
            arrive(sent + i, 1, LIBUSB_TRANSFER_COMPLETED); dispatch_all();
        }
        uint8_t data[8]; size_t n = us144_midi_queue_read(&e->shm->midi_input, data, sizeof(data));
        us144_midi_parse(&parser, data, n, save, &got);
    }
    CHECK("SysEx survives transaction recovery byte for byte", got.size == sizeof(sent) && !memcmp(sent, got.bytes, sizeof(sent)));
    CHECK("recovery accounts for all received bytes", e->shm->midi_rx_bytes == sizeof(sent));
    teardown(e);
}

static void test_stop_restart(void)
{
    struct us144_usb_engine *e = setup(); us144_midi_usb_service(e);
    const uint8_t note[] = {0x90, 60, 100};
    us144_midi_queue_write(&e->shm->midi_output, note, sizeof(note));
    us144_midi_usb_service(e);
    CHECK("test has an active output", e->midi_out_pending);
    arrive(note, sizeof(note), LIBUSB_TRANSFER_COMPLETED);
    us144_midi_usb_stop(e);
    unsigned before = serial;
    us144_midi_usb_service(e);
    CHECK("restart waits for old read callbacks", serial == before);
    dispatch_all();
    CHECK("stop callbacks do not restart I/O", serial == before && us144_eng_xfers_inflight(e) == 0);
    /* A rate-change restart must not publish an old completed input. */
    CHECK("stopped input does not leak into next stream", e->shm->midi_input.write == 0);
    us144_shm_store_u64(&e->shm->midi_output.read, e->shm->midi_output.write);
    us144_midi_usb_service(e);
    CHECK("restart becomes ready", e->shm->midi_ready == 1);
    arrive(note, sizeof(note), LIBUSB_TRANSFER_COMPLETED); dispatch_all();
    uint8_t got[8]; size_t n = us144_midi_queue_read(&e->shm->midi_input, got, sizeof(got));
    CHECK("restart preserves fresh note", n == sizeof(note) && !memcmp(note, got, n));
    teardown(e);
}

static void test_disconnect(void)
{
    struct us144_usb_engine *e = setup(); us144_midi_usb_service(e);
    arrive(NULL, 0, LIBUSB_TRANSFER_NO_DEVICE); dispatch_all(); dispatch_all();
    unsigned before = serial;
    us144_midi_usb_service(e);
    CHECK("disconnect drains and prevents rearming", e->device_gone && !e->shm->midi_ready && serial == before);
    CHECK("disconnected event loop does not spin", us144_midi_usb_wait_us(e) > 0);
    teardown(e);
}

static void test_partial_allocation(void)
{
    for (int i = 0; i <= US144_MIDI_IN_TRANSFERS; i++) {
        struct us144_usb_engine *e = calloc(1, sizeof(*e));
        fail_alloc_after = i;
        CHECK("injected allocation failure", us144_midi_usb_init(e) < 0);
        us144_midi_usb_free(e); free(e);
        for (unsigned j = 0; j < 32; j++) CHECK("partial initialization frees all buffers", transfers[j].x == NULL);
    }
    fail_alloc_after = -1;
}
int main(void)
{
    test_delayed_sysex(); test_timeout_payload();
    test_recovery(1); test_recovery(0); test_resubmit_failure(); test_recovery_completed_payload();
    test_transaction_error_sysex();
    test_stop_restart(); test_disconnect(); test_partial_allocation();
    if (failures) return 1;
    puts("USB MIDI regression tests: PASS"); return 0;
}
