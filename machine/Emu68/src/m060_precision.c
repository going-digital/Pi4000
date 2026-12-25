/* SPDX-License-Identifier: MPL-2.0
 * Guest FPU operations at the single instruction boundary. All operands
 * use the same MMU and restart checkpoint as integer instructions. */
#include "m060_precision.h"

typedef struct m060_real Real;
typedef struct m060_result_fp Result;
typedef struct M68KState CPU;
typedef struct m060_exec Exec;

#ifdef HOST_FAST_FPU
#include "math/m060_extended.h"
/* Narrow only at guest boundaries. Never change the host FPCR. */
static uint64_t fast_bits(CPU *c, Real x)
{
    unsigned mode=(c->FPCR>>4)&3;
    uint64_t bits=m060_load_ext(x.se,x.sig,mode ? 4-mode : 0);
    return (bits<<1)>>53 ? bits : bits & (UINT64_C(1)<<63);
}
#endif

static Real getfp(CPU *c, unsigned i)
{
#ifdef HOST_FAST_FPU
    uint64_t bits=c->FP[i].u64;
    if (c->FPValid & (1u<<i))
        bits=fast_bits(c,(Real){c->FPSig[i],c->FPExp[i]});
    return m060_unpack((bits<<1)>>53 ? bits : bits & (UINT64_C(1)<<63),64);
#else
    if (!(c->FPValid & (1u<<i))) return m060_unpack(c->FP[i].u64,64);
    return (Real){c->FPSig[i],c->FPExp[i]};
#endif
}

static void setfp(CPU *c, unsigned i, Real x)
{
#ifdef HOST_FAST_FPU
    c->FP[i].u64=fast_bits(c,x);
    c->FPValid &= ~(1u<<i);
#else
    c->FPSig[i]=x.sig;
    c->FPExp[i]=x.se;
    c->FP[i].u64=m060_pack(x,64);
    Real mirror=m060_unpack(c->FP[i].u64,64);
    /* The SIMD copy is authoritative only for exactly representable
     * values. Keep all payloads and unsupported encodings out of ARM. */
    if (x.se==mirror.se && x.sig==mirror.sig && (x.se&32767)!=32767 &&
        !m060_unsupported(x))
        c->FPValid &= ~(1u<<i);
    else
        c->FPValid |= 1u<<i;
#endif
}

#ifdef CM5_060_HYBRID
#if defined(EMU_HOST) || defined(__APPLE__)
#include <math.h>
#else
#include "math/libm.h"
#endif
static Real from_double(double d)
{
    union { double d; uint64_t bits; } u={.d=d};
    return m060_unpack(u.bits,64);
}

static Result hybrid_calculate(CPU *c,unsigned op,Real dst,Real src)
{
    union { double d; uint64_t bits; } u={.bits=m060_pack(src,64)};
    double x=u.d, y;
    switch (op) {
    case 0x02: y=sinh(x); break;
    case 0x06: y=log1p(x); break;
    case 0x08: y=expm1(x); break;
    case 0x09: y=tanh(x); break;
    case 0x0a: y=atan(x); break;
    case 0x0c: y=asin(x); break;
    case 0x0d: y=atanh(x); break;
    case 0x0e: y=sin(x); break;
    case 0x0f: y=tan(x); break;
    case 0x10: y=exp(x); break;
    case 0x11: y=exp2(x); break;
#if defined(EMU_HOST) || defined(__APPLE__)
    case 0x12: y=pow(10.0,x); break;
#else
    case 0x12: y=exp10(x); break;
#endif
    case 0x14: y=log(x); break;
    case 0x15: y=log10(x); break;
    case 0x16: y=log2(x); break;
    case 0x19: y=cosh(x); break;
    case 0x1c: y=acos(x); break;
    case 0x1d: y=cos(x); break;
    case 0x1e: /* FGETEXP */
        y=(src.se&32767) ? (int)(src.se&32767)-16383 : 0;
        break;
    case 0x1f: /* FGETMAN */
        if (src.sig) src.se=(src.se&0x8000)|16383;
        return m060_calculate(0,c->FPCR,dst,src);
    case 0x26: { /* FSCALE truncates toward zero, independently of FPCR. */
        double a=(union { uint64_t bits; double d; }){.bits=m060_pack(dst,64)}.d;
        int scale=x!=x ? 0 : x>4096 ? 4096 : x< -4096 ? -4096 : (int)x;
        y=x!=x ? x : scalbn(a,scale);
        break;
    }
    case 0x21: /* FMOD truncates the quotient */
    case 0x25: { /* FREM rounds it to nearest, ties to even */
        union { double d; uint64_t bits; } a={.bits=m060_pack(dst,64)};
#if defined(EMU_HOST) || defined(__APPLE__)
        int q=0;
        y=remquo(a.d,x,&q);
#else
        struct rq result=remquo(a.d,x);
        int q=(int)result.quo;
        y=result.rem;
#endif
        unsigned quotient=(q<0 ? 0u-(unsigned)q : (unsigned)q)&127;
        if (op==0x21 && (y<0 || y>0) && ((y<0)!=(a.d<0))) {
            y+=((a.d<0)==(x<0)) ? x : -x;
            quotient=(quotient-1)&127;
        }
        quotient |= ((dst.se^src.se)>>8)&128;
        c->FPSR=(c->FPSR&~0xff0000u)|(quotient<<16);
        break;
    }
    default: /* FSINCOS writes cosine first, sine wins for equal Dst. */
        setfp(c,op&7,from_double(cos(x)));
        y=sin(x);
        break;
    }
    return m060_calculate(0,c->FPCR,src,from_double(y));
}
#endif

static uint64_t read_be(const uint8_t *p, unsigned size)
{
    uint64_t v=0;
    for (unsigned i=0; i<size; ++i) v=(v<<8)|p[i];
    return v;
}

static void write_be(uint8_t *p, unsigned size, uint64_t v)
{
    while (size) { p[--size]=v; v>>=8; }
}

static uint32_t displacement(Exec *e, unsigned *off, unsigned code)
{
    unsigned n=code==3 ? 4 : code==2 ? 2 : 0;
    uint32_t d=m060_window(e,e->pc+*off,n);
    *off+=n;
    return n==2 ? (uint32_t)(int32_t)(int16_t)d : d;
}

static uint32_t address(Exec *e, unsigned size)
{
    CPU *c=e->cpu;
    unsigned mode=(e->op>>3)&7, reg=e->op&7, off=4;
    uint32_t base=mode==7 ? e->pc+4 : c->A[reg].u32;
    if (reg==7 && size==1) size=2;
    if (mode==4) return base-size;
    if (mode==5 || (mode==7 && reg==2)) return base+displacement(e,&off,2);
    if (mode==7 && reg<2) return displacement(e,&off,reg+2);
    if (mode!=6 && !(mode==7 && reg==3)) return base;
    unsigned word=m060_window(e,e->pc+off,2);
    off+=2;
    unsigned i=(word>>12)&7;
    uint32_t index=word&0x8000 ? c->A[i].u32 : c->D[i].u32;
    if (!(word&0x800)) index=(int16_t)index;
    index <<= (word>>9)&3;
    if (!(word&0x100)) return base+index+(int8_t)word;
    if (word&128) base=0;
    if (word&64) index=0;
    base+=displacement(e,&off,(word>>4)&3);
    if (!(word&7)) return base+index;
    uint8_t v[4];
    if (!(word&4)) base+=index;
    if (!m060_operand(e,base,v,4,M060_READ)) return 0;
    return read_be(v,4)+(word&4 ? index : 0)+displacement(e,&off,word&3);
}

static void update_address(Exec *e, unsigned size)
{
    unsigned mode=(e->op>>3)&7, reg=e->op&7;
    if (mode!=3 && mode!=4) return;
    CPU *c=e->cpu;
    if (reg==7 && size==1) size=2;
    c->A[reg].u32 += mode==3 ? size : -size;
    if (reg==7) {
        if (e->supervisor) c->ISP.u32=c->MSP.u32=c->A[7].u32;
        else c->USP.u32=c->A[7].u32;
    }
}

static Real extended(const uint8_t *p)
{
    return (Real){read_be(p+4,8),read_be(p,2)};
}

static void encode(uint8_t *p, Real a)
{
    write_be(p,4,(uint32_t)a.se<<16);
    write_be(p+4,8,a.sig);
}

static void movem(Exec *e, unsigned ext)
{
    CPU *c=e->cpu;
    bool store=ext&0x2000, pre=(e->op&56)==32;
    unsigned size=12*__builtin_popcount(ext&255);
    uint32_t va=address(e,size);
    if (pre) va+=size;
    for (unsigned n=0; n<8; ++n) {
        if (!(ext & (128u>>n))) continue;
        unsigned reg=pre ? 7-n : n;
        uint8_t buf[12];
        if (pre) va-=12;
        if (store) encode(buf,getfp(c,reg));
        if (!m060_operand(e,va,buf,12,store ? M060_WRITE : M060_READ)) return;
        if (!store) setfp(c,reg,extended(buf));
        if (!pre) va+=12;
    }
    update_address(e,size);
    c->PC+=e->fetched;
}

static void exception(Exec *e, unsigned vector, Real operand, bool post, uint32_t va)
{
    CPU *c=e->cpu;
    c->FPException[0]=((uint32_t)operand.se<<16)|0xe000|(vector-48);
    c->FPException[1]=operand.sig>>32;
    c->FPException[2]=operand.sig;
    c->FPFrame=0xe000;
    c->FPActive=0;
    /* Register exceptions are reported at the next FP instruction.
     * A memory destination reports immediately after the transfer. */
    if (post) {
        e->exception=0x3000 | (vector*4);
        e->first=va;
    }
}

static Real source(Exec *e, unsigned fmt, unsigned size, uint32_t va, bool *unsupported)
{
    uint8_t buf[12]={0};
    unsigned ea=e->op&63;
    if (ea<8) write_be(buf,size,e->cpu->D[ea].u32);
    else if (ea==60) __builtin_memcpy(buf,e->image+4+(size==1),size);
    else if (!m060_operand(e,va,buf,size,M060_READ)) return (Real){0};
    if (fmt==2) {
        Real x=extended(buf);
#ifdef HOST_FAST_FPU
        if (!(x.se&32767) || !m060_unsupported(x))
            x=m060_unpack(fast_bits(e->cpu,x),64);
#endif
        return x;
    }
    uint64_t v=read_be(buf,size);
    if (fmt==1 || fmt==5) {
        unsigned bits=size*8;
        uint64_t exp=fmt==1 ? 0x7f800000u : UINT64_C(0x7ff0000000000000);
        *unsupported=!(v&exp) && (v & (exp-1));
#ifdef HOST_FAST_FPU
        if (*unsupported) { v &= UINT64_C(1)<<(bits-1); *unsupported=false; }
#endif
        return m060_unpack(v,bits);
    }
    int32_t d=size==4 ? (int32_t)v : size==2 ? (int16_t)v : (int8_t)v;
    if (!d) return (Real){0};
    uint64_t mag=d<0 ? -(int64_t)d : d;
    unsigned n=__builtin_clzll(mag);
    return (Real){mag<<n,(d<0 ? 0x8000 : 0) | (16383+63-n)};
}

static Result store_result(Exec *e, Real a, unsigned fmt, unsigned size, uint32_t va)
{
    CPU *c=e->cpu;
    uint8_t buf[12];
    unsigned ea=e->op&63;
    Result r;
    bool integer=fmt==0 || fmt==4 || fmt==6;
    if (integer && !m060_unsupported(a)) r=m060_integer(a,8*size,c->FPCR);
    else r=m060_calculate(fmt==1 ? 0x40 : fmt==5 ? 0x44 : 0,c->FPCR,a,a);
    if (r.vector==55) return r;
    /* MC68060 UM 6.6.4-5: FMOVE OUT saves the target-rounded
     * significand with the normal extended bias, unlike arithmetic. */
    if (r.vector==51 || r.vector==53) r.operand=r.value;
    if (fmt==2) encode(buf,r.value);
    else write_be(buf,size,integer ? r.value.sig : m060_pack(r.value,size*8));
    if (ea<8) {
        unsigned mask=UINT32_MAX>>(32-8*size);
        c->D[ea].u32=(c->D[ea].u32 & ~mask) | (uint32_t)read_be(buf,size);
    } else m060_operand(e,va,buf,size,M060_WRITE);
    return r;
}

bool m060_precision(Exec *e)
{
#ifdef CM5_MMU_KERNEL
    extern int DisableFPU;
    if (DisableFPU) return false;
#endif
    CPU *c=e->cpu;
    unsigned ext=m060_window(e,e->pc+2,2);
    if (!m060_precision_op(e->op,ext) || (c->PCR & (1u<<M060_DFP_BIT)) ||
        (c->FPFrame & 0x8000)) return false;
    c->FPFrame=0x6000;
    c->FPActive=1;
    unsigned ea=e->op&63, fmt=(ext>>10)&7, dst=(ext>>7)&7, op=ext&127;
    bool multi=(ext&0xc000)==0xc000, post=(ext&0xe000)==0x6000;
    bool data=ext&0x4000;
    unsigned size=m060_fp_bytes(e->op,ext);
    if (data && ((ea>=8 && ea<16) || (ea<8 && (size>4 || multi)) ||
                 (multi && (ea==60 || (ea>>3)==((ext&0x2000) ? 3 : 4))) ||
                 ea>60 || ((post || (multi && (ext&0x2000))) && ea>=58))) {
        e->exception=16;
        return true;
    }
    if (multi) { movem(e,ext); return true; }
    uint32_t va=data && ea>=16 && ea<60 ? address(e,size) : 0;
    if (e->fslw) return true;
    Real a=getfp(c,dst);
    bool bad=false;
    Result r;
    if (post) r=store_result(e,a,fmt,size,va);
    else {
        Real b=data ? source(e,fmt,size,va,&bad) : getfp(c,fmt);
        if (e->fslw) return true;
        if (bad) r=(Result){.vector=55,.operand=b};
#ifdef CM5_060_HYBRID
        else if (m060_fp_decode(e->op,ext)==FP_UNIMPLEMENTED)
            r=hybrid_calculate(c,op,a,b);
#endif
        else r=m060_calculate(op,c->FPCR,a,b);
    }
    if (e->fslw) return true;
    c->FPIAR=e->pc;
    /* The memory transfer completed. A pending unsupported operand
     * still consumes its source, even when the destination FP register
     * must wait for software completion. Access faults returned above. */
    if (data) update_address(e,size);
    c->PC+=e->fetched;
    if (r.vector!=55) {
        bool write=!r.vector || r.vector==49;
        uint32_t cc=post || !write ? c->FPSR & 0x0f000000 : r.flags & 0x0f000000;
        c->FPSR=(c->FPSR & 0x00ff00ff) | cc | (r.flags & 0xffff);
        if (!post && write && op!=0x38 && op!=0x3a) setfp(c,dst,r.value);
    }
    if (r.vector) exception(e,r.vector,r.operand,post,va);
    return true;
}

#if defined(EMU_HOST) && defined(CM5_060_HYBRID)
#ifdef HOST_FAST_FPU
/* The hot loop owns binary64 registers. Arithmetic uses nearest-even
 * with host sticky flags isolated. Other modes and exceptional operands
 * use the checked arithmetic below before committing any guest state. */
static bool fast_register(CPU *c,unsigned op,unsigned dst,unsigned src)
{
    if (c->FPValid & ((1u<<src)|(1u<<dst))) return false;
    uint64_t x=c->FP[dst].u64,y=c->FP[src].u64,z=y,old,flags;
    unsigned ey=(y>>52)&2047;
    if (ey==2047 || (!ey && (y<<1))) return false;
    unsigned status=0;
    if (op) {
        unsigned ex=(x>>52)&2047;
        if (!ex || ex==2047 || !ey || (c->FPCR&0xf0)) return false;
#define FAST_BIN(insn) __asm__ volatile( \
        "mrs %0, fpsr; msr fpsr, xzr; fmov d0, %3; fmov d1, %4; " \
        insn " d0, d0, d1; fmov %1, d0; mrs %2, fpsr; msr fpsr, %0" \
        : "=&r"(old),"=&r"(z),"=&r"(flags) : "r"(x),"r"(y) : "v0","v1")
        switch (op) {
        case 0x22: FAST_BIN("fadd"); break;
        case 0x28: FAST_BIN("fsub"); break;
        case 0x23: FAST_BIN("fmul"); break;
        case 0x20: FAST_BIN("fdiv"); break;
        default: return false;
        }
#undef FAST_BIN
        if (flags&~UINT64_C(16) || !((z>>52)&2047)) return false;
        if (flags&16) {
            if (c->FPCR&X_INEX) return false;
            status=X_INEX|8;
        }
    }
    c->FP[dst].u64=z;
    c->FPSR=(c->FPSR&0x00ff00ff)|status|(z>>63 ? X_N : 0)|((z<<1) ? 0 : X_Z);
    c->FPFrame=0x6000;
    c->FPActive=1;
    c->FPIAR=c->PC;
    c->PC+=4;
    return true;
}
#endif
/* Safe to execute without the restart checkpoint only when all operands
 * are registers and no vector is taken. Keep the extended register file,
 * rounding, and accrued flags identical to m060_precision. */
bool m060_resident_fp(CPU *c,unsigned ext)
{
    if((ext&0xe000) || !m060_precision_op(0xf200,ext) ||
       m060_fp_decode(0xf200,ext)!=FP_NATIVE ||
       (c->PCR&(1u<<M060_DFP_BIT)) || (c->FPFrame&0x8000)) return false;
    unsigned op=ext&127,dst=(ext>>7)&7,src=(ext>>10)&7;
#ifdef HOST_FAST_FPU
    if (fast_register(c,op,dst,src)) return true;
#endif
    Real b=getfp(c,src);
    Result result=m060_calculate(op,c->FPCR,getfp(c,dst),b);
    if(result.vector) return false;
    c->FPFrame=0x6000;
    c->FPActive=1;
    c->FPIAR=c->PC;
    c->FPSR=(c->FPSR&0x00ff00ff)|(result.flags&0x0f00ffff);
    if(op!=0x38 && op!=0x3a) setfp(c,dst,result.value);
    c->PC+=4;
    return true;
}
#endif
