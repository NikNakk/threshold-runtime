// SPDX-License-Identifier: BSL-1.0
// Copyright 2026, Nick Kennedy
#include "kl_query_lifecycle.h"
#include <stddef.h>
#include <pthread.h>

_Static_assert(sizeof(kqc_wrapper)==64, "wrapper ABI size");
_Static_assert(offsetof(kqc_wrapper, flags)==44, "wrapper flags ABI");
static pthread_mutex_t locks[64];
static pthread_once_t once=PTHREAD_ONCE_INIT;
static kqc_stats stats;
#define INC(field) __atomic_add_fetch(&stats.field,1,__ATOMIC_RELAXED)
static void init_locks(void) {
    for (unsigned i=0;i<64;i++) pthread_mutex_init(&locks[i],NULL);
}
static pthread_mutex_t *lock_for(kqc_wrapper *w) {
    pthread_once(&once,init_locks);
    return &locks[((uintptr_t)w>>6)&63];
}
static bool active(kqc_wrapper *w) {
    return w && (w->previous!=w || w->next==w) && w->selected>=0 && w->selected<4;
}
static void consume(kqc_wrapper *w, const kqc_backend *b, unsigned i, uint64_t value) {
    if (w->flags[i]&KQC_DISCARD) {
        INC(discarded_results);
        if (b->discarded) b->discarded(b->opaque,w->queries[i]);
    } else {
        w->cached_result=(int32_t)value;
        INC(published_results);
    }
    w->flags[i]=0;
}
unsigned kqc_reset(kqc_wrapper *w, const kqc_backend *b) {
    pthread_mutex_t *mu=lock_for(w); pthread_mutex_lock(mu);
    unsigned busy=0;
    if (active(w)) {
        INC(resets);
        w->cached_result=-1;
        for (unsigned i=0;i<4;i++) {
            uint8_t open=w->flags[i]&KQC_OPEN;
            if (w->queries[i] && (open || !b->ready(b->opaque,w->queries[i]))) {
                w->flags[i]=KQC_PENDING|KQC_DISCARD|open;
                busy|=1u<<i;
            } else w->flags[i]=0;
        }
        if (busy) INC(busy_resets);
    }
    pthread_mutex_unlock(mu); return busy;
}
bool kqc_begin(kqc_wrapper *w, const kqc_backend *b, void *context) {
    pthread_mutex_t *mu=lock_for(w); pthread_mutex_lock(mu);
    bool accepted=false;
    if (!active(w)) goto out;
    unsigned i=(unsigned)w->selected;
    void *q=w->queries[i];
    if (!q) goto out;
    if (w->flags[i]&KQC_OPEN) { INC(busy_begins); goto out; }
    if (!b->ready(b->opaque,q)) {
        if (!(w->flags[i]&KQC_PENDING)) w->flags[i]|=KQC_DISCARD;
        w->flags[i]|=KQC_PENDING;
        INC(busy_begins); goto out;
    }
    if (w->flags[i]&KQC_PENDING) {
        uint64_t value=0;
        if (b->result(b->opaque,q,&value)!=0) { INC(busy_begins); goto out; }
        consume(w,b,i,value);
    }
    if (b->begin(b->opaque,context,q)) {
        w->flags[i]=KQC_OPEN;
        INC(accepted_begins); accepted=true;
    }
out:
    pthread_mutex_unlock(mu); return accepted;
}
bool kqc_end(kqc_wrapper *w, const kqc_backend *b, void *context, uint32_t frame) {
    pthread_mutex_t *mu=lock_for(w); pthread_mutex_lock(mu);
    bool accepted=false;
    if (!active(w)) goto out;
    unsigned i=(unsigned)w->selected;
    if (!w->queries[i] || !(w->flags[i]&KQC_OPEN)) { INC(rejected_ends); goto out; }
    if (b->end(b->opaque,context,w->queries[i])) {
        w->flags[i]=KQC_PENDING|(w->flags[i]&KQC_DISCARD);
        w->frame=frame; w->selected=(int32_t)((i+1)&3);
        INC(accepted_ends); accepted=true;
    } else {
        w->flags[i]=KQC_PENDING|KQC_DISCARD;
        INC(rejected_ends);
    }
out:
    pthread_mutex_unlock(mu); return accepted;
}
unsigned kqc_poll(kqc_wrapper *w, const kqc_backend *b) {
    pthread_mutex_t *mu=lock_for(w); pthread_mutex_lock(mu);
    unsigned consumed=0;
    if (active(w)) for (unsigned n=0;n<4;n++) {
        unsigned i=((unsigned)w->selected+n)&3;
        if (!(w->flags[i]&KQC_PENDING) || (w->flags[i]&KQC_OPEN) || !w->queries[i]) continue;
        if (!b->ready(b->opaque,w->queries[i])) continue;
        uint64_t value=0;
        if (b->result(b->opaque,w->queries[i],&value)==0) {
            consume(w,b,i,value); consumed++;
        }
    }
    pthread_mutex_unlock(mu); return consumed;
}
void kqc_get_stats(kqc_stats *s) {
#define GET(field) s->field=__atomic_load_n(&stats.field,__ATOMIC_RELAXED)
    GET(resets); GET(busy_resets); GET(accepted_begins); GET(busy_begins);
    GET(accepted_ends); GET(rejected_ends); GET(discarded_results); GET(published_results);
#undef GET
}
