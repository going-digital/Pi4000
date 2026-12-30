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
        move.b  #10,-1(a4)
warm:   dbra    d5,sample
        addq.l  #1,d6
        cmpi.l  #3,d6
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
axes:   ds.b    1024
label:  dc.b    'orbit',10
buf:    ds.b    982
