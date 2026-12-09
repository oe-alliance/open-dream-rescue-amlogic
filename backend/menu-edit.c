/* SPDX-License-Identifier: GPL-3.0-only
 * Validate and apply an edited Dream boot menu. The helper writes only the
 * small bootconfig.txt file on the checked internal data partition and keeps
 * a copy of the previous menu. Image data is never opened or changed. */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>
#include "config-file.h"
#include "device-model.h"
#include "sha256.h"
#include "slot-storage.h"

#define MAX_MENU 65536U
#define MAX_ENTRIES 128U

static char failure[256];

static bool fail(const char *message)
{
	snprintf(failure, sizeof(failure), "%s", message);
	return false;
}

static bool printable(const char *text, size_t length)
{
	if (!length) return false;
	for (size_t i = 0; i < length; i++)
		if ((unsigned char)text[i] < 32 || (unsigned char)text[i] > 126) return false;
	return true;
}

static bool number(const char *text, size_t length, unsigned int maximum, unsigned int *value)
{
	if (!length || length > 3) return false;
	unsigned int result = 0;
	for (size_t i = 0; i < length; i++) {
		if (text[i] < '0' || text[i] > '9') return false;
		result = result * 10U + (unsigned int)(text[i] - '0');
	}
	if (result > maximum) return false;
	*value = result;
	return true;
}

static bool key(const char *line, size_t length, const char *name, const char **value, size_t *value_length)
{
	size_t name_length = strlen(name);
	if (length <= name_length || memcmp(line, name, name_length)) return false;
	*value = line + name_length;
	*value_length = length - name_length;
	return true;
}

/* A deliberately small, strict grammar: optional key=value lines before the
 * first section, then [title] sections with exactly one cmd= line each. */
static bool validate(const char *input, size_t length, char *output, size_t capacity,
                     unsigned int *entry_count, unsigned int *default_entry, unsigned int *timeout,
                     char *error, size_t error_size)
{
	if (!length || length >= MAX_MENU || memchr(input, 0, length)) {
		snprintf(error, error_size, "The boot menu is empty or too large.");
		return false;
	}
	const char *at = input, *end = input + length;
	unsigned int sections = 0, commands = 0, parsed_default = 0, parsed_timeout = 5;
	bool have_default = false, have_timeout = false, in_section = false;
	char title[128] = "";
	while (at < end) {
		const char *line = at;
		const char *newline = memchr(at, '\n', (size_t)(end - at));
		at = newline ? newline + 1 : end;
		size_t line_length = (size_t)((newline ? newline : end) - line);
		while (line_length && (line[line_length - 1] == '\r' || line[line_length - 1] == ' ' || line[line_length - 1] == '\t')) line_length--;
		while (line_length && (*line == ' ' || *line == '\t')) { line++; line_length--; }
		if (!line_length || *line == '#' || *line == ';') continue;
		if (*line == '[') {
			if (in_section && commands != 1) { snprintf(error, error_size, "Every boot entry needs exactly one cmd= line."); return false; }
			if (line_length < 3 || line[line_length - 1] != ']' || memchr(line + 1, '[', line_length - 2) || memchr(line + 1, ']', line_length - 2)) {
				snprintf(error, error_size, "A boot-entry title is malformed."); return false;
			}
			size_t title_length = line_length - 2;
			if (!printable(line + 1, title_length) || title_length > 127) { snprintf(error, error_size, "A boot-entry title is not printable."); return false; }
			if (++sections > MAX_ENTRIES) { snprintf(error, error_size, "The boot menu has too many entries."); return false; }
			memcpy(title, line + 1, title_length); title[title_length] = 0;
			in_section = true; commands = 0;
			continue;
		}
		const char *value;
		size_t value_length;
		if (!in_section) {
			if (key(line, line_length, "default=", &value, &value_length)) {
				if (have_default || !number(value, value_length, MAX_ENTRIES - 1, &parsed_default)) { snprintf(error, error_size, "The default boot entry is invalid."); return false; }
				have_default = true;
			} else if (key(line, line_length, "timeout=", &value, &value_length)) {
				if (have_timeout || !number(value, value_length, 60, &parsed_timeout)) { snprintf(error, error_size, "The boot-menu timeout is invalid."); return false; }
				have_timeout = true;
			} else if (!printable(line, line_length) || !memchr(line, '=', line_length)) {
				snprintf(error, error_size, "A boot-menu setting is malformed."); return false;
			}
		} else if (key(line, line_length, "cmd=", &value, &value_length)) {
			if (++commands > 1 || !printable(value, value_length) || value_length > 1023) { snprintf(error, error_size, "A boot command is missing, duplicated or too long."); return false; }
		} else if (!printable(line, line_length) || !memchr(line, '=', line_length)) {
			snprintf(error, error_size, "A boot-entry line is malformed (%s).", title); return false;
		}
	}
	if (in_section && commands != 1) { snprintf(error, error_size, "Every boot entry needs exactly one cmd= line."); return false; }
	if (!sections) { snprintf(error, error_size, "The boot menu needs at least one entry."); return false; }
	unsigned int chosen = have_default ? parsed_default : 0;
	if (chosen >= sections) { snprintf(error, error_size, "The default boot entry does not exist."); return false; }

	/* Emit a canonical copy. Normal settings stay at the top, then the
	 * default/timeout pair, then the entries in the user's order. */
	size_t used = 0;
	int added = snprintf(output, capacity, "default=%u\ntimeout=%u\n", chosen, parsed_timeout);
	if (added < 0 || (size_t)added >= capacity) return fail("The boot menu is too large.");
	used = (size_t)added;
	at = input;
	const char *value;
	size_t value_length;
	while (at < end) {
		const char *line = at;
		const char *newline = memchr(at, '\n', (size_t)(end - at));
		at = newline ? newline + 1 : end;
		size_t line_length = (size_t)((newline ? newline : end) - line);
		while (line_length && (line[line_length - 1] == '\r' || line[line_length - 1] == ' ' || line[line_length - 1] == '\t')) line_length--;
		while (line_length && (*line == ' ' || *line == '\t')) { line++; line_length--; }
		if (!line_length || *line == '#' || *line == ';') continue;
		if (*line != '[' && !in_section && (key(line, line_length, "default=", &value, &value_length) || key(line, line_length, "timeout=", &value, &value_length))) continue;
		if (*line == '[') in_section = true;
		if (used + line_length + 2 >= capacity) return fail("The boot menu is too large.");
		memcpy(output + used, line, line_length); used += line_length; output[used++] = '\n';
	}
	output[used] = 0;
	*entry_count = sections;
	*default_entry = chosen;
	*timeout = parsed_timeout;
	return true;
}

static bool data_partition(char disk[64], char cid[65])
{
	char profile[32], path[256], row[256], type[16], model[16];
	if (!odr_device_model(model)) return fail("Cannot identify this receiver.");
	FILE *file = fopen("/run/odr/boot-profile", "r");
	if (!file || !fgets(profile, sizeof(profile), file)) { if (file) fclose(file); return fail("The rescue boot profile is not available."); }
	fclose(file); profile[strcspn(profile, "\r\n")] = 0;
	if (strcmp(profile, "internal")) return fail("Editing the boot menu requires the internal rescue.");
	if (!access("/sys/block/mmcblk0/dreambox-rootfs/partition", F_OK)) return fail("The boot-menu editor supports the GPT layout only.");
	if (!odr_storage_device("mmcblk0", &(struct stat){0})) return fail("The internal eMMC is not available.");
	file = fopen("/sys/class/block/mmcblk0/device/cid", "r");
	if (!file || !fgets(cid, 65, file)) { if (file) fclose(file); return fail("The internal eMMC identity is not available."); }
	fclose(file); cid[strcspn(cid, "\r\n")] = 0;
	if (strlen(cid) != 32 || strspn(cid, "0123456789abcdef") != 32) return fail("The internal eMMC identity is invalid.");
	snprintf(path, sizeof(path), "/sys/class/block/mmcblk0/device/type");
	file = fopen(path, "r");
	if (!file || !fgets(type, sizeof(type), file)) { if (file) fclose(file); return fail("The internal eMMC type is unavailable."); }
	fclose(file); type[strcspn(type, "\r\n")] = 0;
	if (strcmp(type, "MMC")) return fail("The internal storage is not an eMMC.");
	disk[0] = 0;
	DIR *directory = opendir("/sys/class/block");
	struct dirent *entry;
	while (directory && (entry = readdir(directory))) {
		unsigned int index, part; char extra;
		if (sscanf(entry->d_name, "mmcblk%up%u%c", &index, &part, &extra) != 2 || index != 0) continue;
		snprintf(path, sizeof(path), "/sys/class/block/%.63s/uevent", entry->d_name);
		file = fopen(path, "r");
		bool data = false;
		while (file && fgets(row, sizeof(row), file)) if (!strcmp(row, "PARTNAME=dreambox-data\n")) data = true;
		if (file) fclose(file);
		if (!data) continue;
		if (disk[0]) { if (directory) closedir(directory); return fail("The internal data partition is ambiguous."); }
		snprintf(disk, 64, "%.63s", entry->d_name);
	}
	if (directory) closedir(directory);
	if (!disk[0]) return fail("The internal data partition was not found.");
	struct stat target;
	if (!odr_storage_device(disk, &target) || odr_storage_mounted(target.st_rdev)) return fail("The internal data partition is not free.");
	return true;
}

static bool apply(const char *cid_argument, const char *input, size_t length)
{
	char normalized[MAX_MENU + 256], disk[64], cid[65], error[256];
	unsigned int entries, chosen, timeout;
	if (!validate(input, length, normalized, sizeof(normalized), &entries, &chosen, &timeout, error, sizeof(error))) return fail(error);
	if (!data_partition(disk, cid)) return false;
	if (strcmp(cid, cid_argument)) return fail("The internal eMMC identity changed; reload the page.");
	int lock = open("/run/odr/job.lock", O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB)) { if (lock >= 0) close(lock); return fail("Another recovery operation is active."); }
	if (!access("/run/odr/reboot-pending", F_OK)) { close(lock); return fail("The receiver is restarting."); }
	char mountpoint[] = "/run/odr/menu-edit-XXXXXX";
	if (!mkdtemp(mountpoint)) { close(lock); return fail("Cannot create a private mount point."); }
	char source[96], path[256];
	snprintf(source, sizeof(source), "/dev/%s", disk);
	bool mounted = false, ok = false;
	if (mount(source, mountpoint, "ext4", MS_NODEV | MS_NOSUID | MS_NOEXEC, "")) goto done;
	mounted = true;
	snprintf(path, sizeof(path), "%s/bootconfig.txt", mountpoint);
	char old[MAX_MENU];
	int old_size = odr_config_load(path, old, sizeof(old));
	if (old_size > 0) {
		char backup[96], hash[65] = "";
		odr_sha256_bytes((const unsigned char *)old, (size_t)old_size, hash);
		snprintf(backup, sizeof(backup), "bootconfig.before-edit-%.16s", hash);
		if (!odr_config_save(mountpoint, backup, old, (size_t)old_size)) { fail("Cannot retain a copy of the current boot menu."); goto done; }
		printf("Previous menu saved as /data/%s\n", backup);
	}
	size_t normalized_length = strlen(normalized);
	if (!odr_config_save(mountpoint, "bootconfig.txt", normalized, normalized_length)) { fail("Cannot write the boot menu."); goto done; }
	int directory = open(mountpoint, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (directory < 0 || fsync(directory)) { if (directory >= 0) close(directory); fail("Cannot sync the boot menu."); goto done; }
	close(directory);
	char *check = malloc(normalized_length + 1);
	if (!check) { fail("Out of memory while verifying the boot menu."); goto done; }
	int check_size = odr_config_load(path, check, normalized_length + 1);
	bool same = check_size == (int)normalized_length && !memcmp(check, normalized, normalized_length);
	free(check);
	if (!same) { fail("The written boot menu could not be verified."); goto done; }
	/* Refresh the RAM copy used by the overview page. The on-disk file is
	 * authoritative; a failed copy only makes the page temporarily stale. */
	if (!odr_config_save("/data", "bootconfig.txt", normalized, normalized_length)) fputs("Warning: the RAM menu snapshot could not be refreshed.\n", stderr);
	ok = true;
done:
	if (mounted && umount(mountpoint)) ok = false;
	rmdir(mountpoint);
	close(lock);
	if (ok) printf("Boot menu saved and verified: %u entries, default %u, timeout %u s.\n", entries, chosen + 1, timeout);
	return ok;
}

int main(int argc, char **argv)
{
	if (argc == 3 && !strcmp(argv[1], "--validate")) {
		char input[MAX_MENU], normalized[MAX_MENU + 256], error[256];
		int size = odr_config_load(argv[2], input, sizeof(input));
		if (size <= 0) { fputs("Cannot read the boot-menu file.\n", stderr); return 1; }
		unsigned int entries, chosen, timeout;
		if (!validate(input, (size_t)size, normalized, sizeof(normalized), &entries, &chosen, &timeout, error, sizeof(error))) {
			fprintf(stderr, "%s\n", error); return 1;
		}
		printf("Boot menu valid: %u entries, default %u, timeout %u s.\n", entries, chosen + 1, timeout);
		return 0;
	}
	if (argc == 4 && !strcmp(argv[1], "--apply")) {
		char input[MAX_MENU];
		int size = odr_config_load(argv[3], input, sizeof(input));
		if (size <= 0) { fputs("Cannot read the boot-menu file.\n", stderr); return 1; }
		if (!apply(argv[2], input, (size_t)size)) { fprintf(stderr, "%s\n", *failure ? failure : "The boot menu could not be saved."); return 1; }
		return 0;
	}
	fputs("Usage: odr-menu-edit --validate FILE\n       odr-menu-edit --apply CID FILE\n", stderr);
	return 64;
}
