// SPDX-License-Identifier: MIT
// Copyright 2026, Nick Kennedy
#include "kl_query_compat.h"
#include "kl_query_hook.h"
#include "kl_query_lifecycle.h"
#include "kl_renderer_find.h"
#include "kl_fault.h"
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>

typedef struct {
    uint32_t index, padding;
    void *pool;
    uint32_t kind, state;
    uint64_t result;
    uintptr_t completion;
    uint8_t completion_flags[8];
} guest_query;
_Static_assert(sizeof(guest_query)==48, "backing query ABI");
_Static_assert(offsetof(guest_query,state)==20, "backing state ABI");
_Static_assert(offsetof(guest_query,completion)==32, "backing completion ABI");
static void **query_api;
static void *installed_base;

static uint32_t state(guest_query *q) { return __atomic_load_n(&q->state,__ATOMIC_ACQUIRE); }
static bool ready(void *opaque, void *pointer) {
    guest_query *q=pointer;
    return state(q)==0 && __atomic_load_n(&q->completion,__ATOMIC_ACQUIRE)==0 && state(q)==0;
}
static void *method(void *object, size_t offset) {
    return *(void **)((uint8_t *)*(void **)object+offset);
}
static int result(void *opaque, void *q, uint64_t *value) {
    if (!query_api || !*query_api) { fputs("[query-compat] query API unavailable\n",stderr); abort(); }
    int (*get)(void *,void *,uint64_t *)=method(*query_api,0x1a8);
    return get(*query_api,q,value);
}
static bool begin(void *opaque, void *context, void *q) {
    if (!context || !ready(NULL,q)) return false;
    void (*call)(void *,void *)=method(context,0x318);
    call(context,q);
    return state(q)==1;
}
static bool end(void *opaque, void *context, void *q) {
    if (!context || state(q)!=1) return false;
    void (*call)(void *,void *)=method(context,0x320);
    call(context,q); return true;
}
static void discarded(void *opaque, void *q) {
    kqc_stats s; kqc_get_stats(&s);
    if (s.discarded_results<=64)
        fprintf(stderr,"[query-compat] discarded pre-reset result query=%p total=%"PRIu64"\n",q,s.discarded_results);
}
static const kqc_backend backend={.ready=ready,.result=result,.begin=begin,.end=end,.discarded=discarded};
static void report(FILE *f) {
    kqc_stats s; kqc_get_stats(&s);
    fprintf(f,"[query-compat] stats resets=%"PRIu64" busy_resets=%"PRIu64" begins=%"PRIu64" busy_begins=%"PRIu64
              " ends=%"PRIu64" rejected_ends=%"PRIu64" discarded=%"PRIu64" published=%"PRIu64"\n",
            s.resets,s.busy_resets,s.accepted_begins,s.busy_begins,s.accepted_ends,s.rejected_ends,s.discarded_results,s.published_results);
}
static void at_exit(void) { report(stderr); }
static void reset_entry(void *manager, kqc_wrapper *w) {
    unsigned busy=kqc_reset(w,&backend);
    if (busy) { fprintf(stderr,"[query-compat] reset wrapper=%p busy_mask=%#x\n",(void *)w,busy); report(stderr); }
}
static int begin_entry(void *manager, kqc_wrapper *w, void *context) { return kqc_begin(w,&backend,context); }
static void end_entry(void *manager, kqc_wrapper *w, void *context) {
    uint32_t frame=manager?*(uint32_t *)((uint8_t *)manager+0x60):0;
    if (!kqc_end(w,&backend,context,frame) && w) report(stderr);
}
static void poll_entry(void *manager, kqc_wrapper *w) { kqc_poll(w,&backend); }

void kl_query_compat_install(void) {
    kl_fault_add_reporter(report); atexit(at_exit);
    fputs("[query-compat] explicit renderer-wrapper compatibility build; lifecycle v1\n",stderr);
}
void kl_query_compat_image(const char *path, kl_image *image) {
    const char *name=strrchr(path,'/'); name=name?name+1:path;
    if (strcmp(name,"librendersystemvulkan.so")) return;
    void *base=kl_base(image);
    if (installed_base==base) return;
    krf_renderer found, *r=&found; const char *why="the renderer was loaded twice";
    if (installed_base || krf_find(path,r,&why) || kl_span(image)<r->query_api+sizeof(void *)) {
        fprintf(stderr,"[query-compat] unsupported release of Half-Life: Alyx (%s); refusing execution\n",why?why:"unexpected size"); exit(3);
    }
    const kqc_hook hooks[]={
        {r->reset,"b52ab1463f4d8e8afcd60668d997ee115fed1b6de7aa268c8e537f094c39f8da",(uintptr_t)reset_entry},
        {r->begin,"8cd1d56700c2fadbb8f43d7f9913f9f0307e2ab66d89db57b719557f3c9585fc",(uintptr_t)begin_entry},
        {r->end,"a5886b80afa0588cf80148e244cdab4ace67ce9e93c17c7b7eb70d4921094d8f",(uintptr_t)end_entry},
        {r->poll,"3bddc0ab9eabe34cf453a821a8062511fdaecabaf201cacfcb09298d7671f52c",(uintptr_t)poll_entry},
    };
    query_api=(void **)((uint8_t *)base+r->query_api);
    if (kqc_install_hooks(base,kl_span(image),hooks,sizeof hooks/sizeof *hooks)) {
        fputs("[query-compat] renderer entry validation/write failed; refusing execution\n",stderr); exit(3);
    }
    installed_base=base;
    fprintf(stderr,"[query-compat] installed lifecycle v1 reset=%#zx begin=%#zx end=%#zx poll=%#zx api=%#zx old_results=discard\n",
            r->reset,r->begin,r->end,r->poll,r->query_api);
}
int kl_query_compat_check(const char *path) {
    krf_renderer r; const char *why;
    if (krf_find(path,&r,&why)) { printf("unsupported: %s\n",why); return 3; }
    printf("supported: reset=%#zx begin=%#zx end=%#zx poll=%#zx api=%#zx\n",r.reset,r.begin,r.end,r.poll,r.query_api);
    return 0;
}
