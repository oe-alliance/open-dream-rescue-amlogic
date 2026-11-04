/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/magic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <unistd.h>
#include "device-model.h"

#include "slot-storage.h"
#include "sha256.h"
#include "layout-check.h"
#include <linux/fs.h>
#include <sys/ioctl.h>

static bool text(const char *path, char *buffer, size_t size)
{
	FILE *file = fopen(path, "r");
	if (!file) return false;
	bool ok = fgets(buffer, (int)size, file) != NULL;
	fclose(file);
	if (ok) buffer[strcspn(buffer, "\r\n")] = 0;
	return ok;
}

bool odr_storage_mounted(dev_t device)
{
	FILE *file = fopen("/proc/self/mountinfo", "r");
	if (!file) return true;
	char row[4096]; unsigned int a, b;
	bool found = false;
	while (fgets(row, sizeof(row), file)) {
		if (sscanf(row, "%*u %*u %u:%u", &a, &b) == 2 && makedev(a, b) == device) found = true;
	}
	fclose(file);
	return found;
}

bool odr_storage_device(const char *name, struct stat *result)
{
	char path[256], identity[64]; unsigned int a, b; char extra;
	snprintf(path, sizeof(path), "/sys/class/block/%s/dev", name);
	if (!text(path, identity, sizeof(identity)) || sscanf(identity, "%u:%u%c", &a, &b, &extra) != 2) return false;
	snprintf(path, sizeof(path), "/dev/%s", name);
	return lstat(path, result) == 0 && S_ISBLK(result->st_mode) && result->st_rdev == makedev(a, b);
}

static bool label(const char *name, const char *expected)
{
	char path[256], row[256];
	snprintf(path, sizeof(path), "/sys/class/block/%s/uevent", name);
	FILE *file = fopen(path, "r");
	if (!file) return false;
	bool found = false;
	while (fgets(row, sizeof(row), file)) {
		row[strcspn(row, "\r\n")] = 0;
		if (!strncmp(row, "PARTNAME=", 9) && !strcmp(row + 9, expected)) found = true;
	}
	fclose(file);
	return found;
}

static bool sectors(const char *name,const char *field,uint64_t *result)
{
	char path[256],value[64],*end;snprintf(path,sizeof(path),"/sys/class/block/%s/%s",name,field);
	if(!text(path,value,sizeof(value)) || !*value || strspn(value,"0123456789")!=strlen(value))return false;
	errno=0;*result=strtoull(value,&end,10);return !errno && !*end;
}

static bool separate_partition(const char *emmc,const char *selected)
{
	uint64_t start,size,capacity;
	if(!sectors(selected,"start",&start) || !sectors(selected,"size",&size) || !sectors(emmc,"size",&capacity) || !start || !size || start>=capacity || size>capacity-start)return false;
	for(unsigned int i=1;i<=128;i++) {
		char other[64],path[256];snprintf(other,sizeof(other),"%sp%u",emmc,i);
		if(!strcmp(other,selected))continue;
		snprintf(path,sizeof(path),"/sys/class/block/%s",other);if(access(path,F_OK))continue;
		uint64_t a,n;if(!sectors(other,"start",&a) || !sectors(other,"size",&n) || a>=capacity || !n || n>capacity-a)return false;
		if(start<a+n && a<start+size)return false;
	}
	return true;
}

static bool discover(const char *slot, unsigned int *partition, char data[64], char model[16],bool allow_sd)
{
	char profile[32];if(!text("/run/odr/boot-profile",profile,sizeof(profile)) || (strcmp(profile,"internal") && !(allow_sd && !strcmp(profile,"sd-recovery"))))return false;
	struct statfs fs; char init[256], emmc[32] = "";
	ssize_t n = readlink("/proc/1/exe", init, sizeof(init) - 1);
	if (n < 0) return false;
	init[n] = 0;
	if (geteuid() != 0 || access("/etc/odr-rescue", R_OK) || strcmp(init, "/bin/busybox") || statfs("/", &fs) ||
	    (fs.f_type != TMPFS_MAGIC && fs.f_type != RAMFS_MAGIC)) return false;
	if (!odr_device_model(model)) return false;
	DIR *dir = opendir("/sys/class/block"); struct dirent *entry;
	if (!dir) return false;
	bool ambiguous = false;
	while ((entry = readdir(dir))) {
		unsigned int index; char extra, path[256], type[32];
		if (sscanf(entry->d_name, "mmcblk%u%c", &index, &extra) != 1) continue;
		snprintf(path, sizeof(path), "/sys/class/block/mmcblk%u/device/type", index);
		if (!text(path, type, sizeof(type)) || strcmp(type, "MMC")) continue;
		if (*emmc) ambiguous = true;
		snprintf(emmc, sizeof(emmc), "mmcblk%u", index);
	}
	closedir(dir);
	unsigned int index, part; char extra, expected[64];
	if (ambiguous || !*emmc || sscanf(slot, "mmcblk%up%u%c", &index, &part, &extra) != 2 || part < 5 || part > 128) return false;
	snprintf(expected, sizeof(expected), "mmcblk%u", index);
	if (strcmp(expected, emmc)) return false;
	char raw[64];struct stat whole;
	if(!odr_storage_device(emmc,&whole))return false;
	snprintf(raw,sizeof(raw),"/dev/%s",emmc);int fd=open(raw,O_RDONLY|O_CLOEXEC|O_NOFOLLOW);char signature[8];
	bool gpt=fd>=0 && pread(fd,signature,sizeof(signature),512)==sizeof(signature) && !memcmp(signature,"EFI PART",8);
	if(fd>=0)close(fd);
	if(!gpt || !separate_partition(emmc,slot))return false;
	bool rootfs = label(slot, "dreambox-rootfs");
	for (unsigned int i = 1; i <= 64 && !rootfs; i++) {
		snprintf(expected, sizeof(expected), "dreambox-rootfs%u", i);
		rootfs = label(slot, expected);
	}
	if (!rootfs) return false;
	data[0] = 0;
	for (unsigned int i = 1; i <= 128; i++) {
		snprintf(expected, sizeof(expected), "%sp%u", emmc, i);
		if (!label(expected, "dreambox-data")) continue;
		if (*data) return false;
		snprintf(data, 64, "%s", expected);
	}
	*partition = part;
	return data[0] != 0 && separate_partition(emmc,data);
}

bool odr_slot_discover(const char *slot,unsigned *part,char data[64],char model[16]){return discover(slot,part,data,model,false);}
bool odr_menu_discover(const char *slot,unsigned *part,char data[64],char model[16]){return discover(slot,part,data,model,true);}

static bool legacy_geometry(char cid[33])
{
	char type[16],value[64],path[180];
	if(!text("/sys/block/mmcblk0/device/type",type,sizeof(type))||strcmp(type,"MMC")||
	   !text("/sys/block/mmcblk0/device/cid",value,sizeof(value))||strlen(value)!=32||strspn(value,"0123456789abcdef")!=32)return false;
	memcpy(cid,value,33);
	uint64_t total;struct stat st;
	if(!sectors("mmcblk0","size",&total)||total<=8904704||total>INT64_MAX/512||!odr_storage_device("mmcblk0",&st))return false;
	/* The legacy raw kernel uses root=/dev/mmcblk0p7. Refuse non-factory
	 * geometries: no guessing using size alone or a missing GPT signature. */
	const char *names[]={"bootloader","reserved","cache","env","recovery","boot","dreambox-rootfs","dreambox-data"};
	const uint64_t offsets[]={0,73728,221184,237568,270336,417792,499712,8904704};
	const uint64_t sizes[]={8192,131072,0,16384,131072,65536,8388608,total-offsets[7]};
	for(unsigned i=0;i<8;i++){
		char expected[16];uint64_t a,b;
		snprintf(path,sizeof(path),"/sys/block/mmcblk0/%s/partition",names[i]);
		snprintf(expected,sizeof(expected),"%u",i+1);
		if(!text(path,value,sizeof(value))||strcmp(value,expected)||!sectors(names[i],"start",&a)||!sectors(names[i],"size",&b)||a!=offsets[i]||b!=sizes[i])return false;
		if(i>=4&&(!odr_storage_device(names[i],&st)||major(st.st_rdev)!=179||minor(st.st_rdev)!=i+1))return false;
	}
	int fd=open("/dev/mmcblk0",O_RDONLY|O_NOFOLLOW|O_CLOEXEC);char a[8],b[8],magic[4];
	bool ok=fd>=0&&pread(fd,a,8,512)==8&&pread(fd,b,8,(off_t)((total-1)*512))==8&&
		memcmp(a,"EFI PART",8)&&memcmp(b,"EFI PART",8)&&pread(fd,magic,4,36*1048576)==4&&!memcmp(magic,"MPT\0",4);
	if(fd>=0)close(fd);
	return ok;
}

bool odr_legacy_discover(bool inspect,char model[16],char cid[33])
{
	char profile[32],init[64];struct statfs fs;
	ssize_t n=readlink("/proc/1/exe",init,sizeof(init)-1);if(n<0)return false;init[n]=0;
	return !geteuid() && !strcmp(init,"/bin/busybox") && !access("/etc/odr-rescue",R_OK) && !statfs("/",&fs) &&
	       (fs.f_type==RAMFS_MAGIC || fs.f_type==TMPFS_MAGIC) && text("/run/odr/boot-profile",profile,sizeof(profile)) &&
	       (!strcmp(profile,"internal") || (inspect && !strcmp(profile,"sd-recovery"))) && odr_device_model(model) && legacy_geometry(cid);
}

/* Open only the bounded internal recovery partition, on a checked Dream
 * layout. All identity and size checks use the opened block descriptor. */
static int bounded_rescue(const char *cid,bool update,bool running)
{
	char active[32],model[16],actual[64],type[16];
	if(running){
		struct statfs fs;
		if(geteuid() || !access("/etc/odr-rescue",F_OK) || statfs("/",&fs) || fs.f_type==TMPFS_MAGIC || fs.f_type==RAMFS_MAGIC ||
		   !text("/proc/stb/info/model",model,sizeof(model)) || (strcmp(model,"one") && strcmp(model,"two")))return -1;
	}else if(!text("/run/odr/boot-profile",active,sizeof(active)) ||
	         (strcmp(active,"internal") && strcmp(active,"sd-recovery")) || !odr_device_model(model))return -1;
	if(!text("/sys/block/mmcblk0/device/type",type,sizeof(type)) || strcmp(type,"MMC") ||
	   !text("/sys/block/mmcblk0/device/cid",actual,sizeof(actual)) || strlen(actual)!=32 ||
	   strspn(actual,"0123456789abcdef")!=32 || (cid && strcmp(actual,cid)) || (update && !cid))return -1;
	struct stat st,opened;
	if(!running && update && !strcmp(active,"sd-recovery")){
		char hardware[32];if(!text("/proc/stb/info/model",hardware,sizeof(hardware)) || strcmp(hardware,model))return -1;
	}
	if(!odr_storage_device("mmcblk0",&st))return -1;
	int disk=open("/dev/mmcblk0",O_RDONLY|O_NOFOLLOW|O_CLOEXEC);
	uint64_t cap=0;
	bool valid=disk>=0 && !fstat(disk,&opened) && st.st_rdev==opened.st_rdev &&
	           !ioctl(disk,BLKGETSIZE64,&cap) && cap>512 && !(cap%512);
	const char *layout=valid?odr_check_layout(disk,cap/512,true):"unknown";
	if(disk>=0)close(disk);
	const char *name=NULL;uint64_t start=0,size=0;char legacy_cid[33];
	if(!strcmp(layout,"gpt-both") && label("mmcblk0p3","recovery") && separate_partition("mmcblk0","mmcblk0p3"))
		name="mmcblk0p3";
	else if(!strcmp(layout,"legacy") && (running?legacy_geometry(legacy_cid):odr_legacy_discover(true,model,legacy_cid)) && !strcmp(actual,legacy_cid))
		name="recovery";
	if(!name || !sectors(name,"start",&start) || start!=270336 || !sectors(name,"size",&size) ||
	   size<65536 || size>253952 || !odr_storage_device(name,&st) || odr_storage_mounted(st.st_rdev))return -1;
	if(running){
		struct stat root;char sys[96],id[32],expected[32];bool gpt=!strcmp(name,"mmcblk0p3");
		snprintf(sys,sizeof(sys),"/sys/block/mmcblk0/%s/dev",name);
		snprintf(expected,sizeof(expected),"179:%u",gpt?3:5);
		if(!text(sys,id,sizeof(id)) || strcmp(id,expected) || st.st_rdev!=makedev(179,gpt?3:5) ||
		   stat("/",&root) || root.st_dev==st.st_rdev)return -1;
	}
	char path[64];snprintf(path,sizeof(path),"/dev/%s",name);
	int fd=open(path,(update?O_RDWR|O_EXCL:O_RDONLY)|O_CLOEXEC|O_NOFOLLOW);
	if(fd<0)return -1;
	if(fstat(fd,&opened) || !S_ISBLK(opened.st_mode) || st.st_rdev!=opened.st_rdev ||
	   ioctl(fd,BLKGETSIZE64,&cap) || cap!=size*512){close(fd);return -1;}
	return fd;
}
int odr_rescue_open(const char *cid,bool update){return bounded_rescue(cid,update,false);}
#ifdef ODR_IMAGE_INSTALLER
int odr_running_rescue_open(const char *cid,bool update){return bounded_rescue(cid,update,true);}
#endif

/* Operate through the named kernel partition only; never a whole-disk
 * seek. The input is the already model/root-checked Android boot image. */
bool odr_legacy_kernel(const char *image,bool write_image)
{
	struct stat src,dev,opened;uint64_t capacity=0;
	if(!odr_storage_device("boot",&dev)||odr_storage_mounted(dev.st_rdev))return false;
	int in=open(image,O_RDONLY|O_CLOEXEC|O_NOFOLLOW),out=-1;
	bool ok=in>=0&&!fstat(in,&src)&&S_ISREG(src.st_mode)&&src.st_size>=2048&&src.st_size<=32*1048576;
	if(ok)out=open("/dev/boot",(write_image?O_RDWR:O_RDONLY)|O_EXCL|O_CLOEXEC|O_NOFOLLOW);
	ok=ok&&out>=0&&!fstat(out,&opened)&&S_ISBLK(opened.st_mode)&&opened.st_rdev==dev.st_rdev&&
	   !ioctl(out,BLKGETSIZE64,&capacity)&&capacity==32*1048576;
	char want[65],got[65];if(ok)ok=odr_sha256_fd(in,0,src.st_size,want);
	if(ok&&write_image){
		unsigned char buf[65536];off_t at=0;
		while(ok&&at<src.st_size){size_t step=(size_t)(src.st_size-at);if(step>sizeof(buf))step=sizeof(buf);
			ok=pread(in,buf,step,at)==(ssize_t)step&&pwrite(out,buf,step,at)==(ssize_t)step;at+=(off_t)step;}
		ok=ok&&!fsync(out)&&!ioctl(out,BLKFLSBUF);
	}
	if(ok)ok=odr_sha256_fd(out,0,src.st_size,got)&&!strcmp(want,got);
	if(in>=0)close(in);
	if(out>=0&&close(out))ok=false;
	return ok;
}

