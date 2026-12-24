// SPDX-License-Identifier: MIT
// Copyright 2026, Nick Kennedy
#ifndef KL_RENDERER_FIND_H
#define KL_RENDERER_FIND_H
#include <stddef.h>
#include <stdint.h>
// Addresses in librendersystemvulkan.so, relative to its load address.
typedef struct { size_t reset, begin, end, poll, query_api; } krf_renderer;
// SHA-256 of a function with the parts that only say where things are left out.
void krf_digest(const uint32_t *code, size_t count, char hex[65]);
// 0 and the addresses, or -1 and the reason. Reads the file; writes nothing.
int krf_find(const char *path, krf_renderer *out, const char **why);
#endif
