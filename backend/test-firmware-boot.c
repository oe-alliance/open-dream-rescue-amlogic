/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "firmware-boot.h"
#include "sha256.h"

static int temporary(void)
{
	char path[]="/tmp/odr-boot-test-XXXXXX";int fd=mkstemp(path);assert(fd>=0);assert(!unlink(path));return fd;
}

static void vector(const char *text,const char *expected)
{
	char hash[65];odr_sha256_bytes((const uint8_t *)text,strlen(text),hash);assert(!strcmp(hash,expected));
	int fd=temporary();assert(write(fd,"prefix",6)==6);assert(write(fd,text,strlen(text))==(ssize_t)strlen(text));
	assert(odr_sha256_fd(fd,6,strlen(text),hash));assert(!strcmp(hash,expected));
	assert(!odr_sha256_fd(fd,6,strlen(text)+1,hash));assert(!odr_sha256_fd(fd,-1,1,hash));close(fd);
}

static void replacement(const uint8_t *payload,size_t length,const char *old_two)
{
	const size_t capacity=4*1024*1024;uint8_t *original=malloc(capacity),*after=malloc(capacity);assert(original && after);
	for(size_t i=0;i<capacity;i++)original[i]=(uint8_t)(i*37+i/65536);
	int old=open(old_two,O_RDONLY);assert(old>=0);struct stat st;assert(!fstat(old,&st));
	assert(st.st_size>0 && st.st_size<(off_t)(capacity-512));assert(read(old,original+512,(size_t)st.st_size)==st.st_size);close(old);
	int target=temporary(),backup=temporary();assert(write(target,original,capacity)==(ssize_t)capacity);
	struct odr_bootloader_identity identity;assert(odr_bootloader_identify_fd(target,&identity));assert(!strcmp(identity.model,"two") && !identity.current);
	assert(!odr_bootloader_matches(target,payload,length));
	/* A nonempty or unwritable backup must fail before touching the target. */
	assert(write(backup,"x",1)==1);assert(!odr_bootloader_replace(target,payload,length,backup,capacity,false));
	assert(pread(target,after,capacity,0)==(ssize_t)capacity && !memcmp(original,after,capacity));
	assert(!ftruncate(backup,0));int readonly=open("/dev/null",O_RDONLY);assert(readonly>=0);
	assert(!odr_bootloader_replace(target,payload,length,readonly,capacity,false));close(readonly);
	assert(!odr_bootloader_replace(target,payload,length,backup,length,false));
	assert(odr_bootloader_replace(target,payload,length,backup,capacity,false));
	assert(pread(backup,after,capacity,0)==(ssize_t)capacity && !memcmp(original,after,capacity));
	assert(pread(target,after,capacity,0)==(ssize_t)capacity);
	assert(!memcmp(original,after,512));assert(!memcmp(payload,after+512,length));
	assert(!memcmp(original+512+length,after+512+length,capacity-512-length));
	assert(odr_bootloader_identify_fd(target,&identity) && identity.current && !strcmp(identity.model,"two"));
	assert(odr_bootloader_matches(target,payload,length));
	/* The complete original can be reconstructed exactly without block devices. */
	assert(pread(backup,after,capacity,0)==(ssize_t)capacity);
	assert(pwrite(target,after,capacity,0)==(ssize_t)capacity);
	assert(pread(target,after,capacity,0)==(ssize_t)capacity && !memcmp(original,after,capacity));
	close(target);close(backup);free(original);free(after);
}

int main(int argc,char **argv)
{
	assert(argc==4); /* original One, original Two, supplied recognized old Two */
	vector("","e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
	vector("abc","ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
	vector("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq","248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
	char *million=malloc(1000001);assert(million);memset(million,'a',1000000);million[1000000]=0;
	vector(million,"cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");free(million);
	uint8_t *one,*two;size_t one_length,two_length;
	assert(odr_bootloader_payload(argv[1],"one",&one,&one_length));
	assert(odr_bootloader_payload(argv[2],"two",&two,&two_length));
	uint8_t *bad;size_t bad_length;assert(!odr_bootloader_payload(argv[1],"two",&bad,&bad_length));
	assert(!odr_bootloader_payload(argv[3],"two",&bad,&bad_length));
	int fd=temporary();assert(!ftruncate(fd,4*1024*1024));assert(pwrite(fd,one,one_length,512)==(ssize_t)one_length);
	struct odr_bootloader_identity identity;assert(odr_bootloader_identify_fd(fd,&identity));assert(!strcmp(identity.model,"one") && identity.current);
	uint8_t changed=one[65536]^0x80;assert(pwrite(fd,&changed,1,512+65536)==1);assert(!odr_bootloader_identify_fd(fd,&identity));
	assert(!ftruncate(fd,1024));assert(!odr_bootloader_identify_fd(fd,&identity));close(fd);
	replacement(two,two_length,argv[3]);free(one);free(two);
	puts("PASS SHA-256 vectors/ranges, original One/Two identities, old Two recognition, changed/wrong/truncated payload rejection, backup-before-write, exact prefix/tail preservation, complete readback and file-only rollback");
	return 0;
}
