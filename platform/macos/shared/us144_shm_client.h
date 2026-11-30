/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef US144_SHM_CLIENT_H
#define US144_SHM_CLIENT_H

#include "us144_shm.h"

typedef struct us144_shm_mapping {
	us144_shm_header *hdr;
	void *base;
	size_t size;
} us144_shm_mapping;

/* Map an existing daemon-owned segment (created by us144_daemon). */
int us144_shm_ensure_size(int fd);
int us144_shm_query_map_size(int fd, size_t *map_bytes_out);
int us144_shm_map_existing(us144_shm_mapping *out, int writable);
void us144_shm_unmap(us144_shm_mapping *mapping);

#endif
