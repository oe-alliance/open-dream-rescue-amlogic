/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "bootconfig.h"
#include "config-file.h"
#include "image-store.h"
#include "kernel-image.h"
#include "slot-storage.h"
#include "progress.h"

static int run(char *const args[])
{
	pid_t child=fork();if(child<0)return -1;
	if(!child){execv(args[0],args);_exit(127);}
	int status;pid_t waited;do{waited=waitpid(child,&status,0);}while(waited<0 && errno==EINTR);
	return waited==child && WIFEXITED(status)?WEXITSTATUS(status):-1;
}

static bool card_identity(const char *slot,const char *expected)
{
	unsigned int disk,part;char extra,path[256],cid[64];
	if(strlen(expected)!=32 || strspn(expected,"0123456789abcdef")!=32 || sscanf(slot,"mmcblk%up%u%c",&disk,&part,&extra)!=2)return false;
	snprintf(path,sizeof(path),"/sys/class/block/mmcblk%u/device/cid",disk);
	FILE *file=fopen(path,"r");if(!file)return false;
	bool ok=fgets(cid,sizeof(cid),file)!=NULL;fclose(file);if(!ok)return false;
	cid[strcspn(cid,"\r\n")]=0;return !strcmp(cid,expected);
}

static bool mount_directory(const char *path)
{
	struct stat parent,child;
	if(mkdir(path,0700) && errno!=EEXIST)return false;
	return !stat("/run/odr",&parent) && !lstat(path,&child) && S_ISDIR(child.st_mode) && parent.st_dev==child.st_dev;
}

static bool copy_kernel(const char *source,const char *directory)
{
	char temporary[256],target[256],boot[256];
	snprintf(boot,sizeof(boot),"%s/boot",directory);struct stat st;
	if(lstat(boot,&st) || !S_ISDIR(st.st_mode))return false;
	snprintf(temporary,sizeof(temporary),"%s/boot/.odr-kernel.img",directory);
	snprintf(target,sizeof(target),"%s/boot/kernel.img",directory);
	/* The archive could contain this reserved name; remove the leaf only. */
	if(unlink(temporary) && errno!=ENOENT)return false;
	int input=open(source,O_RDONLY|O_NOFOLLOW|O_CLOEXEC),output=open(temporary,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0644);
	bool ok=input>=0 && output>=0;char buffer[65536];
	while(ok) {
		ssize_t size=read(input,buffer,sizeof(buffer));if(size<0 && errno==EINTR)continue;if(!size)break;
		if(size<0){ok=false;break;}
		for(size_t done=0;done<(size_t)size;) {
			ssize_t n=write(output,buffer+done,(size_t)size-done);if(n<0 && errno==EINTR)continue;
			if(n<=0){ok=false;break;}done+=(size_t)n;
		}
	}
	if(input>=0)close(input);
	if(output>=0){if(ok && fsync(output))ok=false;if(close(output))ok=false;}
	if(ok && rename(temporary,target))ok=false;
	int fd=open(boot,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
	if(fd<0)ok=false;else {if(ok && fsync(fd))ok=false;close(fd);}
	if(!ok)unlink(temporary);
	return ok;
}

int main(int argc,char **argv)
{
	setvbuf(stdout,NULL,_IOLBF,0);
	if(argc!=6 || strcmp(argv[1],"--flash") || strcmp(argv[5],"--confirmed")) {
		fputs("Usage: odr-image-install --flash IMAGE_ID SLOT EMMC_CID --confirmed\n",stderr);return 64;
	}
	char model[16],data[64],cid[33];unsigned int part=0;struct stat target,data_stat;
	bool legacy=!strcmp(argv[3],"dreambox-rootfs"),discovered;
	if(legacy){strcpy(data,"boot");discovered=odr_legacy_discover(false,model,cid)&&!strcmp(cid,argv[4]);}
	else discovered=odr_slot_discover(argv[3],&part,data,model)&&card_identity(argv[3],argv[4]);
	if(!discovered || !odr_storage_device(argv[3],&target) || !odr_storage_device(data,&data_stat) ||
	   target.st_rdev==data_stat.st_rdev || odr_storage_mounted(target.st_rdev) || odr_storage_mounted(data_stat.st_rdev)) {
		fputs("Image installation requires internal ODR, a verified Dream layout and eMMC identity, and unmounted destinations.\n",stderr);return 1;
	}
	int lock=open("/run/odr/job.lock",O_RDWR|O_CREAT|O_NOFOLLOW|O_CLOEXEC,0600);
	if(lock<0 || flock(lock,LOCK_EX|LOCK_NB) || !access("/run/odr/reboot-pending",F_OK)){fputs("Another recovery action or restart is active.\n",stderr);if(lock>=0)close(lock);return 1;}
	struct odr_image image;
	if(!odr_image_current(&image) || strcmp(image.id,argv[2]) || strcmp(image.model,model)){fputs("The checked image is missing, changed or belongs to another model.\n",stderr);close(lock);return 1;}
	const char *root_mount="/run/odr/flash-root",*data_mount="/run/odr/flash-data";
	char root_device[128],data_device[128],archive[256],kernel[256],dtb[256],packed[256],path[256],error[512]="Filesystem operation failed";
	snprintf(root_device,sizeof(root_device),"/dev/%s",argv[3]);snprintf(data_device,sizeof(data_device),"/dev/%s",data);
	const char *kernel_root=legacy?"/dev/mmcblk0p7":root_device;
	snprintf(archive,sizeof(archive),"%s/rootfs",image.directory);snprintf(kernel,sizeof(kernel),"%s/kernel.gz",image.directory);
	snprintf(dtb,sizeof(dtb),"%s/model.dtb",image.directory);snprintf(packed,sizeof(packed),"%s/slot-kernel.img",image.directory);
	bool ok=false,root_mounted=false,data_mounted=false,erased=false;
	struct odr_progress progress;odr_progress_begin(&progress,"checking",0);
	char input[65537],output[70000];int size,n;
	if(!mount_directory(root_mount) || !mount_directory(data_mount))goto done;
	int raw=open(root_device,O_RDONLY|O_EXCL|O_NOFOLLOW|O_CLOEXEC);uint64_t capacity=0;
	bool exclusive=raw>=0 && !ioctl(raw,BLKGETSIZE64,&capacity);if(raw>=0)close(raw);
	if(!exclusive || image.expanded+image.expanded/5+128ULL*1024*1024>capacity){snprintf(error,sizeof(error),"Selected slot is busy or too small for this image");goto done;}
	if(!legacy){
	if(mount(data_device,data_mount,"ext4",MS_RDONLY|MS_NODEV|MS_NOSUID|MS_NOEXEC,"noload"))goto done;
	data_mounted=true;snprintf(path,sizeof(path),"%s/bootconfig.txt",data_mount);size=odr_config_load(path,input,sizeof(input));
	if(size<0 || odr_bootconfig_install(input,(size_t)size,part,root_device,image.name,output,sizeof(output),error,sizeof(error))<0)goto done;
	if(umount(data_mount))goto done;
	data_mounted=false;
	}else{
		int boot=open("/dev/boot",O_RDONLY|O_EXCL|O_NOFOLLOW|O_CLOEXEC);struct stat s;uint64_t bytes=0;
		bool available=boot>=0&&!fstat(boot,&s)&&s.st_rdev==data_stat.st_rdev&&!ioctl(boot,BLKGETSIZE64,&bytes)&&bytes==32*1048576;
		if(boot>=0)close(boot);
		if(!available){snprintf(error,sizeof(error),"Legacy kernel partition is busy or unavailable");goto done;}
	}
	unlink(packed);
	char *pack[]={"/usr/sbin/odr-kernel-pack","--pack",kernel,dtb,model,(char *)kernel_root,packed,NULL};
	if(run(pack) || !odr_kernel_file(packed,model,kernel_root,error,sizeof(error)))goto done;
	/* The final identity/mount checks immediately precede the only formatter. */
	if((legacy?(!odr_legacy_discover(false,model,cid)||strcmp(cid,argv[4])):!card_identity(argv[3],argv[4])) || odr_storage_mounted(target.st_rdev) || odr_storage_mounted(data_stat.st_rdev))goto done;
	printf("Formatting the confirmed image slot %s...\n",root_device);erased=true;
	odr_progress_begin(&progress,"formatting",0);
	char *format[]={"/usr/sbin/mkfs.ext4","-F","-b","4096","-I","256","-m","0","-L",legacy?"dreambox-rootfs":"rootfs","-O","^64bit,^metadata_csum,^metadata_csum_seed,^orphan_file","-E","lazy_itable_init=0,lazy_journal_init=0",root_device,NULL};
	if(run(format))goto done;
	if(mount(root_device,root_mount,"ext4",MS_NODEV|MS_NOSUID|MS_NOEXEC,""))goto done;
	root_mounted=true;
	char *extract[]={"/usr/sbin/odr-image-archive","--extract",archive,(char *)root_mount,NULL};
	char *verify[]={"/usr/sbin/odr-image-archive","--verify",archive,(char *)root_mount,NULL};
	puts("Extracting the image and verifying its files...");odr_progress_begin(&progress,"extracting",0);
	if(run(extract))goto done;
	odr_progress_begin(&progress,"verifying",0);if(run(verify))goto done;
	odr_progress_begin(&progress,"finalizing",0);
	if(!copy_kernel(packed,root_mount))goto done;
	snprintf(path,sizeof(path),"%s/boot/kernel.img",root_mount);if(!odr_kernel_file(path,model,kernel_root,error,sizeof(error)))goto done;
	if(umount(root_mount))goto done;
	root_mounted=false;
	char *fsck[]={"/usr/sbin/e2fsck","-fn",root_device,NULL};if(run(fsck))goto done;
	if(mount(root_device,root_mount,"ext4",MS_RDONLY|MS_NODEV|MS_NOSUID|MS_NOEXEC,"noload"))goto done;
	root_mounted=true;
	if(!odr_kernel_file(path,model,kernel_root,error,sizeof(error)))goto done;
	if(umount(root_mount))goto done;
	root_mounted=false;
	if(legacy){
		if(!odr_legacy_discover(false,model,cid)||strcmp(cid,argv[4])||odr_storage_mounted(target.st_rdev))goto done;
		puts("Writing and verifying the Android kernel in the Legacy boot partition...");
		ok=odr_legacy_kernel(packed,true);if(!ok)snprintf(error,sizeof(error),"Legacy boot partition write or readback failed");
		goto done;
	}
	if(!card_identity(argv[3],argv[4]) || odr_storage_mounted(data_stat.st_rdev) || mount(data_device,data_mount,"ext4",MS_NODEV|MS_NOSUID|MS_NOEXEC,""))goto done;
	data_mounted=true;snprintf(path,sizeof(path),"%s/bootconfig.txt",data_mount);size=odr_config_load(path,input,sizeof(input));
	if(size<0)goto done;
	n=odr_bootconfig_install(input,(size_t)size,part,root_device,image.name,output,sizeof(output),error,sizeof(error));
	if(n<0 || !odr_config_save(data_mount,"bootconfig.odr.previous",input,(size_t)size) || !odr_config_save(data_mount,"bootconfig.txt",output,(size_t)n))goto done;
	int directory=open(data_mount,O_RDONLY|O_DIRECTORY|O_CLOEXEC);if(directory<0)goto done;
	ok=fsync(directory)==0;close(directory);
	if(ok && !odr_config_save("/run/odr","bootconfig.txt",output,(size_t)n))puts("The image is installed, but the displayed slot names could not be refreshed.");
done:
	if(root_mounted && umount(root_mount))ok=false;
	if(data_mounted && umount(data_mount))ok=false;
	unlink(packed);close(lock);
	if(!ok){fprintf(stderr,"Installation failed: %s (%s). %s\n",error,strerror(errno),erased?"The selected slot may be incomplete; install it again before starting it.":"The selected slot has not been formatted.");return 1;}
	puts(legacy?"Internal image and raw boot kernel verified. Select Start to boot the installed image.":"Image and slot kernel verified. Boot defaults are preserved. Select Start when you want to reboot.");return 0;
}
