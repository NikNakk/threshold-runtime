// Copyright 2026, Nick Kennedy
// SPDX-License-Identifier: BSL-1.0
// Exercise the real guest Pango/FreeType/HarfBuzz stack without Steam/OpenXR/GPU.
#include "klepton.h"
#include "kl_glibc.h"
#include "kl_lua_builtin.h"
#include "kl_fault.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
static void safety(const char *path,kl_image *image) {
    const kl_stats *s=kl_get_stats(image);unsigned missing;kl_missing_imports(image,&missing);
    if(missing || s->svc_sites!=s->svc_trapped || s->tls_refused || s->x18_refused || s->ctr_refused) {
        fprintf(stderr,"font image refused: %s missing=%u\n",path,missing);exit(3);
    }
}
int main(int argc,char **argv) {
    assert(argc==2);setvbuf(stdout,NULL,_IONBF,0);setvbuf(stderr,NULL,_IONBF,0);
    setenv("KL_LOAD_DEFER_INIT","1",1);setenv("KL_LOAD_NO_INIT","0",1);
    setenv("KL_SVC_POLICY","trap-code",1);setenv("KL_GUEST_PATCH","0",1);
    setenv("KL_TLS_REWRITE_FORCE","1",1);setenv("KL_GUEST_THREAD_TRACKING","1",1);
    kl_glibc_install(argv[0]);kl_set_library_path(argv[1]);kl_thread_init();kl_fault_install();
    kl_lua_builtin_install();kl_image_loaded_hook=safety;
    char path[4096];snprintf(path,sizeof path,"%s/libpangoft2-1.0.so",argv[1]);
    assert(kl_load_recursive(path));
    void *(*new_map)(void)=(void*)kl_guest_sym_global("pango_ft2_font_map_new");assert(new_map);
    void *(*new_context)(void*)=(void*)kl_guest_sym_global("pango_font_map_create_context");assert(new_context);
    void *(*new_layout)(void*)=(void*)kl_guest_sym_global("pango_layout_new");assert(new_layout);
    void (*set_text)(void*,const char*,int)=(void*)kl_guest_sym_global("pango_layout_set_text");assert(set_text);
    void (*get_size)(void*,int*,int*)=(void*)kl_guest_sym_global("pango_layout_get_pixel_size");assert(get_size);
    int (*unknown)(void*)=(void*)kl_guest_sym_global("pango_layout_get_unknown_glyphs_count");assert(unknown);
    void *(*description)(const char*)=(void*)kl_guest_sym_global("pango_font_description_from_string");assert(description);
    void (*set_font)(void*,void*)=(void*)kl_guest_sym_global("pango_layout_set_font_description");assert(set_font);
    void (*free_description)(void*)=(void*)kl_guest_sym_global("pango_font_description_free");assert(free_description);
    void (*unref)(void*)=(void*)kl_guest_sym_global("g_object_unref");assert(unref);
    void *map=new_map();assert(map);void *context=new_context(map);assert(context);
    void *layout=new_layout(context);assert(layout);void *font=description("Helvetica 14");assert(font);set_font(layout,font);
    const char *strings[]={"Half-Life Alyx","Alyx Ω مرحبا"};
    for(unsigned i=0;i<2;i++) {
        set_text(layout,strings[i],-1);int width=0,height=0;get_size(layout,&width,&height);
        printf("FONT-SHAPE text=%u size=%dx%d unknown=%d\n",i,width,height,unknown(layout));assert(width>0 && height>0 && unknown(layout)==0);
    }
    free_description(font);unref(layout);unref(context);unref(map);
    kl_glibc_report(stderr);
    puts("PASS: real Pango/FreeType/HarfBuzz ASCII and mixed-script font layout, constructor/import guards retained");
}
