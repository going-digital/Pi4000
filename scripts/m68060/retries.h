/* SPDX-License-Identifier: MPL-2.0 */
static unsigned reject, accepted[M060_RETRIES][24], target;
static bool inject(void *bus,uint32_t pa,uint8_t *data,uint32_t n,bool write)
{
    if (write && pa>=target && pa<target+M060_RETRIES*128) {
        unsigned index=(pa-target)%128/4, level=(pa-target)/128;
        assert(n==4 && index<24);
        if (index==reject) return false;
        ++accepted[level][index];
    }
    return transfer_ram(bus,pa,data,n,write);
}

static void multi(unsigned p,unsigned level,unsigned size,unsigned count)
{
    struct m060_exec *e=&test_exec;
    m060_begin(e,&cpu);
    e->op=size==4 ? 0x48d0 : size==12 ? 0xf210 : 0xf620;
    uint8_t buf[16]={0};
    for (unsigned i=0;i<count;i++) {
        buf[0]=i+1;
        assert(m060_operand(e,p+128*level+i*size,buf,size,M060_WRITE));
    }
    cpu.PC+=4;
    assert(m060_finish(e));
}

static void retry_matrix(unsigned p)
{
    struct M68KState saved=cpu;
    struct m060_exec *e=&test_exec;
    target=5*p;
    e->mmu.transfer=inject;
    for (unsigned kind=0;kind<3;kind++) {
        unsigned size=kind==0 ? 4 : kind==1 ? 12 : 16;
        unsigned count=kind==0 ? 16 : kind==1 ? 8 : 1;
        for (unsigned pos=0;pos<size*count/4;pos++) {
            cpu=saved;
            __builtin_memset(accepted,0,sizeof accepted);
            for (unsigned pass=0;pass<2;pass++) {
                reject=pos;
                multi(p,0,size,count);
                assert(cpu.PC==0x8020 && (e->fslw&16) && e->depth==(pos!=0));
                assert(e->fault_address==p+pos*4/size*size);
                mapped_run(mmu_rte);
                assert(cpu.PC==saved.PC);
            }
            reject=99;
            multi(p,0,size,count);
            assert(!e->depth && !e->fslw);
            for (unsigned i=0;i<size*count/4;i++) assert(accepted[0][i]==1);
        }
    }
    cpu=saved;
    __builtin_memset(accepted,0,sizeof accepted);
    for (unsigned i=0;i<M060_RETRIES;i++) {
        reject=1+i%15;
        multi(p,i,4,16);
        assert(e->depth==i+1 && cpu.PC==0x8020);
    }
    reject=99;
    for (unsigned i=M060_RETRIES;i--;) {
        mapped_run(mmu_rte);
        multi(p,i,4,16);
        assert(!e->fslw && e->depth==i);
        for (unsigned j=0;j<16;j++) assert(accepted[i][j]==1);
    }
    assert(cpu.PC==saved.PC+4 && cpu.A[7].u32==saved.A[7].u32);
    e->mmu.transfer=transfer_ram;
    cpu=saved;
    __builtin_memset(physical_ram+target,0,p);
}
