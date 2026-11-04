/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "mincrypt/sha.h"
#include "kernel-image.h"

static uint32_t little32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static bool fail(char *error, size_t size, const char *message)
{
	snprintf(error, size, "%s", message);
	return false;
}

bool odr_kernel_image(const uint8_t *bytes, size_t size, const char *model,
                      const char *root, char *error, size_t error_size)
{
	if (size < 2048 || size > 32 * 1024 * 1024 || memcmp(bytes, "ANDROID!", 8) ||
	    little32(bytes + 40) || little32(bytes + 44))
		return fail(error, error_size, "Expected an Android v0 kernel image within 32 MiB");
	uint32_t page = little32(bytes + 36);
	if (page < 2048 || page > 16384 || (page & (page - 1)) || !little32(bytes + 8) || little32(bytes + 12) != 0x1080000)
		return fail(error, error_size, "Invalid kernel length, page size or load address");
	char board[17], expected[24];
	memcpy(board, bytes + 48, 16); board[16] = 0;
	snprintf(expected, sizeof(expected), "dream%s", model);
	if ((strcmp(model, "one") && strcmp(model, "two")) ||
	    (strcmp(board, model) && strcmp(board, expected) && strcmp(board, "dreambox")))
		return fail(error, error_size, "Kernel board does not match this Dreambox");
	SHA_CTX sha;
	SHA_init(&sha);
	size_t cursor = page;
	for (unsigned int field = 8; field <= 24; field += 8) {
		uint32_t length = little32(bytes + field);
		uint64_t next = (uint64_t)cursor + (((uint64_t)length + page - 1) / page * page);
		if (next > size) return fail(error, error_size, "Truncated kernel image component or padding");
		SHA_update(&sha, bytes + cursor, (int)length);
		/* AOSP hashes the zero ramdisk length but omits an absent second stage. */
		if (field != 24 || length) SHA_update(&sha, bytes + field, 4);
		cursor = (size_t)next;
	}
	if (cursor != size || memcmp(SHA_final(&sha), bytes + 576, 20))
		return fail(error, error_size, "Kernel image length or Android SHA-1 checksum mismatch");
	/* The header chooses the root filesystem. A boot menu label cannot override it. */
	char command[1537];
	size_t first = strnlen((const char *)bytes + 64, 512);
	size_t second = strnlen((const char *)bytes + 608, 1024);
	if (first == 512 || second == 1024) return fail(error, error_size, "Unterminated kernel command line");
	memcpy(command, bytes + 64, first);
	memcpy(command + first, bytes + 608, second); command[first + second] = 0;
	unsigned int roots = 0;
	char *save = NULL;
	for (char *word = strtok_r(command, " \t\r\n", &save); word; word = strtok_r(NULL, " \t\r\n", &save)) {
		if (strncmp(word, "root=", 5)) continue;
		if (strcmp(word + 5, root)) return fail(error, error_size, "Kernel root filesystem differs from the selected slot");
		roots++;
	}
	if (roots != 1) return fail(error, error_size, "Kernel needs exactly one explicit root filesystem");
	return true;
}

bool odr_kernel_file(const char *file, const char *model, const char *root,
                     char *error, size_t error_size)
{
	int fd = open(file, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
	if (fd < 0) return fail(error, error_size, "Cannot open slot kernel");
	struct stat st;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 2048 || st.st_size > 32 * 1024 * 1024) {
		close(fd); return fail(error, error_size, "Kernel must be a regular file within 32 MiB");
	}
	size_t size = (size_t)st.st_size, done = 0;
	uint8_t *bytes = malloc(size);
	if (!bytes) { close(fd); return fail(error, error_size, "Cannot allocate kernel snapshot"); }
	while (done < size) {
		ssize_t n = read(fd, bytes + done, size - done);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) break;
		done += (size_t)n;
	}
	uint8_t extra;
	ssize_t n;
	do { n = read(fd, &extra, 1); } while (n < 0 && errno == EINTR);
	close(fd);
	bool ok = done == size && n == 0;
	if (ok) ok = odr_kernel_image(bytes, size, model, root, error, error_size);
	else fail(error, error_size, "Kernel read failed or file changed size");
	free(bytes);
	return ok;
}
