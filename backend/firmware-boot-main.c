/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <linux/magic.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#include "firmware-boot.h"
#include "sha256.h"
#include "slot-storage.h"

static bool text(const char *path,char *value,size_t capacity)
{
	FILE *file=fopen(path,"r");if(!file)return false;
	bool ok=fgets(value,capacity,file)!=NULL;fclose(file);
	if(ok)value[strcspn(value,"\r\n")]=0;
	return ok;
}

static bool standalone(void)
{
	char init[256];struct statfs fs;struct stat st;
	ssize_t length=readlink("/proc/1/exe",init,sizeof(init)-1);if(length<0)return false;init[length]=0;
	return !geteuid() && !access("/etc/odr-rescue",R_OK) && !strcmp(init,"/bin/busybox") &&
	       !statfs("/",&fs) && (fs.f_type==TMPFS_MAGIC || fs.f_type==RAMFS_MAGIC) &&
	       !lstat("/run/odr",&st) && S_ISDIR(st.st_mode) && !statfs("/run/odr",&fs) &&
	       (fs.f_type==TMPFS_MAGIC || fs.f_type==RAMFS_MAGIC);
}

static bool find_emmc(char name[32],char cid[65])
{
	name[0]=0;DIR *dir=opendir("/sys/class/block");if(!dir)return false;
	struct dirent *entry;bool unique=true;
	while((entry=readdir(dir))) {
		unsigned int number;char extra,path[256],type[32];
		if(sscanf(entry->d_name,"mmcblk%u%c",&number,&extra)!=1)continue;
		snprintf(path,sizeof(path),"/sys/class/block/mmcblk%u/device/type",number);
		if(!text(path,type,sizeof(type)) || strcmp(type,"MMC"))continue;
		if(*name)unique=false;
		snprintf(name,32,"mmcblk%u",number);
	}
	closedir(dir);if(!unique || !*name)return false;
	char path[128];snprintf(path,sizeof(path),"/sys/class/block/%s/device/cid",name);
	return text(path,cid,65) && strlen(cid)==32 && strspn(cid,"0123456789abcdef")==32;
}

static bool same_device(int fd,const char *name)
{
	struct stat expected,actual;
	return odr_storage_device(name,&expected) && !fstat(fd,&actual) && S_ISBLK(actual.st_mode) &&
	       actual.st_rdev==expected.st_rdev && !odr_storage_mounted(actual.st_rdev);
}

static bool force_readonly(const char *path,const char *value)
{
	int fd=open(path,O_WRONLY|O_CLOEXEC|O_NOFOLLOW);if(fd<0)return false;
	bool ok=write(fd,value,1)==1;if(close(fd))ok=false;
	char actual[8];return ok && text(path,actual,sizeof(actual)) && !strcmp(value,actual);
}

int main(int argc,char **argv)
{
	setvbuf(stdout,NULL,_IOLBF,0);
	if(argc==4 && !strcmp(argv[1],"--check-image")) {
		uint8_t *bytes;size_t length;
		bool ok=odr_bootloader_payload(argv[2],argv[3],&bytes,&length);free(bytes);
		if(ok)puts("Bootloader matches the pinned original model payload");
		else fputs("Bootloader is not the pinned original payload for this model\n",stderr);
		return ok?0:1;
	}
	bool check=argc==2 && (!strcmp(argv[1],"--status") || !strcmp(argv[1],"--check"));
	if(!check && (argc!=5 || strcmp(argv[1],"--update") || strcmp(argv[4],"--confirmed"))) {
		fputs("Usage: odr-firmware-boot --status\n       odr-firmware-boot --check-image FILE one|two\n       odr-firmware-boot --update FILE EMMC_CID --confirmed\n",stderr);return 64;
	}
	if(!standalone()){fputs("Bootloader access requires standalone ODR in RAM\n",stderr);return 1;}
	int lock=open("/run/odr/job.lock",O_RDWR|O_CREAT|O_CLOEXEC|O_NOFOLLOW,0600);
	if(lock<0 || flock(lock,LOCK_EX|LOCK_NB) || !access("/run/odr/reboot-pending",F_OK)) {
		if(lock>=0)close(lock);
		fputs("Another recovery operation or restart is active\n",stderr);return 1;
	}
	int result=1,fd=-1,backup=-1;uint8_t *payload=NULL;bool changed_ro=false,signals_blocked=false;
	char emmc[32],cid[65],boot[48],path[128],force[160],original_ro[8],backup_path[256]="";size_t length=0;
	sigset_t blocked,previous;struct odr_bootloader_identity identity;
	if(!find_emmc(emmc,cid) || (!check && strcmp(cid,argv[3])))goto done;
	snprintf(boot,sizeof(boot),"%sboot0",emmc);snprintf(path,sizeof(path),"/dev/%s",boot);
	fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_EXCL);
	uint64_t capacity=0;
	if(fd<0 || !same_device(fd,boot) || ioctl(fd,BLKGETSIZE64,&capacity) || capacity<1024*1024 || capacity>16*1024*1024)goto done;
	if(!odr_bootloader_identify_fd(fd,&identity)) {
		if(check){puts("{\"status\":\"unknown\",\"model\":null}");result=0;}
		else fputs("Refusing to overwrite an unknown bootloader\n",stderr);
		goto done;
	}
	char reported[32]="";
	if(text("/proc/stb/info/model",reported,sizeof(reported)) && *reported && strcmp(reported,identity.model)) {
		fputs("Bootloader identity contradicts the receiver model\n",stderr);goto done;
	}
	if(check) {
		printf("{\"status\":\"%s\",\"model\":\"%s\",\"device\":\"%s\",\"cid\":\"%s\",\"bytes\":%zu,\"sha256\":\"%s\"}\n",identity.current?"original":"recognized",identity.model,boot,cid,identity.size,identity.sha256);
		result=0;goto done;
	}
	if(!odr_bootloader_payload(argv[2],identity.model,&payload,&length) || length>capacity-512) {
		fputs("Downloaded bootloader is not the pinned original model payload\n",stderr);goto done;
	}
	if(odr_bootloader_matches(fd,payload,length)) {
		puts("This bootloader is already installed. No write performed.");result=0;goto done;
	}
	char again[32],cid_again[65];
	if(!find_emmc(again,cid_again) || strcmp(emmc,again) || strcmp(cid,cid_again))goto done;
	char directory[]="/run/odr/bootloader-backup-XXXXXX";
	if(!mkdtemp(directory))goto done;
	snprintf(backup_path,sizeof(backup_path),"%s/original-boot0.bin",directory);
	backup=open(backup_path,O_RDWR|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600);if(backup<0)goto done;
	char metadata[256];snprintf(metadata,sizeof(metadata),"%s/identity.txt",directory);
	int info=open(metadata,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600);
	if(info<0)goto done;
	bool recorded=dprintf(info,"model=%s\ncid=%s\ndevice=%s\ncapacity=%llu\nprevious_payload_sha256=%s\n",identity.model,cid,boot,(unsigned long long)capacity,identity.sha256)>0 && !fsync(info);
	if(close(info))recorded=false;
	if(!recorded)goto done;
	snprintf(force,sizeof(force),"/sys/class/block/%s/force_ro",boot);
	if(!text(force,original_ro,sizeof(original_ro)) || (strcmp(original_ro,"0") && strcmp(original_ro,"1")))goto done;
	/* Defer ordinary termination until force_ro has been restored. A hard
	 * power loss/SIGKILL cannot be recovered by a userspace cleanup handler. */
	sigemptyset(&blocked);sigaddset(&blocked,SIGINT);sigaddset(&blocked,SIGTERM);sigaddset(&blocked,SIGHUP);sigaddset(&blocked,SIGQUIT);
	if(sigprocmask(SIG_BLOCK,&blocked,&previous))goto done;
	signals_blocked=true;
	changed_ro=true;if(!force_readonly(force,"0"))goto done;
	close(fd);fd=open(path,O_RDWR|O_CLOEXEC|O_NOFOLLOW|O_EXCL);
	struct odr_bootloader_identity current;uint64_t current_capacity=0;
	if(fd<0 || !same_device(fd,boot) || ioctl(fd,BLKGETSIZE64,&current_capacity) || current_capacity!=capacity ||
	   !odr_bootloader_identify_fd(fd,&current) || strcmp(current.sha256,identity.sha256))goto done;
	printf("Backing up %s and updating its bootloader...\n",boot);
	if(!odr_bootloader_replace(fd,payload,length,backup,(size_t)capacity,true)) {
		fprintf(stderr,"Bootloader update failed; original boot area backup: %s\n",backup_path);goto done;
	}
	printf("Bootloader written and complete boot area verified. Original backup: %s\n",backup_path);
	result=0;
done:
	if(fd>=0)close(fd);
	if(backup>=0)close(backup);
	if(changed_ro && !force_readonly(force,original_ro)) {fputs("Could not restore the boot area's original read-only setting\n",stderr);result=1;}
	free(payload);close(lock);
	if(signals_blocked)sigprocmask(SIG_SETMASK,&previous,NULL);
	if(result)fputs("Bootloader operation did not complete successfully\n",stderr);
	return result;
}
