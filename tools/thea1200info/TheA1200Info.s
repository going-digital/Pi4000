; SPDX-License-Identifier: MPL-2.0
; AmigaDOS CLI, Pi4000 040/060. No writes to custom or control registers.
        section info,code
say     macro
        lea     \1(pc),a0
        bsr     append
        endm
        movem.l d2-d7/a2-a6,-(sp)
        move.l  4.w,a6
        lea     snapshot(pc),a2
        lea     output(pc),a4
        jsr     -132(a6)                ; Forbid task switches during snapshot
        moveq   #0,d6
        move.w  296(a6),d6
        lea     $de7f00,a0
        move.l  (a0)+,d0
        cmpi.l  #$41313201,d0
        bne.s   nohost
        move.l  a2,a1
        move.l  d0,(a1)+
        moveq   #14,d1
copy:   move.l  (a0)+,(a1)+
        dbra    d1,copy
        clr.b   63(a2)
        lea     controls(pc),a5
        jsr     -30(a6)                 ; Supervisor
nohost: jsr     -138(a6)                ; Permit
        say     title
        tst.l   (a2)
        beq     fallback
        say     emu
        lea     36(a2),a0
        bsr     append
        say     host
        cmpi.l  #1,16(a2)
        bne.s   pi
        say     mac
        bra     processor
pi:     move.l  20(a2),d0
        lea     other(pc),a0
        btst    #23,d0
        beq.s   model
        lsr.l   #4,d0
        lea     cm4(pc),a0
        cmpi.b  #$14,d0
        beq.s   model
        lea     cm4s(pc),a0
        cmpi.b  #$15,d0
        beq.s   model
        lea     cm5(pc),a0
        cmpi.b  #$18,d0
        beq.s   model
        lea     lite(pc),a0
        cmpi.b  #$1a,d0
        beq.s   model
        lea     other(pc),a0
model:  bsr     append
        move.l  20(a2),d0
        beq.s   clock
        say     board
        bsr     hex
clock:  say     speed
        move.l  24(a2),d0
        beq.s   noclk
        bsr     decimal
        say     mhz
        bra.s   temp
noclk:  say     unknown
temp:   say     heat
        move.l  28(a2),d0
        bmi.s   notemp
        bsr     decimal
        say     celsius
        bra.s   processor
notemp: say     unknown
processor:
        say     cpu
        move.l  4(a2),d0
        bsr     decimal
        cmpi.l  #68060,4(a2)
        bne.s   fpu
        say     revision
        move.l  64(a2),d0
        lsr.l   #8,d0
        andi.l  #255,d0
        bsr     decimal
        say     msg_pcr
        move.l  64(a2),d0
        bsr     hex
fpu:    say     msg_fp
        tst.l   8(a2)
        beq.s   nofpu
        say     integrated
        move.l  4(a2),d0
        bsr     decimal
        move.l  64(a2),d0
        btst    #1,d0
        beq.s   mmu
        say     dfp
        bra.s   mmu
nofpu:  say     off
mmu:    say     translation
        move.l  68(a2),d2
        btst    #15,d2
        bsr     state
        say     msg_tc
        move.l  d2,d0
        bsr     hex
        say     icache
        move.l  72(a2),d2
        btst    #15,d2
        bsr     state
        say     dcache
        btst    #31,d2
        bsr     state
        say     msg_cacr
        move.l  d2,d0
        bsr     hex
        say     jit
        move.l  12(a2),d0
        bsr     decimal
        say     extensions
        move.l  32(a2),d2
        btst    #0,d2
        bsr     state
        say     plus
        btst    #1,d2
        bsr     state
        bra.s   guest
fallback:
        say     unavailable
guest:  say     flags
        move.l  d6,d0
        bsr     hex
        say     compat81
        btst    #4,d6
        bsr     state
        say     compat82
        btst    #5,d6
        bsr     state
        say     newline
        say     cpulib
        lea     cpulib(pc),a1
        bsr     library
        say     newline
        say     mmulib
        lea     mmulib(pc),a1
        bsr     library
        say     newline
        moveq   #20,d7
        lea     dos(pc),a1
        moveq   #0,d0
        jsr     -552(a6)
        tst.l   d0
        beq.s   done
        move.l  d0,a6
        jsr     -60(a6)
        move.l  d0,d1
        lea     output(pc),a0
        move.l  a0,d2
        move.l  a4,d3
        sub.l   d2,d3
        move.l  d3,d5
        jsr     -48(a6)
        cmp.l   d5,d0
        bne.s   close
        moveq   #0,d7
close:  move.l  a6,a1
        move.l  4.w,a6
        jsr     -414(a6)
done:   move.l  d7,d0
        movem.l (sp)+,d2-d7/a2-a6
        rts
controls:
        movec   tc,d0
        move.l  d0,68(a2)
        movec   cacr,d0
        move.l  d0,72(a2)
        cmpi.l  #68060,4(a2)
        bne.s   back
        movec   pcr,d0
        move.l  d0,64(a2)
back:   rte
library:
        move.l  a1,a3
        say     gap
        jsr     -132(a6)
        move.l  a3,a1
        lea     378(a6),a0
        jsr     -276(a6)
        move.l  d0,d4
        beq.s   release
        move.l  d0,a0
        move.l  20(a0),d4
release:
        jsr     -138(a6)
        tst.l   d4
        bne.s   version
        say     absent
        rts
version:move.l  d4,d0
        swap    d0
        andi.l  #65535,d0
        bsr.s   decimal
        move.b  #'.',(a4)+
        move.l  d4,d0
        andi.l  #65535,d0
        bra.s   decimal
state:  beq.s   disabled
        lea     on(pc),a0
        bra.s   append
disabled:
        lea     off(pc),a0
append: tst.b   (a0)
        beq.s   endstr
        move.b  (a0)+,(a4)+
        bra.s   append
endstr: rts
hex:    move.b  #'$',(a4)+
        lea     digits(pc),a0
        moveq   #7,d1
digit:  rol.l   #4,d0
        moveq   #15,d3
        and.l   d0,d3
        move.b  (a0,d3.w),(a4)+
        dbra    d1,digit
        rts
; Unsigned 32-bit conversion without a 64-bit divide handler.
decimal:
        lea     powers(pc),a0
        moveq   #0,d1
place:  move.l  (a0)+,d3
        moveq   #'0',d5
count:  cmp.l   d3,d0
        blo.s   emit
        sub.l   d3,d0
        addq.b  #1,d5
        moveq   #1,d1
        bra.s   count
emit:   cmpi.l  #1,d3
        beq.s   last
        tst.b   d1
        beq.s   place
        move.b  d5,(a4)+
        bra.s   place
last:   move.b  d5,(a4)+
        rts
powers: dc.l    1000000000,100000000,10000000,1000000,100000,10000,1000,100,10,1
digits: dc.b '0123456789ABCDEF'
title:  dc.b 'TheA1200Info 1.0',10,0
emu:    dc.b 'Emulator         Emu68 ',0
host:   dc.b 10,'Host             ',0
mac:    dc.b 'Apple silicon Mac',0
other:  dc.b 'Raspberry Pi',0
cm4:    dc.b 'Compute Module 4',0
cm4s:   dc.b 'Compute Module 4S',0
cm5:    dc.b 'Compute Module 5',0
lite:   dc.b 'Compute Module 5 Lite',0
board:  dc.b '  Board ',0
speed:  dc.b 10,'ARM clock        ',0
mhz:    dc.b ' MHz',0
heat:   dc.b 10,'SoC temperature  ',0
celsius: dc.b ' C',0
unknown: dc.b 'unavailable',0
cpu:    dc.b 10,'CPU              ',0
revision: dc.b '  Rev ',0
msg_pcr:    dc.b '  PCR ',0
msg_fp:     dc.b 10,'FPU              ',0
integrated: dc.b 'Integrated ',0
dfp:    dc.b ' (PCR.DFP set)',0
translation: dc.b 10,'MMU translation  ',0
msg_tc:     dc.b '  TC ',0
icache: dc.b 10,'Cache            Instruction ',0
dcache: dc.b '  Data ',0
msg_cacr:   dc.b '  CACR ',0
jit:    dc.b 10,'JIT translations ',0
extensions: dc.b 10,'Extensions       AGA+ ',0
plus:   dc.b '  68060+ ',0
unavailable: dc.b 'Pi4000 host information unavailable',0
flags:  dc.b 10,'Exec AttnFlags   ',0
compat81: dc.b 10,'Exec support     68881 ',0
compat82: dc.b '  68882 ',0
cpulib: dc.b '68060.library',0
mmulib: dc.b 'mmu.library',0
gap:    dc.b '  ',0
on:     dc.b 'on',0
off:    dc.b 'off',0
absent: dc.b 'not loaded',0
newline: dc.b 10,0
dos:    dc.b 'dos.library',0
        dc.b '$VER: TheA1200Info 1.0',0
        even
snapshot: ds.l 19
output: ds.b 768
