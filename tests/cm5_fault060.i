; SPDX-License-Identifier: MPL-2.0
; Private vector 2 and a user-data-only, write-protected DTT. Never
; replace an active transparent mapping. All supervisor data (including
; exception stack and VBR) continues to use the original translation.
probe:  ori.w #$0700,sr
        movec dtt0,d5
        movec dtt1,d1
        or.l d5,d1
        btst #15,d1
        bne failed
        movec dfc,d6
        movec vbr,a3
        move.l a3,a0
        lea vectors(pc),a1
        move.w #255,d1
copy:   move.l (a0)+,(a1)+
        dbra d1,copy
        lea vectors(pc),a1
        lea caught(pc),a0
        move.l a0,8(a1)
        lea scratch(pc),a0
        lea results(pc),a2
        move.l a0,d1
        andi.l #$ff000000,d1
        ori.l #$8004,d1
        moveq #1,d2
        moveq #0,d0
        movec a1,vbr
        movec d2,dfc
        movec d1,dtt0
        lea byteop(pc),a4
byteop: moves.b d0,(a0)
        lea wordop(pc),a4
wordop: moves.w d0,(a0)
        lea longop(pc),a4
longop: moves.l d0,(a0)
        addq.l #1,a0
        lea oddword(pc),a4
oddword: moves.w d0,(a0)
        lea oddlong(pc),a4
oddlong: moves.l d0,(a0)
restore:
        movec d5,dtt0
        movec d6,dfc
        movec a3,vbr
        lea limit(pc),a0
        cmpa.l a0,a2
        bne failed
        moveq #0,d0
finish: rte
failed: moveq #20,d0
        rte
caught: cmpa.l 2(sp),a4
        bne forward
        cmpi.w #$4008,6(sp)
        bne forward
        moveq #0,d1
        move.w 6(sp),d1
        move.l d1,(a2)+
        move.l 2(sp),d1
        sub.l a4,d1
        move.l d1,(a2)+
        move.l 8(sp),d1
        sub.l a0,d1
        move.l d1,(a2)+
        move.l 12(sp),(a2)+
        addq.l #4,2(sp)
        rte
forward:
        movec d5,dtt0
        movec d6,dfc
        movec a3,vbr
        move.l 8(a3),-(sp)
        rts
        cnop 0,8
scratch: ds.l 2
