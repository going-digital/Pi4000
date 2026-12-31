/* SPDX-License-Identifier: MPL-2.0 */
#include <stdlib.h>
static unsigned stress_seed=68060;
static unsigned draw(void)
{
    stress_seed ^= stress_seed<<13;
    stress_seed ^= stress_seed>>17;
    stress_seed ^= stress_seed<<5;
    return stress_seed;
}

static void stack_updates(void)
{
    for (unsigned mode=0;mode<4;mode++) {
        strict_reset();
        cpu.SR=(mode&1 ? SR_S : 0)|(mode&2 ? SR_M : 0);
        cpu.USP.u32=0xe000;
        cpu.A[7].u32=mode&1 ? 0x10000 : 0xe000;
        unsigned top=cpu.A[7].u32;
        put_real(0,0x3fff,0x8000000000000001ULL);
        fp_step(0xf227,0x6800); /* FMOVE.X FP0,-(A7) */
        assert(cpu.A[7].u32==top-12);
        assert((mode&1 ? cpu.ISP.u32 : cpu.USP.u32)==top-12);
        fp_step(0xf21f,0x4880); /* FMOVE.X (A7)+,FP1 */
        assert(cpu.A[7].u32==top && cpu.FPSig[1]==cpu.FPSig[0]);
        assert(cpu.ISP.u32==0x10000 && cpu.USP.u32==0xe000);
    }
}

/* Inject autovectors while other frames are active. Exercise the real
 * emitted RTE and check every stacked PC, SR and exception offset. */
static void irq_round(void)
{
    strict_reset();
    struct m060_exec *e=&test_exec;
    cpu.PC=draw()&0xfffe;
    cpu.SR=draw() & (SR_S|SR_M|SR_IPL|31);
    cpu.USP.u32=0xd000;
    if (!(cpu.SR&SR_S)) cpu.A[7].u32=cpu.USP.u32;
    unsigned pc[10],sr[10],sp[10],depth=0;
    desc_write(0,0xff00,0x51a0babe);
    desc_write(0,0x10000,0x70c0ffee);
    for (unsigned j=0;j<10;j++) {
        unsigned level=draw()%8;
        bool trap=!(draw()%4);
        pc[depth]=cpu.PC;
        sr[depth]=cpu.SR;
        sp[depth]=cpu.A[7].u32;
        unsigned vector=trap ? 32+draw()%16 : 24+level;
        desc_write(0,cpu.VBR+vector*4,0x6000+vector*4);
        m060_begin(e,&cpu);
        if (trap) {
            e->exception=vector*4;
            assert(m060_finish(e));
        } else {
            bool accepted=level==7 || level>((cpu.SR&SR_IPL)>>SRB_IPL);
            assert(m060_interrupt(e,level)==accepted);
            if (!accepted) {
                assert(cpu.PC==pc[depth] && cpu.SR==sr[depth] && cpu.A[7].u32==sp[depth]);
                continue;
            }
            assert((cpu.SR&SR_IPL)==level<<SRB_IPL);
        }
        unsigned frame=0x10000-(depth+1)*8;
        assert(cpu.A[7].u32==frame && cpu.PC==0x6000+vector*4);
        assert(peek32(frame)>>16==sr[depth] && peek32(frame+2)==pc[depth]);
        assert(peek32(frame+4)%65536==vector*4);
        depth++;
    }
    while (depth) {
        --depth;
        mapped_run(mmu_rte);
        assert(cpu.PC==pc[depth] && cpu.SR==sr[depth] && cpu.A[7].u32==sp[depth]);
    }
    assert(peek32(0xff00)==0x51a0babe && peek32(0x10000)==0x70c0ffee);
}

extern block mmu_save_control, mmu_load_control;
static void switch_round(void)
{
    strict_reset();
    unsigned base=0x8000+256*(draw()%8);
    uint32_t pc=cpu.PC, flags=draw()&0xff;
    cpu.FPCR=X_DZ | ((draw()%4)<<4);
    cpu.FPSR=flags;
    uint64_t j=UINT64_C(1)<<63;
    for (unsigned k=0;k<8;k++) put_real(k,0x4000+k,j|draw()|1);
    put_real(1,0,0);
    fp_step(0xf200,0x0420); /* FDIV FP1,FP0 */
    assert(cpu.FPFrame==0xe000 && cpu.FPIAR==pc && (cpu.FPSR&X_DZ));
    struct M68KState waiting=cpu;
    /* Interrupt a pending FP exception. The handler saves EXCP first,
     * then saves the control and data registers into separate areas. */
    unsigned level=1+draw()%7;
    desc_write(0,cpu.VBR+0x60+4*level,0x5000);
    m060_begin(&test_exec,&cpu);
    assert(m060_interrupt(&test_exec,level));
    cpu.A[0].u32=base;
    mapped_run(mmu_save);
    assert(peek32(base)==waiting.FPException[0] && cpu.FPFrame==0x6000);
    cpu.A[0].u32=base+16;
    mapped_run(mmu_save_control);
    assert(peek32(base+16)==waiting.FPCR && peek32(base+20)==waiting.FPSR);
    assert(peek32(base+24)==waiting.FPIAR);
    cpu.A[0].u32=base+32;
    fp_step(0xf210,0xf0ff);
    /* Another task starts from NULL, uses the FPU, then yields. */
    cpu.A[0].u32=base+144;
    desc_write(0,base+144,0);
    mapped_run(mmu_restore);
    assert(!cpu.FPFrame && !cpu.FPValid && !cpu.FPCR && !cpu.FPSR && !cpu.FPIAR);
    put_real(0,0x3fff,j);
    put_real(1,0x4000,j);
    fp_step(0xf200,0x422);
    assert(cpu.FP[0].d==3);
    cpu.A[0].u32=base+32;
    fp_step(0xf210,0xd0ff);
    cpu.A[0].u32=base+16;
    mapped_run(mmu_load_control);
    cpu.A[0].u32=base;
    mapped_run(mmu_restore);
    assert(cpu.FPFrame==0xe000 && !cpu.FPActive);
    assert(cpu.FPCR==waiting.FPCR && cpu.FPSR==waiting.FPSR && cpu.FPIAR==pc);
    for (unsigned k=0;k<8;k++) {
        assert(cpu.FPExp[k]==waiting.FPExp[k] && cpu.FPSig[k]==waiting.FPSig[k]);
    }
    mapped_run(mmu_rte);
    assert(cpu.PC==pc+4 && cpu.A[7].u32==0x10000);
    desc_write(0,cpu.VBR+50*4,0x6000);
    mapped_run(mmu_pending);
    assert(cpu.PC==0x6000 && peek32(0xfffa)==pc+4 && cpu.FPIAR==pc);
    mapped_run(mmu_save);
    mapped_run(mmu_rte);
    assert(cpu.PC==pc+4 && cpu.FPFrame==0x6000);
    /* DFP must win before another operation changes the FP state. */
    cpu.PCR|=1u<<M060_DFP_BIT;
    cpu.FPActive=0;
    desc_write(0,cpu.VBR+44,0x7000);
    mapped_run(mmu_pending);
    assert(cpu.PC==0x7000 && peek32(0xfff6)>>16==0x402c);
    assert(peek32(0xfff2)==pc+8 && !peek32(0xfff8) && peek32(0xfffc)==stream_pc);
    /* Guest handler retries the faulting instruction, relocating the
     * generator's embedded stream address into our guest arena. */
    desc_write(0,0xfff2,pc+4);
    cpu.PCR&=~(1u<<M060_DFP_BIT);
    mapped_run(mmu_rte);
    assert(cpu.PC==pc+4);
    fp_step(0xf200,0x422);
    assert(cpu.PC==pc+8 && cpu.FPSig[0]==waiting.FPSig[0]);
}

static void trace_round(void)
{
    strict_reset();
    struct m060_exec *e=&test_exec;
    unsigned status=draw() & (SR_M|SR_IPL|31);
    cpu.SR|=SR_T1;
    cpu.USP.u32=0xd000;
    cpu.INTF.ARM=1;
    desc_write(0,0x2024,0x5000);
    desc_write(0,0x207c,0x6000);
    desc_write(0,0x4000,0x4e720000|status);
    m060_begin(e,&cpu);
    assert(!m060_dispatch(e,&test_slot,decode_test,test_publish));
    assert(m060_finish(e) && e->inhibit_irq && cpu.PC==0x5000);
    assert(peek32(0xfff4)>>16==status && peek32(0xfff6)==0x4004 && peek32(0xfffc)==0x4000);
    /* Complete only the first handler instruction before polling again. */
    m060_begin(e,&cpu);
    cpu.PC+=2;
    assert(m060_finish(e) && !e->inhibit_irq && cpu.INTF.ARM);
    m060_begin(e,&cpu);
    assert(m060_interrupt(e,7) && cpu.PC==0x6000);
    mapped_run(mmu_rte);
    assert(cpu.PC==0x5002);
    mapped_run(mmu_rte);
    assert(cpu.PC==0x4004 && cpu.SR==status && cpu.A[7].u32==0xd000);
    /* A damaged frame must be recoverable without consuming it. */
    strict_reset();
    desc_write(0,0x2038,0x6800);
    desc_write(0,0x10000,0x20000000);
    desc_write(0,0x10002,0x7000);
    desc_write(0,0x10006,0xf080cafe);
    mapped_run(mmu_rte);
    assert(cpu.PC==0x6800 && cpu.A[7].u32==0xfff8 && peek32(0x10006)==0xf080cafe);
    desc_write(0,0x10006,0x0080cafe);
    mapped_run(mmu_rte);
    assert(cpu.PC==0x4000 && cpu.A[7].u32==0x10000);
    mapped_run(mmu_rte);
    assert(cpu.PC==0x7000 && cpu.A[7].u32==0x10008);
}

static void stress_tests(void)
{
    stack_updates();
    const char *value=getenv("M68060_SOAK_SECONDS");
    unsigned long seconds=0;
    if (value) {
        char *end;
        seconds=strtoul(value,&end,10);
        assert(*value && !*end && seconds<=86400);
    }
    time_t start=time(NULL);
    uint64_t rounds=0;
    do {
        for (unsigned i=0;i<4096;i++) {
            irq_round();
            switch_round();
            trace_round();
        }
        rounds+=4096;
    } while (difftime(time(NULL),start)<seconds);
    printf("060 %" PRIu64 " rounds of nested IRQ, FP task switching, DFP, traced STOP and stack recovery passed\n",rounds);
}
