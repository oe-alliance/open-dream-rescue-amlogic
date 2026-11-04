/* SPDX-License-Identifier: GPL-3.0-only */
/* Synthetic regular files only. Exercise the same metadata planner used on
 * hardware, including corrupt-copy rejection; never open a block device. */
#define main odr_gpt_program
#include "gpt-migrate.c"
#undef main
#include <assert.h>
static void place(int fd,const void *p,size_t n,off_t at){assert(pwrite(fd,p,n,at)==(ssize_t)n);}
static void copy_input(const char *name,unsigned char *p,size_t cap,size_t *n){
	FILE *f=fopen(name,"rb");assert(f);*n=fread(p,1,cap,f);assert(*n>0 && *n<cap && !ferror(f));assert(!fclose(f));
}
static void image(const char *dir,const char *model,uint64_t size){
	FILE *disk=tmpfile(),*boot=tmpfile();assert(disk && boot);int d=fileno(disk),b=fileno(boot);assert(!ftruncate(d,size) && !ftruncate(b,4*MIB));
	char path[512];size_t n=0;unsigned char *data=calloc(1,4*MIB);assert(data);
	snprintf(path,sizeof(path),"%s/dream%s/u-boot.bin",dir,model);copy_input(path,data+512,4*MIB-512,&n);
	place(d,data,4*MIB,0);place(b,data,4*MIB,0);
	memset(head,0,HEAD);memset(tail,0,TAIL);layout(4,size);place(d,head,HEAD,0);place(d,tail,TAIL,size-TAIL);
	memset(data,0,4*MIB);snprintf(path,sizeof(path),"%s/dream%s.dtb",dir,model);copy_input(path,data,262128,&n);
	put32(data+262128,0x447e41);put32(data+262132,1);put32(data+262136,4);uint32_t sum=0;
	for(int i=0;i<262140;i+=4){uint32_t word;memcpy(&word,data+i,4);sum+=word;}
	put32(data+262140,sum);place(d,data,262144,40*MIB);place(d,data,262144,40*MIB+262144);
	unsigned char m[512]={0};memcpy(m,"MPT\0" "01.00.00",12);put32(m+16,8);put32(m+20,0xc88a8998);
	const char *names[]={"bootloader","reserved","cache","env","recovery","boot","dreambox-rootfs","dreambox-data"};
	unsigned starts[]={0,36,108,116,132,204,244,4348},sizes[]={4,64,0,8,64,32,4096,0},masks[]={0,0,0,0,1,1,1,4};
	for(int i=0;i<8;i++){unsigned char *p=m+24+40*i;strcpy((char *)p,names[i]);put64(p+16,i==7?size-4348*MIB:sizes[i]*MIB);put64(p+24,starts[i]*MIB);put32(p+32,masks[i]);}
	place(d,m,512,36*MIB);
	unsigned char prefix[HEAD],original[HEAD];assert(pread(b,original,HEAD,0)==HEAD);assert(!odr_legacy_plan(d,b,size,prefix) && !memcmp(prefix,original,HEAD));
	place(d,"!",1,36*MIB+24+40*7+16);assert(odr_legacy_plan(d,b,size,prefix));place(d,m,512,36*MIB);
	place(d,"!",1,40*MIB+262144+100);assert(odr_legacy_plan(d,b,size,prefix));place(d,data,262144,40*MIB+262144);
	place(d,"!",1,size-512);assert(odr_legacy_plan(d,b,size,prefix));place(d,tail,TAIL,size-TAIL);
	place(d,"!",1,4*MIB-1);assert(odr_legacy_plan(d,b,size,prefix));place(d,"",1,4*MIB-1);
	assert(!odr_legacy_plan(d,b,size,prefix));memset(tail,0,TAIL);
	assert(recorded(d,size-TAIL,tail,TAIL) && recorded(d,0,prefix,HEAD) && !strcmp(odr_check_layout(d,size/512,true),"legacy"));
	free(data);fclose(disk);fclose(boot);printf("PASS %s: regular-file GPT to factory MPT, boot prefix, mirrored DTBs and corruption rejection\n",model);
}
static void firmware_gate(const char *vendor,const char *model,const char *old_two){
	assert(vendor && model && old_two);
	FILE *d=tmpfile(),*b=tmpfile(),*bak=tmpfile(),*bak2=tmpfile();assert(d && b && bak && bak2);
	struct odr_boot_media m={.disk=fileno(d),.boot=fileno(b),.boot_bytes=4*MIB,.legacy=true};
	uint8_t *area=calloc(1,4*MIB),*saved=malloc(4*MIB);assert(area && saved);
	char file[512],wrong[512],sum[65],now[65];size_t length=0;
	const char *fp=!strcmp(model,"one")?"1.15":"1.14";
	snprintf(file,sizeof(file),"%s/dream%s/u-boot.bin",vendor,model);
	snprintf(wrong,sizeof(wrong),"%s/dream%s/u-boot.bin",vendor,!strcmp(model,"one")?"two":"one");
	copy_input(!strcmp(model,"two")?old_two:file,area+512,4*MIB-512,&length);
	area[4*MIB-1]=0x5a;place(m.disk,area,4*MIB,0);
	memset(saved,!strcmp(model,"one")?0:0xff,4*MIB);place(m.boot,saved,4*MIB,0);
	odr_boot_media_inspect(&m,model);
	assert(m.boot_state==BOOT_EMPTY && !odr_boot_media_blocker(&m));
	assert(m.legacy_state==(!strcmp(model,"one")?BOOT_CURRENT:BOOT_OLD));
	assert(odr_gpt_firmware_blocker(&m,model,fp));
	assert(odr_sha256_fd(m.boot,0,4*MIB,sum));
	assert(odr_boot_media_install(&m,model,wrong,fileno(bak),fileno(bak2),false));
	assert(odr_sha256_fd(m.boot,0,4*MIB,now) && !strcmp(sum,now));
	place(m.boot,"!",1,3*MIB);
	odr_boot_media_inspect(&m,model);
	assert(m.boot_state==BOOT_UNKNOWN && !odr_boot_media_blocker(&m));
	assert(odr_gpt_firmware_blocker(&m,model,fp));
	place(m.boot,saved,4*MIB,0);
	assert(!odr_boot_media_install(&m,model,file,fileno(bak),fileno(bak2),false));
	assert(odr_sha256_fd(fileno(bak),0,4*MIB,now) && !strcmp(sum,now));
	if(!strcmp(model,"two"))assert(pread(fileno(bak2),saved,4*MIB,0)==4*MIB && !memcmp(saved,area,4*MIB));
	odr_boot_media_inspect(&m,model);
	assert(odr_boot_media_current(&m) && !odr_gpt_firmware_blocker(&m,model,fp));
	assert(odr_gpt_firmware_blocker(&m,model,"Unknown") && odr_gpt_firmware_blocker(&m,model,"1.00"));
	assert(!odr_boot_media_install(&m,model,file,-1,-1,false));
	assert(odr_sha256_fd(m.boot,0,4*MIB,sum) && odr_sha256_fd(m.disk,0,4*MIB,now) && !strcmp(sum,now));
	if(!strcmp(model,"two")){
		FILE *old_backup=tmpfile();assert(old_backup);
		place(m.boot,area,4*MIB,0);odr_boot_media_inspect(&m,model);
		assert(m.boot_state==BOOT_OLD && m.legacy_state==BOOT_CURRENT && odr_gpt_firmware_blocker(&m,model,fp));
		assert(!odr_boot_media_install(&m,model,file,fileno(old_backup),-1,false));
		assert(pread(fileno(old_backup),saved,4*MIB,0)==4*MIB && !memcmp(saved,area,4*MIB));
		fclose(old_backup);
	}
	/* Provenance and model are checked for BOTH copies. */
	odr_boot_media_inspect(&m,!strcmp(model,"one")?"two":"one");
	assert(odr_boot_media_blocker(&m) && m.boot_state==BOOT_WRONG_MODEL);
	place(m.disk,"!",1,8192);odr_boot_media_inspect(&m,model);
	assert(m.legacy_state==BOOT_UNKNOWN && odr_gpt_firmware_blocker(&m,model,fp));
	/* Both installed hashes are absent from Dream's list. Manual update
	 * still works; the GPT gate only opens after both copies match. */
	place(m.boot,"!",1,16384);odr_boot_media_inspect(&m,model);
	assert(m.boot_state==BOOT_UNKNOWN && !odr_boot_media_blocker(&m));
	FILE *before_boot=tmpfile(),*before_raw=tmpfile();assert(before_boot && before_raw);
	char raw_hash[65];assert(odr_sha256_fd(m.boot,0,4*MIB,sum) && odr_sha256_fd(m.disk,0,4*MIB,raw_hash));
	assert(odr_boot_media_install(&m,model,wrong,fileno(before_boot),fileno(before_raw),false));
	assert(!odr_boot_media_install(&m,model,file,fileno(before_boot),fileno(before_raw),false));
	assert(odr_sha256_fd(fileno(before_boot),0,4*MIB,now) && !strcmp(sum,now));
	assert(odr_sha256_fd(fileno(before_raw),0,4*MIB,now) && !strcmp(raw_hash,now));
	fclose(before_boot);fclose(before_raw);odr_boot_media_inspect(&m,model);
	assert(odr_boot_media_current(&m) && !odr_gpt_firmware_blocker(&m,model,fp));
	/* With GPT, only hardware boot0 may be written. */
	m.legacy=false;odr_boot_media_inspect(&m,model);
	assert(!odr_gpt_firmware_blocker(&m,model,fp));
	place(m.boot,"!",1,32768);odr_boot_media_inspect(&m,model);
	assert(m.boot_state==BOOT_UNKNOWN && !odr_boot_media_blocker(&m) && odr_gpt_firmware_blocker(&m,model,fp));
	assert(odr_sha256_fd(m.disk,0,4*MIB,raw_hash));
	before_boot=tmpfile();assert(before_boot);
	assert(!odr_boot_media_install(&m,model,file,fileno(before_boot),-1,false));fclose(before_boot);
	odr_boot_media_inspect(&m,model);
	assert(odr_boot_media_current(&m) && odr_sha256_fd(m.disk,0,4*MIB,now) && !strcmp(raw_hash,now));
	assert(!ftruncate(m.boot,17));odr_boot_media_inspect(&m,model);
	assert(m.boot_state==BOOT_UNREADABLE && odr_gpt_firmware_blocker(&m,model,fp));
	free(area);free(saved);fclose(d);fclose(b);fclose(bak);fclose(bak2);
	printf("PASS %s: explicit update of unlisted U-Boot on Legacy and GPT, verified backups and readback, GPT interlock\n",model);
}

int main(int argc,char **argv){
	assert(argc==3 && argv[1] && argv[2]);
	FILE *f=tmpfile();assert(f);fputs("serial=730019\n",f);rewind(f);assert(!odr_service_code(f,"0112"));
	rewind(f);assert(odr_service_code(f,"0019"));fclose(f);
	assert(odr_service_code(NULL,"0112") && !odr_service_code(NULL,"112") && !odr_service_code(NULL,"0000"));
	image(argv[1],"one",14910*MIB);image(argv[1],"two",15000*MIB);
	firmware_gate(argv[1],"one",argv[2]);firmware_gate(argv[1],"two",argv[2]);
	return 0;
}
