/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <sys/xattr.h>
#include <time.h>
#include <fcntl.h>

int main(int argc,char **argv)
{
	assert(argc==3 || argc==4);
	if(!strcmp(argv[1],"socket")) {
		struct sockaddr_un sa={.sun_family=AF_UNIX}; assert(strlen(argv[2])<sizeof(sa.sun_path));
		strcpy(sa.sun_path,argv[2]);int fd=socket(AF_UNIX,SOCK_STREAM,0);assert(fd>=0 && !bind(fd,(struct sockaddr *)&sa,sizeof(sa)) && !close(fd));
	} else if(!strcmp(argv[1],"set")) {
		/* Linux POSIX ACL xattr v2: owner, named user, group, mask, other. */
		const unsigned char acl[]={2,0,0,0,1,0,7,0,255,255,255,255,2,0,4,0,57,48,0,0,
			4,0,5,0,255,255,255,255,16,0,5,0,255,255,255,255,32,0,1,0,255,255,255,255};
		assert(!setxattr(argv[2],"user.odr-test","preserved",9,0));
		assert(!setxattr(argv[2],"system.posix_acl_access",acl,sizeof(acl),0));
		const struct timespec times[]={{1600000000,123456789},{1600000001,987654321}};
		assert(!utimensat(AT_FDCWD,argv[2],times,0));
	} else {
		assert(argc==4 && !strcmp(argv[1],"compare"));
		const char *keys[]={"user.odr-test","system.posix_acl_access"};
		for(unsigned int i=0;i<2;i++) {
			unsigned char a[256],b[256]; ssize_t x=getxattr(argv[2],keys[i],a,sizeof(a)),y=getxattr(argv[3],keys[i],b,sizeof(b));
			assert(x>0 && x==y && !memcmp(a,b,(size_t)x));
		}
		struct stat a,b; assert(!stat(argv[2],&a) && !stat(argv[3],&b));
		assert(a.st_mtim.tv_sec==b.st_mtim.tv_sec && a.st_mtim.tv_nsec==b.st_mtim.tv_nsec);
	}
	return 0;
}
