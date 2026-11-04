/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "system-layout.h"
static uint32_t field(unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
int main(int argc,char **argv){
	struct odr_sd_layout p;unsigned char b[512];assert(argc==2);
	for(unsigned count=1;count<=8;count++){
		assert(odr_sd_layout(&p,64000000,count,0x12345678));memset(b,0xa5,512);odr_sd_mbr(&p,b);
		assert(b[439]==0xa5 && field(b+440)==0x12345678 && field(b+454)==8192 && field(b+458)+8192==p.extended && b[510]==0x55 && b[511]==0xaa);
		for(unsigned i=0;i<count;i++){odr_sd_ebr(&p,i,b);assert(p.ebr[i]+field(b+454)==p.root[i] && field(b+458)==p.size[i] && p.size[i]>=2097152);
			assert(p.root[i]+p.size[i]==(i+1<count?p.ebr[i+1]:p.limit));if(i+1<count)assert(field(b+470)+p.extended==p.ebr[i+1]);else assert(!b[466]);}
	}
	assert(!odr_sd_layout(&p,4000000,4,1) && !odr_sd_layout(&p,64000000,9,1) && !odr_sd_layout(&p,64000000,1,0));
	for(int i=0;i<2;i++){
		char path[512];snprintf(path,sizeof(path),"%s/dream%s.dtb",argv[1],i?"two":"one");FILE *f=fopen(path,"rb");assert(f);
		unsigned char a[128*1024],b0[sizeof(a)];size_t n=fread(a,1,sizeof(a),f);fclose(f);memcpy(b0,a,n);
		assert(odr_sd_dtb(a,n));int diff=0;for(size_t j=0;j<n;j++)if(a[j]!=b0[j])diff++;assert(diff==4 && !odr_sd_dtb(b0,n-1));
	}
	puts("PASS System SD: FIP sector preservation, 1..8 bounded slots, EBR traversal, insufficient space, both model DTBs");
}
