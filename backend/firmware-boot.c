/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "firmware-boot.h"
#include "sha256.h"

struct identity { const char *model; size_t size; const char *hash; bool current; };
/* Exact supplied u-boot-bin/{dreamone,dreamtwo}/u-boot.env entries. */
static const struct identity identities[] = {
	{"one",1652736,"1938acdc29f2639f9b8bafc13ecb43c3d0c065ee3768b64b285d7d911ce1597d",false},
	{"one",1652736,"c1c8f9a48b573198bc498698bc9c44eef5d0394bb84bb37ef59195853d012b1f",false},
	{"one",1655296,"430990893f1de7984a017767ab6bc4a9086ed429a45d15930ace1773914c7fda",true},
	{"two",2051072,"601f2ae8f4e94d0fbc46eb00f95d38bcf24eb9909e10dbd43ca8a262ccfcf139",false},
	{"two",2054656,"aa50e1ca29a346d1d6d31ffe65b652bcb6c3f26c264cdcc8eeb88792c702dc2b",false},
	{"two",2054656,"2ea003e5c5f41a52ea943f3df9677ef0c84859a0180a005a51defda3712d103d",false},
	{"two",2053632,"440f04db79e5b16a188618610382ea76ad409547e911760ff24211b6af93f9e4",true}
};

static bool read_at(int fd, uint8_t *bytes, size_t length, off_t offset)
{
	while (length) {
		ssize_t count=pread(fd,bytes,length,offset);
		if(count<0 && errno==EINTR)continue;
		if(count<=0)return false;
		bytes+=count;length-=(size_t)count;offset+=count;
	}
	return true;
}

static bool write_at(int fd, const uint8_t *bytes, size_t length, off_t offset)
{
	while(length) {
		ssize_t count=pwrite(fd,bytes,length,offset);
		if(count<0 && errno==EINTR)continue;
		if(count<=0)return false;
		bytes+=count;length-=(size_t)count;offset+=count;
	}
	return true;
}

bool odr_bootloader_identify_fd(int fd, struct odr_bootloader_identity *identity)
{
	memset(identity,0,sizeof(*identity));uint8_t *bytes=malloc(2054656);if(!bytes)return false;
	bool ambiguous=false;
	for(size_t i=0;i<sizeof(identities)/sizeof(*identities);i++) {
		char hash[65];if(!read_at(fd,bytes,identities[i].size,512))continue;
		odr_sha256_bytes(bytes,identities[i].size,hash);
		if(strcmp(hash,identities[i].hash))continue;
		if(*identity->model && strcmp(identity->model,identities[i].model))ambiguous=true;
		snprintf(identity->model,sizeof(identity->model),"%s",identities[i].model);
		snprintf(identity->sha256,sizeof(identity->sha256),"%s",hash);
		identity->size=identities[i].size;identity->current=identities[i].current;
	}
	free(bytes);if(ambiguous)memset(identity,0,sizeof(*identity));return *identity->model!=0;
}

bool odr_bootloader_model_fd(int fd, char model[16])
{
	struct odr_bootloader_identity identity;bool ok=odr_bootloader_identify_fd(fd,&identity);
	snprintf(model,16,"%s",identity.model);return ok;
}

bool odr_bootloader_payload(const char *path, const char *model, uint8_t **bytes, size_t *length)
{
	*bytes=NULL;*length=0;
	const struct identity *expected=NULL;
	for(size_t i=0;i<sizeof(identities)/sizeof(*identities);i++)if(identities[i].current && !strcmp(model,identities[i].model))expected=&identities[i];
	if(!expected)return false;
	int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW);struct stat st;
	bool ok=fd>=0 && !fstat(fd,&st) && S_ISREG(st.st_mode) && st.st_size==(off_t)expected->size;
	uint8_t *data=ok?malloc(expected->size):NULL;char hash[65];
	ok=ok && data && read_at(fd,data,expected->size,0);
	if(fd>=0)close(fd);
	if(ok){odr_sha256_bytes(data,expected->size,hash);ok=!strcmp(hash,expected->hash);}
	if(!ok){free(data);return false;}
	*bytes=data;*length=expected->size;return true;
}

bool odr_bootloader_matches(int fd, const uint8_t *bytes, size_t length)
{
	uint8_t actual[65536];off_t offset=512;
	while(length) {
		size_t count=length>sizeof(actual)?sizeof(actual):length;
		if(!read_at(fd,actual,count,offset) || memcmp(actual,bytes,count))return false;
		bytes+=count;length-=count;offset+=(off_t)count;
	}
	return true;
}

bool odr_bootloader_force_ro(const char *path, const char *value)
{
	int fd=open(path,O_WRONLY|O_CLOEXEC|O_NOFOLLOW);
	if(fd<0)return false;
	bool ok=write(fd,value,1)==1;
	if(close(fd))ok=false;
	char actual[8]="";
	FILE *f=fopen(path,"r");
	if(!f)return false;
	ok=ok && fgets(actual,sizeof(actual),f) && actual[0]==value[0] &&
	   (actual[1]=='\n' || !actual[1]);
	fclose(f);return ok;
}

bool odr_bootloader_write_verified(int fd, size_t offset, const uint8_t *bytes, size_t length,
                                  int backup, size_t capacity, bool block_device)
{
	struct stat st;
	if(capacity<512 || capacity>16*1024*1024 || offset>capacity || !length || length>capacity-offset ||
	   fstat(backup,&st) || !S_ISREG(st.st_mode) || st.st_size)return false;
	uint8_t *original=malloc(capacity),*actual=malloc(capacity);
	bool ok=original && actual && read_at(fd,original,capacity,0) && write_at(backup,original,capacity,0) && !fsync(backup) &&
	        read_at(backup,actual,capacity,0) && !memcmp(original,actual,capacity);
	if(ok) {
		memcpy(original+offset,bytes,length);
		ok=write_at(fd,bytes,length,(off_t)offset) && !fsync(fd) && (!block_device || !ioctl(fd,BLKFLSBUF)) &&
		   read_at(fd,actual,capacity,0) && !memcmp(original,actual,capacity);
		if(!ok){
			bool restored=read_at(backup,original,capacity,0) &&
			              write_at(fd,original+offset,length,(off_t)offset) && !fsync(fd) &&
			              (!block_device || !ioctl(fd,BLKFLSBUF)) && read_at(fd,actual,capacity,0) &&
			              !memcmp(original,actual,capacity);
			fprintf(stderr,"U-Boot write failed. Original area %s.\n",restored?"restored and verified":"could not be verified");
		}
	}
	free(original);free(actual);return ok;
}

bool odr_bootloader_replace(int fd, const uint8_t *bytes, size_t length, int backup, size_t capacity, bool block_device)
{
	return odr_bootloader_write_verified(fd,512,bytes,length,backup,capacity,block_device);
}
