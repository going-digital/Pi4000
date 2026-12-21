; SPDX-License-Identifier: MPL-2.0
; CPU 45.10 display selector only. Entry A0 = ExecBase, exit A0 = label.
; File offsets are in the same code hunk, so all references are PC-relative.
        org     $f5e
entry:  move.b  297(a0),d0       ; low byte of AttnFlags
        cmpi.b  #$c0,d0          ; AFF_68060 and AFF_FPU40 both set
        bhs.s   integrated
        ; Retain the original 68882, 68881, FPU40 priority otherwise.
        lsl.b   #2,d0            ; N = bit 5 (68882), C = bit 6 (FPU40)
        bmi.s   external82
        btst    #6,d0            ; original bit 4 (68881), preserves carry
        bne.s   external81
        bcc.s   absent
integrated:
        lea     entry-$f5e+$7bc(pc),a0
        bra.s   done
external82:
        lea     entry-$f5e+$754(pc),a0
        bra.s   done
external81:
        lea     entry-$f5e+$74e(pc),a0
        bra.s   done
        nop
absent: lea     entry-$f5e+$5f4(pc),a0
done:
