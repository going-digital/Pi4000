; SPDX-License-Identifier: MPL-2.0
; Run the installed selector against all 256 low bytes of a private AttnFlags.
; Compare pointers relative to selector, never dereference the label addresses.
        section selector_test,code
        movem.l d2-d3/a2,-(sp)
        lea     selector(pc),a2
        moveq   #0,d2
next:   lea     mock(pc),a0
        move.b  d2,297(a0)
        jsr     (a2)
        suba.l  a2,a0
        move.l  d2,d3
        andi.w  #$c0,d3
        cmpi.w  #$c0,d3
        beq.s   integrated
        move.l  #$754-$f5e,d1
        btst    #5,d2
        bne.s   compare
        move.l  #$74e-$f5e,d1
        btst    #4,d2
        bne.s   compare
        move.l  #$5f4-$f5e,d1
        btst    #6,d2
        beq.s   compare
integrated:
        move.l  #$7bc-$f5e,d1
compare:
        moveq   #20,d0
        cmpa.l  d1,a0
        bne.s   done
        addq.b  #1,d2
        bne.s   next
        moveq   #0,d0
done:   movem.l (sp)+,d2-d3/a2
        rts
selector:
        incbin  "selector.bin"
        rts
mock:   ds.b    298
