// SPDX-License-Identifier: MPL-2.0
#include "h6.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

struct model {
    uint32_t reg[11], status, count, id, reads, limit;
    bool unlocked, stuck, mismatch, fault, stale;
    unsigned ram_size, trained, slots, addr[29], data[29];
};
static bool wp(void *c) { return !((struct model *)c)->unlocked; }

static uint32_t get(void *c, unsigned offset)
{
    struct model *m = c;
    if (offset==0) return 0x101;
    if (offset==4) return m->status;
    if (offset==0x34) return m->fault;
    assert(offset >= 0x400 && offset < 0x400+m->reg[8]);
    if ((m->reg[9]&255)==0x90) return offset==0x400 ? m->id : 0xff081676;
    return (m->reg[5] ^ (m->reg[6]<<12) ^ offset) ^
        (unsigned)(m->mismatch && m->reads==6);
}
static void set(void *c, unsigned offset, uint32_t value)
{
    struct model *m = c;
    assert(!m->unlocked);
    if (offset==4) {
        assert(value==2);
        if (!m->stale) m->status &= ~2u;
        return;
    }
    assert(offset==0x14 || offset==0x18 || offset==0x20 || offset==0x24 || offset==0x28);
    m->reg[offset/4]=value;
    if (offset!=0x24) return;
    ++m->count;
    if (value==0x04680090) {
        assert(!m->reg[5] && !m->reg[6] && m->reg[8]==8);
    } else {
        assert(value==0x05ec0000 && m->reg[10]==0x30);
        assert((m->reg[5]>>16)==(m->limit&65535) && m->reg[6]==(m->limit>>16));
        unsigned col=(m->reads++/2)*1024;
        assert((m->reg[5]&65535)==col && m->reg[8]==(col==2048 ? 64u : 1024u));
    }
    if (!m->stuck) m->status |= 2;
}
static unsigned train(void *c, const uint32_t *words)
{
    assert(words[1]==3);
    return ((struct model *)c)->trained;
}
static unsigned slot(struct model *m, unsigned offset)
{
    assert(offset < (512u<<20) && !(offset&3));
    offset %= m->ram_size;
    for (unsigned i=0; i<m->slots; ++i) if (m->addr[i]==offset) return i;
    assert(m->slots<29);
    m->addr[m->slots]=offset;
    return m->slots++;
}
static unsigned load(void *c, unsigned offset)
{
    struct model *m=c;
    return m->data[slot(m, offset)];
}
static void store(void *c, unsigned offset, unsigned v)
{
    struct model *m=c;
    m->data[slot(m, offset)]=v;
}
int main(int argc, char **argv)
{
    struct model m={.status=256, .id=0x1591dc98, .trained=512, .ram_size=512u<<20};
    struct dram_backend d={&m, wp, train, load, store};
    uint32_t p[27]={924,3,0x3b3bfb,0x31,0x30ea,0x02000000,[26]=0x80006003};
    if (argc==2) {
        FILE *f=fopen(argv[1],"rb");
        assert(f && fread(p, sizeof(p), 1, f)==1 && fgetc(f)==EOF);
        fclose(f);
    } else assert(argc==1);
    for (unsigned i=0;i<29;i++) m.data[i]=i+7;
    assert(h6_dram_stage(&d,p)==512 && m.slots==29);
    m.slots=0; m.ram_size>>=1;
    assert(!h6_dram_stage(&d,p));
    for (unsigned i=0;i<29;i++) assert(m.data[i]==i+7);
    m.ram_size<<=1;
    m.trained=1024;
    assert(!h6_dram_stage(&d,p));
    m.trained=512;
    p[4]=0x30fa; p[5]=0x04000000;
    assert(!h6_dram_stage(&d,p));
    puts("Simulated DRAM bounds, alias detection and restoration PASS");
    struct nfc n={&m,wp,get,set};
    struct raw_page out;
    for (unsigned block=0;block<4096;block++) {
        m.limit=block*64+63; m.reads=0;
        assert(h6_raw_page(&n,block,63,64,&out) && out.valid==2112 && m.reads==6);
        for (unsigned col=0;col<out.valid;col+=4) {
            unsigned got;
            memcpy(&got,out.bytes+col,4);
            assert(got==((m.limit<<16) ^ ((m.limit>>16)<<12) ^ (col&~1023u) ^ (0x400+(col%1024))));
        }
    }
    m.count=0;
    assert(!h6_raw_page(&n,4096,0,0,&out) && !h6_raw_page(&n,0,64,0,&out));
    assert(!h6_raw_page(&n,0,0,516,&out) && !h6_raw_page(&n,0,0,1,&out));
    m.unlocked=true; assert(!h6_identify(&n)); m.unlocked=false;
    m.fault=true; assert(!h6_identify(&n)); m.fault=false;
    m.status=264; assert(!h6_identify(&n));
    m.status=258; m.stale=true; assert(!h6_identify(&n)); m.stale=false;
    assert(m.count==0);
    m.stuck=true; assert(!h6_identify(&n)); m.stuck=false;
    m.id=0; assert(!h6_identify(&n)); m.id=0x1591dc98;
    m.limit=0; m.reads=0; m.mismatch=true;
    assert(!h6_raw_page(&n,0,0,64,&out) && !out.valid);
    puts("Simulated NAND addressing, command allowlist and error paths PASS");
}
