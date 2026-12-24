// SPDX-License-Identifier: MIT
// Copyright 2026, Nick Kennedy
//
// Finds the four particle-query functions in Valve's Vulkan renderer by content, so a
// game update that only moves them needs no change here. Each must occur exactly once,
// and its whole body must match: that includes the structure offsets and method slots
// kl_query_compat.c relies on. If Valve rewrites one, nothing is found and the host stops.
#include "kl_renderer_find.h"
#include <CommonCrypto/CommonDigest.h>
#include <fcntl.h>
#include <stdbool.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct { size_t count; uint64_t start; const char *sha256; } signature;
enum { RESET, BEGIN, END, POLL, FUNCTIONS };
static const signature signatures[FUNCTIONS]={
    [RESET]={12,0xa41d682c8b6c3a13ull,"41183585b0ee56bd21ab13140569b0765a9e26ed96be2cb4a3f6309c497ca286"},
    [BEGIN]={77,0x030f075f787e45ebull,"90cab6cabfc9fcb5c8626ff9e6e6f3e83ac9970ee8c1cdb744f1da0fa8e1179a"},
    [END]={43,0x4def38d6348fd1cbull,"9de07a7cff8f6e3a4f6e63eeabc2bf41aa64b5d19ac50312f6e6756b21ca0daf"},
    [POLL]={51,0xcdf6f6bbfac6844bull,"4b5dc73b9b503e776bb10bd4875a29514a8623e8ce99be103f3d068b2d039464"},
};

static bool is_adrp(uint32_t w) { return (w&0x9f000000u)==0x90000000u; }
static bool is_add(uint32_t w) { return (w&0xffc00000u)==0x91000000u; }           // ADD Xd,Xn,#imm12
static bool is_access(uint32_t w) { return (w&0x3b000000u)==0x39000000u; }        // LDR/STR [Xn,#imm12]
void krf_digest(const uint32_t *code, size_t count, char hex[65]) {
    CC_SHA256_CTX ctx; CC_SHA256_Init(&ctx);
    uint32_t pages=0;    // registers holding a page address from ADRP
    for (size_t i=0;i<count;i++) {
        uint32_t w=code[i], rd=w&31, rn=(w>>5)&31;
        if (is_adrp(w)) { pages|=1u<<rd; w&=0x9f00001fu; }
        else if (is_add(w)) { bool page=pages>>rn&1; if (page) w&=~0x003ffc00u; pages&=~(1u<<rd); }
        else if (is_access(w)) {
            if (pages>>rn&1) w&=~0x003ffc00u;
            if ((w>>22&3)&&!(w>>26&1)) pages&=~(1u<<rd);    // an integer load replaces the page address
        }
        else if ((w&0xfc000000u)==0x94000000u) w=0x94000000u;    // BL
        else if ((w&0xfc000000u)==0x14000000u) {                 // B: kept while it stays in the function
            int64_t to=(int64_t)i+((int32_t)(w<<6)>>6);
            if (to<0||to>=(int64_t)count) w=0x14000000u;
        }
        CC_SHA256_Update(&ctx,&w,4);
    }
    unsigned char d[32]; CC_SHA256_Final(d,&ctx);
    for (unsigned i=0;i<32;i++) { hex[i*2]="0123456789abcdef"[d[i]>>4]; hex[i*2+1]="0123456789abcdef"[d[i]&15]; }
    hex[64]=0;
}
static uint64_t start_hash(const uint32_t *w) {    // first four instructions; cheap filter for the scan
    uint64_t h=0xcbf29ce484222325ull;
    for (unsigned i=0;i<4;i++) { h^=w[i]; h*=0x100000001b3ull; }
    return h;
}
// The first ADRP+ADD pair in both begin and poll is the renderer's query API pointer.
static size_t page_pointer(const uint32_t *code, size_t count, uint64_t address) {
    for (size_t i=0;i+1<count;i++) {
        uint32_t a=code[i], b=code[i+1];
        if (!is_adrp(a)||!is_add(b)||((b>>5)&31)!=(a&31)) continue;
        int64_t pages=(int64_t)((uint64_t)(((a>>5)&0x7ffff)<<2|((a>>29)&3))<<43)>>43;
        return (size_t)(((address+i*4)&~0xfffull)+(uint64_t)(pages*4096)+((b>>10)&0xfff));
    }
    return 0;
}
typedef struct { uint32_t type, flags; uint64_t offset, vaddr, paddr, filesz, memsz, align; } segment;

int krf_find(const char *path, krf_renderer *out, const char **why) {
    int result=-1, fd=open(path,O_RDONLY); struct stat st;
    if (fd<0||fstat(fd,&st)||st.st_size<64) { if (fd>=0) close(fd); *why="cannot read the renderer"; return -1; }
    size_t size=(size_t)st.st_size;
    const uint8_t *file=mmap(NULL,size,PROT_READ,MAP_PRIVATE,fd,0); close(fd);
    if (file==MAP_FAILED) { *why="cannot read the renderer"; return -1; }
    uint64_t table; uint16_t entry,count; const uint32_t *found[FUNCTIONS]={0}; uint64_t at[FUNCTIONS]={0};
    memcpy(&table,file+32,8); memcpy(&entry,file+54,2); memcpy(&count,file+56,2);
    *why="not a 64-bit ARM library";
    if (memcmp(file,"\177ELF\2\1",6)||file[18]!=183||entry!=sizeof(segment)||table%8||table>size||count>(size-table)/entry) goto done;
    const segment *segments=(const segment *)(file+table);
    for (unsigned s=0;s<count;s++) {
        const segment *g=&segments[s];
        if (g->type!=1||!(g->flags&1)) continue;
        if (g->offset%4||g->offset>size||g->filesz>size-g->offset) goto done;
        const uint32_t *code=(const uint32_t *)(file+g->offset); size_t words=g->filesz/4;
        for (size_t i=0;i+4<=words;i++) {
            uint64_t h=start_hash(code+i);
            for (unsigned f=0;f<FUNCTIONS;f++) {
                if (h!=signatures[f].start||signatures[f].count>words-i) continue;
                char hex[65]; krf_digest(code+i,signatures[f].count,hex);
                if (strcmp(hex,signatures[f].sha256)) continue;
                if (found[f]) { *why="a particle-query function appears more than once"; goto done; }
                found[f]=code+i; at[f]=g->vaddr+i*4;
            }
        }
    }
    *why="Valve has changed the particle-query functions this fix replaces";
    for (unsigned f=0;f<FUNCTIONS;f++) if (!found[f]) goto done;
    size_t api=page_pointer(found[BEGIN],signatures[BEGIN].count,at[BEGIN]);
    bool writable=false;
    for (unsigned s=0;s<count;s++) {
        const segment *g=&segments[s];
        if (g->type==1&&(g->flags&2)&&api>=g->vaddr&&g->memsz>=8&&api-g->vaddr<=g->memsz-8) writable=true;
    }
    if (!api||api%8||!writable||api!=page_pointer(found[POLL],signatures[POLL].count,at[POLL])) goto done;
    *out=(krf_renderer){at[RESET],at[BEGIN],at[END],at[POLL],api}; *why=NULL; result=0;
done:
    munmap((void *)file,size); return result;
}
