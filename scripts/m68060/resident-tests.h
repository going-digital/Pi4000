/* SPDX-License-Identifier: MPL-2.0 */
#ifdef CM5_060_HYBRID
/* Compare each eligible instruction with the independent checked path,
 * including condition codes, pre/post updates and big-endian memory. */
static void resident_tests(void)
{
    enum { pc=0x10000, data=0x20100 };
    unsigned checked=0;
    for(unsigned op=0;op<65536;op++) {
        bool plain_op=m060_plain(op,false);
        if(!plain_op && !m060_memory_move(op) && !m060_short_branch(op)) continue;
        put_word(pc,op);
        put_word(pc+2,plain_op ? 0xd081 : 4);
        put_word(pc+4,plain_op ? 0xb082 : 0x4e71);
        put_word(pc+6,0x4e71);
        for(unsigned n=1;n<=(plain_op?3:1);n+=2) {
            put_word(pc+2,n==3 ? 0xd081 : plain_op ? 0x4e71 : 4);
            struct M68KState start={.PC=pc,.PCR=M060_PCR_RESET,.SR=0x2700|(op&31)};
            for(unsigned i=0;i<8;i++) {
                start.D[i].u32=(0x81234007u*op)^(0x9abcdef0u*i);
                start.A[i].u32=data;
            }
            start.ISP.u32=data;
            uint8_t before[16],after[16];
            for(unsigned i=0;i<16;i++) before[i]=(op*37+i*67)&255;
            cpu=start;
            __builtin_memcpy(ram+data-8,before,16);
            assert(persistent(n)==n);
            struct M68KState actual=cpu;
            __builtin_memcpy(after,ram+data-8,16);
            __builtin_memcpy(ram+data-8,before,16);
            cpu=start;
            cycles=0;
            for(unsigned i=0;i<n;i++) step();
            if(cpu.PC!=actual.PC || cpu.SR!=actual.SR ||
               __builtin_memcmp(cpu.D,actual.D,sizeof cpu.D) ||
               __builtin_memcmp(cpu.A,actual.A,sizeof cpu.A) ||
               __builtin_memcmp(after,ram+data-8,16)) {
                fprintf(stderr,"resident mismatch op=%04x n=%u sr=%04x/%04x pc=%08x/%08x\n",
                        op,n,actual.SR,cpu.SR,actual.PC,cpu.PC);
                abort();
            }
            checked++;
        }
    }
    /* Rewrite a hot target, exhaust the code arena, then return to it. */
    put_word(pc,0x7001); put_word(pc+2,0x4e71);
    cpu.PC=pc;
    assert(persistent(1)==1 && cpu.D[0].u32==1);
    cursor=SLOTS*WORDS;
    put_word(pc,0x7002);
    cpu.PC=pc;
    assert(persistent(1)==1 && cpu.D[0].u32==2 && wraps);
    put_word(pc,0x2080);
    cpu.PC=pc;
    cpu.A[0].u32=0xdff000;
    assert(!persistent(1) && cpu.PC==pc);
    cpu.A[0].u32=RAM-2;
    assert(!persistent(1) && cpu.PC==pc);
    printf("Hybrid resident differential passed %u cases\n",checked);
}
#endif
