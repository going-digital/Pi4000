/* SPDX-License-Identifier: MPL-2.0 */
#include "M68k.h"
#include <stdio.h>
#include <stdbool.h>
#include <assert.h>
static uint16_t stream[16];
static uint16_t read_word(uint32_t address)
{
    uint32_t offset=address-(uint32_t)(uintptr_t)stream;
    assert(offset<sizeof stream && !(offset&1));
    return stream[offset/2];
}
#define cache_read_16(type,address) read_word(address)
#include "decode.inc"
int main(void)
{
    /* Sweep every extension, including reserved combinations, for
     * fetch length. Trap assertions only apply to defined classes. */
    for (unsigned ext=0;ext<65536;ext++) {
        stream[1]=ext;
        const uint16_t fixed[]={0x4e7a,0x4e7b,0x4c00,0x4c40,0xf200,0xf210};
        for (unsigned i=0;i<sizeof fixed/sizeof *fixed;i++) {
            stream[0]=fixed[i];
            assert(M68K_GetINSNLength(stream)==2);
        }
        if ((ext&0xfc00)==0x6c00 || (ext&0xfc00)==0x7c00) {
            assert(m060_fp_decode(0xf210,ext)==FP_PACKED);
            assert(m060_fp_bytes(0xf210,ext)==12);
        }
        if ((ext&0xf800)==0x4800)
            assert(m060_fp_decode(0xf23c,ext)==FP_BAD_EA);
        if ((ext&0xfc00)==0x5c00)
            assert(m060_fp_decode(0xf200,ext)==FP_UNIMPLEMENTED);
    }
    unsigned patterns[]={0,0x0133,0x0122,0x8000,0xffff};
    for (unsigned i=0;i<5;i++) {
        for (unsigned k=1;k<16;k++) stream[k]=patterns[i];
        for (unsigned op=0;op<65536;op++) {
            stream[0]=op;
            int count=M68K_GetINSNLength(stream);
            assert(count>=0 && count<=16);
            if ((op & 0xff00)==0xf400) assert(count==1);
            unsigned ea=op%64;
            bool isp=(op/4096==0 && ((op/256)%2 && ea/8==1)) ||
                op==0xcfc || op==0xefc ||
                ((op/64==3 || op/64==11 || op/64==19) &&
                 (ea/8==2 || (ea>=40 && ea<=59)));
            assert(!!m060_removed0(op)==isp);
            if (isp) assert(count>=2);
            if (op>=0x4c00 && op<0x4c80)
                assert(!!m060_muldiv(op)==(ea<8 || (ea>=16 && ea<=60)));
            if (op>=0x1000 && op<0x4000 && m060_bad_move(op)) assert(count==1);
            if ((op&0xfff8)==0xf620) assert(count==2);
            if ((op&0xffe0)==0xf500 || m060_plpa(op)) assert(count==1);
            putchar(count);
        }
    }
}
