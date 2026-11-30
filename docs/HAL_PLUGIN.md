# Core Audio HAL plugin

Core Audio loads `US144MKII.driver`. The USB daemon owns the interface and exchanges audio with the plugin through the shared memory segment `/us144mkii_audio`.

The bundle wraps the portable I/O model in `platform/macos/plugin/hal_model.c`. In live mode the model attaches to the daemon's shared memory when I/O starts. A DAW can still list the device while the daemon is down. In test mode the model generates capture frames so `make test` can exercise it without hardware.

Build the bundle from the repository root on macOS:

```sh
make -C platform/macos/plugin hal-driver
```

The build signs the bundle locally and writes it to `platform/macos/plugin/hal_driver/build/US144MKII.driver`. Use the [macOS installation guide](MACOS.md) to install it together with the matching daemon and MIDI bridge.
