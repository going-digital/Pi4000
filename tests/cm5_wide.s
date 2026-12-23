; SPDX-License-Identifier: MPL-2.0
; WP144 identity-JIT control. Both halves of the result must be correct.
        section wide,code
        move.l  d2,-(sp)
        moveq   #20,d0
        moveq   #-1,d1
        mulu.l  #3,d2:d1
        cmpi.l  #2,d2
        bne.s   done
        cmpi.l  #-3,d1
        bne.s   done
        divu.l  #3,d2:d1
        tst.l   d2
        bne.s   done
        cmpi.l  #-1,d1
        bne.s   done
        moveq   #-7,d1
        muls.l  #5,d2:d1
        cmpi.l  #-1,d2
        bne.s   done
        cmpi.l  #-35,d1
        bne.s   done
        divs.l  #6,d2:d1
        cmpi.l  #-5,d1
        bne.s   done
        cmpi.l  #-5,d2
        bne.s   done
        moveq   #0,d0
done:   move.l  (sp)+,d2
        rts
