// SPDX-License-Identifier: GPL-2.0-only
#include "us144_shm_client.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <sys/mman.h>
#include <sys/stat.h>

#include "us144_ring.h"

int us144_shm_ensure_size(int fd)
{
	struct stat st;
	off_t need = (off_t)US144_SHM_TOTAL_SIZE;

	if (fd < 0)
		return -EINVAL;
	if (fstat(fd, &st) != 0)
		return -errno;
	if ((off_t)st.st_size >= need)
		return 0;
	if (ftruncate(fd, need) != 0)
		return -errno;
	return 0;
}

int us144_shm_query_map_size(int fd, size_t *map_bytes_out)
{
	struct stat st;

	if (!map_bytes_out || fd < 0)
		return -EINVAL;
	if (fstat(fd, &st) != 0)
		return -errno;
	if (st.st_size < (off_t)US144_SHM_TOTAL_SIZE)
		return -EINVAL;
	*map_bytes_out = (size_t)st.st_size;
	return 0;
}

int us144_shm_map_existing(us144_shm_mapping *out, int writable)
{
	int fd, prot, oflag;
	void *map;
	size_t map_bytes;
	int err;

	if (!out)
		return -EINVAL;
	memset(out, 0, sizeof(*out));

	oflag = writable ? O_RDWR : O_RDONLY;
	prot = writable ? (PROT_READ | PROT_WRITE) : PROT_READ;

	fd = shm_open(us144_shm_posix_name(), oflag, 0);
	if (fd < 0)
		return -errno;

	err = us144_shm_query_map_size(fd, &map_bytes);
	if (err < 0) {
		close(fd);
		return err;
	}

	map = mmap(NULL, map_bytes, prot, MAP_SHARED, fd, 0);
	close(fd);
	if (map == MAP_FAILED)
		return -errno;

	out->base = map;
	out->size = map_bytes;
	out->hdr = (us144_shm_header *)map;

	if (!us144_shm_header_ok(out->hdr)) {
		us144_shm_unmap(out);
		return -EINVAL;
	}
	return 0;
}

void us144_shm_unmap(us144_shm_mapping *mapping)
{
	if (!mapping || !mapping->base)
		return;
	munmap(mapping->base, mapping->size);
	memset(mapping, 0, sizeof(*mapping));
}
