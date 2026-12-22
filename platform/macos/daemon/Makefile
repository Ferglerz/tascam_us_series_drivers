# SPDX-License-Identifier: GPL-2.0-only
REPO := $(abspath ../../..)
CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -std=c11
CFLAGS += -D_DEFAULT_SOURCE
CFLAGS += -I$(REPO)/core/include -I$(REPO)/platform/macos/shared -I$(REPO)/platform/macos/daemon
LIBUSB_CFLAGS := $(shell pkg-config --cflags libusb-1.0 2>/dev/null)
# Link libusb statically on macOS. The daemon runs as a system service, and the
# Homebrew dylib lives in a user-writable prefix: loading it at runtime would let
# any process running as that user inject code into the service.
ifeq ($(shell uname -s),Darwin)
LIBUSB_A := $(shell pkg-config --variable=libdir libusb-1.0 2>/dev/null)/libusb-1.0.a
ifeq ($(wildcard $(LIBUSB_A)),)
$(error static libusb not found at $(LIBUSB_A); run: brew install libusb pkg-config)
endif
LIBUSB_LIBS := $(LIBUSB_A) -framework IOKit -framework CoreFoundation -framework Security
else
LIBUSB_LIBS := $(shell pkg-config --libs libusb-1.0 2>/dev/null)
endif
CFLAGS += $(LIBUSB_CFLAGS)
LDFLAGS += $(LIBUSB_LIBS) -lm -pthread

CORE_SRCS := $(REPO)/core/capture_decode.c \
	$(REPO)/core/feedback_pll.c \
	$(REPO)/core/sample_rate.c \
	$(REPO)/core/ghost_stream.c \
	$(REPO)/core/format_convert.c
SHARED_SRCS := $(REPO)/platform/macos/shared/us144_ring.c \
	$(REPO)/platform/macos/shared/us144_shm_client.c
ENGINE_SRCS := usb_engine.c usb_engine_us122.c usb_midi.c $(REPO)/core/midi_framing.c $(CORE_SRCS) $(SHARED_SRCS)

BUILD := build
DAEMON := $(BUILD)/us144_daemon
LOOPBACK := $(BUILD)/us144loopback
SHM_MON := $(BUILD)/shm_monitor

.PHONY: all clean midi-test
all: $(DAEMON) $(LOOPBACK) $(SHM_MON) $(BUILD)/us144capture $(BUILD)/us144midiloopback

$(BUILD):
	mkdir -p $(BUILD)

HEADERS := $(wildcard *.h $(REPO)/core/include/us144/*.h $(REPO)/platform/macos/shared/*.h)

$(DAEMON): main.c $(ENGINE_SRCS) $(HEADERS) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ main.c $(ENGINE_SRCS) $(LDFLAGS)

# Fake libusb implementation exercises the production callbacks without hardware.
MIDI_TEST_SRCS := tests/test_usb_midi.c usb_midi.c $(REPO)/core/midi_framing.c $(REPO)/core/midi_stream.c
$(BUILD)/test_usb_midi: $(MIDI_TEST_SRCS) $(HEADERS) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $(MIDI_TEST_SRCS) -pthread
midi-test: $(BUILD)/test_usb_midi
	./$(BUILD)/test_usb_midi

$(LOOPBACK): $(REPO)/tools/us144loopback.c $(SHARED_SRCS) $(HEADERS) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $(REPO)/tools/us144loopback.c $(SHARED_SRCS)

$(SHM_MON): $(HEADERS) $(REPO)/tools/shm_monitor.c $(REPO)/platform/macos/shared/us144_shm_client.c | $(BUILD)
	$(CC) $(CFLAGS) -I$(REPO)/platform/macos/shared -o $@ $(REPO)/tools/shm_monitor.c \
		$(REPO)/platform/macos/shared/us144_shm_client.c -lm

clean:
	rm -rf $(BUILD)

$(BUILD)/us144capture: $(REPO)/tools/us144capture.c $(SHARED_SRCS) $(HEADERS) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $(REPO)/tools/us144capture.c $(SHARED_SRCS) -lm

$(BUILD)/us144midiloopback: $(REPO)/tools/us144midiloopback.c $(SHARED_SRCS) $(HEADERS) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $(REPO)/tools/us144midiloopback.c $(SHARED_SRCS)

ifeq ($(shell uname -s),Darwin)
all: $(BUILD)/us144_midi_bridge $(BUILD)/us144miditest $(BUILD)/us144halcapture
$(BUILD)/us144_midi_bridge: midi_bridge.c $(REPO)/core/midi_stream.c $(SHARED_SRCS) $(HEADERS) | $(BUILD)
	$(CC) $(CFLAGS) -Wno-deprecated-declarations -o $@ midi_bridge.c $(REPO)/core/midi_stream.c $(SHARED_SRCS) -framework CoreMIDI -framework CoreFoundation -pthread
$(BUILD)/us144miditest: $(REPO)/tools/us144miditest.c | $(BUILD)
	$(CC) $(CFLAGS) -Wno-deprecated-declarations -o $@ $< -framework CoreMIDI -framework CoreFoundation -pthread
endif

ifeq ($(shell uname -s),Darwin)
$(BUILD)/us144halcapture: $(REPO)/tools/us144halcapture.c | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $< -framework CoreAudio -framework AudioToolbox -framework CoreFoundation
endif
