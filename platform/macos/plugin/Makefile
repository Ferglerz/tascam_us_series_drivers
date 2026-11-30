REPO := $(abspath ../../..)
CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -std=c11
CFLAGS += -D_DEFAULT_SOURCE -I$(REPO)/core/include -I$(REPO)/platform/macos/shared \
	-I$(REPO)/platform/macos/plugin

RING_SRC := $(REPO)/platform/macos/shared/us144_ring.c
SHM_CLIENT_SRC := $(REPO)/platform/macos/shared/us144_shm_client.c
CORE_SRCS := $(REPO)/core/feedback_pll.c $(REPO)/core/ghost_stream.c \
	$(REPO)/core/sample_rate.c

.PHONY: all haltest stub hal-driver clean

all: haltest stub

haltest: haltest_bin
	./haltest_bin

haltest_bin: haltest.c hal_model.c hal_model.h $(RING_SRC) $(SHM_CLIENT_SRC) $(CORE_SRCS) $(wildcard $(REPO)/platform/macos/shared/*.h $(REPO)/core/include/us144/*.h)
	$(CC) $(CFLAGS) -o $@ haltest.c hal_model.c $(RING_SRC) $(SHM_CLIENT_SRC) $(CORE_SRCS) -lm

stub: us144_plugin_stub

us144_plugin_stub: US144Driver.c
	$(CC) $(CFLAGS) -DUS144_DRIVER_STUB=1 -o $@ US144Driver.c

hal-driver:
	$(MAKE) -C hal_driver

clean:
	rm -f haltest_bin us144_plugin_stub
	$(MAKE) -C hal_driver clean || true
