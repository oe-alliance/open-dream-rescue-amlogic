/* SPDX-License-Identifier: GPL-3.0-only
 * Android v0 kernel container for a verified Dreambox root filesystem slot. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "mincrypt/sha.h"
#include "kernel-image.h"

static void little32(uint8_t *p,uint32_t v)
{
	for(unsigned int i=0;i<4;i++)p[i]=(uint8_t)(v>>(8*i));
}

static uint8_t *read_blob(const char *file,size_t limit,size_t *size)
{
	int fd=open(file,O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);struct stat st;
	if(fd<0)return NULL;
	if(fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_size<40 || (uint64_t)st.st_size>limit){close(fd);return NULL;}
	*size=(size_t)st.st_size;uint8_t *data=malloc(*size);size_t done=0;
	while(data && done<*size) {
		ssize_t n=read(fd,data+done,*size-done);
		if(n<0 && errno==EINTR)continue;
		if(n<=0)break;
		done+=(size_t)n;
	}
	close(fd);if(done!=*size){free(data);return NULL;}return data;
}

int main(int argc,char **argv)
{
	if(argc!=7 || strcmp(argv[1],"--pack")) {fputs("Usage: odr-kernel-pack --pack KERNEL_GZ DTB one|two ROOT_DEVICE NEW_OUTPUT\n",stderr);return 64;}
	unsigned int disk,partition;char extra,canonical[64];
	if(strcmp(argv[4],"one") && strcmp(argv[4],"two"))return 1;
	if(!strncmp(argv[5],"PARTUUID=",9)){
		const char *id=argv[5]+9;
		if(strlen(id)!=11 || strspn(id,"0123456789abcdef")!=8 || id[8]!='-' || strspn(id+9,"0123456789abcdef")!=2 ||
		   !strncmp(id,"00000000",8) || strtoul(id+9,NULL,16)<5 || strtoul(id+9,NULL,16)>12)return 1;
		snprintf(canonical,sizeof(canonical),"%s",argv[5]);
	}else{
		if(sscanf(argv[5],"/dev/mmcblk%up%u%c",&disk,&partition,&extra)!=2 || disk>32 || partition<5 || partition>128)return 1;
		snprintf(canonical,sizeof(canonical),"/dev/mmcblk%up%u",disk,partition);if(strcmp(canonical,argv[5]))return 1;
	}
	size_t kernel_size=0,dtb_size=0;uint8_t *kernel=read_blob(argv[2],31*1024*1024,&kernel_size),*dtb=read_blob(argv[3],1024*1024,&dtb_size);
	bool ok=kernel && dtb && kernel[0]==0x1f && kernel[1]==0x8b && !memcmp(dtb,"\xd0\x0d\xfe\xed",4) &&
	        (((uint32_t)dtb[4]<<24)|((uint32_t)dtb[5]<<16)|((uint32_t)dtb[6]<<8)|dtb[7])==dtb_size;
	size_t kernel_padded=(kernel_size+2047)/2048*2048,dtb_padded=(dtb_size+2047)/2048*2048,total=2048+kernel_padded+dtb_padded;
	uint8_t *image=ok && total<=32*1024*1024?calloc(1,total):NULL;char error[256]="Invalid kernel or device tree";
	if(image) {
		memcpy(image,"ANDROID!",8);little32(image+8,(uint32_t)kernel_size);little32(image+12,0x1080000);little32(image+20,0x4000000);
		little32(image+24,(uint32_t)dtb_size);little32(image+28,0x1000000);little32(image+32,0x100);little32(image+36,2048);
		snprintf((char *)image+48,16,"dream%s",argv[4]);
		snprintf((char *)image+64,512,"console=ttyS0,1000000 root=%s rootwait rootfstype=ext4 no_console_suspend",canonical);
		memcpy(image+2048,kernel,kernel_size);memcpy(image+2048+kernel_padded,dtb,dtb_size);
		SHA_CTX sha;SHA_init(&sha);SHA_update(&sha,kernel,(int)kernel_size);SHA_update(&sha,image+8,4);SHA_update(&sha,image+16,4);
		SHA_update(&sha,dtb,(int)dtb_size);SHA_update(&sha,image+24,4);memcpy(image+576,SHA_final(&sha),20);
		ok=odr_kernel_image(image,total,argv[4],canonical,error,sizeof(error));
		int fd=ok?open(argv[6],O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0644):-1;
		if(fd<0)ok=false;
		size_t done=0;
		while(ok && done<total) {
			ssize_t n=write(fd,image+done,total-done);
			if(n<0 && errno==EINTR)continue;
			if(n<=0){ok=false;break;}done+=(size_t)n;
		}
		if(fd>=0){if(ok && fsync(fd))ok=false;if(close(fd))ok=false;if(!ok)unlink(argv[6]);}
	} else ok=false;
	free(image);free(kernel);free(dtb);
	if(!ok){fprintf(stderr,"Kernel packing failed: %s (%s)\n",error,strerror(errno));return 1;}
	printf("Kernel container prepared for Dreambox %s and %s.\n",argv[4],canonical);return 0;
}
