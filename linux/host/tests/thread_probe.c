// SPDX-License-Identifier: BSL-1.0
// Copyright 2026, Nick Kennedy
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <mach/mach.h>
#include <sys/resource.h>
#include <sched.h>
#include "kl_thread_probe.h"
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cond = PTHREAD_COND_INITIALIZER;
static int ready, finish;
static uint64_t worker_id;
static void *worker(void *arg) {
    pthread_mutex_lock(&lock);
    assert(!pthread_threadid_np(NULL, &worker_id));
    ready = 1; pthread_cond_signal(&cond);
    while (!finish) pthread_cond_wait(&cond, &lock);
    pthread_mutex_unlock(&lock);
    return NULL;
}
int main(void) {
    struct rlimit no_core = {0, 0}; setrlimit(RLIMIT_CORE, &no_core);
    uint64_t self; assert(!pthread_threadid_np(NULL, &self));
    assert(kl_thread_probe(self) == 0);
    pthread_t thread; assert(!pthread_create(&thread, NULL, worker, NULL));
    pthread_mutex_lock(&lock);
    while (!ready) pthread_cond_wait(&cond, &lock);
    assert(kl_thread_probe(worker_id) == 0);
    finish = 1; pthread_cond_signal(&cond); pthread_mutex_unlock(&lock);
    assert(!pthread_join(thread, NULL));
    long joined = kl_thread_probe(worker_id);
    printf("joined pthread kernel probe: %ld (0 means retained kernel thread; guest exit tracking still needed)\n", joined);
    // An actually terminated Mach thread, unlike a cached pthread worker.
    thread_act_t suspended;
    assert(thread_create(mach_task_self(), &suspended) == KERN_SUCCESS);
    thread_identifier_info_data_t ident;
    mach_msg_type_number_t count = THREAD_IDENTIFIER_INFO_COUNT;
    assert(thread_info(suspended, THREAD_IDENTIFIER_INFO, (thread_info_t)&ident, &count) == KERN_SUCCESS);
    assert(kl_thread_probe(ident.thread_id) == 0);
    assert(thread_terminate(suspended) == KERN_SUCCESS);
    long dead = 0;
    for (int i = 0; i < 1000; ++i) {
        dead = kl_thread_probe(ident.thread_id);
        if (dead == -1) break;
        sched_yield();
    }
    assert(dead == -1 && errno == ESRCH);
    // Termination may invalidate the port name before this cleanup.
    (void)mach_port_deallocate(mach_task_self(), suspended);
    errno = 0; assert(kl_thread_probe(0) == -1 && errno == ESRCH);
    errno = 0; assert(kl_thread_probe(-1) == -1 && errno == ESRCH);
    puts("PASS: kernel current/live/terminated/invalid probes; guest pthread-exit semantics remain unverified");
}
