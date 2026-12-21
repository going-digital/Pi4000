; Run one isolated probe after SetPatch and CheckReady. Return 20 on
; incorrect completion, including a handler simply skipping the opcode.
        section package,code
        movem.l d2-d7/a2-a6,-(sp)
        fmove.l fpcr,-(sp)
        fmove.l #0,fpcr
        moveq #20,d7
        lea data(pc),a0
        ifd CASPAIR
        lea 4(a0),a1
        moveq #1,d0
        moveq #2,d1
        moveq #3,d2
        moveq #4,d3
        dc.w $0efc,$8080,$90c1 ; CAS2.L D0:D1,D2:D3,(A0):(A1)
        bne fail
        cmpi.l #3,(a0)
        bne fail
        cmpi.l #4,(a1)
        bne fail
        endc
        ifd BOUNDS
        moveq #1,d0
        ori #5,ccr
        dc.w $04d0,$0800 ; CHK2.L (A0),D0
        bne fail
        bcs fail
        endc
        ifd MATH
        fmove.l #1,fp0
        dc.w $f200,$001d ; FCOS(1)
        fmove.d fp0,-(sp)
        move.l (sp)+,d0
        addq.l #4,sp
        cmpi.l #$3fe14a28,d0
        bne fail
        fmove.l #2,fp0
        dc.w $f200,$0014 ; FLOGN(2)
        fmove.d fp0,-(sp)
        move.l (sp)+,d0
        addq.l #4,sp
        cmpi.l #$3fe62e42,d0
        bne fail
        endc
        ifd DECIMAL
        lea decimals(pc),a2
        moveq #(decimal_end-decimals)/4-1,d5
decimal_next:
        move.l (a2)+,d4
        fmove.l d4,fp0
        dc.w $f210,$6c00 ; FMOVE.P FP0,(A0){#0}
        fmove.l #42,fp0
        dc.w $f210,$4c00 ; FMOVE.P (A0),FP0
        fmove.l fp0,d0
        cmp.l d4,d0
        bne fail
        dbra d5,decimal_next
        endc
        ifd TINY
        fmove.l #0,fp0
        fmove.s (a0),fp0 ; smallest binary32 subnormal
        fmove.d fp0,-(sp)
        move.l (sp)+,d0
        move.l (sp)+,d1
        bne fail
        cmpi.l #$36a00000,d0
        bne fail
        endc
        ifd RANGE
        move.l #$7fe00000,(a0)
        clr.l 4(a0)
        fmove.d (a0),fp0
        fadd.x fp0,fp0
        fmove.d fp0,(a0)
        cmpi.l #$7ff00000,(a0)
        bne fail
        tst.l 4(a0)
        bne fail
        endc
        ifd UNDERFLOW
        move.l #$00100000,(a0)
        clr.l 4(a0)
        fmove.d (a0),fp0
        fdiv.l #2,fp0
        fmove.d fp0,(a0)
        cmpi.l #$00080000,(a0)
        bne fail
        tst.l 4(a0)
        bne fail
        endc
        ifd DISABLED
        move.l 4.w,a6
        lea probe(pc),a5
        jsr -30(a6)
        tst.l d0
        bne fail
        endc
        moveq #0,d7
fail:   fmove.l (sp)+,fpcr
        move.l d7,d0
        movem.l (sp)+,d2-d7/a2-a6
        rts
        cnop 0,4
data:   dc.l 1,2,0
        ifd DECIMAL
decimals: dc.l 123,-123,0,1,-1,1000000,-1000000,999999999,-999999999
decimal_end:
        endc

        ifd DISABLED
; Private vector 11, with no calls into Exec while PCR.DFP is set.
probe:  ori.w #$0700,sr
        movec vbr,a3
        move.l a3,a0
        lea vectors(pc),a2
        move.l a2,a1
        move.w #255,d1
copy:   move.l (a0)+,(a1)+
        dbra d1,copy
        lea enable(pc),a0
        move.l a0,44(a2)
        lea nested(pc),a0
        move.l a0,128(a2)
        moveq #0,d6
        fmove.l #3,fp0
        moveq #0,d5
        movec pcr,d4
        move.l d4,d1
        bset #1,d1
        movec a2,vbr
        movec d1,pcr
retry:  fadd.x fp0,fp0
finish: movec d4,pcr
        movec a3,vbr
        fmove.l fp0,d1
        moveq #20,d0
        cmpi.l #1,d6
        bne.s done
        cmpi.l #6,d1
        bne.s done
        cmpi.l #1,d5
        bne.s done
        moveq #0,d0
done:   rte
nested: addq.l #1,d6
        rte
enable: movec d4,pcr
        trap #0                 ; nest a synchronous exception before retry
        lea finish(pc),a0
        move.l a0,2(sp)
        cmpi.w #$402c,6(sp)
        bne.s exit
        lea retry(pc),a0
        cmpa.l 12(sp),a0
        bne.s exit
        addq.l #1,d5
        cmpi.l #1,d5
        bne.s exit
        move.l a0,2(sp)
exit:   rte
        cnop 0,4
vectors: ds.l 256
        endc
