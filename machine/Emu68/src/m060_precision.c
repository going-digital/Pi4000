/* SPDX-License-Identifier: MPL-2.0
 * Guest FPU operations at the single instruction boundary. All operands
 * use the same MMU and restart checkpoint as integer instructions. */
#include "m060_precision.h"
#include "math/m060_extended.h"

typedef struct m060_real Real;
typedef struct m060_result_fp Result;
typedef struct M68KState CPU;
typedef struct m060_exec Exec;

static Real getfp(CPU *c, unsigned i)
{
    if (!(c->FPValid & (1u<<i))) {
        Real x;
        m060_store_ext(c->FP[i].u64,&x.se,&x.sig);
        return x;
    }
    return (Real){c->FPSig[i],c->FPExp[i]};
}

static void setfp(CPU *c, unsigned i, Real x)
{
    c->FPSig[i]=x.sig;
    c->FPExp[i]=x.se;
#ifdef CM5_060_HYBRID
    /* A normal, exactly representable result needs no round trip. */
    unsigned e=x.se&32767;
    if (e>=15361 && e<=17406 && (x.sig>>63) && !(x.sig&2047)) {
        c->FP[i].u64=((uint64_t)(x.se&32768)<<48) |
                     (((uint64_t)(e-15361)<<52)+(x.sig>>11));
        c->FPValid &= ~(1u<<i);
        return;
    }
#endif
    c->FP[i].u64=m060_load_ext(x.se,x.sig,0);
    Real mirror;
    m060_store_ext(c->FP[i].u64,&mirror.se,&mirror.sig);
    /* The SIMD copy is authoritative only for exactly representable
     * values. Keep all payloads and unsupported encodings out of ARM. */
    if (x.se==mirror.se && x.sig==mirror.sig && (x.se&32767)!=32767 &&
        !m060_unsupported(x))
        c->FPValid &= ~(1u<<i);
    else
        c->FPValid |= 1u<<i;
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

static Real from_int32(int32_t d)
{
    if (!d) return (Real){0};
    uint64_t mag=d<0 ? -(int64_t)d : d;
    unsigned n=__builtin_clzll(mag);
    return (Real){mag<<n,(d<0 ? 0x8000 : 0) | (16383+63-n)};
}

static Real source(Exec *e, unsigned fmt, unsigned size, uint32_t va, bool *unsupported)
{
    uint8_t buf[12]={0};
    unsigned ea=e->op&63;
    if (ea<8) write_be(buf,size,e->cpu->D[ea].u32);
    else if (ea==60) __builtin_memcpy(buf,e->image+4+(size==1),size);
    else if (!m060_operand(e,va,buf,size,M060_READ)) return (Real){0};
    if (fmt==2) return extended(buf);
    uint64_t v=read_be(buf,size);
    if (fmt==1 || fmt==5) {
        unsigned bits=size*8;
        uint64_t exp=fmt==1 ? 0x7f800000u : UINT64_C(0x7ff0000000000000);
        *unsupported=!(v&exp) && (v & (exp-1));
        return m060_unpack(v,bits);
    }
    int32_t d=size==4 ? (int32_t)v : size==2 ? (int16_t)v : (int8_t)v;
    return from_int32(d);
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

#ifdef CM5_060_HYBRID
/* FSGLMUL truncates both inputs to 24 significant bits before the
 * multiply. The 48-bit product fits in an integer register. Preserve
 * the extended exponent and round once, including ties and carry.
 * Edge exponents, non-normal operands and directed rounding use the
 * general arithmetic implementation. */
static inline Result run_op(unsigned op, unsigned control, Real a, Real b)
{
    unsigned eb=b.se&32767, ea=a.se&32767;
    if (!op && eb!=32767 && (b.sig>>63 || (!eb && !b.sig)))
        return (Result){.value=b,.flags=(b.se&32768 ? X_N : 0) | (!b.sig ? X_Z : 0)};
    /* Subtract bias 16383 and reserve two exponent increments for
     * normalisation and rounding (49148 = 16383 + 32767 - 2). */
    if (op==0x27 && !(control&0x30) && (a.sig&b.sig)>>63 &&
        ea && ea<32767 && eb && eb<32767 && ea+eb>16383 && ea+eb<49148) {
        uint64_t product=(a.sig>>40)*(b.sig>>40);
        unsigned high=product>>47, shift=23+high;
        unsigned sign=(a.se^b.se)&32768;
        unsigned exp=ea+eb-16383+high;
        unsigned flags=sign ? X_N : 0;
        if (product & ((1u<<shift)-1)) flags|=X_INEX|8; /* INEX2 and accrued INEX */
        uint64_t sig=m060_round(product,shift,0,0);
        if (sig>>24) { ++exp; sig>>=1; }
        return (Result){.value={sig<<40,sign|exp},.flags=flags};
    }
    /* Align normal operands without jamming when the exponent gap fits
     * the low lane. Round the exact magnitude once to 64 bits. Keep
     * cancellation, range edges and other rounding modes on the oracle. */
    if ((op==0x22 || op==0x28) && !(control&0xf0) && (a.sig&b.sig)>>63 &&
        ea>64 && eb>64 && ea<32765 && eb<32765 &&
        (ea>eb ? ea-eb : eb-ea)<=63) {
        unsigned e=ea>eb ? ea : eb;
        __uint128_t x=(__uint128_t)a.sig<<(63-(e-ea));
        __uint128_t y=(__uint128_t)b.sig<<(63-(e-eb));
        unsigned sa=a.se&32768, sb=(b.se&32768)^(op==0x28 ? 32768 : 0);
        unsigned sign=x>=y ? sa : sb;
        __uint128_t mag=sa==sb ? x+y : x>=y ? x-y : y-x;
        if (mag>>64) {
            unsigned shift=__builtin_clzll((uint64_t)(mag>>64));
            mag<<=shift;
            e+=1-shift;
            uint64_t sig=mag>>64, low=(uint64_t)mag;
            uint64_t half=UINT64_C(1)<<63;
            if ((low>half || (low==half && (sig&1))) && !++sig) {
                sig=half;
                ++e;
            }
            return (Result){.value={sig,sign|e},
                .flags=(sign ? X_N : 0) | (low ? X_INEX|8 : 0)};
        }
    }
    return m060_calculate(op,control,a,b);
}

/* A short run of non-faulting operands can share one context save. Only
 * commit complete instructions. Leave exceptions to the full dispatcher
 * with the PC, accrued flags and extended registers of the exact prefix. */
unsigned m060_fp_run(CPU *c, const uint8_t *code, unsigned bytes)
{
    if ((c->SR & (SR_T0|SR_T1)) || (c->PCR & (1u<<M060_DFP_BIT)) ||
        (c->FPFrame & 0x8000) || (c->FPCR & 0xff00)) return 0;
    unsigned count=0;
    while (count<8 && bytes>=4) {
        unsigned word=read_be(code,2), ext=read_be(code+2,2);
        unsigned op=ext&127, dst=(ext>>7)&7, fmt=(ext>>10)&7, len=4;
        if (op!=0 && op!=0x22 && op!=0x28 && op!=0x27 && op!=0x23 && op!=0x38) break;
        /* Return to the translator before FCMP. A guard miss at the
         * first instruction still needs the full-precision comparison. */
        if (count && op==0x38 && (word==0xf200 || word==0xf23c)) break;
        Real b;
        if (word==0xf200 && !(ext&0xe000)) {
            b=getfp(c,fmt);
        } else if ((ext&0xe000)==0x4000 && (fmt==0 || fmt==1) &&
                   ((word&0xfff8)==0xf200 || word==0xf23c)) {
            uint32_t raw;
            if (word==0xf23c) {
                if (bytes<8) break;
                raw=read_be(code+4,4);
                len=8;
            } else raw=c->D[word&7].u32;
            if (fmt==1) {
                if (!(raw&0x7f800000) && (raw&0x7fffff)) break;
                b=m060_unpack(raw,32);
            } else b=from_int32((int32_t)raw);
        } else break;
        Result r=run_op(op,c->FPCR,op ? getfp(c,dst) : b,b);
        if (r.vector) break;
        c->FPFrame=0x6000;
        c->FPActive=1;
        c->FPIAR=c->PC;
        c->FPSR=(c->FPSR & 0x00ff00ff) | r.flags;
        if (op!=0x38) setfp(c,dst,r.value);
        c->PC+=len;
        code+=len;
        bytes-=len;
        ++count;
    }
    return count;
}
#endif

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
