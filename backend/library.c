/* SPDX-License-Identifier: GPL-3.0-only
 * A small persistent image library on dreambox-data. Only checked staged
 * components are stored; no image program is ever executed. */
#define _GNU_SOURCE
#if defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wformat-truncation"
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>
#include "data-store.h"
#include "device-model.h"
#include "sha256.h"

struct library_entry {
	char id[8], name[128], model[16], profile[16];
	char rootfs_sha[65], kernel_sha[65], dtb_sha[65];
	uint64_t bytes, expanded;
	long long created;
};

static char failure[256];
static const char *run_root(void)
{
	const char *root = getenv("ODR_RUN_ROOT");
	return root && *root ? root : "/run/odr";
}

static bool fail(const char *message)
{
	snprintf(failure, sizeof(failure), "%s", message);
	return false;
}

static bool identity(const char *id)
{
	return strlen(id) == 6 && strspn(id, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") == 6;
}

static bool same_text(const char *value, size_t length)
{
	if (!length) return false;
	for (size_t i = 0; i < length; i++) if ((unsigned char)value[i] < 32 || (unsigned char)value[i] > 126) return false;
	return true;
}

static bool hash_file(const char *path, char hex[65])
{
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	struct stat st;
	bool ok = fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > 0 && odr_sha256_fd(fd, 0, (uint64_t)st.st_size, hex);
	if (fd >= 0) close(fd);
	return ok;
}

static bool parse_uint(const char *value, uint64_t *result)
{
	if (!*value || *value == '-') return false;
	char *end;
	errno = 0;
	unsigned long long parsed = strtoull(value, &end, 10);
	if (errno || *end) return false;
	*result = (uint64_t)parsed;
	return true;
}

static bool read_file(const char *path, char *buffer, size_t size)
{
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) return false;
	ssize_t n = read(fd, buffer, size - 1);
	close(fd);
	if (n <= 0 || (size_t)n >= size - 1) return false;
	buffer[n] = 0;
	return true;
}

static bool parse_manifest(const char *path, struct library_entry *entry)
{
	char text[8192], *line, *save = NULL;
	if (!read_file(path, text, sizeof(text)) || !strstr(text, "ODRLIB1\n")) return false;
	unsigned int seen = 0;
	for (line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		line[strcspn(line, "\r")] = 0;
		if (!strcmp(line, "ODRLIB1")) continue;
		char *equal = strchr(line, '=');
		if (!equal) return false;
		*equal++ = 0;
		if (!strcmp(line, "id") && !seen && identity(equal)) { snprintf(entry->id, sizeof(entry->id), "%s", equal); seen |= 1U << 0; }
		else if (!strcmp(line, "name") && !(seen & (1U << 1)) && same_text(equal, strlen(equal)) && strlen(equal) < sizeof(entry->name)) { snprintf(entry->name, sizeof(entry->name), "%s", equal); seen |= 1U << 1; }
		else if (!strcmp(line, "model") && (!strcmp(equal, "one") || !strcmp(equal, "two"))) { snprintf(entry->model, sizeof(entry->model), "%s", equal); seen |= 1U << 2; }
		else if (!strcmp(line, "profile") && (!strcmp(equal, "legacy") || !strcmp(equal, "modern"))) { snprintf(entry->profile, sizeof(entry->profile), "%s", equal); seen |= 1U << 3; }
		else if (!strcmp(line, "expanded") && parse_uint(equal, &entry->expanded)) seen |= 1U << 4;
		else if (!strcmp(line, "bytes") && parse_uint(equal, &entry->bytes)) seen |= 1U << 5;
		else if (!strcmp(line, "rootfs_sha") && strlen(equal) == 64 && strspn(equal, "0123456789abcdef") == 64) { snprintf(entry->rootfs_sha, sizeof(entry->rootfs_sha), "%s", equal); seen |= 1U << 6; }
		else if (!strcmp(line, "kernel_sha") && strlen(equal) == 64 && strspn(equal, "0123456789abcdef") == 64) { snprintf(entry->kernel_sha, sizeof(entry->kernel_sha), "%s", equal); seen |= 1U << 7; }
		else if (!strcmp(line, "dtb_sha") && strlen(equal) == 64 && strspn(equal, "0123456789abcdef") == 64) { snprintf(entry->dtb_sha, sizeof(entry->dtb_sha), "%s", equal); seen |= 1U << 8; }
		else if (!strcmp(line, "created")) {
			char *end; errno = 0;
			long long value = strtoll(equal, &end, 10);
			if (errno || *end) return false;
			entry->created = value; seen |= 1U << 9;
		} else return false;
	}
	return seen == 0x3ff && entry->expanded > 0 && entry->bytes > 0;
}

static bool write_manifest(const char *path, const struct library_entry *entry)
{
	FILE *file = fopen(path, "wx");
	if (!file) return false;
	bool ok = fprintf(file,
		"ODRLIB1\nid=%s\nname=%s\nmodel=%s\nprofile=%s\nexpanded=%llu\nbytes=%llu\nrootfs_sha=%s\nkernel_sha=%s\ndtb_sha=%s\ncreated=%lld\n",
		entry->id, entry->name, entry->model, entry->profile,
		(unsigned long long)entry->expanded, (unsigned long long)entry->bytes,
		entry->rootfs_sha, entry->kernel_sha, entry->dtb_sha, entry->created) > 0;
	if (fclose(file)) ok = false;
	return ok;
}

static bool remove_known(const char *directory)
{
	const char *files[] = {"rootfs", "kernel.gz", "model.dtb", "plan", "name", "manifest"};
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
		char path[8192];
		snprintf(path, sizeof(path), "%s/%s", directory, files[i]);
		unlink(path);
	}
	return rmdir(directory) == 0;
}

static bool save_entry(struct odr_data_store *store, const char *source, char *error, size_t error_size)
{
	char resolved[8192];
	if (!realpath(source, resolved)) { snprintf(error, error_size, "The checked image directory is missing."); return false; }
	const char *base = strrchr(resolved, '/');
	base = base ? base + 1 : resolved;
	if (strncmp(base, "image-", 6) || !identity(base + 6)) { snprintf(error, error_size, "The checked image has no library identity."); return false; }
	struct library_entry entry = {0};
	snprintf(entry.id, sizeof(entry.id), "%s", base + 6);
	char name_path[8192], plan_path[8192];
	snprintf(name_path, sizeof(name_path), "%s/name", resolved);
	snprintf(plan_path, sizeof(plan_path), "%s/plan", resolved);
	if (!read_file(name_path, entry.name, sizeof(entry.name))) { snprintf(error, error_size, "The checked image name is missing."); return false; }
	entry.name[strcspn(entry.name, "\r\n")] = 0;
	if (!same_text(entry.name, strlen(entry.name))) { snprintf(error, error_size, "The checked image name is invalid."); return false; }
	char plan[8192], *line, *save = NULL;
	if (!read_file(plan_path, plan, sizeof(plan))) { snprintf(error, error_size, "The checked image plan is missing."); return false; }
	for (line = strtok_r(plan, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		if (!strncmp(line, "model=", 6)) snprintf(entry.model, sizeof(entry.model), "%.15s", line + 6);
		else if (!strncmp(line, "profile=", 8)) snprintf(entry.profile, sizeof(entry.profile), "%.15s", line + 8);
		else if (!strncmp(line, "expanded=", 9)) parse_uint(line + 9, &entry.expanded);
	}
	if ((strcmp(entry.model, "one") && strcmp(entry.model, "two")) || (strcmp(entry.profile, "legacy") && strcmp(entry.profile, "modern")) || !entry.expanded) {
		snprintf(error, error_size, "The checked image plan is invalid."); return false;
	}
	const struct { const char *name; uint64_t limit; } files[] = {
		{"rootfs", 768ULL * 1024 * 1024}, {"kernel.gz", 32ULL * 1024 * 1024},
		{"model.dtb", 1024ULL * 1024}, {"plan", 16384}, {"name", 16384}
	};
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
		char path[8192]; struct stat st;
		snprintf(path, sizeof(path), "%s/%s", resolved, files[i].name);
		if (lstat(path, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 || (uint64_t)st.st_size > files[i].limit) {
			snprintf(error, error_size, "A checked image component is missing or too large."); return false;
		}
		entry.bytes += (uint64_t)st.st_size;
	}
	char rootfs[8192], kernel[8192], dtb[8192];
	snprintf(rootfs, sizeof(rootfs), "%s/rootfs", resolved);
	snprintf(kernel, sizeof(kernel), "%s/kernel.gz", resolved);
	snprintf(dtb, sizeof(dtb), "%s/model.dtb", resolved);
	if (!hash_file(rootfs, entry.rootfs_sha) || !hash_file(kernel, entry.kernel_sha) || !hash_file(dtb, entry.dtb_sha)) {
		snprintf(error, error_size, "Cannot hash the checked image components."); return false;
	}
	entry.created = (long long)time(NULL);
	struct statvfs space;
	if (statvfs(store->root, &space) || (uint64_t)space.f_bavail * space.f_frsize < entry.bytes + 64ULL * 1024 * 1024) {
		snprintf(error, error_size, "The data partition has not enough free space."); return false;
	}
	char library[8192], final[8192], temporary[8192];
	if (!odr_data_path(store, "odr-library", library, sizeof(library))) return fail("Invalid library path");
	if (mkdir(library, 0700) && errno != EEXIST) { snprintf(error, error_size, "Cannot create the image library."); return false; }
	snprintf(final, sizeof(final), "%s/odr-library/%s", store->root, entry.id);
	struct stat exists;
	if (!lstat(final, &exists)) { snprintf(error, error_size, "This image is already saved in the library."); return false; }
	snprintf(temporary, sizeof(temporary), "%s/.tmp-XXXXXX", library);
	if (!mkdtemp(temporary)) { snprintf(error, error_size, "Cannot create a library staging directory."); return false; }
	bool ok = true;
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]) && ok; i++) {
		char source_path[8192], target_path[8192];
		snprintf(source_path, sizeof(source_path), "%s/%s", resolved, files[i].name);
		snprintf(target_path, sizeof(target_path), "%s/%s", temporary, files[i].name);
		ok = odr_data_copy(source_path, target_path, files[i].limit, error, error_size);
	}
	char manifest_path[8192];
	snprintf(manifest_path, sizeof(manifest_path), "%s/manifest", temporary);
	if (ok && !write_manifest(manifest_path, &entry)) { snprintf(error, error_size, "Cannot write the library manifest."); ok = false; }
	if (ok) {
		int dir = open(temporary, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
		if (dir < 0 || fsync(dir)) ok = false;
		if (dir >= 0) close(dir);
	}
	if (ok && rename(temporary, final)) { snprintf(error, error_size, "Cannot publish the library image."); ok = false; }
	if (!ok) {
		char path[8192];
		for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) { snprintf(path, sizeof(path), "%s/%s", temporary, files[i].name); unlink(path); }
		snprintf(path, sizeof(path), "%s/manifest", temporary); unlink(path); rmdir(temporary);
	}
	if (ok) {
		int dir = open(library, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
		if (dir >= 0) { fsync(dir); close(dir); }
		printf("Saved image %s: %s (%llu bytes).\n", entry.id, entry.name, (unsigned long long)entry.bytes);
	}
	return ok;
}

static bool verify_entry(struct odr_data_store *store, const struct library_entry *entry, char *error, size_t error_size)
{
	char directory[8192], path[8192], hash[65];
	snprintf(directory, sizeof(directory), "%s/odr-library/%s", store->root, entry->id);
	const struct { const char *name; const char *expected; } files[] = {
		{"rootfs", entry->rootfs_sha}, {"kernel.gz", entry->kernel_sha}, {"model.dtb", entry->dtb_sha}
	};
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
		snprintf(path, sizeof(path), "%s/%s", directory, files[i].name);
		if (!hash_file(path, hash) || strcmp(hash, files[i].expected)) {
			snprintf(error, error_size, "A saved image component is damaged or missing."); return false;
		}
	}
	return true;
}

static bool delete_entry(struct odr_data_store *store, const char *id, char *error, size_t error_size)
{
	if (!identity(id)) return fail("Invalid image library identity");
	char directory[8192];
	snprintf(directory, sizeof(directory), "%s/odr-library/%s", store->root, id);
	struct stat st;
	if (lstat(directory, &st) || !S_ISDIR(st.st_mode)) { snprintf(error, error_size, "The saved image was not found."); return false; }
	if (!remove_known(directory)) { snprintf(error, error_size, "The saved image directory is not empty."); return false; }
	printf("Deleted saved image %s.\n", id);
	return true;
}

static int compare_entries(const void *a, const void *b)
{
	const struct library_entry *x = a, *y = b;
	if (x->created != y->created) return x->created < y->created ? 1 : -1;
	return strcmp(x->name, y->name);
}

static bool backup_identity(const char *id)
{
	return strlen(id) == 32 && strspn(id, "0123456789abcdef") == 32;
}

struct backup_entry {
	char id[33], name[128], kind[8], model[16], slot[32], sha[65];
	uint64_t bytes;
	long long created;
};

static bool parse_backup_manifest(const char *path, struct backup_entry *entry)
{
	char text[4096], *line, *save = NULL;
	if (!read_file(path, text, sizeof(text)) || !strstr(text, "ODRBAK1\n")) return false;
	unsigned int seen = 0;
	for (line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		line[strcspn(line, "\r")] = 0;
		if (!strcmp(line, "ODRBAK1")) continue;
		char *equal = strchr(line, '=');
		if (!equal) return false;
		*equal++ = 0;
		if (!strcmp(line, "id") && backup_identity(equal)) { snprintf(entry->id, sizeof(entry->id), "%s", equal); seen |= 1U << 0; }
		else if (!strcmp(line, "name") && same_text(equal, strlen(equal)) && strlen(equal) < sizeof(entry->name)) { snprintf(entry->name, sizeof(entry->name), "%s", equal); seen |= 1U << 1; }
		else if (!strcmp(line, "kind") && (!strcmp(equal, "image") || !strcmp(equal, "settings"))) { snprintf(entry->kind, sizeof(entry->kind), "%s", equal); seen |= 1U << 2; }
		else if (!strcmp(line, "model") && (!strcmp(equal, "one") || !strcmp(equal, "two"))) { snprintf(entry->model, sizeof(entry->model), "%s", equal); seen |= 1U << 3; }
		else if (!strcmp(line, "slot") && !strncmp(equal, "mmcblk0p", 8) && strspn(equal + 8, "0123456789") == strlen(equal + 8) && strlen(equal) < sizeof(entry->slot)) { snprintf(entry->slot, sizeof(entry->slot), "%s", equal); seen |= 1U << 7; }
		else if (!strcmp(line, "bytes") && parse_uint(equal, &entry->bytes)) seen |= 1U << 4;
		else if (!strcmp(line, "sha256") && strlen(equal) == 64 && strspn(equal, "0123456789abcdef") == 64) { snprintf(entry->sha, sizeof(entry->sha), "%s", equal); seen |= 1U << 5; }
		else if (!strcmp(line, "created")) {
			char *end; errno = 0;
			long long value = strtoll(equal, &end, 10);
			if (errno || *end) return false;
			entry->created = value; seen |= 1U << 6;
		} else return false;
	}
	return seen == 0xff && entry->bytes > 0;
}

static bool write_backup_manifest(const char *path, const struct backup_entry *entry)
{
	FILE *file = fopen(path, "wx");
	if (!file) return false;
	bool ok = fprintf(file,
		"ODRBAK1\nid=%s\nname=%s\nkind=%s\nmodel=%s\nslot=%s\nbytes=%llu\nsha256=%s\ncreated=%lld\n",
		entry->id, entry->name, entry->kind, entry->model, entry->slot,
		(unsigned long long)entry->bytes, entry->sha, entry->created) > 0;
	if (fclose(file)) ok = false;
	return ok;
}

static bool backup_save(struct odr_data_store *store, const char *source, const char *kind, const char *slot, char *error, size_t error_size)
{
	if (strcmp(kind, "image") && strcmp(kind, "settings")) { snprintf(error, error_size, "Select an image or settings backup."); return false; }
	if (strncmp(slot, "mmcblk0p", 8) || !slot[8] || strspn(slot + 8, "0123456789") != strlen(slot + 8)) { snprintf(error, error_size, "Invalid backup slot."); return false; }
	char resolved[8192];
	if (!realpath(source, resolved)) { snprintf(error, error_size, "The completed backup directory is missing."); return false; }
	const char *base = strrchr(resolved, '/');
	base = base ? base + 1 : resolved;
	if (strncmp(base, "backup-", 7) || !backup_identity(base + 7)) { snprintf(error, error_size, "The completed backup has no library identity."); return false; }
	struct backup_entry entry = {0};
	snprintf(entry.id, sizeof(entry.id), "%s", base + 7);
	snprintf(entry.kind, sizeof(entry.kind), "%s", kind);
	snprintf(entry.slot, sizeof(entry.slot), "%s", slot);
	const char *override = getenv("ODR_LIBRARY_MODEL");
	if (override && (!strcmp(override, "one") || !strcmp(override, "two"))) snprintf(entry.model, sizeof(entry.model), "%s", override);
	else if (!odr_device_model(entry.model)) { snprintf(error, error_size, "Cannot identify this receiver."); return false; }
	char path[8192];
	snprintf(path, sizeof(path), "%s/name", resolved);
	if (!read_file(path, entry.name, sizeof(entry.name))) { snprintf(error, error_size, "The backup name is missing."); return false; }
	entry.name[strcspn(entry.name, "\r\n")] = 0;
	if (!same_text(entry.name, strlen(entry.name))) { snprintf(error, error_size, "The backup name is invalid."); return false; }
	snprintf(path, sizeof(path), "%s/backup.tar.gz", resolved);
	struct stat st;
	if (lstat(path, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 || (uint64_t)st.st_size > 768ULL * 1024 * 1024) {
		snprintf(error, error_size, "The backup archive is missing or too large."); return false;
	}
	entry.bytes = (uint64_t)st.st_size;
	if (!hash_file(path, entry.sha)) { snprintf(error, error_size, "Cannot hash the backup archive."); return false; }
	snprintf(path, sizeof(path), "%s/name", resolved);
	entry.created = (long long)time(NULL);
	struct statvfs space;
	if (statvfs(store->root, &space) || (uint64_t)space.f_bavail * space.f_frsize < entry.bytes + 64ULL * 1024 * 1024) {
		snprintf(error, error_size, "The data partition has not enough free space."); return false;
	}
	char directory[8192], final[8192], temporary[8192];
	if (!odr_data_path(store, "odr-backups", directory, sizeof(directory))) return fail("Invalid backup library path");
	if (mkdir(directory, 0700) && errno != EEXIST) { snprintf(error, error_size, "Cannot create the backup library."); return false; }
	snprintf(final, sizeof(final), "%s/%s", directory, entry.id);
	struct stat exists;
	if (!lstat(final, &exists)) { snprintf(error, error_size, "This backup is already saved."); return false; }
	snprintf(temporary, sizeof(temporary), "%s/.tmp-XXXXXX", directory);
	if (!mkdtemp(temporary)) { snprintf(error, error_size, "Cannot create a backup staging directory."); return false; }
	bool ok = true;
	char archive[8192], target[8192];
	snprintf(archive, sizeof(archive), "%s/backup.tar.gz", resolved);
	snprintf(target, sizeof(target), "%s/backup.tar.gz", temporary);
	ok = odr_data_copy(archive, target, 768ULL * 1024 * 1024, error, error_size);
	snprintf(target, sizeof(target), "%s/name", temporary);
	if (ok) ok = odr_data_copy(path, target, 16384, error, error_size);
	snprintf(target, sizeof(target), "%s/manifest", temporary);
	if (ok && !write_backup_manifest(target, &entry)) { snprintf(error, error_size, "Cannot write the backup manifest."); ok = false; }
	if (ok) {
		int dir = open(temporary, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
		if (dir < 0 || fsync(dir)) ok = false;
		if (dir >= 0) close(dir);
	}
	if (ok && rename(temporary, final)) { snprintf(error, error_size, "Cannot publish the saved backup."); ok = false; }
	if (!ok) {
		snprintf(target, sizeof(target), "%s/backup.tar.gz", temporary); unlink(target);
		snprintf(target, sizeof(target), "%s/name", temporary); unlink(target);
		snprintf(target, sizeof(target), "%s/manifest", temporary); unlink(target);
		rmdir(temporary);
	}
	if (ok) printf("Saved backup %s: %s (%llu bytes).\n", entry.id, entry.name, (unsigned long long)entry.bytes);
	return ok;
}

static bool backup_delete(struct odr_data_store *store, const char *id, char *error, size_t error_size)
{
	if (!backup_identity(id)) return fail("Invalid backup library identity");
	char directory[8192], path[8192];
	snprintf(directory, sizeof(directory), "%s/odr-backups/%s", store->root, id);
	struct stat st;
	if (lstat(directory, &st) || !S_ISDIR(st.st_mode)) { snprintf(error, error_size, "The saved backup was not found."); return false; }
	const char *files[] = {"backup.tar.gz", "name", "manifest"};
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) { snprintf(path, sizeof(path), "%s/%s", directory, files[i]); unlink(path); }
	if (rmdir(directory)) { snprintf(error, error_size, "The saved backup directory is not empty."); return false; }
	printf("Deleted saved backup %s.\n", id);
	return true;
}

static bool backup_export(struct odr_data_store *store, const char *id, const char *output, char *error, size_t error_size)
{
	if (!backup_identity(id)) return fail("Invalid backup library identity");
	char directory[8192], manifest[8192], archive[8192];
	snprintf(directory, sizeof(directory), "%s/odr-backups/%s", store->root, id);
	snprintf(manifest, sizeof(manifest), "%s/manifest", directory);
	struct backup_entry entry;
	if (!parse_backup_manifest(manifest, &entry) || strcmp(entry.id, id)) { snprintf(error, error_size, "The saved backup manifest is missing or invalid."); return false; }
	snprintf(archive, sizeof(archive), "%s/backup.tar.gz", directory);
	char hash[65];
	if (!hash_file(archive, hash) || strcmp(hash, entry.sha)) { snprintf(error, error_size, "The saved backup is damaged."); return false; }
	if (!odr_data_copy(archive, output, 768ULL * 1024 * 1024, error, error_size)) return false;
	char meta[8192];
	snprintf(meta, sizeof(meta), "%s.meta", output);
	FILE *metadata = fopen(meta, "w");
	bool ok = metadata && fprintf(metadata, "id=%s\nmodel=%s\nkind=%s\nslot=%s\nname=%s\n", entry.id, entry.model, entry.kind, entry.slot, entry.name) > 0;
	if (metadata && fclose(metadata)) ok = false;
	if (!ok) { unlink(output); unlink(meta); snprintf(error, error_size, "Cannot write the exported backup metadata."); return false; }
	printf("Exported saved backup %s.\n", id);
	return true;
}

static void json_text(FILE *file, const char *text);

static bool backup_list(struct odr_data_store *store, const char *output, char *error, size_t error_size)
{
	char directory[8192];
	snprintf(directory, sizeof(directory), "%s/odr-backups", store->root);
	DIR *dir = opendir(directory);
	struct backup_entry entries[128];
	size_t count = 0;
	struct dirent *item;
	while (dir && (item = readdir(dir)) && count < sizeof(entries) / sizeof(entries[0])) {
		if (!backup_identity(item->d_name)) continue;
		char path[8192];
		snprintf(path, sizeof(path), "%s/%s/manifest", directory, item->d_name);
		if (parse_backup_manifest(path, &entries[count]) && !strcmp(entries[count].id, item->d_name)) count++;
	}
	if (dir) closedir(dir);
	qsort(entries, count, sizeof(entries[0]), compare_entries);
	FILE *file = fopen(output, "w");
	if (!file) { snprintf(error, error_size, "Cannot write the backup library list."); return false; }
	fputs("{\"entries\":[", file);
	for (size_t i = 0; i < count; i++) {
		if (i) fputc(',', file);
		fputs("{\"id\":", file); json_text(file, entries[i].id);
		fputs(",\"name\":", file); json_text(file, entries[i].name);
		fputs(",\"kind\":", file); json_text(file, entries[i].kind);
		fputs(",\"model\":", file); json_text(file, entries[i].model);
		fputs(",\"slot\":", file); json_text(file, entries[i].slot);
		fprintf(file, ",\"bytes\":%llu,\"created\":%lld}", (unsigned long long)entries[i].bytes, entries[i].created);
	}
	fputs("]}\n", file);
	bool ok = !ferror(file);
	if (fclose(file)) ok = false;
	if (!ok) snprintf(error, error_size, "Cannot finish the backup library list.");
	return ok;
}

static void json_text(FILE *file, const char *text)
{
	fputc('"', file);
	for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
		if (*p == '"' || *p == '\\') fprintf(file, "\\%c", *p);
		else if (*p < 32) fprintf(file, "\\u%04x", *p);
		else fputc(*p, file);
	}
	fputc('"', file);
}

static bool list_entries(struct odr_data_store *store, const char *output, char *error, size_t error_size)
{
	char directory[8192];
	snprintf(directory, sizeof(directory), "%s/odr-library", store->root);
	DIR *dir = opendir(directory);
	struct library_entry entries[128];
	size_t count = 0;
	struct dirent *item;
	while (dir && (item = readdir(dir)) && count < sizeof(entries) / sizeof(entries[0])) {
		if (!identity(item->d_name)) continue;
		char path[8192];
		snprintf(path, sizeof(path), "%s/%s/manifest", directory, item->d_name);
		if (parse_manifest(path, &entries[count]) && !strcmp(entries[count].id, item->d_name)) count++;
	}
	if (dir) closedir(dir);
	qsort(entries, count, sizeof(entries[0]), compare_entries);
	FILE *file = fopen(output, "w");
	if (!file) { snprintf(error, error_size, "Cannot write the image library list."); return false; }
	fputs("{\"entries\":[", file);
	for (size_t i = 0; i < count; i++) {
		if (i) fputc(',', file);
		fputs("{\"id\":", file); json_text(file, entries[i].id);
		fputs(",\"name\":", file); json_text(file, entries[i].name);
		fputs(",\"model\":", file); json_text(file, entries[i].model);
		fputs(",\"profile\":", file); json_text(file, entries[i].profile);
		fprintf(file, ",\"bytes\":%llu,\"expanded\":%llu,\"created\":%lld}",
			(unsigned long long)entries[i].bytes, (unsigned long long)entries[i].expanded, entries[i].created);
	}
	fputs("]}\n", file);
	bool ok = !ferror(file);
	if (fclose(file)) ok = false;
	if (!ok) snprintf(error, error_size, "Cannot finish the image library list.");
	return ok;
}

static bool use_entry(struct odr_data_store *store, const char *id, char *error, size_t error_size)
{
	if (!identity(id)) return fail("Invalid image library identity");
	char directory[8192], manifest[8192], path[8192];
	snprintf(directory, sizeof(directory), "%s/odr-library/%s", store->root, id);
	snprintf(manifest, sizeof(manifest), "%s/manifest", directory);
	struct library_entry entry;
	if (!parse_manifest(manifest, &entry) || strcmp(entry.id, id)) { snprintf(error, error_size, "The saved image manifest is missing or invalid."); return false; }
	if (!verify_entry(store, &entry, error, error_size)) return false;
	struct statvfs space;
	if (statvfs(run_root(), &space) || (uint64_t)space.f_bavail * space.f_frsize < entry.bytes + 64ULL * 1024 * 1024) {
		snprintf(error, error_size, "Not enough rescue RAM for this saved image."); return false;
	}
	char image[8192], current[8192];
	snprintf(image, sizeof(image), "%s/image-%s", run_root(), id);
	snprintf(current, sizeof(current), "%s/image.current", run_root());
	remove_known(image);
	if (mkdir(image, 0700)) { snprintf(error, error_size, "Cannot create the rescue image directory."); return false; }
	const struct { const char *name; uint64_t limit; } files[] = {
		{"rootfs", 768ULL * 1024 * 1024}, {"kernel.gz", 32ULL * 1024 * 1024},
		{"model.dtb", 1024ULL * 1024}, {"plan", 16384}, {"name", 16384}
	};
	bool ok = true;
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]) && ok; i++) {
		char source[8192], target[8192];
		snprintf(source, sizeof(source), "%s/%s", directory, files[i].name);
		snprintf(target, sizeof(target), "%s/%s", image, files[i].name);
		ok = odr_data_copy(source, target, files[i].limit, error, error_size);
	}
	if (ok) {
		char hash[65];
		snprintf(path, sizeof(path), "%s/rootfs", image);
		ok = hash_file(path, hash) && !strcmp(hash, entry.rootfs_sha);
		snprintf(path, sizeof(path), "%s/kernel.gz", image);
		ok = ok && hash_file(path, hash) && !strcmp(hash, entry.kernel_sha);
		snprintf(path, sizeof(path), "%s/model.dtb", image);
		ok = ok && hash_file(path, hash) && !strcmp(hash, entry.dtb_sha);
		if (!ok) snprintf(error, error_size, "The copied image failed verification.");
	}
	if (ok) {
		char temporary[8192];
		snprintf(temporary, sizeof(temporary), "%s/image.current.new", run_root());
		int fd = open(temporary, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
		ok = fd >= 0 && dprintf(fd, "%s\n", id) > 0;
		if (fd >= 0 && close(fd)) ok = false;
		if (ok && rename(temporary, current)) ok = false;
		if (!ok) unlink(temporary);
	}
	if (!ok) remove_known(image);
	if (ok) printf("Image %s is ready for the destination step.\n", id);
	return ok;
}

int main(int argc, char **argv)
{
	if (argc == 3 && (!strcmp(argv[1], "--save") || !strcmp(argv[1], "--use") || !strcmp(argv[1], "--delete") || !strcmp(argv[1], "--list") ||
	                   !strcmp(argv[1], "--backup-list") || !strcmp(argv[1], "--backup-delete"))) {
		const char *command = argv[1], *argument = argv[2];
		bool write = !strcmp(command, "--save") || !strcmp(command, "--delete") || !strcmp(command, "--backup-delete");
		struct odr_data_store store;
		char error[256] = "Image library operation failed.";
		if (!odr_data_open(&store, write, error, sizeof(error))) { fprintf(stderr, "%s\n", error); return 1; }
		bool ok;
		if (!strcmp(command, "--save")) ok = save_entry(&store, argument, error, sizeof(error));
		else if (!strcmp(command, "--use")) ok = use_entry(&store, argument, error, sizeof(error));
		else if (!strcmp(command, "--delete")) ok = delete_entry(&store, argument, error, sizeof(error));
		else if (!strcmp(command, "--list")) ok = list_entries(&store, argument, error, sizeof(error));
		else if (!strcmp(command, "--backup-list")) ok = backup_list(&store, argument, error, sizeof(error));
		else ok = backup_delete(&store, argument, error, sizeof(error));
		char close_error[256] = "";
		if (!odr_data_close(&store, close_error, sizeof(close_error))) { fprintf(stderr, "%s\n", close_error); ok = false; }
		if (!ok) fprintf(stderr, "%s\n", error);
		return ok ? 0 : 1;
	}
	if (argc == 5 && !strcmp(argv[1], "--backup-save")) {
		struct odr_data_store store;
		char error[256] = "Backup library operation failed.";
		if (!odr_data_open(&store, true, error, sizeof(error))) { fprintf(stderr, "%s\n", error); return 1; }
		bool ok = backup_save(&store, argv[2], argv[3], argv[4], error, sizeof(error));
		char close_error[256] = "";
		if (!odr_data_close(&store, close_error, sizeof(close_error))) { fprintf(stderr, "%s\n", close_error); ok = false; }
		if (!ok) fprintf(stderr, "%s\n", error);
		return ok ? 0 : 1;
	}
	if (argc == 4 && !strcmp(argv[1], "--backup-export")) {
		struct odr_data_store store;
		char error[256] = "Backup library operation failed.";
		if (!odr_data_open(&store, false, error, sizeof(error))) { fprintf(stderr, "%s\n", error); return 1; }
		bool ok = backup_export(&store, argv[2], argv[3], error, sizeof(error));
		char close_error[256] = "";
		if (!odr_data_close(&store, close_error, sizeof(close_error))) { fprintf(stderr, "%s\n", close_error); ok = false; }
		if (!ok) fprintf(stderr, "%s\n", error);
		return ok ? 0 : 1;
	}
	fputs("Usage: odr-library --save IMAGE_DIRECTORY\n"
	      "       odr-library --list OUTPUT.json\n"
	      "       odr-library --use ID\n"
	      "       odr-library --delete ID\n"
	      "       odr-library --backup-save BACKUP_DIRECTORY image|settings SLOT\n"
	      "       odr-library --backup-list OUTPUT.json\n"
	      "       odr-library --backup-export ID OUTPUT.tar.gz\n"
	      "       odr-library --backup-delete ID\n", stderr);
	return 64;
}
