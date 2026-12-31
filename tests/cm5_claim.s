; SPDX-License-Identifier: MPL-2.0
; Disposable signal regression only. Deliberately retain one signal in
; the current process. Return WARN on allocation, FAIL on exhaustion.
        section claim,code
        move.l  a6,-(sp)
        move.l  4.w,a6
        moveq   #-1,d0
        jsr     -330(a6)               ; AllocSignal(-1)
        move.l  (sp)+,a6
        tst.l   d0
        bmi.s   bad
        moveq   #5,d0
        rts
bad:    moveq   #20,d0
        rts
