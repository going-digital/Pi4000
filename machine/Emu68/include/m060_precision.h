/* SPDX-License-Identifier: MPL-2.0 */
#ifndef M060_PRECISION_H
#define M060_PRECISION_H
#include "m060_runtime.h"
#include "m060_real.h"

/* The existing emitter retains control-register transfers, branches,
 * FSAVE/FRESTORE and instructions requiring the guest support package. */
static inline bool m060_precision_op(uint16_t op, uint16_t ext)
{
    if ((op & 0xffc0)!=0xf200) return false;
    enum m060_fp_action action=m060_fp_decode(op,ext);
#ifdef CM5_060_HYBRID
    /* Execute extra arithmetic at a register checkpoint. FMOVECR
     * uses the 040 constant table. Packed operands retain their trap. */
    if (action==FP_UNIMPLEMENTED)
        return (ext&0xfc00)!=0x5c00 && (ext&0xfc00)!=0x4c00;
#endif
    if (action!=FP_NATIVE) return false;
    if ((ext & 0xc000)==0xc000) return true;
    if (ext & 0x8000) return false;
    if ((ext & 0xe000)==0x6000) return true;
    switch (ext & 127) {
    case 0: case 1: case 3: case 4: case 0x18: case 0x1a:
    case 0x20: case 0x22: case 0x23: case 0x24: case 0x27: case 0x28:
    case 0x38: case 0x3a: case 0x40: case 0x41: case 0x44: case 0x45:
    case 0x58: case 0x5a: case 0x5c: case 0x5e: case 0x60: case 0x62:
    case 0x63: case 0x64: case 0x66: case 0x67: case 0x68: case 0x6c:
        return true;
    default: return false;
    }
}
bool m060_precision(struct m060_exec *);
#if defined(EMU_HOST) && defined(CM5_060_HYBRID)
bool m060_resident_fp(struct M68KState *,unsigned);
#endif
#endif
