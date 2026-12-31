; SPDX-License-Identifier: MPL-2.0
; Run a benchmark synchronously in a new DOS shell. Exec signal
; allocations belong to that process, not the long-lived launcher.
        section child,code
        movem.l d2-d3/a2/a6,-(sp)
        moveq   #20,d3
        tst.l   d0
        beq.s   done
        cmpi.l  #255,d0
        bhi.s   done
        lea     args(pc),a2
        subq.l  #1,d0
copy:   move.b  (a0)+,(a2)+
        dbra    d0,copy
        clr.b   (a2)
        move.l  4.w,a6
        lea     dos(pc),a1
        moveq   #37,d0
        jsr     -552(a6)
        tst.l   d0
        beq.s   done
        move.l  d0,a6
        lea     command(pc),a2
        move.l  a2,d1
        moveq   #0,d2
        jsr     -606(a6)               ; SystemTagList
        tst.l   d0
        bmi.s   close
        move.l  d0,d3
close:  move.l  a6,a1
        move.l  4.w,a6
        jsr     -414(a6)
done:   move.l  d3,d0
        movem.l (sp)+,d2-d3/a2/a6
        rts
dos:    dc.b    'dos.library',0
command: dc.b   'Stack 100000',10
args:   ds.b    256
