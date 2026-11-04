/* SPDX-License-Identifier: GPL-3.0-only
 * Backup reads a selected slot only. No image hooks or programs are run. */
#define _GNU_SOURCE
#include <archive.h>
#include <archive_entry.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/magic.h>
#include <locale.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <sys/xattr.h>
#include <unistd.h>
#include "slot-storage.h"
#include "progress.h"
#include "backup-stage.h"

#define MAX_ARCHIVE (768ULL * 1024 * 1024)
#define MAX_EXPANDED (16ULL * 1024 * 1024 * 1024)
#define MAX_ENTRIES 300000U
#define LINK_BUCKETS 1024U

struct link_entry { struct link_entry *next; dev_t device; ino_t inode; char name[]; };
struct backup {
	struct archive *writer, *disk;
	struct link_entry *links[LINK_BUCKETS];
	struct odr_progress progress;
	char root[4096];
	int output;
	uint64_t limit, written, expanded, link_bytes;
	unsigned int entries, sockets;
	bool settings, live, created;
};
static char failure[512];
static bool fail(const char *message) { snprintf(failure,sizeof(failure),"%s",message); return false; }
static bool archive_error(struct archive *a) { return fail(archive_error_string(a)?archive_error_string(a):"Archive operation failed"); }

static uint64_t ram_limit(void)
{
	FILE *file=fopen("/proc/meminfo","r"); char row[256]; unsigned long long kb=0;
	while(file && fgets(row,sizeof(row),file)) if(sscanf(row,"MemAvailable: %llu kB",&kb)==1) break;
	if(file) fclose(file);
	uint64_t reserve=128ULL*1024*1024, bytes=kb*1024ULL;
	return bytes>reserve?bytes-reserve:0;
}

static la_ssize_t output_write(struct archive *a,void *context,const void *data,size_t size)
{
	struct backup *b=context; struct statvfs space;
	if(b->written>b->limit || size>b->limit-b->written || fstatvfs(b->output,&space) ||
	   (uint64_t)space.f_bavail*space.f_frsize < size+32ULL*1024*1024 || (b->live && ram_limit()<size)) {
		archive_set_error(a,ENOSPC,"Backup exceeds the available RAM limit"); return -1;
	}
	for(size_t done=0;done<size;) {
		ssize_t n=write(b->output,(const char *)data+done,size-done);
		if(n<0 && errno==EINTR) continue;
		if(n<=0) { archive_set_error(a,errno,"Cannot write backup archive"); return -1; }
		done+=(size_t)n;
	}
	b->written+=size; return (la_ssize_t)size;
}

static bool beneath(const char *name,const char *directory)
{
	size_t n=strlen(directory); return !strncmp(name,directory,n) && (!name[n] || name[n]=='/');
}

/* Store the standard mount-point directories, but not stale mounted contents. */
static bool descend_image(const char *name)
{
	const char *excluded[]={"dev","proc","sys","run","tmp","media","mnt","lost+found"};
	for(size_t i=0;i<sizeof(excluded)/sizeof(excluded[0]);i++) if(!strcmp(name,excluded[i])) return false;
	return true;
}

static bool settings_path(const char *name)
{
	const char *paths[]={"etc/enigma2","etc/network","etc/hostname","etc/hosts","etc/resolv.conf",
		"etc/exports","etc/fstab","etc/videomode","etc/dropbear","etc/ssh","etc/passwd","etc/group",
		"etc/shadow","etc/gshadow","etc/machine-id","etc/recovery","etc/wpa_supplicant.conf",
		"etc/tuxbox","etc/softcam","root/.ssh","var/lib/connman","var/lib/NetworkManager",
		"usr/share/enigma2/picon"};
	if(!*name) return true;
	for(size_t i=0;i<sizeof(paths)/sizeof(paths[0]);i++) if(beneath(name,paths[i]) || beneath(paths[i],name)) return true;
	return false;
}

static bool safe_name(const char *name)
{
	if(!name || !*name || *name=='/' || strlen(name)>=4096) return false;
	if(!strcmp(name,".")) return true;
	for(const char *p=name;*p;) {
		const char *end=strchr(p,'/'); if(!end) end=p+strlen(p);
		if(end==p || (end-p==1 && *p=='.') || (end-p==2 && !memcmp(p,"..",2))) return false;
		for(const char *it=p;it<end;it++) if((unsigned char)*it<32 || *it=='\\') return false;
		p=*end?end+1:end;
	}
	return true;
}

static bool hardlink(struct backup *b,struct archive_entry *entry,const struct stat *st,const char *name)
{
	if(!S_ISREG(st->st_mode) || st->st_nlink<2) return true;
	unsigned int bucket=((uint64_t)st->st_ino^(uint64_t)st->st_dev)%LINK_BUCKETS;
	for(struct link_entry *it=b->links[bucket];it;it=it->next) if(it->device==st->st_dev && it->inode==st->st_ino) {
		archive_entry_set_hardlink(entry,it->name); archive_entry_set_size(entry,0); return true;
	}
	size_t allocation=sizeof(struct link_entry)+strlen(name)+1;
	if(allocation>16ULL*1024*1024-b->link_bytes) return fail("Backup hard-link metadata exceeds its RAM limit");
	struct link_entry *it=malloc(allocation);
	if(!it) return fail("Cannot track backup hard links");
	b->link_bytes+=allocation;
	it->device=st->st_dev; it->inode=st->st_ino; strcpy(it->name,name); it->next=b->links[bucket]; b->links[bucket]=it;
	return true;
}

/* The compact target libarchive has its ACL module disabled. Preserve Linux
 * ACL bytes as xattrs so restoring through ARCHIVE_EXTRACT_XATTR retains them. */
static bool acl_xattrs(struct archive_entry *entry,int fd)
{
	if(fd<0) return true;
	const char *keys[]={"system.posix_acl_access","system.posix_acl_default"};
	unsigned char value[65536];
	for(size_t i=0;i<sizeof(keys)/sizeof(keys[0]);i++) {
		ssize_t size=fgetxattr(fd,keys[i],value,sizeof(value));
		if(size<0) { if(errno==ENODATA || errno==ENOTSUP) continue; return fail("Cannot read source ACL metadata"); }
		archive_entry_xattr_add_entry(entry,keys[i],value,(size_t)size);
	}
	return true;
}

static bool add_path(struct backup *b,int parent,const char *leaf,const char *name,unsigned int depth,dev_t source_device)
{
	if(b->settings && !settings_path(name)) return true;
	if(depth>64 || ++b->entries>MAX_ENTRIES || (*name && !safe_name(name))) return fail("Backup tree exceeds path or entry limits");
	struct stat st;
	if(fstatat(parent,leaf,&st,AT_SYMLINK_NOFOLLOW)) return fail("Cannot read backup source metadata");
	if(st.st_dev!=source_device) return fail("Backup source contains another mounted filesystem");
	/* A Unix socket is a runtime endpoint, even if its inode survived shutdown.
	 * Its service binds a new socket on boot; there is no payload to restore. */
	if(S_ISSOCK(st.st_mode)) { b->sockets++; return true; }
	if(!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode) && !S_ISLNK(st.st_mode)) return fail("Unexpected special file in backup source");
	char source[8192];
	if(snprintf(source,sizeof(source),"%s%s%s",b->root,*name?"/":"",name)>=(int)sizeof(source)) return fail("Backup source path is too long");
	int fd=-1;
	if(!S_ISLNK(st.st_mode)) {
		fd=openat(parent,leaf,O_RDONLY|O_NOFOLLOW|O_CLOEXEC|(S_ISDIR(st.st_mode)?O_DIRECTORY:0));
		struct stat opened;
		if(fd<0 || fstat(fd,&opened) || opened.st_dev!=st.st_dev || opened.st_ino!=st.st_ino || opened.st_size!=st.st_size) {
			if(fd>=0) close(fd);
			return fail("Backup source changed while opening");
		}
	}
	struct archive_entry *entry=archive_entry_new(); bool ok=entry!=NULL;
	if(ok) {
		archive_entry_copy_pathname(entry,source);
		ok=archive_read_disk_entry_from_file(b->disk,entry,fd,&st)==ARCHIVE_OK;
		if(!ok) archive_error(b->disk);
	}
	if(ok) {
		archive_entry_copy_pathname(entry,*name?name:".");
		/* Numeric ownership belongs to the backed-up image, not the rescue. */
		archive_entry_set_uname(entry,NULL); archive_entry_set_gname(entry,NULL);
		ok=acl_xattrs(entry,fd) && hardlink(b,entry,&st,*name?name:".");
	}
	bool contents=ok && S_ISREG(st.st_mode) && !archive_entry_hardlink(entry);
	if(contents && (st.st_size<0 || (uint64_t)st.st_size>MAX_EXPANDED-b->expanded)) ok=fail("Backup source exceeds the expanded size limit");
	if(ok && archive_write_header(b->writer,entry)!=ARCHIVE_OK) ok=archive_error(b->writer);
	if(ok && contents) {
		unsigned char data[65536]; uint64_t remaining=(uint64_t)st.st_size;
		while(ok && remaining) {
			size_t count=remaining>sizeof(data)?sizeof(data):(size_t)remaining;
			ssize_t n=read(fd,data,count);
			if(n<0 && errno==EINTR) continue;
			if(n<=0) { ok=fail("Cannot read complete backup source file"); break; }
			if(archive_write_data(b->writer,data,(size_t)n)!=n) { ok=archive_error(b->writer); break; }
			remaining-=(uint64_t)n; b->expanded+=(uint64_t)n;
			odr_progress_update(&b->progress,b->expanded,0);
		}
		if(ok) { unsigned char extra; if(read(fd,&extra,1)!=0) ok=fail("Backup source size changed"); }
	}
	if(ok && archive_write_finish_entry(b->writer)!=ARCHIVE_OK) ok=archive_error(b->writer);
	if(entry) archive_entry_free(entry);
	if(ok && S_ISDIR(st.st_mode) && (b->settings || descend_image(name))) {
		DIR *dir=fdopendir(fd);
		if(!dir) ok=fail("Cannot enumerate backup source directory");
		else {
			fd=-1; struct dirent *child;
			for(;;) {
				errno=0; child=readdir(dir);
				if(!child) { if(errno) ok=fail("Cannot finish reading backup directory"); break; }
				if(!strcmp(child->d_name,".") || !strcmp(child->d_name,"..")) continue;
				char next[4096];
				if(snprintf(next,sizeof(next),"%s%s%s",name,*name?"/":"",child->d_name)>=(int)sizeof(next)) { ok=fail("Backup path is too long"); break; }
				if(!add_path(b,dirfd(dir),child->d_name,next,depth+1,source_device)) { ok=false; break; }
			}
			closedir(dir);
		}
	}
	if(fd>=0) close(fd);
	if(!ok) fprintf(stderr,"Backup source: %s\n",*name?name:".");
	return ok;
}

static bool create_backup(const char *directory,const char *kind,const char *output,uint64_t limit,bool live)
{
	struct backup *b=calloc(1,sizeof(*b)); if(!b) return fail("Cannot allocate backup context");
	b->output=-1; b->live=live; b->limit=limit; b->settings=!strcmp(kind,"settings");
	char parent[4096],canonical[4096]; bool ok=false; int root=-1;
	if(*output!='/' || strlen(output)>=sizeof(parent) || !realpath(directory,b->root) || !strcmp(b->root,"/")) { fail("Invalid backup source or output path"); goto done; }
	strcpy(parent,output); char *slash=strrchr(parent,'/');
	if(!slash || !slash[1]) { fail("Backup output must use an absolute path"); goto done; }
	*slash=0;
	if(!realpath(*parent?parent:"/",canonical) || beneath(canonical,b->root)) { fail("Backup output must be outside the source tree"); goto done; }
	if(live) {
		struct statfs fs; struct stat dir;
		if(!odr_backup_stage(parent,slash+1,b->settings) || strcmp(parent,canonical) ||
		   lstat(parent,&dir) || !S_ISDIR(dir.st_mode) || dir.st_uid!=geteuid() || (dir.st_mode&077) ||
		   statfs(parent,&fs) || (fs.f_type!=TMPFS_MAGIC && fs.f_type!=RAMFS_MAGIC)) { fail("Backup output must be in private RAM staging"); goto done; }
		uint64_t available=ram_limit(); if(available<b->limit) b->limit=available;
	}
	if(!b->limit || b->limit>MAX_ARCHIVE) { fail("Invalid backup size limit"); goto done; }
	root=open(b->root,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC); struct stat st;
	if(root<0 || fstat(root,&st)) { fail("Cannot open backup source"); goto done; }
	b->output=open(output,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
	if(b->output<0) { fail("Backup destination already exists or cannot be created"); goto done; }
	b->created=true;
	b->writer=archive_write_new(); b->disk=archive_read_disk_new();
	if(!b->writer || !b->disk) { fail("Cannot allocate backup archive"); goto done; }
	archive_read_disk_set_symlink_physical(b->disk);
	if(archive_write_set_format_pax(b->writer)!=ARCHIVE_OK || archive_write_add_filter_gzip(b->writer)!=ARCHIVE_OK ||
	   archive_write_set_bytes_in_last_block(b->writer,1)!=ARCHIVE_OK || archive_write_open(b->writer,b,NULL,output_write,NULL)!=ARCHIVE_OK) { archive_error(b->writer); goto done; }
	odr_progress_begin(&b->progress,"backup",0);
	printf("Creating %s backup from a read-only source...\n",kind);
	ok=add_path(b,root,".","",0,st.st_dev);
	if(archive_write_close(b->writer)!=ARCHIVE_OK && ok) ok=archive_error(b->writer);
	if(ok && fsync(b->output)) ok=fail("Cannot sync backup archive");
	if(close(b->output)) ok=fail("Cannot finish backup archive");
	b->output=-1;
	if(ok && b->sockets) printf("Skipped %u runtime socket(s).\n",b->sockets);
	if(ok) printf("Backup ready: %llu compressed bytes. Download it before leaving rescue.\n",(unsigned long long)b->written);
done:
	if(root>=0) close(root);
	if(b->writer) archive_write_free(b->writer);
	if(b->disk) archive_read_free(b->disk);
	/* Never unlink a pre-existing path when O_EXCL rejected it. */
	if(b->output>=0) close(b->output);
	for(unsigned int i=0;i<LINK_BUCKETS;i++) while(b->links[i]) { struct link_entry *next=b->links[i]->next; free(b->links[i]); b->links[i]=next; }
	if(!ok && b->created) unlink(output);
	free(b); return ok;
}

int main(int argc,char **argv)
{
	setvbuf(stdout,NULL,_IOLBF,0);
	if(!setlocale(LC_CTYPE,"C.UTF-8")) { fputs("UTF-8 locale is unavailable.\n",stderr); return 1; }
	if(argc!=6 || (strcmp(argv[1],"--slot") && strcmp(argv[1],"--directory")) ||
	   (strcmp(argv[3],"image") && strcmp(argv[3],"settings")) || !*argv[5] || strspn(argv[5],"0123456789")!=strlen(argv[5])) {
		fputs("Usage: odr-backup --slot SLOT image|settings OUTPUT MAX_BYTES\n       odr-backup --directory ROOT image|settings OUTPUT MAX_BYTES (file-only)\n",stderr); return 64;
	}
	errno=0; char *end; uint64_t limit=strtoull(argv[5],&end,10);
	if(errno || *end || !limit || limit>MAX_ARCHIVE) return 64;
	if(!strcmp(argv[1],"--directory")) {
		if(create_backup(argv[2],argv[3],argv[4],limit,false)) return 0;
	} else {
		char data[64],model[16],device[128],mountpoint[]="/run/odr/backup-root-XXXXXX"; unsigned int part; struct stat target;
		char cid[33];bool legacy=!strcmp(argv[2],"dreambox-rootfs");
		if(!(legacy?odr_legacy_discover(true,model,cid):odr_slot_discover(argv[2],&part,data,model)) || !odr_storage_device(argv[2],&target) || odr_storage_mounted(target.st_rdev)) {
			fputs("Backup requires an unmounted, unambiguous internal image.\n",stderr); return 1;
		}
		int lock=open("/run/odr/job.lock",O_RDWR|O_CREAT|O_NOFOLLOW|O_CLOEXEC,0600);
		if(lock<0 || flock(lock,LOCK_EX|LOCK_NB) || !access("/run/odr/reboot-pending",F_OK)) { if(lock>=0) close(lock); fputs("Another operation or restart is active.\n",stderr); return 1; }
		snprintf(device,sizeof(device),"/dev/%s",argv[2]); bool mounted=false,ok=false;
		if(!mkdtemp(mountpoint)) fail("Cannot create private backup mount point");
		else if(odr_storage_mounted(target.st_rdev) || mount(device,mountpoint,"ext4",MS_RDONLY|MS_NODEV|MS_NOSUID|MS_NOEXEC,"noload")) fail("Cannot mount the selected slot read-only");
		else { mounted=true; ok=create_backup(mountpoint,argv[3],argv[4],limit,true); }
		if(mounted && umount(mountpoint)) { ok=fail("Backup source could not be unmounted"); unlink(argv[4]); }
		rmdir(mountpoint); close(lock);
		if(ok) return 0;
	}
	fprintf(stderr,"Backup failed: %s\n",*failure?failure:strerror(errno)); return 1;
}
