// SPDX-License-Identifier: MIT
.section .boot,"ax"
.global _start
_start:
    msr daifset, #15
    mrs x1, mpidr_el1
    tst x1, #0xffff
    b.ne park
    mrs x1, CurrentEL
    cmp x1, #8
    b.ne park
    // Check the firmware load address before using absolute data.
    adr x1, _start
    ldr x2, =_start
    cmp x1,x2
    b.ne park
    mov x1, #0x8000000
    mov sp,x1
    msr cptr_el2,xzr
    isb
    ldr x1, =__bss_start
    ldr x2, =__bss_end
1:  cmp x1,x2
    b.hs 2f
    stp xzr,xzr,[x1],#16
    b 1b
2:  bl stock_boot
park:
    wfe
    b park
