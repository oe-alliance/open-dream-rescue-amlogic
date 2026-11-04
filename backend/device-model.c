/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "device-model.h"
#include "firmware-boot.h"

bool odr_device_model(char model[16])
{
	model[0] = 0;
	char profile[32]="", expected[16]="";
	FILE *profile_file=fopen("/run/odr/boot-profile","r");
	if(profile_file){if(!fgets(profile,sizeof(profile),profile_file))profile[0]=0;fclose(profile_file);}
	bool sd=!strcmp(profile,"sd-recovery\n");
	if(sd) {
		profile_file=fopen("/run/odr/sd-model","r");
		if(profile_file){if(!fgets(expected,sizeof(expected),profile_file))expected[0]=0;fclose(profile_file);}
		expected[strcspn(expected,"\r\n")]=0;
		if(strcmp(expected,"one") && strcmp(expected,"two"))return false;
	}
	FILE *file = fopen("/proc/stb/info/model", "r");
	if (file) {
		char reported[32] = "";
		if (fgets(reported, sizeof(reported), file)) reported[strcspn(reported, "\r\n")] = 0;
		fclose(file);
		if (!strcmp(reported, "one") || !strcmp(reported, "two")) {
			if(sd && strcmp(reported,expected))return false;
			memcpy(model, reported, 4); return true;
		}
		if (*reported) return false;
	}
	/* The model-specific SD payload and DTB are checked when the card is built.
	 * Never fall back to internal flash in the independent recovery profile. */
	if(sd){memcpy(model,expected,4);return true;}
	if(*profile && strcmp(profile,"internal\n"))return false;
	DIR *dir = opendir("/sys/class/block");
	if (!dir) return false;
	struct dirent *entry;
	char emmc[32] = "";
	bool ambiguous = false;
	while ((entry = readdir(dir))) {
		unsigned int index; char extra, path[256], type[16] = "";
		if (sscanf(entry->d_name, "mmcblk%u%c", &index, &extra) != 1) continue;
		snprintf(path, sizeof(path), "/sys/class/block/mmcblk%u/device/type", index);
		file = fopen(path, "r");
		if (!file) continue;
		if (!fgets(type, sizeof(type), file)) type[0] = 0;
		fclose(file);
		if (strcmp(type, "MMC\n")) continue;
		if (*emmc) ambiguous = true;
		snprintf(emmc, sizeof(emmc), "mmcblk%u", index);
	}
	closedir(dir);
	if (ambiguous || !*emmc) return false;
	char boot[64]; snprintf(boot, sizeof(boot), "/dev/%sboot0", emmc);
	int fd=open(boot,O_RDONLY|O_CLOEXEC|O_NOFOLLOW);struct stat st;
	bool ok=fd>=0 && !fstat(fd,&st) && S_ISBLK(st.st_mode) && odr_bootloader_model_fd(fd,model);
	if(fd>=0)close(fd);
	/* Some factory Legacy receivers have never populated boot0. Their
	 * active signed payload starts at sector one of the eMMC user area. */
	if(!ok){
		char disk[64],magic[4],header[8];
		snprintf(disk,sizeof(disk),"/dev/%s",emmc);
		fd=open(disk,O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
		ok=fd>=0 && !fstat(fd,&st) && S_ISBLK(st.st_mode) &&
		   pread(fd,magic,4,36*1048576)==4 && !memcmp(magic,"MPT\0",4) &&
		   pread(fd,header,8,512)==8 && memcmp(header,"EFI PART",8) &&
		   odr_bootloader_model_fd(fd,model);
		if(fd>=0)close(fd);
	}
	return ok;
}
