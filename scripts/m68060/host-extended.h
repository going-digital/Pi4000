/* SPDX-License-Identifier: MPL-2.0 */
#include "m060_precision.h"

/* Non-signalling FBcc. Leave BSUN, reserved encodings, odd destinations
 * and pending or disabled FP state to the checked decoder. */
static bool floating_branch(unsigned op,uint32_t next,uint32_t disp)
{
    if((op&0x30) || !cpu.FPActive || cpu.FPFrame!=0x6000 ||
       (cpu.PCR&(1u<<M060_DFP_BIT))) return false;
    bool nan=cpu.FPSR&FPSR_NAN,z=cpu.FPSR&FPSR_Z,n=cpu.FPSR&FPSR_N;
    bool tests[]={false,z,!nan&&!z&&!n,z||(!nan&&!n),!nan&&n&&!z,
                  z||(!nan&&n),!nan&&!z,!nan,nan,nan||z,nan||(!n&&!z),
                  nan||z||!n,nan||(n&&!z),nan||n||z,!z,true};
    bool take=tests[op&15];
    if(take && (disp&1)) return false;
    cpu.PC=take ? cpu.PC+2+disp : next;
    profile.branches++;
    return true;
}

static bool floating_op(unsigned op,uint32_t next)
{
    uint32_t ext;
    bool branch=(op&0xff80)==0xf280;
    if(fp_checked_only || (!branch && op!=0xf200) ||
       !extension(&next,branch && (op&64) ? 4 : 2,&ext)) return false;
    unsigned i=fp_bucket(op,ext);
    uint64_t start=fp_clock(1,i);
    bool ok=branch ? floating_branch(op,next,(op&64) ? ext : (uint32_t)(int16_t)ext)
                   : m060_resident_fp(&cpu,ext);
    if(ok) fp_charge(1,i,start);
    return ok;
}

/* TST, BTST, BCHG, BCLR and BSET. All memory bit operations are byte
 * sized. The source bit number is read before any destination update. */
static bool resident_test_bits(unsigned op,uint32_t next)
{
    unsigned ea=op&63,kind=(op>>6)&3;
    bool tst=(op&0xff00)==0x4a00;
    if((tst && kind==3) || (ea>=8 && ea<16) || ea>57) return false;
    unsigned size=tst ? 1u<<kind : ea<8 ? 4 : 1;
    uint32_t bit=0,addr;
    if(!tst) {
        if(op&256) bit=cpu.D[(op>>9)&7].u32;
        else if(!extension(&next,2,&bit) || bit>255) return false;
        bit=1u<<(bit&(size*8-1));
    }
    uint32_t value;
    struct address_update update={0};
    uint8_t *p=NULL;
    if(ea<8) value=cpu.D[ea].u32&(~0u>>(32-size*8));
    else {
        if(!effective(ea,size,&next,&addr,&update) || (addr&(size-1))) return false;
        p=resident_bytes(addr,size,!tst && kind);
        if(!p) return false;
        value=load_data(p,size);
        profile.loads++;
    }
    if(tst) cpu.SR=(cpu.SR&~15u)|(!value ? SR_Z : value>>(size*8-1) ? SR_N : 0);
    else {
        cpu.SR=(cpu.SR&~SR_Z)|((value&bit) ? 0 : SR_Z);
        if(kind) {
            value=kind==1 ? value^bit : kind==2 ? value&~bit : value|bit;
            if(p) { *p=value; profile.stores++; }
            else cpu.D[ea].u32=value;
        }
    }
    if(update.reg) *update.reg=update.value;
    cpu.PC=next;
    return true;
}
