# macOS: US-122MKII audio and MIDI

For the US-122MKII, use inputs 1 and 2 for stereo recording and the DIN ports
for MIDI. See the [hardware test results](TESTING.md#us-122mkii-hardware-results)
for sample rates and MIDI loopback coverage.

## Install

```sh
brew install libusb pkg-config
./install-macos.sh
```

The installer builds and tests locally, then requests administrator authentication.
It installs the HAL bundle and USB LaunchDaemon, a per-login CoreMIDI bridge,
and reloads Core Audio (briefly interrupting system audio). Default sample rate: 48 kHz.

In your DAW select:

- **Audio device:** `TASCAM US-122MKII` (the HAL uses the connected model's name).
- **Audio inputs:** 1 = left, 2 = right/guitar. US-122MKII uses channels 1–2; the shared US-144 HAL also exposes unused channels 3–4.
- **MIDI input/output:** `Tascam US Series MIDI`

Input gain, guitar/line selection, phantom power and direct monitoring use the physical
controls on the interface. The HAL's volume/source controls do not control those knobs.

## Terminal recording and verification

```sh
./platform/macos/scripts/verify-install.sh
./platform/macos/daemon/build/shm_monitor --seconds 10
./platform/macos/daemon/build/us144capture --seconds 10 --output recording.wav
./platform/macos/daemon/build/us144halcapture coreaudio-recording.wav 10
```

`us144capture` records stereo 24-bit WAV directly from the USB daemon, reports per-channel
RMS/peak/nonzero samples, checks sustained sample rate, and fails on overruns or stalled
capture. `us144halcapture` records four-channel float WAV through the actual Core Audio
API and requires nonzero input. Its optional third argument requests a sample rate
through Core Audio, e.g. `us144halcapture take.wav 10 44100`. Both refuse to overwrite an existing recording.
A silent input alone does not prove USB failure; use the advancing frame count and
an intentional signal on the connected input.

Change rate through your DAW/Audio MIDI Setup. For a direct terminal transport test,
use `us144capture --rate 44100 --seconds 10`; supported rates are 44100, 48000,
88200 and 96000 Hz. Avoid changing rate externally during an active DAW recording.

For a physical MIDI test, connect **MIDI OUT → MIDI IN** with a 5-pin cable:

```sh
./platform/macos/daemon/build/us144miditest
# Repeat with one persistent CoreMIDI connection:
./platform/macos/daemon/build/us144miditest 100
```

This tests CoreMIDI → USB → DIN cable → USB → CoreMIDI, including notes, control change,
program change, pitch bend, clock and a 600-byte SysEx message. Disconnect the loopback
cable before normal use with instruments, particularly if your DAW echoes MIDI input.

## Installed components

- `/Library/bin/us144mkii-daemon` owns USB and the shared audio/MIDI rings.
- `/Library/LaunchDaemons/org.us144mkii.daemon.plist` runs the daemon at boot.
- `/Library/Audio/Plug-Ins/HAL/US144MKII.driver` exposes Core Audio.
- `/Library/bin/us144mkii-midi` exposes the CoreMIDI ports in the logged-in user's session.
- `/Library/LaunchAgents/org.us144mkii.midi.plist` runs the MIDI bridge at login.

Daemon logs: `/var/log/us144mkii-daemon.err` and `/var/log/us144mkii-daemon.log`.
The daemon reconnects after unplug/replug. On the US-122MKII, if audio stops arriving
for 3 seconds of awake time while libusb still reports the device present (seen after
system sleep), the daemon exits and launchd restarts it. A singleton lock prevents a second daemon
from erasing live shared memory. The installed daemon creates the shared segment with
mode 0660, owner `_coreaudiod`, and group `staff`, allowing Core Audio and local staff
users' MIDI/tools to access it, including after boot and subsequent logins. Darwin
does not support `fchmod`/`fchown` on POSIX shared memory, so these attributes are set
at creation. A stale segment with different ownership is replaced during activation.

## Development without installation

```sh
make test
make -C platform/macos/daemon
make -C platform/macos/daemon midi-test
make -C platform/macos/plugin hal-driver
./platform/macos/daemon/build/us144_daemon --rate 48000 --pid 0x8021
# Separate terminal, same login:
./platform/macos/daemon/build/us144_midi_bridge
```

Stop the installed daemon before running a development instance. A foreground daemon
running as your user supports direct capture and MIDI tests; the system HAL requires
shared-memory ownership set by the installed root daemon.

`us144midiloopback` is the direct shared-memory/USB MIDI diagnostic. Stop the MIDI bridge
before using it because both otherwise consume the same MIDI-input queue.
`--list` on the daemon enumerates supported devices; `--pid`, `--serial` and `--bus-addr`
select one device. This implementation supports one active interface per shared segment.

## Troubleshooting

- No audio device: confirm the HAL bundle was installed and Core Audio reloaded.
- Device appears but input is silent: check `shm_monitor --check`, gain and guitar/line
  switches, then compare `us144capture` with `us144halcapture` to isolate USB versus HAL.
- No MIDI ports: check `launchctl print gui/$(id -u)/org.us144mkii.midi`.
- USB busy: stop another foreground or installed daemon. Do not run two USB owners.
- MIDI loopback failure: verify the DIN cable runs from this interface's OUT to its IN;
  check MIDI byte/drop counters in `shm_monitor`.
- Driver updated: rebuild/install both daemon and HAL together; shared-memory ABI is v3.

Uninstall with `sudo platform/macos/scripts/uninstall.sh`, then `sudo killall coreaudiod`.

See [TESTING.md](TESTING.md) for regression tests and [PROTOCOL.md](PROTOCOL.md) for wire details.
