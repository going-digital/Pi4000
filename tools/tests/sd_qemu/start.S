.section .text.boot
.globl _start
_start:
    mrs x0, mpidr_el1
    and x0, x0, #3
    cbz x0, 1f
0:  wfe
    b 0b
1:
#ifdef __AARCH64EB__
    mrs x1, CurrentEL
    lsr x1, x1, #2
    cmp x1, #3
    b.ne 3f
    mrs x0, sctlr_el3
    orr x0, x0, #(1<<25)
    msr sctlr_el3, x0
    b 4f
3:  mrs x0, sctlr_el2
    orr x0, x0, #(1<<25)
    msr sctlr_el2, x0
4:  isb
#endif
    ldr x0, =_stack
    mov sp, x0
    bl main
2:  wfe
    b 2b
