/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include "config-file.h"

int odr_config_load(const char *path, char *buffer, size_t capacity)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0) return -1;
	struct stat st;
	int size = -1;
	if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > 0 && (uint64_t)st.st_size < capacity) {
		size_t done = 0;
		while (done < (size_t)st.st_size) {
			ssize_t n = read(fd, buffer + done, (size_t)st.st_size - done);
			if (n < 0 && errno == EINTR) continue;
			if (n <= 0) break;
			done += (size_t)n;
		}
		if (done == (size_t)st.st_size) size = (int)done;
	}
	close(fd);
	return size;
}

bool odr_config_save(const char *directory, const char *name, const char *data, size_t size)
{
	char temporary[256], target[256];
	snprintf(temporary, sizeof(temporary), "%s/.odr-bootconfig.XXXXXX", directory);
	snprintf(target, sizeof(target), "%s/%s", directory, name);
	int fd = mkstemp(temporary);
	if (fd < 0) return false;
	size_t done = 0;
	while (done < size) {
		ssize_t n = write(fd, data + done, size - done);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) break;
		done += (size_t)n;
	}
	bool ok = done == size && fchmod(fd, 0644) == 0 && fsync(fd) == 0;
	if (close(fd)) ok = false;
	if (ok) ok = rename(temporary, target) == 0;
	if (!ok) unlink(temporary);
	return ok;
}

