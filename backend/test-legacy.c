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
int main(int argc,char **argv){
	assert(argc==2);
	FILE *f=tmpfile();assert(f);fputs("serial=730019\n",f);rewind(f);assert(!odr_service_code(f,"0112"));
	rewind(f);assert(odr_service_code(f,"0019"));fclose(f);
	assert(odr_service_code(NULL,"0112") && !odr_service_code(NULL,"112") && !odr_service_code(NULL,"0000"));
	image(argv[1],"one",14910*MIB);image(argv[1],"two",15000*MIB);
	return 0;
}
