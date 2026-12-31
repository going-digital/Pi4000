; SPDX-License-Identifier: MIT
; Observe injected events through keyboard.device and real guest I/O.
        section remote,code
        movem.l d2-d7/a2-a6,-(sp)
        move.l  4.w,a6
        moveq   #20,d7
        lea     dos(pc),a1
        moveq   #0,d0
        jsr     -552(a6)
        tst.l   d0
        beq     exit
        move.l  d0,a5
        jsr     -666(a6)       ; CreateMsgPort
        tst.l   d0
        beq     closedos
        move.l  d0,a4
        move.l  a4,a0
        moveq   #48,d0
        jsr     -654(a6)       ; CreateIORequest
        tst.l   d0
        beq     delport
        move.l  d0,a3
        move.l  a3,a1
        lea     keyboard(pc),a0
        moveq   #0,d0
        moveq   #0,d1
        jsr     -444(a6)
        tst.l   d0
        bne     delio
        move.w  $dff00a,d4
        lea     sequence(pc),a2
        moveq   #21,d7
        move.w  #1000,d6
loop:
        move.l  a5,a6
        moveq   #1,d1
        jsr     -198(a6)       ; Delay
        move.l  4.w,a6
        move.w  #10,28(a3)     ; KBD_READMATRIX
        move.l  #16,36(a3)
        lea     matrix(pc),a0
        move.l  a0,40(a3)
        move.l  a3,a1
        jsr     -456(a6)
        tst.l   d0
        bne     closekbd
        move.w  $dff00c,d0
        cmp.w   (a2),d0
        bne.s   retry
        move.b  $bfe001,d0
        andi.b  #$c0,d0
        cmp.b   2(a2),d0
        bne.s   retry
        move.b  matrix+12(pc),d0
        andi.b  #1,d0          ; left shift, raw $60
        ; POTGOR right mouse button is active low. Pack with Shift.
        move.w  $dff016,d1
        btst    #10,d1
        bne.s   checkkeys
        ori.b   #2,d0
checkkeys:
        cmp.b   3(a2),d0
        bne.s   retry
        move.w  $dff00a,d0
        cmpi.l  #22,d7
        bne.s   same
        ; Check both counters modulo 256. The configured sensitivity
        ; may scale the forward movement, but X must be larger than Y.
        move.w  d0,d1
        sub.b   d4,d0
        lsr.w   #8,d1
        move.w  d4,d2
        lsr.w   #8,d2
        sub.b   d2,d1
        ble.s   retry
        cmp.b   d1,d0
        ble.s   retry
        bra.s   advance
same:
        cmp.w   d4,d0
        bne.s   retry
advance:
        addq.l  #4,a2
        addq.l  #1,d7
        cmpi.l  #27,d7
        beq.s   success
retry:
        dbra    d6,loop
        bra.s   closekbd
success:
        moveq   #0,d7
closekbd:
        move.l  a3,a1
        jsr     -450(a6)
delio:
        move.l  a3,a0
        jsr     -660(a6)
delport:
        move.l  a4,a0
        jsr     -672(a6)
closedos:
        move.l  a5,a1
        jsr     -414(a6)
exit:
        move.l  d7,d0
        movem.l (sp)+,d2-d7/a2-a6
        rts
sequence:
        ; JOY1DAT, CIA bits 7:6, right mouse and Shift. Exercise
        ; either fire bit independently, then require release.
        dc.w    0,$c000,3,$8001,$300,$4002,$100,$c000,1,$c000,0,$c000
matrix: ds.b    16
dos:    dc.b    'dos.library',0
keyboard: dc.b   'keyboard.device',0
