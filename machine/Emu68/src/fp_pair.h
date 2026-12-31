/* SPDX-License-Identifier: MPL-2.0
 * Position-independent A64 template copied into the translation.
 * Only local branches. Scalar loads and explicit lanes work on both
 * big-endian CM5 and little-endian native AArch64. */
extern const uint32_t pair_begin[] __asm__("hybrid_pair_begin");
extern const uint32_t pair_end[] __asm__("hybrid_pair_end");
__asm__(".text\n.p2align 2\nhybrid_pair_begin:\n"
    // X2 points to THROTTLE. W0 holds the number of repeats.
    // D0,D1 are the two offsets. D16 holds the comparison threshold.
    // V2..7 and V17..18 are scratch. Guest registers stay untouched.
    "fmov x1,d16\n"
    "lsr x1,x1,#52\n"
    "cmp w1,#1043\n"
    "b.hi 9f\n"
    "ldr d17,[x2,#8]\n"
    "str d0,[x2,#8]\n"
    // A divergence often predicts more nearby escapes. Keep tracking
    // the stride, but use the scalar path for the next 32 invocations.
    "ldr w1,[x2,#92]\n"
    "cbz w1,11f\n"
    "sub w1,w1,#1\n"
    "str w1,[x2,#92]\n"
    "b 9f\n"
    "11: ldr w1,[x2,#16]\n"
    "str wzr,[x2,#16]\n"
    "cmp w1,w0\n"
    "b.ne 2f\n"
    "ldr d18,[x2,#24]\n"
    "fcmp d0,d18\n"
    "b.ne 2f\n"
    "ldr d18,[x2,#32]\n"
    "fcmp d1,d18\n"
    "b.ne 2f\n"
    "ldr d18,[x2,#40]\n"
    "fcmp d16,d18\n"
    "b.ne 2f\n"
    // Even a hit observes every guest interrupt and throttle boundary.
    "1:  ldur x1,[x2,#-56]\n"
    "cbnz x1,9f\n"
    "ldrb w1,[x2]\n"
    "cbnz w1,9f\n"
    "subs w0,w0,#1\n"
    "b.ne 1b\n"
    "ldp d2,d3,[x2,#48]\n"
    "ldp d4,d5,[x2,#64]\n"
    "ldr d6,[x2,#80]\n"
    "b 8f\n"
    // Extrapolate the next independent invocation. Nothing speculative
    // reaches the guest until its actual inputs have been validated.
    "2:  fsub d17,d0,d17\n"
    "fadd d17,d0,d17\n"
    "mov v0.d[1],v17.d[0]\n"
    "dup v1.2d,v1.d[0]\n"
    "mov v2.16b,v0.16b\n"
    "mov v3.16b,v1.16b\n"
    "mov x1,#993\n"
    "lsl x1,x1,#52\n"
    "fmov d18,x1\n"
    "fabs v4.2d,v0.2d\n"
    "fabs v5.2d,v1.2d\n"
    "fmax v4.2d,v4.2d,v5.2d\n"
    "fmaxp d4,v4.2d\n"
    "fmov x1,d4\n"
    "lsr x1,x1,#52\n"
    "cmp w1,#1046\n"
    "b.hi 9f\n"
    "str d17,[x2,#24]\n"
    "str d1,[x2,#32]\n"
    "str d16,[x2,#40]\n"
    "str w0,[x2,#88]\n"
    // Offsets below 2^24 and a nonnegative sum of squares <= 2^20
    // imply the next coordinates stay below 2^26. Check cancellation
    // separately. Zero and tiny inputs take the scalar path.
    "3:  ldur x1,[x2,#-56]\n"
    "cbnz x1,9f\n"
    "ldrb w1,[x2]\n"
    "cbnz w1,9f\n"
    "fabs v4.2d,v2.2d\n"
    "fabs v5.2d,v3.2d\n"
    "fmin v17.2d,v4.2d,v5.2d\n"
    "fminp d17,v17.2d\n"
    "fcmp d17,d18\n"
    "b.lt 7f\n"
    "fmul v4.2d,v2.2d,v2.2d\n"
    "fmul v5.2d,v3.2d,v3.2d\n"
    "fmul v7.2d,v2.2d,v3.2d\n"
    "fcvtn v4.2s,v4.2d\n"
    "fcvtn v5.2s,v5.2d\n"
    "fcvtn v7.2s,v7.2d\n"
    "fcvtl v4.2d,v4.2s\n"
    "fcvtl v5.2d,v5.2s\n"
    "fcvtl v7.2d,v7.2s\n"
    "fadd v6.2d,v4.2d,v5.2d\n"
    "fadd v4.2d,v4.2d,v0.2d\n"
    "fadd v7.2d,v7.2d,v7.2d\n"
    "fsub v2.2d,v4.2d,v5.2d\n"
    "fadd v3.2d,v7.2d,v1.2d\n"
    "fmaxp d17,v6.2d\n"
    "fcmp d17,d16\n"
    "b.gt 7f\n"
    "subs w0,w0,#1\n"
    "b.ne 3b\n"
    "mov x1,v2.d[1]\n"
    "str x1,[x2,#48]\n"
    "mov x1,v3.d[1]\n"
    "str x1,[x2,#56]\n"
    "mov x1,v4.d[1]\n"
    "str x1,[x2,#64]\n"
    "mov x1,v5.d[1]\n"
    "str x1,[x2,#72]\n"
    "mov x1,v6.d[1]\n"
    "str x1,[x2,#80]\n"
    "ldr w1,[x2,#88]\n"
    "str w1,[x2,#16]\n"
    "8:  mov w0,#0\n"
    "b 10f\n"
    "7:  mov w1,#32\n"
    "str w1,[x2,#92]\n"
    "9:  mov w0,#1\n"
    "10:\n"
    "hybrid_pair_end:\n");

/* Specialise a register dataflow, independent of guest PC, register
 * allocation, escape threshold, loop limit and pixel output layout. */
static uint32_t *hybrid_parallel(struct TranslatorContext *ctx,const uint8_t map[8],
                                 uint8_t counter)
{
    struct FPBatch *p=&ctx->tc_FPBatch;
    __typeof__(p->repeat) *r=&p->repeat;
    __typeof__(p->expr) *e=&p->expr;
    unsigned x=r->in[0], y=r->in[2], u=r->out[0], v=r->out[1], sum=r->out[2];
    if (r->in[1]!=x || r->in[3]!=y || e->n!=7 || r->limit<8) return NULL;
    unsigned a=(e->ops[4]>>10)&7, b0=(e->ops[3]>>10)&7;
    unsigned mask=(1u<<x)|(1u<<y)|(1u<<u)|(1u<<v)|(1u<<sum)|(1u<<a)|(1u<<b0);
    if (__builtin_popcount(mask)!=7) return NULL;
#define FP_OP(d,s,k) (((s)<<10)|((d)<<7)|(k))
    const unsigned ops[]={FP_OP(x,y,0x27),FP_OP(x,x,0x22),FP_OP(y,x,0),
        FP_OP(y,b0,0x22),FP_OP(u,a,0x22),FP_OP(x,u,0),FP_OP(x,v,0x28)};
#undef FP_OP
    for (unsigned i=0;i<7;i++) if (e->ops[i]!=ops[i]) return NULL;
    enum { off=__builtin_offsetof(struct M68KState,THROTTLE) };
    _Static_assert(__builtin_offsetof(struct M68KState,INT64)+56==off,"IRQ offset");
    _Static_assert(__builtin_offsetof(struct M68KState,Pair)==off+8,"pair offset");
    unsigned words=((uintptr_t)pair_end-(uintptr_t)pair_begin)/4;
    if (words>160 || ctx->tc_CodeEnd-ctx->tc_CodePtr<ctx->tc_PendingWords+words+296)
        return NULL;
    /* First update already committed. Require the live coordinates to
     * equal their invariant offsets. Reject both signs of zero so FCMP
     * equality implies bit identity even on a cached result. */
    uint32_t *skip=ctx->tc_CodePtr++;
    EMIT(ctx,fcmpd(map[x],map[a]));
    uint32_t *missx=ctx->tc_CodePtr++;
    EMIT(ctx,fcmpd(map[y],map[b0]));
    uint32_t *missy=ctx->tc_CodePtr++;
    EMIT(ctx,fcpyd(0,map[x]),fcpyd(1,map[y]),fcpyd(16,r->constant),
         add64_immed(2,e->base,off),mov_immed_u16(0,r->limit-1,0));
    for (unsigned i=0;i<words;i++) EMIT(ctx,pair_begin[i]);
    uint32_t *failed=ctx->tc_CodePtr++;
    EMIT(ctx,fcpyd(map[x],2),fcpyd(map[y],3),fcpyd(map[u],4),
         fcpyd(map[v],5),fcpyd(map[sum],6),mov_immed_u16(counter,r->limit-1,0));
#if EMU68_INSN_COUNTER
    EMIT(ctx,mov_simd_to_reg(0,CTX_INSN_COUNT),
         add64_immed(0,0,(r->limit-1)*(12+e->n)));
#endif
    uint32_t *done=ctx->tc_CodePtr++;
    *failed=cbnz(0,ctx->tc_CodePtr-failed);
    EMIT(ctx,fcpyd(r->constant,16));
    *skip=cbnz(counter,ctx->tc_CodePtr-skip);
    *missx=b_cc(A64_CC_NE,ctx->tc_CodePtr-missx);
    *missy=b_cc(A64_CC_NE,ctx->tc_CodePtr-missy);
    return done;
}
