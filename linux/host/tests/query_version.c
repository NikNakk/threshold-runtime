// SPDX-License-Identifier: BSL-1.0
// Copyright 2026, Nick Kennedy
#include "kl_query_compat.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static unsigned char untouched[16];
void *kl_base(kl_image *image) { return untouched; }
size_t kl_span(kl_image *image) { return 0xb00000; }
void kl_fault_add_reporter(void (*fn)(FILE *)) { (void)fn; }

int main(void) {
    char directory[]="/tmp/kqc-version-XXXXXX";assert(mkdtemp(directory));
    char path[1024];snprintf(path,sizeof path,"%s/librendersystemvulkan.so",directory);
    FILE *f=fopen(path,"wb");assert(f);fputs("unsupported synthetic renderer",f);fclose(f);
    memset(untouched,0x5a,sizeof untouched);
    pid_t child=fork();assert(child>=0);
    if (!child) { kl_query_compat_image(path,(kl_image *)1);_exit(0); }
    int status;assert(waitpid(child,&status,0)==child);
    assert(WIFEXITED(status)&&WEXITSTATUS(status)==3);
    for (unsigned i=0;i<sizeof untouched;i++)assert(untouched[i]==0x5a);
    kl_query_compat_image("not-the-renderer.so",(kl_image *)1);
    unlink(path);rmdir(directory);
    puts("PASS: unsupported renderer fails closed before hook writes");
    return 0;
}
