/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "rescue-update.h"
#include "kernel-image.h"
#include "sha256.h"
#include "progress.h"

bool odr_rescue_same(int fd,const struct odr_firmware *entry)
{
	char hash[65];
	return fd>=0 && entry->bytes>=2048 && entry->bytes<=32*1048576 &&
	       odr_sha256_fd(fd,0,entry->bytes,hash) && !strcmp(hash,entry->sha256);
}

bool odr_rescue_image(const char *file,const char *model,const char *vendor,const struct odr_firmware *entry)
{
	char error[256],path[256],a[65],b[65],h[2048];uint32_t page,k,r,d;
	if(strcmp(entry->type,"rescue") || !odr_firmware_checksum(file,entry) ||
	   !odr_kernel_file(file,model,"/dev/ram0",error,sizeof(error)))return false;
	int in=open(file,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);
	if(in<0)return false;
	bool ok=pread(in,h,sizeof(h),0)==sizeof(h);
	if(!ok || h[608]){close(in);return false;}
	memcpy(&page,h+36,4);memcpy(&k,h+8,4);memcpy(&r,h+16,4);memcpy(&d,h+24,4);
	unsigned boot=0,abi=0,init=0;
	char *save=NULL;
	for(char *s=strtok_r(h+64," \t\r\n",&save);s;s=strtok_r(NULL," \t\r\n",&save)){
		if(!strncmp(s,"odr.boot=",9)){boot++;if(strcmp(s,"odr.boot=internal"))ok=false;}
		if(!strncmp(s,"odr.sd_abi=",11)){abi++;if(strcmp(s,"odr.sd_abi=1"))ok=false;}
		if(!strncmp(s,"odr.model=",10) && strcmp(s+10,model))ok=false;
		if(!strncmp(s,"rdinit=",7)){init++;if(strcmp(s,"rdinit=/init"))ok=false;}
	}
	snprintf(path,sizeof(path),"%s/dream%s.dtb",vendor,model);
	int dtb=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW);struct stat st;
	off_t offset=page+((uint64_t)k+page-1)/page*page+((uint64_t)r+page-1)/page*page;
	ok=ok && boot==1 && abi==1 && init==1 && r && d && dtb>=0 && !fstat(dtb,&st) &&
	   S_ISREG(st.st_mode) && st.st_size==d && odr_sha256_fd(in,offset,d,a) &&
	   odr_sha256_fd(dtb,0,d,b) && !strcmp(a,b);
	if(dtb>=0)close(dtb);
	close(in);return ok;
}

static bool transfer(int fd,void *data,size_t size,bool write_data)
{
	char *p=data;
	for(size_t pos=0;pos<size;){
		size_t count=size-pos;if(count>262144)count=262144;
		ssize_t n=write_data?pwrite(fd,p+pos,count,(off_t)pos):pread(fd,p+pos,count,(off_t)pos);
		if(n<0 && errno==EINTR)continue;
		if(n<=0)return false;
		pos+=(size_t)n;
	}
	return true;
}

static bool flush_verify(int fd,bool block,uint64_t n,const char *want)
{
	char got[65];return !fsync(fd) && (!block || !ioctl(fd,BLKFLSBUF)) &&
	                    odr_sha256_fd(fd,0,n,got) && !strcmp(got,want);
}

bool odr_rescue_replace(int fd,int source,uint64_t n,const char *want)
{
	struct stat dst,src;uint64_t size=0;char hash[65],old[65];
	if(n<2048 || n>32*1048576 || fstat(source,&src) || !S_ISREG(src.st_mode) ||
	   src.st_size!=(off_t)n || fstat(fd,&dst))return false;
	bool block=S_ISBLK(dst.st_mode);
	if(block){if(ioctl(fd,BLKGETSIZE64,&size))return false;}
	else if(S_ISREG(dst.st_mode))size=dst.st_size;
	if(n>size)return false;
	uint8_t *image=malloc(n),*previous=malloc(n);
	bool ok=image && previous && transfer(source,image,n,false) && transfer(fd,previous,n,false);
	if(ok){
		odr_sha256_bytes(image,n,hash);ok=!strcmp(hash,want);
		if(ok && memcmp(image,previous,n)){
			odr_sha256_bytes(previous,n,old);
			struct odr_progress progress;odr_progress_begin(&progress,"firmwarewrite",0);
			ok=transfer(fd,image,n,true);
			odr_progress_begin(&progress,"firmwareverify",0);
			ok=ok && flush_verify(fd,block,n,want);
			if(!ok){
				bool restored=transfer(fd,previous,n,true) && flush_verify(fd,block,n,old);
				fprintf(stderr,"Update failed. Previous rescue bytes %s.\n",restored?"restored and verified":"could not be restored; use the Recovery SD");
			}
		}else if(ok)puts("This exact ODR build is already installed. No write performed.");
	}
	free(image);free(previous);return ok;
}
