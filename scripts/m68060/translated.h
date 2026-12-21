/* SPDX-License-Identifier: MPL-2.0 */
#include "m060_arm.h"
extern block mmu_tcr, mmu_store, mmu_load, mmu_rte, mmu_fp;
extern block mmu_movem, mmu_fmovem, mmu_move16, mmu_tas, mmu_cas;
bool m060_running;
static struct m060_exec test_exec;
#define ICACHE 0
#define cache_read_16(type, address) m060_window(&test_exec, address, 2)
#include "move-length.inc"
#undef cache_read_16
#undef ICACHE

static uint8_t physical_ram[16*8192];

static unsigned device_writes;
static bool reject_second;
static bool transfer_ram(void *bus, uint32_t pa, uint8_t *p, uint32_t n, bool write)
{
    if (pa==0xdff184 && write && n==4) return !reject_second;
    if (pa==0xdff180 && write && n==4) {
        ++device_writes;
        return true;
    }
    if (pa > sizeof physical_ram - n) return false;
    if (write) __builtin_memcpy(physical_ram+pa, p, n);
    else __builtin_memcpy(p, physical_ram+pa, n);
    return true;
}

static uint32_t peek32(unsigned a)
{
    uint8_t *p = physical_ram+a;
    return (uint32_t)p[0]<<24 | p[1]<<16 | p[2]<<8 | p[3];
}

static bool desc_read(void *b, uint32_t a, uint32_t *v)
{
    if (a > sizeof physical_ram - 4) return false;
    *v = peek32(a);
    return true;
}

static bool desc_write(void *b, uint32_t a, uint32_t v)
{
    uint8_t p[] = {v>>24, v>>16, v>>8, v};
    return transfer_ram(b, a, p, 4, true);
}

void m060_service(struct m060_regs *regs, uint32_t op)
{
    m060_armop(&test_exec, regs, op);
}

static struct result mapped_run(block *fn)
{
    m060_begin(&test_exec, &cpu);
    struct result r = {.enter=2, .d0=0x12345678, .a0=cpu.A[0].u32, .fp0=7,
        .sp_offset=cpu.A[7].u32, .start_pc=cpu.PC, .sr=swap_cv(cpu.SR),
        .usp=cpu.USP.u32, .isp=cpu.ISP.u32};
#ifdef CM5_STRICT_FP
    extern block mmu_save, mmu_restore;
    test_exec.op = fn==mmu_save ? 0xf310 : fn==mmu_restore ? 0xf350 :
                   fn==mmu_rte ? 0x4e73 : 0xf200;
    r.fpcr=cpu.FPCR;
    r.fpsr=cpu.FPSR;
    r.fpiar=cpu.FPIAR;
    r.fp0=cpu.FP[0].d;
    r.fp1=cpu.FP[1].d;
    for (unsigned i=2;i<8;i++) r.fp2_7[i-2]=cpu.FP[i].d;
#else
    r.fp1=2;
    if(fn==mmu_store || fn==mmu_load) test_exec.fetched=2;
    test_exec.op = fn==mmu_store ? 0x20c0 : fn==mmu_load ? 0x2218 : fn==mmu_movem ? 0x48d0 : fn==mmu_fmovem ? 0xf210 :
                   fn==mmu_cas ? 0x0ed0 : fn==mmu_move16 ? 0xf620 : fn==mmu_tas ? 0x4ad0 : fn==mmu_rte ? 0x4e73 : 0;
#endif
    r.a5 = cpu.A[1].u32;
    r.d1 = 0xabcdef01;
    m060_running = true;
    execute(&cpu, fn, &r);
    m060_running = false;
    test_exec.exception = r.vector;
    test_exec.first = r.ea;
    if ((r.vector>>12)==4) {
        test_exec.second=r.ea;
        test_exec.first=r.frame_pc;
    }
#ifdef CM5_STRICT_FP
    cpu.FPCR=r.fpcr;
    cpu.FPSR=r.fpsr;
    cpu.FPIAR=r.fpiar;
    cpu.FP[0].d=r.fp0;
    cpu.FP[1].d=r.fp1;
    for (unsigned i=2;i<8;i++) cpu.FP[i].d=r.fp2_7[i-2];
#endif
    cpu.PC = r.pc;
    cpu.A[0].u32 = r.a0;
    cpu.A[7].u32 = r.sp_offset;
    cpu.USP.u32 = r.usp;
    cpu.ISP.u32 = r.isp;
    cpu.SR = swap_cv(r.sr);
    cpu.INTF.ARM = 1;
    assert(m060_finish(&test_exec));
    return r;
}

static unsigned publications, attempts;
static bool test_publish(struct m060_slot *slot, uint32_t pc)
{
    assert(slot->bytes==0 && pc==cpu.PC);
    publications++;
    return true;
}

static int contend(uint32_t pa, unsigned n, const uint8_t *old, const uint8_t *data)
{
    assert(n==1);
    if (!attempts++) physical_ram[pa] = 0x37;
    if (physical_ram[pa] != *old) return 0;
    physical_ram[pa] = *data;
    return 1;
}

static void transfer_faults(unsigned p)
{
    struct m060_exec *e = &test_exec;
    struct M68KState original = cpu;
    for (unsigned i = 0; i < 3; ++i) {
        block *fn = i==0 ? mmu_movem : i==1 ? mmu_fmovem : mmu_move16;
        unsigned split = i==0 ? 4 : i==1 ? 12 : 16;
        cpu = original;
        cpu.A[0].u32 = 2*p-split;
        cpu.A[1].u32 = 2*p;
        __builtin_memset(physical_ram+6*p-16, 0x5a, 16);
        __builtin_memset(physical_ram+9*p, 0xa5, 16);
        desc_write(0, 0x808, 9*p+5);
        m060_flush(&e->mmu, true, true, 0, false);
        mapped_run(fn);
        assert(cpu.PC==0x8020 && (e->fslw & 128) && cpu.A[0].u32==2*p-split);
        assert(peek32(6*p-split)==0x5a5a5a5a && peek32(9*p)==0xa5a5a5a5);
        desc_write(0, 0x808, 9*p+1);
        m060_flush(&e->mmu, true, true, 0, false);
        mapped_run(mmu_rte);
        assert(cpu.PC==original.PC);
        mapped_run(fn);
        assert(!e->fslw);
        if (!i) assert(peek32(6*p-4)==0x12345678 && peek32(9*p)==0xabcdef01);
        if (i==1) assert(peek32(6*p-12)==0x40010000 && peek32(9*p)==0x40000000);
        if (i==2) assert(!__builtin_memcmp(physical_ram+6*p-16, physical_ram+9*p, 16));
    }
    cpu = original;
    cpu.A[0].u32 = p;
    physical_ram[5*p] = 1;
    attempts = 0;
    e->compare_exchange = contend;
    mapped_run(mmu_tas);
    assert(attempts==2 && physical_ram[5*p]==0xb7);
    e->compare_exchange = 0;
    desc_write(0, 5*p, 0x12345678);
    mapped_run(mmu_cas);
    assert(peek32(5*p)==0xabcdef01 && (cpu.SR & SR_Z));
    assert(mapped_run(mmu_cas).d0==0xabcdef01 && !(cpu.SR & SR_Z));
    cpu.A[0].u32++;
    desc_write(0, 8*p+244, 0x8880);
    mapped_run(mmu_cas);
    assert(cpu.PC==0x8880 && peek32(5*p)==0xabcdef01);
    desc_write(0, 5*p, 0);
    cpu = original;
    desc_write(0, 0x808, 9*p+5);
    __builtin_memset(physical_ram+6*p-16, 0, 16);
    __builtin_memset(physical_ram+9*p, 0, 16);
    m060_flush(&e->mmu, true, true, 0, false);
}

static int decode_test(uint16_t *pc)
{
    if (test_exec.op==0x4e72) return 2;
    return M68K_GetMoveLength(pc);
}

static void gateway_tests(unsigned p)
{
    struct m060_exec *e = &test_exec;
    struct m060_regs r = {0};
    m060_begin(e, &cpu);
    /* Exercise the A64 addressing forms independently of the emitter's
     * choice of instruction for a particular 68k addressing mode. */
    for (unsigned shift=0; shift<4; ++shift) {
        unsigned n = 1u<<shift;
        uint64_t mask = UINT64_MAX >> (64-n*8);
        for (unsigned fp=0; fp<2; ++fp) {
            uint64_t *v = fp ? &r.fp[3][0] : &r.x[3];
            uint64_t expected = 0xfedcba9876543210ULL & mask;
            uint32_t op = (shift<<30) | (fp<<26) | (5<<5) | 3;
            r.x[5] = p+512;
            *v = expected;
            m060_armop(e, &r, op | 0x39000400); /* STR [X5,#size] */
            for (unsigned j=0; j<n; ++j)
                assert(physical_ram[5*p+512+n+j]==(uint8_t)(expected>>(8*(n-j-1))));
            *v = 0;
            r.x[6] = 1;
            m060_armop(e, &r, op | 0x38667800); /* LDR [X5,X6,LSL #shift] */
            assert(*v==expected);
            r.x[5] += 2*n;
            *v = 0;
            m060_armop(e, &r, op | 0x38400c00 | ((512-n)<<12));
            assert(*v==expected && r.x[5]==p+512+n);
            m060_armop(e, &r, op | 0x38000400 | (n<<12));
            assert(r.x[5]==p+512+2*n && !e->fslw && !e->halted);
        }
    }
    r.x[5] = p+512;
    for (unsigned i=0;i<32;i++) physical_ram[5*p+512+i]=i;
    m060_armop(e,&r,0xad400000 | (4<<10) | (5<<5) | 3); /* LDP Q3,Q4 */
    assert(!e->halted && r.fp[3][1]==0x0001020304050607ULL && r.fp[4][0]==0x18191a1b1c1d1e1fULL);
    r.x[5]+=32;
    m060_armop(e,&r,0xad000000 | (4<<10) | (5<<5) | 3);
    assert(!__builtin_memcmp(physical_ram+5*p+512,physical_ram+5*p+544,32));
    r.x[5]-=32;
    desc_write(0, 5*p+512, 0x80818283);
    m060_armop(e, &r, 0x39c000a3); /* LDRSB W3,[X5] */
    assert(r.x[3]==0xffffff80u);
    m060_armop(e, &r, 0x798000a3); /* LDRSH X3,[X5] */
    assert(r.x[3]==0xffffffffffff8081ULL);
    m060_armop(e, &r, 0xb98000a3); /* LDRSW X3,[X5] */
    assert(r.x[3]==0xffffffff80818283ULL);
    assert(m060_finish(e));
}

static void exception_tests(unsigned p)
{
    struct M68KState saved = cpu;
    struct m060_exec *e = &test_exec;
    unsigned sp = 5*p-16, end = 11*p-16;
    desc_write(0, 8*p+36, 0x8040);
    desc_write(0, 8*p+12, 0x8060);
    desc_write(0, 8*p+32, 0x8080);
    desc_write(0, 8*p+0x6c, 0x9000);
    desc_write(0, 8*p+0x80, 0x9020);
    cpu.SR = SR_T1|0x11;
    cpu.A[0].u32 = p;
    mapped_run(mmu_load);
    assert(cpu.PC==0x8040 && cpu.SR==0x2014 && e->inhibit_irq);
    assert(peek32(end-10)==saved.PC+2 && peek32(end-6)>>16==0x2024);
    assert(peek32(end-4)==saved.PC && cpu.ISP.u32==sp-12);
    /* A nested IRQ must not consume the trace frame. */
    m060_begin(e, &cpu);
    assert(m060_interrupt(e, 3) && cpu.PC==0x9000 && cpu.ISP.u32==sp-20);
    m060_begin(e, &cpu);
    assert(!m060_interrupt(e, 3) && !m060_interrupt(e, 2));
    mapped_run(mmu_rte);
    assert(cpu.PC==0x8040 && cpu.A[7].u32==sp-12);
    mapped_run(mmu_rte);
    assert(cpu.PC==saved.PC+2 && cpu.SR==0x8014 && cpu.A[7].u32==saved.USP.u32);
    /* Synchronous exceptions suppress trace. RTE restores T for the
     * following instruction, not for itself. */
    m060_begin(e, &cpu);
    e->exception = 0x80;
    assert(m060_finish(e) && cpu.PC==0x9020 && !e->inhibit_irq);
    mapped_run(mmu_rte);
    cpu.A[0].u32 = 2*p;
    mapped_run(mmu_store);
    assert(cpu.PC==0x8020 && !e->inhibit_irq && e->fslw);
    mapped_run(mmu_rte);
    assert(cpu.SR & SR_T1);
    struct m060_slot slot = {0};
    cpu.PC = p+128;
    publications = 0;
    for (int i=0; i<4; ++i) {
        desc_write(0, 5*p+128, i<2 ? 0x20c00000 : 0x22180000);
        m060_begin(e, &cpu);
        assert(m060_dispatch(e, &slot, decode_test, test_publish));
        assert(publications==(i<2 ? 1 : 2));
    }
    desc_write(0, 0x804, 6*p+1);
    desc_write(0, 6*p+128, 0x20c00000);
    m060_flush(&e->mmu, false, true, cpu.PC, false);
    m060_begin(e, &cpu);
    assert(m060_dispatch(e, &slot, decode_test, test_publish) && publications==3);
    desc_write(0, 0x804, 5*p+1);
    m060_flush(&e->mmu, true, true, 0, false);
    /* Write through a different logical alias of the executable page. */
    cpu.SR &= ~SR_T1;
    m060_begin(e,&cpu);
    assert(m060_dispatch(e,&slot,decode_test,test_publish) && publications==4);
    desc_write(0,0x808,5*p+1);
    uint8_t replacement[]={0x24,0x18};
    m060_begin(e,&cpu);
    assert(m060_operand(e,2*p+128,replacement,2,M060_WRITE) && m060_finish(e));
    m060_begin(e,&cpu);
    assert(m060_dispatch(e,&slot,decode_test,test_publish) && publications==5);
    cpu.SR |= SR_T1;
    assert(e->op==0x2418);
    desc_write(0,0x808,9*p+5);
    m060_flush(&e->mmu,true,true,0,false);
    cpu.PC++;
    m060_begin(e, &cpu);
    assert(!m060_dispatch(e, &slot, decode_test, test_publish));
    assert(m060_finish(e) && cpu.PC==0x8060 && peek32(end-4)==p+129);
    cpu.SR = SR_S|SR_T1;
    cpu.PC = p+128;
    cpu.A[7].u32 = cpu.ISP.u32 = sp;
    desc_write(0, 5*p+128, 0x4e720011);
    m060_begin(e, &cpu);
    assert(!m060_dispatch(e, &slot, decode_test, test_publish));
    assert(m060_finish(e) && cpu.PC==0x8040 && peek32(end-10)==p+132);
    assert(peek32(end-12)>>16==0x11 && cpu.USP.u32==saved.USP.u32);
    /* A translated RTE must preserve both the old frame and the
     * faulting instruction address when the return PC is odd. */
    cpu = saved;
    cpu.SR = SR_S|SR_M|17;
    cpu.A[7].u32 = cpu.ISP.u32 = sp-8;
    desc_write(0, end-8, 0);
    desc_write(0, end-6, 0x1235);
    desc_write(0, end-2, 0x00800000);
    mapped_run(mmu_rte);
    assert(cpu.PC==0x8060 && cpu.A[7].u32==sp-20);
    assert(peek32(end-18)==saved.PC && peek32(end-12)==0x1235);
    assert(peek32(end-6)==0x1235 && peek32(end-20)>>16==0x3011);
    cpu = saved;
    desc_write(0, 8*p+0xc4, 0x90c4);
    m060_begin(e, &cpu);
    e->op = 0xf210;
    uint8_t single[] = {0x3f,0x80,0,0};
    assert(m060_operand(e, p+96, single, 4, M060_WRITE));
    e->first = p+96;
    e->exception = 0x30c4;
    cpu.PC += 4;
    assert(m060_finish(e) && cpu.PC==0x90c4 && peek32(5*p+96)==0x3f800000);
    assert(peek32(end-4)==p+96 && peek32(end-10)==saved.PC+4);
    /* A failed trap vector read can still reach vector 2. */
    cpu = saved;
    cpu.VBR = 4*p-64;
    desc_write(0, 9*p-56, 0x8020);
    desc_write(0, 0x810, 0);
    m060_flush(&e->mmu, true, true, 0, false);
    /* Keep stack on a different page to distinguish a vector failure. */
    desc_write(0, 0x814, 10*p+129);
    cpu.ISP.u32 += p;
    m060_begin(e, &cpu);
    e->exception = 0x80;
    assert(m060_finish(e) && cpu.PC==0x8020 && e->fslw==0x01050200);
    assert(peek32(end-8)==4*p+64);
    desc_write(0, 0x810, 10*p+129);
    desc_write(0, 0x814, 0);
    m060_flush(&e->mmu, true, true, 0, false);
    cpu = saved;
}

#include "retries.h"
#include "recovery-tests.h"
#include "fault-tests.h"
#include "cache-tests.h"
static void translated_tests(void)
{
    struct M68KState saved = cpu;
    struct m060_exec *e = &test_exec;
    for (unsigned p = 4096; p <= 8192; p *= 2) {
        __builtin_memset(physical_ram, 0, sizeof physical_ram);
        *e = (struct m060_exec){.mmu = {.transfer=transfer_ram,
            .read32=desc_read, .write32=desc_write}};
        cpu = (struct M68KState){.URP=0x200, .SRP=0x400, .VBR=3*p,
            .TCR=p==4096 ? 0x8000 : 0xc000, .PC=0x10020, .SR=0x11, .DFC=1};
        cpu.A[0].u32 = 2*p-2;
        cpu.USP.u32 = cpu.A[7].u32 = p+64;
        cpu.ISP.u32 = 5*p-16;
        desc_write(0, 0x200, 0x602);
        desc_write(0, 0x400, 0x602);
        desc_write(0, 0x600, 0x802);
        desc_write(0, 0x804, 5*p+1);
        desc_write(0, 0x808, 9*p+5);
        desc_write(0, 0x80c, 8*p+129);
        desc_write(0, 0x810, 10*p+129);
        desc_write(0, 8*p+8, 0x8020);
        cache_matrix(p);
        code_aliases(p);
        recovery_matrix(p);
        retry_matrix(p);
        retry_mapping(p);
        fault_matrix(p);
        /* Flip TCR with a hot translation and vary DTT0 at both edges
         * of each 16 MiB region. ITT must remain independent. */
        uint32_t tcr=cpu.TCR, pa;
        for (unsigned i=0;i<256;i++) {
            cpu.TCR=tcr;
            m060_begin(e,&cpu);
            assert(!m060_translate(&e->mmu,p,false,false,false,&pa) && pa==5*p);
            cpu.TCR=0;
            cpu.DTT0=(i<<24)|0xc004;
            m060_begin(e,&cpu);
            uint32_t base=i<<24;
            for (unsigned j=0;j<4;j++) {
                uint32_t va=base+(uint32_t[]){-1,0,0xffffff,0x1000000}[j];
                assert(m060_translate(&e->mmu,va,false,false,true,&pa)==
                       (j==1 || j==2 ? M060_WRITE_PROTECT : M060_OK));
                assert(!m060_translate(&e->mmu,va,false,true,false,&pa) &&
                       !e->mmu.transparent && pa==va);
            }
            cpu.DTT0=0;
        }
        cpu.TCR=tcr;
        gateway_tests(p);
        exception_tests(p);
        transfer_faults(p);
        mapped_run(mmu_store);
        assert(cpu.INTF.ARM && cpu.PC==0x8020 && cpu.A[0].u32==2*p-2);
        assert(cpu.ISP.u32==5*p-32 && cpu.SR==0x2011);
        unsigned f = 11*p-32;
        assert(peek32(f)==0x00110001 && peek32(f+2)==0x10020);
        assert(peek32(f+6)>>16==0x4008 && peek32(f+8)==2*p-2);
        assert(peek32(f+12)==0x08810080 && !peek32(6*p-2) && !peek32(9*p));
        desc_write(0, 0x808, 9*p+1);
        m060_begin(e, &cpu);
        assert(m060_control(e, 0xf518));
        mapped_run(mmu_rte);
        assert(cpu.PC==0x10020 && cpu.SR==0x11 && cpu.ISP.u32==5*p-16);
        assert(cpu.A[7].u32==p+64);
        mapped_run(mmu_store);
        assert(cpu.A[0].u32==2*p+2 && peek32(6*p-2)==0x12340000);
        assert(peek32(9*p)==0x56780000);
        cpu.A[0].u32 = 2*p-2;
        assert(mapped_run(mmu_load).d1==0x12345678);
        cpu.A[0].u32 = p;
        desc_write(0, 5*p, 0x40080000);
        assert(mapped_run(mmu_fp).fp0==10);
        cpu.SR = SR_S;
        m060_begin(e, &cpu);
        desc_write(0, 0x804, 6*p+1);
        assert(m060_control(e, 0xf5c8) && cpu.A[0].u32==5*p);
        cpu.A[0].u32 = p;
        assert(m060_control(e, 0xf508));
        assert(m060_control(e, 0xf588) && cpu.A[0].u32==6*p);
        uint8_t ext[12] = {0x40, 0, 0, 0, 0xc0}, copy[12];
        assert(m060_extended(2*p-6, ext, M060_WRITE));
        assert(m060_extended(2*p-6, copy, M060_READ));
        assert(!__builtin_memcmp(ext, copy, 12));
        assert(mapped_run(mmu_tcr).pc && cpu.TCR==0x5678);
        cpu.TCR = p==4096 ? 0x8000 : 0xc000;
        cpu.PC = 2*p-4;
        cpu.SR = 0;
        /* Fetch an immediate across two pages using a stale data ATC
         * and a fresh instruction ATC, then rewrite the opcode. */
        desc_write(0, 0x804, 11*p+1);
        desc_write(0, 12*p-4, 0x203cfeed);
        desc_write(0, 9*p, 0x12345678);
        m060_begin(e, &cpu);
        unsigned bytes;
        assert(m060_fetch(e, &bytes, M68K_GetMoveLength) && bytes==6);
        struct m060_regs r = {0};
        r.x[REG_PC] = cpu.PC;
        m060_armop(e, &r, 0xb8402000 | (REG_PC<<5)); /* LDUR W0,[PC,#2] */
        assert(r.x[0]==0xfeed1234);
        m060_flush(&e->mmu, true, true, 0, false);
        desc_write(0, 0x804, 6*p+1);
        cpu.PC = 2*p-2;
        /* A new URP must invalidate the cached user instruction page. */
        cpu.URP = 0xa00;
        m060_begin(e, &cpu);
        assert(!m060_fetch(e, &bytes, M68K_GetMoveLength) && e->fslw==0x01429000);
        cpu.URP = 0x200;
        m060_begin(e, &cpu);
        assert(!m060_operand(e, 3*p, copy, 4, M060_READ) && e->fslw==0x01010100);
        m060_begin(e, &cpu);
        assert(!m060_operand(e, 3*p, copy, 1, M060_READ) && e->fslw==0x01210100);
        m060_begin(e, &cpu);
        assert(!m060_operand(e, 3*p, copy, 2, M060_READ) && e->fslw==0x01410100);
        cpu.DTT0 = 0xc004;
        m060_begin(e, &cpu);
        assert(!m060_operand(e, p, copy, 4, M060_WRITE) && e->fslw==0x00810088);
        cpu.DTT0 = 0;
        desc_write(0, 0x814, (0xdff180 & ~(p-1)) | 1);
        cpu.A[0].u32 = 5*p+(0xdff180 & (p-1));
        device_writes = 0;
        mapped_run(mmu_store);
        assert(device_writes==1 && !e->fslw);
        /* Inject a late device error. The first write must happen only
         * once even when the second callback fails twice. */
        cpu.A[0].u32 -= 4;
        device_writes = 0;
        reject_second = true;
        for (unsigned retry=0; retry<2; ++retry) {
            mapped_run(mmu_movem);
            assert(e->depth==1 && (e->fslw & 16) && device_writes==1);
            mapped_run(mmu_rte);
        }
        reject_second = false;
        mapped_run(mmu_movem);
        assert(device_writes==1 && !e->depth && !e->fslw);
        mapped_run(mmu_movem);
        assert(device_writes==2);
        desc_write(0, 8*p+0x6c, 0x9000);
        cpu.PC = 0x1000;
        m060_begin(e, &cpu);
        assert(m060_frame(e, 0x6c, 0, 0));
        assert(cpu.PC==0x9000 && cpu.ISP.u32==5*p-24 && cpu.SR & SR_S);
        mapped_run(mmu_rte);
        assert(cpu.PC==0x1000 && cpu.ISP.u32==5*p-16 && !(cpu.SR & SR_S));
        cpu.VBR = 7*p;
        cpu.PC = 2*p-2;
        cpu.SR = 0;
        desc_write(0, 0x808, 0);
        m060_begin(e, &cpu);
        desc_write(0, 7*p-2, 0x20c00000); /* MOVE.L D0,(A0)+ */
        assert(m060_fetch(e, &bytes, M68K_GetMoveLength) && bytes==2 && e->op==0x20c0);
        /* An illegal byte MOVEA and a line-F trap must not touch
         * the missing page even though their low bits resemble an EA. */
        desc_write(0, 7*p-2, 0x107c0000);
        struct m060_slot boundary={0};
        assert(!m060_dispatch(e,&boundary,M68K_GetMoveLength,test_publish));
        assert(e->exception==16 && !e->fslw && e->fetched==2);
        m060_begin(e,&cpu);
        desc_write(0, 7*p-2, 0xffff0000);
        assert(m060_fetch(e,&bytes,M68K_GetLineFLength) && bytes==2 && !e->fslw);
        m060_begin(e,&cpu);
        desc_write(0, 7*p-2, 0x203c0000); /* MOVE.L #imm,D0 */
        assert(!m060_fetch(e, &bytes, M68K_GetMoveLength));
        assert(e->fault_address==cpu.PC && e->fslw==0x09428200);
        assert(!m060_finish(e) && e->halted);
    }
    cpu = saved;
    puts("060 cache opcodes, CACR, 8192 generated code aliases and cross-page eviction passed");
    puts("060 gateway, MOVEM, FMOVEM, MOVE16, TAS, CAS, device retries, trace and nested IRQ passed");
    puts("68060 translated JIT: split fault, format-4 RTE, retry, FP, PLPA, PFLUSH, fetch, double fault passed");
}
