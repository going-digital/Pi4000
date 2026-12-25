/* SPDX-License-Identifier: MPL-2.0 */
static bool data_alu(unsigned op,uint32_t *next)
{
    unsigned line=op>>12, ea=op&63, width=(op>>6)&3, dn=(op>>9)&7;
    bool reverse=op&256;
    bool immediate=(op&0xff38)==0x0c00 || (op&0xff38)==0x0600 ||
                   (op&0xff38)==0x0400;
    if(immediate) {
        line=(op&0xff00)==0x0c00 ? 11 : (op&0xff00)==0x0600 ? 13 : 9;
        dn=ea;
    }
    if(width==3 || (line!=8 && line!=9 && line!=11 && line!=12 && line!=13))
        return false;
    /* Reverse forms overlap ABCD, EXG, ADDX, SUBX and CMPM. */
    if(ea<16 && (ea>=8 || (reverse && line!=11))) return false;
    if(ea>59 || (reverse && ea>57)) return false;
    unsigned size=1u<<width;
    uint32_t mask=~0u>>(32-8*size), sign=1u<<(8*size-1);
    uint32_t src=cpu.D[dn].u32&mask,dst,addr;
    struct address_update update={0};
    uint8_t *p=NULL;
    if(immediate) {
        if(!extension(next,size==4 ? 4 : 2,&dst)) return false;
        dst&=mask;
    } else if(ea<8) dst=cpu.D[ea].u32&mask;
    else {
        if(!effective(ea,size,next,&addr,&update) || (addr&(size-1))) return false;
        p=resident_bytes(addr,size,reverse);
        /* Kickstart scans the unused expansion ROM window. Preserve
         * the bus handler's value and accounting for each read. */
        uint8_t bytes[4];
        if(!p) {
            if(reverse || addr<0xf00000 || addr>ROM-size ||
               !transfer(NULL,addr,bytes,size,false)) return false;
            p=bytes;
        }
        dst=load_data(p,size);
        profile.loads++;
    }
    if(!reverse) {
        uint32_t tmp=src;
        src=dst;
        dst=tmp;
    }
    bool compare=line==11 && !reverse;
    unsigned clear=15, flags=0;
    uint32_t result;
    if(line==13 || line==9 || compare) {
        bool add=line==13;
        result=(add ? dst+src : dst-src)&mask;
        if(!compare) clear|=SR_X;
        if(add ? result<dst : dst<src) flags|=compare ? SR_C : SR_C|SR_X;
        if((add ? ~(dst^src) : dst^src)&(result^dst)&sign) flags|=SR_V;
    } else result=line==8 ? dst|src : line==12 ? dst&src : dst^src;
    if(!compare) {
        if(reverse && p) {
            store_data(p,size,result);
            profile.stores++;
        } else {
            uint32_t *d=&cpu.D[reverse ? ea : dn].u32;
            *d=(*d&~mask)|result;
        }
    }
    if(update.reg) *update.reg=update.value;
    cpu.SR=(cpu.SR&~clear)|flags|(!result ? SR_Z : result&sign ? SR_N : 0);
    profile.alu_ops++;
    return true;
}

static uint32_t *integer_reg(unsigned i)
{
    return i<8 ? &cpu.D[i].u32 : &cpu.A[i-8].u32;
}

/* One validation for the entire MOVEM span. No partial commits on
 * rejected ranges. Predecrement uses the reversed register mask. */
static bool move_multiple(unsigned op,uint32_t *next)
{
    bool load=op&1024;
    unsigned ea=op&63, mode=ea>>3, base=ea&7, size=op&64 ? 4 : 2;
    if(mode<2 || (load ? mode==4 || ea>59 : mode==3 || ea>57)) return false;
    uint32_t mask,addr;
    if(!extension(next,2,&mask) || !mask) return false;
    unsigned bytes=__builtin_popcount(mask)*size;
    if(mode==4) {
        if(mask&(1u<<(7-base))) return false;
        addr=cpu.A[base].u32-bytes;
    } else {
        struct address_update unused={0};
        if(!effective(ea,size,next,&addr,&unused)) return false;
    }
    if(addr&(size-1)) return false;
    uint8_t *p=resident_bytes(addr,bytes,!load);
    if(!p) return false;
    if(mode==4) p+=bytes;
    while(mask) {
        unsigned i=__builtin_ctz(mask);
        mask&=mask-1;
        if(mode==4) {
            p-=size;
            store_data(p,size,*integer_reg(15-i));
        } else {
            if(load) {
                uint32_t v=load_data(p,size);
                *integer_reg(i)=size==2 ? (uint32_t)(int32_t)(int16_t)v : v;
            } else store_data(p,size,*integer_reg(i));
            p+=size;
        }
    }
    if(mode==3 || mode==4) cpu.A[base].u32=mode==3 ? addr+bytes : addr;
    if(load) profile.loads+=bytes/size;
    else profile.stores+=bytes/size;
    profile.movem_ops++;
    return true;
}
