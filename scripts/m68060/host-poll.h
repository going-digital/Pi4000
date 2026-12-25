/* SPDX-License-Identifier: MPL-2.0 */
/* Operands here are already sized. CMP preserves X. */
static inline void host_compare(uint32_t dst,uint32_t src,uint32_t sign)
{
    uint32_t v=dst-src;
    cpu.SR=(cpu.SR&~15u)|(dst==src ? SR_Z : 0)|(dst<src ? SR_C : 0)|
        ((v&sign) ? SR_N : 0)|(((dst^src)&(dst^v)&sign) ? SR_V : 0);
}

/* No register changes until every extension and data access is safe.
 * Return the number retired, including any taken beam waits. */
static unsigned absolute_op(unsigned op,const uint8_t *code,unsigned left)
{
    unsigned pc=cpu.PC,n=op==0x0c39 || op==0x0839 ? 8 : 6;
    if((pc&4095)+n>4096) return 0;
    uint32_t addr=load_data(code+n-4,4);
    unsigned count=1;
    if(n==8) {
        unsigned imm=load_data(code+2,2);
        if(imm>255) return 0;
        uint8_t byte;
        bool beam=addr==0xdff006;
        const uint8_t *p=resident_bytes(addr,1,false);
        if(p) byte=*p;
        else if(beam || (addr==0xbfe001 && !overlay)) {
            if(!transfer(NULL,addr,&byte,1,false)) return 0;
            if(beam) profile.beam_reads++;
            else profile.button_reads++;
        } else return 0;
        if(op==0x0c39) host_compare(byte,imm,128);
        else cpu.SR=(cpu.SR&~SR_Z)|((byte&(1u<<(imm&7))) ? 0 : SR_Z);
        profile.loads++;
        /* VHPOSR is read-only. The beam cannot move inside one
         * persistent() grant. Never carry a value across that grant. */
        if(beam && left>=2 && (pc&4095)<=4086 &&
           (code[8]==0x66 || code[8]==0x67) && code[9]==0xf6 &&
           m060_branch_taken(code[8]&15,cpu.SR)) {
            count=left;
            unsigned extra=(left-1)/2;
            profile.beam_folded+=extra;
            io+=extra;
            profile.loads+=extra;
            profile.branches+=left/2;
            n=(left&1) ? 8 : 0;
        }
    } else {
        unsigned size=op==0x4239 ? 1 : 2;
        uint8_t *p=resident_bytes(addr,size,true);
        if(!p || (addr&(size-1))) return 0;
        store_data(p,size,0);
        cpu.SR=(cpu.SR&~15u)|SR_Z;
        profile.stores++;
    }
    cpu.PC=pc+n;
    return count;
}

static bool address_op(unsigned op,uint32_t *next)
{
    unsigned d=(op>>9)&7,line=op>>12,ea=op&63;
    uint32_t src;
    if((op&0xf0f8)==0x5088) {
        cpu.A[op&7].u32+=(op&256 ? -1u : 1u)*(d ? d : 8);
    } else if((op&0xf1f8)==0xc188) {
        src=cpu.A[op&7].u32;
        cpu.A[op&7].u32=cpu.D[d].u32;
        cpu.D[d].u32=src;
    } else if((line==9 || line==11 || line==13) && (op&0x1c0)==0x1c0) {
        if(ea<16) src=*integer_reg(ea);
        else if(ea==57 || ea==60) {
            if(!extension(next,4,&src)) return false;
            if(ea==57) {
                const uint8_t *p=resident_bytes(src,4,false);
                if(!p || (src&3)) return false;
                src=load_data(p,4);
                profile.loads++;
            }
        } else return false;
        uint32_t *a=&cpu.A[d].u32;
        if(line==11) host_compare(*a,src,0x80000000u);
        else *a+=line==13 ? src : -src;
    } else return false;
    profile.address_ops++;
    return true;
}
