// Copyright 2026, Nick Kennedy
// SPDX-License-Identifier: BSL-1.0
#ifndef KL_PLATFORM_VM_H
#define KL_PLATFORM_VM_H
// Adapt Source platform VM reservations to host protection granularity.
// Does not alter instructions. Sub-host-page guard faults are not emulated.
void kl_platform_vm_install(void);
#endif
