// SPDX-License-Identifier: MPL-2.0
// The local stub pushed x0 and LR and supplied the memory opcode in w0.
// Keep the live translated register file, including condition codes, intact.
#ifdef __APPLE__
#define GATE _m060_gateway
#define SERVICE _m060_service
#else
#define GATE m060_gateway
#define SERVICE m060_service
#endif
.text
.p2align 4
.globl GATE
GATE:
    sub sp, sp, #800
    stp x0, x1, [sp]
    .irp i,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29
    str x\i, [sp, #(8*\i)]
    .endr
    str x30, [sp, #792]
    mov w1, w0
    ldr x2, [sp, #800]
    str x2, [sp]
    ldr x2, [sp, #808]
    str x2, [sp, #240]
    .irp i,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    str q\i, [sp, #(256+16*\i)]
    .endr
    mrs x2, nzcv
    mrs x3, fpsr
    mrs x4, fpcr
    str x2, [sp, #768]
    str x3, [sp, #776]
    str x4, [sp, #784]
    mov x0, sp
    bl SERVICE
    ldr x2, [sp, #768]
    ldr x3, [sp, #776]
    ldr x4, [sp, #784]
    msr nzcv, x2
    msr fpsr, x3
    msr fpcr, x4
    .irp i,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    ldr q\i, [sp, #(256+16*\i)]
    .endr
    ldr x2, [sp]
    str x2, [sp, #800]
    ldr x2, [sp, #240]
    str x2, [sp, #808]
    .irp i,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29
    ldr x\i, [sp, #(8*\i)]
    .endr
    ldr x30, [sp, #792]
    add sp, sp, #800
    ret

// Load96bit and Store96bit are called with live JIT temporaries in
// x4-x18. Use the same full save area across the normal C bus callback.
#ifdef __APPLE__
.globl _m060_extended
_m060_extended:
#else
.globl m060_extended
m060_extended:
#endif
    stp x0, x30, [sp, #-16]!
    mov w0, #0
    bl GATE
    ldp x0, x30, [sp], #16
    ret
