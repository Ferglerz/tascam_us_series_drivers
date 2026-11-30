# Testing

## Host core tests

From repository root:

```bash
make test
```

This builds `build/test_core` from `core/tests/test_core.c` plus all `core/*.c` sources and `us144_ring.c`, then runs:

1. `./build/test_core` — MIDI pack/unpack, ghost stream state, feedback PLL with `{48,48,48}`, supported rates, mocked nine-transfer rate configure, capture decode, format convert, shm rings.
2. `make -C platform/macos/plugin haltest` — HAL model init/attach/poll/io/validate; prints `RESULT: PASS`.

Both steps must succeed for `make test` to pass.

## Individual targets

```bash
make core-tests && ./build/test_core
make -C platform/macos/plugin haltest
```

## Linux kernel module

On a machine with kernel headers:

```bash
make -C platform/linux
```

Functional validation requires the physical US-144 MKII and ALSA tools (`aplay`, `arecord`).

## CI

`.github/workflows/ci.yml` runs `make test`, builds the macOS daemon, runs its
hardware-independent `midi-test` target, and builds the plugin stub on Ubuntu.

## Adding tests

Place new host assertions in `core/tests/test_core.c`. Keep kernel-only paths out of host tests; mirror logic in `core/` rather than Linux wrappers when possible.

## US-122MKII regression and hardware checks

`make test` includes packet-length totals for all four sample rates, capture-clock tracking, MIDI framing and
stream parsing across USB boundaries, running status, real-time interleaving, long SysEx,
MIDI queue wrap/overflow, and a capture cursor regression preventing repeated samples.

Build the macOS tools with `make -C platform/macos/daemon`. On connected hardware:

```sh
./platform/macos/daemon/build/us144capture --seconds 30 --output capture.wav
./platform/macos/daemon/build/us144halcapture hal-capture.wav 10
./platform/macos/daemon/build/us144miditest
```

The last test requires a physical OUT-to-IN MIDI cable and the MIDI bridge running.
The CoreMIDI test lets its input subscription settle before sending; otherwise the
server can legitimately miss the first message while connecting the new client.
Repeat the capture test at 44100, 48000, 88200 and 96000 with `--rate`, then restore
48000. Repeat MIDI after rate changes and after a daemon restart. Do not infer success
from device enumeration, submitted transfers, or a historical `daemon ready` log alone.

### US-122MKII hardware results

On November 10, 2026, the installed macOS driver recorded five minutes of audio
at 48 kHz through Core Audio and direct USB simultaneously. The direct capture
reported zero ring overruns. During recording, all 400 physical MIDI loopbacks
matched byte for byte, including a different 600-byte SysEx message each round.
The longest run of silent stereo samples in either recording was one frame.

Follow-up tests changed the rate through Core Audio to 44.1, 88.2, 96 and back
to 48 kHz. Each rate passed a 20-second recording and 20 physical MIDI loopbacks.
The daemon used a 32 ms audio queue and real-time scheduling for both USB threads.
Earlier runs with ordinary scheduling showed audio gaps and lost MIDI bytes,
including with a larger 64 ms queue.

These measurements cover capture and MIDI on one US-122MKII. Analog playback
loopback, the US-144 models and Linux hardware remain unverified in this test series.
