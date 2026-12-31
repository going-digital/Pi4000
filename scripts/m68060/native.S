// SPDX-License-Identifier: MPL-2.0
// A0 points into the test record. Guest stack frames can be word aligned.
.text
.globl _execute
_execute:
    stp x19, x20, [sp, #-160]!
    stp d10, d11, [sp, #64]
    stp d12, d13, [sp, #80]
    stp d14, d15, [sp, #96]
    mrs x14, fpcr
    str x14, [sp, #112]
    stp x21, x30, [sp, #16]
    stp d8, d9, [sp, #32]
    str x2, [sp, #48]
    mrs x14, fpsr
    str x14, [sp, #56]
    mov v20.d[0], xzr
    mov v20.d[1], x0
    ldp w19, w20, [x2]
    ldr w14, [x2, #8]
    movi v19.16b, #0
    mov v19.h[5], w14
    ldr w14, [x2, #60]
    mov v19.s[0], w14
    ldr w14, [x2, #208]
    mov v19.s[1], w14
    ldr w12, [x2, #212]
    ldr w14, [x2, #216]
    mov v19.h[4], w14
    str x26, [sp, #128]
    ldr w26, [x2, #220]
    mov w16, #0
    mov w17, #0
    add x13, x2, #20
    ldp d8, d9, [x2, #32]
    str x27, [sp, #120]
    ldr w27, [x2, #56]
    ldp d10, d11, [x2, #64]
    ldp d12, d13, [x2, #80]
    ldp d14, d15, [x2, #96]
    str x28, [sp, #144]
    mov x28, x2
    ldp w14, w15, [x2, #248]
    mov v21.s[1], w14
    mov v21.s[2], w15
    str x29, [sp, #136]
    ldr w29, [x2, #224]
    ldr w14, [x2, #256]
    cmp w14, #2
    b.ne 1f
    ldr w13, [x2, #52]
    ldr w14, [x2, #56] // A1 for MOVE16
    b 2f
1:  add x29, x2, x29
2:  blr x1
    ldr x2, [sp, #48]
    umov x14, v20.d[0]
    str x14, [x2, #1544]
    ldr w14, [x2, #256]
    cmp w14, #2
    b.eq 1f
    sub w29, w29, w2
1:
    str w29, [x2, #224]
    ldr x29, [sp, #136]
    ldr x28, [sp, #144]
    umov w14, v21.s[1]
    umov w15, v21.s[2]
    stp w14, w15, [x2, #248]
    stp w19, w20, [x2]
    umov w14, v19.h[5]
    stp w14, w12, [x2, #8]
    str w17, [x2, #16]
    str w16, [x2, #48]
    str w13, [x2, #52]
    str w27, [x2, #56]
    umov w14, v19.s[0]
    str w14, [x2, #60]
    umov w14, v19.s[1]
    str w14, [x2, #208]
    umov w14, v19.h[4]
    stp w14, w26, [x2, #216]
    ldr x26, [sp, #128]
    ldr x14, [sp, #56]
    msr fpsr, x14
    ldr x27, [sp, #120]
    stp d8, d9, [x2, #32]
    stp d10, d11, [x2, #64]
    stp d12, d13, [x2, #80]
    stp d14, d15, [x2, #96]
    ldp d8, d9, [sp, #32]
    ldp x21, x30, [sp, #16]
    ldp d10, d11, [sp, #64]
    ldp d12, d13, [sp, #80]
    ldp d14, d15, [sp, #96]
    ldr x14, [sp, #112]
    msr fpcr, x14
    ldp x19, x20, [sp], #160
    ret

// Keep the JIT's reserved registers across the C helper calls. Recover
// the host pointer from the 32-bit guest offset relative to A0 (x13).
.macro transfer name, target, address=1
.globl _\name
_\name:
    stp x4, x5, [sp, #-160]!
    stp x6, x7, [sp, #16]
    stp x8, x9, [sp, #32]
    stp x10, x11, [sp, #48]
    stp x12, x13, [sp, #64]
    stp x14, x15, [sp, #80]
    stp x16, x17, [sp, #96]
    stp q19, q20, [sp, #112]
    str x30, [sp, #144]
    .if \address == 2
    ldr w2, [sp, #160]
    ldr w3, [sp, #168]
    mov w4, w12
    mov w5, w29
    umov w6, v21.s[2]
    mov x7, x28
    .elseif \address == 1
    sub w1, w1, w13
    add x1, x13, w1, sxtw
    .endif
    bl _\target
    ldr x30, [sp, #144]
    ldp q19, q20, [sp, #112]
    ldp x16, x17, [sp, #96]
    ldp x14, x15, [sp, #80]
    ldp x12, x13, [sp, #64]
    ldp x10, x11, [sp, #48]
    ldp x8, x9, [sp, #32]
    ldp x6, x7, [sp, #16]
    ldp x4, x5, [sp], #160
    .if \address == 2
    lsr x12, x0, #32
    ldr w29, [x28, #224]
    add x29, x28, x29
    ldr w1, [x28, #248]
    mov v21.s[1], w1
    .endif
    ret
.endm
transfer native_entry, native_enter, 2
transfer native_store96, Store96bit
transfer native_load96, Load96bit
#ifdef CM5_68060
transfer native_arithmetic, M060_ArithmeticFrame, 0
#endif

.globl _native_exception
_native_exception:
    mov w17, w1
    tbnz w1, #14, 2f
    tbz w1, #13, 1f
    ldr w16, [sp]
1:  ldr w2, [x28, #256]
    cmp w2, #1
    b.eq _native_entry
    ret
2:  ldr w16, [sp, #8]
    ldr w2, [sp]
    str w2, [x28, #1540] // format 4 instruction address
    b 1b
