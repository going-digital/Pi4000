; SPDX-License-Identifier: MPL-2.0
; Meter key for host reports. Assemble with -DBOARD=1 for DOS stdout.
        section meter,code
        movem.l d2-d7/a2-a6,-(sp)
        move.l  4.w,a6
        ifd BOARD
        jsr     -132(a6)
        lea     buffer(pc),a4
        else
        move.l  a0,a2
        move.l  d0,d7
        subq.l  #1,d7
        cmpi.l  #27,d7
        bhi     bad
        jsr     -132(a6)
        lea     $dff1fe,a4
        move.b  #2,(a4)
key:    move.b  (a2)+,d0
        cmpi.b  #32,d0
        bls.s   start
        move.b  d0,(a4)
        dbra    d7,key
start:  move.b  #10,(a4)
        endc
        lea     flags(pc),a2
        moveq   #3,d7
memory: move.l  (a2)+,d1
        jsr     -216(a6)              ; AvailMem
        bsr     hex
        dbra    d7,memory
        lea     lists(pc),a2
        moveq   #5,d7
next:   moveq   #0,d0
        moveq   #0,d4
        move.w  (a2)+,d1
        move.l  (a6,d1.w),a3
node:   tst.l   (a3)                  ; tail sentinel
        beq.s   emit
        addq.l  #1,d0
        cmpi.l  #4096,d0
        bhi     corrupt
        cmpi.w  #4,d7                ; library/device lib_OpenCnt
        blo.s   skip
        moveq   #0,d1
        move.w  32(a3),d1
        add.l   d1,d4
skip:   move.l  (a3),a3
        bra.s   node
emit:   bsr     hex
        cmpi.w  #4,d7
        blo.s   cont
        move.l  d4,d0
        bsr     hex
cont:   dbra    d7,next
        move.l  276(a6),a0             ; ThisTask
        move.l  18(a0),d0              ; tc_SigAlloc
        bsr     hex
        move.l  378(a6),a3
lib:    tst.l   (a3)
        beq.s   finish
        ifd BOARD
        lea     buffer+8100(pc),a0
        cmpa.l  a0,a4
        bhi     corrupt
        endc
        move.l  10(a3),a0
        moveq   #63,d3
name:   move.b  (a0)+,d0
        beq.s   count
        move.b  d0,(a4)
        ifd BOARD
        addq.l  #1,a4
        endc
        dbra    d3,name
count:  move.b  #'=',(a4)
        ifd BOARD
        addq.l  #1,a4
        endc
        moveq   #0,d0
        move.w  32(a3),d0
        bsr     hex
        move.l  (a3),a3
        bra.s   lib
finish:
        ifd BOARD
        jsr     -138(a6)               ; Permit before DOS calls
        lea     dosname(pc),a1
        moveq   #0,d0
        jsr     -552(a6)
        tst.l   d0
        beq     bad
        move.l  d0,a6
        jsr     -60(a6)                ; Output
        move.l  d0,d1
        lea     buffer(pc),a0
        move.l  a0,d2
        move.l  a4,d3
        sub.l   d2,d3
        jsr     -48(a6)                ; Write
        move.l  d0,d4
        move.l  a6,a1
        move.l  4.w,a6
        jsr     -414(a6)
        cmp.l   d3,d4
        bne     bad
        else
        move.b  #3,(a4)
        jsr     -138(a6)
        endc
        moveq   #0,d0
exit:   movem.l (sp)+,d2-d7/a2-a6
        rts
corrupt:
        jsr     -138(a6)
bad:    moveq   #20,d0
        bra.s   exit
hex:    lea     digits(pc),a1
        moveq   #7,d2
loop:   rol.l   #4,d0
        moveq   #15,d1
        and.l   d0,d1
        move.b  (a1,d1.w),(a4)
        ifd BOARD
        addq.l  #1,a4
        endc
        dbra    d2,loop
        move.b  #32,(a4)
        ifd BOARD
        addq.l  #1,a4
        endc
        rts
flags:  dc.l    2,$20002,4,$20004
lists:  dc.w    378,350,336,392,406,420
digits: dc.b    '0123456789abcdef'
        ifd BOARD
dosname: dc.b   'dos.library',0
        even
buffer: ds.b    8192
        endc
