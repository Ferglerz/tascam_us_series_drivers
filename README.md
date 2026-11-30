# TASCAM US-144, US-144MKII and US-122MKII drivers

Use a TASCAM USB interface with Core Audio and CoreMIDI on macOS, or with ALSA on Linux. Choose the driver for your **exact model** before installing from source.

| Interface | macOS 12+ | Linux |
| --- | --- | --- |
| US-122MKII | Recording and physical MIDI loopback tested at 44.1, 48, 88.2 and 96 kHz | Unsupported |
| US-144 | Recognized by the USB daemon | Supported by the ALSA module |
| US-144MKII | Recognized by the USB daemon | Supported by the ALSA module |

The recorded hardware tests cover one US-122MKII on macOS. Analog output loopback, the two US-144 models and Linux hardware still need independent verification. [Hardware test results](docs/TESTING.md#us-122mkii-hardware-results)

## Get the source

```sh
git clone https://github.com/Ferglerz/tascam_us_series_drivers.git
cd tascam_us_series_drivers
```

## macOS

Install the Xcode Command Line Tools and Homebrew, then connect the interface. Close audio applications before running the installer. It builds the driver locally, requests administrator access to install under `/Library`, and restarts Core Audio, briefly interrupting system audio.

```sh
brew install libusb pkg-config
./install-macos.sh
```

The installer checks that capture frames are advancing. Open **Audio MIDI Setup** or your DAW and select the TASCAM device by model name. On the US-122MKII, record from inputs **1–2** and select **Tascam US Series MIDI** for the DIN ports. The default sample rate is 48 kHz.

To remove the driver, run the following from the source directory. For recording examples, installed paths and troubleshooting, see the [macOS guide](docs/MACOS.md).

```sh
sudo ./platform/macos/scripts/uninstall.sh
sudo killall coreaudiod
```

## Linux

Install a C compiler, Make, headers for the **running kernel**, and ALSA utilities. From the source directory, run the installer in the module directory. It builds and loads `snd-usb-us144mkii` and requests sudo access for installation.

```sh
(cd platform/linux && ./build_and_install.sh)
```

Connect the interface and look for the TASCAM card in both listings:

```sh
aplay -l
arecord -l
```

Rebuild the module after changing kernels. To uninstall from the running kernel, close applications using the interface, disconnect it, and run:

```sh
sudo modprobe -r snd-usb-us144mkii
sudo rm -f "/lib/modules/$(uname -r)/extra/us144mkii/snd-usb-us144mkii.ko"
sudo depmod -a
```

## Development and bug reports

Run `make test` with a C compiler and Make to check the shared protocol code and Core Audio driver model without hardware. See the [test guide](docs/TESTING.md), [architecture](docs/ARCHITECTURE.md) and [USB protocol](docs/PROTOCOL.md) for more detail.

When reporting a problem, include the interface model, OS or kernel version, sample rate, and whether the failure affects playback, recording or MIDI. [Issue tracker](https://github.com/Ferglerz/tascam_us_series_drivers/issues)

## License and credits

GPL-2.0-only. Šerif Rami developed the original USB protocol implementation and ALSA driver. The macOS driver draws on line6-coreaudio, maudio_fast_track_c400 and Apple's NullAudio sample. The HAL source retains Apple's notice. [Upstream driver](https://github.com/serifpersia/us144mkii/tree/stable-us144mkii) · [License](LICENSE) · [Copyright notice](NOTICE)
