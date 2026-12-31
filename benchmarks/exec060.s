; Local A1200 46.143 Exec adaptation for the full 68060 only.
; ds.b holes locate existing code. The installer never copies the holes.
        org $f81500
dispatch:
        ds.b $1a4
save:   movea.l a5,a0          ; task A0 already saved
        fsave -(a5)
        tst.b 2(a5)            ; 060 NULL $00, IDLE $60, EXCP $e0
        bne.s active
        movea.l a0,a5          ; normalize NULL to Exec's four-byte marker
        clr.l -(a5)
        bra.w dispatch
active: moveq #-1,d2           ; bracket the existing FP register transfers
        move.w d2,-(a5)
        bra.s registers
        nop
        nop
        nop
registers:
        ds.b 18                ; save all FP and control registers, dispatch
        beq.s empty            ; restore entry tested Exec's marker
        ds.b 10                ; restore control and FP registers
        addq.l #2,a5
        frestore (a5)+         ; full hardware frame
        bra.s resume
empty:  frestore (a5)          ; no CPU-dependent postincrement for NULL
        addq.l #4,a5
        tst.l (a5)             ; saved PC follows a short marker, never zero
        bne.s resume
        addq.l #8,a5           ; full zero-filled 060 frame on a new task
        nop
        nop
resume: nop                    ; existing USP and RTE sequence, not copied
