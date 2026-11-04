/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "device-model.h"
#include "firmware.h"
#include "kernel-image.h"
#include "rescue-update.h"
#include "sha256.h"
#include "slot-storage.h"

int odr_image_nrf(int argc,char **argv);
static void require(int ok,const char *why){if(!ok){fprintf(stderr,"Stopped: %s\n",why);exit(1);}}
static const char *dtb(const char *model){
	return !strcmp(model,"one")?"5f11f15ce857aea120722f395852fb3f0bfaf4bd06e01c4f288676b985358e55":
	       !strcmp(model,"two")?"646322a8f1243534e739c94cf02d4c9e6fadbfbd7946dc12f01a5c123dcfb3d6":NULL;
}
static int image(const char *path,const char *model,const char *size,const char *digest,struct odr_firmware *entry){
	struct stat s;char h[2048],hash[65],err[160]="Invalid rescue image";uint32_t k,r,d,page;
	require(dtb(model) && strlen(size)<=8 && *size && strspn(size,"0123456789")==strlen(size) &&
	        strlen(digest)==64 && strspn(digest,"0123456789abcdef")==64,"invalid model, size or SHA-256");
	entry->bytes=strtoull(size,NULL,10);strcpy(entry->sha256,digest);
	int fd=open(path,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);
	require(fd>=0 && !fstat(fd,&s) && S_ISREG(s.st_mode) && s.st_size>=2048 && s.st_size<=32*1048576 &&
	        (uint64_t)s.st_size==entry->bytes && odr_sha256_fd(fd,0,entry->bytes,hash) && !strcmp(hash,digest),"rescue download size or SHA-256 mismatch");
	require(odr_kernel_file(path,model,"/dev/ram0",err,sizeof(err)),err);
	require(pread(fd,h,sizeof(h),0)==sizeof(h) && !h[608] && memchr(h+64,0,512),"invalid Android command line");
	int profile=0,abi=0,init=0;char *save=NULL;
	for(char *p=strtok_r(h+64," \t\r\n",&save);p;p=strtok_r(NULL," \t\r\n",&save)){
		if(!strncmp(p,"odr.boot=",9)){require(!strcmp(p,"odr.boot=internal"),"expected internal ODR (not Recovery SD)");profile++;}
		if(!strncmp(p,"odr.sd_abi=",11)){require(!strcmp(p,"odr.sd_abi=1"),"unsupported ODR ABI");abi++;}
		if(!strncmp(p,"rdinit=",7)){require(!strcmp(p,"rdinit=/init"),"invalid rescue init");init++;}
		if(!strncmp(p,"odr.model=",10))require(!strcmp(p+10,model),"wrong model in command line");
	}
	memcpy(&k,h+8,4);memcpy(&r,h+16,4);memcpy(&d,h+24,4);memcpy(&page,h+36,4);
	uint64_t at=page+((uint64_t)k+page-1)/page*page+((uint64_t)r+page-1)/page*page;
	require(profile==1 && init==1 && abi==1 && r && d && at+d<=entry->bytes && odr_sha256_fd(fd,at,d,hash) && !strcmp(hash,dtb(model)),"incorrect internal boot profile or model-specific Dream DTB");
	return fd;
}
/* Back up the whole bounded partition, including the bytes beyond the Android
 * image. Publish the filename only after the backup itself has been read back. */
static void backup(int target,uint64_t bytes,const char *dir,const char *model){
	char name[160],stamp[32],hash[65],old[65];time_t now=time(NULL);struct tm tm;
	require(gmtime_r(&now,&tm) && strftime(stamp,sizeof(stamp),"%Y%m%d-%H%M%S",&tm),"cannot timestamp backup");
	int base=open(dir,O_DIRECTORY|O_RDONLY|O_NOFOLLOW|O_CLOEXEC);require(base>=0,"cannot open backup directory");
	snprintf(name,sizeof(name),"dream%s-rescue-%s-%ld",model,stamp,(long)getpid());
	require(!mkdirat(base,name,0700),"cannot create a new backup directory");
	int folder=openat(base,name,O_DIRECTORY|O_RDONLY|O_NOFOLLOW|O_CLOEXEC);
	int out=folder<0?-1:openat(folder,"recovery.partial",O_RDWR|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
	require(out>=0,"cannot create original recovery backup");
	unsigned char b[65536];bool ok=true;
	for(uint64_t at=0;ok && at<bytes;){size_t n=bytes-at>sizeof(b)?sizeof(b):(size_t)(bytes-at);
		ok=pread(target,b,n,at)==(ssize_t)n && write(out,b,n)==(ssize_t)n;at+=n;}
	ok=ok && !fsync(out) && odr_sha256_fd(out,0,bytes,hash) && odr_sha256_fd(target,0,bytes,old) && !strcmp(hash,old);
	if(close(out))ok=false;
	if(!ok){unlinkat(folder,"recovery.partial",0);close(folder);unlinkat(base,name,AT_REMOVEDIR);require(0,"cannot save and verify the original rescue; check free space, no flash write started");}
	require(!renameat(folder,"recovery.partial",folder,"recovery.bin"),"cannot publish the verified backup");
	int sum=openat(folder,"SHA256SUMS",O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
	require(sum>=0 && dprintf(sum,"%s  recovery.bin\n",hash)>0 && !fsync(sum) && !close(sum) && !fsync(folder) && !fsync(base),"cannot persist backup metadata; no flash write started");
	printf("Original recovery backup verified: %s/%s/recovery.bin\n",dir,name);close(folder);close(base);
}
int main(int argc,char **argv){
	setvbuf(stdout,NULL,_IOLBF,0);
	if(argc>=2 && !strcmp(argv[1],"nrf"))return odr_image_nrf(argc-1,argv+1);
	if(argc<2)return 64;
	bool inspect=!strcmp(argv[1],"inspect"),apply=!strcmp(argv[1],"apply");
	if(!inspect && !apply && strcmp(argv[1],"check"))return 64;
	if(argc!=(inspect?6:apply?8:7))return 64;
	struct odr_firmware entry={0};int src=image(argv[3],argv[2],argv[4],argv[5],&entry);
	if(inspect){close(src);return 0;}
	char model[16];require(odr_device_model(model) && !strcmp(model,argv[2]),"detected receiver model has changed");
	int target=odr_running_rescue_open(argv[6],apply);require(target>=0,"cannot identify an unused internal Dream recovery partition (GPT or original Legacy); run as root from an installed image");
	uint64_t n=0;require(!ioctl(target,BLKGETSIZE64,&n) && n>=entry.bytes && n<=124ULL*1048576,"unexpected recovery partition size");
	if(odr_rescue_same(target,&entry)){puts("This exact ODR is already installed. No recovery write needed.");}
	else if(!apply){printf("Internal rescue update available. Verified backup will need %llu MiB.\n",(unsigned long long)n/1048576);}
	else{
		backup(target,n,argv[7],model);
		sigset_t signals;sigemptyset(&signals);sigaddset(&signals,SIGINT);sigaddset(&signals,SIGHUP);sigaddset(&signals,SIGTERM);sigaddset(&signals,SIGQUIT);
		require(!sigprocmask(SIG_BLOCK,&signals,NULL),"cannot protect the write against terminal interruptions");
		puts("Writing and verifying the internal rescue. Keep power connected.");
		require(odr_rescue_replace(target,src,entry.bytes,entry.sha256),"could not verify the rescue update; see write/rollback result above");
		puts("Internal ODR written and verified.");
	}
	close(src);close(target);return 0;
}
