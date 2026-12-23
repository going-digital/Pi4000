; SPDX-License-Identifier: MIT
; Mac and CM5 benchmark fixture. A short repeating Paula channel 0 sample
; makes a broken or silent capture distinguishable from an idle CLI.
        section tone,code_c
        movem.l d2-d7/a2-a6,-(sp)
        move.l  4.w,a6
        lea     dos(pc),a1
        moveq   #0,d0
        jsr     -552(a6)
        tst.l   d0
        beq.s   done
        move.l  d0,a6
        lea     $dff000,a5
        move.w  #1,$96(a5)
        lea     sample(pc),a0
        move.l  a0,$a0(a5)
        move.w  #8,$a4(a5)
        move.w  #504,$a6(a5)
        move.w  #16,$a8(a5)
        move.w  #$8201,$96(a5)
        lea     msg(pc),a0
loop:   move.b  (a0)+,d0
        beq.s   wait
        move.b  d0,$1fe(a5)
        bra.s   loop
wait:   move.l  #200,d1
        jsr     -198(a6)
        move.w  #1,$96(a5)
        clr.w   $a8(a5)
        move.l  a6,a1
        move.l  4.w,a6
        jsr     -414(a6)
done:   movem.l (sp)+,d2-d7/a2-a6
        moveq   #0,d0
        rts
dos:    dc.b    'dos.library',0
msg:    dc.b    2,'tone',10,'active',10,3,0
        even
sample: dc.b    0,24,45,59,64,59,45,24,0,-24,-45,-59,-64,-59,-45,-24
