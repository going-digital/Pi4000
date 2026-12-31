/* SPDX-License-Identifier: MPL-2.0 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "DuffCopy.h"
#include "jit_limits.h"

struct M68KTranslationUnit {
    uint32_t mt_JIT_CONTROL, mt_JIT_CONTROL2, mt_M68kAddress, mt_M68kLow, mt_M68kHigh;
    uint32_t mt_Fingerprint, mt_CRC32, mt_Epoch;
};
static struct { unsigned JIT_CONTROL, JIT_CONTROL2, JIT_UNIT_COUNT, JIT_CACHE_FREE; } cpu;
#define __m68k_state (&cpu)
#define REMOVE(n) ((void)0)
#define ADDHEAD(h,n) ((void)(h))
#define EMU68_HASHSHIFT 1
#define EMU68_HASHMASK 7
static unsigned LRU, ICache[8], invalid, freed, reads, hashes;
uint32_t EPOCH=7;
#define ICACHE 0
#define jit_tlsf NULL
#define tlsf_get_free_size(p) 100
static uint32_t cache_read_32(unsigned type,unsigned address)
{
    assert(!type && (address==0x1000 || address==0x1004));
    reads++;
    return address;
}
static uint32_t CalcCRC32(void *low,void *high)
{
    assert((uintptr_t)low==0xff0 && (uintptr_t)high>=0x1000);
    hashes++;
    return 99;
}
static void LRU_InvalidateByM68kAddress(uint32_t pc)
{
    assert(pc==0x1000 && !freed);
    invalid++;
}
static void tlsf_free(void *pool,void *unit)
{
    assert(!pool && unit && invalid==1);
    freed++;
}
#include "verify.inc"

int main(void)
{
    uint32_t src[257], dst[258];
    for(unsigned i=0;i<257;i++) src[i]=i;
    for(unsigned n=0;n<=257;n++) {
        dst[n]=0xdeadbeef;
        DuffCopy(dst,src,n);
        for(unsigned i=0;i<n;i++) assert(dst[i]==i);
        assert(dst[n]==0xdeadbeef);
    }
    for(unsigned e=0;e<=JIT_STAGE_WORDS;e++) {
        assert(!jit_can_continue(e,e));
        assert(!jit_can_continue(e+JIT_TAIL_WORDS,e));
        assert(jit_can_continue(e+JIT_TAIL_WORDS+1,e));
    }
    assert(!jit_needs_fingerprint(0xfffffffe,4));
    for(unsigned i=0;i<7;i++) {
        struct M68KTranslationUnit unit={.mt_M68kAddress=0x1000,.mt_M68kLow=0xff0,
            .mt_M68kHigh=0x1010,.mt_CRC32=99,.mt_Fingerprint=4};
        cpu.JIT_UNIT_COUNT=1;
        reads=hashes=invalid=freed=0;
        if(i==0) unit.mt_JIT_CONTROL2++;
        if(i==1) unit.mt_Fingerprint++;
        if(i==2 || i==3) unit.mt_CRC32++;
        if(i==4) unit.mt_M68kHigh=0x1008;
        if(i>=5) { unit.mt_M68kAddress++; unit.mt_CRC32=0; }
        struct M68KTranslationUnit *got=(i==3 || i==6)
            ? M68K_VerifyUnitCRC32(&unit) : M68K_VerifyUnit(&unit);
        assert(freed==(i<4) && invalid==freed && cpu.JIT_UNIT_COUNT==1-freed);
        assert(got==(i<4 ? NULL : &unit));
        assert(reads==((i==1 || i==2) ? 2 : 0));
        assert(hashes==(i>=2 && i<=4));
    }
    puts("JIT capacity, deferred exits, copy bounds and invalidation passed");
}
