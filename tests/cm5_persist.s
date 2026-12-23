; SPDX-License-Identifier: MIT
; Exercise the warm path with Fast RAM data and code. The same sequence
; must work cold, after replacing a cached opcode, and after restoring it.
        section code,code
start:
        movem.l d2-d7/a2-a6,-(sp)
        moveq   #63,d7
again:
        lea     values(pc),a0
        moveq   #-1,d2
        addq.l  #1,d2
        move.l  (a0)+,d3
        bne.s   fail
        bcs.s   fail
        bvs.s   fail
        addx.l  d2,d2
        cmpi.l  #1,d2
        bne.s   fail
        move.l  (a0)+,d4
        bpl.s   fail
        move.l  (a0),d5
        ble.s   fail
        lea     values+8(pc),a1
        cmpa.l  a1,a0
        bne.s   fail
        add.l   d4,d5
        bcc.s   fail
        bne.s   fail
        moveq   #1,d6
        btst    #1,d7
        beq.s   patch
        moveq   #2,d6
patch:
        move.b  d6,changed+1
        bra.s   enter
fail:
        moveq   #20,d0
        bra.s   done
enter:
        moveq   #3,d1
changed:
        moveq   #1,d0
        add.l   d1,d0
        subq.l  #3,d0
        cmp.l   d6,d0
        bne.s   fail
        dbra    d7,again
        moveq   #0,d0
done:
        movem.l (sp)+,d2-d7/a2-a6
        rts
        cnop    0,4
values: dc.l    0,$fffffffd,3
