// SPDX-License-Identifier: GPL-2.0-only
#include "usb_engine_internal.h"
#include "us144/midi_framing.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static uint64_t midi_now_ns(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ULL + t.tv_nsec;
}

unsigned us144_midi_usb_wait_us(struct us144_usb_engine *e)
{
    if (!e->shm || !e->out_running || e->device_gone) return 20000;
    uint64_t deadline = e->midi_tx_deadline_ns;
    if (!e->midi_running) {
        if (e->midi_in_pending) return 20000;
        deadline = e->midi_retry_at_ns;
    } else if (e->midi_out_pending ||
        us144_shm_load_u64(&e->shm->midi_output.read) == us144_shm_load_u64(&e->shm->midi_output.write))
        return 20000;
    uint64_t now = midi_now_ns();
    if (now >= deadline) return 0;
    uint64_t us = (deadline - now + 999) / 1000;
    return us < 20000 ? (unsigned)us : 20000;
}

static void midi_cancel_input(struct us144_usb_engine *e)
{
    for (unsigned i = 0; i < US144_MIDI_IN_TRANSFERS; i++) {
        if (!(e->midi_in_pending & (1u << i))) continue;
        int err = libusb_cancel_transfer(e->midi_in[i]);
#ifdef __APPLE__
        /* Darwin AbortPipe cancels every request on this endpoint. */
        if (!err) break;
#else
        (void)err;
#endif
    }
}

static void midi_recover_input(struct us144_usb_engine *e, int clear_halt)
{
    e->midi_running = 0;
    e->midi_recovering = 1;
    e->midi_in_clear_halt |= clear_halt;
    e->midi_retry_at_ns = midi_now_ns() + 20000000ULL;
    /* A recoverable read pause is still the same MIDI byte stream. Keep the
     * bridge's parser and output queue alive; stop/disconnect ends the stream. */
    if (e->shm && e->device_gone) us144_shm_store_u32(&e->shm->midi_ready, 0);
    /* Cancellation is asynchronous. Do not reset/free/reuse the pool until
     * every pending callback has run, including already-completed requests. */
    midi_cancel_input(e);
}

static int midi_submit_input(struct us144_usb_engine *e, unsigned i)
{
    int err = libusb_submit_transfer(e->midi_in[i]);
    if (!err) {
        e->midi_in_pending |= 1u << i;
        us144_eng_xfer_in(e);
    } else {
        /* A host transaction error can make a repost report PIPE before its
         * error callback arrives. Abort/drain first without resetting device
         * data toggles; clear a halt if the next submission still reports PIPE. */
        int clear_halt = err == LIBUSB_ERROR_PIPE && e->midi_last_error == LIBUSB_ERROR_PIPE;
        if (err != e->midi_last_error)
            fprintf(stderr, "MIDI input submit: %s\n", libusb_error_name(err));
        e->midi_last_error = err;
        if (err == LIBUSB_ERROR_NO_DEVICE) e->device_gone = 1;
        midi_recover_input(e, clear_halt);
    }
    return err;
}

static void midi_input(struct libusb_transfer *x)
{
    struct us144_usb_engine *e = x->user_data;
    unsigned slot;
    for (slot = 0; slot < US144_MIDI_IN_TRANSFERS; slot++) if (e->midi_in[slot] == x) break;
    if (slot == US144_MIDI_IN_TRANSFERS) return;
    us144_eng_xfer_out(e);
    e->midi_in_pending &= ~(1u << slot);
    if (x->status == LIBUSB_TRANSFER_NO_DEVICE) {
        e->device_gone = 1;
        midi_recover_input(e, 0);
    }
    if ((!e->midi_running && !e->midi_recovering) || e->device_gone) return;
    e->midi_in_completed |= 1u << slot;

    /* Retire and repost reads in submission order even if the OS dispatches
     * completions out of order. Other reads stay queued while we process one. */
    while (e->midi_in_completed & (1u << e->midi_in_next)) {
        slot = e->midi_in_next;
        x = e->midi_in[slot];
        e->midi_in_completed &= ~(1u << slot);
        e->midi_in_next = (slot + 1) % US144_MIDI_IN_TRANSFERS;
        if (e->midi_running && x->status != LIBUSB_TRANSFER_COMPLETED && x->status != LIBUSB_TRANSFER_TIMED_OUT) {
            fprintf(stderr, "MIDI input status=%d actual_length=%d pending=0x%x completed=0x%x at=%.6f; draining before recovery\n",
                    x->status, x->actual_length, e->midi_in_pending, e->midi_in_completed, midi_now_ns() / 1e9);
            /* Darwin AbortPipe clears a controller halt without resetting the
             * data toggle. A generic transaction error is not a device STALL. */
            midi_recover_input(e, x->status == LIBUSB_TRANSFER_STALL);
        }
        /* Recovery drains in submission order too. Completed reads behind an
         * error and partial timeout/cancellation payloads still belong to this
         * stream. Explicit stop/rate change discards the old stream instead. */
        if (x->status != LIBUSB_TRANSFER_COMPLETED && x->status != LIBUSB_TRANSFER_TIMED_OUT &&
            x->status != LIBUSB_TRANSFER_CANCELLED) continue;
        if (x->actual_length % US144_MIDI_PACKET_SIZE)
            fprintf(stderr, "MIDI input malformed length=%d status=%d\n", x->actual_length, x->status);
        for (int i = 0; e->shm && i + US144_MIDI_PACKET_SIZE <= x->actual_length; i += US144_MIDI_PACKET_SIZE) {
            uint8_t data[US144_MIDI_PAYLOAD_SIZE];
            size_t n = us144_midi_unpack(x->buffer + i, data);
            us144_shm_add_u64(&e->shm->midi_rx_packets, 1);
            if (n) {
                us144_shm_add_u64(&e->shm->midi_rx_bytes, n);
                us144_midi_queue_write(&e->shm->midi_input, data, n);
            }
        }
        if (e->midi_running) midi_submit_input(e, slot);
    }
}
static void midi_output(struct libusb_transfer *x)
{
    struct us144_usb_engine *e = x->user_data;
    us144_eng_xfer_out(e); e->midi_out_pending = 0;
    if (x->status == LIBUSB_TRANSFER_NO_DEVICE) e->device_gone = 1;
    if (x->status == LIBUSB_TRANSFER_COMPLETED && e->shm) {
        us144_shm_add_u64(&e->shm->midi_tx_bytes, e->midi_out_count);
    } else if (e->midi_running && x->status != LIBUSB_TRANSFER_CANCELLED) {
        fprintf(stderr, "MIDI output transfer status=%d\n", x->status);
        if (e->shm) us144_shm_add_u64(&e->shm->midi_output.dropped, e->midi_out_count);
    }
    /* The main service loop handles pacing/recovery after event dispatch.
     * In particular, never perform a synchronous clear_halt from a callback. */
}
int us144_midi_usb_init(struct us144_usb_engine *e)
{
    for (unsigned i = 0; i < US144_MIDI_IN_TRANSFERS; i++) {
        e->midi_in[i] = libusb_alloc_transfer(0);
        if (!e->midi_in[i]) return -ENOMEM;
        libusb_fill_bulk_transfer(e->midi_in[i], e->dev, 0x83, e->midi_in_buf[i],
                                 sizeof(e->midi_in_buf[i]), midi_input, e, 0);
    }
    e->midi_out = libusb_alloc_transfer(0);
    if (!e->midi_out) return -ENOMEM;
    libusb_fill_bulk_transfer(e->midi_out, e->dev, 0x04, e->midi_out_buf,
                             US144_MIDI_PACKET_SIZE, midi_output, e, 1000);
    return 0;
}
void us144_midi_usb_service(struct us144_usb_engine *e)
{
    if (!e->shm || !e->out_running || e->device_gone) return;
    if (!e->midi_running) {
        if (e->midi_in_pending || midi_now_ns() < e->midi_retry_at_ns) return;
        if (e->midi_in_clear_halt) {
            int err = libusb_clear_halt(e->dev, 0x83);
            if (err < 0) {
                if (err != e->midi_last_error)
                    fprintf(stderr, "MIDI input clear halt: %s\n", libusb_error_name(err));
                e->midi_last_error = err;
                if (err == LIBUSB_ERROR_NO_DEVICE) e->device_gone = 1;
                e->midi_retry_at_ns = midi_now_ns() + 20000000ULL;
                return;
            }
            e->midi_in_clear_halt = 0;
            fprintf(stderr, "MIDI: recovered halted input endpoint\n");
        }
        e->midi_in_next = e->midi_in_completed = 0;
        e->midi_recovering = 0;
        e->midi_running = 1;
        for (unsigned i = 0; i < US144_MIDI_IN_TRANSFERS; i++)
            if (midi_submit_input(e, i) < 0) return;
        e->midi_last_error = 0;
        us144_shm_store_u32(&e->shm->midi_ready, 1);
        fprintf(stderr, "MIDI: USB input/output ready\n");
    }
    if (!e->midi_out_pending) {
        if (midi_now_ns() < e->midi_tx_deadline_ns) return;
        uint8_t data[8];
        /* US-122L protocol: high-speed OUT accepts one MIDI byte per transfer. */
        size_t n = us144_midi_queue_read(&e->shm->midi_output, data,
                                       e->model == US144_ENGINE_US122 ? 1 : 8);
        if (!n) return;
        if (e->model == US144_ENGINE_US122) {
            memset(e->midi_out_buf, 0xfd, sizeof(e->midi_out_buf));
            memcpy(e->midi_out_buf, data, n);
        } else us144_midi_pack(data, n, e->midi_out_buf);
        e->midi_out_count = (unsigned)n;
        if (libusb_submit_transfer(e->midi_out) == 0) {
            e->midi_out_pending = 1; us144_eng_xfer_in(e);
            /* Bound USB output to DIN's 31,250 baud, ten bits per byte. */
            e->midi_tx_deadline_ns = midi_now_ns() + n * 320000ULL;
        } else us144_shm_add_u64(&e->shm->midi_output.dropped, n);
    }
}
void us144_midi_usb_stop(struct us144_usb_engine *e)
{
    e->midi_running = 0;
    e->midi_recovering = 0;
    if (e->shm) us144_shm_store_u32(&e->shm->midi_ready, 0);
    midi_cancel_input(e);
    if (e->midi_out_pending) libusb_cancel_transfer(e->midi_out);
}
void us144_midi_usb_free(struct us144_usb_engine *e)
{
    for (unsigned i = 0; i < US144_MIDI_IN_TRANSFERS; i++) {
        if (e->midi_in[i]) libusb_free_transfer(e->midi_in[i]);
        e->midi_in[i] = NULL;
    }
    if (e->midi_out) libusb_free_transfer(e->midi_out);
    e->midi_out = NULL;
}
