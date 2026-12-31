; Disposable full 68060 boot only. Exercise MMULib's PCR transition and
; Exec's FSAVE independently of OS handlers and task-switch timing.
        section dfptest,code
        movem.l d2-d7/a2-a6,-(sp)
        move.l  4.w,a6
        lea     probe(pc),a5
        jsr     -30(a6)
        movem.l (sp)+,d2-d7/a2-a6
        rts
probe:  ori.w   #$0700,sr
        movec   pcr,d6
        moveq   #20,d0
        btst    #1,d6
        bne     done
        movec   vbr,a3
        move.l  a3,a0
        lea     table(pc),a2
        move.l  a2,a1
        move.w  #255,d1
copy:   move.l  (a0)+,(a1)+
        dbra    d1,copy
        lea     catch(pc),a0
        move.l  a0,11*4(a2)
        lea     buffer(pc),a4
        lea     12(a4),a5
        moveq   #21,d0
        move.l  d6,d1
        bset    #1,d1
        movec   a2,vbr
        fnop
        movec   d1,pcr
fault:  fsave   -(a5)
resume: movec   d6,pcr
        movec   a3,vbr
done:   rte
catch:  moveq   #22,d0
        lea     resume(pc),a0
        cmpi.w  #$402c,6(sp)
        bne.s   exit
        moveq   #23,d0
        lea     fault(pc),a1
        cmpa.l  12(sp),a1
        bne.s   exit
        moveq   #24,d0
        lea     12(a4),a1
        cmpa.l  a5,a1
        bne.s   exit
        ; RC 32 + mask (1 saved PC, 2 EA). Always resume at PCR restore.
        moveq   #0,d0
        cmpa.l  2(sp),a0
        beq.s   ea
        bset    #0,d0
ea:     cmpa.l  8(sp),a4
        beq.s   status
        bset    #1,d0
status: tst.l   d0
        beq.s   exit
        addi.l  #32,d0
exit:   move.l  a0,2(sp)
        rte
        cnop    0,4
buffer: ds.l    3
table:  ds.l    256
