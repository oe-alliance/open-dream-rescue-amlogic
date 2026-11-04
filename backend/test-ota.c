/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "ota.h"
#include "progress.h"
int main(void)
{
	static struct odr_ota_entry entries[ODR_OTA_MAX];char error[256];
	const char *catalog="# Dreambox One\r\nOpenATV_8.0_E2 https://images.mynonpublic.com/openatv/8.0/current.php?open=dreamone\r\nOpenATV_8.1_E2 https://images.mynonpublic.com/openatv/8.1/current.php?open=dreamone\n";
	assert(odr_ota_parse(catalog,strlen(catalog),entries,error,sizeof(error))==2);
	assert(!strcmp(entries[1].name,"OpenATV_8.1_E2"));assert(strstr(entries[1].url,"open=dreamone"));
	char id[41];snprintf(id,sizeof(id),"%s",entries[0].id);
	const char *quoted="\"OpenATV_8.0_E2\",\"https://images.mynonpublic.com/openatv/8.0/current.php?open=dreamone\"\n";
	assert(odr_ota_parse(quoted,strlen(quoted),entries,error,sizeof(error))==1);assert(!strcmp(id,entries[0].id));
	const char *bad[]={"A http://example.org/file.zip","A file:///etc/passwd","A https://user@example.org/file","A https://example.org/a b","\"A\",\"https://example.org\",extra","missingurl","A https://example.org/\\file"};
	for(size_t i=0;i<sizeof(bad)/sizeof(bad[0]);i++)assert(odr_ota_parse(bad[i],strlen(bad[i]),entries,error,sizeof(error))<0);
	assert(odr_ota_parse("x\0y",3,entries,error,sizeof(error))<0);
	char path[]="/tmp/odr-header-test-XXXXXX";int fd=mkstemp(path);assert(fd>=0);close(fd);
	const struct {const char *headers;uint64_t size;} responses[]={
		{"HTTP/1.1 302 Found\r\nContent-Length: 42\r\n\r\nHTTP/2 200\r\ncontent-length: 186698113\r\n\r\n",186698113},
		{"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Length: 42\r\n\r\n",0},
		{"HTTP/1.1 200 OK\r\nContent-Length: 42\r\nTransfer-Encoding: chunked\r\n\r\n",0},
		{"HTTP/1.1 404 Not Found\r\nContent-Length: 42\r\n\r\n",0},
		{"HTTP/1.1 200 OK\r\nContent-Length: -10\r\n\r\n",0},
		{"HTTP/1.1 200 OK\r\nContent-Length: 184467440737095516160\r\n\r\n",0},
		{"HTTP/1.1 200 OK\r\nContent-Length: 123x\r\n\r\n",0},
		{"HTTP/1.1 200 OK\r\nContent-Type: application/zip\r\n\r\n",0}
	};
	for(size_t i=0;i<sizeof(responses)/sizeof(responses[0]);i++) {
		FILE *file=fopen(path,"w");assert(file);assert(fputs(responses[i].headers,file)>=0);assert(!fclose(file));
		assert(odr_http_content_length(path)==responses[i].size);
	}
	unlink(path);
	puts("PASS OTA catalogue and progress headers: redirect size, unknown/chunked length, error and malformed sizes");return 0;
}
