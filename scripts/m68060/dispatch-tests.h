/* SPDX-License-Identifier: MPL-2.0 */
#include <time.h>

/* One generated store per dispatch, as in the kernel MMU path. Keep the
 * instruction hot and the target disjoint, checking the final write. */
static void store_bench(void)
{
    const unsigned pc=0x10000, target=0x18000, count=500000;
    const unsigned ops[]={0x2080,0x2140,0x20bc};
    mode_blocks=0;
    cpu=(struct M68KState){.SR=0x2700,.PCR=M060_PCR_RESET,.TCR=0x8000,
                           .URP=0x200,.SRP=0x200};
    descriptor_write(NULL,0x200,0x602);
    descriptor_write(NULL,0x600,0x802);
    descriptor_write(NULL,0x800+4*(pc>>12),pc+1);
    descriptor_write(NULL,0x800+4*(target>>12),target+1);
    for(unsigned n=0;n<3;n++) {
        put_word(pc,ops[n]);
        descriptor_write(NULL,pc+2,0x00123456);
        cpu.A[0].u32=target;
        run_at(pc);
        for(unsigned trial=0;trial<7;trial++) {
            descriptor_write(NULL,target+(n==1 ? 18 : 0),0);
            clock_t start=clock();
            for(unsigned i=1;i<=count;i++) {
                cpu.D[0].u32=i;
                run_at(pc);
            }
            double ns=(clock()-start)*1e9/CLOCKS_PER_SEC/count;
            assert(cpu.PC==pc+2+n*2);
            assert(be(ram+target+(n==1 ? 18 : 0))==(n==2 ? 0x00123456 : count));
            printf("store %04x %.2f ns\n",ops[n],ns);
        }
    }
}

static unsigned fetches, decodes, publications, deny_word;

static bool count_fetch(void *bus,uint32_t addr,uint8_t *data,uint32_t size,bool write)
{
    assert(size==2 && !write && addr==cpu.PC+2*fetches);
    fetches++;
    return addr!=deny_word && transfer(bus,addr,data,size,write);
}

static int count_decode(uint16_t *pc)
{
    decodes++;
    return M68K_GetINSNLength(pc);
}

static bool count_publish(struct m060_slot *slot,uint32_t pc)
{
    (void)slot;
    assert(pc==cpu.PC);
    publications++;
    return true;
}

static void dispatch_tests(void)
{
    struct m060_slot slot={0};
    const unsigned pc=0x11ffc;
    cpu=(struct M68KState){.PC=pc,.SR=0x2700,.PCR=M060_PCR_RESET};
    host_exec.mmu.transfer=count_fetch;
    m060_compiling=true;
    /* An indexed MOVE at the page boundary. Alternate full and brief
     * extensions. Deny the third word on both a hot hit and a resize. */
    static const struct {
        unsigned op, ext, disp, deny, words, calls, pubs;
    } cases[]={
        {0x2180,0x0160,16,0,3,3,1},
        {0x2180,0x0160,16,0,3,0,1},
        {0x2180,0x0160,16,1,3,0,1},
        {0x2180,0x1000,16,1,2,1,2},
        {0x2180,0x1000,16,1,2,0,2},
        {0x2180,0x0160,16,1,3,1,2},
        {0x2180,0x0160,16,0,3,2,3},
        {0x2180,0x0160,32,0,3,1,4},
        {0x2080,0x0160,32,1,1,1,5},
    };
    for(unsigned i=0;i<sizeof cases/sizeof *cases;i++) {
        put_word(pc,cases[i].op);
        put_word(pc+2,cases[i].ext);
        put_word(pc+4,cases[i].disp);
        deny_word=cases[i].deny ? pc+4 : 0;
        fetches=decodes=0;
        m060_begin(&host_exec,&cpu);
        bool ok=m060_dispatch(&host_exec,&slot,count_decode,count_publish);
        bool fault=cases[i].deny && cases[i].words==3;
        assert(ok==!fault && !!host_exec.fslw==fault);
        assert(fetches==cases[i].words && decodes==cases[i].calls);
        assert(publications==cases[i].pubs);
        if(ok) assert(slot.bytes==2*fetches);
    }
    m060_compiling=false;
    host_exec.mmu.transfer=transfer;
    /* Hot extensions crossing a 16-byte line within ordinary RAM. A
     * displacement change, then a shorter encoding, must republish. */
    slot.bytes=0;
    publications=0;
    const unsigned at=0x1200e;
    put_word(at,0x2180);
    put_word(at+2,0x0160);
    put_word(at+4,16);
    for (unsigned i=0;i<5;i++) {
        if (i==2) put_word(at+4,32);
        if (i==3) put_word(at+2,0x1000);
        cpu.PC=at;
        m060_begin(&host_exec,&cpu);
        assert(m060_dispatch(&host_exec,&slot,count_decode,count_publish));
        assert(slot.bytes==(i<3 ? 6 : 4));
        assert(slot.lines[0]==0x12000 && slot.lines[1]==0x12010);
        assert(publications==(i<2 ? 1 : i==2 ? 2 : 3));
    }
    fprintf(stderr,"dispatch prefix, resize and fetch faults passed\n");
}
