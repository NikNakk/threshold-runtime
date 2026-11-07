// SPDX-License-Identifier: BSL-1.0
// Copyright 2026, Nick Kennedy
#include "kl_query_hook.h"
#include <CommonCrypto/CommonDigest.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

static uint64_t replacement(uint64_t a,uint64_t b,uint64_t c,uint64_t d,uint64_t e,uint64_t f,uint64_t g,uint64_t h) {
    return a+2*b+3*c+4*d+5*e+6*f+7*g+8*h;
}
static void hash(const void *p,size_t n,char out[65]) {
    unsigned char digest[32];CC_SHA256(p,(CC_LONG)n,digest);
    for (unsigned i=0;i<32;i++)snprintf(out+i*2,3,"%02x",digest[i]);
}
int main(void) {
    size_t size=(size_t)getpagesize();
    uint8_t *p=mmap(NULL,size,PROT_READ|PROT_WRITE,MAP_ANON|MAP_PRIVATE,-1,0);assert(p!=MAP_FAILED);
    for (size_t i=0;i<size;i+=4) { uint32_t nop=0xd503201f;memcpy(p+i,&nop,4); }
    char expected[65];hash(p,16,expected);
    kqc_hook hooks[]={{0,expected,(uintptr_t)replacement},{68,expected,(uintptr_t)replacement}};
    assert(!mprotect(p,size,PROT_READ|PROT_EXEC));
    kqc_hook bad[2];memcpy(bad,hooks,sizeof bad);bad[1].prefix_sha256="bad";
    assert(kqc_install_hooks(p,size,bad,2)==-1);
    char unchanged[65];hash(p,16,unchanged);assert(!strcmp(expected,unchanged));
    bad[0].offset=size-8;assert(kqc_install_hooks(p,size,bad,1)==-1);
    assert(kqc_install_hooks(p,size,hooks,2)==0);
    typedef uint64_t (*call)(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
    assert(((call)(p))(1,2,3,4,5,6,7,8)==204);
    assert(((call)(p+68))(1,2,3,4,5,6,7,8)==204);
    assert(kqc_install_hooks(p,size,hooks,2)==-1);
    assert(!munmap(p,size));
    char path[]="/tmp/kqc-hash-XXXXXX";int fd=mkstemp(path);assert(fd>=0);
    assert(write(fd,"fixture",7)==7);close(fd);char fixture_hash[65];hash("fixture",7,fixture_hash);
    assert(kqc_file_matches(path,fixture_hash));assert(!kqc_file_matches(path,"wrong"));unlink(path);
    puts("PASS: all-or-none prefix guards, file identity, range checks, executable hooks and eight-register ABI");
    return 0;
}
