# SPDX-License-Identifier: GPL-2.0-only
# Derived from Apple's NullAudio AudioServerPlugIn sample (see US144HALPlugin.c header).

REPO := $(abspath ../../../..)
BUILD := build
BUNDLE := $(BUILD)/US144MKII.driver
EXEC := US144HALPlugin
PLIST := US144MKII-Info.plist

PLUGIN_DIR := $(REPO)/platform/macos/plugin
SHARED_DIR := $(REPO)/platform/macos/shared
CORE_DIR := $(REPO)/core

SRCS := US144HALPlugin.c us144_hal_bridge.c \
	$(PLUGIN_DIR)/hal_model.c \
	$(SHARED_DIR)/us144_shm_client.c \
	$(SHARED_DIR)/us144_ring.c \
	$(CORE_DIR)/feedback_pll.c \
	$(CORE_DIR)/ghost_stream.c \
	$(CORE_DIR)/sample_rate.c

CC ?= clang
CFLAGS ?= -O2 -Wall -Wextra -std=c11
CFLAGS += -I$(CORE_DIR)/include -I$(SHARED_DIR) -I$(PLUGIN_DIR) -I.
LDFLAGS := -bundle -framework CoreAudio -framework CoreFoundation -framework IOKit -lm -pthread

.PHONY: all hal-driver clean

ifeq ($(shell uname -s 2>/dev/null),Darwin)
all: hal-driver

hal-driver: $(BUNDLE)

$(BUNDLE): $(SRCS) $(PLIST) $(wildcard *.h $(SHARED_DIR)/*.h $(CORE_DIR)/include/us144/*.h)
	mkdir -p $(BUILD)/US144MKII.driver/Contents/MacOS
	$(CC) $(CFLAGS) $(LDFLAGS) -o $(BUILD)/US144MKII.driver/Contents/MacOS/$(EXEC) $(SRCS)
	cp $(PLIST) $(BUILD)/US144MKII.driver/Contents/Info.plist
	codesign --force --sign - $(BUNDLE)
	touch $(BUNDLE)
else
all:
	@echo "HAL driver builds on macOS only; skipped."

hal-driver:
	@echo "HAL driver builds on macOS only; skipped."
endif

clean:
	rm -rf $(BUILD)
