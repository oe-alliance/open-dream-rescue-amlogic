/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include "system-layout.h"
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
static void little(unsigned char *p,uint32_t v){for(unsigned i=0;i<4;i++)p[i]=v>>(8*i);}
static uint32_t be(const unsigned char *p){return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3];}
static void big(unsigned char *p,uint32_t v){p[0]=v>>24;p[1]=v>>16;p[2]=v>>8;p[3]=v;}
bool odr_sd_layout(struct odr_sd_layout *p,uint64_t sectors,unsigned n,uint32_t signature){
	if(!n || n>8 || !signature || sectors>UINT32_MAX || sectors<2097152)return false;
	memset(p,0,sizeof(*p));p->count=n;p->signature=signature;p->fat=(16+32*n)*2048;p->extended=8192+p->fat;
	p->limit=(sectors/2048-1)*2048;if(p->limit<=p->extended)return false;
	uint32_t span=(p->limit-p->extended)/n/2048*2048;if(span<2097152+2048)return false;
	for(unsigned i=0;i<n;i++){p->ebr[i]=p->extended+i*span;p->root[i]=p->ebr[i]+2048;p->size[i]=(i+1==n?p->limit:p->ebr[i]+span)-p->root[i];}
	return true;
}
static void entry(unsigned char *p,int type,uint32_t start,uint32_t count){
	memset(p,0,16);p[1]=p[5]=0xfe;p[2]=p[3]=p[6]=p[7]=0xff;p[4]=type;little(p+8,start);little(p+12,count);
}
void odr_sd_mbr(const struct odr_sd_layout *p,unsigned char b[512]){
	little(b+440,p->signature);memset(b+446,0,64);entry(b+446,0x0e,8192,p->fat);entry(b+462,0x0f,p->extended,p->limit-p->extended);b[510]=0x55;b[511]=0xaa;
}
void odr_sd_ebr(const struct odr_sd_layout *p,unsigned i,unsigned char b[512]){
	memset(b,0,512);entry(b+446,0x83,2048,p->size[i]);
	if(i+1<p->count)entry(b+462,0x0f,p->ebr[i+1]-p->extended,p->limit-p->ebr[i+1]);
	b[510]=0x55;b[511]=0xaa;
}
/* Only disable the known internal eMMC controller; never disable the SD
 * reader. Keep total size and all offsets in the image's DTB intact. */
bool odr_sd_dtb(unsigned char *d,size_t len){
	if(len<40 || len>1048576 || be(d)!=0xd00dfeed || be(d+4)!=len)return false;
	uint32_t pos=be(d+8),strings=be(d+12),sz=be(d+32),tree=be(d+36);
	if(pos<40 || pos>len || tree>len-pos || strings>len || sz>len-strings)return false;
	uint32_t end=pos+tree;int depth=0,seen=0;bool node=false,reg=false;unsigned char *status=NULL;
	while(pos+4<=end){uint32_t tag=be(d+pos);pos+=4;
		if(tag==1){unsigned char *z=memchr(d+pos,0,end-pos);if(!z)return false;
			if(++depth==2){node=!strcmp((char *)d+pos,"emmc@ffe07000");if(node)seen++;}
			pos=((uint32_t)(z-d)+4)&~3U;
		}else if(tag==2){if(depth==2)node=false;if(--depth<0)return false;}
		else if(tag==3){if(pos+8>end)return false;uint32_t n=be(d+pos),k=be(d+pos+4);pos+=8;
			if(n>end-pos || k>=sz || !memchr(d+strings+k,0,sz-k))return false;
			const char *name=(const char *)d+strings+k;
			if(node && depth==2 && !strcmp(name,"reg") && n==16 && !be(d+pos) && be(d+pos+4)==0xffe07000)reg=true;
			if(node && depth==2 && !strcmp(name,"status") && n==5 && !memcmp(d+pos,"okay",5))status=d+pos;
			pos=(pos+n+3)&~3U;
		}else if(tag==9){if(depth || seen!=1 || !reg || !status)return false;memcpy(status,"fail",5);return true;}
		else if(tag!=4)return false;
	}
	return false;
}
static uint32_t crc(const unsigned char *p,size_t n){uint32_t v=~0U;while(n--){v^=*p++;for(int i=0;i<8;i++)v=(v>>1)^((0U-(v&1))&0xedb88320U);}return ~v;}
bool odr_sd_boot_script(const char *model,unsigned slot,uint32_t signature,const char *path){
	if((strcmp(model,"one") && strcmp(model,"two")) || !slot || slot>8)return false;
	unsigned char b[1536]={0};int n=snprintf((char *)b+72,sizeof(b)-72,
		"echo 'ODR System SD: Dreambox %s, slot %u'\nsetenv bootcmd \"echo System SD boot failed\"\n"
		"setenv bootargs \"console=ttyS0,1000000 root=PARTUUID=%08x-%02x rootwait rootfstype=ext4 rw no_console_suspend\"\n"
		"if fatload mmc 0:1 ${dtb_mem_addr} dtb%u.dtb; then\n if fatload mmc 0:1 ${loadaddr} kernel%u.img; then bootm ${loadaddr}; fi\nfi\n",
		model,slot,signature,slot+4,slot+4,slot+4);
	if(n<=0 || (size_t)n>=sizeof(b)-72)return false;
	big(b,0x27051956);big(b+12,n+8);big(b+64,n);big(b+24,crc(b+64,n+8));b[28]=5;b[29]=22;b[30]=6;memcpy(b+32,"ODR System SD",13);big(b+4,crc(b,64));
	int fd=open(path,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600);
	if(fd<0)return false;
	bool ok=write(fd,b,n+72)==n+72 && !fsync(fd);return !close(fd) && ok;
}
