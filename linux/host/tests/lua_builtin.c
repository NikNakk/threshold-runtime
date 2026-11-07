// SPDX-License-Identifier: BSL-1.0
// Copyright 2026, Nick Kennedy
// Host-owned fixture only: never loads or executes Valve code.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <signal.h>
#include <sys/resource.h>
#include "klepton.h"
#include "kl_lua_builtin.h"
static void (*bound)(void *, void *, void *, void *, void *);
static int calls, missing;
static void setter(void *a, void *b, void *c, void *d, void *e) {
    assert(!a && !b && !c && !d && !e); calls++;
}
void kl_interpose(const char *name, void *fn) {
    assert(!strcmp(name, "lua_VALVE_OVERRIDE_MMAP")); bound = fn;
}
kl_image *kl_find_image(const char *name) {
    assert(!strcmp(name, "libvscript.so"));
    return missing == 1 ? NULL : (kl_image *)&calls;
}
void *kl_sym(kl_image *image, const char *name) {
    assert(image == (kl_image *)&calls);
    assert(!strcmp(name, "lua_VALVE_OVERRIDE_MMAP"));
    return missing == 2 ? NULL : missing == 3 ? (void *)bound : (void *)setter;
}
int main(void) {
    struct rlimit no_core = {0, 0}; setrlimit(RLIMIT_CORE, &no_core);
    kl_lua_builtin_install(); assert(bound);
    for (int i = 0; i < 2; ++i) bound(&calls, &calls, &calls, &calls, &calls);
    assert(calls == 2);
    for (missing = 1; missing <= 3; ++missing) {
        pid_t pid = fork(); assert(pid >= 0);
        if (!pid) { bound(NULL, NULL, NULL, NULL, NULL); _exit(1); }
        int status; assert(waitpid(pid, &status, 0) == pid);
        assert(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
    }
    puts("PASS: callback substitution, repeated binding, missing image/symbol and recursion fail closed");
}
