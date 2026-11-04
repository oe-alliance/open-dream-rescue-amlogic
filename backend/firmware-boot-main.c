/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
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
#include <unistd.h>
#include "device-model.h"
#include "firmware-media.h"
#include "slot-storage.h"

static bool text(const char *path,char *value,size_t size)
{
	FILE *f=fopen(path,"r");if(!f)return false;
	bool ok=fgets(value,size,f)!=NULL;fclose(f);
	if(ok)value[strcspn(value,"\r\n")]=0;
	return ok;
}

static bool standalone(void)
{
	char init[256];struct statfs fs;struct stat st;
	ssize_t n=readlink("/proc/1/exe",init,sizeof(init)-1);if(n<0)return false;init[n]=0;
	return !geteuid() && !access("/etc/odr-rescue",R_OK) && !strcmp(init,"/bin/busybox") &&
	       !statfs("/",&fs) && (fs.f_type==TMPFS_MAGIC || fs.f_type==RAMFS_MAGIC) &&
	       !lstat("/run/odr",&st) && S_ISDIR(st.st_mode) && !statfs("/run/odr",&fs) &&
	       (fs.f_type==TMPFS_MAGIC || fs.f_type==RAMFS_MAGIC);
}

static int exclusive(const char *name,int flags)
{
	int fd=odr_open_boot_device(name,flags|O_EXCL);
	struct stat st;
	if(fd>=0 && (fstat(fd,&st) || odr_storage_mounted(st.st_rdev))){close(fd);return -1;}
	return fd;
}

static const char *update(struct odr_boot_media *m,const char *model,const char *file)
{
	const char *why=odr_boot_media_blocker(m);
	if(why)return why;
	uint8_t *payload=NULL;size_t len=0;
	if(!odr_bootloader_payload(file,model,&payload,&len))return "Invalid signed U-Boot payload for this model.";
	free(payload);
	if(odr_boot_media_current(m)){puts("This bootloader is already installed. No write performed.");return NULL;}
	bool writeboot=m->boot_state!=BOOT_CURRENT,writelegacy=m->legacy && m->legacy_state!=BOOT_CURRENT;
	struct odr_bootloader_identity before_boot=m->boot_id,before_legacy=m->legacy_id;
	enum odr_boot_state bootstate=m->boot_state,legacystate=m->legacy_state;
	char directory[]="/run/odr/bootloader-backup-XXXXXX",path[180],force[128],ro[8],cid[65];
	if(!mkdtemp(directory))return "Cannot create a private RAM backup directory.";
	printf("Original boot areas will be saved in %s before writing.\n",directory);
	int bootbak=-1,legacybak=-1;bool changed=false,blocked=false;
	sigset_t signals,previous;
	if(writeboot){
		snprintf(path,sizeof(path),"%s/original-boot0.bin",directory);
		bootbak=open(path,O_RDWR|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
		if(bootbak<0)return "Cannot create boot0 backup.";
	}
	if(writelegacy){
		snprintf(path,sizeof(path),"%s/original-legacy.bin",directory);
		legacybak=open(path,O_RDWR|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
		if(legacybak<0){why="Cannot create Legacy backup.";goto done;}
	}
	sigemptyset(&signals);sigaddset(&signals,SIGINT);sigaddset(&signals,SIGTERM);sigaddset(&signals,SIGHUP);sigaddset(&signals,SIGQUIT);
	if(sigprocmask(SIG_BLOCK,&signals,&previous)){why="Cannot protect firmware update.";goto done;}
	blocked=true;
	if(m->legacy){
		char actual[16],observed[33];
		if(!odr_legacy_discover(true,actual,observed) || strcmp(model,actual) || strcmp(m->cid,observed)){
			why="Legacy layout or receiver identity changed.";goto done;
		}
		close(m->disk);
		m->disk=exclusive(m->disk_name,writelegacy?O_RDWR:O_RDONLY);
		if(m->disk<0){why="The internal Legacy eMMC is busy or unavailable.";goto done;}
	}
	if(writeboot){
		snprintf(force,sizeof(force),"/sys/class/block/%s/force_ro",m->boot_name);
		if(!text(force,ro,sizeof(ro)) || (strcmp(ro,"0") && strcmp(ro,"1"))){why="Cannot read boot0 write protection.";goto done;}
		changed=true;
		if(!odr_bootloader_force_ro(force,"0")){why="Cannot unlock eMMC boot0.";goto done;}
	}
	close(m->boot);m->boot=exclusive(m->boot_name,writeboot?O_RDWR:O_RDONLY);
	uint64_t capacity=0;
	snprintf(path,sizeof(path),"/sys/class/block/%s/device/cid",m->disk_name);
	if(m->boot<0 || ioctl(m->boot,BLKGETSIZE64,&capacity) || capacity!=m->boot_bytes ||
	   !text(path,cid,sizeof(cid)) || strcmp(cid,m->cid)){why="Internal boot area or eMMC identity changed.";goto done;}
	odr_boot_media_inspect(m,model);
	if(m->boot_state!=bootstate || strcmp(m->boot_id.sha256,before_boot.sha256) ||
	   (m->legacy && (m->legacy_state!=legacystate || strcmp(m->legacy_id.sha256,before_legacy.sha256)))){why="U-Boot changed since the firmware check.";goto done;}
	why=odr_boot_media_install(m,model,file,bootbak,legacybak,true);
	if(!why)puts("Bootloader written and verified. Recheck the firmware before GPT conversion.");
done:
	if(bootbak>=0)close(bootbak);
	if(legacybak>=0)close(legacybak);
	if(changed && !odr_bootloader_force_ro(force,ro))why="Could not restore boot0 write protection.";
	if(blocked)sigprocmask(SIG_SETMASK,&previous,NULL);
	return why;
}

int main(int argc,char **argv)
{
	setvbuf(stdout,NULL,_IOLBF,0);
	if(argc==4 && !strcmp(argv[1],"--check-image")){
		uint8_t *bytes;size_t len;
		bool ok=odr_bootloader_payload(argv[2],argv[3],&bytes,&len);free(bytes);
		puts(ok?"Bootloader matches the pinned original model payload":"Bootloader is not the pinned original payload for this model");
		return ok?0:1;
	}
	bool check=argc==2 && (!strcmp(argv[1],"--status") || !strcmp(argv[1],"--check"));
	if(!check && (argc!=5 || strcmp(argv[1],"--update") || strcmp(argv[4],"--confirmed")))return 64;
	char model[16];
	if(!standalone() || !odr_device_model(model)){fputs("Bootloader access requires standalone ODR on an identified Dreambox.\n",stderr);return 1;}
	int lock=open("/run/odr/job.lock",O_RDWR|O_CREAT|O_CLOEXEC|O_NOFOLLOW,0600);
	if(lock<0 || flock(lock,LOCK_EX|LOCK_NB) || !access("/run/odr/reboot-pending",F_OK)){
		fputs("Another recovery operation or restart is active.\n",stderr);return 1;
	}
	struct odr_boot_media m;
	const char *why=odr_boot_media_open(&m,model,check?NULL:argv[3]);
	if(!why && check){
		const char *status=odr_boot_media_blocker(&m)?"unknown":odr_boot_media_current(&m)?"original":
			m.boot_state==BOOT_UNKNOWN || (m.legacy && m.legacy_state==BOOT_UNKNOWN)?"update-available":"recognized";
		printf("{\"status\":\"%s\",\"model\":\"%s\",\"device\":\"%s\",\"cid\":\"%s\",\"bytes\":%zu,\"sha256\":\"%s\",\"boot0\":\"%s\",\"legacy\":\"%s\"}\n",
		       status,model,m.boot_name,m.cid,m.boot_id.size,m.boot_id.sha256,odr_boot_area_label(m.boot_state),
		       m.legacy?odr_boot_area_label(m.legacy_state):"not applicable");
	}else if(!why)why=update(&m,model,argv[2]);
	odr_boot_media_close(&m);close(lock);
	if(why)fprintf(stderr,"Bootloader: %s\n",why);
	return why?1:0;
}
