// SPDX-License-Identifier: MIT
/* BCM2712 PCIe1 only. One direct NVM Express endpoint, polling, 4K
   controller pages. Keep admin, I/O rings and bounce in uncached DRAM
   outside both xHCI allocators. All command words are little endian. */
#include "cm5_disk.h"
#define NV_POOL (6u * 4096)
#define NV_RC 0xf2440000u
#define NV_BAR 0x80100000u
static struct {
    unsigned stage, id, cls, cap, hi, stride, error, ns, shift, ready;
    unsigned tests, elapsed, consistent, link, sector_checks, guest;
    uint64_t blocks;
    volatile uint32_t *mem;
    struct nv_queue { unsigned sq, cq, phase, cid; } queue[2];
} nv;

static int nv_wait(unsigned ready)
{
    uint64_t end = now() + hz() * 2;
    do {
        unsigned status = rd(NV_BAR + 0x1c);
        if (status & 2) return 0;
        if ((status & 1) == ready) return 1;
        udelay(50);
    } while (now() < end);
    return 0;
}

static int nv_cmd(unsigned io, unsigned op, unsigned ns, unsigned page,
                  unsigned a, unsigned b, unsigned c)
{
    struct nv_queue *q = nv.queue + io;
    volatile uint32_t *sq = nv.mem + 2048*io + 16*q->sq;
    volatile uint32_t *cq = nv.mem + 2048*io + 1024 + 4*q->cq;
    unsigned tag = ++q->cid & 65535u;
    uint64_t pa = dma_addr(nv.mem + 1024*page);
    for (unsigned i=0; i<16; i++) put(sq+i, 0);
    put(sq, (tag<<16) | op);
    put(sq+1, ns);
    put(sq+6, pa);
    put(sq+7, pa>>32);
    put(sq+10,a); put(sq+11,b); put(sq+12,c);
    uintptr_t db = NV_BAR + 4096 + 2*io*nv.stride;
    q->sq = (q->sq+1)&15;
    wr(db,q->sq);
    uint64_t end = now()+hz();
    unsigned status;
    do {
        status = get(cq+3);
        if (((status>>16)&1)==q->phase) break;
        if (now() >= end) { nv.error=0xffffffff; nv.ready=0; return 0; }
        udelay(2);
    } while (1);
    __asm__ volatile("dmb oshld" ::: "memory");
    if ((status&65535)!=tag || (get(cq+2)>>16)!=io) {
        nv.error=0xfffffffe; nv.ready=0; return 0;
    }
    q->cq=(q->cq+1)&15;
    if (!q->cq) q->phase^=1;
    wr(db+nv.stride,q->cq);
    nv.error=status>>17;
    return !nv.error;
}

static int nv_transfer(uint64_t block, unsigned count, unsigned page)
{
    if (!nv.ready || !count || count > (4096u>>nv.shift) ||
        block >= nv.blocks || count > nv.blocks-block) return 0;
    return nv_cmd(1,2,nv.ns,page,block,block>>32,count-1);
}

static void nv_init(void)
{
    const uintptr_t rc1=NV_RC, ep=NV_RC+0x8000;
    nv.stage=1;
    if (!bridge_link(rc1) && bridge_train(rc1,11)) return;
    nv.stage=2;
    wr(rc1+0x18,0x10100);
    wr(rc1+0x9000,1u<<20);
    nv.id=rd(ep);
    nv.cls=rd(ep+8)>>8;
    nv.link=rd(rc1+0xbc)>>16;
    if (nv.cls!=0x010802 || (rd(ep+16)&9)) return;
    nv.stage=3;
    wr(ep+4,0);
    bridge_update(rc1,0x4008,0xf8300000u,(21u<<27)|0x103400);
    bridge_update(rc1,0x402c,31,0);
    bridge_update(rc1,0x403c,31,0);
    wr(rc1+0x4034,21); wr(rc1+0x4038,0x10);
    wr(rc1+0x40b4,1); wr(rc1+0x40b8,0);
    bridge_update(rc1,0x188,12,0);
    bridge_update(rc1,0x40a4,0,(1u<<13)|(1u<<19));
    wr(rc1+0x4170,0xffffffff);
    /* CPU 1b_00100000 and PCI bus 00100000, one MiB. */
    wr(rc1+0x400c,0x100000); wr(rc1+0x4010,0);
    wr(rc1+0x4070,0x100010); wr(rc1+0x4080,0x1b); wr(rc1+0x4084,0x1b);
    wr(rc1+0x20,0x100010); wr(rc1+4,6);
    if ((rd(ep+16)&6)==4) wr(ep+20,0);
    wr(ep+16,0x100000);
    wr(ep+4,0x406);
    if ((rd(ep+16)&~15u)!=0x100000 || (rd(ep+4)&6)!=6) return;
    nv.stage=4;
    nv.cap=rd(NV_BAR); nv.hi=rd(NV_BAR+4);
    if ((nv.cap&65535)<15 || !(nv.hi&32) || (nv.hi&0xf0000) || (nv.hi&15)>10) return;
    nv.stride=4u<<(nv.hi&15);
    wr(NV_BAR+0x14,0);
    if (!nv_wait(0)) return;
    nv.stage=5;
    nv.mem=(volatile uint32_t *)(aga_chip_base+aga_chip_size+AGA_FB_RESERVE+
                                  BM_XHCI_DMA_SIZE/2-4096u-NV_POOL);
    for (unsigned i=0;i<NV_POOL/4;i++) put(nv.mem+i,0);
    nv.queue[0].phase=nv.queue[1].phase=1;
    uint64_t pa=dma_addr(nv.mem);
    wr(NV_BAR+12,0xffffffff);
    wr(NV_BAR+0x24,0x000f000f);
    wr(NV_BAR+0x28,pa); wr(NV_BAR+0x2c,pa>>32);
    wr(NV_BAR+0x30,pa+4096); wr(NV_BAR+0x34,(pa+4096)>>32);
    wr(NV_BAR+0x14,0x460001);
    if (!nv_wait(1)) return;
    nv.stage=6;
    volatile uint32_t *data=nv.mem+4096;
    if (!nv_cmd(0,6,0,4,2,0,0) || !(nv.ns=get(data))) return;
    nv.stage=7;
    if (!nv_cmd(0,6,nv.ns,4,0,0,0)) return;
    nv.blocks=get(data)|((uint64_t)get(data+1)<<32);
    unsigned fmt=(get(data+6)>>16)&255;
    if ((fmt&0xe0) || !nv.blocks) return;
    unsigned lbaf=get(data+32+(fmt&15));
    nv.shift=(lbaf>>16)&255;
    if ((lbaf&65535) || (nv.shift!=9 && nv.shift!=12)) return;
    nv.stage=8;
    if (!nv_cmd(0,9,0,0,7,0,0) || !nv_cmd(0,5,0,3,0xf0001,1,0) ||
        !nv_cmd(0,1,0,2,0xf0001,0x10001,0)) return;
    nv.stage=9;
    nv.ready=1;
#ifdef CM5_JOBS
    uint64_t start=now();
    unsigned n=4096u>>nv.shift;
    if (nv.blocks<512*n) return;
    for (unsigned i=0;i<256;i++) {
        uint64_t lba=i<128 ? i*n : nv.blocks-(i-127)*n;
        if (!nv_transfer(lba,n,4) || !nv_transfer(lba,n,5)) return;
        for (unsigned j=0;j<1024;j++) if (data[j]!=data[1024+j]) return;
        nv.tests++;
    }
    nv.elapsed=(now()-start)*1000000/hz();
    nv.consistent=1;
    /* Check the guest 512-byte API even on 4K namespaces. No user
       bytes leave the controller. */
    uint8_t buf[512];
    for (unsigned i=0;i<3;i++) {
        uint64_t sector=i==0 ? 1 : i==1 ? 7 : (nv.blocks<<(nv.shift-9))-1;
        uint64_t base=sector&~7ULL;
        if (!nv_transfer(base>>(nv.shift-9),n,5) || cm5_disk_io(sector,1,buf,0)) return;
        volatile uint8_t *ref=(volatile uint8_t *)(data+1024)+(sector-base)*512;
        for (unsigned j=0;j<512;j++) if (buf[j]!=ref[j]) return;
        nv.sector_checks++;
    }
#endif
    nv.stage=10;
}


/* Called synchronously during configuration, then only by the bmhd
   service core. A 4K namespace needs read/modify/write for partial blocks. */
#ifdef CM5_NVME_CHECK
#include "cm5_integrity.h"
#endif
static int nv_sectors(uint64_t lba, unsigned n, uint8_t *buf, int write)
{
    if (!nv.ready || !n || !buf || lba>UINT64_MAX-n ||
        ((lba+n-1)>>(nv.shift-9))>=nv.blocks) return -1;
#ifdef CM5_NVME_CHECK
    if (write && (nv.shift!=9 || lba<NV_FIRST || lba>=NV_END || n>NV_END-lba)) return -3;
#elif !defined(CM5_NVME_WRITES) || defined(CM5_STORAGE_RO)
    if (write) return -3;
#endif
    volatile uint8_t *page=(volatile uint8_t *)(nv.mem+4096);
    while (n) {
        uint64_t block=lba>>(nv.shift-9);
        unsigned offset=nv.shift==12 ? (lba&7) : 0;
        unsigned take=n<8-offset?n:8-offset;
        unsigned count=nv.shift==12 ? 1 : take;
        if ((!write || offset || (nv.shift==12 && take<8)) &&
            !nv_transfer(block,count,4)) return -2;
        if (!write) {
            for (unsigned i=0;i<take*512;i++) buf[i]=page[offset*512+i];
        }
#if defined(CM5_NVME_CHECK) || (defined(CM5_NVME_WRITES) && !defined(CM5_STORAGE_RO))
        else {
            for (unsigned i=0;i<take*512;i++) page[offset*512+i]=buf[i];
            /* FUA: never report a guest write on volatile-cache completion. */
            if (!nv_cmd(1,1,nv.ns,4,block,block>>32,(count-1)|(1u<<30))) return -2;
        }
#endif
        n-=take; buf+=take*512; lba+=take;
    }
    return 0;
}

int cm5_disk_io(uint64_t lba, unsigned n, uint8_t *buf, int write)
{
#ifdef CM5_NVME_CHECK
    if (write) return -3;
#endif
    return nv_sectors(lba,n,buf,write);
}

#ifdef CM5_NVME_CHECK
/* A separate signed trial. Never share the queue with guest storage.
   Only the controller core runs these fixed operations. */
static unsigned nv_qualification(uint32_t *v, unsigned action, uint32_t nonce)
{
    memset(v,0,128);
    v[0]=action;
    v[1]=nv.blocks;
    v[2]=nv.shift;
    if (nv.stage!=10 || nv.shift!=9 || nv.blocks>UINT32_MAX || nv.error) {
        v[3]=8;
        return 32;
    }
    /* Require the matching read-only preflight on this boot. */
    static unsigned armed;
    static uint32_t seed;
    unsigned previous=armed;
    armed=0;
    if ((action==NV_WRITE || action==NV_RESTORE) &&
        (previous+1!=action || nonce!=seed)) {
        v[3]=9;
        return 32;
    }
    uint64_t start=now();
    v[3]=-nv_check(nv_sectors,nv.blocks,action,nonce,v);
    if (!v[3] && (action==NV_SCAN || action==NV_VERIFY)) {
        armed=action;
        seed=nonce;
    }
    v[6]=(now()-start)*1000000/hz();
    v[7]=nv.error;
    return 32;
}
#endif

int cm5_disk_partition(unsigned part, uint64_t *start, uint32_t *blocks)
{
#ifdef CM5_NVME_CHECK
    (void)part; (void)start; (void)blocks;
    return -1;
#else
    uint8_t mbr[512];
    if (cm5_disk_io(0,1,mbr,0)) return -1;
    int rc=cm5_slice(mbr,part,nv.shift,nv.blocks,start,blocks);
    if (!rc) nv.guest=1;
    return rc;
#endif
}
