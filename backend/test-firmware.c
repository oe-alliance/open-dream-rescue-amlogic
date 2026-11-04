/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "rescue-update.h"
#include "firmware.h"
#include "sha256.h"

static int parse(const char *text,struct odr_firmware entries[ODR_FIRMWARE_MAX])
{
	char error[256];return odr_firmware_parse(text,strlen(text),entries,error,sizeof(error));
}

static void rescue_fixture(const char *file,const char *model,const char *vendor,bool internal)
{
	struct stat st;struct odr_firmware e={.type="rescue"};
	int fd=open(file,O_RDONLY);assert(fd>=0 && !fstat(fd,&st));e.bytes=st.st_size;
	assert(odr_sha256_fd(fd,0,e.bytes,e.sha256));close(fd);
	assert(odr_rescue_image(file,model,vendor,&e)==internal);
	assert(!odr_rescue_image(file,!strcmp(model,"one")?"two":"one",vendor,&e));
	e.sha256[0]=e.sha256[0]=='0'?'1':'0';assert(!odr_rescue_image(file,model,vendor,&e));
}

int main(int argc,char **argv)
{
	if(argc==5){
		rescue_fixture(argv[1],argv[2],argv[3],!strcmp(argv[4],"internal"));
		puts("PASS ODR target profile, board DTB and SHA-256 using built boot image");return 0;
	}
	struct odr_firmware entries[ODR_FIRMWARE_MAX];
	const char *row="frontprocessor 1.15 560058 cdc3043abb9be9fdf81f4a5e06d609735721c6c004555af0a0f82b2e22aafb63 https://example.org/one.hex\n";
	assert(parse(row,entries)==1);assert(!strcmp(entries[0].type,"frontprocessor"));assert(entries[0].bytes==560058);
	char id[41];strcpy(id,entries[0].id);assert(parse(row,entries)==1 && !strcmp(id,entries[0].id));
	char text[2048];snprintf(text,sizeof(text),"# ODR firmware catalogue v1\r\n%sbootloader original 1655296 430990893f1de7984a017767ab6bc4a9086ed429a45d15930ace1773914c7fda https://example.org/one.bin\r\n",row);
	assert(parse(text,entries)==2);
	snprintf(text,sizeof(text),"%s%s",row,row);assert(parse(text,entries)<0);
	strcpy(text,row);memcpy(text,"unknownxxxxxxx",14);assert(parse(text,entries)<0);
	strcpy(text,row);char *url=strstr(text,"https:");memmove(url+4,url+5,strlen(url+5)+1);assert(parse(text,entries)<0);
	strcpy(text,row);strcat(text,"extra fields\n");assert(parse(text,entries)<0);
	strcpy(text,row);*strstr(text,"cdc304")='g';assert(parse(text,entries)<0);
	strcpy(text,row);memcpy(strstr(text,"560058"),"999999",6);assert(parse(text,entries)==1 && strcmp(id,entries[0].id));
	strcpy(text,row);memcpy(strstr(text,"560058"),"000000",6);assert(parse(text,entries)<0);
	snprintf(text,sizeof(text),"frontprocessor 1.15 560058 %064d https://name:secret@example.org/a\n",0);assert(parse(text,entries)<0);
	char error[256];assert(odr_firmware_parse("a\0b",3,entries,error,sizeof(error))<0);
	const char *rescue="rescue 1.0 24846336 0000000000000000000000000000000000000000000000000000000000000000 https://example.org/odr.bootimg\n";
	assert(odr_recovery_parse(rescue,strlen(rescue),entries,error,sizeof(error))==1 && entries[0].bytes==24846336);
	assert(parse(rescue,entries)<0); /* Never expose rescue to a firmware programming path. */
	assert(odr_recovery_parse(row,strlen(row),entries,error,sizeof(error))<0);
	snprintf(text,sizeof(text),"%s%s",rescue,rescue);assert(odr_recovery_parse(text,strlen(text),entries,error,sizeof(error))<0);
	strcpy(text,rescue);memcpy(strstr(text,"24846336"),"33554433",8);assert(odr_recovery_parse(text,strlen(text),entries,error,sizeof(error))<0);
	char name[]="/tmp/odr-firmware-test-XXXXXX";int fd=mkstemp(name);assert(fd>=0);
	unsigned char bytes[2048];memset(bytes,0x5a,sizeof(bytes));assert(write(fd,bytes,sizeof(bytes))==sizeof(bytes));
	struct odr_firmware entry={.bytes=sizeof(bytes)};odr_sha256_bytes(bytes,sizeof(bytes),entry.sha256);
	assert(odr_firmware_checksum(name,&entry));bytes[0]^=1;assert(pwrite(fd,bytes,1,0)==1);assert(!odr_firmware_checksum(name,&entry));
	assert(!ftruncate(fd,1024));assert(!odr_firmware_checksum(name,&entry));
	memset(bytes,0x83,sizeof(bytes));assert(pwrite(fd,bytes,sizeof(bytes),0)==sizeof(bytes));
	char target[]="/tmp/odr-part-test-XXXXXX";int part=mkstemp(target);assert(part>=0);
	unsigned char sentinel=0xea;assert(pwrite(part,&sentinel,1,sizeof(bytes))==1);
	assert(!odr_rescue_replace(part,fd,sizeof(bytes),entry.sha256)); /* stale source */
	unsigned char check=3;assert(pread(part,&check,1,0)==1 && !check);
	odr_sha256_bytes(bytes,sizeof(bytes),entry.sha256);
	assert(odr_rescue_replace(part,fd,sizeof(bytes),entry.sha256) && odr_rescue_same(part,&entry));
	assert(pread(part,&check,1,sizeof(bytes))==1 && check==sentinel);
	assert(odr_rescue_replace(part,fd,sizeof(bytes),entry.sha256)); /* identical: no write */
	assert(!ftruncate(part,1024) && !odr_rescue_replace(part,fd,sizeof(bytes),entry.sha256));
	close(part);unlink(target);close(fd);unlink(name);
	puts("PASS firmware catalogue types/limits/identity/HTTPS and complete size/SHA-256 verification");return 0;
}
