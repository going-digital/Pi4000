; CM5_68060=ON only. AmigaDOS return codes 0 = pass, 20..25 identify the failed check.
; Exercise supervisor access, PLPA and 12-byte FP frames.
; Uses no temporary vectors. Do not run on a 68040 or with nofpu.
        section probe,code
        movem.l d2-d7/a2-a6,-(sp)
        move.l  4.w,a6
        lea     probe(pc),a5
        jsr     -30(a6)                 ; exec.library Supervisor
        movem.l (sp)+,d2-d7/a2-a6
        rts

probe:  ori.w   #$0700,sr
        moveq   #20,d0
        movec   pcr,d1
        btst    #1,d1
        bne.s   done
        moveq   #21,d0
        swap    d1
        cmpi.w  #$0430,d1
        bne.s   done
        moveq   #22,d0
        move.l  sp,a0
        plpar   (a0)
        cmpa.l  sp,a0
        bne.s   done

        ; Reserve extra room so a short frame cannot overwrite the RTE frame.
        move.l  sp,a1
        lea     -32(sp),sp
        move.l  sp,a0
        moveq   #23,d0
        fsave   -(sp)
        suba.l  #12,a0
        cmpa.l  sp,a0
        bne.s   recover
        moveq   #24,d0
        move.b  2(sp),d1
        beq.s   restore
        cmpi.b  #$60,d1
        bne.s   recover
restore:
        moveq   #25,d0
        frestore (sp)+
        lea     12(a0),a0
        cmpa.l  sp,a0
        bne.s   recover
        moveq   #0,d0
recover:
        move.l  a1,sp
done:   rte
