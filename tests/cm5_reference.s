; SPDX-License-Identifier: MPL-2.0
; Reference060 >RAM:result.txt on a configured full 68060 with FPU/MMU.
; RAW uses the same supervisor body in the Mac test machine.
        section reference,code
        ifd RAW
        dc.l probe-base,results-base,finish-base,limit-base
base    equ *-16
        else
        movem.l d2-d7/a2-a6,-(sp)
        move.l 4.w,a6
        move.w 296(a6),d0
        andi.w #$c0,d0
        cmpi.w #$c0,d0
        bne error
        lea probe(pc),a5
        jsr -30(a6)
        tst.l d0
        bne error
        lea results(pc),a2
        lea output(pc),a0
        lea digits(pc),a1
        moveq #(limit-results)/4-1,d4
row:    move.l (a2)+,d0
        moveq #7,d2
digit:  rol.l #4,d0
        moveq #15,d1
        and.l d0,d1
        move.b (a1,d1.w),(a0)+
        dbra d2,digit
        move.b #10,(a0)+
        dbra d4,row
        lea dos(pc),a1
        moveq #0,d0
        jsr -552(a6)
        move.l d0,d5
        beq error
        move.l d5,a6
        jsr -60(a6)
        move.l d0,d1
        lea report(pc),a0
        move.l a0,d2
        move.l #endmsg-report,d3
        jsr -48(a6)
        move.l d0,d4
        move.l 4.w,a6
        move.l d5,a1
        jsr -414(a6)
        cmp.l #endmsg-report,d4
        bne error
        moveq #0,d0
        bra done
error:  moveq #20,d0
done:   movem.l (sp)+,d2-d7/a2-a6
        rts
digits: dc.b '0123456789ABCDEF'
dos:    dc.b 'dos.library',0
        even
        endc
        ifd FAULT060
        include "tests/cm5_fault060.i"
        else
probe:  ori.w #$0700,sr
        lea results(pc),a2
        movec pcr,d0
        move.l d0,(a2)+
        btst #1,d0
        bne failed
        movec cacr,d0
        move.l d0,(a2)+
        movec tc,d0
        move.l d0,(a2)+
        movec dfc,d2
        moveq #5,d0
        movec d0,dfc
        move.l a2,a0
        plpar (a0)
        movec d2,dfc
        move.l a0,d0
        move.l a2,d1
        eor.l d1,d0
        andi.l #$fff,d0
        move.l d0,(a2)+
        move.l #$7fffffff,d0
        addq.l #1,d0
        move.w ccr,d1
        move.l d0,(a2)+
        andi.l #31,d1
        move.l d1,(a2)+
        move.l #$813579bd,d0
        bfextu d0{29:8},d1
        move.l d1,(a2)+
        moveq #-7,d0
        muls.l #13,d0
        move.l d0,(a2)+
        fmovem.l fpcr/fpsr/fpiar,-(sp)
        fmovem.x fp0-fp1,-(sp)
        fmove.l #0,fpcr
        fmove.l #0,fpsr
        fmove.l #1,fp0
        fdiv.l #3,fp0
        fmove.l fpsr,d0
        move.l d0,(a2)+
        fmove.x fp0,(a2)
        clr.w 2(a2)
        lea 12(a2),a2
        fmove.l #1,fp1
        fdiv.l #2,fp1
        fadd.x fp1,fp1
        fadd.x fp0,fp1
        fint.x fp1,fp0
        fmove.l fp0,d0
        move.l d0,(a2)+
        fsave (a2)
        frestore (a2)
        addq.l #4,a2
        movec vbr,a3
        move.l a3,a0
        lea vectors(pc),a1
        move.w #255,d1
copy:   move.l (a0)+,(a1)+
        dbra d1,copy
        lea vectors(pc),a1
        lea caught(pc),a0
        move.l a0,128(a1)
        move.l a0,244(a1)
        move.l a0,44(a1)
        move.l a0,16(a1)
        movec a1,vbr
        lea aftertrap(pc),a4
        trap #0
aftertrap:
        lea results+64(pc),a2
        lea results(pc),a0
        lea afterint(pc),a4
        dc.w $0148,0
afterint:
        lea results+72(pc),a2
        lea afterfp(pc),a4
        dc.w $f200,$000e
afterfp:
        movec a3,vbr
        fmovem.x (sp)+,fp0-fp1
        fmovem.l (sp)+,fpcr/fpsr/fpiar
        moveq #0,d0
finish: rte
failed: moveq #20,d0
        rte
caught: moveq #0,d0
        move.w 6(sp),d0
        move.l d0,(a2)+
        move.l 2(sp),d0
        sub.l a4,d0
        move.l d0,(a2)+
        move.l a4,2(sp)
        rte
        endc
        cnop 0,4
results: ds.l 20
limit:
vectors: ds.l 256
        ifnd RAW
        ifd FAULT060
report: dc.b 'Fault060/1',10
        else
report: dc.b 'Reference060/1',10
        endc
output: ds.b 9*(limit-results)/4
endmsg:
        even
        endc
