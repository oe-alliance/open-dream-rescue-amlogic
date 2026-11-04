/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "service-mode.h"

/* This is a local service-menu gesture, not network authentication. */
bool odr_service_code(FILE *identity,const char *digits)
{
	if(!digits || strlen(digits)!=4 || strspn(digits,"0123456789")!=4)return false;
	char buf[256],code[5]="0112";
	if(identity)while(fgets(buf,sizeof(buf),identity)){
		if(strncmp(buf,"serial=",7))continue;
		char *v=buf+7;v[strcspn(v,"\r\n")]=0;size_t n=strlen(v);
		if(n && n<=20 && strspn(v,"0123456789")==n && strspn(v,"0")!=n){
			memcpy(code,"0000",4);size_t k=n>4?4:n;memcpy(code+4-k,v+n-k,k);
		}
		break;
	}
	return (!identity || !ferror(identity)) && !strcmp(code,digits);
}

static bool read_value(const char *path,char *s,size_t n){
	FILE *f=fopen(path,"r");if(!f)return false;
	bool ok=fgets(s,n,f)!=NULL;fclose(f);if(ok)s[strcspn(s,"\r\n")]=0;return ok;
}
static bool context(char binding[80],const char *expected){
	char profile[32],disk[64],card[64],cached[64],type[16],reader[24];
	if(!read_value("/run/odr/boot-profile",profile,sizeof(profile)) || strcmp(profile,"sd-recovery") ||
	   !read_value("/run/odr/recovery-card",reader,sizeof(reader)) || strcmp(reader,"mmcblk1") ||
	   !read_value("/sys/block/mmcblk0/device/type",type,sizeof(type)) || strcmp(type,"MMC") ||
	   !read_value("/sys/block/mmcblk1/device/type",type,sizeof(type)) || strcmp(type,"SD") ||
	   !read_value("/sys/block/mmcblk0/device/cid",disk,sizeof(disk)) || strlen(disk)!=32 || strspn(disk,"0123456789abcdef")!=32 ||
	   !read_value("/sys/block/mmcblk1/device/cid",card,sizeof(card)) || strlen(card)!=32 || strspn(card,"0123456789abcdef")!=32 ||
	   !read_value("/run/odr/recovery-card-cid",cached,sizeof(cached)) || strcmp(card,cached) || !strcmp(card,disk) ||
	   (expected && strcmp(expected,disk)))return false;
	snprintf(binding,80,"%.32s %.32s",disk,card);return true;
}
bool odr_service_active(const char *expected){
	char saved[80],binding[80];return context(binding,expected) && read_value("/run/odr/legacy-service",saved,sizeof(saved)) && !strcmp(saved,binding);
}
bool odr_service_unlock(const char *digits){
	char binding[80],tmp[]="/run/odr/service-XXXXXX";
	if(geteuid() || !context(binding,NULL) || access("/run/odr/identity-checked",F_OK))return false;
	FILE *f=fopen("/run/odr/device-identity","r");bool ok=odr_service_code(f,digits);if(f)fclose(f);
	if(!ok)return false;
	int fd=mkstemp(tmp);if(fd<0)return false;
	ok=dprintf(fd,"%s\n",binding)>0;if(close(fd))ok=false;
	if(ok && !rename(tmp,"/run/odr/legacy-service"))return true;
	unlink(tmp);return false;
}
