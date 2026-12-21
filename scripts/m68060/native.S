// SPDX-License-Identifier: MPL-2.0
// A0 points into the test record. Only aligned native word accesses here.
.text
.globl _execute
_execute:
    stp x19, x20, [sp, #-128]!
    stp d10, d11, [sp, #64]
    stp d12, d13, [sp, #80]
    stp d14, d15, [sp, #96]
    mrs x14, fpcr
    str x14, [sp, #112]
    stp x21, x30, [sp, #16]
    stp d8, d9, [sp, #32]
    str x2, [sp, #48]
    mov v20.d[1], x0
    ldp w19, w20, [x2]
    ldr w14, [x2, #8]
    movi v19.16b, #0
    mov v19.h[5], w14
    mov w12, #0
    mov w16, #0
    mov w17, #0
    add x13, x2, #20
    ldp d8, d9, [x2, #32]
    str x27, [sp, #120]
    ldr w27, [x2, #56]      // guest A5, disabled FSAVE test only
    blr x1
    ldr x2, [sp, #48]
    stp w19, w20, [x2]
    umov w14, v19.h[5]
    stp w14, w12, [x2, #8]
    str w17, [x2, #16]
    str w16, [x2, #48]
    str w13, [x2, #52]
    str w27, [x2, #56]
    ldr x27, [sp, #120]
    str d8, [x2, #32]
    ldp d8, d9, [sp, #32]
    ldp x21, x30, [sp, #16]
    ldp d10, d11, [sp, #64]
    ldp d12, d13, [sp, #80]
    ldp d14, d15, [sp, #96]
    ldr x14, [sp, #112]
    msr fpcr, x14
    ldp x19, x20, [sp], #128
    ret
