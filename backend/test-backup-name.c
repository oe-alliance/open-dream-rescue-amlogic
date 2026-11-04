/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "backup-name.h"
int main(void)
{
	char name[ODR_BACKUP_NAME_SIZE];
	assert(odr_backup_name(name,"one",2,"OpenATV 8.1","image",1600000000));
	assert(!strcmp(name,"odr-dreamone-openatv-8.1-slot2-20200913-122640Z-image.tar.gz"));
	assert(odr_backup_name(name,"two",3,"Uploaded image","settings",0));
	assert(!strcmp(name,"odr-dreamtwo-slot3-undated-settings.tar.gz"));
	assert(odr_backup_name(name,"one",4,"Dreambox Image 3","image",1600000000));
	assert(!strstr(name,"dreambox-image"));
	assert(odr_backup_name(name,"one",1,"../bad\r\n\"header/label","image",1600000000));
	assert(strspn(name,"abcdefghijklmnopqrstuvwxyz0123456789.-Z")==strlen(name));
	assert(!odr_backup_name(name,"unknown",1,"x","image",0));
	assert(!odr_backup_name(name,"one",0,"x","image",0));
	assert(!odr_backup_name(name,"one",1,"x","wrong",0));
	puts("PASS backup filenames: model, slot label, UTC time, fallback and HTTP-safe characters");return 0;
}
