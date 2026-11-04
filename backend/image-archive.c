/* SPDX-License-Identifier: GPL-3.0-only
 * Images are data. This program never executes programs or package scripts
 * from an uploaded root filesystem. */
#define _GNU_SOURCE
#include <archive.h>
#include <archive_entry.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_COMPRESSED (768ULL * 1024 * 1024)
#define MAX_EXPANDED (16ULL * 1024 * 1024 * 1024)
#define MAX_ENTRIES 300000

static char failure[512];
static bool fail(const char *message) { snprintf(failure, sizeof(failure), "%s", message); return false; }
static bool archive_error(struct archive *a) { return fail(archive_error_string(a) ? archive_error_string(a) : "Archive operation failed"); }

static bool name_path(const char *input, char output[4096])
{
	if (!input || strlen(input) >= 4096 || *input == '/') return false;
	while (!strncmp(input, "./", 2)) input += 2;
	snprintf(output, 4096, "%s", input);
	size_t n = strlen(output); while (n && output[n-1] == '/') output[--n] = 0;
	if (!n || !strcmp(output, ".")) { output[0] = 0; return true; }
	const char *p = output;
	while (*p) {
		const char *end = strchr(p, '/'); if (!end) end = p + strlen(p);
		if (end == p || (end-p == 1 && *p == '.') || (end-p == 2 && !memcmp(p, "..", 2))) return false;
		for (const char *it = p; it < end; it++) if ((unsigned char)*it < 32 || *it == '\\') return false;
		p = *end ? end + 1 : end;
	}
	return true;
}

static struct archive *open_archive(const char *path, bool zip)
{
	struct archive *a = archive_read_new();
	if (!a) { fail("Cannot allocate archive reader"); return NULL; }
	archive_read_support_filter_gzip(a); archive_read_support_filter_bzip2(a); archive_read_support_filter_xz(a);
	archive_read_support_format_tar(a); if (zip) archive_read_support_format_zip(a);
	if (archive_read_open_filename(a, path, 65536) != ARCHIVE_OK) { archive_error(a); archive_read_free(a); return NULL; }
	return a;
}

static bool copy_entry(struct archive *a, const char *destination, uint64_t limit)
{
	int fd = destination ? open(destination, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600) : -1;
	if (destination && fd < 0) return fail("Cannot create image component");
	uint8_t buffer[65536]; uint64_t total = 0; bool ok = true;
	for (;;) {
		la_ssize_t n = archive_read_data(a, buffer, sizeof(buffer));
		if (!n) break;
		if (n < 0) { ok = archive_error(a); break; }
		total += (uint64_t)n; if (total > limit) { ok = fail("Archive component exceeds its size limit"); break; }
		for (size_t done = 0; destination && done < (size_t)n; ) {
			ssize_t k = write(fd, buffer + done, (size_t)n - done);
			if (k < 0 && errno == EINTR) continue;
			if (k <= 0) { ok = fail("Cannot store image component"); break; }
			done += (size_t)k;
		}
		if (!ok) break;
	}
	if (fd >= 0) { if (ok && fsync(fd)) ok = fail("Cannot sync image component"); if (close(fd)) ok = false; }
	return ok;
}

static bool root_payload(const char *input, const char *model, const char *destination)
{
	struct archive *a = open_archive(input, true); if (!a) return false;
	struct archive_entry *entry; bool ok = true, found = false; int result;
	result = archive_read_next_header(a, &entry);
	if (result != ARCHIVE_OK) { archive_error(a); archive_read_free(a); return false; }
	if ((archive_format(a) & ARCHIVE_FORMAT_BASE_MASK) == ARCHIVE_FORMAT_TAR) {
		archive_read_free(a);
		/* Same private RAM staging filesystem; no second copy of large archives. */
		return link(input, destination) == 0 || fail("Cannot retain root filesystem archive");
	}
	unsigned int entries = 0;
	do {
		char name[4096];
		if (++entries > 1024 || !name_path(archive_entry_pathname(entry), name)) { ok = fail("Invalid ZIP contents or path"); break; }
		const char *base = strrchr(name, '/'); base = base ? base + 1 : name;
		char wanted[64]; snprintf(wanted, sizeof(wanted), "rootfs-%s.tar.bz2", model);
		bool root = !strcmp(base, "rootfs.tar.bz2") || !strcmp(base, "rootfs.tar.xz") || !strcmp(base, "rootfs.tar.gz") || !strcmp(base, wanted);
		const char *wrong = !strcmp(model,"one") ? "dreamtwo/" : "dreamone/";
		if (strstr(name, wrong)) root = false;
		if (root) {
			if (found || archive_entry_filetype(entry) != AE_IFREG || archive_entry_symlink(entry) || archive_entry_hardlink(entry) ||
			    archive_entry_size(entry) <= 0 || (uint64_t)archive_entry_size(entry) > MAX_COMPRESSED) { ok = fail("ZIP must contain one matching root filesystem archive"); break; }
			found = true; if (!copy_entry(a, destination, MAX_COMPRESSED)) { ok = false; break; }
		} else if (archive_read_data_skip(a) != ARCHIVE_OK) { ok = archive_error(a); break; }
	} while ((result = archive_read_next_header(a, &entry)) == ARCHIVE_OK);
	if (ok && result != ARCHIVE_EOF) ok = archive_error(a);
	archive_read_free(a);
	return ok && (found || fail("No compatible root filesystem found in ZIP"));
}

static bool metadata(const char *text, const char *model)
{
	char copy[16385]; snprintf(copy, sizeof(copy), "%s", text);
	char *save = NULL;
	for (char *row = strtok_r(copy,"\r\n",&save); row; row = strtok_r(NULL,"\r\n",&save)) {
		const char *keys[] = {"box_type=","machine_name=","machinebuild=","MACHINE=","MACHINEBUILD="};
		for (size_t i = 0; i < sizeof(keys)/sizeof(keys[0]); i++) if (!strncmp(row,keys[i],strlen(keys[i]))) {
			char *value = row + strlen(keys[i]);
			if (*value == '\'' || *value == '"') value++;
			value[strcspn(value,"\"' \t")] = 0;
			char expected[32]; snprintf(expected,sizeof(expected),"dream%s",model);
			if (*value && strcmp(value,expected) && strcmp(value,model) && strcmp(value,"dms922x")) return fail("Image metadata belongs to a different receiver model");
		}
	}
	return true;
}

struct named_entry { char *name; mode_t type; };
static int compare_names(const void *a, const void *b) { return strcmp(((const struct named_entry *)a)->name, ((const struct named_entry *)b)->name); }

static bool kernel_gzip(const char *path)
{
	struct archive *a = archive_read_new(); if (!a) return false;
	archive_read_support_filter_gzip(a); archive_read_support_format_raw(a);
	struct archive_entry *entry;
	bool ok = archive_read_open_filename(a,path,65536) == ARCHIVE_OK && archive_read_next_header(a,&entry) == ARCHIVE_OK && archive_filter_code(a,0) == ARCHIVE_FILTER_GZIP;
	uint8_t header[64], buffer[65536]; uint64_t total = 64;
	ok = ok && archive_read_data(a,header,sizeof(header)) == sizeof(header) && !memcmp(header+56,"ARM\x64",4);
	while (ok) {
		la_ssize_t n = archive_read_data(a,buffer,sizeof(buffer));
		if (n < 0) { ok = false; break; }
		if (!n) break;
		total += (uint64_t)n; if (total > 128 * 1024 * 1024) ok = false;
	}
	archive_read_free(a); return ok || fail("Expected an intact gzip-compressed ARM64 Linux kernel");
}

static bool prepare(const char *input, const char *model, const char *directory)
{
	if ((strcmp(model,"one") && strcmp(model,"two")) || strlen(directory)>3500) return fail("Invalid image model or staging directory");
	struct stat st;
	if (lstat(input,&st) || !S_ISREG(st.st_mode) || st.st_size<=0 || (uint64_t)st.st_size>MAX_COMPRESSED) return fail("Invalid input image size");
	char rootfs[4096]; snprintf(rootfs,sizeof(rootfs),"%s/rootfs",directory);
	if (!root_payload(input,model,rootfs)) return false;
	struct archive *a = open_archive(rootfs,false); if (!a) return false;
	struct named_entry *names = calloc(MAX_ENTRIES,sizeof(*names));
	if (!names) { archive_read_free(a); return fail("Insufficient memory to inspect image"); }
	size_t count=0; uint64_t expanded=0; bool ok=true, dtb=false, init=false, legacy=false;
	char kernel_names[8][256], kernel_target[256]="", expected_dtb[64]; unsigned int kernels=0;
	snprintf(expected_dtb,sizeof(expected_dtb),"boot/dream%s.dtb",model);
	struct archive_entry *entry; int result=ARCHIVE_OK;
	while ((result=archive_read_next_header(a,&entry)) == ARCHIVE_OK) {
		char name[4096], target[4096];
		if (!name_path(archive_entry_pathname(entry),name) || count>=MAX_ENTRIES) {ok=fail("Invalid root filesystem path or too many files");break;}
		if (!*name) continue;
		if (!(names[count].name=strdup(name))) {ok=fail("Insufficient memory for archive inventory");break;}
		names[count].type=archive_entry_filetype(entry);
		count++;
		mode_t type=archive_entry_filetype(entry); la_int64_t size=archive_entry_size(entry);
		if (size<0 || (uint64_t)size>MAX_EXPANDED || expanded>MAX_EXPANDED-(uint64_t)size) {ok=fail("Root filesystem exceeds supported size");break;}
		expanded+=(uint64_t)size;
		const char *hardlink=archive_entry_hardlink(entry);
		if (hardlink && (!name_path(hardlink,target) || !*target)) {ok=fail("Unsafe archive hard link");break;}
		if ((type==AE_IFREG || type==AE_IFLNK) && (!strcmp(name,"sbin/init") || !strcmp(name,"usr/sbin/init") || !strcmp(name,"lib/systemd/systemd") || !strcmp(name,"usr/lib/systemd/systemd"))) init=true;
		if (!strcmp(name,"boot/Image.gz") && type==AE_IFLNK) {
			const char *link=archive_entry_symlink(entry);
			if (!link || strncmp(link,"Image.gz",8) || strchr(link,'/') || strlen(link)>=sizeof(kernel_target)) {ok=fail("Unsupported kernel symlink");break;}
			snprintf(kernel_target,sizeof(kernel_target),"%s",link);
		}
		if (type!=AE_IFREG || hardlink) {
			if (type!=AE_IFDIR && type!=AE_IFLNK && !hardlink && strncmp(name,"dev/",4)) {ok=fail("Unexpected special file outside /dev");break;}
			if (archive_read_data_skip(a)!=ARCHIVE_OK) {ok=archive_error(a);break;}
			continue;
		}
		char destination[4096]; const char *output=NULL; uint64_t limit=MAX_EXPANDED;
		if (!strcmp(name,expected_dtb)) {
			if (dtb || size<40 || size>1024*1024) {ok=fail("Invalid model device tree");break;}
			dtb=true; snprintf(destination,sizeof(destination),"%s/model.dtb",directory); output=destination; limit=1024*1024;
		} else if (!strncmp(name,"boot/Image.gz",13) && (!name[13] || name[13]=='-') && !strchr(name+5,'/')) {
			if (kernels>=8 || strlen(name+5)>=sizeof(kernel_names[0]) || size<=0 || size>32*1024*1024) {ok=fail("Invalid or excessive kernel versions");break;}
			memcpy(kernel_names[kernels],name+5,strlen(name+5)+1);
			snprintf(destination,sizeof(destination),"%s/kernel-%u.gz",directory,kernels++);output=destination;limit=32*1024*1024;
		} else if (!strcmp(name,"etc/image-version") || !strcmp(name,"usr/lib/enigma.info") || !strcmp(name,"etc/os-release")) {
			if (size>16384) {ok=fail("Image metadata is too large");break;}
			char contents[16385]; size_t used=0; la_ssize_t n;
			while ((n=archive_read_data(a,contents+used,sizeof(contents)-1-used))>0) {used+=(size_t)n;if(used==sizeof(contents)-1)break;}
			if (n<0) {ok=archive_error(a);break;} contents[used]=0;
			if (memchr(contents,0,used)) {ok=fail("Binary image metadata is unsupported");break;}
			if (!metadata(contents,model)) {ok=false;break;}
			if (strstr(contents,"ID=\"opendreambox\"") || strstr(contents,"ID=opendreambox\n")) legacy=true;
			continue;
		}
		if (!copy_entry(a,output,limit)) {ok=false;break;}
	}
	if (ok && result!=ARCHIVE_EOF) ok=archive_error(a);
	archive_read_free(a);
	qsort(names,count,sizeof(*names),compare_names);
	for(size_t i=0;ok&&i<count;i++) {
		if(i && !strcmp(names[i-1].name,names[i].name)) {ok=fail("Duplicate root filesystem path");break;}
		char parent[4096]; snprintf(parent,sizeof(parent),"%s",names[i].name);
		for(char *slash=strchr(parent,'/');slash;slash=strchr(slash+1,'/')) {
			*slash=0; struct named_entry key={parent,0};
			const struct named_entry *found=bsearch(&key,names,count,sizeof(*names),compare_names);
			if(found && found->type!=AE_IFDIR) {ok=fail("Archive writes through a symlink or non-directory parent");break;}
			*slash='/';
		}
	}
	for(size_t i=0;i<count;i++)free(names[i].name);
	free(names);
	if (!ok) return false;
	if (!dtb || !init || !kernels) return fail("Image is missing the model DTB, kernel or init system");
	int chosen=-1;
	for(unsigned int i=0;i<kernels;i++)if(!strcmp(kernel_names[i],*kernel_target?kernel_target:"Image.gz"))chosen=(int)i;
	if(chosen<0 && kernels==1 && !*kernel_target)chosen=0;
	if(chosen<0)return fail("Cannot resolve the image kernel unambiguously");
	char source[4096],target[4096];snprintf(source,sizeof(source),"%s/kernel-%u.gz",directory,(unsigned int)chosen);
	if(!kernel_gzip(source))return false;
	snprintf(target,sizeof(target),"%s/kernel.gz",directory);if(rename(source,target))return fail("Cannot retain checked kernel");
	for(unsigned int i=0;i<kernels;i++){snprintf(source,sizeof(source),"%s/kernel-%u.gz",directory,i);unlink(source);}
	snprintf(target,sizeof(target),"%s/model.dtb",directory);
	int fd=open(target,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);uint8_t header[40];
	ok=fd>=0 && read(fd,header,sizeof(header))==sizeof(header) && !fstat(fd,&st) && !memcmp(header,"\xd0\x0d\xfe\xed",4) &&
	   (((uint32_t)header[4]<<24)|((uint32_t)header[5]<<16)|((uint32_t)header[6]<<8)|header[7])==(uint64_t)st.st_size;
	if(fd>=0)close(fd);
	if(!ok)return fail("Invalid flattened device tree");
	snprintf(target,sizeof(target),"%s/plan",directory);FILE *plan=fopen(target,"wx");if(!plan)return fail("Cannot store image plan");
	fprintf(plan,"model=%s\nprofile=%s\nexpanded=%llu\nentries=%zu\n",model,legacy?"legacy":"modern",(unsigned long long)expanded,count);
	ok=!ferror(plan);if(fclose(plan))ok=false;
	if(ok)printf("Image checked: Dreambox %s, %zu entries, %.1f MiB expanded. No image scripts executed.\n",model,count,(double)expanded/1048576.0);
	return ok;
}

/* This is a file operation, not a partition writer. The caller owns and checks
 * the destination mount. Nothing from the image is executed. */
static bool extract(const char *input, const char *directory)
{
	char source[4096]; if(!realpath(input,source))return fail("Cannot resolve root filesystem archive");
	int previous=open(".",O_RDONLY|O_DIRECTORY|O_CLOEXEC);
	int root=open(directory,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
	if(previous<0 || root<0) {if(previous>=0)close(previous);if(root>=0)close(root);return fail("Cannot open destination directory");}
	bool ok=true; DIR *dir=fdopendir(dup(root)); struct dirent *item;
	if(!dir)ok=fail("Cannot inspect destination directory");
	while(ok && (item=readdir(dir))) {
		if(!strcmp(item->d_name,".") || !strcmp(item->d_name,".."))continue;
		struct stat st;
		if(strcmp(item->d_name,"lost+found") || fstatat(root,item->d_name,&st,AT_SYMLINK_NOFOLLOW) || !S_ISDIR(st.st_mode))ok=fail("Extraction requires an empty destination filesystem");
	}
	if(dir)closedir(dir);
	if(ok && fchdir(root))ok=fail("Cannot enter destination directory");
	struct archive *a=ok?open_archive(source,false):NULL, *disk=ok?archive_write_disk_new():NULL;
	if(!a || !disk)ok=false;
	if(ok && archive_write_disk_set_options(disk,ARCHIVE_EXTRACT_OWNER|ARCHIVE_EXTRACT_PERM|ARCHIVE_EXTRACT_TIME|ARCHIVE_EXTRACT_ACL|ARCHIVE_EXTRACT_XATTR|ARCHIVE_EXTRACT_SECURE_SYMLINKS|ARCHIVE_EXTRACT_SECURE_NODOTDOT|ARCHIVE_EXTRACT_SECURE_NOABSOLUTEPATHS)!=ARCHIVE_OK)ok=archive_error(disk);
	struct archive_entry *entry; int result=ARCHIVE_OK; unsigned int entries=0;
	while(ok && (result=archive_read_next_header(a,&entry))==ARCHIVE_OK) {
		char name[4096],target[4096];
		if(!name_path(archive_entry_pathname(entry),name) || ++entries>MAX_ENTRIES) {ok=fail("Unsafe root filesystem path");break;}
		if(!*name)continue;
		/* Install the rescue-owned container only after complete rootfs read-back. */
		if(!strcmp(name,"boot/kernel.img") || !strcmp(name,"boot/.odr-kernel.img")){if(archive_read_data_skip(a)!=ARCHIVE_OK)ok=archive_error(a);continue;}
		mode_t type=archive_entry_filetype(entry); const char *link=archive_entry_hardlink(entry);
		if(type!=AE_IFREG && type!=AE_IFDIR && type!=AE_IFLNK && !link) {
			if(strncmp(name,"dev/",4)) {ok=fail("Unexpected special file outside /dev");break;}
			if(archive_read_data_skip(a)!=ARCHIVE_OK)ok=archive_error(a);
			continue; /* The booted kernel/udev creates its device nodes. */
		}
		archive_entry_set_pathname(entry,name);
		if(link) {
			if(!name_path(link,target) || !*target) {ok=fail("Unsafe hard link target");break;}
			archive_entry_set_hardlink(entry,target);
		}
		if(archive_write_header(disk,entry)!=ARCHIVE_OK) {ok=archive_error(disk);break;}
		const void *buffer; size_t size; la_int64_t offset;
		while((result=archive_read_data_block(a,&buffer,&size,&offset))==ARCHIVE_OK) {
			if(archive_write_data_block(disk,buffer,size,offset)!=ARCHIVE_OK) {ok=archive_error(disk);break;}
		}
		if(ok && result!=ARCHIVE_EOF)ok=archive_error(a);
		if(ok && archive_write_finish_entry(disk)!=ARCHIVE_OK)ok=archive_error(disk);
	}
	if(ok && result!=ARCHIVE_EOF)ok=archive_error(a);
	if(disk){if(archive_write_close(disk)!=ARCHIVE_OK && ok)ok=archive_error(disk);archive_write_free(disk);}
	if(a)archive_read_free(a);
	if(ok && syncfs(root))ok=fail("Cannot sync the extracted filesystem");
	if(fchdir(previous))ok=fail("Cannot leave extraction directory");
	close(root);close(previous);
	if(ok)puts("Root filesystem extracted. No image programs or package scripts executed.");
	return ok;
}

static int parent_fd(int root,const char *name,char leaf[4096])
{
	snprintf(leaf,4096,"%s",name);int fd=dup(root);if(fd<0)return -1;
	char *part=leaf,*slash;
	while((slash=strchr(part,'/'))) {
		*slash=0;int next=openat(fd,part,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);close(fd);
		if(next<0)return -1;
		fd=next;part=slash+1;
	}
	memmove(leaf,part,strlen(part)+1);return fd;
}

static bool verify(const char *input,const char *directory)
{
	int root=open(directory,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);if(root<0)return fail("Cannot open verification directory");
	struct archive *a=open_archive(input,false);if(!a){close(root);return false;}
	struct archive_entry *entry;int result=ARCHIVE_OK;bool ok=true;unsigned int files=0;
	char name[4096]="";
	while(ok && (result=archive_read_next_header(a,&entry))==ARCHIVE_OK) {
		if(!name_path(archive_entry_pathname(entry),name)){ok=fail("Unsafe verification path");break;}
		if(!*name)continue;
		if(!strcmp(name,"boot/kernel.img") || !strcmp(name,"boot/.odr-kernel.img")){if(archive_read_data_skip(a)!=ARCHIVE_OK)ok=archive_error(a);continue;}
		mode_t type=archive_entry_filetype(entry);const char *hardlink=archive_entry_hardlink(entry);
		if(type!=AE_IFREG && type!=AE_IFDIR && type!=AE_IFLNK && !hardlink) {
			if(strncmp(name,"dev/",4)){ok=fail("Unexpected special file");break;}
			archive_read_data_skip(a);continue;
		}
		char leaf[4096];int parent=parent_fd(root,name,leaf);struct stat st;
		if(parent<0 || fstatat(parent,leaf,&st,AT_SYMLINK_NOFOLLOW)) {if(parent>=0)close(parent);ok=fail("Extracted path is missing or follows a symlink");break;}
		if(hardlink) {
			char target[4096],target_leaf[4096];struct stat linked;
			int other=name_path(hardlink,target)?parent_fd(root,target,target_leaf):-1;
			ok=other>=0 && !fstatat(other,target_leaf,&linked,AT_SYMLINK_NOFOLLOW) && S_ISREG(st.st_mode) && st.st_dev==linked.st_dev && st.st_ino==linked.st_ino;
			if(other>=0)close(other);
			if(!ok)fail("Hard link read-back mismatch");
		} else if((st.st_mode&S_IFMT)!=type || (st.st_mode&07777)!=(archive_entry_perm(entry)&07777) ||
		          st.st_uid!=archive_entry_uid(entry) || st.st_gid!=archive_entry_gid(entry))ok=fail("Filesystem type, permissions or owner read-back mismatch");
		else if(type==AE_IFLNK) {
			char target[4096];ssize_t size=readlinkat(parent,leaf,target,sizeof(target));const char *expected=archive_entry_symlink(entry);
			ok=expected && size>=0 && (size_t)size==strlen(expected) && !memcmp(target,expected,(size_t)size);
			if(!ok)fail("Symbolic link read-back mismatch");
		} else if(type==AE_IFREG) {
			int fd=openat(parent,leaf,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);struct stat opened;
			ok=fd>=0 && !fstat(fd,&opened) && S_ISREG(opened.st_mode) && opened.st_dev==st.st_dev && opened.st_ino==st.st_ino && opened.st_size==archive_entry_size(entry);
			unsigned char expected[65536],actual[65536];
			while(ok) {
				la_ssize_t size=archive_read_data(a,expected,sizeof(expected));if(!size)break;
				if(size<0){ok=archive_error(a);break;}
				size_t done=0;while(done<(size_t)size) {
					ssize_t n=read(fd,actual+done,(size_t)size-done);
					if(n<0 && errno==EINTR)continue;
					if(n<=0){ok=false;break;}done+=(size_t)n;
				}
				if(ok && memcmp(actual,expected,(size_t)size))ok=false;
			}
			if(fd>=0)close(fd);
			if(!ok)fail("Regular file read-back mismatch");
			files++;
		}
		close(parent);
	}
	if(ok && result!=ARCHIVE_EOF)ok=archive_error(a);
	archive_read_free(a);close(root);
	if(!ok)fprintf(stderr,"Verification path: %s\n",name);
	else printf("Verified %u regular files, links, permissions and ownership against the archive.\n",files);
	return ok;
}

int main(int argc,char **argv)
{
	setvbuf(stdout,NULL,_IOLBF,0);
	if(!setlocale(LC_CTYPE,"C.UTF-8")) { fputs("UTF-8 locale is unavailable.\n",stderr); return 1; }
	if(argc==5 && !strcmp(argv[1],"--prepare")) {
		if(prepare(argv[2],argv[3],argv[4]))return 0;
		fprintf(stderr,"Image rejected: %s\n",*failure?failure:strerror(errno));return 1;
	}
	if(argc==4 && !strcmp(argv[1],"--extract")) {
		if(extract(argv[2],argv[3]))return 0;
		fprintf(stderr,"Image extraction failed: %s\n",*failure?failure:strerror(errno));return 1;
	}
	if(argc==4 && !strcmp(argv[1],"--verify")) {
		if(verify(argv[2],argv[3]))return 0;
		fprintf(stderr,"Image verification failed: %s\n",*failure?failure:strerror(errno));return 1;
	}
	fputs("Usage: odr-image-archive --prepare IMAGE one|two NEW_STAGING_DIRECTORY\n       odr-image-archive --extract ROOTFS EMPTY_DIRECTORY\n       odr-image-archive --verify ROOTFS DIRECTORY\n",stderr);return 64;
}
