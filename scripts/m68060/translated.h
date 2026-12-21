/* SPDX-License-Identifier: MPL-2.0 */
#include "m060_arm.h"
extern block mmu_tcr, mmu_store, mmu_load, mmu_rte, mmu_fp;
static struct m060_exec test_exec;
#define ICACHE 0
#define cache_read_16(type, address) m060_window(&test_exec, address, 2)
#include "move-length.inc"
#undef cache_read_16
#undef ICACHE

static uint8_t physical_ram[16*8192];

static unsigned device_writes;
static bool transfer_ram(void *bus, uint32_t pa, uint8_t *p, uint32_t n, bool write)
{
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
    execute(&cpu, fn, &r);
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
        mapped_run(mmu_store);
        assert(cpu.INTF.ARM && cpu.PC==0x8020 && cpu.A[0].u32==2*p-2);
        assert(cpu.ISP.u32==5*p-32 && cpu.SR==0x2011);
        unsigned f = 11*p-32;
        assert(peek32(f)==0x00110001 && peek32(f+2)==0x10020);
        assert(peek32(f+6)>>16==0x4008 && peek32(f+8)==2*p-2);
        assert(peek32(f+12)==0x08c10080 && !peek32(6*p-2) && !peek32(9*p));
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
        assert(!m060_fetch(e, &bytes, M68K_GetMoveLength) && e->fslw==0x01229000);
        cpu.URP = 0x200;
        m060_begin(e, &cpu);
        assert(!m060_operand(e, 3*p, copy, 4, M060_READ) && e->fslw==0x01410100);
        cpu.DTT0 = 0xc004;
        m060_begin(e, &cpu);
        assert(!m060_operand(e, p, copy, 4, M060_WRITE) && e->fslw==0x00c10088);
        cpu.DTT0 = 0;
        desc_write(0, 0x814, (0xdff180 & ~(p-1)) | 1);
        cpu.A[0].u32 = 5*p+(0xdff180 & (p-1));
        device_writes = 0;
        mapped_run(mmu_store);
        assert(device_writes==1 && !e->fslw);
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
        desc_write(0, 7*p-2, 0x203c0000); /* MOVE.L #imm,D0 */
        assert(!m060_fetch(e, &bytes, M68K_GetMoveLength));
        assert(e->fault_address==cpu.PC && e->fslw==0x09228200);
        assert(!m060_finish(e) && e->halted);
    }
    cpu = saved;
    puts("68060 translated JIT: split fault, format-4 RTE, retry, FP, PLPA, PFLUSH, fetch, double fault passed");
}
