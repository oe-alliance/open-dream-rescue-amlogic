/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "legacy-layout.h"
#include "layout-check.h"
#define MIB (1024ULL*1024)
#define COPY (256*1024)
static uint32_t le(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static uint64_t le64(const unsigned char *p){return le(p)|(uint64_t)le(p+4)<<32;}
static uint32_t be(const unsigned char *p){return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3];}

static bool mpt(const unsigned char *p,uint64_t bytes){
	const char *names[]={"bootloader","reserved","cache","env","recovery","boot","dreambox-rootfs","dreambox-data"};
	const unsigned start[]={0,36,108,116,132,204,ODR_ROOT_MIB,ODR_DATA_MIB},size[]={4,64,0,8,64,32,ODR_ROOT_SIZE_MIB,0},mask[]={0,0,0,0,1,1,1,4};
	if(memcmp(p,"MPT\0" "01.00.00\0",13) || le(p+16)!=8)return false;
	/* Amlogic 01.00.00 sums record zero once per partition. Independently
	 * verify every record: the original checksum doesn't cover the rest. */
	uint32_t sum=0;for(int i=0;i<40;i+=4)sum+=le(p+24+i);
	if(sum*8!=le(p+20))return false;
	for(int i=0;i<8;i++){
		const unsigned char *e=p+24+40*i;
		if(strncmp((const char *)e,names[i],16) || le64(e+24)!=start[i]*MIB ||
		   le64(e+16)!=(i==7?bytes-start[i]*MIB:size[i]*MIB) || le(e+32)!=mask[i])return false;
	}
	return true;
}
/* Check the actual four phandles used by the Dream DT, not just a string
 * somewhere in an unused Android partition node. */
static bool dream_dtb(const unsigned char *d){
	const char *names[]={"recovery","boot","dreambox-rootfs","dreambox-data"};
	const uint64_t sizes[]={64*MIB,32*MIB,ODR_ROOT_SIZE_MIB*MIB,UINT64_MAX};
	uint32_t total=be(d+4),off=be(d+8),strings=be(d+12),sz=be(d+32),tree=be(d+36);
	if(be(d)!=0xd00dfeed || total<40 || total>COPY-16 || off<40 || off>total || tree>total-off || strings>total || sz>total-strings)return false;
	if(le(d+COPY-16)!=0x447e41 || le(d+COPY-12)!=1)return false;
	uint32_t sum=0;for(size_t i=0;i<COPY-4;i+=4)sum+=le(d+i);if(sum!=le(d+COPY-4))return false;
	uint32_t end=off+tree,refs[4]={0},handles[4]={0},handle=0,num=0;uint64_t size=0;
	int depth=0,idx=-1;bool parts=false;
	while(off+4<=end){
		uint32_t tag=be(d+off);off+=4;
		if(tag==1){const unsigned char *z=memchr(d+off,0,end-off);if(!z)return false;
			depth++;if(depth==2)parts=!strcmp((const char *)d+off,"partitions");
			if(parts && depth==3){idx=-1;size=0;handle=0;}
			off=((uint32_t)(z-d)+4)&~3U;
		}else if(tag==2){
			if(parts && depth==3 && idx>=0){if(handles[idx] || !handle || size!=sizes[idx])return false;handles[idx]=handle;}
			if(depth==2)parts=false;
			if(--depth<0)return false;
		}else if(tag==3){if(off+8>end)return false;
			uint32_t n=be(d+off),pos=be(d+off+4);off+=8;if(n>end-off || pos>=sz || !memchr(d+strings+pos,0,sz-pos))return false;
			const char *name=(const char *)d+strings+pos;
			if(parts && depth==2 && n==4){
				if(!strcmp(name,"parts"))num=be(d+off);
				if(strlen(name)==6 && !memcmp(name,"part-",5) && name[5]>='0' && name[5]<='3')refs[name[5]-'0']=be(d+off);
			}else if(parts && depth==3){
				if(!strcmp(name,"phandle") && n==4)handle=be(d+off);
				if(!strcmp(name,"size") && n==8)size=(uint64_t)be(d+off)<<32|be(d+off+4);
				if(!strcmp(name,"pname"))for(int i=0;i<4;i++)if(n==strlen(names[i])+1 && !memcmp(d+off,names[i],n))idx=i;
			}
			off=(off+n+3)&~3U;
		}else if(tag==9)return depth==0 && num==4 && refs[0] && refs[1] && refs[2] && refs[3] && !memcmp(refs,handles,sizeof(refs));
		else if(tag!=4)return false;
	}
	return false;
}
const char *odr_legacy_plan(int fd,int boot,uint64_t bytes,unsigned char head[ODR_HEAD_BYTES]){
	if(bytes%MIB || bytes<(ODR_DATA_MIB+64)*MIB || bytes>65536*MIB || strcmp(odr_check_layout(fd,bytes/512,false),"gpt-both"))return "both matching GPT copies and supported capacity required";
	unsigned char p[512];
	if(pread(fd,p,512,0)!=512 || p[450]!=0xee || p[510]!=0x55 || p[511]!=0xaa)return "missing protective MBR";
	const char *labels[]={"u-boot-reserved","u-boot-env","recovery","dreambox-data"};const unsigned starts[]={4,116,132,256};
	for(int i=0;i<4;i++){
		if(pread(fd,p,128,1024+128*i)!=128 || le64(p+32)!=starts[i]*2048ULL || (i<3 && le64(p+40)+1!=starts[i+1]*2048ULL))return "unexpected Dream GPT extents";
		for(size_t j=0;j<=strlen(labels[i]);j++)if(p[56+2*j]!=labels[i][j] || p[57+2*j])return "unexpected Dream GPT partition name";
	}
	if(pread(fd,p,sizeof(p),36*MIB)!=sizeof(p) || !mpt(p,bytes))return "factory MPT missing or incompatible with this eMMC";
	unsigned char *pair=malloc(COPY*2);bool ok=pair && pread(fd,pair,COPY*2,40*MIB)==COPY*2 &&
		dream_dtb(pair) && dream_dtb(pair+COPY) && be(pair+4)==be(pair+COPY+4) && !memcmp(pair,pair+COPY,be(pair+4));
	free(pair);if(!ok)return "factory DTB copies or Dream partition definitions are invalid";
	if(pread(boot,head,ODR_HEAD_BYTES,0)!=ODR_HEAD_BYTES || memcmp(head,(unsigned char[512]){0},512))return "unrecognised boot0 prefix";
	unsigned char a[16384],b[16384];
	for(off_t at=ODR_HEAD_BYTES;at<4*(off_t)MIB;){
		size_t n=4*MIB-(uint64_t)at;if(n>sizeof(a))n=sizeof(a);
		if(pread(fd,a,n,at)!=(ssize_t)n || pread(boot,b,n,at)!=(ssize_t)n || memcmp(a,b,n))return "internal bootloader copies do not match outside GPT";
		at+=n;
	}
	return NULL;
}
