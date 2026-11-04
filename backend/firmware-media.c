/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "firmware-media.h"
#include "layout-check.h"
#include "sha256.h"
#include "slot-storage.h"

static bool sysvalue(const char *name, const char *field, char *out, size_t size)
{
	char path[160];
	snprintf(path,sizeof(path),"/sys/class/block/%s/%s",name,field);
	FILE *f=fopen(path,"r");
	if(!f)return false;
	bool ok=fgets(out,size,f)!=NULL;
	fclose(f);if(ok)out[strcspn(out,"\r\n")]=0;
	return ok;
}

int odr_open_boot_device(const char *name, int flags)
{
	char path[96];struct stat expected, actual;
	if(!odr_storage_device(name,&expected))return -1;
	snprintf(path,sizeof(path),"/dev/%s",name);
	int fd=open(path,flags|O_CLOEXEC|O_NOFOLLOW);
	if(fd>=0 && (fstat(fd,&actual) || !S_ISBLK(actual.st_mode) || actual.st_rdev!=expected.st_rdev)){
		close(fd);return -1;
	}
	return fd;
}

static enum odr_boot_state inspect(int fd, size_t size, const char *model, struct odr_bootloader_identity *id)
{
	if(fd<0)return BOOT_UNREADABLE;
	if(odr_bootloader_identify_fd(fd,id))
		return strcmp(id->model,model)?BOOT_WRONG_MODEL:id->current?BOOT_CURRENT:BOOT_OLD;
	/* Only a completely readable, uniformly erased area qualifies as empty. */
	unsigned char bytes[32768];bool zero=true, erased=true;
	for(size_t pos=0;pos<size;){
		size_t n=size-pos;if(n>sizeof(bytes))n=sizeof(bytes);
		if(pread(fd,bytes,n,(off_t)pos)!=(ssize_t)n)return BOOT_UNREADABLE;
		for(size_t i=0;(zero || erased) && i<n;i++){zero &= bytes[i]==0;erased &= bytes[i]==0xff;}
		pos+=n;
	}
	if(zero || erased)return BOOT_EMPTY;
	/* The digest of an unlisted area detects changes across the exclusive
	 * reopen. Its value is not an eligibility test for a firmware update. */
	id->size=size;
	return odr_sha256_fd(fd,0,size,id->sha256)?BOOT_UNKNOWN:BOOT_UNREADABLE;
}

void odr_boot_media_inspect(struct odr_boot_media *m, const char *model)
{
	m->boot_state=inspect(m->boot,m->boot_bytes,model,&m->boot_id);
	if(m->legacy)m->legacy_state=inspect(m->disk,ODR_LEGACY_BOOT_BYTES,model,&m->legacy_id);
}

void odr_boot_media_close(struct odr_boot_media *m)
{
	if(m->disk>=0)close(m->disk);
	if(m->boot>=0)close(m->boot);
	m->disk=m->boot=-1;
}

const char *odr_boot_media_open(struct odr_boot_media *m, const char *model, const char *expected_cid)
{
	*m=(struct odr_boot_media){.disk=-1,.boot=-1};
	DIR *dir=opendir("/sys/class/block");struct dirent *e;bool ambiguous=false;
	while(dir && (e=readdir(dir))){
		unsigned number;char extra,type[16];
		if(sscanf(e->d_name,"mmcblk%u%c",&number,&extra)!=1 ||
		   !sysvalue(e->d_name,"device/type",type,sizeof(type)) || strcmp(type,"MMC"))continue;
		if(*m->disk_name)ambiguous=true;
		snprintf(m->disk_name,sizeof(m->disk_name),"mmcblk%u",number);
	}
	if(dir)closedir(dir);
	if(ambiguous || !*m->disk_name || !sysvalue(m->disk_name,"device/cid",m->cid,sizeof(m->cid)) ||
	   strlen(m->cid)!=32 || strspn(m->cid,"0123456789abcdef")!=32 || (expected_cid && strcmp(expected_cid,m->cid)))
		return "The internal eMMC could not be identified.";
	m->disk=odr_open_boot_device(m->disk_name,O_RDONLY);
	uint64_t size=0;
	if(m->disk<0 || ioctl(m->disk,BLKGETSIZE64,&size))return "Cannot read the internal eMMC.";
	const char *layout=odr_check_layout(m->disk,size/512,true);
	m->legacy=!strcmp(layout,"legacy");
	if(m->legacy){
		char actual[16],cid[33];
		if(strcmp(m->disk_name,"mmcblk0") || !odr_legacy_discover(true,actual,cid) ||
		   strcmp(model,actual) || strcmp(m->cid,cid))return "Cannot verify the factory Legacy bootloader area.";
	}else if(strcmp(layout,"gpt-both"))return "Cannot verify the internal partition layout.";
	snprintf(m->boot_name,sizeof(m->boot_name),"%sboot0",m->disk_name);
	m->boot=odr_open_boot_device(m->boot_name,O_RDONLY);
	if(m->boot<0 || ioctl(m->boot,BLKGETSIZE64,&size) || size<ODR_LEGACY_BOOT_BYTES || size>16U*1024*1024)
		return "Cannot read the internal eMMC boot0 area.";
	m->boot_bytes=(size_t)size;
	odr_boot_media_inspect(m,model);
	return NULL;
}

const char *odr_boot_area_label(enum odr_boot_state state)
{
	switch(state){
	case BOOT_CURRENT:return "current";
	case BOOT_OLD:return "recognized older version";
	case BOOT_EMPTY:return "empty";
	case BOOT_WRONG_MODEL:return "wrong model";
	case BOOT_UNKNOWN:return "unlisted version";
	default:return "unreadable";
	}
}

const char *odr_boot_media_blocker(const struct odr_boot_media *m)
{
	if(m->legacy && m->legacy_state==BOOT_WRONG_MODEL)return "Legacy U-Boot belongs to another receiver model.";
	if(m->legacy && m->legacy_state==BOOT_UNREADABLE)return "Cannot read the Legacy U-Boot.";
	if(m->legacy && m->legacy_state==BOOT_EMPTY)return "The Legacy bootloader area is empty.";
	if(m->boot_state==BOOT_WRONG_MODEL)return "U-Boot in eMMC boot0 belongs to another receiver model.";
	if(m->boot_state==BOOT_UNREADABLE)return "Cannot read U-Boot from eMMC boot0.";
	if(!m->legacy && m->boot_state==BOOT_EMPTY)return "The eMMC boot0 area is empty and no Legacy boot area is available.";
	return NULL;
}

bool odr_boot_media_current(const struct odr_boot_media *m)
{
	return m->boot_state==BOOT_CURRENT && (!m->legacy || m->legacy_state==BOOT_CURRENT);
}

const char *odr_boot_media_label(const struct odr_boot_media *m)
{
	const char *reason=odr_boot_media_blocker(m);
	if(reason)return reason;
	if(odr_boot_media_current(m))return "Original Dreambox U-Boot (current)";
	if(m->boot_state==BOOT_UNKNOWN || (m->legacy && m->legacy_state==BOOT_UNKNOWN))
		return "Installed U-Boot version unknown. You can install the original bootloader for this receiver.";
	if(m->boot_state==BOOT_EMPTY)return "Legacy U-Boot present; eMMC boot0 is empty. Bootloader update required.";
	return "Recognized older Dreambox U-Boot. Bootloader update required.";
}

const char *odr_gpt_firmware_blocker(const struct odr_boot_media *m, const char *model, const char *fp)
{
	const char *why=odr_boot_media_blocker(m);
	if(why)return why;
	if(!odr_boot_media_current(m))return "Update Bootloader in Maintenance > Device firmware before converting to GPT.";
	if(!strcmp(model,"one") && !strcmp(fp,"1.15"))return NULL;
	if(!strcmp(model,"two") && !strcmp(fp,"1.14"))return NULL;
	return !strcmp(model,"one")?"Front processor 1.15 is required. Update it in Maintenance > Device firmware.":
		"Front processor 1.14 is required. Update it in Maintenance > Device firmware.";
}

const char *odr_boot_media_install(struct odr_boot_media *m, const char *model, const char *file,
                                  int boot_backup, int legacy_backup, bool hardware)
{
	odr_boot_media_inspect(m,model);
	const char *why=odr_boot_media_blocker(m);
	if(why)return why;
	uint8_t *payload=NULL;size_t len=0;
	if(!odr_bootloader_payload(file,model,&payload,&len))return "Invalid signed U-Boot payload for this model.";
	/* With no known boot0 image on Legacy, prepare it from the bounded
	 * factory boot area first, retaining the active copy until verification. */
	if(m->legacy && (m->boot_state==BOOT_EMPTY || m->boot_state==BOOT_UNKNOWN)){
		uint8_t *area=malloc(ODR_LEGACY_BOOT_BYTES);
		if(!area || pread(m->disk,area,ODR_LEGACY_BOOT_BYTES,0)!=ODR_LEGACY_BOOT_BYTES)
			why="Could not read the complete Legacy bootloader area.";
		else{
			memcpy(area+512,payload,len);
			if(!odr_bootloader_write_verified(m->boot,0,area,ODR_LEGACY_BOOT_BYTES,
			                                 boot_backup,m->boot_bytes,hardware))
				why="Could not prepare and verify the eMMC boot0 area.";
		}
		free(area);
	}else if(m->boot_state!=BOOT_CURRENT &&
	         !odr_bootloader_replace(m->boot,payload,len,boot_backup,m->boot_bytes,hardware))
		why="Could not update and verify eMMC boot0.";
	if(!why && !odr_bootloader_matches(m->boot,payload,len))why="U-Boot read-back from boot0 failed.";
	if(!why && m->legacy && m->legacy_state!=BOOT_CURRENT &&
	   !odr_bootloader_replace(m->disk,payload,len,legacy_backup,ODR_LEGACY_BOOT_BYTES,hardware))
		why="Could not update and verify the Legacy U-Boot.";
	if(!why && m->legacy && !odr_bootloader_matches(m->disk,payload,len))why="Legacy U-Boot read-back failed.";
	free(payload);
	return why;
}
