/* SPDX-License-Identifier: MPL-2.0
 * Decode the memory operations emitted by Emu68's A64 backend. All
 * non-memory instructions and branch displacements are left in place. */
#include "m060_arm.h"

static int32_t sx(unsigned x, unsigned n)
{
    unsigned sign = 1u << (n-1);
    return (int32_t)(((x & (2*sign-1)) ^ sign) - sign);
}

static uint64_t *reg(struct m060_regs *r, bool fp, unsigned n)
{
    return fp ? &r->fp[n][__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__] : &r->x[n];
}

void m060_armop(struct m060_exec *e, struct m060_regs *r, uint32_t op)
{
    if (!op) {
        r->x[0] = m060_operand(e, r->x[0], (uint8_t *)(uintptr_t)r->x[1], 12, r->x[2]);
        return;
    }
    if (!m060_supported(op)) { e->halted=true; return; }
    unsigned rn = (op >> 5) & 31, rt = op & 31, rt2 = (op >> 10) & 31;
    unsigned shift = op >> 30, mode = 0, opc = (op >> 22) & 3;
    bool pair = (op & 0x3a000000) == 0x28000000;
    bool fp = op & (1u<<26), load = opc & 1, sign = false, wide = false;
    bool exclusive = (op & 0x3f000000) == 0x08000000;
    uint64_t base = r->x[rn];
    uint32_t delta = 0;
    r->x[31] = 0;
    if (pair) {
        sign = !fp && shift == 1;
        wide = sign;
        shift = fp ? shift+2 : shift == 2 ? 3 : 2;
        mode = (op >> 23) & 3;
        delta = (uint32_t)sx(op >> 15, 7) << shift;
    } else if (exclusive) {
        pair = (op >> 21) & 1;
        /* The 060 emitter uses single LD(X)R / ST(L)XR only. */
        if (pair || (op & (1u<<23))) { e->halted = true; return; }
    } else if ((op & 0x3a000000) == 0x38000000) {
        if (fp && opc >= 2) shift = 4;
        if (!fp && opc >= 2) {
            load = sign = true;
            wide = opc == 2;
        }
        if (op & (1u<<24)) delta = ((op >> 10) & 4095) << shift;
        else if (op & (1u<<21)) {
            delta = r->x[(op >> 16) & 31];
            if (op & (1u<<12)) delta <<= shift;
        } else {
            mode = (op >> 10) & 3;
            delta = sx(op >> 12, 9);
        }
    } else {
        e->halted = true;
        return;
    }
    unsigned size = 1u << shift, count = pair ? 2 : 1;
    uint32_t address = (uint32_t)base + (mode == 1 ? 0 : delta);
    unsigned bytes = size * count;
    /* Only the dedicated context region bypasses the guest bus. */
    uintptr_t ctx = (uintptr_t)e->cpu;
    uintptr_t native = base + (mode == 1 ? 0 : (int32_t)delta);
    bool internal = base >= ctx && base - ctx < sizeof(*e->cpu) &&
                    native >= ctx && native - ctx <= sizeof(*e->cpu)-bytes;
    if (internal) {
        if (fp || size > 8) { e->halted = true; return; }
        for (unsigned i = 0; i < count; i++) {
            uint64_t *v = reg(r, false, i ? rt2 : rt);
            uint8_t *p = (uint8_t *)v + (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__ ? 8-size : 0);
            if (load) {
                *v = 0;
                __builtin_memcpy(p, (void *)(native + i*size), size);
            } else __builtin_memcpy((void *)(native + i*size), p, size);
        }
        return;
    }
    if (!m060_memory_op(op)) { e->halted = true; return; }
    if (size==16) {
        /* A Q register is stored low word first by Darwin and high
         * word first by the big-endian kernel. Guest bytes are big endian. */
        for (unsigned i=0;i<count;i++) {
            uint64_t *q=r->fp[i ? rt2 : rt];
            uint8_t data[16];
            for (unsigned j=0;j<16;j++)
                data[j]=q[(j/8)^(__BYTE_ORDER__==__ORDER_LITTLE_ENDIAN__)]>>(56-8*(j%8));
            if (!m060_operand(e,address+16*i,data,16,load ? M060_READ : M060_WRITE)) return;
            if (load) {
                q[0]=q[1]=0;
                for (unsigned j=0;j<16;j++)
                    q[(j/8)^(__BYTE_ORDER__==__ORDER_LITTLE_ENDIAN__)] |= (uint64_t)data[j]<<(56-8*(j%8));
            }
        }
        if (mode==1 || mode==3) r->x[rn]=(uint32_t)base+delta;
        return;
    }
    uint8_t buf[16] = {0};
    /* The emitter sometimes loads immediate constants or extension words
     * via the guest PC. Reuse the checked instruction bytes. A PC-relative
     * data EA outside the instruction still goes through the data ATC. */
    uint32_t off = address - e->pc;
    if (load && rn == REG_PC && off >= 2 && bytes <= e->fetched && off <= e->fetched-bytes)
        __builtin_memcpy(buf, e->image+off, bytes);
    else if (load && pair && (e->op & 0xff80)==0x4c80) {
        for (unsigned i=0; i<2; ++i)
            m060_operand(e, address+i*size, buf+i*size, size, M060_READ);
    } else if (load)
        m060_operand(e, address, buf, bytes, M060_READ);
    if (exclusive && load && !e->fslw) {
        e->reservation = bytes;
        e->exclusive_va = address;
        __builtin_memcpy(e->reserved, buf, bytes);
    }
    for (unsigned i = 0; i < count; ++i) {
        unsigned id = i ? rt2 : rt;
        uint64_t *v = reg(r, fp, id);
        if (load) {
            uint64_t data = 0;
            for (unsigned j = 0; j < size; ++j) data = data << 8 | buf[i*size+j];
            if (sign && size < 8) {
                data = (uint64_t)((int64_t)(data << (64-size*8)) >> (64-size*8));
                if (!wide) data = (uint32_t)data;
            }
            *v = data;
            if (fp) r->fp[id][__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__] = 0;
        } else {
            for (unsigned j = 0; j < size; ++j)
                buf[i*size+j] = *v >> ((size-j-1)*8);
        }
    }
    if (!load) {
        if (exclusive)
            r->x[(op >> 16) & 31] = !m060_exclusive(e, address, buf, bytes);
        else if (pair && (e->op & 0xff80)==0x4880) {
            /* A paired host store represents two separately restartable
             * MOVEM operands. Report the actual failing longword. */
            for (unsigned i=0; i<2; ++i)
                m060_operand(e, address+i*size, buf+i*size, size, M060_WRITE);
        } else
            m060_operand(e, address, buf, bytes, M060_WRITE);
    }
    if (mode == 1 || mode == 3) r->x[rn] = (uint32_t)base + delta;
}

#ifdef CM5_MMU_KERNEL
void m060_service(struct m060_regs *r, uint32_t op)
{
    m060_armop(&m060_live, r, op);
}
#endif
