/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <linux/loop.h>
#include <linux/magic.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/random.h>
#include <sys/statfs.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <unistd.h>
#include "device-model.h"
#include "system-layout.h"
#include "image-store.h"
#include "kernel-image.h"
#define PREFIX (4U*1024*1024)
static void need(int ok,const char *msg){if(!ok){fprintf(stderr,"System SD: %s.\n",msg);exit(1);}}
static int line(const char *path,char *out,size_t size){
	FILE *f=fopen(path,"r");if(!f)return 0;int ok=fgets(out,size,f)!=NULL;fclose(f);if(ok)out[strcspn(out,"\r\n")]=0;return ok;
}
static void call(char *const a[]){pid_t p=fork();if(!p){execv(a[0],a);_exit(127);}int s=0;need(p>0 && waitpid(p,&s,0)==p && WIFEXITED(s) && !WEXITSTATUS(s),a[0]);}
static void blob(const char *name,void *data,size_t n){int f=open(name,O_WRONLY|O_NOFOLLOW|O_CREAT|O_EXCL|O_CLOEXEC,0644);need(f>=0 && write(f,data,n)==(ssize_t)n && !fsync(f) && !close(f),"cannot stage verified file");}
static unsigned char *readblob(const char *name,unsigned limit,size_t *n){
	int f=open(name,O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);struct stat st;
	need(f>=0 && !fstat(f,&st) && S_ISREG(st.st_mode) && st.st_size>0 && st.st_size<=limit,"invalid source file");
	*n=st.st_size;unsigned char *buf=malloc(*n);need(buf && read(f,buf,*n)==(ssize_t)*n && !close(f),"cannot read complete file");return buf;
}
static void sysline(const char *id,const char *leaf,char value[128]){char path[192];snprintf(path,sizeof(path),"/sys/class/block/%s/%s",id,leaf);need(line(path,value,128),"card no longer present");}
static int open_card(const char *id,const char *cid,uint64_t *bytes,char model[16]){
	char profile[32],value[128],dev[64],init[128],extra;unsigned index,maj,min;struct statfs fs;struct stat st;
	need(!geteuid() && !access("/etc/odr-rescue",R_OK) && readlink("/proc/1/exe",init,sizeof(init))==12 && !memcmp(init,"/bin/busybox",12) && !statfs("/",&fs) && (fs.f_type==TMPFS_MAGIC || fs.f_type==RAMFS_MAGIC) && odr_device_model(model),"standalone Dream rescue required");
	need(line("/run/odr/boot-profile",profile,sizeof(profile)) && (!strcmp(profile,"internal") || !strcmp(profile,"sd-recovery")),"unknown rescue boot source");
	if(!strcmp(profile,"sd-recovery"))need(line("/run/odr/recovery-card-cid",value,sizeof(value)) && strlen(value)==32 && strcasecmp(value,cid),"remove the active Recovery SD and insert a different card");
	need(sscanf(id,"mmcblk%u%c",&index,&extra)==1 && strlen(cid)==32 && strspn(cid,"0123456789abcdef")==32,"invalid SD card identity");
	snprintf(dev,sizeof(dev),"mmcblk%u",index);need(!strcmp(id,dev),"invalid card name");sysline(id,"device/type",value);need(!strcmp(value,"SD"),"only removable SD cards are supported");
	sysline(id,"device/cid",value);need(!strcmp(value,cid),"card has changed");sysline(id,"dev",value);need(sscanf(value,"%u:%u%c",&maj,&min,&extra)==2,"invalid SD device number");
	snprintf(dev,sizeof(dev),"/dev/mmcblk%u",index);int f=open(dev,O_RDWR|O_NOFOLLOW|O_CLOEXEC|O_EXCL);int sector;
	need(f>=0 && !fstat(f,&st) && S_ISBLK(st.st_mode) && st.st_rdev==makedev(maj,min) && !ioctl(f,BLKGETSIZE64,bytes) && !ioctl(f,BLKSSZGET,&sector) && sector==512,"card is busy or incompatible");
	sysline(id,"device/cid",value);need(!strcmp(value,cid),"card changed while opening");return f;
}
static int bounded(int fd,uint32_t offset,uint32_t sectors,char node[48]){
	int ctl=open("/dev/loop-control",O_RDWR|O_CLOEXEC);int i=ctl<0?-1:ioctl(ctl,LOOP_CTL_GET_FREE);need(i>=0 && i<256,"no free loop device");close(ctl);
	snprintf(node,48,"/dev/loop%d",i);int loop=open(node,O_RDWR|O_NOFOLLOW|O_CLOEXEC);struct stat a,b;struct loop_info64 want={0},got;uint64_t size;
	need(loop>=0 && !fstat(loop,&a) && S_ISBLK(a.st_mode) && major(a.st_rdev)==7 && !fstat(fd,&b) && !ioctl(loop,LOOP_SET_FD,fd),"cannot attach card extent");
	want.lo_offset=(uint64_t)offset*512;want.lo_sizelimit=(uint64_t)sectors*512;want.lo_flags=LO_FLAGS_AUTOCLEAR;
	if(ioctl(loop,LOOP_SET_STATUS64,&want)){ioctl(loop,LOOP_CLR_FD);need(0,"cannot bound partition");}
	need(!ioctl(loop,LOOP_GET_STATUS64,&got) && got.lo_offset==want.lo_offset && got.lo_sizelimit==want.lo_sizelimit && got.lo_rdevice==(uint64_t)b.st_rdev && got.lo_inode==b.st_ino && !ioctl(loop,BLKGETSIZE64,&size) && size==want.lo_sizelimit,"partition bounds do not match card");return loop;
}
static void commit(int fd,uint64_t off,void *p,size_t n){
	unsigned char *copy=malloc(n);need(copy && pwrite(fd,p,n,off)==(ssize_t)n && !fsync(fd) && pread(fd,copy,n,off)==(ssize_t)n && !memcmp(copy,p,n),"card write/readback failed");free(copy);
}
static uint32_t little(const unsigned char *p){return p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static void fatput(char *node,char *file,char *dest){
	unlink("readback");call((char *[]){"/usr/bin/mcopy","-o","-i",node,file,dest,NULL});call((char *[]){"/usr/bin/mcopy","-i",node,dest,"readback",NULL});
	call((char *[]){"/bin/busybox","cmp",file,"readback",NULL});unlink("readback");
}
int main(int ac,char **av){
	setvbuf(stdout,NULL,_IOLBF,0);
	need(ac==6 && (!strcmp(av[1],"create") || !strcmp(av[1],"install") || !strcmp(av[1],"select")) && strlen(av[4])==1 && av[4][0]>='1' && av[4][0]<='8',"usage: create|install|select CARD CID COUNT_OR_SLOT IMAGE_ID");
	int lock=open("/run/odr/job.lock",O_RDWR|O_CREAT|O_NOFOLLOW|O_CLOEXEC,0600);need(lock>=0 && !flock(lock,LOCK_EX|LOCK_NB) && access("/run/odr/reboot-pending",F_OK) && errno==ENOENT,"another operation is active");
	char model[16],stage[]="/run/odr/system-XXXXXX",path[256],kernel[256],archive[256],partuuid[48],fatdev[48],rootdev[48],kname[32],dname[32];uint64_t bytes;struct odr_image img={0};
	int fd=open_card(av[2],av[3],&bytes,model);int create=!strcmp(av[1],"create"),select=!strcmp(av[1],"select");unsigned arg=av[4][0]-'0',slot=create?1:arg;
	if(!select)need(odr_image_current(&img) && !strcmp(img.id,av[5]) && !strcmp(img.model,model),"the checked image has changed");
	need(!unshare(CLONE_NEWNS) && !mount(NULL,"/",NULL,MS_REC|MS_PRIVATE,NULL) && mkdtemp(stage) && !chdir(stage),"cannot isolate SD operation");
	snprintf(path,sizeof(path),"/usr/share/odr/vendor/dream%s/fip.bin",model);size_t n;unsigned char *prefix=readblob(path,PREFIX,&n);
	need(n==PREFIX && prefix[450]==6 && little(prefix+454)==8192 && prefix[510]==0x55 && prefix[511]==0xaa,"invalid model boot prefix");
	unsigned char first[512],ebr[512],saved[512];struct odr_sd_layout p;uint32_t sig;
	need(pread(fd,first,512,0)==512,"cannot read card");unsigned count=arg;
	if(create){need(getrandom(&sig,4,0)==4 && sig,"cannot create card disk signature");}
	else{sig=little(first+440);uint32_t fat=little(first+458);need(fat>=48*2048 && fat<=(16+32*8)*2048 && !(fat%2048),"not an ODR System SD");count=(fat/2048-16)/32;}
	need(odr_sd_layout(&p,bytes/512,count,sig) && slot<=count,"not enough card space or slot unavailable");
	odr_sd_mbr(&p,prefix);
	if(!create){
		unsigned char *actual=malloc(PREFIX);need(actual && pread(fd,actual,PREFIX,0)==PREFIX && !memcmp(actual,prefix,PREFIX),"not a System SD for this receiver");free(actual);
		for(unsigned i=0;i<count;i++){odr_sd_ebr(&p,i,ebr);need(pread(fd,saved,512,(uint64_t)p.ebr[i]*512)==512 && !memcmp(ebr,saved,512),"SD slot layout has changed");}
	}
	snprintf(partuuid,sizeof(partuuid),"PARTUUID=%08x-%02x",sig,slot+4);
	snprintf(kname,sizeof(kname),"::kernel%u.img",slot+4);snprintf(dname,sizeof(dname),"::dtb%u.dtb",slot+4);
	need(odr_sd_boot_script(model,slot,sig,"autoexec.img"),"cannot prepare System SD boot script");
	if(!select){
		need(img.expanded+128ULL*1024*1024<(uint64_t)p.size[slot-1]*512,"image is too large for the selected SD slot");
		snprintf(path,sizeof(path),"%s/model.dtb",img.directory);unsigned char *dt=readblob(path,1024*1024,&n);
		need(odr_sd_dtb(dt,n),"unsupported image device tree: cannot disable the internal eMMC");blob("system.dtb",dt,n);free(dt);
		snprintf(kernel,sizeof(kernel),"%s/kernel.gz",img.directory);snprintf(archive,sizeof(archive),"%s/rootfs",img.directory);
		call((char *[]){"/usr/sbin/odr-kernel-pack","--pack",kernel,"system.dtb",model,partuuid,"kernel.img",NULL});
	}
	int fat=bounded(fd,8192,p.fat,fatdev);
	if(create){
		printf("Creating System SD with %u image slot(s). Formatting %u MiB for boot files...\n", count, p.fat/2048);
		/* mkfs.fat rejects a partitioned loop device. bounded() has checked
		 * the backing SD, offset and length, and fat keeps that mapping open. */
		call((char *[]){"/usr/sbin/mkfs.fat","-I","-F","16","-n","DREAMBOOT",fatdev,NULL});
		snprintf(path,sizeof(path),"/usr/share/odr/vendor/dream%s/u-boot.bin",model);
		fatput(fatdev,path,"::u-boot.bin");
	}
	for(unsigned i=0;!select && i<count;i++){
		if(!create && i!=slot-1)continue;
		int root=bounded(fd,p.root[i],p.size[i],rootdev);printf("Formatting SD slot %u...\n",i+1);
		call((char *[]){"/usr/sbin/mkfs.ext4","-q","-F","-m","0","-E","nodiscard","-O","^64bit,^metadata_csum,^metadata_csum_seed,^orphan_file",rootdev,NULL});
		if(i==slot-1){
			need(!mkdir("root",0700) && !mount(rootdev,"root","ext4",MS_NODEV|MS_NOSUID|MS_NOEXEC,""),"cannot mount bounded SD slot");
			puts("Installing and verifying the checked image on SD...");call((char *[]){"/usr/sbin/odr-image-archive","--extract",archive,"root",NULL});call((char *[]){"/usr/sbin/odr-image-archive","--verify",archive,"root",NULL});
			call((char *[]){"/bin/sh","/usr/share/odr/system-root.sh",model,partuuid,NULL});need(!umount("root") && !rmdir("root"),"cannot unmount SD slot");
		}
		call((char *[]){"/usr/sbin/e2fsck","-fn",rootdev,NULL});close(root);
	}
	if(select){
		char err[256];call((char *[]){"/usr/bin/mcopy","-i",fatdev,kname,"kernel.img",NULL});need(odr_kernel_file("kernel.img",model,partuuid,err,sizeof(err)),"selected SD slot has no valid kernel");
		call((char *[]){"/usr/bin/mcopy","-i",fatdev,dname,"system.dtb",NULL});
		size_t kn,dn;unsigned char *k=readblob("kernel.img",32*1024*1024,&kn),*d=readblob("system.dtb",1024*1024,&dn);uint64_t page=little(k+36),at=page+((little(k+8)+page-1)/page)*page;
		need(little(k+16)==0 && little(k+24)==dn && at+dn<=kn && !memcmp(k+at,d,dn),"selected SD slot device tree differs from its kernel");free(k);free(d);
	}else{fatput(fatdev,"kernel.img",kname);fatput(fatdev,"system.dtb",dname);}
	fatput(fatdev,"autoexec.img","::autoexec.img");call((char *[]){"/usr/sbin/fsck.fat","-n",fatdev,NULL});need(!fsync(fat),"cannot sync boot filesystem");close(fat);
	if(create){
		unsigned char zero[34*512]={0};commit(fd,bytes-sizeof(zero),zero,sizeof(zero));
		for(unsigned i=0;i<count;i++){odr_sd_ebr(&p,i,ebr);commit(fd,(uint64_t)p.ebr[i]*512,ebr,512);}
		commit(fd,512,prefix+512,PREFIX-512);commit(fd,0,prefix,512);
	}
	free(prefix);need(!fsync(fd) && !ioctl(fd,BLKFLSBUF),"cannot flush completed card");
	if(create && ioctl(fd,BLKRRPART))puts("Reinsert the card to refresh its partitions.");
	close(fd);unlink("system.dtb");unlink("kernel.img");unlink("autoexec.img");need(!chdir("/"),"cannot leave private workspace");rmdir(stage);
	printf("System SD ready. The receiver will boot SD slot %u.\n",slot);return 0;
}
