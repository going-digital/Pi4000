; Mac workload probes. Return 20 on any failure.
        section workload,code
        ifd     FETCH
        cmpi.b  #'Q',(a0)
        bne.s   fetch
        move.b  #5,$dff1fe
        rts
fetch:
        endc
        movem.l d2-d7/a2-a6,-(sp)
        moveq   #20,d7
        move.l  4.w,a6
        lea     dos(pc),a1
        moveq   #0,d0
        jsr     -552(a6)
        tst.l   d0
        beq     done
        move.l  d0,a5
        ifd     FETCH
        move.l  a5,a6
        lea     name(pc),a0
        move.l  a0,d1
        move.l  #1006,d2
        jsr     -30(a6)
        move.l  d0,d4
        beq     close
        move.l  d4,d1
        move.l  #$40000004,d2
        move.l  $40000000,d3
        move.l  d3,d5
        jsr     -48(a6)
        cmp.l   d5,d0
        bne.s   finish
        moveq   #0,d7
finish: move.l  d4,d1
        jsr     -36(a6)
        else
        ifd     STRESS
        moveq   #7,d5                   ; four alignments in each bank
bank:   move.l  4.w,a6
        moveq   #20,d7
        move.l  #65540,d0
        moveq   #2,d1                   ; MEMF_CHIP
        btst    #2,d5
        beq.s   alloc
        moveq   #4,d1                   ; MEMF_FAST
alloc:
        else
        move.l  #65536,d0
        moveq   #4,d1
        endc
        jsr     -198(a6)                ; AllocMem
        tst.l   d0
        beq     close
        move.l  d0,a2
        ifd     STRESS
        move.l  a2,a3
        moveq   #3,d4
        and.l   d5,d4
        adda.l  d4,a2
        endc
        moveq   #3,d6
pass:   move.l  a2,a0
        move.w  #16383,d2
fill:   move.l  a0,d3
        eor.l   d6,d3
        move.l  d3,(a0)+
        dbra    d2,fill
        move.l  a5,a6
        moveq   #2,d1
        jsr     -198(a6)                ; Delay
        move.l  a2,a0
        move.w  #16383,d2
verify: move.l  a0,d3
        eor.l   d6,d3
        cmp.l   (a0)+,d3
        bne.s   free
        dbra    d2,verify
        dbra    d6,pass
        moveq   #0,d7
free:   move.l  4.w,a6
        ifd     STRESS
        move.l  a3,a1
        move.l  #65540,d0
        jsr     -210(a6)
        tst.l   d7
        bne.s   close
        dbra    d5,bank
        else
        move.l  a2,a1
        move.l  #65536,d0
        jsr     -210(a6)
        endc
        endc
close:  move.l  4.w,a6
        move.l  a5,a1
        jsr     -414(a6)
done:   move.l  d7,d0
        movem.l (sp)+,d2-d7/a2-a6
        rts
dos:    dc.b    'dos.library',0
        ifd RENDER
name:   dc.b    'RAM:Renderer',0
        else
name:   dc.b    'RAM:doom1.wad',0
        endc
