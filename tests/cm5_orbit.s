; SPDX-License-Identifier: MPL-2.0
; Lab-only Speed replacement. Two fixed grids and one no-escape control.
        section orbit,code
        movem.l d2-d7/a2-a6,-(sp)
        fmovem.x fp2-fp7,-(sp)
        lea     buf(pc),a4
        move.l  $de7ff4,d0
        bsr     hex
        move.b  #10,-1(a4)
        moveq   #0,d6
grid:
        ifd     FULL_PIXEL
        ; 320 x 200 at zoom steps 0 and 20. Compute the binary32 scale
        ; outside the timer, then calculate Y once per row and X per pixel.
        fmove.s #3.2,fp5
        move.l  #320,d5
        fsgldiv.l d5,fp5
        tst.l   d6
        beq     scaled
        fmove.s #1.0,fp0
        rept    20
        fsglmul.s #0.93,fp0
        endr
        fsglmul.x fp0,fp5
scaled: moveq   #3,d5
sample: movem.l d5-d6,-(sp)
        move.l  #320,d5
        moveq   #-100,d2
        moveq   #100,d3
        move.l  #-160,d4
        moveq   #0,d6
        lea     pixels(pc),a0
        move.l  $de7fb0,d0
row:    fmove.x fp5,fp4
        fsglmul.l d2,fp4
        fadd.s  #0.1318,fp4
        move.l  a0,a1
        adda.l  d5,a1
        move.l  d4,a2
        suba.l  a0,a2
pixel:  move.l  a0,d0
        add.l   a2,d0
        fmove.x fp5,fp3
        fsglmul.l d0,fp3
        fsub.s  #0.7436,fp3
        fmove.s d6,fp6
        fmove.s d6,fp0
        clr.l   d0
        else
        lea     axes(pc),a0
        move.w  #63,d2
        moveq   #-63,d0
axis:
        fmove.l d0,fp0
        tst.l   d6
        beq.s   wide
        cmpi.l  #1,d6
        beq.s   close
        fmove.d #-0.125,fp3
        fmove.d #0.25,fp4
        bra.s   store
wide:   fmul.d  #0.015625,fp0
        bra.s   offset
close:  fmul.d  #0.00048828125,fp0
offset: fmove.x fp0,fp3
        fsub.d  #0.75,fp3
        fmove.x fp0,fp4
        fadd.d  #0.125,fp4
store:  fmove.d fp3,(a0)
        fmove.d fp4,512(a0)
        addq.l  #8,a0
        addq.l  #2,d0
        dbra    d2,axis
        moveq   #3,d5
sample:
        moveq   #0,d3
        moveq   #0,d4
        moveq   #0,d2
        lea     axes+512(pc),a2
        move.l  $de7fb0,d0
row:    fmove.d (a2)+,fp4
        lea     axes(pc),a0
pixel:  fmove.d (a0)+,fp3
        moveq   #0,d0
        fmove.s d0,fp6
        fmove.s d0,fp0
        endc
loop:   fmove.x fp0,fp1
        fsglmul.x fp0,fp1
        fmove.x fp6,fp2
        fsglmul.x fp6,fp2
        fmove.x fp1,fp7
        fadd.x  fp2,fp7
        fcmp.s  #4.0,fp7
        fbgt.w  escaped
        fsglmul.x fp6,fp0
        fadd.x  fp0,fp0
        fmove.x fp0,fp6
        fadd.x  fp4,fp6
        fadd.x  fp3,fp1
        fmove.x fp1,fp0
        fsub.x  fp2,fp0
        addq.l  #1,d0
        moveq   #48,d7
        cmp.l   d0,d7
        bne.s   loop
        ifd     FULL_PIXEL
escaped:
        move.b  d0,(a0)+
        cmpa.l  a0,a1
        bne.s   pixel
        addq.l  #1,d2
        cmp.l   d3,d2
        bne     row
        move.l  $de7fb4,d0
        movem.l (sp)+,d5-d6
        ; Reduce the stored iteration counts after ending the PMU window.
        lea     pixels(pc),a0
        move.l  #63999,d7
        moveq   #0,d2
        moveq   #0,d3
        moveq   #0,d4
        moveq   #0,d0
reduce: move.b  (a0)+,d0
        cmpi.b  #48,d0
        beq.s   full
        addq.l  #1,d2
full:   add.l   d0,d3
        rol.l   #5,d4
        eor.l   d0,d4
        dbra    d7,reduce
        else
        bra.s   counted
escaped:
        addq.l  #1,d2
counted:
        add.l   d0,d3
        rol.l   #5,d4
        eor.l   d0,d4
        lea     axes+512(pc),a1
        cmpa.l  a1,a0
        bne     pixel
        lea     axes+1024(pc),a1
        cmpa.l  a1,a2
        bne     row
        move.l  $de7fb4,d0
        endc
        cmp.l   #3,d5
        beq.s   warm
        move.l  d3,d0
        bsr     hex
        move.l  d2,d0
        bsr     hex
        move.l  d4,d0
        bsr     hex
        lea     $de7fc0,a0
        moveq   #8,d7
read:   move.l  (a0)+,d0
        bsr     hex
        dbra    d7,read
        ifd     FULL_PIXEL
        lea     $de7f90,a0
        moveq   #5,d7
more:   move.l  (a0)+,d0
        bsr     hex
        dbra    d7,more
        endc
        move.b  #10,-1(a4)
warm:   dbra    d5,sample
        addq.l  #1,d6
        ifd     FULL_PIXEL
        cmpi.l  #2,d6
        else
        cmpi.l  #3,d6
        endc
        bne     grid
        lea     $dff1fe,a1
        move.b  #2,(a1)
        lea     label(pc),a0
send:   move.b  (a0)+,(a1)
        cmpa.l  a4,a0
        blo.s   send
        move.b  #3,(a1)
        fmovem.x (sp)+,fp2-fp7
        movem.l (sp)+,d2-d7/a2-a6
        moveq   #0,d0
        rts
hex:    lea     digits(pc),a1
        moveq   #7,d1
digit:  rol.l   #4,d0
        move.l  d0,a3
        andi.l  #15,d0
        move.b  (a1,d0.w),(a4)+
        move.l  a3,d0
        dbra    d1,digit
        move.b  #32,(a4)+
        rts
digits: dc.b    '0123456789abcdef'
        even
        ifd     FULL_PIXEL
label:  dc.b    'pixel',10
buf:    ds.b    982
pixels: ds.b    64000
        else
axes:   ds.b    1024
label:  dc.b    'orbit',10
buf:    ds.b    982
        endc
