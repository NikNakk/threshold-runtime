// SPDX-License-Identifier: BSL-1.0
// Copyright 2026, Nick Kennedy
#ifndef KL_QUERY_LIFECYCLE_H
#define KL_QUERY_LIFECYCLE_H
#include <stdbool.h>
#include <stdint.h>

enum { KQC_PENDING=1, KQC_DISCARD=2, KQC_OPEN=4 };
typedef struct {
    void *queries[4];
    int32_t cached_result;
    uint32_t frame;
    int32_t selected;
    uint8_t flags[4];
    void *previous, *next;
} kqc_wrapper;

typedef struct {
    void *opaque;
    bool (*ready)(void *, void *query);
    int (*result)(void *, void *query, uint64_t *value);
    bool (*begin)(void *, void *context, void *query);
    bool (*end)(void *, void *context, void *query);
    void (*discarded)(void *, void *query);
} kqc_backend;

typedef struct {
    uint64_t resets, busy_resets, accepted_begins, busy_begins;
    uint64_t accepted_ends, rejected_ends, discarded_results, published_results;
} kqc_stats;

unsigned kqc_reset(kqc_wrapper *, const kqc_backend *);
bool kqc_begin(kqc_wrapper *, const kqc_backend *, void *context);
bool kqc_end(kqc_wrapper *, const kqc_backend *, void *context, uint32_t frame);
unsigned kqc_poll(kqc_wrapper *, const kqc_backend *);
void kqc_get_stats(kqc_stats *);
#endif
