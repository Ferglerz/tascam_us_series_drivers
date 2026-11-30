REPO := $(CURDIR)
CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -std=c11
CFLAGS += -D_DEFAULT_SOURCE -I$(REPO)/core/include -I$(REPO)/platform/macos/shared
CORE_SRCS := core/capture_decode.c core/feedback_pll.c core/sample_rate.c \
	core/ghost_stream.c core/midi_framing.c core/midi_stream.c core/format_convert.c
RING_SRCS := platform/macos/shared/us144_ring.c
.PHONY: all test core-tests haltest daemon install-macos clean
all: test
test: core-tests haltest
	./build/test_core
core-tests: build/test_core
haltest:
	$(MAKE) -C platform/macos/plugin haltest
build/test_core: core/tests/test_core.c $(CORE_SRCS) $(RING_SRCS) $(wildcard core/include/us144/*.h platform/macos/shared/*.h)
	mkdir -p build
	$(CC) $(CFLAGS) -o $@ core/tests/test_core.c $(CORE_SRCS) $(RING_SRCS) -lm
daemon:
	$(MAKE) -C platform/macos/daemon
install-macos: test daemon
	@if [ "$$(uname -s)" = "Darwin" ]; then $(MAKE) -C platform/macos/plugin hal-driver; fi
	./platform/macos/scripts/install.sh
clean:
	rm -rf build
	$(MAKE) -C platform/macos/daemon clean || true
	$(MAKE) -C platform/macos/plugin clean || true
