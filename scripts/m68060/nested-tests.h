/* SPDX-License-Identifier: MPL-2.0 */
/* Enter a real deferred FP exception, nest an IRQ and force an access
 * error on a supervisor read by RTE. Only the original frame is denied. */
static unsigned denied, hits;
static bool deny_frame(void *bus,uint32_t pa,uint8_t *bytes,uint32_t n,bool write)
{
    if(!write && pa<=denied && denied-pa<n) {
        ++hits;
        return false;
    }
    return transfer_ram(bus,pa,bytes,n,write);
}

static void nested_fp(void)
{
    struct m060_exec *e=&test_exec;
    unsigned cases=0;
    for(unsigned level=1;level<=7;level++)
    for(unsigned mode=0;mode<4;mode++)
    for(unsigned byte=0;byte<16;byte++)
    for(unsigned top=0xfffa;top<=0x10006;top+=2) {
        strict_reset();
        unsigned sr=(mode&1 ? SR_S : 0)|(mode&2 ? SR_M : 0)|0x15;
        cpu.SR=sr;
        cpu.ISP.u32=top;
        cpu.USP.u32=0xd000;
        cpu.A[7].u32=sr&SR_S ? top : cpu.USP.u32;
        cpu.FPCR=X_INEX;
        cpu.FP[0].d=1;
        cpu.FP[1].d=0x1p-65;
        desc_write(0,0x2000+49*4,0x6000);
        desc_write(0,0x2060+4*level,0x7000);
        desc_write(0,0x2008,0x6800);
        fp_step(0xf200,0x0422);
        assert(cpu.FPFrame==0xe000 && cpu.FPIAR==0x4000);
        mapped_run(mmu_pending);
        assert(cpu.PC==0x6000 && cpu.A[7].u32==top-8);
        m060_begin(e,&cpu);
        assert(m060_interrupt(e,level) && cpu.PC==0x7000);
        unsigned frame=top-16;
        assert(cpu.A[7].u32==frame && peek32(frame+2)==0x6000);
        uint8_t original[16];
        __builtin_memcpy(original,physical_ram+frame,sizeof original);
        /* Fault either the IRQ return or the subsequent FP return. */
        unsigned retry=0x7000, length=16;
        if(byte>=8) {
            mapped_run(mmu_rte);
            frame+=8;
            length=8;
            retry=0x6000;
            assert(cpu.PC==retry && cpu.A[7].u32==frame);
        }
        denied=frame+(byte&7);
        hits=0;
        e->mmu.transfer=deny_frame;
        mapped_run(mmu_rte);
        e->mmu.transfer=transfer_ram;
        assert(hits && e->fslw && cpu.PC==0x6800 && cpu.A[7].u32==frame-16);
        assert(peek32(frame-14)==retry && peek32(frame-10)>>16==0x4008);
        assert(!__builtin_memcmp(original+16-length,physical_ram+frame,length));
        mapped_run(mmu_rte);
        assert(cpu.PC==retry && cpu.A[7].u32==frame);
        if(byte<8) mapped_run(mmu_rte);
        assert(cpu.PC==0x6000 && cpu.A[7].u32==top-8);
        mapped_run(mmu_rte);
        assert(cpu.PC==0x4004 && cpu.SR==sr && ((sr&SR_S) || cpu.ISP.u32==top));
        assert(cpu.A[7].u32==(sr&SR_S ? top : 0xd000));
        assert(cpu.FPFrame==0xe000 && cpu.FPIAR==0x4000 && (cpu.FPSR&X_INEX));
        assert(!e->halted && !e->depth);
        cases++;
    }
    printf("Nested FP, IRQ and RTE bus recovery: %u cases passed\n",cases);
}
