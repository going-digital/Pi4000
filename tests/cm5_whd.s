; SPDX-License-Identifier: MPL-2.0
; WHDLoad v10 slave. Save a computed result through the resident loader
; so a premature return to the shell cannot pass the test.
        section slave,code
base:   moveq #-1,d0
        rts
        dc.b 'WHDLOADS'
        dc.w 10,2
        dc.l $80000,0
        dc.w start-base,0,0,0
        dc.l 0
        dc.w title-base,owner-base,info-base
title:  dc.b 'CPU trial',0
owner:  dc.b 'Pi4000',0
info:   dc.b 'WHDLoad regression',0
file:   dc.b 'whdresult',0
        even
start:  move.l a0,a2
        moveq #0,d0
        move.l #4095,d1
sum:    add.l d1,d0
        dbra d1,sum
        move.l d0,$4000.w
        lea $4000.w,a1
        lea file(pc),a0
        moveq #4,d0
        jsr 12(a2)
        move.l #-1,-(sp)
        jmp 4(a2)
