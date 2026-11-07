// SPDX-License-Identifier: BSL-1.0
// Copyright 2026, Nick Kennedy
#ifndef KL_QUERY_HOOK_H
#define KL_QUERY_HOOK_H
#include <stddef.h>
#include <stdint.h>
typedef struct {
    size_t offset;
    const char *prefix_sha256;
    uintptr_t replacement;
} kqc_hook;
int kqc_file_matches(const char *path, const char *sha256);
int kqc_install_hooks(void *base, size_t span, const kqc_hook *, size_t count);
#endif
