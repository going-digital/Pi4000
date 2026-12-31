; SPDX-License-Identifier: MPL-2.0
; Benchmark-only guest launcher. Apply cleanup to private loaded segments.
; No installed Exec patches, no edits to the original files.
        section guard,code
        movem.l d2-d7/a2-a6,-(sp)
        moveq   #20,d7
        cmp.l   #255,d0
        bhi     exit
        lea     name(pc),a1
arg:    subq.l  #1,d0
        bmi     exit
        move.b  (a0)+,d1
        cmp.b   #32,d1
        bls.s   parsed
        move.b  d1,(a1)+
        bra.s   arg
parsed: clr.b   (a1)
        cmp.b   #10,d1
        bne.s   params
        subq.l  #1,a0
        addq.l  #1,d0
params: move.l  a0,d3
        move.l  d0,d4
        move.l  4.w,a6
        move.l  276(a6),a0
        move.l  172(a0),d0
        beq     exit
        lsl.l   #2,d0
        move.l  d0,a4
        lea     60(a4),a4              ; cli_Module, updated by the depacker
        lea     dos(pc),a1
        moveq   #37,d0
        jsr     -552(a6)
        tst.l   d0
        beq     exit
        move.l  d0,a5
        lea     name(pc),a0
        move.l  a0,d1
        move.l  a5,a6
        jsr     -150(a6)
        tst.l   d0
        beq     close
        move.l  (a4),d5
        move.l  d0,(a4)
        lsl.l   #2,d0
        move.l  d0,a0
        addq.l  #4,a0
        bsr     install
        tst.l   d0
        beq.s   unload
        move.l  4.w,a6
        jsr     -636(a6)               ; CacheClearU
        move.l  (a4),d1
        move.l  #100000,d2
        move.l  a5,a6
        jsr     -504(a6)               ; RunCommand
        move.l  d0,d7
        move.b  released(pc),d0
        bne.s   unload
        moveq   #20,d7
unload: move.l  (a4),d1
        move.l  d5,(a4)
        move.l  a5,a6
        jsr     -156(a6)
close:  move.l  a5,a1
        move.l  4.w,a6
        jsr     -414(a6)
exit:   move.l  d7,d0
        movem.l (sp)+,d2-d7/a2-a6
        rts

install:
        move.l  -8(a0),d0
        cmp.l   #$32e4c,d0
        beq     doom
        cmp.l   #$44f5c,d0
        beq     rift
        cmp.l   #$54,d0
        bne     invalid
        cmp.l   #$487a0048,(a0)
        bne     invalid
        cmp.l   #$672c2421,24(a0)      ; unpack failure branches to +70
        bne     invalid
        cmp.l   #$e58a5882,62(a0)
        bne     invalid
        cmp.l   #$2f42003c,66(a0)
        bne     invalid
        cmp.l   #$4cdf7fff,70(a0)
        bne     invalid
        cmp.w   #$4e75,74(a0)
        bne     invalid
        lea     unpacked(pc),a1
        move.w  #$4ef9,64(a0)
        move.l  a1,66(a0)
        bra     ok
; At the depacker's handoff, D2 points at the relocated segment.
unpacked:
        addq.l  #4,d2                  ; replay original instruction at +64
        move.l  d2,a0
        cmp.l   #$1d150,-8(a0)
        beq.s   silk
        cmp.l   #$54040,-8(a0)
        bne     reject
        adda.l  #$27718,a0             ; Ocean Machine
        cmp.l   #$20522c79,-8(a0)
        bne     reject
        cmp.l   #$4eaefd6c,(a0)
        bne     reject
        cmp.l   #$2f0b4eb9,4(a0)
        bne     reject
        lea     ocean_cleanup(pc),a1
        move.w  #$4eb9,-6(a0)
        move.l  a1,-4(a0)
        move.l  #$4e714e71,(a0)
        bra.s   launch
silk:   adda.l  #$d8be,a0
        cmp.l   #$4eaefe3e,-8(a0)
        bne.s   reject
        cmp.l   #$206d06b8,-4(a0)
        bne.s   reject
        cmp.l   #$4eaefd6c,(a0)
        bne.s   reject
        cmp.l   #$2f4d000c,4(a0)
        bne.s   reject
        lea     silk_cleanup(pc),a1
        move.w  #$4eb9,-4(a0)
        move.l  a1,-2(a0)
        move.w  #$4e71,2(a0)
launch: move.l  d2,60(sp)
        move.l  4.w,a6
        jsr     -636(a6)
        movem.l (sp)+,d0-d7/a0-a6
        rts
reject: movem.l (sp)+,d0-d7/a0-a6
        addq.l  #4,sp
        moveq   #20,d0
        rts
rift:   adda.l  #$3078c,a0
        cmp.l   #$22524eae,-14(a0)
        bne     invalid
        cmp.l   #$fe3e2c79,-10(a0)
        bne     invalid
        cmp.w   #$2052,-2(a0)
        bne     invalid
        cmp.l   #$4eaefd6c,(a0)
        bne     invalid
        cmp.l   #$2f0b4eb9,4(a0)
        bne     invalid
        lea     rift_cleanup(pc),a1
        move.w  #$4eb9,-2(a0)
        move.l  a1,(a0)
        bra.s   ok
doom:   adda.l  #$4a5e,a0
        lea     expected(pc),a1
        moveq   #4,d1
match:  cmpm.l  (a0)+,(a1)+
        dbne    d1,match
        bne.s   invalid
        lea     asl_cleanup(pc),a1
        move.w  #$4eb9,-20(a0)
        move.l  a1,-18(a0)
        move.w  #$600c,-14(a0)
ok:     moveq   #1,d0
        rts
invalid: moveq  #0,d0
        rts
; ADoom frees its requester but misses the matching library close.
expected:
        move.l  -$7bf0(a4),d0
        beq.s   skip
        move.l  d0,a0
        move.l  -$7c88(a4),a6
        jsr     -54(a6)
        clr.l   -$7bf0(a4)
skip:
asl_cleanup:
        move.l  -$7c88(a4),d0
        beq.s   done
        move.l  d0,a6
        move.l  -$7bf0(a4),d0
        beq.s   no_request
        move.l  d0,a0
        jsr     -54(a6)
        clr.l   -$7bf0(a4)
no_request:
        move.l  a6,a1
        clr.l   -$7c88(a4)
        move.l  4.w,a6
        jsr     -414(a6)
        bra.s   success
silk_cleanup:
        move.l  $6b8(a5),a0
        bra.s   request
rift_cleanup:
        move.l  (a2),a0
        bra.s   request
ocean_cleanup:
        move.l  4.w,a6
request:
        move.l  14(a0),-(sp)           ; io_Message.mn_ReplyPort
        jsr     -660(a6)               ; original DeleteIORequest
        move.l  (sp)+,a0
        move.l  a0,d0
        beq.s   done
        cmp.b   #4,8(a0)               ; NT_MSGPORT
        bne.s   done
        tst.b   14(a0)                 ; PA_SIGNAL
        bne.s   done
        move.l  276(a6),d0
        cmp.l   16(a0),d0              ; current task owns the port
        bne.s   done
        lea     24(a0),a1
        cmp.l   20(a0),a1              ; empty queue
        bne.s   done
        jsr     -672(a6)
success:
        lea     released(pc),a0
        st      (a0)
done:   rts
released: dc.b  0
dos:    dc.b    'dos.library',0
name:   ds.b    256
