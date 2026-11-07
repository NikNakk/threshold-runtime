// SPDX-License-Identifier: BSL-1.0
// Copyright 2026, Nick Kennedy
#include "kl_query_hook.h"
#include <CommonCrypto/CommonDigest.h>
#include <libkern/OSCacheControl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

static void hex_digest(const unsigned char *digest, char out[65]) {
    static const char digits[]="0123456789abcdef";
    for (unsigned i=0;i<32;i++) { out[i*2]=digits[digest[i]>>4]; out[i*2+1]=digits[digest[i]&15]; }
    out[64]=0;
}
int kqc_file_matches(const char *path, const char *expected) {
    FILE *f=fopen(path,"rb"); if (!f) return 0;
    CC_SHA256_CTX ctx; CC_SHA256_Init(&ctx);
    unsigned char bytes[32768],digest[32]; size_t n;
    while ((n=fread(bytes,1,sizeof bytes,f))) CC_SHA256_Update(&ctx,bytes,(CC_LONG)n);
    int ok=!ferror(f); fclose(f); CC_SHA256_Final(digest,&ctx);
    char hex[65]; hex_digest(digest,hex); return ok && !strcmp(hex,expected);
}
int kqc_install_hooks(void *base, size_t span, const kqc_hook *hooks, size_t count) {
    if (!base || !count) return -1;
    for (size_t i=0;i<count;i++) {
        if (hooks[i].offset%4 || hooks[i].offset>span || span-hooks[i].offset<16 || !hooks[i].replacement) return -1;
        for (size_t j=0;j<i;j++)
            if (hooks[i].offset<hooks[j].offset+16 && hooks[j].offset<hooks[i].offset+16) return -1;
        unsigned char digest[32]; char hex[65];
        CC_SHA256((uint8_t *)base+hooks[i].offset,16,digest); hex_digest(digest,hex);
        if (strcmp(hex,hooks[i].prefix_sha256)) return -1;
    }
    size_t pagesize=(size_t)getpagesize();
    for (size_t i=0;i<count;i++) {
        uint8_t *at=(uint8_t *)base+hooks[i].offset;
        uintptr_t page=(uintptr_t)at&~(uintptr_t)(pagesize-1);
        uintptr_t end=((uintptr_t)at+16+pagesize-1)&~(uintptr_t)(pagesize-1);
        if (mprotect((void *)page,end-page,PROT_READ|PROT_WRITE)) return -2;
        const uint32_t jump[2]={0x58000050u,0xd61f0200u};
        memcpy(at,jump,8); memcpy(at+8,&hooks[i].replacement,8);
        sys_icache_invalidate(at,16);
        if (mprotect((void *)page,end-page,PROT_READ|PROT_EXEC)) return -2;
    }
    return 0;
}
