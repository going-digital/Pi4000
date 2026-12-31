/* SPDX-License-Identifier: MPL-2.0 */
#include "m060_precision.h"
extern block request_sub, request_mul, request_div, request_sqrt, exact_chain;
extern block request_add, mmu_pending, mmu_save, mmu_restore;
static struct m060_slot test_slot;

static void strict_reset(void)
{
    cpu = (struct M68KState){.PC=0x4000, .SR=SR_S, .VBR=0x2000};
    cpu.A[7].u32=cpu.ISP.u32=0x10000;
    cpu.A[0].u32=0x8000;
    test_exec = (struct m060_exec){.mmu={.transfer=transfer_ram,
        .read32=desc_read, .write32=desc_write}};
}

static void fp_step(unsigned op, unsigned ext)
{
    desc_write(0,cpu.PC,(op<<16)|ext);
    m060_begin(&test_exec,&cpu);
    assert(!m060_dispatch(&test_exec,&test_slot,M68K_GetLineFLength,test_publish));
    assert(m060_finish(&test_exec));
}

static void put_real(unsigned i,uint16_t exp,uint64_t sig)
{
    cpu.FPValid |= 1u<<i;
    cpu.FPSig[i]=sig;
    cpu.FPExp[i]=exp;
    cpu.FP[i].u64=m060_pack((struct m060_real){sig,exp},64);
}

#include "fp-recovery.h"
static void strict_frames(void)
{
    uint64_t j=UINT64_C(1)<<63;
    /* The Amiga packed-decimal handler itself executes FINT. Trapping
     * here would recursively enter software emulation. */
    for (unsigned op=1;op<=3;op+=2) {
        strict_reset();
        put_real(1,0x3fff,j|(j>>1));
        fp_step(0xf200,0x0400|op);
        assert(cpu.PC==0x4004 && cpu.FPFrame==0x6000);
        assert(cpu.FPSig[0]==j && cpu.FPExp[0]==(op==1 ? 0x4000 : 0x3fff));
    }
    strict_reset();
    /* A discarded bit below a single-precision halfway value must
     * survive through extended arithmetic to break the tie. */
    put_real(0,0x3fff,j);
    put_real(1,0x3fff-24,j+(1ULL<<24));
    fp_step(0xf200,0x0462);
    assert(cpu.FPSig[0]==j+(1ULL<<40) && cpu.FPSR==0x208);
    /* Arithmetic outside binary64, including a cancellation. */
    put_real(0,0x6000,j+1);
    put_real(1,0x6000,j);
    fp_step(0xf200,0x0428);
    assert(cpu.FPExp[0]==0x6000-63 && cpu.FPSig[0]==j && cpu.FPSR==8);
    fp_step(0xf200,0x0404);
    assert(cpu.FPExp[0]>0x4400 && cpu.FPFrame==0x6000);

    /* Masked and enabled SNAN retain low payload bits. */
    strict_reset();
    put_real(0,0x3fff,j);
    put_real(1,0xffff,j+5);
    fp_step(0xf200,0x0422);
    assert(cpu.FPSig[0]==(j|(j>>1)|5) && cpu.FPExp[0]==0xffff);
    assert((cpu.FPSR&0xffff)==0x4080);
    cpu.FPCR=X_SNAN;
    put_real(0,0x3fff,j);
    fp_step(0xf200,0x0422);
    assert(cpu.FPSig[0]==j && cpu.FPException[0]==0xffffe006);
    assert(cpu.FPException[2]==5 && cpu.FPIAR==0x4004);
    desc_write(0,0x2000+54*4,0x6000);
    mapped_run(mmu_pending);
    assert(cpu.PC==0x6000 && peek32(0xfffa)==0x4008);
    mapped_run(mmu_save);
    assert(peek32(0x8000)==0xffffe006 && peek32(0x8008)==5 && cpu.FPFrame==0x6000);
    mapped_run(mmu_restore);
    assert(cpu.FPFrame==0xe000 && cpu.FPException[2]==5);
    desc_write(0,0x8000,0);
    mapped_run(mmu_restore);
    assert(!cpu.FPValid && !cpu.FPFrame);
    /* Input denormal, from each storage format. */
    for (unsigned size=4; size<=12; size+=4) {
        strict_reset();
        __builtin_memset(physical_ram+0x8000,0,12);
        physical_ram[0x8000+size-1]=1;
        fp_step(0xf218,size==4 ? 0x4400 : size==8 ? 0x5400 : 0x4800);
        assert(cpu.FPFrame==0xe000 && (cpu.FPException[0]&65535)==0xe007);
        assert(cpu.FPIAR==0x4000 && cpu.A[0].u32==0x8000+size && !cpu.FPValid);
        strict_reset();
        cpu.A[0].u32+=size;
        fp_step(0xf220,size==4 ? 0x4400 : size==8 ? 0x5400 : 0x4800);
        assert(cpu.FPFrame==0xe000 && (cpu.FPException[0]&65535)==0xe007);
        assert(cpu.A[0].u32==0x8000 && !cpu.FPValid);
    }
    /* Silkcut restores FP4 from the stack. The subnormal must not be
     * mistaken for the return PC after the installed FPSP handles it. */
    {
        strict_reset();
        cpu.A[7].u32=cpu.ISP.u32=0x8000;
        desc_write(0,0x8000,12);
        desc_write(0,0x8004,0x081c93c4);
        fp_step(0xf21f,0x4600);
        assert(cpu.PC==0x4004 && cpu.A[7].u32==0x8004);
        assert(peek32(cpu.A[7].u32)==0x081c93c4);
        assert((cpu.FPException[0]&65535)==0xe007 && !cpu.FPValid);
    }
    strict_reset();
    put_real(0,0x3fff,1);
    desc_write(0,0x2000+55*4,0x6800);
    fp_step(0xf218,0x6800);
    assert(cpu.PC==0x6800 && cpu.A[0].u32==0x800c);
    assert(peek32(0xfffa)>>16==0x30dc && peek32(0xfffc)==0x8000);
    /* Range exceptions apply even with FPCR enables clear. */
    for (unsigned tiny=0;tiny<2;++tiny) {
        strict_reset();
        put_real(0,tiny ? 0 : 0x7ffe,j);
        put_real(1,tiny ? 0x3ffe : 0x4000,j);
        fp_step(0xf200,0x0423);
        assert(cpu.FPExp[0]==(tiny ? 0 : 0x7ffe));
        assert(cpu.FPException[0]==(tiny ? 0x5fffe003 : 0x1fffe005));
        assert(cpu.FPException[1]==0x80000000 && !cpu.FPException[2]);
        assert(cpu.FPFrame==0xe000 && !cpu.FPActive);
    }
    for (unsigned tiny=0;tiny<2;++tiny) {
        strict_reset();
        unsigned exp=tiny ? 0x3c00 : 0x43ff;
        put_real(0,exp,j+1);
        desc_write(0,0x2000+(tiny ? 51 : 53)*4,0x6400);
        fp_step(0xf218,0x7400);
        assert(cpu.PC==0x6400 && cpu.A[0].u32==0x8008 && peek32(0xfffc)==0x8000);
        assert(cpu.FPException[0]==((exp<<16)|(tiny ? 0xe003 : 0xe005)));
        assert(cpu.FPException[1]==0x80000000 && !cpu.FPException[2]);
    }
    /* FMOVEM must preserve all bits, even unnormalized payloads. */
    strict_reset();
    for (unsigned i=0; i<8; ++i) put_real(i,0x5000+i,i ? j+i : 5);
    fp_step(0xf220,0xe0ff);
    assert(cpu.A[0].u32==0x7fa0);
    cpu.FPValid=0;
    fp_step(0xf218,0xd0ff);
    assert(cpu.A[0].u32==0x8000 && cpu.FPValid==255);
    for (unsigned i=0; i<8; ++i)
        assert(cpu.FPExp[i]==0x5000+i && cpu.FPSig[i]==(i ? j+i : 5));
    /* MMU write protects half of an FMOVE.X and rolls back postincrement. */
    strict_reset();
    cpu.TCR=0x8000;
    cpu.SRP=0x200;
    desc_write(0,0x200,0x602);
    desc_write(0,0x600,0x802);
    for (unsigned i=0;i<16;++i) desc_write(0,0x800+i*4,i*4096+1);
    desc_write(0,0x820,0x8005);
    desc_write(0,0x7ffc,0x13579bdf);
    desc_write(0,0x2008,0x7000);
    cpu.A[0].u32=0x7ffc;
    put_real(0,0x4101,j+1);
    fp_step(0xf218,0x6800);
    assert(cpu.PC==0x7000 && cpu.A[0].u32==0x7ffc && (test_exec.fslw&128));
    assert(peek32(0x7ffc)==0x13579bdf && cpu.FPExp[0]==0x4101);
    puts("Strict 060 range, SNAN, denormal, pending EXCP, context switch and MMU checks passed");
}

static int strict_diff(void)
{
    /* Only FP entries have the four-word FPCR + operation form. */
#define REG_OP(...) 0
#define MEM_OP(...) 0
#define FP_OP(a,b,c,d) d
    static const uint16_t extensions[]={
#define OP(name, kind, ...) kind##_OP(__VA_ARGS__),
#include "diff_ops.h"
#undef OP
#undef REG_OP
#undef MEM_OP
#undef FP_OP
    };
    unsigned idx,control,cc;
    uint64_t a,b;
    int n;
    strict_reset();
    while ((n=scanf("%x%x%x%" SCNx64 "%" SCNx64,&idx,&control,&cc,&a,&b))!=EOF) {
        if (n!=5 || idx>=sizeof(extensions)/sizeof(*extensions) || !extensions[idx]) return 2;
        cpu.FPCR=control;
        cpu.PC=0x4000;
        cpu.FPSR=cpu.FPValid=0;
        cpu.FP[0].u64=a;
        cpu.FP[1].u64=b;
        unsigned ext=extensions[idx];
        block *fn=ext==0x422 ? request_add : ext==0x428 ? request_sub :
                  ext==0x423 ? request_mul : request_div;
        cpu.FPActive=1;
        cpu.FPFrame=0x6000;
        cpu.DispatchRequest=0;
        struct result r={.fp0=cpu.FP[0].d,.fp1=cpu.FP[1].d,.fpcr=control,.start_pc=cpu.PC};
        execute(&cpu,fn,&r);
        if (cpu.DispatchRequest) {
            assert(r.pc==cpu.PC && r.fp0==cpu.FP[0].d);
            cpu.DispatchRequest=0;
            fp_step(0xf200,ext);
        } else {
            assert(r.pc==cpu.PC+4);
            cpu.FP[0].d=r.fp0;
            cpu.FPSR=r.fpsr;
        }
        assert(cpu.FPFrame==0x6000);
        printf("%" PRIx64 " %x\n",cpu.FP[0].u64,cpu.FPSR);
    }
    return ferror(stdin);
}

#include "spec_ops.h"
#include "fp-matrix.h"
#include "fp-conformance.h"
extern block strict_baseline, mixed_chain, hidden_loss, split_chain, store_stop;
extern block late_divide, coalesced_chain;
extern block four_chain, seven_chain, eight_chain, twice_chain;

/* Run the same four FADDs through the scalar dispatcher and through the
 * generated trace followed by scalar replay from the first guard exit. */
static void replay_edges(void)
{
    static const double values[]={0.0,-0.0,1,-1,0x1p53-1,0x1p53-2,0x1p53-3,
                                  0x1p-65,0x1p-53,0x1p-24,0x1.0000000000001p0};
    unsigned full=0, replay=0;
    for(unsigned i=0;i<sizeof values/sizeof *values;i++)
    for(unsigned k=0;k<sizeof values/sizeof *values;k++)
    for(unsigned ctl=0;ctl<192;ctl+=16) {
        strict_reset();
        cpu.FPActive=1;
        cpu.FP[0].d=values[i];
        cpu.FP[1].d=values[k];
        cpu.FPCR=ctl;
        cpu.FPSR=0x00440080;
        for(unsigned j=0;j<4;j++) fp_step(0xf200,0x0422);
        struct M68KState expected=cpu;
        strict_reset();
        cpu.FPActive=1;
        struct result r={.start_pc=0x4000,.fp0=values[i],.fp1=values[k],
                         .fpcr=ctl,.fpsr=0x00440080};
        execute(&cpu,four_chain,&r);
        assert(r.pc>=0x4000 && r.pc<=0x4010 && !(r.pc&3));
        assert(!!cpu.DispatchRequest==(r.pc<0x4010));
        if(cpu.DispatchRequest) replay++;
        else full++;
        cpu.DispatchRequest=0;
        cpu.PC=r.pc;
        cpu.FP[0].d=r.fp0;
        cpu.FP[1].d=r.fp1;
        cpu.FPCR=r.fpcr;
        cpu.FPSR=r.fpsr;
        cpu.FPIAR=r.fpiar;
        for(unsigned j=r.pc;j<0x4010;j+=4) fp_step(0xf200,0x0422);
        assert(cpu.PC==expected.PC && cpu.FPIAR==expected.FPIAR && cpu.FPSR==expected.FPSR);
        for(unsigned reg=0;reg<2;reg++) {
            struct m060_real a=m060_unpack(cpu.FP[reg].u64,64);
            struct m060_real b=m060_unpack(expected.FP[reg].u64,64);
            if(cpu.FPValid&(1u<<reg)) a=(struct m060_real){cpu.FPSig[reg],cpu.FPExp[reg]};
            if(expected.FPValid&(1u<<reg)) b=(struct m060_real){expected.FPSig[reg],expected.FPExp[reg]};
            assert(a.se==b.se && a.sig==b.sig);
        }
    }
    assert(full && replay);
    printf("Strict edge traces: %u direct and %u replay matched scalar dispatch\n",full,replay);
}

/* Compare all four destinations and the first visible fault with
 * independently guarded operations, including non-final nonfinites. */
static void mixed_groups(void)
{
    extern block mix20,mix32,scalar20,scalar32;
    const double values[]={1,-1,0,-0.,0.1,0x1p53-3,0x1p-1022,0x1p1023,
                           __builtin_inf(),-__builtin_inf(),__builtin_nan(""),2};
    unsigned completed=0,replayed=0;
    for (unsigned i=0;i<8192;i++) {
        struct result x={.start_pc=0x4000,.fp0=1,.fp1=1,.fp2_7={1,1,1,0},
            .fpsr=0x0f44ff88,.fpiar=0x456,.fpcr=((i>>8)&15)*16|((i*37&255)<<8)};
        unsigned reg=(i>>1)%6;
        double v=values[(i/12)%12];
        /* Scalar dispatch stops at an intermediate zero. Test that case separately. */
        if (reg==5 && v==-1) v=-2;
        if (reg==0) x.fp0=v;
        else if (reg==1) x.fp1=v;
        else x.fp2_7[reg-2]=v;
        if (v==0x1p53-3) x.fp2_7[3]=1;
        struct result y=x;
        strict_reset();
        cpu.FPActive=1;
        cpu.FPValid=i%7==0 ? 1u<<((i/7)%8) : 0;
        struct M68KState before=cpu;
        execute(&cpu,i&1 ? mix32 : mix20,&x);
        unsigned request=cpu.DispatchRequest;
        assert(cpu.FPValid==before.FPValid);
        cpu=before;
        execute(&cpu,i&1 ? scalar32 : scalar20,&y);
        assert(request==cpu.DispatchRequest && x.pc==y.pc && x.fpiar==y.fpiar);
        assert(x.sr==y.sr && x.fpcr==y.fpcr && x.fpsr==y.fpsr);
        assert(!__builtin_memcmp(&x.fp0,&y.fp0,16));
        assert(!__builtin_memcmp(x.fp2_7,y.fp2_7,sizeof x.fp2_7));
        if (request) ++replayed; else ++completed;
    }
    /* First pair cancels, then subsequent exact additions overwrite
     * both zeros. The final multiply remains positive. */
    for (unsigned mode=0;mode<4;mode++) {
        strict_reset();
        cpu.FPActive=1;
#ifdef CM5_060_HYBRID
        /* FP7 is unrelated. Scalar fallback would exit at the first zero. */
        cpu.FPValid=1u<<7;
#endif
        struct result r={.start_pc=0x4000,.fp0=1,.fp1=1,.fp2_7={1,1,1,-1},
                         .fpcr=mode<<4,.fpsr=0x0f44ff88};
        execute(&cpu,mix20,&r);
        assert(!cpu.DispatchRequest && r.pc==0x4050 && r.fpiar==0x404c);
        assert(r.fp1==-4 && r.fp2_7[1]==-4 && r.fpsr==0x00440088);
    }
    /* A longer group with a division must restore the second-op
     * gate. A late divide by zero commits exactly nine operations. */
    extern block mix_div;
    strict_reset();
    cpu.FPActive=1;
    struct result div={.start_pc=0x4000,.fp0=2,.fp1=1,.fp2_7={1,1,1,1,0},
                       .fpcr=X_DZ};
    execute(&cpu,mix_div,&div);
    assert(cpu.DispatchRequest && div.pc==0x4024 && div.fpiar==0x4020);
    assert(div.fp1==4 && div.fp2_7[0]==4 && div.fp2_7[1]==3 && div.fp2_7[2]==4);
    assert(completed && replayed);
    printf("Mixed FP groups: %u completed, %u exits matched scalar JIT\n",completed,replayed);
    strict_reset();
}

static void strict_groups(void)
{
    mixed_groups();
    replay_edges();
    strict_reset();
    cpu.FPActive=1;
    extern block twenty_chain;
    block *chains[]={four_chain,seven_chain,eight_chain,exact_chain,twenty_chain,twice_chain,coalesced_chain};
    unsigned lens[]={4,7,8,16,20,32,32};
    for (unsigned k=0;k<sizeof(lens)/sizeof(*lens);k++) {
        unsigned n=lens[k];
        for (unsigned pos=0;pos<=n;pos++) {
            /* The first unrepresentable sum is 2^53+1. Every earlier
             * addition is exact. Check the prefix visible on replay. */
            struct result r={.start_pc=0x4000,.fp0=0x1p53-pos,.fp1=1,
                .fpsr=0x0f44ff88,.fpiar=0x456,.fpcr=0xff00};
            cpu.DispatchRequest=0;
            execute(&cpu,chains[k],&r);
            assert(cpu.DispatchRequest==(pos<n) && r.pc==0x4000+pos*4);
            assert(r.fp0==0x1p53 && r.fp1==1);
            assert(r.fpsr==(pos ? 0x00440088 : 0x0f44ff88));
            assert(r.fpiar==(pos ? r.pc-4 : 0x456));
        }
    }
    /* CPU instructions and an observable memory operation end a run. */
    struct result r={.fp0=1,.fp1=1,.start_pc=0x4000};
    execute(&cpu,split_chain,&r);
    assert(r.d0==3 && r.fp0==5 && r.pc==0x4012 && r.fpiar==0x400e);
    r=(struct result){.fp0=1,.fp1=1,.start_pc=0x4000};
    execute(&cpu,store_stop,&r);
    assert(cpu.DispatchRequest && r.pc==0x4008 && r.fp0==3);
    /* Replay must undo every speculative destination, then commit the
     * exact prefix only. The square root would hide division by zero. */
    cpu.DispatchRequest=0;
    r=(struct result){.fp0=1,.fp1=2,.fp2_7={4,0,25},.fpcr=X_DZ,.start_pc=0x4000};
    execute(&cpu,late_divide,&r);
    assert(cpu.DispatchRequest && r.pc==0x4008 && r.fpiar==0x4004 && !r.fpsr);
    assert(r.fp0==3 && r.fp1==2 && r.fp2_7[0]==12 && !r.fp2_7[1] && r.fp2_7[2]==25);
    cpu.DispatchRequest=0;
    cpu.PC=r.pc;
    cpu.FPCR=r.fpcr;
    cpu.FP[2].d=r.fp2_7[0];
    cpu.FP[3].d=0;
    fp_step(0xf200,0x0d20);
    assert(cpu.FPFrame==0xe000 && cpu.FPIAR==0x4008 && cpu.FP[2].d==12);
    assert((cpu.FPException[0]&65535)==0xe002 && (cpu.FPSR&X_DZ));
    strict_reset();
    cpu.FPActive=1;
    /* The inexact result would disappear before the final instruction.
     * Verify strict replay creates the enabled, deferred INEX2 frame. */
    cpu.DispatchRequest=0;
    r=(struct result){.fp0=1,.fp1=0x1p-65,.fp2_7={4},.fpcr=X_INEX,.start_pc=0x4000};
    execute(&cpu,hidden_loss,&r);
    assert(cpu.DispatchRequest && r.pc==0x4004 && r.fp0==1 && !r.fpsr && r.fp2_7[1]==2);
    cpu.PC=r.pc;
    cpu.DispatchRequest=0;
    cpu.FPCR=r.fpcr;
    cpu.FP[0].d=r.fp0;
    cpu.FP[1].d=r.fp1;
    fp_step(0xf200,0x0422);
    assert(cpu.FPFrame==0xe000 && cpu.FPIAR==0x4004 && (cpu.FPSR&X_INEX));
    assert((cpu.FPException[0]&65535)==0xe001);
    desc_write(0,0x2000+49*4,0x6600);
    mapped_run(mmu_pending);
    assert(cpu.PC==0x6600 && peek32(0xfffa)==0x4008);
    strict_reset();
    cpu.FPActive=1;
    /* NaN, extended-only data, pending exceptions and single
     * precision must never slip through the speculative commit. */
    for (unsigned i=0;i<5;i++) {
        r=(struct result){.fp0=1,.fp1=1,.fp2_7={4},.start_pc=0x4000};
        cpu.DispatchRequest=0;
        cpu.FPActive=i!=3;
        cpu.FPValid=i==2;
        if (i==0) r.fp1=__builtin_nan("");
        if (i==1) r.fp1=-1;
        if (i==4) r.fpcr=64;
        execute(&cpu,hidden_loss,&r);
        /* An exact cancellation may safely be overwritten. */
        if (i==1) assert(!cpu.DispatchRequest && r.pc==0x4010 && r.fp0==6);
        else assert(cpu.DispatchRequest && r.pc==(i==0 ? 0x4004 : 0x4000) && r.fp0==1);
    }
    /* Exact cancellation in FP0 remains observable when the final
     * operation writes FP3. Compare raw bits because +0 == -0. */
    extern block live_zero;
    for(unsigned mode=0;mode<4;mode++) {
        strict_reset();
        cpu.FPActive=1;
        cpu.FPCR=mode<<4;
        r=(struct result){.fp0=1,.fp1=-1,.fp2_7={4},.fpcr=cpu.FPCR,.start_pc=cpu.PC};
        execute(&cpu,live_zero,&r);
        if(cpu.DispatchRequest) {
            assert(r.pc==0x4004 && r.fp0==1 && r.fp2_7[1]==2);
            cpu.DispatchRequest=0;
            cpu.PC=r.pc;
            cpu.FP[0].d=r.fp0;
            cpu.FP[1].d=r.fp1;
            fp_step(0xf200,0x0422);
            r.fp0=cpu.FP[0].d;
        } else assert(r.pc==0x4010 && r.fp2_7[1]==10);
        assert(r.fp0==0 && !!__builtin_signbit(r.fp0)==(mode==2));
    }
    /* Compare mixed RAW/WAW dependencies and all five operators against
     * the guest dispatcher, including negative final results. */
    for (unsigned i=1;i<=4096;i++) {
        strict_reset();
        cpu.FPActive=1;
        double x=i%64+1, y=i/64+1.5;
        double input[8]={x*x-y,y,4,7,2*x,11,12,13};
        r=(struct result){.start_pc=0x4000,.fp0=input[0],.fp1=y,
                          .fpsr=0x00440080,.fpcr=(i&3)<<4};
        for (unsigned j=0;j<8;j++) {
            cpu.FP[j].d=input[j];
            if (j>=2) r.fp2_7[j-2]=input[j];
        }
        cpu.FPSR=r.fpsr;
        cpu.FPCR=r.fpcr;
        execute(&cpu,mixed_chain,&r);
        /* FP0 cancels at the fifth instruction when x == 1. */
        assert(!!cpu.DispatchRequest==(x==1));
        unsigned committed=x==1 ? 4 : 8;
        cpu.DispatchRequest=0;
        for (unsigned j=0;j<committed;j++) fp_step(0xf200,spec_ops[j]);
        assert(cpu.PC==r.pc && cpu.FPIAR==r.fpiar && cpu.FPSR==r.fpsr);
        assert(cpu.FP[0].d==r.fp0 && cpu.FP[1].d==r.fp1);
        for (unsigned j=2;j<8;j++) assert(cpu.FP[j].d==r.fp2_7[j-2]);
    }
    puts("Strict speculation: 4096 mixed traces, replay positions, barriers and INEX2 passed");
}

#include "stress.h"
#include "nested-tests.h"
#ifdef CM5_060_HYBRID
/* Use the transactional decoder and guest RAM bus as the oracle. Check
 * every prefix, including a truncated immediate and an extended shadow. */
static void hybrid_fp_runs(void)
{
    const uint32_t code[]={
        0xf2000080, 0xf20000a7, 0xf2000922, 0xf23c4538, 0x40800000,
        0xf20341a7, 0xf2064400, 0xf2000828, 0xf2000023, 0xf2000000
    };
    for (unsigned i=0;i<sizeof code/sizeof *code;i++)
        desc_write(0,0x4000+4*i,code[i]);
    for (unsigned i=0;i<4096;i++) {
        strict_reset();
        cpu.FPCR=(i&15)<<4;
        cpu.FPSR=0x01ab00a8;
        cpu.D[3].u32=0x80000000+i;
        cpu.D[6].u32=0x3fa12345;
        put_real(0,0x3fff | ((i&16)<<11), (UINT64_C(1)<<63) | (i*UINT64_C(0x214faf0857a9b)));
        put_real(2,0x3ffb,UINT64_C(0x8000000000000001));
        unsigned bytes=(i>>5)%41;
        struct M68KState fast=cpu;
        unsigned n=m060_fp_run(&fast,physical_ram+cpu.PC,bytes);
        unsigned end=cpu.PC+bytes;
        for (unsigned j=0;j<9 && cpu.PC+4<=end;j++) {
            uint32_t word=peek32(cpu.PC);
            if (word>>16==0xf23c && cpu.PC+8>end) break;
            if (word==0xf23c4538) {
                /* The JIT resumes here. Force its guard exit as well,
                 * then compare the remainder against the same oracle. */
                assert(!n && !__builtin_memcmp(&fast,&cpu,M060_ARCH_BYTES));
                n=m060_fp_run(&fast,physical_ram+cpu.PC,end-cpu.PC);
            }
            fp_step(word>>16,word&65535);
            assert(n);
            n--;
        }
        assert(!n && !__builtin_memcmp(&fast,&cpu,M060_ARCH_BYTES));
    }
    for(unsigned i=0;i<5;i++) {
        strict_reset();
        if(i==0) cpu.PCR|=1u<<M060_DFP_BIT;
        if(i==1) cpu.FPFrame=0xe000;
        if(i==2) cpu.FPCR=X_INEX;
        if(i==3) cpu.SR|=SR_T1;
        if(i==4) cpu.SR|=SR_T0;
        struct M68KState before=cpu;
        assert(!m060_fp_run(&cpu,physical_ram+cpu.PC,32));
        assert(!__builtin_memcmp(&before,&cpu,M060_ARCH_BYTES));
    }
    strict_reset();
    cpu.D[6].u32=1; /* Unsupported single denormal, after a valid prefix. */
    desc_write(0,0x4004,0xf2064400);
    struct M68KState fast=cpu;
    assert(m060_fp_run(&fast,physical_ram+cpu.PC,8)==1);
    fp_step(0xf200,0x0080);
    assert(!__builtin_memcmp(&fast,&cpu,M060_ARCH_BYTES));
    /* A range fault must leave its destination untouched until the slow
     * path constructs the pending frame. Trace and memory forms stay out. */
    strict_reset();
    put_real(0,0x7ffe,UINT64_C(0x8000000000000000));
    desc_write(0,0x4000,0xf2000027);
    fast=cpu;
    assert(!m060_fp_run(&fast,physical_ram+cpu.PC,4));
    assert(!__builtin_memcmp(&fast,&cpu,M060_ARCH_BYTES));
    fp_step(0xf200,0x0027);
    assert(cpu.FPFrame==0xe000 && !cpu.FPActive);
    strict_reset();
    desc_write(0,0x4000,0xf2104422);
    assert(!m060_fp_run(&cpu,physical_ram+cpu.PC,4));
    for (unsigned i=0;i<9;i++) desc_write(0,0x4000+i*4,0xf2000000);
    assert(m060_fp_run(&cpu,physical_ram+cpu.PC,36)==8 && cpu.PC==0x4020);
    puts("Hybrid FP runs: 4096 prefixes and guard exits matched");
    /* Cross-check the short product against the full 128-bit path.
     * Include exact halfway cases for even and odd retained bits, two
     * normalisations, signed zeros and both extended range boundaries. */
    const uint64_t j=UINT64_C(1)<<63;
    uint64_t seed=0x68060;
    unsigned accepted=0, retries=0;
    for (unsigned i=0;i<65536;i++) {
        strict_reset();
        cpu.FPSR=0x0f5a00f0;
        unsigned e[]={0,1,8192,16382,16383,16384,24574,32766};
        seed=seed*6364136223846793005ULL+1;
        uint64_t a=seed|j;
        seed=seed*6364136223846793005ULL+1;
        uint64_t b=seed|j;
        unsigned ea=e[i&7],eb=e[(i>>3)&7];
        if ((i&255)==0) {
            ea=eb=16383;
            a=j | (UINT64_C(1)<<62);
            b=j | ((uint64_t)(1+((i>>7)&0x1fffff))<<40);
        }
        put_real(0,ea|((i&64)<<9),ea ? a : 0);
        put_real(1,eb|((i&128)<<8),eb ? b : 0);
        desc_write(0,cpu.PC,0xf2000427);
        fast=cpu;
        unsigned n=m060_fp_run(&fast,physical_ram+cpu.PC,4);
        if (!n) assert(!__builtin_memcmp(&fast,&cpu,M060_ARCH_BYTES));
        fp_step(0xf200,0x0427);
        if (n) {
            assert(n==1 && !__builtin_memcmp(&fast,&cpu,M060_ARCH_BYTES));
            ++accepted;
        } else {
            assert(cpu.FPFrame==0xe000);
            ++retries;
        }
    }
    assert(accepted && retries);
    printf("Hybrid FSGLMUL: %u matched results, %u range exits\n",accepted,retries);
}

#ifdef CM5_FP_LOOP_JOIN
#include "fixed-orbit.h"
#endif
/* Model the CM5 request boundary and resume the next translated block.
 * Enabled traps take the full dispatcher instead of the short FP run. */
static void resume_compare(struct result *r,unsigned ext,block *next)
{
#ifdef CM5_JIT_REGISTER_FCMP
    /* Normal inputs must have reached the branch directly. */
    assert(!cpu.DispatchRequest);
#else
    assert(cpu.DispatchRequest && r->pc==0x4000 && r->fpsr==0x0fabff88);
    cpu.DispatchRequest=0;
    cpu.PC=r->pc;
    cpu.FPSR=r->fpsr;
    cpu.FPCR=r->fpcr;
    __builtin_memcpy(&cpu.FP[0],&r->fp0,8);
    __builtin_memcpy(&cpu.FP[1],&r->fp1,8);
    __builtin_memcpy(&cpu.FP[2],r->fp2_7,sizeof r->fp2_7);
    desc_write(0,cpu.PC,0xf2000000u|ext);
    if (!m060_fp_run(&cpu,physical_ram+cpu.PC,4)) fp_step(0xf200,ext);
    assert(cpu.PC==0x4004);
    r->start_pc=cpu.PC;
    r->fpsr=cpu.FPSR;
    r->fpiar=cpu.FPIAR;
    execute(&cpu,next,r);
#endif
}

static void hybrid_comparisons(void)
{
#ifdef CM5_RELAXED_FP64
#ifdef CM5_FP_MIXED_SOURCE
    extern block pixel_mul,pixel_add,pixel_sub;
    uint64_t seed_pixel=0x771060;
    unsigned commits=0;
    for (unsigned i=0;i<24576;i++) {
        strict_reset();
        seed_pixel=seed_pixel*6364136223846793005ULL+1;
        unsigned kind=i%3;
        union { double d; uint64_t bits; } v={.bits=
            (seed_pixel&0x800fffffffffffffULL)|((uint64_t)(962+i%123)<<52)};
#ifdef CM5_FP64_OFFSETS
        if (i&4) v.bits=(v.bits&0x800fffffffffffffULL)|((uint64_t)(896+(i/3)%4)<<52);
        if (i&8) v.bits=(v.bits&0x800fffffffffffffULL)|((uint64_t)(766+(i/3)%130)<<52);
#endif
        if (!(i%31)) v.d=i&1 ? -0.0 : 0.0;
        if (!(i%13)) v.d=(int)(i%256)-128;
        cpu.FPActive=i%53!=0;
        cpu.FPValid=i%37==0;
        unsigned x=i%41 ? seed_pixel>>32 : 0x80000000;
        struct result r={.fp0=v.d,.d0=x,.sr=i&31,.start_pc=0x4000,.fpsr=0x0fabff80,
                         .fpcr=i%29==0 ? X_INEX : i%23==0 ? 0x10 : 0};
        execute(&cpu,kind==0 ? pixel_mul : kind==1 ? pixel_add : pixel_sub,&r);
        assert(r.d0==x && r.sr==(i&31));
        if (cpu.DispatchRequest) {
            assert(r.pc==0x4000 && r.fpsr==0x0fabff80 && !r.fpiar);
            assert(!__builtin_memcmp(&r.fp0,&v.d,8));
        } else {
            assert(cpu.FPActive && !cpu.FPValid && !r.fpcr);
            union { double d; uint64_t bits; } b={.d=(int32_t)x};
            struct m060_result_fp ref=m060_calculate(kind==0 ? 0x27 : kind==1 ? 0x22 : 0x28,
                0,m060_unpack(v.bits,64),kind ? m060_unpack(kind==1 ? 0x3e06f694 : 0x3f3e5c92,32)
                                            : m060_unpack(b.bits,64));
            assert(!ref.vector);
            uint64_t bits=m060_pack(ref.value,64);
#ifdef CM5_FP64_OFFSETS
            if (kind) {
                union { double d; uint64_t bits; } expected;
                expected.d=kind==1 ? v.d+(double)0.1318f : v.d-(double)0.7436f;
                bits=expected.bits;
                if (ref.value.sig&2047) ref.flags|=X_INEX|8;
            } else
#endif
                assert(!(ref.value.sig&2047));
            assert(!__builtin_memcmp(&bits,&r.fp0,8));
            assert(r.fpsr==(0xab0080|ref.flags) && r.fpiar==0x4000);
            assert(r.pc==0x4000+(kind ? 8 : 4));
            ++commits;
        }
    }
#ifdef CM5_FP64_OFFSETS
    /* At this scale an int32 product can be far below FLT_MIN.
     * Include exact halfway products with odd and even retained bits. */
    for (unsigned frac=0;frac<4;frac++) for (int x=-160;x<=160;x++) {
        strict_reset();
        cpu.FPActive=1;
        union { double d; uint64_t bits; } v={.d=0x1p-150+frac*0x1p-173}, b={.d=x};
        struct result r={.fp0=v.d,.d0=(uint32_t)x,.start_pc=0x4000};
        execute(&cpu,pixel_mul,&r);
        struct m060_result_fp ref=m060_calculate(0x27,0,m060_unpack(v.bits,64),
                                                 m060_unpack(b.bits,64));
        uint64_t bits=m060_pack(ref.value,64);
        assert(!cpu.DispatchRequest && r.pc==0x4004 && !ref.vector &&
               r.fpsr==ref.flags && !__builtin_memcmp(&bits,&r.fp0,8));
    }
#endif
    assert(commits>8000 && commits<24576);
    printf("Mixed FP sources: %u checked commits and %u precise exits passed\n",commits,24576-commits);
#endif
    extern block long_moves, single_move;
    for (unsigned i=0;i<4096;i++) {
        strict_reset();
        cpu.FPActive=1;
        cpu.FPValid=255;
        uint32_t raw=((i&1)<<31)|(((i>>1)&255)<<23)|
                     (i<512 ? 0 : (i*0x426457u)&0x7fffff);
        unsigned e=(raw>>23)&255;
        struct result r={.start_pc=0x4000,.d0=raw,.fp0=5,.fpsr=0x0fabff88};
        execute(&cpu,single_move,&r);
        if (e==255 || (!e && (raw<<1))) {
            assert(cpu.DispatchRequest && r.pc==0x4000 && r.fp0==5 && cpu.FPValid==255);
        } else {
            float f;
            __builtin_memcpy(&f,&raw,4);
            double expected=f;
            assert(!cpu.DispatchRequest && r.pc==0x4004 && cpu.FPValid==254);
            assert(!__builtin_memcmp(&r.fp0,&expected,8) && r.fpiar==0x4000);
            assert(r.fpsr==(0xab0088|(raw>>31 ? X_N : 0)|(e ? 0 : X_Z)));
        }
    }
    puts("FMOVE.S Dn to FPn: 4096 exact and restart cases passed");
    for (unsigned i=0;i<4096;i++) {
        strict_reset();
        cpu.FPValid=255;
        cpu.FPActive=i%13!=1;
        unsigned x=i==2 ? 0x80000000 : i*0x9e3779b9u;
        unsigned y=i==3 ? 0x7fffffff : i*0x45d9f3bu;
        struct result r={.start_pc=0x4000,.sr=i&31,.fpsr=0x0fabff88,
                         .fpcr=i%11==1 ? 0x200 : i%17==1 ? 0x40 : 0,
                         .d0=x,.d1=y,.fp0=3,.fp2_7={0,0,0,0,5}};
        execute(&cpu,long_moves,&r);
        assert(r.d0==x && r.d1==y && r.sr==(i&31));
        if (!cpu.FPActive || r.fpcr) {
            assert(cpu.DispatchRequest && r.pc==0x4000 && cpu.FPValid==255);
            assert(r.fp0==3 && r.fp2_7[4]==5 && r.fpsr==0x0fabff88);
        } else {
            assert(!cpu.DispatchRequest && r.pc==0x4008 && cpu.FPValid==0xbe);
            assert(r.fp0==(int32_t)y && r.fp2_7[4]==(int32_t)x);
            assert(r.fpiar==0x4004 && r.fpsr==(0xab0088|(!y ? X_Z : y>>31 ? X_N : 0)));
        }
    }
    puts("FMOVE.L Dn to FPn: 4096 exact and restart cases passed");
#endif
    extern block branch_eq, branch_gap, branch_ult, branch_ole, branch_oge;
    extern block cmp_gt, cmp_eq, cmp_gap, sum_gt, orbit;
    for (unsigned n=0;n<48;n++) {
        for (unsigned kind=0;kind<4;kind++) {
            strict_reset();
            cpu.FPActive=1;
            cpu.THROTTLE=kind==2;
            cpu.INT64=kind==3;
            struct result r={.start_pc=0x4000,.d0=n,.fp0=kind==1 ? 3 : 0};
            execute(&cpu,orbit,&r);
            unsigned steps=kind==1 ? 0 : kind==0 ? 48-n : 1;
            assert(!cpu.DispatchRequest && r.d0==n+steps);
#if defined(CM5_FP_LOOP_JOIN) && EMU68_INSN_COUNTER
            if (steps) assert(r.instructions==19*steps);
#endif
            assert(r.pc==0x4000+(kind==1 ? 98 : n+steps==48 ? 72 : 0));
            assert(r.fpiar==0x4000+(kind==1 ? 24 : 60));
        }
    }
    strict_reset();
#ifdef CM5_FP_LOOP_JOIN
    extern block orbit_base, orbit_alt, orbit_base_alt;
    extern block orbit_live, orbit_base_live, orbit_fixed, orbit_base_fixed;
#ifdef CM5_FP_PAIR
    /* Force a distinct high lane and verify the whole architectural
     * result on both hits and misses. Deep zoom escape counts alone
     * cannot detect stale FP registers or a wrong speculative key. */
    unsigned hits=0;
    for (unsigned k=0;k<2048;k++) {
        strict_reset();
        cpu.FPActive=1;
        double x=-.125+(k>>4)*0x1p-14, y=.25;
        double previous=x-0x1p-9;
        __builtin_memcpy(cpu.Pair,&previous,8);
        struct result first={.start_pc=0x4000,.fp2_7={0,x,y}};
        execute(&cpu,orbit,&first);
        assert(first.d0==48 && cpu.Pair[1]);
        double next=x+0x1p-9;
        assert(!__builtin_memcmp(cpu.Pair+2,&next,8));
        unsigned test=k&15;
        if (test==1) next+=0x1p-54;
        if (test==2) y+=0x1p-54;
        if (test==3) next=1.5;
        if (test==4) next=-0.;
        if (test==5) y=0x1p-31;
        if (test==6) next=0x1p-30;
        struct result a={.start_pc=0x4000,.d0=test==7,.fp2_7={0,next,y},
                         .fpsr=0x0fabff88,.sr=k&31}, b=a;
        cpu.THROTTLE=test==8;
        cpu.INT64=test==9;
        execute(&cpu,orbit,&a);
        if (test==0 || test>=10) {
            assert(!cpu.Pair[1]);
            ++hits;
        }
        unsigned request=cpu.DispatchRequest;
        strict_reset();
        cpu.FPActive=1;
        cpu.THROTTLE=test==8;
        cpu.INT64=test==9;
        execute(&cpu,orbit_base,&b);
        assert(cpu.DispatchRequest==request && a.instructions==b.instructions &&
               a.d0==b.d0 && a.d7==b.d7 && a.pc==b.pc && a.sr==b.sr &&
               a.fpsr==b.fpsr && a.fpiar==b.fpiar &&
               !__builtin_memcmp(&a.fp0,&b.fp0,16) &&
               !__builtin_memcmp(a.fp2_7,b.fp2_7,sizeof(a.fp2_7)));
    }
    /* If just the speculative lane escapes, retry scalar, then
     * re-enable pairing after a bounded number of invocations. */
    strict_reset();
    cpu.FPActive=1;
    double far=-4.0;
    __builtin_memcpy(cpu.Pair,&far,8);
    for (unsigned k=0;k<34;k++) {
        struct result r={.start_pc=0x4000,.fp2_7={0,-.125,.25}};
        execute(&cpu,orbit,&r);
        assert(!cpu.DispatchRequest && r.d0==48);
        assert(!!cpu.Pair[1]==(k==33));
    }
    printf("NEON pairs: 2048 full-state comparisons including %u hits passed\n",hits);
#endif
    for (unsigned k=0;k<512;k++) {
        static const double factor[]={0.,-0.,0x1p-31,0x1p-30,-0.25,0.5,0x1p29,0x1p30};
        struct result a={.start_pc=0x4000,.d0=k%48,.fp0=.125,
                         .fp2_7={0,-.125,.25,factor[(k>>1)&7],-.25}}, b=a;
        strict_reset();
        cpu.FPActive=1;
        execute(&cpu,k&1 ? orbit_base_live : orbit_base_fixed,&a);
        unsigned request=cpu.DispatchRequest;
        strict_reset();
        cpu.FPActive=1;
        execute(&cpu,k&1 ? orbit_live : orbit_fixed,&b);
        assert(cpu.DispatchRequest==request && a.instructions==b.instructions &&
               a.d0==b.d0 && a.d7==b.d7 && a.pc==b.pc && a.sr==b.sr &&
               a.fpsr==b.fpsr && a.fpiar==b.fpiar &&
               !__builtin_memcmp(&a.fp0,&b.fp0,16) &&
               !__builtin_memcmp(a.fp2_7,b.fp2_7,sizeof(a.fp2_7)));
    }
    puts("Mixed FP loop: 512 live intermediate and invariant input checks passed");
    /* Escape after 2, 3, 4 or 5 updates. Both bank parities must
     * discard a speculative update, including the reduction outputs. */
    static const double delta[]={1.5,1.,0.6,0.5};
    for (unsigned k=0;k<4;k++) {
        struct result a={.start_pc=0x4000,.fp2_7={0,delta[k],-0.}}, b=a;
        strict_reset();
        cpu.FPActive=1;
        execute(&cpu,orbit_base,&a);
        strict_reset();
        cpu.FPActive=1;
        execute(&cpu,orbit,&b);
        assert(!cpu.DispatchRequest && b.d0==k+2 && b.pc==0x4000+98);
        assert(a.instructions==b.instructions && a.pc==b.pc && a.sr==b.sr &&
               a.fpsr==b.fpsr && a.fpiar==b.fpiar && a.d7==b.d7 &&
               !__builtin_memcmp(&a.fp0,&b.fp0,16) &&
               !__builtin_memcmp(a.fp2_7,b.fp2_7,sizeof(a.fp2_7)));
    }
    unsigned misses=0;
    for (unsigned k=0;k<8192;k++) {
        struct result in={.start_pc=0x4000,.fpsr=0x0fabff88,.sr=k&31,
                          .fpcr=k&1024 ? X_INEX : 0};
        in.fp2_7[1]=((int)(k%32)-22)/16.;
        in.fp2_7[2]=((int)((k/32)%32)-16)/16.;
        if (k&2048) in.fp2_7[2]=k&1 ? 0x1p-62 : 0x1p61;
        if (k>=4096) {
            /* Exercise the compact loop on non-dyadic offsets, signed
             * zeros, both sides of the narrower guard and short tails. */
            static const double edge[]={0.,-0.,0x1p-31,0x1p-30,-0x1p-30,
                0x1.fffffffffffffp-31,0x1p29,-0x1p29};
            in.d0=(k>>3)%48;
            in.d1=(k>>3)%17;
            in.fpcr=0;
            in.fp0=(k&8) ? edge[k&7] : (int)(k%17)/31.;
            in.fp2_7[4]=(k&16) ? edge[(k>>5)&7] : -(int)(k%19)/29.;
            in.fp2_7[1]=(k&256) ? edge[k&7] : -(int)(k%31)/37.;
            in.fp2_7[2]=(k&512) ? edge[(k>>5)&7] : (int)(k%13)/43.;
        }
        struct result a=in,b=in;
        strict_reset();
        cpu.FPActive=1;
        cpu.FPValid=k%11==0 ? 16 : 0;
        unsigned alt=k>=4096 && (k&128);
        execute(&cpu,alt ? orbit_base_alt : orbit_base,&a);
        unsigned dispatch=cpu.DispatchRequest, valid=cpu.FPValid;
        misses+=!!dispatch;
        strict_reset();
        cpu.FPActive=1;
        cpu.FPValid=k%11==0 ? 16 : 0;
        execute(&cpu,alt ? orbit_alt : orbit,&b);
        assert(a.instructions==b.instructions);
        assert(cpu.FPValid==valid && cpu.DispatchRequest==dispatch && a.pc==b.pc && a.d0==b.d0 &&
               a.d1==b.d1 && a.d7==b.d7 && a.sr==b.sr && a.fpsr==b.fpsr && a.fpiar==b.fpiar &&
               !__builtin_memcmp(&a.fp0,&b.fp0,16) &&
               !__builtin_memcmp(a.fp2_7,b.fp2_7,sizeof(a.fp2_7)));
    }
    assert(misses && misses<8192);
    printf("Mixed FP loop: 8192 joined comparisons, %u restarts matched\n",misses);
    for (unsigned k=0;k<2;k++) {
        strict_reset();
        cpu.FPActive=1;
        clock_t t=clock();
        for (unsigned j=0;j<10000;j++) {
            struct result r={.start_pc=0x4000,.fp2_7={0,-0.125,0.25}};
            execute(&cpu,k ? orbit : orbit_base,&r);
            assert(r.d0==48 && !cpu.DispatchRequest);
        }
        printf("Mixed FP loop %s %.2f ns/iteration (Mac CPU time)\n",
               k ? "joined" : "base",1e9*(clock()-t)/CLOCKS_PER_SEC/480000);
    }
#endif
    puts("Mixed FP loop: 192 escape, count, interrupt and throttle cases passed");
    /* Exact products cover both branch directions, equality, zero
     * and scalar replay when a destination has an extended shadow. */
    for (unsigned k=0;k<4096;k++) {
        strict_reset();
        cpu.FPActive=1;
        cpu.FPValid=k&1 ? 1u<<7 : 0;
        double x=((int)((k>>1)&31)-16)/4.0;
        double y=((int)((k>>6)&31)-16)/4.0;
        double sum=x*x+y*y;
        struct result r={.start_pc=0x4000,.fp0=x,.fp2_7={0,0,0,0,y,0},
                         .fpsr=0x0fabff88,.sr=0x271f,.fpcr=k&2048 ? X_INEX : 0};
        execute(&cpu,sum_gt,&r);
        unsigned flags=sum<4 ? X_N : sum==4 ? X_Z : 0;
        assert(!cpu.DispatchRequest && !cpu.FPValid && r.sr==0x271f);
        assert(r.fp1==x*x && r.fp2_7[0]==y*y && r.fp2_7[5]==sum);
        assert(r.fpsr==(0xab0088|flags) && r.fpiar==0x4018);
        assert(r.pc==0x4020+(sum>4 ? 66 : 4));
    }
    puts("Hybrid expression and FBGT: 4096 branch and status checks passed");
    for (unsigned i=0;i<2;i++) for (unsigned k=0;k<9;k++) {
        double values[]={-3,1,4,5,-0.0,0x1p-1074,__builtin_inf(),__builtin_nan(""),2};
        strict_reset();
        cpu.FPActive=1;
        cpu.FPValid=k==8 ? 1 : 128;
        struct result r={.start_pc=0x4000,.fp0=values[k],.fp1=-3,
                         .fpsr=0x0fabff88,.sr=0x15};
        execute(&cpu,i ? cmp_eq : cmp_gt,&r);
        assert(r.sr==0x15 && r.fp1==-3);
        if (k>=5) {
            assert(cpu.DispatchRequest && r.pc==0x4000 && r.fpsr==0x0fabff88);
            continue;
        }
        if (i) resume_compare(&r,0x0438,branch_eq);
        unsigned flags=i ? (k==0 ? X_Z|X_N : 0) : (k<2 || k==4) ? X_N : k==2 ? X_Z : 0;
        unsigned taken=i ? k==0 : k==3;
        assert(!cpu.DispatchRequest && r.fpsr==(0xab0088|flags));
        assert(r.fpiar==0x4000 && r.pc==0x4000+(i ? 4 : 8)+(taken ? 66 : 4));
    }
    for (unsigned k=0;k<4;k++) {
        strict_reset();
        cpu.FPActive=k!=0;
        cpu.FPValid=k==1 ? 2 : 0;
        struct result r={.start_pc=0x4000,.fp0=1,.fp1=k==2 ? 0x1p-1074 :
                         k==3 ? __builtin_nan("") : 1,.fpsr=0x0fabff88};
        execute(&cpu,cmp_eq,&r);
        assert(cpu.DispatchRequest && r.pc==0x4000 && r.fpsr==0x0fabff88);
    }
    /* Include both signs of zero, exponent boundaries and exact ties.
     * ADDQ changes the integer flags between FCMP and FBEQ in cmp_gap.
     * The branch must still use the FP result. */
    uint64_t seed=0x68060;
    for (unsigned k=0;k<4096;k++) {
        union { uint64_t u; double d; } a,b;
        seed=seed*6364136223846793005ULL+1;
        a.u=(seed&0x800fffffffffffffULL) | ((uint64_t)(1+k%2046)<<52);
        seed=seed*6364136223846793005ULL+1;
        b.u=(seed&0x800fffffffffffffULL) |
            ((uint64_t)(2046-k%2046)<<52);
        if (!(k%3)) b.u=a.u;
        if (!(k%7)) { a.u&=1ULL<<63; b.u=a.u^(1ULL<<63); }
        strict_reset();
        cpu.FPActive=1;
        struct result r={.start_pc=0x4000,.fp0=a.d,.fp1=b.d,.fpsr=0x0fabff88,
                         .fpcr=(k&0xfff)<<4,.d0=k};
        struct m060_result_fp expected=m060_calculate(0x38,r.fpcr,
                                     m060_unpack(a.u,64),m060_unpack(b.u,64));
        execute(&cpu,k&1 ? cmp_gap : cmp_eq,&r);
        resume_compare(&r,0x0438,k&1 ? branch_gap : branch_eq);
        unsigned taken=(expected.flags&X_Z)!=0;
        assert(!cpu.DispatchRequest && r.fpsr==(0xab0088|expected.flags));
        assert(r.fpiar==0x4000 && r.pc==0x4004+2*(k&1)+(taken ? 66 : 4));
        assert(r.d0==k+(k&1));
    }
#ifdef CM5_JIT_REGISTER_FCMP
    /* FMOVE FP0,FP3 then FCMP FP3,FP1 and FBOLE. The move must commit
     * on its own, with a fresh PC and no dispatch request at FCMP. */
    extern block move_before_cmp, cmp_ole;
    /* Match native ARM branch exits against the software 060 flags.
     * The first block must stop before FCMP, even at a signed-zero tie. */
#define PREDICATES(X) X(0) X(1) X(2) X(3) X(4) X(5) X(6) X(7) \
    X(8) X(9) X(10) X(11) X(12) X(13) X(14) X(15) \
    X(16) X(17) X(18) X(19) X(20) X(21) X(22) X(23) \
    X(24) X(25) X(26) X(27) X(28) X(29) X(30) X(31)
#define DECLARE(n) extern block predicate_##n, between_##n;
    PREDICATES(DECLARE)
#undef DECLARE
#define ADDRESS(n) predicate_##n,
    block *predicates[]={PREDICATES(ADDRESS)};
#undef ADDRESS
#define ADDRESS(n) between_##n,
    block *between[]={PREDICATES(ADDRESS)};
#undef ADDRESS
#undef PREDICATES
    for (unsigned k=0;k<16384;k++) {
        union { uint64_t u; double d; } a,b;
        seed=seed*6364136223846793005ULL+1;
        a.u=(seed&0x800fffffffffffffULL)|((1+(seed>>32)%2046)<<52);
        seed=seed*6364136223846793005ULL+1;
        b.u=(seed&0x800fffffffffffffULL)|((1+(seed>>32)%2046)<<52);
        if (!(k%5)) b.u=a.u;
        if (!(k%7)) { a.u&=1ULL<<63; b.u=a.u^(1ULL<<63); }
        strict_reset();
        cpu.FPActive=1;
        struct result r={.start_pc=0x4000,.fp0=b.d,.fp1=a.d,.sr=0x15,.fpcr=(k>>5&3)<<4};
        execute(&cpu,move_before_cmp,&r);
        assert(!cpu.DispatchRequest && r.pc==0x4004);
        assert(!__builtin_memcmp(&r.fp2_7[1],&b.d,8));
        r.start_pc=r.pc;
        unsigned cond=k&31;
        uint32_t pattern=(cond+1)*0x9e3779b9u;
        unsigned gap=(k&32) ? 1+(pattern>>30) : 0;
        r.d0=100;
        execute(&cpu,gap ? between[cond] : predicates[cond],&r);
        unsigned adds=__builtin_popcount(pattern&((1u<<gap)-1));
        assert(r.d0==100+2*adds-gap);
        unsigned cc=m060_calculate(0x38,r.fpcr,m060_unpack(a.u,64),m060_unpack(b.u,64)).flags;
        unsigned relation=(cc&X_Z) ? 1 : (cc&X_N) ? 4 : 2;
        assert(!cpu.DispatchRequest && r.fpsr==cc && r.fpiar==0x4004 && r.sr==(gap ? 0 : 0x15));
        assert(r.pc==0x4004+2*gap+((k&relation) ? 6+0x40 : 8));
    }
    puts("Hybrid FCMP: 16384 differential exits across all 32 predicates passed");
    for (int i=-1;i<=1;i++) {
        strict_reset();
        cpu.FPActive=1;
        struct result r={.start_pc=0x4000,.fp0=i,.fp1=0,.fp2_7={0,17},.sr=0x15};
        execute(&cpu,move_before_cmp,&r);
        assert(!cpu.DispatchRequest && r.pc==0x4004 && r.fp2_7[1]==i);
        assert(r.fpiar==0x4000 && r.fpsr==(i<0 ? X_N : i ? 0 : X_Z));
        r.start_pc=r.pc;
        execute(&cpu,cmp_ole,&r);
        assert(!cpu.DispatchRequest && r.pc==0x4004+(i>=0 ? 6+0x136 : 8));
        assert(r.fpiar==0x4004 && r.sr==0x15 && r.fpsr==(i>0 ? X_N : i ? 0 : X_Z));
    }
    /* FP1 has a low bit beyond binary64 precision. Its mirror ties
     * with FP3 but the extended value is larger, so FBOLE must fall
     * through. Retry the comparison without repeating the move. */
    {
        strict_reset();
        cpu.FPActive=1;
        put_real(1,0x3fff,UINT64_C(0x8000000000000001));
        struct result r={.start_pc=0x4000,.fp0=1,.fp1=1,.fp2_7={0,17},.sr=0x15};
        execute(&cpu,move_before_cmp,&r);
        assert(!cpu.DispatchRequest && r.pc==0x4004 && r.fp2_7[1]==1);
        r.start_pc=r.pc;
        execute(&cpu,cmp_ole,&r);
        assert(cpu.DispatchRequest && r.pc==0x4004 && r.fpiar==0x4000);
        assert(r.fpsr==0 && r.fp2_7[1]==1 && cpu.FPValid==2);
        cpu.DispatchRequest=0;
        cpu.PC=r.pc;
        __builtin_memcpy(&cpu.FP[3],&r.fp2_7[1],8);
        fp_step(0xf200,0x0cb8);
        assert(cpu.PC==0x4008 && cpu.FPIAR==0x4004 && cpu.FPSR==0);
        r.start_pc=cpu.PC;
        r.fpsr=cpu.FPSR;
        r.fpiar=cpu.FPIAR;
        execute(&cpu,branch_ole,&r);
        assert(!cpu.DispatchRequest && r.pc==0x400c && r.sr==0x15);
    }
#endif
    /* Animated geometry uses ordered and unordered predicates with
     * deferred PC advances and nonzero FP register numbers. Exercise
     * both exits, especially equality at a keyframe and signed zero. */
    extern block cmp_ult, cmp_ole, cmp_oge;
    block *comparisons[]={cmp_ult,cmp_ole,cmp_oge};
    block *branches[]={branch_ult,branch_ole,branch_oge};
    const unsigned offsets[]={0x12,0x136,0x86};
    const double values[]={0.,-0.,-1.,1.,-2.,2.,0x1.0000000000001p0};
    for (unsigned k=0;k<3;k++) for (unsigned i=0;i<7;i++) for (unsigned j=0;j<7;j++) {
        strict_reset();
        cpu.FPActive=1;
        double a=values[i], b=values[j];
        struct result r={.start_pc=0x4000,.fp1=a,.fp2_7={b,b},.fpsr=0x0fabff88,.sr=0x15};
        execute(&cpu,comparisons[k],&r);
        resume_compare(&r,k==1 ? 0x0cb8 : 0x08b8,branches[k]);
        bool taken=k==0 ? a<b : k==1 ? a<=b : a>=b;
        unsigned flags=(a==b ? X_Z : 0) | (a<b || (a==b && __builtin_signbit(a)) ? X_N : 0);
        assert(!cpu.DispatchRequest && r.pc==0x4000+(taken ? 6+offsets[k] : 8));
        assert(r.fpsr==(0xab0088|flags) && r.fpiar==0x4000 && r.sr==0x15);
    }
    puts("Hybrid register FCMP and FBcc: 147 ordered-input branch checks passed");
    puts("Hybrid FCMP and FBcc: 4096 differential cases plus immediate and guard checks passed");
}

#include "mixed-ops.h"
#include "mixed-profile.h"
#include "register-tests.h"
static void backedge_tests(void)
{
    extern block fp_loop_hot,fp_loop;
    unsigned exits=0;
    for (unsigned i=0;i<4096;i++) {
        unsigned n=8+(i%25);
        struct result x={.start_pc=0x4000,.d0=n,.sr=0x2700|(i&31),.fp0=1,.fp1=1,
            .fp2_7={1,1,1,1},.fpsr=0x0f44ff88,.fpiar=0x456,.fpcr=(i&3)*16|0xff00};
        switch ((i/25)%8) {
        case 0: x.fp1=0x1p53-20-(i%80); break;
        case 1: x.fp0=2; x.fp2_7[2]=0x1p1000; break;
        case 2: x.fp0=0.5; x.fp2_7[0]=0x1p-980; break;
        case 3: x.fp0=-1; x.fp2_7[3]=-2; break;
        case 4: x.d0=0x80000010; break;
        case 5: x.fp2_7[2]=__builtin_inf(); break;
        case 6: x.fp2_7[0]=__builtin_nan(""); break;
        }
        strict_reset();
        cpu.FPActive=1;
        cpu.FPValid=i%17==0 ? 1u<<((i/17)%8) : 0;
        cpu.INT64=i%29==0 ? 1ull<<40 : 0;
        cpu.THROTTLE=i%31==0;
        struct result y=x;
        struct M68KState before=cpu;
        execute(&cpu,fp_loop_hot,&x);
        unsigned request=cpu.DispatchRequest;
        cpu=before;
        do {
            execute(&cpu,fp_loop,&y);
        } while (!cpu.DispatchRequest && !cpu.INT64 && !cpu.THROTTLE &&
                 y.d0>=4 && y.d0<0x7ffffffc);
        assert(request==cpu.DispatchRequest && x.pc==y.pc && x.fpiar==y.fpiar);
        assert(x.d0==y.d0 && x.sr==y.sr && x.fpcr==y.fpcr && x.fpsr==y.fpsr);
        assert(!__builtin_memcmp(&x.fp0,&y.fp0,16));
        assert(!__builtin_memcmp(x.fp2_7,y.fp2_7,sizeof x.fp2_7));
        if (request) ++exits;
    }
    /* First operation of pass five fails after four successful passes.
     * The pre-fault FPIAR, counter and SUBQ flags must all be visible. */
    extern block fp_loop_hot_trap;
    strict_reset();
    cpu.FPActive=1;
    struct result late={.start_pc=0x4000,.d0=8,.sr=0x271f,.fp0=0x1p-17,
                        .fp2_7={1,1,1,1},.fpcr=X_INEX};
    execute(&cpu,fp_loop_hot_trap,&late);
    assert(cpu.DispatchRequest && late.pc==0x4000 && late.d0==4 && late.sr==0x2700);
    assert(late.fpiar==0x401c && late.fp1==1+0x1p-17+0x1p-34+0x1p-51 &&
           late.fp2_7[3]==0x1p-68);
    cpu.PC=late.pc;
    cpu.FPCR=late.fpcr;
    cpu.FP[1].d=late.fp1;
    cpu.FP[5].d=late.fp2_7[3];
    cpu.DispatchRequest=0;
    fp_step(0xf200,0x14a2);
    assert(cpu.FPFrame==0xe000 && cpu.FPIAR==0x4000 && (cpu.FPSR&X_INEX));
    assert((cpu.FPException[0]&65535)==0xe001);
    assert(exits && exits<4096);
    printf("FP loop back edges: 4096 comparisons, %u exits matched\n",exits);
    strict_reset();
    cpu.FPActive=1;
    struct result r={.fp0=1,.fp1=1,.fp2_7={1,1,1,0}};
    extern block fp_loop_poll,fp_loop_hot_poll;
    /* Make every iteration observable, unlike the identity timing loop.
     * Each destination receives five updates per pass. */
    struct result long_run={.start_pc=0x4000,.d0=128,.fp0=2,.fp1=1,
                            .fp2_7={1,2,-1,3}};
    execute(&cpu,fp_loop_hot_poll,&long_run);
    assert(!cpu.DispatchRequest && !long_run.d0 && long_run.pc==0x4056);
    assert(long_run.fpiar==0x404c && (long_run.fpsr&X_N));
    assert(long_run.fp1==1921 && long_run.fp2_7[1]==1922);
    assert(long_run.fp2_7[0]==0x1p640 && long_run.fp2_7[2]==-0x1p640);
    for (unsigned k=0;k<2;k++) {
        double t[7];
        for (int i=0;i<7;i++) {
            uint64_t start=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
            for (unsigned j=0;j<1000;j++) {
                r.d0=256;
                execute(&cpu,k ? fp_loop_hot_poll : fp_loop_poll,&r);
                assert(!r.d0 && !cpu.DispatchRequest && r.pc==86);
            }
            t[i]=(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-start)/(1000.0*256*20);
            for (int j=i;j && t[j]<t[j-1];j--) {
                double swap=t[j]; t[j]=t[j-1]; t[j-1]=swap;
            }
        }
        printf("Counted FP x256 %s: %.3f ns/op (Mac median)\n",k ? "direct" : "normal",t[3]);
    }
    strict_reset();
}

static void counted_tests(void)
{
    extern block fp_loop,fp_loop_base;
    unsigned passed=0,missed=0;
    for (unsigned i=0;i<8192;i++) {
        struct result x={.start_pc=0x4000,.d0=(i>>5)%9,.fp0=1,.fp1=1,.fp2_7={1,1,1,0},
            .fpsr=0x0f44ff88,.fpiar=0x456,.fpcr=((i>>9)&3)*16|((i*37&255)<<8),.sr=i&31};
        unsigned pos=i%20;
        switch ((i/288)%8) {
        case 0: x.fp1=0x1p53-pos; x.fp2_7[3]=1; break;
        case 1: x.fp0=2; x.fp2_7[0]=0x1p1023/(1u<<pos); break;
        case 2: x.fp0=0.5; x.fp2_7[2]=0x1p-1022*(1u<<pos); break;
        case 3: x.fp2_7[3]=-1; x.fp1=pos+0.5; break;
        case 4: x.fp2_7[1]=__builtin_nan(""); break;
        case 5: x.fp0=0.1; break;
        case 6: x.fpcr|=64; break;
        }
        struct result y=x;
        strict_reset();
        cpu.FPActive=1;
        cpu.FPValid=i%11==0 ? 1u<<((i/11)%8) : 0;
        struct M68KState before=cpu;
        execute(&cpu,fp_loop,&x);
        unsigned request=cpu.DispatchRequest;
        assert(cpu.FPValid==before.FPValid);
        cpu=before;
        execute(&cpu,fp_loop_base,&y);
        assert(request==cpu.DispatchRequest && x.pc==y.pc && x.fpiar==y.fpiar);
        assert(x.d0==y.d0 && x.sr==y.sr && x.fpcr==y.fpcr && x.fpsr==y.fpsr);
        assert(!__builtin_memcmp(&x.fp0,&y.fp0,16));
        assert(!__builtin_memcmp(x.fp2_7,y.fp2_7,sizeof x.fp2_7));
        if (request) ++missed; else ++passed;
    }
    /* A loop boundary can coincide with exact cancellation. Verify
     * the overwritten signed zero even when scalar dispatch stops. */
    for (unsigned mode=0;mode<4;mode++) {
        strict_reset();
        cpu.FPActive=1;
        struct result r={.start_pc=0x4000,.d0=4,.fp0=1,.fp1=15,.fp2_7={1,1,1,-1},
                         .fpcr=mode<<4,.fpsr=0x0f44ff88};
        execute(&cpu,fp_loop,&r);
        assert(!cpu.DispatchRequest && !r.d0 && r.pc==0x4056 && r.fpiar==0x404c);
        assert(r.fp1==-5 && r.fp2_7[1]==-19 && r.fpsr==0x00440088);
    }
    /* A binary64 miss that is still exact in extended precision. */
    strict_reset();
    cpu.FPActive=1;
    struct result late={.start_pc=0x4000,.d0=4,.fp0=1,.fp1=0x1p53-19,
                        .fp2_7={1,1,1,1},.fpcr=X_INEX};
    execute(&cpu,fp_loop,&late);
    assert(cpu.DispatchRequest && late.pc==0x4040 && late.d0==1 &&
           late.fpiar==0x403c && late.fp1==0x1p53 && late.fp2_7[1]==20);
    cpu.PC=late.pc;
    cpu.FPCR=late.fpcr;
    cpu.FP[1].d=late.fp1;
    cpu.FP[5].d=1;
    cpu.DispatchRequest=0;
    fp_step(0xf200,0x14a2);
    assert(cpu.FPFrame==0x6000 && !(cpu.FPSR&X_INEX) && (cpu.FPValid&2) && cpu.FPSig[1]==0x8000000000000400ull);
    /* 1 + 2^-22 + 2^-44 is exact. The next addition of 2^-66
     * requires an enabled INEX2 exception at the head of pass four. */
    extern block fp_loop_trap;
    strict_reset();
    cpu.FPActive=1;
    late=(struct result){.start_pc=0x4000,.d0=4,.fp0=0x1p-22,.fp1=0,
                         .fp2_7={1,1,1,1},.fpcr=X_INEX};
    execute(&cpu,fp_loop_trap,&late);
    assert(cpu.DispatchRequest && late.pc==0x4000 && late.d0==1 &&
           late.fpiar==0x401c && late.fp1==1+0x1p-22+0x1p-44 && late.fp2_7[3]==0x1p-66);
    cpu.PC=late.pc;
    cpu.FPCR=late.fpcr;
    cpu.FP[1].d=late.fp1;
    cpu.FP[5].d=late.fp2_7[3];
    cpu.DispatchRequest=0;
    fp_step(0xf200,0x14a2);
    assert(cpu.FPFrame==0xe000 && cpu.FPIAR==0x4000 && (cpu.FPSR&X_INEX));
    assert((cpu.FPException[0]&65535)==0xe001);
    assert(passed && missed);
    printf("Counted FP loops: %u completed, %u precise exits matched unfused JIT\n",passed,missed);
    strict_reset();
    cpu.FPActive=1;
    for (unsigned k=0;k<2;k++) {
        struct result r={.fp0=1,.fp1=1,.fp2_7={1,1,1,0}};
        double t[7];
        for (int i=0;i<7;i++) {
            uint64_t start=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
            for (unsigned j=0;j<50000;j++) {
                r.d0=4;
                execute(&cpu,k ? fp_loop : fp_loop_base,&r);
            }
            assert(!r.d0 && !cpu.DispatchRequest && r.pc==86);
            t[i]=(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-start)/(50000.0*80);
            for (int j=i;j && t[j]<t[j-1];j--) {
                double x=t[j]; t[j]=t[j-1]; t[j-1]=x;
            }
        }
        printf("Counted FP x4 %s: %.3f ns/op (Mac median)\n",k ? "fused" : "base",t[3]);
    }
    strict_reset();
}

static int hybrid_tests(void)
{
    backedge_tests();
    counted_tests();
    mixed_groups();
    hybrid_fp_runs();
    expression_guards();
    expression_samples();
    hybrid_profile(false);
    hybrid_profile(true);
    hybrid_register_tests();
    hybrid_comparisons();
#ifdef CM5_FP_LOOP_JOIN
    fixed_orbit();
#ifdef CM5_FP_MIXED_SOURCE
    pixel_profile();
#endif
#endif
    extern block gapadd, gapsub, gapmul, gapdiv, baseadd, basesub, basemul, basediv;
    block *fast[]={gapadd,gapsub,gapmul,gapdiv}, *slow[]={baseadd,basesub,basemul,basediv};
    unsigned passes=0, misses=0;
    for(unsigned op=0;op<4;op++) for(unsigned i=0;i<4096;i++) {
        double a[]={1,0x1p53-(i%16),-8,0x1p-1015,0x1p1019,0,-0.0,0x1.8p-17};
        double b[]={1,2,0,-1,0.1,0.5,3,0x1p-53};
        struct result initial={.d0=i*0x963999du,.sr=i&31,.fp0=a[i%8],.fp1=b[(i/8)%8],
            .start_pc=0x4000,.fpsr=0x8030f8,.fpcr=((i>>6)&15)<<4 | ((i*37&255)<<8)};
        struct result x=initial,y=initial;
        strict_reset();
        cpu.FPActive=1;
        cpu.FPValid=(i>>10)==3 ? 1 : (i>>10)==2 ? 2 : 128;
        struct M68KState before=cpu;
        execute(&cpu,fast[op],&x);
        unsigned request=cpu.DispatchRequest;
        assert(cpu.FPValid==before.FPValid);
        cpu=before;
        execute(&cpu,slow[op],&y);
        if (request!=cpu.DispatchRequest || x.pc!=y.pc || x.fpiar!=y.fpiar)
            fprintf(stderr,"Hybrid op=%u case=%u PC %x/%x FPIAR %x/%x\n",
                    op,i,x.pc,y.pc,x.fpiar,y.fpiar);
        assert(request==cpu.DispatchRequest && x.pc==y.pc && x.fpiar==y.fpiar);
        assert(x.sr==y.sr && x.d0==y.d0 && x.fpsr==y.fpsr && x.fpcr==y.fpcr);
        assert(!__builtin_memcmp(&x.fp0,&y.fp0,16));
        if (request) misses++; else passes++;
    }
    /* The first inexact binary64 sum must request precisely the
     * original opcode. Its paired ADDQ has not yet executed. */
    for (unsigned n=0;n<16;n++) {
        strict_reset();
        cpu.FPActive=1;
        struct result r={.start_pc=0x4000,.fp0=0x1p53-n,.fp1=1,.fpcr=0x200};
        execute(&cpu,gapadd,&r);
        assert(cpu.DispatchRequest && r.d0==n && r.fp0==0x1p53 && r.pc==0x4000+6*n);
    }
    double times[2][7];
    for (unsigned trial=0;trial<7;trial++) for(unsigned j=0;j<2;j++) {
        unsigned k=j^(trial&1);
        strict_reset();
        cpu.FPActive=1;
        cpu.FPValid=128;
        struct result r={.fp0=1,.fp1=1};
        block *fn=k ? baseadd : gapadd;
        clock_t start=clock();
        for(unsigned i=0;i<200000;i++) execute(&cpu,fn,&r);
        double t=1e9*(clock()-start)/CLOCKS_PER_SEC/3200000;
        assert(!cpu.DispatchRequest && r.fp0==3200001 && r.d0==3200000);
        unsigned pos=trial;
        while(pos && times[k][pos-1]>t) {
            times[k][pos]=times[k][pos-1];
            pos--;
        }
        times[k][pos]=t;
    }
    printf("Hybrid FADD/ADDQ x16: %.3f grouped, %.3f scalar ns/pair (median Mac CPU time)\n",
           times[0][3],times[1][3]);
    assert(passes && misses);
    printf("Hybrid register spans: %u complete, %u precise exits match scalar JIT\n",passes,misses);
    return 0;
}
#endif

static int strict_tests(int argc, char **argv)
{
#ifdef CM5_060_HYBRID
    return hybrid_tests();
#endif
    if (argc==2 && !__builtin_strcmp(argv[1],"--differential")) return strict_diff();
    uint64_t j=UINT64_C(1)<<63;
    stress_tests();
    nested_fp();
    strict_frames();
    pending_recovery();
    frame_restart();
    strict_groups();
    fp_matrix();
    operand_classes();
    snan_stores();
    fp_priority();
    injected_chains();
    strict_reset();
    cpu.FPActive=1;
    struct result chain={.fp0=1,.fp1=1,.start_pc=0x4000};
    execute(&cpu,exact_chain,&chain);
    assert(!cpu.DispatchRequest && chain.fp0==17 && chain.pc==0x4040);
    chain=(struct result){.fp0=0x1.fffffffffffffp52,.fp1=1,.start_pc=0x4000};
    execute(&cpu,exact_chain,&chain);
    assert(cpu.DispatchRequest && chain.fp0==0x1p53 && chain.pc==0x4004);
    cpu.DispatchRequest=0;
    chain=(struct result){.fp1=4,.start_pc=0x4000};
    execute(&cpu,request_sqrt,&chain);
    assert(!cpu.DispatchRequest && chain.fp0==2 && chain.pc==0x4004);
    chain=(struct result){.fp0=1,.fp1=1,.fpcr=64,.start_pc=0x4000};
    execute(&cpu,request_add,&chain);
    assert(cpu.DispatchRequest && chain.pc==0x4000 && chain.fp0==1);
    cpu.DispatchRequest=0;
    const char *labels[]={"exact FADD x16", "per-op FADD x16", "first-op replay",
                          "first-op per-op exit", "extended FADD (simulated dispatch)"};
    double samples[5][7];
    for (unsigned trial=0;trial<7;++trial) {
        strict_reset();
        cpu.FPActive=1;
        for (unsigned j=0;j<4;j++) {
            unsigned k=j^(trial&1);
            block *fn=k&1 ? strict_baseline : exact_chain;
            chain=(struct result){.fp0=1,.fp1=k>=2 ? 0x1p-63 : 1};
            cpu.DispatchRequest=0;
            clock_t start=clock();
            for (unsigned i=0;i<200000;++i) execute(&cpu,fn,&chain);
            samples[k][trial]=1e9*(clock()-start)/CLOCKS_PER_SEC/(k>=2 ? 200000 : 3200000);
            assert(chain.fp0==(k>=2 ? 1 : 3200001) && cpu.DispatchRequest==(k>=2));
        }
        cpu.DispatchRequest=0;
        put_real(0,0x3fff,j+1);
        put_real(1,0x3fff-63,j);
        clock_t start=clock();
        for (unsigned i=0;i<100000;++i) {
            cpu.PC=0x4000;
            fp_step(0xf200,0x422);
        }
        samples[4][trial]=1e9*(clock()-start)/CLOCKS_PER_SEC/100000;
        assert(cpu.FPSig[0]==j+100001);
    }
    for (unsigned k=0;k<5;++k) {
        double *times=samples[k];
        for (unsigned i=1;i<7;++i)
            for (unsigned n=i;n && times[n]<times[n-1];--n) {
                double tmp=times[n];
                times[n]=times[n-1];
                times[n-1]=tmp;
            }
        printf("Strict 060 %s %.3f ns/op (median Mac CPU time)\n",labels[k],times[3]);
    }
    strict_reset();
    struct result r={.start_pc=cpu.PC};
    execute(&cpu,request_add,&r);
    assert(cpu.DispatchRequest && r.pc==cpu.PC);
    cpu.DispatchRequest=0;
    cpu.FPActive=1;
    r=(struct result){.start_pc=0x8000,.fp0=1,.fp1=-3,.fpsr=0x07441208};
    execute(&cpu,request_add,&r);
    assert(!cpu.DispatchRequest && r.pc==0x8004 && r.fp0==-2 && r.fpsr==0x08440008);
    r=(struct result){.start_pc=0x8000,.fp0=1,.fp1=0x1p-63};
    execute(&cpu,request_add,&r);
    assert(cpu.DispatchRequest && r.pc==0x8000 && r.fp0==1 && r.fpsr==0);
    cpu.DispatchRequest=0;
    put_real(0,0x3fff,j);
    put_real(1,0x3fff-63,j);
    fp_step(0xf200,0x0422);
    assert(cpu.FPSig[0]==j+1 && cpu.PC==0x4004 && !cpu.FPSR);
    fp_step(0xf210,0x6800);
    assert(peek32(0x8000)==0x3fff0000 && peek32(0x8008)==1);
    fp_step(0xf210,0x4900);
    assert(cpu.FPSig[2]==j+1 && cpu.FPExp[2]==0x3fff);
    fp_step(0xf200,0x0828);
    assert(cpu.FPSig[0]==0 && cpu.FPSR==X_Z);
    puts("Strict 060 JIT request, arithmetic and X transfers passed");
    return 0;
}
