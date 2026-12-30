/*
    Copyright © 2019 Michal Schulz <michal.schulz@gmx.de>
    https://github.com/michalsc

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

#define _GNU_SOURCE 1

#include "support.h"
#include "EmuFeatures.h"
#include "M68k.h"
#include "RegisterAllocator.h"
#include "lists.h"
#include "tlsf.h"
#include "config.h"
#include "DuffCopy.h"
#include "jit_limits.h"
#include "disasm.h"
#include "cache.h"

#ifdef CM5_MMU_KERNEL
#include "m060_arm.h"
#endif

#if SET_FEATURES_AT_RUNTIME
features_t Features;
#endif

#if SET_OPTIONS_AT_RUNTIME
options_t Options = {
    EMU68_M68K_INSN_DEPTH,
    1,
};
#endif

int disasm = 0;
int debug = 0;
const int debug_cnt = 0;

static inline int globalDebug() {
    return debug;
}

static inline int globalDisasm() {
    return disasm;
}

struct List ICache[EMU68_HASHSIZE];
#include "cm5_jit.h"
struct List LRU;
static struct M68KLocalState *local_state;

int32_t _pc_rel = 0;

void EMIT_GetOffsetPC(struct TranslatorContext *ctx, int8_t *offset)
{
    // Calculate new PC relative offset
    int new_offset = _pc_rel + *offset;

    // If overflow would occur then compute PC and get new offset
    if (new_offset > 127 || new_offset < -127)
    {
        if (_pc_rel > 0)
            EMIT(ctx, add_immed(REG_PC, REG_PC, _pc_rel));
        else
            EMIT(ctx, sub_immed(REG_PC, REG_PC, -_pc_rel));

        _pc_rel = 0;
        new_offset = *offset;
    }

    *offset = new_offset;
}

void EMIT_AdvancePC(struct TranslatorContext *ctx, uint8_t offset)
{
//if (debug)    kprintf("Emit_AdvancePC(pc_rel=%d, off=%d)\n", _pc_rel, (int)offset);
    // Calculate new PC relative offset
    _pc_rel += (int)offset;

    // If overflow would occur then compute PC and get new offset
    if (_pc_rel > 120 || _pc_rel < -120)
    {
        if (_pc_rel > 0)
            EMIT(ctx, add_immed(REG_PC, REG_PC, _pc_rel));
        else
            EMIT(ctx, sub_immed(REG_PC, REG_PC, -_pc_rel));

        _pc_rel = 0;
    }
}

void EMIT_FlushPC(struct TranslatorContext *ctx)
{
    if (_pc_rel > 0)
            EMIT(ctx, add_immed(REG_PC, REG_PC, _pc_rel));
    else if (_pc_rel < 0)
            EMIT(ctx, sub_immed(REG_PC, REG_PC, -_pc_rel));

    _pc_rel = 0;
}

void EMIT_ResetOffsetPC(struct TranslatorContext *)
{
    _pc_rel = 0;
}

uint32_t EMIT_lineA(struct TranslatorContext *ctx)
{
    uint16_t opcode = cache_read_16(ICACHE, (uintptr_t)ctx->tc_M68kCodePtr++);

    EMIT_FlushPC(ctx);
    /* Pi4000 v0.78: AROS's Wanderer meets a Line-A word in its code after
       the RTG screen opens. The code around it, to match against the files
       on the drive: whose code it is, and whether it was overwritten */
    {
        static int told;
        uint32_t pc = (uint32_t)(uintptr_t)(ctx->tc_M68kCodePtr - 1);
        if (told < 3 && ((pc >= 0x1000 && pc < 0x1fff00) || (pc >= 0x01000100 && pc < 0x2d7fff00)
                         || (pc >= 0x48000100 && pc < 0x4fffff00))) {
            told++;
            kprintf("[PI4000] Line-A %04x bei %08x, Code ab %08x:\n", opcode, pc, (pc & ~3u) - 0x80);
            for (int r = 0; r < 8; r++) {
                uint32_t a = (pc & ~3u) - 0x80 + 32u * (uint32_t)r;
                kprintf("[PI4000]  %08x:", a);
                for (int i = 0; i < 8; i++) kprintf(" %08x", cache_read_32(DCACHE, a + 4u * (uint32_t)i));
                kprintf("\n");
            }
        }
    }
    if (debug)
        EMIT_InjectDebugString(ctx, "[JIT] LINE A exception (opcode %04x) at %08x not implemented\n", opcode, ctx->tc_M68kCodePtr - 1);

    EMIT_Exception(ctx, VECTOR_LINE_A, 0);

    EMIT(ctx, INSN_TO_LE(0xffffffff));

    return 1;
}

static uint32_t (*line_array[16])(struct TranslatorContext *ctx) = {
    EMIT_line0,
    EMIT_move,
    EMIT_move,
    EMIT_move,
    EMIT_line4,
    EMIT_line5,
    EMIT_line6,
    EMIT_moveq,
    EMIT_line8,
    EMIT_line9,
    EMIT_lineA,
    EMIT_lineB,
    EMIT_lineC,
    EMIT_lineD,
    EMIT_lineE,
    EMIT_lineF
};

extern struct M68KState *__m68k_state;

static inline uint32_t EmitINSN(struct TranslatorContext *ctx)
{
    if ((uintptr_t)ctx->tc_M68kCodePtr & 1) {
        EMIT_FlushPC(ctx);
        EMIT_Exception(ctx, VECTOR_ADDRESS_ERROR, 2, (uint32_t)(uintptr_t)ctx->tc_M68kCodePtr);
        EMIT(ctx, INSN_TO_LE(MARKER_STOP));
        return 1;
    }
    uint16_t opcode = cache_read_16(ICACHE, (uint32_t)(uintptr_t)ctx->tc_M68kCodePtr);
    uint8_t group = opcode >> 12;

    host_flags = 0;
    if (debug > 2)
    {
        EMIT(ctx,
            hint(0),
            mov_immed_u16(31, opcode, 0),
            movk_immed_u16(31, ((uintptr_t)ctx->tc_M68kCodePtr) >> 16, 1),
            movk_immed_u16(31, ((uintptr_t)ctx->tc_M68kCodePtr), 0)
        );
    }
    if (debug > 1)
        EMIT(ctx, hint(1));
    if (debug_cnt & 1)
    {
        uint8_t reg = RA_AllocARMRegister(ctx);
        EMIT(ctx,
            mov_immed_u16(reg, 1, 0),
            msr(reg, 3, 3, 9, 12, 4)
        );
        RA_FreeARMRegister(ctx, reg);
    }

#ifdef CM5_MMU_KERNEL
    if (!m060_compiling)
#endif
    if ((__m68k_state->JIT_CONTROL2 & JC2F_CHIP_SLOWDOWN) && (uintptr_t)ctx->tc_M68kCodePtr < 0x200000)
    {
        static uint32_t counter;
        const uint32_t repeat_every = 1 + ((__m68k_state->JIT_CONTROL2 >> JC2B_CHIP_SLOWDOWN_RATIO) & JC2_CHIP_SLOWDOWN_RATIO_MASK);
        if (counter++ % repeat_every == 0)
        {
            int8_t off = 0;
            EMIT_GetOffsetPC(ctx, &off);
            EMIT(ctx, ldurh_offset(REG_PC, 0, off));
        }
    }

    /* Pi4000 v0.81 diagnosis: AROS's task frames. Where the ROM's scheduler
       (nightly 7.12.2026) builds a frame (Switch, Wait's switch) and where
       its dispatcher picks one up, a probe notes task, frame, stacks and the
       frame's PC/SR - read back when a dispatch RTE goes into the weeds. */
    {
        uint32_t pc = (uint32_t)(uintptr_t)ctx->tc_M68kCodePtr;
        int id = pc == 0x00f82fd0 ? 1 : pc == 0x00f82ff8 ? 2 : pc == 0x00f82844 ? 3 : pc == 0x00f82f74 ? 4 : 0;
#ifdef CM5_MMU_KERNEL
        if (m060_compiling) id = 0;
#endif
        if (id) {
#ifdef CM5_060_HYBRID
            ctx->tc_FPBatch.loop.stage=ctx->tc_FPBatch.span.stage=0;  /* Never skip a diagnostic callback. */
#ifdef CM5_FP_LOOP_JOIN
            ctx->tc_FPBatch.repeat.entry=NULL;
            ctx->tc_FPBatch.repeat.head=NULL;
#endif
#endif
            extern void pi4k_probe(uint32_t id, uint32_t a3, uint32_t a5, uint32_t a7, uint32_t usp, uint32_t a0);
            union { uint64_t u64; uint16_t u16[4]; } fn;
            fn.u64 = (uintptr_t)pi4k_probe;
            EMIT(ctx, stp64_preindex(31, 0, 1, -256));
            for (int i = 2; i < 30; i += 2)
                EMIT(ctx, stp64(31, i, i + 1, i * 8));
            EMIT(ctx,
                str64_offset(31, 30, 240),
                mov_reg(1, REG_A3),
                mov_reg(2, REG_A5),
                mov_reg(3, REG_A7),
                mov_simd_to_reg(4, REG_USP),
                mov_reg(5, REG_A0),
                mov_immed_u16(0, id, 0),
                mov64_immed_u16(16, fn.u16[3], 0),
                movk64_immed_u16(16, fn.u16[2], 1),
                movk64_immed_u16(16, fn.u16[1], 2),
                movk64_immed_u16(16, fn.u16[0], 3),
                blr(16)
            );
            for (int i = 2; i < 30; i += 2)
                EMIT(ctx, ldp64(31, i, i + 1, i * 8));
            EMIT(ctx,
                ldr64_offset(31, 30, 240),
                ldp64_postindex(31, 0, 1, 256)
            );
        }
    }

#ifdef CM5_060_HYBRID
    if (!m060_compiling && !debug_cnt && !debug && !disasm &&
        !((__m68k_state->JIT_CONTROL2 & JC2F_CHIP_SLOWDOWN) &&
          (uintptr_t)ctx->tc_M68kCodePtr < 0x200000))
        EMIT_HybridStep(ctx,opcode);
    else
        ctx->tc_FPBatch.loop.stage=ctx->tc_FPBatch.span.stage=0;
#endif
    return line_array[group](ctx);
}

/* ---- Pi4000 v0.81: frame probes, read back by pi4k_rte_bad ---- */
struct pi4k_ev { uint32_t id, task, a5, a7, usp, a0, fpc; uint16_t fsr; uint16_t seq; };
static struct pi4k_ev pi4k_ring[256];
static uint32_t pi4k_n;
static int pi4k_ram(uint32_t a)
{
    return (a >= 0x1000 && a < 0x1fff00) || (a >= 0x01000000 && a < 0x2d7fff00) || (a >= 0x48000000 && a < 0x4fffff00);
}
void pi4k_probe(uint32_t id, uint32_t a3, uint32_t a5, uint32_t a7, uint32_t usp, uint32_t a0)
{
    struct pi4k_ev *e = &pi4k_ring[pi4k_n++ & 255];
    uint32_t sb = cache_read_32(DCACHE, 4);
    e->id = id;
    e->task = id == 3 ? a3 : (pi4k_ram(sb) ? cache_read_32(DCACHE, sb + 276) : 0);
    e->a5 = a5; e->a7 = a7; e->usp = usp; e->a0 = a0;
    if (id == 4) {   /* Supervisor() entered in supervisor mode: SR and return PC on the stack */
        e->fpc = 0; e->fsr = 0;
    } else if (pi4k_ram(a5)) {
        e->fpc = cache_read_32(DCACHE, a5);
        e->fsr = (uint16_t)(cache_read_32(DCACHE, a5 + 4) >> 16);
    } else { e->fpc = 0xffffffff; e->fsr = 0xffff; }
    e->seq = (uint16_t)pi4k_n;
}
void pi4k_probe_dump(void)
{
    static const char *nm[] = { "?", "Switch baut", "Wait baut", "Dispatch nimmt", "Supervisor in Supervisor" };
    uint32_t n = pi4k_n, from = n > 64 ? n - 64 : 0;
    kprintf("[PI4000] letzte %u Rahmen-Ereignisse (Task, Rahmen A5, A7, USP, A0, Rahmen-PC/SR):\n", n - from);
    for (uint32_t i = from; i < n; i++) {
        struct pi4k_ev *e = &pi4k_ring[i & 255];
        kprintf("[PI4000]  %-24s T %08x F %08x SP %08x USP %08x A0 %08x -> %08x/%04x\n", nm[e->id & 7] ? nm[e->id & 7] : "?",
                e->task, e->a5, e->a7, e->usp, e->a0, e->fpc, e->fsr);
    }
    /* v0.82: the tasks seen - name and stack bounds (do two stacks overlap?) */
    uint32_t seen[24]; int ns = 0;
    for (uint32_t i = from; i < n && ns < 24; i++) {
        uint32_t t = pi4k_ring[i & 255].task;
        int k = 0;
        while (k < ns && seen[k] != t) k++;
        if (k == ns && pi4k_ram(t)) seen[ns++] = t;
    }
    for (int k = 0; k < ns; k++) {
        uint32_t t = seen[k], np = cache_read_32(DCACHE, t + 10);
        char name[33]; int j = 0;
        if (pi4k_ram(np) || (np >= 0x00e00000 && np < 0x01000000))
            for (; j < 32; j++) {
                uint32_t w = cache_read_32(DCACHE, (np + j) & ~3u);
                char ch = (char)(w >> (24 - 8 * ((np + j) & 3)));
                if (!ch) break;
                name[j] = (ch >= 32 && ch < 127) ? ch : '?';
            }
        name[j] = 0;
        kprintf("[PI4000]  Task %08x \"%s\": Stapel %08x-%08x, Rahmen %08x\n", t, name,
                cache_read_32(DCACHE, t + 58), cache_read_32(DCACHE, t + 62), cache_read_32(DCACHE, t + 54));
    }
}

void __clear_cache(void *begin, void *end)
{
    arm_flush_cache((uintptr_t)begin, (uintptr_t)end - (uintptr_t)begin);
    arm_icache_invalidate((uintptr_t)begin, (uintptr_t)end - (uintptr_t)begin);
}

#define RTSTACK_SIZE    32
uint16_t *ReturnStack[RTSTACK_SIZE];
uint16_t ReturnStackDepth = 0;

void M68K_PushReturnAddress(uint16_t *ret_addr)
{
    if (ReturnStackDepth >= RTSTACK_SIZE) {
        for (int i=1; i < RTSTACK_SIZE; i++) {
            ReturnStack[i-1] = ReturnStack[i];
        }
        ReturnStackDepth--;
    }

    ReturnStack[ReturnStackDepth++] = ret_addr;
}

uint16_t *M68K_PopReturnAddress(uint8_t *success)
{
    uint16_t *ptr;

    if (EMU68_USE_RETURN_STACK && ReturnStackDepth > 0)
    {
        ptr = ReturnStack[--ReturnStackDepth];

        if (success)
            *success = 1;
    }
    else
    {
        ptr = (uint16_t *)0xffffffff;
        if (success)
            *success = 0;
    }

    return ptr;
}

void M68K_ResetReturnStack()
{
    ReturnStackDepth = 0;
}

uint16_t *m68k_high;
uint16_t *m68k_low;
uint32_t insn_count;
uint32_t prologue_size = 0;
uint32_t epilogue_size = 0;
uint32_t conditionals_count = 0;

void M68K_PrintContext(void *);



uint32_t debug_range_min = 0x00000000;
uint32_t debug_range_max = 0xffffffff;

// Bad hack: two registers holding addresses of Load96bit and Save96bit
uint8_t reg_Load96;
uint8_t reg_Save96;
uint32_t val_FPIAR;

#ifdef EMU68_CHAIN
#include "jit_chain.h"
static void chain_or_return(struct TranslatorContext *ctx)
{
#ifdef CM5_MMU_KERNEL
    if (m060_compiling) {
        EMIT(ctx, bx_lr());
        return;
    }
#endif
    emit_chain(ctx, REG_PC);
}
#endif

static void sync_exit(struct TranslatorContext *ctx, uint32_t insn_fixup)
{
#if EMU68_INSN_COUNTER
    EMIT(ctx, mov_simd_to_reg(0, CTX_INSN_COUNT));
#endif

    RA_StoreDirtyFPURegs(ctx);
    RA_StoreDirtyM68kRegs(ctx);

    EMIT_FlushPC(ctx);

    RA_StoreCC(ctx);
    RA_StoreFPCR(ctx);
    RA_StoreFPSR(ctx);

#if EMU68_INSN_COUNTER
    EMIT(ctx,
        add64_immed(0, 0, (insn_count + insn_fixup) & 0xfff),
        mov_reg_to_simd(CTX_INSN_COUNT, 0)
    );
#else
    (void)insn_fixup;
#endif
    if (val_FPIAR != 0xffffffff)
    {
        EMIT_LoadImmediate(ctx, 0, val_FPIAR);
        EMIT(ctx, 
            mov_reg_to_simd(REG_FPIAR, 0)
        );
    }
}

#ifdef EMU68_CHAIN
void EMIT_ChainExit(struct TranslatorContext *ctx, uint32_t fix)
{
    sync_exit(ctx, fix);
    chain_or_return(ctx);
}
#endif

void EMIT_LocalExit(struct TranslatorContext *ctx, uint32_t fix)
{
    sync_exit(ctx, fix);
    EMIT(ctx, bx_lr());
}

#ifdef CM5_68060
/* Only the faulting arm exits here. Preserve the translator's normal PC
 * bookkeeping for the instructions that follow on the fall-through arm. */
void EMIT_ArithmeticExit(struct TranslatorContext *ctx, unsigned bytes)
{
    int32_t saved = _pc_rel;
    uint32_t iar = val_FPIAR;
    val_FPIAR = ~0u;
    EMIT(ctx, saved >= 0 ? add_immed(0, REG_PC, saved) : sub_immed(0, REG_PC, -saved),
         mov_reg_to_simd(REG_FPIAR, 0));
    _pc_rel += bytes;
    EMIT_LocalExit(ctx, 1);
    val_FPIAR = iar;
    _pc_rel = saved;
}
#endif

uint16_t * m68k_entry_point;
uint8_t host_flags;

struct DisasmOut {
    uint16_t *do_M68kAddr;
    uint32_t *do_ArmAddr;
    uint32_t do_M68kCount;
    uint32_t do_ArmCount;
} disasm_items[512], *disasm_ptr;

#ifdef FRF_VIRTUAL_AGA
uint32_t thea_jit_total;
#endif
static inline uintptr_t M68K_Translate(uint16_t *M68kCodePtr, uint32_t *arm_start, uint32_t *arm_end)
{
#ifdef FRF_VIRTUAL_AGA
    ++thea_jit_total; /* both identity blocks and translated-page instructions */
#endif
    struct List exitList;
    m68k_entry_point = M68kCodePtr;
    uint16_t *orig_m68kcodeptr = M68kCodePtr;
    uintptr_t hash = (uintptr_t)M68kCodePtr;
    int var_EMU68_MAX_LOOP_COUNT = (__m68k_state->JIT_CONTROL >> JCCB_LOOP_COUNT) & JCCB_LOOP_COUNT_MASK;
    if (var_EMU68_MAX_LOOP_COUNT == 0)
        var_EMU68_MAX_LOOP_COUNT = JCCB_LOOP_COUNT_MASK + 1;
    uint32_t var_EMU68_M68K_INSN_DEPTH = (__m68k_state->JIT_CONTROL >> JCCB_INSN_DEPTH) & JCCB_INSN_DEPTH_MASK;
    if (var_EMU68_M68K_INSN_DEPTH == 0)
        var_EMU68_M68K_INSN_DEPTH = JCCB_INSN_DEPTH_MASK + 1;

#ifdef CM5_MMU_KERNEL
    if (m060_compiling) var_EMU68_M68K_INSN_DEPTH = m060_live.block_words;
#endif
    struct TranslatorContext ctx;

    ctx.tc_CodePtr = arm_start;
    ctx.tc_CodeStart = arm_start;
#ifdef CM5_68060
    ctx.tc_Exits = &exitList;
    ctx.tc_FPBatch = (struct FPBatch){0};
    ctx.tc_CheckedDFP = ctx.tc_IdleFP = 0;
#endif
    ctx.tc_CodeEnd = arm_end;
    ctx.tc_PendingWords = 0;
    ctx.tc_M68kCodePtr = M68kCodePtr;
    ctx.tc_M68kCodeStart = M68kCodePtr;

    uint16_t *last_rev_jump = (uint16_t *)0xffffffff;

    NEWLIST(&exitList);

    disasm_ptr = disasm_items;

    host_flags = 0;
    reg_Load96 = 0xff;
    reg_Save96 = 0xff;
    val_FPIAR = 0xffffffff;

    int debug = 0;
    int disasm = 0;

    if ((uint32_t)(uintptr_t)M68kCodePtr >= debug_range_min && (uint32_t)(uintptr_t)M68kCodePtr <= debug_range_max) {
        debug = globalDebug();
        disasm = globalDisasm();
    }

    if (RA_GetTempAllocMask()) {
        kprintf("[ICache] Temporary register alloc mask on translate start is non-zero %x\n", RA_GetTempAllocMask());

        while(1);
    }

    if (disasm) {
        disasm_open();
    }

    M68K_ResetReturnStack();

    if (debug) {
        uint32_t hash_calc = (hash >> EMU68_HASHSHIFT) & EMU68_HASHMASK;
        kprintf("[ICache] Creating new translation unit with hash %04x (m68k code @ %p)\n", hash_calc, (void*)M68kCodePtr);
        if (debug > 1)
            M68K_PrintContext(__m68k_state);
    }

    int lr_is_saved = 0;
    
    prologue_size = 0;
    epilogue_size = 0;
    conditionals_count = 0;

    insn_count = 0;

    (void)prologue_size;
    (void)lr_is_saved;

    RA_ClearChangedMask();

    if (debug_cnt & 2)
    {
        uint8_t reg = RA_AllocARMRegister(&ctx);
        EMIT(&ctx,
            mov_immed_u16(reg, 4, 0),
            msr(reg, 3, 3, 9, 12, 4)
        );
        RA_FreeARMRegister(&ctx, reg);
    }

    prologue_size = ctx.tc_CodePtr - ctx.tc_CodeStart;

    int break_loop = FALSE;
    int inner_loop = FALSE;
    int soft_break = FALSE;
    int max_rev_jumps = 0;

#ifdef CM5_060_HYBRID
    unsigned previous_tail=0;
#ifdef CM5_FP_LOOP_JOIN
    unsigned prefix_tail=0;
#endif
#endif
    int inner_loop_length = 0;
    int inner_loop_limit = 0;

    m68k_low = ctx.tc_M68kCodePtr;
    m68k_high = ctx.tc_M68kCodePtr + 2;

    while (break_loop == FALSE && soft_break == FALSE && insn_count < var_EMU68_M68K_INSN_DEPTH)
    {
        /* One instruction must fit even in the smaller single-step slot.
         * Detached exits are appended after the common epilogue. */
        if (insn_count && !jit_can_continue(ctx.tc_CodeEnd - ctx.tc_CodePtr, ctx.tc_PendingWords))
            break;
        uint16_t insn_consumed;
        uint16_t * const in_code = ctx.tc_M68kCodePtr;
        uint32_t * const out_code = ctx.tc_CodePtr;

        if (insn_count && ((uintptr_t)ctx.tc_M68kCodePtr < (uintptr_t)local_state[insn_count-1].mls_M68kPtr))
        {
            int found = -1;

            for (int i=insn_count - 1; i >= 0; --i)
            {
                if (local_state[i].mls_M68kPtr == ctx.tc_M68kCodePtr)
                {
                    found = i;
                    break;
                }
            }

            if (found > 0)
            {
                if ((insn_count - found - 1) > (var_EMU68_M68K_INSN_DEPTH - insn_count))
                {
                    break;
                }
            }
        }

        local_state[insn_count].mls_ARMOffset = ctx.tc_CodePtr - ctx.tc_CodeStart;
        local_state[insn_count].mls_M68kPtr = ctx.tc_M68kCodePtr;
        local_state[insn_count].mls_PCRel = _pc_rel;

        insn_consumed = EmitINSN(&ctx);

        if (ctx.tc_M68kCodePtr < m68k_low)
            m68k_low = ctx.tc_M68kCodePtr;
        if (ctx.tc_M68kCodePtr > m68k_high)
            m68k_high = ctx.tc_M68kCodePtr;

        insn_count+=insn_consumed;
        if (ctx.tc_CodePtr[-1] == INSN_TO_LE(0xfffffff0))
        {
            lr_is_saved = 1;
            ctx.tc_CodePtr--;
        }
        if (ctx.tc_CodePtr[-1] == INSN_TO_LE(MARKER_STOP))
        {
            ctx.tc_CodePtr--;
            break_loop = TRUE;
        }
        if (ctx.tc_CodePtr[-1] == INSN_TO_LE(MARKER_BREAK))
        {
            ctx.tc_CodePtr--;
            soft_break = TRUE;
        }
        if (ctx.tc_CodePtr[-1] == INSN_TO_LE(MARKER_EXIT_BLOCK))
        {
            struct ExitBlock *eb;
            
            ctx.tc_CodePtr -= 4;
            
            uint32_t insn_count = ctx.tc_CodePtr[2];
            uint32_t fixup_type = ctx.tc_CodePtr[1];
            uint32_t fixup_target = ctx.tc_CodePtr[0];

            eb = tlsf_malloc(tlsf, sizeof(struct ExitBlock) + 4 * insn_count);

            eb->eb_Type = MARKER_EXIT_BLOCK;
            eb->eb_InstructionCount = insn_count;
            eb->eb_FixupType = fixup_type;
            eb->eb_FixupLocation = ctx.tc_CodePtr - fixup_target;

            ctx.tc_CodePtr -= insn_count;

            for (unsigned i=0; i < insn_count; i++) {
                eb->eb_ARMCode[i] = ctx.tc_CodePtr[i];
            }

            ADDTAIL(&exitList, &eb->eb_Node);
            ctx.tc_PendingWords += insn_count;
        }
        if (ctx.tc_CodePtr[-1] == INSN_TO_LE(MARKER_DOUBLE_EXIT))
        {
            struct DoubleExitBlock *eb;

            ctx.tc_CodePtr -= 6;

            uint32_t insn_count = ctx.tc_CodePtr[4];
            uint32_t fixup2_type = ctx.tc_CodePtr[3];
            uint32_t fixup2_target = ctx.tc_CodePtr[2];
            uint32_t fixup1_type = ctx.tc_CodePtr[1];
            uint32_t fixup1_target = ctx.tc_CodePtr[0];

            eb = tlsf_malloc(tlsf, sizeof(struct DoubleExitBlock) + 4 * insn_count);

            eb->eb_Type = MARKER_DOUBLE_EXIT;
            eb->eb_InstructionCount = insn_count;
            eb->eb_Fixup1Type = fixup1_type;
            eb->eb_Fixup1Location = ctx.tc_CodePtr - fixup1_target;
            eb->eb_Fixup2Type = fixup2_type;
            eb->eb_Fixup2Location = ctx.tc_CodePtr - fixup2_target;

            ctx.tc_CodePtr -= insn_count;

            for (unsigned i = 0; i < insn_count; i++)
            {
                eb->eb_ARMCode[i] = ctx.tc_CodePtr[i];
            }

            ADDTAIL(&exitList, &eb->eb_Node);
            ctx.tc_PendingWords += insn_count;
        }
        if (ctx.tc_CodePtr[-1] == INSN_TO_LE(0xfffffffe))
        {
            uint32_t *tmpptr;
            uint32_t *branch_mod[10];
            uint32_t branch_cnt;
            int local_branch_done = 0;
            ctx.tc_CodePtr--;
            ctx.tc_CodePtr--;  /* Remove branch target (unused!) */
            branch_cnt = *--ctx.tc_CodePtr;

            for (unsigned i=0; i < branch_cnt; i++)
            {
                uintptr_t ptr = *(uint32_t *)--ctx.tc_CodePtr;
                ptr |= (uintptr_t)ctx.tc_CodePtr & 0xffffffff00000000;
                branch_mod[i] = (uint32_t *)ptr;
            }

            tmpptr = ctx.tc_CodePtr;

            conditionals_count++;

            if (!local_branch_done)
            {
                EMIT_LocalExit(&ctx, 0);
            }
            int distance = ctx.tc_CodePtr - tmpptr;

            for (unsigned i=0; i < branch_cnt; i++) {
                //kprintf("[ICache] Branch modification at %p : distance increase by %d\n", (void*) branch_mod[i], distance);
                *(branch_mod[i]) = INSN_TO_LE((INSN_TO_LE(*(branch_mod[i])) + (distance << 5)));
            }
            epilogue_size += distance;
        }

        if (disasm) {
            disasm_ptr->do_M68kAddr = in_code;
            disasm_ptr->do_ArmAddr = out_code;
            disasm_ptr->do_M68kCount = insn_consumed;
            disasm_ptr->do_ArmCount = ctx.tc_CodePtr - out_code;
            disasm_ptr++;
        }

        if (in_code > ctx.tc_M68kCodePtr)
        {
#ifdef CM5_060_HYBRID
            /* Finish a prefix at the resolved loop head. Otherwise a
             * buffer limit can keep dispatching into a partial body. */
            if (ctx.tc_M68kCodePtr!=orig_m68kcodeptr && ctx.tc_FPBatch.loop.tail &&
                in_code==ctx.tc_FPBatch.loop.tail+1 &&
                ctx.tc_M68kCodePtr==ctx.tc_FPBatch.loop.tail-2*ctx.tc_FPBatch.loop.count)
                break;
#endif
#ifdef CM5_FP_LOOP_JOIN
            /* A translation can start before the loop (e.g. at a pixel
             * setup). Budget those copies too. Cutting a copy midway
             * leaves subsequent entries permanently out of phase. */
            const struct FPBatch *fp=&ctx.tc_FPBatch;
            if (ctx.tc_M68kCodePtr!=orig_m68kcodeptr &&
                fp->compare_end && fp->expr.end && fp->expr.end>fp->compare_end &&
                fp->compare_next>ctx.tc_M68kCodePtr && fp->compare_next<=in_code) {
                unsigned tail=(ctx.tc_CodePtr-arm_start)+ctx.tc_PendingWords;
                unsigned pass=tail-(last_rev_jump==ctx.tc_M68kCodePtr ? prefix_tail : 0);
                if (!jit_can_continue(ctx.tc_CodeEnd-ctx.tc_CodePtr,
                                      ctx.tc_PendingWords+pass+64))
                    break;
                prefix_tail=tail;
            }
#endif
            if (last_rev_jump == ctx.tc_M68kCodePtr) {
                if (--max_rev_jumps == 0) {
                    break;
                }
            }
            else {
                last_rev_jump = ctx.tc_M68kCodePtr;
                max_rev_jumps = var_EMU68_MAX_LOOP_COUNT - 1;
            }
        }

        if (!break_loop && (orig_m68kcodeptr == ctx.tc_M68kCodePtr))
        {
            inner_loop = TRUE;

            if (inner_loop_length == 0) {
                inner_loop_length = insn_count;
                int capacity = var_EMU68_M68K_INSN_DEPTH / insn_count;
                if (capacity > var_EMU68_MAX_LOOP_COUNT) capacity = var_EMU68_MAX_LOOP_COUNT;

                if (capacity <= 1) break;

                inner_loop_limit = capacity - 1;
            } else {
                if (--inner_loop_limit == 0) break;
            }

#ifdef CM5_060_HYBRID
            /* A partial final copy loses the local back edge and pays
             * dispatch for its unfused remainder. Budget the last copy
             * plus one more body's worth of speculative arithmetic. */
            unsigned tail=(ctx.tc_CodePtr-arm_start)+ctx.tc_PendingWords;
            if (ctx.tc_FPBatch.loop.passes>=2 && ctx.tc_FPBatch.loop.tail &&
                ctx.tc_FPBatch.loop.tail-2*ctx.tc_FPBatch.loop.count==orig_m68kcodeptr &&
                !jit_can_continue(ctx.tc_CodeEnd-ctx.tc_CodePtr,
                    ctx.tc_PendingWords+tail-previous_tail+ctx.tc_FPBatch.loop.count))
                break;
#ifdef CM5_FP_LOOP_JOIN
            /* Keep the initial prefix inline. At an actual loop head,
             * reserve space for a whole mixed pass including its two
             * detached exits before unrolling again. */
            const struct FPBatch *fp=&ctx.tc_FPBatch;
            if (fp->compare_end && fp->expr.end && fp->expr.end>fp->compare_end &&
                fp->compare_next>orig_m68kcodeptr && fp->compare_next<=in_code &&
                !jit_can_continue(ctx.tc_CodeEnd-ctx.tc_CodePtr,
                    ctx.tc_PendingWords+tail-previous_tail+64))
                break;
#endif
            previous_tail=tail;
#endif
            if (soft_break) break;
        }
    }

#ifdef CM5_MMU_KERNEL
    if (m060_compiling) inner_loop = FALSE;
#endif
    if (orig_m68kcodeptr != ctx.tc_M68kCodePtr) inner_loop = FALSE;

#ifdef CM5_060_HYBRID
    if (inner_loop) EMIT_HybridBackedge(&ctx,insn_count);
#endif
    uint32_t *out_code = ctx.tc_CodePtr;
    uint32_t *tmpptr = ctx.tc_CodePtr;

#if EMU68_INSN_COUNTER
    EMIT(&ctx, mov_simd_to_reg(0, CTX_INSN_COUNT));
#endif
    RA_FlushFPURegs(&ctx);
    RA_FlushM68kRegs(&ctx);

    EMIT_FlushPC(&ctx);
    RA_FlushCC(&ctx);
    RA_FlushFPCR(&ctx);
    RA_FlushFPSR(&ctx);

#if EMU68_INSN_COUNTER
    EMIT(&ctx, add64_immed(0, 0, insn_count & 0xfff));
#endif

    uint8_t tmp2 = RA_AllocARMRegister(&ctx);
    if (inner_loop)
    {
        uint8_t cpuctx = RA_GetCTX(&ctx);
        EMIT(&ctx, ldr64_offset(cpuctx, tmp2, __builtin_offsetof(struct M68KState, INT64)));
#ifdef AGA_PISTORM
        {   /* Pi4000 v1.37: the CPU speed brake (ExecutionLoop.c) needs every pass */
            uint8_t tmp3 = RA_AllocARMRegister(&ctx);
            _Static_assert(__builtin_offsetof(struct M68KState, THROTTLE) < 4096, "THROTTLE out of ldrb reach");
            EMIT(&ctx,
                ldrb_offset(cpuctx, tmp3, __builtin_offsetof(struct M68KState, THROTTLE)),
                orr64_reg(tmp2, tmp2, tmp3, LSL, 0)
            );
            RA_FreeARMRegister(&ctx, tmp3);
        }
#endif
    }
#if EMU68_INSN_COUNTER
    EMIT(&ctx, mov_reg_to_simd(CTX_INSN_COUNT, 0));
#endif
    if (val_FPIAR != 0xffffffff)
    {
        EMIT_LoadImmediate(&ctx, 0, val_FPIAR);
        EMIT(&ctx,
            mov_reg_to_simd(REG_FPIAR, 0)
        );
    }

    if (inner_loop)
    {
        uint32_t *tmpptr = ctx.tc_CodePtr;
        EMIT(&ctx, cbz_64(tmp2, ctx.tc_CodeStart - tmpptr));
    }
#ifdef EMU68_CHAIN
    if (!break_loop && !inner_loop)
        chain_or_return(&ctx);
    else
#endif
        EMIT(&ctx, bx_lr());
    
    uint32_t *_tmpptr = ctx.tc_CodePtr;
    RA_FreeARMRegister(&ctx, tmp2);
    RA_FlushCTX(&ctx);
    ctx.tc_CodePtr = _tmpptr;
    
    epilogue_size += ctx.tc_CodePtr - tmpptr;

    if (disasm) {
        disasm_ptr->do_M68kAddr = NULL;
        disasm_ptr->do_M68kCount = 0;
        disasm_ptr->do_ArmAddr = out_code;
        disasm_ptr->do_ArmCount = ctx.tc_CodePtr - out_code;
        disasm_ptr++;
    }

    /* Get all exit entries and append them here */
    union {
        struct Node *n;
        struct ExitBlock *eb;
        struct DoubleExitBlock *deb;
    } u;
    //int exit_num = 0;
    while ((u.n = REMHEAD(&exitList)))
    {
        uint32_t *old_end = ctx.tc_CodePtr;
        uint32_t op;

        if (u.eb->eb_Type == MARKER_DOUBLE_EXIT)
        {
            struct DoubleExitBlock *eb2 = u.deb;

            for (unsigned i = 0; i < eb2->eb_InstructionCount; i++)
            {
                EMIT(&ctx, eb2->eb_ARMCode[i]);
            }

            switch (eb2->eb_Fixup1Type)
            {
                case FIXUP_BCC:
                    op = I32(*eb2->eb_Fixup1Location);
                    op &= ~(0x7ffff << 5);
                    op |= ((old_end - eb2->eb_Fixup1Location) & 0x7ffff) << 5;
                    *eb2->eb_Fixup1Location = I32(op);
                    break;

                case FIXUP_TBZ:
                    op = I32(*eb2->eb_Fixup1Location);
                    op &= ~(0x3fff << 5);
                    op |= ((old_end - eb2->eb_Fixup1Location) & 0x3fff) << 5;
                    *eb2->eb_Fixup1Location = I32(op);
                    break;

                default:
                    kprintf("[JIT] I don't know how to deal with fixup type 0x%08x\n", eb2->eb_Fixup1Type);
            }

            switch (eb2->eb_Fixup2Type)
            {
                case FIXUP_BCC:
                    op = I32(*eb2->eb_Fixup2Location);
                    op &= ~(0x7ffff << 5);
                    op |= ((old_end - eb2->eb_Fixup2Location) & 0x7ffff) << 5;
                    *eb2->eb_Fixup2Location = I32(op);
                    break;

                case FIXUP_TBZ:
                    op = I32(*eb2->eb_Fixup2Location);
                    op &= ~(0x3fff << 5);
                    op |= ((old_end - eb2->eb_Fixup2Location) & 0x3fff) << 5;
                    *eb2->eb_Fixup2Location = I32(op);
                    break;

                default:
                    kprintf("[JIT] I don't know how to deal with fixup type 0x%08x\n", eb2->eb_Fixup2Type);
            }
        }
        else
        {
            struct ExitBlock *eb = u.eb;
            
            for (unsigned i = 0; i < eb->eb_InstructionCount; i++)
            {
                EMIT(&ctx, eb->eb_ARMCode[i]);
            }

            switch (eb->eb_FixupType)
            {
#ifdef CM5_68060
                case FIXUP_FP_RESUME:
                    /* The cold IDLE transition rejoins just past the guard. */
                    ctx.tc_CodePtr[-1] = b(((eb->eb_FixupLocation + 1) - (ctx.tc_CodePtr - 1)) & 0x3ffffff);
                    __attribute__((fallthrough));
#endif
                case FIXUP_BCC:
                    op = I32(*eb->eb_FixupLocation);
                    op &= ~(0x7ffff << 5);
                    op |= ((old_end - eb->eb_FixupLocation) & 0x7ffff) << 5;
                    *eb->eb_FixupLocation = I32(op);
                    break;

                case FIXUP_TBZ:
                    op = I32(*eb->eb_FixupLocation);
                    op &= ~(0x3fff << 5);
                    op |= ((old_end - eb->eb_FixupLocation) & 0x3fff) << 5;
                    *eb->eb_FixupLocation = I32(op);
                    break;

                default:
                    kprintf("[JIT] I don't know how to deal with fixup type 0x%08x\n", eb->eb_FixupType);
            }
        }

        if (disasm) {
            disasm_ptr->do_M68kAddr = NULL;
            disasm_ptr->do_M68kCount = 0;
            disasm_ptr->do_ArmAddr = old_end;
            disasm_ptr->do_ArmCount = ctx.tc_CodePtr - old_end;
            disasm_ptr++;
        }

        tlsf_free(tlsf, u.n);
    }

    disasm_ptr->do_ArmAddr = NULL;

    if (disasm) {
        int exit_num = 0;
        for (disasm_ptr = disasm_items; disasm_ptr->do_ArmAddr; disasm_ptr++)
        {
            if (disasm_ptr->do_M68kAddr == NULL) {
                if (exit_num == 0) {
                    kprintf("[JIT] EXIT_DEF:\n");
                } else {
                    kprintf("[JIT] EXIT_%03d:\n", exit_num);
                }
                exit_num++;
            }
            disasm_print(
                disasm_ptr->do_M68kAddr, disasm_ptr->do_M68kCount,
                disasm_ptr->do_ArmAddr, 4 * disasm_ptr->do_ArmCount, arm_start);
        }
        disasm_close();
    }

    // Put a marker at the end of translation unit
    EMIT(&ctx, 0xffffffff);

    if (reg_Load96)
        RA_FreeARMRegister(NULL, reg_Load96);
    
    if (reg_Save96)
        RA_FreeARMRegister(NULL, reg_Save96);

    if (debug)
    {
        kprintf("[ICache]   Translated %d M68k instructions to %d ARM instructions\n", insn_count, (int)(ctx.tc_CodePtr - ctx.tc_CodeStart));
        kprintf("[ICache]   Prologue size: %d, Epilogue size: %d, Conditionals: %d\n",
            prologue_size, epilogue_size, conditionals_count);
        kprintf("[ICache]   Mean epilogue size pro exit point: %d\n", epilogue_size / (1 + conditionals_count));
        uint32_t mean = 100 * (ctx.tc_CodePtr - ctx.tc_CodeStart - (prologue_size + epilogue_size));
        mean = mean / insn_count;
        uint32_t mean_n = mean / 100;
        uint32_t mean_f = mean % 100;
        kprintf("[ICache]   Mean ARM instructions per m68k instruction: %d.%02d\n", mean_n, mean_f);
    }

    if (ctx.tc_CodePtr > ctx.tc_CodeEnd) {
        kprintf("[JIT] The generated code exceeded allowed memory region by %d bytes!\n", 4 * (ctx.tc_CodePtr - ctx.tc_CodeEnd));
        while(1) asm volatile("wfi");
    }

    return (uintptr_t)ctx.tc_CodePtr - (uintptr_t)ctx.tc_CodeStart;
}

/*
    Verify if the translated code has changed since the unit was created. In order
    to do this fingerprint and crc32 of the block is compared with the previousy calculated one.

    If th sums are not same, the block is removed form LRU cache and hashtable and memory
    is released.

    The function returns poitner to verified unit or NULL if the unit changed
*/
struct M68KTranslationUnit *M68K_VerifyUnit(struct M68KTranslationUnit *unit)
{
    if (unit)
    {
        uint32_t crc = 0;

        /* If JIT settings from the moment of compilation are different than now, the unit is invalid */
        if (unit->mt_JIT_CONTROL != __m68k_state->JIT_CONTROL ||
            unit->mt_JIT_CONTROL2 != __m68k_state->JIT_CONTROL2)
        {
            LRU_InvalidateByM68kAddress(unit->mt_M68kAddress);
            REMOVE(&unit->mt_LRUNode);
            REMOVE(&unit->mt_HashNode);
            tlsf_free(jit_tlsf, unit);

            __m68k_state->JIT_UNIT_COUNT--;
            __m68k_state->JIT_CACHE_FREE = tlsf_get_free_size(jit_tlsf);

            return NULL;
        }

        /* Quick path - ROM is always valid as long as we don't use any fancy remapping, at least on Amiga */
#ifdef CM5_REVALIDATE
        if (cm5_rom_span(unit->mt_M68kAddress, unit->mt_M68kLow, unit->mt_M68kHigh)) {
#else
        if (unit->mt_M68kAddress >= 0xf80000 && unit->mt_M68kAddress < 0x1000000) {
#endif
            /* Update EPOCH of the unit */
            extern uint32_t EPOCH;
            unit->mt_Epoch = EPOCH;

            /* Move the unit to the beginning of LRU list */
            REMOVE(&unit->mt_LRUNode);
            ADDHEAD(&LRU, &unit->mt_LRUNode);
            return unit;
        }

        /* 
            First check fingerprint - if this one changed then there is no need to calculate CRC32
            of the whole block.

            HOWEVER - calculate fingerprint **only** if CRC32 block would take longer, i.e. block 
            is larger than 8 bytes!
        */
        uint32_t fp = 0;

        if (jit_needs_fingerprint(unit->mt_M68kAddress, unit->mt_M68kHigh)) {
            fp = cache_read_32(ICACHE, unit->mt_M68kAddress) ^ cache_read_32(ICACHE, unit->mt_M68kAddress + 4);
        } else {
            fp = unit->mt_Fingerprint;
        }

        /* If FP matches, calculate CRC32 */
        if (fp == unit->mt_Fingerprint)
        {
            crc = (unit->mt_M68kAddress & 1) ? 0 : CalcCRC32((void *)(uintptr_t)unit->mt_M68kLow, (void*)(uintptr_t)unit->mt_M68kHigh);
        }

        /* In case of FP or CRC mismatch, remove the unit and reclaim memory */
        if (fp != unit->mt_Fingerprint || crc != unit->mt_CRC32)
        {
            LRU_InvalidateByM68kAddress(unit->mt_M68kAddress);
            REMOVE(&unit->mt_LRUNode);
            REMOVE(&unit->mt_HashNode);
            tlsf_free(jit_tlsf, unit);

            __m68k_state->JIT_UNIT_COUNT--;
            __m68k_state->JIT_CACHE_FREE = tlsf_get_free_size(jit_tlsf);

            unit = NULL;
        }
        else
        {
            /* Update EPOCH of the unit */
            extern uint32_t EPOCH;
            unit->mt_Epoch = EPOCH;

            /* Move the unit to the beginning of LRU list */
            REMOVE(&unit->mt_LRUNode);
            ADDHEAD(&LRU, &unit->mt_LRUNode);

            /* Move the unit to the beginning of bucket - need to check if really important */
            uint32_t hash = (unit->mt_M68kAddress >> EMU68_HASHSHIFT) & EMU68_HASHMASK;
            REMOVE(&unit->mt_HashNode);
            ADDHEAD(&ICache[hash], &unit->mt_HashNode);
        }
    }

    return unit;
}

/*
    Verify if the translated code has changed since the unit was created. In order
    to do this, only crc32 of the block is compared with the previousy calculated one.

    If th sums are not same, the block is removed form LRU cache and hashtable and memory
    is released.

    The function returns poitner to verified unit or NULL if the unit changed
*/
struct M68KTranslationUnit *M68K_VerifyUnitCRC32(struct M68KTranslationUnit *unit)
{
    if (unit)
    {
        uint32_t crc = (unit->mt_M68kAddress & 1) ? 0 : CalcCRC32((void *)(uintptr_t)unit->mt_M68kLow, (void*)(uintptr_t)unit->mt_M68kHigh);

        /* In case of FP or CRC mismatch, remove the unit and reclaim memory */
        if (crc != unit->mt_CRC32)
        {
            LRU_InvalidateByM68kAddress(unit->mt_M68kAddress);
            REMOVE(&unit->mt_LRUNode);
            REMOVE(&unit->mt_HashNode);
            tlsf_free(jit_tlsf, unit);

            __m68k_state->JIT_UNIT_COUNT--;
            __m68k_state->JIT_CACHE_FREE = tlsf_get_free_size(jit_tlsf);

            unit = NULL;
        }
    }

    return unit;
}

/*
    Get M68K code unit from the instruction cache. Return NULL if code was not found and needs to be
    translated first.

    If the code was found, update its position in the LRU cache.
*/
struct M68KTranslationUnit *M68K_GetTranslationUnit(uint16_t *m68kcodeptr)
{
    /* The identity translator is single-writer, like its register
     * allocator. Resolve local branches here before publishing a copy.
     * The MMU path still emits directly into its individual code slot. */
    static uint32_t stage[JIT_STAGE_WORDS] __attribute__((aligned(64)));
    uintptr_t line_length = M68K_Translate(m68kcodeptr, stage, stage + JIT_STAGE_WORDS);
    uintptr_t arm_insn_count = line_length / 4 - 1;
    const uint32_t initial_alloc = (sizeof(struct M68KTranslationUnit) + line_length + 63) & ~63u;
    struct M68KTranslationUnit *unit = NULL;
    uintptr_t hash = (uintptr_t)m68kcodeptr;
    uint16_t *orig_m68kcodeptr = m68kcodeptr;

#ifdef AGA_PISTORM
    /* every call here is a translation: count the sandbox's, and chip RAM
       code's (agastat jit_new, jit_new_chip) */
    { extern void aga_diag_jit_new(uint32_t m68k_addr); aga_diag_jit_new((uint32_t)(uintptr_t)m68kcodeptr); }
    /* Pi4000: code in the lowest chip RAM ($0400-$1FFF) is never right on an
       Amiga - something jumped into the weeds (AROS + Wanderer, v0.71). Say
       once where the 68k stood and what its stack held, for the log. */
    {
        static int told;
        uint32_t a = (uint32_t)(uintptr_t)m68kcodeptr;
        if (0 && a >= 0x400 && a < 0x2000 && told < 3) {   /* AROS runs boot code there - off */
            told++;
            struct M68KState *c = __m68k_state;
            kprintf("[PI4000] Code bei %08x - Sprung ins Leere?\n", a);
            kprintf("[PI4000]  SR %04x USP %08x ISP %08x MSP %08x\n", c->SR, c->USP.u32, c->ISP.u32, c->MSP.u32);
            kprintf("[PI4000]  D %08x %08x %08x %08x %08x %08x %08x %08x\n", c->D[0].u32, c->D[1].u32, c->D[2].u32,
                    c->D[3].u32, c->D[4].u32, c->D[5].u32, c->D[6].u32, c->D[7].u32);
            kprintf("[PI4000]  A %08x %08x %08x %08x %08x %08x %08x %08x\n", c->A[0].u32, c->A[1].u32, c->A[2].u32,
                    c->A[3].u32, c->A[4].u32, c->A[5].u32, c->A[6].u32, c->A[7].u32);
            uint32_t sp = c->A[7].u32;
            if ((sp >= 0x1000 && sp < 0x1fffe0) || (sp >= 0x48000000 && sp < 0x4fffffe0)) {
                kprintf("[PI4000]  Stapel");
                for (int i = 0; i < 8; i++) kprintf(" %08x", cache_read_32(DCACHE, sp + 4u * (uint32_t)i));
                kprintf("\n");
            }
        }
    }
#endif
    int debug = 0;

    if ((uint32_t)(uintptr_t)m68kcodeptr >= debug_range_min && (uint32_t)(uintptr_t)m68kcodeptr <= debug_range_max) {
        debug = globalDebug();
    }

    /* Get 16-bit has from the pointer to m68k code */
    hash = (hash >> EMU68_HASHSHIFT) & EMU68_HASHMASK;

    if (debug > 2)
        kprintf("[ICache] GetTranslationUnit(%08x)\n[ICache] Hash: 0x%04x\n", (void*)m68kcodeptr, (int)hash);

    /* Create translation unit of size which shall be sufficient */
    do {
        /* Allocate as much as you can */
        unit = tlsf_malloc_aligned(jit_tlsf, initial_alloc, 64);

        /* Update free coutner */
        __m68k_state->JIT_CACHE_FREE = tlsf_get_free_size(jit_tlsf);

        if (unit == NULL)
        {
            if (debug > 0)
            {
                kprintf("[ICache] Requested block was %d bytes long\n", initial_alloc);
                kprintf("[ICache] JIT cache free: %d kB, total: %d kB\n", __m68k_state->JIT_CACHE_FREE, __m68k_state->JIT_CACHE_TOTAL);
            }

            for (int i=0; i < 64; i++) {
                struct Node *n = REMTAIL(&LRU);

                if (n == NULL)
                    break;

                void *ptr = (char *)n - __builtin_offsetof(struct M68KTranslationUnit, mt_LRUNode);
                REMOVE((struct Node *)ptr);

                // Fush the unit from LRU cache in case it was there
                struct M68KTranslationUnit *u = ptr;
                LRU_InvalidateByM68kAddress(u->mt_M68kAddress);

                if (debug > 0)
                {    
                    kprintf("[ICache] Run out of cache. Removing least recently used cache line node @ %p\n", ptr);
                }
                tlsf_free(jit_tlsf, ptr);
                __m68k_state->JIT_UNIT_COUNT--;
            }
            __m68k_state->JIT_CACHE_FREE = tlsf_get_free_size(jit_tlsf);
            
            __asm__ volatile("mov "CTX_LAST_PC_ASM", %w0"::"r"(0xffffffff));
        }
    } while(unit == NULL);

    DuffCopy(unit->mt_ARMCode, stage, line_length / 4);

    /* Set-up entry point */
    unit->mt_ARMEntryPoint = &unit->mt_ARMCode[0];
    unit->mt_ARMEntryPoint = (void *)((uintptr_t)unit->mt_ARMEntryPoint | 0x0000001000000000ULL);

    /* The code is ready, so flush the caches*/
    arm_flush_dcache_for_jit((uintptr_t)&unit->mt_ARMCode[0], line_length);
    arm_flush_icache_for_jit((uintptr_t)unit->mt_ARMEntryPoint, line_length);

    /* Tell CPU we are going to execute the code soon, give it time to prefetch while CRC is still calculated */
    asm volatile ("prfm plil1keep, [%0]"::"r"(unit->mt_ARMEntryPoint));
    /* If more than 16 ARM instructions were generated, prefetch another line of cache */
    if (arm_insn_count > 16)
        asm volatile ("prfm plil1keep, [%0, #64]"::"r"(unit->mt_ARMEntryPoint));
    
    //m68k_low = (uint16_t *)(((uintptr_t)m68k_low) & ~7);
    //m68k_high = (uint16_t *)(((uintptr_t)m68k_high + 7) & ~7);

    extern uint32_t EPOCH;
    unit->mt_Epoch = EPOCH;
    unit->mt_M68kInsnCnt = insn_count;
    unit->mt_ARMInsnCnt = arm_insn_count;
    unit->mt_UseCount = 0;
    unit->mt_FetchCount = 0;
    unit->mt_M68kAddress = (uint32_t)(uintptr_t)orig_m68kcodeptr;
    unit->mt_M68kLow = (uint32_t)(uintptr_t)m68k_low;
    unit->mt_M68kHigh = (uint32_t)(uintptr_t)m68k_high;
    unit->mt_Fingerprint = jit_needs_fingerprint(unit->mt_M68kAddress, unit->mt_M68kHigh)
        ? cache_read_32(ICACHE, unit->mt_M68kAddress) ^ cache_read_32(ICACHE, unit->mt_M68kAddress + 4) : 0;
    unit->mt_CRC32 = (unit->mt_M68kAddress & 1) ? 0 : CalcCRC32(m68k_low, m68k_high);
    unit->mt_PrologueSize = prologue_size;
    unit->mt_EpilogueSize = epilogue_size;
    unit->mt_Conditionals = conditionals_count;

    /* Remember settings of JIT for this compiled fragment */
    unit->mt_JIT_CONTROL = __m68k_state->JIT_CONTROL;
    unit->mt_JIT_CONTROL2 = __m68k_state->JIT_CONTROL2;

    ADDHEAD(&LRU, &unit->mt_LRUNode);
    ADDHEAD(&ICache[hash], &unit->mt_HashNode);

    __m68k_state->JIT_UNIT_COUNT++;
    __m68k_state->JIT_CACHE_MISS++;

    if (debug) {
        kprintf("[ICache]   Block checksum: %08x, Fingerprint: %08x\n", unit->mt_CRC32, unit->mt_Fingerprint);
        kprintf("[ICache]   ARM code at %p\n", unit->mt_ARMEntryPoint);
    }

    if (debug)
    {
        kprintf("-- ARM Code dump --\n");
        for (uint32_t i=0; i < unit->mt_ARMInsnCnt; i++)
        {
            if ((i % 5) == 0)
                kprintf("   ");
            uint32_t insn = LE32(unit->mt_ARMCode[i]);
            kprintf(" %02x %02x %02x %02x", insn & 0xff, (insn >> 8) & 0xff, (insn >> 16) & 0xff, (insn >> 24) & 0xff);
            if ((i % 5) == 4)
                kprintf("\n");
        }
        if (unit->mt_ARMInsnCnt % 5 != 0)
            kprintf("\n");
        if (debug > 3)
        {
            kprintf("\n-- Local State --\n");
            for (unsigned i=0; i < insn_count; i++)
            {
                kprintf("    %p -> %08x", local_state[i].mls_M68kPtr, local_state[i].mls_ARMOffset);
                for (int r=0; r < 16; r++) {
                    if (local_state[i].mls_RegMap[r] != 0xff) {
                        kprintf(" %c%d=r%d%s", r < 8 ? 'D' : 'A', r % 8, local_state[i].mls_RegMap[r] & 15,
                        local_state[i].mls_RegMap[r] & 0x80 ? "!":"");
                    }
                }
                kprintf(" PC_Rel=%d\n", local_state[i].mls_PCRel);
            }
        }
    }

    return unit;
}

void M68K_InitializeCache()
{
    kprintf("[ICache] Initializing caches\n");

    kprintf("[ICache] Setting up LRU\n");
    NEWLIST(&LRU);

    kprintf("[ICache] Setting up ICache\n");

//    temporary_arm_code = tlsf_malloc(jit_tlsf, (JCCB_INSN_DEPTH_MASK + 1) * 16 * 64);
    /* M68K_StartEmu() calls this before it sets __m68k_state (and sets JIT_CACHE_FREE itself right after) */
    if (__m68k_state)
        __m68k_state->JIT_CACHE_FREE = tlsf_get_free_size(jit_tlsf);
//    kprintf("[ICache] Temporary code at %p\n", temporary_arm_code);
    local_state = tlsf_malloc(tlsf, sizeof(struct M68KLocalState)*(JCCB_INSN_DEPTH_MASK + 1)*2);
    kprintf("[ICache] ICache array at %p\n", ICache);

    for (int i=0; i < 65536; i++)
        NEWLIST(&ICache[i]);
}

void M68K_DumpStats()
{
    struct M68KTranslationUnit *unit = NULL;
    struct Node *n;
    unsigned cnt = 0;
    uintptr_t size = 0;
    unsigned m68k_count = 0;
    unsigned arm_count = 0;
    unsigned total_arm_count = 0;

    if (debug)
        kprintf("[ICache] Listing translation units:\n");

    ForeachNode(&LRU, n)
    {
        cnt++;
        unit = (void *)((char *)n - __builtin_offsetof(struct M68KTranslationUnit, mt_LRUNode));
        if (debug)
            kprintf("[ICache]   Unit %p, mt_UseCount=%lld, mt_FetchCount=%lld, M68K address %08x (range %08x-%08x)\n[ICache]      M68K insn count=%d, ARM insn count=%d\n", 
                (void*)unit, unit->mt_UseCount, unit->mt_FetchCount,
                unit->mt_M68kAddress, unit->mt_M68kLow, unit->mt_M68kHigh, 
                unit->mt_M68kInsnCnt, unit->mt_ARMInsnCnt);

        size = size + (uintptr_t)(&unit->mt_ARMCode[unit->mt_ARMInsnCnt]) - (uintptr_t)unit;
        m68k_count += unit->mt_M68kInsnCnt;
        total_arm_count += unit->mt_ARMInsnCnt;
        arm_count += unit->mt_ARMInsnCnt - (unit->mt_PrologueSize + unit->mt_EpilogueSize);
    }
    kprintf("[ICache] In total %d units (%d bytes) in cache\n", cnt, size);

    uint32_t mean = 100 * (arm_count);
    mean = mean / m68k_count;
    uint32_t mean_n = mean / 100;
    uint32_t mean_f = mean % 100;
    kprintf("[ICache] Mean ARM instructions per m68k instruction: %d.%02d\n", mean_n, mean_f);

    mean = 100 * (total_arm_count);
    mean = mean / m68k_count;
    mean_n = mean / 100;
    mean_f = mean % 100;
    kprintf("[ICache] Mean total ARM instructions per m68k instruction: %d.%02d\n", mean_n, mean_f);
}

void EMIT_InjectPrintContext(struct TranslatorContext *ctx)
{
    extern void M68K_PrintContext(void*);

    union {
        uint64_t u64;
        uint16_t u16[4];
    } u;

    u.u64 = (uintptr_t)M68K_PrintContext;

    EMIT(ctx, 
        stp64_preindex(31, 0, 1, -80),
        stp64(31, 2, 3, 16),
        stp64(31, 4, 5, 32),
        stp64(31, 6, 7, 48),
        str64_offset(31, 30, 64),

        mov_simd_to_reg(0, CTX_POINTER),

        mov64_immed_u16(1, u.u16[3], 0),
        movk64_immed_u16(1, u.u16[2], 1),
        movk64_immed_u16(1, u.u16[1], 2),
        movk64_immed_u16(1, u.u16[0], 3),

        blr(1),

        ldp64(31, 2, 3, 16),
        ldp64(31, 4, 5, 32),
        ldp64(31, 6, 7, 48),
        ldr64_offset(31, 30, 64),
        ldp64_postindex(31, 0, 1, 80)
    );
}

static void put_to_stream(void *d, char c)
{
    char **pptr = (char**)d;
    char *ptr = *pptr;

    *ptr++ = c;

    *pptr = ptr;
}

void EMIT_InjectDebugStringV(struct TranslatorContext *ctx, const char * restrict format, va_list args)
{
    void *tmp;
    uint32_t *tmpptr;

    union {
        uint64_t u64;
        uint16_t u16[4];
    } u;

    u.u64 = (uintptr_t)kprintf;

    EMIT(ctx, stp64_preindex(31, 0, 1, -256));
    for (int i=2; i < 30; i += 2)
        EMIT(ctx, stp64(31, i, i+1, i*8));
    EMIT(ctx, str64_offset(31, 30, 240));

    tmpptr = ctx->tc_CodePtr;
    
    EMIT(ctx, 
        adr(0, 48),

        mov64_immed_u16(1, u.u16[3], 0),
        movk64_immed_u16(1, u.u16[2], 1),
        movk64_immed_u16(1, u.u16[1], 2),
        movk64_immed_u16(1, u.u16[0], 3),

        blr(1)
    );

    for (int i=2; i < 30; i += 2)
        EMIT(ctx, ldp64(31, i, i+1, i*8));
    
    EMIT(ctx, 
        ldr64_offset(31, 30, 240),
        ldp64_postindex(31, 0, 1, 256)
    );

    EMIT(ctx, b(0));
    tmp = ctx->tc_CodePtr;

    *tmpptr = adr(0, (uintptr_t)ctx->tc_CodePtr - (uintptr_t)tmpptr);

    vkprintf_pc(put_to_stream, &tmp, format, args);

    *(char*)tmp = 0;

    tmp = (void*)(((uintptr_t)tmp + 4) & ~3);

    ctx->tc_CodePtr[-1] = b(1 + ((uintptr_t)tmp - (uintptr_t)ctx->tc_CodePtr) / 4);
    
    ctx->tc_CodePtr = (uint32_t *)tmp;
}

void EMIT_InjectDebugString(struct TranslatorContext *ctx, const char * restrict format, ...)
{
    va_list v;
    va_start(v, format);
    EMIT_InjectDebugStringV(ctx, format, v);
    va_end(v);
}

#ifdef CM5_MMU_KERNEL
#include "m060_emit.h"
unsigned m060_compile(uint32_t pc, uint32_t *code, unsigned capacity, bool *resident)
{
    unsigned words = M68K_Translate((void *)(uintptr_t)pc, code, code + capacity)/4;
    unsigned routed = m060_route(code, words, capacity, (uintptr_t)m060_gateway);
    *resident = routed && routed == words; /* no checkpoint-dependent stub */
    return routed;
}
#endif
