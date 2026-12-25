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
        bool required=plain_op || m060_memory_move(op) || m060_short_branch(op);
        if(!required && !((op>>12)>=1 && (op>>12)<=3) && (op>>8)!=0x61 &&
           (op&0xf0f8)!=0x50c8 && (op&0xffc0)!=0x4e80 && op!=0x4e75) continue;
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
            if(!required) start.D[0].u32=0;
            start.ISP.u32=data;
            uint8_t before[16],after[16];
            for(unsigned i=0;i<16;i++) before[i]=(op*37+i*67)&255;
            cpu=start;
            __builtin_memcpy(ram+data-8,before,16);
            if(!persistent(n)) {
                assert(!required && cpu.PC==pc && cpu.SR==start.SR);
                continue;
            }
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
    /* Prime a target, validate flags through a taken edge, reject stale
     * code and never run the destination across the instruction deadline. */
    put_word(pc,0x7001); put_word(pc+2,0x6604); put_word(pc+4,0x4e71);
    put_word(pc+8,0x5280); put_word(pc+10,0x4e71);
    cpu.PC=pc+8;
    assert(persistent(1)==1);
    cpu.PC=pc;
    assert(persistent(3)==3 && cpu.PC==pc+10 && cpu.D[0].u32==2 && profile.chained);
    cpu.PC=pc;
    assert(persistent(2)==2 && cpu.PC==pc+8 && cpu.D[0].u32==1);
    put_word(pc+8,0x7407);
    cpu.PC=pc;
    assert(persistent(3)==3 && cpu.D[2].u32==7 && profile.edge_stale);
    put_word(pc,0x7000);
    cpu.PC=pc;
    assert(persistent(3)==2 && cpu.PC==pc+4);
    /* Full extension and straddling opcode must take the checked path. */
    put_word(pc,0x2030); put_word(pc+2,0x0100);
    cpu.PC=pc;
    assert(!persistent(1) && cpu.PC==pc);
    put_word(pc+4094,0x203c);
    cpu.PC=pc+4094;
    assert(!persistent(1) && cpu.PC==pc+4094);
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

#ifdef CM5_060_HYBRID
/* No external guest, device accesses, interrupts or chip clocks. Only the
 * dispatch budget changes. Check every run, including the warm-up. */
static void ceiling_test(void)
{
    enum { pc=0x10000, data=0x20100, count=500000 };
    resident=true;
    for(unsigned mem=0;mem<=1;mem++) {
        unsigned end=pc;
        if(mem) { put_word(end,0x2010); end+=2; } /* move.l (a0),d0 */
        put_word(end,0x5280); end+=2;             /* addq.l #1,d0 */
        if(mem) { put_word(end,0x2080); end+=2; } /* move.l d0,(a0) */
        put_word(end,0x5387); end+=2;             /* subq.l #1,d7 */
        put_word(end,0x6600|((pc-end-2)&255)); end+=2;
        for(unsigned trial=0;trial<4;trial++) {
            cpu=(struct M68KState){.PC=pc,.PCR=M060_PCR_RESET,.SR=0x2700};
            cpu.A[0].u32=data;
            cpu.D[7].u32=count;
            put_word(data,0);
            put_word(data+2,0);
            uint64_t before=profile.checked+profile.resident_ops;
            unsigned ops=count*(3+2*mem);
            uint64_t start=host_nanoseconds();
            for(unsigned i=0;i<ops && cpu.PC!=end;i++) step();
            uint64_t ns=host_nanoseconds()-start;
            if(cpu.PC!=end || cpu.TCR || cpu.D[7].u32 || cpu.D[0].u32!=count ||
               (mem && be(ram+data)!=count) ||
               profile.checked+profile.resident_ops-before!=ops || !ns)
                stop("CPU ceiling mismatch");
            if(trial) printf("ceiling %s trial=%u ops=%u ns=%" PRIu64 " MIPS=%.3f\n",
                            mem?"memory":"register",trial,ops,ns,1e3*ops/ns);
        }
    }
}
#endif
