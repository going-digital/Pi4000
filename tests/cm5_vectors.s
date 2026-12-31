; Disposable full 68060 boot only. No DOS/Exec calls while VBR is private.
; Verify a deferred divide by zero, FSAVE and retry of the waiting FNOP.
        section vectors,code
        movem.l d2-d7/a2-a6,-(sp)
        move.l  4.w,a6
        lea     probe(pc),a5
        jsr     -30(a6)
        movem.l (sp)+,d2-d7/a2-a6
        rts
probe:  ori.w   #$0700,sr
        movec   vbr,a3
        move.l  a3,a0
        lea     table(pc),a2
        move.l  a2,a1
        move.w  #255,d1
copy:   move.l  (a0)+,(a1)+
        dbra    d1,copy
        lea     catch(pc),a0
        move.l  a0,50*4(a2)
        lea     frame(pc),a4
        fmove.l fpcr,d4
        fmove.l fpsr,d5
        fmove.l fpiar,d6
        moveq   #0,d1
        fmove.l d1,fpcr
        ifd     HYBRID
        fmove.x fp7,-(sp)
        lea     extra(pc),a0
        fmove.x (a0),fp7
        endc
        fmove.l d1,fpsr
        fmove.l d1,fp1
        moveq   #7,d2
        fmove.l d2,fp0
        moveq   #20,d0
        moveq   #0,d7
        movec   a2,vbr
        move.l  #$400,d2
        fmove.l d2,fpcr
        ifd     HYBRID
        ; Late exception in a group with an unrelated extended shadow.
        ; The first three additions must commit exactly once.
        rept    3
        fadd.x  fp0,fp0
        endr
        endc
fault:  fdiv.x  fp1,fp0
        moveq   #1,d7
waiting:
        fnop
resume: movec   a3,vbr
        moveq   #0,d1
        fmove.l d1,fpcr
        tst.l   d0
        bne.s   done
        fmove.l fp0,d1
        ifd     HYBRID
        cmpi.l  #56,d1
        else
        cmpi.l  #7,d1
        endc
        beq.s   done
        moveq   #26,d0
done:
        ifd     HYBRID
        tst.l   d0
        bne.w   restore7
        ; (1+2^-16)^3 fits binary64. Its fourth power needs 65
        ; significant bits, triggering enabled extended inexact.
        lea     inexact(pc),a0
        move.l  a0,49*4(a2)
        lea     factor(pc),a0
        fmove.x (a0),fp1
        fmove.l #1,fp0
        moveq   #0,d1
        fmove.l d1,fpsr
        moveq   #27,d0
        moveq   #8,d3
        movec   a2,vbr
        move.l  #$200,d2
        fmove.l d2,fpcr
multiply:
        fmul.x  fp1,fp0
        subq.l  #1,d3
        bne.s   multiply
        fnop
after:
        movec   a3,vbr
        moveq   #0,d1
        fmove.l d1,fpcr
restore7:
        fmove.x (sp)+,fp7
        endc
        fmove.l d6,fpiar
        fmove.l d5,fpsr
        fmove.l d4,fpcr
        rte
catch:  fsave   (a4)
        moveq   #21,d0
        cmpi.w  #$00c8,6(sp)
        bne.s   skip
        moveq   #22,d0
        lea     waiting(pc),a1
        cmpa.l  2(sp),a1
        bne.s   skip
        tst.l   d7
        beq.s   skip
        moveq   #23,d0
        cmpi.w  #$e002,2(a4)
        bne.s   skip
        moveq   #24,d0
        fmove.l fpiar,d1
        lea     fault(pc),a1
        cmpa.l  d1,a1
        bne.s   skip
        moveq   #25,d0
        fmove.l fpsr,d1
        andi.l  #$ffff,d1
        cmpi.l  #$0410,d1
        bne.s   skip
        moveq   #0,d0
        rte
skip:   lea     resume(pc),a1
        move.l  a1,2(sp)
        rte
        ifd     HYBRID
inexact:
        fsave   (a4)
        moveq   #28,d0
        cmpi.w  #$00c4,6(sp)
        bne.s   leave
        cmpi.w  #$e001,2(a4)
        bne.s   leave
        moveq   #29,d0
        lea     multiply(pc),a1
        cmpa.l  2(sp),a1
        bne.s   leave
        fmove.l fpiar,d1
        cmpa.l  d1,a1
        bne.s   leave
        moveq   #30,d0
        cmpi.l  #4,d3
        bne.s   leave
        fmove.l fpsr,d1
        andi.l  #$ffff,d1
        cmpi.l  #$0208,d1
        bne.s   leave
        moveq   #0,d0
leave:  lea     after(pc),a1
        move.l  a1,2(sp)
        rte
factor: dc.l    $3fff0000,$80008000,0
        endc
        cnop    0,4
        ifd     HYBRID
extra:  dc.l    $40000000,$80000000,$00000001
        endc
frame:  ds.l    3
table:  ds.l    256
