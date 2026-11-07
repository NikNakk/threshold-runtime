// SPDX-License-Identifier: BSL-1.0
// Copyright 2026, Nick Kennedy
// Small host-owned ELF files, no constructors or guest code execution.
#include "klepton.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
typedef struct {uint8_t ident[16];uint16_t type,machine;uint32_t version;uint64_t entry,phoff,shoff;uint32_t flags;uint16_t ehsize,phsize,phnum,shsize,shnum,shstr;} ehdr;
typedef struct {uint32_t type,flags;uint64_t offset,va,pa,filesz,memsz,align;} phdr;
static void check(uint32_t opcode,int malformed,const char *expect){
 uint8_t buf[128]={0};ehdr *e=(void*)buf;
 memcpy(e->ident,"\177ELF\2\1\1",7);e->machine=183;e->type=3;e->version=1;
 e->ehsize=sizeof *e;e->phoff=sizeof *e;e->phsize=sizeof(phdr);e->phnum=1;
 phdr *p=(void*)(buf+e->phoff);p->type=1;p->flags=5;p->offset=120;p->va=0x1000;p->filesz=4;p->memsz=4;p->align=4;
 memcpy(buf+120,&opcode,4);
 if(malformed==1)e->phoff=10000;
 if(malformed==2)p->filesz=10000;
 char path[]="/private/tmp/kl-svc-fixture.XXXXXX";int fd=mkstemp(path);assert(fd>=0);
 size_t size=malformed==3 ? 16 : sizeof buf;
 assert(write(fd,buf,size)==size);close(fd);
 assert(!kl_load(path));assert(strstr(kl_error(),expect));unlink(path);
}
typedef struct {uint32_t name,type;uint64_t flags,addr,offset,size;uint32_t link,info;uint64_t alignment,entry;} shdr;
static void check_sections(int mode,const char *expected) {
 uint8_t buf[320]={0};ehdr *e=(void*)buf;
 memcpy(e->ident,"\177ELF\2\1\1",7);e->machine=183;e->type=3;e->version=1;
 e->ehsize=sizeof *e;e->phoff=sizeof *e;e->phsize=sizeof(phdr);e->phnum=1;
 e->shoff=128;e->shsize=sizeof(shdr);e->shnum=3;
 phdr *p=(void*)(buf+e->phoff);p->type=1;p->flags=5;p->offset=120;p->va=0x1000;p->filesz=8;p->memsz=8;p->align=4;
 uint32_t code=mode==1?0xd4000001:0xd503201f,data=0xd4000001;
 memcpy(buf+120,&code,4);memcpy(buf+124,&data,4);
 shdr *sh=(void*)(buf+128);
 sh[1]=(shdr){.type=1,.flags=6,.addr=0x1000,.offset=120,.size=4};
 sh[2]=(shdr){.type=1,.flags=2,.addr=0x1004,.offset=124,.size=4};
 if(mode==2)e->shoff=10000;
 if(mode==3)sh[1].offset=10000;
 if(mode==4)sh[1].addr=0x2000;
 char path[]="/private/tmp/kl-svc-sections.XXXXXX";int fd=mkstemp(path);assert(fd>=0);
 assert(write(fd,buf,sizeof buf)==sizeof buf);close(fd);
 assert(!kl_load(path));assert(strstr(kl_error(),expected));unlink(path);
}
int main(void){
 setenv("KL_SVC_POLICY","reject",1);
 check(0xd4000001,0,"raw SVC instruction candidate");
 check(0xd4001001,0,"raw SVC instruction candidate"); // SVC with nonzero immediate
 check(0xd503201f,1,"invalid program headers");
 check(0xd503201f,2,"invalid executable segment");
 check(0xd503201f,3,"truncated ELF header");
 assert(!kl_load_dylib("/nonexistent-translated-game.dylib"));
 assert(strstr(kl_error(),"rejects pretranslated Mach-O"));
 setenv("KL_SVC_POLICY","reject-code",1);
 check_sections(0,"missing DT_SYMTAB/DT_STRTAB"); // passed preflight; deliberately not a runnable image
 check_sections(1,"raw SVC instruction candidate");
 check_sections(2,"requires valid section headers");
 check_sections(3,"invalid executable section");
 check_sections(4,"not mapped consistently");
 check(0xd503201f,0,"requires valid section headers");
 setenv("KL_SVC_POLICY","typo",1);check(0xd4000001,0,"unknown KL_SVC_POLICY");
 puts("PASS: SVC #0/nonzero immediate, malformed headers/segments and unknown policy refuse; section-aware policy distinguishes executable code/data");
}
