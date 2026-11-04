/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <unistd.h>
#include "image-store.h"
#include "progress.h"

static bool identity(const char *id)
{
	return strlen(id)==6 && strspn(id,"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789")==6;
}

static uint64_t available(void)
{
	char row[256];unsigned long long kb=0;FILE *file=fopen("/proc/meminfo","r");
	while(file && fgets(row,sizeof(row),file))if(sscanf(row,"MemAvailable: %llu kB",&kb)==1)break;
	if(file)fclose(file);
	return kb*1024ULL;
}

uint64_t odr_image_limit(void)
{
	uint64_t ram=available(),reserve=128ULL*1024*1024;
	if(ram<=reserve)return 0;
	uint64_t limit=(ram-reserve)/2,maximum=768ULL*1024*1024;
	struct statvfs space;
	if(statvfs("/run/odr",&space))return 0;
	uint64_t free_bytes=(uint64_t)space.f_bavail*space.f_frsize;
	if(free_bytes<=32ULL*1024*1024)return 0;
	uint64_t staging=(free_bytes-32ULL*1024*1024)/2;
	if(staging<limit)limit=staging;
	return limit<maximum?limit:maximum;
}

void odr_image_discard(const struct odr_image *image)
{
	if(!identity(image->id))return;
	char directory[128],path[256];snprintf(directory,sizeof(directory),"/run/odr/image-%s",image->id);
	const char *files[]={"input","input.headers","rootfs","kernel.gz","model.dtb","plan","name","slot-kernel.img"};
	for(size_t i=0;i<sizeof(files)/sizeof(files[0]);i++){snprintf(path,sizeof(path),"%s/%s",directory,files[i]);unlink(path);}
	for(unsigned int i=0;i<8;i++){snprintf(path,sizeof(path),"%s/kernel-%u.gz",directory,i);unlink(path);}
	rmdir(directory);
}

bool odr_image_begin(struct odr_image *image,const char *name)
{
	memset(image,0,sizeof(*image));
	if(!*name || strlen(name)>=sizeof(image->name) || strpbrk(name,"\r\n"))return false;
	/* The API operation lock excludes a concurrent consumer. Reclaim only the
	 * fixed components we created, including interrupted transfers. */
	unlink("/run/odr/image.current");
	DIR *dir=opendir("/run/odr");struct dirent *entry;
	while(dir && (entry=readdir(dir)))if(!strncmp(entry->d_name,"image-",6) && identity(entry->d_name+6)) {
		struct odr_image old={0};memcpy(old.id,entry->d_name+6,7);odr_image_discard(&old);
	}
	if(dir)closedir(dir);
	snprintf(image->directory,sizeof(image->directory),"/run/odr/image-XXXXXX");
	if(!mkdtemp(image->directory))return false;
	memcpy(image->id,image->directory+strlen(image->directory)-6,7);
	snprintf(image->name,sizeof(image->name),"%s",name);
	return true;
}

bool odr_image_receive(const struct odr_image *image,uint64_t size,char *error,size_t error_size)
{
	if(!size || size>odr_image_limit()){snprintf(error,error_size,"Image exceeds the available RAM upload limit");return false;}
	char path[256];snprintf(path,sizeof(path),"%s/input",image->directory);
	int fd=open(path,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
	if(fd<0)return false;
	bool ok=true;unsigned char buffer[65536];uint64_t remaining=size;
	struct odr_progress progress;odr_progress_begin(&progress,"upload",size);
	while(remaining) {
		size_t wanted=remaining<sizeof(buffer)?(size_t)remaining:sizeof(buffer);
		size_t n=fread(buffer,1,wanted,stdin);
		if(!n){snprintf(error,error_size,"Image upload was interrupted");ok=false;break;}
		struct statvfs space;
		if(available()<96ULL*1024*1024 || fstatvfs(fd,&space) || (uint64_t)space.f_bavail*space.f_frsize<32ULL*1024*1024){snprintf(error,error_size,"Insufficient free RAM for upload");ok=false;break;}
		for(size_t done=0;done<n;) {
			ssize_t written=write(fd,buffer+done,n-done);
			if(written<0 && errno==EINTR)continue;
			if(written<=0){ok=false;break;}done+=(size_t)written;
		}
		if(!ok)break;
		remaining-=n;
		odr_progress_update(&progress,size-remaining,size);
	}
	if(ok && fsync(fd))ok=false;
	if(close(fd))ok=false;
	return ok;
}

static bool read_plan(struct odr_image *image)
{
	char path[256],row[256];snprintf(path,sizeof(path),"%s/plan",image->directory);
	FILE *file=fopen(path,"r");if(!file)return false;
	unsigned int fields=0;
	while(fgets(row,sizeof(row),file)) {
		row[strcspn(row,"\r\n")]=0;
		if(!strncmp(row,"model=",6)){snprintf(image->model,sizeof(image->model),"%.15s",row+6);fields|=1;}
		if(!strncmp(row,"profile=",8)){snprintf(image->profile,sizeof(image->profile),"%.15s",row+8);fields|=2;}
		if(!strncmp(row,"expanded=",9)){char *end;image->expanded=strtoull(row+9,&end,10);if(*end)break;fields|=4;}
	}
	fclose(file);
	return fields==7 && (!strcmp(image->model,"one") || !strcmp(image->model,"two")) &&
	       (!strcmp(image->profile,"legacy") || !strcmp(image->profile,"modern")) && image->expanded && image->expanded<=16ULL*1024*1024*1024;
}

bool odr_image_prepare(struct odr_image *image,const char *model)
{
	struct odr_progress progress;odr_progress_begin(&progress,"checking",0);
	char input[256];snprintf(input,sizeof(input),"%s/input",image->directory);
	pid_t child=fork();if(child<0)return false;
	if(!child){execl("/usr/sbin/odr-image-archive","odr-image-archive","--prepare",input,model,image->directory,(char *)NULL);_exit(127);}
	int status;pid_t waited;do{waited=waitpid(child,&status,0);}while(waited<0 && errno==EINTR);
	if(waited!=child || !WIFEXITED(status) || WEXITSTATUS(status) || !read_plan(image) || strcmp(model,image->model))return false;
	unlink(input); /* Plain tar payloads retain their second hard link. */
	char name[256];snprintf(name,sizeof(name),"%s/name",image->directory);
	FILE *file=fopen(name,"wx");if(!file)return false;
	bool ok=fprintf(file,"%s\n",image->name)>0;if(fclose(file))ok=false;
	if(!ok)return false;
	file=fopen("/run/odr/image.current.tmp","w");if(!file)return false;
	ok=fprintf(file,"%s\n",image->id)>0;if(fclose(file))ok=false;
	return ok && !rename("/run/odr/image.current.tmp","/run/odr/image.current");
}

bool odr_image_current(struct odr_image *image)
{
	memset(image,0,sizeof(*image));FILE *file=fopen("/run/odr/image.current","r");if(!file)return false;
	char row[128];bool ok=fgets(row,sizeof(row),file)!=NULL;fclose(file);if(!ok)return false;
	row[strcspn(row,"\r\n")]=0;if(!identity(row))return false;
	memcpy(image->id,row,7);snprintf(image->directory,sizeof(image->directory),"/run/odr/image-%s",image->id);
	if(!read_plan(image))return false;
	char path[256];snprintf(path,sizeof(path),"%s/name",image->directory);
	file=fopen(path,"r");if(!file)return false;
	ok=fgets(image->name,sizeof(image->name),file)!=NULL;fclose(file);image->name[strcspn(image->name,"\r\n")]=0;
	return ok;
}
