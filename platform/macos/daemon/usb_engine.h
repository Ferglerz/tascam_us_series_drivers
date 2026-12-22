/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef US144_USB_ENGINE_H
#define US144_USB_ENGINE_H

#include <stddef.h>
#include <stdint.h>

#include "us144_shm.h"

typedef struct us144_usb_engine us144_usb_engine;

#define US144_USB_SERIAL_MAX 64

typedef struct us144_usb_device_info {
	uint16_t product_id;
	uint8_t bus;
	uint8_t address;
	char serial[US144_USB_SERIAL_MAX];
	char product_name[32];
} us144_usb_device_info;

typedef struct us144_usb_open_opts {
	unsigned int rate_hz;
	uint16_t product_id; /* 0 = any supported PID */
	int bus;	     /* -1 = any */
	int address;	     /* -1 = any */
	const char *serial;  /* NULL = any; match USB serial string */
} us144_usb_open_opts;

int us144_usb_engine_list(us144_usb_device_info *out, size_t max, size_t *count_out);
int us144_usb_engine_open(us144_usb_engine **eng, unsigned int rate_hz);
int us144_usb_engine_open_ex(us144_usb_engine **eng, const us144_usb_open_opts *opts);
const char *us144_usb_engine_open_strerror(int err);
void us144_usb_engine_close(us144_usb_engine *eng);
int us144_usb_engine_bind_shm(us144_usb_engine *eng, us144_shm_header *shm);
/* Retune USB clock without closing the device handle. */
int us144_usb_engine_set_rate(us144_usb_engine *eng, unsigned int rate_hz);
void us144_usb_engine_service(us144_usb_engine *eng);
void us144_usb_engine_streams_acquire(us144_usb_engine *eng);
void us144_usb_engine_streams_release(us144_usb_engine *eng);
float us144_usb_engine_capture_rms(const us144_usb_engine *eng, unsigned int channel);
int us144_usb_engine_device_present(const us144_usb_engine *eng);
/* Non-zero when streams should be running but no audio has arrived for
 * US144_USB_STALL_SECONDS of awake time: the USB connection is dead, e.g.
 * after system sleep, even though libusb has not reported the device gone. */
#define US144_USB_STALL_SECONDS 3
int us144_usb_engine_stalled(const us144_usb_engine *eng);
uint16_t us144_usb_engine_product_id(const us144_usb_engine *eng);
uint8_t us144_usb_engine_bus(const us144_usb_engine *eng);
uint8_t us144_usb_engine_address(const us144_usb_engine *eng);
const char *us144_usb_engine_serial(const us144_usb_engine *eng);

#endif /* US144_USB_ENGINE_H */
