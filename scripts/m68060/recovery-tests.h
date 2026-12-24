/* SPDX-License-Identifier: MPL-2.0 */
#include <stdlib.h>
/* A fresh user mapping in a different root slot from the supervisor
 * vector table and stack. Count individual bytes accepted by the bus. */
static struct {
    uint32_t pa[4], deny;
    unsigned accepted[4];
    bool store;
} recovery_bus;

static bool recovery_transfer(void *bus,uint32_t pa,uint8_t *data,uint32_t n,bool write)
{
    if(pa==recovery_bus.deny) return false;
    for(unsigned i=0;i<4;i++)
        if(recovery_bus.pa[i]-pa<n) {
            assert(write==recovery_bus.store);
            assert(++recovery_bus.accepted[i]==1);
        }
    return transfer_ram(bus,pa,data,n,write);
}

static uint32_t recovery_draw(uint32_t *state)
{
    *state^=*state<<13;
    *state^=*state>>17;
    *state^=*state<<5;
    return *state;
}

static void recovery_matrix(unsigned p)
{
    struct m060_exec *e=&test_exec;
    struct M68KState saved=cpu;
    static uint8_t original[sizeof physical_ram];
    __builtin_memcpy(original,physical_ram,sizeof original);
    uint32_t seed=68060+p;
    e->mmu.transfer=recovery_transfer;
    for(unsigned trial=0;trial<16384;trial++) {
        cpu=saved;
        uint32_t bits=recovery_draw(&seed);
        unsigned root=1+recovery_draw(&seed)%127, ptr=recovery_draw(&seed)%128;
        unsigned index=recovery_draw(&seed)%(262144/p-1);
        uint32_t page=(root<<25)|(ptr<<18)|(index*p);
        unsigned split=1+bits%3, va=page+p-split, kind=trial%8;
        unsigned a=(11+((bits>>8)%4))*p, b=(11+((bits>>12)%4))*p;
        unsigned leaf=0xc00+index*4, second=(bits&8) ? 0xe00 : leaf+4;
        bool fetch=kind==7, store=kind==4 || kind==5 || kind==6 || (!fetch && (bits&16));
        if(fetch) { split=2; va=page+p-2; }
        desc_write(0,0x200+4*root,kind==0 ? 0 : 0xa02);
        desc_write(0,0xa00+4*ptr,kind==1 ? 0 : kind==4 ? 0xc06 : 0xc02);
        desc_write(0,leaf,a+1);
        if(second!=leaf+4) desc_write(0,leaf+4,second+2);
        desc_write(0,second,kind==2 || fetch ? 0 : b+1+(kind==3 ? 128 : kind==5 ? 4 : 0));
        m060_flush(&e->mmu,true,true,0,false);
        __builtin_memset(&recovery_bus,0,sizeof recovery_bus);
        recovery_bus.store=store;
        recovery_bus.deny=kind==6 ? b : UINT32_MAX;
        const uint8_t expected[]={0x12,0x34,0x56,0x78};
        for(unsigned j=0;j<4;j++) {
            unsigned pa=j<split ? a+p-split+j : b+j-split;
            recovery_bus.pa[j]=pa;
            physical_ram[pa]=store ? 0xcc : expected[j];
        }
        unsigned length=0;
        if(fetch) {
            cpu.PC=va;
            desc_write(0,a+p-2,0x203c0000);
            desc_write(0,b,bits);
            m060_begin(e,&cpu);
            assert(!m060_fetch(e,&length,M68K_GetMoveLength));
            assert(m060_finish(e));
        } else {
            cpu.A[0].u32=va;
            mapped_run(store ? mmu_store : mmu_load);
            assert(cpu.A[0].u32==va);
        }
        unsigned cause=(unsigned[]){0x1000,0x800,0x200,0x100,0x80,0x80,16,0x200}[kind];
        unsigned status=(fetch ? 0x01428000 : store ? 0x00810000 : 0x01010000) |
            ((kind==0 || kind==1 || kind==4) ? 0 : 0x08000000) | cause;
        unsigned frame=11*p-32;
        if(cpu.PC!=0x8020 || peek32(frame+12)!=status || peek32(frame+8)!=va) {
            fprintf(stderr,"recovery p=%u trial=%u va=%08x fslw=%08x expected=%08x\n",
                    p,trial,va,peek32(frame+12),status);
            abort();
        }
        for(unsigned j=0;j<4;j++)
            assert(recovery_bus.accepted[j]==((kind==6 || fetch) && j<split));
        desc_write(0,0x200+4*root,0xa02);
        desc_write(0,0xa00+4*ptr,0xc02);
        desc_write(0,second,b+1);
        recovery_bus.deny=UINT32_MAX;
        m060_flush(&e->mmu,false,true,page,false);
        m060_flush(&e->mmu,false,true,page+p,false);
        mapped_run(mmu_rte);
        assert(cpu.PC==(fetch ? va : saved.PC) && cpu.SR==saved.SR);
        if(fetch) {
            /* Instruction fetch is repeatable. Data device writes are not. */
            recovery_bus.accepted[0]=recovery_bus.accepted[1]=0;
            m060_begin(e,&cpu);
            assert(m060_fetch(e,&length,M68K_GetMoveLength) && length==6);
            assert(m060_window(e,va+2,4)==bits);
        } else {
            struct result r=mapped_run(store ? mmu_store : mmu_load);
            assert(cpu.PC==saved.PC+2 && cpu.A[0].u32==va+4);
            if(!store) assert(r.d1==0x12345678);
        }
        assert(!e->fslw && !e->depth && !e->halted);
        for(unsigned j=0;j<4;j++) {
            assert(recovery_bus.accepted[j]==1);
            if(!fetch) assert(physical_ram[recovery_bus.pa[j]]==expected[j]);
        }
        desc_write(0,0x200+4*root,0);
    }
    e->mmu.transfer=transfer_ram;
    /* The format word of a user return frame lives on the next stack
     * page. Repair it in the nested handler, then execute both RTEs. */
    for(unsigned n=2;n<=6;n+=2) {
        cpu=saved;
        cpu.ISP.u32=5*p+8-n;
        desc_write(0,0x814,12*p+129);
        desc_write(0,8*p+0x80,0x9000);
        m060_flush(&e->mmu,true,true,0,false);
        m060_begin(e,&cpu);
        e->exception=0x80;
        assert(m060_finish(e) && cpu.A[7].u32==5*p-n);
        desc_write(0,0x814,0);
        m060_flush(&e->mmu,false,true,5*p,true);
        mapped_run(mmu_rte);
        assert(cpu.PC==0x8020 && (e->fslw&0x200) && cpu.A[7].u32==5*p-n-16);
        assert(peek32(11*p-n-14)==0x9000);
        desc_write(0,0x814,12*p+129);
        m060_flush(&e->mmu,false,true,5*p,true);
        mapped_run(mmu_rte);
        assert(cpu.PC==0x9000 && cpu.A[7].u32==5*p-n);
        mapped_run(mmu_rte);
        assert(cpu.PC==saved.PC && cpu.SR==saved.SR && cpu.ISP.u32==5*p+8-n);
        assert(cpu.A[7].u32==saved.USP.u32);
    }
    __builtin_memcpy(physical_ram,original,sizeof original);
    m060_flush(&e->mmu,true,true,0,false);
    cpu=saved;
    printf("%u-byte pages: 16384 mapping faults, repairs and retries passed\n",p);
}
