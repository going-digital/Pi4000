// SPDX-License-Identifier: MPL-2.0
// x0 = state, x1 = operation, w2 = repetitions, x3 = results
.text
.p2align 4
.globl _run
_run:
    stp x19, x30, [sp, #-32]!
    stp d8, d9, [sp, #16]
    mov v20.d[1], x0
    ldp w19, w14, [x3]
    mov v19.h[5], w14
    mov w12, #0
    mov w13, #0
    fmov d8, xzr
    fmov d9, #1.0
1:  blr x1
    subs w2, w2, #1
    b.ne 1b
    str w19, [x3]
    stp w12, w13, [x3, #8]
    str d8, [x3, #16]
    ldp d8, d9, [sp, #16]
    ldp x19, x30, [sp], #32
    ret
