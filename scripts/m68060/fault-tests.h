/* SPDX-License-Identifier: MPL-2.0 */
/* Inject a physical bus error after any accepted fragment of a split
 * store. Check the frame as bytes on the supervisor stack, not e->fslw. */
static struct {
    unsigned page, reject, accepted[6], reads[6];
} split_bus;
static bool split_transfer(void *bus,uint32_t pa,uint8_t *data,uint32_t n,bool write)
{
    unsigned p=split_bus.page;
    if((pa>=6*p-3 && pa<6*p) || (pa>=9*p && pa<9*p+3)) {
        if(pa==split_bus.reject) return false;
        unsigned offset=pa>=9*p ? pa-9*p+3 : pa-(6*p-3);
        assert(n==1 || n==2);
        if(!write) for(unsigned i=0;i<n;i++) ++split_bus.reads[offset+i];
        if(write) for(unsigned i=0;i<n;i++) {
            assert(offset+i<6 && !split_bus.accepted[offset+i]);
            ++split_bus.accepted[offset+i];
        }
    }
    return transfer_ram(bus,pa,data,n,write);
}

static void check_access_frame(unsigned p,unsigned va,unsigned status)
{
    unsigned frame=11*p-32;
    assert(cpu.PC==0x8020 && cpu.A[7].u32==5*p-32);
    assert(peek32(frame)>>16==0x11 && peek32(frame+2)==0x10020);
    assert(peek32(frame+6)>>16==0x4008 && peek32(frame+8)==va);
    if(peek32(frame+12)!=status) fprintf(stderr,"VA %08x FSLW %08x expected %08x\n",va,peek32(frame+12),status);
    assert(peek32(frame+12)==status);
}

static void fault_matrix(unsigned p)
{
    struct M68KState saved=cpu;
    struct m060_exec *e=&test_exec;
    uint8_t data[]={0x12,0x34,0x56,0x78};
    /* Bus codes consumed by MMULib. Keep independent expected words. */
    const unsigned sizes[]={1,2,4}, flags[]={0x00200000,0x00400000,0};
    for(unsigned k=0;k<3;k++) for(unsigned write=0;write<2;write++)
    for(unsigned offset=0;offset<sizes[k];offset++) {
        unsigned va=2*p-offset;
        unsigned status=(write ? 0x00810080 : 0x01010200) | flags[k];
        if(offset) status|=0x08000000;
        cpu=saved;
        desc_write(0,0x808,write ? 9*p+5 : 0);
        m060_flush(&e->mmu,true,true,0,false);
        m060_begin(e,&cpu);
        e->op=write ? 0x2080 : 0x2010;
        e->fetched=2;
        assert(!m060_operand(e,va,data,sizes[k],write ? M060_WRITE : M060_READ));
        cpu.D[3].u32^=1;
        cpu.A[0].u32+=sizes[k];
        cpu.PC+=2;
        assert(m060_finish(e));
        check_access_frame(p,va,status);
        assert(cpu.D[3].u32==saved.D[3].u32 && cpu.A[0].u32==saved.A[0].u32);
        mapped_run(mmu_rte);
        assert(cpu.PC==saved.PC && cpu.SR==saved.SR && !e->depth);
    }
    desc_write(0,0x808,9*p+1);
    m060_flush(&e->mmu,true,true,0,false);
    e->mmu.transfer=split_transfer;
    for(unsigned split=1;split<=3;split++) {
        unsigned va=2*p-split;
        unsigned beats[]={6*p-split,split==3 ? 6*p-1 : 9*p,split==1 ? 9*p+2 : 9*p};
        for(unsigned pos=0;pos<(split==2 ? 2 : 3);pos++) {
            cpu=saved;
            __builtin_memset(&split_bus,0,sizeof split_bus);
            split_bus.page=p;
            split_bus.reject=beats[pos];
            uint8_t result[4];
            for(unsigned j=0;j<4;j++)
                physical_ram[j<split ? 6*p-split+j : 9*p+j-split]=data[j];
            cpu.A[0].u32=va;
            for(unsigned pass=0;pass<2;pass++) {
                mapped_run(mmu_load);
                check_access_frame(p,va,pos ? 0x09010020 : 0x01010020);
                mapped_run(mmu_rte);
                assert(cpu.PC==saved.PC && cpu.A[0].u32==va);
            }
            split_bus.reject=0;
            struct result load=mapped_run(mmu_load);
            assert(cpu.PC==saved.PC+2 && load.d1==0x12345678 && !e->depth);
            for(unsigned j=0;j<4;j++)
                assert(split_bus.reads[3-split+j]==1);
            cpu=saved;
            split_bus.reject=beats[pos];
            for(unsigned pass=0;pass<3;pass++) {
                m060_begin(e,&cpu);
                e->op=0x2080;
                e->fetched=2;
                assert(m060_operand(e,va,data,4,M060_WRITE));
                cpu.PC+=2;
                assert(m060_finish(e));
                if(pass==2) break;
                check_access_frame(p,va,pos ? 0x08810010 : 0x00810010);
                assert(e->depth==(pos!=0));
                mapped_run(mmu_rte);
                assert(cpu.PC==saved.PC);
                if(pass==1) split_bus.reject=0;
            }
            assert(!e->depth && cpu.PC==saved.PC+2);
            m060_begin(e,&cpu);
            assert(m060_operand(e,va,result,4,M060_READ));
            assert(!__builtin_memcmp(result,data,4));
            for(unsigned i=0;i<4;i++) {
                assert(split_bus.accepted[3-split+i]==1);
                assert(physical_ram[i<split ? 6*p-split+i : 9*p+i-split]==data[i]);
            }
        }
    }
    /* A split word has two byte cycles. The first byte changes on the
     * bus after the fault and must come from the saved transfer. */
    cpu=saved;
    __builtin_memset(&split_bus,0,sizeof split_bus);
    split_bus.page=p;
    split_bus.reject=9*p;
    physical_ram[6*p-1]=0x55;
    physical_ram[9*p]=0x77;
    for(unsigned pass=0;pass<2;pass++) {
        uint8_t word[2]={0};
        m060_begin(e,&cpu);
        e->op=0x3010;
        e->fetched=2;
        bool ok=m060_operand(e,2*p-1,word,2,M060_READ);
        assert(ok==(pass==1));
        if(ok) cpu.PC+=2;
        assert(m060_finish(e));
        if(!pass) {
            check_access_frame(p,2*p-1,0x09410020);
            physical_ram[6*p-1]=0x66;
            split_bus.reject=0;
            mapped_run(mmu_rte);
        } else {
            assert(word[0]==0x55 && word[1]==0x77 && !e->depth);
            assert(split_bus.reads[2]==1 && split_bus.reads[3]==1);
        }
    }
    /* A partial read from a device must survive an IRQ between RTE and
     * retry. An edited PC or remapped source must discard stale bytes. */
    for(unsigned action=0;action<5;action++)
    for(unsigned level=1;level<=(action ? 1 : 7);level++) {
        cpu=saved;
        unsigned va=2*p-1;
        cpu.A[0].u32=va;
        desc_write(0,0x804,5*p+1);
        desc_write(0,0x808,9*p+1);
        desc_write(0,9*p,0x22334400);
        desc_write(0,12*p,0x66778800);
        physical_ram[6*p-1]=0x11;
        physical_ram[7*p-1]=0x99;
        m060_flush(&e->mmu,true,true,0,false);
        __builtin_memset(&split_bus,0,sizeof split_bus);
        split_bus.page=p;
        split_bus.reject=9*p+2;
        mapped_run(mmu_load);
        assert(e->depth==1 && e->retry[0].nread);
        check_access_frame(p,va,0x09010020);
        split_bus.reject=0;
        physical_ram[6*p-1]=0xaa;
        desc_write(0,9*p,0xbbccdd00);
        if(action==1) desc_write(0,0x804,6*p+1);
        if(action==2) desc_write(0,0x808,12*p+1);
        if(action==3) desc_write(0,11*p-30,saved.PC+2);
        if(action==4) desc_write(0,0x808,0);
        m060_flush(&e->mmu,true,true,0,false);
        mapped_run(mmu_rte);
        if(action==0) {
            desc_write(0,8*p+0x60+4*level,saved.PC);
            m060_begin(e,&cpu);
            assert(m060_interrupt(e,level));
            struct result irq=mapped_run(mmu_load);
            assert(irq.d1==0xaabbccdd && e->depth==1);
            cpu.A[0].u32=va;
            mapped_run(mmu_rte);
        }
        if(action==3) {
            assert(cpu.PC==saved.PC+2 && !e->depth);
            cpu.PC=saved.PC;
        }
        if(action==4) {
            mapped_run(mmu_load);
            check_access_frame(p,va,0x09010200);
            desc_write(0,0x808,9*p+1);
            m060_flush(&e->mmu,true,true,0,false);
            mapped_run(mmu_rte);
        }
        struct result retry=mapped_run(mmu_load);
        unsigned want[]={0x112233dd,0x99bbccdd,0x11667788,0xaabbccdd,0x112233dd};
        assert(retry.d1==want[action] && !e->depth && cpu.PC==saved.PC+2);
    }
    desc_write(0,0x804,5*p+1);
    physical_ram[6*p-1]=physical_ram[7*p-1]=0;
    desc_write(0,9*p,0);
    e->mmu.transfer=transfer_ram;
    cpu=saved;
    desc_write(0,0x808,9*p+5);
    m060_flush(&e->mmu,true,true,0,false);
    __builtin_memset(physical_ram+6*p-4,0,4);
    __builtin_memset(physical_ram+9*p,0,4);
}
