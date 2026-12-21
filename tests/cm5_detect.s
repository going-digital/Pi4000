; Run only on a configured 060. Report hardware and Exec independently.
        section detect,code
        movem.l d2-d7/a2-a6,-(sp)
        move.l  4.w,a6
        lea     getpcr(pc),a5
        jsr     -30(a6)                 ; Supervisor
        move.l  d0,d7
        moveq   #0,d6
        move.w  296(a6),d6              ; ExecBase.AttnFlags
        lea     flags(pc),a0
        move.l  d6,d0
        bsr     hex
        lea     pcrval(pc),a0
        move.l  d7,d0
        bsr     hex
        jsr     -132(a6)                ; Forbid while inspecting LibList
        lea     cpu(pc),a1
        lea     cpuver(pc),a2
        bsr     resident
        lea     mmu(pc),a1
        lea     mmuver(pc),a2
        bsr     resident
        jsr     -138(a6)                ; Permit
        lea     dos(pc),a1
        moveq   #0,d0
        jsr     -552(a6)
        move.l  d0,d5
        beq.s   error
        move.l  d5,a6
        jsr     -60(a6)                 ; Output
        move.l  d0,d1
        lea     report(pc),a0
        move.l  a0,d2
        move.l  #endmsg-report,d3
        jsr     -48(a6)                 ; Write
        move.l  d0,d4
        move.l  4.w,a6
        move.l  d5,a1
        jsr     -414(a6)
        cmpi.l  #endmsg-report,d4
        bne     error
        moveq   #20,d0
        swap    d7
        cmpi.w  #$0430,d7
        bne.s   done
        moveq   #21,d0
        btst    #7,d6                   ; AFF_68060
        beq.s   done
        moveq   #22,d0
        btst    #6,d6                   ; AFF_FPU40
        beq.s   done
        ifd     REQUIRELIB
        moveq   #24,d0
        lea     cpuver(pc),a0
        cmpi.l  #$30303030,(a0)         ; zero CPU library version
        beq.s   done
        endc
        moveq   #0,d0
        bra.s   done
error:  moveq   #23,d0
done:   movem.l (sp)+,d2-d7/a2-a6
        rts
getpcr: movec   pcr,d0
        rte
resident:
        lea     378(a6),a0              ; ExecBase.LibList
        jsr     -276(a6)                ; FindName, never load the library
        tst.l   d0
        beq.s   absent
        move.l  d0,a0
        move.l  20(a0),d0               ; version and revision
absent: move.l  a2,a0
hex:    lea     digits(pc),a1
        moveq   #7,d2
loop:   rol.l   #4,d0
        moveq   #15,d1
        and.l   d0,d1
        move.b  (a1,d1.w),(a0)+
        dbra    d2,loop
        rts
digits: dc.b    '0123456789ABCDEF'
dos:    dc.b    'dos.library',0
cpu:    dc.b    '68060.library',0
mmu:    dc.b    'mmu.library',0
report: dc.b    'PCR='
pcrval: dc.b    '00000000 AttnFlags='
flags:  dc.b    '00000000 CPUlib='
cpuver: dc.b    '00000000 MMUlib='
mmuver: dc.b    '00000000',10
endmsg: even
