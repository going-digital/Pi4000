; Diagnostic only. Keep the library open during the resident-library
; snapshot and handler test, then release it. Run on a disposable system.
        section open,code
        movem.l d2-d7/a2-a6,-(sp)
        move.l  4.w,a6
        lea     libname(pc),a1
        moveq   #0,d0
        jsr     -552(a6)                ; OpenLibrary
        moveq   #21,d5
        move.l  d0,d7
        beq.s   error
        lea     dos(pc),a1
        moveq   #0,d0
        jsr     -552(a6)
        move.l  d0,d6
        beq.s   close
        move.l  d6,a6
        lea     command(pc),a0
        move.l  a0,d1
        moveq   #0,d2
        moveq   #0,d3
        jsr     -222(a6)                ; Execute
        tst.l   d0
        beq.s   failed
        moveq   #0,d5
failed: move.l  4.w,a6
        move.l  d6,a1
        jsr     -414(a6)
close:  move.l  d7,a1
        jsr     -414(a6)
        move.l  d5,d0
        bra.s   done
error:  moveq   #20,d0
done:   movem.l (sp)+,d2-d7/a2-a6
        rts
dos:    dc.b    'dos.library',0
command: dc.b   'Execute SYS:CPUTrial/WhileOpen',0
libname:
        ifd     OPENMMU
        dc.b    'mmu.library',0
        else
        dc.b    '68060.library',0
        endc
