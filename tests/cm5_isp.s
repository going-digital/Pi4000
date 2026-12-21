; Only run with integer and floating point exception support installed.
; Exercise the software handlers without replacing the OS vectors.
        section isp,code
        movem.l d2-d7/a2-a6,-(sp)
        moveq   #20,d0
        lea     packed(pc),a0
        dc.w    $0148,$0000     ; MOVEP.L 0(a0),d0
        cmpi.l  #$12345678,d0
        bne.s   badint
        fmove.l #1,fp0
        dc.w    $f200,$000e     ; FSIN.X fp0,fp0
        fmove.d fp0,-(sp)
        move.l  (sp)+,d1
        addq.l  #4,sp
        moveq   #21,d0
        cmpi.l  #$3feaed54,d1   ; upper double word of sin(1), reject no-op
        bne.s   done
        moveq   #0,d0
        bra.s   done
badint: moveq   #20,d0
done:   movem.l (sp)+,d2-d7/a2-a6
        rts
packed: dc.b    $12,0,$34,0,$56,0,$78,0
