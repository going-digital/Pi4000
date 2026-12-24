/* SPDX-License-Identifier: MPL-2.0 */
#ifdef CM5_68060
extern block rte, handler, trap0, trap1, illegal, load_vbr;
enum { USER_TOP = offsetof(struct result, stack[4]),
       SUPER_TOP = offsetof(struct result, supervisor[63]) };

static uint32_t guest(const void *p) { return (uint32_t)(uintptr_t)p; }
static unsigned frame_word(struct result *r, unsigned offset, unsigned size)
{
    unsigned word = 0;
    assert(r->sp_offset >= offsetof(struct result, supervisor));
    assert(r->sp_offset + offset + size <= SUPER_TOP);
    __builtin_memcpy(&word, (char *)r + r->sp_offset + offset, size);
    return word;
}

static void init_guest(struct result *r, unsigned sr)
{
    *r = (struct result){.sr = SR_S, .enter = 1, .start_pc = 0x8000};
    for (unsigned i = 0; i < 256; ++i) r->vectors[i] = 0x20000 + i * 32;
    r->isp = guest(&r->supervisor[63]);
    r->sp_offset = SUPER_TOP;
    r->d0 = guest(r->vectors);
    execute(&cpu, load_vbr, r);
    assert(!r->vector && cpu.VBR == r->d0);
    r->sp_offset = sr & SR_S ? SUPER_TOP : USER_TOP;
    r->sr = swap_cv(sr);
    r->supervisor[63] = 0xdeadbeef;
    cpu.BUSCR = 0xa0000000;
}

static void step(struct result *r, block *fn)
{
    r->start_pc = r->pc;
    execute(&cpu, fn, r);
    assert(r->supervisor[63] == 0xdeadbeef);
}

static void check_entry(struct result *r, unsigned sr, unsigned type, unsigned pc)
{
    unsigned len = type >= 0x4000 ? 16 : type >= 0x2000 ? 12 : 8;
    assert(r->vector == type && r->pc == r->vectors[(type & 4095) / 4]);
    assert(r->sp_offset == SUPER_TOP - len);
    assert(frame_word(r, 0, 2) == sr && frame_word(r, 2, 4) == pc);
    assert(frame_word(r, 6, 2) == type);
    assert(swap_cv(r->sr) == ((sr | 0x2000) & ~0xc000));
    assert(cpu.BUSCR == 0x50000000);
    if (!(sr & SR_S)) assert(r->usp == guest(&r->stack[4]));
}

static void check_return(struct result *r, unsigned sr, unsigned pc)
{
    step(r, rte);
    assert(!r->vector && r->pc == pc && swap_cv(r->sr) == sr);
    assert(r->sp_offset == ((sr & SR_S) ? SUPER_TOP : USER_TOP));
    if (!(sr & SR_S)) assert(r->isp == guest(&r->supervisor[63]));
}

extern const unsigned stream_pc;
static void fault_returns(void)
{
    extern block fsin_disp, indexed, movep, plpa, retry_pc, skip_op, write_pcr_d1, float_add;
    struct result r;
    extern block mulu_pair, mulu_handler, write_sr, or_sr;
    init_guest(&r, SR_S);
    r.d0 = 0xffff;
    step(&r, write_sr);
    assert(!r.vector && r.sr == 0xb71f);
    init_guest(&r, SR_S);
    step(&r, or_sr);
    assert(!r.vector && r.sr == 0xb71f);

    init_guest(&r, 0);
    r.pc = 0x8400;
    r.d0 = 123;
    r.d1 = 456;
    step(&r, mulu_pair);
    check_entry(&r, 0, 244, 0x8400);
    assert(r.d0 == 123 && r.d1 == 456);
    step(&r, mulu_handler);
    check_return(&r, 0, 0x8404);
    assert(r.d0 == 123 * 456 && r.d1 == 0);

    block *faults[] = {illegal, rte, plpa, movep};
    unsigned types[] = {16, 32, 32, 244};
    for (int i = 0; i < 4; i++) {
        init_guest(&r, 0x9011);
        r.pc = 0x8040;
        step(&r, faults[i]);
        check_entry(&r, 0x9011, types[i], 0x8040);
        r.d0 = 0x8040 + (i == 3 ? 4 : 2);
        step(&r, skip_op);
        check_return(&r, 0x9011, r.d0);
    }
    init_guest(&r, SR_S | 0x11);
    r.pc = 0x8400;
    step(&r, trap0);
    uint32_t odd = 0x8765;
    __builtin_memcpy((char *)&r + r.sp_offset + 2, &odd, 4);
    step(&r, rte);
    assert(r.vector==0x200c && r.pc==r.vectors[3] && r.sp_offset==SUPER_TOP-20);
    assert(frame_word(&r,0,2)==(SR_S|0x11) && frame_word(&r,2,4)==r.vectors[32]);
    assert(frame_word(&r,8,4)==odd && frame_word(&r,14,4)==odd);

    /* All 16 format nibbles, all 256 vector offsets and both stack
     * selections. Bad frames must remain intact below the format trap. */
    for (unsigned fmt=0; fmt<16; ++fmt)
        for (unsigned vector=0; vector<256; ++vector)
            for (unsigned super=0; super<2; ++super) {
                init_guest(&r, SR_S);
                uint16_t type = (fmt<<12) | (vector<<2);
                uint16_t sr = (super ? SR_S : 0) | (vector&31) | ((vector&32) ? SR_M : 0);
                uint32_t pc = 0x8000 + vector*2;
                unsigned length = fmt==4 ? 16 : fmt==2 || fmt==3 ? 12 : 8;
                r.sp_offset -= length;
                r.pc = 0x9000;
                unsigned char *frame = (unsigned char *)&r + r.sp_offset;
                __builtin_memcpy(frame, &sr, 2);
                __builtin_memcpy(frame+2, &pc, 4);
                __builtin_memcpy(frame+6, &type, 2);
                r.usp = guest(&r.stack[4]);
                if (fmt==1 || fmt>4) {
                    step(&r, rte);
                    assert(r.vector==56 && r.pc==r.vectors[14] && r.sp_offset==SUPER_TOP-16);
                    assert(frame_word(&r, 2, 4)==0x9000 && frame_word(&r, 14, 2)==type);
                    step(&r, rte);
                    assert(r.pc==0x9000 && r.sp_offset==SUPER_TOP-8);
                    type &= 4095;
                    __builtin_memcpy(frame+6, &type, 2);
                }
                check_return(&r, sr, pc);
            }
    puts("8192 native RTE format, vector and stack combinations passed");

    for (unsigned i = 0; i < 2; i++) {
        init_guest(&r, 2);
        r.d0 = 4;
        r.pc = stream_pc;
        step(&r, i ? indexed : fsin_disp);
        check_entry(&r, 2, 0x202c, stream_pc + 6);
        assert(frame_word(&r, 8, 4) == guest(r.ram) + 12);
        check_return(&r, 2, stream_pc + 6);
    }
    init_guest(&r, SR_S);
    r.d1 = 2;
    step(&r, write_pcr_d1);
    r.pc = stream_pc;
    r.fp0 = 7;
    r.fp1 = 3;
    step(&r, float_add);
    check_entry(&r, SR_S, 0x402c, stream_pc + 4);
    assert(frame_word(&r, 8, 4) == 0 && frame_word(&r, 12, 4) == stream_pc);
    assert(r.fp0 == 7);
    r.d1 = 0;
    step(&r, write_pcr_d1);
    step(&r, retry_pc);
    check_return(&r, SR_S, stream_pc);
    step(&r, float_add);
    assert(!r.vector && r.fp0 == 10 && r.pc == stream_pc + 4);
    puts("Privilege, illegal, vector 61, invalid RTE recovery, indexed EA and DFP retry passed");
}

static void exception_roundtrips(void)
{
    struct result r;
    for (unsigned i = 0; i < 4096; ++i) {
        /* Every legal 060 SR, with and without reserved bits in the return frame. */
        unsigned sr = (i & 31) | ((i & 224) << 3) | ((i & 0xb00) << 4);
        init_guest(&r, sr);
        r.pc = 0x8000;
        step(&r, trap0);
        check_entry(&r, sr, 0x80, 0x8002);
        step(&r, handler); /* MOVEQ #123,D1 */
        assert(r.d1 == 123 && r.pc == r.vectors[32] + 2);
        unsigned handler_sr = r.sr;
        step(&r, trap1);
        assert(r.pc == r.vectors[33] && r.sp_offset == SUPER_TOP - 16);
        assert(frame_word(&r, 6, 2) == 0x84);
        step(&r, rte);
        assert(r.pc == r.vectors[32] + 4 && r.sr == handler_sr);
        if (i & 0x400) {
            uint16_t dirty = sr | 0x48e0;
            __builtin_memcpy((char *)&r + r.sp_offset, &dirty, 2);
        }
        check_return(&r, sr, 0x8002);
    }
    fault_returns();
    puts("4096 native nested TRAP/handler/RTE round trips passed");
}
#endif
