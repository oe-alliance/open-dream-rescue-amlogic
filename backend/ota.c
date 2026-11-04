/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <unistd.h>
#include "mincrypt/sha.h"
#include "ota.h"
#include "progress.h"

static int failure(char *error, size_t size, const char *message)
{
	snprintf(error,size,"%s",message);return -1;
}

bool odr_http_url(const char *url)
{
	if(strncmp(url,"https://",8) || strlen(url)>=2048)return false;
	const char *host=url+8,*end=strpbrk(host,"/?#");if(!end)end=host+strlen(host);
	if(host==end || memchr(host,'@',(size_t)(end-host)))return false;
	for(const unsigned char *p=(const unsigned char *)url;*p;p++)if(*p<=32 || *p>=127 || *p=='\\')return false;
	return true;
}

int odr_ota_parse(const char *text,size_t length,struct odr_ota_entry entries[ODR_OTA_MAX],char *error,size_t error_size)
{
	if(length>65536 || memchr(text,0,length))return failure(error,error_size,"Invalid OTA catalogue size or encoding");
	char *copy=strndup(text,length);if(!copy)return failure(error,error_size,"Cannot allocate OTA catalogue");
	char *save=NULL;int count=0;bool ok=true;
	for(char *row=strtok_r(copy,"\r\n",&save);row;row=strtok_r(NULL,"\r\n",&save)) {
		while(isspace((unsigned char)*row))row++;
		char *tail=row+strlen(row);while(tail>row && isspace((unsigned char)tail[-1]))*--tail=0;
		if(!*row || *row=='#')continue;
		char *name=row,*url;
		if(*row=='"') {
			name=++row;char *quote=strchr(row,'"');
			if(!quote){ok=false;break;}*quote++=0;
			while(*quote==' ' || *quote=='\t')quote++;
			if(*quote++!=','){ok=false;break;}
			while(*quote==' ' || *quote=='\t')quote++;
			if(*quote++!='"'){ok=false;break;}
			url=quote;quote=strchr(url,'"');
			if(!quote || quote[1]){ok=false;break;}*quote=0;
		} else {
			url=strpbrk(row," \t");if(!url){ok=false;break;}*url++=0;
			while(*url==' ' || *url=='\t')url++;
		}
		if(count>=ODR_OTA_MAX || !*name || strlen(name)>=sizeof(entries[0].name) || !odr_http_url(url)){ok=false;break;}
		for(const unsigned char *p=(const unsigned char *)name;*p;p++)if(*p<32 || *p==127)ok=false;
		if(!ok)break;
		struct odr_ota_entry entry;
		snprintf(entry.name,sizeof(entry.name),"%s",name);snprintf(entry.url,sizeof(entry.url),"%s",url);
		SHA_CTX sha;SHA_init(&sha);SHA_update(&sha,name,(int)strlen(name)+1);SHA_update(&sha,url,(int)strlen(url));
		const unsigned char *digest=SHA_final(&sha);
		for(size_t i=0;i<20;i++)snprintf(entry.id+2*i,3,"%02x",digest[i]);
		bool duplicate=false;for(int i=0;i<count;i++)if(!strcmp(entries[i].id,entry.id))duplicate=true;
		if(!duplicate)entries[count++]=entry;
	}
	free(copy);
	return ok?count:failure(error,error_size,"Invalid OTA catalogue entry; expected NAME HTTPS_URL or quoted CSV");
}

bool odr_http_download(const char *url,const char *output,uint64_t limit,char *error,size_t error_size)
{
	if(!odr_http_url(url) || !limit){failure(error,error_size,"An HTTPS source and a download limit are required");return false;}
	int fd=open(output,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
	if(fd<0){failure(error,error_size,"Cannot create download file");return false;}
	char headers[512];int header_size=snprintf(headers,sizeof(headers),"%s.headers",output);
	int header_fd=header_size>0 && (size_t)header_size<sizeof(headers)?open(headers,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600):-1;
	if(header_fd<0){close(fd);unlink(output);failure(error,error_size,"Cannot create download headers");return false;}close(header_fd);
	int pipefd[2];if(pipe2(pipefd,O_CLOEXEC)){close(fd);unlink(output);unlink(headers);return false;}
	struct odr_progress progress={0};bool report=limit>65536;
	if(report)odr_progress_begin(&progress,"download",0);
	pid_t child=fork();
	if(!child) {
		if(dup2(pipefd[1],1)<0)_exit(126);
		close(pipefd[0]);close(pipefd[1]);
		/* Long-lived rescue installations must also download with stale CAs or no RTC.
		 * HTTPS encrypts the transfer; peer authentication is intentionally disabled.
		 * This applies to both catalogue and image downloads. */
		execl("/usr/bin/curl","curl","--disable","--fail","--location","--max-redirs","5","--proto","=https","--proto-redir","=https","--connect-timeout","15","--max-time",limit<=65536?"30":"3600","--speed-limit","1024","--speed-time","60","--silent","--show-error","--insecure","--dump-header",headers,"--url",url,(char *)NULL);
		_exit(127);
	}
	close(pipefd[1]);bool ok=child>0;uint64_t total=0,expected=0;unsigned char buffer[65536];
	if(!ok)failure(error,error_size,"Cannot start HTTPS download");
	while(ok) {
		ssize_t n=read(pipefd[0],buffer,sizeof(buffer));
		if(n<0 && errno==EINTR)continue;
		if(!n)break;
		if(n<0){failure(error,error_size,"Cannot read HTTPS download");ok=false;break;}
		if(!total && report)expected=odr_http_content_length(headers);
		total+=(uint64_t)n;
		if(total>limit){failure(error,error_size,"Download exceeds the available image size limit");ok=false;break;}
		struct statvfs space;
		if(fstatvfs(fd,&space) || (uint64_t)space.f_bavail*space.f_frsize<32*1024*1024){failure(error,error_size,"Insufficient free space for download");ok=false;break;}
		for(size_t done=0;done<(size_t)n;) {
			ssize_t written=write(fd,buffer+done,(size_t)n-done);
			if(written<0 && errno==EINTR)continue;
			if(written<=0){failure(error,error_size,"Cannot save download");ok=false;break;}done+=(size_t)written;
		}
		if(report)odr_progress_update(&progress,total,expected);
	}
	close(pipefd[0]);
	if(child>0) {
		if(!ok)kill(child,SIGTERM);
		int status;pid_t waited;
		do {waited=waitpid(child,&status,0);}while(waited<0 && errno==EINTR);
		if(ok && (waited!=child || !WIFEXITED(status) || WEXITSTATUS(status))){failure(error,error_size,"HTTPS download failed; check the source and connection");ok=false;}
	}
	if(ok && (!total || fsync(fd))){failure(error,error_size,"Download is empty or could not be synced");ok=false;}
	if(close(fd))ok=false;
	unlink(headers);
	if(ok && report)odr_progress_update(&progress,total,total);
	if(!ok)unlink(output);
	return ok;
}
