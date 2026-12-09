/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include "data-store.h"
#include "slot-storage.h"

static bool text(const char *path, char *value, size_t size)
{
	value[0] = 0;
	FILE *file = fopen(path, "r");
	if (!file) return false;
	bool ok = fgets(value, (int)size, file) != NULL;
	fclose(file);
	value[strcspn(value, "\r\n")] = 0;
	return ok;
}

static bool find_data(char device[64], char *error, size_t error_size)
{
	char profile[32], emmc[32] = "";
	if (!text("/run/odr/boot-profile", profile, sizeof(profile)) || strcmp(profile, "internal")) {
		snprintf(error, error_size, "The data partition is available only in the internal rescue.");
		return false;
	}
	DIR *directory = opendir("/sys/class/block");
	struct dirent *entry;
	while (directory && (entry = readdir(directory))) {
		unsigned int index;
		char extra, path[256], type[32];
		if (sscanf(entry->d_name, "mmcblk%u%c", &index, &extra) != 1) continue;
		snprintf(path, sizeof(path), "/sys/class/block/mmcblk%u/device/type", index);
		if (!text(path, type, sizeof(type)) || strcmp(type, "MMC")) continue;
		if (emmc[0]) { closedir(directory); snprintf(error, error_size, "Internal eMMC is ambiguous."); return false; }
		snprintf(emmc, sizeof(emmc), "mmcblk%u", index);
	}
	if (directory) closedir(directory);
	if (!emmc[0]) { snprintf(error, error_size, "Internal eMMC was not found."); return false; }
	directory = opendir("/sys/class/block");
	device[0] = 0;
	while (directory && (entry = readdir(directory))) {
		unsigned int index, part;
		char extra, disk[32], path[256], row[256];
		if (sscanf(entry->d_name, "mmcblk%up%u%c", &index, &part, &extra) != 2) continue;
		snprintf(disk, sizeof(disk), "mmcblk%u", index);
		if (strcmp(disk, emmc)) continue;
		snprintf(path, sizeof(path), "/sys/class/block/%.63s/uevent", entry->d_name);
		FILE *file = fopen(path, "r");
		bool data = false;
		while (file && fgets(row, sizeof(row), file)) if (!strcmp(row, "PARTNAME=dreambox-data\n")) data = true;
		if (file) fclose(file);
		if (!data) continue;
		if (device[0]) { closedir(directory); snprintf(error, error_size, "Internal data partition is ambiguous."); return false; }
		snprintf(device, 64, "%.63s", entry->d_name);
	}
	if (directory) closedir(directory);
	if (!device[0]) { snprintf(error, error_size, "Internal data partition was not found."); return false; }
	return true;
}

static bool clean_ext4(const char *device, char *error, size_t error_size)
{
	int fd = open(device, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	unsigned char state[2] = {0};
	bool ok = fd >= 0 && pread(fd, state, sizeof(state), 1024 + 58) == 2;
	if (fd >= 0) close(fd);
	if (!ok) { snprintf(error, error_size, "Cannot read the data filesystem state."); return false; }
	if (state[0] != 1 || state[1] != 0) { snprintf(error, error_size, "The data filesystem was not cleanly unmounted."); return false; }
	return true;
}

bool odr_data_open(struct odr_data_store *store, bool write, char *error, size_t error_size)
{
	memset(store, 0, sizeof(*store));
	const char *root = getenv("ODR_DATA_ROOT");
	if (root && *root) {
		struct stat st;
		if (stat(root, &st) || !S_ISDIR(st.st_mode)) { snprintf(error, error_size, "The test data root is not a directory."); return false; }
		snprintf(store->root, sizeof(store->root), "%s", root);
		return true;
	}
	char device[64], path[128];
	struct stat target;
	if (!find_data(device, error, error_size)) return false;
	snprintf(path, sizeof(path), "/dev/%s", device);
	if (!odr_storage_device(device, &target) || odr_storage_mounted(target.st_rdev)) {
		snprintf(error, error_size, "The data partition is busy.");
		return false;
	}
	if (write && !clean_ext4(path, error, error_size)) return false;
	char mountpoint[] = "/run/odr/data-XXXXXX";
	char *created = mkdtemp(mountpoint);
	if (!created) { snprintf(error, error_size, "Cannot create a data mount point."); return false; }
	if (mount(path, created, "ext4", MS_NODEV | MS_NOSUID | MS_NOEXEC, "noload")) {
		snprintf(error, error_size, "Cannot mount the data partition: %s.", strerror(errno));
		rmdir(created);
		return false;
	}
	snprintf(store->root, sizeof(store->root), "%s", created);
	snprintf(store->device, sizeof(store->device), "%s", device);
	snprintf(store->mountpoint, sizeof(store->mountpoint), "%s", created);
	store->mounted = true;
	return true;
}

bool odr_data_close(struct odr_data_store *store, char *error, size_t error_size)
{
	if (store->mounted) {
		if (umount(store->mountpoint)) {
			snprintf(error, error_size, "Cannot unmount the data partition.");
			return false;
		}
		rmdir(store->mountpoint);
	}
	memset(store, 0, sizeof(*store));
	return true;
}

bool odr_data_path(const struct odr_data_store *store, const char *relative, char *path, size_t path_size)
{
	if (!relative || !*relative || *relative == '/') return false;
	const char *at = relative;
	while (*at) {
		const char *end = strchr(at, '/');
		if (!end) end = at + strlen(at);
		if (end == at || (end - at == 1 && *at == '.') || (end - at == 2 && !memcmp(at, "..", 2))) return false;
		for (const char *p = at; p < end; p++) if ((unsigned char)*p < 32 || *p == '\\') return false;
		at = *end ? end + 1 : end;
	}
	int n = snprintf(path, path_size, "%s/%s", store->root, relative);
	return n > 0 && (size_t)n < path_size;
}

bool odr_data_copy(const char *source, const char *target, uint64_t limit, char *error, size_t error_size)
{
	int input = open(source, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	struct stat st;
	if (input < 0 || fstat(input, &st) || !S_ISREG(st.st_mode) || st.st_size < 0 || (uint64_t)st.st_size > limit) {
		if (input >= 0) close(input);
		snprintf(error, error_size, "An image library component is missing or too large.");
		return false;
	}
	int output = open(target, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (output < 0) { close(input); snprintf(error, error_size, "Cannot create an image library file."); return false; }
	char buffer[65536];
	bool ok = true;
	for (;;) {
		ssize_t n = read(input, buffer, sizeof(buffer));
		if (n < 0 && errno == EINTR) continue;
		if (n < 0) { ok = false; break; }
		if (!n) break;
		for (size_t done = 0; done < (size_t)n;) {
			ssize_t written = write(output, buffer + done, (size_t)n - done);
			if (written < 0 && errno == EINTR) continue;
			if (written <= 0) { ok = false; break; }
			done += (size_t)written;
		}
		if (!ok) break;
	}
	if (ok && fsync(output)) ok = false;
	if (close(output)) ok = false;
	close(input);
	if (!ok) { unlink(target); snprintf(error, error_size, "Cannot copy an image library file."); }
	return ok;
}
