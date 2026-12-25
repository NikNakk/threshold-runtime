// SPDX-License-Identifier: MIT
// Copyright 2026, Nick Kennedy
#ifndef KL_QUERY_COMPAT_H
#define KL_QUERY_COMPAT_H
#include "klepton.h"
void kl_query_compat_install(void);
// Can this host run with that renderer file? 0 if so, else 3; says why on stdout.
int kl_query_compat_check(const char *path);
void kl_query_compat_image(const char *path, kl_image *image);
#endif
