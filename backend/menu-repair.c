/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>
#include "slot-storage.h"
#include "config-file.h"
#include "sha256.h"
#include "kernel-image.h"
static void check(bool ok,const char *s){if(!ok){fprintf(stderr,"Boot menu repair: %s\n",s);exit(1);}}
static bool previous(const char *path,char hash[65]){
	int f=open(path,O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);
	if(f<0 && errno==ENOENT){strcpy(hash,"missing");return true;}
	struct stat st;bool ok=f>=0 && !fstat(f,&st) && S_ISREG(st.st_mode) && st.st_size>=0 && st.st_size<=16*1024*1024 && odr_sha256_fd(f,0,st.st_size,hash);
	if(f>=0)close(f);
	return ok;
}
int odr_repair_menu(const char *action,const char *cid){
	bool apply=!strcmp(action,"--repair-menu");char id[40],work[]="/run/odr/menu-XXXXXX",path[256],source[160],data[64]="",model[16];
	FILE *f=fopen("/sys/class/block/mmcblk0/device/cid","r");check(f && fgets(id,sizeof(id),f),"internal eMMC not found");fclose(f);id[strcspn(id,"\r\n")]=0;
	check(strlen(id)==32 && !strcmp(id,cid),"internal eMMC identity changed");
	int lock=open("/run/odr/job.lock",O_RDWR|O_CREAT|O_NOFOLLOW|O_CLOEXEC,0600);
	check(lock>=0 && !flock(lock,LOCK_EX|LOCK_NB) && access("/run/odr/reboot-pending",F_OK) && errno==ENOENT,"another operation is active");
	check(!unshare(CLONE_NEWNS) && !mount(NULL,"/",NULL,MS_REC|MS_PRIVATE,NULL) && mkdtemp(work),"cannot isolate read-only inspection");
	unsigned nums[7],count=0,def=0;bool found=false,bootable[7]={0};char names[7][64];
	for(unsigned i=5;i<=128;i++){
		char slot[64],expected[64],row[192],root[96],real[4096],why[256];snprintf(slot,sizeof(slot),"mmcblk0p%u",i);
		snprintf(path,sizeof(path),"/sys/class/block/%s/uevent",slot);f=fopen(path,"r");if(!f)continue;
		bool rootpart=false;while(fgets(row,sizeof(row),f))if(!strncmp(row,"PARTNAME=dreambox-rootfs",sizeof("PARTNAME=dreambox-rootfs")-1))rootpart=true;fclose(f);if(!rootpart)continue;
		struct stat st;unsigned number;
		check(count<7,"more entries than the factory U-Boot menu supports");
		check(odr_menu_discover(slot,&number,expected,model) && number==i && !strcmp(expected,"mmcblk0p4") && odr_storage_device(slot,&st) && !odr_storage_mounted(st.st_rdev),"ambiguous, overlapping or mounted GPT slot");
		strcpy(data,expected);snprintf(root,sizeof(root),"/dev/%s",slot);
		snprintf(names[count],sizeof(names[count]),"Image %u",count+1);
		if(!mount(root,work,"ext4",MS_RDONLY|MS_NOEXEC|MS_NOSUID|MS_NODEV,"noload")){
			snprintf(path,sizeof(path),"%s/boot/kernel.img",work);
			if(realpath(path,real) && !strncmp(real,work,strlen(work)) && real[strlen(work)]=='/' && odr_kernel_file(real,model,root,why,sizeof(why))){
				bootable[count]=true;if(!found){def=count;found=true;}
				snprintf(path,sizeof(path),"%s/etc/image-version",work);
				if(realpath(path,real) && !strncmp(real,work,strlen(work)) && real[strlen(work)]=='/'){
					int im=open(real,O_RDONLY|O_NONBLOCK|O_NOFOLLOW);struct stat s;
					if(im>=0 && !fstat(im,&s) && S_ISREG(s.st_mode) && s.st_size<=32768 && (f=fdopen(im,"r"))){
						while(fgets(row,sizeof(row),f))if(!strncmp(row,"distro=",7)){char *v=row+7;v[strcspn(v,"\r\n")]=0;if(*v && strlen(v)<=38 && strspn(v,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 ._-")==strlen(v))snprintf(names[count],64,"Slot %u - %.38s",count+1,v);break;}
						fclose(f);
					}else if(im>=0)close(im);
				}
			}
			check(!umount(work),"cannot unmount inspected slot");
		}
		nums[count++]=i;
	}
	check(count && !strcmp(data,"mmcblk0p4"),"no supported Dream GPT image slots; Legacy/MBR has no slot menu");
	if(!found)def=count;
	char *menu=NULL;size_t len=0;f=open_memstream(&menu,&len);check(f!=NULL,"cannot generate menu");
	const char *video="logo=osd0,loaded,0x7f800000 vout=1080p50hz,enable hdmimode=1080p50hz fb_width=1280 fb_height=720 panel_type=lcd_4";
	fprintf(f,"details=0\ntimeout=5\nfb_pos=100,400\nfb_size=1080,300\ndefault=%u\n",def);
	for(unsigned i=0;i<count;i++){
		fprintf(f,"[%s]\ncmd=ext4load mmc 1:%u 1080000 /boot/kernel.img;bootm 1080000;\narg=${bootargs} root=/dev/mmcblk0p%u rootwait rw %s\n",names[i],nums[i],nums[i],video);
		printf("%u. %s (/dev/mmcblk0p%u) - %s%s\n",i+1,names[i],nums[i],bootable[i]?"bootable":"no verified kernel",def==i?" [default]":"");
	}
	printf("%u. Dreambox Recovery%s\nMenu timeout: 5 seconds.\n",count+1,def==count?" [default]":"");
	fprintf(f,"[Dreambox Recovery]\ncmd=imgread kernel recovery ${loadaddr} 0; bootm ${loadaddr};\narg=${bootargs} %s\n",video);check(!fclose(f),"cannot complete menu");
	struct stat st;check(odr_storage_device(data,&st) && !odr_storage_mounted(st.st_rdev),"Dream data partition is not free");
	snprintf(source,sizeof(source),"/dev/%s",data);
	check(!mount(source,work,"ext4",MS_RDONLY|MS_NODEV|MS_NOSUID|MS_NOEXEC,"noload"),"cannot read data partition");
	snprintf(path,sizeof(path),"%s/bootconfig.txt",work);char old[65],newsum[65],fingerprint[200];
	check(previous(path,old),"existing configuration cannot be backed up safely");odr_sha256_bytes((unsigned char *)menu,len,newsum);
	snprintf(fingerprint,sizeof(fingerprint),"%s %s %s",cid,old,newsum);check(!umount(work),"cannot unmount data partition");
	if(!apply){
		check(odr_config_save("/run/odr","menu-preview",fingerprint,strlen(fingerprint)),"cannot retain preview");
		puts(!strcmp(old,"missing")?"The missing bootconfig.txt can be recreated.":"The existing bootconfig.txt will be backed up before replacement.");
	}else{
		char ticket[256];int n=odr_config_load("/run/odr/menu-preview",ticket,sizeof(ticket));
		check(n==(int)strlen(fingerprint) && !memcmp(ticket,fingerprint,n),"storage or preview changed; preview again");
		check(!mount(source,work,"ext4",MS_NODEV|MS_NOSUID|MS_NOEXEC,""),"cannot open data partition for repair");
		char current[65];check(previous(path,current) && !strcmp(old,current),"existing configuration changed; preview again");
		int dir=open(work,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);check(dir>=0,"cannot access data directory");
		if(strcmp(old,"missing")){
			char backup[96];snprintf(backup,sizeof(backup),"bootconfig.before-repair-%.16s",old);
			if(linkat(dir,"bootconfig.txt",dir,backup,0)){check(errno==EEXIST,"cannot retain original file");char dst[256];snprintf(dst,sizeof(dst),"%s/%s",work,backup);check(previous(dst,current) && !strcmp(current,old),"backup filename is occupied");}
			check(!fsync(dir),"cannot sync backup");printf("Original saved as /data/%s\n",backup);
		}
		check(odr_config_save(work,"bootconfig.txt",menu,len) && !fsync(dir) && previous(path,current) && !strcmp(current,newsum),"cannot verify repaired configuration");close(dir);
		check(!umount(work),"cannot unmount repaired data partition");
		/* Refresh the RAM snapshot used by the local HDMI and web inventories. */
		odr_config_save("/run/odr","bootconfig.txt",menu,len);unlink("/run/odr/menu-preview");puts("Boot menu repaired and verified. No image was changed.");
	}
	free(menu);rmdir(work);close(lock);return 0;
}
