/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/ethtool.h>
#include <linux/magic.h>
#include <linux/sockios.h>
#include <net/if.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
#include "network-policy.h"

static bool line(const char *path,char *value,size_t size)
{
	FILE *file=fopen(path,"r");value[0]=0;
	if(!file)return false;
	bool ok=fgets(value,size,file)!=NULL;fclose(file);value[strcspn(value,"\r\n")]=0;return ok;
}

static bool save(const char *path,const char *value)
{
	char temp[256];snprintf(temp,sizeof(temp),"%s.tmp",path);
	int fd=open(temp,O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC|O_NOFOLLOW,0600);
	if(fd<0)return false;
	bool ok=dprintf(fd,"%s\n",value)>0;if(close(fd))ok=false;
	return ok && !rename(temp,path);
}

static long monotonic(void)
{
	struct timespec now;return clock_gettime(CLOCK_MONOTONIC,&now)?0:now.tv_sec;
}

static int lock_file(const char *path)
{
	int fd=open(path,O_RDWR|O_CREAT|O_CLOEXEC|O_NOFOLLOW,0600);
	if(fd>=0 && !flock(fd,LOCK_EX|LOCK_NB))return fd;
	if(fd>=0)close(fd);
	return -1;
}

static int api_lock(void)
{
	/* The CGI worker retains the same open file description across exec. */
	const char *inherited=getenv("ODR_API_LOCK_FD");
	if(!inherited)return lock_file("/run/odr/api.lock");
	char *end;long fd=strtol(inherited,&end,10);struct stat actual,expected;
	if(!*inherited || *end || fd<3 || fd>1024 || fstat((int)fd,&actual) ||
	   lstat("/run/odr/api.lock",&expected) || !S_ISREG(actual.st_mode) || actual.st_uid ||
	   actual.st_dev!=expected.st_dev || actual.st_ino!=expected.st_ino || flock((int)fd,LOCK_EX|LOCK_NB))return -1;
	return dup((int)fd);
}

static void renew(void)
{
	char value[32],path[64],comm[32];
	if(!line("/run/udhcpc.pid",value,sizeof(value)))return;
	char *end;long pid=strtol(value,&end,10);if(!*value || *end || pid<=1 || pid>4194304)return;
	snprintf(path,sizeof(path),"/proc/%ld/comm",pid);
	if(line(path,comm,sizeof(comm)) && !strcmp(comm,"udhcpc"))kill((pid_t)pid,SIGUSR1);
}

static bool standalone(void)
{
	char init[256];struct statfs fs;ssize_t n=readlink("/proc/1/exe",init,sizeof(init)-1);
	if(n<0)return false;
	init[n]=0;
	return !geteuid() && !access("/etc/odr-rescue",R_OK) && !strcmp(init,"/bin/busybox") &&
	       !statfs("/",&fs) && (fs.f_type==TMPFS_MAGIC || fs.f_type==RAMFS_MAGIC);
}

static int change(const char *mode,bool automatic)
{
	int api=api_lock(),job=-1,dhcp=-1,result=1;
	if(api<0 || (job=lock_file("/run/odr/job.lock"))<0 || (dhcp=lock_file("/run/odr-network.lock"))<0) {
		if(!automatic)fputs("A recovery or network operation is running. Try again when it finishes.\n",stderr);
		goto done;
	}
	if(!access("/run/odr/reboot-pending",F_OK))goto done;
	char current[16]="auto",epoch[32],mark[32];long start=0;
	if(!line("/run/odr/link-mode",current,sizeof(current)))strcpy(current,"auto");
	if(line("/run/odr/link-auto-start",epoch,sizeof(epoch)))start=strtol(epoch,NULL,10);
	if(automatic) {
		if(!odr_network_fallback_due(current,!access("/run/odr-dhcp-address",F_OK),!access("/run/odr/link-fallback",F_OK),monotonic()-start)){result=0;goto done;}
		if(!save("/run/odr/link-fallback","attempted"))goto done;
	}
	/* Prepare state before changing the physical link. */
	snprintf(mark,sizeof(mark),"%ld",monotonic());
	if(!automatic && (!save("/run/odr/link-auto-start",mark) || !save("/run/odr/link-mode",mode)))goto done;
	int fd=socket(AF_INET,SOCK_DGRAM|SOCK_CLOEXEC,0);if(fd<0){perror("Network socket");goto restore;}
	struct ethtool_cmd settings={.cmd=ETHTOOL_GSET};struct ifreq request={0};
	snprintf(request.ifr_name,sizeof(request.ifr_name),"eth0");request.ifr_data=(char *)&settings;
	if(ioctl(fd,SIOCETHTOOL,&request)){perror("Cannot read Ethernet link settings");close(fd);goto restore;}
	unsigned int advertisement=odr_network_advertise(mode,settings.supported,settings.advertising);
	if(!advertisement){fputs("The Ethernet driver does not support this link mode\n",stderr);close(fd);goto restore;}
	settings.cmd=ETHTOOL_SSET;settings.autoneg=AUTONEG_ENABLE;
	settings.advertising=advertisement;
	if(strcmp(mode,"auto")){ethtool_cmd_speed_set(&settings,!strcmp(mode,"100")?100:1000);settings.duplex=DUPLEX_FULL;}
	if(ioctl(fd,SIOCETHTOOL,&request)){perror("Cannot change Ethernet link settings");close(fd);goto restore;}
	close(fd);
	if(automatic)save("/run/odr/link-fallback","100");else unlink("/run/odr/link-fallback");
	printf("%sEthernet mode: %s. Link negotiation remains enabled.\n",automatic?"No DHCP address after 60 seconds. ":"",mode);
	close(dhcp);dhcp=-1;
	/* Give the switch time to renegotiate before requesting a new lease. */
	sleep(3);renew();result=0;goto done;
restore:
	if(!automatic)save("/run/odr/link-mode",current);
done:
	if(dhcp>=0)close(dhcp);
	if(job>=0)close(job);
	if(api>=0)close(api);
	return result;
}

int main(int argc,char **argv)
{
	bool watch=argc==2 && !strcmp(argv[1],"--watch");
	bool set=argc==3 && !strcmp(argv[1],"--set") && (!strcmp(argv[2],"auto") || !strcmp(argv[2],"100") || !strcmp(argv[2],"1000"));
	if(!watch && !set){fputs("Usage: odr-network --set auto|100|1000 | --watch\n",stderr);return 64;}
	if(!standalone()){fputs("Network changes require standalone ODR rescue\n",stderr);return 1;}
	if(set)return change(argv[2],false);
	int watcher=lock_file("/run/odr/link-watch.lock");if(watcher<0)return 1;
	if(access("/run/odr/link-auto-start",F_OK)) {
		char epoch[32];snprintf(epoch,sizeof(epoch),"%ld",monotonic());
		if(!save("/run/odr/link-auto-start",epoch))return 1;
	}
	setvbuf(stdout,NULL,_IOLBF,0);
	for(;;){sleep(2);change("100",true);}
}
