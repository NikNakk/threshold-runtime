// Copyright 2026, Nick Kennedy
// SPDX-License-Identifier: BSL-1.0
// Headless dependency/ABI checks. No game entry point, Steam, network or OpenXR.
#include "klepton.h"
#include "kl_glibc.h"
#include "kl_lua_builtin.h"
#include "kl_platform_vm.h"
#include "kl_fault.h"
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
static void safety(const char *path,kl_image *image) {
    const kl_stats *s=kl_get_stats(image);unsigned missing;kl_missing_imports(image,&missing);
    if(missing || s->svc_sites!=s->svc_trapped || s->tls_refused || s->x18_refused || s->ctr_refused) {
        fprintf(stderr,"runtime image refused: %s missing=%u\n",path,missing);exit(3);
    }
}
int main(int argc,char **argv) {
    assert(argc==2 || argc==4);setvbuf(stdout,NULL,_IONBF,0);setvbuf(stderr,NULL,_IONBF,0);
    setenv("KL_LOAD_DEFER_INIT","1",1);setenv("KL_LOAD_NO_INIT","0",1);
    setenv("KL_SVC_POLICY","trap-code",1);setenv("KL_GUEST_PATCH","0",1);
    setenv("KL_TLS_REWRITE_FORCE","1",1);setenv("KL_GUEST_THREAD_TRACKING","1",1);
    kl_glibc_install(argv[0]);kl_set_library_path(argv[1]);kl_thread_init();kl_fault_install();
    kl_lua_builtin_install();kl_platform_vm_install();kl_image_loaded_hook=safety;
    const char *names[]={"libpanorama_text_pango.so","libharfbuzz-icu.so","libvorbisfile.so","libpanorama.so"};
    for(unsigned i=0;i<sizeof names/sizeof names[0];i++) {
        char path[4096];snprintf(path,sizeof path,"%s/%s",argv[1],names[i]);
        assert(kl_load_recursive(path));printf("RUNTIME constructors pass: %s\n",names[i]);
    }
    // Optional relocation offsets discovered from this input's ELF by readelf.
    // Assert that the actual Panorama PLT imports bind to the adapter.
    if(argc==4) {
        kl_image *panorama=kl_find_image("libpanorama.so");assert(panorama);
        const char *symbols[]={"Plat_VirtualAlloc","Plat_VirtualFree"};
        for(int i=0;i<2;i++) {
            uintptr_t offset=strtoull(argv[i+2],NULL,0);
            assert(offset<=kl_span(panorama)-sizeof(void*));
            assert(*(void**)((char*)kl_base(panorama)+offset)==kl_interpose_lookup(symbols[i]));
            printf("RUNTIME Panorama relocation adapter binding pass: %s\n",symbols[i]);
        }
    }
    const char *(*version)(int)=(void*)kl_guest_sym_global("OpenSSL_version");assert(version);
    int (*digest)(void*,const char*,const char*,const void*,size_t,unsigned char*,size_t*)=(void*)kl_guest_sym_global("EVP_Q_digest");assert(digest);
    unsigned char bytes[64];size_t length=0;
    assert(digest(NULL,"SHA256",NULL,"abc",3,bytes,&length)==1 && length==32);
    char text[65];for(unsigned i=0;i<32;i++)sprintf(text+2*i,"%02x",bytes[i]);
    assert(!strcmp(text,"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    int (*random_bytes)(unsigned char*,int)=(void*)kl_guest_sym_global("RAND_bytes");assert(random_bytes);
    assert(random_bytes(bytes,32)==1);
    void *(*method)(void)=(void*)kl_guest_sym_global("TLS_method");assert(method);
    void *(*new_context)(const void*)=(void*)kl_guest_sym_global("SSL_CTX_new");assert(new_context);
    void *(*new_ssl)(void*)=(void*)kl_guest_sym_global("SSL_new");assert(new_ssl);
    void (*free_ssl)(void*)=(void*)kl_guest_sym_global("SSL_free");assert(free_ssl);
    void (*free_context)(void*)=(void*)kl_guest_sym_global("SSL_CTX_free");assert(free_context);
    void *context=new_context(method());assert(context);void *ssl=new_ssl(context);assert(ssl);
    free_ssl(ssl);free_context(context);
    void *(*unicode_funcs)(void)=(void*)kl_guest_sym_global("hb_icu_get_unicode_funcs");assert(unicode_funcs && unicode_funcs());
    printf("RUNTIME OpenSSL: %s\n",version(0));kl_glibc_report(stderr);
    puts("PASS: Panorama constructors, OpenSSL SHA256/RNG/TLS object lifecycle, ICU67 integration and Vorbis dependencies; no network or authentication tests");
}
