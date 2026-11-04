/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <linux/magic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <unistd.h>
#include "device-model.h"
#include "kernel-image.h"

#define PREFIX (4U * 1024 * 1024)
#define FAT_SIZE (32U * 1024 * 1024)
#define IMAGE_SIZE (PREFIX + FAT_SIZE)
#ifndef ODR_SD_TOOLS
#define ODR_SD_TOOLS ""
#endif

static int run(char *const args[])
{
	pid_t pid = fork();
	if (pid < 0) return -1;
	if (!pid) { execv(args[0], args); _exit(127); }
	int status; while (waitpid(pid, &status, 0) < 0) if (errno != EINTR) return -1;
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static bool transfer(int in, int out, size_t length, bool compare)
{
	uint8_t a[65536], b[65536];
	while (length) {
		size_t count = length > sizeof(a) ? sizeof(a) : length;
		ssize_t n = read(in, a, count);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) return false;
		size_t done = 0;
		while (done < (size_t)n) {
			ssize_t k = compare ? read(out, b + done, (size_t)n - done) : write(out, a + done, (size_t)n - done);
			if (k < 0 && errno == EINTR) continue;
			if (k <= 0) return false;
			done += (size_t)k;
		}
		if (compare && memcmp(a, b, (size_t)n)) return false;
		length -= (size_t)n;
	}
	return true;
}

static bool append_file(int fd, const char *file, size_t size)
{
	int in = open(file, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	struct stat st;
	bool ok = in >= 0 && !fstat(in, &st) && S_ISREG(st.st_mode) && st.st_size == (off_t)size && transfer(in, fd, size, false);
	if (in >= 0) close(in);
	return ok;
}

static uint32_t crc32(const uint8_t *p, size_t n)
{
	uint32_t crc = UINT32_MAX;
	while (n--) { crc ^= *p++; for (int i = 0; i < 8; i++) crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U))); }
	return ~crc;
}

static void big32(uint8_t *p, uint32_t n)
{
	p[0] = n >> 24; p[1] = n >> 16; p[2] = n >> 8; p[3] = n;
}

static bool script(const char *file, const char *model)
{
	uint8_t bytes[8192] = {0};
	char *text = (char *)bytes + 72;
	int n;
		n = snprintf(text, sizeof(bytes) - 72,
			"echo 'ODR Recovery SD - Dreambox %s'\n"
			"setenv bootcmd \"echo 'ODR Recovery SD: automatic internal boot is disabled.'\"\n"
			"if fatload mmc 0:1 ${dtb_mem_addr} dream%s.dtb; then\n"
			"  if fatload mmc 0:1 ${loadaddr} rescue.bootimg; then\n"
			"    bootm ${loadaddr}\n"
			"  else\n    echo 'Cannot load rescue.bootimg'\n  fi\n"
			"else\n  echo 'Cannot load the device tree'\nfi\n"
			"setenv bootcmd \"echo 'ODR SD boot failed. Check the SD card.'\"\n", model, model);
	if (n <= 0 || (size_t)n >= sizeof(bytes) - 72) return false;
	big32(bytes, 0x27051956); big32(bytes + 8, 1793491200);
	big32(bytes + 12, (uint32_t)n + 8); big32(bytes + 64, (uint32_t)n);
	big32(bytes + 24, crc32(bytes + 64, (size_t)n + 8));
	bytes[28] = 5; bytes[29] = 22; bytes[30] = 6;
	memcpy(bytes + 32, "ODR autoexec", 12); big32(bytes + 4, crc32(bytes, 64));
	int fd = open(file, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (fd < 0) return false;
	bool ok = write(fd, bytes, (size_t)n + 72) == n + 72 && !fsync(fd);
	if (close(fd)) ok = false;
	return ok;
}

static bool prepare_recovery(const char *source,const char *model,const char *output)
{
	char error[256];
	if(!odr_kernel_file(source,model,"/dev/ram0",error,sizeof(error)))return false;
	int in=open(source,O_RDONLY|O_CLOEXEC|O_NOFOLLOW);uint8_t header[2048];struct stat st;
	bool ok=in>=0 && !fstat(in,&st) && S_ISREG(st.st_mode) && read(in,header,sizeof(header))==sizeof(header);
	char command[513];unsigned int abi=0;command[0]=0;
	if(ok){memcpy(command,header+64,512);command[512]=0;}
	char *save=NULL;
	for(char *word=strtok_r(command," \t\r\n",&save);word;word=strtok_r(NULL," \t\r\n",&save)) {
		if(!strncmp(word,"odr.sd_abi=",11)){if(strcmp(word,"odr.sd_abi=1"))ok=false;abi++;}
		if(!strncmp(word,"odr.model=",10) && strcmp(word+10,model))ok=false;
	}
	if(abi!=1){fputs("This rescue lacks the Recovery SD boot profile. Supply a current ODR payload.\n",stderr);ok=false;}
	if(ok) {
		memset(header+64,0,512);memset(header+608,0,1024);
		snprintf((char *)header+64,512,"console=ttyS0,1000000 rdinit=/init root=/dev/ram0 rw no_console_suspend logo=osd0,loaded,0x7f800000 vout=1080p60hz,enable hdmimode=1080p60hz fb_width=1280 fb_height=720 odr.sd_abi=1 odr.boot=sd odr.model=%s",model);
	}
	int out=ok?open(output,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600):-1;
	ok=ok && out>=0 && write(out,header,sizeof(header))==sizeof(header) && transfer(in,out,(size_t)st.st_size-sizeof(header),false) && !fsync(out);
	if(in>=0)close(in);
	if(out>=0){if(close(out))ok=false;if(!ok)unlink(output);}
	return ok && odr_kernel_file(output,model,"/dev/ram0",error,sizeof(error));
}

static bool rescue_matches(const char *file, const char *model, const char *vendor)
{
	char error[256], path[4096];
	if (!odr_kernel_file(file, model, "/dev/ram0", error, sizeof(error))) { fprintf(stderr, "%s\n", error); return false; }
	int in = open(file, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	uint32_t header[12];
	bool ok = in >= 0 && read(in, header, sizeof(header)) == sizeof(header);
	/* Build host and target are little-endian; header is Android v0. */
	uint32_t page = ok ? header[9] : 0;
	off_t offset = ok ? page + ((uint64_t)header[2] + page - 1) / page * page + ((uint64_t)header[4] + page - 1) / page * page : 0;
	snprintf(path, sizeof(path), "%s/dream%s.dtb", vendor, model);
	int dtb = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW); struct stat st;
	ok = ok && header[4] && dtb >= 0 && !fstat(dtb, &st) && S_ISREG(st.st_mode) && st.st_size == header[6] &&
	     lseek(in, offset, SEEK_SET) == offset && transfer(in, dtb, header[6], true);
	if (in >= 0) close(in);
	if (dtb >= 0) close(dtb);
	if (!ok) fputs("Rescue device tree does not match the selected model\n", stderr);
	return ok;
}

static bool build(const char *model, const char *kind, const char *rescue, const char *vendor, const char *output)
{
	if ((strcmp(model, "one") && strcmp(model, "two")) || strcmp(kind,"recovery") || strlen(output) > 3500) return false;
	if (!rescue_matches(rescue, model, vendor)) return false;
	char fat[4096], autoexec[4096], source[4096], destination[64], fip[4096], payload[4096];
	snprintf(payload,sizeof(payload),"%s.bootimg",output);
	snprintf(fat, sizeof(fat), "%s.fat", output); snprintf(autoexec, sizeof(autoexec), "%s.autoexec", output);
	snprintf(fip, sizeof(fip), "%s/dream%s/fip.bin", vendor, model);
	int prefix = open(fip, O_RDONLY | O_CLOEXEC | O_NOFOLLOW); uint8_t mbr[512];
	bool valid = prefix >= 0 && read(prefix, mbr, sizeof(mbr)) == sizeof(mbr) && mbr[510] == 0x55 && mbr[511] == 0xaa &&
	             mbr[450] == 6 && mbr[454] == 0 && mbr[455] == 0x20 && !mbr[456] && !mbr[457] &&
	             !mbr[458] && !mbr[459] && mbr[460] == 1 && !mbr[461];
	if (prefix >= 0) close(prefix);
	if (!valid || !prepare_recovery(rescue,model,payload) || !script(autoexec, model)) return false;
	char *format[] = {ODR_SD_TOOLS "/usr/sbin/mkfs.fat", "-C", "-F", "16", "-S", "512", "-n", "DREAMBOOT", fat, "32768", NULL};
	bool ok = run(format) == 0;
	const char *files[] = {payload, autoexec, NULL, NULL};
	const char *names[] = {"::rescue.bootimg", "::autoexec.img", destination, "::u-boot.bin"};
	for (unsigned int i = 0; ok && i < 4; i++) {
		if (i == 2) { snprintf(source, sizeof(source), "%s/dream%s.dtb", vendor, model); snprintf(destination, sizeof(destination), "::dream%s.dtb", model); }
		if (i == 3) snprintf(source, sizeof(source), "%s/dream%s/u-boot.bin", vendor, model);
		char *copy[] = {ODR_SD_TOOLS "/usr/bin/mcopy", "-i", fat, (char *)(files[i] ? files[i] : source), (char *)names[i], NULL};
		ok = run(copy) == 0;
	}
	if (ok) { char *check[] = {ODR_SD_TOOLS "/usr/sbin/fsck.fat", "-n", fat, NULL}; ok = run(check) == 0; }
	int out = ok ? open(output, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600) : -1;
	ok = ok && out >= 0 && append_file(out, fip, PREFIX) && append_file(out, fat, FAT_SIZE) && !fsync(out);
	if (out >= 0 && close(out)) ok = false;
	unlink(fat); unlink(autoexec); unlink(payload);
	if (ok) puts("SD image created and FAT filesystem checked");
	return ok;
}

static bool read_line(const char *path, char *value, size_t size)
{
	FILE *file = fopen(path, "r"); if (!file) return false;
	bool ok = fgets(value, size, file) != NULL;
	fclose(file); if (ok) value[strcspn(value, "\r\n")] = 0;
	return ok;
}

static bool extract_rescue(const char *device, const char *output, const char *model)
{
	int in = open(device, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	struct stat st; uint8_t header[2048] = {0};
	bool ok = in >= 0 && !fstat(in, &st) && (S_ISBLK(st.st_mode) || S_ISREG(st.st_mode)) &&
	          read(in, header, sizeof(header)) == sizeof(header) && !memcmp(header, "ANDROID!", 8);
	uint32_t page = 0, lengths[3];
	memcpy(&page, header + 36, 4);
	ok = ok && page >= 2048 && page <= 16384 && !(page & (page - 1));
	uint64_t size = page;
	for (unsigned int i = 0; ok && i < 3; i++) {
		memcpy(&lengths[i], header + 8 + i * 8, 4);
		if (!lengths[i]) ok = false;
		size += ((uint64_t)lengths[i] + page - 1) / page * page;
	}
	ok = ok && size <= 32 * 1024 * 1024 && lseek(in, 0, SEEK_SET) == 0;
	int out = ok ? open(output, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600) : -1;
	ok = ok && out >= 0 && transfer(in, out, (size_t)size, false) && !fsync(out);
	if (out >= 0 && close(out)) ok = false;
	if (in >= 0) close(in);
	return ok && rescue_matches(output, model, "/usr/share/odr/vendor");
}

static bool write_card(const char *image, const char *name, const char *cid)
{
	unsigned int index; char extra, path[256], value[128], model[16], init[256]; struct statfs fs;
	ssize_t length = readlink("/proc/1/exe", init, sizeof(init) - 1);
	if (length < 0) return false;
	init[length] = 0;
	if (geteuid() || access("/etc/odr-rescue", R_OK) || strcmp(init, "/bin/busybox") || statfs("/", &fs) ||
	    (fs.f_type != TMPFS_MAGIC && fs.f_type != RAMFS_MAGIC) || !odr_device_model(model) ||
	    sscanf(name, "mmcblk%u%c", &index, &extra) != 1 || strlen(cid) != 32 || strspn(cid, "0123456789abcdefABCDEF") != 32) return false;
	snprintf(path, sizeof(path), "/sys/class/block/mmcblk%u/device/type", index);
	if (!read_line(path, value, sizeof(value)) || strcmp(value, "SD")) return false;
	snprintf(path, sizeof(path), "/sys/class/block/mmcblk%u/device/cid", index);
	if (!read_line(path, value, sizeof(value)) || strcmp(value, cid)) return false;
	char recovery_cid[128];
	if(read_line("/run/odr/recovery-card-cid",recovery_cid,sizeof(recovery_cid)) && !strcmp(recovery_cid,cid)) {
		fputs("The active Recovery SD cannot be overwritten. Insert a different card.\n",stderr);return false;
	}
	snprintf(path, sizeof(path), "/sys/class/block/mmcblk%u/dev", index);
	unsigned int major_number, minor_number;
	if (!read_line(path, value, sizeof(value)) || sscanf(value, "%u:%u%c", &major_number, &minor_number, &extra) != 2) return false;
	snprintf(path, sizeof(path), "/dev/mmcblk%u", index);
	/* Linux block O_EXCL rejects mounted devices and partitions in use. */
	int out = open(path, O_RDWR | O_EXCL | O_CLOEXEC | O_NOFOLLOW);
	int in = open(image, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	struct stat card, source; uint64_t size = 0;
	bool ok = out >= 0 && in >= 0 && !fstat(out, &card) && S_ISBLK(card.st_mode) &&
	          card.st_rdev == makedev(major_number, minor_number) && !ioctl(out, BLKGETSIZE64, &size) && size >= IMAGE_SIZE + 1024 * 1024 &&
	          !fstat(in, &source) && S_ISREG(source.st_mode) && source.st_size == IMAGE_SIZE;
	/* Only a generated image with this model's complete original FIP is accepted. */
	char reference[256]; snprintf(reference, sizeof(reference), "/usr/share/odr/vendor/dream%s/fip.bin", model);
	int fip = open(reference, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	ok = ok && fip >= 0 && transfer(in, fip, PREFIX, true) && lseek(in, 0, SEEK_SET) == 0;
	if (fip >= 0) close(fip);
	if (ok) {
		uint8_t zero[34 * 512] = {0};
		/* Clear obsolete backup GPT metadata on this confirmed SD card only. */
		ok = pwrite(out, zero, sizeof(zero), (off_t)(size - sizeof(zero))) == sizeof(zero) && transfer(in, out, IMAGE_SIZE, false) &&
		     !fsync(out) && !ioctl(out, BLKFLSBUF) && lseek(in, 0, SEEK_SET) == 0 && lseek(out, 0, SEEK_SET) == 0 && transfer(in, out, IMAGE_SIZE, true);
		if (ok && ioctl(out, BLKRRPART)) fputs("Card verified; remove and reinsert it to refresh the partition list\n", stderr);
	}
	if (in >= 0) close(in);
	if (out >= 0) close(out);
	if (ok) puts("SD card written and all image bytes read back successfully");
	return ok;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (argc == 7 && !strcmp(argv[1], "--image")) return build(argv[2], argv[3], argv[4], argv[5], argv[6]) ? 0 : 1;
	if (argc == 5 && !strcmp(argv[1], "--prepare-recovery")) return prepare_recovery(argv[2],argv[3],argv[4]) ? 0 : 1;
	if (argc == 5 && !strcmp(argv[1], "--extract-rescue")) return extract_rescue(argv[2], argv[3], argv[4]) ? 0 : 1;
	if (argc == 5 && !strcmp(argv[1], "--write")) {
		mkdir("/run/odr", 0700);
		int lock = open("/run/odr/job.lock", O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
		if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB) || !access("/run/odr/reboot-pending", F_OK)) return 1;
		bool ok = write_card(argv[2], argv[3], argv[4]); close(lock);
		if (!ok) fprintf(stderr, "Cannot write SD card: identity, usage or I/O check failed (%s)\n", strerror(errno));
		return ok ? 0 : 1;
	}
	fputs("Usage: odr-sd-card --image one|two recovery RESCUE VENDOR OUTPUT\n       odr-sd-card --prepare-recovery INPUT one|two OUTPUT\n       odr-sd-card --write IMAGE mmcblkN EXPECTED_CID\n", stderr);
	return 64;
}
