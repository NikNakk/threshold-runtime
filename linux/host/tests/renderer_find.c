// SPDX-License-Identifier: MIT
// Copyright 2026, Nick Kennedy
#include "kl_renderer_find.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
// Made-up code: adrp x3; add x3,x3; ldr x0,[x3]; ldr x3,[x0,#0x1a8]; adrp x1; ldr w0,[x1]; bl; b .-7; ret
static void digest(const uint32_t *c, char *out) { krf_digest(c,9,out); }
int main(void) {
    const uint32_t code[9]={0xb0004223,0x911aa063,0xf9400060,0xf940d403,0xb0003f61,0xb94fc820,0x97fff523,0x17fffff9,0xd65f03c0};
    uint32_t moved[9],changed[9]; char a[65],b[65];
    memcpy(moved,code,sizeof code); moved[0]=0xd0004223; moved[1]=0x9107a063; moved[4]=0xd0003f61; moved[5]=0xb94aa820; moved[6]=0x97fff527;
    digest(code,a); digest(moved,b); assert(!strcmp(a,b));
    const struct { unsigned at; uint32_t word; } edits[]={
        {2,0xf9400460},    // structure offset through a complete address
        {3,0xf940d803},    // method slot
        {7,0x17fffffa},    // branch inside the function
        {0,0xb0004224},    // another register
        {6,0xd503201f},    // call removed
    };
    for (unsigned i=0;i<sizeof edits/sizeof *edits;i++) {
        memcpy(changed,code,sizeof code); changed[edits[i].at]=edits[i].word;
        digest(changed,b); assert(strcmp(a,b));
    }
    krf_renderer r; const char *why=NULL;
    assert(krf_find("/nonexistent",&r,&why)==-1&&why);
    assert(krf_find("/bin/ls",&r,&why)==-1&&why);
    puts("PASS: moved code keeps its digest; changed code, offsets, registers and unreadable files do not");
    return 0;
}
