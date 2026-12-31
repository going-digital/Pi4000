/* SPDX-License-Identifier: MPL-2.0 */
/* Context A suspends with a pending arithmetic exception. Context B
 * overwrites the live EXCP state. Restore A and take its exception
 * exactly once, consume the frame, then RTE and retry the waiting op. */
static void pending_recovery(void)
{
    const uint64_t j=UINT64_C(1)<<63;
    for(unsigned vector=49;vector<=55;vector++)
    for(unsigned sign=0;sign<=0x8000;sign+=0x8000)
    for(unsigned mode=0;mode<4;mode++) {
        strict_reset();
        cpu.FPCR=0xff00|(mode<<4);
        unsigned op=0x0422;
        put_real(0,0x3fff|sign,j);
        switch(vector) {
        case 49: put_real(1,(0x3fff-70)|sign,j); break;
        case 50: put_real(1,0,0); op=0x0420; break;
        case 51: put_real(0,sign,j); put_real(1,0x3ffe,j); op=0x0423; break;
        case 52: put_real(0,sign,0); put_real(1,0,0); op=0x0420; break;
        case 53: put_real(0,0x7ffe|sign,j); put_real(1,0x4000,j); op=0x0423; break;
        case 54: put_real(1,0x7fff|sign,j|0x123456789ULL); break;
        case 55: put_real(1,sign,1); break;
        }
        fp_step(0xf200,op);
        assert(cpu.PC==0x4004 && cpu.FPIAR==0x4000 && cpu.FPFrame==0xe000);
        assert((cpu.FPException[0]&65535)==0xe000+vector-48);
        uint32_t frame[3];
        __builtin_memcpy(frame,cpu.FPException,sizeof frame);
        if(vector==54) assert(frame[1]==0x80000001 && frame[2]==0x23456789);
        mapped_run(mmu_save);
        assert(cpu.FPFrame==0x6000);
        for(unsigned i=0;i<3;i++) assert(peek32(0x8000+4*i)==frame[i]);
        struct M68KState task=cpu;
        cpu.PC=0x5000;
        cpu.A[0].u32=0x8040;
        put_real(0,0x3fff,j);
        put_real(1,0x7fff,j|0x7654321);
        fp_step(0xf200,0x0422);
        mapped_run(mmu_save);
        assert(peek32(0x8048)==0x7654321);
        cpu=task;
        __builtin_memset(cpu.FPException,0,sizeof frame);
        mapped_run(mmu_restore);
        assert(cpu.FPFrame==0xe000 && !cpu.FPActive);
        assert(!__builtin_memcmp(frame,cpu.FPException,sizeof frame));
        desc_write(0,0x2000+4*vector,0x6800);
        cpu.PC=0x4004;
        mapped_run(mmu_pending);
        assert(cpu.PC==0x6800 && peek32(0xfffa)==0x4004);
        assert((peek32(0xfffc)&65535)==4*vector);
        cpu.A[0].u32=0x8080;
        mapped_run(mmu_save);
        for(unsigned i=0;i<3;i++) assert(peek32(0x8080+4*i)==frame[i]);
        mapped_run(mmu_rte);
        assert(cpu.PC==0x4004 && cpu.A[7].u32==0x10000);
        put_real(0,0x3fff,j);
        put_real(1,0x3fff,j);
        fp_step(0xf200,0x0422);
        assert(cpu.PC==0x4008 && cpu.FPExp[0]==0x4000 && cpu.FPSig[0]==j);
        assert(cpu.FPFrame==0x6000);
    }
    puts("56 pending FP save, switch, restore, exception and RTE recoveries passed");
}

static unsigned fp_deny, fp_writes[3];
static bool fp_bus(void *bus,uint32_t pa,uint8_t *data,uint32_t n,bool write)
{
    if(pa==fp_deny) return false;
    if(write && pa>=0x8000 && pa<0x800c) {
        assert(n==4 && !(pa&3));
        fp_writes[(pa-0x8000)/4]++;
    }
    return transfer_ram(bus,pa,data,n,write);
}

/* A fault during a task switch must not discard a pending exception
 * or combine half of one EXCP frame with half of another. */
static void frame_restart(void)
{
    const uint32_t frame[]={0xffffe006,0x80123456,0x89abcdef};
    for(unsigned load=0;load<2;load++) for(unsigned slot=0;slot<3;slot++) {
        strict_reset();
        desc_write(0,0x2008,0x6000);
        for(unsigned i=0;i<3;i++) {
            fp_writes[i]=0;
            desc_write(0,0x8000+4*i,frame[i]);
            cpu.FPException[i]=frame[i]^(load ? 0x1234 : 0);
        }
        cpu.FPFrame=0xe000;
        test_exec.mmu.transfer=fp_bus;
        fp_deny=0x8000+slot*4;
        block *fn=load ? mmu_restore : mmu_save;
        mapped_run(fn);
        assert(cpu.PC==0x6000 && cpu.A[7].u32==0xfff0);
        assert(cpu.FPFrame==0xe000 && peek32(0xfff8)==fp_deny);
        for(unsigned i=0;i<3;i++) assert(cpu.FPException[i]==(frame[i]^(load ? 0x1234 : 0)));
        fp_deny=~0u;
        mapped_run(mmu_rte);
        assert(cpu.PC==0x4000);
        mapped_run(fn);
        assert(cpu.PC==0x4002 && !test_exec.depth);
        assert(cpu.FPFrame==(load ? 0xe000 : 0x6000));
        for(unsigned i=0;i<3;i++) {
            assert(fp_writes[i]==!load);
            assert(peek32(0x8000+4*i)==frame[i]);
            if(load) assert(cpu.FPException[i]==frame[i]);
        }
    }
    puts("6 faulted EXCP frame saves and restores recovered");
}
