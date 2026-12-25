/* SPDX-License-Identifier: MPL-2.0
 * Host ABI: x0 and x1 point to fully validated memory. Each leaf returns
 * the final big-endian guest value in w0. No absolute guest mapping or
 * host register survives a call. The store is always the final operation. */
typedef uint32_t (*memory_fn)(const uint8_t *,uint8_t *);
static memory_fn memory_code[9];

static void build_memory_code(void)
{
    uint32_t *base=host_allocate(4096);
    if(base==MAP_FAILED) stop("memory JIT allocation");
    host_writable(base,4096);
    uint32_t *out=base;
    for(unsigned inc=0;inc<=8;inc++) {
        memory_code[inc]=(memory_fn)out;
        *out++=ldr_offset(0,2,0);
        *out++=rev(0,2);
        if(inc) {
            *out++=add_immed(0,0,inc);
            *out++=rev(2,0);
        }
        *out++=str_offset(1,2,0);
        *out++=bx_lr();
    }
    host_executable(base,4096,out-base,0);
}

/* MOVE.L (As)[+],Dn / optional ADDQ.L #k,Dn / MOVE.L Dn,(Ad)[+].
 * Both address updates are staged. Decline before even the first read
 * if an I/O address, code boundary or scheduling deadline intervenes. */
static unsigned memory_block(unsigned op,const uint8_t *code,unsigned left)
{
    if(left<2 || (cpu.PC&4095)>4092) return 0;
    unsigned d=(op>>9)&7,store=load_data(code+2,2),inc=0;
    unsigned count=2;
    if((store&0xf1ff)==(0x5080|d)) {
        if(left<3 || (cpu.PC&4095)>4090) return 0;
        inc=(store>>9)&7;
        if(!inc) inc=8;
        store=load_data(code+4,2);
        count=3;
        /* Two adjacent increments in the shared mixed benchmark.
         * The final MOVE preserves X from only the last increment. */
        if(inc==1 && store==(0x5280|d)) {
            if(left<4 || (cpu.PC&4095)>4088) return 0;
            store=load_data(code+6,2);
            inc=2;
            count=4;
        }
    }
    if((store&0xf1bf)!=(0x2080|d)) return 0;
    unsigned from=op&7,to=(store>>9)&7;
    uint32_t src=cpu.A[from].u32,dst=cpu.A[to].u32;
    if((op&8) && from==to) dst+=4;
    if((src|dst)&3) return 0;
    const uint8_t *a=resident_bytes(src,4,false);
    uint8_t *b=resident_bytes(dst,4,true);
    if(!a || !b) return 0;
    if(!memory_code[0]) build_memory_code();
    uint32_t value=memory_code[inc](a,b);
    cpu.D[d].u32=value;
    if(op&8) cpu.A[from].u32=src+4;
    if(store&64) cpu.A[to].u32=dst+4;
    if(inc) cpu.SR=(cpu.SR&~SR_X)|(value<(count==4 ? 1 : inc) ? SR_X : 0);
    cpu.SR=(cpu.SR&~15u)|(!value ? SR_Z : value>>31 ? SR_N : 0);
    cpu.PC+=count*2;
    profile.loads++;
    profile.stores++;
    profile.memory_blocks++;
    profile.native_ops+=count;
    return count;
}
