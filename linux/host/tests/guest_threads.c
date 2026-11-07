// SPDX-License-Identifier: BSL-1.0
// Copyright 2026, Nick Kennedy
// Executes real shim paths with owned callbacks; never loads game/ELF code.
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>
#include "klepton.h"
#include "kl_glibc.h"
#include "kl_thread_probe.h"
#include "kl_guest_threads.h"
#include "kl_va.h"
extern long klgh_syscall(long, kl_va *);
static long guest_syscall(long n, long a, long b, long c) {
    long regs[6] = {a, b, c, 0, 0, 0};
    kl_va va = {.gr_top = regs + 6, .gr_offs = -48};
    return klgh_syscall(n, &va);
}
extern void *kl_shim_lookup(const char *);
extern int kl_tls_thread_atexit(void (*)(void *), void *, void *);
static int (*create_guest)(pthread_t *, const void *, void *(*)(void *), void *);
static int (*join_guest)(pthread_t, void **);
static int (*detach_guest)(pthread_t);
static void (*exit_guest)(void *);
static int (*key_create)(int *, void (*)(void *));
static int (*key_delete)(int);
static int (*setspecific_guest)(int, const void *);
static int (*gettid_guest)(void);
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static int ready, release_body, in_dtor, release_dtor, mode, dtor_count;
static uint64_t tid;
static int key;
static void cleanup(void *p) {
    // Guest cleanup handlers must still see themselves alive on pthread_exit/cancel.
    assert(kl_thread_probe(tid) == 0);
}
static void destructor(void *p) {
    pthread_mutex_lock(&mu);
    assert(kl_thread_probe(tid) == 0);
    ++dtor_count;
    if ((mode == 7 && p == (void *)2) || (mode == 8 && p == (void *)1))
        assert(!kl_tls_thread_atexit(destructor, (void *)3, NULL));
    if (mode == 4 && dtor_count < 4) assert(!setspecific_guest(key, p));
    in_dtor = 1; pthread_cond_signal(&cv);
    while (!release_dtor) pthread_cond_wait(&cv, &mu);
    pthread_mutex_unlock(&mu);
}
static void unlock(void *p) { pthread_mutex_unlock(&mu); }
static void *worker(void *p) {
    pthread_cleanup_push(cleanup, NULL);
    assert(!pthread_threadid_np(NULL, &tid));
    assert((uint64_t)gettid_guest() == tid);
    assert(kl_thread_probe(tid) == 0);
    assert(!setspecific_guest(key, (void *)1));
    if (mode == 3 || mode == 7) assert(!kl_tls_thread_atexit(destructor, (void *)2, NULL));
    pthread_mutex_lock(&mu);
    pthread_cleanup_push(unlock, NULL);
    ready = 1; pthread_cond_signal(&cv);
    while (!release_body) pthread_cond_wait(&cv, &mu);
    pthread_cleanup_pop(1);
    if (mode == 1) exit_guest((void *)42);
    if (mode == 6) guest_syscall(93, 42, 0, 0);
    pthread_cleanup_pop(1);
    return (void *)42;
}
static void *fast_exit(void *p) {
    uint64_t id; assert(!pthread_threadid_np(NULL, &id));
    exit_guest((void *)(uintptr_t)id);
    return NULL;
}
static void *fast(void *p) {
    uint64_t id; assert(!pthread_threadid_np(NULL, &id));
    return (void *)(uintptr_t)id;
}
int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    kl_glibc_install("guest-thread-fixture");
    create_guest = kl_shim_lookup("pthread_create");
    join_guest = kl_shim_lookup("pthread_join");
    detach_guest = kl_shim_lookup("pthread_detach");
    exit_guest = kl_shim_lookup("pthread_exit");
    key_create = kl_shim_lookup("pthread_key_create");
    key_delete = kl_shim_lookup("pthread_key_delete");
    setspecific_guest = kl_shim_lookup("pthread_setspecific");
    gettid_guest = kl_shim_lookup("gettid");
    assert(create_guest && join_guest && detach_guest && exit_guest && key_create && key_delete && setspecific_guest && gettid_guest);
    assert(kl_guest_thread_tracking());
    gettid_guest(); // register this guest entry thread
    uint64_t self; assert(!pthread_threadid_np(NULL, &self));
    assert(kl_thread_probe(self) == 0);
    assert(kl_thread_probe(-1) == -1 && errno == ESRCH);
    for (mode = 0; mode < 9; ++mode) {
        ready = release_body = in_dtor = release_dtor = dtor_count = 0;
        assert(!key_create(&key, destructor));
        pthread_t thread; assert(!create_guest(&thread, NULL, worker, NULL));
        pthread_mutex_lock(&mu);
        while (!ready) pthread_cond_wait(&cv, &mu);
        assert(kl_thread_probe(tid) == 0);
        assert(guest_syscall(130, tid, 0, 0) == 0);
        assert(guest_syscall(131, getpid(), tid, 0) == 0);
        errno = 0;
        assert(guest_syscall(131, getpid() + 100000, tid, 0) == -1 && errno == ENOSYS);
        if (mode == 5) assert(!detach_guest(thread));
        if (mode == 2) assert(!pthread_cancel(thread));
        else { release_body = 1; pthread_cond_signal(&cv); }
        while (!in_dtor) pthread_cond_wait(&cv, &mu);
        assert(kl_thread_probe(tid) == 0); // keep live throughout blocked guest dtor
        release_dtor = 1; pthread_cond_signal(&cv);
        pthread_mutex_unlock(&mu);
        if (mode != 5) {
            void *result; assert(!join_guest(thread, &result));
            assert(result == (mode == 2 ? PTHREAD_CANCELED : (void *)42));
        } else {
            // Detached thread: await registry removal, not a Darwin pthread handle.
            for (int i = 0; i < 10000 && kl_thread_probe(tid) == 0; ++i) usleep(100);
        }
        assert(kl_thread_probe(tid) == -1 && errno == ESRCH);
        assert(guest_syscall(130, tid, 0, 0) == -1 && errno == ESRCH);
        assert(guest_syscall(131, getpid(), tid, 0) == -1 && errno == ESRCH);
        assert(dtor_count == (mode == 7 ? 3 : (mode == 3 || mode == 8) ? 2 : mode == 4 ? 4 : 1));
        assert(!key_delete(key));
        printf("PASS mode %d: live through destructor, ESRCH after completion\n", mode);
    }
    // Repeated fast exits catch stale entries and kernel-thread reuse.
    for (int i = 0; i < 100; ++i) {
        pthread_t t;
        assert(!create_guest(&t, NULL, i & 1 ? fast_exit : fast, NULL));
        void *id;
        assert(!join_guest(t, &id));
        assert(kl_thread_probe((long)(uintptr_t)id) == -1 && errno == ESRCH);
    }
    puts("PASS: return/exit/cancel/C++ TLS/repeated TSD/detach/syscall-exit, tkill/tgkill, nested/cross-domain destructors, 100 fast threads");
}
