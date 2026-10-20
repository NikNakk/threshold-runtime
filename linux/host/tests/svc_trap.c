// SPDX-License-Identifier: BSL-1.0
// Copyright 2026, Nick Kennedy
#include "kl_svc.h"
#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
// Owned native code; no game instructions executed by this fixture.
__attribute__((noinline)) static void stop_here(void) { __asm__ volatile(".inst 0xd4296980"); }
int main(void) {
 struct rlimit no_core={0,0};setrlimit(RLIMIT_CORE,&no_core);
 uint32_t values[]={0xd4000001,0xd4001001,0xd41fffe1};
 for(unsigned i=0;i<3;i++){assert(kl_svc_to_trap(&values[i]));assert(values[i]==KL_SVC_TRAP_WORD);}
 uint32_t other=0xd503201f;assert(!kl_svc_to_trap(&other)&&other==0xd503201f);
 pid_t p=fork();assert(p>=0);if(!p){stop_here();_exit(1);}
 int status;assert(waitpid(p,&status,0)==p);assert(WIFSIGNALED(status)&&WTERMSIG(status)==SIGTRAP);
 puts("PASS: SVC immediates become named BRK; unrelated instruction unchanged; owned native BRK stops with SIGTRAP");
}
