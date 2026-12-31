; SPDX-License-Identifier: MPL-2.0
; Host-only DOS loader. The generated table contains offset, size and
; a fixed 32-byte RAM: path for each file, then a zero size sentinel.
        section loader,code
        movem.l d2-d7/a2-a6,-(sp)
        moveq   #20,d7
        move.l  4.w,a6
        move.l  #65548,d0
        moveq   #4,d1
        jsr     -198(a6)                ; AllocMem MEMF_FAST
        tst.l   d0
        beq     done
        move.l  d0,a2
        lea     dos(pc),a1
        moveq   #0,d0
        jsr     -552(a6)
        tst.l   d0
        beq     free
        move.l  d0,a6
        lea     files(pc),a3
next:   move.l  (a3)+,d6               ; offset
        move.l  (a3)+,d5               ; remaining
        beq     ok
        move.l  a3,d1
        lea     32(a3),a3
        move.l  #1006,d2
        jsr     -30(a6)
        tst.l   d0
        beq     close
        move.l  d0,d4
chunk:  move.l  #65536,d3
        cmp.l   d3,d5
        bhs.s   send
        move.l  d5,d3
send:   move.l  #$50424631,(a2)
        move.l  d6,4(a2)
        move.l  d3,8(a2)
        move.l  a2,$dff1fc
        tst.l   (a2)
        bne.s   finish
        move.l  d4,d1
        lea     12(a2),a0
        move.l  a0,d2
        jsr     -48(a6)
        cmp.l   d3,d0
        bne.s   finish
        add.l   d3,d6
        sub.l   d3,d5
        bne.s   chunk
finish: move.l  d4,d1
        jsr     -36(a6)
        tst.l   d0
        beq.s   close
        tst.l   d5
        beq.s   next
        bra.s   close
ok:     moveq   #0,d7
close:  move.l  a6,a1
        move.l  4.w,a6
        jsr     -414(a6)
free:   move.l  a2,a1
        move.l  #65548,d0
        jsr     -210(a6)
done:   move.l  d7,d0
        movem.l (sp)+,d2-d7/a2-a6
        rts
dos:    dc.b    'dos.library',0
        even
files:
        incbin  'table.bin'
