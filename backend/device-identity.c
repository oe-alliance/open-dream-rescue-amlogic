/* SPDX-License-Identifier: MIT
 * Read-only Dreambox One/Two manufacturing identity.
 * CA field meanings derive from tpm-ca.c (C) 2019 Dream Property GmbH.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 *
 * The original boxsec/stb-core driver verifies the factory certificate and CA
 * before exposing /proc/stb/tpm/0/ca. Load boxsec to completion BEFORE starting
 * any process reading model/CA: the original driver's registration races with
 * /proc/stb/info/model reads. This helper never loads modules, talks to a TPM,
 * maps hardware, reads eMMC, or provides a direct transport fallback.
 * See analysis/DEVICE-IDENTITY-READ-PATH.txt for the static and live evidence.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <linux/magic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <unistd.h>

#define FIELD_LIMIT 128U

struct device_identity {
	char serial[32],printed_serial[96],production_date[64],mid[32],mac[18];
};

/* Proc seq files have st_size == 0. Read to EOF, with a strict byte bound,
 * rather than treating their reported file size as the available content.
 * Return 0 only for an absent tag; existing malformed files are errors. */
static int read_text_at(int directory,const char *name,char value[FIELD_LIMIT])
{
	int fd=openat(directory,name,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
	if(fd<0)return errno==ENOENT?0:-1;
	struct stat status;size_t used=0;int result=-1;
	if(fstat(fd,&status) || !S_ISREG(status.st_mode))goto done;
	while(used<FIELD_LIMIT) {
		ssize_t size=read(fd,value+used,FIELD_LIMIT-used);
		if(size<0)goto done;
		if(!size)break;
		used+=(size_t)size;
	}
	/* The driver's formatter always appends exactly one LF. A missing LF,
	 * embedded NUL/control byte, or full buffer cannot be a complete field. */
	if(!used || used==FIELD_LIMIT || value[used-1]!='\n')goto done;
	used--;
	if(!used)goto done;
	for(size_t i=0;i<used;i++)if((unsigned char)value[i]<32 || (unsigned char)value[i]>126)goto done;
	value[used]=0;result=1;
done:
	close(fd);return result;
}

static int hex_digit(unsigned char ch)
{
	if(ch>='0' && ch<='9')return ch-'0';
	if(ch>='a' && ch<='f')return ch-'a'+10;
	if(ch>='A' && ch<='F')return ch-'A'+10;
	return -1;
}

static bool hex_bytes(const char *text,uint8_t *bytes,size_t capacity,size_t *length)
{
	size_t size=strlen(text);
	if(!size || size%2 || size/2>capacity)return false;
	for(size_t i=0;i<size;i+=2) {
		int high=hex_digit((unsigned char)text[i]),low=hex_digit((unsigned char)text[i+1]);
		if(high<0 || low<0)return false;
		bytes[i/2]=(uint8_t)(high*16+low);
	}
	*length=size/2;return true;
}

static bool number_value(char *out,size_t capacity,const char *text)
{
	uint8_t bytes[8];size_t length;
	if(!hex_bytes(text,bytes,sizeof(bytes),&length))return false;
	uint64_t value=0;
	for(size_t i=0;i<length;i++)value=value*256+bytes[i];
	int size=snprintf(out,capacity,"%" PRIu64,value);
	return size>0 && (size_t)size<capacity;
}

static bool text_value(char *out,size_t capacity,const char *text)
{
	size_t length=strlen(text);
	if(!length || length>=capacity)return false;
	for(size_t i=0;i<length;i++)if((unsigned char)text[i]<32 || (unsigned char)text[i]>126)return false;
	memcpy(out,text,length+1);return true;
}

static void normalize_date(char date[64])
{
	if(strlen(date)!=8)return;
	for(size_t i=0;i<8;i++)if(date[i]<'0' || date[i]>'9')return;
	unsigned int year=0;
	for(size_t i=0;i<4;i++)year=year*10+(unsigned int)(date[i]-'0');
	unsigned int month=(unsigned int)(date[4]-'0')*10+(unsigned int)(date[5]-'0');
	unsigned int day=(unsigned int)(date[6]-'0')*10+(unsigned int)(date[7]-'0');
	const unsigned int days[]={31,28,31,30,31,30,31,31,30,31,30,31};
	if(!year || month<1 || month>12 || !day)return;
	unsigned int maximum=days[month-1];
	if(month==2 && !(year%4) && ((year%100) || !(year%400)))maximum++;
	if(day>maximum)return;
	/* Preserve any unknown/invalid date representation verbatim. */
	char normalized[64];snprintf(normalized,sizeof(normalized),"%.4s-%.2s-%.2s",date,date+4,date+6);
	strcpy(date,normalized);
}

static bool read_identity_at(int directory,struct device_identity *identity)
{
	struct device_identity parsed={0};char value[FIELD_LIMIT];int found;
	memset(identity,0,sizeof(*identity));
	/* 01 and 03 are big-endian binary values printed as contiguous hexbytes.
	 * Never use the legacy /proc/stb/tpm/0/serial cache: it is zero for TPMv2. */
	if(read_text_at(directory,"01",value)!=1 || !number_value(parsed.mid,sizeof(parsed.mid),value))return false;
	if(read_text_at(directory,"03",value)!=1 || !number_value(parsed.serial,sizeof(parsed.serial),value))return false;
	found=read_text_at(directory,"04",value);
	if(found<0)return false;
	if(found) {
		uint8_t mac[6];size_t length;
		if(!hex_bytes(value,mac,sizeof(mac),&length) || length!=6)return false;
		snprintf(parsed.mac,sizeof(parsed.mac),"%02X:%02X:%02X:%02X:%02X:%02X",mac[0],mac[1],mac[2],mac[3],mac[4],mac[5]);
	}
	found=read_text_at(directory,"06",value);
	if(found<0 || (found && !text_value(parsed.production_date,sizeof(parsed.production_date),value)))return false;
	if(found)normalize_date(parsed.production_date);
	found=read_text_at(directory,"07",value);
	if(found<0 || (found && !text_value(parsed.printed_serial,sizeof(parsed.printed_serial),value)))return false;
	*identity=parsed;return true;
}

static bool read_device(const char *expected,struct device_identity *identity)
{
	if(strcmp(expected,"one") && strcmp(expected,"two"))return false;
	/* Both fixed directories must be kernel procfs, never fixture paths or
	 * environment overrides. Only the file-only unit test supplies fixtures. */
	int info=open("/proc/stb/info",O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
	int ca=-1;bool ok=false;char model[FIELD_LIMIT];struct statfs fs;
	if(info<0)return false;
	if(fstatfs(info,&fs) || fs.f_type!=PROC_SUPER_MAGIC ||
	   read_text_at(info,"model",model)!=1 || strcmp(model,expected))goto done;
	ca=open("/proc/stb/tpm/0/ca",O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
	if(ca<0 || fstatfs(ca,&fs) || fs.f_type!=PROC_SUPER_MAGIC)goto done;
	ok=read_identity_at(ca,identity);
done:
	if(ca>=0)close(ca);
	close(info);return ok;
}

static void json_string(const char *value)
{
	putchar('"');
	for(const unsigned char *p=(const unsigned char *)value;*p;p++) {
		if(*p=='"' || *p=='\\')putchar('\\');
		putchar(*p);
	}
	putchar('"');
}

static void print_identity(const struct device_identity *identity)
{
	fputs("{\"serial\":",stdout);json_string(identity->serial);
	fputs(",\"printedSerial\":",stdout);json_string(identity->printed_serial);
	fputs(",\"productionDate\":",stdout);json_string(identity->production_date);
	fputs(",\"mid\":",stdout);json_string(identity->mid);
	fputs(",\"mac\":",stdout);json_string(identity->mac);puts("}");
}

#ifndef ODR_IDENTITY_TEST
int main(int argc,char **argv)
{
	bool fields=argc==3 && !strcmp(argv[1],"--read-fields");
	if(argc!=3 || (strcmp(argv[1],"--read") && !fields)) {
		fputs("Usage: odr-device-identity --read one|two | --read-fields one|two\n",stderr);return 64;
	}
	/* No retry or hardware transaction. The default alarm action also bounds
	 * a malfunctioning proc callback; launch once in the init background. */
	alarm(3);struct device_identity identity;
	bool ok=read_device(argv[2],&identity);alarm(0);
	if(!ok){fputs("Verified factory identity is unavailable.\n",stderr);return 1;}
	if(fields)printf("serial=%s\nprintedSerial=%s\nproductionDate=%s\nmid=%s\nmac=%s\n",identity.serial,identity.printed_serial,identity.production_date,identity.mid,identity.mac);
	else print_identity(&identity);
	return 0;
}
#endif
