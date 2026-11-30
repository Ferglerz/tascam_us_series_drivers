# Architecture

## Goals

One implementation of TASCAM-specific USB audio behavior is shared between Linux (kernel ALSA) and macOS (user-space daemon + HAL plugin). OS-specific code handles enumeration, URB submission, and presentation to applications; `core/` holds rate tables, feedback PLL math, capture bit unpacking, and MIDI packet framing.

## Data paths

```mermaid
flowchart LR
  subgraph apps [Applications]
    DAW[DAW / ALSA client]
  end
  subgraph os [OS layer]
    ALSA[Linux snd-usb-us144mkii]
    HAL[macOS HAL plugin]
  end
  subgraph io [Device IO]
    USB[USB isochronous / bulk]
  end
  subgraph mac_daemon [macOS daemon]
    SHM[POSIX shm rings]
  end
  DAW --> ALSA
  DAW --> HAL
  ALSA --> USB
  HAL --> SHM
  SHM --> USB
```

### Playback (host-paced)

1. Device sends 3-byte feedback on endpoint `0x81` (first byte is frames per ms; `{48,48,48}` at 48 kHz).
2. `us144_pll_on_feedback` updates a Q16.16 frames-per-microframe estimate (with startup skip).
3. `us144_pll_next_packet_frames` decides how many frames to place in the next outbound isoch packet on `0x02`.
4. Samples are 4-channel 24-bit little-endian (`us144_f32_to_s24_3le_4ch` in host builds).

### Capture

Bulk packets on `0x86` carry 64-byte frames; `us144_decode_capture_frames` expands packed bits to 32-bit PCM for ALSA or float in the shm ring.

### MIDI

Bulk `0x83` / `0x04` use 9-byte wire packets (`us144_midi_pack` / `us144_midi_unpack`).

### Sample rate

`us144_configure_rate` issues nine control transfers: mode config, UAC SET_CUR on capture and playback endpoints, five vendor register writes, then stream start.

## macOS IPC

`us144_shm_header` (ABI v3), MIDI byte queues, plus two power-of-two float rings (`US144_SHM_RING_FRAMES`) live in a named shm segment (`/us144mkii_audio`). The daemon owns USB; the HAL plugin reads capture and writes playback through `us144_ring_*` helpers.

The HAL clock converts Mach ticks with floating-point arithmetic, including Apple
Silicon's fractional timebase. Timestamp intervals follow the USB capture counter
with bounded phase correction instead of copying completion-thread scheduling jitter.
The installed USB service sets interactive QoS before libusb initialization, then
applies a preemptible Mach time-constraint policy to the daemon service thread and
libusb's Darwin completion/run-loop thread. The policy uses an 8 ms period, 1 ms
computation budget and 4 ms deadline, converted to Mach ticks. Other threads are
not promoted; failure to configure both USB threads is reported in the daemon log.
Interactive QoS alone allowed callback pauses associated with lost MIDI bytes and
short audio gaps; see the hardware comparisons in TESTING.md.

## Portable HAL model

`platform/macos/plugin/hal_model.c` simulates PLL-driven capture advancement against shm for unit tests without hardware (`haltest`).

The macOS daemon asynchronously services MIDI bulk transfers alongside audio. A per-login
CoreMIDI bridge converts the received byte stream into complete messages (including
running status, real-time bytes and chunked SysEx) and publishes `Tascam US Series MIDI`.
Its virtual destination queues immediate outgoing MIDI for USB transmission. Input capture
is timestamped when the bridge publishes each completed message; this is not a hardware
timestamp. Future-timestamp scheduling of MIDI output is not implemented.
