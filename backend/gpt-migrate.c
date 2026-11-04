/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <linux/loop.h>
#include <linux/magic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <unistd.h>
#include "slot-storage.h"
#include "kernel-image.h"
#include "layout-check.h"
#include "firmware-boot.h"
#include "firmware-media.h"
#include "sha256.h"
#include "legacy-layout.h"
#include "service-mode.h"
#include "device-model.h"

#define DISK "/dev/mmcblk0"
#define MIB (1024ULL*1024)
#define HEAD (34*512)
#define TAIL (33*512)
struct part { uint64_t start, count; char name[20]; };
static struct part parts[9];
static unsigned char head[HEAD],tail[TAIL],oldhead[HEAD],oldtail[TAIL];
static int slots;
static uint64_t capacity;
static void need(int ok,const char *s){if(!ok){fprintf(stderr,"Stopped: %s (%s).\n",s,strerror(errno));exit(1);}}
static int row(const char *p,char *v,size_t n){
	FILE *f=fopen(p,"r");if(!f)return 0;int ok=fgets(v,n,f)!=NULL;fclose(f);if(ok)v[strcspn(v,"\r\n")]=0;return ok;
}
static int eq(const char *p,const char *s){char v[128];return row(p,v,sizeof(v))&&!strcmp(s,v);}
static uint32_t crc(const unsigned char *p,size_t n){uint32_t v=~0U;while(n--){v^=*p++;for(int i=0;i<8;i++)v=(v>>1)^((0U-(v&1))&0xedb88320U);}return ~v;}
static void put32(unsigned char *p,uint32_t v){memcpy(p,&v,4);}
static void put64(unsigned char *p,uint64_t v){memcpy(p,&v,8);}
static void uuid(unsigned char *p){need(getrandom(p,16,0)==16,"new GPT UUID");p[7]=(p[7]&15)|64;p[8]=(p[8]&63)|128;}
static void layout(int n,uint64_t bytes){
	need(n>=1&&n<=5&&bytes%MIB==0&&bytes/MIB>=256+5+1024+2048ULL*n&&bytes/MIB<=65536,"supported eMMC geometry and slot count");
	slots=n;capacity=bytes;uint64_t sectors=bytes/512,end=sectors-5*2048,first=end-n*4194304ULL;
	parts[0]=(struct part){8192,229376,"u-boot-reserved"};parts[1]=(struct part){237568,32768,"u-boot-env"};
	parts[2]=(struct part){270336,253952,"recovery"};parts[3]=(struct part){524288,first-524288,"dreambox-data"};
	for(int i=0;i<n;i++){parts[4+i]=(struct part){first+i*4194304ULL,4194304,"dreambox-rootfs"};if(i)parts[4+i].name[sizeof("dreambox-rootfs")-1]=(char)('0'+i);}
	/* Android/Dream GPT: 128 entries, 512-byte sectors. Preserve boot0/boot1
	 * and the original reserved/env/recovery bytes outside the two GPT copies. */
	static const unsigned char linuxfs[]={0xaf,0x3d,0xc6,0x0f,0x83,0x84,0x72,0x47,0x8e,0x79,0x3d,0x69,0xd8,0x47,0x7d,0xe4};
	head[447]=0;head[448]=2;head[450]=0xee;memset(head+451,0xff,3);put32(head+454,1);put32(head+458,(uint32_t)(sectors-1));head[510]=0x55;head[511]=0xaa;
	unsigned char *h=head+512,*a=head+1024;
	for(int i=0;i<n+4;i++){unsigned char *e=a+i*128;memcpy(e,linuxfs,16);uuid(e+16);put64(e+32,parts[i].start);put64(e+40,parts[i].start+parts[i].count-1);
		for(size_t j=0;j<strlen(parts[i].name);j++)e[56+2*j]=(unsigned char)parts[i].name[j];}
	memcpy(h,"EFI PART",8);put32(h+8,65536);put32(h+12,92);put64(h+24,1);put64(h+32,sectors-1);put64(h+40,34);put64(h+48,sectors-34);
	uuid(h+56);put64(h+72,2);put32(h+80,128);put32(h+84,128);put32(h+88,crc(a,16384));
	memcpy(tail,a,16384);unsigned char *b=tail+16384;memcpy(b,h,512);put64(b+24,sectors-1);put64(b+32,1);put64(b+72,sectors-33);
	put32(b+16,crc(b,92));put32(h+16,crc(h,92));
}
static int invoke(char *const args[]){pid_t p=fork();if(!p){execv(args[0],args);_exit(127);}int s;return p>0&&waitpid(p,&s,0)==p&&WIFEXITED(s)&&!WEXITSTATUS(s);}
static int recorded(int fd,off_t at,const void *data,size_t n){
	unsigned char b[HEAD];return n<=sizeof(b)&&pwrite(fd,data,n,at)==(ssize_t)n&&!fsync(fd)&&pread(fd,b,n,at)==(ssize_t)n&&!memcmp(b,data,n);
}
static void blob(const char *name,const void *data,size_t n){
	int f=open(name,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);need(f>=0&&write(f,data,n)==(ssize_t)n&&!fsync(f)&&!close(f),"save migration metadata in RAM");
}
static int hash(int fd,uint64_t offset,uint64_t size,const char *want){char got[65];return odr_sha256_fd(fd,offset,size,got)&&!strcmp(want,got);}
static void config(void){
	need(!mkdir("seed",0700)&&!mkdir("verify",0700),"private staging directories");FILE *f=fopen("seed/bootconfig.txt","wx");need(f!=NULL,"new boot configuration");
	fprintf(f,"details=0\ntimeout=5\nfb_pos=100,400\nfb_size=1080,300\ndefault=%d\n",slots);
	for(int i=0;i<slots;i++)fprintf(f,"[Image %d]\ncmd=ext4load mmc 1:%d 1080000 /boot/kernel.img;bootm;\narg=${bootargs} root=/dev/mmcblk0p%d rootwait rw logo=osd0,loaded,0x7f800000 vout=1080p50hz,enable hdmimode=1080p50hz fb_width=1280 fb_height=720 panel_type=lcd_4\n",i+1,i+5,i+5);
	fputs("[Dreambox Recovery]\ncmd=imgread kernel recovery ${loadaddr} 0; bootm ${loadaddr};\narg=${bootargs} logo=osd0,loaded,0x7f800000 vout=1080p50hz,enable hdmimode=1080p50hz fb_width=1280 fb_height=720 panel_type=lcd_4\n",f);
	need(!ferror(f)&&!fclose(f),"serialize boot menu");
}
static void filesystem(int disk,struct part p,int data){
	int ctl=open("/dev/loop-control",O_RDWR|O_CLOEXEC),number=ctl<0?-1:ioctl(ctl,LOOP_CTL_GET_FREE);
	need(number>=0&&number<256,"available loop device");close(ctl);char node[64];snprintf(node,sizeof(node),"/dev/loop%d",number);
	int loop=open(node,O_RDWR|O_NOFOLLOW|O_CLOEXEC);struct stat st,back;need(loop>=0&&!fstat(loop,&st)&&S_ISBLK(st.st_mode)&&major(st.st_rdev)==7&&!fstat(disk,&back),"loop device identity");
	struct loop_info64 info={0},got;info.lo_offset=p.start*512;info.lo_sizelimit=p.count*512;info.lo_flags=LO_FLAGS_AUTOCLEAR;
	need(!ioctl(loop,LOOP_SET_FD,disk),"attach exclusive backing descriptor");
	if(ioctl(loop,LOOP_SET_STATUS64,&info)){ioctl(loop,LOOP_CLR_FD);need(0,"limit loop range");}
	uint64_t bytes;
	need(!ioctl(loop,LOOP_GET_STATUS64,&got)&&got.lo_offset==info.lo_offset&&got.lo_sizelimit==info.lo_sizelimit&&got.lo_inode==back.st_ino&&
	     (!S_ISBLK(back.st_mode)||got.lo_rdevice==(uint64_t)back.st_rdev)&&!ioctl(loop,BLKGETSIZE64,&bytes)&&bytes==p.count*512,"verify bounded filesystem target");
	printf("Creating %s (%llu MiB)...\n",p.name,(unsigned long long)(bytes/MIB));
	char *mk[]={"/usr/sbin/mkfs.ext4","-q","-F","-b","4096","-I","256","-m","0","-L",p.name,"-O","^64bit,^metadata_csum,^metadata_csum_seed,^orphan_file","-E","nodiscard,lazy_itable_init=0,lazy_journal_init=0",NULL,NULL,NULL,NULL};
	int i=15;if(data){mk[i++]="-d";mk[i++]="seed";}mk[i]=node;
	need(invoke(mk),"format bounded filesystem");char *check[]={"/usr/sbin/e2fsck","-fn",node,NULL};need(invoke(check),"read-only filesystem check");
	if(data){
		need(!mount(node,"verify","ext4",MS_RDONLY|MS_NOEXEC|MS_NODEV|MS_NOSUID,"noload"),"read back data filesystem");
		int src=open("seed/bootconfig.txt",O_RDONLY|O_NOFOLLOW),dst=open("verify/bootconfig.txt",O_RDONLY|O_NOFOLLOW);struct stat a,b;char sum[65];
		int same=src>=0&&dst>=0&&!fstat(src,&a)&&!fstat(dst,&b)&&a.st_size==b.st_size&&odr_sha256_fd(src,0,a.st_size,sum)&&hash(dst,0,b.st_size,sum);
		if(src>=0)close(src);
		if(dst>=0)close(dst);
		need(!umount("verify")&&same,"verify default rescue and slot boot entries");
	}
	need(!fsync(loop)&&!ioctl(loop,BLKFLSBUF)&&!close(loop),"flush and detach filesystem");
	unsigned char sb[1024];need(pread(disk,sb,sizeof(sb),p.start*512+1024)==sizeof(sb)&&sb[56]==0x53&&sb[57]==0xef&&!strncmp((char *)sb+120,p.name,16),"read back ext4 label from intended eMMC range");
}
/* O_EXCL excludes mounted partitions. Refuse other block users with ordinary
 * open descriptors as well, even if they did not take an exclusive claim. */
static int quiet(void){
	FILE *f=fopen("/proc/swaps","r");char line[256];if(!f)return 0;int ok=fgets(line,sizeof(line),f)&&!fgets(line,sizeof(line),f);fclose(f);if(!ok)return 0;
	DIR *ps=opendir("/proc");if(!ps)return 0;struct dirent *e;
	while(ok&&(e=readdir(ps))){if(!*e->d_name||strspn(e->d_name,"0123456789")!=strlen(e->d_name)||atoi(e->d_name)==getpid())continue;
		char path[512];snprintf(path,sizeof(path),"/proc/%s/fd",e->d_name);DIR *fds=opendir(path);if(!fds){if(errno!=ENOENT)ok=0;continue;}
		struct dirent *item;while((item=readdir(fds))){struct stat s;if(item->d_name[0]=='.')continue;
			if(fstatat(dirfd(fds),item->d_name,&s,0)){if(errno!=ENOENT)ok=0;continue;}
			if(S_ISBLK(s.st_mode)&&major(s.st_rdev)==179&&minor(s.st_rdev)<128)ok=0;
		}closedir(fds);
	}closedir(ps);return ok;
}
static int hardware(const char *cid,int apply,int reverse,char rescue_hash[65],uint64_t *rescue_size){
	char model[16],actual[33],card[32],cached[64],path[256],s[64],err[256];struct stat st;
	need(eq("/run/odr/boot-profile","sd-recovery"),"boot the dedicated Recovery SD");
	if(reverse){
		char init[64];struct statfs fs;ssize_t len=readlink("/proc/1/exe",init,sizeof(init));
		need(!geteuid() && len==12 && !memcmp(init,"/bin/busybox",12) && !access("/etc/odr-rescue",R_OK) && !statfs("/",&fs) &&
		     (fs.f_type==RAMFS_MAGIC || fs.f_type==TMPFS_MAGIC) && odr_service_active(cid) && odr_device_model(model),"unlocked Recovery SD session for this receiver");
		int part=odr_rescue_open(cid,false);need(part>=0,"verified GPT recovery partition");close(part);
	}else need(odr_legacy_discover(true,model,actual)&&!strcmp(actual,cid),"verified internal Dream MPT/CID");
	need(eq("/run/odr/sd-model",model),"matching SD model");
	need(row("/run/odr/recovery-card",card,sizeof(card))&&!strcmp(card,"mmcblk1")&&eq("/sys/block/mmcblk1/device/type","SD")&&row("/run/odr/recovery-card-cid",cached,sizeof(cached))&&
	     strlen(cached)==32&&eq("/sys/block/mmcblk1/device/cid",cached)&&strcmp(cached,cid)&&odr_kernel_file("/run/odr/recovery.bootimg",model,"/dev/ram0",err,sizeof(err)),"same booted Recovery SD and checked RAM payload");
	snprintf(path,sizeof(path),"/usr/share/odr/vendor/dream%s/fip.bin",model);int vendor=open(path,O_RDONLY|O_NOFOLLOW),sd=open("/dev/mmcblk1",O_RDONLY|O_NOFOLLOW);
	char h[65];need(vendor>=0&&sd>=0&&!fstat(vendor,&st)&&st.st_size==4*MIB&&odr_sha256_fd(vendor,0,4*MIB,h)&&hash(sd,0,4*MIB,h),"model-specific signed SD prefix");close(sd);close(vendor);
	struct odr_boot_media media;char fp[32]="";
	const char *why=odr_boot_media_open(&media,model,cid);
	row("/proc/stb/fp/fp_version",fp,sizeof(fp));
	if(!why)why=odr_gpt_firmware_blocker(&media,model,fp);
	odr_boot_media_close(&media);
	if(why){fprintf(stderr,"GPT blocked: %s No partition changes were made.\n",why);exit(1);}
	char *readres[]={"/usr/sbin/odr-sd-card","--extract-rescue",reverse?DISK "p3":"/dev/recovery","internal.bootimg",model,NULL};
	need(invoke(readres),"installed model-specific Android rescue");int r=open("internal.bootimg",O_RDONLY|O_NOFOLLOW);char header[2048];
	need(r>=0&&!fstat(r,&st)&&st.st_size>2048&&(uint64_t)st.st_size<=32*MIB&&pread(r,header,sizeof(header),0)==sizeof(header)&&memchr(header+64,0,512)&&strstr(header+64,"odr.boot=internal")&&odr_sha256_fd(r,0,st.st_size,rescue_hash),"installed internal ODR profile and digest");*rescue_size=st.st_size;close(r);unlink("internal.bootimg");
	need(quiet(),"an eMMC descriptor, swap or inaccessible process is active");
	int fd=open(DISK,(apply?O_RDWR:O_RDONLY)|O_NOFOLLOW|O_EXCL|O_CLOEXEC);int sector;
	need(fd>=0&&!fstat(fd,&st)&&S_ISBLK(st.st_mode)&&st.st_rdev==makedev(179,0)&&!ioctl(fd,BLKSSZGET,&sector)&&sector==512&&!ioctl(fd,BLKGETSIZE64,&capacity)&&
	     row("/sys/block/mmcblk0/size",s,sizeof(s))&&strtoull(s,NULL,10)==capacity/512&&!strcmp(odr_check_layout(fd,capacity/512,true),reverse?"gpt-both":"legacy")&&hash(fd,132*MIB,*rescue_size,rescue_hash),"exclusive internal eMMC, original layout, same internal recovery");
	if(reverse){
		struct odr_bootloader_identity boot;int b=open(DISK "boot0",O_RDONLY|O_NOFOLLOW|O_CLOEXEC);
		need(b>=0 && odr_bootloader_identify_fd(b,&boot) && boot.current && !strcmp(boot.model,model),"receiver's signed boot0 as restoration source");
		const char *why=odr_legacy_plan(fd,b,capacity,head);close(b);if(why)need(0,why);
	}
	return fd;
}
static void legacy_commit(int fd,const char *cid,const char *rescue,uint64_t size){
	off_t end=capacity-TAIL;
	need(pread(fd,oldhead,HEAD,0)==HEAD && pread(fd,oldtail,TAIL,end)==TAIL,"read GPT metadata");
	blob("previous-head.bin",oldhead,HEAD);blob("previous-tail.bin",oldtail,TAIL);
	need(odr_service_active(cid) && eq("/sys/block/mmcblk0/device/cid",cid),"same Recovery SD and eMMC before formatting");
	puts("Formatting one empty Legacy image area and the data partition...");
	filesystem(fd,(struct part){ODR_ROOT_MIB*2048,ODR_ROOT_SIZE_MIB*2048,"dreambox-rootfs"},0);
	/* Leave the last MiB outside ext4, so clearing the backup GPT cannot
	 * overwrite filesystem metadata. MPT still describes the full device. */
	filesystem(fd,(struct part){ODR_DATA_MIB*2048,capacity/512-(ODR_DATA_MIB+1)*2048,"dreambox-data"},0);
	need(hash(fd,132*MIB,size,rescue),"unchanged internal rescue before Legacy commit");
	need(recorded(fd,204*MIB,(unsigned char[2048]){0},2048),"invalidate previous Legacy image kernel");
	if(!recorded(fd,end,tail,TAIL) || !recorded(fd,0,head,HEAD) || strcmp(odr_check_layout(fd,capacity/512,true),"legacy")){
		int a=recorded(fd,0,oldhead,HEAD),b=recorded(fd,end,oldtail,TAIL);
		fprintf(stderr,"Legacy commit failed. Previous GPT metadata readback: head=%d tail=%d. Images/data were already formatted. Keep the Recovery SD.\n",a,b);exit(1);
	}
	need(hash(fd,132*MIB,size,rescue),"unchanged internal rescue after Legacy commit");
	if(ioctl(fd,BLKRRPART))puts("Restart to refresh the kernel partition list.");
	need(!close(fd),"close verified Legacy layout");puts("Factory Legacy layout restored. Internal rescue verified. No image installed.");
}
int main(int argc,char **argv){
	if(argc==3 && !strcmp(argv[1],"--unlock"))return odr_service_unlock(argv[2])?0:1;
	setvbuf(stdout,NULL,_IOLBF,0);int demo=0,apply=argc==4&&!strcmp(argv[1],"--apply");
	int reverse=argc==3 && (!strcmp(argv[1],"--check-legacy") || !strcmp(argv[1],"--restore-legacy"));
	if(reverse)apply=!strcmp(argv[1],"--restore-legacy");
#ifdef ODR_GPT_FILE_REHEARSAL
	/* Test build only: a sparse 15 GiB tmpfs disk can exhaust this box's RAM. */
	demo=argc==2&&!strcmp(argv[1],"--rehearse");
#endif
	if(!demo&&!reverse&&(!apply&&(argc!=4||strcmp(argv[1],"--check"))))return 64;
	if(!demo&&(strlen(argv[2])!=32||strspn(argv[2],"0123456789abcdef")!=32||(!reverse&&(strlen(argv[3])!=1||argv[3][0]<'1'||argv[3][0]>'5'))))return 64;
	int n=demo||reverse?4:argv[3][0]-'0';char work[]="/run/odr/gpt-XXXXXX",rsum[65];uint64_t rsize=0;
	int lock=open("/run/odr/job.lock",O_RDWR|O_CREAT|O_NOFOLLOW|O_CLOEXEC,0600);need(lock>=0&&!flock(lock,LOCK_EX|LOCK_NB)&&access("/run/odr/reboot-pending",F_OK),"idle rescue session");
	need(mkdtemp(work)!=NULL&&!chdir(work),"private RAM workspace");
	int fd;
	if(demo){struct statfs fs;need(!statfs(".",&fs)&&fs.f_type==TMPFS_MAGIC,"RAM-only rehearsal");fd=open("disk.test",O_RDWR|O_CREAT|O_EXCL|O_CLOEXEC,0600);capacity=30535680ULL*512;need(fd>=0&&!unlink("disk.test")&&!ftruncate(fd,capacity),"unlinked sparse RAM disk");}
	else fd=hardware(argv[2],apply,reverse,rsum,&rsize);
	if(reverse){
		if(apply)legacy_commit(fd,argv[2],rsum,rsize);
		else{need(!close(fd)&&!chdir("/")&&!rmdir(work),"close preflight");puts("Verified Recovery SD, internal ODR, signed U-Boot, both GPT copies and original Dream MPT/DTBs. No writes.");}
		return 0;
	}
	layout(n,capacity);off_t end=(off_t)(capacity-TAIL);need(pread(fd,oldhead,HEAD,0)==HEAD&&pread(fd,oldtail,TAIL,end)==TAIL,"read original table sectors");
	if(!demo&&!apply){printf("Ready: verified Recovery SD, signed U-Boot, internal ODR and unused Legacy eMMC. %d image slots. No writes.\n",n);need(!close(fd)&&!chdir("/")&&!rmdir(work),"close preflight");return 0;}
	blob("previous-head.bin",oldhead,HEAD);blob("previous-tail.bin",oldtail,TAIL);config();
	printf("Preparing %d image slots; existing internal images and data will be replaced.\n",slots);
	for(int i=3;i<slots+4;i++)filesystem(fd,parts[i],i==3);
	if(!demo)need(hash(fd,132*MIB,rsize,rsum),"unchanged internal rescue before GPT commit");
	if(!recorded(fd,end,tail,TAIL)||!recorded(fd,0,head,HEAD)||strcmp(odr_check_layout(fd,capacity/512,false),"gpt-both")){
		int a=recorded(fd,0,oldhead,HEAD),b=recorded(fd,end,oldtail,TAIL);fprintf(stderr,"GPT commit failed. Previous metadata readback: head=%d tail=%d. Images/data were already formatted.\n",a,b);return 1;
	}
	if(!demo){need(hash(fd,132*MIB,rsize,rsum),"unchanged internal rescue after GPT commit");if(ioctl(fd,BLKRRPART))puts("Restart to refresh the kernel partition list.");}
	need(!close(fd),"close verified GPT");printf("Verified both GPT copies, data, boot menu and %d empty image slots. Boot menu default: internal recovery.\n",slots);
	return 0;
}
