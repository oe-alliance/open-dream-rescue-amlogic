/* SPDX-License-Identifier: GPL-3.0-only
 * Restore a saved full-image or settings backup into one checked GPT slot.
 * The archive is extracted by the static bsdtar already shipped in ODR, so
 * this helper does not need a second archive library. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <unistd.h>
#include "device-model.h"
#include "kernel-image.h"
#include "slot-storage.h"


static int run(char *const args[])
{
	pid_t child = fork();
	if (child < 0) return -1;
	if (!child) { execv(args[0], args); _exit(127); }
	int status;
	pid_t waited;
	do { waited = waitpid(child, &status, 0); } while (waited < 0 && errno == EINTR);
	return waited == child && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static bool same_cid(const char *expected)
{
	char value[64];
	FILE *file = fopen("/sys/class/block/mmcblk0/device/cid", "r");
	if (!file) return false;
	bool ok = fgets(value, sizeof(value), file) != NULL;
	fclose(file);
	value[strcspn(value, "\r\n")] = 0;
	return ok && strlen(value) == 32 && strspn(value, "0123456789abcdef") == 32 && !strcmp(value, expected);
}

static bool export_metadata(const char *archive, const char *expected_kind, const char *expected_slot, char model[16])
{
	char path[4096];
	if (snprintf(path, sizeof(path), "%s.meta", archive) >= (int)sizeof(path)) return false;
	FILE *file = fopen(path, "r");
	if (!file) return false;
	char row[256], kind[16] = "", slot[32] = "";
	bool valid = true;
	while (fgets(row, sizeof(row), file)) {
		row[strcspn(row, "\r\n")] = 0;
		if (!strncmp(row, "model=", 6)) snprintf(model, 16, "%.15s", row + 6);
		else if (!strncmp(row, "kind=", 5)) snprintf(kind, sizeof(kind), "%.15s", row + 5);
		else if (!strncmp(row, "slot=", 5)) snprintf(slot, sizeof(slot), "%.31s", row + 5);
	}
	if (ferror(file)) valid = false;
	fclose(file);
	if (!valid || (strcmp(model, "one") && strcmp(model, "two")) || strcmp(kind, expected_kind) || strcmp(slot, expected_slot)) return false;
	return true;
}

int main(int argc, char **argv)
{
	if (argc != 7 || strcmp(argv[1], "--restore") || strcmp(argv[6], "--confirmed")) {
		fputs("Usage: odr-restore --restore ARCHIVE SLOT EMMC_CID image|settings --confirmed\n", stderr);
		return 64;
	}
	const char *archive = argv[2], *slot = argv[3], *cid = argv[4], *kind = argv[5];
	if (strcmp(kind, "image") && strcmp(kind, "settings")) { fputs("Invalid restore kind.\n", stderr); return 64; }
	struct stat st;
	if (lstat(archive, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 || (uint64_t)st.st_size > 768ULL * 1024 * 1024) {
		fputs("The exported backup archive is missing or too large.\n", stderr);
		return 1;
	}
	char model[16] = "", data[64];
	unsigned int part = 0;
	struct stat target, data_stat;
	if (!odr_slot_discover(slot, &part, data, model) || !same_cid(cid) ||
	    !odr_storage_device(slot, &target) || !odr_storage_device(data, &data_stat) ||
	    target.st_rdev == data_stat.st_rdev || odr_storage_mounted(target.st_rdev) || odr_storage_mounted(data_stat.st_rdev)) {
		fputs("Restore requires internal ODR, a verified GPT slot, matching eMMC identity and unmounted targets.\n", stderr);
		return 1;
	}
	char meta_model[16] = "";
	if (!export_metadata(archive, kind, slot, meta_model) || strcmp(meta_model, model)) {
		fputs("The saved backup metadata is missing or belongs to another receiver or slot.\n", stderr);
		return 1;
	}
	int lock = open("/run/odr/job.lock", O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB) || !access("/run/odr/reboot-pending", F_OK)) {
		if (lock >= 0) close(lock);
		fputs("Another recovery action or restart is active.\n", stderr);
		return 1;
	}
	char target_device[128], root_mount[] = "/run/odr/restore-root", error[512] = "Restore failed";
	snprintf(target_device, sizeof(target_device), "/dev/%s", slot);
	bool is_image = !strcmp(kind, "image");
	if (mkdir(root_mount, 0700) && errno != EEXIST) { fputs("Cannot create the restore mount point.\n", stderr); close(lock); return 1; }
	bool formatted = false, mounted_root = false, ok = false;
	if (is_image) {
		puts("Formatting the confirmed destination slot...");
		char *format[] = {"/usr/sbin/mkfs.ext4", "-F", "-b", "4096", "-I", "256", "-m", "0", "-L", "rootfs",
			"-O", "^64bit,^metadata_csum,^metadata_csum_seed,^orphan_file", "-E", "lazy_itable_init=0,lazy_journal_init=0", target_device, NULL};
		if (run(format)) { fputs("Cannot format the destination slot.\n", stderr); goto done; }
		formatted = true;
	}
	if (mount(target_device, root_mount, "ext4", MS_NODEV | MS_NOSUID | MS_NOEXEC, "")) { perror("mount restore target"); goto done; }
	mounted_root = true;
	struct statvfs space;
	if (statvfs(root_mount, &space) || (uint64_t)space.f_bavail * space.f_frsize < 64ULL * 1024 * 1024) {
		fputs("The destination slot has not enough free space.\n", stderr); goto done;
	}
	puts(is_image ? "Extracting the full image backup..." : "Extracting the settings backup...");
	char *extract[] = {"/usr/bin/bsdtar", "-xpf", (char *)archive, "-C", root_mount, NULL};
	if (run(extract)) { fputs("The backup archive could not be extracted.\n", stderr); goto done; }
	char kernel[4096];
	snprintf(kernel, sizeof(kernel), "%s/boot/kernel.img", root_mount);
	if (!odr_kernel_file(kernel, model, target_device, error, sizeof(error))) {
		fprintf(stderr, "The restored kernel does not match this receiver: %s\n", error);
		goto done;
	}
	if (umount(root_mount)) { perror("umount restore target"); goto done; }
	mounted_root = false;
	if (is_image) {
		char *fsck[] = {"/usr/sbin/e2fsck", "-fn", target_device, NULL};
		if (run(fsck)) { fputs("Filesystem verification failed; the slot may be incomplete.\n", stderr); goto done; }
	}
	ok = true;
done:
	if (mounted_root && umount(root_mount)) ok = false;
	rmdir(root_mount);
	close(lock);
	if (!ok) { fprintf(stderr, "Restore failed: %s. %s\n", error, formatted ? "The destination slot may be incomplete; restore it again." : "The destination slot was not formatted."); return 1; }
	puts(is_image ? "Full image restored and verified." : "Settings restored; the existing image kernel was verified.");
	return 0;
}
