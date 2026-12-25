/* SPDX-License-Identifier: MPL-2.0
 * Hot register sequences only. No guest memory operations or calls.
 * x0 = CPU, w1 = iteration budget, x2 = status output. Guest D0..7 use
 * w3..10 and FP0..7 use d0..7. No register crosses the host ABI. */
enum { FUSED_SLOTS=512, FUSED_WORDS=256, FUSED_LIMIT=32 };
struct fused_exit { unsigned accrued,last,left,nzcv; };
struct fused_block {
    uint32_t pc;
    unsigned hits,count,bytes,loop,sub,integers,fp_writes,fp_reads,fp_pc,fp_dst,math,fp_ops,nops;
    unsigned char image[4*FUSED_LIMIT];
    void (*run)(struct M68KState *,unsigned,struct fused_exit *);
};
static struct fused_block fused[FUSED_SLOTS];
static uint32_t *fused_code;

static __attribute__((noinline)) bool fused_compile(struct fused_block *b,const uint8_t *code,unsigned budget)
{
    unsigned room=4096-(b->pc&4095),bytes=0,n=0,regs=0;
    uint32_t body[5*FUSED_LIMIT],*q=body;
    bool flags=false;
    *b=(struct fused_block){.pc=b->pc,.hits=8};
    while(n<budget && n<FUSED_LIMIT && bytes+2<=room) {
        unsigned op=load_data(code+bytes,2),d=op&7,r=d+3;
        if((op&0xf0f8)==0x5080) { /* ADDQ/SUBQ.L */
            unsigned imm=(op>>9)&7;
            b->sub=(op>>8)&1;
            *q++=(b->sub ? 0x71000000u : 0x31000000u)|((imm?imm:8)<<10)|(r<<5)|r;
            regs|=1u<<d;
            flags=true;
        } else if((op&0xfef8)==0xe098) { /* ROL/ROR.L immediate */
            unsigned shift=(op>>9)&7;
            if(!shift) shift=8;
            if(op&256) shift=32-shift;
            *q++=0x13800000u|(r<<16)|(shift<<10)|(r<<5)|r;
            regs|=1u<<d;
            flags=false; /* Must be superseded by a full flag writer. */
        } else if((op&0xf1f8)==0xd080 || (op&0xf1f8)==0x9080) {
            unsigned t=(op>>9)&7;
            b->sub=(op>>12)==9;
            *q++=(b->sub ? 0x6b000000u : 0x2b000000u)|(r<<16)|((t+3)<<5)|(t+3);
            regs|=(1u<<d)|(1u<<t);
            flags=true;
        } else if(op==0xf200 && bytes+4<=room) {
            unsigned ext=load_data(code+bytes+2,2),s=ext>>10,t=(ext>>7)&7;
            if(s>7) break;
            unsigned kind=ext&127,ins;
            if(kind==0 || kind==0x18 || kind==0x1a) {
                ins=kind==0 ? 0x1e604000 : kind==0x18 ? 0x1e60c000 : 0x1e614000;
                *q++=ins|(s<<5)|t;
                if(b->math) *q++=0x5280000e; /* Last status is clean. */
            } else {
                if(kind==0x22) ins=0x1e602800;
                else if(kind==0x28) ins=0x1e603800;
                else if(kind==0x23) ins=0x1e600800;
                else if(kind==0x20) ins=0x1e601800;
                else break;
                b->math=1;
                b->fp_reads|=1u<<t;
                *q++=0xd51b443f; /* clear FPSR */
                *q++=ins|(s<<16)|(t<<5)|t;
                *q++=0xd53b442e; /* mrs x14,fpsr */
                *q++=0xaa0e01ef; /* accumulate exceptions in x15 */
            }
            b->fp_ops++;
            b->fp_reads|=1u<<s;
            b->fp_writes|=1u<<t;
            b->fp_pc=b->pc+bytes;
            b->fp_dst=t;
            bytes+=2;
        } else if(op==0xf280 && bytes+4<=room && b->fp_ops) {
            /* FBF.W (includes FNOP) never branches or replaces FPIAR. */
            b->nops++;
            bytes+=2;
        } else if((op>>8==0x66 || op>>8==0x67) && flags &&
                  (int8_t)op==-(int)(bytes+2)) {
            b->loop=op>>8==0x66 ? 1 : 2;
            bytes+=2;
            n++;
            break;
        } else break;
        n++;
        bytes+=2;
    }
    if((regs && !flags) || n<(b->fp_ops ? 2u : 3u)) return false;
    if(!fused_code) {
        fused_code=host_allocate(FUSED_SLOTS*FUSED_WORDS*4);
        if(fused_code==MAP_FAILED) stop("register JIT allocation");
    }
    uint32_t *base=fused_code+(b-fused)*FUSED_WORDS,*p=base;
    host_writable(base,FUSED_WORDS*4);
    if(b->math) {
        *p++=0xd53b442c; *p++=0xd53b440d; /* save FPSR, FPCR */
        *p++=0xd2a0200e; *p++=0xd51b440e; /* nearest, FZ */
        *p++=0x5280000f; /* aggregate = 0 */
    }
    _Static_assert(__builtin_offsetof(struct M68KState,FP)==104,"FP ABI");
    for(unsigned i=0;i<8;i++) {
        if(regs&(1u<<i)) *p++=0xb9400000u|(i<<10)|(3+i);
        if(b->fp_reads&(1u<<i)) *p++=0xfd400000u|((13+i)<<10)|i;
    }
    uint32_t *top=p;
    for(uint32_t *a=body;a<q;a++) *p++=*a;
    if(b->loop) {
        *p++=0x51000421; /* sub w1,w1,#1 (preserve NZCV) */
        *p++=0x54000040|(b->loop-1); /* exit on inverse condition */
        unsigned back=(unsigned)(top-p)&0x7ffff;
        *p++=0x35000001|(back<<5); /* cbnz w1,top */
        *p++=0xb9000841;
    }
    if(regs) { *p++=0xd53b4210; *p++=0xb9000c50; }
    uint32_t *abort_edge=NULL;
    if(b->math) {
        *p++=0xd51b442c; *p++=0xd51b440d; /* restore host */
        *p++=0xb900004f; *p++=0xb900044e;
        *p++=0x12000def; /* IOC, DZC, OFC, UFC require scalar replay */
        abort_edge=p++;
    }
    for(unsigned i=0;i<8;i++) {
        if(regs&(1u<<i)) *p++=0xb9000000u|(i<<10)|(3+i);
        if(b->fp_writes&(1u<<i)) *p++=0xfd000000u|((13+i)<<10)|i;
    }
    if(abort_edge) *abort_edge=0x3500000f|((unsigned)(p-abort_edge)<<5);
    *p++=bx_lr();
    assert(p-base<=FUSED_WORDS);
    host_executable(base,FUSED_WORDS*4,p-base,0);
    b->run=(void *)base;
    b->count=n;
    b->bytes=bytes;
    b->integers=regs;
    __builtin_memcpy(b->image,code,bytes);
    profile.fused_builds++;
    return true;
}

static unsigned fused_run(uint32_t pc,const uint8_t *code,unsigned budget)
{
    struct fused_block *b=&fused[((pc>>1)^(pc>>12))&(FUSED_SLOTS-1)];
    if(b->pc!=pc) *b=(struct fused_block){.pc=pc};
    if(!b->run) {
        if(b->hits<8) { b->hits++; return 0; }
        if(b->hits>8 || !fused_compile(b,code,budget)) {
            if(budget>=8) b->hits=9;
            return 0;
        }
    }
    if(budget<b->count) return 0;
    if(__builtin_memcmp(code,b->image,b->bytes)) {
        b->run=NULL;
        b->hits=0;
        return 0;
    }
    if(b->fp_ops) {
        if(fp_checked_only || cpu.FPCR || (cpu.FPFrame&0x8000) ||
           (cpu.PCR&(1u<<M060_DFP_BIT)) || (cpu.FPValid&(b->fp_reads|b->fp_writes))) return 0;
        for(unsigned mask=b->fp_reads;mask;mask&=mask-1) {
            uint64_t v=cpu.FP[__builtin_ctz(mask)].u64;
            unsigned exp=(v>>52)&2047;
            if(exp==2047 || (!exp && (v<<1))) return 0;
        }
    }
    struct fused_exit x={0};
    unsigned limit=b->loop ? budget/b->count : 1;
    b->run(&cpu,limit,&x);
    if(x.accrued&15) return 0;
    unsigned runs=limit-x.left,used=runs*b->count;
    cpu.PC=pc+b->bytes;
    if(b->integers) {
        unsigned f=x.nzcv>>28,c=((f>>1)&1)^b->sub;
        cpu.SR=(cpu.SR&~31u)|(f&12)|((f&1)<<1)|c*17;
        if(b->loop) {
            bool repeat=!!(f&4)==(b->loop==2);
            if(repeat) cpu.PC=pc;
            profile.branches+=runs;
            profile.chained+=runs-1;
            profile.loop_edges+=runs-1;
        }
    }
    if(b->fp_ops) {
        uint64_t v=cpu.FP[b->fp_dst].u64;
        cpu.FPSR=(cpu.FPSR&0x00ff00ff)|(v>>63 ? X_N : 0)|((v<<1) ? 0 : X_Z)|
            ((x.accrued&16) ? 8 : 0)|((x.last&16) ? X_INEX : 0);
        cpu.FPIAR=b->fp_pc;
        cpu.FPFrame=0x6000;
        cpu.FPActive=1;
        profile.fused_fp+=runs*b->fp_ops;
        profile.fused_nops+=runs*b->nops;
        profile.branches+=runs*b->nops;
    }
    profile.native_ops+=used;
    profile.fused_ops+=used;
    return used;
}
