; Shared 040/060 AmigaDOS probe. Match the native test inputs and digest.
; Hash ADDI/SUBI results and XNZVC, plus the mixed and memory sequences.
        section core,code
        movem.l d2-d7/a2-a6,-(sp)
        subq.l  #4,sp
        move.l  sp,a0
        move.l  #$610040,d2
        moveq   #0,d5
        move.w  #16383,d7
again:  mulu.l  #1664525,d2
        addi.l  #1013904223,d2
        move.l  d2,d0
        addi.l  #$12345678,d0
        bsr.s   record
        move.l  d2,d0
        subi.l  #$12345678,d0
        bsr.s   record
        move.l  d2,d0
        move.w  #31,ccr
        swap    d0
        not.l   d0
        eori.l  #$aabbccdd,d0
        bsr.s   record
        move.l  d2,d0
        move.w  #31,ccr
        move.l  d0,(a0)
        move.l  (a0),d1
        move.l  d1,d0
        bsr.s   record
        dbra    d7,again
        moveq   #20,d0
        cmpi.l  #$e5149ba3,d5
        bne.s   done
        moveq   #0,d0
done:   addq.l  #4,sp
        movem.l (sp)+,d2-d7/a2-a6
        rts
record: move.w  ccr,d3
        andi.l  #31,d3
        rol.l   #5,d5
        eor.l   d0,d5
        eor.l   d3,d5
        rts
