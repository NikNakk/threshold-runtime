// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
#include "bridge.h"
#include "kl_openxr.h"
#include <stddef.h>

// Compile the original synthetic runtime under private symbol names. Every
// guest loader door then lands here without editing the working Alyx sources.
static const char loader_handle[] = "quest-native-openxr-loader";
void *kl_openxr_lookup(const char *name) { return qxr_lookup(name); }
void *kl_openxr_sym(const char *name) { return qxr_lookup(name); }
void *kl_openxr_dlopen(const char *name) {
    return kl_openxr_claims(name) ? (void *)loader_handle : NULL;
}
int kl_openxr_is_handle(const void *handle) { return handle == loader_handle; }
