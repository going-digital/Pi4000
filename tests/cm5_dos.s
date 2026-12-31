; Pi4000 DH0 regression. Assemble with vasm -Fhunkexe -m68000.
; Build again with -DVERIFY=1 to check after cold boot.
; Use in an empty scratch directory. Run the writer only once.
; 0 = exact match, 20 = failure.
        section check,code
        movem.l d2-d7/a2-a6,-(sp)
        move.l  4.w,a6
        lea     dos(pc),a1
        moveq   #0,d0
        jsr     -552(a6)
        move.l  d0,d7
        beq     error
        move.l  d0,a6
        moveq   #0,d6
        lea     buffer,a2
        move.l  a2,a0
        move.l  #length-1,d4
        move.l  #$89abcdef,d5
fill:   rol.l   #3,d5
        add.l   d4,d5
        move.b  d5,(a0)+
        subq.l  #1,d4
        bpl.s   fill
        ifnd VERIFY
        lea     original(pc),a0
        move.l  a0,d1
        move.l  #1006,d2
        jsr     -30(a6)
        move.l  d0,d6
        beq     fail
        move.l  d6,d1
        move.l  a2,d2
        move.l  #length,d3
        jsr     -48(a6)
        cmp.l   #length,d0
        bne     fail
        ; Patch across a 32 KiB boundary on the same open handle.
        move.l  d6,d1
        move.l  #32761,d2
        moveq   #-1,d3
        jsr     -66(a6)
        cmp.l   #length,d0
        bne     fail
        move.l  d6,d1
        lea     patch(pc),a0
        move.l  a0,d2
        moveq   #19,d3
        jsr     -48(a6)
        cmp.l   #19,d0
        bne     fail
        bsr     close
        endc
        lea     patch(pc),a0
        lea     32761(a2),a1
        moveq   #18,d0
apply:  move.b  (a0)+,(a1)+
        dbra    d0,apply
        lea     original(pc),a0
        bsr     compare
        ifd VERIFY
        lea     moved(pc),a0
        bsr     compare
        endc
        moveq   #0,d5
        bra.s   done
fail:   moveq   #20,d5
        tst.l   d6
        beq.s   done
        move.l  d6,d1
        jsr     -36(a6)
done:   move.l  a6,a1
        move.l  4.w,a6
        jsr     -414(a6)
        move.l  d5,d0
        bra.s   exit
error:  moveq   #20,d0
exit:   movem.l (sp)+,d2-d7/a2-a6
        rts
compare:
        move.l  a0,d1
        move.l  #1005,d2
        jsr     -30(a6)
        move.l  d0,d6
        beq.s   readfail
        move.l  d6,d1
        lea     actual,a3
        move.l  a3,d2
        move.l  #length+1,d3
        jsr     -42(a6)
        cmp.l   #length,d0
        bne.s   readfail
        move.l  a2,a0
        move.l  #length,d4
check:  cmpm.b  (a0)+,(a3)+
        bne.s   readfail
        subq.l  #1,d4
        bne.s   check
close:  move.l  d6,d1
        jsr     -36(a6)
        moveq   #0,d6
        tst.l   d0
        beq.s   readfail
        rts
readfail:
        addq.l  #4,sp
        bra     fail
dos:    dc.b    'dos.library',0
patch:  dc.b    'Pi4000-DOS-verified'
original: dc.b  'source.bin',0
moved:  dc.b    'moved/Long filename 123.bin',0
length  equ     131597
        section data,bss
buffer: ds.b    length+1
actual: ds.b    length+1
