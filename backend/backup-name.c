/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <string.h>
#include "backup-name.h"

bool odr_backup_name(char output[ODR_BACKUP_NAME_SIZE],const char *model,unsigned int slot,const char *label,const char *kind,time_t when)
{
	if((strcmp(model,"one") && strcmp(model,"two")) || !slot || slot>64 || (strcmp(kind,"image") && strcmp(kind,"settings")))return false;
	char name[65]="",date[32]="undated";size_t used=0;bool separator=false;
	/* Labels are user-controlled. Emit only safe ASCII for an HTTP filename. */
	if(strcmp(label,"Uploaded image") && strncmp(label,"Dreambox Image ",15)) {
		for(const unsigned char *p=(const unsigned char *)label;*p && used<sizeof(name)-2;p++) {
			unsigned char c=*p;if(c>='A' && c<='Z')c=(unsigned char)(c+'a'-'A');
			if((c>='a' && c<='z') || (c>='0' && c<='9') || c=='.') {
				if(separator && used)name[used++]='-';
				name[used++]=(char)c;separator=false;
			} else separator=true;
		}
	}
	name[used]=0;struct tm utc;
	if(gmtime_r(&when,&utc) && utc.tm_year>=120 && utc.tm_year<=199)strftime(date,sizeof(date),"%Y%m%d-%H%M%SZ",&utc);
	int length=snprintf(output,ODR_BACKUP_NAME_SIZE,"odr-dream%s-%s%sslot%u-%s-%s.tar.gz",model,name,*name?"-":"",slot,date,kind);
	return length>0 && length<ODR_BACKUP_NAME_SIZE;
}
