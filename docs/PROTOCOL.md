# USB protocol summary

Constants and structures are in `core/include/us144/protocol.h`.

## Identity

| Field | Value |
|-------|--------|
| Vendor | `0x0644` (TEAC/TASCAM) |
| Product | `0x800f` (US-144), `0x8020` (US-144 MKII), `0x8021` (US-122 MKII) |

## US-144 / US-144 MKII

| Address | Direction | Type | Use |
|---------|-----------|------|-----|
| `0x02` | OUT | Iso async | Playback audio |
| `0x81` | IN | Iso async | Clock feedback |
| `0x86` | IN | Bulk | Capture audio |
| `0x83` | IN | Bulk | MIDI in |
| `0x04` | OUT | Bulk | MIDI out |

## US-122 MKII (`0x8021`)

Different stack (see [serifpersia/us144mkii `us122mkii` branch](https://github.com/serifpersia/us144mkii/tree/us122mkii)). macOS daemon: `usb_engine_us122.c`.

| Address | Direction | Type | Use |
|---------|-----------|------|-----|
| `0x02` | OUT | Iso | Playback (2 ch, 24-bit packed) |
| `0x81` | IN | Iso | Capture (2 ch) |

Interface **1** alternate **1**; initialization uses vendor request `0x49` with
values `0x11`, then `0x10`, and sample rate via UAC `SET_CUR` on endpoint `0x81`.
MIDI uses bulk endpoints `0x83` (IN) and `0x04` (OUT). The connected US-122MKII
requires **9-byte OUT transfers**, despite advertising a 512-byte endpoint maximum:
one MIDI byte followed by `0xFD` padding. IN transfers contain eight payload/padding
bytes plus a trailer. The physical DIN loopback test verifies this format.

The MIDI input backend keeps eight bulk reads posted. It consumes completions and
reposts buffers in submission order, preserving byte order even if callbacks are
dispatched differently. Timeout and cancellation completions retain valid received
bytes, including successful reads completed before or during recovery. Explicit
stop/disconnect discards the old stream. Recovery cancels and drains the input pool
before rearming; on Darwin one cancellation aborts the entire endpoint. Generic
transaction errors first retry without resetting the device's data toggle; a
reported STALL or persistent submission PIPE error triggers a halt clear outside
callbacks. Bridge readiness remains asserted during a recoverable pause, preserving
the SysEx parser and allowing outgoing messages to queue. See libusb's
[timeout/cancellation rules](https://libusb.sourceforge.io/api-1.0/group__libusb__asyncio.html)
and [halt recovery contract](https://libusb.sourceforge.io/api-1.0/group__libusb__dev.html).
The recovery change alone passed offline regressions and a 100-round physical
test but still lost bytes in extended runs, including on a direct Mac connection.
Subsequent timing traces found long USB callback pauses. With Mach time-constraint
scheduling on the two USB threads, the installed build passed 400 rounds during
five minutes of simultaneous audio capture without USB errors or the previous
multi-frame audio gaps (see TESTING.md).

Audio OUT packet lengths are `frames * 6` bytes (36 at 48 kHz), packed contiguously
in libusb buffers. Maximum endpoint size is a capacity, not the transmitted length.
After startup, OUT packet lengths follow the capture stream (implicit feedback),
preventing independent host/device clocks from drifting apart.
MIDI OUT is paced at 320 microseconds per byte (DIN wire rate). Pacing, queued
reads, ordered recovery and timely callback service are all needed; pacing alone
did not resolve the long-SysEx failures recorded in TESTING.md.
Four 64-packet transfers queue 32 ms; Darwin's libusb backend schedules transfers
at least four milliseconds ahead. Four one-millisecond transfers cannot sustain capture.

Sources: [Linux US-122 driver](https://github.com/torvalds/linux/blob/master/sound/usb/usx2y/us122l.c),
[Linux MIDI framing](https://github.com/torvalds/linux/blob/master/sound/usb/midi.c),
[libusb Darwin scheduling](https://github.com/libusb/libusb/blob/master/libusb/os/darwin_usb.c).

 HAL still exposes **4** Core Audio channels; channels 3–4 are unused on US-122.

## Sample rate control (US-144 family)

Sequence implemented in `us144_configure_rate`:

1. Vendor mode `US144_MODE_CONFIG` (`0x0010`)
2. Class SET_CUR sampling frequency on capture EP (`wIndex 0x86`), 3-byte payload
3. Class SET_CUR sampling frequency on playback EP (`wIndex 0x02`), same payload
4.–8. Vendor register writes: `0x0d04`, `0x0e00`, `0x0f00`, rate register (`0x1000`/`1002`/`1008`/`100a`), `0x110b` (each `wIndex 0x0101`)
9. Vendor mode `US144_MODE_STREAM_START` (`0x0030`)

Payload bytes (little-endian on wire):

| Rate (Hz) | Bytes |
|-----------|--------|
| 44100 | `44 ac 00` |
| 48000 | `80 bb 00` |
| 88200 | `88 58 01` |
| 96000 | `00 77 01` |

## Feedback PLL (host core)

- Feedback packet size: 3 bytes; sum of all three bytes encodes frames in a 3 ms window.
- At 48 kHz, nominal feedback first byte is `48` (`{48,48,48}` → sum 144 → 6 frames per microframe).
- Four feedback events are ignored after `us144_pll_reset` before filtering applies.

## Capture frame

64 bytes per frame (4 channels). See `us144_decode_capture_frames` and `US144_CAPTURE_BYTES_PER_FRAME`.

## MIDI wire format

9 bytes: up to 8 payload bytes, `0xFD` pad, `0xE0` trailer.

## Shared memory

See `platform/macos/shared/us144_shm.h`: magic `0x55313434`, version 2, 4 channels, 65536-frame rings. Version 2 adds `requested_sample_rate` (HAL → daemon rate retune) and documents atomic helpers for counters/flags.
