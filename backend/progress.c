/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include "progress.h"

static uint64_t milliseconds(void)
{
	struct timespec now;
	return clock_gettime(CLOCK_MONOTONIC,&now)?0:(uint64_t)now.tv_sec*1000+(uint64_t)now.tv_nsec/1000000;
}

void odr_progress_update(struct odr_progress *progress,uint64_t done,uint64_t total)
{
	if(!progress->id[0])return;
	uint64_t now=milliseconds();
	if(progress->last_ms && now-progress->last_ms<250 && (!total || done<total))return;
	progress->last_ms=now;
	int fd=open("/run/odr/job.progress.tmp",O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC|O_NOFOLLOW,0600);
	if(fd<0)return;
	int size=dprintf(fd,"%s %s %llu %llu %llu\n",progress->id,progress->phase,(unsigned long long)done,(unsigned long long)total,(unsigned long long)(now-progress->start_ms));
	if(!close(fd) && size>0)rename("/run/odr/job.progress.tmp","/run/odr/job.progress");
}

void odr_progress_begin(struct odr_progress *progress,const char *phase,uint64_t total)
{
	memset(progress,0,sizeof(*progress));const char *id=getenv("ODR_JOB_ID");
	if(!id || strlen(id)!=32 || strspn(id,"0123456789abcdef")!=32)return;
	snprintf(progress->id,sizeof(progress->id),"%s",id);
	snprintf(progress->phase,sizeof(progress->phase),"%s",phase);
	progress->start_ms=milliseconds();odr_progress_update(progress,0,total);
}

uint64_t odr_http_content_length(const char *headers)
{
	FILE *file=fopen(headers,"r");if(!file)return 0;
	char row[2048];uint64_t length=0;size_t bytes=0;int status=0;bool chunked=false;
	while(fgets(row,sizeof(row),file)) {
		bytes+=strlen(row);if(bytes>65536){length=0;break;}
		if(!strncmp(row,"HTTP/",5)){status=0;length=0;chunked=false;sscanf(row,"%*s %d",&status);}
		else if(!chunked && status>=200 && status<300 && !strncasecmp(row,"Content-Length:",15)) {
			char *value=row+15,*end;while(*value==' ' || *value=='\t')value++;
			if(*value<'0' || *value>'9')continue;
			unsigned long long n=strtoull(value,&end,10);
			while(*end==' ' || *end=='\t' || *end=='\r' || *end=='\n')end++;
			if(!*end && n<=768ULL*1024*1024)length=n;
		}
		else if(!strncasecmp(row,"Transfer-Encoding:",18)){length=0;chunked=true;}
	}
	fclose(file);return length;
}
