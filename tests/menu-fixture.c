/* SPDX-License-Identifier: GPL-3.0-only
 * Link with menu-repair.c, config-file.c and sha256.c using the wrappers
 * listed in test-menu-fixture.sh. Simulate mount/sysfs only, so crashes,
 * corrupt file backup, readback and stale-plan checks run on real files. */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "config-file.h"
#include "sha256.h"
static char base[256],data[320],runtime[320];static bool mountroot;
static const char *cid="123456789abcdef0123456789abcdef0";
extern int odr_repair_menu(const char *,const char *);
extern FILE *__real_fopen(const char *,const char *);
extern int __real_open(const char *,int,...),__real_access(const char *,int),__real_unlink(const char *);
extern char *__real_mkdtemp(char *);
extern bool __real_odr_config_save(const char *,const char *,const char *,size_t);
extern int __real_odr_config_load(const char *,char *,size_t);
FILE *__wrap_fopen(const char *p,const char *m){
	if(!strncmp(p,"/sys/",5)){
		const char *s=strstr(p,"/device/cid")?cid:strstr(p,"mmcblk0p5/uevent")?"PARTNAME=dreambox-rootfs\n":strstr(p,"mmcblk0p6/uevent")?"PARTNAME=dreambox-rootfs1\n":NULL;
		if(!s){errno=ENOENT;return NULL;}return fmemopen((void *)s,strlen(s),"r");
	}return __real_fopen(p,m);
}
static const char *mapped(const char *p,char b[512]){
	if(!strncmp(p,"/run/odr/",9)){snprintf(b,512,"%s/%s",runtime,p+9);return b;}return p;
}
int __wrap_open(const char *p,int flags,...){mode_t mode=0;if(flags&O_CREAT){va_list a;va_start(a,flags);mode=va_arg(a,int);va_end(a);}char b[512];if((flags&O_DIRECTORY) && !strncmp(p,"./menu-",7))return __real_open(data,flags,mode);return __real_open(mapped(p,b),flags,mode);}
int __wrap_access(const char *p,int m){char b[512];return __real_access(mapped(p,b),m);}
int __wrap_unlink(const char *p){char b[512];return __real_unlink(mapped(p,b));}
char *__wrap_mkdtemp(char *p){static char name[64];(void)p;/* caller later uses its original string */strcpy(name,"./menu-XXXXXX");assert(strlen(name)<=strlen(p));strcpy(p,name);return __real_mkdtemp(p);}
int __wrap_unshare(int flags){(void)flags;return 0;}
int __wrap_mount(const char *device,const char *where,const char *type,unsigned long flags,const void *opt){
	(void)type;(void)opt;if(!device)return (flags&MS_PRIVATE)?0:-1;
	if(!strcmp(device,"/dev/mmcblk0p6")){errno=EINVAL;return -1;}
	if(!strcmp(device,"/dev/mmcblk0p5")){assert(flags&MS_RDONLY);mountroot=true;return 0;}
	assert(!strcmp(device,"/dev/mmcblk0p4"));assert(!rmdir(where) && !symlink(data,where));mountroot=false;return 0;
}
int __wrap_umount(const char *where){if(!mountroot)assert(!unlink(where) && !mkdir(where,0700));mountroot=false;return 0;}
bool odr_menu_discover(const char *slot,unsigned *n,char d[64],char m[16]){*n=atoi(strrchr(slot,'p')+1);strcpy(d,"mmcblk0p4");strcpy(m,"one");return true;}
bool odr_storage_device(const char *id,struct stat *s){(void)id;memset(s,0,sizeof(*s));return true;}
bool odr_storage_mounted(dev_t dev){(void)dev;return false;}
bool odr_kernel_file(const char *a,const char *b,const char *c,char *d,size_t e){(void)a;(void)b;(void)c;(void)d;(void)e;return false;}
bool __wrap_odr_config_save(const char *d,const char *n,const char *s,size_t z){return __real_odr_config_save(!strcmp(d,"/run/odr")?runtime:d,n,s,z);}
int __wrap_odr_config_load(const char *s,char *out,size_t z){char b[512];return __real_odr_config_load(mapped(s,b),out,z);}
static int run(bool apply){fflush(NULL);pid_t p=fork();assert(p>=0);if(!p)exit(odr_repair_menu(apply?"--repair-menu":"--preview-menu",cid));int s;assert(waitpid(p,&s,0)==p && WIFEXITED(s));return WEXITSTATUS(s);}
int main(void){
	assert(getcwd(base,sizeof(base)));snprintf(data,sizeof(data),"%s/data",base);snprintf(runtime,sizeof(runtime),"%s/run",base);assert(!mkdir(data,0700) && !mkdir(runtime,0700));
	char original[384],bak[432],digest[65];snprintf(original,sizeof(original),"%s/bootconfig.txt",data);
	assert(run(true)!=0 && !run(false) && access(original,F_OK)!=0);
	FILE *f=fopen(original,"wb");assert(f && fwrite("bad\0config",1,10,f)==10 && !fclose(f));
	assert(run(true)!=0);assert(!run(false));odr_sha256_bytes((const unsigned char *)"bad\0config",10,digest);snprintf(bak,sizeof(bak),"%s/bootconfig.before-repair-%.16s",data,digest);
	assert(!run(true));char b[4096];int n=odr_config_load(bak,b,sizeof(b));assert(n==10 && !memcmp(b,"bad\0config",10));
	n=odr_config_load(original,b,sizeof(b));assert(n>0);b[n]=0;assert(strstr(b,"timeout=5\n") && strstr(b,"default=2\n") && strstr(b,"[Image 2]")<strstr(b,"[Dreambox Recovery]"));
	assert(!unlink(original) && !run(false) && !run(true) && !access(original,F_OK));puts("PASS repair: preview never changes data, stale plans rejected, corrupt bytes retained, missing configuration recreated, recovery default for empty slots");
}
