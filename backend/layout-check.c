/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include <string.h>
#include <unistd.h>
#include "layout-check.h"
static uint32_t u32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static uint64_t u64(const unsigned char *p){return u32(p)|(uint64_t)u32(p+4)<<32;}
static uint32_t crc(const unsigned char *p,size_t len){
	uint32_t n=~0u;while(len--){n^=*p++;for(int i=0;i<8;i++)n=(n>>1)^((0u-(n&1))&0xedb88320u);}return ~n;
}
struct copy { unsigned char hdr[512],entries[16384]; };
static int verify(int fd,uint64_t pos,uint64_t peer,struct copy *c,uint64_t sectors){
	unsigned char *h=c->hdr;
	if(pread(fd,h,512,(off_t)(pos*512))!=512)return -1;
	if(memcmp(h,"EFI PART",8))return 0;
	uint32_t sum=u32(h+16),len=u32(h+12);memset(h+16,0,4);
	uint64_t arr=pos==1?2:sectors-33;
	if(u32(h+8)!=65536 || len!=92 || crc(h,len)!=sum || u64(h+24)!=pos || u64(h+32)!=peer ||
	   u64(h+40)<34 || u64(h+48)>=sectors-33 || u64(h+40)>u64(h+48) || u64(h+72)!=arr || u32(h+80)!=128 || u32(h+84)!=128)return 1;
	if(pread(fd,c->entries,sizeof(c->entries),(off_t)(arr*512))!=(ssize_t)sizeof(c->entries))return -1;
	return crc(c->entries,sizeof(c->entries))==u32(h+88)?2:1;
}
const char *odr_check_layout(int fd,uint64_t sectors,bool legacy_nodes){
	if(sectors<80 || sectors>INT64_MAX/512)return "unreadable";
	struct copy a,b;int x=verify(fd,1,sectors-1,&a,sectors),y=verify(fd,sectors-1,1,&b,sectors);
	if(x<0||y<0)return "unreadable";
	if(x==2&&y==2)return !memcmp(a.hdr+40,b.hdr+40,32)&&!memcmp(a.entries,b.entries,sizeof(a.entries))?"gpt-both":"gpt-conflict";
	if(x==2)return "gpt-primary-only";
	if(y==2)return "gpt-backup-only";
	unsigned char mbr[512];if(pread(fd,mbr,sizeof(mbr),0)!=(ssize_t)sizeof(mbr))return "unreadable";
	if(x||y||(mbr[450]==0xee&&mbr[510]==0x55&&mbr[511]==0xaa))return "gpt-damaged";
	unsigned char mpt[4];if(legacy_nodes && pread(fd,mpt,4,36*1048576)==4&&!memcmp(mpt,"MPT\0",4))return "legacy";
	return "unknown";
}
