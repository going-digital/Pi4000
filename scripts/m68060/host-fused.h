/* SPDX-License-Identifier: MPL-2.0
 * Hot register and prevalidated RAM sequences. No callbacks or MMIO.
 * x0 = CPU, w1 = iteration budget, x2 = status output. Guest D0..7 use
 * w3..10 and FP0..7 use d0..7. No register crosses the host ABI. */
enum { FUSED_SLOTS=512, FUSED_WORDS=256, FUSED_LIMIT=32 };
struct fused_exit { unsigned accrued,last,left,nzcv,skipped,taken; };
struct fused_block {
    uint32_t pc;
    unsigned hits,count,bytes,loop,sub,integers,fp_writes,fp_reads,fp_pc,fp_dst,math,fp_ops,nops;
    unsigned index_tag,rejected;
    unsigned has_flags,an,align,memory,stores,move_size,move_reg,db,diamond;
    int delta,lo,hi;
    unsigned char image[4*FUSED_LIMIT];
    void (*run)(struct M68KState *,unsigned,struct fused_exit *,uint8_t *);
};
static struct fused_block fused[FUSED_SLOTS];
static uint32_t *fused_code;

/* A forward BTST/Bcc partitions a register loop into two arms.
 * Only quick long operations are allowed in the arms. At the join
 * a later instruction must overwrite the flags on both paths. */
static unsigned fused_diamond(const uint8_t *code,unsigned room,unsigned budget,
                              uint32_t **out,unsigned *regs,struct fused_block *b)
{
    if(room<12 || budget<5 || (load_data(code,2)&0xfff8)!=0x0800 ||
       code[2] || (code[4]&0xfe)!=0x66 || code[5]<4 || code[5]>32 || (code[5]&1))
        return 0;
    unsigned alt=6+code[5];
    if(alt>room || code[alt-2]!=0x60 || !code[alt-1] ||
       code[alt-1]>32 || (code[alt-1]&1)) return 0;
    unsigned join=alt+code[alt-1],a=(alt-8)/2,c=(join-alt)/2;
    unsigned longest=2+(a+1>c ? a+1 : c);
    if(join>room || longest+2>budget || longest+2>FUSED_LIMIT) return 0;
    unsigned d=code[1]&7;
    *regs|=1u<<d;
    uint32_t *test=(*out)++,*jump=NULL;
    for(unsigned i=6;i<join;i+=2) {
        if(i==alt-2) {
            if(a+1<c) *(*out)++=0x11000231|((c-a-1)<<10);
            jump=(*out)++;
            *test=(code[4]==0x67 ? 0x36000000 : 0x37000000)|
                ((code[3]&31)<<19)|((unsigned)(*out-test)<<5)|(3+d);
            if(c<a+1) *(*out)++=0x11000231|((a+1-c)<<10);
            *(*out)++=0x110005ef; /* add w15,w15,#1 (taken arms) */
            continue;
        }
        unsigned op=load_data(code+i,2),r=(op&7)+3,k=(op>>9)&7;
        if((op&0xf0f8)!=0x5080) return 0;
        *regs|=1u<<(op&7);
        *(*out)++=(op&256 ? 0x51000000 : 0x11000000)|((k?k:8)<<10)|(r<<5)|r;
    }
    *jump=0x14000000u|(unsigned)(*out-jump);
    b->diamond=longest;
    return join;
}

static __attribute__((noinline)) bool fused_compile(struct fused_block *b,const uint8_t *code,unsigned budget)
{
    unsigned room=4096-(b->pc&4095),bytes=0,n=0,regs=0;
    uint32_t body[5*FUSED_LIMIT],*q=body;
    bool flags=false,rotate=false;
    *b=(struct fused_block){.pc=b->pc,.hits=8};
    if((load_data(code,2)&0xfff8)==0x0800) {
        bytes=fused_diamond(code,room,budget,&q,&regs,b);
        if(!bytes) return false;
        n=b->diamond;
    }
    while(n<budget && n<FUSED_LIMIT && bytes+2<=room) {
        unsigned op=load_data(code+bytes,2),d=op&7,r=d+3;
        bool indexed=op>>12>=1 && op>>12<=3 &&
                     ((op&0x1f8)==0x30 || (op&0x1f8)==0x180);
        if((m060_memory_move(op) || indexed) && !b->fp_ops && !b->diamond) {
            /* One address register per block. Preflight the complete
             * span at execution, with all address updates deferred. */
            bool store=((op>>6)&7)>=2;
            unsigned mode=(op>>(store ? 6 : 3))&7,an=(op>>(store ? 9 : 0))&7;
            unsigned dn=store ? d : (op>>9)&7,dr=dn+3;
            if(((op>>(store ? 3 : 6))&7) || (b->memory && an!=b->an)) break;
            unsigned size=op>>12==1 ? 1 : op>>12==2 ? 4 : 2;
            int delta=(size==1 && an==7) ? 2 : (int)size;
            int off=b->delta-(mode==4 ? delta : 0);
            unsigned tag=0;
            if(mode==6) {
                if(bytes+4>room) break;
                unsigned ext=load_data(code+bytes+2,2);
                if(ext&256) break; /* Full-format indirect EA. */
                tag=0x10000|(ext&0xfe00);
                off+=(int8_t)ext;
            }
            if(b->memory && b->index_tag!=tag) break;
            if(mode==5) {
                if(bytes+4>room) break;
                off+=(int16_t)load_data(code+bytes+2,2);
            }
            if(off < -256 || off>255 || (off&(size-1))) break;
            unsigned addr=(((unsigned)off&511)<<12)|(11<<5);
            unsigned width=size==4 ? 0x80000000u : size==2 ? 0x40000000u : 0;
            if(store) {
                if(size>1) *q++=(size==4 ? 0x5ac00800 : 0x5ac00400)|(dr<<5)|12;
                *q++=0x38000000u|width|addr|(size==1 ? dr : 12);
                b->stores++;
            } else {
                *q++=0x38400000u|width|addr|12;
                if(size==4) *q++=0x5ac00800|(12<<5)|dr;
                else {
                    if(size==2) *q++=0x5ac00400|(12<<5)|12;
                    *q++=0x33000000|((size*8-1)<<10)|(12<<5)|dr;
                }
            }
            regs|=1u<<dn;
            b->memory++;
            b->index_tag=tag;
            b->an=an;
            b->align|=size-1;
            if(off<b->lo) b->lo=off;
            if(off+(int)size>b->hi) b->hi=off+size;
            if(mode==3) b->delta+=delta;
            if(mode==4) b->delta-=delta;
            if(mode>=5) bytes+=2;
            b->move_size=size;
            b->move_reg=dn;
        } else if((op&0xf0f8)==0x5080) { /* ADDQ/SUBQ.L */
            unsigned imm=(op>>9)&7;
            b->sub=(op>>8)&1;
            *q++=(b->sub ? 0x71000000u : 0x31000000u)|((imm?imm:8)<<10)|(r<<5)|r;
            regs|=1u<<d;
            flags=true; rotate=false; b->move_size=0;
        } else if((op&0xfef8)==0xe098) { /* ROL/ROR.L immediate */
            unsigned shift=(op>>9)&7;
            if(!shift) shift=8;
            if(op&256) shift=32-shift;
            *q++=0x13800000u|(r<<16)|(shift<<10)|(r<<5)|r;
            regs|=1u<<d;
            rotate=true; flags=false; /* Must be superseded by a full flag writer. */
        } else if((op&0xf1f8)==0xd080 || (op&0xf1f8)==0x9080) {
            unsigned t=(op>>9)&7;
            b->sub=(op>>12)==9;
            *q++=(b->sub ? 0x6b000000u : 0x2b000000u)|(r<<16)|((t+3)<<5)|(t+3);
            regs|=(1u<<d)|(1u<<t);
            flags=true; rotate=false; b->move_size=0;
        } else if(op==0xf200 && !b->memory && !b->diamond && bytes+4<=room) {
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
        } else if((op&0xf0f8)==0x50c8 && bytes+4<=room && flags &&
                  !b->move_size && !b->fp_ops && !b->delta &&
                  (int16_t)load_data(code+bytes+2,2)==-(int)(bytes+2)) {
            unsigned cc=(op>>8)&15;
            if(!cc || ((cc==2 || cc==3) && !b->sub)) break;
            regs|=1u<<d;
            b->db=d+1;
            b->loop=cc;
            bytes+=4;
            n++;
            break;
        } else if(m060_short_branch(op) && flags && !b->move_size && !b->delta &&
                  (int8_t)op==-(int)(bytes+2)) {
            unsigned cc=(op>>8)&15;
            /* HI/LS after addition need both inverted C and Z. */
            if(cc<2 || (cc<4 && !b->sub)) break;
            b->loop=cc;
            bytes+=2;
            n++;
            break;
        } else break;
        n++;
        bytes+=2;
    }
    /* Keep the index invariant through every instruction and iteration. */
    if(b->index_tag) {
        unsigned i=(b->index_tag>>12)&7;
        if((b->index_tag&0x8000) ? i==b->an : (regs&(1u<<i))) return false;
    }
    if(rotate || (regs && !flags && !b->move_size) || n<(b->fp_ops ? 2u : 3u)) return false;
    if(!fused_code) {
        fused_code=host_allocate(FUSED_SLOTS*FUSED_WORDS*4);
        if(fused_code==MAP_FAILED) stop("register JIT allocation");
    }
    uint32_t *base=fused_code+(b-fused)*FUSED_WORDS,*p=base;
    host_writable(base,FUSED_WORDS*4);
    if(b->memory) *p++=0xaa0303eb; /* mov x11,x3 */
    if(b->diamond) { *p++=0x52800011; *p++=0x5280000f; }
    b->has_flags=flags;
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
    for(uint32_t *a=body;a<q;a++) {
        /* Coalesce adjacent quick adds/subtracts on one register only
         * when a subsequent instruction unconditionally sets NZVCX.
         * Leave all branch layout and the guest instruction count intact. */
        uint32_t ins=*a;
        if(!b->diamond && (ins&0xbfc00000u)==0x31000000u) {
            while(q-a>=3 && ((a[1]^ins)&0xffc003ffu)==0 &&
                  (a[2]&0xbfc00000u)==0x31000000u) {
                ins+=a[1]&0x003ffc00;
                a++;
            }
        }
        *p++=ins;
    }
    if(b->loop) {
        *p++=0x51000421; /* sub w1,w1,#1 (preserve NZCV) */
        static const unsigned cond[]={0,0,8,9,2,3,1,0,7,6,5,4,10,11,12,13};
        unsigned c=cond[b->loop];
        if((b->loop==4 || b->loop==5) && !b->sub) c^=1;
        if(b->db) {
            /* True DBcc condition exits before touching the counter. */
            if(b->loop!=1) *p++=0x540000c0|c;
            unsigned r=2+b->db;
            *p++=0x53003c0d|(r<<5); /* uxth w13,Dr */
            *p++=0x510005ae; /* sub w14,w13,#1 */
            *p++=0x33003dc0|r; /* bfi Dr,w14,#0,#16 */
            *p++=0x3400004d; /* cbz w13,exit */
        } else {
            *p++=0x54000040|(c^1);
        }
        unsigned back=(unsigned)(top-p)&0x7ffff;
        *p++=0x35000001|(back<<5);
        *p++=0xb9000841;
    }
    if(b->diamond) { *p++=0xb9001051; *p++=0xb900144f; }
    if(flags) { *p++=0xd53b4210; *p++=0xb9000c50; }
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

/* Only an already validated RAM/register block can cross a CIA tick.
 * A running timer must have at least two ticks remaining. The intervening
 * tick then commutes with the guest instructions. Never cross AGA work,
 * audio/video callbacks, timer reload, or an interrupt assertion. */
static unsigned extra_window(void)
{
    if(!resident || ceiling || !span || (cycles+span)%5 || !((cycles+span)&7)) return 0;
    for(unsigned bank=0;bank<2;bank++) for(unsigned t=0;t<2;t++)
        if((cia[bank][14+t]&33)==1 && timer[bank][t]<=1) return 0;
    unsigned due=8-((cycles+span)&7);
    return due<5 ? due : 5;
}

static unsigned fused_run(uint32_t pc,const uint8_t *code,unsigned budget)
{
    struct fused_block *b=&fused[((pc>>1)^(pc>>12))&(FUSED_SLOTS-1)];
    if(b->pc!=pc) *b=(struct fused_block){.pc=pc};
    if(!b->run) {
        if(b->hits<8) { b->hits++; profile.cold_block++; return 0; }
        /* A rejected prefix can still execute through scalar dispatch.
         * Retry when a larger scheduling window becomes available. */
        if(budget<=b->rejected || !fused_compile(b,code,budget)) {
            if(budget>b->rejected) b->rejected=budget>=FUSED_LIMIT ? ~0u : budget;
            profile.unsupported_block++;
            return 0;
        }
    }
    unsigned original=budget,extra=0;
    if(!ceiling && (budget<b->count || b->loop)) {
        extra=extra_window();
        budget+=(extra*quota+fraction)>>4;
    }
    if(budget<b->count) { profile.short_budget++; return 0; }
    if(__builtin_memcmp(code,b->image,b->bytes)) {
        b->run=NULL;
        profile.changed_code++;
        b->hits=0;
        return 0;
    }
    if(b->fp_ops) {
        if(fp_checked_only || cpu.FPCR || (cpu.FPFrame&0x8000) ||
           (cpu.PCR&(1u<<M060_DFP_BIT)) || (cpu.FPValid&(b->fp_reads|b->fp_writes))) { profile.fp_guard++; return 0; }
        for(unsigned mask=b->fp_reads;mask;mask&=mask-1) {
            uint64_t v=cpu.FP[__builtin_ctz(mask)].u64;
            unsigned exp=(v>>52)&2047;
            if(exp==2047 || (!exp && (v<<1))) { profile.fp_guard++; return 0; }
        }
    }
    uint8_t *ptr=NULL;
    if(b->memory) {
        uint32_t addr=cpu.A[b->an].u32;
        if(b->index_tag) {
            unsigned i=(b->index_tag>>12)&7;
            uint32_t index=b->index_tag&0x8000 ? cpu.A[i].u32 : cpu.D[i].u32;
            if(!(b->index_tag&0x800)) index=(int16_t)index;
            addr+=index<<((b->index_tag>>9)&3);
        }
        uint32_t lo=addr+b->lo,hi=addr+b->hi;
        /* Check the whole range before even the first store. Include the
         * base in the span so the generated address is always in bounds. */
        uint8_t *start=resident_bytes(lo,hi-lo,b->stores!=0);
        if((addr&b->align) || !start || hi<lo ||
           (b->stores && lo<pc+b->bytes && hi>pc)) {
            profile.unsafe_memory++;
            return 0;
        }
        ptr=start-b->lo;
    }
    struct fused_exit x={0};
    unsigned limit=b->loop ? budget/b->count : 1;
    b->run(&cpu,limit,&x,ptr);
    if(x.accrued&15) { profile.fp_replay++; return 0; }
    unsigned runs=limit-x.left,used=runs*b->count-x.skipped;
    if(used>original) {
        cycles+=span;
        tick();
        span=extra;
        credit+=allocate_slots(span);
        profile.expanded_ticks++;
    }
    cpu.PC=pc+b->bytes;
    if(b->diamond) {
        profile.diamonds+=runs;
        profile.branches+=runs*2-x.taken;
        profile.chained+=runs*2-x.taken;
    }
    if(b->memory) {
        cpu.A[b->an].u32+=b->delta;
        profile.loads+=runs*(b->memory-b->stores);
        profile.stores+=runs*b->stores;
        profile.ram_ops+=runs*b->memory;
        profile.ram_blocks++;
    }
    if(b->has_flags) {
        unsigned f=x.nzcv>>28,c=((f>>1)&1)^b->sub;
        cpu.SR=(cpu.SR&~31u)|(f&12)|((f&1)<<1)|c*17;
        if(b->loop) {
            bool cond=m060_branch_taken(b->loop,cpu.SR);
            bool repeat=b->db ? !cond && (uint16_t)cpu.D[b->db-1].u32!=65535 : cond;
            if(b->db) profile.db_edges+=runs;
            if(repeat) cpu.PC=pc;
            profile.branches+=runs;
            profile.chained+=runs-1;
            profile.loop_edges+=runs-1;
        }
    }
    if(b->move_size) {
        unsigned shift=32-b->move_size*8;
        uint32_t value=cpu.D[b->move_reg].u32<<shift;
        cpu.SR=(cpu.SR&~15u)|(!value ? SR_Z : value>>31 ? SR_N : 0);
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
