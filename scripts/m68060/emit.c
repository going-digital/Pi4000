/* SPDX-License-Identifier: MPL-2.0
 * Emit native assembly for a small, controlled subset of the JIT. */
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include "M68k.h"
#undef REG_PC
#define REG_PC 12 /* x18 belongs to the platform on Darwin */
#include "M68k_LINE4.c"
#ifdef CM5_68060
#include "m68060_fp.h"
#endif

/* No MMU, interrupt dispatch or guest OS on the host. Record the exception
 * in w13 instead of entering a guest handler. Only D0 is mapped here. */
uint32_t insn_count, debug_range_min, debug_range_max;
int disasm, debug;
static uint16_t extension;
static int fail_alloc;
void kprintf(const char *fmt, ...) { abort(); }
uint16_t cache_read_16(enum CacheType type, uint32_t address) { return extension; }
uint8_t M68K_GetSRMask(uint16_t *pc) { return 0; }
void EMIT_FlushPC(struct TranslatorContext *ctx) {}
void EMIT_AdvancePC(struct TranslatorContext *ctx, uint8_t n) {}
int M68K_GetINSNLength(uint16_t *pc) { return 2; }
void EMIT_Exception(struct TranslatorContext *ctx, uint16_t vec, unsigned fmt, ...)
{
    RA_ModifyCC(ctx);
    EMIT(ctx, mov_immed_u16(13, (fmt << 12) | vec, 0));
}
void EMIT_LocalExit(struct TranslatorContext *ctx, uint32_t fix) { EMIT(ctx, bx_lr()); }

#ifdef CM5_68060
void EMIT_PendingFP(struct TranslatorContext *ctx, uint8_t reg, uint8_t ea)
{
    EMIT(ctx, mov_reg(13, reg));
}
void EMIT_FPTrap(struct TranslatorContext *ctx, uint16_t opcode, uint8_t format)
{
    EMIT(ctx, add_immed(REG_PC, REG_PC, (opcode & 0xff80) == 0xf300 ? 2 : 4));
    EMIT_Exception(ctx, VECTOR_LINE_F, format);
}
#endif

static void emit(const char *name, unsigned op, unsigned ext, unsigned count)
{
    uint32_t code[1024];
    uint16_t stream[128] = {0};
    struct TranslatorContext c = {.tc_CodeStart=code, .tc_CodePtr=code,
        .tc_CodeEnd=code+1024, .tc_M68kCodePtr=stream+1};
#ifdef CM5_68060
    struct List exits;
    NEWLIST(&exits);
    c.tc_Exits = &exits;
#endif
    extension = ext;
    for (unsigned i=0; i<count; ++i) {
        if (op == 0x4840) {
            EMIT_SWAP(&c, op);
#ifdef CM5_68060
        } else if (op == 0xf310) {
            /* Exercise the FSAVE privilege and DFP checks without a guest stack. */
            EMIT_CheckDFP(&c, op);
#endif
        } else if (op == 0xf200) {
#ifdef CM5_68060
            EMIT_CheckDFP(&c, op);
#endif
            EMIT(&c, faddd(8, 8, 9));
        } else {
            EMIT_MOVEC(&c, op);
            assert(c.tc_CodePtr[-1] == 0xffffffff);
            --c.tc_CodePtr;
        }
    }
    RA_FlushCC(&c);
    RA_FlushCTX(&c);
    EMIT(&c, bx_lr());
#ifdef CM5_68060
    unsigned queued = 0;
    struct ExitBlock *eb;
    while ((eb = (struct ExitBlock *)REMHEAD(&exits))) {
        ++queued;
        assert(eb->eb_Type == MARKER_EXIT_BLOCK);
        assert(eb->eb_FixupType == (op == 0xf310 ? FIXUP_BCC : FIXUP_FP_RESUME));
        uint32_t *branch = eb->eb_FixupLocation;
        *branch = I32(I32(*branch) | ((c.tc_CodePtr - branch) << 5));
        for (unsigned j = 0; j < eb->eb_InstructionCount; ++j)
            EMIT(&c, eb->eb_ARMCode[j]);
        if (eb->eb_FixupType == FIXUP_FP_RESUME)
            c.tc_CodePtr[-1] = b(((branch + 1) - (c.tc_CodePtr - 1)) & 0x3ffffff);
        free(eb);
    }
    assert(queued == ((op == 0xf200 || op == 0xf310) && !fail_alloc));
#endif
    printf(".p2align 5\n.globl _%s\n_%s:\n", name, name);
    for (uint32_t *p=code; p<c.tc_CodePtr; ++p)
        printf(" .long 0x%08x\n", *p);
}

int main(void)
{
    emit("swap16", 0x4840, 0, 16);
    emit("fp16", 0xf200, 0, 16);
    emit("fp1", 0xf200, 0, 1);
    emit("read_pcr", 0x4e7a, 0x808, 1);
    emit("write_pcr", 0x4e7b, 0x808, 1);
    emit("read_bus", 0x4e7a, 0x008, 1);
    emit("write_bus", 0x4e7b, 0x008, 1);
    emit("read_isp", 0x4e7a, 0x804, 1);
    emit("write_msp", 0x4e7b, 0x803, 1);
    emit("read_mmusr", 0x4e7a, 0x805, 1);
#ifdef CM5_68060
    emit("save_guard", 0xf310, 0, 1);
    fail_alloc = 1;
    emit("fp_inline", 0xf200, 0, 1);
#endif
}

void *tlsf;
void *tlsf_malloc(void *pool, uintptr_t bytes) { return fail_alloc ? NULL : malloc(bytes); }

/* Link-only dependencies of the unused CACR cache purge path. */
struct List LRU;
struct M68KState *__m68k_state;
uint8_t host_flags;
void *jit_tlsf;
void LRU_InvalidateAll(void) { abort(); }
void tlsf_free(void *a, void *b) { abort(); }
uintptr_t tlsf_get_free_size(void *a) { abort(); }
uint32_t number_to_mask(uint32_t n) { abort(); }
