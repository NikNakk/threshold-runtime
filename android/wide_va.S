// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
// Guest-callable variadic wide formatters (swprintf, swscanf). Same shape as
// Klepton's KL_VTHUNK (runtime/libc/kl_va_thunks.S): spill x0-x7/q0-q7, build
// an AAPCS64 va_list over them and pass its address as the argument after the
// named ones to a C handler in libc_extra.c.
//
// Frame: sp+0 q0-q7 (vr_top = sp+128), sp+128 x0-x7 (gr_top = sp+192),
//        sp+192 the va_list (32 bytes).

.text

.macro QXR_VTHUNK name, handler, ngp
    .globl _\name
    .p2align 2
_\name:
    stp     x29, x30, [sp, #-16]!
    mov     x29, sp
    sub     sp, sp, #224
    stp     q0, q1, [sp, #0]
    stp     q2, q3, [sp, #32]
    stp     q4, q5, [sp, #64]
    stp     q6, q7, [sp, #96]
    stp     x0, x1, [sp, #128]
    stp     x2, x3, [sp, #144]
    stp     x4, x5, [sp, #160]
    stp     x6, x7, [sp, #176]
    add     x9,  sp, #192
    add     x10, x29, #16
    str     x10, [x9, #0]               // va.stack
    add     x10, sp, #192
    str     x10, [x9, #8]               // va.gr_top
    add     x10, sp, #128
    str     x10, [x9, #16]              // va.vr_top
    mov     w11, #(-64 + (\ngp * 8))
    str     w11, [x9, #24]              // va.gr_offs
    mov     w11, #-128
    str     w11, [x9, #28]              // va.vr_offs
    mov     x\ngp, x9
    bl      _\handler
    add     sp, sp, #224
    ldp     x29, x30, [sp], #16
    ret
.endm

QXR_VTHUNK qxv_swprintf, qxh_swprintf, 3
QXR_VTHUNK qxv_swscanf,  qxh_swscanf,  2
