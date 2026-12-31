/* stubs.S — thea1200.device: the RomTag and the register entry points.
 * AmigaOS passes arguments in registers; the C side (device.c) takes them on
 * the stack (m68k SysV). d2-d7/a2-a6 are callee-saved in both.
 * SPDX-License-Identifier: MIT
 */
        .text
        .globl  _start
_start:
        moveq   #-1,%d0                 | started as a program: do nothing
        rts

        .even
romtag:
        .word   0x4AFC                  | rt_MatchWord
        .long   romtag                  | rt_MatchTag
        .long   endskip                 | rt_EndSkip
        .byte   0x80                    | rt_Flags: RTF_AUTOINIT
        .byte   1                       | rt_Version
        .byte   3                       | rt_Type: NT_DEVICE
        .byte   0                       | rt_Pri
        .long   devname                 | rt_Name
        .long   idstring                | rt_IdString
        .long   inittab                 | rt_Init

        .globl  functab, init_stub
functab:
        .long   open_stub, close_stub, expunge_stub, null_stub, beginio_stub, abort_stub
        .long   -1

| d0 = device base, a0 = seglist, a6 = SysBase -> d0 = device base
init_stub:
        move.l  %a0,-(%sp)
        move.l  %d0,-(%sp)
        jsr     dev_init
        addq.l  #8,%sp
        rts
| a1 = io, d0 = unit, d1 = flags, a6 = device
open_stub:
        move.l  %d1,-(%sp)
        move.l  %d0,-(%sp)
        move.l  %a1,-(%sp)
        move.l  %a6,-(%sp)
        jsr     dev_open
        lea     16(%sp),%sp
        rts
close_stub:
        move.l  %a1,-(%sp)
        move.l  %a6,-(%sp)
        jsr     dev_close
        addq.l  #8,%sp
        rts
expunge_stub:
        move.l  %a6,-(%sp)
        jsr     dev_expunge
        addq.l  #4,%sp
        rts
null_stub:
        moveq   #0,%d0
        rts
beginio_stub:
        move.l  %a1,-(%sp)
        move.l  %a6,-(%sp)
        jsr     dev_beginio
        addq.l  #8,%sp
        rts
abort_stub:
        move.l  %a1,-(%sp)
        jsr     dev_abort
        addq.l  #4,%sp
        rts

        .section .rodata
devname:  .asciz "thea1200.device"
idstring: .asciz "thea1200.device 1.0 (22.12.2026) TheA1200plus\r\n"

        .section .endskip,"a"
endskip:

        .text
        .globl receive_irq,invoke
receive_irq:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        jsr receive_frames
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        moveq #0,%d0
        rts
invoke:
        move.l %a2,-(%sp)
        move.l 8(%sp),%a2
        move.l 12(%sp),%a0
        move.l 16(%sp),%a1
        move.l 20(%sp),%d0
        jsr (%a2)
        move.l (%sp)+,%a2
        rts
