| SPDX-License-Identifier: MIT
.text
.globl _start
_start:
        move.l %a0,-(%sp)
        move.l %d0,-(%sp)
        jsr run
        addq.l #8,%sp
        rts
.globl transfer
transfer:
        tst.l %d0
        beq 2f
1:      move.b (%a1)+,(%a0)+
        subq.l #1,%d0
        bne 1b
2:      moveq #1,%d0
        rts
