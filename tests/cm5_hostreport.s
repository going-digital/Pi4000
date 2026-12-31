; Read RAM:<key> and publish a framed report to the host-only byte port.
        section report,code
        movem.l d2-d7/a2-a6,-(sp)
        move.l  4.w,a6
        lea     file(pc),a2
        lea     4(a2),a3
        subq.l  #1,d0
        bmi     done
        cmpi.l  #28,d0
        bhi     done
copy:   move.b  (a0)+,d1
        cmpi.b  #32,d1
        bls.s   end
        move.b  d1,(a3)+
        dbra    d0,copy
end:    clr.b   (a3)
        lea     dos(pc),a1
        moveq   #0,d0
        jsr     -552(a6)
        tst.l   d0
        beq     done
        move.l  d0,a6
        move.l  a2,d1
        move.l  #1005,d2
        jsr     -30(a6)
        move.l  d0,d4
        beq     close
        lea     buf(pc),a3
        move.l  d4,d1
        move.l  a3,d2
        move.l  #1024,d3
        jsr     -42(a6)
        move.l  d0,d5
        move.l  d4,d1
        jsr     -36(a6)
        cmpi.l  #1024,d5
        bhs     close
        ; Avoid interleaving reports from two tasks. No DOS calls here.
        move.l  a6,a5
        move.l  4.w,a6
        jsr     -132(a6)
        lea     $dff1fe,a4
        move.b  #2,(a4)
        addq.l  #4,a2
key:    move.b  (a2)+,d0
        beq.s   sep
        ifd HEX
        cmpi.b #'.',d0
        bne.s plain
        moveq #45,d0
plain:
        endc
        move.b  d0,(a4)
        bra.s   key
sep:    move.b  #10,(a4)
        tst.l   d5
        beq.s   eof
        ifd HEX
        lea digits(pc),a1
loop:   moveq #0,d0
        move.b (a3)+,d0
        move.w d0,d1
        lsr.w #4,d1
        andi.w #15,d0
        move.b (a1,d1.w),(a4)
        move.b (a1,d0.w),(a4)
        else
loop:   move.b  (a3)+,(a4)
        endc
        subq.l  #1,d5
        bne.s   loop
eof:    move.b  #3,(a4)
        jsr     -138(a6)
        move.l  a5,a6
close:  move.l  a6,a1
        move.l  4.w,a6
        jsr     -414(a6)
done:   movem.l (sp)+,d2-d7/a2-a6
        moveq   #0,d0
        rts
        ifd HEX
digits: dc.b '0123456789abcdef'
        endc
dos:    dc.b    'dos.library',0
file:   dc.b    'RAM:'
        ds.b    32
buf:    ds.b    1024
