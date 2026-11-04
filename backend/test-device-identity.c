/* SPDX-License-Identifier: MIT */
#define ODR_IDENTITY_TEST
#include "device-identity.c"
#include <assert.h>
#include <stdlib.h>

static void fixture_bytes(int directory,const char *name,const void *bytes,size_t length)
{
	int fd=openat(directory,name,O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC|O_NOFOLLOW,0600);
	assert(fd>=0 && write(fd,bytes,length)==(ssize_t)length);assert(!close(fd));
}

static void fixture_text(int directory,const char *name,const char *text)
{
	fixture_bytes(directory,name,text,strlen(text));
}

static void fixture(int directory)
{
	/* Same format family as the real One capture, with synthetic identifiers. */
	fixture_text(directory,"01","18\n");
	fixture_text(directory,"03","00001234\n");
	fixture_text(directory,"04","000934010203\n");
	fixture_text(directory,"06","20200314\n");
	fixture_text(directory,"07","431424000004660\n");
}

static void rejected(int directory,const char *name,const char *value)
{
	fixture(directory);fixture_text(directory,name,value);
	struct device_identity identity;memset(&identity,0xaa,sizeof(identity));
	assert(!read_identity_at(directory,&identity));
	const struct device_identity empty={0};assert(!memcmp(&identity,&empty,sizeof(identity)));
}

static void date_case(const char *input,const char *expected)
{
	char date[64];assert(text_value(date,sizeof(date),input));normalize_date(date);
	assert(!strcmp(date,expected));
}

static void check_json(const struct device_identity *identity)
{
	FILE *capture=tmpfile();assert(capture);assert(!fflush(stdout));
	int saved=dup(STDOUT_FILENO);assert(saved>=0);
	assert(dup2(fileno(capture),STDOUT_FILENO)>=0);
	print_identity(identity);assert(!fflush(stdout));
	assert(dup2(saved,STDOUT_FILENO)>=0);assert(!close(saved));
	assert(!fseek(capture,0,SEEK_SET));char output[512]={0};
	assert(fread(output,1,sizeof(output)-1,capture)>0);
	assert(strstr(output,"\"printedSerial\":\"AB\\\"CD\\\\EF=12\""));
	assert(strstr(output,"\"productionDate\":\"2020-03-14\""));
	assert(!fclose(capture));
}

int main(void)
{
	char path[]="/tmp/odr-identity-fixture-XXXXXX";assert(mkdtemp(path));
	int directory=open(path,O_RDONLY|O_DIRECTORY|O_CLOEXEC);assert(directory>=0);
	struct device_identity identity;fixture(directory);
	assert(read_identity_at(directory,&identity));
	assert(!strcmp(identity.mid,"24") && !strcmp(identity.serial,"4660"));
	assert(!strcmp(identity.printed_serial,"431424000004660"));
	assert(!strcmp(identity.production_date,"2020-03-14"));
	assert(!strcmp(identity.mac,"00:09:34:01:02:03"));
	fixture_text(directory,"03","FFFFFFFFFFFFFFFF\n");
	assert(read_identity_at(directory,&identity) && !strcmp(identity.serial,"18446744073709551615"));
	fixture_text(directory,"03","00\n");
	assert(read_identity_at(directory,&identity) && !strcmp(identity.serial,"0"));
	rejected(directory,"03","0001234\n");
	rejected(directory,"03","000000000000000000\n");
	rejected(directory,"03","0x1234\n");
	rejected(directory,"03","12 34\n");
	rejected(directory,"03","-123\n");
	rejected(directory,"03","12g4\n");
	rejected(directory,"01","\n");
	rejected(directory,"01","18");
	rejected(directory,"01","18\r\n");
	rejected(directory,"01","18\n\n");
	rejected(directory,"04","0009340102\n");
	rejected(directory,"04","00093401020304\n");
	rejected(directory,"07","text\nextra\n");
	rejected(directory,"07","text\tvalue\n");
	rejected(directory,"07","text\xc3\xa4\n");
	fixture(directory);fixture_bytes(directory,"07","AB\0CD\n",6);
	assert(!read_identity_at(directory,&identity));
	char long_value[FIELD_LIMIT+1];memset(long_value,'A',sizeof(long_value));long_value[sizeof(long_value)-1]='\n';
	fixture(directory);fixture_bytes(directory,"07",long_value,sizeof(long_value));
	assert(!read_identity_at(directory,&identity));
	fixture(directory);assert(!unlinkat(directory,"03",0));
	assert(!read_identity_at(directory,&identity));
	fixture(directory);assert(!unlinkat(directory,"04",0));assert(!unlinkat(directory,"06",0));assert(!unlinkat(directory,"07",0));
	assert(read_identity_at(directory,&identity));
	assert(!*identity.mac && !*identity.production_date && !*identity.printed_serial);
	/* Refuse symbolic links, directories, and FIFOs without waiting for writers. */
	assert(!symlinkat("03",directory,"04"));assert(!read_identity_at(directory,&identity));assert(!unlinkat(directory,"04",0));
	assert(!mkdirat(directory,"04",0700));assert(!read_identity_at(directory,&identity));assert(!unlinkat(directory,"04",AT_REMOVEDIR));
	assert(!mkfifoat(directory,"04",0600));assert(!read_identity_at(directory,&identity));assert(!unlinkat(directory,"04",0));
	date_case("20200229","2020-02-29");date_case("20000229","2000-02-29");
	date_case("19000229","19000229");date_case("20210229","20210229");
	date_case("20200431","20200431");date_case("20201301","20201301");
	date_case("20200001","20200001");date_case("20200100","20200100");
	date_case("00000101","00000101");date_case("unknown","unknown");
	date_case("2020-03-14","2020-03-14");
	fixture(directory);fixture_text(directory,"07","AB\"CD\\EF=12\n");
	assert(read_identity_at(directory,&identity));check_json(&identity);
	const char *names[]={"01","03","04","06","07"};
	for(size_t i=0;i<sizeof(names)/sizeof(names[0]);i++)assert(!unlinkat(directory,names[i],0));
	assert(!close(directory));assert(!rmdir(path));
	puts("PASS identity: synthetic proc files, hex/uint64/MAC parsing, date validation, ASCII/length/truncation rejection, optional/missing tags, no-follow file checks, JSON escaping; no hardware access");
	return 0;
}
