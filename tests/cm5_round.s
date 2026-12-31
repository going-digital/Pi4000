; 060 guest cross-check for native FPCR rounding and FPSR regressions.
; Preserve caller control state even on failure. FP0 and FP1 are scratch.
        section rounding,code
        movem.l d2-d6,-(sp)
        fmove.l fpcr,d4
        fmove.l fpsr,d5
        fmove.l fpiar,d6
        lea     expected(pc),a0
        moveq   #0,d2
loop:   fmove.l d2,fpcr
        fmove.d half(pc),fp0
        fmove.l fp0,d1
        moveq   #20,d0
        cmp.l   (a0)+,d1
        bne.s   done
        fneg.x  fp0,fp0
        fmove.l fp0,d1
        moveq   #21,d0
        cmp.l   (a0)+,d1
        bne.s   done
        addi.l  #16,d2
        cmpi.l  #64,d2
        bne.s   loop
        moveq   #0,d1
        fmove.l d1,fpcr
        fmove.l d1,fpsr
        fmove.l d1,fp1
        moveq   #1,d1
        fmove.l d1,fp0
        fdiv.x  fp1,fp0
        fmove.l fpsr,d3
        andi.l  #$0f00ffff,d3
        moveq   #22,d0
        cmpi.l  #$02000410,d3
        bne.s   done
        moveq   #0,d0
done:   fmove.l d6,fpiar
        fmove.l d5,fpsr
        fmove.l d4,fpcr
        movem.l (sp)+,d2-d6
        rts
half:   dc.l    $3ff80000,0
expected:
        dc.l    2,-2,1,-1,1,-2,2,-1
