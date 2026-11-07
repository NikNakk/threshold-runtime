// SPDX-License-Identifier: BSL-1.0
// Copyright 2026, Nick Kennedy
#include "kl_query_lifecycle.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <pthread.h>

typedef struct { unsigned state, begins, ends; uintptr_t completion; uint64_t value; } query;
static bool ready(void *p,void *pointer) { query *q=pointer; return !q->state && !q->completion; }
static int result(void *p,void *pointer,uint64_t *value) {
    query *q=pointer; assert(ready(NULL,q)); *value=q->value; return 0;
}
static bool begin(void *p,void *c,void *pointer) { query *q=pointer; assert(ready(NULL,q));q->state=1;q->begins++;return true; }
static bool end(void *p,void *c,void *pointer) { query *q=pointer;assert(q->state==1);q->state=4;q->completion=1;q->ends++;return true; }
static const kqc_backend backend={.ready=ready,.result=result,.begin=begin,.end=end};
static void init(kqc_wrapper *w,query q[4]) {
    memset(w,0,sizeof *w); memset(q,0,4*sizeof *q);w->cached_result=-1;
    for (unsigned i=0;i<4;i++)w->queries[i]=&q[i];
}
static void retire(query *q,uint64_t value) { q->value=value;q->state=0;q->completion=0; }

static void *reset_thread(void *p) { assert(kqc_reset(p,&backend)==1); return NULL; }
int main(void) {
    kqc_wrapper w;query q[4];
    init(&w,q);
    assert(kqc_begin(&w,&backend,NULL)); assert(kqc_end(&w,&backend,NULL,1));
    assert(kqc_reset(&w,&backend)==1);assert(w.flags[0]==(KQC_PENDING|KQC_DISCARD));
    for (unsigned n=0;n<5;n++) assert(kqc_reset(&w,&backend)==1);
    w.selected=0;assert(!kqc_begin(&w,&backend,NULL));assert(kqc_poll(&w,&backend)==0);
    q[0].state=0;assert(!kqc_begin(&w,&backend,NULL)); // retirement still owns completion
    retire(&q[0],99);assert(kqc_poll(&w,&backend)==1);assert(w.cached_result==-1);
    assert(kqc_begin(&w,&backend,NULL));assert(kqc_end(&w,&backend,NULL,2));
    retire(&q[0],7);assert(kqc_poll(&w,&backend)==1);assert(w.cached_result==7);
    assert(kqc_poll(&w,&backend)==0);assert(q[0].begins==2&&q[0].ends==2);

    init(&w,q);assert(kqc_begin(&w,&backend,NULL));
    pthread_t other;assert(!pthread_create(&other,NULL,reset_thread,&w));assert(!pthread_join(other,NULL));
    assert((w.flags[0]&(KQC_OPEN|KQC_DISCARD))==(KQC_OPEN|KQC_DISCARD));
    assert(!kqc_begin(&w,&backend,NULL));assert(kqc_end(&w,&backend,NULL,3));
    assert(!kqc_end(&w,&backend,NULL,3));assert(q[0].ends==1);
    retire(&q[0],123);assert(kqc_poll(&w,&backend)==1&&w.cached_result==-1);

    init(&w,q);
    for (unsigned i=0;i<4;i++) { assert(kqc_begin(&w,&backend,NULL));assert(kqc_end(&w,&backend,NULL,i)); }
    assert(w.selected==0&&!kqc_begin(&w,&backend,NULL));assert(kqc_reset(&w,&backend)==15);
    for (unsigned i=0;i<4;i++)retire(&q[i],100+i);
    assert(kqc_poll(&w,&backend)==4&&w.cached_result==-1);
    assert(kqc_begin(&w,&backend,NULL));assert(kqc_end(&w,&backend,NULL,5));retire(&q[0],42);
    assert(kqc_poll(&w,&backend)==1&&w.cached_result==42);

    init(&w,q);assert(kqc_begin(&w,&backend,NULL));assert(kqc_end(&w,&backend,NULL,6));
    retire(&q[0],777);assert(w.flags[0]&KQC_PENDING);
    assert(kqc_reset(&w,&backend)==0);assert(kqc_poll(&w,&backend)==0&&w.cached_result==-1);
    w.selected=0;assert(kqc_begin(&w,&backend,NULL));assert(kqc_end(&w,&backend,NULL,7));
    retire(&q[0],88);assert(kqc_poll(&w,&backend)==1&&w.cached_result==88);

    init(&w,q);q[0].state=2;assert(kqc_reset(&w,&backend)==1);assert(!kqc_begin(&w,&backend,NULL));
    q[0].state=4;assert(!kqc_begin(&w,&backend,NULL));retire(&q[0],9);
    assert(kqc_poll(&w,&backend)==1&&w.cached_result==-1);
    w.previous=&w;w.next=NULL;assert(!kqc_begin(&w,&backend,NULL)&&!kqc_end(&w,&backend,NULL,0));
    assert(kqc_reset(&w,&backend)==0);w.previous=NULL;w.selected=4;
    assert(!kqc_begin(&w,&backend,NULL));assert(kqc_poll(&w,&backend)==0);
    assert(!kqc_begin(NULL,&backend,NULL));
    kqc_stats s;kqc_get_stats(&s);assert(s.rejected_ends==1&&s.discarded_results>=7&&s.published_results==3);
    puts("PASS: pending reset, stale-result rejection, open Begin/reset/End, closing reference, ring wrap and exactly-once End");
    return 0;
}
