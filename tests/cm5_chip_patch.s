; Standalone AmigaDOS JIT regression. Run on Pi4000 with caches enabled.
; vasm syntax, Amiga hunk executable. Require a Chip RAM code hunk.
; Return 0 on success, 20 on stale code.
        section patchtest,code_c
        moveq   #1,d1
again:
        move.w  d1,operand+2.l
        nop
        nop
operand:
        move.w  #0,d0
        cmp.w   d1,d0
        bne.s   stale
        addq.w  #1,d1
        cmpi.w  #128,d1
        bne.s   again
        moveq   #0,d0
        rts
stale:
        moveq   #20,d0
        rts
