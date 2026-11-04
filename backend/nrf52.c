/* SPDX-License-Identifier: GPL-3.0-only */
/* Reconstructed from Loader124 flash-nrf52; see analysis/ODR-NRF52-RECONSTRUCTION.txt.
 * File checks are hardware-free. Programming requires standalone rescue and
 * the two exact model-specific firmware releases reviewed during recovery. */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/magic.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "device-model.h"
#include "progress.h"
#include "sha256.h"
#ifdef ODR_IMAGE_INSTALLER
#include "firmware-boot.h"
#include "slot-storage.h"
#endif

#define NRF_FLASH_SIZE (512U * 1024U)
#define NRF_PAGE_SIZE 4096U
#define GPIO_BASE 0xff634400ULL
#define GPIO_SIZE 0x1000U
#define GPIO_ENABLE 0x80U
#define GPIO_OUT 0x84U
#define GPIO_IN 0x88U
#define SWCLK 0x40U
#define SWDIO 0x200U
#define RESET_PIN 0x100U

struct nrf_image { uint8_t bytes[NRF_FLASH_SIZE], used[NRF_FLASH_SIZE]; uint32_t count; };
static volatile uint32_t *gpio;
static char failure[192];

static bool fail(const char *text)
{
	snprintf(failure,sizeof(failure),"%s",text);return false;
}

static uint64_t milliseconds(void)
{
	struct timespec t;if(clock_gettime(CLOCK_MONOTONIC,&t))return 0;
	return (uint64_t)t.tv_sec*1000+(uint64_t)t.tv_nsec/1000000;
}

static int digit(char c)
{
	if(c>='0' && c<='9')return c-'0';
	if(c>='a' && c<='f')return c-'a'+10;
	if(c>='A' && c<='F')return c-'A'+10;
	return -1;
}

static bool hex_image(FILE *file,struct nrf_image *image)
{
	memset(image->bytes,0xff,sizeof(image->bytes));memset(image->used,0,sizeof(image->used));image->count=0;
	uint32_t base=0;char *line=NULL;size_t capacity=0;ssize_t length;bool eof=false,ok=true;
	while(ok && (length=getline(&line,&capacity,file))>=0) {
		if(length>524 || memchr(line,0,(size_t)length)){ok=fail("Invalid Intel HEX line");break;}
		while(length && (line[length-1]=='\n' || line[length-1]=='\r'))length--;
		if(eof || length<11 || !(length&1) || line[0]!=':'){ok=fail("Invalid HEX framing or data after EOF");break;}
		uint8_t record[260];unsigned int count=(unsigned int)(length-1)/2,checksum=0;
		for(unsigned int i=0;i<count;i++) {
			int a=digit(line[1+2*i]),b=digit(line[2+2*i]);
			if(a<0 || b<0){ok=fail("Invalid HEX digit");break;}
			record[i]=(uint8_t)(a*16+b);checksum+=record[i];
		}
		if(!ok)break;
		if(count!=(unsigned int)record[0]+5 || (checksum&255)){ok=fail("Invalid HEX record size or checksum");break;}
		uint32_t address=(uint32_t)record[1]*256+record[2],size=record[0];
		if(record[3]==0) {
			uint64_t absolute=(uint64_t)base+address;
			if(!size || (absolute&3) || (size&3) || absolute+size>NRF_FLASH_SIZE){ok=fail("HEX data is outside aligned nRF52 flash");break;}
			for(uint32_t i=0;i<size;i++)if(image->used[absolute+i]){ok=fail("Overlapping HEX data");break;}
			if(!ok)break;
			memcpy(image->bytes+absolute,record+4,size);memset(image->used+absolute,1,size);image->count+=size;
		} else if(record[3]==1 && !size && !address)eof=true;
		else if((record[3]==2 || record[3]==4) && size==2 && !address)
			base=((uint32_t)record[4]*256+record[5])*(record[3]==4?65536U:16U);
		else ok=fail("Unsupported Intel HEX record");
	}
	free(line);
	if(ferror(file))return fail("Cannot read firmware file");
	return ok && eof && image->count && image->used[0] ? true : fail("Incomplete or invalid firmware HEX");
}

static bool firmware_hash(int fd,uint64_t length,const char *expected,const char *normalized)
{
	char digest[65];
	return odr_sha256_fd(fd,0,length,digest) && (!strcmp(digest,expected) || !strcmp(digest,normalized)) ? true :
	       fail("Firmware checksum does not match this model's supported release");
}

static bool load_image(const char *path,const char *model,struct nrf_image *image)
{
	const char *sha=!strcmp(model,"one")?"cdc3043abb9be9fdf81f4a5e06d609735721c6c004555af0a0f82b2e22aafb63":
	                !strcmp(model,"two")?"7dac304e7bed79438ca6935693533386f1759e41df8406621d46b84b6ebb1c0c":NULL;
	if(!sha)return fail("Unknown Dreambox model");
	/* GitHub's text API normalized only CRLF to LF; both reviewed byte forms
	 * describe identical HEX records. Arbitrary reformatting remains rejected. */
	const char *normalized=!strcmp(model,"one")?"f290ddf205a2f2e18a2b55df6336385fda828bd18a8676b6111fa8ab916ebbd0":
	                       "5e379805f4961b69cd549e2d5742d97115409a93fb2e25800c0ef24022c14ce5";
	int fd=open(path,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);struct stat st;
	if(fd<0)return fail("Cannot open firmware file");
	bool ok=!fstat(fd,&st) && S_ISREG(st.st_mode) && st.st_size>0 && st.st_size<2*1024*1024 && firmware_hash(fd,(uint64_t)st.st_size,sha,normalized);
	FILE *file=ok?fdopen(fd,"r"):NULL;
	if(file){ok=hex_image(file,image);fclose(file);}else {close(fd);ok=false;}
	return ok;
}

static void bits_set(unsigned int offset,uint32_t bits,bool value)
{
	uint32_t old=gpio[offset/4];gpio[offset/4]=value?old|bits:old&~bits;
}

static void pulse(void)
{
	bits_set(GPIO_OUT,SWCLK,true);bits_set(GPIO_OUT,SWCLK,false);
}

static void send_bits(uint32_t value,unsigned int count)
{
	for(unsigned int i=0;i<count;i++){bits_set(GPIO_OUT,SWDIO,(value&1)!=0);pulse();value>>=1;}
}

static uint32_t receive_bits(unsigned int count)
{
	uint32_t result=0;
	for(unsigned int i=0;i<count;i++){if(gpio[GPIO_IN/4]&SWDIO)result|=1U<<i;pulse();}
	return result;
}

static unsigned int parity(uint32_t value)
{
	value^=value>>16;value^=value>>8;value^=value>>4;value^=value>>2;value^=value>>1;return value&1;
}

static unsigned int request_byte(bool ap,bool read,unsigned int address)
{
	unsigned int request=(ap?2U:0U)|(read?4U:0U)|((address&12U)<<1);
	return request|0x81U|(parity(request)<<5);
}

static bool swd(bool ap,bool read,unsigned int address,uint32_t *value)
{
	unsigned int request=request_byte(ap,read,address);
	for(unsigned int retry=0;retry<1000;retry++) {
		send_bits(request,8);bits_set(GPIO_ENABLE,SWDIO,true);pulse();
		uint32_t ack=receive_bits(3);
		if(ack==2){pulse();bits_set(GPIO_ENABLE,SWDIO,false);continue;}
		if(ack!=1){pulse();bits_set(GPIO_ENABLE,SWDIO,false);return fail("SWD transfer was not acknowledged");}
		if(read) {
			uint32_t data=receive_bits(32),check=receive_bits(1);pulse();bits_set(GPIO_ENABLE,SWDIO,false);
			if(check!=parity(data))return fail("SWD read parity mismatch");
			*value=data;
		} else {pulse();bits_set(GPIO_ENABLE,SWDIO,false);send_bits(*value,32);send_bits(parity(*value),1);}
		return true;
	}
	return fail("SWD transfer timed out");
}

static bool swd_write(bool ap,unsigned int address,uint32_t value){return swd(ap,false,address,&value);}
static bool swd_read(bool ap,unsigned int address,uint32_t *value){return swd(ap,true,address,value);}

static bool prepare(uint32_t address)
{
	return swd_write(false,0,0x1e) && swd_write(false,8,0) && swd_write(true,4,address) && swd_write(true,0,0x23000012);
}

static bool read_word(uint32_t address,uint32_t *value)
{
	uint32_t discarded;return prepare(address) && swd_read(true,12,&discarded) && swd_read(false,12,value);
}

static bool write_word(uint32_t address,uint32_t value)
{
	uint32_t discarded;return prepare(address) && swd_write(true,12,value) && swd_read(false,12,&discarded);
}

static bool nvm_ready(void)
{
	uint64_t until=milliseconds()+500;uint32_t value;
	do {if(!read_word(0x4001e400,&value))return false;if(value&1)return true;usleep(100);}while(milliseconds()<until);
	return fail("nRF52 flash controller timed out");
}

static bool attach(void)
{
	pulse();bits_set(GPIO_ENABLE,SWDIO,false);
	send_bits(UINT32_MAX,32);send_bits(UINT32_MAX,32);send_bits(0,2);send_bits(0x79e7,16);
	send_bits(UINT32_MAX,32);send_bits(UINT32_MAX,32);send_bits(0,8);
	uint32_t value;
	if(!swd_read(false,0,&value) || value!=0x2ba01477)return fail("Unexpected or unreadable SWD device identity");
	if(!swd_write(false,0,0x1e) || !swd_write(false,8,0) || !swd_write(false,4,0x50000000) || !swd_read(false,4,&value))return false;
	if((value&0xf0000000)!=0xf0000000)return fail("Cannot enable SWD debug access");
	if(!write_word(0xe000edf0,0xa05f0003) || !write_word(0xe000edfc,1) || !write_word(0xe000ed0c,0xa05f0004))return false;
	for(unsigned int retry=0;retry<10;retry++){if(!read_word(0xe000edf0,&value))return false;if(value==0x30003)return true;usleep(100000);}
	return fail("Cannot halt front processor");
}

static bool page_used(const struct nrf_image *image,uint32_t start)
{
	for(uint32_t i=start;i<start+NRF_PAGE_SIZE;i++)if(image->used[i])return true;
	return false;
}

static uint32_t word(const uint8_t *bytes)
{
	return (uint32_t)bytes[0]|(uint32_t)bytes[1]<<8|(uint32_t)bytes[2]<<16|(uint32_t)bytes[3]<<24;
}

static bool program(const struct nrf_image *image)
{
	struct odr_progress progress;uint32_t pages=0,done=0;
	for(uint32_t p=0;p<NRF_FLASH_SIZE;p+=NRF_PAGE_SIZE)if(page_used(image,p))pages++;
	odr_progress_begin(&progress,"firmwarewrite",(uint64_t)pages*NRF_PAGE_SIZE);
	for(uint32_t p=0;p<NRF_FLASH_SIZE;p+=NRF_PAGE_SIZE) {
		if(!page_used(image,p))continue;
		if(!write_word(0x4001e504,2) || !write_word(0x4001e508,p) || !nvm_ready() || !write_word(0x4001e504,1))return false;
		for(uint32_t offset=0;offset<NRF_PAGE_SIZE;offset+=4) {
			if(!write_word(p+offset,word(image->bytes+p+offset)) || !nvm_ready())return false;
		}
		done+=NRF_PAGE_SIZE;odr_progress_update(&progress,done,(uint64_t)pages*NRF_PAGE_SIZE);
	}
	if(!write_word(0x4001e504,0))return false;
	odr_progress_begin(&progress,"firmwareverify",(uint64_t)pages*NRF_PAGE_SIZE);done=0;
	for(uint32_t p=0;p<NRF_FLASH_SIZE;p+=NRF_PAGE_SIZE) {
		if(!page_used(image,p))continue;
		for(uint32_t offset=0;offset<NRF_PAGE_SIZE;offset+=4) {
			uint32_t actual;if(!read_word(p+offset,&actual))return false;
			if(actual!=word(image->bytes+p+offset))return fail("Front processor read-back verification failed");
		}
		done+=NRF_PAGE_SIZE;odr_progress_update(&progress,done,(uint64_t)pages*NRF_PAGE_SIZE);
	}
	return write_word(0xe000edfc,0) && write_word(0xe000edf0,0xa05f0001) && write_word(0xe000ed0c,0x05fa0004) && swd_write(false,8,0) && swd_write(false,4,0);
}

static bool bootloader_compatible(const char *model)
{
#ifdef ODR_IMAGE_INSTALLER
	struct odr_bootloader_identity id;struct stat expected,actual;
	if(!odr_storage_device("mmcblk0boot0",&expected))return false;
	int fd=open("/dev/mmcblk0boot0",O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
	bool ok=fd>=0 && !fstat(fd,&actual) && actual.st_rdev==expected.st_rdev && odr_bootloader_identify_fd(fd,&id) && id.current && !strcmp(model,id.model);
	if(fd>=0)close(fd);
	return ok;
#else
	DIR *dir=opendir("/sys/class/block");if(!dir)return false;
	char disk[64]="",path[256],type[16];struct dirent *entry;unsigned int index;char extra;bool unique=true;
	while((entry=readdir(dir))) {
		if(sscanf(entry->d_name,"mmcblk%u%c",&index,&extra)!=1)continue;
		snprintf(path,sizeof(path),"/sys/class/block/mmcblk%u/device/type",index);FILE *file=fopen(path,"r");
		if(!file)continue;
		bool mmc=fgets(type,sizeof(type),file) && !strcmp(type,"MMC\n");fclose(file);
		if(!mmc)continue;
		if(*disk)unique=false;
		snprintf(disk,sizeof(disk),"mmcblk%u",index);
	}
	closedir(dir);if(!unique || !*disk)return false;
	snprintf(path,sizeof(path),"/dev/%sboot0",disk);int actual=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
	snprintf(path,sizeof(path),"/usr/share/odr/vendor/dream%s/u-boot.bin",model);int expected=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
	struct stat a,b;bool ok=actual>=0 && expected>=0 && !fstat(actual,&a) && S_ISBLK(a.st_mode) && !fstat(expected,&b) &&
	                        S_ISREG(b.st_mode) && b.st_size>=1024*1024 && b.st_size<=4*1024*1024 && lseek(actual,512,SEEK_SET)==512;
	uint8_t x[4096],y[4096];
	for(off_t offset=0;ok && offset<b.st_size;) {
		size_t n=b.st_size-offset>(off_t)sizeof(x)?sizeof(x):(size_t)(b.st_size-offset);
		ok=read(actual,x,n)==(ssize_t)n && read(expected,y,n)==(ssize_t)n && !memcmp(x,y,n);offset+=(off_t)n;
	}
	if(actual>=0)close(actual);
	if(expected>=0)close(expected);
	return ok;
#endif
}

static bool standalone(const char *expected)
{
#ifdef ODR_IMAGE_INSTALLER
	char model[16];int fd=odr_running_rescue_open(NULL,false);
	if(fd<0)return false;
	close(fd);return odr_device_model(model) && !strcmp(model,expected);
#else
	char init[256],model[16];struct statfs fs;ssize_t n=readlink("/proc/1/exe",init,sizeof(init)-1);
	if(n<0)return false;
	init[n]=0;return !geteuid() && !access("/etc/odr-rescue",R_OK) && !strcmp(init,"/bin/busybox") && !statfs("/",&fs) &&
	                   (fs.f_type==TMPFS_MAGIC || fs.f_type==RAMFS_MAGIC) && odr_device_model(model) && !strcmp(model,expected);
#endif
}

#ifndef ODR_NRF52_TEST
int main(int argc,char **argv)
{
	setvbuf(stdout,NULL,_IOLBF,0);bool check=argc==4 && !strcmp(argv[1],"--check");
#ifdef ODR_IMAGE_INSTALLER
	bool live_check=argc==4 && !strcmp(argv[1],"--check-live");
	if(live_check)check=true;
#endif
	if(!check && (argc!=5 || strcmp(argv[1],"--program") || strcmp(argv[4],"--confirmed"))) {
		fputs("Usage: odr-nrf52 --check HEX one|two\n       odr-nrf52 --program HEX one|two --confirmed\n",stderr);return 64;
	}
	struct nrf_image *image=malloc(sizeof(*image));if(!image)return 1;
	bool ok=load_image(argv[2],argv[3],image);
	if(!ok){fprintf(stderr,"%s\n",*failure?failure:"Invalid firmware file");free(image);return 1;}
	unsigned int target_minor=!strcmp(argv[3],"one")?15:14;
	printf("Firmware checked: Dreambox %s, version 1.%u, %u data bytes.\n",argv[3],target_minor,image->count);
	if(check){
		free(image);
#ifdef ODR_IMAGE_INSTALLER
		if(live_check && (!standalone(argv[3]) || !bootloader_compatible(argv[3]))){
			fputs("Cannot update the front processor: a normal image and the supported model-specific U-Boot are required. Use --odr-only to install rescue separately.\n",stderr);return 1;
		}
#endif
		return 0;
	}
	if(!standalone(argv[3])){free(image);fputs("Programming refused in this environment or on this receiver model.\n",stderr);return 1;}
#ifdef ODR_IMAGE_INSTALLER
	int lock=open("/run/odr-frontpanel-install.lock",O_RDWR|O_CREAT|O_CLOEXEC|O_NOFOLLOW,0600);
#else
	int lock=open("/run/odr/job.lock",O_RDWR|O_CREAT|O_CLOEXEC|O_NOFOLLOW,0600);
#endif
	if(lock<0 || flock(lock,LOCK_EX|LOCK_NB) || !access("/run/odr/reboot-pending",F_OK)){if(lock>=0)close(lock);free(image);fputs("Another recovery operation or restart is active.\n",stderr);return 1;}
	unsigned int major=0,minor=0;char tail;FILE *version=fopen("/proc/stb/fp/fp_version","r");
	ok=version && fscanf(version,"%u.%u %c",&major,&minor,&tail)==2;if(version)fclose(version);
	if(!ok){fputs("Cannot read front processor version; programming refused.\n",stderr);goto done;}
	if(major>1 || (major==1 && minor>=target_minor)){puts("Front processor firmware is already up to date; no hardware changed.");goto done;}
	if(!bootloader_compatible(argv[3])){ok=false;fputs("Install the matching supported bootloader before updating the front processor.\n",stderr);goto done;}
	long page=sysconf(_SC_PAGESIZE);
	if(page<4096 || (page&(page-1))){ok=false;fputs("Unsupported memory mapping page size.\n",stderr);goto done;}
	uint64_t aligned=GPIO_BASE&~((uint64_t)page-1);size_t offset=(size_t)(GPIO_BASE-aligned),length=offset+GPIO_SIZE;
	int mem=open("/dev/mem",O_RDWR|O_SYNC|O_CLOEXEC);void *mapping=mem<0?MAP_FAILED:mmap(NULL,length,PROT_READ|PROT_WRITE,MAP_SHARED,mem,(off_t)aligned);
	if(mem>=0)close(mem);
	if(mapping==MAP_FAILED){ok=false;fputs("Cannot access the front processor programming interface.\n",stderr);goto done;}
	sigset_t deferred,previous;
	sigemptyset(&deferred);sigaddset(&deferred,SIGINT);sigaddset(&deferred,SIGTERM);sigaddset(&deferred,SIGHUP);sigaddset(&deferred,SIGQUIT);
	if(sigprocmask(SIG_BLOCK,&deferred,&previous)){munmap(mapping,length);ok=false;fputs("Cannot defer interruption during programming.\n",stderr);goto done;}
	gpio=(volatile uint32_t *)((uint8_t *)mapping+offset);
	const unsigned int registers[]={0x2f4,0x2f8,GPIO_ENABLE,GPIO_OUT,0xfc,0x134};
	const uint32_t masks[]={0x0f000000,0xff,SWCLK|SWDIO|RESET_PIN,SWCLK|SWDIO|RESET_PIN,SWDIO,SWDIO};uint32_t saved[6];
	for(unsigned int i=0;i<6;i++)saved[i]=gpio[registers[i]/4];
	bits_set(0x2f4,0x0f000000,false);bits_set(0x2f8,0xff,false);
	bits_set(GPIO_ENABLE,SWCLK|SWDIO|RESET_PIN,false);bits_set(GPIO_OUT,SWCLK,false);bits_set(0xfc,SWDIO,true);bits_set(0x134,SWDIO,true);
	usleep(10000);bits_set(GPIO_OUT,RESET_PIN,false);usleep(10000);bits_set(GPIO_OUT,RESET_PIN,true);usleep(10000);
	puts("Programming the front processor. Keep power connected.");ok=attach() && program(image);
	/* Restore only the touched pins; other GPIO users can update this bank. */
	for(unsigned int i=0;i<6;i++)gpio[registers[i]/4]=(gpio[registers[i]/4]&~masks[i])|(saved[i]&masks[i]);
	munmap(mapping,length);gpio=NULL;
	if(ok)puts("Front processor firmware written, read back and started successfully.");
	else fprintf(stderr,"%s. Update did not complete; keep the receiver in recovery for another attempt.\n",failure);
	sigprocmask(SIG_SETMASK,&previous,NULL);
done:
	close(lock);free(image);return ok?0:1;
}
#endif
