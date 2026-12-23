; SPDX-License-Identifier: MIT
; Verify identity-only TC/TTR readback, mixed FPU execution and FP shadow
; invalidation. Run only with the hybrid kernel in a disposable guest.
        section hybrid,code
        movem.l d2-d7/a2-a6,-(sp)
        move.l  4.w,a6
        lea     probe(pc),a5
        jsr     -30(a6)
        tst.l   d0
        bne.w   done
        ; Seed a value outside binary64 precision before overwriting FP0.
        lea     extra(pc),a0
        fmove.x (a0),fp0
        moveq   #21,d0
        fmovecr #$32,fp0
        fmove.l fp0,d1
        cmpi.l  #1,d1
        bne.w   done
        moveq   #22,d0
        fsin.x  fp0,fp1
        fmove.d fp1,-(sp)
        move.l  (sp)+,d1
        addq.l  #4,sp
        cmpi.l  #$3feaed54,d1
        bne.w   done
        moveq   #23,d0
        fadd.x  fp0,fp0
        fmove.l fp0,d1
        cmpi.l  #2,d1
        bne.w   done
        moveq   #24,d0
        fcmp.x  fp0,fp0
        fseq    d1
        cmpi.b  #$ff,d1
        bne.w   done
        moveq   #25,d0
        moveq   #7,d1
        fmove.l d1,fp1
        frem.x  fp0,fp1         ; 7 - round(7/2)*2 = -1
        fmove.l fpsr,d1
        swap    d1
        cmpi.b  #4,d1
        bne.w   done
        fmove.l fp1,d1
        cmpi.l  #-1,d1
        bne.w   done
        moveq   #26,d0
        moveq   #0,d1
        fsincos.l d1,fp1:fp0
        fmove.l fp0,d1
        tst.l   d1
        bne.w   done
        fmove.l fp1,d1
        cmpi.l  #1,d1
        bne.w   done
        moveq   #27,d0
        moveq   #2,d1
        fmove.l d1,fp0
        fscale.x fp0,fp1
        fmove.l fp1,d1
        cmpi.l  #4,d1
        bne.w   done
        moveq   #28,d0
        moveq   #7,d1
        fmove.l d1,fp1
        fmod.x  fp0,fp1
        fmove.l fp1,d1
        cmpi.l  #1,d1
        bne.w   done
        ; A value one extended ULP above 2 must survive unrelated
        ; arithmetic and remain exact as a late source or destination.
        fmove.x fp7,-(sp)
        lea     extra(pc),a0
        fmove.x (a0),fp7
        fmove.l #1,fp0
        fmove.l #1,fp1
        rept    15
        fadd.x  fp1,fp0
        endr
        fadd.x  fp7,fp1
        moveq   #29,d0
        bsr     check3
        bne     restore
        fmove.l #1,fp1
        fadd.x  fp1,fp0
        fadd.x  fp1,fp7
        fmove.x fp7,fp1
        moveq   #30,d0
        bsr     check3
        bne     restore
        ; A write-only destination must lose its old extended value.
        fmove.l #2,fp0
        rept    3
        fadd.x  fp0,fp0
        endr
        fsqrt.x fp0,fp7
        fmove.l fp7,d1
        moveq   #31,d0
        cmpi.l  #4,d1
        bne     restore
        ; Counted trace, short tails and straight-line quick arithmetic.
        moveq   #32,d0
        moveq   #1,d4
counts: move.l  d4,d3
        fmove.l #1,fp0
        fmove.l #1,fp1
counted:
        fadd.x  fp1,fp0
        subq.l  #1,d3
        bne.s   counted
        tst.l   d3
        bne.w   restore
        fmove.l fp0,d1
        subq.l  #1,d1
        cmp.l   d4,d1
        bne.w   restore
        addq.l  #1,d4
        cmpi.l  #34,d4
        bne.s   counts
        moveq   #33,d0
        moveq   #-16,d2
        rept    16
        fsub.x  fp1,fp0
        addq.l  #1,d2
        endr
        bne.w   restore
        fmove.l fp0,d1
        cmpi.l  #18,d1
        bne.w   restore
        ; Fourth add first needs a bit beyond binary64. Replay must
        ; preserve the FP accumulator and the integer counter together.
        moveq   #34,d0
        lea     near(pc),a0
        fmove.x (a0),fp0
        moveq   #8,d3
boundary:
        fadd.x  fp1,fp0
        subq.l  #1,d3
        bne.s   boundary
        fmove.x fp0,-(sp)
        move.l  (sp)+,d1
        move.l  (sp)+,d2
        move.l  (sp)+,d3
        swap    d1
        cmpi.w  #$4034,d1
        bne.w   restore
        cmpi.l  #$80000000,d2
        bne.w   restore
        cmpi.l  #$1400,d3
        bne.w   restore
        moveq   #0,d0
restore:
        fmove.x (sp)+,fp7
done:   movem.l (sp)+,d2-d7/a2-a6
        rts
check3: fmove.x fp1,-(sp)
        move.l  (sp)+,d1
        move.l  (sp)+,d2
        move.l  (sp)+,d3
        swap    d1
        cmpi.w  #$4000,d1
        bne.s   checked
        cmpi.l  #$c0000000,d2
        bne.s   checked
        cmpi.l  #1,d3
checked:
        rts
probe:  ori.w   #$0700,sr
        movec   tc,d2
        movec   dtt0,d3
        move.l  #$8020,d1
        movec   d1,tc
        movec   tc,d4
        movec   d2,tc
        move.l  #$8000,d1
        movec   d1,dtt0
        movec   dtt0,d5
        movec   d3,dtt0
        moveq   #20,d0
        andi.l  #$8020,d4
        bne.s   finish
        btst    #15,d5
        bne.s   finish
        moveq   #0,d0
finish: rte
near:   dc.l    $40330000,$ffffffff,$ffffe800
extra:  dc.l    $40000000,$80000000,$00000001
