// SPDX-License-Identifier: MIT
// Host-module adapter: guest OpenVR C++ interfaces are implemented by native xrizer.
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
static void *runtime;
static pthread_once_t once = PTHREAD_ONCE_INIT;
static void load_runtime(void) {
    const char *path = getenv("XRIZER_VRCLIENT");
    if (!path || !*path) {
        fprintf(stderr, "XRIZER_VRCLIENT must name a native ARM64 vrclient.dylib\n");
        exit(1);
    }
    runtime = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!runtime || !dlsym(runtime, "VRClientCoreFactory")) {
        const char *error = dlerror();
        fprintf(stderr, "Cannot load native xrizer %s: %s\n", path,
                error ? error : "missing VRClientCoreFactory");
        exit(1);
    }
    fprintf(stderr, "OpenVR: native xrizer %s (no VeRantyx renderer)\n", path);
}
void vrrt_init(const char *game_dir) { (void)game_dir; pthread_once(&once, load_runtime); }
void *vrrt_dlsym(const char *name) {
    pthread_once(&once, load_runtime);
    return name && !strcmp(name, "VRClientCoreFactory") ? dlsym(runtime, name) : NULL;
}
