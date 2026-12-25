; SPDX-License-Identifier: MPL-2.0
; Measure identical user-mode loops on 040 and 060 with timer.device or the WP144 counter.
; Each line is hex: timer Hz, integer ticks, branch ticks, FP ticks, mixed ticks, register ticks.
        ; WP151 repeats 100,000 exact additions with FP7 clear, extended,
        ; then clear again. Initialise all unused registers for the controls.
        ifd     FP_REGISTERS
fpclear macro
        fmove.l #0,fp2
        fmove.l #0,fp3
        fmove.l #0,fp4
        fmove.l #0,fp5
        fmove.l #0,fp6
        fmove.l #0,fp7
        endm
fpbench macro
        move.l  #100000/\1,d3
        fmove.l #0,fp0
        fmove.l #1,fp1
loop\@:
        rept    \1
        fadd.x  fp1,fp0
        endr
        subq.l  #1,d3
        bne.s   loop\@
        fmove.l fp0,d4
        cmp.l   #100000,d4
        bne     fpfailed
        bsr     elapsed
        endm
        endc
        section speed,code
        ifd     HOST_SPEED
header: dc.l    done-header,buf-header,bad-header
        else
        movem.l d2-d7/a2-a6,-(sp)
        move.l  4.w,a6
        lea     350(a6),a0
        lea     timer(pc),a1
        jsr     -276(a6)               ; Exec FindName, resident timer.device
        tst.l   d0
        beq     bad
        move.l  d0,a6
        endc
        lea     buf(pc),a4
        moveq   #2,d7
repeat: bsr     clock
        bsr     hex
        move.l  d6,d5
        ifd     FP_REGISTERS
        fmove.x fp2,-(sp)
        fmove.x fp3,-(sp)
        fmove.x fp4,-(sp)
        fmove.x fp5,-(sp)
        fmove.x fp6,-(sp)
        fmove.x fp7,-(sp)
        fpclear
        fpbench 1
        lea     extra(pc),a0
        fmove.x (a0),fp7
        fpbench 1
        fpbench 16
        fpclear
        fpbench 1
        fpbench 16
        moveq   #0,d0
        bra.s   fprestore
fpfailed:
        moveq   #20,d0
fprestore:
        fmove.x (sp)+,fp7
        fmove.x (sp)+,fp6
        fmove.x (sp)+,fp5
        fmove.x (sp)+,fp4
        fmove.x (sp)+,fp3
        fmove.x (sp)+,fp2
        tst.l   d0
        bne     bad
        else
        move.l  #200000,d3
        moveq   #0,d4
integer:
        addq.l  #3,d4
        rol.l   #8,d4
        ror.l   #8,d4
        subq.l  #1,d3
        bne.s   integer
        cmp.l   #600000,d4
        bne     bad
        bsr     elapsed
        move.l  #200000,d3
        moveq   #0,d4
branch: btst    #0,d3
        beq.s   evenpath
        addq.l  #1,d4
        bra.s   next
evenpath:
        addq.l  #2,d4
next:   subq.l  #1,d3
        bne.s   branch
        cmp.l   #300000,d4
        bne     bad
        bsr     elapsed
        move.l  #100000,d3
        fmove.l #0,fp0
        fmove.l #1,fp1
fploop:     fadd.x  fp1,fp0
        subq.l  #1,d3
        bne.s   fploop
        fmove.l fp0,d4
        cmp.l   #100000,d4
        bne     bad
        bsr     elapsed
        ; 512 straight-line instructions with loads and stores.
        move.l  #999,d3
        moveq   #0,d4
        lea     scratch(pc),a2
mixed:
        rept    128
        addq.l  #1,d4
        move.l  d4,(a2)
        move.l  (a2),d4
        addq.l  #1,d4
        endr
        dbra    d3,mixed
        cmp.l   #256000,d4
        bne     bad
        bsr     elapsed
        move.l  #100000,d3
        moveq   #0,d4
regs:   rept    8
        addq.l  #1,d4
        endr
        subq.l  #1,d3
        bne.s   regs
        cmp.l   #800000,d4
        bne     bad
        bsr     elapsed
        endc
        move.b  #10,-1(a4)
        dbra    d7,repeat
        ifd     HOST_SPEED
done:   bra.s   done
        endc
        ifd     P4LAB
        lea     $dff1fe,a1
        move.b  #2,(a1)
        lea     label(pc),a0
prefix: move.b  (a0)+,d0
        beq.s   data
        move.b  d0,(a1)
        bra.s   prefix
data:   lea     buf(pc),a0
send:   move.b  (a0)+,(a1)
        cmpa.l  a4,a0
        blo.s   send
        move.b  #3,(a1)
        endc
        move.l  4.w,a6
        lea     dos(pc),a1
        moveq   #0,d0
        jsr     -552(a6)
        tst.l   d0
        beq.s   bad
        move.l  d0,a6
        jsr     -60(a6)
        move.l  d0,d1
        lea     buf(pc),a0
        move.l  a0,d2
        move.l  a4,d3
        sub.l   d2,d3
        jsr     -48(a6)
        move.l  d0,d4
        move.l  a6,a1
        move.l  4.w,a6
        jsr     -414(a6)
        cmp.l   d3,d4
        bne.s   bad
        moveq   #0,d0
exit:   movem.l (sp)+,d2-d7/a2-a6
        rts
bad:    moveq   #20,d0
        bra.s   exit
clock:
        ifd     ARM_CLOCK
        ; WP144 read-only lab counter. Subtract modulo 2^32 per loop.
        move.l  $de7ff4,d0
        move.l  $de7ff0,d6
        rts
        else
        subq.l  #8,sp
        move.l  sp,a0
        jsr     -60(a6)                ; ReadEClock
        move.l  4(sp),d6
        addq.l  #8,sp
        rts
        endc
elapsed:
        bsr.s   clock
        move.l  d6,d0
        sub.l   d5,d0
        move.l  d6,d5
hex:    lea     digits(pc),a1
        moveq   #7,d2
digit:  rol.l   #4,d0
        moveq   #15,d1
        and.l   d0,d1
        move.b  (a1,d1.w),(a4)+
        dbra    d2,digit
        move.b  #32,(a4)+
        rts
        ifd     P4LAB
        ifd     FP_REGISTERS
label:  dc.b    'fpreg',10,0
        else
label:  dc.b    'speed',10,0
        endc
        endc
timer:  dc.b    'timer.device',0
dos:    dc.b    'dos.library',0
digits: dc.b    '0123456789abcdef'
        even
        ifd     FP_REGISTERS
extra:  dc.l    $40000000,$80000000,$00000001
        endc
        ifd     HOST_SPEED
        cnop    0,4
        endc
scratch: ds.l   1
buf:    ds.b    162
