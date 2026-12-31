/* SPDX-License-Identifier: MPL-2.0 */
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include "support.h"
#include "cache.h"
#include "tlsf.h"
#include "immediate.inc"
#ifdef CM5_68060
#include "m060_emit.h"
bool m060_compiling;
#endif

uint32_t insn_count, debug_range_min, debug_range_max;
int debug, debug_not_implemented, disasm;
uint8_t host_flags, reg_Load96 = 255, reg_Save96 = 255;
uint32_t val_FPIAR = ~0u;
struct List LRU;
struct M68KState *__m68k_state;
void *jit_tlsf, *tlsf;
void *tlsf_malloc(void *pool, uintptr_t n) { return malloc(n); }
void tlsf_free(void *a, void *b) { abort(); }
uintptr_t tlsf_get_free_size(void *a) { abort(); }
void LRU_InvalidateAll(void) { abort(); }
void kprintf(const char *fmt, ...) { (void)fmt; }
void EMIT_InjectDebugString(struct TranslatorContext *ctx, const char *fmt, ...) { abort(); }
#ifdef EMU_HOST
#include "host-jit.h"
#else
static uint16_t stream[128];
uint16_t cache_read_16(enum CacheType t, uint32_t addr)
{
    unsigned off = addr - (uint32_t)(uintptr_t)stream;
    assert(!(off & 1) && off < sizeof(stream));
    return stream[off / 2];
}
uint32_t cache_read_32(enum CacheType t, uint32_t addr)
{
    return ((uint32_t)cache_read_16(t, addr) << 16) | cache_read_16(t, addr + 2);
}
uint8_t M68K_GetSRMask(uint16_t *pc)
{
    switch (*pc >> 12) {
    case 0:
        return GetSR_Line0(*pc);
    case 4:
        return GetSR_Line4(*pc);
    case 5: return GetSR_Line5(*pc);
    case 9: return GetSR_Line9(*pc);
    case 13: return GetSR_LineD(*pc);
    case 14:
        return GetSR_LineE(*pc);
    default:
        return SR_NZVC;
    }
}
#endif
/* Match the production translator's PC coalescing for straight-line
 * register tests. Exception and control-flow tests still use explicit PC. */
static int coalesce, eager;
static unsigned pending_pc;
void EMIT_AdvancePC(struct TranslatorContext *ctx, uint8_t n)
{
    if (coalesce) {
        pending_pc += n;
        if (pending_pc>120) {
            EMIT(ctx,add_immed(REG_PC,REG_PC,pending_pc));
            pending_pc=0;
        }
        return;
    }
    EMIT(ctx, add_immed(REG_PC, REG_PC, n));
}
void EMIT_FlushPC(struct TranslatorContext *ctx)
{
#ifdef CM5_STRICT_FP
    if (pending_pc) {
        EMIT(ctx, add_immed(REG_PC,REG_PC,pending_pc));
        pending_pc=0;
    }
#endif
}
void EMIT_GetOffsetPC(struct TranslatorContext *ctx, int8_t *off)
{
#ifdef CM5_STRICT_FP
    /* Match the translator for a taken branch after a deferred advance. */
    int delta=(int)pending_pc+*off;
    if (delta>127 || delta< -127) EMIT_FlushPC(ctx);
    else *off=delta;
#endif
}
#ifndef EMU_HOST
int M68K_GetINSNLength(uint16_t *pc) { return (*pc >> 12) == 15 ? M68K_GetLineFLength(pc) : 1; }
#endif
/* The Darwin shim binds this call to the recorder or shared frame code. */
void M68K_Exception(void) { abort(); }
#ifdef CM5_68060
void EMIT_ArithmeticExit(struct TranslatorContext *ctx, unsigned bytes)
{
    EMIT(ctx, add_immed(0, REG_PC, pending_pc), mov_reg_to_simd(REG_FPIAR, 0),
         add_immed(REG_PC, 0, bytes));
    RA_StoreCC(ctx);
    RA_StoreFPCR(ctx);
    RA_StoreFPSR(ctx);
    EMIT(ctx, bx_lr());
}
#endif
void EMIT_LocalExit(struct TranslatorContext *ctx, uint32_t fix)
{
    RA_StoreCC(ctx);
    RA_StoreFPSR(ctx);
    RA_StoreFPCR(ctx);
    EMIT(ctx, bx_lr());
}
void EMIT_ResetOffsetPC(struct TranslatorContext *ctx)
{
#ifdef CM5_STRICT_FP
    pending_pc=0;
#endif
}
uint64_t cache_read_64(enum CacheType t, uint32_t addr)
{
    return ((uint64_t)cache_read_32(t, addr) << 32) | cache_read_32(t, addr + 4);
}
/* These kernel-only helpers must not run in the test process. */
int dcache_mask_bits;
uint16_t *M68K_PopReturnAddress(uint8_t *success) { return (uint16_t *)(uintptr_t)UINT32_MAX; }
#define UNUSED_HELPER(name)                                                                        \
    void name(void) { abort(); }
UNUSED_HELPER(clear_entire_dcache)
UNUSED_HELPER(invalidate_entire_dcache)
UNUSED_HELPER(trampoline_icache_invalidate)
UNUSED_HELPER(pi4k_probe_dump)
#ifndef EMU_HOST
void M68K_PushReturnAddress(uint16_t *addr) { (void)addr; abort(); }
UNUSED_HELPER(M060_ArithmeticFrame)
UNUSED_HELPER(Load96bit)
UNUSED_HELPER(Store96bit)
#endif
UNUSED_HELPER(my_log10)
UNUSED_HELPER(my_pow10)
UNUSED_HELPER(sincos)
UNUSED_HELPER(exp10)

#ifdef EMU_HOST
#include "lineA.inc"
#endif
static void block(const char *name, const uint16_t *words, unsigned n)
{
#ifdef CM5_68060
    m060_compiling = !__builtin_strncmp(name, "mmu_", 4);
#endif
    uint32_t code[8192];
#ifdef EMU_HOST
    uint16_t *stream=(uint16_t *)(uintptr_t)host_exec.pc;
#else
    assert(n + 2 < 128);
    for (unsigned i = 0; i < 128; i++)
        stream[i] = i < n ? words[i] : 0x4e75;
#endif
    struct TranslatorContext c = {.tc_CodeStart = code,
                                  .tc_CodePtr = code,
                                  .tc_CodeEnd = code + 8192,
                                  .tc_M68kCodeStart = stream,
                                  .tc_M68kCodePtr = stream};
#ifdef CM5_68060
    struct List exits;
    NEWLIST(&exits);
    c.tc_Exits = &exits;
#endif
    reg_Load96 = reg_Save96 = 255;
    val_FPIAR = ~0u;
    host_flags = 0;
    RA_ResetFPUAllocator();
#if defined(CM5_060_HYBRID) && !defined(EMU_HOST)
    int orbit=!__builtin_strncmp(name,"orbit",5);
    unsigned copies=0;
    int fuse=__builtin_strcmp(name,"fp_loop_base")!=0;
#endif
    while (c.tc_M68kCodePtr < stream + n) {
#ifdef CM5_68060
        if (eager)
            c.tc_FPBatch = (struct FPBatch){0};
#endif
        uint16_t *start = c.tc_M68kCodePtr;
#if defined(CM5_060_HYBRID) && !defined(EMU_HOST)
        if (coalesce && !eager && fuse)
            EMIT_HybridStep(&c,cache_read_16(ICACHE,(uintptr_t)start));
#endif
        switch (cache_read_16(ICACHE,(uintptr_t)start) >> 12) {
        case 0:
            EMIT_line0(&c);
            break;
        case 1:
        case 2:
        case 3:
            EMIT_move(&c);
            break;
        case 4:
            EMIT_line4(&c);
            break;
        case 5: EMIT_line5(&c); break;
#if defined(CM5_060_HYBRID) && !defined(EMU_HOST)
        case 6:
            /* Use the production branch emitter with a flushed guest PC. */
            EMIT_FlushPC(&c);
            host_flags=0;
            EMIT_line6(&c);
            assert(c.tc_M68kCodePtr==stream);
            ++copies;
            break;
#endif
        case 9: EMIT_line9(&c); break;
        case 13: EMIT_lineD(&c); break;
#ifdef EMU_HOST
        case 8: EMIT_line8(&c); break;
        case 10: EMIT_lineA(&c); break;
#endif
#if defined(EMU_HOST) || defined(CM5_060_HYBRID)
        case 11: EMIT_lineB(&c); break;
#endif
#ifdef EMU_HOST
        case 12: EMIT_lineC(&c); break;
#endif
        case 7:
            EMIT_moveq(&c);
            break;
        case 14:
            EMIT_lineE(&c);
            break;
        case 15:
#if defined(CM5_060_HYBRID) && defined(CM5_STRICT_FP)
            if (!__builtin_strncmp(name,"unfused_",8))
                c.tc_FPBatch.expr.gate=NULL;
            /* Reference versions commit each move's status eagerly. */
            if (!__builtin_strncmp(name,"eager_move_",11)) {
                c.tc_FPBatch.move_flags=NULL;
                c.tc_FPBatch.mixed_nearest=0;
            }
#endif
            EMIT_lineF(&c);
            break;
        default:
            abort();
        }
#if defined(EMU_HOST) || defined(CM5_060_HYBRID)
        /* FBcc has a second exit. Move it past the fall-through return
         * and fix the conditional branch like the kernel translator. */
        if(c.tc_CodePtr>code && c.tc_CodePtr[-1]==INSN_TO_LE(MARKER_EXIT_BLOCK)) {
            assert(c.tc_CodePtr-code>=4);
            c.tc_CodePtr-=4;
            unsigned len=c.tc_CodePtr[2], back=c.tc_CodePtr[0];
            unsigned fixup=c.tc_CodePtr[1];
            assert(len<back && back<=c.tc_CodePtr-code &&
                   (fixup==FIXUP_BCC || fixup==FIXUP_TBZ));
            struct ExitBlock *eb=malloc(sizeof(*eb)+4*len);
            assert(eb);
            eb->eb_Type=MARKER_EXIT_BLOCK;
            eb->eb_InstructionCount=len;
            eb->eb_FixupType=fixup;
            eb->eb_FixupLocation=c.tc_CodePtr-back;
            *eb->eb_FixupLocation &= I32(fixup==FIXUP_BCC ? 0xff00001f : 0xfff8001f);
            c.tc_CodePtr-=len;
            __builtin_memcpy(eb->eb_ARMCode,c.tc_CodePtr,len*4);
            ADDTAIL(&exits,&eb->eb_Node);
#ifndef EMU_HOST
            if (orbit) {
#ifdef CM5_FP_LOOP_JOIN
                if (!__builtin_strncmp(name,"orbit_base",10)) c.tc_FPBatch.bridge.flags=NULL;
#endif
                if (!copies) continue;
                break;
            }
            if (copies && copies<4) continue;
#endif
            break;
        }
#endif
#ifdef CM5_JIT_REGISTER_FCMP
        if (c.tc_M68kCodePtr==start && start!=stream && c.tc_CodePtr>code &&
            c.tc_CodePtr[-1]==INSN_TO_LE(MARKER_STOP)) {
            assert(cache_read_16(ICACHE,(uintptr_t)start)==0xf200);
            --c.tc_CodePtr;
            break;
        }
#endif
        assert(c.tc_CodePtr > code && c.tc_M68kCodePtr > start);
#ifdef EMU_HOST
        /* No local branch chaining for single-instruction translations.
         * Keep the emitted branch to the epilogue, discard its metadata. */
        if (c.tc_CodePtr[-1] == INSN_TO_LE(0xfffffffe)) {
            unsigned count=c.tc_CodePtr[-3];
            assert(count<=10 && c.tc_CodePtr-code>=count+3);
            c.tc_CodePtr-=count+3;
            break;
        }
#endif
        if (c.tc_CodePtr[-1] == INSN_TO_LE(MARKER_STOP) ||
            c.tc_CodePtr[-1] == INSN_TO_LE(MARKER_BREAK)) {
            --c.tc_CodePtr;
            break;
        }
        assert(c.tc_M68kCodePtr <= stream + n);
    }
#ifdef CM5_STRICT_FP
#ifdef CM5_060_HYBRID
#ifndef EMU_HOST
    if (orbit) {
        assert(copies==1 && c.tc_M68kCodePtr==stream);
#ifdef CM5_FP_LOOP_JOIN
        if (!__builtin_strcmp(name,"orbit") || !__builtin_strcmp(name,"orbit_alt") ||
            !__builtin_strcmp(name,"orbit_fixed") || !__builtin_strcmp(name,"orbit_live")) {
            const __typeof__(c.tc_FPBatch.bridge) *link=&c.tc_FPBatch.bridge;
            assert(c.tc_FPBatch.repeat.emitted);
            assert(link->flags && *link->flags!=b(link->resume-link->flags));
        }
        if (!__builtin_strcmp(name,"orbit_accumulate"))
            assert(!c.tc_FPBatch.repeat.emitted);
        assert(c.tc_FPBatch.compare_end && c.tc_FPBatch.expr.end>c.tc_FPBatch.compare_end);
#endif
    } else if (copies) {
        assert(copies==4);
        if (!__builtin_strncmp(name,"fp_loop_hot",11)) {
            EMIT_HybridBackedge(&c,copies*(c.tc_FPBatch.loop.count+2));
            assert(c.tc_FPBatch.loop.back && *c.tc_FPBatch.loop.back!=nop());
        }
        if (fuse) {
            assert(c.tc_FPBatch.loop.passes==4);
            assert(*c.tc_FPBatch.loop.first!=b(c.tc_FPBatch.loop.fallback-c.tc_FPBatch.loop.first));
        }
    }
#endif
    if (!__builtin_strcmp(name,"squares") || !__builtin_strcmp(name,"update")) {
        assert(c.tc_FPBatch.expr.gate && *c.tc_FPBatch.expr.gate!=nop());
    }
    if (!__builtin_strcmp(name,"squares")) {
        assert((c.tc_FPBatch.mixed_valid & 0xc7)==0xc7);
    }
#ifdef CM5_RELAXED_FP64
    if (!__builtin_strcmp(name,"sum_gt"))
        assert(c.tc_FPBatch.expr.flags &&
               *c.tc_FPBatch.expr.flags==b(c.tc_FPBatch.expr.end-c.tc_FPBatch.expr.flags));
#endif
    if (!__builtin_strcmp(name,"cmp_gt")) {
        /* A reconstructed FPSR predicate emits B.EQ instead of B.GT. */
        unsigned direct=0;
        for (uint32_t *p=code;p<c.tc_CodePtr;p++)
            if ((I32(*p)&0xff00001f)==I32(b_cc(A64_CC_GT,0))) ++direct;
        assert(direct==1);
    }
    if (!__builtin_strncmp(name,"gap",3)) {
        assert(c.tc_FPBatch.span.count==16);
        assert(*c.tc_FPBatch.span.gate!=msr(31,3,3,4,4,1));
    }
#endif
    if (!__builtin_strcmp(name,"mix20") || !__builtin_strcmp(name,"mix32")) {
        assert(c.tc_FPBatch.count==n/2 && *c.tc_FPBatch.first!=msr(31,3,3,4,4,1));
    }
    if (!__builtin_strcmp(name,"strict_baseline") || !__builtin_strcmp(name,"exact_chain")) {
        assert(c.tc_FPBatch.count==16 && *c.tc_FPBatch.gate!=nop());
        /* Bypass the speculative branch and its replay-only FPSR reset. */
        if (!__builtin_strcmp(name,"strict_baseline"))
            c.tc_FPBatch.gate[0]=c.tc_FPBatch.gate[1]=nop();
    }
    if (!__builtin_strcmp(name,"split_chain") || !__builtin_strcmp(name,"store_stop"))
        assert(c.tc_FPBatch.count==2 && *c.tc_FPBatch.gate==nop());
#endif
    if (pending_pc) {
        assert(pending_pc <= 120);
        EMIT(&c, add_immed(REG_PC, REG_PC, pending_pc));
        pending_pc = 0;
    }
    RA_FlushCC(&c);
    RA_FlushFPCR(&c);
    RA_FlushFPSR(&c);
#if defined(CM5_060_HYBRID) && !defined(EMU_HOST)
    /* Match the kernel's normal interrupt/throttle poll and instruction
     * accounting for both sides of the long-loop timing comparison. */
    if (orbit || !__builtin_strcmp(name,"fp_loop_poll") || !__builtin_strcmp(name,"fp_loop_hot_poll")) {
        uint8_t base=RA_GetCTX(&c);
        EMIT(&c,mov_simd_to_reg(0,CTX_INSN_COUNT),add64_immed(0,0,orbit ? 19 : 88),
             mov_reg_to_simd(CTX_INSN_COUNT,0),
             ldr64_offset(base,0,__builtin_offsetof(struct M68KState,INT64)),
             ldrb_offset(base,1,__builtin_offsetof(struct M68KState,THROTTLE)),
             orr64_reg(0,0,1,LSL,0));
        EMIT(&c,cbz_64(0,code-c.tc_CodePtr));
    }
#endif
    RA_FlushCTX(&c);
    EMIT(&c, bx_lr());
#ifdef CM5_68060
    struct ExitBlock *eb;
    while ((eb = (struct ExitBlock *)REMHEAD(&exits))) {
        uint32_t *branch = eb->eb_FixupLocation;
        *branch = I32(I32(*branch) | ((c.tc_CodePtr - branch) << 5));
        for (unsigned i = 0; i < eb->eb_InstructionCount; i++)
            EMIT(&c, eb->eb_ARMCode[i]);
        if (eb->eb_FixupType == FIXUP_FP_RESUME)
            c.tc_CodePtr[-1] = b(((branch + 1) - (c.tc_CodePtr - 1)) & 0x3ffffff);
        free(eb);
    }
#endif
#if defined(CM5_68060) && !defined(CM5_FAST_FP)
    /* Verify actual code generation independently of numerical equality.
     * The allocator rotates the temporary register in bits 0..4. */
    if (!__builtin_strcmp(name, "add_chain") || !__builtin_strcmp(name, "add_eager") ||
        !__builtin_strcmp(name, "memory_boundary") || !__builtin_strcmp(name, "control_boundary")) {
        unsigned gates = 0;
        for (uint32_t *p = code; p + 1 < c.tc_CodePtr; ++p)
            if ((p[0] | 31) == (c.tc_FPBatch.last.test | 31) &&
                (p[1] | 31) == (c.tc_FPBatch.last.skip | 31))
                ++gates;
        assert(gates == (!__builtin_strcmp(name, "add_chain") ? 14 : 0));
    }
#endif
#ifdef EMU_HOST
    host_publish_code(code, c.tc_CodePtr-code);
}
#else
    uint32_t *end = c.tc_CodePtr;
#ifdef CM5_68060
    for (uint32_t *at=code;at<end;at++) {
        uint32_t op=I32(*at);
        if (m060_memory_op(op) && !m060_supported(op)) {
            fprintf(stderr,"%s unsupported A64 memory word %08x\n",name,op);
            abort();
        }
    }
    if (m060_compiling) {
        unsigned nwords = m060_route(code, end-code, 8192, 0);
        assert(nwords);
        end = code+nwords;
    }
#endif
    printf(".p2align 4\n.globl _%s\n_%s:\n", name, name);
    for (uint32_t *p = code; p < end; ++p) {
        /* Relocate the bare-metal helper calls to Darwin ABI shims. */
        /* Keep the host pointer's upper half for the guest stack test.
         * Preserve the exact immediate and the generated memory accesses. */
        if (*p == sub_immed(REG_A7, REG_A7, 12))
            printf(" .long 0x%08x\n", sub64_immed(REG_A7, REG_A7, 12));
        else if (*p == msr_imm(3, 7, 7) || *p == msr_imm(3, 6, 7))
            puts(" nop"); /* Darwin owns the host interrupt mask. */
        else if (*p == blr(16) && (!__builtin_strcmp(name, "rte") || !__builtin_strcmp(name, "mmu_rte")))
            puts(" brk #1"); /* Bad PC diagnostic must never be reached. */
        else if (*p == blr(2)) {
            /* w1 carries format/vector. A format-3 EA is the first
             * stacked argument. Return the SR unchanged in w0. */
            puts(" bl _native_exception");
        } else if (*p == blr(30) && p >= c.tc_CodePtr)
            puts(" bl _m060_gateway");
        else if (*p == blr(30))
            puts(" bl _native_arithmetic");
        else if (reg_Save96 != 255 && *p == blr(reg_Save96))
            puts(" bl _native_store96");
        else if (reg_Load96 != 255 && *p == blr(reg_Load96))
            puts(" bl _native_load96");
        else
            printf(" .long 0x%08x\n", *p);
    }
    if (reg_Save96 != 255) RA_FreeARMRegister(NULL, reg_Save96);
    if (reg_Load96 != 255) RA_FreeARMRegister(NULL, reg_Load96);
}
#define BLOCK(name, ...)                                                                           \
    do {                                                                                           \
        const uint16_t w[] = {__VA_ARGS__};                                                        \
        block(#name, w, sizeof(w) / 2);                                                            \
    } while (0)
int main(int argc, char **argv)
{
#ifdef CM5_68060
    /* Check the decoder against independently assembled operands. */
    assert(argc == 2);
    FILE *fp = fopen(argv[1], "rb");
    assert(fp);
    for (int i = 0; i < 26; ++i) {
        unsigned char word[4];
        assert(fread(word, 1, 4, fp) == 4);
        enum m060_fp_action result =
            m060_fp_decode((word[0] << 8) | word[1], (word[2] << 8) | word[3]);
        assert(result == (i < 24 ? FP_UNIMPLEMENTED : FP_BAD_EA));
    }
    assert(fgetc(fp) == EOF);
    fclose(fp);
#endif
#ifdef CM5_68060
    /* Two independent pairs of adds and multiplies per pass. */
    uint16_t mix[64];
    const uint16_t pattern[]={0x14a2,0x0123,0x15a2,0x0223};
    for (unsigned j=0;j<32;j++) {
        mix[j*2]=0xf200;
        mix[j*2+1]=pattern[j%4];
    }
    coalesce=1;
    block("mix20",mix,40);
    block("mix32",mix,64);
#ifdef CM5_STRICT_FP
    eager=1;
    block("scalar20",mix,40);
    block("scalar32",mix,64);
    eager=0;
    /* Extend an 8-op speculative prefix with FDIV FP6,FP2. */
    mix[19]=0x1920;
    block("mix_div",mix,32);
#ifdef CM5_060_HYBRID
    mix[19]=pattern[1];
    mix[40]=0x5380;
    mix[41]=0x6600; /* BNE.W, as used by RetroBench32 */
    mix[42]=0xffac;
    block("fp_loop",mix,43);
    block("fp_loop_hot",mix,43);
    block("fp_loop_poll",mix,43);
    block("fp_loop_hot_poll",mix,43);
    block("fp_loop_base",mix,43);
    mix[3]=0x02a3;  /* FMUL FP0,FP5 scales the next addend */
    for (unsigned i=2;i<8;i++) mix[2*i+1]=0x0923;
    mix[16]=0x5380;
    mix[17]=0x66dc;
    block("fp_loop_trap",mix,18);
    block("fp_loop_hot_trap",mix,18);
#endif
#endif
    coalesce=0;
#endif
#ifdef CM5_STRICT_FP
    printf(".p2align 2\n.globl _stream_pc\n_stream_pc: .long 0x%08x\n", (uint32_t)(uintptr_t)stream);
    BLOCK(request_add, 0xf200, 0x0422);
    BLOCK(request_sub, 0xf200, 0x0428);
    BLOCK(request_mul, 0xf200, 0x0423);
    BLOCK(request_div, 0xf200, 0x0420);
    BLOCK(request_sqrt, 0xf200, 0x0404);
    uint16_t exact[32];
    for (unsigned i=0; i<32; i+=2) {
        exact[i]=0xf200;
        exact[i+1]=0x0422;
    }
#ifdef CM5_060_HYBRID
    BLOCK(hmove,0xf200,0x0400);
    BLOCK(explicit_move_square,0xf200,0x0400,0xf200,0x0427);
    BLOCK(habs,0xf200,0x0418);
    BLOCK(hneg,0xf200,0x041a);
    BLOCK(htst,0xf200,0x043a);
    BLOCK(hmul,0xf200,0x0427);
    BLOCK(hdiv,0xf200,0x0424);
    BLOCK(hint,0xf200,0x0401);
    BLOCK(htrunc,0xf200,0x0403);
    coalesce=1;
    BLOCK(move_add,0xf200,0x0400,0xf200,0x0822);
    BLOCK(move_sub,0xf200,0x0400,0xf200,0x0828);
    BLOCK(eager_move_add,0xf200,0x0400,0xf200,0x0822);
    BLOCK(eager_move_sub,0xf200,0x0400,0xf200,0x0828);
    BLOCK(move_square,0xf200,0x0400,0xf200,0x0427);
    BLOCK(eager_move_square,0xf200,0x0400,0xf200,0x0427);
    BLOCK(move_product,0xf200,0x0400,0xf200,0x0827);
    BLOCK(eager_move_product,0xf200,0x0400,0xf200,0x0827);
    BLOCK(move_reverse,0xf200,0x0400,0xf200,0x00a7);
    BLOCK(eager_move_reverse,0xf200,0x0400,0xf200,0x00a7);
    BLOCK(move_chain,0xf200,0x0400,0xf200,0x0427,0xf200,0x0800,0xf200,0x0827);
    BLOCK(eager_move_chain,0xf200,0x0400,0xf200,0x0427,0xf200,0x0800,0xf200,0x0827);
    #include "mixed-ops.h"
    for(unsigned part=0;part<2;part++) {
        uint16_t words[14];
        for(unsigned j=0;j<6+part;j++) {
            words[j*2]=0xf200;
            words[j*2+1]=mixed_ops[part][j];
        }
        block(part ? "update" : "squares",words,12+2*part);
        block(part ? "unfused_update" : "unfused_squares",words,12+2*part);
    }
#ifdef CM5_RELAXED_FP64
#ifdef CM5_FP_MIXED_SOURCE
    BLOCK(pixel_mul,0xf200,0x4027);
    BLOCK(pixel_add,0xf23c,0x4422,0x3e06,0xf694);
    BLOCK(pixel_sub,0xf23c,0x4428,0x3f3e,0x5c92);
    BLOCK(pixel_y,0xf200,0x1600,0xf200,0x4227,0xf23c,0x4622,0x3e06,0xf694);
    BLOCK(pixel_x,0xf200,0x1580,0xf200,0x41a7,0xf23c,0x45a8,0x3f3e,0x5c92,
          0xf201,0x4700,0xf201,0x4400);
#endif
    BLOCK(single_move,0xf200,0x4400);
    BLOCK(long_moves,0xf200,0x4300,0xf201,0x4000);
#endif
    /* Sum of two squares followed by FCMP.S #4 and FBGT. */
    BLOCK(sum_gt,0xf200,0x0080,0xf200,0x00a7,0xf200,0x1900,
          0xf200,0x1927,0xf200,0x0780,0xf200,0x0ba2,
          0xf23c,0x47b8,0x4080,0,0xf292,0x40);
    /* Two expression groups with an escape test and a counted backedge. */
    const uint16_t loop_words[]={0xf200,0x0080,0xf200,0x00a7,0xf200,0x1900,0xf200,0x1927,
          0xf200,0x0780,0xf200,0x0ba2,0xf23c,0x47b8,0x4080,0,0xf292,0x40,
          0xf200,0x1827,0xf200,0x0022,0xf200,0x0300,0xf200,0x1322,
          0xf200,0x0ca2,0xf200,0x0400,0xf200,0x0828,0x5280,0x7e30,0xbe80,0x66b8};
    block("orbit",loop_words,sizeof(loop_words)/sizeof(*loop_words));
#ifdef CM5_FP_LOOP_JOIN
    block("orbit_base",loop_words,sizeof(loop_words)/sizeof(*loop_words));
    /* Change the counter, bound and threshold. Multiply by an invariant
     * outside the reduction so this variant cannot overlap product 3. */
    uint16_t alt[sizeof(loop_words)/sizeof(*loop_words)];
    __builtin_memcpy(alt,loop_words,sizeof alt);
    alt[14]=0x4000;
    alt[19]=0x1027;
    alt[32]=0x5281;
    alt[33]=0x7e11;
    alt[34]=0xbe81;
    block("orbit_alt",alt,sizeof alt/sizeof(*alt));
    block("orbit_base_alt",alt,sizeof alt/sizeof(*alt));
    /* The doubled intermediate is live through a later add. */
    uint16_t variant[sizeof alt/sizeof(*alt)];
    __builtin_memcpy(variant,loop_words,sizeof variant);
    variant[27]=0x00a2;
    block("orbit_live",variant,sizeof variant/sizeof(*variant));
    block("orbit_base_live",variant,sizeof variant/sizeof(*variant));
    /* An invariant multiplier is shared by both banks. */
    variant[27]=loop_words[27];
    variant[7]=0x1527;
    block("orbit_fixed",variant,sizeof variant/sizeof(*variant));
    block("orbit_base_fixed",variant,sizeof variant/sizeof(*variant));
    /* FP4 now accumulates across the back edge and needs revalidation. */
    alt[19]=0x1827;
    alt[23]=0x0000;
    alt[25]=0x1a22;
    block("orbit_accumulate",alt,sizeof alt/sizeof(*alt));
#endif
    coalesce=0;
    BLOCK(cmp_gt, 0xf23c,0x4438,0x4080,0,0xf292,0x40);
    BLOCK(branch_eq,0xf281,0x40);
    BLOCK(branch_gap,0x5280,0xf281,0x40);
    BLOCK(branch_ult,0xf28c,0x12);
    BLOCK(branch_ole,0xf285,0x136);
    BLOCK(branch_oge,0xf283,0x86);
    BLOCK(cmp_eq, 0xf200,0x0438,0xf281,0x40);
    BLOCK(cmp_gap, 0xf200,0x0438,0x5280,0xf281,0x40);
    coalesce=1;
#ifdef CM5_JIT_REGISTER_FCMP
    for (unsigned cond=0;cond<32;cond++) {
        char name[32];
        snprintf(name,sizeof name,"predicate_%u",cond);
        const uint16_t words[]={0xf200,0x0cb8,0xf280|cond,0x40};
        block(name,words,4);
        // Seeded integer gaps clobber ARM flags between FCMP and FBcc.
        // Keep the FPU predicate independent of the intervening CCR.
        snprintf(name,sizeof name,"between_%u",cond);
        uint16_t gap[8]={0xf200,0x0cb8};
        uint32_t pattern=(cond+1)*0x9e3779b9u;
        unsigned count=1+(pattern>>30);
        for (unsigned j=0;j<count;j++) gap[2+j]=(pattern>>j)&1 ? 0x5280 : 0x5380;
        gap[2+count]=0xf280|cond;
        gap[3+count]=0x40;
        block(name,gap,4+count);
    }
    BLOCK(move_before_cmp,0xf200,0x0180,0xf200,0x0cb8,0xf285,0x136);
#endif
    BLOCK(cmp_ult,0xf200,0x08b8,0xf28c,0x12);
    BLOCK(cmp_ole,0xf200,0x0cb8,0xf285,0x136);
    BLOCK(cmp_oge,0xf200,0x08b8,0xf283,0x86);
    for (unsigned op=0;op<4;op++) {
        const unsigned ext[]={0x0422,0x0428,0x0423,0x0420};
        const char *fast[]={"gapadd","gapsub","gapmul","gapdiv"};
        const char *slow[]={"baseadd","basesub","basemul","basediv"};
        uint16_t gap[48];
        for (unsigned i=0;i<48;i+=3) {
            gap[i]=0xf200; gap[i+1]=ext[op]; gap[i+2]=op&1 ? 0x5380 : 0x5280;
        }
        block(fast[op],gap,48);
        eager=1;
        block(slow[op],gap,48);
        eager=0;
    }
    coalesce=0;
#endif
    block("exact_chain",exact,32);
    block("strict_baseline",exact,32);
    block("four_chain",exact,8);
    block("seven_chain",exact,14);
    block("eight_chain",exact,16);
    uint16_t twice[64];
    for (unsigned i=0;i<64;i++) twice[i]=exact[i%32];
    block("twenty_chain",twice,40);
    block("twice_chain",twice,64);
    coalesce=1;
    block("coalesced_chain",twice,64);
    coalesce=0;
    #include "spec_ops.h"
    for (unsigned i=0;i<8;i++) exact[2*i+1]=spec_ops[i];
    block("mixed_chain",exact,16);
#define CHAIN(name,...) do { \
        const uint16_t ops[]={__VA_ARGS__}; \
        for (unsigned j=0;j<16;j++) exact[2*j+1]=ops[j]; \
        block(#name,exact,32); \
    } while (0);
#include "fp-chains.inc"
#undef CHAIN
    /* An inexact intermediate overwritten by an exact square root. */
    BLOCK(late_divide,0xf200,0x0422,0xf200,0x0123,0xf200,0x0d20,0xf200,0x1104);
    BLOCK(live_zero,0xf200,0x0984,0xf200,0x0422,0xf200,0x09a2,0xf200,0x09a2);
    BLOCK(hidden_loss,0xf200,0x0984,0xf200,0x0422,0xf200,0x0804,0xf200,0x0822);
    BLOCK(split_chain,0xf200,0x0422,0xf200,0x0422,0x7003,0xf200,0x0422,0xf200,0x0422);
    BLOCK(store_stop,0xf200,0x0422,0xf200,0x0422,0xf210,0x6800,0xf200,0x0422,0xf200,0x0422);
    BLOCK(mmu_rte, 0x4e73);
    BLOCK(mmu_pending, 0xf200, 0x0422);
    BLOCK(mmu_save, 0xf310);
    BLOCK(mmu_save_control,0xf210,0xbc00);
    BLOCK(mmu_load_control,0xf210,0x9c00);
    BLOCK(mmu_restore, 0xf350);
    return 0;
#endif
    BLOCK(breakpoint, 0x4848);
    BLOCK(imm_byte, 0x103c, 0x0081, 0x49c0);
    BLOCK(imm_word, 0x303c, 0x8001, 0x48c0);
    BLOCK(rev_right, 0xe058, 0x4840, 0xe058);
    BLOCK(rev_left, 0xe158, 0x4840, 0xe158);
    BLOCK(div_long, 0x4c41, 0x0801);
    BLOCK(div_same, 0x4c41, 0x0800);
    BLOCK(false_long, 0xf2c0, 0, 16);
    BLOCK(false_signal, 0xf290, 16);
    BLOCK(false_signal_long, 0xf2d0, 0, 16);
#ifndef CM5_68060
    BLOCK(ftrap_false, 0xf27c, 0);
    BLOCK(ftrap_word, 0xf27a, 15, 0xabcd);
    BLOCK(ftrap_long, 0xf27b, 15, 0xabcd, 0x1234);
#endif
    BLOCK(add, 0x0680, 0x1234, 0x5678);
    BLOCK(sub, 0x0480, 0x1234, 0x5678);
    BLOCK(mixed, 0x4840, 0x4680, 0x0a80, 0xaabb, 0xccdd);
    BLOCK(quick, 0x70fe, 0x7201, 0x4841);
    BLOCK(memory, 0x2080, 0x2210);
    BLOCK(iar_roundtrip, 0xf200, 0x8400, 0xf201, 0xa400);
    BLOCK(float_add, 0xf200, 0x0422);
    uint16_t adds[32];
    for (int i = 0; i < 32; i += 2) {
        adds[i] = 0xf200;
        adds[i+1] = 0x0422;
    }
    coalesce = 1;
    block("add_chain", adds, 32);
#if defined(CM5_68060) && !defined(CM5_FAST_FP)
    eager = 1;
    block("add_eager", adds, 32);
    eager = 0;
    /* Reproducible register-only blocks. Vary run length, source,
     * destination, operation, precision, and observable FPSR boundaries. */
    unsigned seed = 68060;
    /* Normal, single, double encodings. FSQRT has its own opmodes. */
    const unsigned ops[] = {0x22, 0x62, 0x66, 0x28, 0x68, 0x6c, 0x23, 0x63,
                            0x67, 0x20, 0x60, 0x64, 0x04, 0x41, 0x45};
    for (unsigned i = 0; i < 32; ++i) {
        uint16_t words[60] = {0xf200, 0x9000}; /* FMOVE.L D0,FPCR */
        unsigned n = 2;
        for (unsigned j = 0; j <= i % 16; ++j) {
            seed = 1664525u * seed + 1013904223u;
            words[n++] = 0xf200;
            words[n++] = (seed & 0x1f80) | ops[(seed >> 16) % 15];
            if (i >= 16 && j == i % 16 / 2) {
                words[n++] = 0xf201;
                words[n++] = 0xa800; /* FMOVE.L FPSR,D1 */
            }
        }
        for (eager = 0; eager <= 1; ++eager) {
            char name[40];
            snprintf(name, sizeof(name), "trial_%u_%d", i, eager);
            block(name, words, n);
        }
    }
    puts(".section __DATA,__const\n.p2align 3\n.globl _trials\n_trials:");
    for (int i = 0; i < 32; ++i)
        printf(" .quad _trial_%d_0, _trial_%d_1\n", i, i);
    puts(".text");
    eager = 0;
    /* FP0 / FP1, FP2 * FP3, FP4 + FP5. */
    BLOCK(memory_boundary, 0xf200, 0x0420, 0xf210, 0x4522, 0xf200, 0x1622);
    BLOCK(control_boundary, 0xf200, 0x0420, 0xf200, 0x8800, 0xf200, 0x0d23, 0xf200, 0x1622);
    coalesce = 0;
    /* CheckVectors, using D0 for the mask and A0 for the save area. */
    BLOCK(vector_issue, 0xf200, 0x9000, 0xf200, 0x0420, 0x7e01, 0xf280, 0);
    BLOCK(vector_wait, 0x7e01, 0xf280, 0);
    BLOCK(vector_handler, 0xf310, 0xf201, 0xa400, 0xf200, 0xa800);
    BLOCK(vector_retry, 0xf280, 0);
#define OP(name, kind, ...) BLOCK(name, __VA_ARGS__);
#include "diff_ops.h"
#undef OP
    BLOCK(post_byte, 0xf200, 0x9000, 0xf201, 0x7800);
    BLOCK(post_word, 0xf200, 0x9000, 0xf201, 0x7000);
    BLOCK(post_integer, 0xf200, 0x9000, 0xf201, 0x6000);
    BLOCK(post_single, 0xf200, 0x9000, 0xf218, 0x6400);
    BLOCK(trap_bsun, 0xf200, 0x9000, 0xf291, 2);
    coalesce = 1;
    BLOCK(trap_move, 0xf200, 0x9000, 0xf200, 0x0400);
    BLOCK(trap_abs, 0xf200, 0x9000, 0xf200, 0x0418);
    BLOCK(trap_neg, 0xf200, 0x9000, 0xf200, 0x041a);
    BLOCK(trap_cmp, 0xf200, 0x9000, 0xf200, 0x0438);
    BLOCK(trap_tst, 0xf200, 0x9000, 0xf200, 0x043a);
    BLOCK(trap_int, 0xf200, 0x9000, 0xf200, 0x0401);
    BLOCK(trap_trunc, 0xf200, 0x9000, 0xf200, 0x0403);
    BLOCK(trap_div, 0xf200, 0x9000, 0xf200, 0x0420, 0xf200, 0x0422);
    BLOCK(trap_mul, 0xf200, 0x9000, 0xf200, 0x0423);
    BLOCK(trap_sqrt, 0xf200, 0x9000, 0xf200, 0x0404);
    BLOCK(trap_same, 0xf200, 0x9000, 0xf200, 0x0020);
    BLOCK(trap_memory, 0xf200, 0x9000, 0xf210, 0x4420);
    BLOCK(trap_late, 0xf200, 0x9000, 0xf200, 0x0d23, 0xf200, 0x0420, 0xf200, 0x1622);
    BLOCK(status_chain, 0xf200, 0x0420, 0xf200, 0x0d23, 0xf200, 0x1622);
    BLOCK(read_status, 0xf200, 0x0420, 0xf201, 0xa800, 0xf200, 0x0d23, 0xf200, 0x1622);
#endif
    coalesce = 0;
    BLOCK(mul32, 0x4c01, 0x0000);
#ifdef CM5_68060
    printf(".p2align 2\n.globl _stream_pc\n_stream_pc: .long 0x%08x\n", (uint32_t)(uintptr_t)stream);
    BLOCK(retry_pc, 0x2f6f, 12, 2); /* MOVE.L 12(A7),2(A7) */
    BLOCK(skip_op, 0x2f40, 2); /* MOVE.L D0,2(A7) */
    BLOCK(indexed, 0xf230, 0x540e, 0x0cfc); /* FSIN.D -4(A0,D0.L*4) */
    BLOCK(mulu_pair, 0x4c01, 0x0401); /* MULU.L D1,D1:D0 */
    /* Test handler for positive products fitting 32 bits. Save D0 in D7,
     * advance the stacked PC, restore D0 and produce D1:D0 using MULU.L. */
    BLOCK(mulu_handler, 0x2e00, 0x202f, 2, 0x0680, 0, 4, 0x2f40, 2,
          0x2007, 0x4c01, 0, 0x7200);
    BLOCK(write_sr, 0x46c0);
    BLOCK(or_sr, 0x007c, 0xffff);
    BLOCK(cache_line,0xf488,0x7000);
    BLOCK(cache_page,0xf4f0,0x7000);
    BLOCK(cache_all,0xf498,0x7000);
    BLOCK(cache_reserved,0xf440,0x7000);
    BLOCK(cache_write,0x4e7b,2,0x7000);
    BLOCK(cache_read,0x4e7a,2,0x7000);
    BLOCK(generated_one,0x7001);
    BLOCK(generated_two,0x7002);
    BLOCK(mmu_tcr, 0x4e7b, 0x0003);
    BLOCK(mmu_movem, 0x48d0, 0x0003); /* MOVEM.L D0-D1,(A0) */
    BLOCK(mmu_fmovem, 0xf210, 0xf0c0); /* FMOVEM.X FP0-FP1,(A0) */
    BLOCK(mmu_move16, 0xf620, 0x9000);
    BLOCK(mmu_cas, 0x0ed0, 0x0040); /* CAS.L D0,D1,(A0) */
    BLOCK(mmu_tas, 0x4ad0);
    BLOCK(mmu_store, 0x20c0); /* MOVE.L D0,(A0)+ */
    BLOCK(mmu_load, 0x2218); /* MOVE.L (A0)+,D1 */
    BLOCK(mmu_rte, 0x4e73);
    BLOCK(mmu_fp, 0xf210, 0x5422); /* FADD.D (A0),FP0 */
    BLOCK(rte, 0x4e73);
    BLOCK(trap0, 0x4e40);
    BLOCK(trap1, 0x4e41);
    BLOCK(illegal, 0x4afc);
    BLOCK(handler, 0x727b);
    BLOCK(load_vbr, 0x4e7b, 0x0801);
    BLOCK(round_int, 0xf200, 0x9000, 0xf201, 0x6000);
    BLOCK(round_ext, 0xf200, 0x9000, 0xf210, 0x4800);
    BLOCK(round_add, 0xf200, 0x9000, 0xf200, 0x0422);
    BLOCK(double_add, 0xf200, 0x9000, 0xf200, 0x0466);
    BLOCK(subtract_fp, 0xf200, 0x0428);
    BLOCK(multiply_fp, 0xf200, 0x0423);
    BLOCK(root_fp, 0xf200, 0x0404);
    BLOCK(divide_fp, 0xf200, 0x0420);
    BLOCK(movep, 0x0108, 0);
    BLOCK(cmp2, 0x00d0, 0);
    BLOCK(cas2, 0x0cfc, 0, 0);
    BLOCK(wide, 0x4c01, 0x0402);
    BLOCK(plpa, 0xf5c8);
    BLOCK(ptest, 0xf548);
    BLOCK(flush_all, 0xf518);
    BLOCK(plpaw, 0xf588);
    BLOCK(set_tcr, 0x4e7b, 0x0003);
    BLOCK(get_tcr, 0x4e7a, 0x0003);
    BLOCK(save, 0xf310);
    BLOCK(write_pcr_d1, 0x4e7b, 0x1808);
    BLOCK(stack_save, 0xf327);
    BLOCK(stack_restore, 0xf35f);
    BLOCK(exec_save, 0xf325);
    BLOCK(push_fp, 0xf225, 0xe0ff);
    BLOCK(pop_fp, 0xf21d, 0xd0ff);
    BLOCK(packed_in, 0xf210, 0x4c00);
    BLOCK(packed_out, 0xf210, 0x6c00);
    BLOCK(restore_post, 0xf358);
    BLOCK(misaligned, 0x0ee8, 0x0040, 1);
    BLOCK(restore, 0xf350);
    BLOCK(fsin_reg, 0xf200, 0x000e);
    BLOCK(fsin_mem, 0xf210, 0x540e);
    BLOCK(fsin_disp, 0xf228, 0x540e, 12);
    BLOCK(fsin_imm, 0xf23c, 0x540e, 0, 0, 0, 0);
    BLOCK(fmovecr, 0xf200, 0x5c00);
    BLOCK(fdbcc, 0xf248, 0, 4);
    BLOCK(ftrap, 0xf27b, 0, 0, 0);
    BLOCK(dynamic_list, 0xf210, 0xd800);
    BLOCK(ext_imm, 0xf23c, 0x4800, 0, 0, 0, 0, 0, 0);
    BLOCK(fadd_mem, 0xf210, 0x5422);
#endif
}

#endif /* !EMU_HOST */
