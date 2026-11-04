/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "mincrypt/sha.h"
#include "firmware.h"
#include "ota.h"
#include "sha256.h"

static int catalogue_parse(const char *text, size_t length, struct odr_firmware entries[ODR_FIRMWARE_MAX], char *error, size_t error_size, bool recovery)
{
	if(length>16384 || memchr(text,0,length))goto invalid;
	char *copy=strndup(text,length);if(!copy)goto invalid;
	int count=0;bool ok=true;char *lines=NULL;
	for(char *row=strtok_r(copy,"\r\n",&lines);row;row=strtok_r(NULL,"\r\n",&lines)) {
		while(*row==' ' || *row=='\t')row++;
		if(!*row || *row=='#')continue;
		char *save=NULL,*fields[5];unsigned int n=0;
		for(char *p=strtok_r(row," \t",&save);p;p=strtok_r(NULL," \t",&save)) {
			if(n==5){ok=false;break;}fields[n++]=p;
		}
		if(!ok || n!=5 || count>=ODR_FIRMWARE_MAX){ok=false;break;}
		bool boot=!strcmp(fields[0],"bootloader"),fp=!strcmp(fields[0],"frontprocessor");
		if((recovery ? strcmp(fields[0],"rescue") || count : (!boot && !fp)) || !*fields[1] || strlen(fields[1])>=32 ||
		   strspn(fields[1],"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-")!=strlen(fields[1]) ||
		   !*fields[2] || strlen(fields[2])>8 || strspn(fields[2],"0123456789")!=strlen(fields[2]) ||
		   strlen(fields[3])!=64 || strspn(fields[3],"0123456789abcdef")!=64 || !odr_http_url(fields[4])){ok=false;break;}
		uint64_t bytes=strtoull(fields[2],NULL,10);
		if(bytes<1024 || bytes>(recovery?32U*1024*1024:boot?4U*1024*1024:2U*1024*1024)){ok=false;break;}
		for(int i=0;i<count;i++)if(!strcmp(entries[i].type,fields[0]))ok=false;
		if(!ok)break;
		struct odr_firmware *entry=&entries[count++];memset(entry,0,sizeof(*entry));
		snprintf(entry->type,sizeof(entry->type),"%s",fields[0]);
		snprintf(entry->version,sizeof(entry->version),"%s",fields[1]);entry->bytes=bytes;
		snprintf(entry->sha256,sizeof(entry->sha256),"%s",fields[3]);
		snprintf(entry->url,sizeof(entry->url),"%s",fields[4]);
		SHA_CTX sha;SHA_init(&sha);
		for(unsigned int i=0;i<5;i++)SHA_update(&sha,fields[i],(int)strlen(fields[i])+1);
		const unsigned char *digest=SHA_final(&sha);
		for(unsigned int i=0;i<20;i++)snprintf(entry->id+2*i,3,"%02x",digest[i]);
	}
	free(copy);if(ok && count)return count;
invalid:
	snprintf(error,error_size,"Invalid firmware catalogue; expected TYPE VERSION BYTES SHA256 HTTPS_URL, one entry per type");return -1;
}

int odr_firmware_parse(const char *text,size_t length,struct odr_firmware entries[ODR_FIRMWARE_MAX],char *error,size_t error_size)
{
	return catalogue_parse(text,length,entries,error,error_size,false);
}

int odr_recovery_parse(const char *text,size_t length,struct odr_firmware entries[ODR_FIRMWARE_MAX],char *error,size_t error_size)
{
	return catalogue_parse(text,length,entries,error,error_size,true);
}

bool odr_firmware_checksum(const char *file, const struct odr_firmware *entry)
{
	int in=open(file,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);struct stat st;
	bool ok=in>=0 && !fstat(in,&st) && S_ISREG(st.st_mode) && st.st_size==(off_t)entry->bytes;
	char hash[65];
	ok=ok && odr_sha256_fd(in,0,entry->bytes,hash) && !strcmp(hash,entry->sha256);
	if(in>=0)close(in);
	return ok;
}
