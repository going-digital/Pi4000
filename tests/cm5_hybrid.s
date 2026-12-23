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
        moveq   #0,d0
done:   movem.l (sp)+,d2-d7/a2-a6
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
extra:  dc.l    $40000000,$80000000,$00000001
