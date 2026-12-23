; SPDX-License-Identifier: MPL-2.0
; Trial-only BenchBoot worker. Only the fixed table is executable.
        section lab,code
        move.l  4.w,a6
        lea     dos(pc),a1
        moveq   #37,d0
        jsr     -552(a6)
        tst.l   d0
        beq     bad
        move.l  d0,a6
        lea     $de7ffc,a5
again:  moveq   #2,d1
        jsr     -198(a6)             ; Delay
        move.l  (a5),d7
        beq.s   again
        cmpi.l  #9,d7
        bhi.s   again
        lea     jobs(pc),a0
        move.w  d7,d0
        add.w   d0,d0
        move.w  -2(a0,d0.w),d0
        adda.w  d0,a0
        move.l  a0,d1
        moveq   #0,d2
        jsr     -606(a6)             ; SystemTagList, synchronous child CLI
        move.l  d0,d6
        cmpi.l  #3,d7
        bne.s   finish
        lea     err(pc),a0
        move.l  a0,d1
        move.l  #1005,d2
        jsr     -30(a6)
        tst.l   d0
        beq.s   finish
        move.l  d0,d5
        move.l  d0,d1
        lea     buffer(pc),a4
        move.l  a4,d2
        move.l  #1000,d3
        jsr     -42(a6)
        move.l  d0,d4
        move.l  d5,d1
        jsr     -36(a6)
        tst.l   d4
        ble.s   finish
        lea     $dff1fe,a1
        move.b  #2,(a1)
copy:   move.b  (a4)+,(a1)
        subq.l  #1,d4
        bne.s   copy
        move.b  #3,(a1)
finish: move.l  d6,(a5)
        bra     again
bad:    moveq   #20,d0
        rts
dos:    dc.b    'dos.library',0
err:    dc.b    'RAM:PB-Doom.err',0
        even
jobs:   dc.w    speed-jobs,tone-jobs,doom-jobs,silk-jobs,ocean-jobs
        dc.w    star-jobs,rift-jobs,sysinfo-jobs,aibb-jobs
speed:  dc.b    'SYS:P4Lab/Speed',10,0
tone:   dc.b    'SYS:P4Lab/Tone',10,0
doom:   dc.b    'Stack 100000',10,'CD SYS:Bench/doom',10,'Echo >RAM:PB-Doom.err pending',10
        dc.b    'SYS:P4Lab/Guard >RAM:doom.log ADoom1.4.1 -waddir SYS:Bench/doom/ -native -screenmode 0x00021000 -forcedemo -width 320 -height 200 -nosfx -timedemo demo3',10,0
silk:   dc.b    'Stack 100000',10,'CD SYS:Bench/silk',10,'SYS:P4Lab/Guard SilkCut.exe',10,0
ocean:  dc.b    'Stack 100000',10,'CD SYS:Bench/ocean',10,'SYS:P4Lab/Guard OceanMachine.exe',10,0
star:   dc.b    'Stack 100000',10,'CD SYS:Bench/star',10,'Starstruck-Final.exe',10,0
rift:   dc.b    'Stack 100000',10,'CD SYS:Bench/rift',10,'SYS:P4Lab/Guard Rift.exe',10,0
sysinfo: dc.b   'Stack 100000',10,'CD SYS:Bench/sysinfo/SysInfo',10,'SysInfo',10,0
aibb:   dc.b    'Stack 100000',10,'CD SYS:Bench/aibb',10,'aibb',10,0
        even
buffer: ds.b    1000
