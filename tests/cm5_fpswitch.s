; Compare FP2 immediately and after yielding through dos.library/Delay.
; RC 20 open failed, 21 immediate mismatch, 22 changed after Delay.
        section fpswitch,code
        movem.l d2-d7/a2-a6,-(sp)
        move.l  4.w,a6
        lea     dos(pc),a1
        moveq   #0,d0
        jsr     -552(a6)
        move.l  d0,d6
        beq.s   error
        move.l  d0,a6
        fmove.x fp2,-(sp)
        moveq   #31,d7
again:  move.l  d7,d4
        ifd     CHILD
        addi.l  #123456,d4
        else
        addi.l  #654321,d4
        endc
        fmove.l d4,fp2
        fmove.l fp2,d0
        moveq   #21,d5
        cmp.l   d4,d0
        bne.s   close
        moveq   #1,d1
        jsr     -198(a6)                ; Delay(1)
        fmove.l fp2,d0
        moveq   #22,d5
        cmp.l   d4,d0
        bne.s   close
        dbra    d7,again
        moveq   #0,d5
close:  fmove.x (sp)+,fp2
        move.l  4.w,a6
        move.l  d6,a1
        jsr     -414(a6)
        move.l  d5,d0
        bra.s   done
error:  moveq   #20,d0
done:   movem.l (sp)+,d2-d7/a2-a6
        rts
dos:    dc.b    'dos.library',0
