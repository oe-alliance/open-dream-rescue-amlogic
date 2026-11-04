/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/magic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <unistd.h>
#include "bootconfig.h"
#include "kernel-image.h"
#include "device-model.h"
#include "slot-storage.h"
#include "config-file.h"

int odr_repair_menu(const char *,const char *);
static char failure[512];

static bool kernel(const char *directory, const char *model, const char *slot)
{
	char path[256], resolved[4096], root[80];
	snprintf(path, sizeof(path), "%s/boot/kernel.img", directory);
	if (!realpath(path, resolved) || strncmp(resolved, directory, strlen(directory)) || resolved[strlen(directory)] != '/') return false;
	snprintf(root, sizeof(root), "/dev/%s", slot);
	return odr_kernel_file(resolved, model, root, failure, sizeof(failure));
}

int main(int argc, char **argv)
{
	char input[65537], output[70000];
	if(argc==3 && (!strcmp(argv[1],"--preview-menu") || !strcmp(argv[1],"--repair-menu")))return odr_repair_menu(argv[1],argv[2]);
	if(argc==2&&(!strcmp(argv[1],"--inspect-legacy")||!strcmp(argv[1],"--internal-legacy"))){
		char model[16],cid[33];if(!odr_legacy_discover(!strcmp(argv[1],"--inspect-legacy"),model,cid))return 1;
		puts("Legacy image target: /dev/dreambox-rootfs; Android kernel: /dev/boot; kernel root: /dev/mmcblk0p7.");return 0;
	}
	if (argc == 2 && !strcmp(argv[1], "--model")) {
		char model[16]; if (!odr_device_model(model)) return 1;
		puts(model); return 0;
	}
	if (argc == 5 && !strcmp(argv[1], "--check-image")) {
		if (odr_kernel_file(argv[2], argv[3], argv[4], failure, sizeof(failure))) { puts("Kernel image valid for model and root"); return 0; }
		fprintf(stderr, "%s\n", failure); return 1;
	}
	if (argc == 4 && !strcmp(argv[1], "--plan")) {
		char *end; unsigned long part = strtoul(argv[3], &end, 10);
		int size = odr_config_load(argv[2], input, sizeof(input));
		if (size < 0 || !*argv[3] || *end || part > 128 || !part) return 1;
		char root[80]; snprintf(root, sizeof(root), "/dev/mmcblk0p%lu", part);
		int n = odr_bootconfig_select(input, (size_t)size, (unsigned int)part, root, output, sizeof(output), failure, sizeof(failure));
		if (n < 0) { fprintf(stderr, "%s\n", failure); return 1; }
		return fwrite(output, 1, (size_t)n, stdout) == (size_t)n ? 0 : 1;
	}
	bool check = argc == 3 && !strcmp(argv[1], "--check-slot");
	if (argc != 3 || (!check && strcmp(argv[1], "--boot"))) {
		fputs("Usage: odr-boot-slot --boot mmcblkNpN\n       odr-boot-slot --plan CONFIG PARTITION (file-only)\n", stderr);
		return 64;
	}
	unsigned int part=0; char data[64], model[16],cid[33]; struct stat target, data_stat;
	bool legacy=!strcmp(argv[2],"dreambox-rootfs");
	if(legacy)strcpy(data,"boot");
	if (!(legacy?odr_legacy_discover(false,model,cid):odr_slot_discover(argv[2], &part, data, model)) || !odr_storage_device(argv[2], &target) || !odr_storage_device(data, &data_stat) ||
	    target.st_rdev == data_stat.st_rdev || odr_storage_mounted(target.st_rdev) || odr_storage_mounted(data_stat.st_rdev)) {
		fputs("Slot start requires standalone ODR, a unique GPT slot/data mapping and unmounted targets.\n", stderr); return 1;
	}
	mkdir("/run/odr", 0700);
	int lock = open("/run/odr/job.lock", O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB)) { fputs("Another recovery job is active.\n", stderr); return 1; }
	if (!access("/run/odr/reboot-pending", F_OK)) { fputs("A reboot is already pending.\n", stderr); close(lock); return 1; }
	const char *slot_mount = "/run/odr/boot-slot", *data_mount = "/run/odr/boot-data";
	mkdir(slot_mount, 0700); mkdir(data_mount, 0700);
	char path[256]; bool slot_mounted = false, data_mounted = false, ok = false;
	snprintf(path, sizeof(path), "/dev/%s", argv[2]);
	if (odr_storage_mounted(target.st_rdev) || mount(path, slot_mount, "ext4", MS_RDONLY | MS_NODEV | MS_NOSUID | MS_NOEXEC, "noload")) goto done;
	slot_mounted = true;
	if(legacy){
		if(!kernel(slot_mount,model,"mmcblk0p7"))goto done;
		snprintf(path,sizeof(path),"%s/boot/kernel.img",slot_mount);
		ok=odr_legacy_kernel(path,false);goto done;
	}
	if (!kernel(slot_mount, model, argv[2])) goto done;
	if (umount(slot_mount)) goto done;
	slot_mounted = false;
	snprintf(path, sizeof(path), "/dev/%s", data);
	if (odr_storage_mounted(data_stat.st_rdev) || mount(path, data_mount, "ext4", MS_RDONLY | MS_NODEV | MS_NOSUID | MS_NOEXEC, "noload")) goto done;
	data_mounted = true;
	snprintf(path, sizeof(path), "%s/bootconfig.txt", data_mount);
	int size = odr_config_load(path, input, sizeof(input));
	if (size < 0) goto done;
	char root[80]; snprintf(root, sizeof(root), "/dev/%s", argv[2]);
	int n = odr_bootconfig_select(input, (size_t)size, part, root, output, sizeof(output), failure, sizeof(failure));
	if (n < 0) goto done;
	if (check) { ok = true; goto done; }
	/* Finish all checks before a writable mount can replay the data journal. */
	if (umount(data_mount)) goto done;
	data_mounted = false;
	snprintf(path, sizeof(path), "/dev/%s", data);
	if (mount(path, data_mount, "ext4", MS_NODEV | MS_NOSUID | MS_NOEXEC, "")) goto done;
	data_mounted = true;
	/* Journal replay may have changed the file. Validate its current contents. */
	snprintf(path, sizeof(path), "%s/bootconfig.txt", data_mount);
	size = odr_config_load(path, input, sizeof(input));
	if (size < 0) goto done;
	n = odr_bootconfig_select(input, (size_t)size, part, root, output, sizeof(output), failure, sizeof(failure));
	if (n < 0 || !odr_config_save(data_mount, "bootconfig.odr.previous", input, (size_t)size) || !odr_config_save(data_mount, "bootconfig.txt", output, (size_t)n)) goto done;
	int directory = open(data_mount, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (directory < 0) goto done;
	ok = fsync(directory) == 0;
	close(directory);
done:
	if (slot_mounted && umount(slot_mount)) ok = false;
	if (data_mounted && umount(data_mount)) ok = false;
	if (!ok) { fprintf(stderr, "Cannot start slot: %s (%s)\n", *failure ? failure : "filesystem operation failed", strerror(errno)); close(lock); return 1; }
	if (check) { puts("Slot kernel and boot configuration verified"); close(lock); return 0; }
	/* Persistent RAM barrier survives the reboot applet's short-lived process. */
	int pending = open("/run/odr/reboot-pending", O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (pending < 0) { perror("Cannot mark pending reboot"); close(lock); return 1; }
	close(pending);
	sync();
	execl("/sbin/reboot", "reboot", (char *)NULL);
	unlink("/run/odr/reboot-pending");
	close(lock);
	perror("Slot selected; reboot failed");
	return 1;
}
