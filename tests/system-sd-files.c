/* SPDX-License-Identifier: GPL-3.0-only. File-only boot media fixture. */
#define _GNU_SOURCE
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "system-layout.h"
int main(int n,char **v){
	assert(n==4);struct odr_sd_layout p;unsigned char *fip=malloc(4194304),b[512],dt[131072];assert(fip);
	FILE *f=fopen(v[1],"rb");assert(f && fread(fip,1,4194304,f)==4194304 && !fclose(f));
	f=fopen(v[2],"rb");assert(f);size_t len=fread(dt,1,sizeof(dt),f);assert(!fclose(f) && odr_sd_dtb(dt,len));f=fopen("system.dtb","wx");assert(f && fwrite(dt,1,len,f)==len && !fclose(f));
	assert(odr_sd_layout(&p,7000000,2,0x12345678));odr_sd_mbr(&p,fip);
	int fd=open("system.img",O_RDWR|O_CREAT|O_EXCL,0600);assert(fd>=0 && !ftruncate(fd,7000000LL*512) && pwrite(fd,fip,4194304,0)==4194304);
	for(unsigned i=0;i<p.count;i++){odr_sd_ebr(&p,i,b);assert(pwrite(fd,b,512,(off_t)p.ebr[i]*512)==512);}
	assert(!close(fd) && odr_sd_boot_script(v[3],1,p.signature,"autoexec.img"));printf("%u\n",p.root[0]);free(fip);
}
