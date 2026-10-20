// Copyright 2026, Nick Kennedy
// SPDX-License-Identifier: BSL-1.0
#include "klepton.h"
#include "kl_glibc.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int checks;
static void verify(const char *path,kl_image *image) {
    unsigned missing;kl_missing_imports(image,&missing);assert(!missing);
    // Both hooks must run before either constructor, after both images bind.
    kl_image *a=kl_find_image("libcycle_a.so"),*b=kl_find_image("libcycle_b.so");assert(a&&b);
    int (*read_a)(void)=kl_sym(a,"result_a"),(*read_b)(void)=kl_sym(b,"get_b");
    assert(read_a && read_b && read_a()==0 && read_b()==0);checks++;
}
int main(int argc,char **argv) {
    assert(argc==2);setenv("KL_LOAD_DEFER_INIT","1",1);setenv("KL_LOAD_NO_INIT","0",1);
    setenv("KL_SVC_POLICY","trap-code",1);setenv("KL_GUEST_PATCH","0",1);
    kl_glibc_install(argv[0]);kl_set_library_path(argv[1]);kl_thread_init();kl_image_loaded_hook=verify;
    char path[4096];snprintf(path,sizeof path,"%s/libcycle_a.so",argv[1]);
    kl_image *a=kl_load_recursive(path);assert(a && checks==2);
    int (*read_a)(void)=kl_sym(a,"result_a");assert(read_a && read_a()==77);
    kl_image *b=kl_find_image("libcycle_b.so");int (*read_b)(void)=kl_sym(b,"get_b");assert(read_b()==77);
    assert(kl_load_recursive(path)==a && checks==2 && read_a()==77);
    puts("PASS: actual cyclic ELF imports bind before all validation hooks and dependency-ordered constructors; repeat load does not reinitialize");
}
