; Disposable 060 boot only. Install a private copy of the vector table
; while interrupts are masked. No Exec calls until original VBR restored.
        section traps,code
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
        move.l  a0,32*4(a2)
        move.l  a0,61*4(a2)
        move.l  a0,11*4(a2)
        move.l  a0,4*4(a2)
        ifd HYBRID
        moveq   #3,d7          ; FSIN must complete without line F
        else
        moveq   #7,d7
        endif
        movec   a2,vbr
        lea     control(pc),a4
        trap    #0
control:
        lea     packed(pc),a0
        lea     integer(pc),a4
        dc.w    $0148,$0000             ; MOVEP.L
integer:
        lea     floating(pc),a4
        dc.w    $f200,$000e             ; FSIN.X
floating:
        movec   a3,vbr
        move.l  d7,d0
        beq.s   done
        addi.l  #32,d0                  ; missing checks, never DOS success
done:   rte
catch:  move.w  6(sp),d1
        move.l  2(sp),a1
        lea     control(pc),a0
        cmpa.l  a0,a4
        bne.s   isint
        cmpi.w  #$0080,d1
        bne.s   resume
        cmpa.l  a4,a1
        bne.s   resume
        bclr    #0,d7
        bra.s   resume
isint:  lea     integer(pc),a0
        cmpa.l  a0,a4
        bne.s   isfp
        cmpi.w  #$00f4,d1
        bne.s   resume
        addq.l  #4,a1
        cmpa.l  a4,a1
        bne.s   resume
        bclr    #1,d7
        bra.s   resume
isfp:
        ifd HYBRID
        bset    #2,d7
        bra.s   resume
        else
        cmpi.w  #$202c,d1
        bne.s   resume
        cmpa.l  a4,a1
        bne.s   resume
        bclr    #2,d7
        endif
resume: move.l  a4,2(sp)
        rte
packed: dc.b    $12,0,$34,0,$56,0,$78,0
        cnop    0,4
table:  ds.l    256
